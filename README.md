# Hydrogen (H)

**Hydrogen（H）是一个轻量、静态类型、AOT 编译、带保守标记-清除 GC（无引用计数/不移动对象）的通用编程语言。**

编译器用 C++20 从零实现，**后端为自研原生后端**（唯一后端族）：ARM64 目标完整实现；x86-64 Linux 目标已完成阶段三 e 全部语言/运行时能力：Map、IO/JSON、线程/Channel/TLS/test 模式、TCP/DNS/IPv6、FFI/动态 ELF、Box/dyn/范围/结构体模式、迭代器协议、关联类型/泛型 trait 方法（`--target=x86_64-linux`：标量/聚合/枚举/Option/Result/match/guard/or-pattern 与 Int 范围/结构体模式、数组/字符串迭代与完整方法、闭包/lambda/函数值、数组与 Option/Result 高阶方法、泛型函数/泛型结构体与枚举/泛型方法、trait 静态分派与默认方法、实例/静态方法、Map<K,V>、Json、IO/时间/进程/环境、线程/Channel/JoinHandle/TLS/test 模式、TCP/DNS/IPv6、FFI/`extern "C"` 与动态 ELF（SysV ABI、--include/--ffi-abi/--link/DSO 校验、PLT/GOT/DT_NEEDED/RUNPATH）、`Box<T>`/递归类型、`dyn Trait` 特征对象、迭代器协议、关联类型/泛型 trait 方法、Int 范围/结构体模式、Float/聚合格式化、与 ARM64 逐位一致的 Float 数学、`const` 惰性初始化 + 纯系统调用运行时；qemu 验证 **307 项**；x64 语言面全部完成（含同步原语，语料 199/200 金标一致；docs/X64_BACKEND.md §16–§22）。ARM64 语言在此基础上支持 `if let`/`while let`、Int 范围/struct 模式、`Box<T>`/递归类型、`dyn Trait` 特征对象、关联类型/泛型 trait 方法、迭代器协议与游戏无头/音频库；ARM64 另有数组模式、`Set<T>` 集合与系统编程 L0 切片（`unsafe`/裸指针/volatile/布局 `repr`；原子 `AtomicBool`/`AtomicU8..U64`/`AtomicUsize`/`Ordering`/`fence`；`#[panic_handler]`/`#[global_allocator]`/`Allocator`/`raw_alloc`/`raw_free`；后三者 x86-64 Windows 明确不支持诊断；x86-64 Linux 已完整支持）。两者都直接生成机器码、ELF64 可执行文件和纯系统调用运行时，**不调用 C/C++ 编译器、汇编器或链接器**。无 `extern` 的程序生成完全自包含的静态 ELF（不依赖 libc/libm）；含 `extern "C"` 的程序生成动态链接 ELF 以调用 C/C++ 库。ARM64 覆盖完整核心语言（含 trait 默认方法、match guard/or-pattern、Int 范围模式与结构体模式、`Box<T>`/递归类型、`dyn Trait`、关联类型/泛型 trait 方法、迭代器协议）、并发（线程、无界/有界 Channel）、C/C++ FFI（头文件 ABI 推断、原型校验、DSO 校验、SONAME/RUNPATH）、JSON、文件/环境/时间/进程/TCP（IPv4、DNS 解析、IPv6 客户端）、数学内建、`test` 模式与 LSP；x86-64 Linux 全语言面完整（含数组模式、`Set<T>`、系统编程切片/钩子、同步原语、调用约定/`#[link_name]`）；标准库 L1 纯 H 模块（regex/datetime/log/httpc）；x86-64 Windows 为 W0–W5（PE64、IO/args/env/文件/时间/exec、线程/TLS/Channel/JoinHandle/test 模式、Winsock2 TCP/DNS/IPv6 网络、FFI DLL 动态加载、User32/GDI32/WinMM 图形音频后端与三示例无头 golden；明确未支持：数组模式、`Set<T>`、原子/同步原语、`#[panic_handler]`/`#[global_allocator]`/`raw_alloc`/`raw_free` 系统钩子；真实窗口/音频交互桌面人工验证待用户确认）。

> **自 0.5.0-dev 起已彻底移除原 C++ 后端**（`src/codegen.*`、`runtime/h_runtime.hpp`、构建期嵌入运行时流程）：H 程序不再生成 C++，构建与运行不再需要 `g++`/汇编器/链接器/libc/libm（FFI 程序按需动态链接 C/C++ 库）。编译器自身仍以 C++20 实现，因此构建编译器需要 C++20 编译器。

> 版本：**1.2.0**（2026-12-26 发布到 npm；1.1.0 于 2026-12-20 发布；1.0.0 同日正式发布；0.x 预发布历史见 [CHANGELOG.md](docs/CHANGELOG.md)）
> **1.1.0 破坏性变更**：源文件扩展名由 `.hy` 改为 **`.hydro`**（不再接受 `.hy`）；`import` 自动补全、平台门控后缀（`.linux.hydro`/`.windows.hydro`）、默认入口 `src/main.hydro` 与全部工具/测试/文档同步更新。这样避免与 GitHub Linguist 已注册的 Hy 语言（`.hy`）冲突。详见 [RELEASE_NOTES_1.1.0.md](docs/RELEASE_NOTES_1.1.0.md)。
> 版本策略：1.0.0 起为正式版本（按语义化版本发布；0.1.0–0.5.0-dev 为 0.x 预发布阶段）。历史 0.1.0/0.2.0 源码快照未保留，GitHub 仅保留版本记录页。
> **1.2 阶段一（1.2.0，2026-12-26 发布）**：分级教程 `docs/learn/`、交互课程 `hydrogen tour`、诊断码 `H0xxx` + `hydrogen explain` + `--message-format=json`、`hydrogen doc`/`doctor`、`new --template cli|lib`、Agent 知识包（`AGENTS.md`、`docs/llm/`）与评测集 `tests/agent_eval/`，以及原生运行时内存回收（保守标记-清除 GC，见 `docs/GC_DESIGN.md` 与 SPEC §11/§12）。
> **1.2 阶段二（1.2.0，2026-12-26 发布）**：**Windows 原生编译器宿主 `hydrogen.exe`** —— 编译器本体在 Windows 11 x64 原生运行（默认目标 `x86_64-windows`，`run`/`test` 直接执行 PE，`build`/`check`/`fmt`/`doc`/`explain`/`tour`/MCP/LSP 可用），见 [docs/WINDOWS_HOST.md](docs/WINDOWS_HOST.md)。
> 源码仓库：https://github.com/XiaxiaStudio/hydrogen
> npm 包：`@xiaxia212/hydrogen`（`npm install -g @xiaxia212/hydrogen`；Linux ARM64 + Windows x64 预编译，见 §1 与 `npm/`；<https://www.npmjs.com/package/@xiaxia212/hydrogen>）
> 编译器：`build/hydrogen`（C++20，release 构建约 1.9 MB；原生后端：ARM64 Linux + x86-64 Linux + x86-64 Windows）
> 测试：主干 `1.2.0` 当前 **618 项**端到端检查全部通过（见第 6 节）；另有 **307 项** x86-64 测试、x64 数学逐位差分测试（默认 10,873 例）、运行时模块自测、ASan/UBSan、fuzz 冒烟与冻结 golden 回归审计；Windows 原生宿主另有 **62 项**自包含测试（`tests/windows/host_tests.py`，见第 6 节与 [docs/WINDOWS_HOST.md](docs/WINDOWS_HOST.md)）。

---

## 1. 快速开始

```bash
cd hydrogen
make                    # 仅构建编译器 build/hydrogen（C++20）
make test               # 端到端测试套件（618 项）
make examples           # 运行 examples/ 下的示例（跳过交互式 HTTP 服务/客户端）
make bench              # 基准测试（H 原生 / 手写 C++ 参考 / Go / Java / Python / Node.js）
make test-sanitize      # ASan/UBSan 检查（编译器 + 原生构建 + 程序管线）
make fuzz               # 确定性 fuzz 冒烟测试
make fuzz-campaign      # 可复现大规模变异 fuzz campaign（--cases/--seed）
make test-large-frame   # 随机大帧程序 ARM64 vs x64 差分验证

./build/hydrogen run examples/hello.hydro
./build/hydrogen run examples/fizzbuzz.hydro
./build/hydrogen build examples/hello.hydro -o hello --release
./build/hydrogen run examples/http_server.hydro 8080      # HTTP 服务（Ctrl-C 退出）
./build/hydrogen run examples/http_client.hydro 127.0.0.1 8080 /
./build/hydrogen build examples/hello.hydro --target=x86_64-linux -o hello_x64   # 交叉编译 x86-64 静态 ELF
./build/hydrogen run examples/snake.hydro --include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h --link X11 --link asound   # 贪吃蛇示例（无头确定性模拟；追加 `-- --interactive` 开窗口）
qemu-x86_64-static ./hello_x64      # 在 ARM64 主机上可用 qemu 验证；x86-64 主机可直接运行
```

构建出的 H 程序是自包含原生 ELF：运行/构建 H 程序不需要 `g++` 或其他工具链（`--backend=native` 仍可作为兼容参数，默认已是原生且是唯一后端）。ARM64 主机默认目标为 `aarch64-linux`，x86-64 主机默认目标为 `x86_64-linux`；跨目标用 `--target` 显式选择（如 ARM64 上 `--target=x86_64-linux` + `qemu-x86_64-static`）。

### Windows 原生编译器宿主（hydrogen.exe）

编译器也可构建为 Windows 原生 `hydrogen.exe`（宿主本身在 Windows 运行，不需要 WSL/MSYS/Python 运行时；默认目标 `x86_64-windows`，`run`/`test` 直接执行 PE，`build` 产出 `.exe`）：

```bash
# 在 Linux 上交叉构建（需要 MinGW-w64 g++/windres，见 docs/WINDOWS_HOST.md §3）：
make -f Makefile.win -j4 CXX=x86_64-w64-mingw32-g++ WINDRES=x86_64-w64-mingw32-windres
# 产物 build/win/hydrogen.exe；在 Windows 本机（MSYS2/MinGW 或 cmd）可用：
#   make -f Makefile.win -j4     或   build_windows.bat
# 复制到 Windows 后（或直接在 Windows 上）：
hydrogen.exe doctor
hydrogen.exe run hello.hydro -- arg1 "hello world"
hydrogen.exe build hello.hydro          # 默认生成 hello.exe
```

Windows 宿主测试（Linux 端经 SSH 上传并运行；`build/win/hydrogen.exe` 由上面的命令构建）：

```bash
python3 tests/windows/run_windows_host_tests.py --host win --hydrogen build/win/hydrogen.exe
# Windows 本机：python tests\windows\host_tests.py --hydrogen build\hydrogen.exe
```

详见 [docs/WINDOWS_HOST.md](docs/WINDOWS_HOST.md)（范围、构建、Unicode manifest、FFI 头文件搜索、已知限制与验证记录）。

项目模式（详见第 5 节）：

```bash
./build/hydrogen new myapp
cd myapp
../build/hydrogen run
../build/hydrogen build --release     # 输出 target/myapp
../build/hydrogen test
../build/hydrogen fmt --check
```

### 安装到 PATH（以及 npm）

```bash
# 方式一：源码构建后加入 PATH（用户级；~/.local/bin 通常已在 PATH 中）
make
mkdir -p ~/.local/bin
ln -sf "$PWD/build/hydrogen" ~/.local/bin/hydrogen
hydrogen version        # 在任意目录可用

# 方式二：npm 全局安装（Linux ARM64 / Windows x64 预编译官方包）
npm install -g @xiaxia212/hydrogen
hydrogen version
```

- npm 包名 `@xiaxia212/hydrogen`（scope = 维护者 npm 用户名，保留完整品牌名 `hydrogen`）；包源码在 `npm/`，`package.json` 的 `repository`/`homepage`/`bugs` 已绑定本仓库。1.2.0 包同时预编译 **linux-arm64** 与 **win32-x64** 编译器（Windows 10 1903+）；其它宿主从源码构建。Windows 上安装后可直接运行 `hydrogen.exe` 对应功能（`run`/`test` 执行 PE，默认目标 `x86_64-windows`）。
- npm 安装会把 `hydrogen` shim 放在 npm 全局 bin（已在 PATH 中）；若同时存在 `~/.local/bin/hydrogen` 软链，npm 的 shim 优先。
- 测试 PATH 可用性：`cd /tmp && hydrogen version && hydrogen run /path/to/examples/hello.hydro`；编译器构建/运行 H 程序不依赖 PATH 中的外部工具链。

### 图形界面示例（纯 H，gfx）

`examples/gui_demo.hydro` 是一个纯 H 编写的 2D 动画窗口示例（氢原子 + 实时遥测面板；支持暂停/重置/切换主题/鼠标跟随）：

```bash
# Linux 桌面（X11）：
./build/hydrogen build examples/gui_demo.hydro --include stdlib/gfx/x11_min.h \
    --include stdlib/gfx/alsa_min.h --link X11 --link asound -o gui_demo && ./gui_demo
# 无头渲染第 90 帧并输出 PNG（不依赖窗口系统）：
./gui_demo --headless --frames 90 --out /tmp
# Windows x86-64 交叉构建（自包含 PE32+；复制到 Windows 运行）：
./build/hydrogen build examples/gui_demo.hydro --target=x86_64-windows \
    -o HydrogenGuiDemo.exe --include stdlib/gfx/win32_min.h \
    --link kernel32 --link user32 --link gdi32 --link winmm
```

窗口操作：左键切换主题、SPACE 暂停/继续、R 重置、ESC 关闭；参数：`--headless [--frames N] [--out DIR] [--fps N] [--bench N]`。`--fps` 目标 1..240（默认 60，截止时间混合睡眠/自旋节流；Windows 下用 `timeBeginPeriod(1)` 取得 1 ms 定时精度）；`--bench N` 无窗口重复渲染并报告 µs/帧与 fps 渲染上限。轨道带前后深度：上半圈（远侧）在 H 之后绘制、下半圈（近侧）在 H 之前绘制，电子/拖尾/卫星按轨道位置分层，电子绕到远侧时会被 H 遮挡。Windows 窗口路径、`--headless` 与 `--bench` 使用常驻 720×480 像素缓冲 + 裸指针直接光栅化（与 gfx 光栅器相同的图元规则，输出逐像素一致），帧循环不分配 H 堆内存（旧版每帧新建 Canvas/命令列表，约 870 帧时耗尽内存崩溃）；Windows 窗口把像素写入 DIB 后 BitBlt 呈现。Linux 便携 X11 窗口路径仍走 `gfx_window_present` + 每帧命令列表（有 H 堆分配，适合短时演示；长运行请用 `--headless`/`--bench` 或 Windows 路径）。

### 学习路径、诊断与开发工具（1.2 阶段一）

```bash
./build/hydrogen tour                  # 10 节交互式课程（--list / --lesson N / --self-test）
./build/hydrogen doctor                # 环境自检：宿主平台、默认目标、项目识别、PATH、gcc/qemu/git
./build/hydrogen new mycli --template cli   # 模板：basic | cli | lib（带测试，可直接 run/test）
./build/hydrogen explain --list        # 诊断码与主题列表；explain H0200 / explain mutability
./build/hydrogen doc --format=markdown # 从 /// 文档注释生成 API 文档（也支持 --format=json）
./build/hydrogen check file.hydro --message-format=json   # 每条诊断一行 JSON（stderr）
./build/hydrogen mcp                   # stdio MCP 服务器（Agent 工具：check/build/run/test/fmt/explain/doc/doctor + 文档资源）
```

- **分级教程**：`docs/learn/README.md` 索引 + 6 章（起步 → 集合/字符串 → 错误/测试 → 泛型/trait/迭代器 → 系统/FFI → GUI/游戏），配 13 个可运行示例 `examples/learn/`（`python3 tests/learn/check_learn_examples.py` 校验）。
- **错误码与解释**：所有编译/加载错误带 `H0xxx` 稳定分类码；默认输出 `error: [H0200] ...` + `= help:` 行；`hydrogen explain H0200` 给出原因/示例/修法；详见 `docs/DIAGNOSTICS.md`。
- **机器可读**：`--message-format=json` 输出 JSON 诊断（`code/title/message/file/line/column/source/help`）；`hydrogen explain --json`、`hydrogen doc --format=json`、`hydrogen mcp`（stdio MCP 服务器，暴露 check/build/run/test/fmt/explain/doc/doctor 工具与 `AGENTS.md`/速查表/SPEC 等文档资源）供 Agent/编辑器消费。
- **Agent 资料**：`AGENTS.md`（仓库工作指南）、`docs/llm/cheatsheet.md`（速查表）、`docs/llm/errors.md`（常见错误对照）、`llms.txt`；评测任务集 `tests/agent_eval/`（25 题，`--reference` 校验参考解）与 `docs/AGENT_EVAL.md`。
- **长运行稳定性**：运行时分配器加入保守标记-清除 GC 与空闲链表复用（见 `docs/GC_DESIGN.md` 与 SPEC §11），并新增 `tests/runtime_safety/run_safety_tests.py`（OOM 干净 panic、分配循环内存有界、存活对象保留等）。


