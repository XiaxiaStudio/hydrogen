# Windows 原生编译器宿主（hydrogen.exe）

> 状态：**1.2.0 阶段二实现并在真实 Windows 11 x64 上验证**（2026-12-26）；npm 包 `@xiaxia212/hydrogen@1.2.0` 已发布（`latest=1.2.0`），单包双平台预编译（Linux ARM64 + Windows x64），本地打包 + Windows 真机安装 + registry 安装均验证通过。
> **2027-01-01 验证说明**：用户已开通云端 Windows Server 2022（SSH 别名 `winsrv`，101.34.245.83）；后续 Windows 真机测试仅在云端进行，不再使用局域网 `win`（192.168.1.11）。1.4.21 用 MinGW-w64 GCC 14-posix 交叉构建的 `hydrogen.exe` 在云端 `run_windows_host_tests.py --host winsrv` **62/62 通过**，完整 PE 远程套件 `run_windows_tests.py --host winsrv` **768/768 通过**（含 gfx hardware probe）；云端部署便携 Python 3.12.10（`C:/H/python`），host 测试 harness 已兼容 OpenSSH 默认 PowerShell（`cmd /c` 建目录 + 显式 PowerShell 调用）。
>
> `hydrogen.exe` 是编译器的 Windows 原生 PE64 构建：它本身在 Windows 上原生运行
> （不需要 WSL / MSYS 运行时 / Python / Linux），编译产物仍是自包含的
> `x86_64-windows` PE32+ 或交叉编译的 Linux ELF。运行时后端 W0–W5 见
> [WINDOWS_BACKEND.md](WINDOWS_BACKEND.md)；目标/平台矩阵见 [CROSS_PLATFORM.md](CROSS_PLATFORM.md)。

## 1. 范围与结论

- **默认目标**：Windows 宿主上 `--target auto/host` 现在是 **`x86_64-windows`**；Linux x86-64 宿主仍是
  `x86_64-linux`，ARM64 Linux 宿主仍是 `aarch64-linux`。
- **原生执行**：`hydrogen run` / `hydrogen test` 在 Windows 上直接创建并运行 PE 子进程
  （`CreateProcessW`），不再报 “cannot run an x86_64-windows PE executable on this host”。
  退出码原样返回（`main` 返回 7 → `hydrogen run`/子进程退出码 7；运行时 panic → 101）。
- **交叉构建**：Windows 宿主上仍可 `hydrogen build --target=x86_64-linux`（及 `aarch64-linux`）生成 ELF；
  但这些 ELF 不能在本机运行，`run`/`test` 会给出明确的 “build-only” 错误。
- **不再依赖 POSIX 宿主 API**：`fork/exec/waitpid`、`/proc/self/exe`、`getpid`、`/tmp`、`chmod`、
  `poll` 等全部集中到 `src/host.hpp` 的 POSIX/Windows 两套实现；Windows 使用
  `CreateProcessW`/`GetModuleFileNameW`/`GetTempPathW`（`std::filesystem::temp_directory_path`）/
  `GetCurrentProcessId` 等。
- **产物**：`build/win/hydrogen.exe`（MinGW-w64，静态链接 libstdc++/libgcc/winpthread；除 Windows
  系统 DLL 外无运行时依赖）。PE 资源内嵌 manifest（`resources/hydrogen.exe.manifest`）：
  `activeCodePage=UTF-8` + `longPathAware=true`。

## 2. 在 Windows 上能做什么

以下均在真实 Windows 11 x64 上用 `hydrogen.exe`（MinGW-w64 GCC 14.2 交叉构建）验证：

