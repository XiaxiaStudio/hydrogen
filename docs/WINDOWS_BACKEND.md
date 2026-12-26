# x86-64 Windows 后端实施设计（PE64 / Win64）

> 状态：**W0 + W1 + W2 + W3 + W4 + W5 已实现并在真实 Windows 上验证**（W0 2026-12-19，W1 2026-12-20，W2 2026-12-20，W3 2026-12-20，W4 2026-12-20，W5 2026-12-20）；**交互桌面验证待用户手动确认**（SSH Session 0 不可见/不可听，见 §14.5 手动清单；不声称已通过）。当前已有：独立 PE64 写入器 `src/pe64.*`、PE64 目标构建器 `x64::Asm::buildPe64()`（`src/x64_win.cpp`）、`--target=x86_64-windows`（别名 `x86-64-windows`/`x64-windows`/`win64`）、Win64 运行时的 `h_rt_write`/`h_rt_exit`/`h_rt_alloc`（W2 起由 `h_rt__alloc_lock` SRW 锁保护，可多线程并发）与入口 `h_entry`、W1 的 `args()`/`env`/`read_line`/`read_file`/`write_file`/`now_ms`/`monotonic_ms`/`clock`/`sleep_ms`/`exec`（`emitX64WinIoRuntime`，KERNEL32 24 个 + SHELL32 1 个导入）、W2 的线程/TLS 线程身份/`JoinHandle`/`Channel<T>`/worker panic 捕获/test 模式（`emitX64WinThreadRuntime`；新增 KERNEL32 9 个导入 → 共 KERNEL32 33 个 + SHELL32 1 个）、W3 的 Winsock 2 TCP/DNS/IPv6 网络运行时（`emitX64WinNetRuntime`；新增 WS2_32 12 个导入 → 共 KERNEL32 33 + SHELL32 1 + WS2_32 12 = 46 个导入；`tcp_listen`/`tcp_accept`/`tcp_read`/`tcp_write`/`tcp_close`/`tcp_connect` 在 Windows 可构建运行）、W4 的 `extern "C"` FFI（动态加载 KERNEL32 `GetModuleHandleW`/`LoadLibraryW`/`GetProcAddress`/`FreeLibrary`，仅 FFI 构建额外导入 4 个 → KERNEL32 37 个 + SHELL32 1 个 + WS2_32 12 个；`h_rt_ffi_init` 启动期解析 DLL/符号，PE 入口 `h_win_ffi_entry`，Win64 ABI 调用点与 `String`/`CStr`/`Bool`/`Int`/`Float`/`Unit` 转换；`--link` 映射 DLL、`--include`/`--ffi-abi` 复用共享解析）、W5 的图形/音频后端（纯 H `stdlib/gfx/win32.hydro` + `winmm.hydro` + `backend.hydro`，经 W4 FFI 动态绑定 kernel32/user32/gdi32/winmm + ucrtbase；Win64 WndProc 原生 thunk `h_win_wndproc`/`h_win_wndproc_addr`；GDI32 32bpp DIB + `BitBlt` 呈现、`GetAsyncKeyState`/`GetCursorPos` 输入轮询、WinMM `waveOutOpen/PrepareHeader/Write/UnprepareHeader/Reset/Close` 8 槽异步环 + `"null"` 静默 sink；平台门控 `.linux.hydro`/`.windows.hydro` FFI 模块（`src/main.cpp` 的 `gatePlatformExterns`）；unsafe/裸指针/volatile/布局/repr 切片在 x86_64-windows 启用（原子/同步原语/数组模式/`Set`/系统钩子仍拒绝）；snake/tetris/pong 三示例无头 golden 与 `--audio --audio-device null` 摘要在真机逐字节一致）、`hydrogen build --test-mode` 生成 test-block 运行器 PE、`tests/windows/` 53 个夹具（25 个 W0–W2 夹具 + 7 个 W3 TCP 夹具 + 19 个 `tests/windows/ffi/` W4 夹具 + 2 个 `tests/windows/gfx/` W5 夹具：`win32_selftest` 带 golden、`hardware_probe` 真机探测；含 196 KiB 大输出）与本地结构测试 `tests/windows/run_windows_tests.py`（本地 765 / 真机 768 项）、SSH 远程夹具运行器 `tests/tools/remote_run.py`（Windows 文件捕获 + WSL 传输 + `.env` 环境变量注入）、`tests/games/run_game_tests.py` 的真实 Windows 模式（`--windows-host`，本地 38 + 真机 13 = 51 项）。W1–W5 真机结果与限制见 §10–§14。目标机 `win`：Windows 11 专业工作站版、OpenSSH Server、PowerShell 5.1、WSL2（`docker-desktop` x86-64）。
>
> 相关：[CROSS_PLATFORM.md](CROSS_PLATFORM.md)（§4 ABI、§5 平台抽象、§6 SSH→Windows 验证、§7 W0–W5）、[PE64_DESIGN.md](PE64_DESIGN.md)、[X64_BACKEND.md](X64_BACKEND.md)、[1.0_PLAN.md](1.0_PLAN.md)。
>
> **编译器宿主**：1.2 阶段二新增 Windows 原生编译器宿主 `hydrogen.exe`（编译器自身在 Windows 运行，默认目标 `x86_64-windows`，`run`/`test` 直接执行 PE）；与运行时后端 W0–W5 独立，见 [WINDOWS_HOST.md](WINDOWS_HOST.md)。

## 1. 目标（0.6 里程碑）

`hydrogen build --target=x86_64-windows prog.hydro -o prog.exe` 在 Linux 交叉编译出可在真实 Windows 上运行的 PE32+ 控制台 EXE：

- **W0**：PE64 接入 x64 代码生成；入口 `h_entry`；`println`/`eprintln` 经 kernel32 `WriteFile` 输出；panic 输出到 stderr 并 `ExitProcess(101)`；`assert`、`exit`；OOM panic 文本一致。
- **W1**（已完成，见 §10）：`args()`、stdin `read_line`、环境变量、堆（VirtualAlloc bump）、`read_file`/`write_file`、`clock`/`monotonic_ms`/`sleep`、`exec`（CreateProcessW+管道）；全部 H 核心语言/标准库语义（复用现有 x64 生成器）。
- **W2**（已完成，见 §11）：线程（CreateThread + TLS 线程身份）、`spawn`/`JoinHandle`、`Channel<T>`（无界/有界/try/close）、worker panic 捕获、`test` 模式（test block 在 worker 线程运行，`FAILED: msg` 捕获，输出/退出码与 Linux 一致）。同步原语（`Mutex`/`RwLock`/`Condvar`/`Once`）**未**在 W2 实现，仍按目标诊断拒绝。
- **W3**（已完成，见 §12）：Winsock 2（`ws2_32.dll`）TCP/DNS/IPv6（`tcp_listen`/`tcp_accept`/`tcp_read`/`tcp_write`/`tcp_close`/`tcp_connect`；主机名经系统 `getaddrinfo`，IPv4/IPv6 字面量与 `localhost` 共享 Linux 分类逻辑，错误文本与 Linux/ARM64 对齐；`H_RESOLV_CONF`/`H_DNS_PORT` 为 Linux 专有钩子）；JSON/Map 运行时沿用 x64 共享实现（W0 起已可用，真机复验）。
- **W4**（已完成，见 §13）：FFI（KERNEL32 `GetModuleHandleW`/`LoadLibraryW` + `GetProcAddress` + `FreeLibrary` 动态加载、Win64 C ABI 调用点、`--link` DLL 解析、`--include`/`--ffi-abi`、`#[link_name]`）；Win64→H 回调、变参（variadic）与调试/栈回溯未实现（按诊断拒绝/文档说明）。
- **W5**（已完成，见 §14）：图形/音频后端（User32/GDI32/WinMM，见 [CROSS_PLATFORM.md](CROSS_PLATFORM.md) §5.3）——纯 H `win32.hydro`/`winmm.hydro`/`backend.hydro`、GDI DIB 呈现、`GetAsyncKeyState`/`GetCursorPos` 输入、WinMM `waveOut`、Win64 WndProc thunk、平台门控 FFI 模块；三示例无头 golden 跨平台一致（真机验证）；真实窗口/音频交互桌面验证待手动确认。

## 2. 目标接入与构建管线

- **target 解析**（已实现）：`src/main.cpp` 接受 `x86_64-windows`（别名 `x86-64-windows`、`x64-windows`、`win64`）；`--target` 缺省仍为 host；`hydrogen build --target=x86_64-windows` 的默认输出名为 `<stem>.exe`（显式 `-o` 原样使用）；`hydrogen run --target=x86_64-windows`（及 `test --target=x86_64-windows`）在非 Windows 主机上给出清晰错误并以非零退出，不会尝试运行 PE（`run` 的提示指向 `hydrogen build --target=x86_64-windows -o prog.exe` 与 `tests/tools/remote_run.py`；W2 起 `test --target=x86_64-windows` 提示用 `hydrogen build --test-mode --target=x86_64-windows -o tests.exe` 构建 test-block 运行器 PE 并在 Windows 上运行，`hydrogen build --test-mode` 为新增的构建标志）。
- **代码生成复用**（已实现）：`X64Codegen` 继续使用 `x64::Asm` 发射全部代码/数据；`X64Target::Linux | Windows`（`src/x64.hpp`）经 `X64Codegen::generate(testMode, target)` 传给 `emitX64Runtime` 与 `emitX64Start`（默认 Linux，既有调用者不变）；所有 H→H ABI、闭包、泛型、trait、Map/方法等生成逻辑**不变**（H 内部 ABI 跨平台统一，见 [CROSS_PLATFORM.md](CROSS_PLATFORM.md) §4.1）。Windows 目标下 W1 的 `args()`/`env`/`read_line`/`read_file`/`write_file`/`now_ms`/`monotonic_ms`/`clock`/`sleep_ms`/`exec`、W2 的 `spawn`/`channel`/`Channel` 方法/`JoinHandle::join`/test 模式与 W3 的 `tcp_listen`/`tcp_accept`/`tcp_read`/`tcp_write`/`tcp_close`/`tcp_connect` 直接复用现有调用方生成逻辑、调用同名 `h_rt_*` 标签（由 `emitX64WinIoRuntime` / `emitX64WinThreadRuntime` / `emitX64WinNetRuntime` 提供 KERNEL32/SHELL32/WS2_32 版本）；`extern "C"`/FFI（W4）复用同一 `NativeFfiOptions`：`--include` 头文件原型解析与签名/ABI 推断、`--ffi-abi` 覆盖、`--link` 在 Windows 上映射为 DLL 名；非 FFI 构建的导入表与入口 `h_entry` 逐字节不变，FFI 构建额外导入 KERNEL32 4 个动态加载函数并以 `h_win_ffi_entry` 为 PE 入口（见 §13）。同步原语（`Mutex`/`RwLock`/`Condvar`/`Once`）、原子/数组模式/`Set<T>`/系统钩子仍给出清晰的 `x86_64-windows target` 诊断且不写二进制；W5 起 unsafe/裸指针/volatile/布局/repr 切片在 Windows 启用，并新增平台门控 FFI 模块约定（文件名以 `.linux.hydro`/`.windows.hydro` 结尾的 `extern` 声明在另一目标被前端改写为零返回值 H 桩，见 §14.2），使可移植 `stdlib/gfx/backend.hydro` 同时导入 X11/ALSA 与 Win32/WinMM 后端；非 gfx 程序的 PE 产物逐字节不变。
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

其余 `h_rt_*`（字符串/数组/格式化/数学/parse/option/fmod/…）完全不直接 syscall，**原样复用**；`emitX64Runtime(a, rt, platform)` 仅按平台发射上述替代实现与入口。`emitX64IoRuntime(a, target)` 先发射可移植的 `h_rt_realloc`/`h_rt_io_make_block`/`h_rt_io_make_err1`/`h_rt_io_make_err2`/`h_rt_io_err_num`/`h_rt_io_to_cstr`，随后 Windows 目标转调 `emitX64WinIoRuntime`（`src/x64_runtime.cpp`）发射 W1 的 KERNEL32/SHELL32 版本，Linux 继续发射系统调用版本；调用方生成逻辑与标签命名完全共享。线程/`JoinHandle`/`Channel`/panic 捕获运行时按平台发射：Linux 为 clone/mmap/futex/arch_prctl 版本，Windows（W2）为 `emitX64WinThreadRuntime` 的 CreateThread/TLS/SRW+CONDITION_VARIABLE 版本（见 §11）；网络运行时同样按平台发射：Linux 为自研 syscall 解析器/DNS 客户端（`emitX64NetRuntime`），Windows（W3）为 `emitX64WinNetRuntime` 的 Winsock 2 版本，两者共享可移植的主机名分类/候选列表/错误文本/Result 块辅助函数（见 §12）。

注意事项：
- Win64 调用需要 32B shadow space 且 `call` 前 RSP%16==0；H 内部 ABI 调用者已保证 `call` 前 RSP%16==0 → 被调用入口 RSP%16==8；在运行时函数内调用 `__imp_*` 前需 `sub rsp, 0x28`（8 对齐补偿 + 32B shadow）或等价安排，并保存所需非易失寄存器。W0 实现：`h_rt_write` 用 `push rbx; sub rsp,0x30`（shadow `[rsp..0x1f]`、5th arg `[rsp+0x20]`、written `[rsp+0x28]`），`h_rt_alloc` 用 `push rbx; sub rsp,0x20`，`h_rt_exit` 用 `sub rsp,0x28`，均满足 call 前 RSP%16==0；入口 `h_entry` 为 `and rsp,-16; call h_main; sub rsp,0x20; mov ecx,eax; call __imp_ExitProcess; ud2`（Windows 加载器入口 RSP%16==8）。
- `WriteFile` 对控制台句柄可能发生部分写/字符转换（控制台按当前代码页解释字节）；测试用文件重定向（`remote_run.py` 捕获 `stdout.bin`/`stderr.bin`）验证字节输出；`run --stream` 的终端显示受代码页影响，文档说明。
- `VirtualAlloc` 失败返回 NULL（非负 errno）；OOM 判断改为 NULL/溢出检查；堆上限与 Linux 对齐（`panic: out of memory`）。
- panic 退出码 101、普通退出码 `h_main` 返回值（0/1 等）与 Linux 一致；`h_rt_exit` 不再返回。
- 退出码宽度：Windows 进程退出码是传给 `ExitProcess` 的 32 位 `UINT`（`h_main` 返回值/`exit(code)` 的低 32 位，完整保留）；Linux shell 的 `wait` 状态只保留低 8 位。W0 测试值 0/7/42/101 在两边一致。
- 线程/TLS/Channel（W2，已实现）：`CreateThread`/`ExitThread`/`WaitForSingleObject`（`JoinHandle` 等待线程句柄并重抛 panic）；TLS 用 `TlsAlloc`/`TlsSetValue`/`TlsGetValue`（线程身份：worker 的 `ThreadState*`，主线程不设置 → `h_rt_panic` 据此区分主线程/worker）；Channel 与 `h_rt__alloc_lock` 用零初始化的 `SRWLOCK`（`SRWLOCK_INIT`）+ `CONDITION_VARIABLE`（`CONDITION_VARIABLE_INIT`，`SleepConditionVariableSRW`/`WakeAllConditionVariable`）。详见 §11.2–§11.3。
- 网络（W3，已实现）：`ws2_32`（`WSAStartup`、`getaddrinfo`/`freeaddrinfo`、`socket/connect/send/recv/bind/listen/accept/closesocket`、`WSAGetLastError`）；DNS 交系统 `getaddrinfo`（与 Linux 自研 DNS 的差异见 §12.5）；Winsock 错误映射到 Linux errno 文本；详见 §12。
- 文件（W1，已实现）：`CreateFileW`/`ReadFile`/`WriteFile`/`CloseHandle`/`GetFileAttributesW`（目录识别；未使用 `SetFilePointerEx`/`GetFileSizeEx`/`DeleteFileW`）；UTF-8↔UTF-16（`MultiByteToWideChar`/`WideCharToMultiByte`，CP_UTF8；非法 UTF-8 或超长路径按无法打开报错）；错误文本与 Linux 一致（见 §10.3）。
- 时间（W1，已实现）：`GetSystemTimeAsFileTime` → `now_ms`（Unix 纪元 ms）；`QueryPerformanceCounter`/`QueryPerformanceFrequency` → `monotonic_ms` 与 `clock`；`Sleep` → `sleep_ms`。
- 进程（W1，已实现）：`CreatePipe` + `CreateProcessW`（`STARTF_USESTDHANDLES`，stdout 走管道，stdin/stderr 用 `DuplicateHandle` 可继承副本）+ `ReadFile` 至 EOF + `WaitForSingleObject` + `GetExitCodeProcess` 实现 `exec` 返回 stdout/退出码（语义与限制见 §10.3/§10.5）。
- FFI（W4，已实现，见 §13）：`GetModuleHandleW`/`LoadLibraryW` + `GetProcAddress` + `FreeLibrary` 替代 ELF DSO 校验；`extern "C"` 按 Win64 ABI（位置式参数寄存器映射、32B shadow space、栈参数从 `[RSP+32]` 起）；`--link` 映射 DLL（`foo`→`foo.dll`、`c`/`m`→`ucrtbase.dll`、`*.dll`/路径原样，默认附加 `ucrtbase.dll`）；`--include` 解析头文件原型（编译期签名校验）、`--ffi-abi` 覆盖；未解析 DLL/符号在启动期 panic；Win64→H 回调与 variadic 未实现。
- 图形/音频（W5）：见 [CROSS_PLATFORM.md](CROSS_PLATFORM.md) §5.3（User32/GDI32 DIB + WinMM waveOut；WndProc 为 Win64 回调）。

