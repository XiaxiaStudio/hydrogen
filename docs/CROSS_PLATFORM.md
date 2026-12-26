# Hydrogen 跨平台设计与 SSH→Windows 真机验证

> 状态：**规划/设计文档**（2026-12-19）。相关：[1.0_PLAN.md](1.0_PLAN.md)、[X64_BACKEND.md](X64_BACKEND.md)、[PE64_DESIGN.md](PE64_DESIGN.md)、[ROADMAP.md](ROADMAP.md)、[COMPILER.md](COMPILER.md)。
>
> 当前实现：Linux ARM64 完整（Tier 1；语言核心、并发、同步原语、网络、FFI、JSON、test 模式、Box/dyn/关联类型/迭代器/数组模式/Set/系统编程 L0 切片与钩子、调用约定/`#[link_name]`、游戏无头/音频库、标准库 L1 模块）；Linux x86-64 阶段三 e 完成（全语言面：Map、IO/JSON、线程/Channel/TLS/test 模式、TCP/DNS/IPv6、FFI/动态 ELF、Box/dyn/range/struct/数组模式、迭代器协议、关联类型/泛型 trait 方法、同步原语、系统编程切片与钩子、Set、调用约定/`#[link_name]`；307 项 x64 测试；语料 199/200 金标一致，仅 aapcs64 ABI 夹具为 x64 明确不支持；除 L1 项外无剩余 `x64 backend:` 不支持项）；x86-64 Windows W0–W5（PE64 生成、Win64 运行时 write/exit/alloc/entry、PE 元数据、IO/args/env/文件/时间/exec、线程/TLS/Channel/JoinHandle/test 模式、Winsock2 TCP/DNS/IPv6、`extern "C"` FFI 动态加载 DLL/Win64 ABI、User32/GDI32/WinMM 图形音频 + 三示例无头 golden；真机 768 项 + x64 173/173 可运行夹具；games 本地 38 / Windows 51；交互桌面人工验证 pending）；尚未自举。

## 1. 目标与原则

1. **单一源码、单一自研后端、零外部工具链**：编译器直接生成目标机器码与目标对象格式（ELF64 / PE32+；可选 freestanding 产物），不调用 gcc/clang/汇编器/链接器；FFI 按需动态加载系统/用户库。
2. **host 与 target 分离**：`--target=<triple>` 选择目标；缺省为 host；交叉编译零配置（无需安装 sysroot/交叉工具链）。
3. **平台支持分级**（Tier）：
   - **Tier 1**：完整语言 + 完整运行时 + 自动化测试 + **真实主机验证**；
   - **Tier 2**：核心语言 + 部分运行时 + 结构/模拟验证，明确列出未支持项；
   - **Tier 3**：实验性/规划中。
4. **不夸大验证**：qemu 上通过 ≠ 真机通过；未在真实 Windows/x86-64 上运行的能力必须标注“未实机验证”。
5. **平台差异显式化**：语义与 ABI 差异集中在标准库/运行时/目标描述符；用户代码可写 `cfg` 或使用 `std` 屏蔽差异。
6. **本地测试零网络依赖**：`make test` 永远只跑本地；远程/真机测试是显式启用的独立套件。

## 2. 目标矩阵

| 目标（`--target`） | 架构/ABI | 对象格式 | 入口/系统接口 | 当前状态 | 1.0 层级 |
|---|---|---|---|---|---|
| `aarch64-linux`（别名 `arm64-linux`） | AArch64 / AAPCS64（H 内部 ABI 见 §4） | ELF64 静态 ET_EXEC（FFI 时动态） | `_start` → `h_main`；Linux syscall 运行时 | **Tier 1 完成**（618 tests/403 golden/204 x64 等；含游戏无头/音频库与示例） | Tier 1 |
| `x86_64-linux` | x86-64 / SysV | ELF64 静态（FFI 时动态） | `_start` → `h_main`；Linux syscall 运行时 | **阶段三 e 完成**（全语言面：Map、IO/JSON、线程/Channel/TLS/test、TCP/DNS/IPv6、FFI/动态 ELF、Box/dyn/range/struct/数组模式、迭代器协议、关联类型/泛型 trait 方法、同步原语、系统编程切片与钩子、Set、调用约定/`#[link_name]` 全部完成；307 x64 测试；语料 199/200 金标一致，仅 aapcs64 ABI 夹具为 x64 明确不支持；除 L1 项外无 `x64 backend:` 不支持项） | Tier 1（1.0 前完整 + 裸机真机） |
| `x86_64-windows` | x86-64 / Win64 | PE32+ EXE（控制台子系统） | PE 入口 `h_entry` → `h_main`；kernel32/shell32/ws2_32 导入 | **W0–W5 完成**（PE64 生成、Win64 运行时 write/exit/alloc/entry、PE 元数据、栈 8 MiB；W1 args/stdin/env/文件/时间/exec；W2 线程/TLS/Channel/JoinHandle/test 模式；W3 Winsock2 TCP/DNS/IPv6；W4 `extern "C"` FFI（KERNEL32 LoadLibraryW/GetProcAddress、Win64 ABI、`--link` DLL 映射）；W5 User32/GDI32/WinMM 图形/音频 + 三示例无头 golden；真实 Windows 768 项 + x64 173/173 可运行夹具 + games Windows 51；交互桌面人工验证 pending） | **Tier 1（1.0 必须）** |
| `aarch64-windows` | AArch64 / ARM64 Windows ABI | PE32+ | 同上 | 未规划 | Tier 2（1.x） |
| `wasm32-unknown` | WASM | `.wasm` | 无 OS | 1.x | Tier 3 |
| `aarch64-darwin` / `x86_64-darwin` | Mach-O | Mach-O | 1.x | Tier 3 |

> host 支持：Linux ARM64（开发机）、Linux x86-64（交叉编译）与 **Windows x86-64 原生编译器宿主 `hydrogen.exe`**（1.5 阶段二已实现并在 Windows 11 验证，见 [WINDOWS_HOST.md](WINDOWS_HOST.md)）；Tier 1 交叉编译不依赖 Windows host。macOS host 1.x。
>
> **边界（用户确认）**：H 只是编程语言；OS/内核/UEFI/引导/驱动/用户态项目**不属于 H 的 1.0 计划**（不纳入目标矩阵、交付物、里程碑或验收）。可选的 freestanding 编译目标（`x86_64-none`/`aarch64-none`）仅作为语言/编译器能力（L1，可选），不交付任何 OS/UEFI/内核项目。

**图形/窗口/音频后端（应用与游戏 profile，见 [1.0_PLAN.md](1.0_PLAN.md) §11）**：所有受支持目标都提供**无头软件帧缓冲**（不依赖显示设备/音频设备，用于 CI 与 SSH）；有显示时：Linux ARM64/x86-64 用 X11（经现有 FFI 调系统 `libX11`，可选 SDL2）与 ALSA（FFI `libasound`），Windows x86-64 用 User32/GDI32/WinMM（系统 DLL）。Wayland 原生、自研 X11 协议客户端、SDL2 内建后端属 1.x。