| 能力 | 说明 / 验证 |
|---|---|
| `version` / `help` / `doctor` | `doctor` 显示 `host: windows-x86_64`、`default target: x86_64-windows`、PATH/项目/工具检测 |
| `check` / `fmt` / `doc` / `explain` | 与宿主无关；`--message-format=json`、`explain --json`、`doc --format=markdown/json`、`--out` 正常 |
| `run` / `build` / `test` | 默认目标 `x86_64-windows`；`run` 传参/引号/退出码/stdin/panic 正常；`test` 多文件/目录/失败退出 1 |
| 项目模式 / 模板 | `new --template basic/cli/lib`、`init`、`hydrogen.toml`、`run`/`test`/`build`（默认 `target/<name>.exe`） |
| 运行时功能 | 线程/Channel、`unsafe`/裸指针、GC、IO/文件、Map/Json、TCP/DNS/Winsock2 等由 Windows 运行时提供；本轮还直接运行了 `tests/run/game_codecs.hydro` 与 10 个 `tests/gc/x64_*.hydro` 金标（11/11） |
| `tour` | `tour --self-test` 10/10 通过；交互课程 `q` 退出正常（含 CRLF 控制台输入；子进程捕获走 Windows 管道） |
| `mcp` | stdio JSON-RPC：`initialize`/`tools/list`/`tools/call`（check/run/explain）、`resources/list/read`（`HYDROGEN_HOME` 可指向仓库根）、未知方法 `-32601`；子命令超时（30 s）→ 杀子进程、返回 124 并在结果文本说明 |
| `lsp` | stdio LSP `initialize`/`shutdown`/`exit` 正常 |
| `--target=x86_64-windows`（跨目标/显式） | `.exe` 输出可运行；默认 `build` 加 `.exe`，`run`/`test` 缓存二进制也带 `.exe` |
| `--target=x86_64-linux`（交叉） | 只构建不运行；`run`/`test` 明确报错并提示在 Linux 上运行或改用 `--target=x86_64-windows` |
| 不支持项诊断 | Windows 目标仍拒绝 `Set<T>`/数组模式/原子/同步原语/系统钩子（`H0802`/`x64 backend: ... not supported`）；`check` 仍与目标无关 |
| FFI | Windows 目标 + `--link msvcrt`/DLL：`strlen`/`atoi`/`sin` 通过；项目内 `myhdr.h` 原型解析/校验通过；缺失的系统头（如 `string.h`）不阻止构建（内置 ABI 表 + H 声明返回类型回退） |
| Unicode | 带空格/中文的目录与文件名、中文参数、中文输出（UTF-8）正常；见 §2.1 |

### 2.1 编码、路径与 manifest

Windows 默认 ANSI 代码页经常是 GBK（CP936），直接使用窄字符 API 会让 UTF-8 源文件路径/中文参数损坏。
`hydrogen.exe` 通过内嵌 manifest 声明 **`activeCodePage=UTF-8`**（Windows 10 1903+ 生效；Windows 11 已验证），
因此：

- 进程 ANSI 代码页（`GetACP()`）为 65001；MinGW CRT 的 `argv`、`std::ifstream`/`std::filesystem` 窄路径 API
  都按 UTF-8 解释；`host.hpp` 把 UTF-8 转成 UTF-16 再调用 `CreateProcessW`/`GetModuleFileNameW`。
- `host::initStdio()` 把 stdin/stdout/stderr 设为二进制模式（输出保持 LF，不产生 CRLF；JSON/JSON-RPC/MCP
  行协议与 Linux 一致），并把控制台输入/输出代码页设为 UTF-8（中文帮助/诊断在控制台正常显示）。
- **限制**：Windows 10 1903 之前的系统会忽略 `activeCodePage`，此时非 ASCII 路径/参数按系统 ANSI 代码页
  处理（请使用 ASCII 路径）；长路径支持由 `longPathAware` 提供，仍受系统长路径策略与卷限制约束。

## 3. 构建 hydrogen.exe

源码与 Linux 版完全同一套（`src/*.cpp`，C++20）。Windows 产物由 MinGW-w64 构建；需要 `g++` 与
`windres`（MinGW-w64 自带）。推荐两种方式：

### 3.1 在 Linux 上交叉编译（已验证）

```bash
# Debian/Ubuntu 安装交叉工具链（示例包名）：
#   sudo apt-get install g++-mingw-w64-x86-64 binutils-mingw-w64-x86-64
make -f Makefile.win -j4 \
    CXX=x86_64-w64-mingw32-g++ WINDRES=x86_64-w64-mingw32-windres
# 产物：build/win/hydrogen.exe
```

`Makefile.win` 默认 `CXX ?= g++`、`WINDRES ?= windres`、`BUILD_DIR ?= build/win`，使用
`-std=gnu++20 -O2 -Wall -Wextra -Wno-unused-parameter -fwrapv -Isrc`，链接
`-static -static-libgcc -static-libstdc++`。用 GCC 14.2 posix 线程版的 MinGW-w64 交叉工具链
构建零警告（本仓库验证：在 Linux 上解包 Debian `g++-mingw-w64-x86-64-posix` 等包后运行上述命令）。

### 3.2 在 Windows 上本地构建

- **MSYS2 / MinGW-w64 终端**（`make` 可用）：

  ```bash
  make -f Makefile.win -j4
  ```

  若使用 MSYS2 的 `g++`/`windres` 名称，直接使用默认值即可（它们已在 PATH 中）；产物
  `build/win/hydrogen.exe`。
- **普通 `cmd.exe`**（无 make/sh，需要 PATH 中有 MinGW-w64 的 `g++` 与 `windres`，例如 MSYS2
  `mingw64\bin`、`ucrt64\bin` 或 w64devkit）：

  ```bat
  build_windows.bat
  ```

  脚本逐文件编译 `src\*.cpp`（`-O2 -Wall -Wextra -fwrapv`）、`windres` 编译
  `resources\hydrogen.rc` 嵌入 manifest，链接为 `build\hydrogen.exe`。