---

## 2. 当前状态（1.2.0）

`1.0.0`–`1.2.0` 相对 `0.4.0` 的主要变化：

- **1.2.0（2026-12-26，npm 已发布）**：1.2 阶段一（分级教程、`tour`、诊断码与 `explain`/`--message-format=json`、`doc`/`doctor`、`new --template`、Agent 知识包与 MCP、运行时保守标记-清除 GC 与长运行安全）与阶段二（**Windows 原生编译器宿主 `hydrogen.exe`**：默认目标 `x86_64-windows`、`run`/`test` 原生执行 PE、Unicode manifest、Windows FFI；npm 双平台预编译 Linux ARM64 + Windows x64）。保持 1.x 语言兼容。
- **1.1.0：源文件扩展名 `.hy` → `.hydro`（breaking）**：`.hydro` 成为唯一源文件扩展名；`import "x"` 自动补全为 `x.hydro`；平台门控模块后缀改为 `.linux.hydro`/`.windows.hydro`；默认入口 `src/main.hydro`，`hydrogen new`/`init` 模板同步；`fmt`/`test`/LSP/测试脚本/golden/文档全部跟随；1.0.0 的 `.hy` 源文件需改扩展名并更新显式 import。
- **单一原生后端**：彻底移除 C++ 后端与生成 C++ 运行时；原生后端成为默认且唯一后端；`--backend=cpp|auto`、`--emit-cpp` 明确拒绝；`hydrogen test` 默认走原生 test 模式
- **x86-64 Linux 原生后端阶段三 e（全语言面完成：语言/运行时/FFI/迭代器/关联类型/同步原语/系统编程切片/数组模式/Set/调用约定）**：阶段二/三 a/三 b 已补齐聚合/枚举/Option/Result/`?`/match/guard/or-pattern、数组/字符串迭代与完整 String 方法、Array 非闭包方法、`args()`/动态格式/`eprintln`/Float 与聚合格式化/位精确 Float 数学/`const` 惰性初始化；**阶段三 c 新增**闭包/lambda（按值捕获、嵌套/返回、捕获聚合深克隆）、函数值与函数类型（变量/参数/返回/结构体字段/数组/Option/Result/`const`）、Array `map`/`filter`/`reduce`/`any`/`all`/`find`、Option `map`/`and_then` 与 Result `map`/`map_err`（R10 隐藏环境参数 + RAX 间接调用 ABI，见 docs/X64_BACKEND.md §12）。**阶段三 d 新增**泛型函数单态化（泛型调用泛型/递归/嵌套泛型/闭包内泛型）、泛型 struct/enum 方法与关联函数、impl 实例/静态方法、trait 静态分派与默认方法（`Self`、泛型 impl、多 trait、默认方法互调/捕获 self）、方法级类型参数与 trait 约束（见 docs/X64_BACKEND.md §13）。**阶段三 e 新增** `Map<K,V>`（`Map {}` 字面量、`m[k]` 读/赋值/复合赋值、len/is_empty/insert/get/contains_key/remove/clear/keys/values、格式化、顺序无关相等、深克隆/值语义、泛型与聚合键、闭包/函数值、`const`、Map 内数组增长写回；见 docs/X64_BACKEND.md §14）；**IO/时间/进程/环境 + JSON**（`read_file`/`write_file`/`env`/`read_line`/`now_ms`/`monotonic_ms`/`sleep_ms`/`exec`/`clock` + `Json` 解析/序列化/最短浮点/访问器/相等/格式化，见 §15）。**线程/Channel/TLS/test 模式**（clone/futex/FS-base TLS、JoinHandle panic 传播、无界/有界 Channel 阻塞/try/关闭、`hydrogen test --target=x86_64-linux`，见 §17）；**TCP/DNS/IPv6**（`tcp_connect`/`tcp_listen`/`tcp_accept`/`tcp_read`/`tcp_write`/`tcp_close`，/etc/hosts + resolv.conf DNS A/AAAA + CNAME/TC→TCP/重试、IPv6 客户端连接，见 §18）。**FFI/`extern "C"` 与动态 ELF64**（SysV ABI 含 >6 整数/>8 浮点栈参数、`--include`/`--ffi-abi`/`--link`/DSO 校验、PT_INTERP/PT_DYNAMIC/PLT/GOT/DT_NEEDED/DT_RUNPATH、FS 桥接 glibc TCB；见 §19）；**`Box<T>`/递归类型、`dyn Trait` 特征对象、Int 范围模式与结构体模式**（值语义/深克隆/相等/格式化、vtable 动态分派、对象安全；见 §20）。`tests/x64/run_x64_tests.py` **307 passed, 0 failed**（234 正向/panic 夹具 + 7 `ffi/` 动态夹具 + 12 FFI 元数据/负例检查 + 21 CLI/ELF + 33 Windows 构建/拒绝检查）；跨目标审计 **200 用例：199/200 金标一致 / 1 明确 `x64 backend:` 不支持（aapcs64 ABI 夹具）/ 0 崩溃**。x64 语言面已无剩余 `x64 backend:` 不支持项（数组模式、`Set<T>`、系统钩子见 §24；调用约定/`#[link_name]` 见 SPEC §4.9；`Array.sort` 与 ARM64 一致无用户比较器）；真实 x86-64 主机（WSL2 真实内核见第 6 节）验证，裸机未实测
- **正确性/稳定性修复（本轮）**：修复 ARM64 条件融合短路语义 bug（`if (1+1==3) && (1/0==0)` 曾错误进入 then 分支；现 `canFuseCond` 与 `emitCondBranch` 精确一致，复合条件回退通用求值）；修复运行时普通数组/`filled_array` 容量整数溢出（`filled_array(1, INT64_MAX)` 曾 SIGSEGV；现数组容量上限 2^28、单次分配上限 4GiB，超限 `panic: out of memory` 退出 101）；`rt_barr` 位打包、x64 均验证通过
- **语言/并发**：trait 默认方法（`Self`/泛型 impl/多 trait/覆盖）；有界 `channel<T>(capacity)` + `try_send`/`len`、满时阻塞与 close 唤醒
- **网络/FFI**：TCP DNS 解析（`/etc/hosts`、`/etc/resolv.conf`、UDP A/AAAA、TCP 回退/重试）与 IPv6 客户端连接；FFI 阶段二（头文件原型解析/ABI 推断/兼容性校验、`[ffi.abi]`、DSO `.dynsym` 符号校验、SONAME/`DT_RUNPATH`）
- **工具链**：LSP completion/documentSymbol/prepareRename/rename（作用域内局部变量/参数）
- **>8 参数**：原生后端支持任意数量 H 函数/方法/闭包/lambda 参数（前 8 个走寄存器，超出部分经调用者栈槽传递；保持 <=8 参数 ABI 不变）；C FFI >8 参数仍受限
- **性能**：Array<Bool> 位打包（1 bit/元素）+ Bool 数组常量存储特化（sieve 约 176→约 79ms，RSS 约 9.7→5.9MB）、表达式内块局部变量纳入寄存器提升、运行时字级复制、6×11-bit 基数排序（Int sort 约 613→约 103ms）、push/alloc 快路径、闭式计数求和循环、递归基例 shrink-wrap、循环倒置、范围 for 直接寄存器、frame-slot 溢出、Array/Map 局部变量寄存器提升
- **`if let` / `while let`**：`if let pattern = expr { ... } [else { ... }]`（表达式/语句，支持 `else if let`/`else if` 链、无 else 时为 Unit）与 `while let pattern = expr { ... }`（每轮重新求值 scrutinee）；复用 match 模式语法（含 or-pattern、Int 范围模式、结构体模式/嵌套枚举负载），绑定只读且仅在 then/body 作用域内，`break`/`continue`/`return`/`?` 正常；解析期脱糖为 `match`/`loop`（`Expr::MatchSugar` + `MatchArm::synthetic`），sema 镜像 if/while 类型规则、不要求穷尽、不误报 synthetic 分支不可达；LSP 模式绑定 hover/definition；新增 2 个 run、3 个 native_probe、11 个 compile_fail 夹具
- **Int 范围模式与结构体模式（ARM64）**：范围模式 `lo..hi` / `lo..=hi` 及开区间 `..hi` / `..=hi` / `lo..`（整数字面量边界、负数允许；非字面量/非整数边界报 `range pattern bounds must be integer literals`，反向/空范围报 `range pattern has reversed or empty bounds`，非 Int 类型报 `range pattern cannot match value of type ...`；有符号 64 位比较，scrutinee 只求值一次）；结构体模式 `Point { x, y: pattern, .. }`（简写字段、任意嵌套、`..` rest、字段顺序任意、未知/重复/缺失字段诊断、类型别名到同一结构体、泛型/空结构体）；两种模式可用于 `match` 顶层、枚举负载、or-pattern 备选（仍不允许绑定）、guard 之前、`if let`/`while let`（脱糖 match）；sema 将 Int 列按 64 位区间划分、结构体列按字段乘积展开模式矩阵（`..0`/`0..`、`..=9`/`10..`、`Point { x: 0, y }` + `Point { x: _, y }` 等无需 `_` 即穷尽，`0..=9` 单独或 `0..=9`+`10..=19` 仍报非穷尽）；不可达检查把字段全部不可反驳的结构体模式（如 `Point { x, y }`、`Point { .. }`）视为 catch-all，范围模式不触发 catch-all 不可达诊断（保守）；x64 对两种模式给出明确 `x64 backend:` 不支持诊断；LSP 模式绑定 hover/definition/rename 复用且新 sema 诊断正常上报；新增 `match_range_patterns`、`match_struct_patterns` 2 个 run 与 20 个 compile_fail 夹具，`tests/fmt/messy.*` 覆盖新语法；`tests/native_diff.py` 审计 237/237
- **Box<T> 与递归类型（ARM64）**：内建 `Box<T>`（8 字节堆单元；`Box::new(expr)`、`get()` 深克隆取值、`set(v)` 原地替换（要求可变位置）；let/赋值/实参/返回/字段/枚举负载/数组/`filled_array`/Map 值/闭包捕获/const 全部深克隆；`==`/`!=` 结构相等；格式化 `Box(<payload>)`）；允许通过 `Box`/`Option<Box<T>>` 的递归 struct/enum（链表/二叉树），仍拒绝 by-value 递归；用户自定义同名 `Box` 类型在程序作用域内遮蔽内建（兼容既有语料）；支持 trait impl for `Box<T>`、LSP hover/completion、SPEC 更新；x64 给出明确 `x64 backend:` 不支持诊断；+3 run、+10 compile_fail、fmt 覆盖
- **关联类型与泛型 trait 方法（ARM64）**：trait 内 `type Item;`（可带 bound）、impl `type Item = T;`（支持 `Self`/impl 泛型/关联类型），投影 `Self::Item`/`T::Item`/`Wrap::Item`/`<T as Trait>::Item` 可用于签名、字段、别名、局部注解与泛型实参；归一化/统一/推断；泛型 trait 方法（`fn map<U: Show>(self, ...)`、impl 覆盖、默认方法体、方法级 bound、调用推断）；dyn Trait 对关联类型/泛型方法报对象安全错误；LSP 关联类型与泛型 trait 方法 hover/definition；SPEC §7.2；+3 run、+12 compile_fail、fmt 覆盖；x64 整 trait 前置拒绝（`x64 backend: associated types in traits are not supported ...` / `generic trait methods ...`）。限制：仅静态分派；泛型 trait 参数、关联类型默认值、where/相等约束、supertrait、turbofish 未做；用户自定义 Iterator/IntoIterator 协议待做。
- **dyn Trait 特征对象（ARM64）**：`dyn Trait` 类型与强制转换（具体类型须实现 trait，未实现/未知 trait/非 trait 报清晰诊断；`let d = x` 需类型标注）；堆对象 cell + vtable 动态分发（多 trait、默认方法、trait 默认方法返回 dyn、`Float` 接收者、>8 参数、泛型 `T: Trait` 以 `dyn Trait` 实例化并动态分发）；值语义深克隆（let/赋值/实参/返回/字段/枚举负载/数组/Map/闭包捕获/const/`Box<dyn>` get/set）；`==`/`!=` 仅限同一 `dyn Trait` 静态类型（不同类型 id 不相等；相同类型且负载不可比较时受控 panic `cannot compare trait objects: ...`），格式化经 vtable（不可打印 `<unprintable>`）；对象安全诊断（泛型 trait/方法、非 self 方法、参数/返回含 `Self`、关联类型、trait 名作类型、dyn 上静态/固有/可变方法）；LSP hover/定义；+4 run、+12 compile_fail、fmt 覆盖；x64 明确 `x64 backend:` 不支持
- **游戏/应用 profile（纯 H 库，Linux ARM64/x64 + Windows W5）**：`stdlib/gfx/` —— RGBA8888 `Canvas`（value 操作）与 `GfxCmd` 保留命令+光栅器（游戏每帧渲染）、8x8 位图字体与 UTF-8 占位、PNG 编解码（zlib inflate stored/fixed/dynamic、5 种过滤、ct 0/2/3/4/6 深度 8，非隔行；尺寸/像素/内存上限与损坏输入清晰错误）、BMP 8/24/32 编解码、WAV PCM16 单/双声道解码、CRC32/Adler32/存储式 zlib、脚本输入（帧/键/鼠标/滚轮/退出）与按键边沿、无头帧捕获/哈希、X11 FFI 后端（`x11.hydro` + `x11_ffi.linux.hydro` + `x11_min.h`，`--link X11`）与 Windows 后端（`win32.hydro` + `win32_ffi.windows.hydro` + `win32_min.h`，`--link kernel32 user32 gdi32 winmm`，WndProc 为运行时 Win64 thunk）；便携 `backend.hydro` 让同一游戏源码三平台构建（`--include x11_min.h --link X11` 或 `--include win32_min.h --link kernel32 --link user32 --link gdi32 --link winmm`）；无 DISPLAY 清晰错误；呈现用 Rect/Line/Point 回退，XImage blit 待 FFI >8 参数）；示例 `examples/games/{snake,tetris,pong}.hydro`（无头脚本化 + `--interactive`）；`docs/GAME_DEV.md`。**音频**：`audio.hydro` 纯 H Q15 混音器（AudioClip/AudioVoice/AudioMixer/AudioSoftSink；WAV 载入/合成音效、变调、音量/声像、循环/淡入淡出、饱和混音、确定性渲染）与 `alsa.hydro` ALSA FFI 后端（`--link asound`；无设备清晰 Err、`null` 插件可通）；示例 `--audio`/`--audio-device`（默认静音，既有 golden 不变）；测试 38 项 + `game_audio` 夹具（x64 亦匹配）。限制：bump allocator 不回收；真实扬声器输出需交互桌面试听（本机无设备；WinMM 属 W5）；仅最近邻重采样/无硬件混音；大资源用值 Canvas 会占用较多内存；真实窗口/输入需桌面手动验证。
- **系统编程 L0 切片：unsafe/裸指针/volatile/布局（ARM64 + x64）**：`unsafe { ... }` 块与 `unsafe fn`（safe 代码禁止解引用/指针算术/volatile/调用 unsafe fn，稳定诊断）；裸指针 `*const T`/`*mut T`（`addr_of`/`addr_of_mut`、`*p` 读写、`read`/`write`、`add`/`sub`/`offset`/`byte_add`/`byte_sub`、`is_null`、`as` 整数↔指针/指针↔指针转换、`*mut`→`*const` 隐式协变、地址相等）；volatile `read_volatile`/`write_volatile`（单次 `ldr`/`str`，无硬件屏障）；布局 `#[repr(C)]`/`#[repr(packed)]`/`#[repr(align(N))]`（可组合；实际运行时字段布局/对齐/打包访问）与编译期常量 `size_of::<T>()`/`align_of::<T>()`/`offset_of::<T>("field")`（类型/字段可知校验）；LSP hover/completion；SPEC §14；+5 run、+10 compile_fail、fmt 覆盖；x64 完成（2026-12-20，§23：8 字节地址指针、按布局字段偏移/非对齐访问、指针类型键与 needsClone=false、完整语义与 ARM64 一致）；Windows 整程序前置拒绝（`x64 backend: unsafe blocks/functions, raw pointers, volatile access, layout queries, and repr attributes are not supported by the x86_64-windows target yet`）。限制：无生命周期/别名/边界/空指针运行时检查（文档化契约）；原子/屏障、调用约定属性、`no_std` core/分配器钩子、内联汇编/naked 属后续切片。
- **系统编程 L0 钩子切片（ARM64）**：`#[panic_handler]`（顶层 `fn(String) -> Never`，静态注册；接管全部 panic/assert/运行时 panic/线程 panic/test 模式捕获，默认 `panic: <msg>`+exit 101 被抑制；处理器返回则 BRK）；内建 trait `Allocator`（`alloc(self, size: Int) -> *mut Bool` / `dealloc(self, ptr: *mut Bool, size: Int)`，`*mut Bool` 为 1 字节原始内存视图，无 realloc 钩子——`h_rt_realloc` 由 alloc+复制+dealloc 组合）；`#[global_allocator]` 标注工厂 `fn() -> T`（T 实现 `Allocator`、非泛型），入口在 `_start` 调用工厂、后续全部堆增长（String/Array/Map/Set/Box/闭包/迭代器/Channel/同步/原子/dyn/FFI）路由到钩子并零初始化，引导期分配仍走原生 bump；unsafe 内建 `raw_alloc(size: Int) -> *mut Bool`/`raw_free(ptr, size)`（匿名 mmap 页取整、16 字节对齐、零初始化，长度隐藏于头，失败返回 null 不 panic；不触碰 H 堆）；+5 run（panic handler 自定义退出、assert、OOM、自定义池分配器多线程、raw_alloc 往返/对齐/零初始化）、+10 compile_fail、fmt 覆盖；SPEC §14.7；x64/Windows 整程序前置拒绝（`x64 backend: no_std-style system hooks (panic handler, global allocator, raw_alloc/raw_free) are not supported by the x64 backend yet`；Windows `... x86_64-windows target yet`）。限制：无 freestanding/no-std libcore/固定无分配容器/输出钩子/`alloc_error_handler`/realloc 钩子/按类型或线程分配器；钩子内不可分配 H 堆值；托管运行时仍必需。
- **数组模式（ARM64）**：`[p1, p2, ...]` 固定长度与可选 rest `..`/`..name`（任意位置；`[first, ..rest]`/`[..init, last]`/`[a, .., z]`/`[..]`/`[..all]`）；rest 绑定为 `Array<T>` 深克隆快照；元素支持完整嵌套模式（字面量/范围/or/绑定/结构体/枚举/Option/Result/嵌套数组），用于 `match`/`if let`/`while let`/guard/结构体字段/泛型/闭包；类型与重复绑定诊断、多 rest 拒绝；穷尽性按长度+元素精确判定（`[..]`/`[..name]` 不可反驳并触发不可达 arm 诊断；有限长度展开上限 512 保守非穷尽，绝不假穷尽）；x64/Windows 整程序前置拒绝（`x64 backend: array patterns are not supported by the x64 backend yet`）；SPEC §5.4；+4 run、+7 compile_fail、fmt/LSP 覆盖。
- **`Set<T>` 集合（ARM64）**：前导内建（保留名）；`Set { ... }`/`Set::new()`/`Set::new::<T>()`；`insert(v)->Bool`/`remove(v)->Bool`/`contains(v)->Bool`/`len`/`is_empty`/`clear`/`values()->Array<T>`/`iter()`/`into_iter()`（快照）；插入顺序确定、有序线性扫描（bump 不回收、remove 移位保序）；无序集合相等（`==`/`!=`）、`Set([...])` 格式化、深克隆值语义、泛型/结构体/枚举/数组/Map/Option/Box/嵌套 Set 元素、`len(set)`、`const`；元素须相等可比较且可克隆（拒绝 Function/Iterator/Channel/JoinHandle/Mutex 等句柄/原子/Ordering/Range/Never 及含它们的聚合体，清晰诊断）；x64/Windows 前置拒绝（`x64 backend: Set<T> is not supported by the x64 backend yet`）；SPEC §8；+3 run、+7 compile_fail、fmt/LSP 覆盖。限制：线性扫描无哈希、无集合代数（union/intersection 等）、不可作 Map 键、不能直接 `for x in set`（用 values()/iter()）。
- **原子类型与内存序（ARM64 + x64）**：`AtomicBool`/`AtomicU8`/`AtomicU16`/`AtomicU32`/`AtomicU64`/`AtomicUsize`（共享 8 字节堆单元；`new`/`load`/`store`/`swap`/`compare_exchange(_weak)`/`fetch_add|sub|and|or|xor`）；`Ordering::Relaxed|Acquire|Release|AcqRel|SeqCst`（常量编译期校验 + 动态值运行期 panic）；`fence`/`compiler_fence`；ARM64 真实指令（`ldrb/ldrh/ldar/stlr/ldxr*/ldaxr*/stxr*/stlxr*/dmb ish|ishld|ishst`，无 LSE；SeqCst 保守 `ldar/stlr + dmb ish` 方案）；x64 完成（2026-12-20，§23：mov+`lock xadd`/`xchg`/`lock cmpxchg`、`mfence`/`lfence`/`sfence`、宽度截断/零扩展与动态序 panic 逐字节一致、多线程夹具）；Windows 整程序前置拒绝（`x64 backend: atomic types/memory ordering are not supported by the x86_64-windows target yet`）；SPEC §14.5；+5 run（计数器/CAS/宽度/fence 顺序/共享句柄）、+11 compile_fail、fmt 覆盖。限制：无 AtomicPtr/有符号原子/128 位/fetch_min|max|nand|update/wait-wake/get_mut/静态 const 初始化；Ordering 不可比较/格式化/转 Int；RMW 自旋无退避；每 `new` 8 字节不回收；LSP hover 未新增。
- **同步原语（ARM64 + x64，1.0 L0）**：`Mutex<T>`/`MutexGuard<T>`（`Mutex::new`/`lock`/`try_lock`/`with(|v| ...)`；guard `get`/`set`/`unlock`）、`RwLock<T>`（`read`/`write`/`try_read`/`try_write`；读/写 guard）、`Condvar`（`wait(guard)->guard`/`notify_one`/`notify_all`，seq-futex 无丢失唤醒、允许虚假唤醒）、`Once`（`Once::new`/`call_once(|| ...)`/`is_done`）；句柄复制共享堆单元（bump 不回收）；futex+原子（`ldaxr/stlxr/ldar/stlr`）块/唤醒、TPIDR_EL0 持有者身份；自死锁/错误解锁有稳定 panic 文本（如 `cannot lock a Mutex already held by this thread`）；无 Drop/无 poisoning（worker panic 持锁退出则锁保持锁定，已文档化）；LSP hover；SPEC §8 同步原语；+6 run、+10 compile_fail、fmt 覆盖；x64 完成（2026-12-20，§22：`Asm::xchg`/`lock cmpxchg` 原子原语、futex/owner id=FS+1、22 个 x64 夹具、语料 6 例解锁）；Windows 前置拒绝（`... x86_64-windows target yet`）。限制：无定时等待/`try_wait`、Condvar 仅配 Mutex、无写者优先、RwLock 读中升级写/双解锁边界见 SPEC。
- **迭代器协议（ARM64）**：预注册 `Iterator<T>` 内建惰性值（堆状态机 `[next_fn, clone_fn, state...]`，按元素类型特化 next/clone）；源：`Array.iter()/into_iter()`、`String.iter()/into_iter()`（字节 1 字节 String）、`(a..b)/(a..=b).iter()/into_iter()`、`Map.iter()/into_iter()`→`Iterator<IterPair<K,V>>`、`Map.keys_iter()/values_iter()`；惰性适配器 `map`/`filter`/`filter_map`/`take`/`skip`/`zip`/`enumerate`/`chain`（`rev` 为急切：收集-反转-返回数组迭代器）；消费 `next`/`collect`（→`Array<T>`）/`count`/`any`/`all`/`find`/`fold`/`reduce`/`last`/`nth`（短路不多拉取）；内建结构体 `IterPair<A,B>`/`Indexed<T>`；值语义快照（每次复制/for/适配器深克隆，`next()` 仅在可变 place 原地推进，临时值/不可变变量报错，闭包捕获只读）；`for x in it`（break/continue/return/?、嵌套、快照、源可变不影响）；泛型/字段/数组/Map/Option/Result/闭包捕获/递归断开；LSP 方法 hover；SPEC §8.1。+4 run、+10 compile_fail、fmt 覆盖；x64 给出清晰 `x64 backend:` 不支持诊断（语料 4 个 iterator run 夹具计为不支持）。限制：无用户自定义 `Iterator`/`IntoIterator` trait、无关联类型、`rev` 急切、无 `sum/min/max/flat_map/peekable/step_by/take_while/skip_while`、collect 仅 Array<T>、Iterator 不可格式化/比较/Map 键、bump 不回收。
- **调用约定与 `#[link_name]`（SPEC §4.9）**：`extern "C"` 之外支持显式 ABI 别名 `extern "aapcs64"`（aarch64-linux，与 C 同 ABI）与 `extern "sysv"`（x86_64-linux，与 C 同 ABI）；`extern "win64"` 与跨 ABI 调用明确拒绝；`#[link_name = "symbol"]` 将 H 名映射到 C 导入符号（仅 extern 函数、单次、非空字符串；导入符号/头文件原型/`--ffi-abi`/DSO 校验/错误信息均使用映射符号）；fmt/LSP 支持；见 SPEC §4.9。
- **纯 H 标准库 L1 模块（`stdlib/`）**：`regex.hydro`（`Regex::new`/`is_match`/`find`/`find_all`/`replace_all`，支持 `.`/`*`/`+`/`?`/`|`/分组/字符类/锚点/`\d\w\s`，失败记忆化回溯；不 lazy/`{m,n}`/反向引用/环视/Unicode 类）、`datetime.hydro`（UTC 日历：`DateTime`/`from_unix_ms`/`from_unix_s`/`to_unix_ms`/`to_unix_s`/`parse_iso8601`/`format_iso8601`/Hinnant 民用日算法）、`log.hydro`（`LogLevel`/`Logger` 阈值与 sink、时间戳、`log_debug/info/warn/error`；无全局可变状态）、`httpc.hydro`（纯 HTTP/1.1 客户端：`parse_url`/`build_request`/`parse_response`/`http_get`/`http_head`/`http_post`，仅明文 HTTP，无 TLS/超时/重定向）；见 docs/STDLIB.md。
- **x86-64 系统编程/语言特性收尾（§24）**：数组模式（固定长度/rest/嵌套/guard/if let/while let/泛型/Bool 数组）、`Set<T>`（x64 运行时+代码生成/迭代/格式化/相等/深克隆）、系统钩子（`#[panic_handler]`、`#[global_allocator]`/`Allocator`、`raw_alloc`/`raw_free`，全部堆增长走钩子且 `h_rt_realloc` 组合 dealloc）；解锁语料 12 例 → x64 语料 199/200；+9 边界夹具与 12 语料复制。
- **x64 聚合实参共享（性能）**：函数/方法/闭包调用不再克隆聚合实参（值语义在 let/赋值/return/字面量/闭包捕获/可变更新处克隆），消除数组实参递归的 O(n²) 内存/时间；`game_codecs` 在 x64 语料通过；新增 `tests/x64/recursive_array_args.hydro`；x64 专项 307 项、语料 199/200 金标一致。
- **测试与验证**：618 项端到端测试全过；`tests/native_diff.py` 冻结 golden 回归审计 **403/403**；`tests/x64/run_x64_tests.py` **307/307**；`tests/x64_corpus_audit.py` 200 用例 **199 金标一致 / 1 明确不支持 / 0 失败**；`tests/tools/x64_math_test.cpp` 默认 10,873 例（累计 111,188 例）与 ARM64 逐位一致；`tests/x64_large_frame_diff.py` 20 例 ARM64 vs x64 0 差异；sanitizer/fuzz/模块自测通过；基准脚本 native-only 口径
- **ARM64 大帧长偏移误编译修复**：`ldLocal` 在栈槽偏移 >256 字节时用 X16 计算地址，覆盖了调用方仍在 X16 中的 LHS（大函数中 `a*b`/比较产生栈地址垃圾）；现改为在目标寄存器自身计算地址，新增 `long_slot_ops` 与 `large_frame_repro` 回归（修复前必现错误、修复后与 x64 输出一致）
- **稳定性加固**：语法嵌套深度限制（256）、语义深度限制（512）、import 深度限制（256），超限给出带位置诊断而非栈溢出崩溃；超长源码行/超长 token（数字/标识符）诊断截断到有界长度；新增 `tests/stability_smoke.py`（44 组对抗输入：深嵌套、超长 token、畸形字节/UTF-8、深 import 链、深层合法 build、并发/JSON/panic 压力、递归多态实例化）、`expr_depth_too_deep` 编译失败回归测试与 LSP/格式化器鲁棒性用例

