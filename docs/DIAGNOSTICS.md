# H 诊断码与机器可读诊断（1.2–1.6 阶段）

H 的编译/加载错误现在带**稳定的分类诊断码**（`H0xxx`）。诊断码按错误类别划分，不随版本重编号；默认人类可读输出：

```
path.hydro:2:18: error: [H0200] type mismatch: expected Int, found String
      let x: Int = "hi"
                   ^
  = help: types must match exactly; use to_float()/to_int()/str() conversions
```

- 诊断码与 `help` 提示由统一的分类器 `classifyDiagnostic`（`src/common.cpp`）根据错误消息生成。
- 具体解释用离线命令 `hydrogen explain <code>`（或 `hydrogen explain <topic>`），全部内置在编译器单二进制中。
- 分类经 `tests/compile_fail/` 全部 261 个失败夹具验证（每个夹具都命中明确类别，无 H0900 兜底），测试见 `tests/tools_cli/run_tooling_tests.py`。

## 显示语言与颜色（1.6.0）

- **`lang`**（`en` 默认 / `zh-CN`）：通过 `hydrogen config set lang zh-CN`、项目 `hydrogen.toml [compiler] lang = "zh-CN"`、环境变量 `HYDROGEN_LANG` 或命令行 `--lang zh-CN` 设置；优先级 CLI > 环境 > 项目 > 全局 > 默认。中文模式下人类标签为 `错误:`/`帮助:`，全部诊断码的 help 与**常见错误消息**翻译为中文；未覆盖的消息回退英文（分类码始终基于英文消息）。JSON 的 `message`/`help` 同样本地化，`code`/`severity`/`file`/`line`/`column`/`source` 不变，`title` 沿用既有中文标题。
- **`color`**（`auto` 默认 / `always` / `never`）：人类诊断可着色（标签红色加粗、help 标签青色）；`auto` 仅在 POSIX stderr 为终端且未设置非空 `NO_COLOR` 时启用，Windows 控制台 `auto` 关闭（可用 `always`）；JSON 永不着色。
- 完整设置列表、优先级、配置文件位置与别名见 [SETTINGS.md](SETTINGS.md)。`hydrogen explain` 内容本身为中文；`hydrogen help`、`fmt`/`tour`/`explain`/`doc`/`config`/`doctor` 的 `--help` 及 `explain --list` 提示自 1.6.1 起随 `lang` 切换中文；未覆盖的 CLI 参数错误保持英文。

## 诊断码表

