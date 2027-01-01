# Hydrogen (H) 分级学习路径

欢迎！这一套教程面向**从零开始学 H** 的读者：六章正文 + 13 个可运行的小示例 + 一个逐字节校验脚本。读完并动手做完练习后，你应该能独立读写普通的 H 程序、测试、泛型/trait 代码，以及纯 H 的图形/游戏程序和无头像素测试。

> 本教程针对仓库中的 Hydrogen **1.2.0** 编译器（`./build/hydrogen`）编写，并已在 **1.4.26** 上重新校验（13/13 示例通过、`fmt --check` 干净）。运行 `./build/hydrogen version` 确认版本；更新编译器后，少量错误信息或像素哈希可能变化，以实际输出为准。

## 受众与前置

- **适合**：会写变量、条件、循环、函数和数组的编程初学者或转语言者；不需要会 H、Rust 或 C。
- **不适合**：完全没写过代码的读者（请先学任意一门语言的基础语法）。
- **平台**：正文与示例在 `aarch64-linux` 上用 1.2.0 实测（1.4.26 复验）；`x86_64-linux` 具备同一语言面；`x86_64-windows` 支持核心语言与 FFI，但有明确限制（`Set`/数组模式/原子/同步原语/`raw_alloc` 等被拒绝，详见[第 5 章](05-systems-unsafe-ffi.md)的速查表）。
- **环境**：从仓库根目录运行命令。H 程序会被 `./build/hydrogen` 直接编译为原生可执行文件；除 FFI/图形章节外不需要 C 编译器或外部库。若 `build/hydrogen` 不存在，先在仓库根目录按 `README.md` 用 `make` 构建编译器。
- **图形章节**：只需命令行和无头渲染即可完成；打开真实窗口需要桌面会话（Linux 的 X11/XWayland 或 Windows 桌面），第 6 章标注了哪些步骤需要显示器。FFI 是第 5 章的可选内容，需要系统 C 头文件与动态库（一般 Linux 自带 libc/libm）；`examples/learn` 的示例都不依赖 FFI。

## 如何运行编译器

```bash
cd /path/to/hydrogen                     # 仓库根目录
./build/hydrogen version                 # Hydrogen (H) 1.2.0（本次复验为 1.4.26）
./build/hydrogen run examples/hello.hydro        # 编译并运行
./build/hydrogen check examples/hello.hydro      # 只做前端检查，不生成机器码
./build/hydrogen fmt examples/learn              # 格式化；fmt --check 只检查
```

- 源文件扩展名是 **`.hydro`**（`import` 可省略扩展名并自动补 `.hydro`）。
- 普通程序必须有 `fn main()`（无参数，返回 `Unit` 或 `Int`）；测试文件用 `hydrogen test`，不需要 `main`。
- 程序自己的参数放在 `--` 之后：`./build/hydrogen run examples/gui_demo.hydro <编译参数> -- --headless --frames 2`。`--` 之前的参数是给 `hydrogen` 的，写错会报 `hydrogen: unknown run option '--headless'`。
- 编译参数 `--include <h>` / `--link <lib>` 用于 FFI（第 5 章）、`--target <t>` 选择目标；其他用法见 `./build/hydrogen help` 或 [README](../../README.md) §5。
- `import` 路径相对于**导入它的文件**；`examples/learn` 里的示例用 `../../stdlib/...`、`../../tests/learn/...` 这类路径，从仓库根目录运行即可。
- 本教程的 `examples/learn` 示例不需要任何 FFI 参数，全部可直接用 `./build/hydrogen run` 运行；第 5 章的 FFI 代码片段需要 `--include`，运行方式见该节。校验脚本也支持在示例旁放 `<名字>.flags`（空白分隔的编译参数）来适配以后添加的需要 flags 的示例。

## 章节与预计时间