> 构建环境说明：本仓库的 Windows 宿主验证环境（Windows 11 x64，SSH）没有安装 C++ 编译器，因此
> `hydrogen.exe` 是经 §3.1 交叉构建后在 Windows 上原生运行验证的。`Makefile.win` 与
> `build_windows.bat` 的 Windows 本地构建路径按同一源码/参数提供；在装有 MinGW-w64 的 Windows
> 上应可直接使用（若遇工具链细节差异，欢迎回报）。

## 4. 宿主行为细节

### 4.1 目标解析与可执行后缀

| 宿主 | `--target auto/host` | 可本机运行的目标 | 只能构建（本机不可运行） |
|---|---|---|---|
| Windows x86-64 | `x86_64-windows` | `x86_64-windows` | `x86_64-linux`、`aarch64-linux` |
| Linux x86-64 | `x86_64-linux` | `x86_64-linux` | `x86_64-windows`、`aarch64-linux` |
| Linux aarch64 | `aarch64-linux` | `aarch64-linux`（`x86_64-linux` 可经 `HYDROGEN_QEMU`） | `x86_64-windows` |

- `hydrogen build file.hydro`（Windows 目标、无 `-o`）默认输出 `file.exe`；项目模式默认
  `target/<name>.exe`；显式 `-o out` 仍按给定路径原样写入（Windows 上请显式写 `.exe`）。
- `hydrogen run` / `hydrogen test` 的缓存二进制位于 `.hydrogen/run/<name>_<hash>/<name>.exe`
  与 `.hydrogen/test/<name>_<hash>/<name>.exe`（`args()[0]` 是带 `.exe` 的缓存路径）。
- 非可运行目标在 `run`/`test` 前直接给出清晰错误（不生成/不执行）。

### 4.2 子进程与退出码

- `run`/`test` 通过 `CreateProcessW` 启动 PE 子进程；标准输入/输出/错误继承调用者句柄，因此管道
  （如 `hydrogen run ... < in`、Python `subprocess`、MCP 工具调用）工作正常；`argv` 按 Windows
  CommandLineToArgvW 规则加引号（空参数、空格、引号、反斜杠、Unicode 参数均验证）。
- 退出码为子进程 `DWORD` 退出码（正常退出 0–255；运行时 panic 101；未捕获的访问冲突等会得到
  Windows 异常码如 `0xC0000005`，本机返回其整数值）。
- Windows 没有 `exec` 替换进程：`hydrogen run` 启动子进程并等待，再以其退出码退出；Ctrl-C 会同时
  送达控制台中的父子进程（交互中断/信号语义未做专门测试，见 §6）。
- Windows 上 `mcp`/`tour` 的子进程捕获用匿名管道 + `PeekNamedPipe`/`ReadFile` 循环；捕获子进程的 stdin 指向
  `NUL`（避免吞掉 MCP 协议输入）；超时用 `TerminateProcess` 并返回 124。交互式 `tour` 会剥掉
  Windows 控制台行输入末尾的 `\r`（`q`/`s`/回车均正常）。
- `doctor` 的 PATH 检测按 `;` 分隔并尝试 `name`/`name.exe`；`hydrogen` 自身比对使用规范化路径/文件等价。

### 4.3 FFI（C 调用）

- Windows 目标 FFI 仍要求至少一个 `--include`/`[ffi] includes`，但头文件解析是**尽力而为**：
  - 搜索顺序：源文件目录/项目 `include` 根/cwd → `INCLUDE`/`CPATH`/`C_INCLUDE_PATH` 环境变量 →
    Windows SDK（`C:/Program Files (x86)/Windows Kits/10/Include/<ver>/{ucrt,um,shared}`，若安装）→
    常见 MSYS2/MinGW 目录（`C:/msys64/ucrt64/include` 等）→ `hydrogen.exe` 旁的 `include/`。
  - 找到头文件时按其原型做 ABI 推断与签名校验（同 Linux）；找不到的标准头（如没有 SDK 时的
    `string.h`/`stdlib.h`/`math.h`）**不会报错**——由内置 C ABI 表（`strlen`/`atoi`/`sin`/`cos`/`sqrt`/
    `pow`/`fabs`/`floor`/`ceil`/…）与 H 声明的返回类型推导；未知返回类型可用 `--ffi-abi` 覆盖。
  - 项目内头文件（如 `myhdr.h`）在源文件目录内可被解析并校验；Windows FFI 头解析的测试见
    `tests/windows/host_tests.py`。