## 3. 编译器与目标抽象

- **前端目标无关**：词法/语法/AST/sema/类型/单态化/模式矩阵不感知目标；所有平台差异在代码生成与运行时选择处集中。
- **TargetSpec**（建议新增/扩展 `src/target.*` 或在 `main.cpp` 的目标解析处扩展）：字段包括：
  - `arch`（aarch64/x86_64）、`os`（linux/windows/uefi/none）、`abi`（aapcs64/sysv/win64/uefi）、`obj_format`（elf64/pe64/flat）、`ptr_size`、`endian`（均小端）、`entry`（`_start`/`h_entry`/自定义）、`runtime_modules`（syscall 运行时 / kernel32 运行时 / 无）、`builtin_availability`、`default_reloc_base`、`stack_align`、`shadow_space` 等。
- **目标解析**：`--target` 接受 `arch-os`、`arch-os-env`、常用别名；未知目标给出清晰错误（现有 `auto|host|aarch64-linux|x86_64-linux` 扩展为通用解析）。默认 `host`（编译时 host 探测；交叉时保持现有显式 `--target`）。
- **代码生成抽象**：`x64_codegen` 与 `native_codegen`（ARM64）继续作为两个后端实现；把以下差异封装为可配置项，而不是复制后端：
  - 调用约定发射器（H 内部 ABI / 目标 C ABI / Win64 thunk）；
  - 栈帧与对齐（shadow space、栈探针、frame 对齐）；
  - 平台寄存器（x86-64 GS 段、ARM64 `TPIDR_EL0`/`TPIDR_EL1`、Windows TEB TLS）；
  - 对象格式与重定位（ELF64/PE64/flat）；
  - 运行时模块列表与入口 stub。
- **产物**：`hydrogen build` 按目标写 ELF64（当前）或 PE32+（`src/pe64.*`）或 flat；`-o` 后缀/目标决定格式；产物元数据（大小、SHA-256）用于远程验证比对。
- **ABI 稳定性**：1.0 前不承诺跨版本二进制/ABI 兼容；1.0 承诺源码兼容与 `extern "C"` 按平台 C ABI。

## 4. ABI 设计

### 4.1 H 内部 ABI（跨平台统一，建议）

当前 ARM64 与 x86-64 Linux 后端使用各自的 H 内部调用约定（ARM64：x0–x7 整数、d0–d7 浮点、x8 环境；x86-64 SysV 风格：RDI..R9、XMM0–XMM7、R10 环境、16B 栈槽）。**建议 Windows 目标继续沿用 H 内部 ABI（SysV 风格）做 H↔H 调用**，只在以下边界使用 Win64 C ABI：

- 调用 OS API（kernel32/ntdll/ws2_32/shell32）——通过 per-target **导入 thunk**（参数寄存器映射、32B shadow space、栈对齐、返回寄存器映射）；
- `extern "C"` FFI（按目标 C ABI 编译调用点/回调）；
- 进程入口（PE 入口由 Windows 加载器以无参方式调用，H 入口 stub 负责获取命令行并调用 `h_main`，随后 `ExitProcess`）。

理由：最大化复用已有两后端代码生成与 230+ x64 测试；Win64 差异集中在少量 thunk/运行时函数，可用反汇编与真机测试覆盖。代价：Windows 上每次 H→OS 调用多一次薄跳转（与运行时的系统调用成本相比可忽略）。备选方案（全后端切换 Win64 ABI）会让 H↔H 调用、闭包环境寄存器、现有测试期望全部变化，成本更高，不推荐。

### 4.2 Win64 C ABI 要点（供 thunk/FFI/运行时使用）

- 整数/指针参数：`RCX, RDX, R8, R9`；浮点：`XMM0–XMM3`；其余从右到左压栈；**调用者为被调用者预留 32 字节 shadow space**；`RSP % 16 == 0` 在 `call` 前；返回整数/指针 `RAX`、浮点 `XMM0`。
- 易失：`RAX, RCX, RDX, R8–R11, XMM0–XMM5`；非易失：`RBX, RBP, RDI, RSI, R12–R15, XMM6–XMM15`。H 后端当前不占用 `RDI/RSI` 作为跨调用状态（按后端现状检查并固定）；thunk 需保存/恢复所用非易失寄存器（如 H 内部 ABI 使用 RDI/RSI 则 Win64 调用前后保存）。
- 栈探针：Windows 使用 4KB guard page，单帧 >4KB 需按页触碰（`__chkstk` 等价循环）；H 帧通常较小，但大函数/大局部数组需实现探针。
- 异常展开：H 不使用 C++ 异常；纯 H EXE 可不带 `.pdata/.xdata`；若调试器/系统要求回溯，可后续加 unwind 信息（L1）。
- 符号/重定位：x64 Windows 无下划线前缀；PE 基址重定位（DIR64，`.reloc`）由 `src/pe64.*` 发射；导入函数经 `FF 25 rel32` IAT stub 调用。
- TLS：Windows TEB 位于 GS 段；运行时可用 `TlsAlloc/TlsGetValue/TlsSetValue`（kernel32）或 `GS:[0x58]` TLS 指针；线程身份/panic 捕获状态用 TLS 索引全局变量。ARM64 Windows 的 TLS 机制不同（1.x 再设计）。

### 4.3 AArch64 Linux / Windows 差异（1.x 参考）

- Windows ARM64：`x0–x7`/`v0–v7` 参数、x18 保留、shadow space 32B、`__chkstk` 等；TLS 在 `TPIDRRO_EL0` 等。1.0 不做，预留 target spec。

## 5. 平台抽象与运行时

### 5.1 语言层

