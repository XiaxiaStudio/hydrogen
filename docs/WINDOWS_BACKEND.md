# x86-64 Windows 后端实施设计（PE64 / Win64）

> 状态：**W0 + W1 + W2 已实现并在真实 Windows 上验证**（W0 2026-12-19，W1 2026-12-20，W2 2026-12-20）；W3–W5 待做。当前已有：独立 PE64 写入器 `src/pe64.*`、PE64 目标构建器 `x64::Asm::buildPe64()`（`src/x64_win.cpp`）、`--target=x86_64-windows`（别名 `x86-64-windows`/`x64-windows`/`win64`）、Win64 运行时的 `h_rt_write`/`h_rt_exit`/`h_rt_alloc`（W2 起由 `h_rt__alloc_lock` SRW 锁保护，可多线程并发）与入口 `h_entry`、W1 的 `args()`/`env`/`read_line`/`read_file`/`write_file`/`now_ms`/`monotonic_ms`/`clock`/`sleep_ms`/`exec`（`emitX64WinIoRuntime`，KERNEL32 24 个 + SHELL32 1 个导入）、W2 的线程/TLS 线程身份/`JoinHandle`/`Channel<T>`/worker panic 捕获/test 模式（`emitX64WinThreadRuntime`；新增 KERNEL32 9 个导入 → 共 KERNEL32 33 个 + SHELL32 1 个）、`hydrogen build --test-mode` 生成 test-block 运行器 PE、`tests/windows/` 25 个夹具（24 golden + 196 KiB 大输出，含 5 个 W2 线程/Channel/panic 夹具与 3 个 `--test-mode` 夹具）与本地结构测试 `tests/windows/run_windows_tests.py`（本地 422 项 / 含真机 424 项；真机 24 golden 夹具 + 大输出全部通过）、SSH 远程夹具运行器 `tests/tools/remote_run.py`（Windows 文件捕获 + WSL 传输）。W1/W2 真机结果与限制见 §10/§11。目标机 `win`：Windows 11 专业工作站版、OpenSSH Server、PowerShell 5.1、WSL2（`docker-desktop` x86-64）。
>
> 相关：[CROSS_PLATFORM.md](CROSS_PLATFORM.md)（§4 ABI、§5 平台抽象、§6 SSH→Windows 验证、§7 W0–W5）、[PE64_DESIGN.md](PE64_DESIGN.md)、[X64_BACKEND.md](X64_BACKEND.md)、[1.0_PLAN.md](1.0_PLAN.md)。

## 1. 目标（0.6 里程碑）

`hydrogen build --target=x86_64-windows prog.hy -o prog.exe` 在 Linux 交叉编译出可在真实 Windows 上运行的 PE32+ 控制台 EXE：

- **W0**：PE64 接入 x64 代码生成；入口 `h_entry`；`println`/`eprintln` 经 kernel32 `WriteFile` 输出；panic 输出到 stderr 并 `ExitProcess(101)`；`assert`、`exit`；OOM panic 文本一致。
- **W1**（已完成，见 §10）：`args()`、stdin `read_line`、环境变量、堆（VirtualAlloc bump）、`read_file`/`write_file`、`clock`/`monotonic_ms`/`sleep`、`exec`（CreateProcessW+管道）；全部 H 核心语言/标准库语义（复用现有 x64 生成器）。
- **W2**（已完成，见 §11）：线程（CreateThread + TLS 线程身份）、`spawn`/`JoinHandle`、`Channel<T>`（无界/有界/try/close）、worker panic 捕获、`test` 模式（test block 在 worker 线程运行，`FAILED: msg` 捕获，输出/退出码与 Linux 一致）。同步原语（`Mutex`/`RwLock`/`Condvar`/`Once`）**未**在 W2 实现，仍按目标诊断拒绝。
- **W3**：Winsock2（`ws2_32`）TCP/DNS/IPv6、JSON/Map 等剩余运行时（Map 若已在 x64 Linux 实现则直接复用）。
- **W4**：FFI（`LoadLibraryW`/`GetProcAddress`、Win64 C ABI 调用点/回调、`--link` DLL 解析）、调试/栈回溯（可选）。
- **W5**：图形/音频后端（User32/GDI32/WinMM，见 [CROSS_PLATFORM.md](CROSS_PLATFORM.md) §5.3）。

## 2. 目标接入与构建管线

- **target 解析**（已实现）：`src/main.cpp` 接受 `x86_64-windows`（别名 `x86-64-windows`、`x64-windows`、`win64`）；`--target` 缺省仍为 host；`hydrogen build --target=x86_64-windows` 的默认输出名为 `<stem>.exe`（显式 `-o` 原样使用）；`hydrogen run --target=x86_64-windows`（及 `test --target=x86_64-windows`）在非 Windows 主机上给出清晰错误并以非零退出，不会尝试运行 PE（`run` 的提示指向 `hydrogen build --target=x86_64-windows -o prog.exe` 与 `tests/tools/remote_run.py`；W2 起 `test --target=x86_64-windows` 提示用 `hydrogen build --test-mode --target=x86_64-windows -o tests.exe` 构建 test-block 运行器 PE 并在 Windows 上运行，`hydrogen build --test-mode` 为新增的构建标志）。
- **代码生成复用**（已实现）：`X64Codegen` 继续使用 `x64::Asm` 发射全部代码/数据；`X64Target::Linux | Windows`（`src/x64.hpp`）经 `X64Codegen::generate(testMode, target)` 传给 `emitX64Runtime` 与 `emitX64Start`（默认 Linux，既有调用者不变）；所有 H→H ABI、闭包、泛型、trait、Map/方法等生成逻辑**不变**（H 内部 ABI 跨平台统一，见 [CROSS_PLATFORM.md](CROSS_PLATFORM.md) §4.1）。Windows 目标下 W1 的 `args()`/`env`/`read_line`/`read_file`/`write_file`/`now_ms`/`monotonic_ms`/`clock`/`sleep_ms`/`exec` 与 W2 的 `spawn`/`channel`/`Channel` 方法/`JoinHandle::join`/test 模式直接复用现有调用方生成逻辑、调用同名 `h_rt_*` 标签（由 `emitX64WinIoRuntime` / `emitX64WinThreadRuntime` 提供的 KERNEL32/SHELL32 版本）；`extern "C"`/FFI、同步原语（`Mutex`/`RwLock`/`Condvar`/`Once`）、原子/裸指针/布局（W3/W4 与系统切片）与 TCP（W3）仍给出清晰的 `x86_64-windows target` 诊断且不写二进制。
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
| `h_rt_build_args`（经 `_start` 写 `h_argc`/`h_argv`） | 入口从 `[RSP]` 读 argc/argv | **已实现（W1）**：`h_rt_build_args` 在 Windows 上先调用 `h_rt_win_init_args`（惰性、`h_win_args_ready` 保护）：`GetCommandLineW` → shell32 `CommandLineToArgvW(&argc)` → 每个宽参数 `WideCharToMultiByte(CP_UTF8)` 转成 UTF-8 `char*`（`h_rt_alloc` 堆），`LocalFree` 释放宽 argv，写入 `h_argc`/`h_argv`；随后共享的 `h_rt_build_args` 循环用 `h_rt_cstr_to_str`/`h_rt_arr_push` 构造 `Array<String>`。入口 `h_entry` 保持 W0 序列不变 |
| `h_rt_env`（W1） | 扫描 `envp`（由 `h_argc`/`h_argv` 后推） | **已实现（W1）**：`GetEnvironmentVariableW` 两次调用（长度查询 + 读取），`WideCharToMultiByte(CP_UTF8)` 转 UTF-8，Some(value)/None；缺失→None，存在但为空→Some("")；变量名按 Win32 规则大小写不敏感 |
| `h_rt_read_line`（W1） | `read(0, 1)` 循环 | **已实现（W1）**：`GetStdHandle(STD_INPUT_HANDLE)` + `ReadFile` 逐字节；读到 `\n`（不含）或 EOF 返回；EOF 且有残留字节→Some(partial)，无残留→None；`\r` 不剥离（与 Linux 一致；重定向 CRLF 输入会保留 `\r`） |
| `h_rt_read_file` / `h_rt_write_file`（W1） | `openat`/`read`/`write`/`close` | **已实现（W1）**：UTF-8 路径→UTF-16（`MultiByteToWideChar`）→ `CreateFileW`；读用 `GetFileAttributesW` 识别目录（目录→`Ok("")`，同 Linux `EISDIR` 处理），`ReadFile` 循环 + 倍增缓冲（`h_rt_realloc`）+ `CloseHandle`；写用 `CREATE_ALWAYS`（截断）+ `WriteFile` 循环 + `CloseHandle` 检查；错误文本与 Linux 逐字一致（见 §10.3） |
| `h_rt_now_ms` / `h_rt_monotonic_ms` / `h_rt_clock` / `h_rt_sleep_ms`（W1） | `clock_gettime` / `clock_gettime` / `clock_gettime` / `nanosleep` | **已实现（W1）**：`GetSystemTimeAsFileTime`（1601-01-01 100ns 刻度减去 116444736000000000 后 /10000 → Unix ms）；`QueryPerformanceCounter`/`QueryPerformanceFrequency`（首次缓存 QPF，整数秒 + 余数换算避免乘法溢出）；`clock()` 首次调用记录 QPC 纳秒到期并返回 0.0（与 Linux 相同为"自首次调用起"的单调秒），之后 `(qpc_ns - epoch)/1e9`；`Sleep(DWORD)`（`ms<=0` 立即返回） |
| `h_rt_exec`（W1） | `fork`+`execvp`+`pipe`+`wait4` | **已实现（W1）**：见 §10.3；`CreatePipe`+`CreateProcessW`+`ReadFile` 至 EOF+`WaitForSingleObject`+`GetExitCodeProcess`，退出码 0→`Ok(stdout)`，非 0→`Err("command failed with exit code <N>")`，无法启动→127，`CreatePipe` 失败→`Err("pipe: failed")` |

