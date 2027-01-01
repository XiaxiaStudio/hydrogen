# AGENTS.md — Hydrogen (H) 仓库工作指南

> 面向在本仓库工作的编码 Agent。简体中文。内容基于 2026-12-26 的 1.2 阶段一 + 阶段二（Windows 原生编译器宿主 `hydrogen.exe`）集成版实测（当前版本 `Hydrogen (H) 1.2.0`；npm 包 `@xiaxia212/hydrogen@1.2.0` 已发布，含 linux-arm64 与 win32-x64 预编译）；命令/示例均在 `/tmp` 用 `/tmp/lead-tree/build/hydrogen` 验证，验证记录见 §10。先读本文件与 [docs/llm/cheatsheet.md](docs/llm/cheatsheet.md)；遇到报错查 [docs/llm/errors.md](docs/llm/errors.md)。

## 1. H 是什么

Hydrogen（H）是一个静态类型、AOT 编译、值语义的通用编程语言；编译器用 C++20 从零实现，**唯一后端是自研原生后端**，直接生成 AArch64 或 x86-64 机器码与 ELF64/PE32+，不调用 C/C++ 编译器、汇编器或链接器。程序源文件扩展名 `.hydro`。

- 目标：`aarch64-linux`（完整）、`x86_64-linux`（全语言面）、`x86_64-windows`（PE64，W0–W5；有明确拒绝项）。无 macOS。
- 语言：值语义深拷贝、无引用/`null`/异常/宏/async、`Option`/`Result`+`?`、模式匹配、泛型、trait/`dyn Trait`、`Box<T>`、迭代器、`Set<T>`、闭包、FFI、`unsafe`/裸指针/原子/同步、线程/Channel。
- 运行时不使用 libc/libm（非 FFI 程序）；含 `extern "C"` 的程序生成动态链接 ELF。
- **运行时内存**：1.2 阶段一已落地**保守标记-清除 GC + 大小类空闲链表**（ARM64、x86-64 Linux、x86-64 Windows 运行时；设计见 `docs/GC_DESIGN.md`、`docs/GC_DESIGN_X64.md` 与 SPEC §11.1）：单线程正常程序不可达堆块会被回收并复用；**不回收**线程栈（1 MiB mmap）、区域映射、`raw_alloc` 块；worker 存活期间、`raw_alloc` 程序、自定义 `#[global_allocator]` 程序禁用 GC。仍无引用计数/移动/压缩/析构器。

仓库布局：

```text
Makefile            构建 build/hydrogen（C++20）；test/test-x64/test-pe64/fuzz/examples/bench 等目标
Makefile.win        Windows 原生宿主 hydrogen.exe 构建（Linux MinGW 交叉或 MSYS2；产物 build/win/hydrogen.exe）
build_windows.bat   Windows cmd 本机构建 hydrogen.exe（MinGW-w64 g++/windres）
resources/          hydrogen.exe.manifest（activeCodePage=UTF-8 + longPathAware）与 hydrogen.rc
src/                编译器：lexer/parser/types/sema/common、host.hpp（POSIX/Windows 宿主层）、manifest、fmt、lsp、
                    arm64/x64/native_codegen、native_runtime 与 native_rt_*、x64_runtime/x64_codegen/x64_win、
                    native_ffi、pe64、explain.hpp、docgen.hpp、mcp.hpp、native_gc.hpp/x64_gc.hpp 等
stdlib/             纯 H 标准库：regex/datetime/log/httpc + gfx/（Canvas、PNG/BMP/WAV、X11/ALSA/Win32 后端）
examples/           示例程序；examples/learn/ 为分级教程配套示例（13 个）
tests/              run/、test_blocks/、compile_fail/、cli/、native/、x64/、windows/（PE 结构/真机 + host_tests.py 原生宿主）、
                    games/、fmt/、lsp/、learn/、agent_eval/（25 题）、tools_cli/、runtime_safety/、gc/ 等
docs/               SPEC.md、STDLIB.md、GAME_DEV.md、DIAGNOSTICS.md、AGENT_EVAL.md、WINDOWS_HOST.md、learn/、llm/（本知识包）
npm/                npm 包 @xiaxia212/hydrogen（启动器 + linux-arm64/win32-x64 预编译）
selfhost/           2.0 MVP-0 自举种子：hsc.hydro（H 编写的低层子集自举编译器）+ sys.h（stage0 FFI 头）
```

**关键入口（改编译器时先看这里）**

- CLI/驱动：`src/main.cpp`（`run/build/check/test/fmt/doc/explain/doctor/tour/new/init/lsp/mcp/version/help`）。
- 前端：`src/lexer.cpp`/`src/parser.cpp`/`src/types.cpp`/`src/sema.cpp`；诊断分类与 `help` 文案：`src/common.cpp`（`classifyDiagnostic`）；`explain` 文本：`src/explain.hpp`；`doc`：`src/docgen.hpp`；MCP：`src/mcp.hpp`。
- 后端：ARM64 `src/arm64.cpp` + `src/native_codegen.cpp` + `src/native_runtime.cpp`/`src/native_rt_*.cpp`；x86-64 `src/x64.cpp`/`src/x64_codegen.cpp`/`src/x64_runtime.cpp`/`src/x64_win.cpp`/`src/pe64.cpp`；GC：`src/native_gc.hpp`/`src/x64_gc.hpp`（进行中）。格式：`src/fmt.cpp`；项目：`src/manifest.cpp`；LSP：`src/lsp.cpp`。
- 测试夹具：`tests/run/*.hydro` 配 `.out`/`.exit`/`.err`/`.args`/`.in`/`.flags`；`tests/compile_fail/*.hydro` 配 `.err` 子串；`tests/x64/` 同理并校验 ELF/PE；`tests/windows/` 校验 PE 结构和可选真机；`tests/games/` 校验无头像素/音频 golden。

## 2. 构建（共享工作树优先用独立 BUILD_DIR）

```bash
make -j4                              # 生成 build/hydrogen（会覆盖现有二进制）
make -j4 BUILD_DIR=/tmp/hbuild        # 不改 build/；生成 /tmp/hbuild/hydrogen（已验证）
/tmp/hbuild/hydrogen version          # Hydrogen (H) 1.2.0
# Windows 原生编译器宿主（需要 MinGW-w64 工具链；详见 docs/WINDOWS_HOST.md）：
make -f Makefile.win -j4 CXX=x86_64-w64-mingw32-g++ WINDRES=x86_64-w64-mingw32-windres  # → build/win/hydrogen.exe
python3 tests/windows/run_windows_host_tests.py --host win --hydrogen build/win/hydrogen.exe  # 真机 62 项
```

- 构建**编译器**需要 C++20 编译器（`g++`）；构建/运行 **H 程序**不需要 g++（只有 FFI 头文件解析等场景可选需要）。
- Windows 宿主构建另见 [docs/WINDOWS_HOST.md](docs/WINDOWS_HOST.md)：Linux 交叉用 `Makefile.win`（上面命令），Windows 本机 MSYS2 用 `make -f Makefile.win`，普通 cmd 用 `build_windows.bat`；产物 `build/win/hydrogen.exe`（已被 gitignore）。
- 共享工作树里其他 Agent 可能正在改 `src/` 或依赖 `build/hydrogen`：**不要 `make clean`、不要覆盖 `build/hydrogen`、不要删 `.hydrogen/`**，除非任务明确要求；优先 `BUILD_DIR=/tmp/...` 或使用任务指定的集成版二进制（如本次的 `/tmp/lead-tree/build/hydrogen`）。
- `make test` 等目标默认使用 `build/hydrogen`；要换二进制用 `HYDROGEN_BIN=/path/to/hydrogen python3 tests/...`（支持情况见 §3）。
- 构建产物 `build/`、`.hydrogen/`、`target/`、`npm/prebuilds/`、`npm/*.tgz` 均已 gitignore，**不要提交**。

## 3. 测试与验证命令