- 现有平台相关内建（`args`、`clock`、`monotonic_ms`、`sleep`、`read_file`、`write_file`、`exec`、`tcp_*`、`spawn`、`channel`、`println`、`eprintln` 等）保留为内建/标准库函数；由 TargetSpec 的可用性表决定是否可用，不可用时报清晰诊断（x64 现有 `x64 backend: ...` 风格，1.0 改为更中性的“target ... does not support ...”）。
- **条件编译**（建议最小实现）：`cfg(target_os = "windows")`/`cfg(target_arch = "x86_64")`/`cfg(target_family = "unix")` 用于 `import`/项/语句；常量折叠 + 死代码消除；或提供 `target_os()`/`target_arch()` 编译期常量函数，用户可用 `if target_os() == "windows" { ... }`。1.0 前评估语法细节并写入 SPEC。
- **std 模块**（规划）：`std::os`（args/env/exit/process）、`std::fs`、`std::time`、`std::net`、`std::thread`、`std::sync`（Mutex/RwLock/Condvar/Once/Atomic/Channel）、`std::ffi`；现有全局内建保留兼容，逐步迁移到 std（1.0 可并存）。
- 平台差异语义（必须文档化并在测试中覆盖）：
  - 路径分隔符/盘符（Windows `\`/`C:`）、路径大小写不敏感；
  - 换行：H 输出**不做 CRLF 转换**（`println` 写 LF；重定向捕获保持字节）；Windows 控制台由终端解释；
  - 编码：Windows API 用 UTF-16（`...W`），H String 是 UTF-8 字节串；运行时做 UTF-8↔UTF-16 转换，非法 UTF-8 的策略（替换/错误）需定义；命令行 `args()` 由 `GetCommandLineW`/`CommandLineToArgvW` 得到 UTF-16 再转 UTF-8；
  - 环境变量：Windows `GetEnvironmentVariableW`/`SetEnvironmentVariableW`；大小写不敏感；无 `environ` 顺序保证；
  - 退出码：Unix 0–255；Windows 32 位进程退出码（H 仅用 0/1/101 等，保持一致）；
  - 时间：Unix `clock_gettime`（clock 纪元 + monotonic）；Windows `GetSystemTimeAsFileTime` + `QueryPerformanceCounter`；精度/纪元差异文档化；
  - 进程：Unix `fork/execve` 语义（`exec` 捕获输出/退出码）；Windows `CreateProcessW` + 管道 + `WaitForSingleObject` + `GetExitCodeProcess`，语义对齐（`exec` 返回 stdout/退出码）；
  - 线程/同步：Unix clone/futex；Windows `CreateThread`/`WaitForSingleObject`/`SRWLOCK`/`CONDITION_VARIABLE` 或 `WaitOnAddress`；线程局部状态用 TLS；
  - 网络：Unix socket syscall + `/etc/hosts`/`resolv.conf` + 自研 DNS；Windows Winsock2（`WSAStartup`、`getaddrinfo`、`socket/connect/send/recv/bind/listen/accept/closesocket`、`WSAGetLastError` 映射）；DNS 交给系统 `getaddrinfo`（与 Linux 自研 DNS 的行为差异需测试/文档化）；
  - 错误文本：panic/错误消息尽量与 Linux 一致；OS 错误码映射到 H 语义（如 “connection refused”）。

### 5.2 运行时模块（按目标）

| 目标 | 运行时 | 系统接口 | 说明 |
|---|---|---|---|
| Linux ARM64 | `native_runtime` + `native_rt_{str,float,map,io,json,math,net,thread,ffi}`（AArch64 机器码） | Linux syscall（write/mmap/exit_group/clone/futex/clock_gettime/socket…） | 无 libc；bump allocator；线程/Channel；FFI 动态 ELF |
| Linux x86-64 | `x64_runtime`（x86-64 机器码） | Linux syscall | 阶段三 e 已覆盖标量/聚合/枚举/Option/Result/match/守卫/or、数组/字符串/Map/闭包/泛型/trait/实例与静态方法/Json/IO/时间/进程/环境/线程/Channel/TLS/test 模式、TCP/DNS/IPv6、FFI/动态 ELF、Box/dyn/range/struct/数组模式、迭代器协议、关联类型/泛型 trait 方法、同步原语、系统编程切片与钩子、Set、调用约定/`#[link_name]`（307 项测试、语料 199/200，仅 aapcs64 ABI 夹具为 x64 明确不支持）；无剩余 `x64 backend:` 不支持项（L1 项除外） |
| Windows x86-64 | 新 `x64_win_runtime`（或复用生成器 + 目标运行时模块） | kernel32/ntdll/ws2_32/shell32 导入 | PE64 导入表；无 MSVC CRT/libc；bump allocator 用 `VirtualAlloc`；线程/同步/文件/时间/Winsock |
| freestanding（可选，L1） | 无运行时（panic handler/自定义分配器由使用者提供） | 无（平台钩子由使用者提供） | 仅语言/编译器能力；不包含 OS/内核/UEFI 项目 |

- **内存分配**：Linux `mmap` bump（当前）；Windows `VirtualAlloc(MEM_COMMIT|MEM_RESERVE)` bump（或 `HeapAlloc`，优先 VirtualAlloc 与 Linux 对齐）；freestanding/自定义场景可替换为自定义分配器（语言能力）；容量上限与 OOM 行为与 Linux 对齐（`panic: out of memory`）。
- **panic/退出**：Linux `write(2, ...)` + `exit_group(101)`；Windows `WriteFile(GetStdHandle(STD_ERROR_HANDLE))` + `ExitProcess(101)`；freestanding 由 panic handler 接管（不提供 OS/运行时）。
- **test 模式**：Linux 用 worker 线程捕获 panic；Windows 用 `CreateThread` + TLS 状态 + 线程退出码/panic 标志，输出格式与 Linux 一致。

### 5.3 图形、窗口、输入与音频（应用/游戏 profile）

定位：让 H 能写 2D 小游戏与简单桌面应用（[1.0_PLAN.md](1.0_PLAN.md) §11）；**不引入第三方引擎/渲染库**；图形/音频通过 OS API（Windows）或 FFI 系统库（Linux X11/ALSA）使用；无头后端始终可用。

| 层 | 设计 |
|---|---|
| `gfx` 抽象 | `Window`（标题/尺寸/关闭/缩放）、`Canvas`（RGBA8888 软件帧缓冲：clear/fill/draw_rect/draw_line/draw_pixel/blit/draw_text/present）、`Image`（PNG/BMP 解码 + 子矩形 blit + alpha 混合）、`Font`（内置 8x8/8x16 ASCII 位图字体）、`Input`（键盘按下/抬起/边沿、鼠标位置/按键/滚轮、`poll()`）、`Audio`（PCM16 WAV/波形播放） |
| Linux（ARM64/x86-64） | **X11 后端**：经现有 FFI 链接系统 `libX11`（`XOpenDisplay`/`XCreateSimpleWindow`/`XMapWindow`/`XStoreName`/`XNextEvent`/`XPutImage`/`XLookupString` 等）；窗口事件/键盘鼠标/关闭映射到 `Input`；呈现用 `XPutImage`（或 MIT-SHM 优化 1.x）；**ALSA 音频**经 FFI `libasound`（`snd_pcm_open/writei` 等）；`--link X11`/`--link asound` 由 FFI 的 `--link`/DSO 校验机制解析（系统库）；X11 不可用/无 DISPLAY 时无头模式不报错（显式 `--headless` 或自动回退）；可选 SDL2 后端 1.x；自研 X11 wire 协议/Wayland 1.x |
| Windows x86-64 | **User32**：`RegisterClassExW`/`CreateWindowExW`/`ShowWindow`/`UpdateWindow`/`PeekMessageW`/`DispatchMessageW`/`DefWindowProcW`/`PostQuitMessage`/`GetAsyncKeyState`/`GetCursorPos`/`SetCapture`；**GDI32**：`CreateDIBSection`/`SelectObject`/`BitBlt`/`StretchDIBits`（软件 RGBA 帧缓冲 → 窗口）；**WinMM**：`waveOutOpen/PrepareHeader/Write/UnprepareHeader/Close`（PCM 播放）；`WndProc` 是 Win64 ABI 回调，需回调适配器（与 FFI 回调共用 §4 机制）；全部为系统 DLL 导入，无第三方依赖 |
| 无头（所有目标） | 纯软件 Canvas + 脚本输入文件（`.input`）+ 帧截图（PNG/BMP/PPM）或像素哈希；不创建窗口/不初始化音频（音频 no-op）；CI、SSH、服务器与 QEMU 可用；软件光栅化结果跨平台确定性一致 |
| 资源与格式 | PNG 解码（自包含 zlib inflate + 过滤；调色板/灰度/alpha 支持；交错可选）、BMP 解码（24/32 位）、PNG 编码（截图，含 zlib store/deflate）、WAV 解码（PCM16）；尺寸/像素数/内存上限（如单图 8192×8192、总像素/字节预算）与损坏输入清晰错误；JPEG/WebP/TTF 1.x |
| 计时/循环 | `monotonic_ms`/`sleep` + 帧计时；固定步长/可变步长示例；`present()` 节流；vsync 1.x；无头模式按帧脚本推进（确定性） |
| 测试 | 无头：脚本输入 + 指定帧 PNG/BMP/像素哈希 golden（ARM64 Linux、x86-64 Linux、Windows 一致）；资源解码边界/上限；真实窗口/键盘/音频在 Linux 与 Windows **交互桌面**手动验证并记录；Windows SSH（Session 0）只验无头渲染/逻辑，不验窗口显示与音频 |
| 性能 | 软件 blit 优化（逐行 memcpy/32 位写、裁剪、无 alpha 快路径）；小游戏目标 60fps（640×480/1280×720 视机器）；独立 `tests/games`/`benchmarks` 计时，不与 C++ 数值基准混排 |