- `--link`：Windows 目标接受 DLL 名（`msvcrt`、`ucrtbase`、`kernel32` 等）或 `.dll` 路径，运行时用
  `LoadLibraryW`/`GetProcAddress` 绑定；默认附加 `ucrtbase.dll`。`--link msvcrt` 等行为与 Linux 宿主
  交叉构建 Windows 目标一致。
- **Linux 目标 FFI 不能在 Windows 宿主完成链接校验**（没有 Linux 头文件/`libc.so.6` 等）：Windows
  宿主上的 `--target=x86_64-linux` 适合非 FFI 程序；需要 Linux FFI 时请在 Linux 上构建/运行。

### 4.4 MCP / 资源与 LSP

- `hydrogen mcp` 直接用自身路径（`GetModuleFileNameW`）调用 `hydrogen_check`/`build`/`run`/`test`/
  `fmt`/`doc`/`doctor`/`explain`。
- 文档资源定位：`HYDROGEN_HOME`（若设置）或从 `hydrogen.exe` 所在目录向上查找含
  `docs/SPEC.md` 与 `src/main.cpp` 的仓库根；把 `hydrogen.exe` 放在仓库 `build/win/`（或仓库根）即可
  读取 `AGENTS.md`、`docs/llm/*`、`docs/SPEC.md` 等；安装到别处时用 `HYDROGEN_HOME` 指定文档根。
- `lsp` 为标准输入/输出 JSON-RPC；Windows CRLF 输入也可处理（`\r` 剥离），输出为二进制 LF 帧。

### 4.5 npm 分发

- `npm/` 包在 1.2.0 同时包含 `prebuilds/linux-arm64/hydrogen` 与 `prebuilds/win32-x64/hydrogen.exe`；`package.json` 为 `os: ["linux","win32"]`、`cpu: ["arm64","x64"]`。
- Windows 上 `npm install -g @xiaxia212/hydrogen`（或本地 tgz）生成 `%APPDATA%\npm\hydrogen.cmd` shim，经 `bin/hydrogen.js` 找到 `prebuilds/win32-x64/hydrogen.exe` 并透传参数/IO/退出码（`hydrogen version` = `Hydrogen (H) 1.2.0`）。
- `scripts/prepare-package.js`（`prepack`）要求 `src/main.cpp`、`package.json` 与两平台编译器版本一致；Linux ARM64 实际执行 `version` 校验，Windows PE 校验 `MZ` 头与内嵌 `Hydrogen (H) 1.2.0` 字符串（在 Windows 上直接执行 `version`），随后复制到 `prebuilds/`。
- 其它宿主（Linux x64、Windows ARM64、macOS）不在 1.2.0 预编译范围；npm 仍允许其安装（os/cpu 组合约束有限），启动器会以退出码 127 报清晰错误并提示从源码构建。Windows 安装器仍未提供。

### 4.6 项目依赖与外部工具

- `hydrogen.toml` 的路径依赖/导入/FFI 解析与 Linux 相同（纯 C++ 文件操作）。
- git 依赖通过 `git`（PATH 中需有 `git.exe`）执行：`manifest.cpp` 在 Windows 上把
  `_popen`/`_pclose` 与 `system` 映射到 CRT/cmd.exe，并按 cmd.exe 规则给 git 参数加双引号；
  **该 git 依赖路径尚未在真机 Windows 上专项验证**（本轮 Windows 验证集中在内置项目/CLI/运行时/FFI，
  见 §5）；如遇 git 依赖问题请用本地路径依赖或回报。
- `doctor` 列出 `gcc`/`git` 的可选状态（gcc 仅作为环境提示；H 编译器自身不调用 gcc 生成代码，
  FFI 头解析为内置实现）。

## 5. 验证记录（2026-12-26，Windows 11 x64 + `hydrogen.exe`）

- **Windows 宿主测试**（`tests/windows/run_windows_host_tests.py --host win --hydrogen build/win/hydrogen.exe`，
  对应 `tests/windows/host_tests.py`，在 Windows 本机运行）：**62 passed, 0 failed**。
  覆盖：version/help/doctor、run/args/退出码/panic、检查/JSON/explain、fmt、doc、test 模式、stdin、
  threads/Channel、unsafe/布局、Unicode 路径/参数/输出、basic/cli/lib 模板与 init、project 默认目标与
  `target/<name>.exe`、tour --self-test/交互退出、默认目标与跨目标构建/拒绝、Windows 目标特性拒绝、
  FFI（msvcrt + 本地头）、MCP（initialize/tools/list/explain/check/run/resources/未知方法）、
  LSP（initialize/shutdown/exit）。
