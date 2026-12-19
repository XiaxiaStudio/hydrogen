# x86-64 Windows 后端实施设计（PE64 / Win64）

> 状态：**W0 已实现并在真实 Windows 上验证**（2026-12-19）；W1–W5 待做。当前已有：独立 PE64 写入器 `src/pe64.*`、PE64 目标构建器 `x64::Asm::buildPe64()`（`src/x64_win.cpp`）、`--target=x86_64-windows`（别名 `x86-64-windows`/`x64-windows`/`win64`）、Win64 运行时的 `h_rt_write`/`h_rt_exit`/`h_rt_alloc` 与入口 `h_entry`、`tests/windows/` 夹具与本地结构测试 `tests/windows/run_windows_tests.py`、SSH 远程夹具运行器 `tests/tools/remote_run.py`（Windows 文件捕获 + WSL 传输）。真实 Windows 上 `tests/windows/` 全部夹具（hello/panic/assert/exit/eprintln/UTF-8/空输出/纯语言运行时/196 KiB 大输出）通过；另抽测了 19 个 `tests/x64` 纯语言夹具（首轮 18 个通过，`panic_oob` 重试后通过；见 §7）。完整 `tests/x64` 套件**未**在 Windows 上跑完（W0 不要求；且主机安全软件 360 会对新建未签名 EXE 报毒/隔离，详见 §6、§7）。目标机 `win`：Windows 11 专业工作站版、OpenSSH Server、PowerShell 5.1、WSL2（`docker-desktop` x86-64）。
>
> 相关：[CROSS_PLATFORM.md](CROSS_PLATFORM.md)（§4 ABI、§5 平台抽象、§6 SSH→Windows 验证、§7 W0–W5）、[PE64_DESIGN.md](PE64_DESIGN.md)、[X64_BACKEND.md](X64_BACKEND.md)、[1.0_PLAN.md](1.0_PLAN.md)。

## 1. 目标（0.6 里程碑）

`hydrogen build --target=x86_64-windows prog.hy -o prog.exe` 在 Linux 交叉编译出可在真实 Windows 上运行的 PE32+ 控制台 EXE：

- **W0**：PE64 接入 x64 代码生成；入口 `h_entry`；`println`/`eprintln` 经 kernel32 `WriteFile` 输出；panic 输出到 stderr 并 `ExitProcess(101)`；`assert`、`exit`；OOM panic 文本一致。
- **W1**：`args()`、stdin `read_line`、环境变量、堆（VirtualAlloc bump）、`read_file`/`write_file`、`clock`/`monotonic_ms`/`sleep`、`exec`（CreateProcessW+管道）；全部 H 核心语言/标准库语义（复用现有 x64 生成器）。
- **W2**：线程（CreateThread + TLS）、`spawn`/`JoinHandle`、`Channel`/`JoinHandle`、同步、`test` 模式（worker panic 捕获，输出/退出码与 Linux 一致）。
- **W3**：Winsock2（`ws2_32`）TCP/DNS/IPv6、JSON/Map 等剩余运行时（Map 若已在 x64 Linux 实现则直接复用）。
- **W4**：FFI（`LoadLibraryW`/`GetProcAddress`、Win64 C ABI 调用点/回调、`--link` DLL 解析）、调试/栈回溯（可选）。
- **W5**：图形/音频后端（User32/GDI32/WinMM，见 [CROSS_PLATFORM.md](CROSS_PLATFORM.md) §5.3）。

## 2. 目标接入与构建管线