已经实现并测试：

- **语言核心**：词法/语法/诊断（文件:行:列 + 源码片段）；静态类型、局部推断、泛型单态化、trait 静态分派与默认方法；`Int`/`Float`/`Bool`/`String`/`Unit`/`Never`/`Json`/`Box<T>`；`Array<T>`/`Map<K,V>`/`struct`/`enum`（带负载）/`Option<T>`/`Result<T,E>`/`Channel<T>`/`JoinHandle`/函数类型；不可变 `let`、`var`、复合赋值、可变性检查；函数/递归/泛型函数/泛型结构体与枚举/泛型方法/静态方法；闭包与高阶函数（按值捕获）；`if`/`else` 表达式、`if let`/`while let`（模式绑定条件/循环，复用 match 模式）、`while`、`for`（`a..b`/`a..=b`/数组/字符串）、`loop`、`break`/`continue`；`match`（嵌套模式、穷尽性、不可达分支检查、guard、or-pattern、Int 范围模式、结构体模式）；`?`；trait 声明/`impl`/约束/默认方法；`import`；常量、类型别名、`test` 块
- **系统与并发**：`spawn(fn)`/`JoinHandle.join()`（worker 内 panic 在 join 时重抛）；`Channel<T>`（`send`/`recv`/`try_recv`/`try_send`/`len`/`close`/`is_closed`/`is_empty`；无界与有界容量、FIFO、多生产者/消费者、close 唤醒）；C/C++ FFI（详见 4.17）；JSON、时间、`exec`、TCP
- **自研原生后端（ARM64，唯一后端）**：AArch64 编码器 + ELF64 生成器（静态自包含/动态 FFI），纯系统调用运行时模块（`native_runtime`/`native_rt_{str,float,map,io,json,math,net,thread,ffi}`），完整核心语言、并发、FFI、test 模式与性能优化；`ecosystem` 见 4.20
- **工具链**：CLI `run/build/check/test/new/init/fmt/lsp/version/help`；包/项目管理（`hydrogen.toml`、路径/git 依赖、semver、`hydrogen.lock`、缓存）；格式化器（幂等、保留注释、`--check`）；LSP（诊断、hover、definition、formatting、completion（局部/参数/顶层/内建/`.` 成员/模式绑定/结构体字段/`::` 静态与枚举变体）、嵌套 `documentSymbol`、`prepareRename`/`rename`（局部作用域 + 跨导入文件顶层符号）；见 docs/LSP.md）
- **x86-64 Windows 原生目标 W0–W5（PE64 已接入）**：`--target=x86_64-windows`（别名 `x86-64-windows`/`x64-windows`/`win64`）直接生成 PE32+ 控制台 EXE（`src/x64_win.cpp` 的 `Asm::buildPe64()` + `src/pe64.*`）：W0 提供 Win64 运行时 write/exit/alloc/entry 与 PE 元数据；W1 新增 `args()`（GetCommandLineW+CommandLineToArgvW+LocalFree，UTF-16→UTF-8）、`read_line`（GetStdHandle+ReadFile）、`env`（GetEnvironmentVariableW）、`read_file`/`write_file`（CreateFileW/ReadFile/WriteFile/CloseHandle/GetLastError，错误文本与 Linux 逐字节一致）、`now_ms`/`monotonic_ms`/`sleep_ms`/`clock`（FILETIME/QPC/Sleep）、`exec`（CreateProcessW+管道+WaitForSingleObject/GetExitCodeProcess；POSIX 差异见 docs/WINDOWS_BACKEND.md §10.5）；导入 KERNEL32 24 个函数 + SHELL32 `CommandLineToArgvW`；默认 PE 栈保留 **8 MiB**（深递归）；`tests/windows/` 17 个夹具 + 15 项 CLI + x64_pe_test，W3 新增 Winsock2 TCP 网络（`tcp_listen`/`tcp_accept`/`tcp_read`/`tcp_write`/`tcp_close`/`tcp_connect`；WS2_32.dll 12 个导入：WSAStartup/socket/bind/listen/accept/recv/send/closesocket/connect/getaddrinfo/freeaddrinfo/WSAGetLastError；`getaddrinfo` 解析主机名、`localhost` 双栈、IPv4/IPv6 字面量与 `::ffff:` 映射地址转换、WSA→Linux errno 文本对齐、无 SO_REUSEADDR 以保持重复 bind 失败语义、懒初始化一次 + SRW 锁线程安全；`H_RESOLV_CONF`/`H_DNS_PORT` mock 仅 Linux）；W4 新增 `extern "C"` FFI（KERNEL32 `GetModuleHandleW`/`LoadLibraryW`/`GetProcAddress`/`FreeLibrary`，仅 FFI 构建导入这 4 个 → KERNEL32 37 + SHELL32 1 + WS2_32 12；非 FFI PE 保持 46 导入/3 DLL 逐字节不变；`h_win_ffi_entry`→`h_rt_ffi_init` 启动解析 DLL/符号，缺失时清晰 `FFI: ...` panic 退出 101；Win64 位置式参数 ABI：RCX/RDX/R8/R9 + XMM0-3 + `[RSP+32...]` 栈参数 + 32B shadow space；`--include` 原型校验、`--link` 映射 DLL（`msvcrt`/`ucrtbase`/裸名/路径）、`--ffi-abi`、`#[link_name]`；variadic 与回调明确拒绝）；W5 新增 Windows 图形/音频：纯 H `stdlib/gfx/win32.hydro`（User32 窗口 + GDI32 32bpp DIB + `BitBlt` 呈现、`GetAsyncKeyState`/`GetCursorPos` 输入、WM_CLOSE/WM_DESTROY 经原生 Win64 WndProc thunk `h_win_wndproc`）、`winmm.hydro`（`waveOut` 8 槽异步环 + `"null"` 静默 sink）、便携 `backend.hydro`（按平台门控 `.linux.hydro`/`.windows.hydro` FFI 模块选择 X11/ALSA 或 Win32/WinMM）；`examples/games` 三示例改为便携 `backend.hydro` 调用；Windows 目标启用 unsafe/裸指针/volatile/布局/repr（原子/同步原语/数组模式/Set/系统钩子仍拒绝）；无头 snake/tetris/pong golden 与 `--audio --audio-device null` 摘要在真实 Windows 逐字节一致，Session 0 下 `CreateWindowExW`/`CreateDIBSection`/`BitBlt`/`waveOutOpen` 均成功但窗口不可见、音频不可听（交互桌面人工验证 pending）；本地 **765 项**、真实 Windows **768 项**通过（43 个 golden 夹具经 remote_run 逐字节比对 + 196 KiB 大输出）；W2 新增线程（CreateThread，1 MiB 栈）、TLS（TlsAlloc）、`Channel<T>`/`JoinHandle`（SRW+CONDITION_VARIABLE，worker panic 捕获并在 join 重抛）、`--test-mode` 测试运行 PE 构建（`hydrogen test --target=x86_64-windows` 不能在 Linux 主机运行）与 `h_rt_alloc` 的 SRW 锁（修复多线程分配竞态）；`tests/x64` 可在 Windows 目标运行的 **173** 个夹具真机 **173/173** 通过（W1 时 132、W2 时 152、W3 时 160、W4 时 166；W5 新解锁 7 个 Windows unsafe/指针/volatile/布局夹具；含 `.win.out` 覆盖：POSIX `exec` 相关夹具在 Windows 上无 `/bin/sh`、peer-closed 读取文本差异、`ffi_libc` 的 LLP64 `long` 差异等；`tcp_dns_*` 7 个 mock DNS 夹具、同步/原子/Set/数组模式/系统钩子/系统钩子类夹具与静态/ELF 专用 FFI 夹具不在其列）；仍不支持的原子/同步原语/数组模式/Set/系统钩子编译期给出清晰 `... x86_64-windows target yet` 诊断；详见 docs/WINDOWS_BACKEND.md
- **x86-64 Linux 原生后端（阶段三 e 完成，x64 语言面完整含数组模式/Set/系统钩子/调用约定）**：`src/x64.*`（编码器 + ELF64 生成器）、`src/x64_runtime.*`（纯系统调用运行时：Float 格式化/位精确数学/FMA、String 完整方法、Array 辅助、Map/JSON 运行时、IO/时间/进程/环境、格式化、args、eprintln 等）、`src/x64_codegen.*`（标量 + struct/enum/Option/Result/match/guard/or-pattern、数组/字符串迭代、String/Array 方法、闭包/函数值/间接调用、Array 与 Option/Result 高阶方法、泛型函数/泛型数据/方法、trait 派发/默认方法、实例/静态方法、Map<K,V>、Json、IO/时间/进程/环境、线程/Channel/JoinHandle/TLS/test 模式、TCP/DNS/IPv6、FFI/`extern "C"` 与动态 ELF64（§19）、`Box<T>`/递归类型、`dyn Trait` 特征对象、Int 范围/结构体模式（§20）、迭代器协议 `Iterator<T>` 与关联类型/泛型 trait 方法（§21）、args、动态格式、Float/聚合格式化、const、深克隆/相等）、数组模式与 `Set<T>`、系统钩子 `#[panic_handler]`/`#[global_allocator]`/`raw_alloc`（§24）、调用约定 ABI 字符串与 `#[link_name]`（SPEC §4.9）与 `--target` 驱动；`tests/x64` **307 项**通过；x64 语言面已无 `x64 backend:` 不支持项（199/200 语料匹配，仅 aapcs64 ABI 夹具为 x64 明确不支持；剩余为 Windows 交互桌面人工验证与真实硬件/优化项）
- **测试与质量**：618 项端到端检查（默认/运行测试 134、原生运行 134、编译失败 199、CLI 11、项目 8、原生后端 19、语义探针 51、原生 test 3、格式化 8、HTTP 4、LSP 46、测试块 1）；冻结 golden 回归审计 **403/403**；x64 专项测试 **307/307**；跨目标审计 200 用例（199 金标一致/1 明确不支持/0 崩溃）；x64 数学逐位差分 10,873 例（默认）0 不一致；运行时模块独立自测；ASan/UBSan；fuzz 冒烟