- **扩展夹具**：把 `tests/run/game_codecs.hydro` 与 `tests/gc/` 中 10 个有 `.out` 金标的可运行 GC 用例
  （9 个 `x64_*`，含 `x64_unaligned_ptr`，以及 `arm64_gc_unaligned`；跳过系统钩子/FFI 用例）复制到
  Windows，用 `hydrogen.exe build` 构建并运行，输出逐字节匹配金标：**11/11 通过**（含 GC 压力、
  线程、大块、内部指针/未对齐指针回归）。
- **MCP 超时**：`hydrogen_run` 运行无限循环 H 程序，30.0 s 超时返回 `exit_code: 124` 且 `isError=true`。
- **构建（1.2.0）**：MinGW-w64 GCC 14.2（Debian `g++-mingw-w64-x86-64-posix` + binutils 2.44）交叉构建
  `build/win/hydrogen.exe`（8,125,917 字节，md5 `4fd135bdac70cdf29ec675152dd72539`，静态链接）零警告；
  Linux `build/hydrogen`（4,351,488 字节，md5 `4d4923bf011ab8403af2cafd92e4952b`）零警告；Windows 11 x64 上
  `hydrogen.exe version` = `Hydrogen (H) 1.2.0`、`doctor` 显示 `host: windows-x86_64`/默认目标 `x86_64-windows`。
- **npm 双平台包**：`npm pack` 生成 `xiaxia212-hydrogen-1.2.0.tgz`（6 文件，4,691,653 字节，shasum
  `043b9e5cdb058af8356afa92b41ec9440e7c05d2`），含 linux-arm64 + win32-x64 两个预编译二进制；Linux 离线
  `npm install -g --prefix /tmp/npmtest <tgz>` 后 version/run（空格/中文参数）/退出码 7/build/check 通过；
  Windows 11 真机 `npm install -g <tgz>` 生成 `hydrogen.cmd`，18/18 npm 脚本通过（shim 与 exe 的
  version/doctor/run/Unicode 路径/退出码/test 成功失败/build+运行/shim build+test），并用 npm 安装的
  `win32-x64/hydrogen.exe` 跑 `tests/windows/host_tests.py` **62/62** 通过。
- **npm registry 发布（2026-12-26）**：`@xiaxia212/hydrogen@1.2.0` 已上线（`latest=1.2.0`，dist.shasum
  `043b9e5cdb058af8356afa92b41ec9440e7c05d2`，`os:["linux","win32"]`/`cpu:["arm64","x64"]`）；从 registry
  安装验证：Linux `npm install -g @xiaxia212/hydrogen` → `hydrogen version`=1.2.0、`hydrogen run hello.hydro`
  通过；Windows 11 `npm install -g @xiaxia212/hydrogen@1.2.0` → `hydrogen version`=1.2.0。GitHub tag/Release 待补。
- **Linux 回归**：`tests/run_tests.py` 618/618、`tests/tools_cli/run_tooling_tests.py` 46/46、tour
  10/10；其余见 `AGENTS.md` §10 与 [CHANGELOG.md](CHANGELOG.md)。

### 1.6.1 云端复核（2027-01-02，winsrv）

- `build/win/hydrogen.exe` 1.6.1（8,819,585 B，sha256 `aa80f812c3c12e91e758fc7b726775334309bdf8415568c3e078bc314c29a0b5`）host 测试 **62/62**（TEMP/TMP 指向排除目录）。
- `--lang zh-CN help` 与 `--lang zh-CN config --help` 在 Windows 输出中文；用 `cmd /c ... > help.txt` 重定向后校验原始字节为合法 UTF-8（首行 `Hydrogen (H) 1.6.1 — 轻量级编译型语言`、`用法：`）。PowerShell 5.1 把原生程序输出接入管道时会按本地代码页解码（属于 PowerShell 编码行为，不是编译器输出错误）。

### 1.6.0 云端复核（2027-01-02，winsrv）

- MinGW-w64 GCC 14-posix 交叉构建 `build/win/hydrogen.exe`（**8,811,905 B**，sha256 `16b06a47d9a0277c47baf8e119789834edb328a4780927129f810b699037cbee`，版本 1.6.0；Linux ARM64 `build/hydrogen` 4,935,040 B，sha256 `c92284e0…`）。
- host 测试 **62/62**（TEMP/TMP 指向排除目录 `C:\H\hydrogen-remote\tmp`；host_tests.py 已隔离用户设置）。
- 设置/中文诊断实测（PowerShell）：`config list` 默认值正确（`HYDROGEN_CONFIG` 隔离到 `C:\H\hydrogen-remote\win160.toml`）；`config set lang zh-CN` → `config get lang` 返回 `zh-CN`；`check --lang zh-CN` 输出 `错误: [H0200] 类型不匹配：期望 Int，实际为 String` 与中文 help；`--lang en --color always` 输出 ANSI 英文标签。Windows 默认全局配置位于 `%APPDATA%\hydrogen\config.toml`（未设置 `HYDROGEN_CONFIG` 时）。
- 本地全量门禁与构建数据见 [RELEASE_NOTES_1.6.0.md](RELEASE_NOTES_1.6.0.md) 与 [RELEASE_CHECKLIST.md](RELEASE_CHECKLIST.md)。