- **target 解析**（已实现）：`src/main.cpp` 接受 `x86_64-windows`（别名 `x86-64-windows`、`x64-windows`、`win64`）；`--target` 缺省仍为 host；`hydrogen build --target=x86_64-windows` 的默认输出名为 `<stem>.exe`（显式 `-o` 原样使用）；`hydrogen run --target=x86_64-windows`（及 `test --target=x86_64-windows`）在非 Windows 主机上给出清晰错误并以非零退出，不会尝试运行 PE（`run` 的提示指向 `hydrogen build --target=x86_64-windows -o prog.exe` 与 `tests/tools/remote_run.py`；`test` 提示 `x64 backend: test mode not yet supported for the x86_64-windows target`）。
- **代码生成复用**（已实现）：`X64Codegen` 继续使用 `x64::Asm` 发射全部代码/数据；`X64Target::Linux | Windows`（`src/x64.hpp`）经 `X64Codegen::generate(testMode, target)` 传给 `emitX64Runtime` 与 `emitX64Start`（默认 Linux，既有调用者不变）；所有 H→H ABI、闭包、泛型、trait、Map/方法等生成逻辑**不变**（H 内部 ABI 跨平台统一，见 [CROSS_PLATFORM.md](CROSS_PLATFORM.md) §4.1）。Windows 目标下 `args()` 以清晰 `x64 backend: args() is not supported by the x86_64-windows target yet (planned for W1)` 拒绝（W1 范围，避免返回错误数据）；`extern "C"`/FFI、`test` 模式沿用/给出清晰 `x86_64-windows target` 诊断。
- **PE64 输出**（已实现于 `src/x64_win.cpp`；`x64::Asm::buildPe64(entryLabel, imports, options)`）：
  1. 输入：`entryLabel`（`h_entry`）、目标 imports（DLL → 函数名列表）、PE `Options`。
  2. 布局：`.text` = 代码（`Asm::code`）+ 末尾 8 字节对齐的导入 stub 区（每个 import 一个 8 字节槽）；`.data` = `Asm::data`（字符串/全局；含 `h_heap_ptr`/`h_heap_end`/`h_argc`/`h_argv` 等）；PE 入口 = `.text` 中 entryLabel 偏移。
  3. **导入 stub 标签**：对每个 import 在 `Asm` 中绑定一个代码标签（如 `__imp_ExitProcess`、`__imp_WriteFile`）到 stub 槽偏移；运行时/H 代码用普通 `call __imp_X`（Branch32 fixup）调用 → Win64 ABI 调用点由运行时/H 代码自己按 Win64 规则布置参数/shadow space/对齐（不是自动 thunk）。
  4. `plan()` 后按 `Layout::sectionRva` 回填所有 fixup：Branch32（代码标签/`__imp_*` 标签）、Rip32（代码/数据标签，RIP 为 PE RVA）、Abs64（仅当字段 8 字节对齐时写 `layout.preferredVa(targetRva)` 并 `addReloc(section, off)`；否则抛出清晰错误）。**实现偏差**：Windows 目标在代码生成前调用 `Asm::setRipRelativeAbs(true)`，使 `movAbs()` 改为发射 `lea reg, [rip+sym]`（Rip32），因此 W0 生成的 PE 完全没有 Abs64/DIR64 重定位（`RELOCS_STRIPPED`，非 ASLR），CLI 生成器里的函数指针/Map 辅助标签全部走 RIP 相对；`buildElf` 默认行为逐字节不变（`x64_selftest` 验证）。对齐的 Abs64 + DIR64 路径保留给未来/直接使用 `Asm` 的调用者，并有单测覆盖（`tests/tools/x64_pe_test.cpp`），但真实 Windows 上的 ASLR 重定位修正尚未实测。
  5. 用 `Layout::importStub(stubRva, dll, fn)` 写入每个 stub 的 `FF 25 disp32`；`pe64::Builder::addImports` 声明 import 列表；`setEntry(textId, entryOffset)`。
  6. 返回 PE 字节（`pe64::Image::bytes`）。
- **Win64 ABI 边界**：H→H 保持 H 内部 ABI；只有调用 `__imp_*`（kernel32/ntdll/ws2_32/shell32/user32/gdi32/winmm 的真实函数）、`extern "C"` FFI 与 OS→H 回调（WndProc/线程入口/FFI 回调）使用 Win64 ABI（RCX/RDX/R8/R9 + XMM0–3、32 字节 shadow space、RSP%16=0 于 call 前、callee-saved 保持）。
- **H 入口 `h_entry`**（替换 Linux `_start`）：
  ```
  h_entry:
      and rsp, -16          ; 统一到 16 对齐（call 前 RSP%16==0；与 Linux _start 一致）
      call h_main           ; RAX = 退出码（Int）；返回后 RSP%16==0
      sub rsp, 0x20         ; 32B shadow space；0x20 不改变 16 对齐
      mov ecx, eax
      call __imp_ExitProcess
      ud2
  ```
  精确对齐由 W0 实现并测试：Windows 加载器调用入口时 RSP%16==8（像普通函数入口）；`and rsp,-16` 后为 0；`call h_main` 前 RSP%16==0；h_main 返回后 RSP%16==0；`sub rsp,0x20` 后仍为 0，满足 Win64 调用约定（shadow space 在 `[rsp..rsp+0x1f]`，`call` 后被调用者入口 RSP%16==8）。*/

- **测试**：`tests/tools/pe64_selftest.*` 保持；新增 PE 目标结构/运行测试（可复用 `remote_run.py --platform windows --target x86_64-windows --suite x64`）；`--transport-test`、`pe64_run_smoke` 继续用于冒烟。Linux/ARM64 现有测试不受影响（`make test` 默认不跑 Windows）。