## 4. 目标差异与测试策略

- **纯语言夹具**：`tests/x64/*.hydro` 在 Windows 上应输出与 Linux 一致（argv 数量/内容、panic 文本、退出码一致）；用 `remote_run.py --platform windows --target x86_64-windows --suite x64` 在真实 Windows 运行；必要时用 `.win.out/.win.exit/.win.err` 覆盖（须记录理由）。
- **平台内建夹具**（路径/环境/进程/时间/网络/文件权限）：Windows 语义不同的用 `.win.*` 覆盖或单独 `tests/windows/` 夹具；不弱化 Linux golden。
- **结构验证**（已实现）：`tests/windows/run_windows_tests.py` 在 Linux 本地构建全部 44 个 `tests/windows/**/*.hydro` 夹具（25 个 W0–W2 夹具，其中 3 个 test-mode 夹具经 `.flags` 传 `--test-mode`；19 个 `tests/windows/ffi/` W4 夹具 = 11 个运行夹具 + 8 个编译期拒绝夹具），独立解析 PE：头/节/导入目录/ILT/IAT/Hint-Name/KERNEL32 33 个 + SHELL32 1 个导入（非 FFI；2 个 DLL 描述符 + 终止符；IAT 8*(34+2)=288 字节）或 KERNEL32 37 个 + SHELL32 1 个（FFI 构建额外含 `GetModuleHandleW`/`LoadLibraryW`/`GetProcAddress`/`FreeLibrary`；IAT 8*(38+2)=320 字节）/`FF 25 rel32` 桩与 IAT 目标/非 FFI `h_entry` 指令序列与 ExitProcess 调用（FFI 构建为 `h_win_ffi_entry` → `h_rt_ffi_init` → `h_entry` 包装器）/无重定位与非 ASLR/段大小/FFI `.data` 中的 UTF-16 DLL 名与 `FFI: ...` panic 消息；编译期拒绝夹具校验退出码 1、诊断子串且不写二进制；并检查 CLI（`--target` 别名、默认 `.exe`、Linux ELF 不变、`run`/`test` 诊断、W1 内建构建成功、W2 spawn/channel/test-mode 构建成功、W4 FFI Windows 构建成功、sync 与 W3 tcp 的清晰拒绝、未知目标诊断），再编译运行 `tests/tools/x64_pe_test.cpp`（`buildPe64` 单测，含 Abs64+DIR64、未对齐拒绝、RIP 相对 `movAbs`、重复/未定义 import 等；`x64_win.cpp` 未改，单测保持通过）。`--host win` 额外用 `remote_run.py` 在真实 Windows 上跑全部 35 个 golden 夹具（24 个 W0–W2 + 11 个 W4 FFI 运行夹具，经 `.flags`/`.err`/`.exit` 传递选项与 panic 期望）以及 196608 字节大输出（经 `--expect-out-file` 比较）。
- **真实运行在 `win` 上做（Windows 11）**：`remote_run.py --host win --target x86_64-windows --platform windows --fixture tests/windows/hello.hydro` 等；`--suite x64` 可跑 `tests/x64/*.hydro` 中在 Windows 目标可构建的全部 158 个夹具（W1 后包含 `args`/`clock_epoch`/`io`/`runtime_io_edges`/`sys_builtins`；后两者有 `.win.out` 覆盖，见 §10.4；W2 后新增 `bounded_channel_*`/`channel*`/`thread*`/`threads*`/`unbounded_channel_try_send`/`dyn_trait_containers`/`iterator_early_exit` 等 20 个；W4 后新增 6 个 FFI 夹具：`extern`/`ffi_abi_override`/`ffi_float`/`ffi_libc`（带 `.win.out` 覆盖以记录 LLP64 `long` 差异）/`ffi_link_name`/`ffi_string`）；W5 后 unsafe/裸指针/volatile/布局/repr 切片在 Windows 启用，新增 7 个可运行夹具（`systems_raw_ptr_basic`/`systems_raw_ptr_layout`/`systems_ptr_generics`/`systems_ptr_repr_edges`/`systems_repr_dyn`/`systems_volatile`/`systems_layout_queries`），Windows 可运行 x64 夹具共 **173** 个；其余 53 个构建期失败（同步原语 22、原子/系统钩子 19、数组模式 6、`Set` 5、`extern`/`ffi_*` 在无 `.flags` 时 6 个已由夹具 `.flags` 覆盖，见 §14.5）与 7 个 `tcp_dns_*`（需要 Linux mock DNS 钩子）仍按设计被拒绝或排除。**注意**：主机上的 360 Safe 会把部分新构建的未签名 EXE 判为病毒并拦截/隔离（现象见 §7.3），测试前需与用户协调把远程测试目录（`%TEMP%/hydrogen-remote` 或 `HYDROGEN_REMOTE_DIR`）加入白名单；不要关闭或绕过安全软件，也不要在报毒期间反复执行新 EXE。
- **真实 Windows 验证**：`win` 主机（OpenSSH + PowerShell 5.1）；`remote_run.py --transport-test --exe ... --expect-exit/--expect-out` 可用于任意 PE 冒烟；`pe64_run_smoke` 已实测导入/退出码。
- **非目标**：Windows ARM64（1.x）、DLL 导出、SEH/C++ 异常、`.pdata` 展开（调试/回溯 L1 可选）、MSVC CRT/libc 依赖、图形驱动/GPU；不依赖 Wine。

## 5. 实施顺序与验收