其余 `h_rt_*`（字符串/数组/格式化/数学/parse/option/fmod/…）完全不直接 syscall，**原样复用**；`emitX64Runtime(a, rt, platform)` 仅按平台发射上述替代实现与入口。`emitX64IoRuntime(a, target)` 先发射可移植的 `h_rt_realloc`/`h_rt_io_make_block`/`h_rt_io_make_err1`/`h_rt_io_make_err2`/`h_rt_io_err_num`/`h_rt_io_to_cstr`，随后 Windows 目标转调 `emitX64WinIoRuntime`（`src/x64_runtime.cpp`）发射 W1 的 KERNEL32/SHELL32 版本，Linux 继续发射系统调用版本；调用方生成逻辑与标签命名完全共享。线程/`JoinHandle`/`Channel`/panic 捕获运行时按平台发射：Linux 为 clone/mmap/futex/arch_prctl 版本，Windows（W2）为 `emitX64WinThreadRuntime` 的 CreateThread/TLS/SRW+CONDITION_VARIABLE 版本（见 §11）；网络运行时仍只在 Linux 发射（Windows 代码生成期拒绝，W3）。

注意事项：
- Win64 调用需要 32B shadow space 且 `call` 前 RSP%16==0；H 内部 ABI 调用者已保证 `call` 前 RSP%16==0 → 被调用入口 RSP%16==8；在运行时函数内调用 `__imp_*` 前需 `sub rsp, 0x28`（8 对齐补偿 + 32B shadow）或等价安排，并保存所需非易失寄存器。W0 实现：`h_rt_write` 用 `push rbx; sub rsp,0x30`（shadow `[rsp..0x1f]`、5th arg `[rsp+0x20]`、written `[rsp+0x28]`），`h_rt_alloc` 用 `push rbx; sub rsp,0x20`，`h_rt_exit` 用 `sub rsp,0x28`，均满足 call 前 RSP%16==0；入口 `h_entry` 为 `and rsp,-16; call h_main; sub rsp,0x20; mov ecx,eax; call __imp_ExitProcess; ud2`（Windows 加载器入口 RSP%16==8）。
- `WriteFile` 对控制台句柄可能发生部分写/字符转换（控制台按当前代码页解释字节）；测试用文件重定向（`remote_run.py` 捕获 `stdout.bin`/`stderr.bin`）验证字节输出；`run --stream` 的终端显示受代码页影响，文档说明。
- `VirtualAlloc` 失败返回 NULL（非负 errno）；OOM 判断改为 NULL/溢出检查；堆上限与 Linux 对齐（`panic: out of memory`）。
- panic 退出码 101、普通退出码 `h_main` 返回值（0/1 等）与 Linux 一致；`h_rt_exit` 不再返回。
- 退出码宽度：Windows 进程退出码是传给 `ExitProcess` 的 32 位 `UINT`（`h_main` 返回值/`exit(code)` 的低 32 位，完整保留）；Linux shell 的 `wait` 状态只保留低 8 位。W0 测试值 0/7/42/101 在两边一致。
- 线程/TLS/Channel（W2，已实现）：`CreateThread`/`ExitThread`/`WaitForSingleObject`（`JoinHandle` 等待线程句柄并重抛 panic）；TLS 用 `TlsAlloc`/`TlsSetValue`/`TlsGetValue`（线程身份：worker 的 `ThreadState*`，主线程不设置 → `h_rt_panic` 据此区分主线程/worker）；Channel 与 `h_rt__alloc_lock` 用零初始化的 `SRWLOCK`（`SRWLOCK_INIT`）+ `CONDITION_VARIABLE`（`CONDITION_VARIABLE_INIT`，`SleepConditionVariableSRW`/`WakeAllConditionVariable`）。详见 §11.2–§11.3。
- 网络（W3）：`ws2_32`（`WSAStartup`、`getaddrinfo`、`socket/connect/send/recv/bind/listen/accept/closesocket`、`WSAGetLastError`）；DNS 交系统 `getaddrinfo`（与 Linux 自研 DNS 的差异文档化）；回环测试优先。
- 文件（W1，已实现）：`CreateFileW`/`ReadFile`/`WriteFile`/`CloseHandle`/`GetFileAttributesW`（目录识别；未使用 `SetFilePointerEx`/`GetFileSizeEx`/`DeleteFileW`）；UTF-8↔UTF-16（`MultiByteToWideChar`/`WideCharToMultiByte`，CP_UTF8；非法 UTF-8 或超长路径按无法打开报错）；错误文本与 Linux 一致（见 §10.3）。
- 时间（W1，已实现）：`GetSystemTimeAsFileTime` → `now_ms`（Unix 纪元 ms）；`QueryPerformanceCounter`/`QueryPerformanceFrequency` → `monotonic_ms` 与 `clock`；`Sleep` → `sleep_ms`。
- 进程（W1，已实现）：`CreatePipe` + `CreateProcessW`（`STARTF_USESTDHANDLES`，stdout 走管道，stdin/stderr 用 `DuplicateHandle` 可继承副本）+ `ReadFile` 至 EOF + `WaitForSingleObject` + `GetExitCodeProcess` 实现 `exec` 返回 stdout/退出码（语义与限制见 §10.3/§10.5）。
- FFI（W4）：`LoadLibraryW`/`GetProcAddress` 替代 ELF DSO 校验；`extern "C"` 按 Win64 ABI；`--link` 解析 `.dll`/导入库名称；回调生成 Win64→H ABI 适配器。
- 图形/音频（W5）：见 [CROSS_PLATFORM.md](CROSS_PLATFORM.md) §5.3（User32/GDI32 DIB + WinMM waveOut；WndProc 为 Win64 回调）。

## 4. 目标差异与测试策略