| 码 | 类别 | 典型消息 |
|---|---|---|
| `H0001` | 文件 / IO / 项目 | `cannot open file`, `cannot resolve import`, `hydrogen.toml` 配置/依赖问题 |
| `H0002` | 命令行用法 | `unknown command`, `--target requires a value`, `unknown target` |
| `H0100` | 语法错误（通用） | 语法解析失败 |
| `H0101` | 意外的 token / 字符 | `unexpected character '…'`, `unexpected token` |
| `H0102` | 字面量/注释未闭合 | `unterminated string literal`, `unterminated block comment` |
| `H0103` | 缺少或多余分隔符 / 期望 token | `expected ')'`, `expected '{'`, `expected ';' …` |
| `H0104` | 非法字面量 | `invalid integer literal`, `invalid \u escape in string` |
| `H0200` | 类型不匹配 | `type mismatch: expected Int, found String`, `expected Unit, found Int` |
| `H0201` | 运算符不适用于操作数 | `operator '==' is not defined …` |
| `H0202` | 参数个数 / 格式占位符不匹配 | `format string expects 2 argument(s), got 1`, `expects 1 argument(s), got 2` |
| `H0203` | `?` 错误类型不匹配 | `'?' error type mismatch` |
| `H0204` | 值/类型不满足格式或容器要求 | `value of type Mutex<Int> cannot be formatted`, `Set element type must be equality-comparable…`, `map key type must be …` |
| `H0300` | 未知标识符 / 类型 / trait | `unknown identifier 'x'`, `unknown trait '…'` |
| `H0301` | 类型没有该字段 / 方法 / 关联项 | `no method 'push' on type 'Box<Int>'`, `struct 'P' has no field 'z'`, `ambiguous associated type 'Out' for type 'A' (declared by traits 'Convert<Int>', 'Convert<String>'); use '<Foo as Trait>::Out'` |
| `H0302` | 重复定义 | `duplicate function 'f'`, `is already implemented for 'P'` |
| `H0303` | 不可变绑定 / 需要 `var` | `'x' is immutable`, `'x' is being iterated over by an active for loop` |
| `H0304` | 保留名 / 位置不合法的语句 | `type name 'Map' is reserved`, `return is only allowed inside a function` |
| `H0400` | match 未穷尽 | `non-exhaustive match` |
| `H0401` | 不可达模式分支 | `unreachable match arm` |
| `H0402` | 模式类型 / 绑定错误 | `struct pattern cannot match …`, `duplicate pattern binding 'x'`, `or-pattern bindings are not supported yet` |
| `H0403` | for / range 用法错误 | `for loop expects an Array, String, or range …`, `range expressions are only allowed directly in for loops` |
| `H0500` | trait 实现 / 约束错误 | `does not implement trait 'Show'`, `does not implement trait 'Convert<String>' required by 'T'`, `cannot coerce trait object 'dyn A' to 'dyn X'`, `trait impl for 'Greeter' is missing method 'name'`, `method 'f' must take self`, `trait 'Convert<Int>' is already implemented for 'A'`, `impl of trait 'Sub' for type 'A' requires trait 'Convert<Int>' to be implemented too` |
| `H0501` | trait 非对象安全（`dyn Trait`） | `not object safe: method 'convert' is generic`, `not object safe: generic traits cannot be used as trait objects; use a generic type parameter with a trait bound instead` |
| `H0502` | 递归值类型 | `recursive value type is not supported (break the cycle with Box<T>)` |
| `H0503` | 泛型 / 类型参数错误 | `type 'Mutex' expects 1 type argument, got 0`, `trait 'Convert' expects 1 type argument, got 0`（泛型 trait 实参缺失/过多；trait 不再拒绝泛型参数） |
| `H0600` | extern / FFI 错误 | `unknown extern ABI 'stdcall'`, `extern functions cannot have a body`, `attribute '#[link_name]' is only supported on extern functions` |
| `H0601` | 属性 / 全局钩子错误 | `duplicate #[panic_handler] attribute`, `panic handler 'on_panic' must have signature 'fn(String) -> Never'`, `global allocator function 'make_alloc' must take no parameters` |
| `H0700` | unsafe / 裸指针错误 | `dereferencing a raw pointer is unsafe and requires an unsafe block or unsafe fn`, `volatile read through a raw pointer is unsafe …` |
| `H0701` | 原子 / 同步原语用法错误 | `invalid ordering for atomic load: 'Release' …`, `Condvar.wait expects a MutexGuard, found Int` |
| `H0800` | 常量 / 编译期求值错误 | 常量初始化错误、`cannot compute size_of of type 'T' at compile time …` |
| `H0801` | 超出编译器限制 | 嵌套/递归/import/实例化上限 |
| `H0802` | 当前目标不支持的特性 | `… is not supported yet` / 平台能力矩阵拒绝项 |
| `H0900` | 内部 / 未分类错误 | `internal error …` |
| `H0901` | 宿主 / 子进程运行错误 | `cannot execute …`；Linux 宿主上 `cannot run an x86_64-windows PE executable on this host`；Windows 宿主上 `cannot run an x86_64-linux ELF executable on this Windows host` / `cannot execute` 等 |