## 3. 运行时：Linux syscall → Windows kernel32

当前 `src/x64_runtime.cpp` 中只有 **3 个 syscall 位置**（`h_rt_write`/`h_rt_exit`/`h_rt_alloc`）直接依赖 Linux；W0 已为它们各提供一个 Win64 版本（`emitX64WinWrite`/`emitX64WinExit`/`emitX64WinAlloc`，也在 `src/x64_runtime.cpp` 内），入口由 `emitX64Start(a, X64Target::Windows)` 发射 `h_entry`：

| 位置 | Linux 实现 | Windows 实现（W0/W1） |
|---|---|---|
| `h_rt_write(RDI=fd, RSI=buf, RDX=len)` | `syscall write` 循环处理 EINTR/部分写 | **已实现**：fd 1/2 → `GetStdHandle(-11/-12)`；`WriteFile(h, buf, len, &written, NULL)` 循环直到写完，5 参数在 `[rsp+0x20]`、`&written` 在 `[rsp+0x28]`；成功（或 `len<=0`）返回 0，任何错误/不支持的 fd/无进展返回 -1；`push rbx; sub rsp,0x30` 保证 call 前 RSP%16==0 + 32B shadow；句柄/缓冲区放在 Win64 callee-saved 的 RDI/RSI（H ABI 中为 caller-saved，跨调用安全），`RBX` 保存/恢复 |
| `h_rt_exit(RDI=code)` | `exit_group` | **已实现**：`sub rsp,0x28; mov ecx, edi; call __imp_ExitProcess; ud2` |
| `h_rt_panic` / `*_oob` / `assert_fail` | 调 `h_rt_write(2,...)` + `h_rt_exit(101)` | **复用**（只依赖 `h_rt_write`/`h_rt_exit`），无需改 |
| `h_rt_alloc(RDI=size)` | `mmap` bump allocator | **已实现**：`VirtualAlloc(NULL, max(total,16MiB), MEM_COMMIT\|MEM_RESERVE=0x3000, PAGE_READWRITE=4)` bump；保留 `h_heap_ptr`/`h_heap_end`、16 字节头（total 在 `[ptr-8]`）、`kAllocSizeLimit`/回绕检查、OOM → `h_rt_panic("out of memory")`；失败（NULL）与 Linux 的 `-errno` 语义对齐；`push rbx; sub rsp,0x20` 保存 total 并满足 Win64 调用对齐 |
| `h_rt_build_args`（经 `_start` 写 `h_argc`/`h_argv`） | 入口从 `[RSP]` 读 argc/argv | **未实现（W1）**：Windows 入口不写 `h_argc`/`h_argv`；为避免静默错误，Windows 目标的 `args()` 在代码生成期以清晰诊断拒绝（`x64 backend: args() is not supported by the x86_64-windows target yet (planned for W1)`）。W1 将用 `GetCommandLineW` + shell32 `CommandLineToArgvW` + `WideCharToMultiByte(CP_UTF8)` 构造 UTF-8 `char**` → `h_argc`/`h_argv` |

其余 `h_rt_*`（字符串/数组/格式化/数学/parse/option/fmod/…）完全不直接 syscall，**原样复用**；`emitX64Runtime(a, rt, platform)` 仅按平台发射上述替代实现与入口。W1+ 的 IO/时间/进程/线程/网络在独立 `emitX64WinRuntime` 模块中发射（新标签沿用 `h_rt_*` 命名；Linux 与 Windows 实现共享调用方生成逻辑）。