- **纯语言夹具**：`tests/x64/*.hy` 在 Windows 上应输出与 Linux 一致（argv 数量/内容、panic 文本、退出码一致）；用 `remote_run.py --platform windows --target x86_64-windows --suite x64` 在真实 Windows 运行；必要时用 `.win.out/.win.exit/.win.err` 覆盖（须记录理由）。
- **平台内建夹具**（路径/环境/进程/时间/网络/文件权限）：Windows 语义不同的用 `.win.*` 覆盖或单独 `tests/windows/` 夹具；不弱化 Linux golden。
- **结构验证**（已实现）：`tests/windows/run_windows_tests.py` 在 Linux 本地构建全部 25 个 `tests/windows/*.hy` 夹具（其中 3 个 test-mode 夹具用 `--test-mode` 构建），独立解析 PE：头/节/导入目录/ILT/IAT/Hint-Name/KERNEL32 33 个 + SHELL32 1 个导入（2 个 DLL 描述符 + 终止符；IAT 8*(34+2)=288 字节）/`FF 25 rel32` 桩与 IAT 目标/`h_entry` 指令序列与 ExitProcess 调用/无重定位与非 ASLR/段大小；并检查 CLI（`--target` 别名、默认 `.exe`、Linux ELF 不变、`run`/`test` 诊断、W1 内建构建成功、W2 spawn/channel/test-mode 构建成功、sync 与 W3 tcp 与 FFI 的清晰拒绝、未知目标诊断），再编译运行 `tests/tools/x64_pe_test.cpp`（`buildPe64` 单测，含 Abs64+DIR64、未对齐拒绝、RIP 相对 `movAbs`、重复/未定义 import 等；元数据加固后 60 项）。`--host win` 额外用 `remote_run.py` 在真实 Windows 上跑全部夹具（含 196608 字节单次写出的大输出，经 `--expect-out-file` 比较，以及 W1 夹具的 `.args`/`.in` 传输，test-mode 夹具经 `.flags` 传 `--test-mode`）。
- **真实运行在 `win` 上做（Windows 11）**：`remote_run.py --host win --target x86_64-windows --platform windows --fixture tests/windows/hello.hy` 等；`--suite x64` 可跑 `tests/x64/*.hy` 中在 Windows 目标可构建的全部 152 个夹具（W1 后包含 `args`/`clock_epoch`/`io`/`runtime_io_edges`/`sys_builtins`；后两者有 `.win.out` 覆盖，见 §10.4；W2 后新增 `bounded_channel_*`/`channel*`/`thread*`/`threads*`/`unbounded_channel_try_send`/`dyn_trait_containers`/`iterator_early_exit` 等 20 个）；其余 60 个夹具依赖同步原语/原子/裸指针/TCP/FFI，仍按设计给出清晰的 `x86_64-windows target` 诊断。**注意**：主机上的 360 Safe 会把部分新构建的未签名 EXE 判为病毒并拦截/隔离（现象见 §7.3），测试前需与用户协调把远程测试目录（`%TEMP%/hydrogen-remote` 或 `HYDROGEN_REMOTE_DIR`）加入白名单；不要关闭或绕过安全软件，也不要在报毒期间反复执行新 EXE。
- **真实 Windows 验证**：`win` 主机（OpenSSH + PowerShell 5.1）；`remote_run.py --transport-test --exe ... --expect-exit/--expect-out` 可用于任意 PE 冒烟；`pe64_run_smoke` 已实测导入/退出码。
- **非目标**：Windows ARM64（1.x）、DLL 导出、SEH/C++ 异常、`.pdata` 展开（调试/回溯 L1 可选）、MSVC CRT/libc 依赖、图形驱动/GPU；不依赖 Wine。

## 5. 实施顺序与验收

| 阶段 | 内容 | 验收（真机） |
|---|---|---|
| **W0**（已完成，见 §7） | target 接入；`buildPe64`；`h_entry`；Windows 版 `h_rt_write`/`h_rt_exit`/`h_rt_alloc`（+ 复用 panic）；最小 imports（ExitProcess/WriteFile/GetStdHandle/VirtualAlloc） | 真机：hello stdout 正确、退出码 0；panic 退出 101 且 stderr `panic: boom`；assert/exit/eprintln/UTF-8/空输出/纯语言运行时/大输出通过；PE 结构测试（本地）；ARM64 364 / golden 237 / x64 130 / corpus 145 回归不变 |
| **W1**（已完成，见 §10） | args（CommandLineToArgvW+UTF-8）、stdin、env、文件、时间、exec、W2 诊断保持 | 真机：`tests/windows/` 16 golden 夹具 + 196 KiB 大输出通过（含 args/env/stdin/files/time/clock/exec）；`remote_run.py --suite x64` 的 132 个可构建夹具全绿；`.win.*` 覆盖记录见 §10.4 |
| **W2**（已完成，见 §11） | 线程（CreateThread + TLS 线程身份）、`spawn`/`JoinHandle`、`Channel<T>`（无界/有界/try/close）、worker panic 捕获、test 模式（`--test-mode`）；同步原语仍拒绝 | 真机：`tests/windows/` 25 夹具（含 5 个 W2 线程/Channel/panic + 3 个 test-mode）+ 大输出通过；`remote_run.py --suite x64` 的 152 个可构建夹具全绿；`tests/x64/run_x64_tests.py` 的 Windows W2 构建/拒绝检查通过；stability 44/0 |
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

---

## 10. W1 实施结果（2026-12-20）

### 10.1 提交与文件

分支 `feat/win-w1`（基线 `main` `3b1ac31`；未 push）：

- `src/x64_runtime.cpp`：新增 `emitX64WinIoRuntime()`（Windows W1 运行时入口）及 5 个分组发射器（`emitX64WinUtf16Helpers`/`emitX64WinArgsRuntime`/`emitX64WinFileEnvRuntime`/`emitX64WinTimeRuntime`/`emitX64WinExecRuntime`，拆分以避免单个超大函数拖慢 sanitizer/调试构建；拆分前后生成物逐字节相同）与 `h_rt_win_*` 内部辅助（UTF-8↔UTF-16、命令行引用、可继承句柄复制）；`emitX64IoRuntime(a, target)` 先发射与平台无关的 `h_rt_realloc`/`h_rt_io_make_block`/`_make_err1`/`_make_err2`/`_err_num`/`_to_cstr`，Windows 分支转调 `emitX64WinIoRuntime` 后返回（Linux 的数据串与系统调用实现照旧）；共享 `h_rt_build_args` 在 Windows 上先调用 `h_rt_win_init_args`。
- `src/x64_codegen.cpp`：移除 `args`/`env`/`read_line`/`read_file`/`write_file`/`now_ms`/`monotonic_ms`/`sleep_ms`/`exec`/`clock` 的 Windows 拒绝分支；Windows 导入表扩展为 KERNEL32 24 个函数 + SHELL32 `CommandLineToArgvW`（仍无 CRT/TEB/GS 依赖，入口与 PE 结构不变）。
- `src/x64_runtime.hpp`：更新运行时文档注释（W0+W1 边界、共享辅助、线程/网络仍仅 Linux）。
- `tests/windows/`：新增 7 个 W1 夹具及数据（`args.hy/.args/.out`、`env.hy/.out`、`stdin.hy/.in/.out`、`files.hy/.out`、`time.hy/.out`、`clock.hy/.out`、`exec.hy/.in/.out/.err`）；`run_windows_tests.py` 的导入表/结构断言更新为 KERNEL32+SHELL32、CLI 检查改为 W1 内建构建成功 + W2/W3/FFI/test 清晰拒绝。
- `tests/x64/runtime_io_edges.win.out`、`tests/x64/sys_builtins.win.out`、`tests/run/sys_builtins.win.out`：Windows 无 `/bin/sh`、`/bin/true`、`/bin/false` 与 `echo` 内建，`exec` 无法启动统一映射为退出码 127；其余行与 Linux 一致。
- `tests/tools/remote_run.py`：Windows 运行脚本额外设置 `HYDROGEN_TEST_UNICODE='héllo 世界'`（脚本以 UTF-8-BOM 写出，PowerShell 5.1 正确解码）以验证 UTF-16→UTF-8 环境变量；文档说明 `.args`/`.in`/环境变量约定。
- `docs/WINDOWS_BACKEND.md`：本节与 §1–§5 状态更新；README/SPEC/CHANGELOG 的同步建议见 §10.6。

### 10.2 导入表

`buildPe64("h_entry", imports, options)` 现在带 2 个 DLL 描述符 + 终止符（`.idata` 目录大小 60 字节；IAT `8*(25+2)=216` 字节），所有 Windows PE 共用固定导入表（与 W0 相同的静态导入方式、无延迟加载）：

