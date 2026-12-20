# Hydrogen (H) 1.0.0 发布说明

发布/标签：`v1.0.0`（正式 release，非 pre-release）
发布日期：2026-12-20；发布提交 `1998e03ecb893316c9d9cebc3b2d14cea6e9e29c`（tag `v1.0.0`）
仓库：<https://github.com/XiaxiaStudio/hydrogen>

> Hydrogen 是一门**静态类型、编译型、无 GC、值语义**的轻量级编程语言，编译器用 C++20 从零实现，后端完全自研（不依赖 LLVM/汇编器/链接器/libc，生成自包含的原生机器码）。1.0.0 是首个正式版本；0.1.0–0.5.0-dev 均为 0.x 预发布阶段，迁移说明见 [MIGRATION_0.x_to_1.0.md](MIGRATION_0.x_to_1.0.md)，完整变更见 [CHANGELOG.md](CHANGELOG.md)。

> 注：本文档记录 1.0.0 的历史状态；**1.1.0 起源文件扩展名已由 `.hy` 改为 `.hydro`**，迁移与验证见 [RELEASE_NOTES_1.1.0.md](RELEASE_NOTES_1.1.0.md)。

## 1. 平台与目标矩阵

| 目标 | 产物 | 状态 | 真实主机验证 |
|---|---|---|---|
| `aarch64-linux` | 静态 ET_EXEC ELF64（FFI 时动态）；`-g` 可带 DWARF v4 调试节 | Tier 1，语言面完整 | 真实 ARM64 Linux 主机（本仓库开发机） |
| `x86_64-linux` | 静态 ET_EXEC ELF64（FFI 时动态） | Tier 1，语言面完整 | qemu-x86_64 + **WSL2 真实 x86-64 内核**（`docker-desktop` 发行版）；裸机 x86-64 未测 |
| `x86_64-windows` | PE32+ 控制台 EXE（kernel32/shell32/ws2_32 静态导入 + 动态 DLL 加载） | Tier 1，W0–W5 全部实现 | **真实 Windows 11**（`win` 主机，SSH/OpenSSH，Session 0；窗口/音频 API 成功但不可见/不可听） |

- Windows 真实窗口/键盘鼠标交互与可闻的 WinMM 音频输出属于**交互桌面人工验证**，SSH Session 0 不算通过；清单见 [GAME_DEV.md](GAME_DEV.md) §14.5 与 [WINDOWS_BACKEND.md](WINDOWS_BACKEND.md) §14.5，状态记为 pending 用户确认。
- 裸机 x86-64 无可用主机，未单独验证；WSL2 是真实 x86-64 内核，覆盖了同一 ELF64/ABI 路径。

## 2. 1.0.0 的主要能力

### 2.1 语言核心
- 静态类型、值语义（深克隆/结构相等/格式化）、无 GC；`let`/`var`/`const`、泛型函数/结构体/枚举/方法、trait（默认方法、泛型 impl、静态/实例方法）、关联类型与泛型 trait 方法、`dyn Trait` trait 对象（vtable 动态分派、对象安全诊断）。
- 模式匹配：嵌套枚举、`match` 穷尽性（模式矩阵）、guard、or-pattern、Int 范围模式、结构体模式、**数组模式**（`[a, ..rest]` 等，长度+元素矩阵）、`if let`/`while let`。
- 聚合：`Array<T>`（含 `Array<Bool>` 位打包）、`String`（UTF-8 字节索引/完整方法）、`Map<K,V>`、`Set<T>`（插入顺序、无序相等、`Set { ... }`/`Set::new()`）、`Box<T>` 递归类型、`Option`/`Result`/`?`、闭包/lambda（按值捕获）、函数值与高阶方法（`map`/`filter`/`reduce` 等）、内建 `Iterator<T>` 协议与惰性适配器。
- Int/Float 语义与格式化、最短往返浮点、逐位一致的 Float 数学、`const` 惰性初始化、`args()`、动态格式串、`eprintln`。
- 系统编程（1.0 新增）：`unsafe` 块/函数、裸指针 `*const T`/`*mut T`、`addr_of`/`addr_of_mut`、`size_of`/`align_of`/`offset_of`、`#[repr(C)]`/`packed`/`align(N)`、`volatile`、原子类型与 `Ordering`/`fence`、同步原语 `Mutex`/`RwLock`/`Condvar`/`Once`；`no_std` 风格系统钩子 `#[panic_handler]`、`#[global_allocator]`/`Allocator`、`raw_alloc`/`raw_free`；调用约定 `extern "C"/"aapcs64"/"sysv"` 校验与 `#[link_name = "..."]`（ARM64 + x86-64 Linux；Windows FFI 为 `extern "C"`/Win64 ABI）。
- 并发：`spawn`/`JoinHandle`（panic 传播）、无界/有界 `Channel<T>`（`try_send`/`close`）、线程局部 TLS、`test` 模式（worker 线程 + panic 捕获 + 测试运行器 PE）。