尚未实现/限制见第 8 节与 [docs/ROADMAP.md](docs/ROADMAP.md)。

**1.0 规划**：1.0 范围已扩展为“与主流语言对齐的编程能力 + 系统编程语言能力 + 应用/游戏开发 + 跨平台真机验证”。规划与设计见 [docs/1.0_PLAN.md](docs/1.0_PLAN.md) 与 [docs/CROSS_PLATFORM.md](docs/CROSS_PLATFORM.md)（含 **应用/游戏 profile**：窗口/2D 画布/输入/PNG+BMP+WAV/位图字体/音频/示例小游戏与无头渲染测试；Windows x86-64 PE64 与 **SSH→Windows 真机验证**；Linux x86-64 真机；图形/音频后端）。**H 只是编程语言：OS/内核/UEFI/引导/驱动/用户态项目不纳入 H 计划**（如社区基于 H 构建，属独立项目）；当前仍为 0.x 预开发，不提前发布 1.0。

---

## 3. 性能

基准环境：ARM64 Linux（Raspberry Pi / Cortex-A76 类，4 核，16 KB 页内核），g++ 14.2，Go 1.27.5，OpenJDK 21.0.13（Corretto），Python 3.13，Node.js 26；3 次全新进程运行的中位数，输出经跨语言校验一致（`benchmarks/run_bench.py`，结果写入 [benchmarks/RESULTS.md](benchmarks/RESULTS.md) 与 `latest_results.json`）。共享机器负载会造成短基准波动，相对结论以同一轮同机数据为准。

### 3.1 当前基准（1.1.0，唯一原生后端；Bool 常量存储特化与表达式内块寄存器提升后）

| benchmark | H (ms) | 手写 C++ 参考 (ms) | Go (ms) | Java (ms) | Python (ms) | Node.js (ms) |
|---|---:|---:|---:|---:|---:|---:|
| fib(35) | 51.64 | 29.89 | 56.61 | 81.10 | 2098.41 | 208.44 |
| loop_sum(5e7) | 0.17 | 0.99 | 35.78 | 71.44 | 7355.52 | 464.57 |
| sieve(1e7) | 78.36 | 68.21 | 159.26 | 210.09 | 218.81 | 206.05 |
| sort(2e6) | 101.02 | 182.56 | 246.49 | 339.19 | 2916.02 | 2541.27 |

时间比 `X/H`（X 时间 / H 时间；**>1 表示 H 更快**）：

| benchmark | C++/H | Go/H | Java/H | Python/H | Node.js/H |
|---|---:|---:|---:|---:|---:|
| fib | 0.58x | 1.10x | 1.57x | 40.63x | 4.04x |
| loop_sum | 5.85x | 212.03x | 423.32x | 43586.18x | 2752.86x |
| sieve | 0.87x | 2.03x | 2.68x | 2.79x | 2.63x |
| sort | 1.81x | 2.44x | 3.36x | 28.87x | 25.16x |

构建开销（H 原生后端；编译只写 ELF，不调用外部工具链）：

| benchmark | 编译 (ms) | ELF (KB) |
|---|---:|---:|
| fib | 7.1 | 69.3 |
| loop_sum | 3.7 | 69.3 |
| sieve | 3.8 | 69.3 |
| sort | 3.9 | 69.3 |

### 3.2 如何理解这些数字（诚实说明）

- H **只有自研原生后端**；表中 C++ 列是手写 C++ 参考程序经 `g++ -O3` 编译的结果，仅用于对照，不是 H 生成的代码。
- 对 C++：`sort` 快 1.81x、`loop_sum` 快 5.85x（两者都做闭式归约），`sieve` 慢约 1.15x（0.87x，同机配对已接近 C++）、`fib` 慢约 1.73x（0.58x）；整体互有胜负。本轮新增：Bool 数组常量存储特化（`arr[i] = true/false` 走单条 and/orr 位操作）与表达式内块局部变量计入寄存器提升计划，sieve 配对从约 107–113ms 降到约 79–88ms，sort 从约 118ms 降到约 103ms。
- 对 Go：本轮 4 个基准均快于 Go（`fib` 1.10x、`sieve` 2.03x、`sort` 2.44x、`loop_sum` 212.03x）；其中 `fib` 与 `sieve` 受共享机器负载/频率波动影响，`fib` 的领先幅度较小。
- 对 Java：4 个基准全部更快（最低 1.57x）。短基准包含 Go 进程启动/JVM 启动时间；Go/Java 执行真实循环，而 `loop_sum` 的闭式归约仅 H/C++。
- 对 Python/Node.js：约 2.63x–43586x，主要来自 AOT 编译与无解释/JIT 预热；`sieve` 因同样执行栅栏筛选，优势最小（约 2.6–2.8x）。
- 0.5.0-dev 的原生优化：Array<Bool> 位打包（1 bit/元素）、Bool 数组常量存储特化、运行时字级复制、Int 数组 6×11-bit LSD 基数排序、Array/Map 局部变量寄存器提升、标量寄存器提升（X19–X28，含 if/else/match 等表达式内块声明的局部变量）、循环倒置、计数求和 while 闭式归约、递归基例 shrink-wrap、条件/分支融合、范围 for 直接寄存器、frame-slot 溢出、>8 参数调用者栈传参。
- 仍未做：通用边界检查消除、SSA/内联/循环优化框架、Map 哈希、字符串构建器、fib 递归转迭代等调用/递归优化；性能目标是在多数场景达到或超过 Go/Java 并接近 C++，不宣称“全面最快”。路线见 [docs/PERF_PLAN.md](docs/PERF_PLAN.md)。
- 基准方法：同一算法、同一输入、全新进程、包含启动时间；C++ 参考实现 `-O3 -DNDEBUG`；先热身一次，再取 3 次中位数；所有语言输出必须一致。

### 3.3 轻量指标（当前）

- 编译器单二进制：release 构建约 1.9 MB（含 LSP、格式化器、原生编码器/运行时发射器/代码生成；无嵌入 C++ 运行时头文件）
- Hello World：静态自包含原生 ELF 约 69 KB（无 libc/libm/解释器）
- 运行时：原生后端编码器/运行时发射器/代码生成约 20,000 行 C++（生成纯 AArch64 机器码）；H 程序运行时不依赖 C++ 运行时
- 编译 Hello World：约 3–4 ms（原生后端直接写 ELF；无外部进程）
- 运行时堆带保守标记-清除 GC（不移动对象；无引用计数/无精确栈图，详见 SPEC §11.1）；无 JIT、无后台线程、无强制运行时服务
- H 编译器本身零第三方依赖，仅使用 C++ 标准库

---

## 4. 语言速览

> 以下示例片段中的 `let`/`var`/表达式语句默认位于函数体内；顶层只能放声明（`fn`、`struct`、`enum`、`impl`、`trait`、`const`、`type`、`import`、`extern`、`test`）。

### 4.1 命名与符号

- 关键字：`fn let var if else while for in loop break continue return match struct enum impl trait import const type true false test extern`
- 标识符：`[A-Za-z_][A-Za-z0-9_]*`；`_` 在模式中是通配符；`Enum::Variant` 访问变体；类型名/变量名不能以保留类型名命名。
- 保留类型名：`Int Float Bool String Unit Never Array Map Option Result Channel JoinHandle Json`。
- 注释：`// ...` 与可嵌套的 `/* ... */`。
- 字符串：UTF-8，支持转义 `\n \t \r \\ \" \0 \' \xHH \u{...}`（`\u{...}` 为十六进制码点，如 `\u{4E2D}`）。
- 整数字面量：十进制或 `0x`/`0b`/`0o` 前缀，可用 `_` 分隔（如 `1_000`、`0xFF`）；浮点支持小数与指数（如 `1.5e-2`）。

### 4.2 类型

- 基本：`Int`、`Float`、`Bool`、`String`、`Unit`、`Never`、`Json`
- 复合：`Array<T>`、`Map<K, V>`（键可哈希）、`Option<T>`、`Result<T, E>`、`Channel<T>`、`JoinHandle`、结构体、枚举、函数类型 `fn(A, B) -> R`。
- `Unit` 值为 `()`；`Never` 是发散类型（`panic`/`exit`/无限 `loop`/`return`/`break`/`continue` 等）。
- 没有隐式数值转换：`Int` 与 `Float` 不混用；用 `.to_float()` / `.to_int()` 显式转换（`int(str)` / `float(str)` 用于解析字符串）。

### 4.3 变量与作用域

```hydrogen
let x = 10          // 不可变
var y: Int = 20     // 可变
y += x
```

- `let` 不可变，`var` 可变；赋值/复合赋值目标必须是可变变量、可变结构体字段或可变数组/Map 元素。
- 变量在声明它的块及其嵌套块中可见（词法作用域）；内层可遮蔽外层。
- 没有顶层 `let`/`var`；顶层只允许声明。

### 4.4 函数、方法、静态方法

```hydrogen
fn add(a: Int, b: Int) -> Int { a + b }

struct Point { x: Float, y: Float }

impl Point {
    fn dist(self, other: Point) -> Float {
        let dx = self.x - other.x
        let dy = self.y - other.y
        (dx * dx + dy * dy).sqrt()
    }
    fn origin() -> Point { Point { x: 0.0, y: 0.0 } }  // 静态方法
}
```

- 函数体最后一个表达式是返回值（无分号）；`return expr` 可提前返回；没有返回值时类型为 `Unit`。
- 方法用 `self` 作为第一个参数；`self` 与函数参数/模式绑定一样是**只读**值（值语义复制）：不能写 `self.x = ...`（报 `H0303`），也没有 `var self`；需要修改状态请返回新值/新对象，或在外部 `var` 变量上重新赋值。
- 静态方法通过 `Point::origin()` 调用。

### 4.5 泛型

```hydrogen
fn identity<T>(x: T) -> T { x }
fn show_twice<T: Show>(v: T) -> String { v.show() + " / " + v.show() }

struct Box<T> { value: T }
impl<T> Box<T> {
    fn get(self) -> T { self.value }
}
```