| DLL | 函数 | 用途 |
|---|---|---|
| KERNEL32.dll | ExitProcess, WriteFile, GetStdHandle, VirtualAlloc | W0：退出 / 写 / 入口 / 堆 |
| KERNEL32.dll | ReadFile, CreateFileW, CloseHandle, GetFileAttributesW | W1：stdin / 文件 / 管道 / exec 句柄 |
| KERNEL32.dll | GetCommandLineW, LocalFree, WideCharToMultiByte, MultiByteToWideChar | W1：args + UTF-8↔UTF-16 |
| KERNEL32.dll | GetEnvironmentVariableW | W1：env |
| KERNEL32.dll | GetSystemTimeAsFileTime, QueryPerformanceCounter, QueryPerformanceFrequency, Sleep | W1：时间 |
| KERNEL32.dll | CreateProcessW, CreatePipe, SetHandleInformation, DuplicateHandle, GetCurrentProcess, WaitForSingleObject, GetExitCodeProcess | W1：exec |
| SHELL32.dll | CommandLineToArgvW | W1：args |

PE 结构保持：`.text/.data/.idata/.rsrc`、无重定位/非 ASLR、入口 `h_entry` 序列不变（`and rsp,-16; call h_main; sub rsp,0x20; mov ecx,eax; call __imp_ExitProcess; ud2`）。`tests/tools/x64_pe_test.cpp` 60 项单测继续通过。

### 10.3 运行时语义（与 Linux 对齐点）

- **ABI**：H→H 调用仍走 H 约定（RDI/RSI/RDX/RCX/R8/R9，RAX 返回，RBX/RBP/R12-R15 保持）；只有 `__imp_*` 调用走 Win64（RCX/RDX/R8/R9、32B shadow、`[rsp+0x20...]` 传第 5+ 参数、call 前 RSP%16==0）。W1 各函数用 `push rbp; mov rbp,rsp; sub rsp, 16 的倍数`（0x30–0x1C0，按最大 API 参数数留出 shadow+outgoing 区）；跨 API 调用的值放在 RBP 栈槽，返回前恢复。返回 32 位 BOOL/DWORD 的 API 结果一律 `mov32` 零扩展后再测试；句柄按 64 位比较 `INVALID_HANDLE_VALUE (-1)`。
- **args()**：`h_rt_win_init_args` 惰性（全局 `h_win_args_ready`，仅首次 `args()` 触发）调用 `GetCommandLineW` / shell32 `CommandLineToArgvW`（`&argc`）/ `LocalFree`；每个宽参数用 16-bit 扫描取长度后经 `WideCharToMultiByte(CP_UTF8, 0, ...)` 转为 NUL 结尾的 UTF-8 字节（`h_rt_alloc`，含空参数 = 1 字节 NUL），组成 `char*[]` 写入 `h_argc`/`h_argv`；共享 `h_rt_build_args` 再转成 `Array<String>`（与 Linux 完全相同的循环）。`CommandLineToArgvW` 失败时 `h_argc=0`（`args()` 返回空数组）。实机夹具覆盖：含空格参数（`hello world`）、空参数、内嵌引号（`say "hi"`）、结尾反斜杠+空格参数（`trail space\`）、反斜杠+引号参数（`back\"quote`）、反斜杠路径、Unicode 与 BMP 外 emoji（🚀）；与 `remote_run.py` 的 MS C 运行时引用规则一致。
- **stdin/read_line**：`GetStdHandle(STD_INPUT_HANDLE=-10)` + `ReadFile` 逐字节循环；`\n` 结束且不包含 `\n`；EOF 时若有累计字节返回 `Some(partial)`，否则 `None`；`\r` 不剥离；读取错误返回 `None`（同 Linux 非 EINTR 错误路径）。实机覆盖多行、空行、Unicode、末尾无换行、EOF 后重复调用返回 None。
- **env**：名称 UTF-8→UTF-16（`h_rt_win_hstr_to_wide`），`GetEnvironmentVariableW(name, NULL, 0)` 取所需宽度（含 NUL）再读取；`WideCharToMultiByte(CP_UTF8)` → H String。缺失→`None`；存在但为空（第二次调用返回 0 且所需长度==1）→`Some("")`；变量名按 Win32 规则大小写不敏感。实机覆盖 `HYDROGEN_TEST_ENV=Some(yes)`、`HYDROGEN_TEST_UNICODE=Some(héllo 世界)`、不存在变量→None、`PATH` 存在。
- **文件**：H String 路径 UTF-8→UTF-16（`MultiByteToWideChar(CP_UTF8, 0)`；空串→2 字节 NUL 缓冲；长度 >INT_MAX 或转换失败按无法打开处理）。`read_file`：先 `GetFileAttributesW`（`INVALID_FILE_ATTRIBUTES` → `Err("cannot open file: <path>")`；`FILE_ATTRIBUTE_DIRECTORY` → `Ok("")`，对齐 Linux `read→EISDIR` 特判），`CreateFileW(GENERIC_READ, FILE_SHARE_READ|WRITE|DELETE, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL)`，`ReadFile` 从 4096 字节起倍增缓冲（`h_rt_realloc`）直到 0 字节/失败，`CloseHandle`，`h_rt_str_from_buf` 构造字符串（保留嵌入 NUL 字节）→ `Ok`；读取失败 → `Err("failed to read file: <path>")`。`write_file`：`CreateFileW(GENERIC_WRITE, FILE_SHARE_READ|WRITE|DELETE, CREATE_ALWAYS（截断）, FILE_ATTRIBUTE_NORMAL)`，`WriteFile` 循环到全部写完（失败/无进展 → 关闭并 `Err("failed to write file: <path>")`），`CloseHandle` 失败同样按写入错误，成功 `Ok(())`。错误文本与 Linux 逐字一致；实机覆盖 UTF-8 内容、截断覆盖、`a\x00b\xff` 4 字节二进制往返、空文件、目录读取 `Ok()`、目录写入错误文本、缺失文件错误文本。
- **时间**：`now_ms` = `GetSystemTimeAsFileTime` 的 100ns 自 1601-01-01 UTC 计数，减 `116444736000000000` 后无符号 `/10000`；`monotonic_ms` = `QueryPerformanceCounter`×1000/`QueryPerformanceFrequency`（首次调用缓存 QPF；用 `q*1000/f + (r*1000)/f` 整数拆分避免 `qpc*1000` 溢出）；`clock()` 用同一 QPC 转 ns（`q*1e9/f + (r*1e9)/f`，QPF 典型 1e7 时余数×1e9 不溢出），首次调用记录 `h_win_clock_start_ns` 并返回 0.0，之后 `(ns-epoch)/1e9`（与 Linux/ARM64 同一"自首次调用起"语义）；`sleep_ms`：`ms<=0` 立即返回 0，否则 `Sleep((DWORD)ms)`。实机覆盖 now_ms 为 Unix 毫秒且不减、sleep(30) 后单调差 ≥25、sleep(0)/(-5) 立即返回、clock 首次 <2s 且单调、25ms 后差在 [0.01, 30)。
- **exec**：`h_rt_win_build_cmdline` 将 cmd 与每个 arg 先 UTF-8→UTF-16，按 MS C 运行时规则引用（空串或含空格/TAB/LF/VT/`"` 时加引号；`"` 前反斜杠翻倍；结尾反斜杠翻倍）拼成 UTF-16 NUL 结尾命令行（`h_rt_alloc` 堆）。`CreatePipe`（`SECURITY_ATTRIBUTES.bInheritHandle=TRUE`）建 stdout 管道；`SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0)` 防止子进程继承读端；`DuplicateHandle(GetCurrentProcess(), stdHandle, GetCurrentProcess(), &dup, 0, TRUE, DUPLICATE_SAME_ACCESS)` 把父进程 stdin/stderr 复制为可继承句柄（`GetStdHandle(-10/-12)` 无效时传 NULL）；`STARTUPINFOW{cb=104, dwFlags=STARTF_USESTDHANDLES, hStdInput=dupIn, hStdOutput=hWrite, hStdError=dupErr}` 与 `PROCESS_INFORMATION` 清零；`CreateProcessW(NULL, cmdline, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)`（命令行缓冲可写、UTF-16）。成功后关闭写端、stdin/stderr 副本与 hThread；`ReadFile` 循环（4096 起、倍增 `h_rt_realloc`）到 EOF/管道断开；关闭读端；`WaitForSingleObject(hProcess, INFINITE)`；`GetExitCodeProcess`（退出码槽先清零）；关闭进程句柄。退出码 0 → `Ok(stdout)`；非 0 → `Err("command failed with exit code <退出码>")`（32 位无符号十进制，`h_rt_io_err_num`）；`CreateProcessW` 失败（找不到/不可执行/路径为目录等）→ `Err("command failed with exit code 127")`（对齐 Linux 候选搜索失败）；`CreatePipe` 失败 → `Err("pipe: failed")`；命令行构造失败 → 127；失败路径关闭已创建的管道/副本句柄。实机覆盖：`cmd /c "echo hello hydrogen"`、`cmd /c "echo a b c"`、退出码 3/0、缺失命令→127、`exec(".", [])`→127、stdout/stderr 分流（子进程 stderr 继承到父 stderr，stdout 仅捕获）、子进程继承父 stdin（`findstr .*` 读取 `exec.in`）、500 行输出（超过管道缓冲，验证读取循环与缓冲增长）。