### 2.2 标准库与运行时
- 纯系统调用运行时（ARM64/x64 Linux）：堆、字符串/数组/Map/Set/JSON、文件/环境/时间/进程、TCP/DNS/IPv6（阻塞式；`tcp_listen` 仅 IPv4，其余客户端支持 IPv4/IPv6）、数学内建、格式化。
- `stdlib/` 纯 H 游戏/应用库（`stdlib/gfx/`）：RGBA8888 `Canvas` 与 `GfxCmd` 保留光栅器、8x8 位图字体、PNG 编解码、BMP、WAV PCM16、输入脚本/边沿、无头帧捕获、X11（Linux FFI）与 **User32/GDI32/WinMM（Windows，纯 H `win32.hy`/`winmm.hy` + Win64 WndProc thunk `h_win_wndproc`）** 窗口/音频后端、ALSA 混音器。
- 纯 H L1 标准库模块（`stdlib/regex.hy`、`datetime.hy`、`log.hy`、`httpc.hy`，见 [STDLIB.md](STDLIB.md)）：正则（`.`/`*`/`+`/`?`/`|`/分组/字符类/锚点/`\d\w\s`，无 lazy/`{m,n}`/反向引用/环视/Unicode 类）、UTC 日期时间、日志器、HTTP/1.1 客户端（无 TLS/超时/重定向）。
- 示例：`examples/games/{snake,tetris,pong}.hy` 三平台（无头 golden 逐字节一致）；`breakout.hy` 见 1.x；模板/脚手架 `hydrogen new`/`init`。

### 2.3 工具链
- `hydrogen run/build/check/test/fmt/lsp/new/init/version/help`；包/项目模式（`hydrogen.toml`、路径依赖、flags、`[ffi.abi]`）、`--include`/`--link`/`--ffi-abi`、`--target`（`aarch64-linux`/`x86_64-linux`/`x86_64-windows` 及别名）、`--test-mode`、`-g`/`--debug`。
- LSP：诊断、hover、定义、格式化、补全（成员/模式绑定/结构体字段/枚举变体/`Type::`/`Self::`/`Set` 等）、嵌套 documentSymbol、跨 import 顶层符号补全、局部 rename/prepareRename（46 项检查，见 [LSP.md](LSP.md)）。
- 调试：ARM64 静态 ELF `-g`/`--debug` 发射 DWARF v4 `.debug_info`/`.debug_line` 等 9 节，gdb 行号/断点/单步/`disassemble /s`/回溯可用（`make test-dwarf` 272 项，见 [DEBUG.md](DEBUG.md)）；**无变量/类型信息**，x86-64/Windows 尚未发射（L1）。
- 远程验证：`tests/tools/remote_run.py`（Linux/Windows/WSL 文件协议，SSH 无密码 BatchMode）、`tests/windows/run_windows_tests.py --host win`、`tests/games/run_game_tests.py --windows-host win`；`hydrogen run --remote`；`--transport-test`。

