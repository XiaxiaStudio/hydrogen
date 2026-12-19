# x86-64 Windows 后端实施设计（PE64 / Win64）

> 状态：**W0 已实现并在真实 Windows 上验证**（2026-12-19）；W1–W5 待做。当前已有：独立 PE64 写入器 `src/pe64.*`、PE64 目标构建器 `x64::Asm::buildPe64()`（`src/x64_win.cpp`）、`--target=x86_64-windows`（别名 `x86-64-windows`/`x64-windows`/`win64`）、Win64 运行时的 `h_rt_write`/`h_rt_exit`/`h_rt_alloc` 与入口 `h_entry`、`tests/windows/` 夹具与本地结构测试 `tests/windows/run_windows_tests.py`、SSH 远程夹具运行器 `tests/tools/remote_run.py`（Windows 文件捕获 + WSL 传输）。真实 Windows 上 hello/panic/assert/exit/eprintln/UTF-8/空输出/纯语言运行时/196 KiB 大输出全部通过；`tests/x64/*.hy` 中除 `args.hy` 外的 106 个夹具已在 `win` 上跑通（详见 §7）。目标机 `win`：Windows 11 专业工作站版、OpenSSH Server、PowerShell 5.1、WSL2（`docker-desktop` x86-64）。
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
- **结构验证**（已实现）：`tests/windows/run_windows_tests.py` 在 Linux 本地构建全部 `tests/windows/*.hy`，独立解析 PE：头/节/导入目录/ILT/IAT/Hint-Name/KERNEL32 四个函数/`FF 25 rel32` 桩与 IAT 目标/`h_entry` 指令序列与 ExitProcess 调用/无重定位与非 ASLR/段大小；并检查 CLI（`--target` 别名、默认 `.exe`、Linux ELF 不变、`run`/`test`/`args()`/FFI/未知目标诊断），再编译运行 `tests/tools/x64_pe_test.cpp`（`buildPe64` 单测，含 Abs64+DIR64、未对齐拒绝、RIP 相对 `movAbs`、重复/未定义 import 等 58 项）。`--host win` 额外用 `remote_run.py` 在真实 Windows 上跑全部夹具（含 196608 字节单次写出的大输出，经 `--expect-out-file` 比较）。
- **真实运行在 `win` 上做（Windows 11）**：`remote_run.py --host win --target x86_64-windows --platform windows --fixture tests/windows/hello.hy` 等；`--suite x64` 可跑整个 `tests/x64/*.hy`（需排除 `args`，W1 才支持）。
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
- Windows 防御策略/EDR 拦截 → `HYDROGEN_REMOTE_DIR` 可配置；失败诊断明确；不自动关闭安全软件。
- 代码量较大 → 分 W0–W5 提交/合并，每个阶段保持 ARM64/Linux x64 全绿；`docs/X64_BACKEND.md` 或新章节记录阶段结果。

---

*本文件随实施更新；完成后结果并入 [X64_BACKEND.md](X64_BACKEND.md) 的 Windows 章节与 CHANGELOG。*