### 10.4 验证结果

本地（ARM64 Linux 主机；`make clean && make -j4` **0 警告**）：

- `python3 tests/run_tests.py`：**574 passed, 0 failed**。
- `python3 tests/native_diff.py --write-report`：**370/370 passed, 0 failed**（报告仅时间/哈希 churn，已恢复原文件）。
- `python3 tests/x64/run_x64_tests.py`：**251 passed, 0 failed**（运行时拆分前；Linux ELF 路径、FFI、CLI 不受影响）。之后两次复跑为 **250 passed, 1 failed**，唯一失败 `x64/tcp_bulk.hy` 是 `tcp_listen(39320)` 绑定冲突：本机 DSH Web 进程（node，pid 43160）监听 `127.0.0.1:39320`，用未修改的 `main` 工作树二进制运行同一夹具同样报 `listen err bind: Address already in use`；本例不含 tcp 代码改动，与本次 W1 无关。`tcp_bulk.hy` 在该端口空闲时恢复通过。
- `python3 tests/x64_corpus_audit.py`：**total=189 matched=182 unsupported=7 failures=0**。
- `python3 tests/stability_smoke.py`：**44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过。
- `make test-pe64`：**C++ 1082 checks + 10 fixtures / 3802 Python checks，0 failures**；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py`：**ALL CHECKS PASSED**；`python3 tests/x64_large_frame_diff.py`：**cases=20 failures=0**。
- `python3 tests/tools/remote_run_selftest.py`：**20 passed, 0 failed**；带 `--windows-host win --windows-remote-dir F:/H/hydrogen-remote`：**22 passed, 0 failed**。
- `python3 tests/windows/run_windows_tests.py`（仅本地）：**289 passed, 0 failed**（17 个夹具 × 16 项构建/PE 结构/校验和/资源检查 = 272 + 15 项 CLI/诊断 + `x64_pe_test` 2 项）。
- `bash tests/run_sanitizers.sh`：ASan/UBSan 构建的 `hydrogen_asan` 前端扫描、native 后端构建扫描、native 程序流水线全部通过；x64 步骤 **250 passed, 1 failed**，唯一失败同样是被外部进程占用端口 39320 的 `x64/tcp_bulk.hy`（其余 250 项在 sanitized 编译器下全绿）。该脚本会因这一既有环境冲突以非零退出；待端口释放后复跑即可全绿。

真实 Windows（主机 `win`，运行目录 `F:/H/hydrogen-remote`，360 信任区，无新 HIPS 事件）：

- `python3 tests/tools/remote_run.py --host win --target x86_64-windows --platform windows --remote-dir F:/H/hydrogen-remote`（16 个 golden `tests/windows` 夹具）：**16 passed, 0 failed, 0 skipped**（hello/panic/assert/exit_code/eprintln/utf8/empty/pure/json/args/env/stdin/files/time/clock/exec；`large.hy` 由下一项的 `--expect-out-file` 检查覆盖）。
- `python3 tests/windows/run_windows_tests.py --host win --remote-dir F:/H/hydrogen-remote`：**424 passed, 0 failed**（本地 422 + `windows/fixtures` 16 golden 夹具 + `windows/large-196kib` 196608 字节输出）。
- `python3 tests/tools/remote_run.py --host win --target x86_64-windows --platform windows --remote-dir F:/H/hydrogen-remote --suite x64 --filter <132 个 Windows 可构建夹具>`：**132 passed, 0 failed, 0 skipped**（127 个 W0 纯语言夹具 + W1 解锁的 `args`/`clock_epoch`/`io`/`runtime_io_edges`/`sys_builtins`）。
- `python3 tests/tools/remote_run.py --host win --target x86_64-windows --platform windows --remote-dir F:/H/hydrogen-remote --suite run --filter '^run/(io|sys_builtins)\.hy$'`：**2 passed, 0 failed, 0 skipped**（`io.hy` 使用 `.args`/`.in` 与 `HYDROGEN_TEST_ENV`；`sys_builtins.hy` 使用 `.win.out`）。
- 失败/重试：无（本轮真实 Windows 运行期间未出现 360 拦截或 `Start-Process` 瞬时错误）。

### 10.5 限制与偏差（诚实清单）

- **控制台代码页**：输出重定向到文件/管道按字节原样（W0 已文档化）；交互控制台 `WriteFile` 按控制台输出代码页解释字节，非 ASCII UTF-8 可能显示为乱码。`read_line` 从交互控制台读入的是控制台输入代码页的字节（如 CP936/CP437），不会自动转成 UTF-8；重定向 stdin（文件/管道）按原字节读取，测试夹具因此使用 UTF-8/LF 字节。`read_line` 只按 `\n` 分行且保留 `\r`：CRLF 重定向文本会返回带 `\r` 的行（与 Linux 字节语义一致），交互控制台回车产生 `\r\n` 时也会保留 `\r`。
- **路径**：所有路径先转 UTF-16 再交给 Win32；非法 UTF-8 或长度 >INT_MAX 的路径按 `cannot open file: ...` / `cannot open file for writing: ...` 报错（Linux 可携带任意字节路径）。Win32 路径语义保留：`/` 与 `\` 都可用、相对路径基于进程 cwd、大小写不敏感、保留设备名/结尾点或空格/长路径前缀（`\\?\`）等按系统规则；不模拟 Linux 路径语义。
- **env**：变量名大小写不敏感（Win32），Linux 为大小写敏感；值由 `WideCharToMultiByte(CP_UTF8)` 转换（非法 UTF-16 代理项替换为 U+FFFD）。
- **args**：`CommandLineToArgvW` 的引用规则与 MS C 运行时整体一致（已测试上述组合），对极端畸形引号序列可能与 CRT/`windows_quote_arg` 有差异；argv[0] 是 Windows 命令行解析结果（通常为可执行路径/名字）。`args()` 首次调用后才捕获命令行（惰性；`GetCommandLineW` 返回值在进程生命周期内有效）。
- **exec**：
  - 无 `/bin/sh`、无 ENOEXEC shell 回退、无 `echo`/`/bin/true`/`/bin/false` 等 POSIX 工具/内建；shell 内建需经 `cmd /c ...`（`cmd.exe` 输出 CRLF，需 `.trim()`/替换 `\r`）。`.bat`/`.cmd` 只有在 `CreateProcessW` 直接接受时才能启动，否则需 `cmd /c`。
  - `CreateProcessW(NULL, cmdline, ...)` 的模块搜索顺序是 Windows 规则（应用目录、当前目录、System32、Windows 目录、PATH），不同于 Linux `execvp` 仅按 `PATH`（且不含 `/` 的命令不在当前目录搜索）；因此 `exec("cmd", ...)` 可直接解析 `cmd`。
  - 退出码为 32 位无符号 Windows 退出码（如 0xC0000005 打印为 3221225477）；没有 signal 文本（Linux 的 `command failed with signal N` 在 Windows 不出现）。无法启动（找不到、不可执行、路径为目录等）统一映射为 `command failed with exit code 127` 以对齐 Linux 候选搜索失败；`CreatePipe` 失败报 `pipe: failed`（Linux 为 `pipe: <strerror>`）。
  - 子进程 stderr/stdin 通过复制可继承句柄继承父进程当前标准句柄；若父进程标准句柄本身无效/不可用，子进程对应句柄可能为 NULL（Linux 下同样继承父 fd）。当前运行时单线程（W2 之前），未处理多线程同时 `CreateProcessW` 的句柄继承竞争。
  - 不支持设置子进程环境/工作目录（`lpEnvironment=NULL`/`lpCurrentDirectory=NULL`，继承父进程），与 Linux `exec`（无 env/cwd 参数）一致。
- **时间**：`now_ms` 用 `GetSystemTimeAsFileTime`（精度取决于系统定时器，通常 1–15.6ms；epoch 正确）；`monotonic_ms`/`clock` 依赖 `QueryPerformanceCounter`（QPF 通常 1e7；`rem*1e9` 仅在 QPF > ~1.8e10 时才可能溢出，实际硬件不会）；`sleep_ms` 把毫秒截断为 `DWORD`（>2^32-1 ms 会回绕，Linux `nanosleep` 支持完整 64 位）；`Sleep` 在系统休眠/挂起时的行为由 OS 定义；`clock()` 纪元是第一次调用时刻（与 Linux/ARM64 实现一致，而非进程创建时刻；SPEC 文字描述为"进程启动后"）。
- **堆/内存**：W1 未新增堆上限特性；沿用 W0 的 VirtualAlloc bump / 16 字节头 / `kAllocSizeLimit` / OOM panic `out of memory` 行为，不 `free`（与 Linux bump 一致）；`h_rt_realloc` 复制到新块、旧块不回收。
- **W2/W3/W4 仍未实现**：`spawn`/线程/Channel/JoinHandle/同步原语（`Mutex`/`RwLock`/`Condvar`/`Once`）/原子/裸指针/布局/volatile、`test` 模式、Winsock TCP/DNS/IPv6、FFI/`extern "C"` 仍以清晰 `x86_64-windows target` 诊断拒绝且不写二进制（本轮 CLI 检查验证了 spawn/JoinHandle、channel/Channel、tcp、test mode、FFI 的拒绝路径；`tests/x64` 其余 80 个夹具因此仍不可在 Windows 构建）。W2/W3 接入时可复用本节的 Win64 框架约定（32B shadow、RBP 栈帧、RDI/RSI 跨 API 保持）。
- **无 ASLR/重定位**：沿用 W0 的 RIP 相对 `movAbs`；H 生成物 `.reloc` 仍为空。`CommandLineToArgvW` 来自 SHELL32.dll，PE 加载器在真实 Windows 11 上正常解析（本轮 132 个 x64 夹具 + 16 golden 夹具的真机运行均已验证）。

### 10.6 文档同步建议（lead 合并时）

- `README.md`：把 x86-64 Windows 状态从 "W0（W1–W5 推进中）" 更新为 "W0+W1"；特性列表补充 args/stdin/env/文件/时间/exec；计数更新（`tests/windows` 本地 289 / 含真机 291；`tests/x64` 真机 132/132；17 个夹具 = 16 golden + 196 KiB）；注明 W2–W5 待做与 POSIX 进程夹具的 `.win.out` 覆盖。
- `docs/CHANGELOG.md`：新增 Windows W1 条目（功能、导入表 KERNEL32 24 + SHELL32 1、测试计数、真机结果、限制摘要）。
- `docs/SPEC.md`：§9 内建语义无需修改（Windows 与既有语义一致；平台差异见本文 §10.5）。
- `docs/X64_BACKEND.md`：可加一句 Windows W1 交叉引用到本文 §10。

---

## 11. W2 实施结果（2026-12-20）

### 11.1 提交与文件

分支 `feat/win-w2`（基线 `main` `5ae9141`；未 push）：

- `src/x64_runtime.cpp`：
  - 新增 `emitX64WinThreadRuntime()`（KERNEL32 Win64 ABI）：`h_rt_thread__lock`/`h_rt_thread__unlock`（`AcquireSRWLockExclusive`/`ReleaseSRWLockExclusive`）、`h_rt_thread_spawn`（`CreateThread`）、`h_win_thread_entry`（Win64 线程过程）、`h_rt_thread_join_capture`/`h_rt_thread_join`（`WaitForSingleObject` + `xchg` 认领 error）、`h_rt_channel_new`/`_new_cap`/`_send`/`_try_send`/`_recv`/`_try_recv`/`_close`/`_is_closed`/`_is_empty`/`_len`（零初始化 SRWLOCK + CONDITION_VARIABLE）。
  - Windows `h_rt_panic` 改为线程感知（TLS 线程身份，见 §11.3）。
  - `emitX64WinAlloc` 加 `h_rt__alloc_lock` SRW 锁；`h_rt__alloc_lock` 全局对 Linux/Windows 都发射；`emitX64Runtime` 按目标发射 `emitX64ThreadRuntime`（Linux）或 `emitX64WinThreadRuntime`（Windows）。
  - 修复 `h_rt_alloc` 调用 Win32 API 的栈帧对齐（`sub rsp,0x20`；见 §11.4/§11.5 的并发崩溃定位记录）。
- `src/x64_codegen.cpp`：移除 Windows 的 `spawn`/`channel`/`Channel` 方法/`JoinHandle` 方法/test 模式拒绝（类型检查中 Channel/JoinHandle 的 Windows 拒绝一并移除）；导入表新增 9 个 KERNEL32 项（§11.2）；sync 原语、原子/裸指针/布局、TCP（W3）、FFI（W4）拒绝保持不变。
- `src/main.cpp`：新增 `hydrogen build --test-mode`（以及 `run`/`test` 接受该标志）生成 test-block 运行器；`hydrogen test --target=x86_64-windows` 的非 Windows 主机诊断改为提示用 `--test-mode` 构建；帮助文本更新到 W2 状态。
- `src/x64_runtime.hpp`：运行时注释更新（W2 Windows 线程运行时、布局、锁/条件变量、TLS）。
- `tests/windows/`：新增 8 个夹具：`threads`、`channel`、`bounded_blocking`、`worker_panic`、`channel_closed_panic`（线程/Channel/有界阻塞/worker panic/关闭 panic）与 `testmode_pass`/`testmode_mixed`/`testmode_empty`（各带 `.flags` = `--test-mode`）；`run_windows_tests.py` 更新导入表为 KERNEL32 33 + SHELL32 1、CLI 检查改为 W2 构建成功 + `--test-mode` 构建 + sync 拒绝、test-mode 夹具检查 `.data` 运行器字符串，真机 `remote_run.py` 调用自动读取 `.flags`。
- `tests/x64/run_x64_tests.py`：新增 `test_windows_w2_builds`（`thread_handle`/`channel_basic`/`thread_panic_join`/`bounded_channel_multi`/`test_blocks/core --test-mode` 的 Windows PE 构建 + sync 拒绝检查，共 6 项）；FFI/systems 拒绝检查保持不变。
- `docs/WINDOWS_BACKEND.md`：本节与 §1–§5 状态更新；README/SPEC/CHANGELOG 的同步建议见 §11.6。

### 11.2 导入表

`buildPe64("h_entry", imports, options)` 仍带 2 个 DLL 描述符 + 终止符（`.idata` 目录大小 60 字节）；IAT `8*(34+2)=288` 字节；PE 结构 `.text/.data/.idata/.rsrc`、无重定位/非 ASLR、`h_entry` 序列与 `tests/tools/x64_pe_test.cpp` 1082 项单测均不变。W2 新增 KERNEL32 导入 9 个：

| DLL | 函数 | 用途 |
|---|---|---|
| KERNEL32.dll | CreateThread, ExitThread | W2：`spawn` 创建 worker / worker 正常结束与 panic 结束（`WaitForSingleObject` 沿用 W1 的 `exec` 导入） |
| KERNEL32.dll | TlsAlloc, TlsSetValue, TlsGetValue | W2：线程身份（worker 的 `ThreadState*`；主线程不设置） |
| KERNEL32.dll | AcquireSRWLockExclusive, ReleaseSRWLockExclusive | W2：分配器锁与 Channel 锁（零初始化 SRWLOCK） |
| KERNEL32.dll | WakeAllConditionVariable, SleepConditionVariableSRW | W2：Channel 阻塞/唤醒（零初始化 CONDITION_VARIABLE） |

W0/W1 的 24 个 KERNEL32 + SHELL32 `CommandLineToArgvW` 保持不变，合计 KERNEL32 33 个 + SHELL32 1 个。

### 11.3 运行时语义（与 Linux 对齐点）

- **线程（`spawn`）**：`h_rt_thread_spawn(closure)` 分配 64 字节 `ThreadState`（清零、closure 存入偏移 0），在 `h_win_tls_lock`（SRW）下惰性 `TlsAlloc` 全局 TLS 索引，再调用 `CreateThread(NULL, 1 MiB, h_win_thread_entry, state, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL)`。worker 栈为 **1 MiB 预留、按需提交**，与 Linux/ARM64 的 1 MiB 线程栈对齐（PE 主线程栈仍为 W0 的 8 MiB 预留）；`CreateThread` 失败或 `TlsAlloc` 失败都以 `failed to create thread` panic（Linux 对应 `clone` 失败文本）。`h_win_thread_entry` 先把 `state` 写入 TLS，再以 H ABI 调用闭包（`R10 = closure+8`、RDI/RSI/RDX/RCX/R8/R9/R11=0、XMM0–7=0，与 Linux spawn 相同），正常返回后置 `done=1` 并 `ExitThread(0)`。
- **TLS / 线程身份**：进程级单个 TLS 索引（`h_win_tls_index` 初值 `TLS_OUT_OF_INDEXES` 为未分配哨兵，首次 spawn 在 `h_win_tls_lock` 下分配，进程生命周期内不 `TlsFree`）。worker 在 `h_win_thread_entry` 中 `TlsSetValue(index, state)`；主线程从不设置，`TlsGetValue` 返回 NULL——等价于 Linux 主线程 FS base==0。`h_rt_panic` 读 `h_win_tls_index` + `TlsGetValue`：主线程 → `panic: <msg>\n` 到 stderr + `ExitProcess(101)`；worker → 把消息数据指针存入 `state->error`、`state->done=1`、`ExitThread(0)`（不取锁、不分配、不打印）；join 时在主线程/join 调用者线程重抛。H 目前没有用户可见的线程局部变量/`thread_local` 语法，W2 的 TLS 仅用于运行时线程身份（与未来的 FFI 桥）。
- **`JoinHandle`**：H 的 `JoinHandle` 只有 `join()`（`is_closed` 是 `Channel` 的方法；Linux/ARM64 后端也只有 `join`）。`h_rt_thread_join_capture` 轮询 `done`，为 0 时 `WaitForSingleObject(thread_handle, INFINITE)`；`done=1` 后用 `xchg` 认领并清空 `error`，因此重复 join 返回 0、并发 joiner 只有一个观察到 panic（与 Linux 相同）。`join()` 对非 0 error 以 `jmp h_rt_panic` 重抛（消息/退出码与 Linux 逐字一致；`thread_panic_join` 验证）。worker 退出码恒为 0（panic 由 error 字段传递，Linux worker 的 `exit(60)` 也是 0）。ThreadState 与线程 HANDLE 在进程生命周期内保留、不 `CloseHandle`（Linux 的线程栈/ThreadState 也不回收）。
- **分配器**：`h_rt_alloc` 在 Windows 上由 `h_rt__alloc_lock`（零初始化 SRWLOCK）保护整个 bump/扩展序列；OOM 路径先解锁再 panic（worker OOM 不会把分配器锁死）；`h_rt_realloc` 经 `h_rt_alloc` 同样安全。LIFO/块头/16 字节对齐/`kAllocSizeLimit`/`panic: out of memory` 与 W0/Linux 相同。
- **Channel<T>**：56 字节布局与 Linux/ARM64 完全一致（lock 0 / head 8 / tail 16 / closed 24 / seq 32 / cap 40 / count 48）。Windows 把 lock 解释为零初始化 **SRWLOCK**（`SRWLOCK_INIT` = 0）、seq 解释为零初始化 **CONDITION_VARIABLE**（`CONDITION_VARIABLE_INIT` = 0）；FIFO 链表、`count`/`cap`、关闭标志、返回值语义相同。`send`/`recv` 在满/空时 `SleepConditionVariableSRW(cv, lock, INFINITE, 0)`（原子释放锁并睡眠，返回时重新持有）；每次 enqueue/dequeue/close 后 `WakeAllConditionVariable`（对应 Linux `FUTEX_WAKE` INT_MAX）；有界 channel 的 `recv` 仅在有界时唤醒（可能阻塞的发送者），与 Linux 相同。`try_send` 关闭时 panic `send() on a closed channel`、满时返回 false；`send` 关闭时 panic；`recv` 关闭且空时 panic `recv() on a closed empty channel`；`try_recv` 关闭且空返回 `None`；`channel(0)`/负容量 panic `channel capacity must be positive`；元素在锁外经 `clone_fn` 深拷贝（聚合值语义）。所有 panic 文本、退出码与 Linux x64/ARM64 逐字一致。
- **`hydrogen build --test-mode`**：生成 test-block 运行器 PE：每个 `test` 块编译为 `h_test_<n>`，运行器为每个测试 `spawn` 一个 worker 并用 `join_capture` 等待；worker panic（`assert(false)`/`panic("msg")`）被捕获为 `test <name> ... FAILED: <msg>`（stderr）并继续后续测试；通过测试输出 `test <name> ... ok`（stdout）；最后 `N passed, M failed`（stdout）并返回退出码 0/1；无测试时 `no tests found`（stdout）且 exit 0——与 Linux `hydrogen test`/native test mode 的输出格式和退出码一致。`hydrogen test --target=x86_64-windows` 在非 Windows 主机上仍不能运行 PE，给出清晰诊断并提示用 `--test-mode` 构建（见 §11.5）。
- **并发与唤醒**：SRW 锁非递归，所有路径不重入同一把锁；条件变量等待循环重查条件，允许虚假唤醒；`h_rt_write`（`WriteFile`）与分配器为线程安全；H 语言层面的共享数据竞争仍是用户责任（Windows 尚无原子/同步原语，W3+）；跨线程 stdout 输出可能按写入粒度交错（与 Linux 相同）。

### 11.4 验证结果

本地（ARM64 Linux 主机；`make clean && make -j4` **0 警告**）：

- `python3 tests/run_tests.py`：**594 passed, 0 failed**。
- `python3 tests/native_diff.py --write-report`：**385/385 passed, 0 failed**（报告仅时间/哈希 churn，已恢复）。
- `unshare -rn bash -c 'ip link set lo up 2>/dev/null; python3 tests/x64/run_x64_tests.py'`：**257 passed, 0 failed**（原 251 + 6 项 Windows W2 构建/拒绝检查；netns 用于避开宿主 39320 端口占用）。
- `python3 tests/x64_corpus_audit.py`：**total=194 matched=182 unsupported=12 failures=0**。
- `python3 tests/stability_smoke.py`：**44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过。
- `make test-pe64`：**1082 C++ checks + 10 fixtures / 3802 Python checks，0 failures**；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py`：**ALL CHECKS PASSED**；`python3 tests/x64_large_frame_diff.py`：**cases=20 failures=0**。
- `python3 tests/windows/run_windows_tests.py`（仅本地）：**422 passed, 0 failed**（25 个夹具 × 16 项构建/PE 结构/校验和/资源/导入检查 = 400 + 3 项 test-mode 运行器字符串 + 17 项 CLI/诊断 + `x64_pe_test` 2 项）。
- `bash tests/run_sanitizers.sh`：**未在本地完成**（多 agent 共享 4 核 CPU，sanitized 编译器构建过慢并被 lead 中止；由 lead 在合并后的 main 上统一运行）；本次未完成 sanitizer 验证。
- `python3 tests/tools/remote_run_selftest.py`：**20 passed, 0 failed**；带 `--windows-host win --windows-remote-dir F:/H/hydrogen-remote`：**22 passed, 0 failed**（本次未改 `remote_run.py`，仅作回归）。