| 命令 | 作用 / 环境 / 备注 |
|---|---|
| `python3 tests/run_tests.py` | 主端到端套件（run/compile_fail/cli/native/fmt/lsp/工具等，当前 618 项）。支持 `HYDROGEN_BIN`。最终集成版实测：**618 passed / 0 failed**。 |
| `python3 tests/tools_cli/run_tooling_tests.py` | 1.5 工具链：诊断码/JSON/`explain`/`doc`/`doctor`/`tour`/`new --template`/`mcp`；支持 `HYDROGEN_BIN`。实测 46 passed。 |
| `python3 tests/agent_eval/run_agent_eval.py --reference` | 25 个 Agent 评测任务参考解；支持 `HYDROGEN_BIN` 或 `--compiler`；另有 `--list`、`--task ID`、`--solution-dir DIR`、`--json`、`--keep-work`。实测 25 passed（约 0.8 s）。 |
| `python3 tests/learn/check_learn_examples.py` | 校验 `examples/learn/*.hydro` 与 `.out`；支持 `HYDROGEN_BIN`；选项 `--skip-ffi`、`--only NAME`、`--timeout N`。实测 13 passed。 |
| `python3 tests/selfhost/run_selfhost_diff.py [--candidate PATH] [--suite smoke|all]` | **2.0 自举差分骨架**：参考（C++ 版）与候选（未来 H 版）在 `check --message-format=json`（全部可前端检查夹具）及 `build -o`+运行（纯语言金标）上做逐字节/退出码差分；支持 `--filter`/`--skip-run`/`--json`。实测 `--suite all` **344 passed**（check 330 + run 14）、`smoke` 38 passed；参考==候选自洽通过，注入差异（伪候选）可被检出。 |
| `python3 tests/selfhost/run_m0_checks.py [--with-npm]` | **2.0 M0 检查入口**（契约文档/版本/差分 `--suite all`/可选 npm 双平台自检）：实测 **11 passed / 0 failed**（含 `--with-npm` 时嵌套 npm 21/21、差分 344/344）。 |
| `python3 tests/selfhost/run_lexer_checks.py [--skip-corpus] [--filter TEXT] [--keep-work]` | **2.0 M1 H 词法差分检查**：stage0 构建 `selfhost/src/lexer_dump.hydro` + g++ 编译 C++ oracle（`tests/selfhost/token_dump.cpp` + `src/lexer.cpp`）；对比 853 个 `.hydro` 语料与 20 个合成边界用例的规范 token 流。实测 **21 passed / 0 failed**（853/853 + 20/20 逐字节一致）。 |
| `python3 tests/selfhost/run_diag_checks.py [--keep-work]` | **2.0 M1 H 诊断 JSON 差分**：构建 `selfhost/src/diag_dump.hydro` + g++ 编译 C++ oracle（`tests/selfhost/diag_dump.cpp` + `src/common.cpp`）；对比 375 条消息（精选/compile_fail 错误子串/控制字节/NUL/Unicode 源行）的 JSON 诊断字节流。实测 **1 passed / 0 failed（375 条全部一致）**。 |
| `python3 tests/selfhost/run_parser_checks.py [--skip-corpus] [--filter TEXT] [--keep-work]` | **2.0 M1 H 解析器差分**：构建 `selfhost/src/parse_dump.hydro` + g++ 编译 C++ parse-only oracle（`tests/selfhost/parse_only.cpp` + `src/lexer.cpp` + `src/parser.cpp`）；对比 28 个合成有效/错误语法与 978 个 `.hydro` 语料的 `OK`/`ERR<TAB>line<TAB>col<TAB>msg` 输出。实测 **4 passed / 0 failed（28/28 + 978/978 逐字节一致）**；另有 `hydrogen test selfhost/src/parse_dump.hydro` AST 自测 1/1。 |
| `python3 tests/selfhost/run_ast_checks.py [--skip-corpus] [--filter TEXT] [--keep-work]` | **2.0 M1 AST 结构差分**：构建 `selfhost/src/ast_dump.hydro` + g++ 编译 C++ AST dump oracle（`tests/selfhost/ast_dump.cpp` + `src/lexer.cpp` + `src/parser.cpp`）；逐字节对比全部语法 AST 结构（声明/类型/模式/表达式/语句/属性/loc/字面量）与错误输出。实测 **4 passed / 0 failed（82/82 合成 + 978/978 语料 dump 逐字节一致）**；注入漂移可检出并定位源码行。 |
| `python3 tests/selfhost/run_fuzz_checks.py [--count 300] [--seed 1] [--keep-work]` | **2.0 M1 parser 变异 fuzz**：确定性变异语料（截断/删除/字节与 token 插入替换/行复制交换），对比 H `parse_dump` 与 C++ parse-only oracle 的 `OK`/`ERR` 输出。实测 **1000 passed / 0 failed（seed=1）**。 |
| `python3 tests/selfhost/run_check_checks.py [--full-corpus] [--filter TEXT] [--keep-work]` | **2.0 M1 H sema/check JSON 差分**：构建 `selfhost/src/check_dump.hydro` 后运行 `run_selfhost_diff.py --skip-run --suite all`；`--full-corpus` 额外对比 tests/examples/stdlib/selfhost 全部 `.hydro`。实测 **330/330** 官方夹具 + **978/978** 全语料 check JSON rc/stdout/stderr 逐字节一致（新增 hc 夹具/helper 后）。 |
| `python3 tests/selfhost/run_hc_checks.py [--compiler PATH] [--filter TEXT] [--keep-work]` | **2.0 M2 自举编译器检查**：构建 `selfhost/src/hc.hydro`（H 编译器）并对比 C++ 参考编译/运行 98 个 `tests/selfhost/hc/` 根夹具（含多文件 import/GC/I/O helpers）+ 2 个真实 examples（基础/控制流/String/Float/通用与嵌套 Array/内建方法/match/Option/Result/`?`/struct/enum/const/import/unsafe 裸指针/args/env/read_file/write_file/exec/filled_array/GC/>8 参数/Array.sort）；严格 ELF64 头/PT_LOAD/入口校验。实测 **529 passed / 0 failed**；`hc` 已完成 stage1==stage2==stage3 自编译（1,861,439 B，sha256 `4bb169a0…`），并可由 hc 编译完整 H 前端 `check_dump.hydro`（stage0/stage1 产物同一 `a375fb1a…`，330/330 + 978/978 check JSON 一致）。 |
| `python3 tests/selfhost/run_hsc_checks.py [--compiler PATH] [--keep-work]` | **2.0 MVP-0 自举最小闭环检查**（仅 Linux aarch64，其他宿主 SKIP 退出 0）：`selfhost/hsc.hydro` 经 stage0 `hydrogen build --include selfhost/sys.h` 构建 stage1，stage1→stage2→stage3 自编译且 stage2==stage3；`tests/selfhost/hsc/*.hydro` 四夹具三阶段产物一致并与参考 stdout/退出码一致。实测 **39 passed / 0 failed**（stage2=stage3=41536 字节，md5 `8bd5a9740553e82de9ad786f715a55c2`）。 |
| `python3 tests/npm/check_npm_package.py` | npm 双平台包自检（1.2.0；需 `node`/`npm` 与已构建的 `build/hydrogen`、`build/win/hydrogen.exe`）：校验 `src/main.cpp`/`package.json` 版本、`npm pack` 产物含 linux-arm64 ELF + win32-x64 PE（版本字符串）、离线 `npm install -g --prefix` 后启动器 version/run（中文参数）/退出码 7/build/check；实测 **21 passed / 0 failed**；`--no-install` 仅打包校验。 |
| `python3 tests/windows/run_windows_host_tests.py --host win --hydrogen build/win/hydrogen.exe` | **Windows 原生编译器宿主**测试（1.2 阶段二）：把 `hydrogen.exe` 与自包含的 `tests/windows/host_tests.py` 上传到 Windows 真机运行；验证 run/build/test/CLI/Unicode/FFI/MCP/LSP 等，实测 **62 passed / 0 failed**；可选 `--local`（Windows 上直接跑）、`--list`。需要 `ssh`/`scp` 与 Windows Python 3。 |
| `python3 tests/windows/run_windows_tests.py` | Windows PE64 本地结构测试 + 可选真机。集成版实测 `--host win --remote-dir F:/H/hydrogen-remote`：**768 passed / 0 failed**（含 `VirtualFree` 导入、新 `h_entry` 序言期望、W5 gfx 硬件探测与真机运行）；`--host win`（或 `HYDROGEN_SSH_HOST`）经 SSH 在真实 Windows 上跑夹具，需要 `ssh`/`scp` 与 `g++`（PE 单测）；`--filter REGEX`、`--no-local`、`--remote-dir DIR`。 |
| `python3 tests/games/run_game_tests.py` | 游戏/gfx/音频/资源/示例无头 golden（实测 38 passed，约 9 s）。**脚本固定用 `build/hydrogen`，不支持 `HYDROGEN_BIN`**。X11/ALSA 检查可用 `HGFX_SKIP_X11=1`/`HGFX_SKIP_ALSA=1` 跳过；`--windows-host HOST` 追加真机 headless golden。 |
| `python3 tests/x64/run_x64_tests.py [--qemu PATH]` | x86-64 Linux 专项（307 项）：编译/ELF 检查 + qemu 运行 + FFI/Windows 构建检查。**ARM64 主机需要 `qemu-x86_64-static`**（`QEMU_X86_64`、`--qemu` 或 PATH；缺失则退出 2）。本机使用 `/tmp/x64tools/qstatic/usr/bin/qemu-x86_64` 实测 **307 passed / 0 failed**（`x64/tcp_bulk.hydro` 端口由 39320 改为 39325，避开宿主 node 进程占用 39320）。部分 DNS 夹具用 loopback，受限环境可 `unshare -rn`。支持 `HYDROGEN_BIN`。 |
| `python3 tests/release_check.py [--full]` | 发布门禁：19 个默认本地步骤（含 build/fmt-check/run-tests/x64/games/windows 结构/tooling-cli/learn-examples/agent-eval-reference/runtime-safety/gc-arm64/gc-x64 等），`--full` 追加 sanitizers/fuzz/x64-math/pe64（共 23 步）。使用 `build/hydrogen` 并写 `tests/release_check_report.md`；`--list` 可只看步骤，`--skip-build` 跳过 make，`--remote-host HOST` 追加远程。 |
| `python3 tests/runtime_safety/run_safety_tests.py` | 长运行/OOM/GC 安全（支持 `HYDROGEN_BIN`）：OOM/panic 干净失败 + 垃圾循环/存活集/Box 链/Map-Set churn/线程后 GC/GUI bench 内存有界。GC 落地后 ARM64 实测 12 passed / 0 failed（RSS 峰值 8–45 MiB）。 |
| `make test` / `make test-x64` / `make test-x64-math` / `make test-pe64` / `make fuzz` / `make examples` / `make bench` / `make test-sanitize` | Makefile 封装；多数使用 `build/hydrogen`。`make test-x64` 同样需要 qemu（或 x86-64 主机）。 |

- 支持 `HYDROGEN_BIN` 的脚本：`run_tests.py`、`tools_cli/run_tooling_tests.py`、`agent_eval/run_agent_eval.py`（或 `--compiler`）、`learn/check_learn_examples.py`、`x64/run_x64_tests.py`、`windows/run_windows_tests.py`、`runtime_safety/run_safety_tests.py`、`gc/run_gc_arm64.py`（`HYDROGEN_BIN`/`--compiler`）、`gc/run_gc_x64.py`（`--compiler` 或 `HYDROGEN_BIN`）。不支持的：`games/run_game_tests.py`、`release_check.py`、`native_diff.py`（固定 `build/hydrogen`）。
- 提交前至少：与改动相关的测试 + `hydrogen fmt --check <你改的 .hydro 文件/目录>`。全仓 `fmt --check` 已干净（`tests/gc` 等新 .hydro 已格式化）；不要为了让全仓检查通过去格式化不属于你任务的无关文件。
- `hydrogen build/check/run/test` 帮助：`hydrogen help` 是总览；`fmt/doc/explain/tour/doctor --help` 可用，但 `run/build/check/test/new --help` 会报 `unknown ... option`（exit 2）。

**环境变量速查**

- `HYDROGEN_BIN=/path/to/hydrogen`：覆盖支持脚本的编译器（见上）；`agent_eval` 也可用 `--compiler PATH`。
- `HYDROGEN_QEMU=/path/qemu-x86_64-static`：ARM64 主机上 `run`/`test --target=x86_64-linux` 必需；测试脚本用 `QEMU_X86_64` 或 `--qemu PATH`。
- `HYDROGEN_SSH_HOST=win`：`tests/windows/run_windows_tests.py` 的 `--host` 默认值；`tests/games/run_game_tests.py --windows-host` 用于真机游戏 golden。
- `HYDROGEN_HOME=/path/to/repo`：Windows/任意位置的 `hydrogen mcp` 用它定位文档仓库根（默认从 `hydrogen.exe` 所在目录向上找 `docs/SPEC.md` 与 `src/main.cpp`）。
- `HGFX_SKIP_X11=1` / `HGFX_SKIP_ALSA=1`：无 libX11/libasound 时跳过 games 的对应检查。
- `H_RESOLV_CONF` / `H_DNS_PORT`：x64 DNS 夹具的 mock resolver 注入（见 README §5）；`HYDROGEN_TEST_ENV=yes` 由测试运行器设置，一般无需手工指定。

## 4. 语言速览（细节见 docs/llm/cheatsheet.md 与 docs/SPEC.md）

- 入口 `fn main()`（无参，返回 `Unit` 或 `Int`）；顶层只能放声明（`fn/struct/enum/impl/trait/const/type/import/extern/test`）。语句用换行或 `;` 结束；`return expr` 须同行。
- 类型：`Int`(64 位)、`Float`(f64)、`Bool`、`String`(UTF-8 字节)、`Unit`、`Never`、`Array<T>`、`Map<K,V>`、`Set<T>`、`Option<T>`、`Result<T,E>`、`Json`、`Channel<T>`、`JoinHandle`、`Mutex<T>`/`RwLock`/`Condvar`/`Once`、`Atomic*`、`Box<T>`、`dyn Trait`、函数类型、裸指针。
- 声明：`let` 只读 / `var` 可写；`const`（惰性一次）；`type` 别名（非泛型）；`struct`/`enum`（变体可带负载）；`trait`/`impl`（默认方法、`dyn Trait`、关联类型、泛型方法）；`test "name" { ... }`；`extern "C" fn ...;`。
- 控制流：`if`/`else`、`while`、`loop`、`for`（Int 范围、Array、String 字节、Iterator）、`match`（必须穷尽；守卫、or-pattern、Int 范围、结构体、数组模式）、`if let`/`while let`；`if`/`match`/块是表达式。
- 函数/方法：`fn f(a: Int) -> Int { ... }`；方法首参 `self`（值语义、只读）；静态方法 `Type::name()`；无重载。闭包 `|x: Int| x + 1` 按值捕获、捕获只读；独立闭包需参数类型，高阶方法中可推断。
- 错误处理：`Option`/`Result` + `?`（返回类型须匹配）；`panic(msg)`（1 参）→ stderr `panic: msg`、退出 101；`assert(cond[, msg])`；`exit(n)`；没有异常。
- 值语义：赋值/传参/返回/捕获都深拷贝（Array/Map/Set/String/struct/enum/Box）；显式共享可变状态用 `Mutex`/`Atomic*`/`Channel`/裸指针。
- 模块/项目：`import "lib.hydro"` 相对当前文件，顶层声明合并为扁平命名空间（无别名/命名空间）；`hydrogen.toml` 项目模式（无参数 `run/build/check/test`，入口 `src/main.hydro`，输出 `target/<name>`）；`hydrogen new <name> --template basic|cli|lib`、`hydrogen init`。
- 工具：`hydrogen fmt [--check]`；`hydrogen doc [--format markdown|json] [--out FILE]` 从 `///`/`//!` 生成文档；`hydrogen explain <code|topic>`；`hydrogen doctor`；`hydrogen tour [--list|--lesson N|--self-test]`；`hydrogen lsp`；`hydrogen mcp`。

## 5. 常见坑 Top 15（逐条实测）