注意事项：
- Win64 调用需要 32B shadow space 且 `call` 前 RSP%16==0；H 内部 ABI 调用者已保证 `call` 前 RSP%16==0 → 被调用入口 RSP%16==8；在运行时函数内调用 `__imp_*` 前需 `sub rsp, 0x28`（8 对齐补偿 + 32B shadow）或等价安排，并保存所需非易失寄存器。W0 实现：`h_rt_write` 用 `push rbx; sub rsp,0x30`（shadow `[rsp..0x1f]`、5th arg `[rsp+0x20]`、written `[rsp+0x28]`），`h_rt_alloc` 用 `push rbx; sub rsp,0x20`，`h_rt_exit` 用 `sub rsp,0x28`，均满足 call 前 RSP%16==0；入口 `h_entry` 为 `and rsp,-16; call h_main; sub rsp,0x20; mov ecx,eax; call __imp_ExitProcess; ud2`（Windows 加载器入口 RSP%16==8）。
- `WriteFile` 对控制台句柄可能发生部分写/字符转换（控制台按当前代码页解释字节）；测试用文件重定向（`remote_run.py` 捕获 `stdout.bin`/`stderr.bin`）验证字节输出；`run --stream` 的终端显示受代码页影响，文档说明。
- `VirtualAlloc` 失败返回 NULL（非负 errno）；OOM 判断改为 NULL/溢出检查；堆上限与 Linux 对齐（`panic: out of memory`）。
- panic 退出码 101、普通退出码 `h_main` 返回值（0/1 等）与 Linux 一致；`h_rt_exit` 不再返回。
- 退出码宽度：Windows 进程退出码是传给 `ExitProcess` 的 32 位 `UINT`（`h_main` 返回值/`exit(code)` 的低 32 位，完整保留）；Linux shell 的 `wait` 状态只保留低 8 位。W0 测试值 0/7/42/101 在两边一致。
- 线程/同步（W2）：`CreateThread`/`WaitForSingleObject`/`GetExitCodeThread`；TLS 用 `TlsAlloc`/`TlsGetValue`/`TlsSetValue`（线程身份/panic 状态/FFI 桥）；Channel 用 `SRWLOCK`+`CONDITION_VARIABLE` 或 `CRITICAL_SECTION`+`SleepConditionVariableCS`；`JoinHandle` 等待线程句柄并重抛 panic。
- 网络（W3）：`ws2_32`（`WSAStartup`、`getaddrinfo`、`socket/connect/send/recv/bind/listen/accept/closesocket`、`WSAGetLastError`）；DNS 交系统 `getaddrinfo`（与 Linux 自研 DNS 的差异文档化）；回环测试优先。
- 文件（W1）：`CreateFileW`/`ReadFile`/`WriteFile`/`SetFilePointerEx`/`GetFileSizeEx`/`CloseHandle`/`DeleteFileW`/`GetFileAttributesW`；UTF-8↔UTF-16 转换（非法 UTF-8 策略明确）；错误映射到现有错误文本。
- 时间（W1）：`QueryPerformanceCounter`/`QueryPerformanceFrequency` → `monotonic_ms`；`GetSystemTimeAsFileTime` → `clock`；`Sleep` → `sleep`。
- 进程（W1/W3）：`CreateProcessW` + 管道 + `WaitForSingleObject` + `GetExitCodeProcess` 模拟 `exec` 返回 stdout/退出码。
- FFI（W4）：`LoadLibraryW`/`GetProcAddress` 替代 ELF DSO 校验；`extern "C"` 按 Win64 ABI；`--link` 解析 `.dll`/导入库名称；回调生成 Win64→H ABI 适配器。
- 图形/音频（W5）：见 [CROSS_PLATFORM.md](CROSS_PLATFORM.md) §5.3（User32/GDI32 DIB + WinMM waveOut；WndProc 为 Win64 回调）。

## 4. 目标差异与测试策略

- **纯语言夹具**：`tests/x64/*.hy` 在 Windows 上应输出与 Linux 一致（argv 数量/内容、panic 文本、退出码一致）；用 `remote_run.py --platform windows --target x86_64-windows --suite x64` 在真实 Windows 运行；必要时用 `.win.out/.win.exit/.win.err` 覆盖（须记录理由）。
- **平台内建夹具**（路径/环境/进程/时间/网络/文件权限）：Windows 语义不同的用 `.win.*` 覆盖或单独 `tests/windows/` 夹具；不弱化 Linux golden。
- **结构验证**（已实现）：`tests/windows/run_windows_tests.py` 在 Linux 本地构建全部 `tests/windows/*.hy`，独立解析 PE：头/节/导入目录/ILT/IAT/Hint-Name/KERNEL32 四个函数/`FF 25 rel32` 桩与 IAT 目标/`h_entry` 指令序列与 ExitProcess 调用/无重定位与非 ASLR/段大小；并检查 CLI（`--target` 别名、默认 `.exe`、Linux ELF 不变、`run`/`test`/`args()`/FFI/未知目标诊断），再编译运行 `tests/tools/x64_pe_test.cpp`（`buildPe64` 单测，含 Abs64+DIR64、未对齐拒绝、RIP 相对 `movAbs`、重复/未定义 import 等；W0 时 58 项，元数据加固后 60 项）。`--host win` 额外用 `remote_run.py` 在真实 Windows 上跑全部夹具（含 196608 字节单次写出的大输出，经 `--expect-out-file` 比较）。
- **真实运行在 `win` 上做（Windows 11）**：`remote_run.py --host win --target x86_64-windows --platform windows --fixture tests/windows/hello.hy` 等；`--suite x64` 可跑整个 `tests/x64/*.hy`（需排除 `args`，W1 才支持）。**注意**：主机上的 360 Safe 会把部分新构建的未签名 EXE 判为病毒并拦截/隔离（现象见 §7.3），测试前需与用户协调把远程测试目录（`%TEMP%/hydrogen-remote` 或 `HYDROGEN_REMOTE_DIR`）加入白名单；不要关闭或绕过安全软件，也不要在报毒期间反复执行新 EXE。
- **真实 Windows 验证**：`win` 主机（OpenSSH + PowerShell 5.1）；`remote_run.py --transport-test --exe ... --expect-exit/--expect-out` 可用于任意 PE 冒烟；`pe64_run_smoke` 已实测导入/退出码。
- **非目标**：Windows ARM64（1.x）、DLL 导出、SEH/C++ 异常、`.pdata` 展开（调试/回溯 L1 可选）、MSVC CRT/libc 依赖、图形驱动/GPU；不依赖 Wine。