真实 Windows（主机 `win`，运行目录 `F:/H/hydrogen-remote`，360 信任区，无新 HIPS 事件）：

- `python3 tests/windows/run_windows_tests.py --host win --remote-dir F:/H/hydrogen-remote`：**424 passed, 0 failed**（本地 422 + `windows/fixtures` 24 个 golden 夹具 + `windows/large-196kib` 196608 字节输出）；24 个 golden 中 3 个 test-mode 夹具（`testmode_pass`/`testmode_mixed`/`testmode_empty`）经 `.flags` 用 `--test-mode` 构建的 PE 在真机运行通过。
- `python3 tests/tools/remote_run.py --host win --target x86_64-windows --platform windows --remote-dir F:/H/hydrogen-remote --suite x64 --filter <152 个可构建夹具>`：**152 passed, 0 failed, 0 skipped**（W1 的 132 + W2 解锁的 20 个线程/Channel 夹具：`bounded_channel_*` 5、`channel*` 6、`thread_handle`/`thread_panic`/`thread_panic_join`/`threads`/`threads_shared` 5、`unbounded_channel_try_send` 1、`dyn_trait_containers`/`iterator_early_exit` 2、`dyn_trait_value_semantics` 1；其余 60 个依赖 sync/atomics/pointer/TCP/FFI 仍被清晰拒绝）。
- `python3 tests/tools/remote_run.py --host win --target x86_64-windows --platform windows --remote-dir F:/H/hydrogen-remote --suite run --strict-build --filter '^run/(bounded_channel_|thread_|threads|unbounded_channel_try_send)'`：**12 passed, 0 failed, 0 skipped**（`tests/run` 的 W2 线程/Channel 夹具）。
- 额外 test-mode 抽测：`tests/x64/test_blocks/{core,fail,panic,empty}.hy` 用 `hydrogen build --test-mode --target=x86_64-windows` 生成的 4 个 PE 在真机通过：`core` 输出 4 行 `ok` + `4 passed, 0 failed`、exit 0；`fail` 输出 `test good ... ok` + `1 passed, 1 failed`、stderr `test bad ... FAILED: assertion failed`、exit 1；`panic` 输出 `1 passed, 1 failed`、stderr `test boom ... FAILED: worker boom`、exit 1；`empty` 输出 `no tests found`、exit 0。
- 嵌套 `spawn` 抽测（worker 内 spawn + join 孙线程，经过 TLS 线程身份与 Channel）：真机通过（输出 `nested=7 8 9`）。
- 并发压力抽测（每个 8 轮，全部通过）：`bounded_channel_multi` 4 生产者×50 + 2 消费者×100（cap 2）；4 生产者/4 消费者无界 Channel；分配器压力（2/4 worker 各 3000 次数组分配）；2 worker 字符串分配；2 生产者有界 Channel；1 生产者/1 消费者有界 Channel。
- 调试记录：压力测试最初暴露 `0xC0000005`（事件日志：`ntdll.dll` 偏移 0x3bc46 命中 `RtlReleaseSRWLockExclusive`）与偶发挂起；根因是 `h_rt_alloc` 帧 `sub rsp,0x28` 使 Win32 API 调用前 RSP%16==8（Win64 要求 0），单线程快速路径不暴露、多线程争用进入慢路径时崩溃；改为 `sub rsp,0x20` 后全部压力通过。**该问题只影响 W2 新增的并发分配路径，W0/W1 单线程程序不受影响。**
- 失败/重试：无 360 拦截或 Start-Process 瞬时错误（本轮真实 Windows 运行期间）。