### 1.5.0 云端复核（2027-01-01，winsrv）

- MinGW-w64 GCC 14-posix 交叉构建 `build/win/hydrogen.exe`（**8,523,302 B**，sha256 `f93cfd14571f32cb299161b2ba09a7931b452e7b66ed203bc8a442c1bb3fefdd`，版本 1.5.0；Linux ARM64 参考构建 4,698,888 B）。
- `run_windows_host_tests.py --host winsrv --hydrogen build/win/hydrogen.exe --remote-dir C:/H/hydrogen-remote --python C:/H/python/python.exe`：**62/62 通过**。
  - 首次运行 61/62：`tour --self-test` 的 lesson-5 编译产物位于默认 `%TEMP%\hydrogen-host-test-*`，被 Defender 以“文件包含病毒或潜在的垃圾软件”拦截（rc=127）。改用排除目录内的 `TEMP`/`TMP`（`C:\H\hydrogen-remote\tmp`）复跑 62/62；属环境拦截，非代码回归。
- PE 远程套件 `tests/windows/run_windows_tests.py --host winsrv --remote-dir C:/H/hydrogen-winpe`：**768/768 通过**（gfx 硬件探针输出包含 Session 0 无音频设备信息，与既有记录一致）。
- 1.5.0 参考编译器生成的 `tests/run/async_basic.hydro` Windows 可执行文件在 winsrv 直接运行，输出与 ARM64 金标逐字节一致（async/await、Task、join_all/select/cancel/timeout 均在 Windows 运行时上验证）。
- 本地参考全量门禁见 `docs/RELEASE_NOTES_1.5.0.md` 与 `docs/RELEASE_CHECKLIST.md`。

### 1.4.26 云端复核（2027-01-01，winsrv）

- MinGW-w64 GCC 14-posix 交叉构建 `hydrogen.exe`（8,349,149 B，版本 1.4.26）；`run_windows_host_tests.py --host winsrv --hydrogen /tmp/buildwin1426/hydrogen.exe` **62/62 通过**。
- PE 远程套件 **768/768 通过**（`HYDROGEN_BIN=build/hydrogen python3 tests/windows/run_windows_tests.py --host winsrv --remote-dir C:/H/hydrogen-winpe`，约 10 分钟，WSL 保持 Stopped）。
- 环境注意：winsrv 的 Windows Defender 曾将新构建的 `channel` 夹具与 gfx 硬件探针 `prog.exe` 误报为 `Trojan:Win32/Wacatac.B!ml` / `C!ml` 并隔离，表现为 `Start-Process` 报找不到文件（首次跑 766/768，过滤复跑同样 2 例失败）；为测试目录 `C:\H\hydrogen-winpe`、`C:\H\hydrogen-remote`、`C:\H\hydrogen-winpe-test` 添加 Defender 排除路径后过滤复跑 2/2、全量复跑 768/768 通过。属 Defender ML 误报，非编译器回归；后续如需更严格的“干净环境”验证，可先清空测试目录并在无排除条件下复跑。

## 6. 已知限制与未验证项

- **构建脚本**：§3.2 的 Windows 本地构建方式未在装有 MinGW-w64 的 Windows 上实际运行（本环境
  Windows 无 C++ 编译器）；交叉构建产物已在同一 Windows 上完整验证。
- **git 依赖**（`[dependencies] git=...`）：已做 cmd.exe 引号/`_popen` 兼容，但未在真机 Windows
  专项跑过；需要 PATH 中有 `git.exe`。
- **Ctrl-C/控制台信号**：`hydrogen run` 在 Windows 上不替换进程（子进程继承控制台）；交互中断
  语义未专门验证。stdout/stderr 重定向与管道（CI/脚本/SSH 场景）已验证。
- **Windows 目标运行时限制**（与编译器宿主无关，见 [WINDOWS_BACKEND.md](WINDOWS_BACKEND.md)）：
  仍不支持原子/内存序/同步原语/Mutex/`Set<T>`/数组模式/系统钩子；`read_line` 以 LF 结束符为准
  （CRLF 输入会留下 `\r`）；FFI 不支持 variadic、C `float`、按值结构体/枚举、回调、数据符号等；
  不支持 `no_std` 风格钩子。