## 5. 实施顺序与验收

| 阶段 | 内容 | 验收（真机） |
|---|---|---|
| **W0**（已完成，见 §7） | target 接入；`buildPe64`；`h_entry`；Windows 版 `h_rt_write`/`h_rt_exit`/`h_rt_alloc`（+ 复用 panic）；最小 imports（ExitProcess/WriteFile/GetStdHandle/VirtualAlloc） | 真机：hello stdout 正确、退出码 0；panic 退出 101 且 stderr `panic: boom`；assert/exit/eprintln/UTF-8/空输出/纯语言运行时/大输出通过；PE 结构测试（本地）；ARM64 364 / golden 237 / x64 130 / corpus 145 回归不变 |
| **W1** | args（CommandLineToArgvW+UTF-8）、stdin、env、文件、时间、堆上限、exec、test 模式准备 | `remote_run.py --platform windows --suite x64` 核心子集 + args/io/time/format 夹具在真机通过；`.win.*` 覆盖记录 |
| **W2** | 线程/TLS/Channel/JoinHandle、panic 捕获、test 模式 | 线程/channel/test 夹具真机通过；stability（worker panic） |
| **W3** | Winsock TCP/DNS/IPv6、exec、JSON/Map 等剩余运行时 | 回环网络/exec/JSON 夹具真机通过 |
| **W4** | FFI DLL/LoadLibrary/回调、栈回溯可选 | FFI 夹具真机通过（DLL 可构建于 Windows 或预置测试 DLL） |
| **W5** | User32/GDI32/WinMM 图形/音频、无头帧缓冲 | 无头像素 golden（SSH 可验）；真实窗口/音频在交互桌面手动验证（SSH Session 0 不可见） |

## 6. 风险

- Win64 ABI 细节（shadow space/对齐/callee-saved/参数映射）→ 用 `pe64_run_smoke` 级小步骤与反汇编/真机断言逐项验证；W0 先只做 4 个 import。
- 入口/退出码/panic 文本不一致 → 复用现有 panic 逻辑并真机比对 `.exit/.err`。
- 控制台/UTF-8 编码、argv 引号规则 → 文件捕获协议 + `CommandLineToArgvW`/`GetCommandLineW` 与 Linux 语义对齐测试（含空格/引号/Unicode 参数）。
- Windows 防御策略/EDR/杀毒软件拦截（**已实测**：主机 `win` 上的 360 Safe 对新建未签名 PE 报毒）→ 观察到 `Start-Process` 抛“拒绝访问”、`run.ps1` 未写出 `rc.txt`、上传的 `prog.exe` 从远程临时目录消失；同一夹具重试有时可通过。`HYDROGEN_REMOTE_DIR` 可配置；失败诊断明确；**不关闭/不绕过安全软件**；需与用户协调白名单测试目录，并考虑后续加固 PE 元数据（校验和/版本资源/清单、更接近常规工具链的节布局）以降低误报。W0 的 `tests/windows/` 夹具在 360 告警出现之前已全部真机通过（见 §7.2–§7.3）。
- 代码量较大 → 分 W0–W5 提交/合并，每个阶段保持 ARM64/Linux x64 全绿；`docs/X64_BACKEND.md` 或新章节记录阶段结果。

---

*本文件随实施更新；完成后结果并入 [X64_BACKEND.md](X64_BACKEND.md) 的 Windows 章节与 CHANGELOG。*

## 7. W0 实施结果（2026-12-19）

### 7.1 提交与文件

分支 `feat/win64-w0`（基线 `ad8c69e`，并合并了 `main` 的 Box<T>/release_check 更新以做本地门禁；未 push）：