### 2.4 平台实现亮点
- x86-64 Linux 全语言面：Map/IO/JSON、线程/Channel/TLS/test、TCP/DNS/IPv6、FFI/动态 ELF64、Box/dyn/范围/结构体/数组模式、迭代器/关联类型、同步原语、系统编程切片与钩子、`Set<T>`、调用约定/`#[link_name]`（见 [X64_BACKEND.md](X64_BACKEND.md) §16–§24）。
- x86-64 Windows W0–W5：PE64 写入器、Win64 运行时、args/stdin/env/文件/时间/exec、线程/TLS/Channel/JoinHandle/test 模式、Winsock2 TCP/DNS/IPv6、`extern "C"` FFI 动态加载 DLL/Win64 ABI、User32/GDI32/WinMM 图形音频 + 三示例无头 golden（见 [WINDOWS_BACKEND.md](WINDOWS_BACKEND.md) §7–§14）。
- 平台门控 FFI：`.linux.hy`/`.windows.hy` 模块中的 `extern "C"` 声明按构建目标自动改写为返回零值的 H 桩（构建约定，非语言语法），同一源码可在三平台构建并选择对应后端（见 [COMPILER.md](COMPILER.md) 与 [GAME_DEV.md](GAME_DEV.md)）。
- Windows W5 起启用 unsafe/裸指针/volatile/布局/repr；原子/同步原语/数组模式/`Set<T>`/系统钩子仍以清晰 `x86_64-windows target` 诊断拒绝。

## 3. 验证结果（1.0.0 发布提交）

> 环境：Linux aarch64 主机（g++ 14.2，GNU/Linux）；qemu-x86_64-static；真实 Windows 11 主机 `win`（OpenSSH，Session 0）；WSL2 `docker-desktop` 发行版（真实 x86-64 内核）。

| 门禁 | 结果 |
|---|---|
| `make clean && make -j4` | 0 warnings |
| `tests/run_tests.py` | **618 passed, 0 failed**（run 134 / native_run 134 / compile_fail 199 / probes 51 / CLI 11 / project 8 / native 19 / native_test 3 / fmt 8 / HTTP 4 / LSP 46 / test block 1） |
| `tests/native_diff.py`（冻结 golden） | **403/403** |
| `tests/x64/run_x64_tests.py`（netns） | **307 passed, 0 failed**（234 夹具 + 7 `ffi/` + 12 FFI 元数据/负例 + 21 CLI/ELF + 33 Windows 构建/拒绝检查） |
| `tests/x64_corpus_audit.py` | **200 = 199 matched / 1 unsupported（`ffi_abi_aapcs64`，aapcs64 为 aarch64 专属 ABI）/ 0 failures** |
| `tests/stability_smoke.py` | **44 cases, 0 failures** |
| `tests/games/run_game_tests.py` | 本地 **38/0**；`--windows-host win` **51/0**（三示例默认+脚本 golden 与 `--audio --audio-device null` 摘要真机逐字节一致） |
| `tests/windows/run_windows_tests.py` | 本地 **765/0**；真实 Windows **768/0**（53 夹具） |
| `tests/tools/remote_run.py --suite x64`（真实 Windows，可运行夹具） | **173/0/0** |
| WSL2 真实 x86-64 内核（ARM64 主机上） | `--suite x64 --exclude 'extern|ffi_|tcp_dns'` **220/0/0**；`--suite corpus --exclude 'ffi_'` **182/0/0**（WSL 无 glibc/ld.so，动态 FFI 夹具不在其列） |
| `make test-dwarf` | **272 checks passed** |
| `make test-pe64` | 10 fixtures / **3802 Python checks, 0 failures** |
| `X64_TOOLS_DIR=/tmp/x64tools tests/tools/x64_selftest.py` | ALL CHECKS PASSED |
| `tests/tools/remote_run_selftest.py` | 20 passed（`--windows-host win` 22） |
| `tests/release_check.py --full`（sanitizer/fuzz/math/pe64 等） | 见下方"最终门禁" |
| `hydrogen fmt --check --quiet` | 通过 |