- 泛型函数/结构体/枚举/impl/实例方法/静态方法/方法自身类型参数；trait 约束在调用点检查。
- 没有显式类型实参语法；类型实参由实参和期望类型推断。泛型构造器（如 `Option::None`）需要类型上下文。
- 类型别名不支持泛型参数；结构体/枚举类型参数不能带 trait 约束。

### 4.6 枚举、模式匹配与 Option/Result

```hydrogen
enum Shape {
    Circle(Float),
    Rect(Float, Float),
}

fn area(s: Shape) -> Float {
    match s {
        Shape::Circle(r) => PI * r * r,
        Shape::Rect(w, h) => w * h,
    }
}
```

- 变体可带负载；模式支持通配符 `_`、绑定、Int/Bool/String 字面量、**Int 范围模式**（`lo..hi`、`lo..=hi`、`..hi`、`..=hi`、`lo..`；边界必须是整数字面量，负数允许；反向/空范围拒绝；只匹配 `Int`）、**结构体模式**（`Point { x, y: pattern, .. }`，支持简写 `x`、嵌套模式、`..` rest、字段顺序任意；未知/重复/缺失字段有明确诊断）、`Enum::Variant(...)` 与嵌套模式。
- `match` 必须穷尽（模式矩阵检查；Int 列按有符号 64 位区间精确划分、结构体列按字段乘积展开：`..0 => ..., 0.. => ...`、`..=9 => ..., 10.. => ...`、`Point { x: 0, y } => ..., Point { x: _, y } => ...` 等无需 `_` 即穷尽，`0..=9` 单独或 `0..=9 => ..., 10..=19 => ...` 报非穷尽；模式复杂度/分支上有界）；支持 **guard**（`pat if expr =>`，仅在模式匹配后求值，false 继续下一分支；带 guard 的分支不计入穷尽性）与 **or-pattern**（`p1 | p2`，顶层及枚举/结构体模式嵌套，范围/结构体模式可作为备选；or-pattern 内仍不支持变量绑定，会明确报错）；范围模式不是 catch-all（覆盖全 Int 域也不触发后续分支 unreachable，保守），字段全部不可反驳的结构体模式（如 `Point { x, y }`、`Point { .. }`）按 catch-all 触发后续分支 unreachable；同一套模式语法也用于 `if let`/`while let`（见 4.11）。完整语义与错误信息见 docs/SPEC.md §5.4。
- `Option<T>`：`Option::Some(v)` / `Option::None`；`Result<T, E>`：`Result::Ok(v)` / `Result::Err(e)`。
- `?` 用于 Option/Result 提前返回；Result 的错误类型必须与外层返回类型一致。

### 4.7 Trait

```hydrogen
trait Show { fn show(self) -> String }

impl Show for Point {
    fn show(self) -> String { format("({}, {})", self.x, self.y) }
}

fn print_twice<T: Show>(v: T) -> String { v.show() + " / " + v.show() }
```

- trait 支持静态分派（`<T: Trait>` 单态化）与 `dyn Trait` 特征对象（运行期 vtable 动态分派；trait 对象遵循值语义，复制时深克隆对象与负载；见 SPEC §7.1）。
- 支持 trait 默认方法、关联类型（`type Item;`）与泛型 trait 方法（`fn map<U: Show>(...)`）；关联类型与泛型方法只支持静态分派，不能用于 `dyn Trait`。
- 不支持泛型 trait 参数（`trait T<X>`）、`impl Trait`、关联类型默认值/`where`；trait 方法必须带 `self`（不支持 trait 关联函数）。
- trait 实现必须完整实现所需方法/关联类型且签名匹配；允许 `impl Show for Box<Int>` 这类具体泛型实例。

### 4.8 闭包与函数值

```hydrogen
let double = |x| x * 2
let answer = || 42
let arr = [1, 2, 3, 4]
println("{}", arr.filter(|n| n % 2 == 0).map(|n| n * n))
```

- 闭包按值捕获外部变量；被捕获变量在闭包内只读（不能修改捕获变量）。
- 无捕获闭包生成空捕获，有捕获闭包按值复制；函数名可作为函数值使用。
- 泛型函数作为值需要函数类型上下文；函数值之间不能比较相等，也不能直接打印（输出 `<unprintable>`）。

### 4.9 模块与导入

```hydrogen
import "lib/util.hydro"
import util2
```

- 路径相对于当前文件所在目录解析；项目模式下也搜索项目 `src/` 与项目根。
- 所有导入文件的顶层声明进入同一个扁平命名空间；不支持命名空间/别名导入。
- 重复导入自动去重；循环导入通过已加载集合处理；同名声明冲突在语义分析阶段报错。

### 4.10 常量、类型别名、测试块

```hydrogen
const LIMIT: Int = 100
const GREETING = "hi"
type Number = Int

test "addition" {
    assert(1 + 1 == 2)
}
```

- `const` 可以带类型标注或推断类型；初始化表达式惰性求值（首次使用时，函数局部静态变量），直接循环依赖在编译期报错。
- 类型别名可用于类型标注、结构体/枚举构造、静态方法调用和模式匹配；别名不支持泛型参数。
- 结构体中类型为函数值的字段可直接用 `obj.field(args...)` 调用（如果没有同名方法）。
- 字面量格式字符串的 `{}` 数量在编译期检查；变量格式字符串在运行时检查。
- `test "name" { ... }` 只在 `hydrogen test` 中编译为测试入口；普通 `build/run` 会忽略测试块。

### 4.11 控制流

- `if cond { ... } else { ... }` 是表达式；没有 `else` 时类型为 `Unit`。
- `if let pattern = expr { ... } [else { ... }]` 是表达式/语句：scrutinee 求值一次，匹配则绑定模式变量并执行 then 块（绑定只读、仅 then 块可见、else 不可见、聚合值逃逸克隆），否则执行 `else`；支持 `else if let ...`/`else if ...` 链；无 `else` 时为 `Unit`，模式不要求穷尽；模式语法与 `match` 相同（含 Int 范围模式与结构体模式）；不支持 guard（用 `match`）。`while let pattern = expr { ... }` 每轮重新求值 scrutinee，匹配则绑定并执行循环体，否则退出；`break`/`continue`/`return` 正常工作。
- `while cond { ... }`、`loop { ... }`、`for x in iterable { ... }` 是语句。
- `for` 支持：`for i in a..b`、`for i in a..=b`（边界 `Int`）、`for x in array`、`for c in string`（UTF-8 字节对应的单字节 `String`）。
- `loop` 若没有 `break`，类型为 `Never`。
- 块表达式的最后一个表达式（没有分号）是块的值；没有尾表达式时，如果块必然退出则类型为 `Never`，否则为 `Unit`。
- 迭代数组/字符串时，循环体不能修改被迭代的根变量；需要修改时先复制（如 `arr.slice(0, arr.len())`）。

### 4.12 内存与错误模型

- 值语义：赋值、传参、返回都会产生独立的值；没有引用、指针、空指针。
- 没有 tracing GC；内存由值的作用域和 C++ RAII 自动管理；不能构造引用环。
- 闭包捕获按值复制；不会出现悬垂引用。
- 错误处理：`Option`/`Result` + `?`；`panic(msg)` 用于不可恢复错误，未捕获时打印 `panic: ...` 并以 101 退出。
- `assert(cond)` / `assert(cond, msg)` 失败时触发 panic；`exit(code)` 直接退出。
- 没有异常；H 代码不能 throw/catch。

### 4.13 运算符

优先级从低到高：

1. 赋值：`= += -= *= /= %= &= |= ^= <<= >>=`（右结合）
2. 范围：`..`、`..=`（仅用于 `for`）
3. 逻辑或 `||`
4. 逻辑与 `&&`
5. 相等 `== !=`
6. 比较 `< <= > >=`
7. 位或 `|`
8. 位异或 `^`
9. 位与 `&`
10. 移位 `<< >>`
11. 加减 `+ -`
12. 乘除模 `* / %`
13. 一元 `- ! ~`
14. 后缀：调用 `()`、方法/字段 `.`、索引 `[]`、`?`

- `Int / Int`、`Int % Int` 对 0 触发 panic；`INT64_MIN / -1` 按回绕处理。
- `Float % Float` 使用 `fmod`；`Float / 0.0` 产生 IEEE 浮点结果。
- `+` 对 `String` 是拼接；其他算术运算不做隐式类型转换。
- `&&`、`||` 短路。
- `== !=` 对基本类型、字符串、数组、Map、结构体、枚举、`Json` 可用；函数值、`Never`、`Range` 不可比较。
- 位运算和移位只支持 `Int`；移位计数必须在 0..63（否则 panic）。
- 整数溢出回绕（不 panic）；赋值表达式返回 `Unit`。
- `Map` 索引读取不存在的键会 panic；`m[k] = v` 插入/覆盖；`m[k] += v` 要求键已存在；安全获取用 `m.get(k)`。

### 4.14 内建函数

| 函数 | 说明 |
|---|---|
| `print(...)`, `println(...)`, `eprintln(...)` | 0 个参数：换行/空；1 个参数：按值输出；2+ 个参数：第一个为格式字符串，支持 `{}` 占位符，`{{`/`}}` 转义 |
| `format(fmt, args...)` | 返回格式化字符串 |
| `len(x)` | `String`/`Array`/`Map` 的长度 |
| `str(x)`, `int(x)`, `float(x)` | 类型转换；`int("...")` 非法时 panic |
| `abs(x)`, `min(a,b)`, `max(a,b)` | 数值辅助 |
| `sqrt`, `pow`, `floor`, `ceil`, `round`, `sin`, `cos`, `tan`, `log`, `exp` | 浮点数学函数 |
| `panic(msg)`, `exit(code)` | 触发 panic / 退出，类型 `Never` |
| `assert(cond)` / `assert(cond, msg)` | 断言，失败 panic |
| `args()` | 返回 `Array<String>`，包含程序名和参数 |
| `env(name)` | 返回 `Option<String>` |
| `read_line()` | 从标准输入读一行，返回 `Option<String>` |
| `read_file(path)` / `write_file(path, content)` | 返回 `Result<String,String>` / `Result<Unit,String>` |
| `clock()` | 进程启动后的单调秒数（`Float`） |
| `filled_array(value, count)` | 创建含 `count` 个相同值的数组 |
| `now_ms()`, `monotonic_ms()`, `sleep_ms(ms)` | 墙上时钟毫秒、单调毫秒、睡眠 |
| `exec(cmd, args)` | 执行程序并捕获 stdout；`Result<String, String>`（非零退出/失败为 Err） |
| `json_parse(text)` | `Result<Json, String>` |
| `json_stringify(j)`, `json_stringify_pretty(j)` | `Json -> String`（紧凑/2 空格缩进；对象键按字典序） |
| `json_null()`, `json_bool(b)`, `json_int(i)`, `json_float(f)`, `json_string(s)`, `json_array(a)`, `json_object(m)` | 构造 `Json` 值 |
| `tcp_listen(port)`, `tcp_accept(fd)` | `Result<Int, String>`（fd） |
| `tcp_read(fd, max_bytes)` | `Result<String, String>`（最多读取 max_bytes 字节，EOF 返回空串） |
| `tcp_write(fd, data)`, `tcp_close(fd)` | `Result<Unit, String>` |
| `tcp_connect(host, port)` | `Result<Int, String>`（fd；含 DNS 解析） |
| `spawn(fn)`, `channel<T>()` | 线程与 channel（见 4.18） |
| `PI` | 圆周率常量（`Float`） |

### 4.15 内建方法

**Array<T>**

`len`, `is_empty`, `push(x)`, `pop() -> Option<T>`, `insert(i, x)`, `remove(i) -> T`, `clear`, `reverse`, `sort`（元素为 `Int`/`Float`/`String`）, `contains(x)`, `first() -> Option<T>`, `last() -> Option<T>`, `slice(start, end) -> Array<T>`, `join(sep)`（`Array<String>`）, `map(f) -> Array<U>`, `filter(f) -> Array<T>`, `reduce(init, f) -> U`（注意签名：`reduce(U, fn(U, T) -> U)`，即 `arr.reduce(0, |acc, x| acc + x)`）, `any(f)`, `all(f)`, `find(f) -> Option<T>`。

**String**

`len`, `is_empty`, `trim`, `split(sep) -> Array<String>`, `contains(sub)`, `starts_with(prefix)`, `ends_with(suffix)`, `replace(from, to)`, `to_upper`, `to_lower`, `repeat(n)`, `parse_int() -> Option<Int>`, `parse_float() -> Option<Float>`, `slice(start, end)`, `chars() -> Array<String>`。

**Map<K, V>**

`len`, `is_empty`, `insert(k, v)`, `get(k) -> Option<V>`, `contains_key(k)`, `remove(k) -> Option<V>`, `clear`, `keys() -> Array<K>`, `values() -> Array<V>`。

**Set<T>**

`len`, `is_empty`, `insert(v) -> Bool`, `remove(v) -> Bool`, `contains(v) -> Bool`, `clear`, `values() -> Array<T>`, `iter() -> Iterator<T>`；按插入顺序去重，`==`/`!=` 为集合语义的无序相等；元素须可结构相等且可深克隆（`Int`/`Float`/`Bool`/`String`/`Unit`/`Json` 等）。`for x in set` 不支持，用 `for x in set.values()` 或 `set.iter()`（SPEC §8 `Set<T>`）。

**Iterator<T>**（详见 SPEC §8.1）

- 获取：`arr.iter()`/`arr.into_iter()`、`string.iter()`、`(a..b).iter()`、`set.iter()`、适配器结果等；`Iterator` 是值语义状态机，`next()` 是唯一原地推进方法（需要 `var` 接收者）。
- 惰性适配器：`map`, `filter`, `filter_map`, `take`, `skip`, `zip`, `enumerate`, `chain`, `rev`（急切物化）。
- 消费操作：`next`, `collect`, `count`, `any`, `all`, `find`, `fold`（`reduce` 同义）, `last`, `nth`, `for_each`, `sum` 等。

**Option<T>**

`is_some`, `is_none`, `unwrap`, `unwrap_or(default)`, `expect(msg)`, `map(f)`, `and_then(f)`。

**Result<T, E>**

`is_ok`, `is_err`, `unwrap`, `unwrap_err`, `unwrap_or(default)`, `expect(msg)`, `map(f)`, `map_err(f)`。

**Json**

`is_null`, `is_bool`, `is_int`, `is_float`, `is_string`, `is_array`, `is_object`；`as_bool/as_int/as_float/as_string/as_array/as_object -> Option<...>`（`as_float` 对整数返回 `Some(float)`）；`get(key) -> Option<Json>`（对象）、`at(i) -> Option<Json>`（数组）、`len() -> Int`（字符串字节数/数组/对象大小）、`to_string()`、`to_pretty()`。
`Json` 实现了 `==`/`!=`，可直接 `println("{}", j)` 输出紧凑 JSON；解析错误返回 `Err("JSON parse error at byte N: ...")`。

**Channel<T>**

`send(x)`, `recv() -> T`, `try_recv() -> Option<T>`, `close()`, `is_closed()`, `is_empty()`。

**JoinHandle**

`join()`（等待线程结束；线程内 panic 会在此重新抛出）。

**数值/布尔**

- `Int`: `abs`, `to_float`, `to_string`
- `Float`: `abs`, `sqrt`, `floor`, `ceil`, `round`, `sin`, `cos`, `tan`, `log`, `exp`, `pow`, `to_int`, `to_string`
- `Bool`: `to_string`, `to_int`

> 修改集合的方法（`push`、`insert`、`remove`、`clear`、`reverse`、`sort`、`Map.insert`、`Map.remove`、`Map.clear`）要求接收者是可变的；对 `let` 变量或不可变值调用会报编译错误。

### 4.16 入口与退出码

- 普通程序必须有 `fn main()`；不能有参数；可以返回 `Unit` 或 `Int`（作为退出码）。
- `panic` 未捕获时退出码 101；`exit(n)` 使用指定退出码。
- 测试模式下不需要 `main`。

### 4.17 C/C++ FFI（`extern "C"`）

```hydrogen
extern "C" fn strlen(s: String) -> Int;
extern "C" fn sin(x: Float) -> Float;

fn main() {
    println("{}", strlen("hello"))
}
```