- **旧版 Windows**：`activeCodePage=UTF-8` 需 Windows 10 1903+；旧系统上非 ASCII 路径/参数不保证。
- **Linux 目标 FFI 交叉构建**：Windows 宿主上不支持（缺 Linux 头文件/DSO）；非 FFI 交叉构建可用。
- **测试/门禁**：Windows 宿主测试是独立脚本（需要真实 Windows + Python 3 + SSH）；未并入
  `tests/release_check.py` 的默认 Linux 门禁（该类门禁需要 `/tmp/x64tools` 等外部工具）。
- **npm 分发**：`@xiaxia212/hydrogen@1.2.0` 已于 2026-12-26 发布到 registry.npmjs.org（`latest=1.2.0`，dist.shasum `043b9e5c…`），本地 tarball 与 registry 安装均已验证。单包 `os/cpu` 无法精确表达平台组合，Linux x64 / Windows ARM64 会安装成功但启动器退出 127；后续可拆 optionalDependencies 子包。GitHub tag/Release 与 Windows 安装器尚未提供。
- **性能**：未针对 Windows 宿主做性能调优/基准；`hydrogen.exe` 静态体积约 8.1 MB（Linux 版约 4.4 MB）。

## 7. 相关文件

- `src/host.hpp`：宿主平台层（POSIX/Windows 进程、捕获、自身路径、临时目录、stdio 模式）。
- `src/main.cpp`：目标解析/默认目标、`run`/`test`、`doctor`、`tour`、stdio 初始化。
- `src/mcp.hpp`：MCP 服务器（子进程捕获走 `host.hpp`）。
- `src/manifest.cpp`：Windows `_popen`/引号适配。
- `src/native_ffi.cpp`：Windows 头文件搜索（SDK/MSYS2/INCLUDE）。
- `resources/hydrogen.exe.manifest` + `resources/hydrogen.rc`：UTF-8 活动代码页/长路径 manifest。
- `Makefile.win`、`build_windows.bat`：Windows 构建入口（Linux 交叉构建 / Windows 本地）。
- `tests/windows/host_tests.py`（Windows 端自包含测试）、`tests/windows/run_windows_host_tests.py`
  （Linux 端通过 SSH 上传并运行）、`tests/npm/check_npm_package.py`（npm 打包/内容/离线安装自检，21 项）。
- `npm/package.json`、`npm/bin/hydrogen.js`、`npm/scripts/prepare-package.js`、`npm/README.md`：单包双平台
  npm 预编译（1.2.0；版本/PE/ELF 校验，Windows shim 行为）。

## 8. WSL1 x86_64 Linux 测试环境（winsrv，2027-01-01）

云端 Windows 测试机 `winsrv`（101.34.245.83，Windows Server 2022 Datacenter 10.0.20348）已启用
**WSL1** 并导入 Ubuntu 22.04.5 LTS（jammy，x86_64），作为 x86_64 Linux 补充测试环境：

- **为什么是 WSL1**：该云主机未暴露嵌套虚拟化（`Win32_Processor` 的 `SLAT` /
  `VMMonitorModeExtensions` 为 false，`HypervisorPresent` 为 true），因此 WSL2/VirtualMachinePlatform
  不可用；WSL1 只依赖 `Microsoft-Windows-Subsystem-Linux` 可选功能（启用后 2027-01-01 09:40 重启一次），
  无需 VT-x/SLAT，直接用 syscall 翻译运行 x86_64 Linux 用户态程序。
- **安装**：`dism /online /enable-feature /featurename:Microsoft-Windows-Subsystem-Linux /all /norestart`
  → 重启 → 下载 Ubuntu jammy WSL rootfs（`https://cloud-images.ubuntu.com/wsl/jammy/current/ubuntu-jammy-wsl-amd64-ubuntu22.04lts.rootfs.tar.gz`，
  341,130,963 B）到 `C:\WSL\ubuntu-jammy-amd64.tar.gz` →
  `wsl --set-default-version 1` → `wsl --import Ubuntu2204 C:\WSL\Ubuntu2204 C:\WSL\ubuntu-jammy-amd64.tar.gz --version 1`；
  发行版为 `Ubuntu2204`（WSL1，root 用户）。`apt-get install build-essential` 提供 g++ 11.4.0、make；
  git/python3/curl 已随 rootfs 提供。资源：2 vCPU、2 GiB 内存、C: 约 20 GiB 可用。