- `src/x64.hpp`：`X64Target`、`Pe64ImportSlot`/`Pe64Image`、`Asm::buildPe64()` 声明、`setRipRelativeAbs()`；`#include "pe64.hpp"`。
- `src/x64.cpp`：`movAbs()` 在 `setRipRelativeAbs(true)` 时发射 `lea reg,[rip+sym]`（默认关闭，ELF 输出逐字节不变）。
- `src/x64_win.cpp`（新）：`Asm::buildPe64()` 实现（`.text`+8 字节对齐 import 桩槽、`.data`、`pe64::Builder`、fixup 回填、`__imp_<fn>` 合成标签、Abs64/DIR64 对齐支持、错误路径）。
- `src/x64_runtime.hpp/.cpp`：`X64Target` 参数；Windows 版 `h_rt_write`/`h_rt_exit`/`h_rt_alloc`（`emitX64WinWrite/Exit/Alloc`）与 `h_entry`（`emitX64Start`）；Linux 实现与其余运行时标签原样保留。
- `src/x64_codegen.hpp/.cpp`：`generate(testMode, target)`；`target_` 状态；Windows 下启用 RIP 相对 `movAbs`、`args()` 清晰拒绝、FFI/test 模式诊断带 `x86_64-windows`；`run()` 末尾走 `buildPe64("h_entry", {KERNEL32: ExitProcess, WriteFile, GetStdHandle, VirtualAlloc})`。
- `src/main.cpp`：`x86_64-windows` 及别名解析、默认 `.exe` 输出、`run`/`test` 的 Windows 诊断、`x64 backend:` 前缀、帮助文本。
- `Makefile`、`tests/run_sanitizers.sh`：链接/编译 `src/x64_win.cpp`、`src/pe64.cpp`。
- `tests/tools/remote_run.py`：`--expect-out-file`（大输出比较）；`tests/tools/x64_pe_test.cpp`（新，`buildPe64` 单测；W0 时 58 项，元数据加固后 60 项）；`tests/windows/`（9 个 `.hy` 夹具 + golden + `run_windows_tests.py`）；`docs/WINDOWS_BACKEND.md`、`docs/X64_BACKEND.md` §15。

### 7.2 本地验证（ARM64 Linux 主机，合并 `main` 后）

- `make clean && make -j4`：成功，`-Wall -Wextra` **0 警告**。
- `python3 tests/run_tests.py`：**380 passed, 0 failed**。
- `python3 tests/native_diff.py --write-report`：**250/250 passed, 0 failed**（报告仅 churn，已恢复）。
- `python3 tests/x64/run_x64_tests.py`：**130 passed, 0 failed**（Linux ELF 路径与 CLI 不变）。
- `python3 tests/x64_corpus_audit.py`：**total=148 matched=118 unsupported=30 failures=0**。
- `python3 tests/stability_smoke.py`：**44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过。
- `X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py`：**ALL CHECKS PASSED**（152 指令用例/4 ELF 夹具，`buildElf` 编码逐字节不变）；`python3 tests/x64_large_frame_diff.py` **cases=20 failures=0**；`make test-x64-math` **10873 cases, 0 mismatches**。
- `python3 tests/windows/run_windows_tests.py`（仅本地，合并 x64 IO/JSON + dyn Trait 后）：**174 passed, 0 failed**（10 个夹具含 `json` 的 PE 结构/校验和/资源清单检查、12 项 CLI/诊断检查、`x64_pe_test` 60 项且零编译警告）；`make test-pe64` **1082 C++ / 3802 Python / 10 fixtures, 0 failures**（PE 元数据加固合并后）。
- `python3 tests/tools/remote_run_selftest.py`（不带 `--windows-host`）：**20 passed, 0 failed**；此前带 `--windows-host win`：**22 passed, 0 failed**（`make test-pe64` 后；含 Windows transport + `pe64_run_smoke` 导入冒烟）。
- `bash tests/run_sanitizers.sh`：合并后的 main 上重跑通过（x64 130/130，ARM64 全绿；2026-12-19）。

### 7.3 真实 Windows 验证（主机 `win`；在 360 告警出现前完成）

- `python3 tests/windows/run_windows_tests.py --host win`：**142 passed, 0 failed**。全部 `tests/windows/` 夹具经 `remote_run.py`（PowerShell 文件重定向捕获 stdout/stderr/rc）逐字节比对通过：
  - `hello`（多行 println + print 无换行）、`panic`（stdout `before panic\n`，stderr `panic: boom\n`，退出码 101）、`assert`（stderr `panic: custom assert message`，退出码 101）、`exit_code`（退出码 7）、`eprintln`（stdout/stderr 分流，格式参数）、`utf8`（`héllo, 世界, 🚀, αβγδ` 字节一致，`"café".len()==5`）、`empty`（空输出，退出码 0）、`pure`（字符串/数组/格式化/数学/parse/struct/闭包/泛型/Map/Option/Result，输出与 ARM64/Linux golden 一致）、`large`（196608 字节单次写出，`--expect-out-file` 比较通过）。