**最终门禁**（1.0.0 release 构建，ARM64 主机，`unshare -rn` 下运行）：`python3 tests/release_check.py --full` → **17/17 steps PASS**：

| 步骤 | 结果 |
|---|---|
| build / fmt-check | `make -j4` 无待办；`fmt --check --quiet` 通过 |
| run-tests / golden-audit | 618/0；403/403 |
| dwarf-selftest / x64-suite / x64-corpus | 272；307/0；200=199/1/0 |
| stability / large-frame | 44/0；20 cases 0 failures |
| games / win-structural / remote-selftest / x64-selftest | 38/0；765/0；20/0；ALL CHECKS PASSED |
| sanitizers（ASan+UBSan 编译器 + 前端扫描 + 原生构建扫描 + 程序管线 + x64） | **PASS**，1558s，无报告 |
| fuzz-smoke | 270 compiler runs，seed 20261219，0 failures |
| x64-math | 10,873 cases，0 mismatches（sin/cos/tan/log/exp/pow + FMA） |
| pe64-selftest | 10 fixtures，3802 Python checks，0 failures |

补充远程验证（独立命令，同一 1.0.0 构建）：真实 Windows `run_windows_tests.py --host win` **768/0**、`run_game_tests.py --windows-host win` **51/0**、`remote_run.py --suite x64` 可运行夹具 **173/0/0**；`remote_run_selftest.py --windows-host win --windows-remote-dir F:/H/hydrogen-remote --wsl-host win` **23/0**；WSL2 真实 x86-64 内核：x64 **220/0/0**、corpus **182/0/0**。`tests/release_check_report.md` 为本地生成的报告（不入库）。

**性能**（ARM64 主机，`benchmarks/run_bench.py`，3 次新进程中位数，1.0.0 构建，见 [benchmarks/RESULTS.md](../benchmarks/RESULTS.md)）：

| benchmark | H (ms) | C++ (ms) | Go (ms) | Java (ms) |
|---|---:|---:|---:|---:|
| fib | 51.64 | 29.74 | 56.60 | 81.50 |
| loop_sum | 0.20 | 0.97 | 35.86 | 71.20 |
| sieve | 78.48 | 68.26 | 161.83 | 213.75 |
| sort | 106.04 | 183.06 | 246.76 | 341.79 |

H 在 4 项官方基准中快于 Go 与 Java；与 `-O3` C++ 各有胜负（loop_sum/sort 更快，fib/sieve 稍慢）。不承诺对所有程序更快；性能基线随每次发布复测。

**发布后验证（2026-12-20）**：GitHub Release 页面已创建（非 pre-release）；从 release 源包 `hydrogen-1.0.0.tar.gz` 解压后 `make -j4` 构建成功（`hydrogen version` = `Hydrogen (H) 1.0.0`）；`examples/hello.hy` 在 ARM64 本机运行、x86-64 交叉构建 + qemu 运行、以及 Windows x86_64 交叉构建后在真实 Windows 主机通过 `remote_run.py --transport-test` 运行，输出均为 `Hello, Hydrogen!`（退出码 0）。

## 4. 已知限制与 1.x/L1 未完成项（明确列出）