> 说明：分类依据错误消息模式（编译器各阶段以英文稳定消息为主）；如出现未分类消息会归入 `H0900`，请报告并补充规则。模式顺序与完整规则在 `src/common.cpp::classifyDiagnostic`。
> 细节：`expected X, found Y` 根据 `found` 后的 token 区分——类型名（大写字母/`Self`/`fn(`/`dyn `/`_`）归 `H0200`，语法 token（`'}'`、`identifier`、`end of file`、`expression` 等）归 `H0103`；后端前缀 `x64 backend: `/`native backend: ` 若消息含 `not supported`/`unsupported` 归 `H0802`，否则剥离前缀后按内容分类；`'?' error type mismatch` 归 `H0203`。
>
> 泛型 trait 相关诊断（2027-01-01）：实参缺失/过多（`trait 'Convert' expects 1 type argument, got 0`）归 `H0503`；`dyn` 泛型 trait（`trait 'Convert' is not object safe: generic traits cannot be used as trait objects; ...`）归 `H0501`；约束不满足/重复或重叠 impl/supertrait 证明失败（`does not implement trait 'Convert<String>' required by 'T'`、`trait 'Convert<Int>' is already implemented for 'A'`、`impl of trait 'Sub' for type 'A' requires trait 'Convert<Int>' to be implemented too`、`ambiguous trait method ... add a type annotation to select one`）归 `H0500`；`trait 'Convert' has no associated type` 等沿用既有 `H0503`/`H0301` 规则。详见 [SPEC_2.0_DELTA.md](SPEC_2.0_DELTA.md) §8。
>
>
> async/await 相关诊断（2027-01-01）：`main() cannot be async` 与 `'.await' is only allowed inside async functions` 归 `H0304`；`async methods are not supported yet; use an async free function` 归 `H0802`（后续 unsupported 分支）；对非 `Task<T>` 使用 `.await` 归 `H0200`（`type mismatch: expected Task<...>, found ...`）；`async functions cannot be extern` 等限制沿用既有消息/分类。详见 [SPEC_2.0_DELTA.md](SPEC_2.0_DELTA.md) §5 与 [SPEC.md](SPEC.md) §8。
> const 泛型相关诊断（2027-01-01）：`const generic parameter 'N' must have type Int` 归 `H0200`；`const generic parameters are only supported on structs, functions, methods and impl blocks` 归 `H0503`；`generic function 'twice' has const generic parameters; call it with explicit type and const arguments` 归 `H0503`；`const argument for parameter 'N' must be a non-negative integer literal or integer constant` 归 `H0800`；方法级 const 参数（`const generic parameters on methods are not supported yet`）与 trait impl/方法声明中的 const 参数（`... are not supported on trait impls` / `... on trait methods`）归 `H0802`；`main() cannot be generic` 归 `H0304`；const 实参个数错误报 `type 'Buf' expects N type argument(s) and M const argument(s), got K`（`H0503`）；类型身份不符（`type mismatch: expected Buf<Int, 9>, found Buf<Int, 8>`）归 `H0200`。详见 [SPEC_2.0_DELTA.md](SPEC_2.0_DELTA.md) §3 与 [SPEC.md](SPEC.md) §6.1。

## 机器可读诊断：`--message-format=json`

`check` / `build` / `run` / `test` 支持 `--message-format json`（也可写 `--message-format=json`）；默认 `human`。`json` 模式下每条诊断向 **stderr** 输出一行 JSON（NDJSON），普通 stdout 输出保持不变：

```json
{"severity":"error","code":"H0200","title":"类型不匹配（type mismatch）","message":"type mismatch: expected Int, found String","file":"/abs/path/bad.hydro","line":2,"column":18,"source":"    let x: Int = \"hi\"","help":"types must match exactly; use to_float()/to_int()/str() conversions"}
```

字段：
- `severity`: 目前恒为 `"error"`；
- `code`: 诊断码（`H0xxx`）；`title`: 中文短标题；`message`: 错误消息（`lang=zh-CN` 时常见消息为中文，未翻译回退英文）；
- `file` / `line` / `column`: 位置（1 基；加载错误可能为文件第 1 行 1 列）；
- `source`: 出错源码行（截断后的单行文本，可空）；
- `help`: 一行修复建议（可用 `hydrogen explain <code>` 获取详细解释）。