1. **`let` 只读 / `var` 可写；参数、`self`、模式绑定只读**。`let x = 1; x = 2;` → `[H0303] cannot mutate assignment target: 'x' is immutable`。函数参数、`if let` 绑定同理；`impl P { fn set(self) { self.x = 1; } }` → `'self' is immutable`，且**没有 `var self`**（`expected parameter name, found 'var'`）。方法要“修改”就返回新值，或用 `Mutex`/`Atomic*` 等共享句柄。
2. **无隐式数值转换**。`let x: Int = "hi"`/`1.5` 报 H0200；用 `f.to_int()`（向零截断）、`i.to_float()`、`str(x)`、`int(s)`/`float(s)`（解析失败 panic）、`s.parse_int()`（返回 `Option`）。**`String` 没有 `.to_int()`**（H0301）；`panic` 只收 1 个参数，`format`/`println` 才支持 `{}`。
3. **`String` 按 UTF-8 字节**：`"héllo".len() == 6`；`s[i]` 返回单字节 `String`（`.len()==1`）；`slice`/`split`/`chars()` 都按字节（`chars()` 得到 6 项，不是 5 个码点）。不要按字符切非 ASCII 文本。
4. **`for` 循环不能修改被迭代的根数组**：`var a = [1,2,3]; for x in a { a.push(x); }` → `[H0403] cannot mutate receiver of mutating method 'push': 'a' is being iterated over by an active for loop`。先 `let copy = a.slice(0, a.len());` 再迭代，或 `for x in a.iter()`（快照）。`for x in set`/`for x in map` 不支持，用 `values()`/`iter()`。
5. **闭包按值捕获、捕获变量只读**：`let f = || { x = 2; };` → H0303。闭包内自己的 `var` 可改；独立闭包参数要写类型（`let f = |x: Int| x * 2`），传给 `.map(|x| x*2)` 这类已知函数类型时可推断。
6. **值语义深拷贝**：`let b = a; a.push(4);` 后 `b` 不变；Map/Set/String/结构体/枚举同理。**共享可变状态用 `Mutex`/`RwLock`/`Atomic*`/`Channel`**（复制句柄共享底层单元，不深拷贝）；裸指针是显式 unsafe 别名。不要用“引用”思维写 H。
7. **整数溢出回绕**（`9223372036854775807 + 1` 得 `-9223372036854775808`）；`Int / 0`、`% 0`、越界、`unwrap` 失败、移位量不在 0..63 都 panic（退出 101）。**负除法/取模向零截断**：`-7/2 == -3`、`-7%2 == -1`、`7%-2 == 1`；`Float / 0.0` 得 `inf`/`nan`；`f.to_int()` 越界 panic。
8. **`match` 必须穷尽；分支是表达式**（`pat => expr,` 或块；块/最后分支可省逗号）；支持守卫 `pat if cond =>`、or-pattern（内部不能绑定）、Int 范围 `1..=9`、结构体模式、数组模式；`if let`/`while let` 用同一套模式语法。`?` 只用于返回 Option/Result 的函数；`match` 漏分支报 H0400，模式类型不符报 H0402。`format` 只支持 `{}` 与 `{{`/`}}`，**没有 `{:?}`/`{:.2f}`**。
9. **测试块**：`test "name" { assert(...) }`，`hydrogen test file.hydro|dir` 跑；不需要 `main`；`run/build` 忽略 test 块。失败行 `test name ... FAILED: msg` 在 stderr，汇总在 stdout，退出码 1。`assert` 默认消息 `assertion failed`，自定义消息原样成为 panic 文本。
10. **`import` 相对当前文件**、顶层扁平命名空间（无命名空间/别名，同名冲突报错，重复导入去重）；`hydrogen.toml` 项目模式；**`args()[0]` 是编译器缓存的生成二进制路径**（如 `.hydrogen/run/<name>_<hash>/<name>`），不是源码路径、内容不稳定，程序参数从 `args()[1]` 开始（`run -- args...`）。做确定性输出时不要打印 `args()[0]`；`hydrogen test` 项目模式默认输出绝对路径，Golden 比对时显式传相对路径。
11. **FFI**：`extern "C" fn strlen(s: String) -> Int;`；**必须至少一个 `--include <h>` 或 `hydrogen.toml` 的 `[ffi] includes`**，即使调用 `strlen`/`sin` 这类内建表函数（否则 build/run 报 `extern function '...' requires at least one header`，当前归 H0600；`check` 不检查）。`--link <lib>`/`[ffi] libs` 映射动态库；`#[link_name = "c_symbol"]` 改 C 符号；H 侧仅 `Int/Float/Bool/String`（返回还可 `Unit`）；不支持 C `float`、按值结构体/枚举、回调、数据符号、变参封装；仅主线程；含 `extern` 的程序为动态 ELF。
12. **unsafe/裸指针**：`addr_of`/`addr_of_mut`、`0 as *const T`、整数/指针 `as` 得到裸指针；解引用 `*p`、指针算术、`read/write/read_volatile/write_volatile`、调用 `unsafe fn`、`raw_alloc`/`raw_free` 必须在 `unsafe {}` 或 `unsafe fn` 中（否则 H0700）。没有 `&x`/引用；无空指针/边界/对齐/生命周期检查（UB 自负）。`*mut Bool` 是 1 字节视图，`(*p).to_int()` 返回原始字节值（如 `100`），不是归一化 0/1。`raw_alloc`/`raw_free` 仅 ARM64/x64 Linux，Windows 拒绝系统钩子。
13. **内存/GC（1.2 阶段一）**：ARM64 与 x86-64 Linux/Windows 运行时已带**保守标记-清除 GC + 大小类空闲链表**（SPEC §11.1、`docs/GC_DESIGN.md`、`docs/GC_DESIGN_X64.md`）：`Box`、`Set`、Iterator 状态、闭包、`dyn Trait` 对象、同步/原子单元、Channel 节点都是普通堆块，不可达后可被回收（不移动对象）。**不回收**：线程栈（1 MiB mmap）、区域映射（峰值 RSS 不回落）、`raw_alloc` 块、GC 元数据。**GC 不启用**：有 worker 线程存活（全部 join 后恢复）、调用过 `raw_alloc`（sticky）、安装 `#[global_allocator]`、手写 `_start` 测试。保守扫描可能保留形似指针的垃圾；长运行仍建议避免无谓分配（`examples/gui_demo.hydro` 的常驻缓冲 + 裸指针设计是范例）；不要把 `raw_free` 当通用内存管理方案。
14. **平台/目标限制**：默认目标=宿主（ARM64 主机→`aarch64-linux`）；`--target=x86_64-linux` 可交叉 build，但本机 `run/test` 需 `HYDROGEN_QEMU=qemu-x86_64-static`（否则 `hydrogen: cannot run an x86_64-linux binary on this aarch64 host...`）；`--target=x86_64-windows` 只能 build，不能在 Linux run（需真机/`tests/tools/remote_run.py`）。**Windows 拒绝**：`Set<T>`、数组模式、原子/`Ordering`/`fence`、`Mutex`/`RwLock`/`Condvar`/`Once`、系统钩子（`#[panic_handler]`/`#[global_allocator]`/`raw_alloc`/`raw_free`）；**支持**：核心语言、IO、`unsafe`/裸指针/volatile/layout/`repr`、线程/Channel/test mode、TCP/DNS/IPv6、`extern "C"` FFI。`check` 与目标无关（可能返回 `ok:`），目标拒绝在 **build** 时才出现；目标拒绝报 `[H0802] x64 backend: ... not supported`（FFI 缺 header 归 H0600）。`-g` 仅 aarch64-linux 静态 ELF 发 DWARF；`--release` 无操作；`--emit-cpp`/`--backend=cpp|auto` 已移除。
15. **格式化与文档勘误**：`hydrogen fmt` 是标准风格（保留换行结构，不自动重排长行）；提交前 `hydrogen fmt --check <你的文件>`。README 的已知坑（实测）：§4.1 的 Unicode 转义应为 `\u{...}`（不是 `\uXXXX`），并支持 `\xHH` 与 `\'`；`0x`/`0b`/`0o` 与 `_` 分隔只在 SPEC §1；`panic` 只收 1 参；格式串无说明符；`Set<T>`/迭代器方法在 README §2 有概述但 §4.15 方法表未列全（见 SPEC §8/§8.1）；负整数除法/取模向零截断；`args()[0]` 是缓存二进制路径；`*mut Bool` 的 `.to_int()` 返回字节值；`self` 字段赋值是编译错误（不是“仅在方法内生效”）；`Set<T>` 在 x64 Linux 实测支持（与 README 部分旧文案矛盾）。

## 6. 诊断与自纠

默认格式（stderr，退出码 1）：

```text
path.hydro:2:18: error: [H0200] type mismatch: expected Int, found String
      let x: Int = "hi"
                   ^
  = help: types must match exactly; use to_float()/to_int()/str() conversions
```

- `--message-format=json`（或 `--message-format json`）可用于 `check`/`build`/`run`/`test`：每条诊断在 **stderr** 一行 JSON，字段 `severity,code,title,message,file,line,column,source,help`；stdout 与退出码不变。运行时 panic 不是 JSON（stderr `panic: <msg>`，退出 101）。
- `hydrogen explain <code>` 或 `hydrogen explain <topic>`（`--list` 列出全部）；主题：`mutability`, `value-semantics`, `strings`, `memory`, `closures`, `match`, `option-result`, `testing`, `modules`, `ffi`, `gui`, `agent`。`hydrogen explain H0200 --json` 返回 `{"code","title","text"}`。
- `hydrogen doctor` 看宿主平台、默认目标、项目识别、PATH、gcc/git、`HYDROGEN_QEMU`；`hydrogen doc` 从 `///`/`//!` 生成 API 文档（Markdown/JSON）。
- **修复顺序**：先修最早一条（同一根因会连带多条）→ `check` → 需要目标/FFI 校验时 `build`/`run` → 解析 JSON 或看 `= help:` → `explain` → 改最小正例 → 重新 `check`/`run`/`test` → `fmt`。
- **分类器以当前二进制为准**（集成版之间变过）：在 2026-12-26 集成版上，`?` 错误类型不匹配归 **H0203**，解析器 `expected X, found Y` 与顶层 `let` 归 **H0103**，`x64 backend: ... not supported` 归 **H0802**，FFI 缺 header 归 **H0600**；闭包缺标注、`?` 用于非 Option/Result、`join()` 类型不匹配仍归 **H0900**。较早的集成版曾把前两类误归 H0200。**如果码与消息/文档不符，以消息文本为准并用 `hydrogen explain`**；详见 `docs/llm/errors.md` §4。
- **`check` 不是 build**：它只做前端，`extern` 缺 header、Windows 目标拒绝、后端限制等不会报；验证契约/平台相关代码必须 `build`/`run`。

## 7. 文档地图与阅读顺序

1. **本文件**（规则、命令、Top 15 坑）
2. [docs/llm/cheatsheet.md](docs/llm/cheatsheet.md)（≤10 KB 速查：语法、方法表、CLI、限制）
3. [docs/learn/README.md](docs/learn/README.md)（分级教程总览，13 个配套示例；按需读 01–06 章）
4. [README.md](README.md) §4 语言速览（注意其中过时/勘误条目，见 §5 第 15 条）
5. [docs/SPEC.md](docs/SPEC.md) 按章（词法、类型、声明、模式、泛型/trait、内建方法、unsafe/原子/同步、系统钩子）
6. [docs/STDLIB.md](docs/STDLIB.md)（regex/datetime/log/httpc）
7. [docs/GAME_DEV.md](docs/GAME_DEV.md)（纯 H gfx/游戏/无头测试）
8. [docs/DIAGNOSTICS.md](docs/DIAGNOSTICS.md)（诊断码表、JSON、explain/doc/doctor/tour）
9. [docs/llm/errors.md](docs/llm/errors.md)（真实错误消息 + 修法 + 对照例）
10. [docs/AGENT_EVAL.md](docs/AGENT_EVAL.md)（25 题评测集与运行协议、已知文档坑）
11. [docs/WINDOWS_HOST.md](docs/WINDOWS_HOST.md)（Windows 原生编译器宿主 `hydrogen.exe`：构建、默认目标、Unicode manifest、FFI、验证与限制）
12. [docs/2.0_PLAN.md](docs/2.0_PLAN.md)（2.0 规划草案：自举、增量语言能力、运行时/平台工具链；语言 1.x 兼容硬约束）
13. [docs/SPEC_2.0_DELTA.md](docs/SPEC_2.0_DELTA.md)（2.0 规范增量草案：where/泛型 trait/impl Trait/const 泛型/用户迭代器/基础 async 的方向与待冻结项）
14. [docs/SELF_HOST.md](docs/SELF_HOST.md)（自举架构：bootstrap 链、M1/M2 门槛、宿主能力前置清单、风险与布局；§9 2.0 MVP-0 自举最小闭环实测）
15. [docs/DEPRECATIONS.md](docs/DEPRECATIONS.md)（1.x 兼容清理策略与候选清单）
16. [examples/](examples/) 与 [examples/learn/](examples/learn/)（可运行真实代码）；[tests/run/](tests/run/) 每个特性一个金标用例。