| 章节 | 内容 | 预计时间 | 配套示例 |
|---|---|---|---|
| [第 1 章：入门](01-getting-started.md) | Hello World、`main`、`let`/`var`、基本类型、运算符、`if`/`while`/`loop`/`for`、函数、注释、第一个完整程序 | 30–45 分钟 | `01_hello`、`02_functions_and_control` |
| [第 2 章：集合、字符串与模式匹配](02-collections-and-strings.md) | `Array`、`String`（UTF-8 字节语义）、`Map`/`Set`、`struct`、`enum` + `match`、模式匹配、常见坑 | 45–60 分钟 | `03_arrays_maps_sets`、`04_structs_enums_match`、`05_strings_utf8` |
| [第 3 章：错误处理与测试](03-errors-and-testing.md) | `Option`/`Result`、`?`、`panic`/`assert`、`test` 块、`hydrogen test`、断言模式 | 30–40 分钟 | `06_option_result` |
| [第 4 章：泛型、trait 与迭代器](04-generics-traits-and-iterators.md) | 泛型函数/结构体/枚举、trait 与 `dyn Trait`、闭包、迭代器/适配器、`Box<T>` 与递归类型 | 50–70 分钟 | `07_generics_traits`、`08_iterators`、`09_box_and_closures` |
| [第 5 章：模块、unsafe、FFI 与并发](05-systems-unsafe-ffi.md) | `import`、`hydrogen.toml` 项目、`unsafe`/裸指针/volatile/布局、`raw_alloc`/`raw_free`、`extern "C"` FFI、`spawn`/`Channel`/`Mutex`、限制 | 60–75 分钟 | `10_unsafe_pointers`、`11_threads_channels_mutex`、`12_imports` |
| [第 6 章：用纯 H 写 GUI 与游戏](06-gui-and-games.md) | `stdlib/gfx`（`Canvas`/`GfxCmd`/`gfx_render`/`gfx_window_*`）、无头渲染、`gui_demo` 与 `examples/games/*`、零分配帧循环、长运行内存、无头像素测试 | 45–60 分钟 | `13_headless_gfx` |

全部读完并完成练习约需 **4.5–6 小时**（不含额外探索）。每章末尾都有“常见错误与坑”“练习（附答案）”“延伸阅读”。

### 配套示例一览

`examples/learn/` 下每个示例都是独立程序（少于 60 行、带注释），同名 `.out` 是期望 stdout（逐字节对比）。全部示例都不需要编译参数；校验脚本也支持可选的同名 `.flags` 文件（当前没有示例用到）：

| 示例 | 对应章节 | 主题 |
|---|---|---|
| `01_hello.hydro` | 1 | 变量、基本类型、`if` 表达式 |
| `02_functions_and_control.hydro` | 1 | 函数、递归、`while`/`loop`/`for` |
| `03_arrays_maps_sets.hydro` | 2 | `Array`、`Map`、`Set` |
| `04_structs_enums_match.hydro` | 2 | `struct`、`enum`、`match`、`if let` |
| `05_strings_utf8.hydro` | 2 | `String` 方法与 UTF-8 字节语义 |
| `06_option_result.hydro` | 3 | `Option`/`Result`、`?`、`map`/`and_then` |
| `07_generics_traits.hydro` | 4 | 泛型函数/结构体/枚举、trait、默认方法、`dyn Trait` |
| `08_iterators.hydro` | 4 | 惰性适配器、消费操作、`next()` 与快照 |
| `09_box_and_closures.hydro` | 4 | `Box<T>` 递归链表、闭包与 `map` |
| `10_unsafe_pointers.hydro` | 5 | `unsafe`、裸指针、volatile、布局、`raw_alloc`/`raw_free` |
| `11_threads_channels_mutex.hydro` | 5 | `spawn`、无界/有界 `Channel`、`Mutex` |
| `12_imports.hydro` | 5 | `import` 与扁平命名空间（导入 `tests/learn/math_utils.hydro`） |
| `13_headless_gfx.hydro` | 6 | 纯 H gfx 无头渲染、哈希与检查点行（不需要窗口/FFI） |

`tests/learn/math_utils.hydro` 是第 5 章 `import` 小节的文档用模块（`add_ints`、`square_int`、`MATH_TAG`），不是示例程序。

## 如何校验示例

在仓库根目录执行：

```bash
python3 tests/learn/check_learn_examples.py
# PASS 01_hello
# ...
# PASS 13_headless_gfx
#
# 13 passed, 0 failed, 0 skipped (of 13 selected)
```

脚本只依赖 Python 标准库：默认使用 `build/hydrogen`，可用环境变量 `HYDROGEN_BIN=/path/to/hydrogen` 覆盖；逐个运行 `examples/learn/*.hydro`（有同名 `.flags` 时自动带上其中的参数），要求退出码为 0 且 stdout 与 `examples/learn/<名字>.out` **逐字节一致**；任何失败都会打印原因并以非零状态退出。常用选项：

```bash
HYDROGEN_BIN=/tmp/hydrogen-learn python3 tests/learn/check_learn_examples.py
python3 tests/learn/check_learn_examples.py --only 03      # 只跑名字包含 03 的示例
python3 tests/learn/check_learn_examples.py --timeout 60   # 每个示例的超时（秒）
```