| 阶段 | 内容 | 验收（真机） |
|---|---|---|
| **W0**（已完成，见 §7） | target 接入；`buildPe64`；`h_entry`；Windows 版 `h_rt_write`/`h_rt_exit`/`h_rt_alloc`（+ 复用 panic）；最小 imports（ExitProcess/WriteFile/GetStdHandle/VirtualAlloc） | 真机：hello stdout 正确、退出码 0；panic 退出 101 且 stderr `panic: boom`；assert/exit/eprintln/UTF-8/空输出/纯语言运行时/大输出通过；PE 结构测试（本地）；ARM64 364 / golden 237 / x64 130 / corpus 145 回归不变 |
| **W1**（已完成，见 §10） | args（CommandLineToArgvW+UTF-8）、stdin、env、文件、时间、exec、W2 诊断保持 | 真机：`tests/windows/` 16 golden 夹具 + 196 KiB 大输出通过（含 args/env/stdin/files/time/clock/exec）；`remote_run.py --suite x64` 的 132 个可构建夹具全绿；`.win.*` 覆盖记录见 §10.4 |
| **W2**（已完成，见 §11） | 线程（CreateThread + TLS 线程身份）、`spawn`/`JoinHandle`、`Channel<T>`（无界/有界/try/close）、worker panic 捕获、test 模式（`--test-mode`）；同步原语仍拒绝 | 真机：`tests/windows/` 25 夹具（含 5 个 W2 线程/Channel/panic + 3 个 test-mode）+ 大输出通过；`remote_run.py --suite x64` 的 152 个可构建夹具全绿；`tests/x64/run_x64_tests.py` 的 Windows W2 构建/拒绝检查通过；stability 44/0 |
| **W3**（已完成，见 §12） | Winsock 2 TCP/DNS/IPv6 网络运行时（共享主机分类/错误文本辅助）；JSON/Map 沿用共享运行时 | 真机：7 个 W3 TCP 夹具（回环 listen/accept/read/write/close、32 KiB 批量、peer-closed、错误文本、数字主机名、localhost 别名、重复 connect）+ `tests/x64` 相关夹具 + 31 golden 夹具通过；真机计数见 §12.4 合并后最终记录 |
| **W4**（已完成，见 §13） | FFI DLL/LoadLibrary/GetProcAddress/Win64 ABI/`--link`/`--include`/`--ffi-abi`；回调/variadic/栈回溯未实现 | 真机：`tests/windows/ffi/` 11 个运行夹具（kernel32 6 参数栈参数、`ldexp` 混合参数、Bool/Bool 参数/CStr/字符串/浮点、缺失符号/DLL panic）全部通过；`tests/run` FFI 夹具 2/3 可在 Windows 运行；真机计数见 §13.4 合并后最终记录 |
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
- `tests/tools/remote_run.py`：`--expect-out-file`（大输出比较）；`tests/tools/x64_pe_test.cpp`（新，`buildPe64` 单测；W0 时 58 项，元数据加固后 60 项）；`tests/windows/`（9 个 `.hydro` 夹具 + golden + `run_windows_tests.py`）；`docs/WINDOWS_BACKEND.md`、`docs/X64_BACKEND.md` §15。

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
- 抽测 `tests/x64/*.hydro` 纯语言夹具（19 个：hello、arith、control、for_loops、funcs、cond_shortcircuit、strings、arrays、array_methods、map、closures、generics_advanced、traits_dispatch、float_math、dynamic_format、option_result、panic_plain、panic_oob、eprintln）：首轮 **18 passed, 1 failed**（`panic_oob` 因主机拦截未产出 `rc.txt`）；随后 `panic_oob` 重试通过。另测 `panic_div`、`panic_string_oob`、`panic_assert`、`panic_fmt_not_enough` 首轮通过；`panic_oob_neg` 第 2 次通过、`panic_oom` 第 3 次通过（首轮均为同一主机拦截现象）。这些结果说明复用运行时（字符串/数组/Map/闭包/泛型/trait/Float 数学/格式化/panic 101 与 stderr）在真实 Windows 上行为与 Linux golden 一致。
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
- **其他**：无 `.pdata`/SEH 展开（W0 不需要）；交互控制台 UTF-8 显示受代码页影响（重定向字节正确）；PE 元数据加固已合入（确定性 CheckSum、`.rsrc` 版本资源/清单；本地结构检查 174 项通过；真实 Windows 复验待主机开机）。**合并后的运行时边界**：`Json` 共享运行时（无 OS 调用）在 Windows 目标可用，新增 `tests/windows/json.hydro`；`read_file`/`write_file`/`env`/`read_line`/`exec`/`now_ms`/`monotonic_ms`/`sleep_ms`/`clock` 等 Linux syscall 实现在 Windows 目标上由代码生成明确拒绝（`... not supported by the x86_64-windows target yet (planned for W1)`），不会生成带 Linux syscall 的 PE。；真实 Windows 仅在 Windows 11 主机 `win` 上验证。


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
- `tests/windows/`：新增 7 个 W1 夹具及数据（`args.hydro/.args/.out`、`env.hydro/.out`、`stdin.hydro/.in/.out`、`files.hydro/.out`、`time.hydro/.out`、`clock.hydro/.out`、`exec.hydro/.in/.out/.err`）；`run_windows_tests.py` 的导入表/结构断言更新为 KERNEL32+SHELL32、CLI 检查改为 W1 内建构建成功 + W2/W3/FFI/test 清晰拒绝。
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
- `python3 tests/x64/run_x64_tests.py`：**251 passed, 0 failed**（运行时拆分前；Linux ELF 路径、FFI、CLI 不受影响）。之后两次复跑为 **250 passed, 1 failed**，唯一失败 `x64/tcp_bulk.hydro` 是 `tcp_listen(39320)` 绑定冲突：本机 DSH Web 进程（node，pid 43160）监听 `127.0.0.1:39320`，用未修改的 `main` 工作树二进制运行同一夹具同样报 `listen err bind: Address already in use`；本例不含 tcp 代码改动，与本次 W1 无关。`tcp_bulk.hydro` 在该端口空闲时恢复通过。
- `python3 tests/x64_corpus_audit.py`：**total=189 matched=182 unsupported=7 failures=0**。
- `python3 tests/stability_smoke.py`：**44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过。
- `make test-pe64`：**C++ 1082 checks + 10 fixtures / 3802 Python checks，0 failures**；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py`：**ALL CHECKS PASSED**；`python3 tests/x64_large_frame_diff.py`：**cases=20 failures=0**。
- `python3 tests/tools/remote_run_selftest.py`：**20 passed, 0 failed**；带 `--windows-host win --windows-remote-dir F:/H/hydrogen-remote`：**22 passed, 0 failed**。
- `python3 tests/windows/run_windows_tests.py`（仅本地）：**289 passed, 0 failed**（17 个夹具 × 16 项构建/PE 结构/校验和/资源检查 = 272 + 15 项 CLI/诊断 + `x64_pe_test` 2 项）。
- `bash tests/run_sanitizers.sh`：ASan/UBSan 构建的 `hydrogen_asan` 前端扫描、native 后端构建扫描、native 程序流水线全部通过；x64 步骤 **250 passed, 1 failed**，唯一失败同样是被外部进程占用端口 39320 的 `x64/tcp_bulk.hydro`（其余 250 项在 sanitized 编译器下全绿）。该脚本会因这一既有环境冲突以非零退出；待端口释放后复跑即可全绿。

真实 Windows（主机 `win`，运行目录 `F:/H/hydrogen-remote`，360 信任区，无新 HIPS 事件）：

- `python3 tests/tools/remote_run.py --host win --target x86_64-windows --platform windows --remote-dir F:/H/hydrogen-remote`（16 个 golden `tests/windows` 夹具）：**16 passed, 0 failed, 0 skipped**（hello/panic/assert/exit_code/eprintln/utf8/empty/pure/json/args/env/stdin/files/time/clock/exec；`large.hydro` 由下一项的 `--expect-out-file` 检查覆盖）。
- `python3 tests/windows/run_windows_tests.py --host win --remote-dir F:/H/hydrogen-remote`：**424 passed, 0 failed**（本地 422 + `windows/fixtures` 16 golden 夹具 + `windows/large-196kib` 196608 字节输出）。
- `python3 tests/tools/remote_run.py --host win --target x86_64-windows --platform windows --remote-dir F:/H/hydrogen-remote --suite x64 --filter <132 个 Windows 可构建夹具>`：**132 passed, 0 failed, 0 skipped**（127 个 W0 纯语言夹具 + W1 解锁的 `args`/`clock_epoch`/`io`/`runtime_io_edges`/`sys_builtins`）。
- `python3 tests/tools/remote_run.py --host win --target x86_64-windows --platform windows --remote-dir F:/H/hydrogen-remote --suite run --filter '^run/(io|sys_builtins)\.hydro$'`：**2 passed, 0 failed, 0 skipped**（`io.hydro` 使用 `.args`/`.in` 与 `HYDROGEN_TEST_ENV`；`sys_builtins.hydro` 使用 `.win.out`）。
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
- 额外 test-mode 抽测：`tests/x64/test_blocks/{core,fail,panic,empty}.hydro` 用 `hydrogen build --test-mode --target=x86_64-windows` 生成的 4 个 PE 在真机通过：`core` 输出 4 行 `ok` + `4 passed, 0 failed`、exit 0；`fail` 输出 `test good ... ok` + `1 passed, 1 failed`、stderr `test bad ... FAILED: assertion failed`、exit 1；`panic` 输出 `1 passed, 1 failed`、stderr `test boom ... FAILED: worker boom`、exit 1；`empty` 输出 `no tests found`、exit 0。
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

---

## 12. W3 实施结果（2026-12-20）

### 12.1 提交与文件

分支 `feat/win-w3`（基线 `main` `aa2fe61`，已含 W1/W2；未 push）：

- `src/x64_runtime.cpp`：
  - 把原 Linux `emitX64NetRuntime()` 中与平台无关的部分抽成共享内部结构/发射器：`X64NetData`（共享错误前缀/消息串）与 `emitX64NetCommonData`/`emitX64NetTailData`（公共字符串、loopback 地址常量、Linux errno 文本表）、`emitX64NetCoreHelpers`（`h_rt_tcp_make_block`/`_make_err1`/`_errno_msg`/`_make_errno`/`_str_from_buf`）、`emitX64NetMemeq`、`emitX64NetAddrHelpers`（`parse_ipv4`/`parse_ipv6`/`hexval`/`add_cand`/`prepare_host` 等）；`emitX64NetResolverData`（`/etc/hosts`、`/etc/resolv.conf`、`H_RESOLV_CONF`、`H_DNS_PORT` 字符串）与 Linux DNS 客户端/DNS-over-TCP/`read_file`/`getenv`/`connect_candidates`（syscall）仍只在 Linux 发射。Linux 生成的 ELF 与重构前**逐字节一致**（`tcp_loopback`/`tcp_errors` sha256 对比）。
  - 新增 `emitX64WinNetRuntime()`（Winsock 2，Win64 ABI 调用 `__imp_*`，公开 helper 保持 H ABI/标签名）：`h_rt_win_wsa_errno`（WSA→Linux errno 表）、`h_rt_win_wsa_errno_send`（send 侧 `WSAECONNRESET`/`WSAECONNABORTED`→`EPIPE`）、`h_rt_win_net_init`（惰性 `WSAStartup(2.2)`，零初始化 SRWLOCK `h_win_net_lock` 保护 `h_win_net_ready`，永不 `WSACleanup`）、`h_rt_win_tcp_connect_candidates`、`h_rt_tcp_listen`/`accept`/`read`/`write`/`close`/`connect`。
  - `emitX64Runtime` 按目标分派：Windows → `emitX64WinNetRuntime`，否则 `emitX64NetRuntime`。
- `src/x64_runtime.hpp`：运行时边界注释更新（网络按平台发射；Windows Winsock 2）。
- `src/x64_codegen.cpp`：删除 `tcp_listen`/`tcp_accept`/`tcp_read`/`tcp_write`/`tcp_close`/`tcp_connect` 的 Windows 拒绝分支（`planned for W3`）；Windows 导入表新增 `WS2_32.dll` 描述符（12 个函数，§12.2）。
- `tests/windows/`：新增 7 个 W3 夹具及 golden：`tcp`、`tcp_bulk`（32 KiB 批量）、`tcp_peer_closed`、`tcp_errors`、`tcp_numeric_hosts`、`tcp_localhost`（localhost/LOCALHOST/localhost./127.0.0.1 回环与拒绝）、`tcp_repeated_connect`（每次 connect 新建候选列表）；`run_windows_tests.py` 更新导入表断言（KERNEL32 33 + SHELL32 1 + WS2_32 12；3 个 DLL 描述符 + 终止符，导入目录 80 字节；IAT `8*(46+3)=392` 字节）与 CLI 检查（`tcp` 构建成功并含 WS2_32/getaddrinfo；不再检查 `planned for W3` 拒绝）。
- `tests/x64/run_x64_tests.py`：新增 `test_windows_w3_builds()`（6 个 TCP 夹具的 Windows PE 构建 + `WS2_32.dll`/`getaddrinfo`/`WSAGetLastError`/`connect` 检查）。
- `tests/x64/tcp_peer_closed.win.out`：Windows 上对端关闭后 `read` 的文本覆盖（见 §12.5）；Linux `.out` 不变。
- `docs/WINDOWS_BACKEND.md`：本节与 §1/§2/§3/§5 状态更新；README/SPEC/CHANGELOG 的同步建议见 §12.6。

### 12.2 导入表

`buildPe64("h_entry", imports, options)` 现带 3 个 DLL 描述符 + 终止符（`.idata` 目录大小 `20*4=80` 字节）；导入函数 46 个（KERNEL32 33 + SHELL32 1 + WS2_32 12）；IAT `8*(46+3)=392` 字节。PE 结构（`.text/.data/.idata/.rsrc`、无重定位/非 ASLR、`h_entry` 序列）与 `tests/tools/x64_pe_test.cpp` 1082 项单测均不变。W3 新增导入：

| DLL | 函数 | 用途 |
|---|---|---|
| WS2_32.dll | WSAStartup | W3：惰性一次性初始化 Winsock 2.2 |
| WS2_32.dll | socket, bind, listen, accept | W3：`tcp_listen`/`tcp_accept` |
| WS2_32.dll | recv, send | W3：`tcp_read`（单次 recv）/`tcp_write`（send-all 循环） |
| WS2_32.dll | closesocket, connect | W3：`tcp_close`/`tcp_connect` 候选连接 |
| WS2_32.dll | getaddrinfo, freeaddrinfo | W3：主机名解析（系统解析器/hosts/DNS） |
| WS2_32.dll | WSAGetLastError | W3：错误码→Linux errno 文本映射 |

未新增 `setsockopt`/`htons`/`htonl`/`inet_pton`：端口与 IPv4/IPv6 字节序直接内联编码，`inet_pton` 风格字面量由共享 `parse_ipv4`/`parse_ipv6` 解析；**不设 `SO_REUSEADDR`**（原因见 §12.5）。

### 12.3 运行时语义（与 Linux 对齐点）

- **初始化**：任何 Winsock 入口先调 `h_rt_win_net_init()`：首次在零初始化 SRWLOCK `h_win_net_lock` 下调用 `WSAStartup(MAKEWORD(2,2), &wsadata)` 并把 `h_win_net_ready=1`；`WSAStartup` 失败返回其错误码（映射为 errno 文本，如 `socket: ...`）。进程生命周期内不调用 `WSACleanup`。`h_win_net_lock` 复用 `h_rt_thread__lock/unlock`（W2 SRW 锁）。
- **`tcp_listen(port)`**：端口 0..65535，越界 → `Err("invalid port")`（同 Linux）；`socket(AF_INET=2, SOCK_STREAM=1, 0)`，`sockaddr_in={AF_INET, 网络序 port, INADDR_ANY}`，`bind(fd, &addr, 16)`，`listen(fd, 128)`；成功 `Ok(fd)`。`bind`/`listen` 失败先 `closesocket` 再 `Err("bind: <text>")`/`Err("listen: <text>")`。**不调用 `setsockopt(SO_REUSEADDR)`**：真实 Windows 11 实测 `SO_REUSEADDR` 会允许第二个活动监听 socket 绑定同一地址（返回成功），与 Linux（以及 `tcp_errors`/`tcp_loopback` 期望的重复 listen 报 `bind: Address already in use`）冲突；Windows 默认 `bind` 对重复活动绑定报 `WSAEADDRINUSE`→`Address already in use`，且关闭/连接结束后立即重绑成功（`relisten`），因此默认行为与 Linux 测试语义一致。
- **`tcp_accept(fd)`**：阻塞 `accept(fd, NULL, NULL)`；成功 `Ok(clientfd)`；失败（含无效/已关闭/非 socket 句柄 → `WSAENOTSOCK` 映射 `EBADF`）→ `Err("accept: Bad file descriptor")` 等，文本同 Linux。
- **`tcp_read(fd, max)`**：`max <= 0` → 4096；上限 1 MiB；分配缓冲后**单次** `recv(fd, buf, max, 0)`（阻塞 socket 返回当前可用字节，最多 max，与 Linux 单次 `recvfrom` 语义一致）；`n > 0` → `Ok(复制字符串)`；`n == 0` → `Ok("")`（EOF）；`SOCKET_ERROR` 且 `WSAGetLastError()==WSAEINTR(10004)` 重试，其余映射 `Err("read: <text>")`。注意 Windows 上 partial/整块返回取决于协议栈时序，`tcp_bulk` 用循环读到 0 验证。
- **`tcp_write(fd, data)`**：`send()` 循环直到全部字节发出；部分写继续；`send()==0` 结束为 `Ok(())`（对齐 Linux `sendto==0` 结束）；`WSAEINTR` 重试；单次块长上限 `INT_MAX`；错误映射：`WSAECONNRESET`/`WSAECONNABORTED` → `EPIPE`（`Err("write: Broken pipe")`，对齐 Linux 对端关闭行为）；其余 `Err("write: <text>")`。
- **`tcp_close(fd)`**：`closesocket(fd)`；成功 `Ok(())`；失败（含无效 fd/重复关闭 → `WSAENOTSOCK`/`WSAEBADF` → `EBADF`）→ `Err("close: Bad file descriptor")` 等。
- **`tcp_connect(host, port)`**：
  - 端口校验 0..65535 → `Err("connect: invalid port")`；
  - 主机分类与 Linux **共享** `prepare_host`（规范化小写、去尾部点与 `[]`；严格 dotted-quad IPv4；inet_pton 风格 IPv6（最多一个 `::`、可内嵌点分四段尾）；`localhost`（大小写/尾点）→ kind 3；纯数字/数字点非 IPv4 与非法字符/标签 >63/总长 >253 → 无法解析）；
  - kind 1（IPv4 字面量）→ 一个 AF_INET 候选；kind 2（IPv6 字面量）→ AF_INET6 候选（`::ffff:a.b.c.d` 由 Windows 侧转换为 AF_INET 候选：真实 Windows 不允许 AF_INET6 socket 连接 v4-mapped 地址，直接 connect 会得 `WSAEADDRNOTAVAIL`；转换后与 Linux 的 `Connection refused` 一致）；kind 3 → `127.0.0.1` + `::1` 候选；kind 4（主机名）→ 系统 `getaddrinfo(host, NULL, {ai_family=AF_UNSPEC, ai_socktype=SOCK_STREAM}, &res)`，按两遍扫描（先 `AF_INET` 后 `AF_INET6`）把 `ai_addr` 中的地址加入候选（v4 取 `sockaddr_in.sin_addr` 4 字节，v6 取 `sockaddr_in6.sin6_addr` 16 字节，候选上限 16），随后 `freeaddrinfo`；无候选 → `Err("connect: cannot resolve host <host>")`（文本与 Linux 逐字一致，含空 host、`bad host`、`1234`、`[::1` 等）；
  - `h_rt_win_tcp_connect_candidates` 依序对每个候选 `socket`+`connect`（失败 `closesocket` 继续；AF_INET6=23、AF_INET=2；`sockaddr_in6` 28 字节）；成功 `Ok(fd)`；全部失败取最近一次 errno → `Err("connect: <errno 文本>")`（无任何错误时回退 `ECONNREFUSED`）。`socket()` 失败仅当此前没有 connect 错误时记录（同 Linux 策略）。
  - 解析器工作区 `ws` 在同一调用帧内（`tcp_connect` 7488 字节帧：32B shadow + 32B outgoing + 6936B 工作区 + 局部槽），每次调用清零候选计数，因此重复 `tcp_connect`（`tcp_repeated_connect`）不会复用上次候选。
- **错误文本/映射**：`h_rt_win_wsa_errno` 把 Winsock 错误码映射到 Linux errno 数值，再走共享 `h_rt_tcp_errno_msg` 输出与 Linux/ARM64 相同的 strerror 文本（如 `WSAECONNREFUSED(10061)→111 "Connection refused"`、`WSAETIMEDOUT(10060)→110 "Connection timed out"`、`WSAEADDRINUSE(10048)→98 "Address already in use"`、`WSAECONNRESET(10054)→104 "Connection reset by peer"`、`WSAECONNABORTED(10053)→103 "Software caused connection abort"`、`WSAENOTSOCK(10038)`/`WSAEBADF(10009)`→`9 "Bad file descriptor"`、`WSAEACCES(10013)→13 "Permission denied"`、`WSAEINVAL(10022)→22 "Invalid argument"` 等；完整表在 `src/x64_runtime.cpp`）；未映射的 WSA 码回退 `EIO(5)`（"Input/output error"）。
- **线程安全**：除一次性 `WSAStartup`（SRW 锁保护）外无全局可变状态；各调用使用独立栈帧与独立工作区；分配走 W2 的线程安全 `h_rt_alloc`；可被多个 W2 线程并发调用（本轮真机夹具未做并发 TCP 压力，串行回环覆盖）。
- **JSON/Map/其余运行时**：均为共享代码，Windows 上原本可用；本轮真机 160 个 `tests/x64` 夹具（含 `json_*`、`map_*`、`generic_map` 等）全部通过，回归确认。

### 12.4 验证结果

本地（ARM64 Linux 主机；`make clean && make -j4` **0 警告**）：

- `python3 tests/run_tests.py`：**618 passed, 0 failed**（run 134 / native_run 134 / compile_fail 199 / probes 51 / CLI 11 / project 8 / native 19 / native_test 3 / fmt 8 / HTTP 4 / LSP 46 / test block 1）。
- `unshare -rn bash -c 'ip link set lo up 2>/dev/null; python3 tests/x64/run_x64_tests.py'`：**294 passed, 0 failed**（基线 288 + 6 项 `test_windows_w3_builds`；netns 避开宿主 39320 端口占用）。
- `python3 tests/x64_corpus_audit.py`：**total=200 matched=199 unsupported=1 failures=0**（不变）。
- `python3 tests/windows/run_windows_tests.py`（仅本地）：**534 passed, 0 failed**（32 个夹具 × 16 项构建/PE 结构/校验和/资源/导入检查 = 512 + 3 项 test-mode 运行器字符串 + 17 项 CLI/诊断 + `x64_pe_test` 2 项；较 W2 的 422 增加 7×16=112）。
- `./build/hydrogen fmt --check --quiet` 通过；`python3 tests/stability_smoke.py`：**44 cases, 0 failures**。
- `make test-dwarf`：**272 passed, 0 failed**；`make test-pe64`：**1082 C++ checks + 10 fixtures / 3802 Python checks，0 failures**；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py`：**ALL CHECKS PASSED**。
- 未运行本地 sanitizer（按 lead 安排留到合并后统一运行）。

真实 Windows（主机 `win`，运行目录 `F:/H/hydrogen-remote`，360 信任区，无新 HIPS 事件/无重试）：

- `python3 tests/windows/run_windows_tests.py --host win --remote-dir F:/H/hydrogen-remote`：**536 passed, 0 failed**（本地 534 + `windows/fixtures` 31 个 golden 夹具 + `windows/large-196kib` 196608 字节输出）；7 个新 W3 夹具（`tcp`/`tcp_bulk`/`tcp_peer_closed`/`tcp_errors`/`tcp_numeric_hosts`/`tcp_localhost`/`tcp_repeated_connect`）全部在真机通过。
- `python3 tests/tools/remote_run.py --host win --target x86_64-windows --platform windows --remote-dir F:/H/hydrogen-remote --suite x64 --exclude '^x64/(array_patterns_|ffi_|set_|sync_|systems_|tcp_dns_)|^x64/extern\.hydro$'`：**160 passed, 0 failed, 0 skipped**（全部 160 个在 Windows 可运行且有 golden 的 `tests/x64` 夹具；含 8 个 `tcp*` 夹具与 `json_*`/`map*`；较 W2 的 152 增加 8 个；7 个 `tcp_dns_*` 依赖 mock DNS 钩子，见 §12.5）。
- 额外真机网络验证：`tests/x64/tcp_*`（全部 8 个非 DNS 夹具）与 `tests/run/tcp_repeated_connect.hydro` 均逐字节通过；手工临时夹具在真机经 `getaddrinfo` 解析主机名 `localtest.me`（系统 DNS 返回 `127.0.0.1`/`::1`）连接回环监听并收发 `ping` 成功（`hostname connect: ok` / `write: ok` / `read: [ping]`）。`tests/x64/tcp_dns_*.hydro`（7 个）未在 Windows 运行（见 §12.5）。
- 首次真机试跑记录（供后续维护参考）：`tcp_errors.hydro` 对 `::ffff:127.0.0.1` 报 `Cannot assign requested address`（Windows AF_INET6 socket 不允许连 v4-mapped 地址），已在 Windows 运行时把 v4-mapped 字面量转换为 AF_INET 候选；`tcp_peer_closed.hydro` 对端关闭后的 `read` 在 Windows 返回 `WSAECONNABORTED`（`read: Software caused connection abort`）而 Linux 返回 0 字节 EOF，已在 `tests/x64/tcp_peer_closed.win.out` 记录 Windows 行为（Linux golden 不变）。

### 12.5 限制与偏差（诚实清单）

- **DNS/resolver 差异**：Windows 目标使用系统 `getaddrinfo`（Windows 解析器：DNS、hosts 文件、缓存、按系统策略的搜索后缀/顺序），不实现 Linux 的 `/etc/resolv.conf` 解析、`H_RESOLV_CONF`/`H_DNS_PORT` 钩子、自定义 UDP/TCP DNS 客户端、CNAME 链/重试/TC 回退逻辑；这些标签/字符串在 Windows PE 中不发射。因此 `tests/x64/tcp_dns_*.hydro`（7 个用 `.dns` 的 mock DNS 夹具）**仅 Linux 可验证**，Windows 上不在真机套件中运行（`remote_run.py` 的 Windows 捕获也不启动 mock DNS；未实现 Windows 版 mock DNS）。`tcp_resolv_empty.hydro`/`tcp_resolv_missing.hydro`（验证缺失/空 `resolv.conf` 时主机名无法解析）在 Windows 上按"系统解析器无法解析 `mock.test`"得到相同错误文本而通过，但所测机制不同（Windows 不读 `H_RESOLV_CONF`）。
- **主机名结果顺序**：Windows `getaddrinfo` 返回的地址列表按系统顺序；实现按"先 AF_INET 后 AF_INET6"两遍扫描以匹配 Linux 的 A→AAAA 优先顺序，但同一族内的地址顺序取决于系统返回。`localhost` 别名不走 `getaddrinfo`（直接 127.0.0.1 + ::1，与 Linux 一致）。IPv6-only 主机名的 AAAA 候选可用；`tcp_listen` 仍只监听 AF_INET（Linux 相同）。
- **SO_REUSEADDR 不设置**：见 §12.3。Linux 的 `tcp_listen` 设 `SO_REUSEADDR` 以支持 `TIME_WAIT` 后快速重绑；Windows 默认 bind 语义在实测的重复监听/关闭后立即重绑/连接后重绑场景与 Linux 夹具期望一致，但极端 `TIME_WAIT` 端口耗尽场景未测试。
- **对端关闭后的 read 文本**：Windows 阻塞 `recv` 在对端已关闭（RST/abort 语义）时可能返回 `WSAECONNABORTED`→`Err("read: Software caused connection abort")` 而非 Linux 的 0 字节 `Ok("")`；`tests/x64/tcp_peer_closed.hydro` 用 `.win.out` 记录（write 侧已映射为 `Broken pipe`，与 Linux 一致）；两端正常关闭（先 `tcp_close(s)`，再读）的行为取决于 TCP 栈析构（`FIN` vs `RST`），未尝试统一。
- **错误码映射**：WSA→Linux errno 的映射表覆盖常见网络错误；未映射的 Winsock 错误（含部分 Winsock 扩展码如 10106 之后）回退 `EIO`（"Input/output error"），个别场景（如超时 `WSAETIMEDOUT` 依赖 OS 自身 TCP 重传超时）与 Linux 文本一致但触发时间由 Windows 协议栈决定。`tcp_connect` 无超时参数/非阻塞模式，与 Linux 相同均为阻塞 connect。
- **资源/生命周期**：`WSAStartup` 一次且不 `WSACleanup`；socket 句柄为 Windows `SOCKET`（64 位）直接存入 H `Int`；`closesocket` 后再次使用的错误为 `Bad file descriptor`（`WSAENOTSOCK` 映射）同 Linux；不回收其他 Winsock 资源（无 `WSACleanup`/扩展初始化）。
- **耗时**：Windows 对已关闭端口/拒绝连接的 `connect` 有系统级重试延迟，`tests/x64/tcp_errors.hydro`（约 17 次拒绝/解析探测，含 3 个 `localhost` 别名两次候选与 `::ffff:` 映射）真机约耗时 23 秒（仍远低于 `remote_run.py` 默认 60 秒超时）；其余 TCP 夹具各约数秒（含上传/下载/执行）。`tcp_bulk` 在 Windows 上 32 KiB 写入与多次 `recv` 读取正常（`len=32768 eq=true eof len=0`）。
- **并发**：运行时本身线程安全（一次性初始化加锁、每调用独立栈帧、分配器线程安全），但本轮真机夹具为单线程回环测试，未做多线程 TCP 并发压力（W2 线程/Channel 已有并发验证）。
- **控制台/Exec/其他**：`exec`、文件、时间、线程、Channel 等 W1/W2 限制保持不变（见 §10.5/§11.5）；`exec` 已可用，无新增偏差。
- **验证范围**：真实 Windows 仅在 Windows 11 主机 `win` 上验证；无 `.pdata`/SEH；IPv6 仅验证了 `::1` 拒绝/回环与 `::ffff:` 映射转换，未验证真实公网 IPv6 连接；未在 Windows Server/Windows ARM64 上测试。

### 12.6 文档同步建议（lead 合并时）

- `README.md`：x86-64 Windows 状态更新为 "W0+W1+W2+W3"；特性列表补充 Winsock 2 TCP/DNS/IPv6（`tcp_*` 内建、系统 `getaddrinfo`、WSA→Linux errno 文本、AF_INET6、`localhost` 别名、v4-mapped 转换）；计数更新（`tests/windows` 32 夹具、本地 534 / 含真机 536；`tests/x64` 真机 160/160 可运行夹具；`tests/x64/run_x64_tests.py` 294/0）；注明 `H_RESOLV_CONF`/`H_DNS_PORT` 与 `.dns` mock DNS 仅 Linux、`SO_REUSEADDR` 未设、`tcp_peer_closed` 的 `read` 文本差异（`.win.out`）等限制。
- `docs/CHANGELOG.md`：新增 Windows W3 条目（功能、导入表 WS2_32 12 个 → 共 46 个/3 DLL、真机与本地计数、限制摘要，含 v4-mapped 与 SRW/net 初始化说明）。
- `docs/SPEC.md`：§9 内建语义无需修改（Windows TCP 内建语义与 Linux/ARM64 对齐；平台差异见本文 §12.5）。
- `docs/X64_BACKEND.md`：更新 Windows 状态引用（W3 已完成，交叉引用本文 §12）。
## 13. W4 实施结果（2026-12-20）

分支 `feat/win-w4`（基线 `main` `776022c`；未 push；并行 W3 Winsock 在另一 worktree/分支，由 lead 合并时解冲突）。

### 13.1 提交与文件

- `src/native_ffi.hpp` / `src/native_ffi.cpp`：
  - 新增 Windows FFI 链接计划 `WindowsFfiLinkPlan` 与 `resolveWindowsFfiLibraries()`：`--link`/`[ffi] libs` 值 → DLL 名列表（`c`/`m`/`crt`/`ucrt`/`ucrtbase` → `ucrtbase.dll`；`msvcrt` → `msvcrt.dll`；其他裸名 `foo` → `foo.dll`；`*.dll` 或 `.dll` 路径原样；ELF/静态库值 `.so`/`.a`/`.dylib`/`.lib`/`.o`/`.obj` 或带路径分隔符 → 编译期清晰错误；大小写不敏感去重；默认附加 `ucrtbase.dll`，对应 Linux 的隐式 libc/libm）。
  - 新增 `ffiWindowsSlotLabel()`：`h_ffi_slot_<sanitized symbol>`（与 `ffiPltLabel` 相同的字符清洗），作为数据槽保存 `GetProcAddress` 解析出的函数指针。
  - `externAbiTargetProblem()` 对 `x86_64-windows` 接受 `"C"`/`"win64"`（Win64 别名），拒绝 `"sysv"`/`"aapcs64"`（逐目标诊断）；不再返回旧的 "extern \"C\" functions / FFI are not supported by the x86_64-windows target yet"。
- `src/x64_codegen.cpp`（FFI 局部区域，尽量集中以便与 W3 合并）：
  - 移除 Windows 的 `extern "C"`/FFI 整体拒绝；FFI 初始化按目标分支：Windows 调 `resolveWindowsFfiLibraries` 得 `winFfiDlls_`（不再构造 ELF `DT_NEEDED`/`DT_RUNPATH` 或 `h_ffi_tcb`/`h_ffi_prev_state`）；Linux 路径逐字节不变。
  - `ensureFfiImport()`：Windows 使用数据槽标签替代 `h_plt_*`，以 0 初始化全局槽（`addGlobal`）；与 Linux 共用原型/表/`--ffi-abi` 优先级与冲突诊断；Windows 上未显式 `--ffi-abi` 覆盖时把已知 `long` 返回函数 `atol`/`labs`/`strtol` 特判为 `S32`（LLP64：Windows `long` 为 32 位，共享内建表按 LP64 记为 `S64`）。
  - `emitExternCall()`：按 `target_ == X64Target::Windows` 选择 Win64 或 System V 参数布局；返回值转换（`Int`/`Bool`/`Float`/`String`/`Unit`）两目标共用。Linux 的 `h_rt_ffi_enter`/`h_rt_ffi_leave` 桥只对 Linux 发射；Windows 无需 FS 桥（运行时线程身份走 TLS）。
  - `emitFfiRuntime()`：新增 `emitWinFfiInit()`（`emitFfiRuntime` 内 FFI-only 分支，非 FFI 程序不发射）：`h_rt_ffi_init` + `h_win_ffi_entry` + 按需的数据（DLL 名 UTF-16LE、符号名、失败消息、`h_ffi_win_dll_<i>`/`h_ffi_win_loaded_<i>`/`h_ffi_win_fail_msg` 全局）。
  - `run()` Windows 构建：导入表在 FFI 构建时追加 KERNEL32 `GetModuleHandleW`/`LoadLibraryW`/`GetProcAddress`/`FreeLibrary`（非 FFI 构建导入表逐字节不变）；PE 入口 `h_win_ffi_entry`（非 FFI 仍 `h_entry`）。
  - `emitExternCall` 之外 FFI 原型校验：对 Windows 上存在已解析 variadic 原型的 extern 声明直接 `CompileError` 拒绝（"variadic C functions are not supported by the x86_64-windows target yet ..."）。
- `src/main.cpp`：仅帮助文本/注释（Windows FFI 与 `--link` DLL 映射说明，移除"FFI 不支持"描述）；构建管线本身不变（`X64Codegen` 已复用 `NativeFfiOptions`）。**未改动** `src/sema.cpp`（`extern "win64"` 仍由 Sema 全局拒绝，见 §13.5）。
- `tests/windows/ffi/`（19 个 `.hydro` 夹具：11 个运行夹具 + 8 个编译期拒绝夹具）：
  - 运行金夹具：`crt_basic`（`strlen`/`atoi`/`abs`/`strcmp`/`strncmp`/拼接字符串/UTF-8）、`crt_math`（`sin`/`cos`/`sqrt`/`pow`/`fabs`/`floor`/`ceil`/`fma`/`ldexp`）、`link_name`（`#[link_name]` 映射 `strlen`/`atoi`，`--link msvcrt`）、`abi_override`（`--ffi-abi atoi=u32`）、`cstr_null`（`getenv` 缺失值 `NULL` → 空 String、`strerror(2)` 经典 CRT CStr 返回）、`bool_ret`（Bool 返回归一化；本地 `boolret.h`）、`bool_arg`（Bool 参数降为 0/1）、`kernel32_stack`（4 个寄存器参数 + 2 个栈参数 `MultiByteToWideChar`，`[RSP+32]`/`[RSP+40]`）、`link_path`（`--link C:/Windows/System32/ucrtbase.dll` 绝对路径）、`missing_symbol`（未解析符号启动期 panic + exit 101）、`missing_library`（无法加载 DLL 启动期 panic + exit 101）。
  - 编译期拒绝夹具（`.err` + `.flags`，无 `.out`）：`abi_sysv`、`abi_aapcs64`、`abi_win64`（Sema 全局拒绝）、`variadic`（variadic 原型）、`link_so`/`link_bad_path`（ELF/路径 `--link` 值）、`include_required`（缺 `--include`）、`bad_sig`（原型签名不匹配）。
  - 辅助头：`winkernel.h`（Win32 原型，构建主机无 Windows SDK）、`boolret.h`、`badsig.h`、`variadic.h`；运行夹具经 `.flags` 传 `--include`/`--link`/`--ffi-abi`，panic 夹具经 `.out`（空）/`.exit`（101）/`.err` 期望。
- `tests/windows/run_windows_tests.py`：夹具清单扩至 44 个（25 个 W0–W2 + 19 个 W4）；`build_windows` 读取夹具 `.flags`；`check_pe(..., ffi=)` 校验非 FFI 导入表 KERNEL32 33 + SHELL32 1（IAT 8*(34+2)=288B）与 FFI 导入表 KERNEL32 37 + SHELL32 1（IAT 8*(38+2)=320B，含 4 个动态加载函数）/桩数一致；FFI 入口校验 `h_win_ffi_entry`（`sub rsp,0x28; call h_rt_ffi_init; add rsp,0x28; jmp h_entry`）与 `h_rt_ffi_init` 的 `sub rsp,0x28` 序言、`h_entry` 序言；FFI 夹具 `.data` 检查 UTF-16LE `ucrtbase.dll` 与 `FFI: ` 消息；拒绝夹具校验 exit 1 + 诊断 + 无二进制；CLI 的 `cli/extern-rejected` 改为 `cli/ffi-builds`（`--include stdlib.h --link msvcrt` 成功构建 PE，含 4 个动态加载导入、UTF-16LE `msvcrt.dll` 与 `FFI: ` 消息）。
- `tests/x64/run_x64_tests.py`：移除 `ffi/windows-target-unsupported`；ABI 用例新增 `windows` 目标的 `sysv`/`aapcs64`/`win64` 拒绝检查；新增 `test_windows_ffi_builds`（5 个真实 `tests/x64` FFI 夹具的 Windows PE 构建 + 动态加载导入/UTF-16LE DLL 名/符号名检查，非 FFI PE 不含动态加载导入，缺 `--include`、ELF `--link`、variadic 原型 3 个拒绝诊断；共 9 项）。
- `tests/x64/ffi_libc.win.out`：记录 `tests/x64/ffi_libc.hydro` 在 Windows 上 `labs(-9000000000)=410065408` 的 LLP64 差异（Linux 为 9000000000）；Linux golden 不变。
- `tests/tools/remote_run.py`：`.env`（`KEY=VALUE` 行）注入 Linux/WSL/Windows 运行脚本（POSIX `export` / PowerShell `$env:`）；其余行为不变（兼容既有调用与 selftest）。
- `docs/WINDOWS_BACKEND.md`：本节与 §1/§5/§10 交叉引用/状态更新；README/SPEC/CHANGELOG 同步建议见 §13.6。

### 13.2 导入表与 PE 入口

- 非 FFI 构建：导入表与 W2 完全相同（KERNEL32 33 个 + SHELL32 1 个；IAT 288 字节；`.idata` 目录大小 60 字节；PE 入口 `h_entry`）；每个 fixture 的 `pe/...: imports`/`iat-dir`/`stubs`/`entry` 检查保持通过。
- FFI 构建（仅当程序声明至少一个 `extern "C"`/extern 函数时）：额外导入 4 个 KERNEL32 项 → KERNEL32 37 个 + SHELL32 1 个；IAT `8*(38+2)=320` 字节；`.text` 末尾追加 4 个 `FF 25 rel32 90 90` 桩；PE `AddressOfEntryPoint` 指向 `h_win_ffi_entry`（`sub rsp,0x28; call h_rt_ffi_init; add rsp,0x28; jmp h_entry`），`h_entry` 序列本身不变。

| DLL | 新增函数 | 用途 |
|---|---|---|
| KERNEL32.dll | GetModuleHandleW | 取已加载模块句柄（ucrtbase/msvcrt/kernel32 等已加载 DLL；失败再 `LoadLibraryW`） |
| KERNEL32.dll | LoadLibraryW | 加载 `--link` 指定的 DLL（记录所有权以便失败回滚 `FreeLibrary`） |
| KERNEL32.dll | GetProcAddress | 按 `#[link_name]`/符号名解析每个导入函数，写入 `h_ffi_slot_<symbol>` |
| KERNEL32.dll | FreeLibrary | 仅启动失败时释放本次 `LoadLibraryW` 加载的模块（成功路径不卸载） |

### 13.3 Win64 FFI 语义（与 Linux 对齐点/差异）

- **ABI 校验**：`extern "C"` 在 `x86_64-windows` 即 Win64 ABI；`extern "win64"` 在后端 `externAbiTargetProblem` 中作为别名接受，但 Sema 仍在全局拒绝 `"win64"`（"extern \"win64\" ABI is not supported yet ..."，未改 Sema，见 §13.5）；`extern "sysv"`/`extern "aapcs64"` 由后端给出逐目标诊断。
- **头文件/原型**：完全复用共享 `parseFfiHeaders`/`checkFfiSignature`：`--include`（或 `[ffi] includes`）必需；原型逐参数/返回类型校验（Int↔C 整数/指针类、Float↔`double`、Bool↔`bool`/`_Bool`、String↔`char*`、Unit↔`void`；`float` 拒绝）；不匹配为编译错误（退出 1，不写二进制）。Windows 构建主机为 Linux，`--include` 的 `string.h`/`stdlib.h`/`math.h` 来自构建主机头文件（仅供原型/ABI 推断）；Win32 原型可用本地头（如 `tests/windows/ffi/winkernel.h`）。`--ffi-abi name=kind` 覆盖优先级不变（CLI 覆盖 > 头文件原型 > 内建表 > H 声明默认）；有已解析 variadic 原型的 extern 声明在 Windows 直接拒绝。
- **`#[link_name]`**：映射 C 符号名用于 `GetProcAddress`（`tests/windows/ffi/link_name.hydro` 实测）。
- **`--link` 解析**（Windows 无 ELF 校验，不做编译期 DLL/符号检查）：见 §13.1 映射规则；`--link` 为空的 FFI 构建默认仅 `ucrtbase.dll`（对应 Linux 默认 `libc.so.6`+`libm.so.6`）；`[ffi] libs` 同规则。ELF 值（`libc.so.6`、`libfoo.so`、`fake.a`、含路径分隔符的非 `.dll` 等）编译期拒绝。
- **启动期解析**（`h_win_ffi_entry` → `h_rt_ffi_init`）：按 `--link` 顺序对每个 DLL 调 `GetModuleHandleW`，失败调 `LoadLibraryW`（成功则记 `h_ffi_win_loaded_<i>=1`；`GetModuleHandleW` 命中的记为 0，不释放）；随后对每个导入符号依次在已得模块上 `GetProcAddress`，首个非 NULL 结果写入 `h_ffi_slot_<symbol>`（0 初始化全局），全失败则 `h_rt_panic`：
  - DLL 加载失败：`panic: FFI: failed to load library '<dll>'`；
  - 符号未找到：`panic: FFI: symbol '<sym>' not found in linked DLLs (<dll1>, <dll2>, ...)`；
  - 两条路径都先对本次 `LoadLibraryW` 成功加载的模块调 `FreeLibrary`，再进入 panic（stderr + 退出码 101，与 Linux `panic: ...` 约定一致）。成功时 DLL 保持加载、不调用 `FreeLibrary`（进程生命周期内可用）；每进程仅解析一次（在 `h_main` 之前）。
- **Win64 调用点（`emitExternCall`）**：
  - 参数先按源码顺序求值进 8 字节栈槽（String 实参经 `h_rt_str_to_cstr` 复制为 NUL 结尾的 H 堆副本；Float 保留 double 位型；Unit/Never 为 0）。
  - **位置式寄存器映射**（Microsoft x64 ABI）：位置 `p`（0 起）在 `p<4` 时——Int/Bool/String 用 `RCX`/`RDX`/`R8`/`R9`，Float 用 `XMM0`..`XMM3`（不是独立的整数/浮点计数器）；`p>=4` 的参数按源码顺序写入栈 `[RSP+32+8*(p-4)]`（Float 以 double 8 字节存栈）。例：`ldexp(double, int)` → `x` 在 `XMM0`、`n` 在 `RDX`；`f(int, double, int)` → `RCX`、`XMM1`、`R8`；`MultiByteToWideChar(cp, flags, src, cb, dst, cch)` → 第 5/6 参数 `[RSP+32]`/`[RSP+40]`。
  - 每次调用都在栈上保留 Win64 要求的 **32 字节 shadow space** `[RSP..RSP+31]`（即使 ≤4 参数），有栈参数时框架大小为 `32 + align16(8*stackArgs)`；H 函数体在 `call` 前保证 `RSP%16==0`，被调 C 函数入口 `RSP%16==8`。参数装载后从数据槽加载函数指针到 `R11` 并 `call R11`（Win64 中 `R11` 为 caller-saved 且不在参数寄存器内；`RBX/RBP/RDI/RSI/R12-R15/XMM6-15` 由 C 被调方保持，H 的槽位在 RBP 帧内）。
  - 无 FS 桥：Windows 运行时线程身份用 TLS（W2），不切换 FS/TEB；`h_rt_str_to_cstr` 共享同一实现（`emitFfiRuntime` 第一段，两目标都发射）。
- **返回值**：RAX（整数/指针/Bool/CStr）或 XMM0（Float/double，位型原样）。`Int`：`S32` 符号扩展（`movsx`）、`U32`/`Bool` 零扩展低 32 位、`S64`/`U64`/`Raw` 原样；`Bool`：`mov32` 后 `test` 低 32 位 → `setne` + `movzx8`（与 Linux 路径一致；`bool_ret` 实测）；`String`：`CStr` NULL → 静态空 H String，否则 `h_rt_cstr_to_str` 复制（`cstr_null` 实测）；`Unit` → 0；`Float` → XMM0 原样。返回 ABI 与 H 声明冲突/`--ffi-abi` 非法值诊断同 Linux。
- **LLP64 差异**：Windows 上 C `long`/`unsigned long` 为 32 位（Linux 为 64 位）。共享内建表按 Linux LP64 记录 `atol`/`labs`/`strtol` 为 `S64`，Windows 后端在无显式 `--ffi-abi` 覆盖时把这三个特判为 `S32`（负值符号扩展正确）。`tests/x64/ffi_libc.hydro` 中 `labs(-9000000000)` 因实参 `Int` 被 C `long` 截断为 32 位，Windows 输出 `410065408`（Linux `9000000000`），以 `tests/x64/ffi_libc.win.out` 记录；其余 `strlen`/`atoi`/`abs`/`strcmp`/`strncmp`/拼接/UTF-8 输出与 Linux 一致。其他返回 `long` 的 C 函数请用 `--ffi-abi name=s32`（或选返回 `int64_t`/`size_t`/`long long` 的符号）。

### 13.4 验证结果

本地（ARM64 Linux 主机；`make clean && make -j4` **0 警告**）：

- `python3 tests/run_tests.py`：**618 passed, 0 failed**（与基线一致）。
- `python3 tests/windows/run_windows_tests.py`（仅本地）：**617 passed, 0 failed**（本地 25 个旧夹具 422 项 + 11 个 FFI 运行夹具 ×17 项（含 `ffi-data`）= 187 + 8 个拒绝夹具 = 8；CLI 由旧 `extern-rejected` 改为 `ffi-builds`，总数 422+187+8=617）。
- `unshare -rn bash -c 'ip link set lo up 2>/dev/null; python3 tests/x64/run_x64_tests.py'`：**299 passed, 0 failed**（原 288；新增 9 项 Windows FFI 构建/拒绝，新增 3 项 Windows ABI 拒绝，移除 1 项 `windows-target-unsupported`：288+9+3−1=299）。
- `python3 tests/x64_corpus_audit.py`：**total=200 matched=199 unsupported=1 failures=0**（不变）。
- `python3 tests/stability_smoke.py`：**44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过。
- `make test-dwarf`：**272 passed, 0 failed**；`make test-pe64`：**10 fixtures / 3802 Python checks, 0 failures**（`src/x64.cpp`/`src/x64_win.cpp`/`src/pe64.cpp` 未改）；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py`：**ALL CHECKS PASSED**。
- `python3 tests/tools/remote_run_selftest.py`：**20 passed, 0 failed**（未改动 selftest；`remote_run.py` 的 `.env` 扩展由下方真机 FFI 夹具 `tests/run/ffi_*` 与既有 Linux 夹具覆盖）。
- `bash tests/run_sanitizers.sh`：按 lead 要求跳过本地 sanitizer（合并后在 main 上统一跑）。

真实 Windows（主机 `win`；运行目录 `F:/H/hydrogen-remote`；未关闭/绕过 AV；无 360 拦截或 HIPS 事件）：

- `python3 tests/windows/run_windows_tests.py --host win --remote-dir F:/H/hydrogen-remote`：**619 passed, 0 failed**（本地 617 + `windows/fixtures` 35 个 golden 夹具（24 个 W0–W2 + 11 个 W4 FFI）+ `windows/large-196kib` 196608 字节大输出）。
- `python3 tests/tools/remote_run.py --host win --target x86_64-windows --platform windows --remote-dir F:/H/hydrogen-remote --suite x64 --filter <158 个可构建夹具>`：**158 passed, 0 failed, 0 skipped**（W2 的 152 + W4 新增 6 个 FFI 夹具：`extern`、`ffi_abi_override`、`ffi_float`、`ffi_libc`（`.win.out` 覆盖）、`ffi_link_name`、`ffi_string`）；其余 75 个 `tests/x64` 夹具仍因同步原语/原子/裸指针/系统切片/TCP 按设计被清晰拒绝。**重试记录**：该轮首次执行中途作者误在本地执行了 `make clean`（`build/hydrogen` 短暂缺失），导致第 112 个夹具起的 47 个夹具报 `local build failed: cannot run compiler`（属于测试环境操作失误，非 Windows 运行失败；前 111 个全部 PASS）；`make` 恢复后把这 47 个夹具按 3 个并行批次单独重跑，**47/47 全部 PASS**（16+16+15），合并计 158/158。
- `python3 tests/tools/remote_run.py --host win --target x86_64-windows --platform windows --remote-dir F:/H/hydrogen-remote --suite run --filter '^run/ffi_'`：**2 passed, 1 skipped**（`run/ffi_demo.hydro`、`run/ffi_link_name.hydro` 真机通过；`run/ffi_abi_aapcs64.hydro` 在 Windows 目标上按 ABI 校验拒绝，`--suite run` 非 strict 记为 skip——输出 "extern \"aapcs64\" ABI is not supported for the x86_64-windows target"）。即 `tests/run` 的 3 个 FFI 夹具中 2 个成为 Windows 可运行，1 个（`ffi_abi_aapcs64`）按设计在 Windows 上不可构建。
- W4 11 个 FFI 运行夹具在真机全部通过，覆盖：字符串参数（`strlen` UTF-8/拼接/空串）、`atoi`/`abs`/`strcmp`/`strncmp`、`ldexp` 混合位置式参数（XMM0+RDX）、`MultiByteToWideChar` 6 参数（2 个栈参数 `[RSP+32]`/`[RSP+40]`，实测 `dst=NULL,cch=0` 查询长度与 `dst=NULL,cch=999` 报错 0 区分栈参数顺序）、`fma`/`pow`/`sin`/`cos` 浮点返回、Bool 返回与 Bool 参数（0/1）、CStr NULL→空串、`strerror(2)`（`No such file or directory`）、`--ffi-abi atoi=u32`、`#[link_name]`（`--link msvcrt`）、`--link` 绝对 `.dll` 路径、未解析符号 panic（`panic: FFI: symbol 'ffi_missing_symbol_xyz' not found in linked DLLs (ucrtbase.dll)`，exit 101）、缺失 DLL panic（`panic: FFI: failed to load library 'no_such_ffi_lib_xyz.dll'`，exit 101）。
- `tests/x64` 其余真机夹具无回归；360 Safe 在本轮真机运行期间未拦截任何新 PE。

### 13.5 限制与偏差（诚实清单）

- **回调（Win64→H ABI 适配）未实现**：H 的 `extern "C"` 参数类型仍仅限 Int/Float/Bool/String（Sema/共享原型校验），无法把 H 函数作为回调指针传入 C；DLL 回调/窗口过程留待 W5/后续阶段。
- **variadic 不支持**：Win64 变参要求浮点实参同时复制到 GPR 与 XMM0-3 并依赖寄存器保存区/`va_list` 布局；Windows 上带已解析 variadic 原型的 extern 声明直接编译错误（清晰诊断）（`tests/x64` 的 `ffi_dso.hydro` 等基于固定原型；`printf`/`snprintf` 为 variadic 原型，不可在 Windows 上直接声明）。无原型的变参函数无法检测（C 头文件声明为 `f()` 时按无参处理，与共享解析器一致）。
- **无编译期 DLL/符号校验**：构建主机无法解析 Windows PE 导出表（Linux 主机无 Windows loader；本轮未实现 PE export 解析）；`--link` 拼写错误或符号名错误在**运行期启动**才 panic（exit 101，含 DLL 列表/符号名）。成功路径不校验 / 不卸载 DLL；不检查 DLL 是 32/64 位（由 Windows loader 报错，`LoadLibraryW` 失败 → `failed to load library`）。
- **`extern "win64"` 别名**：后端 `externAbiTargetProblem` 已接受 `win64`（Windows 目标），但 `src/sema.cpp` 仍全局拒绝 `"win64"`（"is not supported yet"），本轮未改 Sema（不在允许文件集）；Windows 上实际可用写法为 `extern "C"`。`tests/x64` / `tests/windows/ffi/abi_win64` 断言该清晰拒绝。
- **LLP64 `long`**：见 §13.3；`atol`/`labs`/`strtol` 特判为 `S32`；其他 `long` 返回函数需 `--ffi-abi name=s32`（或换 64 位符号）；`tests/x64/ffi_libc.hydro` 的 `labs(-9000000000)` 被 32 位 `long` 截断（`.win.out` 记录）。
- **C 类型范围**：只支持共享 FFI 标量子集（Int/Float/Bool/String/Unit；C `float` 不支持；结构体按值/指针、函数指针、`long double` 等由共享头解析器跳过或拒绝）；无裸指针/引用类型（Windows 尚无系统切片/ptr 类型）。
- **字符串**：String 实参经 `h_rt_str_to_cstr` 复制到 H 堆（NUL 结尾，C 不可 free、不回收）；每次调用分配；CStr 返回复制为 H String（NULL → 空串）；非法 UTF-8 字节原样保留（与 Linux FFI 一致，无编码转换）。C 函数写入的缓冲区指针仅能以 `Int` 传递（Windows 无裸指针 FFI 类型），不能直接读写 C 缓冲。
- **栈/返回约定**：仅覆盖标量返回（RAX/XMM0）；结构体返回/按值参数未支持；支持任意数量栈参数与混合位置（位置 0–3 寄存器、≥4 栈），实测 6 参数（2 栈）与混合 `ldexp`；未单独实测 >6 参数或 ≥5 个 Float 参数（按同一位置式规则生成，栈参数 offset `32+8*(p-4)`）。Win64 要求 32B shadow space 已满足，所有调用前 RSP%16==0。无 SEH/unwind/`.pdata`（C 异常、`longjmp` 跨 H 帧、C 回调栈展开不支持；同 W0–W2 限制）。
- **Bool 返回归一化**：测试低 32 位（`mov eax,eax; test rax,rax; setne al`，与 Linux 路径一致）；C `_Bool` 只保证低 8 位，若 C 返回 `_Bool` 且高 24 位脏可能误判——本轮 `bool_ret` 实际调用返回 `int` 的 `strcmp` 并声明为 Bool，不覆盖"真 `_Bool` 高字节脏"情形（Linux x64 FFI 同样如此）。Bool 实参降为 0/1（`bool_arg` 实测）。
- **进程/线程**：解析在 `h_main` 之前单线程完成；每个 extern 符号一个 8 字节全局槽（可写，PE `.data`），启动后即为该 DLL 函数地址；多线程同时首次调用 extern 无需解析（无竞争）。`--link` 的 DLL 在 `GetModuleHandleW`/`LoadLibraryW` 默认搜索顺序下解析（应用目录、System32、Windows 目录、PATH 等）；未实现 `LoadLibraryEx` 的 `LOAD_LIBRARY_SEARCH_*`、`SetDllDirectory`、`AddDllDirectory` 或从 exe 同目录显式加载的专用逻辑（默认搜索顺序已含应用目录，实测主机通过）。`ucrtbase.dll` 默认要求 Windows 10+（目标机 Windows 11）；未测 Windows 7/8。
- **测试范围**：真机仅在 Windows 11 (`win`) 上验证；未在 ARM64 Windows、WSL Linux 目标或 Wine 下验证；系统 DLL（`ucrtbase.dll`/`msvcrt.dll`/`kernel32.dll`）版本随系统更新可能改变（本轮结果基于 2026-12-20 主机状态）。`tests/run/ffi_demo.hydro` 依赖隐式 `ucrtbase.dll` 提供 `sin`/`cos`（`ucrtbase` 导出，实测通过）。
- **未做**：Win64→H 回调、C 结构体/数组参数、指针 FFI 类型、DLL 导出符号（仅导入）、调试/栈回溯（可选）、FFI 懒加载/卸载。

### 13.6 文档同步建议（lead 合并时）

- `README.md`：x86-64 Windows 状态更新为 "W0+W1+W2+W4"（W3 若并行合并则按实际）；特性补充 `extern "C"` FFI（KERNEL32 `GetModuleHandleW`/`LoadLibraryW`/`GetProcAddress`/`FreeLibrary`、Win64 ABI、`--include`/`--link` DLL 映射/`--ffi-abi`、`#[link_name]`）；计数更新：`tests/windows` 44 夹具（35 golden + 8 拒绝 + `winkernel.h`/`boolret.h`/`badsig.h`/`variadic.h`），`run_windows_tests.py` 本地 617 / 含真机 619；`tests/x64/run_x64_tests.py` 299/0；`remote_run.py --suite x64` 真机 158/158；`tests/run` FFI 2/3；注明限制（回调/variadic/`win64` 别名/无编译期符号校验/LLP64 `long`）。
- `docs/CHANGELOG.md`：新增 Windows W4 条目（FFI 功能、导入表 KERNEL32 37 + SHELL32 1（仅 FFI 构建）、`h_win_ffi_entry`/`h_rt_ffi_init`、Win64 位置式 ABI + shadow space + 栈参数、`--link` DLL 映射与 `FFI: ...` panic、测试计数、真机结果、限制摘要，含 `ffi_libc.win.out` 的 LLP64 差异记录）。
- `docs/SPEC.md`：无需修改（FFI 语法/ABI 语义沿用既有规范；Windows 平台差异见本文 §13.5）。
- `docs/X64_BACKEND.md`：Windows 状态引用更新为 W0+W1+W2+W4（W3 合并后按实际），交叉引用本文 §13；若其中仍有 "x86_64-windows FFI 不支持" 等过时描述一并更新。
- `docs/WINDOWS_BACKEND.md`：与 W3 Winsock（§12/§13 编号冲突时由 lead 重编号）合并；§4/§5 中"其余 75 个夹具依赖同步/原子/裸指针/TCP"在 W3 合并后按实际数量调整。

### 13.7 合并到 main 后的复验（2026-12-20，含 W3）

- W4 与 W3 合并后的 main（`9acd602`）：本地 `tests/windows/run_windows_tests.py` **729 passed, 0 failed**（W3 的 7 个 TCP 夹具 + W4 的 19 个 FFI 夹具 + 25 个 W0–W2 夹具 = 51 个夹具）；`tests/x64/run_x64_tests.py`（netns）**302 passed, 0 failed**（W3 后 294 + W4 的 9 个 FFI 构建/拒绝检查 + 3 个 ABI 拒绝检查 − 1 个已过时的 FFI 拒绝检查 = 302；`ffi/windows-target-unsupported` 已移除，因为 Windows FFI 已实现；W4 分支上另有 1 个 `windows-target-unsupported` 移除）。
- 真实 Windows（`win`，`F:/H/hydrogen-remote`，`--host win`）：`run_windows_tests.py` **731 passed, 0 failed**（本地 729 + 42 个 golden 夹具 + 196 KiB 大输出）；`remote_run.py --suite x64 --exclude '^x64/(array_patterns_|set_|sync_|systems_|tcp_dns_)'` **166 passed, 0 failed, 0 skipped**（W2 152 + W3 8 = 160，再加 W4 的 6 个可运行 FFI 夹具：`extern`、`ffi_abi_override`、`ffi_float`、`ffi_libc`、`ffi_link_name`、`ffi_string`）。
- 合并后的导入表：非 FFI → KERNEL32 33 + SHELL32 1 + WS2_32 12 = 46（3 DLL）；FFI → KERNEL32 37 + SHELL32 1 + WS2_32 12 = 50（3 DLL）。
- `run_tests` 618/0、golden 403/403、x64 corpus 200=199/1、stability 44、games 38、`make test-dwarf` 272、`make test-pe64` 3802、fmt clean。sanitizer 待最终门禁统一运行。
## 14. W5 实施结果（2026-12-20）

分支 `feat/win-w5`（基线 `main` `9acd602`，含 W0–W4；未 push）。W5 = Windows 图形/音频后端 + 三平台无头游戏 golden。

### 14.1 提交与文件

- `stdlib/gfx/win32.hydro`（新，纯 H）：Windows 窗口/呈现/输入后端。
  - User32：`RegisterClassExW`/`CreateWindowExW`/`ShowWindow`/`UpdateWindow`/`PeekMessageW`/`TranslateMessage`/`DispatchMessageW`/`PostMessageW`/`SetWindowTextW`/`GetDC`/`ReleaseDC`/`GetAsyncKeyState`/`GetCursorPos`/`ScreenToClient`/`LoadCursorW`/`AdjustWindowRectEx`；`UnregisterClassW`/`DestroyWindow` 清理。
  - GDI32：`CreateDIBSection`（32bpp top-down，`biHeight=-h`）+ `CreateCompatibleDC` + `SelectObject` + `BitBlt(SRCCOPY)` + `DeleteObject`/`DeleteDC`；`StretchDIBits` 在 `win32_min.h` 声明但当前用 `BitBlt`。
  - 呈现：`win32_present(win, bg, cmds, images)` 用纯 H `gfx_render` 生成 Canvas 后 `win32_present_canvas` 按 2 像素/8 字节写入 DIB 并 `BitBlt`（GDI 忽略 alpha；RGB 与无头逐像素一致）。
  - 输入：`GetAsyncKeyState` 轮询 `win32_vk_list()`（方向键/Esc/Enter/Tab/Backspace/Space/Shift/Ctrl/Alt/Home/End/PgUp/PgDn/0-9/A-Z；`win32_key_from_vk` 映射到 `GFX_KEY_*` 逻辑键）、边沿检测状态保存在 malloc 的 C state block（值拷贝共享）、`GetCursorPos`+`ScreenToClient` 鼠标移动、左/中/右键；无滚轮/IME。
  - 窗口：固定大小样式 `0x00CA0000`（`WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX`），`AdjustWindowRectEx` 保证客户区恰为 `w×h`；`WM_CLOSE`/`WM_DESTROY` → `WM_QUIT` → `InputEvent::Quit`（`win32_pump_messages`）；`win32_request_close` 供测试/脚本关闭。
  - 辅助：`win32_alloc_zero`（+8 字节尾填充）、`win32_w64/r64/w8/r8`（对齐 8 字节读改写字节访问，支持 0..255）、`win32_i32`、`win32_wide_alloc/wide_at/wide_free`（`MultiByteToWideChar(CP_UTF8)`）、`win32_available()`（`GetTickCount() != 0`；Linux 上桩返回 0 → false）、`win32_dummy()`、`win32_last_error_text()`。
- `stdlib/gfx/winmm.hydro`（新，纯 H）：WinMM `waveOut` 后端。
  - `waveOutOpen(WAVE_MAPPER, CALLBACK_NULL)`、`waveOutPrepareHeader`/`waveOutWrite`/`waveOutUnprepareHeader`/`waveOutReset`/`waveOutClose`、`waveOutGetNumDevs`。
  - 输出 PCM 立体声 S16_LE；`WAVEFORMATEX`/`WAVEHDR` 按 x64 布局用原始字节写入；每次写入 malloc S16 缓冲（`gfx_audio_sat16`，字节写入）+ 48 字节 `WAVEHDR`，8 槽异步环（C state block 共享）；环满时等待最旧头 `WHDR_DONE`（`sleep_ms(1)` 轮询，上限后 `waveOutReset` 重试）再 unprepare/free；`winmm_drain` 等全部完成；`winmm_close` reset+free+close。
  - 设备：`"default"` → `WAVE_MAPPER`（`0xFFFFFFFF`）、`"null"` → 纯 H 静默 sink（不调用 WinMM，`write` 返回帧数，`drain/close` no-op；无头 golden 用）、数字 → waveOut 设备 id、其他 → 清晰 `Err("winmm: unknown waveOut device ...")`；打开失败 `Err("winmm: cannot open waveOut device '<dev>' (<reason>)")`（含 `bad device id`/`all waveOut devices are in use`/`no audio driver` 等映射）。
- `stdlib/gfx/win32_ffi.windows.hydro`（新）：Win32 `extern "C"` 声明（KERNEL32/USER32/GDI32/WINMM + 保留运行时符号 `h_win_wndproc_addr`）。平台门控：Windows 目标绑定 W4 FFI，其他目标被 `src/main.cpp` 改写为零返回值 H 桩。
- `stdlib/gfx/win32_min.h`（新）：最小 Win32 原型（供 FFI 扫描器校验签名/推断 ABI；无 Windows SDK 依赖）。
- `stdlib/gfx/backend.hydro`（新，可移植）：`GfxWindow`（kind 0=X11/1=Win32）、`GfxAudioOut`（kind 0=ALSA/1=WinMM）、`gfx_backend_is_windows()`、`gfx_window_open/poll/present/close/set_title`、`gfx_audio_off_value/open/write/drain/close`；按 `win32_available()` 在运行期选择 X11/ALSA 或 Win32/WinMM。
- `stdlib/gfx/x11_ffi.linux.hydro` / `alsa_ffi.linux.hydro`（新）：从 `x11.hydro`/`alsa.hydro` 拆出的 Xlib/ALSA `extern "C"` 声明（`.linux.hydro` 平台门控）；`x11.hydro`/`alsa.hydro` 的 H 实现/API/测试不变；新增 `x11_dummy()` 供 `backend.hydro` 占位。
- `src/main.cpp`：新增 `gatePlatformExterns()`（`loadFile` 在解析后、合并前调用；按当前构建目标把"另一平台"的 `.linux.hydro`/`.windows.hydro` 模块中的 `extern "C"` 声明改写为返回零值（Int 0 / Bool false / Float 0.0 / String "" / Unit）的普通 H 函数，清空 `extern_abi`/`link_name`）。`compileToNative`/`cmdCheck` 传入目标。这样 ARM64 native、x86-64 Linux、x86_64-windows 三种后端看到的程序形状一致，不需要修改 `native_codegen.cpp`/`native_ffi.cpp`。
- `src/x64_codegen.cpp`：
  - 启用 Windows 上的 unsafe/裸指针/volatile/布局/repr 切片：`run()` 不再对 Windows 调用 `rejectSystemsConstructs()`；`checkValueTypeRec` 的 Pointer 分支与 `emitPointerMethod` 去掉 Windows 拒绝；原子/同步/数组模式/`Set`/系统钩子拒绝保留。
  - 平台门控/GFX 构建识别（`winGfx_`）：目标为 Windows 且存在来自 `*.windows.hydro` 模块的 `extern` 声明时发射 gfx 运行时；其他 PE 逐字节不变。
  - `emitWinGfxRuntime()`：发射 Win64 WndProc thunk `h_win_wndproc`（`WM_CLOSE`→`DestroyWindow`；`WM_DESTROY`→`PostQuitMessage(0)`；`WM_ERASEBKGND`→返回 1；其余→`DefWindowProcW`）与地址 helper `h_win_wndproc_addr`；`ensureWinGfxImport()` 为 `DefWindowProcW`/`DestroyWindow`/`PostQuitMessage` 追加 W4 FFI 槽（数据槽，不改 PE 静态导入表）。
  - `emitExternCall()`：保留符号 `h_win_wndproc_addr` 直接 `call h_win_wndproc_addr`，不进入 FFI 导入表/不要求头文件原型。
- `examples/games/{snake,tetris,pong}.hydro`：`import x11.hydro` → `import backend.hydro`；交互循环 `x11_open/poll_events/present/close` → `gfx_window_open/poll/present/close`；使用时/注释补充 Windows 构建命令。游戏逻辑、headless 流程、golden 输出不变。
- `examples/games/game_common.hydro`：`import alsa.hydro` → `import backend.hydro`；`GameAudio.alsa: AlsaOut` → `GameAudio.audio: GfxAudioOut`；`gfx_audio_alsa_open/write/drain/close` → `gfx_audio_open/write/drain/close`；离线/默认路径仍不打开设备；Linux 错误文本不变。
- `tests/games/run_game_tests.py`：新增 `--windows-host HOST` / `--windows-remote-dir DIR` 模式（复用 `tests/tools/remote_run.py` 的 `Remote`/`windows_run_script`/`windows_command_line`）：跨平台构建 3 个 PE、校验 PE 内 DLL 名、在真机跑 6 个无头 golden（default+scripted）与 3 个 `--audio --audio-device null` golden；新增 `tests/games/golden/{snake,tetris,pong}_audio_null.out`（Linux 生成、真机逐字节匹配）。本地默认仍为 38 项。
- `tests/windows/gfx/`（新）：`win32_selftest.hydro` + `.out` + `.flags`（确定性自测 + 真实窗口/DIB 像素回读/WM_CLOSE→WM_QUIT + x11 桩错误，真机 golden）、`hardware_probe.hydro` + `.flags`（窗口/输入轮询 + waveOut default/null/bad device 探测，非 golden，由 `--host` 检查）。
- `tests/windows/run_windows_tests.py`：夹具 51 → 53（新增 `gfx/win32_selftest`（golden）与 `gfx/hardware_probe`；25 W0–W2 + 7 W3 + 19 W4 + 2 W5）；`FFI_FIXTURES` 纳入 `gfx/*`（FFI 构建的 PE 结构检查）；新增 `pe/<name>: gfx-data` 检查（UTF-16LE `kernel32/user32/gdi32/winmm/ucrtbase` 在 `.data`，不得泄漏 `X11.dll`/`asound.dll`）；`--host` 新增 `windows/gfx-hardware-probe`（通过 `remote_run.Remote` 运行并接受 `window: ok` 或 `window: err=win32:...`、`audio_default: open kind=1` 或 `audio_default: err=winmm:...`，要求 exit 0、无 panic、null sink/bad device 行符合预期）。
- `tests/x64/run_x64_tests.py`：`test_windows_systems_reject` 移除指针/repr 两项（它们已启用），保留原子/数组模式/`Set`/系统钩子拒绝；新增 `test_windows_systems_builds`（7 个指针/布局/volatile/repr 夹具为 Windows 构建 PE 32+，真实 Windows 运行与 Linux golden 逐字节一致）。
- `docs/GAME_DEV.md`：§7/§8/§9/§12/§13 同步 + 新增 §14 Windows backend（构建运行、API、平台选择与 WndProc thunk、呈现/输入/音频语义、测试计数、待手动桌面清单、限制）。
- `docs/WINDOWS_BACKEND.md`：本节 + 顶部状态/§1/§2/§4/§5 更新（W0–W5 已实现；交互桌面验证 pending）。

### 14.2 导入、构建与 PE 不变性

- **Windows gfx 构建命令**（在 Linux/ARM64 主机交叉编译）：
  `hydrogen build examples/games/snake.hydro --target=x86_64-windows -o snake.exe --include stdlib/gfx/win32_min.h --link kernel32 --link user32 --link gdi32 --link winmm`
  （`--link` 映射为 DLL 列表 `kernel32.dll, user32.dll, gdi32.dll, winmm.dll` + 隐式 `ucrtbase.dll`；**不要**传 `--link X11 --link asound`）。
- **Linux 构建命令不变**：`--include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h --link X11 --link asound`；`win32_ffi.windows.hydro` 的 extern 被改写为 H 桩，不读取 `win32_min.h`、不链接任何 Win32 DLL。
- **PE 导入表不变**：W5 不新增任何静态 PE 导入（仍为 KERNEL32 33 或 FFI 构建 37 + SHELL32 1 + WS2_32 12）；user32/gdi32/winmm 的函数经 W4 FFI 在启动期由 `h_rt_ffi_init` 调 `GetProcAddress` 解析并写入 `.data` 的 `h_ffi_slot_<symbol>` 槽（每符号 8 字节）。`--link` 的 4 个 DLL 名以 UTF-16LE 存入 `.data`（`gfx-data` 检查），`FFI: ...` panic 消息同理。
- **WndProc thunk**：`h_win_wndproc` 是 `.text` 中的原生 Win64 代码，通过保留符号 `h_win_wndproc_addr()` 返回其地址给纯 H（`WNDCLASSEXW.lpfnWndProc`）。它只经 FFI 数据槽调用 `DefWindowProcW`/`DestroyWindow`/`PostQuitMessage`，`h_win_wndproc_addr` 不进入 import/slot 表。thunk 仅当程序声明来自 `*.windows.hydro` 的 extern 时发射（`winGfx_`），因此非 gfx 的 W0–W4 PE（含 W4 FFI 夹具）逐字节不变。
- **平台门控 FFI 模块**（`src/main.cpp`）：`.linux.hydro`/`.windows.hydro` 文件中的 `extern "C"` 在另一目标被改写为零返回值 H 函数（参数保留、类型由 Sema 校验）；对 wf 构建，`x11_open()` 在 Windows 上返回 `Err("x11: cannot open display ...")`（`win32_selftest.out` 实测），`win32_open()` 在 Linux 上不会被选择（`win32_available()` 为 false）。
- **unsafe/裸指针切片**：`systems_raw_ptr_*`/`systems_ptr_*`/`systems_volatile`/`systems_repr_dyn`/`systems_layout_queries` 现在在 Windows 构建并在真机与 Linux golden 逐字节一致；`systems_atomic_*`/`systems_ordering_*`/`systems_raw_alloc*`/`systems_panic_handler*`/`systems_allocator_*`/`systems_oom_*`、`array_patterns_*`、`set_*`、`sync_*` 仍以原有 `not supported by the x86_64-windows target yet` 诊断拒绝（不写二进制）。
- **gfx 构建依赖**：`cptr.hydro` 的 `malloc/free/memset/memcpy/memmove` 由 `ucrtbase.dll` 提供（所有 Windows FFI 构建默认链接）；`h_win_wndproc` 的 3 个 User32 符号由 gfx 运行时通过 `ensureWinGfxImport` 解析（要求 `--link user32`；缺失时启动期 `panic: FFI: failed to load library 'user32.dll'` 或 symbol 未找到，exit 101）。
- **头文件校验**：Windows 构建用 `win32_min.h` 校验 `win32_ffi.windows.hydro` 中所有带原型的声明（指针参数以 `void*`/`const void*` 对应 H `Int`，`const char*` 对应 H `String`；`h_win_wndproc_addr` 为运行时保留符号，无原型、跳过校验）。

### 14.3 语义（窗口/输入/呈现/音频）

- **窗口创建**：`RegisterClassExW`（`WNDCLASSEXW` 80 字节：`cbSize=80`，`style=CS_HREDRAW|CS_VREDRAW`，`lpfnWndProc=h_win_wndproc_addr()`，`hInstance=GetModuleHandleW(0)`，`hCursor=LoadCursorW(0, IDC_ARROW)`，`lpszClassName="HydrogenGfxWindowClass"`）→ `AdjustWindowRectEx` → `CreateWindowExW(0, cls, title, 0x00CA0000, CW_USEDEFAULT, CW_USEDEFAULT, outerW, outerH, 0, 0, hinst, 0)` → `ShowWindow(SW_SHOW)`（忽略返回值：Win32 返回"之前是否可见"，Session 0 下为 0 但窗口已创建）→ `UpdateWindow` → `GetDC` + `CreateDIBSection(32bpp, biHeight=-h)` + `CreateCompatibleDC` + `SelectObject` → `ReleaseDC`。任一步失败都释放已得资源并返回 `Err("win32: ... (error N)")`；`w<=0||h<=0||>4096` 直接 `Err("win32: invalid window size ...")`。
- **消息/退出**：`PeekMessageW(0,0,0,PM_REMOVE)`（每帧上限 256）→ `TranslateMessage` + `DispatchMessageW`（触发 thunk）；`WM_QUIT` → `win32_pump_messages` 返回 true → `InputEvent::Quit`。`win32_poll_events` 在消息之后轮询键盘/鼠标（顺序：方向键/Esc/Enter/Tab/Backspace/Space/Shift/Ctrl/Alt/Home/End/PgUp/PgDn/0-9/A-Z，然后鼠标位置/按钮）。
- **呈现**：Canvas 像素 0xAARRGGBB，写 DIB 时 `& 0x00FFFFFF`（高字节 0），按 `(a | b<<32)` 8 字节写入（奇数总像素尾部 4 字节 `memcpy`）；`BitBlt(hdc, 0,0,w,h, memdc, 0,0, SRCCOPY)`；`ReleaseDC`。`win32_present_canvas` 在 `canvas.w != win.width || canvas.h != win.height` 时为空操作（游戏窗口与 Canvas 同尺寸）。
- **音频**：`winmm_open` 校验采样率（8000..192000）；`WAVEFORMATEX`（PCM=1，2 声道，16 位，block align 4，avg bytes=rate*4）；`waveOutOpen(ptr_to_hwo, dev_id, fmt, 0, 0, 0)`；`winmm_write` 依 `samples.len()/2` 帧分配 `frames*4` 字节（+8 尾填充）+ 48 字节 `WAVEHDR`，prepare/write 后入环；`drain` 等待全部 `WHDR_DONE`；`close` reset/unprepare/close/free。`"null"` sink 不调用 WinMM，`write` 直接返回帧数。错误文本见 §14.1。`GameAudio` 的 `audio frames=... hash=...` 摘要与 Linux 完全一致（真机 `snake`/`tetris`/`pong` 的 `*_audio_null.out` 逐字节匹配）。
- **平台选择**：`backend.hydro` 在运行期调用 `win32_available()`（Windows 上 `GetTickCount() != 0`；Linux 桩返回 0）。跨平台源码同一份；headless 路径不调用任何窗口/音频函数。
- **错误路径**：窗口/音频失败均返回清晰 `Err`（不 panic）；`--interactive` 失败打印 `<game>: win32: ...`（或 X11 错误）并退出 1；音频失败打印 `<game>: winmm: ...` 并退出 1（与 Linux `alsa:` 行为对齐）。FFI DLL/符号缺失仍按 W4 在启动期 panic（exit 101）。

### 14.4 验证结果

本地（ARM64 Linux 主机；`make clean` 后重新构建，0 警告）：

- `python3 tests/run_tests.py`：**618 passed, 0 failed**（不变）。
- `unshare -rn bash -c 'ip link set lo up 2>/dev/null; python3 tests/x64/run_x64_tests.py'`：**307 passed, 0 failed**（基线 302；移除 2 个指针/repr 拒绝项，新增 7 个 Windows systems 构建项）。
- `python3 tests/x64_corpus_audit.py`：**total=200 matched=199 unsupported=1 failures=0**（不变）。
- `python3 tests/windows/run_windows_tests.py`（仅本地）：**765 passed, 0 failed**（基线 729；2 个新 gfx 夹具各 16 项 PE 结构/build + 2 项 `gfx-data` + 2 项 `ffi-data` = +36）。
- `python3 tests/games/run_game_tests.py`：**38 passed, 0 failed**（不变）。
- `./build/hydrogen fmt --check --quiet`：通过；`python3 tests/stability_smoke.py`：**44 cases, 0 failures**；`make test-dwarf`：**272 passed, 0 failed**；`make test-pe64`：**10 fixtures / 3802 Python checks, 0 failures**；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py`：**ALL CHECKS PASSED**。
- 跳过本地 sanitizer（按 lead 要求，合并后统一运行）。

真实 Windows（主机 `win`；运行目录 `F:/H/hydrogen-remote`；未关闭/绕过 AV；无 360 拦截）：

- `python3 tests/games/run_game_tests.py --windows-host win --windows-remote-dir F:/H/hydrogen-remote`：**51 passed, 0 failed** = 本地 38 + Windows 13（`win/build/{snake,tetris,pong}` 3 项、`win/pe/gfx-dlls` 1 项、6 个无头 golden：`snake_default`/`tetris_default`/`pong_default`/`snake_script`/`tetris_script`/`pong_script` 与 `tests/games/golden/*.out` 逐字节一致、3 个 `--audio --audio-device null` 摘要 `snake/tetris/pong_audio_null` 逐字节一致）。即三示例默认+脚本化无头输出在 Windows 与 Linux golden 完全一致（`frame=... hash=...`、`final ...`、`goal/gameover/restart` 行）。
- `python3 tests/windows/run_windows_tests.py --host win --remote-dir F:/H/hydrogen-remote`：**768 passed, 0 failed**（本地 765 + `windows/fixtures` 44 个 golden 夹具（含 `gfx/win32_selftest`）+ `windows/large-196kib` + `windows/gfx-hardware-probe`）。
- `python3 tests/tools/remote_run.py --host win --target x86_64-windows --platform windows --remote-dir F:/H/hydrogen-remote --suite x64 --exclude '^x64/(array_patterns_|set_|sync_|tcp_dns_|systems_(allocator_|atomic_|oom_|ordering_|panic_|raw_alloc))'`：**173 passed, 0 failed, 0 skipped**（166 个 W4 可运行夹具 + 7 个新解锁的 systems 指针/布局/volatile/repr 夹具；其余 53 个不可构建夹具与 7 个 `tcp_dns_*` 按设计排除）。
- `tests/windows/gfx/win32_selftest.hydro` 真机输出（golden `tests/windows/gfx/win32_selftest.out`）：`platform: windows=true available=true`；`mem: u64=1122334455667788 u64b=0a0b0c0d0e0f1011 u8=90 i32neg=-2`；`wide: units=72 105 0 nul=true`；21 行 `vk 0x... -> ...` 映射；`kernel: tick=true hinst=true`；`window: ok kind=1 size=64x48`；`dib: b0=0010203000102030 ok=true hash=3c00d416a84a6fa9`；`pump: clean_before=false`；`close: quit=true quit_again=false`（验证 WndProc thunk 的 WM_CLOSE→DestroyWindow→WM_DESTROY→PostQuitMessage→WM_QUIT 全链路）；`x11: err=x11: cannot open display (is DISPLAY set and an X server running?)`（平台门控桩）。
- `tests/windows/gfx/hardware_probe.hydro` 真机输出（Session 0，隐藏窗口站）：`platform: windows=true`；`window: ok`；`window: presented poll_events=0 client=160x100`；`waveout: num_devs=1`；`audio_default: open kind=1 rate=44100`；`audio_default: wrote=4410`；`audio_default: drain_ok=true`；`audio_null: wrote=4410`；`audio_null: drain_ok=true`；`audio_bad: err=winmm: unknown waveOut device 'hydrogen_no_such_device' (use 'default', 'null', or a numeric device id)`；`probe: exit=0`。**结论**：OpenSSH（Session 0）下 `RegisterClassExW`/`CreateWindowExW`/`ShowWindow`/`GetDC`/`CreateDIBSection`/`BitBlt` 与 `waveOutOpen`/`PrepareHeader`/`Write`/`drain` **均成功**（窗口创建在 Session 0 的隐藏 window station 成功，但不可见；音频设备枚举到 1 个设备且写入/排空成功，但不可听）。窗口创建失败时探针也优雅返回 `window: err=win32: ...` 并以 0 退出。
- **交互桌面验证：pending**（见 §14.5；不声称已通过）。

### 14.5 手动交互桌面验证清单（pending）

SSH OpenSSH 服务运行在 Session 0：窗口在隐藏窗口站创建、不会显示在用户桌面；音频即使 `waveOutOpen` 成功也无法通过 SSH 听到。自动化已验证：无头像素 golden 跨平台逐字节一致；窗口创建/DIB 像素复制/消息循环/WM_CLOSE→退出链路与 WinMM API 全部返回成功；但**真实可见窗口、键盘/鼠标交互与可听输出需在 Windows 交互桌面手动验证并记录**（当前状态：**pending interactive desktop validation**）：

1. 在 Linux/ARM64 主机构建三个 PE 并复制到 Windows 桌面（或 `scp` 到本机目录后双击/在控制台运行）：
   `hydrogen build examples/games/snake.hydro --target=x86_64-windows -o snake.exe --include stdlib/gfx/win32_min.h --link kernel32 --link user32 --link gdi32 --link winmm`（tetris/pong 同理）。
2. 控制台运行 `snake.exe --headless --frames 90`：输出应与 `tests/games/golden/snake_default.out` 逐字节一致（与控制台代码页无关的 ASCII 输出；文件重定向比较更可靠）。
3. `snake.exe --interactive`：出现 288×208 标题 "Hydrogen Snake" 窗口，立即绘制深色背景、HUD（`SCORE 0`/`LEN 3`）、边框、蛇与食物；方向键/WASD 转向且不能反向；吃食物 `SCORE` 增加；撞墙/撞自己显示 GAME OVER；`R` 重新开始；`Esc` 退出（退出码 0）；点击窗口关闭按钮干净退出（WM_CLOSE→thunk→WM_QUIT）。
4. `tetris.exe --interactive`：标题 "Hydrogen Tetris"；左右移动、Up 旋转、Down 软降、满行消除并增加 SCORE/LINES、顶出显示 GAME OVER、`R` 重开。
5. `pong.exe --interactive`：标题 "Hydrogen Pong"；Up/Down 控制青色左桨、红色 CPU 桨跟随球、进球更新比分、先到 5 分显示胜负覆盖层、`R` 重开、`Esc` 退出。
6. 三个游戏加 `--audio` 运行交互模式：吃到食物/消行/击球等事件应能听到对应短音（扬声器）；`--headless --audio --audio-device null` 保持静音并打印确定性摘要。
7. 遮挡/移动窗口后下一帧应正确重绘（每帧 BitBlt；无 Expose 处理）。
8. `--headless`（默认）不得闪现窗口或打开音频设备（SSH 下可运行即证明）。
9. 记录验证结果（Windows 版本、日期、通过/失败、任何视觉/音频问题）到本节；**在记录之前保持 "pending"**。

### 14.6 限制与偏差（诚实清单）

- **交互桌面验证 pending**：见 §14.5；SSH Session 0 只验证无头渲染/逻辑、API 成功与消息/退出链路，不验证窗口可见性、键盘/鼠标交互与可听输出。
- **窗口**：固定客户区大小（不可缩放，无 WM_SIZE 处理）；无最小化/还原状态处理、无全屏、无多窗口、无 vsync；默认系统光标；`WM_PAINT` 交给 `DefWindowProcW`（每帧循环重绘）；`SetCapture`/鼠标捕获未用。
- **输入**：仅 `GetAsyncKeyState` 轮询表中按键（字母/数字/方向键/命名的特殊键）；无滚轮（`WM_MOUSEWHEEL` 未处理）、无 IME/文本输入（仅 ASCII 可打印字符由 `KeyDown` 进入 `chars`）、无按键自动重复区分、无逐窗口焦点过滤（读取桌面物理键状态）；鼠标坐标为 `ScreenToClient` 客户区坐标。
- **呈现**：GDI 仅做 DIB→窗口的 `BitBlt`；alpha 混合在软件光栅化阶段完成，屏幕上 GDI 忽略 alpha（无头 Canvas/PNG 保留 alpha）；`StretchDIBits` 仅在 `win32_min.h` 声明，未使用；无 GPU 加速/缩放（窗口不可缩放）。
- **音频**：仅 WinMM `waveOut`；`WAVE_MAPPER` 或数字设备 id，立体声 S16_LE，默认 44.1 kHz，8 槽异步环；除混音器增益外无音量控制、无设备枚举（仅 `waveOutGetNumDevs`）、无回调/低延迟调优、无实时节拍（无头按设备/环速度尽量快泵帧）；`"null"` 是纯 H 静默 sink（不调用 WinMM）；真实扬声器输出待桌面验证。
- **FFI/DLL**：沿用 W4：无编译期 DLL/符号校验；缺失 DLL/符号启动期 panic（exit 101）；gfx 构建动态链接 `kernel32.dll`/`user32.dll`/`gdi32.dll`/`winmm.dll` + 隐式 `ucrtbase.dll`（`cptr.hydro` 的 libc 内存函数由 `ucrtbase.dll` 提供）；未做 `LoadLibraryEx` 搜索标志、`SetDllDirectory` 等。
- **后端实现**：纯 H 原始内存访问假设小端 x86-64 且 malloc 缓冲 8 字节对齐/尾填充 8 字节（`win32_alloc_zero`）；窗口上限 4096×4096（与 Canvas 限制一致）；`WinAudioOut` 拷贝共享设备/环状态，只 close 一次；`open` 失败路径与 `close` 幂等均在 H 侧处理。
- **切片范围**：Windows 启用了 unsafe/裸指针/volatile/布局/repr；原子/`Ordering`/`fence` 与 `Mutex`/`RwLock`/`Condvar`/`Once`、数组模式、`Set<T>`、no_std 风格系统钩子（`#[panic_handler]`/`#[global_allocator]`/`raw_alloc`/`raw_free`）仍拒绝（保留原诊断）；这超出 W5 任务范围，列为后续工作。
- **平台门控约定**：`.linux.hydro`/`.windows.hydro` 后缀是前端（`src/main.cpp`）的约定；`.hydro` 模块被复制并改名后会失去门控（按普通 extern 处理）。当前约定仅用于 `stdlib/gfx/` 的平台 FFI 模块。
- **测试范围**：真机仅 Windows 11 (`win`)；未在 ARM64 Windows、Wine、Windows 7/8 验证；`hardware_probe.hydro` 的 Session 0 结果（window/audio API 成功）依赖该主机的服务会话环境，桌面环境的真实可见/可听需按 §14.5 手动确认。
- **未做**：滚轮/IME/多窗口/全屏/缩放/vsync；Win32 定时器；GDI 路径的 `StretchDIBits`；WinMM 回调/流式低延迟；Arm64 Windows；回调型 FFI（WndProc 由原生 thunk 实现，通用 H→C 回调仍不支持，见 §13.5）。

### 14.7 文档同步建议（lead 合并时）

- `README.md`：x86-64 Windows 状态更新为 "W0–W5 完成（W5 图形/音频：User32/GDI32/WinMM + 无头游戏 golden；交互桌面验证待手动确认）"；特性列表补充纯 H `win32.hydro`/`winmm.hydro`/`backend.hydro`、`.linux.hydro`/`.windows.hydro` 平台门控 FFI、unsafe/raw-pointer/volatile/layout/repr 在 Windows 启用（atomics/sync/array-pattern/Set/hooks 仍拒绝）；计数更新：`tests/windows` 53 夹具（25 W0–W2 + 7 W3 + 19 W4 + 2 W5 gfx = 53；43 个 golden 夹具），`run_windows_tests.py` 本地 765 / 真机 768；`tests/x64/run_x64_tests.py` 307/0；`tests/x64` 真机可运行 173；`tests/games` 本地 38 / 含 `--windows-host` 51；三示例无头 golden 与 `--audio --audio-device null` 摘要跨平台逐字节一致；注明交互桌面验证 pending、Session 0 下窗口创建/音频 API 成功但不可见/不可听。
- `docs/CHANGELOG.md`：新增 Windows W5 条目（Windows 图形/音频后端：`win32.hydro`/`winmm.hydro`/`backend.hydro`/`win32_ffi.windows.hydro`/`win32_min.h`、User32/GDI32 32bpp DIB+BitBlt、`GetAsyncKeyState`/`GetCursorPos` 输入、WinMM `waveOut` 8 槽环 + `"null"` sink、Win64 WndProc thunk `h_win_wndproc`/`h_win_wndproc_addr`、平台门控 `.linux.hydro`/`.windows.hydro`、unsafe/指针切片在 Windows 启用、示例迁移到 `backend.hydro`、计数与真机结果、限制与待交互桌面验证）。另建议顺带补记 W4 合并后状态（若 CHANGELOG 尚无 W4）。
- `docs/SPEC.md`：语言规范无需修改（`unsafe`/裸指针/volatile/布局/repr 的语义沿用 §14，只是 Windows 目标也支持；目标支持列表更新：x86-64 Windows 现支持系统编程切片中的 unsafe/裸指针/volatile/布局/repr，原子/同步/数组模式/Set/系统钩子仍不支持；`.linux.hydro`/`.windows.hydro` 为构建约定而非语言语法，可只在 COMPILER/GAME_DEV 说明）。
- `docs/1.0_PLAN.md`：§3.2/§3.4 表格与 §11.4 进度：Windows W0–W5 完成（W5 = User32/GDI32/WinMM + 三示例无头 golden 真机通过；真实窗口/音频交互桌面验证 pending）；§8 checklist "小游戏在三平台运行" 标注"无头金标三平台一致；Windows 交互桌面验证 pending"；计数更新。
- `docs/CROSS_PLATFORM.md`：§2 目标矩阵行、§5.3（Windows 后端实现为纯 H `win32.hydro`/`winmm.hydro` 经 W4 FFI 动态绑定；WndProc 为原生 thunk；`backend.hydro` 可移植选择；`--include win32_min.h --link kernel32 --link user32 --link gdi32 --link winmm`）、§6.11/§7.3 真机记录（Session 0 下窗口/音频 API 成功但不可见/不可听；交互桌面 pending）、§9 测试矩阵与 C2 里程碑（W4–W5 完成）。
- `docs/RELEASE_CHECKLIST.md`：远程门禁计数更新（`tests/windows/run_windows_tests.py --host win` 768；`tests/games` 本地 38 / Windows 51；`tests/x64` Windows 可运行 173）；游戏/图形条目注明 W5 后端已实现、Windows 交互桌面手动验证仍 pending（SSH Session 0 不算窗口/音频交互验证）；`run_windows_tests.py` 53 夹具。
- `docs/X64_BACKEND.md`：Windows 状态行同步为 W0–W5（W4/W5 已实现，引用 WINDOWS_BACKEND §13–§14；unsafe/裸指针/volatile/布局/repr 在 Windows 启用，atomics/sync 仍拒绝）。
- `docs/ROADMAP.md` / `docs/STDLIB.md`：如提及 Windows gfx/WinMM "待做" 一并更新为 W5 已实现（交互桌面验证 pending）。

### 14.8 合并到 main 后的复验（2026-12-20，W0–W5 全部合入）

- 合并 `feat/win-w5` 后的 main：本地 `tests/run_tests.py` 618/0、golden 403/403、`tests/x64/run_x64_tests.py`（netns）**307/0**（234 夹具 + 7 `ffi/` + 12 FFI 元数据/负例 + 21 CLI/ELF + 33 Windows 构建/拒绝检查）、`tests/x64_corpus_audit.py` 200=199/1/0、`tests/windows/run_windows_tests.py` **765/0**（53 夹具）、`tests/games/run_game_tests.py` 38/0、`make test-dwarf` 272、`make test-pe64` 3802、stability 44、x64_selftest、remote_run_selftest 20；fmt clean。
- 真实 Windows（`win`，`F:/H/hydrogen-remote`）：`run_windows_tests.py --host win` **768/0**；`tests/games/run_game_tests.py --windows-host win` **51/0**（3 PE builds + 1 PE DLL check + 6 headless goldens + 3 `--audio null` summaries）；`remote_run.py --suite x64 --exclude '^x64/(array_patterns_|set_|sync_|tcp_dns_|systems_(allocator_|atomic_|oom_|ordering_|panic_|raw_alloc))'` **173/0/0**。
- WSL2 真实 x86-64 内核对 W4 合并后 main 的验证（`6a0a269`）：`--suite x64 --exclude 'extern|ffi_|tcp_dns'` **220/0/0**，`--suite corpus --exclude 'ffi_'` **182/0/0**（docker-desktop 无 glibc/ld.so，动态 FFI 夹具不在其列）。
- 交互桌面人工验证仍 pending（W5 §14.5 清单）；x86-64 裸机未测（WSL2 真实内核已验）；sanitizer 待最终发布门禁统一运行。