- 仅支持 `extern "C"`；H 侧参数/返回类型支持 `Int`/`Float`/`Bool`/`String`（返回还可为 `Unit`）；不支持泛型、结构体/枚举按值、指针类型语法或函数值跨 FFI。
- 含 `extern` 的程序由唯一原生后端生成**动态链接 ELF**（`/lib/ld-linux-aarch64.so.1` + libc/libm/用户库）；无 `extern` 的程序保持静态自包含 ELF。
- 头文件：`--include <header>`（可多次）或 `hydrogen.toml` 的 `[ffi] includes`；支持嵌套引号 include（搜索项目根/头文件目录/系统 include）、`extern "C"` 块/单声明、属性噪声、多行声明、`void f(void)`/零参、`...` 变参记录；跳过 typedef/结构体按值/模板/函数指针等复杂声明。缺失头文件保持旧行为回退内置表/覆盖/默认。
- 链接库：`--link <lib>` 或 `[ffi] libs`；`libc`/`libm` 默认加入，`m`/`stdc++`/`gcc_s`/`pthread`/`dl`/`rt` 映射到对应 DSO；用户库支持 `.so` 名（含 `lib<name>.so` 搜索）、路径、`-l<name>`；`.a` 与找不到的 `-l` 报错；找到的用户库解析 ELF64 `.dynsym` 校验被调用符号（缺失为编译错误），读取 SONAME 写入 `DT_NEEDED`，路径库加入 `DT_RUNPATH`（可从任意 cwd 运行）。
- ABI 优先级：CLI `--ffi-abi name=kind` > `[ffi.abi]` > 头文件可映射原型 > 内置表（`strlen` u64、`atoi/abs` s32、`sin/cos` f64、`atol/labs/...` 等，未登记 Int 默认 raw 64 位）> 默认（`Int` raw 64、`Float` f64、`Bool` bool、`String` cstr、`Unit` void）。可映射整数/`double`/`bool`/`char*`/`void*`；C `float` 不支持并报错；原型不兼容（参数个数/类型/返回）给出带位置的编译诊断（含规范化 C 签名与头文件位置）。
- C++ 库：推荐 `extern "C"` 包装（参数/返回用 `int64_t`/`double`/`bool`/`const char*`；对象用 `int64_t` 句柄；异常须在包装内 `try/catch` 转错误码），`--link stdc++ --link <libfoo.so>`；也可直接用字面修饰名调用。C++ 异常不得穿越 H 帧；H 不使用 `__libc_start_main`，不运行 atexit/C++ 静态析构/stdio flush（库需自行 flush）。
- 限制：FFI 仅保证**主线程**安全（`h_ffi_entry` 桥接 glibc TCB 与 H 线程状态）；C `float`、结构体/枚举按值、回调/函数指针、数据符号、>8 参数、C++ 重载/模板不跨 FFI；变参只校验命名前缀参数。详见 [docs/FFI_DESIGN.md](docs/FFI_DESIGN.md) §11。

### 4.18 并发：线程与 channel

```hydrogen
fn main() {
    let ch: Channel<Int> = channel(2)   // 有界容量 2；channel() 为无界
    let h = spawn(|| { for i in 0..10 { ch.send(i) } })
    var sum = 0
    for _ in 0..10 { sum += ch.recv() }
    h.join()
    println("sum={}", sum)
}
```

- `spawn(fn() -> Unit)` 创建系统线程并返回 `JoinHandle`；`JoinHandle.join()` 等待线程结束，线程内 panic 被捕获并在 join 时重新抛出。
- `channel<T>()` 创建无界多生产者/多消费者队列；`channel<T>(capacity)`（`capacity <= 0` panic `channel capacity must be positive`）创建有界队列。
- `send(x) -> Unit`：无界立即入队；有界已满时阻塞直到有空位；在已关闭 channel 上 panic（等待期间关闭会被唤醒并 panic）。`try_send(x) -> Bool`：非阻塞入队成功返回 `true`，有界满返回 `false`，closed 时与 send 相同 panic。`recv()` 阻塞直到有值或关闭（关闭且空 panic，已排队值先消费完）；`try_recv() -> Option<T>` 非阻塞；`len() -> Int` 当前队列长度；`close()` 幂等并唤醒所有等待者；`is_closed()`/`is_empty()`。
- 实现：原生后端使用 `clone(CLONE_SETTLS)` + `TPIDR_EL0` 线程身份、独立 1 MiB 线程栈、自旋锁 + FIFO 链表 + futex 事件字（无 lost wakeup）；`h_rt_alloc` 线程安全。线程栈（1 MiB mmap）不回收；Channel 节点等堆块由 GC 回收（worker 存活期间 GC 不触发，见 SPEC §11.1）。
- 当前无 async/await、select、任务取消/超时、结构化并发；通道元素按值克隆（元素类型支持 clone 回调）。详见 [docs/SPEC.md](docs/SPEC.md) 并发章节。

### 4.19 JSON、时间、进程与 TCP

```hydrogen
let j = json_parse("{\"name\":\"hydrogen\",\"tags\":[\"fast\",\"light\"]}")
match j {
    Result::Ok(v) => println("{}", v.to_pretty()),
    Result::Err(e) => println("error: {}", e),
}
```

- JSON：`Json` 值语义；解析支持 null/true/false/数字/字符串（含 `\uXXXX` 与代理对）/数组/对象，拒绝尾随字符、前导零、非法转义；序列化对象键按字典序（确定性输出），非有限浮点输出 `null`；浮点最短往返表示与 hex-float/下溢语义对齐参考；内建 `json_parse`/`json_stringify`/`json_stringify_pretty`、构造函数与访问器（`get`/`at`/`as_*`/`is_*`/`==`）。
- 时间/进程：`now_ms`/`monotonic_ms`/`sleep_ms`/`clock()`（首次调用为纪元、返回单调秒）；`exec(cmd, args)` 捕获子进程 stdout，退出码 0 返回 `Ok(stdout)`，否则 `Err("command failed with exit code N")`；`exec` 实现 PATH 搜索与 ENOEXEC `/bin/sh` 回退。
- TCP：`tcp_listen`/`tcp_accept`/`tcp_read`/`tcp_write`/`tcp_close`/`tcp_connect`。`tcp_connect(host, port)` 支持 IPv4 字面量、IPv6 字面量（`::1`、`[::1]`、完整/压缩形式）、`localhost` 候选（127.0.0.1/::1）、`/etc/hosts` A/AAAA 与 `/etc/resolv.conf` nameserver 的 UDP A/AAAA DNS 查询（CNAME/压缩指针/TC→TCP 重试/超时重试/多服务器回退；可用 `H_RESOLV_CONF`、`H_DNS_PORT` 注入测试）。错误文本：无法解析 `connect: cannot resolve host <host>`。
- `tcp_read(fd, maxBytes<=0)` 按 4096 字节读取（上限 1 MiB）；`tcp_listen` 当前仅 IPv4 绑定；无 TLS/DoT/DNS 缓存/search 域名；阻塞 IO。
- 示例：`examples/http_server.hydro`（`/`、`/health`、404，支持 `--once`）、`examples/http_client.hydro`、`examples/json_tool.hydro`。

### 4.20 自研原生后端支持范围（ARM64 与 x86-64 Linux 完整；x86-64 Windows W0–W5）

原生后端直接用 AArch64 机器码与 ELF64 输出可执行文件，不调用任何外部工具链；无 `extern` 的程序为静态自包含 ELF（不依赖 libc/libm），含 `extern` 的程序为动态链接 ELF（调用 C/C++ 库）。运行时由编译器发射的纯系统调用机器码模块构成。当前覆盖：

- **完整核心语言**：`Int`/`Float`/`Bool`/`String`/`Unit`/`Never`、`Array<T>`、`Map<K,V>`、`struct`、`enum`、`Option`/`Result`/`?`、闭包/函数值/字段函数、泛型单态化、trait 静态分派与默认方法、模块、常量（惰性初始化一次）、类型别名；全部控制流与模式匹配；`Array`/`String`/`Map`/`Int`/`Float`/`Bool` 方法；值语义；`print/println/eprintln/format`（字面量与动态格式串）、`str/int/float`、`abs/min/max/sqrt/floor/ceil/round/sin/cos/tan/log/exp/pow`、`filled_array`、`args`、`assert/panic/exit`；浮点 15 位有效数字打印/格式化、精确 `fmod`、NaN 比较、左到右求值顺序
- **并发**：`spawn`/`JoinHandle.join`；无界与有界 `Channel<T>`（`send`/`recv`/`try_recv`/`try_send`/`len`/`close`/`is_closed`/`is_empty`）；`TPIDR_EL0` 线程身份、worker panic 捕获/join 重抛、线程安全分配器
- **FFI**：动态 ELF、头文件原型解析/ABI 推断/校验、`--ffi-abi`/`[ffi.abi]`、`--link` 映射、DSO 符号校验/SONAME/RUNPATH、C/C++ 字符串转换与 C++ `extern "C"` 包装互操作；限制见 4.17
- **test 模式**：`hydrogen test`（默认原生）；每项测试在 worker 线程运行，失败/panic 捕获为 `FAILED: msg` 后继续，输出/退出码对齐规范
- **运行时内建**：JSON、`env/read_line/read_file/write_file`、时间、`exec`、DNS/IPv6/TCP、数学
- **性能优化**：标量/Array/Map 局部变量寄存器提升、整数快速路径、while/if 条件分支融合、循环倒置、范围 for 直接寄存器、计数求和 while 闭式归约（严格 2^64 回绕语义）、递归基例 shrink-wrap、frame-slot 溢出、Array<Bool> 位打包（1 bit/元素）、运行时字级复制、Int 数组 LSD 基数排序（6×11-bit）、push/alloc 快路径
- **限制（ARM64）**：FFI 主线程/C float/按值结构体/回调/数据符号/变参/C ABI >8 参数；数学极端参数非全面 bit-exact；运行时堆带保守标记-清除 GC（线程栈 1 MiB 与区域映射不回收；worker 存活期间/`raw_alloc`/自定义分配器下禁用 GC；见 SPEC §11.1 与 `docs/GC_DESIGN.md`）；TCP 无 TLS/DoT/缓存/超时取消且 listen 仅 IPv4；无 async/select；未自举
- **x86-64 Linux 目标（阶段三 e 完成，`--target=x86_64-linux`，全语言面）**：`src/x64.*` 直接生成静态 ET_EXEC ELF64（无 PT_INTERP、无 libc/libm）；`src/x64_runtime.*` 发射系统调用运行时（write/exit/panic/alloc/i64_to_str/str_*/arr_*、Float 格式化与位精确数学/FMA、Map/JSON、IO/时间/进程/环境、动态格式化、args、eprintln 等；OOM 走 `panic: out of memory`）；`src/x64_codegen.*` 已覆盖 Int/Float/Bool/String/Unit、控制流、函数（递归与 >6 整数 / >8 浮点栈参数）、`for` over 数组与字符串、String 索引与全部标准方法、数组（Int/Float/Bool/String 元素）字面量/索引/迭代/值语义深拷贝/相等与 contains/first/last/pop/clear/reverse/slice/insert/remove/sort/join、struct（字段读写/嵌套/相等/深拷贝/泛型数据）、enum、Option/Result（`?` 与基础方法 + map/and_then/map_err）、match（字面量/绑定/嵌套 payload/guard/or-pattern、Int 范围模式、结构体模式）、**闭包/lambda/函数值**（按值捕获、嵌套/返回、聚合深克隆、R10 环境指针 + RAX 间接调用）、**线程/Channel/TLS/test 模式**（clone/futex/FS-base TLS、JoinHandle panic 传播、无界/有界 Channel、x64 test 模式，见 §17）、**Array `map`/`filter`/`reduce`/`any`/`all`/`find`**、`const`、`args()`、Float/聚合格式化与动态格式串、`eprintln`、`if let`/`while let`（经 parser 脱糖复用 match/loop）、**泛型函数单态化/泛型 struct 与 enum 方法/泛型方法**、**trait 静态分派与默认方法/泛型 impl/多 trait**、**实例方法与静态方法**、**Map<K,V>**（字面量/索引/复合赋值/方法/格式化/相等/深克隆/泛型与闭包/const）、`print/println/format`、`assert/panic/exit` 与数学内建。**已支持**线程（`spawn`/`JoinHandle`/`join`、panic 传播与捕获）、`Channel`（无界/有界、阻塞/`try_send`/`try_recv`/关闭/长度）、TLS（FS base）、`test` 模式（`hydrogen test --target=x86_64-linux`）。**已支持** TCP/DNS/IPv6 网络（§18）、线程/Channel/TLS/test 模式（§17）、FFI/动态 ELF（§19）与 `Box<T>`/递归类型、`dyn Trait`、Int 范围/结构体模式（§20）。**已支持** 迭代器协议 `Iterator<T>`、关联类型/泛型 trait 方法（§21）、系统编程切片 unsafe/裸指针/volatile/布局/原子与同步原语（§22/§23）；x64 语言面完整：数组模式、`Set<T>`、系统编程切片/钩子、原子/同步原语、调用约定/`#[link_name]` 均已支持（无前置拒绝项；`Array.sort` 无用户比较器）。`tests/x64/run_x64_tests.py` **307 项通过**（ARM64 交叉 + qemu-x86_64-static；212 正向/panic + 1 unsupported + 14 FFI 检查 + 24 CLI/ELF）；真实 x86-64 主机可直接执行（WSL2 真实 x86-64 内核验证见第 6 节；裸机未实测）；详见 [docs/X64_BACKEND.md](docs/X64_BACKEND.md)
- **x86-64 Windows 目标（`--target=x86_64-windows`，PE32+）**：W0–W5 已接入（Win64 ABI/PE64 写出、kernel32 IO/args/env/文件/时间/exec、线程/TLS/Channel/JoinHandle/test 模式、Winsock2 TCP/DNS/IPv6、FFI DLL 动态加载、User32/GDI32/WinMM 图形音频与三示例无头 golden）；支持 `unsafe`/裸指针/volatile/`repr`/`addr_of`、`Box<T>`/`dyn Trait`/关联类型/泛型 trait 方法/迭代器/调用约定/`#[link_name]`。明确拒绝（构建期报 `x64 backend: ... not supported`）：数组模式、`Set<T>`、原子类型/内存序/屏障、同步原语（Mutex/RwLock/Condvar/Once）、系统钩子（`#[panic_handler]`/`#[global_allocator]`/`raw_alloc`/`raw_free`）。
- **示例**：`examples/` 全部 10 个示例均由原生后端运行（`make examples` 跳过需要交互的 HTTP server/client；`snake.hydro` 以 gfx 标志无头运行）；完整游戏示例（含音频/PNG 快照/脚本化检查点）见 `examples/games/`

## 5. 命令行

```text
hydrogen run [file.hydro] [--target auto|aarch64-linux|x86_64-linux|x86_64-windows] [-g|--debug] [--release] [--backend native] [--include hdr] [--link lib] [--ffi-abi n=k] [--message-format human|json] [-- program-args...]
hydrogen build [file.hydro] [-o output] [--target ...] [-g|--debug] [--release] [--backend native] [--include hdr] [--link lib] [--ffi-abi n=k] [--message-format human|json]
hydrogen check [file.hydro] [--target ...] [--message-format human|json]
hydrogen test [file.hydro|dir ...] [--target ...] [--release|--debug] [--backend native] [--include hdr] [--link lib] [--message-format human|json]
hydrogen new <name> [--template basic|cli|lib]
hydrogen init
hydrogen fmt [--check] [--quiet] [file.hydro|dir ...]
hydrogen doc [--format markdown|json] [--out FILE] [file.hydro|dir ...]
hydrogen explain [--list] [--json] <code|topic>
hydrogen tour [--list] [--lesson N] [--dir DIR] [--self-test]
hydrogen doctor
hydrogen mcp
hydrogen lsp
hydrogen version
hydrogen help
```