约定与示例：

```bash
hydrogen check src/main.hydro --message-format=json 2> diag.ndjson
hydrogen run src/main.hydro --message-format=json -- args...
hydrogen test tests --message-format=json
hydrogen explain H0200
hydrogen explain H0200 --json
hydrogen explain --list
hydrogen explain mutability
```

注意：
- `--message-format=json` 只改变**诊断输出格式**（stderr），不改变退出码、不改变程序输出 stdout；成功时 `check` 仍打印 `ok: <file>`、`test` 仍打印测试输出。
- `test` 模式下每个失败文件可能产生多条 JSON 行，逐行解析即可。
- `hydrogen lsp` 不受影响（LSP 自身用 JSON-RPC 诊断）。
- 运行时 `panic` 文本不变（`panic: <msg>` 到 stderr，退出码 101），不属于编译诊断；评测/自动化按退出码与 stderr 判断。

## 离线解释：`hydrogen explain`

- `hydrogen explain --list` 列出全部诊断码与主题；`--list --json` 输出机器可读列表。
- `hydrogen explain <code>` 打印该码的说明、常见原因、修复方法与示例（中文）；`--json` 输出 `{"code","title","text"}`。
- `hydrogen explain <topic>` 支持主题：`mutability`, `value-semantics`, `strings`, `memory`, `closures`, `match`, `option-result`, `testing`, `modules`, `ffi`, `gui`, `agent`。
- 未知代码/主题退出码 1 并给出提示；全部内容内嵌在单二进制中（离线可用）。

## 文档注释与 `hydrogen doc`

- 在声明前用 `///` 写文档注释（连续行合并，空行分隔段落）；文件顶部 `//!` 为模块文档。
- `hydrogen doc [--format markdown|json] [--out FILE] [file.hydro|dir ...]` 扫描 `fn`/`struct`/`enum`/`trait`/`const`/`type`/`impl`/方法/`test`/`extern fn` 并输出签名+文档+位置。
  - 无路径参数时：当前项目根（找到 `hydrogen.toml`）或当前目录递归；自动跳过 `.hydrogen`、`target`、`.git`、`node_modules`。
  - JSON：单行 `{"symbols":[{"name","kind","signature","doc","file","line","documented"}]}`，适合 Agent 检索。
  - Markdown：按文件分节，每符号含签名代码块与文档正文。
  - `impl` 内的方法显示为 `Type::method`（对象继承自 `impl Trait for Type` 时取 `Type` 部分）。
- 文档注释不影响编译（词法器视为普通 `//` 注释）；`///` 与 `#[...]` 属性可在声明前同时存在。

## 相关命令

- `hydrogen doctor`：检查运行环境（版本、宿主平台、默认目标、项目识别、PATH、gcc/qemu/git 可用性）。
- `hydrogen tour`：交互式课程（10 节；`--list`、`--lesson N`、`--dir DIR`、`--self-test`）。
- `hydrogen new <name> --template basic|cli|lib`：项目模板。

## 测试

`tests/tools_cli/run_tooling_tests.py` 覆盖：
- 诊断码全量分类检查（对 `tests/compile_fail/*.hydro` 逐个以 JSON 模式运行并校验码有效、非 H0900、与 JSON 格式规范一致）；
- 人类与 JSON 诊断格式（含 `[Hxxxx]`、`help` 行、JSON 字段、退出码）；
- `explain` 的列表/代码/主题/未知输入/JSON 输出；
- `doc` 的 Markdown/JSON 输出（模块文档、结构体、方法 `Type::method`、多行签名）；
- `doctor`、`tour --list`/`--self-test`、`new --template cli|lib` 的可运行性。

运行：

```bash
python3 tests/tools_cli/run_tooling_tests.py
```