维护/更新本知识包见 [docs/llm/README.md](docs/llm/README.md)；仓库根 [llms.txt](llms.txt) 是 llmstxt.org 约定的索引。`docs/GC_DESIGN.md`、`docs/GC_DESIGN_X64.md`、`docs/learn/` 均已存在。

## 8. 在本仓库工作的规则

- **不要 `git commit`/`git push`**；不要改 Timeline/任务板；完成后向 lead 汇报（文件清单、验证命令与结果、未完成项、发现的问题）。
- 共享工作树可能已有其他会话的未提交改动（截至编写时至少包括 `Makefile`、`README.md`、`docs/GAME_DEV.md`、`examples/snake.hydro` 以及 `src/` 下多处修改）；**只改自己任务范围内的文件**，不要 `git checkout --`/`git reset`/`git stash` 别人的改动，不要格式化无关文件，不要顺手“修复”其他人的未完成工作。
- 不提交 `build/`、`.hydrogen/`、`target/`、`npm/prebuilds/`、`npm/*.tgz`；不要在共享树覆盖 `build/hydrogen`；临时文件放 `/tmp`。
- 改语言/工具链时保持兼容：不要移除已有 CLI 选项/诊断码/内建 API；新行为补测试；不破坏 `tests/agent_eval` 的 25 个参考解与 `examples/learn` 的 13 个金标。
- 不要依赖 `raw_free` 回收普通 H 分配；GC 生效条件与不回收项见 SPEC §11.1 与 `docs/GC_DESIGN*.md`（线程栈/区域/`raw_alloc` 不回收；worker 存活或自定义分配器时 GC 不运行）。
- 测试结果必须真实：不要编造 Agent 评测成绩或测试通过数；引用数字时注明二进制/日期。`docs/AGENT_EVAL.md` 明确禁止虚构 LLM 成绩。
- 改完运行相关测试与 `fmt --check`；遇到失败先确认是否由自己的改动/二进制版本引起；共享树全仓 `fmt --check` 当前会报 `tests/gc` 3 个文件（非本知识包职责）。

## 9. Agent 工作流模板

```bash
H=${HYDROGEN_BIN:-./build/hydrogen}          # 共享树里用任务指定的集成版二进制
$H check path/to/file.hydro                  # 1) 前端错误
$H build path/to/file.hydro -o /tmp/prog     # 2) 契约/FFI/目标校验（check 不做）
$H run path/to/file.hydro -- arg1 arg2       # 3) 运行并检查 stdout/exit code
$H test path/to/tests                        # 4) 测试块
$H check path/to/file.hydro --message-format=json 2>/tmp/diag.ndjson
$H explain H0200                             # 5) 按码/主题查修法
$H fmt --check path/to/file.hydro            # 6) 提交前格式检查
```

固定流程：**读任务与验收标准 → 查 cheatsheet 的对应语法/方法 → 在 `/tmp` 写最小复现或直接改目标文件 → `check` → `build`/`run`/`test` → 失败时解析消息/JSON、`explain`、对照 `docs/llm/errors.md` → 修最早一条 → `fmt` → 重跑相关测试并明确记录 stdout/退出码**。不要只读不跑；不要用“看起来对”代替 `check`/`run`。多文件示例/项目放 `/tmp` 验证，避免污染仓库。

**常见任务配方**

- 跑单个示例：`$H run examples/hello.hydro`；跑单个测试文件：`$H test tests/test_blocks/core.hydro`（或目录 `$H test tests/test_blocks`）。
- 只验证一个评测任务：`python3 tests/agent_eval/run_agent_eval.py --list` 查 id，再 `--reference --task print-format`（评测自己的实现时用 `--solution-dir DIR`）。
- 新增/修改运行用例：`tests/run/NAME.hydro` + 同名 `.out`（可选 `.exit`/`.err`/`.args`/`.in`/`.flags`），然后 `python3 tests/run_tests.py`；编译失败用例放 `tests/compile_fail/NAME.hydro` + `.err` 子串，并用 `--message-format=json` 核对诊断码。
- 格式化：`$H fmt path`；检查：`$H fmt --check path`（只查，不改）。文档：`$H doc --format json src/lib.hydro` 或 `$H doc --format markdown --out /tmp/api.md`。
- 需要验证平台特性时：在 `/tmp` 建 `hydrogen.toml` 项目或直接 `build --target=...`；x86-64 Linux 的运行需 qemu（或真 x86-64 主机），Windows PE 需要真机/`tests/tools/remote_run.py`。

## 10. 验证记录（2026-12-26，最终集成版）

验证二进制：仓库 `build/hydrogen`（`Hydrogen (H) 1.2.0`，1.2.0 集成版，含 `explain`/`doc`/`doctor`/`tour`/`mcp`/`--message-format=json`/`new --template` 与三平台 GC/空闲链表；`/tmp/lead-tree` 仅作开发期验证，已过时）。

- `python3 tests/run_tests.py`：**618 passed, 0 failed**（含 `fmt/repo_clean`）。
- `python3 tests/tools_cli/run_tooling_tests.py`：**46 passed, 0 failed**。
- `python3 tests/agent_eval/run_agent_eval.py --reference`：**25 passed, 0 failed, 0 skipped**（编译检查 25/25，约 0.2 s）。
- `python3 tests/learn/check_learn_examples.py`：**13 passed, 0 failed, 0 skipped**。
- `python3 tests/games/run_game_tests.py`：**38 passed, 0 failed, 0 skipped**。
- `python3 tests/stability_smoke.py`：**44 组，0 失败**。
- `python3 tests/runtime_safety/run_safety_tests.py`：**12 passed, 0 failed**（OOM/panic 干净失败；GC 后长运行 RSS 8–45 MiB，基线 146–684 MB）。
- `python3 tests/gc/run_gc_arm64.py`：**14 passed, 0 failed**（含 `arm64_gc_unaligned`）；`python3 tests/gc/run_gc_x64.py`：**34 passed, 0 failed**（Linux qemu + PE 构建 + `game_codecs` 回归）；`run_gc_x64.py --no-linux --host win`：**9 passed, 0 failed**（Windows 真机 WorkingSet 峰值 2.6–15.6 MiB）。
- `python3 tests/x64/run_x64_tests.py`：**307 passed, 0 failed**（qemu；`x64/tcp_bulk` 端口改为 39325 避开宿主 39320 占用）。
- `python3 tests/x64_corpus_audit.py`：**200 total / 197 matched / 1 unsupported / 0 failures**（修复 mark_word 未对齐内部指针误判后，`game_codecs` 由 SIGSEGV 恢复）。
- `python3 tests/windows/run_windows_tests.py --host win --remote-dir F:/H/hydrogen-remote`：**768 passed, 0 failed**（真实 Windows 全量，含 GC/W5 gfx 硬件探测）。
- `python3 tests/windows/run_windows_tests.py`（仅本地结构）：由 GC 侧的真机全量运行覆盖并通过（GC 的 `VirtualFree`/新 `h_entry` 序言期望已与二进制同步）。
- `hydrogen fmt --check`（全仓）：通过；`docs/llm/cheatsheet.md` 5 段 `hydrogen` 块实测通过（≤10 KB）。
- `python3 tests/release_check.py --skip-build`：**gate PASS（18/18 steps passed）**，含 build 步骤时默认 19 步/`--full` 23 步；报告写在 `tests/release_check_report.md`（被 `.gitignore` 忽略）。其中 `x64-selftest` 需要 x86-64 反汇编器：本机从 Debian `binutils-x86-64-linux-gnu` 解包到 `/tmp/x64tools/debx`（`x86_64-linux-gnu-objdump`）；缺失时会报 `no x86-64 disassembler available`（环境问题，非代码）。
- `python3 tests/x64_corpus_audit.py`：**total=200 matched=197 unsupported=1 failures=0 skipped_dynamic=2**；`golden-audit` 403/403、`dwarf-selftest` 272/272、`stability` 44/44、`large-frame` 20/20、`remote-selftest` 20/20、`win-structural` 765/0。

### 1.2 阶段二（Windows 原生编译器宿主，2026-12-26）

- **构建**：Linux 上用 MinGW-w64 GCC 14.2（Debian `g++-mingw-w64-x86-64-posix` 等解包）+ `Makefile.win` 交叉构建 `build/win/hydrogen.exe`（静态运行时，8,125,917 字节，零警告；md5 `4fd135bdac70cdf29ec675152dd72539`，1.2.0 版本）；在真实 Windows 11 x64 上原生运行。
- **Windows 宿主测试**：`python3 tests/windows/run_windows_host_tests.py --host win --hydrogen build/win/hydrogen.exe` → **62 passed, 0 failed**（覆盖 version/help/doctor、run/args 引号/Unicode/退出码/panic、check/JSON/explain、fmt、doc、test 模式/目录/失败退出码、stdin、threads/Channel、unsafe、Unicode 路径、basic/cli/lib 模板+init、project `target/<name>.exe`、tour self-test 10/10 与交互退出、默认/跨目标构建与拒绝、Windows 拒绝项 `H0802`、FFI msvcrt+本地头、MCP 工具/资源/未知方法、LSP initialize/shutdown/exit）。
- **扩展夹具**：在 Windows 上用 `hydrogen.exe` 构建并运行 `tests/run/game_codecs.hydro` + `tests/gc/` 中 10 个有 `.out` 的可运行用例（9 个 `x64_*` + `arm64_gc_unaligned`），**11/11** 输出与金标一致。
- **MCP 超时**：`hydrogen_run` 跑无限循环 30.0 s 超时返回 `exit_code: 124`、`isError=true`，子进程被 `TerminateProcess`。
- **Linux 回归**：`tests/run_tests.py` **618/618**、`tests/tools_cli/run_tooling_tests.py` **46/46**、`./build/hydrogen tour --self-test` 10/10；`make -j4` 重建零警告。
- **未验证/限制**：Windows 本机 MinGW 构建脚本（`Makefile.win`/`build_windows.bat`）未在装有编译器的 Windows 上实跑；git 依赖仅在代码层适配、未真机专项验证；Windows 宿主上 Linux 目标 FFI 交叉构建不支持；旧于 Windows 10 1903 的系统无 UTF-8 activeCodePage；Ctrl-C 交互语义未专项验证。详见 [docs/WINDOWS_HOST.md](docs/WINDOWS_HOST.md)。


### 1.2.0 版本统一与 npm 双平台预编译（2026-12-26）