边界：不追求 GPU 加速、3D、完整 GUI 工具包；图形 API 属标准库（`std::gfx` 等），保留全局内建兼容风格；X11/ALSA 依赖仅在有显示/音频需求时链接；后端本身仍不依赖外部工具链。

## 6. SSH→Windows 真机验证（重点设计）

### 6.1 目标与非目标

**目标**：

- 在 Linux 开发机上交叉编译 `--target=x86_64-windows`，在**真实 Windows 主机**（OpenSSH Server）上执行，验证 Win64 ABI、PE64 加载、kernel32/ntdll/Winsock 行为、控制台/文件/时间/线程语义，并与 Linux/ARM64 golden 逐字节比对（纯语言夹具）。
- 提供可重复的远程夹具运行器（测试/审计）与 `hydrogen run/test --remote` 原型；支持超时、清理、清晰失败诊断。
- 全程无密码输入、无凭据入库；认证走用户已有 SSH 配置/密钥/agent。

**非目标**：

- 不做 Wine/VM 作为验收替代（Wine 仅可快速冒烟，且不等于真实 Windows）；
- 不实现 SSH 协议栈（使用系统 OpenSSH 客户端 `ssh`/`scp`）；
- 不在远端安装编译器/工具链（编译在本地完成，只上传产物）；
- 不做 Windows GUI/服务安装/自动升级；不修改系统全局配置（仅用户临时目录）；
- **不通过 SSH 验证真实窗口显示与音频输出**：Windows OpenSSH 服务运行在会话 0（Session 0 隔离），GUI 窗口不显示在交互桌面、音频设备可能不可用；远程套件只验证无头渲染/资源解码/游戏逻辑；真实窗口/输入/音频在交互桌面手动验证（见 §5.3、§6.11）。

### 6.2 前提与配置

Windows 主机：

- 启用 OpenSSH Server（Windows 可选功能 `OpenSSH.Server`），用户可用密钥登录；默认 shell 可为 `cmd.exe` 或 `powershell.exe`（协议显式调用 `powershell.exe`，不依赖默认 shell）。
- 用户对 `%TEMP%`（或 `HYDROGEN_REMOTE_DIR`）可写；允许执行上传的 `.exe`（Defender/企业策略可能需要将临时目录加入排除项，见 §6.9）。
- 可选安装 PowerShell 5.1+（Windows 10/11/Server 2019+ 自带）。

Linux 开发机：

- `ssh`、`scp` 可用（OpenSSH client ≥ 8.x）；`~/.ssh/config` 配置主机别名（推荐）：
  ```
  Host winbox
      HostName 192.168.1.50
      User hydrogen
      IdentityFile ~/.ssh/id_ed25519
      # ServerAliveInterval 15
  ```
- 验证：`ssh -o BatchMode=yes winbox "cmd /c echo ok"` 返回 `ok` 且退出码 0。
- 环境变量（均为可选）：
  - `HYDROGEN_SSH_HOST`：默认远程主机别名/`user@host`（CLI `--remote` 优先）；
  - `HYDROGEN_SSH_PORT`：端口（默认 22；或写在 ssh config 的 `Port`）；
  - `HYDROGEN_REMOTE_DIR`：远端根目录（默认由远端 `$env:TEMP\hydrogen` 决定，或本地配置如 `C:/Users/hydrogen/AppData/Local/Temp/hydrogen`）；
  - `HYDROGEN_REMOTE_TIMEOUT`：单次执行超时秒数（默认 60；`run` 交互默认 30）；
  - `HYDROGEN_REMOTE_KEEP=1`：保留远端临时目录用于排查；
  - `HYDROGEN_REMOTE_VERBOSE=1`：打印远程命令/脚本（不打印任何密钥）。
- 不存储/不接受密码；不把 `IdentityFile` 内容写入日志；认证失败直接报 `ssh: authentication failed (exit 255)` 并提示检查 ssh config/agent。

### 6.3 接口设计

**CLI**：

```
hydrogen run   --target=x86_64-windows --remote=winbox prog.hydro [-- args...]
hydrogen test  --target=x86_64-windows --remote=winbox [tests/...]
hydrogen build --target=x86_64-windows -o out.exe prog.hydro      # 纯本地交叉编译，不联网
```

- `--remote` 值：SSH 主机别名或 `user@host`（可带 `:port`）；缺省时读取 `HYDROGEN_SSH_HOST`；均无则报错（除非显式 `--remote` 要求）。
- 流程（`run`）：
  1. 本地 `build` 目标到临时文件（校验 PE 头/导入表/大小/SHA-256，可选用本地结构测试）；
  2. 生成唯一 run id（时间戳+随机）；远端创建临时目录；
  3. 上传 exe（+ 可选 args 文件）；
  4. 远端执行并捕获 stdout/stderr/退出码；
  5. 下载结果文件，把 stdout/stderr 字节流写到本地 stdout/stderr，按远端退出码退出；
  6. 清理远端临时目录（默认；`KEEP` 时保留并打印路径）。
- `test`：本地按 test 模式构建（当前 `hydrogen test` 生成内嵌测试的二进制）；上传执行；解析输出/退出码；失败时透传详情。若测试模式依赖线程/TLS，Windows 运行时需先实现（见 §7 W3）。
- `run` 的流式 vs 捕获模式：默认**捕获后回传**（字节级准确、避免 ssh 合并/编码问题）；`--stream` 可选直连 `ssh` 运行并转发 stdout/stderr（调试用，接受终端编码/合并限制）。
- 退出码约定：`hydrogen` 返回程序/测试的退出码；SSH 基础设施错误（连接/认证/上传）返回非程序退出码（如 255）并在 stderr 给出明确诊断；区分“远端程序返回 255”与“ssh 失败”——用文件协议中的 `rc.txt` 判断，ssh 进程退出码仅用于传输错误（捕获脚本固定 exit 0）。