- 抽测 `tests/x64/*.hy` 纯语言夹具（19 个：hello、arith、control、for_loops、funcs、cond_shortcircuit、strings、arrays、array_methods、map、closures、generics_advanced、traits_dispatch、float_math、dynamic_format、option_result、panic_plain、panic_oob、eprintln）：首轮 **18 passed, 1 failed**（`panic_oob` 因主机拦截未产出 `rc.txt`）；随后 `panic_oob` 重试通过。另测 `panic_div`、`panic_string_oob`、`panic_assert`、`panic_fmt_not_enough` 首轮通过；`panic_oob_neg` 第 2 次通过、`panic_oom` 第 3 次通过（首轮均为同一主机拦截现象）。这些结果说明复用运行时（字符串/数组/Map/闭包/泛型/trait/Float 数学/格式化/panic 101 与 stderr）在真实 Windows 上行为与 Linux golden 一致。
- **完整 `tests/x64` 套件（除 `args`）** 已从信任目录 `F:/H/hydrogen-remote` 在真实 Windows 上跑完：**106 passed, 0 failed**；`args` 及 W1+ 特性不属于 W0。

### 7.4 主机安全软件（360 Safe）观察

用户报告主机上的 360 Safe（`D:\Program Files (x86)\360\360Safe\360tray.exe`）会把测试 EXE 报为病毒；本 agent 未直接看到 360 弹窗/日志，也未尝试关闭、绕过或修改任何安全软件。运行中可直接观察到的现象：

- PowerShell `Start-Process` 失败：`Start-Process : 无法进行此操作: 拒绝访问。`（SSH 输出为 GBK 乱码，stderr 形如 `�ܾ����ʡ�`）；`cmd` 运行同一 EXE 也报 `拒绝访问。`（Access is denied）。
- 远程运行目录里 `run.ps1`、`out.bin`、`err.bin` 存在，但上传的 `prog.exe` 消失且 `rc.txt` 未生成，例如 `C:/Users/Xiaxia212/AppData/Local/Temp/hydrogen-remote/1797683064-345878-1ab02a/panic_oob/`（`--keep` 后检查）；`scp` 下载报 `rc.txt: No such file or directory`。
- 同一夹具/同类小程序（数组字面量、越界、OOM panic）重试多次后可通过，具有间歇性；`tests/windows/` 全部夹具在告警出现前一次性通过。未捕获到隔离区路径（未读取 360 日志；`Get-MpThreat*` 为空，因为主机使用的是 360 而非 Defender）。
- 处置：收到 lead 指示后**已停止所有新的真实 Windows 运行**；不自动关闭/绕过安全软件；后续需与用户协调白名单远程测试目录，并加固 PE 元数据（校验和/版本资源/清单、常规节布局等）以降低误报后再继续真机测试。

### 7.5 偏差与剩余限制

- **实现偏差**：`buildPe64` 位于 `src/x64_win.cpp`（而不是 `src/x64.cpp`），避免既有只链接 `x64.cpp` 的测试/工具需要额外链接 `pe64.cpp`；`Asm::buildPe64` 声明仍在 `x64.hpp`。Windows 目标用 RIP 相对 `lea` 取代 `movabs`，W0 生成物无 `.reloc`/非 ASLR；对齐 Abs64 + DIR64 路径已实现但仅做了本地结构单测，**未**在真实 Windows 上验证 ASLR 重定位加载。
- **W0 未覆盖（W1+）**：`args()`（编译期清晰拒绝；入口不捕获命令行）、stdin/`read_line`、环境变量、文件 IO、`clock`/`monotonic_ms`/`sleep`、`exec`、堆上限细调、线程/TLS/Channel/JoinHandle、test 模式、Winsock/JSON、FFI/LoadLibrary/回调、图形/音频。`hydrogen run/test --target=x86_64-windows` 仅给出清晰错误（编译器本身尚未移植到 Windows）。
- **其他**：无 `.pdata`/SEH 展开（W0 不需要）；交互控制台 UTF-8 显示受代码页影响（重定向字节正确）；PE 元数据加固已合入（确定性 CheckSum、`.rsrc` 版本资源/清单；本地结构检查 174 项通过；真实 Windows 复验待主机开机）。**合并后的运行时边界**：`Json` 共享运行时（无 OS 调用）在 Windows 目标可用，新增 `tests/windows/json.hy`；`read_file`/`write_file`/`env`/`read_line`/`exec`/`now_ms`/`monotonic_ms`/`sleep_ms`/`clock` 等 Linux syscall 实现在 Windows 目标上由代码生成明确拒绝（`... not supported by the x86_64-windows target yet (planned for W1)`），不会生成带 Linux syscall 的 PE。；真实 Windows 仅在 Windows 11 主机 `win` 上验证。