- **项目模式**：未给输入文件时，`run`/`build`/`check`/`test` 使用最近的 `hydrogen.toml`（向上查找），入口默认为 `src/main.hydro`；`build` 默认输出 `target/<package name>`；`test` 默认使用 `tests/test_blocks` 或 `tests`；依赖通过项目 `src/` 作为导入搜索路径。
- **`--target <t>`**：选择原生后端目标：`auto`/`host`（默认，Windows x86-64 宿主→`x86_64-windows`，Linux x86-64 宿主→`x86_64-linux`，ARM64 Linux 宿主→`aarch64-linux`）、`aarch64`/`arm64`/`aarch64-linux`、`x86_64`/`x86-64`/`x64`/`x86_64-linux`、`x86_64-windows`/`x86-64-windows`/`x64-windows`/`win64`；未知值报错。`check`/`fmt` 与目标无关。Windows 目标仍不支持原子/同步原语/`Set` 等构造（`H0802`/`x64 backend: ...`），详见 [docs/WINDOWS_BACKEND.md](docs/WINDOWS_BACKEND.md)。
- **`--backend`**：仅有原生后端；`--backend=native`/`--backend native` 为兼容参数（默认已是原生）。`--backend=cpp`、`--backend=auto`、`--emit-cpp` 会报错提示 C++ 后端已移除。`--release`/`--debug` 保留兼容为无操作（输出始终为优化的原生机器码）。
- **`--include <h>` / `--link <lib>` / `--ffi-abi name=kind`**：C/C++ FFI 配置（动态 ELF；头文件 ABI 推断/校验、DSO 校验/SONAME/RUNPATH；`--ffi-abi` 覆盖返回宽度，如 `atoi=s32`/`foo=u64`/`bar=cstr`）。
- **`run`**：编译并执行；`--` 之后的参数传给程序（`args()` 可见）。在 ARM64 主机上 `run --target=x86_64-linux` 需要 `HYDROGEN_QEMU` 指向 `qemu-x86_64-static`（否则报明确错误）；x86-64 主机直接执行；ARM64 主机上 `test --target=x86_64-linux` 同样需要 `HYDROGEN_QEMU`。在 Windows 宿主上默认目标为 `x86_64-windows`，`run`/`test` 直接通过 `CreateProcessW` 执行 PE 并返回其退出码；在 Linux/macOS 宿主上 `x86_64-windows` 产物只能 `build`，需复制到 Windows 运行/测试（Windows 宿主上交叉构建的 Linux ELF 同样只能 build，不能本机运行）。
- **`build`**：`-o` 指定输出；默认输出 `<input stem>` 或项目 `target/<name>`（Windows 目标自动加 `.exe`；显式 `-o` 原样使用，Windows 上请写 `.exe`）；直接写原生 ELF/PE，无需外部工具链；输出 `built <path>`。`-g`/`--debug` 为 `aarch64-linux` 静态 ELF 追加 DWARF v4 调试信息（`.symtab`/`.debug_info`/`.debug_line`，不改变机器码；支持 gdb 行号断点/单步/`disassemble /s`/回溯）；`--release` 仍为兼容无操作；x86-64 目标、动态 FFI ELF 与 test 模式暂不发射调试信息（详见 [docs/DEBUG.md](docs/DEBUG.md)）。
- **`check`**：只做词法/语法/类型与 FFI 前端校验（不生成机器码）。
- **`test`**：编译并运行测试块（原生 test 模式，每个 test 在 worker 线程执行）；支持目录递归查找 `.hydro` 文件。
- **`new <name>` / `init`**：创建项目骨架（`hydrogen.toml`、`src/main.hydro`、`tests/test_blocks/basic.hydro`）；`new --template cli|lib` 生成带参数解析/测试或可复用库+测试的模板项目（`basic` 为默认行为）。
- **`doc`**：扫描 `///` 文档注释与顶层/方法声明，生成 Markdown 或 JSON API 文档（`--out FILE` 写文件）；无路径时扫描当前项目/目录。
- **`explain`**：离线解释诊断码（如 `H0200`）或主题（`mutability`/`value-semantics`/`strings`/`memory`/`closures`/`match`/`option-result`/`testing`/`modules`/`ffi`/`gui`/`agent`）；`--list [--json]` 列出全部。
- **`tour`**：10 节交互式课程（写代码→回车检查；`s` 跳过、`q` 退出；`--self-test` 校验内置参考解）。
- **`doctor`**：检查宿主平台、默认目标、项目识别、PATH、gcc/qemu/git 可用性。
- **`mcp`**：在 stdin/stdout 上运行 newline-delimited JSON-RPC 的 MCP 服务器（`initialize`/`ping`/`tools/list`/`tools/call`/`resources/list`/`resources/read` 等）；工具封装 `check`/`build`/`run`/`test`/`fmt`/`explain`/`doc`/`doctor`，资源在从源码树运行时提供 `AGENTS.md`、`docs/llm/*`、`docs/SPEC.md` 等（可用 `HYDROGEN_HOME` 指定仓库根）。
- **`--message-format=json`**：诊断输出改为每条一行 JSON 到 stderr（字段 `severity/code/title/message/file/line/column/source/help`）；默认 `human`（`error: [Hxxxx] 消息` + caret + `= help:`）。详见 `docs/DIAGNOSTICS.md`。
- **`fmt`**：格式化 `.hydro` 文件（默认作用于当前项目/目录，跳过 `.hydrogen`、`target`、`.git`、`node_modules`）；`--check` 若有文件需要修改则以 1 退出；`--quiet` 减少输出。
- **`lsp`**：在 stdin/stdout 上运行 JSON-RPC 语言服务器（LSP 3.17 基础子集）：诊断、hover、definition、formatting、completion、documentSymbol、prepareRename/rename（函数内局部/参数作用域）。
- **`hydrogen.toml`**：

```toml
[package]
name = "app"
version = "0.1.0"
entry = "src/main.hydro"

[dependencies]
util = { path = "../util", version = "^0.3.0" }
gitlib = { git = "https://example.com/gitlib.git", rev = "main", version = "~0.4.0" }

[ffi]
includes = ["string.h", "math.h"]
libs = ["m"]

[ffi.abi]
atoi = "s32"
```

  - 版本约束：精确版本、`^x.y.z`、`~x.y.z`、`*`；不满足时构建失败。
  - git 依赖克隆到 `.hydrogen/deps/`；`hydrogen.lock` 记录 source/version/rev/commit，后续构建复用锁定的 commit；变更 `rev`/`source` 会重新解析。
  - 当前限制：无 registry/发布命令；git 依赖需要系统 `git`；依赖冲突仅做同名不同源/版本检查。
- **环境变量**：H 构建/运行不需要 `CXX`/`PATH` 中的外部工具链；编译器自身构建由 `make` 使用 C++20 编译器。`H_RESOLV_CONF`/`H_DNS_PORT` 可用于 DNS 测试注入；`HYDROGEN_QEMU` 供交叉目标 `run`/`test` 指定模拟器。
- 构建产物在 `.hydrogen/` 下（运行缓存、项目依赖缓存）；编译器不再生成 C++ 源码或运行时头文件；`build` 直接输出 ELF 二进制。

---

## 6. 构建与测试

```bash
make                # 构建 build/hydrogen（C++20）
make test           # 端到端测试（618 项）
python3 tests/release_check.py   # 发布门禁（19 步默认本地检查，含新工具/教程/Agent 评测/长运行安全/GC 及 games/Windows 结构/remote selftest；--full 23 步：追加 sanitizer/fuzz/x64-math/PE64）
make test-sanitize  # ASan/UBSan 检查（编译器前端 + 原生构建 + 原生程序管线）
python3 tests/x64/run_x64_tests.py   # x86-64 专项测试（qemu-x86_64-static；307 项）
python3 tests/x64_corpus_audit.py   # 跨目标审计 200 个语言用例（199 金标一致 / 1 明确不支持 / 0 崩溃）
make test-x64-math                  # x64 vs ARM64 数学位级差分（10,873 例）
python3 tests/games/run_game_tests.py   # 游戏库/示例确定性测试（38 项，~8s）
python3 tests/stability_smoke.py     # 稳定性对抗/压力冒烟（44 组）
python3 tests/tools_cli/run_tooling_tests.py      # 诊断码/JSON/explain/doc/doctor/tour/new 模板/MCP（46 项）
python3 tests/learn/check_learn_examples.py       # 教程示例编译运行比对（13 例）
python3 tests/agent_eval/run_agent_eval.py --reference  # Agent 评测任务参考解校验（25 题）
python3 tests/runtime_safety/run_safety_tests.py  # OOM/panic 干净失败 + 长运行分配内存有界
python3 tests/gc/run_gc_arm64.py / run_gc_x64.py  # GC 专项（ARM64 / x86-64 Linux+Windows）
# Windows 原生宿主（先按 docs/WINDOWS_HOST.md 构建 build/win/hydrogen.exe；需要 SSH 别名 win + Windows Python 3）：
python3 tests/windows/run_windows_host_tests.py --host win --hydrogen build/win/hydrogen.exe  # 62 项
# npm 双平台打包（Linux ARM64 + Windows x64；需要 node/npm 与两个已构建编译器）：
cd npm && npm pack        # 生成 xiaxia212-hydrogen-1.2.0.tgz；prepack 校验版本与双平台 prebuild
cd .. && python3 tests/npm/check_npm_package.py   # 打包/内容/离线安装自检（21 项；--no-install 仅打包校验）
python3 tests/selfhost/run_selfhost_diff.py  # 2.0 自举差分骨架（smoke 38 项 / --suite all 344 项）
python3 tests/selfhost/run_m0_checks.py     # 2.0 M0 入口：契约/版本/差分/可选 --with-npm
# Linux 离线安装：npm install -g --prefix /tmp/npmtest xiaxia212-hydrogen-1.2.0.tgz && /tmp/npmtest/bin/hydrogen version
# Windows 安装：npm install -g @xiaxia212/hydrogen（registry 1.2.0 已上线；或本地 tgz）→ hydrogen version/run/build/test
make test-pe64                      # Windows PE64 映像写入器自测（1082 C++/3802 Python 检查、10 夹具；含 CheckSum/版本资源/清单）
make fuzz           # 确定性 fuzz 冒烟（随机字节/token/示例变异 + 原生构建）
make examples       # 运行示例（跳过需要手工交互的 HTTP 服务/客户端）
make bench          # 基准测试（H 原生 / 手写 C++ 参考 / Go / Java / Python / Node.js）
make clean          # 清理 build/、.hydrogen/
```

测试套件结构（共 618 项，以 `python3 tests/run_tests.py` 输出为准；另有独立 x64 307 项）：

- `tests/run/`（91）：默认原生后端运行测试（`.out`/`.exit`/`.err` 期望；可带 `.args`、`.in`、`.flags`）
- `tests/test_blocks/`（1）：`hydrogen test` 测试块（原生 test 模式）
- `tests/compile_fail/`（110）：编译失败诊断（含 guard 类型/仅 guard 不穷尽/unreachable/or-pattern 绑定限制、if let/while let 类型与作用域规则、范围/结构体模式的非 Int/非字面量/反向范围、非结构体/未知/重复/缺失字段、非穷尽与 catch-all 后不可达等）（stderr 必须包含 `.err` 子串）
- `tests/cli/`（11）：version/help/build+run（默认原生静态 ELF）、`--emit-cpp` 已移除报错、check、no main、test 目录、args/stdin、缺失文件/import、项目 `new`/`init`/`run`/`build`/`test`/依赖/lockfile/版本不匹配/git 依赖
- `tests/native/`（19）：15 个原生运行测试 + `--backend=native` 自包含 ELF 验证（无 PATH/CXX）+ **默认后端无 PATH/CXX 自包含 ELF** + `--backend=cpp` 被拒绝 + >8 参数（`native/many_params_supported`）成功运行
- 原生运行测试（134）：全部 `tests/run/*.hydro` 由 `--backend=native` 运行并逐字节比对 golden 输出（含 threads/thread_panic/bounded channel/ffi_demo）
- 语义探针（51）：`tests/native_probes/*.hydro` 逐项比对 `.out/.exit/.err`（并发/线程 panic、JSON 最短浮点、parse_float hex、运行时 IO/clock、DNS/TCP 等）
- 原生 test 模式（3）：`native_test/test_blocks`、`native_test/directory`、`native_test/failure_capture`
- `tests/fmt/`（8）、`tests/http/`（4）、`tests/lsp/`（46）：格式化器/HTTP 示例/LSP（成员/模式/路径补全、嵌套符号、跨文件重命名、prepareRename 拒绝、畸形文档健壮性等；测试运行器 tests/lsp/run_lsp_tests.py + fixtures）
- `tests/x64_corpus_audit.py`（跨目标审计）：**200 个** `tests/run`+`native_probes`+`native` 用例以 `--target=x86_64-linux` 构建，**199 个成功且与 ARM64 golden 一致、1 个明确 `x64 backend:` 不支持（aapcs64 ABI 夹具）、0 崩溃/超时/其他诊断**；`tests/tools/x64_math_test.cpp` 将 x64/ARM64 数学运行时结果逐位比对（默认 10,873 例 0 不一致）
- `tests/x64/`（独立脚本 230）：x86-64 阶段三 e 正向/panic 夹具（212）、unsupported 负例（1）、14 项 FFI 检查与 CLI/ELF 检查（21）；构建时 `PATH=/nonexistent CXX=/nonexistent`，校验 ELF64 EM_X86_64/ET_EXEC/无 PT_INTERP/双 PT_LOAD，qemu 运行比对
- `tests/games/`（独立运行器 `python3 tests/games/run_game_tests.py`）：38 项——游戏库资源/编解码（PNG/BMP/WAV/字体）交叉核对、snake/tetris/pong 无头脚本化确定性像素哈希 golden、X11 编译与合成事件解码、无 DISPLAY 错误路径；`tests/run/game_*` 4 项已含在 618 项端到端测试中
- 语言特性新增：`match_guards` / `match_or_patterns` / `match_guard_panic`（guard 求值顺序/副作用/panic、模式绑定、嵌套 or-pattern、穷尽性）与 6 个 compile_fail；`match_range_patterns` / `match_struct_patterns`（范围/结构体模式、负数/开区间边界、嵌套枚举负载、or-pattern、guard/scrutinee 单次求值、if let/while let、字段 rest、泛型/空结构体、值语义与结构体相等、无通配符穷尽性）与 20 个 compile_fail；
- 正确性回归：`cond_shortcircuit`（`&&`/`||` 复合比较短路与副作用）、`cond_shortcircuit_panic`（应触发除零 panic）、`oom_filled`（数组容量溢出应 `panic: out of memory` exit 101）
- `tests/native_diff.py`：冻结 golden 的原生后端回归审计（不再构建 C++ 参考），生成 `tests/native_diff_report.md`
- `tests/tools/`：运行时模块独立自测（`rt_{str,float,map,io,json,math,net,thread,barr,sort,word}_test`、`ffi_prod_test`、`ffi_stage2_test`、`ffi_proto/`、`perf_probe/`）与 `x64_selftest`；测试专用参考辅助 `ref_ops.hpp` 不属于编译器/运行时
- `tests/run_tests.py` 统一测试入口；`tests/run_sanitizers.sh` ASan/UBSan；`tests/fuzz_smoke.py` fuzz

当前结果：**618 passed, 0 failed**（`python3 tests/run_tests.py`）；冻结 golden 回归审计 **403/403**；x64 专项 **307/307**；跨目标审计 200 用例（199 金标一致/1 明确不支持/0 崩溃）；`tests/run_sanitizers.sh`（含 x64 307/307）通过；`tests/x64_math_test` 逐位一致（默认 10,873 例）；`tests/x64_large_frame_diff` 20 例 0 差异；`tests/fuzz_smoke.py` 270 次+ 多轮 campaign 0 失败；运行时模块自测（rt_net 457 checks、rt_thread、rt_barr、rt_sort、rt_word、rt_str 857、rt_json、ffi_stage2 96、ffi_prod）通过。

**基准工具链**：`benchmarks/run_bench.py` 会探测 `go`、`java`/`javac`、`node`；也可通过 `GO`、`JAVA`、`JAVAC` 环境变量指定，或在 `~/toolchains/go/bin/go`、`~/toolchains/jdk-*/bin/` 下查找。

---

## 7. 目录结构