**测试夹具运行器**（先于 CLI 实现，用于早期验证）：

```
python3 tests/tools/remote_run.py --host winbox --target x86_64-windows \
    [--suite x64|run|probes|corpus|all] [--filter PATTERN] [--keep] [--verbose]
```

- 本地构建 `tests/x64/*.hydro`（及 `tests/run`/`native_probes` 的 x64 兼容子集），批量上传、执行、回传、比对（`.out/.exit/.err`；支持 `.win.out`/`.win.exit`/`.win.err` 平台覆盖）。
- 输出 `PASS/FAIL` 列表与汇总（与 `run_x64_tests.py` 风格一致）；失败给出 fixture、本地/远端输出 diff、远端临时目录；`--keep` 保留。
- 默认跳过（未设置 `--host`/`HYDROGEN_SSH_HOST` 或没有 `ssh` 时给出明确 skip 信息，不视为失败）；CI 中显式启用。
- 远端跨目标审计（`tests/x64_corpus_audit.py` 的远程模式）：对 200 个语言用例中已支持 x64 的 199 个，在 Windows 上执行并比对；对平台内建差异（路径/进程/环境）使用覆盖文件或平台条件跳过清单，清单必须显式记录理由。

### 6.4 传输与执行协议（文件捕获模式）

为规避 Windows 控制台代码页、CRLF、`cmd` 引号/Unicode、ssh 合并流等问题，采用**文件协议**：