`--skip-ffi` 会跳过带 `.flags` 的示例（当前教程示例都不需要 flags，此选项留给以后添加的带 flags 示例）。

其它验证：

```bash
./build/hydrogen fmt --check examples/learn
# all 13 file(s) are formatted；若未通过先运行 ./build/hydrogen fmt examples/learn
./build/hydrogen run examples/learn/01_hello.hydro      # 手工运行单个示例
./build/hydrogen run examples/learn/12_imports.hydro    # 导入示例
```

教程里的 `hydrogen` 代码块在编写时都已用 `./build/hydrogen` 实际校验：带 `main` 的运行通过；带 `test` 的用 `hydrogen test` 通过；第 6 章需要窗口的 `gfx_window_*` 示例只做 `hydrogen check`（交互运行需要显示器）。第 5 章的 FFI 代码片段需要系统 C 头文件与动态库；若你的环境没有，跳过该节即可，`examples/learn` 的示例都不依赖 FFI。

## 学习顺序建议

1. **推荐线性顺序：01 → 02 → 03 → 04 → 05 → 06。** 每章先读正文，再运行该章的配套示例并对照 `.out`，然后做练习（答案在折叠块里，先自己写再看），最后读“常见错误与坑”。
2. **每章结束时**：运行 `python3 tests/learn/check_learn_examples.py` 确认示例仍通过；用 `./build/hydrogen fmt --check examples/learn` 确认格式干净；在自己的练习文件上运行 `hydrogen run` 或 `hydrogen test`。
3. **按目标选读**：
   - 只想写游戏/图形：01、02 → 06；遇到闭包/迭代器/窗口 FFI 时回查 04、05；06 的 `gfx_window_*` 与零分配模式建议在读完 05 的裸指针后再看。
   - 只想做系统编程/FFI：01–04（至少 03、04）→ 05；06 可选。
   - 只想快速了解错误处理/测试：01 → 03；再按需要读 04（泛型 `Option`/`Result`、迭代器）与 05（`?` 不能替代线程错误处理）。
4. **习惯查阅规范**：H 的特性细节以 [docs/SPEC.md](../SPEC.md) 为准；教程只覆盖入门最常用的部分，例如关联类型/泛型 trait 方法、同步原语、原子、系统钩子等都在 SPEC 中有完整说明和测试链接。
5. **不要只读不写**：H 的值语义、UTF-8 字节语义、`match` 穷尽性和运行时 GC/内存这几处，只有亲手运行/修改示例才不容易踩坑。

## 遇到问题看哪里

| 现象 | 处理 |
|---|---|
| `hydrogen: unknown run option '--headless'` | 程序参数要放在 `--` 之后（第 1、6 章） |
| `error: [H0103] expected ';' after expression` 且代码里有 `println!(...)` | H 没有宏；写 `println(...)` |
| `cannot mutate assignment target: 'x' is immutable` | 用 `var` 声明，或不要修改只读绑定/捕获变量 |
| `type mismatch: expected Int, found Float` / `expected Bool, found Int` | H 无隐式转换；显式 `to_float()`/`to_int()`；`if` 条件必须是 `Bool` |
| `non-exhaustive match` | 补 `_` 分支或覆盖所有枚举变体/范围（第 2 章） |
| `no main function found` | 测试文件用 `./build/hydrogen test 文件.hydro`；`run` 需要 `main` |
| `panic: ...`，退出码 101 | 运行时错误（越界、除零、`unwrap` 等）；用 `Option`/`Result`/`match` 处理输入（第 3 章） |
| `extern function '...' requires at least one header` | 加 `--include <header>` 或项目 `[ffi] includes`（第 5 章） |
| `cannot resolve import` | 路径相对于导入文件；检查是否漏了 `.hydro` 或目录写错 |
| `Set<T> is not supported ... x86_64-windows` / `array patterns are not supported ...` | 目标限制：换 `aarch64-linux`/`x86_64-linux` 目标，或避开这些特性（第 2、5 章） |
| `x11: cannot open display ...` / `gui_demo: x11: cannot open display ...` | 窗口模式需要桌面；自动检查用 `--headless`（第 6 章） |
| FFI 代码片段因缺少 C 头文件失败 | 安装/提供系统头文件或动态库，或跳过第 5 章 FFI 小节；`examples/learn` 示例不需要 FFI（第 5 章） |
| 长时间运行内存持续增长 | 每帧大量分配导致 GC 高水位与扫描开销；减少每帧分配/复用常驻缓冲（第 6 章） |

**文档地图**（按权威程度和用途）：