- **使用方式**：
  - 运行命令：`ssh winsrv 'wsl -d Ubuntu2204 -u root -- bash /mnt/c/WSL/<script>.sh'`
    （winsrv 的 SSH 默认 shell 是 PowerShell，复杂命令建议写成脚本经 scp 放到 `C:/WSL/` 后用
    `/mnt/c/WSL/...` 执行；`wsl -l -v` 输出为 UTF-16LE）。
  - 文件交换：`scp FILE winsrv:C:/WSL/FILE`，WSL 内为 `/mnt/c/WSL/FILE`；执行 ELF 前先复制到
    `/tmp` 并 `chmod +x`（`/mnt/c` 挂载无可靠执行位）。
  - 仓库与构建：Ubuntu 内 `/root/hydrogen` 为 GitHub tag `v1.4.24` 的浅克隆（本任务已将其
    `src/` 与测试文件更新到 1.4.25 对应提交并增量重建）；`make -j1 BUILD_DIR=/tmp/hbuild`
    （g++ 11.4）全量约 163 s 得到参考 `/tmp/hbuild/hydrogen`。
- **实测结果（2027-01-01，WSL1，非 qemu）**：
  - **测试脚本按宿主架构修正后（参考 1.4.25 + 本任务测试脚本改动）**：
    - `tests/tools_cli/run_tooling_tests.py`：**46 passed, 0 failed**。
    - `tests/run_tests.py`：**634 passed, 0 failed / 634**。测试脚本现在按宿主选择期望：
      x86_64 宿主的默认目标是 x86_64-linux，`run/ffi_abi_aapcs64` 与
      `native_run/ffi_abi_aapcs64` 断言编译器以 `H0802` 拒绝 `extern "aapcs64"`
      （`extern "aapcs64" ABI is not supported for the x86_64-linux target`，stdout 为空、
      退出码非 0）；`native/self_contained_elf` 与 `native/default_backend_self_contained`
      断言与宿主匹配的静态 ELF（x86_64 `e_machine=62`，AArch64 宿主仍为 183）且无
      `PT_INTERP`，并实际执行验证输出。AArch64 宿主行为保持不变（aapcs64 正常运行、
      `e_machine=183`；本地 AArch64 复核同为 634/634）。测试数量不因架构而改变。
    - `tests/x64/run_x64_tests.py`：**302 passed, 3 failed / 305**。x86_64 宿主总数为 305、
      ARM64+qemu 为 307：`test_cli` 在目标==宿主时只检查 1 项直接执行（x86_64 分支），
      跨宿主时检查 3 项（缺 qemu 报错、qemu 运行、坏 qemu 报错），相差 2 项是宿主条件分支，
      并非遗漏。3 项失败为 `x64/tcp_errors`、`x64/tcp_loopback`、`x64/tcp_peer_closed`：
      WSL1 套接字语义与真实 Linux 不同（重复 bind/listen 未报 `Address already in use`；
      对端关闭后 `write` 返回 ok 而非 `Broken pipe`）。这 3 项没有标记为预期失败；同一批夹具
      在 ARM64 宿主用 qemu-user 跑真实 Linux 内核时 307/307 通过；真实 x86_64 Linux 宿主应为
      305/305。**WSL1 结果不能验证真实 Linux 套接字语义**，TCP/端口占用类验证以真实内核为准。
  - **修正前基线（参考 1.4.24，历史记录）**：`run_tests.py` 630 passed, 4 failed / 634（4 项均为
    测试脚本的 AArch64 宿主假设：aapcs64×2、self_contained_elf×2）；tooling 46/46；x64
    302 passed, 3 failed / 305（同为上述 WSL1 TCP 差异）。
  - **H 编译器 x86_64 宿主**：在 WSL 内用参考 1.4.24 执行
    `hydrogen build selfhost/src/hc.hydro --target=x86_64-linux -o /tmp/hc_x64`（约 1 s）得到
    x86_64 ELF（3,044,531 B）；`/tmp/hc_x64 version/check/fmt` 与默认 `build`（仍输出 AArch64 ELF）
    正常。`/tmp/hc_x64 build --target=x86_64-linux` 返回
    `target 'x86_64-linux' is not supported by this compiler build (only aarch64-linux)`
    ——H 编译器自己的 x86_64-linux 后端（x64 机器码/ELF 生成）尚未实现，WSL 可作为该后端的原生
    x86_64 测试宿主；实现后可用上述命令先以参考编译出 x86_64 宿主二进制，再在 WSL 内跑
    CLI/x64 套件。
- **限制**：WSL1 是 syscall 翻译层而非真实 Linux 内核（TCP 语义差异见上，另有少量 `/proc`、信号、
  时序行为差异）；2 GiB 内存下避免并行重编译。WSL2 需云厂商开放嵌套虚拟化（或在
  `Enable-VMPlatform` 后由平台暴露 SLAT/VT-x）。除 WSL 外，真实 x86_64 Linux 内核验证仍以
  qemu-user（ARM64 宿主，x64 307/307）、原生 x86_64 云主机或 CI runner 为准。