1. **上传**：`scp -q -o BatchMode=yes <local_exe> winbox:'C:/Users/.../Temp/hydrogen-<id>/prog.exe'`；若远端 sftp 子系统不可用，回退 `scp -O`（legacy SCP 协议）或 PowerShell 分块写入（见 §6.5）。路径使用正斜杠（Windows API 接受）；如路径含空格，`scp` 目标整体作为一个参数传入，由 OpenSSH 客户端处理远端引号（不经过本地 shell）。
2. **执行脚本**：本地生成 PowerShell 脚本（UTF-8 with BOM 或纯 ASCII），通过 **stdin** 传给远端：
   ```
   ssh -o BatchMode=yes winbox "powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command -" < run.ps1
   ```
   `run.ps1`（由 harness 生成，参数写入脚本/文件而非拼接命令行）：
   ```powershell
   $ErrorActionPreference = 'Stop'
   $dir = 'C:\Users\...\Temp\hydrogen-<id>'
   Set-Location -LiteralPath $dir
   $argsList = @()  # 由 harness 按 UTF-8 args.txt 逐行读取并构造
   $p = Start-Process -FilePath (Join-Path $dir 'prog.exe') -ArgumentList $argsList `
        -NoNewWindow -PassThru -Wait `
        -RedirectStandardOutput (Join-Path $dir 'stdout.bin') `
        -RedirectStandardError  (Join-Path $dir 'stderr.bin')
   Set-Content -LiteralPath (Join-Path $dir 'rc.txt') -Value $p.ExitCode -Encoding Ascii
   ```
   说明：`Start-Process -Wait -PassThru -RedirectStandardOutput/Error` 提供独立文件与退出码，避免 `cmd` 重定向的编码/转义问题；参数通过 `-ArgumentList` 数组传递（harness 对每个参数做 PowerShell 单引号转义或写 `args.txt` 由脚本读取并逐个传入，避免命令行注入）；超时由本地控制（见 §6.6）。
   备选：若 PowerShell 不可用，用 `cmd.exe /d /s /c` 包装 `> stdout.bin 2> stderr.bin & echo %ERRORLEVEL% > rc.txt`（仅 ASCII 参数、路径无特殊字符时）；文档说明限制。
3. **回传**：`scp -q -o BatchMode=yes winbox:'.../stdout.bin' <local>` 等（3 个文件）；或一次 `scp` 多文件到本地临时目录。
4. **比对/返回**：读取 `rc.txt`（ASCII 整数；缺失或非法 → 基础设施错误，不误判为程序退出码）；`stdout.bin`/`stderr.bin` 按字节比较/输出；截断上限（如 16MiB，超出报错并保留前 16MiB + 提示）。
5. **清理**：`ssh ... "powershell.exe -NoProfile -NonInteractive -Command \"Remove-Item -LiteralPath '<dir>' -Recurse -Force\""`（路径经单引号转义/仅允许安全字符）；失败仅警告（不掩盖主错误）；`KEEP=1` 时跳过并打印目录。

### 6.5 引号、编码与路径规则

- **本地**：所有 ssh/scp 调用使用 `subprocess` 参数数组（`shell=False`），不拼本地 shell；主机字符串校验（`^[A-Za-z0-9_.@:-]+$`，禁止空白/控制字符/引号）；远端路径由 harness 生成（仅 ASCII 字母数字 `-_.\`），不含用户可控片段；用户参数只进 `args.txt`/脚本参数数组，不拼接进命令文本。
- **远端**：PowerShell 脚本内容由 harness 生成；程序参数逐个转义为 PowerShell 单引号字符串（`'` → `''`）或通过 `args.txt`（每行一个参数，UTF-8 无 BOM）读取，再传给 `Start-Process -ArgumentList`（数组语义）。**推荐 `args.txt` 路径**，避免 Windows 命令行 8191 字符限制与转义问题（超长参数报错）。
- **编码**：H 程序输出 UTF-8 字节；`stdout.bin` 用 `-RedirectStandardOutput` 捕获为原始字节（PowerShell 不参与解码）；脚本文件/args 文件使用 UTF-8；`rc.txt` ASCII。
- **换行**：H `println` 输出 LF；Windows 重定向文件保持 LF（不经过 CRT 文本模式转换，因为 H 用 `WriteFile` 写字节）。若未来使用 CRT/文本模式需显式二进制写。
- **路径**：临时目录在 `%TEMP%`（短路径、无空格通常；若用户名含空格，路径含空格，`Start-Process -FilePath`/`Set-Location -LiteralPath` 均可处理）；长路径（>260）用 `\\?\` 前缀或避免深层目录；`HYDROGEN_REMOTE_DIR` 可指向无空格路径。
- **Windows 控制台代码页**：仅影响直接控制台输出；文件重定向捕获不受影响。`run --stream` 模式在非 UTF-8 代码页下可能显示乱码（文档说明；可 `chcp 65001` 但不作为默认）。

### 6.6 超时、并发与清理

- 每个阶段（连接/上传/执行/回传）独立超时：连接 `ConnectTimeout=10`；上传 60s；执行默认 60s（`run` 交互默认 30s，可用 `HYDROGEN_REMOTE_TIMEOUT`/`--timeout` 调整）；回传 30s。
- 本地超时：终止 ssh 子进程（`kill`）；随后尽力通过**新** ssh 会话执行 `taskkill /F /IM prog.exe`（或 PowerShell `Stop-Process`）并清理目录；失败记录警告。避免让远端进程无限占用。
- 并发：测试运行器默认串行或小并发（≤4）；每个用例独立 run id 与目录；ssh 连接复用可选（`ControlMaster`，若 Windows OpenSSH 服务端/网络不支持则回退每次连接）；避免共享临时文件名。
- 清理：默认删除临时目录；`--keep`/`HYDROGEN_REMOTE_KEEP=1` 保留并打印路径；失败时保留目录以便排查（可配置）。

### 6.7 失败诊断

明确区分并输出：

| 情形 | 诊断/退出 |
|---|---|
| 本地无 `ssh`/`scp` | `ssh client not found in PATH`（不视为测试失败，若显式请求远程则报错退出） |
| ssh config 无主机/连接超时 | 透传 ssh stderr 摘要 + `ssh connection failed (exit 255)` |
| 认证失败 | `ssh authentication failed (exit 255)`；提示检查 ssh config/agent；不提示输入密码 |
| 上传失败/远端目录不可写 | 上传 stderr 摘要 + 路径；不继续执行 |
| 远端脚本错误 | 脚本 stderr（如有）+ `remote script failed`；保留目录 |
| `rc.txt` 缺失/非法 | `remote capture incomplete: rc.txt missing/invalid`（基础设施错误） |
| 程序退出码非 0 | 正常返回该退出码；测试按 `.exit` 比对 |
| stdout/stderr 不匹配 | 显示首个差异（字节偏移/行）与本地/远端大小；测试失败 |
| 超时 | `remote execution timed out after Ns`；尽力清理 |
| 清理失败 | 警告（保留路径），不覆盖主结果 |

`--verbose`/`HYDROGEN_REMOTE_VERBOSE=1`：打印远端命令（不含密钥）、脚本摘要、临时目录、耗时；回传输出不视为指令（不可信数据）。

### 6.8 安全约束

- 认证仅用用户已有 SSH 配置/agent/密钥；`BatchMode=yes`；不保存密码/私钥；不在日志打印密钥/环境变量敏感值。
- 主机字符串与远端路径严格校验/生成；用户参数不进入命令文本（走 `args.txt`/参数数组）；脚本由 harness 生成，不 `eval` 远端输出。
- 回传文件大小上限（16MiB）与行数上限；差异展示截断；不执行远端返回的任何“命令/路径”（除清理固定生成的临时目录）。
- 上传的 exe 仅到用户临时目录；不写系统目录/注册表/服务；不修改防火墙/系统设置；Winsock 测试仅连接本地/测试指定主机。
- 测试默认不联网：未显式 `--host`/环境变量时远程套件跳过；CI 中密钥仅以 Secret 注入，不入库。
- 远端主机视为可信但输出不可信；若需更强隔离，可在专用测试用户/虚拟机中运行（文档建议）。

### 6.9 已知环境风险

- **Defender/EDR 拦截**：上传的未签名 exe 可能被临时隔离/延迟扫描；症状为启动失败/权限错误。应对：`HYDROGEN_REMOTE_DIR` 指向排除目录（由用户自行配置）、失败时给出明确提示；不在代码中尝试关闭安全软件。
- **OpenSSH Server 默认 shell/子系统差异**：显式调用 `powershell.exe`/`cmd.exe`；sftp 不可用时回退 `scp -O`/PowerShell 传输。
- **PowerShell 版本/执行策略**：`-NoProfile -NonInteractive -ExecutionPolicy Bypass`；脚本使用 Windows PowerShell 5.1 兼容语法（`Start-Process -RedirectStandardOutput` 在 5.1 可用）。
- **路径空格/长路径/非 ASCII 用户名**：`-LiteralPath`、`\\?\`、`HYDROGEN_REMOTE_DIR`；测试覆盖含空格路径。
- **时间同步/时钟**：Windows `monotonic_ms`/`clock` 语义与 Linux 不同（纪元/精度），对应夹具使用 `.win.*` 覆盖或容差断言。
- **网络/DNS 行为**：Windows `getaddrinfo` 与 Linux 自研 DNS 差异；TCP 测试用 `127.0.0.1` 回环；跨主机/DNS 测试单独标注。
- **无 Windows 主机时**：所有 Windows 能力标注“未实机验证”，CI 中可跳过远程任务但不得声称通过。

### 6.10 实施阶段（远程验证）

> **实现状态（2026-12-19）**：`tests/tools/remote_run.py` 与 `tests/tools/remote_run_selftest.py` 已实现并合入 main（`8615d5b`/`4f25e2d`/`26dbce5` 及后续）。传输模式：**Linux**（本地/远程 ssh 主机）、**Windows**（OpenSSH Server + PowerShell 文件捕获）、**WSL**（经 Windows SSH 主机在 WSL 发行版中执行 Linux 二进制）。验证结果：
> - 协议自测（`remote_run_selftest.py --windows-host win --wsl-host win`）：**23 项通过**——fake `ssh`/`scp` 的 Linux 全流程（参数/标准输入、run/probes/x64 子集、不匹配失败、`--keep`、`--dry-run`、runtime_io_edges 准备）、真实 Windows 文件捕获传输、真实 Windows 上 PE64 `minimal.exe` 与导入冒烟、WSL x64 子集；
> - **真实 x86-64 验证（2026-12-20，最新 main fe2fcd1）**：通过 `win` 主机上的 WSL2（`docker-desktop` 发行版，Linux x86-64 内核）运行 `tests/x64` 套件（排除动态 glibc FFI 夹具与 mock DNS 夹具）**200 passed, 0 failed**；`--suite corpus`（run+probes，排除 `ffi_demo`）**166 passed, 0 failed, 12 skipped**（跳过为 x64 明确不支持的 7 数组模式/Set + 5 系统钩子夹具；`ffi_demo` 需动态 glibc，`docker-desktop` 无 loader/libc）。WSL 无 `/lib64/ld-linux-x86-64.so.2`，动态 FFI 夹具仅能在真实 x86-64 Linux 主机（有 glibc）或本机 qemu+sysroot 验证；裸机 x86-64 主机仍不可用；
> - **真实 Windows 验证**：`tests/tools/pe64_run_smoke.cpp` 生成的 PE64（导入 KERNEL32 `GetStdHandle`/`WriteFile`/`ExitProcess`）在 `win` 上实测 stdout=`Hello from PE64 on Windows!`、退出码 7——PE64 写入器的导入表/IAT/`FF 25` stub/Win64 入口在真实 Windows 加载器下工作。
> **Windows 杀毒/主动防御（360）注意**：360 Safe 对从 `%TEMP%` 经 PowerShell 启动的全新未签名 exe 会弹 HIPS/主动防御提示（`360tray.exe.ESG` 记录 `360hips` 事件；快速扫描日志里这些文件位于白名单、`发现安全威胁: 0`）。不要关闭或绕过安全软件；`remote_run.py` 的 Windows 默认远端目录已改为**非 Temp** 的 `%USERPROFILE%/hydrogen-remote`（`--remote-dir`/`HYDROGEN_REMOTE_DIR` 可覆盖），可把该目录一次性加入 360 信任区/白名单；PE 元数据加固（校验和、版本资源/清单）在计划中。**2026-12-19 更新**：用户已把 `F:\H` 设为信任区，真实 Windows 测试使用 `--remote-dir F:/H/hydrogen-remote`（或 `HYDROGEN_REMOTE_DIR=F:/H/hydrogen-remote`）；在该目录下重跑 `tests/windows/` 全部夹具通过且 360 ESG 日志无新 HIPS 事件。
> H 的 Windows 后端 W0–W5 已接入并在真实 Windows 上验证：`tests/windows` 768 项、`tests/x64` 可运行夹具 173/173、games 本地 38/Windows 51 通过；运行目录为用户信任区 `F:/H/hydrogen-remote`（`--remote-dir`）。`--transport-test --exe ... --expect-exit/--expect-out` 可复验任意 PE；真实窗口/音频的交互桌面人工验证 pending（SSH Session 0 下窗口/音频 API 成功但不可见/不可听，见 docs/WINDOWS_BACKEND.md §14）。


| 阶段 | 内容 | 验收 |
|---|---|---|
| **R0 手工冒烟** | `ssh winbox` 可用；本地构建最小 PE64 `hello.exe`（在 Windows 后端 W1 之后）→ scp → PowerShell 执行 → 回传 stdout/rc | 真机输出 `hello`，退出码 0；文档记录步骤 |
| **R1 夹具运行器** | `tests/tools/remote_run.py`：单 fixture 上传/执行/回传/比对；文件协议；超时/清理/诊断；`--keep`/`--verbose` | 本地 `tests/x64` 中可运行的 hello/args/exit/panic 夹具远程通过 |
| **R2 远程审计** | 批量 x64 夹具 + 跨目标语料（已支持子集）；`.win.*` 覆盖机制；汇总报告 | 远程运行与 Linux 语义一致（差异有记录）；0 基础设施失败 |
| **R3 CLI 集成** | `hydrogen run/test --remote`；`--stream` 调试模式；环境变量 | 本地命令远程运行 H 程序并透传退出码/输出 |
| **R4 CI** | GitHub Actions/自托管 runner 经 SSH 执行远程套件（密钥 Secret）；定时任务 | 每次发布前 Windows 真机矩阵通过；失败可追溯 |
| **R5 扩展** | Windows 线程/网络/FFI DLL 远程测试；性能对比；稳定性/长跑 | 0.8–1.0 退出标准覆盖 |

### 6.11 与 Linux x86-64 真实主机验证的关系

同一 `remote_run.py` 支持 Linux 主机（通过 `--host` 指定 x86-64 Linux 机器；协议为 POSIX 重定向：`cd dir && ./prog > stdout.bin 2> stderr.bin; echo $? > rc.txt`）。这补齐“qemu 验证 ≠ 真机”的缺口；Windows 路径只是协议特例（PowerShell/文件捕获）。目标选择由 `--target` 决定；`--host` 不指定时保持本地/qemu。

## 7. Windows x86-64（PE64）实施设计

### 7.1 编码器与对象格式

- `src/x64.*` 需补：GS/FS 段前缀（访问 TEB/PEB，如需要）、可能的前缀/指令（`mov` 64 位立即数、`imul`/`div`/`cpuid`/`rdtsc`/`int3` 按运行时需要）、`.reloc` 支持已由 `src/pe64.*` 提供；PE 导入/重定位/多 DLL 已在 PE64 写入器实现（`docs/PE64_DESIGN.md`）。
- 入口与段：`.text`/`.rdata`/`.data`/`.bss`、PE 可选头栈大小、子系统 Console；入口 `h_entry`（无 CRT）；导入表：`kernel32.dll`（WriteFile/ReadFile/GetStdHandle/ExitProcess/VirtualAlloc/VirtualFree/GetCommandLineW/GetEnvironmentVariableW/SetEnvironmentVariableW/CreateThread/WaitForSingleObject/GetExitCodeThread/InitializeCriticalSection/.../QueryPerformanceCounter/GetSystemTimeAsFileTime/Sleep/CreateFileW/ReadFile/WriteFile/SetFilePointerEx/GetFileSizeEx/CloseHandle/DeleteFileW/GetFileAttributesW/CreateProcessW/.../TlsAlloc/TlsGetValue/TlsSetValue/GetLastError）、`ws2_32.dll`（WSAStartup/getaddrinfo/socket/connect/send/recv/bind/listen/accept/closesocket/WSAGetLastError/...）、可选 `shell32.dll`（CommandLineToArgvW）——尽量少 DLL；由 TargetSpec 的运行时模块声明导入符号，PE64 写入器生成 IAT/ILT/stub。
- PE64 结构自测：`tests/tools/pe64_selftest.*` 扩展/复用；新增 Windows 产物结构校验（导入符号集合、重定位、入口 VA、子系统）。

### 7.2 Win64 ABI 与 H 内部 ABI 的边界

- H↔H 调用：保持 H 内部 ABI（§4.1）；`h_rt_*` 运行时函数也按 H 内部 ABI 编写。
- H→OS：每个导入符号生成/使用一个 **Win64 thunk**（按 §4.2 映射参数/栈/shadow space/返回），运行时用 H 内部 ABI 调用 thunk。
- OS→H 回调（如线程入口、Winsock 无回调；若 FFI 回调）：生成 Win64 ABI 入口适配器（保存非易失寄存器、栈对齐、转换参数）。
- `extern "C"` 在 Windows 上按 Win64 ABI 编译调用点；与 Linux 的 `extern "C"` 源码兼容但二进制 ABI 不同（文档化）。
- 栈探针：>4KB 帧插入页触碰循环（x86-64）或 ARM64 等价（1.x）；H 测试覆盖大帧函数。

### 7.3 运行时功能与阶段

| 阶段 | 内容 | 验证 |
|---|---|---|
| **W0** | TargetSpec `x86_64-windows`、PE64 接入 `hydrogen build --target=x86_64-windows`、`h_entry`、`ExitProcess`、WriteFile 控制台输出、panic→stderr+ExitProcess(101) | PE 结构自测；R0 SSH 真机 hello/exit/panic |
| **W1** | 命令行 args（`GetCommandLineW`+解析/`CommandLineToArgvW`）、stdin/read_line、env、堆（VirtualAlloc bump）、`read_file`/`write_file`、`clock`/`monotonic_ms`/`sleep`、`str`/`println`/格式化（复用现有生成器） | R1 远程夹具：hello/args/io/format/panic/file/time |
| **W2** | 线程（CreateThread/TLS）、`spawn`/`JoinHandle`、`Channel`（无界/有界）、同步（CriticalSection/ConditionVariable）、test 模式（worker panic 捕获）、`JoinHandle` 语义 | 远程线程/channel/test 夹具；stability |
| **W3** | TCP/Winsock（connect/listen/accept/读写/close/DNS via getaddrinfo）、`exec`（CreateProcessW + 管道）、JSON/Map 等语言运行时 | 远程网络（回环）/exec/JSON 夹具；跨目标审计 |
| **W4** | FFI（`--link` DLL/LoadLibraryW/GetProcAddress、Win64 ABI、回调）、调试符号/栈回溯（可选）、性能优化、PE64 安全/兼容细节 | 远程 FFI/回调夹具；性能对比；0.9 加固 |
| **W5（0.8–0.9）** | 图形/窗口/输入/音频：User32/GDI32（DIB/StretchDIBits）+ WinMM（waveOut）、WndProc 回调适配、GetAsyncKeyState/消息循环、无头帧缓冲/PNG 截图 | 无头渲染与输入脚本跨平台像素一致；真实窗口/音频在交互桌面手动验证并记录（不经 SSH 验收） |

### 7.4 平台差异测试策略

- 纯语言/标准库语义夹具：三平台（ARM64 Linux、x86-64 Linux、x86-64 Windows）输出一致，用同一 `.out/.exit/.err`。
- 平台内建夹具（`args`/路径/环境/`exec`/时间/网络/文件权限）：提供 `.win.out`/`.win.exit`/`.win.err` 覆盖（或平台条件跳过并记录原因）；Linux golden 不变。
- 运行器/审计：`tests/x64/run_x64_tests.py` 本地/qemu 保持；`remote_run.py` 远程 Windows/Linux x86-64；跨目标审计远程模式；PE64 结构测试始终本地可跑。
- 游戏/图形夹具：无头模式（脚本输入 + PNG/BMP/像素哈希）在本地与 SSH 远程均验证；真实窗口/键盘/音频在交互桌面手动验证并记录（SSH 只验无头部分）。
- 覆盖率目标：1.0 时 Windows 远程套件至少覆盖全部 x64 正向/panic 夹具 + 平台内建 + 线程/网络/FFI + 游戏无头测试；失败项必须记录原因/修复计划。

## 8. 测试与验证矩阵

| 环境 | 能力 | 套件 | 触发 |
|---|---|---|---|
| Linux ARM64 开发机（真实硬件） | 完整语言/运行时/工具链/性能 | `make test`（340）、`native_diff`（215）、stability、ASan/UBSan、fuzz、bench | 每次提交/本地 |
| Linux x86-64（qemu，本地） | x64 后端语义 | `tests/x64/run_x64_tests.py`（307）、跨目标审计、数学差分、large-frame | 每次提交/本地 |
| Linux x86-64（真实主机或 WSL2 真实 x86-64 内核） | x64 真机 ABI/运行时 | `remote_run.py --platform linux/wsl --suite x64`（2026-12-19 早期：WSL 上 x64 107/107、corpus 103/103 支持项通过；当前 main 待复验）、跨目标审计、性能 | 发布前/定时 |
| Windows x86-64（真实主机，SSH） | Win64 ABI/PE64/kernel32/Winsock/线程/FFI | R1–R4 远程套件、PE 结构、平台差异覆盖 | 发布前/定时/CI |
| 无头图形/游戏（本地与远程 SSH，三平台） | 2D 画布/输入/PNG/BMP/WAV/像素 golden | `tests/games`（无头帧/像素哈希/资源边界）、远程套件 | 每次提交（本地）/发布前（远程） |
| 真实窗口/输入/音频（Linux、Windows 交互桌面） | X11/ALSA、User32/GDI32/WinMM | 手动清单 + 截屏/录屏记录（非 CI 自动） | 里程碑/发布前 |
| Windows x86-64 原生编译器宿主（真实主机 + Python 3 + SSH） | `hydrogen.exe` 的 run/build/test/CLI/Unicode/FFI/MCP/LSP | `tests/windows/host_tests.py` + `run_windows_host_tests.py`（62 项）；`game_codecs` + 10 个 GC 夹具 11/11 | 真机/发布前 |
| PE64 结构自测（本地） | 对象格式/导入/重定位 | `tests/tools/pe64_selftest.*` | 每次提交/本地 |

原则：本地默认测试不联网；远程矩阵显式启用；每次发布报告需列明“已验证平台/未验证项”。

## 9. 里程碑与验收（跨平台）

| 里程碑 | 验收 |
|---|---|
| **C0（0.6）** | Windows x86-64 W0–W2 + R0–R2：hello/args/io/file/time/panic/exit/线程/test 模式在真机通过；PE64 结构自测；`remote_run.py` 可用；Linux/ARM64 不回归 |
| **C1（0.7）** | 系统编程语言能力基础（unsafe/裸指针/volatile/布局/原子/内联汇编/naked/调用约定/可选 freestanding 编译目标；**不含 OS/内核/UEFI 项目**）；`remote_run.py` 支持 Linux x86-64 真机；文档 |
| **C2（0.8–0.9）** | Windows W5（图形音频）与无头游戏测试远程通过（已达成：games Windows 51）；X11/ALSA 与 User32/GDI32/WinMM 真实窗口/音频在交互桌面手动验证并记录（pending 用户确认）；三平台真机矩阵；CI 可选远程任务；性能对比 |
| **C3（1.0）** | [1.0_PLAN.md](1.0_PLAN.md) §8 退出标准全部满足（含 §11 应用/游戏 profile）；Tier 分级与限制公开；未实机验证项为零（Tier 1） |

## 10. 风险与开放问题

- **Win64 ABI 选择**（统一 H 内部 ABI + thunk vs 全 Win64）：建议前者（§4.1），需确认；影响后续 ARM64 Windows（1.x）设计。
- **Windows 无真机期间的开发**：先做 W0/W1 的最小 PE（结构可验证），R0 冒烟应尽早打通；未验证功能明确标注。
- **OpenSSH Server 默认配置**：默认 shell、sftp 子系统、执行策略、Defender；见 §6.9；文档给出 Windows 端配置清单。
- **路径/编码/控制台差异**：文件协议 + UTF-16 API 转换 + 字节级 golden；平台差异覆盖文件。
- **网络/DNS 行为差异**：Windows `getaddrinfo` vs Linux 自研 DNS；回环测试优先；差异文档化。
- **OS/内核/UEFI 边界（用户确认）**：H 只是编程语言；不把 OS/内核/UEFI/引导/驱动/用户态项目纳入 H 的 1.0 计划；可选 freestanding 目标仅作为编译器/语言能力，不附带 OS 项目；社区独立项目与 H 语言计划分开。
- **游戏/图形依赖与远程验证**：Linux 依赖 X11/ALSA（系统库，经 FFI）；Windows 依赖 User32/GDI32/WinMM（系统 DLL）；CI/SSH 用无头渲染；真实窗口/音频在交互桌面手动验证并记录；Wayland/3D/引擎 1.x；软件渲染性能用独立基准约束。
- **自举/Windows host**：Windows 作为编译器 host 需自举或移植（1.x）；1.0 的 Windows 支持为交叉编译 + 真机运行。
- **维护成本**：三平台 + 两个架构 + 系统 profile 需要测试自动化与分层范围；按 [1.0_PLAN.md](1.0_PLAN.md) L0 清单控制范围。

---

*实现进度更新时同步修改本文件与 [1.0_PLAN.md](1.0_PLAN.md)、[ROADMAP.md](ROADMAP.md)、[CHANGELOG.md](CHANGELOG.md)。*