- **语言规范**：[docs/SPEC.md](../SPEC.md)（词法、类型、表达式、泛型、trait、内建方法、迭代器、unsafe、原子、系统钩子等完整语义与限制）。
- **仓库总览与限制**：[README.md](../../README.md) §4「语言速览」、§5「命令行」、§6「构建与测试」、§8「已知限制」、§9「文档」。
- **图形/游戏**：[docs/GAME_DEV.md](../GAME_DEV.md)（库 API、无头流程、X11/音频/Windows、性能与故障排查）。
- **纯 H 标准库**：[docs/STDLIB.md](../STDLIB.md)（`regex`/`datetime`/`log`/`httpc`；本教程未深入，可作为后续阅读）。
- **FFI/后端/调试/LSP**：[docs/FFI_DESIGN.md](../FFI_DESIGN.md)、[docs/X64_BACKEND.md](../X64_BACKEND.md)、[docs/WINDOWS_BACKEND.md](../WINDOWS_BACKEND.md)、[docs/DEBUG.md](../DEBUG.md)、[docs/LSP.md](../LSP.md)、[docs/CHANGELOG.md](../CHANGELOG.md)。
- **可运行的真实代码**：[examples/](../../examples/)（hello/fizzbuzz/errors/shapes/json_tool/http_server/http_client/gui_demo/games）、[tests/run/](../../tests/run/)（每个特性一个 `*.hydro` + `.out` 金标）、[tests/test_blocks/](../../tests/test_blocks/)（测试块）、[tests/games/run_game_tests.py](../../tests/games/run_game_tests.py)（图形/资源/示例校验）。
- **遇到编译器诊断**：先读错误信息的 `= help:` 行；`./build/hydrogen check 文件.hydro` 可以只做前端检查；需要复现时把最小代码和完整命令一起记下来。

## 已知文档偏差（编写本教程时实测）

教程以 `./build/hydrogen` 的实际行为为准。编写时发现仓库现有文档中以下段落与 1.2.0 编译器不一致（1.4.26 复验仍成立），阅读时请注意：

- **README §4.7** 仍写着“trait 是静态分派……没有 `dyn Trait`”“不支持关联类型、泛型 trait 方法”；实际 1.2.0 支持 `dyn Trait`、关联类型和泛型 trait 方法（静态分派）——见 [SPEC §7.1/§7.2](../SPEC.md) 与 `tests/run/dyn_trait_basic.hydro`、`assoc_types_basic.hydro`、`generic_trait_methods.hydro`（均已用本编译器运行通过）。本教程第 4 章按实际行为讲解。
- **README 开头/部分历史条目、SPEC §8「Set<T>」、SPEC §14.7** 对 `Set<T>`、数组模式、系统钩子（`raw_alloc` 等）在 `x86_64-linux` 上是否支持有互相矛盾的表述。实测 1.2.0 与 1.4.26 用 `--target=x86_64-linux` 可以编译这些程序；`x86_64-windows` 明确拒绝。第 5 章的速查表按实测填写。
- **README §1 与 `examples/gui_demo.hydro` 头部注释**称帧循环“不分配 H 堆内存”。按源码，这适用于 Windows 窗口循环、`--headless` 和 `--bench`（走 `demo_fb_scene` + 常驻 Canvas）；便携 X11 窗口路径（`demo_windowed_portable`）仍每帧用 `demo_scene` 生成 `GfxCmd` 列表和字符串。第 6 章 6.5 节按实际代码说明；游戏示例的每帧小分配见 `docs/GAME_DEV.md` §11。
- **Map 键类型**：普通（非泛型）`Map` 的键在编译期被限制为 `Int`/`Float`/`Bool`/`String`；但泛型函数里的 `Map<T, V>` 以结构体等可比较类型实例化在当前编译器上可以编译运行（SPEC §3 的“泛型键在实例化时检查”）。入门请坚持用四种基本键，第 2 章“常见错误与坑”有说明。
- **`docs/STDLIB.md`** 提到 `httpc` 依赖的 TCP 内建在 `x86_64-windows` 上尚不可用，而 README 的 Windows 章节称 Winsock2 TCP 已实现（W3）；本教程未在 Windows 上验证 L1 标准库，使用前请以实际目标与测试为准。

如果你发现新的不一致，欢迎按“最小复现 + 编译器版本 + 实际输出”的方式反馈；在修正文档前，请以 `./build/hydrogen` 的行为和 [SPEC](../SPEC.md) 的最新描述为准。

---

准备好了？从 [第 1 章：入门](01-getting-started.md) 开始，或者先运行 `python3 tests/learn/check_learn_examples.py` 确认环境正常。