```text
hydrogen/
├── Makefile
├── README.md
├── npm/                  npm 包（@xiaxia212/hydrogen：启动器 + linux-arm64/win32-x64 预编译；绑定本仓库）
├── docs/
│   ├── SPEC.md          语言规范
│   ├── COMPILER.md      编译器架构与实现
│   ├── ROADMAP.md       路线图
│   ├── CHANGELOG.md     版本记录
│   ├── FFI_DESIGN.md    FFI 设计与实现记录
│   └── PERF_PLAN.md     性能分析/优化路线（历史基线 + 路线）
├── src/
│   ├── common.hpp/.cpp  通用工具与诊断
│   ├── lexer.hpp/.cpp   词法分析
│   ├── ast.hpp          AST 定义
│   ├── parser.hpp/.cpp  递归下降 + 优先级分层解析器
│   ├── types.hpp/.cpp   类型表示与类型替换
│   ├── sema.hpp/.cpp    名称解析、类型检查、模式穷尽性、trait 检查/默认方法
│   ├── manifest.hpp/.cpp 项目清单、依赖解析、lockfile、new/init
│   ├── fmt.hpp/.cpp     格式化器
│   ├── lsp.hpp/.cpp     LSP 服务器（JSON-RPC over stdio）
│   ├── hjson.hpp        编译器内部 JSON 值/解析（供 LSP 使用）
│   ├── arm64.hpp/.cpp   AArch64 机器码编码器 + 静态/动态 ELF64 生成器
│   ├── x64.hpp/.cpp     x86-64 机器码编码器 + ELF64 生成器（已接入 x64 MVP）
│   ├── x64_runtime.hpp/.cpp x86-64 纯系统调用核心运行时（MVP）
│   ├── x64_codegen.hpp/.cpp x86-64 AST→机器码代码生成（MVP 核心子集）
│   ├── native_runtime.hpp/.cpp 原生基础纯系统调用运行时
│   ├── native_rt_str.hpp/.cpp   原生字符串/数组/排序辅助运行时
│   ├── native_rt_float.hpp/.cpp 原生 Float 格式化运行时
│   ├── native_rt_map.hpp/.cpp   原生 Map 运行时
│   ├── native_rt_io.hpp/.cpp    原生 env/IO/时间/exec 运行时
│   ├── native_rt_json.hpp/.cpp  原生 JSON 运行时
│   ├── native_rt_math.hpp/.cpp  原生数学函数运行时
│   ├── native_rt_net.hpp/.cpp   原生 TCP/DNS/IPv6 运行时
│   ├── native_rt_thread.hpp/.cpp 原生线程/Channel/JoinHandle 运行时
│   ├── native_ffi.hpp/.cpp      原生 FFI 头文件解析/ABI/DSO 校验
│   ├── native_rt_ffi.hpp/.cpp   原生 FFI 字符串辅助
│   ├── native_codegen.hpp/.cpp  ARM64 原生后端代码生成（完整语言）
│   └── main.cpp         CLI 与驱动
├── examples/            示例程序（hello/fizzbuzz/fib/shapes/errors/word_count/json_tool/http_server/http_client + data.json）
├── benchmarks/          基准程序（.hydro/.cpp/.go/.java/.py/.js）、运行脚本、RESULTS.md、latest_results.json
└── tests/               端到端测试（run/compile_fail/cli/native/native_probes/native_diff/fmt/http/lsp/test_blocks/fuzz/sanitizer/tools/x64/stability_smoke）
```

说明：不再存在 C++ 代码生成器、生成 C++ 运行时头文件或 `runtime/`、`tools/embed_runtime.py`；`tests/tools/` 下的 C++ 文件只是运行时模块自测程序与编码器自测，不是 H 程序的后端或运行时。

---

## 8. 已知限制

- **平台/后端**：后端为自研原生后端。ARM64 Linux 完整实现（含 Int 范围/struct 模式、`Box<T>`/递归类型、`dyn Trait` 特征对象、迭代器协议、关联类型/泛型 trait 方法、同步原语 Mutex/RwLock/Condvar/Once 与游戏无头/音频库）；x86-64 Linux 为阶段三 e 完成（Map、IO/时间/进程/环境、JSON、线程/Channel/TLS/test 模式、TCP/DNS/IPv6、FFI/动态 ELF、`Box<T>`/`dyn Trait`、Int 范围/结构体模式、迭代器协议、关联类型/泛型 trait 方法均已完成：标量/聚合/枚举/Option/Result/match/guard/or-pattern、数组/字符串迭代与方法、闭包/函数值/高阶方法、泛型函数/泛型数据/方法、trait 派发与默认方法、实例/静态方法、Map<K,V>、Json、args/动态格式/Float 与聚合格式化/位精确数学/const + 307 项测试；语料 199/200 金标一致；无 `x64 backend:` 不支持项；数组模式、`Set<T>`、系统编程切片与钩子、同步原语、调用约定/`#[link_name]` 在 ARM64/x64 Linux 完成（Windows 目标：调用约定支持 `extern "C"`/Win64 ABI + `#[link_name]`，unsafe/裸指针/volatile/布局/repr 于 W5 启用；原子/同步原语/数组模式/`Set<T>`/系统钩子仍以清晰诊断拒绝）；ARM64 另有游戏无头/音频库；纯 H L1 标准库模块 regex/datetime/log/httpc 位于 `stdlib/`）；x86-64 Windows 为 W0–W5（PE64 生成、Win64 运行时 write/exit/alloc/entry、PE 元数据、共享 JSON/运行时；W1 args/stdin/env/文件/时间/exec、W2 线程/TLS/Channel/JoinHandle/worker panic 捕获/test 模式、W3 Winsock2 TCP/DNS/IPv6、W4 `extern "C"` FFI 动态加载 DLL、W5 User32/GDI32/WinMM 图形音频后端与三示例无头 golden 已实现；真实 Windows 上 `tests/windows` 768 项、`tests/x64` 173/173 可运行夹具、games 本地 38/Windows 51 通过；交互桌面人工验证 pending）；尚未自举。
- **原生后端（ARM64 / x86-64）**：数学极端参数/NaN payload 非全面 bit-exact（见 4.20/docs）；运行时堆带**保守标记-清除 GC + 大小类空闲链表**（1.2 阶段新增；不移动对象；见 SPEC §11.1 与 `docs/GC_DESIGN.md` / `docs/GC_DESIGN_X64.md`）；线程栈 1 MiB 与区域映射不回收（峰值 RSS 不回落）；worker 存活期间、`raw_alloc` 程序、自定义 `#[global_allocator]` 程序禁用 GC；保守扫描可能保留形似指针的垃圾；>16 MiB 大块 first-fit 不切分；区域表 1024 项；单个普通数组容量上限 2^28 元素、单次分配上限 4 GiB（超限 `panic: out of memory`，避免算术回绕）；未做边界检查消除、SSA/内联/循环优化等进阶优化；当前性能见 `benchmarks/RESULTS.md`。
- **类型系统**：`dyn Trait`、关联类型/泛型 trait 方法、`Box<T>` 递归类型（经堆间接）、`unsafe`/裸指针、同步原语、原子、系统钩子已支持；仍无 `impl Trait`、泛型 trait 参数/`where`/supertrait、关联类型默认值、运算符重载、宏/反射、async/await、用户自定义 `Iterator`/`IntoIterator` trait、内联汇编/naked、`no_std` freestanding。
- **闭包**：按值捕获，不能修改捕获变量；没有引用捕获。
- **泛型**：无显式类型实参语法；无 const 泛型；结构体/枚举类型参数不能带 trait 约束；`Map` 的泛型键需在实例化时是可哈希类型；泛型构造器（如 `Option::None`）需要类型上下文。
- **模式匹配**：支持嵌套模式/枚举负载/guard/or-pattern（or-pattern 内暂不支持绑定）、Int 范围模式（`lo..hi`/`lo..=hi`/`..hi`/`..=hi`/`lo..`，整数字面量边界、只匹配 Int、反向/空范围拒绝）、结构体模式（`Point { x, y: pattern, .. }`，简写/嵌套/rest/未知/重复/缺失字段诊断、类型别名/泛型/空结构体）与 `if let`/`while let`（复用同一模式语法，不支持 guard）；范围/结构体模式已参与穷尽性与不可达检查（Int 列区间划分、结构体列字段乘积；范围模式非 catch-all，字段全部不可反驳的结构体模式按 catch-all）；范围/结构体/数组模式已在 ARM64 与 x86-64 Linux 实现（x64 见 §24）；or-pattern 内仍不支持绑定。
- **迭代**：`for` 循环迭代数组/字符串时，循环体不能修改被迭代的根变量；需要修改时先复制（如 `arr.slice(0, arr.len())`）。
- **常量初始化**：常量首次使用时惰性初始化；直接循环依赖会报错，通过函数调用形成的初始化循环未检测。
- **字符串**：按 UTF-8 字节索引/切片；`split`/`slice` 以字节为单位；`chars()` 返回单字节字符串。
- **数值**：整数溢出回绕（无检查）；浮点到整数转换越界/非有限 panic；整数除零 panic；`fmod`/NaN 比较按规范。
- **打印**：Map 迭代顺序未指定（线性扫描哈希表）；字面量格式串 `{}` 数量编译期检查，变量格式串运行时检查；Json 对象序列化按键排序。
- **并发**：`spawn`/Channel 可用（无界与有界）；无 async/await、结构化并发、任务取消/select/超时；线程栈不回收（Channel 节点等堆块由 GC 回收，但 worker 存活期间 GC 不触发）；`JoinHandle` 析构分离未 join 线程；x86-64 Windows 目标支持 unsafe/裸指针/volatile/布局/repr（W5）、线程/TLS/Channel/JoinHandle/test 模式（W2）与 Winsock2 TCP（W3），仍拒绝同步原语/原子/数组模式/`Set<T>`/系统钩子；ARM64 与 x86-64 Linux 支持同步原语/原子/数组模式/`Set<T>`/系统钩子；Channel 在 Windows 使用 SRW+条件变量。
- **FFI**：仅 `extern "C"`/别名 ABI 的标量/字符串参数与返回（Int/Float/Bool/String/Unit）；无结构体/枚举按值、指针类型语法、回调/函数指针、数据符号、可变参数封装、ARM64 C ABI >8 参数（x64 支持 >6 整数/>8 浮点栈参数）、C++ 重载/模板解析；C `float` 不支持；头文件扫描为启发式（宏生成原型/复杂 typedef 可能跳过并回退内置表）；FFI 仅主线程；不运行 `__libc_start_main`/atexit/静态析构/flush；DSO 校验仅覆盖被调用符号，不解析符号版本。
- **TCP/HTTP**：明文 TCP；无 TLS/DoT/DNS 缓存/search 域名；`tcp_read` 单次返回当前可用字节；`tcp_listen` 仅 IPv4；阻塞 IO；HTTP 示例仅用于演示。
- **编译器稳定边界**：源码嵌套深度上限 256、语义递归深度上限 512、import 深度上限 256；泛型/helper 实例化总量上限 8192 且实例化类型深度上限 32（递归多态递归如 `fn f<T>(x:T){ f([x]) }` 在编译期报错而不是无限展开/挂起）；超限以诊断退出（不崩溃）；超长单行与超长 token 的诊断信息有界截断。
- **工具链**：格式化器保留原始换行结构（不自动重排长行）；LSP 支持成员/模式绑定/字段/变体/跨 import 顶层符号补全与局部 rename/prepareRename（46 项检查，见 [docs/LSP.md](docs/LSP.md)）
- **Windows 编译器宿主（hydrogen.exe）**：`activeCodePage=UTF-8` manifest 需 Windows 10 1903+（旧系统非 ASCII 路径/参数不保证）；npm 1.2.0 包同时含 linux-arm64 与 win32-x64 预编译，Linux x64/Windows ARM64 等组合会安装后在启动器报错（请从源码构建）；Windows 本机 MinGW 构建脚本未在本验证环境编译（交叉构建产物已在 Windows 11 实测）；git 依赖未在真机 Windows 专项验证；Windows 宿主上 Linux 目标 FFI 交叉构建不支持；Windows 上 `hydrogen run` 不替换进程（等待子进程并转发退出码，Ctrl-C 交互语义未专项测试）；详见 [docs/WINDOWS_HOST.md](docs/WINDOWS_HOST.md)。；无 code action、语义高亮、增量同步；调试：ARM64 静态 ELF 支持 `-g`/`--debug` DWARF v4 `.debug_info`/`.debug_line`/`.symtab`（gdb 断点/单步/回溯/`disassemble /s`，见 [docs/DEBUG.md](docs/DEBUG.md)），无变量/类型信息，x64/Windows 不发射；包管理无 registry/发布/offline vendor；无 macOS 支持。
- **稳定性**：编译器对嵌套/import/泛型实例化设上限并给出有界诊断，运行时错误以 panic 退出；证据见 [docs/STABILITY.md](docs/STABILITY.md)。用户程序无界递归可耗尽栈并以 SIGSEGV 终止（未做栈溢出信号处理）；运行时堆由保守标记-清除 GC 回收（长期分配循环内存有界；限制见 SPEC §11.1）。运行/编译器崩溃防护与已修复缺陷（条件短路、数组容量溢出、大帧长偏移、`Array<Never>` 字符串辅助空标签）详见 [docs/STABILITY.md](docs/STABILITY.md)。
- **性能承诺**：见第 3 节；当前相对手写 `-O3` C++ 仍有差距（尤其 fib/sieve），对 Go/Java 在 4 项官方基准中更快（见 [benchmarks/RESULTS.md](benchmarks/RESULTS.md)）；对 Python/Node 显著更快。不承诺对所有程序更快。
- **标准库**：`stdlib/` 提供纯 H L1 模块 `regex`/`datetime`/`log`/`httpc`（见 [docs/STDLIB.md](docs/STDLIB.md)）；仍无 TLS/加密/压缩/日志框架集成/正则 Unicode 类/lazy 量词/反向引用等；进程/文件/环境 API 较基础。

---

## 9. 文档

- [语言规范](docs/SPEC.md)
- [LSP 说明](docs/LSP.md)
- [调试信息（DWARF）说明](docs/DEBUG.md)
- [0.x → 1.0 迁移说明](docs/MIGRATION_0.x_to_1.0.md)
- [编译器架构与实现](docs/COMPILER.md)
- [路线图](docs/ROADMAP.md)
- [版本记录](docs/CHANGELOG.md)
- [1.1.0 发布说明（源文件扩展名 .hydro）](docs/RELEASE_NOTES_1.1.0.md)
- [2.0 规划（草案）](docs/2.0_PLAN.md)
- [2.0 规范增量（草案）](docs/SPEC_2.0_DELTA.md)
- [自举架构与实施计划](docs/SELF_HOST.md)
- [弃用与兼容清理清单](docs/DEPRECATIONS.md)
- [1.0.0 发布说明](docs/RELEASE_NOTES_1.0.0.md)
- [基准结果](benchmarks/RESULTS.md)
- [稳定性说明与验证结果](docs/STABILITY.md)
- [冻结 golden 回归审计报告](tests/native_diff_report.md)
- [x86-64 编码器说明与移植指南](tests/tools/x64_notes.md)
- [1.0 范围规划（能力对齐、系统编程语言能力、应用/游戏、里程碑）](docs/1.0_PLAN.md)
- [跨平台设计（Windows/图形音频后端）与 SSH→Windows 真机验证](docs/CROSS_PLATFORM.md)
- [Windows 原生编译器宿主（hydrogen.exe）](docs/WINDOWS_HOST.md)
- [Windows PE64 写入器设计](docs/PE64_DESIGN.md)
- 运行时模块说明与自测：`tests/tools/rt_{str,float,map,io,json,math,net}_test.cpp`、`x64_selftest.cpp`

---

## 10. 设计立场

Hydrogen 的目标不是“功能最多的语言”，而是：

1. **小**：核心语法和运行时保持小；能用标准库/内建函数解决的不放进语法。
2. **可预测**：AOT、无 JIT、不移动的保守标记-清除 GC（无引用计数、无隐藏线程；并发显式 `spawn`/`channel`）。
3. **安全默认**：不可变优先、无空指针、无未定义行为（在 H 语义层面）；错误用 `Option`/`Result` 表达。
4. **够快**：通过静态类型、值语义、无 GC、单一自研原生后端与持续性能优化，达到普通语言水平并对 Go/Java 具备竞争力；具体数字以 `benchmarks/RESULTS.md` 为准。
5. **自主可控**：后端完全自研，不依赖外部语言后端或工具链；自 0.5.0-dev 起已彻底移除 C++ 后端，ARM64 完整、x86-64 Linux 全语言面完整、Windows W0–W5 已真机验证（图形/音频交互桌面人工验证待确认、x86-64 裸机待测）。后续补齐 Windows 剩余运行时（Winsock/FFI DLL/图形音频）、L1 特性与标准库，并按 [docs/1.0_PLAN.md](docs/1.0_PLAN.md) 引入系统编程语言能力与应用/游戏能力（H 只是编程语言，不包含 OS/内核/UEFI 项目），探索自举。
6. **可验证**：每个语言特性都有端到端测试；性能用基准说话，不用营销数字；已知限制明确记录。

`benchmarks/RESULTS.md` 记录当前实测与解释：与手写 `-O3` C++ 参考互有胜负（sort 更快，sieve/fib 仍较慢），对 Go/Java 多数基准更快，对 Python/Node 显著更快；不接受脱离基准的“全面最快”宣传。