### 11.5 限制与偏差（诚实清单）

- **线程栈**：worker 以 `STACK_SIZE_PARAM_IS_A_RESERVATION` 预留 1 MiB、按需提交，镜像 Linux/ARM64 的 1 MiB 线程栈；PE 主线程栈保持 8 MiB 预留（W0）。worker 中深递归超过 1 MiB 会栈溢出（Linux 同样 1 MiB，不会自动增长）；未做 guard-page 溢出测试/自定义栈大小。
- **线程资源**：ThreadState、线程 HANDLE、TLS 索引均不回收（进程生命周期），无 detach/取消 API；worker 退出码恒为 0（panic 走 `state->error`）。线程 HANDLE 不 `CloseHandle`。
- **TLS**：仅运行时线程身份单槽；H 没有用户 `thread_local` 语法；`TlsFree` 未调用；`TlsSetValue` 失败被忽略（仅进程 TLS 槽耗尽等极端情况）。
- **`JoinHandle`**：只有 `join()`；H 的 `JoinHandle` 没有 `is_closed`（`is_closed` 是 `Channel` 的）；重复 join 第一次认领 error 后返回 0（与 Linux 一致）。worker 在 join 之后才真正从 OS 退出也是可能的（`done=1` 先于 `ExitThread` 发布；与 Linux 先置 done 再 `exit(60)` 一致）。
- **同步原语/原子/裸指针**：Windows 仍拒绝 `Mutex`/`RwLock`/`Condvar`/`Once`、原子/Ordering/fence、`unsafe`/裸指针/`volatile`/`layout`/`repr`（`tests/x64` 的 `sync_*`/`systems_*` 与 `tests/run` 的 `sync_*` 仍不可在 Windows 构建）；因此 H 在 Windows 上除 Channel/JoinHandle 外没有共享可变状态同步手段，共享数据竞争仍是 UB。同步原语/原子留待后续阶段（非 W2 范围）。
- **Channel 唤醒**：`WakeAllConditionVariable` 唤醒全部等待者（对应 Linux FUTEX_WAKE INT_MAX），有惊群但语义正确；`try_send`/`try_recv` 仍获取阻塞式 SRW 锁（临界区很短），非无锁实现；无缓冲 `channel()`（cap=0）是"无界"而不是会合点（与 Linux/ARM64 一致）。锁依赖零初始化等于 `SRWLOCK_INIT`/`CONDITION_VARIABLE_INIT`（Windows 文档语义；真实 Windows 11 压力测试验证）。
- **test 模式**：`hydrogen test --target=x86_64-windows` 在非 Windows 主机上仍不能运行 PE（输出清晰诊断并提示 `--test-mode` 构建）；test 运行器 PE 需在 Windows 上执行（或 `remote_run.py`）。`hydrogen build --test-mode` 是新增构建标志，也可用于 Linux 目标；`test` 运行器仍按 test 声明顺序执行，panic 输出到 stderr、ok 到 stdout；输出格式与 Linux/ARM64 一致。
- **惰性全局初始化竞争**：`args()`（`h_win_args_ready`）、`clock()`/`monotonic_ms()`（QPF 缓存）、`h_win_clock_start_ns` 等 W1 惰性初始化未加锁；多个 worker 同时首次调用它们可能存在竞争（Linux 的 `args()` 在 `_start` 预先捕获，无此问题）。W2 测试未覆盖并发首次 `args()`/`clock()`；建议后续为这些初始化加锁或改为启动时完成。
- **输出**：多线程 `h_rt_write` 按写入粒度交错；控制台代码页限制同 §10.5。
- **导入表**：9 个新 KERNEL32 导入静态存在于每个 Windows PE（与 W1 固定导入表相同，未做按需/延迟导入）；SRW/CONDITION_VARIABLE API 需要 Windows Vista+（目标机 Windows 11；更低版本未测）。
- **验证范围**：真实 Windows 仅在 Windows 11 主机 `win` 上验证；无 `.pdata`/SEH 展开（线程访问冲突仍以 `0xC0000005` 等退出，如调试记录）；未测试 Windows Server/其他架构/Windows ARM64。

### 11.6 文档同步建议（lead 合并时）

- `README.md`：x86-64 Windows 状态更新为 "W0+W1+W2"；特性列表补充线程/TLS 线程身份/Channel/JoinHandle/worker panic/test 模式与 `hydrogen build --test-mode`；计数更新（`tests/windows` 25 夹具、本地 422 / 含真机 424；`tests/x64` 真机 152/152；`tests/x64/run_x64_tests.py` 257/0）；注明 sync/atomics/pointers/TCP/FFI 仍待做与 1 MiB worker 栈、线程资源不回收、惰性初始化竞争等限制。
- `docs/CHANGELOG.md`：新增 Windows W2 条目（功能、导入表 KERNEL32 33 + SHELL32 1、`--test-mode` 构建标志、测试计数、真机结果、限制摘要，含 `h_rt_alloc` 栈对齐修复记录）。
- `docs/SPEC.md`：§9 内建语义无需修改（Windows 与既有语义一致；线程/TLS/panic/test 平台差异见本文 §11.5）。
- `docs/X64_BACKEND.md`：更新 Windows 状态引用（W2 已完成，交叉引用本文 §11）；其中 "test mode is not supported by the x86_64-windows target yet" 等 Windows 描述已过时。