- **自举**：编译器仍为 C++20 实现，未自举；作为决策门/1.x 项，不阻塞 1.0。
- **x86-64/Windows 调试信息**：`-g` DWARF 仅 ARM64 静态 ELF；x64/Windows 与变量/类型 DIEs 为 L1。
- **系统编程 L1**：内联汇编、naked 函数、freestanding/`no_std` 无托管运行时、静态符号解析（无动态加载器场景）；Windows 上原子/同步原语/数组模式/`Set<T>`/系统钩子仍拒绝。
- **FFI**：仅标量/字符串参数与返回（Int/Float/Bool/String/CStr/Unit）；无结构体/枚举按值、回调/函数指针、数据符号；Windows 不支持 variadic 与回调（WndProc 为运行时内置 thunk）；`extern "win64"` 拼写未开放（请用 `extern "C"`，Windows 下即 Win64 ABI）。
- **类型系统**：无 `impl Trait`、泛型 trait 参数/`where`、关联类型默认值、无用户自定义 `Iterator`/`IntoIterator` trait、运算符重载、宏、反射、async/await。
- **性能/内部实现**：bump allocator 不回收（单次分配与线程栈不回收；仅 realloc 增长触发 global_allocator dealloc）；`Array` 容量上限 2^28、单次分配 4 GiB；Set/Map 线性扫描（无哈希）；fib 递归未做特殊优化；无 SSA/内联/边界检查消除。
- **平台**：Windows ARM64、macOS、WASM 未支持（1.x）；裸机 x86-64 未测（WSL2 真实内核已验）；Windows 真实窗口/音频交互桌面验证 pending 用户确认；Windows 图形后端为固定窗口（无 resize/全屏/多窗口/vsync/滚轮/IME）。
- **标准库/网络**：无 TLS/DoT/加密/压缩库（gfx 内嵌 zlib/PNG/BMP/WAV 编解码除外）；`tcp_listen` 仅 IPv4；`httpc` 仅明文 HTTP、无超时/重定向；`regex` 为功能子集。
- **工具链**：LSP 无 code action/语义高亮/增量同步/字段与方法重命名；格式化器不重排长行；包管理无 registry/发布/offline vendor；CI workflow 尚未启用（仓库 token 缺 `workflow` scope，本地产线脚本完整可用）。
- **已知行为**：`Map` 迭代顺序未指定（Json 键排序）；`JoinHandle` 析构分离；无 async；用户程序无界递归可耗尽栈。

## 5. 安装与构建

- 源码构建（需要 C++20 编译器与 Python 3 用于测试）：

  ```bash
  git clone https://github.com/XiaxiaStudio/hydrogen.git
  cd hydrogen
  make -j4
  ./build/hydrogen version        # Hydrogen (H) 1.0.0
  ./build/hydrogen run examples/hello.hy
  ```

- 交叉编译：`./build/hydrogen build prog.hy --target=x86_64-windows -o prog.exe`；在 x86-64 Linux 主机上运行 qemu 验证需设置 `HYDROGEN_QEMU=qemu-x86_64-static`。
- 游戏示例（Linux / Windows）：

  ```bash
  # Linux
  ./build/hydrogen run examples/games/snake.hy --include stdlib/gfx/x11_min.h --link X11 -- --headless --frames 90
  # Windows 交叉构建（真机运行）
  ./build/hydrogen build examples/games/snake.hy --target=x86_64-windows -o snake.exe \
      --include stdlib/gfx/win32_min.h --link kernel32 --link user32 --link gdi32 --link winmm
  ```
- 测试与门禁：`python3 tests/run_tests.py`、`python3 tests/release_check.py --full`、真机 `tests/windows/run_windows_tests.py --host win --remote-dir F:/H/hydrogen-remote`。
- 文档入口：[README](../README.md)、[SPEC](SPEC.md)、[COMPILER](COMPILER.md)、[CHANGELOG](CHANGELOG.md)、[CROSS_PLATFORM](CROSS_PLATFORM.md)、[WINDOWS_BACKEND](WINDOWS_BACKEND.md)、[X64_BACKEND](X64_BACKEND.md)、[GAME_DEV](GAME_DEV.md)、[STDLIB](STDLIB.md)、[DEBUG](DEBUG.md)、[LSP](LSP.md)、[STABILITY](STABILITY.md)。

## 6. 贡献者身份与发布流程注记

- 0.x 开发阶段的 AI/代理提交在 2026-12-20 统一改写为 `DeepSeek <370886271+deepseek-ai-bot@users.noreply.github.com>`（GitHub 账号 `deepseek-ai-bot`）；历史 0.1.0–0.4.0 的既有提交保留原作者。详见 [CHANGELOG.md](CHANGELOG.md) 与 [CONTRIBUTING.md](../CONTRIBUTING.md)。
- 1.0.0 发布门禁全部在 `v1.0.0` 标签的提交上执行；`tests/release_check_report.md` 为本地生成报告，不入库。