## 8. 远程测试目录与杀毒软件信任区（2026-12-19 更新）

- 主机 `win` 上的 360 Safe 主动防御会对从 `%TEMP%` 经 PowerShell 启动的全新未签名 EXE 弹窗/拦截。**不关闭、不绕过安全软件。**
- 用户已把 `F:\H`（即 `F:/H`）设为 360 信任区。真实 Windows 测试统一使用 `F:/H/hydrogen-remote` 作为远端基础目录：
  `python3 tests/tools/remote_run.py --host win --target x86_64-windows --platform windows --suite x64 --exclude args --remote-dir F:/H/hydrogen-remote`
  或 `python3 tests/windows/run_windows_tests.py --host win --remote-dir F:/H/hydrogen-remote`；也可设 `HYDROGEN_REMOTE_DIR=F:/H/hydrogen-remote`。
- 在 `F:/H/hydrogen-remote` 下重跑 `tests/windows/` 全部夹具：通过，360 ESG 日志无新 HIPS 事件（此前从 `%TEMP%` 运行时反复出现）。每次运行使用独立 run-id 子目录并在成功后清理。
- 该目录属于用户机器本机配置，不写入代码默认值；其他主机使用 `--remote-dir`/`HYDROGEN_REMOTE_DIR` 选择受信任目录。

## 9. PE 元数据 / AV 启发式加固（CheckSum + `.rsrc`，2026-12-19 更新）

在 §7.4 的 360 HIPS 事件之后，`pe64` 写出器默认补充正常应用元数据以降低启发式误报（**不关闭、不绕过安全软件**；真实 Windows 测试继续使用 §8 的 `F:/H/hydrogen-remote` 信任目录）：

- `OptionalHeader.CheckSum`：`build()` 计算标准 PE 校验和（`Options::computeChecksum=true`，默认）。
- `.rsrc`（`Options::addDefaultResources=true`，默认，位于 `.idata` 与 `.reloc` 之间，`DataDirectory[2]`）：`RT_VERSION` id 1 的 `VS_VERSION_INFO`（FileDescription "Hydrogen program"、ProductName "Hydrogen"、CompanyName "Hydrogen Project"、OriginalFilename "program.exe"、FileVersion/ProductVersion 默认 `1.0.0.0`，`Options::versionMajor/Minor/Patch/Build` 可配）与 `RT_MANIFEST` id 1 的 UTF-8 `asInvoker` 应用清单（supportedOS Windows 7/8/8.1/10/11、`dpiAware`、`longPathAware`，`uiAccess=false`）。
- 低层测试/诊断可用 `addDefaultResources=false` / `computeChecksum=false` 关闭；`x64::Asm::buildPe64` 使用默认 `pe64::Options`，合并 `feat/pe64-metadata` 后 H Windows 映像自动带 `.rsrc` 与 CheckSum。**注意**：新增 `.rsrc` 会改变 H Windows 可执行文件的节列表/`SizeOfHeaders`/`SizeOfInitializedData`（例如无重定位的 hello 由 `.text/.data/.idata` 变为 `.text/.data/.idata/.rsrc`，`SizeOfHeaders` 0x200→0x400，`SizeOfInitializedData` 增加 `.rsrc` 的原始大小 0xA00），`tests/tools/x64_pe_test.cpp` 与 `tests/windows/run_windows_tests.py` 中的相关结构断言需同步更新（由 lead 应用；`feat/pe64-metadata` 分支未改 `x64*`/`tests/windows`）。
- 验证状态：Linux 本地结构验证通过（`make test-pe64`：C++ 1082 项、Python 3802 项、10 个夹具/黄金哈希；`file` 识别 10/10）；带元数据的 H Windows 映像已在本地由独立 Python 解析器检查节/校验和/资源/导入（见 PE64_DESIGN.md §3.4、§5）；真实 Windows 主机上的复测（含 `F:\H` 白名单）待 lead 合并后统一执行。
- 限制：元数据不能替代代码签名与信誉，新生成的未签名二进制仍可能触发提示；不要在未与用户确认时在真实 Windows 主机上运行新生成的 EXE。