- **版本**：`1.1.0` → **`1.2.0`**（原 1.5 计划改为 1.2；`src/main.cpp` usage/version/doctor、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json` 及当前版本文档同步）；Linux `build/hydrogen` 4,351,488 字节 md5 `4d4923bf011ab8403af2cafd92e4952b`（零警告），Windows `build/win/hydrogen.exe` md5 `4fd135bdac70cdf29ec675152dd72539`（零警告）。
- **npm 改造**：`@xiaxia212/hydrogen@1.2.0` 单包双平台：`package.json` `os:["linux","win32"]`/`cpu:["arm64","x64"]`；`prebuilds/linux-arm64/hydrogen` + `prebuilds/win32-x64/hydrogen.exe`；`bin/hydrogen.js` 按平台选二进制（Windows npm 生成 `hydrogen.cmd`）；`scripts/prepare-package.js` 校验 `src/main.cpp`/package.json/双二进制版本（ELF/PE 头 + 内嵌版本；本机可执行时实跑 `version`）并复制；`npm/README.md` 更新。
- **`npm pack`**：`npm/xiaxia212-hydrogen-1.2.0.tgz`（6 文件，4,691,653 字节，unpacked 12.5 MB，shasum `043b9e5cdb058af8356afa92b41ec9440e7c05d2`；不入库、`.gitignore` 忽略）。
- **Linux npm 安装**：`npm install -g --prefix /tmp/npmtest <tgz>` 后 `hydrogen version`=1.2.0、`run`（中文/空格参数）、退出码 7、`build`/`check` 通过。
- **Windows 11 真机 npm 安装**：`npm install -g <tgz>` 成功生成 `%APPDATA%\npm\hydrogen.cmd`；18/18 npm 脚本通过（version 1.2.0、doctor、run/Unicode 路径、退出码 7、test 成功与失败退出 1、build `hello.exe` 并运行、shim build/test）；npm 安装的 `win32-x64/hydrogen.exe` 跑 `tests/windows/host_tests.py` **62/62**。
- **回归**：`python3 tests/release_check.py --skip-build` → **gate PASS 18/18**；`run_tests` 618/618、`tooling` 46/46、`learn` 13/13、`agent_eval` 25/25、`tour --self-test` 10/10；`tests/npm/check_npm_package.py` **21/21**（打包/双平台内容/版本/离线安装/启动器运行）。
- **npm 发布（2026-12-26）**：`@xiaxia212/hydrogen@1.2.0` 已发布到 registry.npmjs.org（latest=1.2.0，shasum `043b9e5c…`）；从 registry 安装验证：Linux `npm install -g @xiaxia212/hydrogen`（`hydrogen version`=1.2.0、`run` hello 通过）、Windows 11 `npm install -g @xiaxia212/hydrogen@1.2.0` 后 `hydrogen version`=1.2.0。
- **未完成**：GitHub tag `v1.2.0`/Release 与正式 `RELEASE_NOTES_1.2.0.md` 待补；Windows 安装器未做；npm 单包 os/cpu 组合限制待后续拆平台子包。


### 2.0 M0：规划冻结与自举验证骨架（2026-12-26）

- **决策**：按 2.0_PLAN §5 建议默认启动——自举为 2.0 硬门槛；语言保持 1.x 兼容；`async` 基础最小集放 2.0（M3）、完整生态 2.x；H 自举采用分阶段前端先行（C++ 版保留为 stage0/oracle）；弃用清理只走弃用周期（[docs/DEPRECATIONS.md](docs/DEPRECATIONS.md)）。
- **文档**：`docs/2.0_PLAN.md` 补 M0 决策与交付；新增 [docs/SPEC_2.0_DELTA.md](docs/SPEC_2.0_DELTA.md)（`where`/泛型 trait/关联类型默认值/`impl Trait`/显式类型实参/const 泛型最小集/用户 Iterator/基础 async 的方向、边界、冻结项）、[docs/SELF_HOST.md](docs/SELF_HOST.md)（C++ 源码 94,778 行 = 85,047 cpp + 9,731 hpp；27 cpp/33 hpp；bootstrap 链、M0–M4、二进制/目录/进程等前置能力与风险）、[docs/DEPRECATIONS.md](docs/DEPRECATIONS.md)。
- **差分骨架** `tests/selfhost/run_selfhost_diff.py`：`check --message-format=json`（编译失败 199 + 无 `.flags` run 131 = 330）与 `build -o`+运行 14 个纯语言夹具；`--suite all` **344/344**、`--suite smoke` **38/38**（参考==候选自洽）；伪候选注入差异可检出（rc=1，输出 unified diff）。
- **M0 入口** `tests/selfhost/run_m0_checks.py --with-npm`：**11/11**（4 契约文档、版本 1.2.0、参考/候选版本、自举差分 all、npm 包自检 21/21）。
- **未开始**：M1 H 前端实现、M2 后端/自举 gate、M3 语言增量；GitHub tag/Release v1.2.0 与 RELEASE_NOTES_1.2.0.md 仍待补。

### 2.0 MVP-0：H 自举最小闭环（2026-12-26）

- **范围**：应用户“直接进行到 2.0 MVP”，交付 H 编写的低层子集自举编译器 `selfhost/hsc.hydro`（固定 8 MiB arena、无 AST 直接发码、手写 AArch64 编码与静态 ELF64、仅用 read/write/mmap 系统调用）及 `selfhost/sys.h`；**只是自举种子，不是完整 2.0/M2 gate**，不支持 String/数组/结构体/泛型/trait/闭包/GC/诊断/x86-64/Windows。
- **自举链实测（aarch64-linux，`build/hydrogen` 1.2.0）**：stage0 `hydrogen build selfhost/hsc.hydro --include selfhost/sys.h` → stage1；stage1 读自身源码 → stage2（41536 字节，md5 `8bd5a9740553e82de9ad786f715a55c2`）；stage2 → stage3；**stage2 == stage3**。
- **测试**：`python3 tests/selfhost/run_hsc_checks.py` → **39 passed / 0 failed**；夹具 `tests/selfhost/hsc/{exit42,arith_control,bool_bits,hello}.hydro` 三阶段产物逐字节一致，标准输出/退出码与参考 `hydrogen` 一致（42/20/22/0，hello 输出 `hello!\n`）；ELF 校验为静态 aarch64 ET_EXEC 单 PT_LOAD。
- **文档/记录**：`docs/SELF_HOST.md` §9（范围/设计/限制/下一步）、`docs/2.0_PLAN.md` §3/§9、`docs/CHANGELOG.md`、`docs/ROADMAP.md`。
- **限制与未完成**：仅 aarch64-linux 静态 ELF；无错误诊断/恢复（仅错误标记与退出码 1）；不实现 H 一般语义中的除零/移位/pinning 等检查；完整 M1 前端、M2 自举 gate、M3 语言增量与多平台自举仍全部待做；2.0 不发布。

### 2.0 M1 进展：H 词法分析器（2026-12-26）

- 新增 `selfhost/src/token.hydro`、`lexer.hydro`、`lexer_dump.hydro` 与 `tests/selfhost/{token_dump.cpp,run_lexer_checks.py}`；完整移植 C++ 词法（关键字/运算符/注释/数字/字符串转义/位置/错误消息）。
- `python3 tests/selfhost/run_lexer_checks.py` → **21 passed / 0 failed**：853/853 语料文件 + 20/20 合成边界 token 流与 C++ oracle 逐字节一致；`hydrogen fmt --check selfhost/src` 通过。
- 新增 `selfhost/src/diag.hydro`/`diag_dump.hydro` 与 `tests/selfhost/{diag_dump.cpp,run_diag_checks.py}`、`parse_only.cpp`、`run_parser_checks.py`；`python3 tests/selfhost/run_diag_checks.py` → **375 条消息 JSON 与 C++ oracle 逐字节一致**（含 `compile_fail/*.err` 实际消息、控制字节/NUL 截断、引号/反斜杠/Unicode 源行）。
- **H 解析器 + AST（2026-12-26）**：新增 `selfhost/src/{ast.hydro,parser.hydro,parse_dump.hydro}`（399/2649/287 行）；`python3 tests/selfhost/run_parser_checks.py` → **4 passed / 0 failed**（28/28 合成语法 + 858/858 语料 parse-only 与 C++ oracle 逐字节一致）；`hydrogen test selfhost/src/parse_dump.hydro` → AST 布局/遍历自测 **1/1**；格式化通过。
- **AST 结构差分 + parser fuzz（2026-12-26）**：`tests/selfhost/run_ast_checks.py` → **4 passed / 0 failed**（82/82 合成 + 862/862 语料）；`run_fuzz_checks.py --count 1000 --seed 1` → **1000 passed / 0 failed**；`run_lexer_checks.py` 21/21（862 语料 + 20 边界）。修复 NUL 错误消息截断一致性；`lexer_dump` 逐行输出避免 `join` O(n²)（parser.hydro 30.9s→0.06s）。
- **H 类型/sema + check JSON（2026-12-27，M1 前端对齐完成）**：`types.hydro`（1004 行）、`sema.hydro`（11554 行）、`check_dump.hydro`（370 行）；`run_check_checks.py` → **330/330** 官方 check 夹具；`--full-corpus` → **862/862** 全语料 check JSON（rc/stdout/stderr）逐字节一致；`fmt --check selfhost/src` 通过。限制：check_dump 仅 JSON 路径，无 human/项目/build；语义非逐行完整移植。
- **1.3.0 M1 发布（2026-12-27）**：commit `6864f12` / tag `v1.3.0`；Actions run 51973961551（1m43s）成功：npm `@xiaxia212/hydrogen@1.3.0`（latest、provenance）、GitHub Release `v1.3.0` 自动创建并附 tarball；registry 安装验证 version=1.3.0、hello 正常；本地 `tests/run_tests.py` 618/618、tooling 46/46。
- **M2 早期垂直切片（2026-12-27）**：`selfhost/src/{hc.hydro,a64.hydro,hc_rt.hydro}`（1508/469/96 行）+ `tests/selfhost/run_hc_checks.py` + 30 个 `tests/selfhost/hc/` 夹具；`run_hc_checks.py` → **154/154**；`hc_h tests/selfhost/hc/fib.hydro` 生成静态 AArch64 ELF（输出 `fib(20) = 6765`、退出 165）；新增夹具后 M1 全语料校验 895/895。限制：无 String 值/数组/struct/enum/match/闭包/泛型/GC；类型检查为子集检查器；未自编译。
- **1.4.0 M2 发布（2026-12-27）**：commit `c91f406` / tag `v1.4.0`；Actions run 51978259399（1m41s）成功：npm `@xiaxia212/hydrogen@1.4.0`（latest、provenance，gitHead `c91f406…`）、GitHub Release `v1.4.0` 自动创建附 tarball；registry 安装验证 version=1.4.0、hello 正常；3 个 hc 夹具已 fmt，`run_tests.py` 618/618。
- **M2 hc 扩展与自举（2026-12-27，1.4.0/1.4.1/1.4.2/1.4.3/1.4.4/1.4.5 已发布：impl/self/静态方法+type alias/闭包/组合子；1.4.7 已发布：Box/格式化/format/assert/read_line/方法；1.4.8 已发布：泛型单态化；1.4.9 已发布：Map/Set/Iterator；1.4.10 已发布：静态 traits/关联类型；1.4.11 已发布：dyn Trait；1.4.12 已发布：raw_alloc_keepgc bootstrap 修复；1.4.13 已发布：spawn/JoinHandle + Channel<T>；1.4.14 已发布：atomics/同步原语；1.4.15 已发布：通用 const/数组模式/Never/并发修复；1.4.16 已发布：systems/JSON/layout/钩子；1.4.17 已发布：FFI/TCP；1.4.18 已发布：宿主 OS 原语 + CLI 阶段 1；1.4.19 已发布：CLI 阶段 2 子集；1.4.20 已发布：CLI 阶段 2b；1.4.21 已发布：CLI 阶段 2c；1.4.22 已发布：CLI 阶段 2d；1.4.23 已发布：CLI 阶段 3a MCP；1.4.24 待发布：CLI 阶段 3b 部分 LSP 框架/诊断）**：`hc.hydro` 29629 行 + `hc_layout.hydro` 269 + `hc_layout_patch.hydro` 35、`a64.hydro` 729 行、`hc_rt.hydro` 2670 行（256MiB 保守标记-清扫 GC/空闲链表/合并/大小类、sort 助手）、`hc_runtime_src.hydro`（35 行/209.1KB 运行时源）；Float/String/通用嵌套 Array/方法/match/Option/Result/`?`/struct/enum/const/import/unsafe 裸指针/raw_alloc/运行时 I/O 内建/GC/>8 参数/Array.sort/impl 固有方法+`self`+静态关联函数/type alias/闭包/函数类型与函数值/高阶调用/Option+Result+Array 组合子/Box<T>/聚合格式化/format/assert/read_line/常用方法/泛型函数/struct/enum/impl/泛型方法单态化/Map<K,V>/Set<T>/Iterator<T> 与适配器/for-in/IterPair/Indexed/静态 traits/trait impl/default 方法/泛型约束/关联类型与投影/dyn Trait 对象（vtable/coercion/值语义/相等/格式化/对象安全）/bootstrap `raw_alloc_keepgc`/spawn/JoinHandle/Channel<T>/Atomic*/Ordering/fence/Mutex/RwLock/Condvar/Once/now_ms/monotonic_ms/clock/通用 lazy const/数组模式/Never/if-let-else；`run_hc_checks.py` **1623/1623**（203 正夹具 + helpers + 301 负夹具 + 真实 examples/fib+fizzbuzz + stress）；M1 全语料 **1373/1373**；`run_tests.py` 618/618；**自编译 fixpoint：fix1==fix2==fix3（2,787,025 字节，sha256 `475eef46…`；v1.4.15 bootstrap 构建 fix1 104s，fix2 107s，fix3 105s；v1.4.12 种子门禁 hc_h1 2,787,041 B 8b6dbf08；官方 bootstrap 门禁通过）**；**完整 H 前端 check_dump.hydro：1,968,987 B、sha256 `9fb9d5359e276e4fe84eba15bec0a0cecd8e37e6b323de295e78a2e0daebc570`（stage0/stage1 一致），官方 330/330 + 全语料 1373/1373 逐字节一致**；CI 前端门禁 `run_hc_frontend_checks.py --with-stage1` 已接入。限制：保守 GC 256MiB 固定堆/单线程/raw_alloc 不作为根；无 traits/泛型/Map/Set/Box/FFI/threads/format/read_line/聚合打印/部分组合子等；接收者推断基于 AST peek；指针布局/无 repr 等既有差异。
- **1.4.1 M2 后端扩展发布（2026-12-27）**：commit `b58b5cb` / tag `v1.4.1`；Actions run 51991031507（1m45s）成功：npm `@xiaxia212/hydrogen@1.4.1`（latest、provenance，gitHead `b58b5cb1…`）、GitHub Release `v1.4.1` 自动创建附 tarball；registry 安装验证 version=1.4.1、hello 正常；本地 `/tmp/hbuild141/hydrogen` 回归 618/618、tooling 46/46。
- **1.4.2 M2 跨自举关键路径发布（2026-12-27）**：commit `b7ed3cf` / tag `v1.4.2`；Actions run 52002805694（2m16s）成功：npm `@xiaxia212/hydrogen@1.4.2`（latest、provenance，gitHead `b7ed3cfb…`）、GitHub Release `v1.4.2` 自动创建附 tarball（npm 传播短暂延迟后重查/安装验证 version=1.4.2、hello 正常）；本地 `/tmp/hbuild142/hydrogen` 回归 618/618、tooling 46/46。
- **1.4.3 M2 自举里程碑发布（2026-12-27）**：commit `dd19a32` / tag `v1.4.3`；Actions run [52017445379](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52017445379)（2m16s）成功：npm `@xiaxia212/hydrogen@1.4.3`（latest、provenance，gitHead `dd19a32c…`）、GitHub Release `v1.4.3` 附 tarball；registry 安装验证 version=1.4.3、hello 正常；selfhost-checks run 52017438717 success；本地 `/tmp/hbuild143/hydrogen` 回归 618/618、tooling 46/46。
- **1.4.4 M2 完整前端/参数/排序发布（2026-12-27）**：commit `7fc68fd` / tag `v1.4.4`；Actions run [52020965990](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52020965990) 成功：npm `@xiaxia212/hydrogen@1.4.4`（latest、provenance，gitHead `7fc68fde…`）、GitHub Release `v1.4.4` 附 tarball；registry 传播延迟后安装验证 version=1.4.4、hello 正常；selfhost-checks run 52020958525 success；本地 `/tmp/hbuild144/hydrogen` 回归 618/618、tooling 46/46。
- **1.4.5 M2 impl/type alias 发布（2026-12-27）**：commit `7ea295d` / tag `v1.4.5`；Actions run [52025413887](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52025413887) 成功：npm `@xiaxia212/hydrogen@1.4.5`（latest、provenance，gitHead `7ea295d3…`）、GitHub Release `v1.4.5` 附 tarball；registry 传播延迟后安装验证 version=1.4.5、hello 正常；selfhost-checks run 52025405813 success；本地 `/tmp/hbuild145/hydrogen` 回归 618/618、tooling 46/46。
- **1.4.6 M2 闭包/函数值/组合子发布（2026-12-27）**：commit `9659749` / tag `v1.4.6`；Actions run [52032035670](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52032035670) 成功：npm `@xiaxia212/hydrogen@1.4.6`（latest、provenance，gitHead `96597496…`）、GitHub Release `v1.4.6` 附 tarball；registry 传播延迟后安装验证 version=1.4.6、hello 正常；selfhost-checks run 52032029959 success（含新 hc 前端门禁）；本地 `/tmp/hbuild146/hydrogen` 回归 618/618、tooling 46/46。
- **1.4.7 M2 运行时/库扩展发布（2026-12-27）**：commit `6e5a6c6` / tag `v1.4.7`；npm-publish run [52040585631](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52040585631) 成功：npm `@xiaxia212/hydrogen@1.4.7`（latest、provenance，gitHead `6e5a6c6e…`）、GitHub Release `v1.4.7` 附 tarball；registry 传播延迟后安装验证 version=1.4.7、hello 正常；selfhost-checks run [52040579807](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52040579807) success（3m23s，标准参考 stage0 自编译链 + 754 hc 夹具 + 前端 330/1057 门禁）；本地 `/tmp/hbuild147/hydrogen` 回归 618/618、tooling 46/46。
- **1.4.8 M2 泛型单态化发布（2026-12-27）**：commit `e3f2828` / tag `v1.4.8`；npm-publish run [52048783388](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52048783388) 成功：npm `@xiaxia212/hydrogen@1.4.8`（latest、provenance，gitHead `e3f28281…`）、GitHub Release `v1.4.8` 附 tarball；registry 传播延迟后安装验证 version=1.4.8、hello 正常；selfhost-checks run [52048777176](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52048777176) success（标准参考 stage0 自编译链 + 822 hc 夹具 + 1081 语料 + 前端 stage0/stage1 门禁）；本地 `/tmp/hbuild148/hydrogen` 回归 618/618、tooling 46/46。
- **1.4.9 M2 Map/Set/Iterator 发布（2026-12-27）**：commit `6aefa08` / tag `v1.4.9`；npm-publish run [52060339278](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52060339278) 成功：npm `@xiaxia212/hydrogen@1.4.9`（latest、provenance，gitHead `6aefa08e…`）、GitHub Release `v1.4.9` 附 tarball；registry 传播延迟后安装验证 version=1.4.9、hello 正常；selfhost-checks run [52060334334](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52060334334) success（标准参考 stage0 自编译链 + 962 hc 夹具 + 1142 语料 + 前端 stage0/stage1 门禁）；本地 `/tmp/hbuild149/hydrogen` 回归 618/618、tooling 46/46。
- **1.4.10 M2 静态 traits/关联类型发布（2026-12-27）**：commit `f9ff407` / tag `v1.4.10`；npm-publish run [52072670875](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52072670875) 成功：npm `@xiaxia212/hydrogen@1.4.10`（latest、provenance，gitHead `f9ff407c…`）、GitHub Release `v1.4.10` 附 tarball；registry 传播延迟后安装验证 version=1.4.10、hello 正常；selfhost-checks run [52072665362](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52072665362) success（标准参考 stage0 自编译链 + 1067 hc 夹具 + 1184 语料 + 前端 stage0/stage1 门禁）；本地 `/tmp/hbuild1410/hydrogen` 回归 618/618、tooling 46/46。
- **1.4.11 M2 dyn Trait 发布（2026-12-27）**：commit `b2fe263` / tag `v1.4.11`；npm-publish run 52079909869 成功（npm `@xiaxia212/hydrogen@1.4.11`、GitHub Release `v1.4.11` 附 tarball）；selfhost-checks run 52079902032 失败于 stage1 自编译 OOM（参考 stage0 hc 编译 hc.hydro 超过 CI 8GB；旧 `raw_alloc` sticky 关闭参考 GC）；本地 `run_hc_checks.py` 1141/1141、run_tests 618/618、tooling 46/46、check_dump 6a8862b8…（当时）。
- **1.4.12 bootstrap GC keepgc 发布（2026-12-27）**：新增 unsafe 内建 `raw_alloc_keepgc`（mmap 原始块语义同 `raw_alloc` 但不关闭 GC；参考 C++ sema/ARM64+x64 runtime/codegen、H sema、hc 别名；x86_64-windows 仍拒绝），parser/types/sema arena 迁移；参考 stage0 hc_h 在本机 8GB/CI 直接自编译 hc.hydro（122.72s）→ hc1==hc2（2,512,649 B sha `df978b3a…`），官方 `--with-stage1` 门禁全通过；check_dump 变 1,968,987 B sha `9fb9d535…`（行为/输出不变；330/330+1215/1215）；`run_hc_checks.py` 1141/1141、run_tests 618/618、tooling 46/46、fmt 全仓 1219；commit `da9d467` / tag `v1.4.12`；npm-publish run 52082661941 成功（npm `@xiaxia212/hydrogen@1.4.12` latest+provenance，gitHead `da9d467b…`；GitHub Release `v1.4.12` 附 tarball；registry 安装验证 version=1.4.12、hello 正常）；selfhost-checks run 52082654979 success（3m52s，标准参考 stage0 keepgc 自编译 + stage0/stage1 前端门禁）。
- **1.4.13 M2 线程与 Channel 发布（2026-12-27）**：spawn/JoinHandle（闭包/函数值、按值捕获、嵌套/多次 join、handle 聚合、worker panic 重抛/未 join 静默、worker args/env/IO、sleep_ms）与 Channel<T>（channel()/channel(cap)、send/try_send/recv/try_recv/close/is_closed/is_empty/len、无界/有界/close 唤醒、closed panic 文案、共享句柄+元素深克隆、Channel<Unit/fn/dyn/Channel/JoinHandle/聚合>）；aarch64-linux 运行时 clone/mmap 1MiB 栈/futex/TPIDR_EL0 ThreadState/GC 管理 ThreadState+channel 节点、spinlock 分配器、GC worker 门控；16 正 +21 负夹具；`run_hc_checks.py` **1263/1263**、fmt 402（全仓 1256）、M1 语料 **1252/1252**、run_tests 618/618、tooling 46/46；上游线程/Channel 12/12 + dyn_trait 4/4 通过；fix1==fix2 **2,559,849 B sha `7b9572aa…`**（1.4.12 bootstrap → fix1 87.58s；fix2 85.41s）；check_dump 1,968,987 B `9fb9d535…`（stage0/stage1 一致，330/330+1252/1252）；官方 bootstrap 门禁全通过；v1.4.12 已上传 `hc-aarch64-linux` 资产，workflow selfhost-checks/npm-publish 改用该 H bootstrap；commit `400ee8b` / tag `v1.4.13`；npm-publish run 52094465274 成功（npm `@xiaxia212/hydrogen@1.4.13` latest+provenance，gitHead `400ee8bf…`；GitHub Release `v1.4.13` 附 tarball 与 `hc-aarch64-linux` 2,559,849 B `7b9572aa…`；registry 安装验证 version=1.4.13、hello 正常）；selfhost-checks run 52094453890 success（4m32s，v1.4.12 bootstrap→stage1 门禁 330+1252）。
- **1.4.14 M2 atomics 与同步原语发布（2026-12-27）**：AtomicBool/U8/U16/U32/U64/Usize（new/load/store/swap/compare_exchange(-weak)/fetch_add/sub/and/or/xor、宽度截断/零扩展/回绕、共享 handles 入聚合/泛型/递归/dyn、CAS-loop/spinlock 压力、const 含 atomics 拒绝）；Ordering/五常量/动态 ordering 诊断/`fence`/`compiler_fence`；Mutex<T>/MutexGuard<T>（new/lock/try_lock/with/get/set/unlock、自死锁/unlock panic、聚合 payload 深克隆）；RwLock<T>/RwReadGuard/RwWriteGuard（read/write/try_read/try_write/get/set/unlock）；Condvar（new/wait/notify_one/notify_all、futex 序列协议、predicate 循环）；Once（new/call_once/is_done、并发 claim/wait/done、panic 状态）；now_ms/monotonic_ms/clock + sleep_ms；原子机码 LDR/LDAR/STLR+LDXR/STXR+DMB ISH/ISHLD/ISHST；sync helper 用 TPIDR owner id+futex；18 正 +42 负夹具；`run_hc_checks.py` **1437/1437**、fmt 462（全仓 1316）、M1 语料 **1312/1312**、run_tests 618/618、tooling 46/46、diag 375、fuzz 300；上游原子/同步 11/11、累计目标运行夹具 29/29、compile_fail 21/21；fix1==fix2 **2,648,745 B sha `70b45a2b…`**（87.31s/87.23s；v1.4.12 种子 88.25s 同 sha）；check_dump 1,968,987 B `9fb9d535…`（330+1312 两阶段一致）；官方 bootstrap 门禁（v1.4.13/v1.4.12 种子）全通过；commit `5e74556` / tag `v1.4.14`；npm-publish run 52105086608 成功（npm `@xiaxia212/hydrogen@1.4.14` latest+provenance，gitHead `5e745561…`；GitHub Release `v1.4.14` 附 tarball 与 `hc-aarch64-linux` 2,648,745 B `70b45a2b…`；registry 安装验证 version=1.4.14、hello 正常）；selfhost-checks run 52105078502 success（4m51s，v1.4.12 H bootstrap → stage1 门禁 330+1312）。
- **1.4.15 M2 语言完备性 + 并发修复发布（2026-12-31）**：通用 lazy const（Float/PI、Array/Map/Set/Box/struct/enum/Option/Result、函数值/闭包、泛型 ctor/fn、Channel/JoinHandle、未标注推断、首次使用一次初始化、GC roots）；数组模式（定长/rest 快照/嵌套/泛型/穷尽性/不可达）；Never 与回调 Never、if-let-else 链、types_order 修复；复合参数延迟格式化修复 basic 求值顺序；filled_array OOM panic；Array<String> 只读参数共享（game_codecs 33.8s→0.043s）；**Mutex lost-wakeup 修复**（仅 state==2 或 CAS(1→2) 成功才以 expected=2 futex 等待；RwLock read_unlock 低 31 位归零唤醒 writer；Condvar 持锁 acquire 快照）+ `.stress` 可选侧车 + sync_contention 回归（旧 hc 7/20 挂起，新 hc 100/100；sync_mutex 820/820、rwlock/condvar/once/atomic/channel/thread/GC stress 零挂起）；12 正 +20 负夹具；`run_hc_checks.py` **1538/1538**、fmt 494（全仓 1348）、M1 语料 **1344/1344**、run_tests 618/618、tooling 46/46、diag 375、fuzz 300；完整 tests/run 调查 **122/134 通过、12 编译失败（FFI 3、json 1、tcp 2、panic_handler/global_allocator/Allocator 3、#[repr]/layout 2，待下一任务）、0 mismatch**；fix1 2,686,641 B ff0b7f19 → fix2==fix3 2,686,625 B fb7b8005（102s/95s/97s；v1.4.12 种子同 fix1）；check_dump 1,968,987 B `9fb9d535…`（330+1344 两阶段一致）；官方 v1.4.14/v1.4.12 种子门禁通过；commit `15c5b82` / tag `v1.4.15`；npm-publish run 52981002766 成功（npm `@xiaxia212/hydrogen@1.4.15` latest+provenance，gitHead `15c5b829…`；GitHub Release `v1.4.15` 附 tarball 与 `hc-aarch64-linux` 2,686,641 B `ff0b7f19…`；registry 安装验证 version=1.4.15、hello 正常）；selfhost-checks 首次 run 52980993350 因新夹具 const_channel 竞态 1537/1538，夹具改为先 join 再 recv（commit `2460482`）后复跑 run 52981525029 success（v1.4.12 H bootstrap → stage1 门禁 330+1344）。
- **1.4.16 M2 系统/布局/JSON/钩子发布（2027-01-01）**：`#[repr(C)]`/`#[repr(packed)]`/`#[repr(align(N))]` 布局模型与 `size_of`/`align_of`/`offset_of`、struct 字段加载/存储/新描述符（默认 struct 保留旧 8 字节路径使 check_dump 不变）；`#[panic_handler]`（签名/返回 Never/重复/位置诊断、所有 panic 入口分发、处理器内临时禁用分配器）；`trait Allocator` + `#[global_allocator]`（alloc/dealloc 校验、工厂、hook 启动、GC 禁用、reference-rounded 尺寸、OOM、数组增长 dealloc；仅存在 Allocator impl/工厂时注册）；`Json` 类型/内建/方法/格式化/相等/parse/stringify/pretty（按需 JSON 运行时，raw 16 字节 tagged 节点；float 用 hc 格式化，非 shortest-roundtrip）；`hc_layout.hydro` 269 + `hc_layout_patch.hydro` 35；10 正 + 17 负夹具（systems_allocator_pool.stress=5）；`run_hc_checks.py` **1623/1623**、fmt 523（全仓 1377）、M1 语料 **1373/1373**、run_tests 618、tooling 46、diag 375、fuzz 300；tests/run 调查 **129/134 通过、剩余 5（FFI 3、TCP 2）、0 mismatch**；fix1==fix2==fix3 2,787,025 B `475eef46…`（104/107/105s；v1.4.12 种子门禁 hc_h1 2,787,041 B `8b6dbf08…`）；check_dump 1,968,987 B `9fb9d535…`（330+1373 两阶段一致）；官方 v1.4.15/v1.4.12 种子门禁通过。限制：custom allocator 为 hc 堆上的 hook/计数包装（GC 禁用，不替代 arena；dealloc 仅在数组增长触发，raw_alloc/raw_free 绕过，通用回收不调用 dealloc）；panic handler 入口临时禁用分配器；JSON float/极端整数与参考存在边界差异（1e-400 拒绝）。M2 CLI 侦察见 docs/SELF_HOST.md §12；run_cli_checks.py 24 场景自检通过；参考侧宿主原语分支 host-builtins-ref 72fb3e0 待 H 侧集成；commit `2ab7864` / tag `v1.4.16`；npm-publish run 53005613155 成功（npm `@xiaxia212/hydrogen@1.4.16` latest+provenance，gitHead `2ab78645…`；GitHub Release `v1.4.16` 附 tarball 与 `hc-aarch64-linux` 2,787,041 B `8b6dbf08…`；registry 安装验证 version=1.4.16、hello 正常）；selfhost-checks run 53005597849 success（v1.4.12 H bootstrap → stage1 门禁 330+1373）。
- **1.4.17 M2 FFI/TCP 发布（2027-01-01）**：FFI（`extern "C"`/`"aapcs64"`、`--include`、`#[link_name]`、libc/libm 返回宽度表、String/Int/Float EABI 适配、自建动态 ELF64：PT_INTERP/PT_DYNAMIC/PT_PHDR/PT_GNU_STACK、DT_NEEDED libc/libm、SysV DT_HASH、PLTGOT/JMPREL/PLTRELSZ、BIND_NOW、GOT 间接 PLT、FFI+Json>64K RW 段 64K 对齐；非 FFI 静态 ELF 与 check_dump 不变）；TCP（`hc_tcp_src.hydro` 按需发射；listen/accept/connect/read/write/close；IPv4/IPv6 字面量/`localhost`、每次 connect 全新候选表、错误文案、read/write/accept 语义、stdlib/httpc 编译与 HTTP 解析金标）；5 正（含 `.stress`）+14 负夹具；`run_hc_checks.py` **1677/1677**（`.flags`/动态 ELF 校验）；tests/run **134/134**；M1 语料 **1393/1393**；run_tests 618、tooling 46、fmt 全仓；fix1==fix2==fix3 2,845,497 B `5c3e8ae0…`（boot-1416 113/137/130s；负责人独立 stage1 144s 同 sha、seed12 hc_h1 2,845,489 B `56a39619…`）；check_dump 1,968,987 B `9fb9d535…`；限制：FFI 头文件不解析原型/返回宽度内建表/未知符号回退/eager import/`--link` 与自定义 DSO/`--ffi-abi` 未实现/FFI+线程未测；TCP 无 DNS/`/etc/hosts`、listener IPv4 基础；参考侧 M3（where/关联类型默认值/supertrait/struct·enum 泛型 bound）在隔离分支待合并移植；commit `90219c5` / tag `v1.4.17`；npm-publish run 53014190151 成功（npm `@xiaxia212/hydrogen@1.4.17` latest+provenance，gitHead `90219c57…`；GitHub Release `v1.4.17` 附 tarball 与 `hc-aarch64-linux` 2,845,489 B `56a39619…`；registry 安装验证 version=1.4.17、hello 正常）；selfhost-checks run 53014182532 success（v1.4.12 H bootstrap → stage1 门禁 330+1393）。
- **1.4.18 M2 宿主 OS 原语与 CLI 阶段 1 发布（2027-01-01）**：参考侧合入 `host-builtins-ref`（`src/{sema,sema.hpp,lsp,native_codegen,native_rt_io,x64_codegen,x64_runtime}` + SPEC §9.1 + 8 组 tests/run/host_*），新增 `read_dir`/`is_file`/`is_dir`/`create_dir_all`/`create_dir`/`remove_dir_all`/`remove_file`/`chmod`/`cwd`/`canonical_path`/`self_exe_path`/`host_target`/`read_stdin`/`run_inherit`/`capture_process`/`temp_dir`/`process_id` + `ProcessOutput`（aarch64/x86_64 Linux，Windows 编译期拒绝）；H 侧 `sema.hydro` 内建 + 新增 `hc_host_src.hydro`（syscall-only）与 8 正 + 4 负夹具；hc CLI 阶段 1：`version`/`help`/`build`/`check`/`run`、选项（`-o`/`--message-format`/`--target`/`--include`/`--link`/`--ffi-abi`/`--release`/`-g`/`--test-mode`/`--emit-cpp` 移除错误）、人类+JSON 诊断、默认输出、`.hydrogen/run/<stem>`、`--` 参数/退出码/stdin、no-main 文案；tests/run **142/142**、run_tests **634**、tooling 46、x64 **307**（qemu 复核）、run_hc_checks **1725/1725**、M1 **1414**（338+1414）、run_cli_checks **15/34**（19 项延后）、fmt 全仓干净；修复 `run_check_checks.py` 传 `--reference`；自编译 fix1==fix2==fix3 2,926,737 B `75e68db7…`（boot-1417 109/121/121s；负责人独立 stage1 108.8s 同 sha；seed12 hc_h1 2,926,745 B `ccf3fb99…`）；check_dump 1,976,219 B `0fb5dbe0…`（338+1414 两阶段一致）；限制：hc check 复用编译管线+dummy main、run 用 shell 包装且结束后回放、缓存 `.hydrogen/run/<stem>`（非 hash）、仅 aarch64-linux target、项目/manifest 未实现、宿主 runtime 仅 aarch64-linux、用户 ProcessOutput 诊断差异；commit `ce00c1f` / tag `v1.4.18`；npm-publish run 53025595052 成功（npm `@xiaxia212/hydrogen@1.4.18` latest+provenance，gitHead `ce00c1f9…`；GitHub Release `v1.4.18` 附 tarball 与 `hc-aarch64-linux` 2,926,745 B `ccf3fb99…`；registry 安装验证 version=1.4.18、hello 正常）；selfhost-checks run 53025587030 success（v1.4.12 H bootstrap → stage1 门禁 338+1414）。
- **1.4.19 M2 CLI 阶段 2 子集（2027-01-01，已发布）**：`hc` CLI 新增 `new`/`init`（basic/cli/lib 模板逐字节、按项目名替换、非空/未知模板/已有 manifest 拒绝）、项目 `[package].entry/name` 向上发现与无参 check/run/build、build 默认 `target/<name>`、`test`（文件/目录递归、项目默认 tests/test_blocks→tests→root、逐 test block 合成 main 子进程编译运行、panic/assert 捕获、逐文件 `== path ==` 与 `test N ... ok`/`FAILED`/汇总/退出码）、`fmt`（--check/--quiet/-q、递归跳过 .hydrogen/target/.git/node_modules、字节排序、消息、空参数 H0103 诊断；仅单行简单函数体规范化）、`doc`（//! 模块文档 + 顶层 /// fn/struct/enum/test、markdown/json/--out、目录扫描）、`explain`（--list/--list --json/--json/大小写、H0200/H0700、mutability/strings/memory）、`doctor`（version/host/targets/manifest/PATH/gcc/git/QEMU/next steps）；`version`/`help` 更新 1.4.19；`tests/selfhost/cli/README.md`；无新 .hydro 夹具（M1 语料 1414）；`run_cli_checks.py` **29/34**（核心 15 + 阶段 2 全 14；剩 mcp×2/lsp×2/x86_64 build）、reference run_tests 634、tooling 46、x64 307、fmt 全仓 1418、H run_hc_checks 1725/1725、survey 142/142、M1 338+1414；fix1==fix2==fix3 **3,000,473 B `f4d8bd05…`**（boot-1418 106/105/105s）；seed12 gate stage1 hc_h1 **3,000,577 B `4db9e6f4…`**；check_dump 1,976,219 B `0fb5dbe0…` 不变；限制：未实现 worker-thread test-mode/PROG_TESTS（--test-mode 忽略/测试 stdout 丢弃/-- 参数不转发/native_test）、项目依赖 path/git/版本约束/lock/[ffi]/searchPaths、完整 fmt·doc·explain、tour、MCP/LSP、x86_64 build（task-91 补齐 CLI 阶段 2b，task-89 依赖之）；CLI check 仍 dummy main、run shell 包装/回放/缓存 `<stem>`；commit `ebe262b` / tag `v1.4.19`；npm-publish run 53033321256 成功（npm `@xiaxia212/hydrogen@1.4.19` latest+provenance，gitHead `ebe262b3…`；GitHub Release `v1.4.19` 附 tarball 与 `hc-aarch64-linux` 3,000,577 B `4db9e6f4…`；registry 安装 version=1.4.19、hello 正常）；selfhost-checks run 53033314595 success（v1.4.12 bootstrap → stage1，338+1414）。
- **1.4.20 M2 CLI 阶段 2b（2027-01-01，已发布）**：`hc` test/test-mode 改为 worker-thread runner（`hc_rt_thread_join_capture` + `JoinHandle.__hc_join_capture`；`build/run --test-mode` 与 `hydrogen test` 编译 test-mode runner、逐 test ok/FAILED/汇总/退出码、stdout 与 `--` 参数转发；替换逐 test 合成 main 子进程）；项目 `[dependencies]` path/git+rev+基础 semver（`^`/`~`/`>=`/`=`）、依赖 `src`/searchPaths 进入 import、`hydrogen.lock` 格式一致、版本不匹配 H0900；doc impl 符号/方法/跨行 fn/struct/enum/test；explain 全 34 码+12 主题（46 项）0 diff；tour 全 10 课；run_cli_checks 39 场景 **34/39**（剩余 mcp×2/lsp×2/x86_64 build）；无新 .hydro 夹具（M1 1414）；reference run_tests 634、tooling 46、x64 307、fmt 1418；H run_hc_checks 1725、survey 142、M1 338+1414（1.4.19 参考）；boot-1419 fixpoint **3,104,809 B `8243c571…`**（111/113/113s）、check_dump **1,976,219 B `0fb5dbe0…`** 不变、seed gate 1.4.19 hc_h1 3,104,921 B `011ecd51…`；限制：fmt 仅单行简单函数体（完整 fmt 待 task-92）、[ffi] includes/libs/abi 未应用、显式文件项目 deps 不加载、git 缓存目录命名、semver 子集、test-mode 缓存 `<stem>`/仅根文件/编译失败输出、doc 符号 369 vs 470/绝对目录路径、MCP/LSP task-89、x86_64 build 未支持；task-92（CLI 阶段 2c）→ task-89；commit `14722ab` / tag `v1.4.20`；npm-publish run 53039819144 成功（npm latest=1.4.20+provenance，gitHead `14722ab9…`；GitHub Release 附 tarball 与 `hc-aarch64-linux` 3,104,921 B `ba8cc7c7…`；registry 安装 version=1.4.20、hello 正常）；selfhost-checks run 53039809700 success（v1.4.12 bootstrap → stage1，338+1414）。
- **1.4.21 M2 CLI 阶段 2c（2027-01-01，已发布）**：完整 fmt 移植（token/注释/空行/续行/缩进；messy diff 0、fmt --check tests/fmt tests/run 143 文件 + examples 28 干净、run_tests fmt/*）、项目 `[ffi] includes`/显式文件 deps/search paths/git 缓存 `<name>-fnv1a`/semver、`std::hash<string>`（MurmurHash2 seed 0xc70f6907）与 `run`/`test` 缓存 `<cwd>/.hydrogen/<run|test>/<stem>_<hash>/<stem>`、`--test-mode` 递归 import test blocks/编译失败输出、doc 全量（stdlib 470 symbols 0 diff）；run_cli_checks 42 场景 **37/42**（剩余 mcp×2/lsp×2/x86_64 build）；无新 .hydro 夹具（M1 1414）；reference run_tests 634、tooling 46、x64 307、fmt 1418；H run_hc_checks 1725、survey 142、M1 338+1414（1.4.20 参考）；boot-1420 fixpoint **3,433,009 B `db5cd310…`**（123/131/130s）、check_dump **1,976,219 B `0fb5dbe0…`** 不变、seed gate 1.4.20 hc_h1 3,433,129 B `a6e452e1…`；限制：H FFI `--link`/`--ffi-abi` 与项目 `[ffi] libs`/`[ffi.abi]`、test 导入 diamond 去重、git 旧 lock 精确 checkout（task-93，→ task-89）、MCP/LSP（task-89）、x86_64 build 未支持；commit `6d28168` / tag `v1.4.21`；npm-publish run 53046744006 成功（npm latest=1.4.21+provenance，gitHead `6d281681…`；Release `hc-aarch64-linux` 3,433,129 B `ae9fd312…`；registry 安装 version=1.4.21、hello 正常）；selfhost-checks run 53046736992 success；Windows 测试仅在云端 `winsrv`（101.34.245.83，Windows Server 2022）进行，1.4.21 host_tests 62/62、PE 远程套件 768/768，后续不使用局域网 `win`。
- **1.4.22 M2 CLI 阶段 2d（2027-01-01，已发布）**：H FFI `--link`/`--ffi-abi` 与项目 `[ffi] libs/abi`（动态 ELF DT_NEEDED/RUNPATH、ABI 别名/冲突诊断）；test 导入全局 seen 去重（diamond）；git 旧 lock commit checkout；AST 合并节点 263,763→261,738（旧 seed 上限 262,144）并将 `selfhost/src/ast.hydro` `AST_MAX_NODES` 262144→1048576（4x 余量；check_dump **1,976,219 B `0cf2b612…`** 属预期变化）；run_cli_checks 46 场景 **41/46**（剩 mcp×2、lsp×2、x86_64 build）；`run_hc_checks` **1734/1734**、M1 **338+1417**、survey **142/142**；reference run_tests 634、tooling 46、x64 307、fmt 1421；fixpoint boot-1421 → **3,441,169 B `84b1e228…`**（120/124/116s）；seed12 gate hc_h1 **3,441,313 B `50d42381…`**（338+1417 双阶段，check_dump 双阶段一致）；限制：自定义 DSO SONAME/传递依赖/多 RUNPATH、test 选项与线程 libc FFI/TLS、MCP/LSP（task-89/94）、x86_64 build；CI seed 已更新为 v1.4.22 `hc-aarch64-linux`（AST_MAX_NODES 1048576）；发布结果：commit `6f0bd3b`/tag `v1.4.22`，npm-publish 53057328017、selfhost-checks 53057321342 均 success，npm latest=1.4.22+provenance gitHead `6f0bd3b5…`，Release 资产 3,441,313 B `50d42381…`，registry 安装通过；Windows 云端 1.4.22 host 62/62、PE 768/768；新 seed CI run 53058238860 success。任务顺序：task-93 → task-89（MCP）→ task-94（LSP+M2 gate）→ task-95（M3 H 侧移植）。
- **1.4.23 M2 CLI 阶段 3a：MCP（2027-01-01，已发布）**：H 编译器 `hydrogen mcp`（newline JSON-RPC 2.0；initialize/ping/tools/resources/prompts；8 tools：check/build/run/test/fmt/explain/doc/doctor；30s run/120s test 超时 → exit 124 + isError；canonical 排序键 JSON；资源 9 文档/HYDROGEN_HOME/self 路径）；连带 test/fmt/doc CLI 对齐；无新 .hydro 夹具（M1 1417）；run_cli_checks 46 场景 **43/46**（mcp×2 转绿；剩 lsp×2、x86_64 build）；`run_hc_checks` **1734/1734**、M1 **338+1417**、survey **142/142**；reference run_tests 634、tooling 46、x64 307、fmt 1421；fixpoint hc-boot-1422 → **3,487,457 B `0d0048c6…`**（113/123/147s）；gate hc_h1 **3,487,457 B `0d0048c6…`**、check_dump **1,976,219 B `0cf2b612…`** 不变（338+1417 双阶段）；Windows 云端 1.4.23 host **62/62**（PE 1.4.22 768/768）；限制：MCP 仅 Linux、LSP（task-94）/x86_64 build 未做、H tooling 3 个非 MCP 既有失败；MCP serverInfo 版本随发布同步（1.4.23）；CI seed 已更新至 v1.4.23；发布结果：commit `bae2c41`/tag `v1.4.23`，npm-publish 53062735591、selfhost-checks 53062727937 均 success，npm latest=1.4.23+provenance gitHead `bae2c417…`，Release 资产 3,487,457 B `0d0048c6…`，registry 安装通过。任务顺序：task-89（MCP）→ task-94（LSP+M2 gate）→ task-95（M3 H 侧移植）。
- **1.4.24 M2 CLI 阶段 3b（部分）：LSP 框架与诊断（2027-01-01，待发布，task-94 继续）**：新增 `selfhost/src/hc_lsp.hydro`（38 行嵌入 helper 源，运行 `hydrogen` 时编译到 `/tmp/hydrogen-lsp-<hash>` 并继承 stdio，规避 AArch64 ±1MiB 条件分支限制）；Content-Length 帧、initialize/capabilities、shutdown/exit、didOpen/didChange/didSave/didClose、publishDiagnostics（自身 check JSON 映射）；MCP/LSP/CLI 版本 1.4.24；CLI 差分 **45/46**（lsp_session/lsp_diagnostics 转绿；仅剩 check_and_build_targets x86_64 build）；M1 **338+1418**（+hc_lsp.hydro）；reference run_tests 634、tooling 46、x64 307、fmt 1422；H run_hc_checks **1734/1734**、survey **142/142**；fixpoint hc-boot-1423 → **3,510,913 B `a9061d8b…`**（117/127/183s）；gate hc_h1 **3,510,913 B `a9061d8b…`**、check_dump **1,976,219 B `0cf2b612…`** 不变（338+1418 双阶段）；Windows 云端 1.4.24 host **62/62**（PE 1.4.22 768/768）；**未完成**：LSP 语义查询（completion/hover/definition/documentSymbol/prepareRename/rename/formatting）仍占位，tests/lsp H 候选 **2/27**，跨文件/类型/occurrence 未移植，M2 全量 gate 未绿；helper 仅 Linux；x86_64 build 未实现；3 个 H tooling 非 MCP 既有失败。任务顺序：task-94 继续语义 LSP → M2 gate → task-95（M3 H 侧移植）。
- **本地工具注意**：共享 `/home/xiaxia212/hydrogen/build/hydrogen` 仍是旧 1.2.0，无法编译当前 selfhost 源码；本地 M1/M2/自举验证用 `/tmp/hbuild1412/hydrogen` 或 `/tmp/hbuild1413/hydrogen`、`--compiler` 参数及已发布 `hc-aarch64-linux`（v1.4.12 release asset）；CI 每次从新源码构建。
- 未完成：完整 M2 全量门禁/1.5.0、M3 语言增量/工具链、2.0 发布。
