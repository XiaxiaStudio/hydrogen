# LSP（`hydrogen lsp`）能力说明与限制

实现位于 `src/lsp.cpp`（stdio JSON-RPC，复用 Lexer/Parser/Sema 与 `src/hjson.hpp`）。
本文件记录 0.5.x L0/L1 工具链切片的 LSP 增强，供同步 SPEC/COMPILER 文档参考。

## 已实现

- **成员补全（`.`）**：按接收者表达式类型返回
  - 结构体字段（泛型字段按接收者类型参数替换）；
  - 固有 `impl` 方法、具体类型的 trait impl 方法（含 trait 默认方法注入）、`dyn Trait` 方法、
    带 trait bound 的泛型类型参数/关联类型投影方法；
  - 内建方法表：`String`、`Array`、`Map`、`Option`、`Result`、`Box`、`Iterator`、`Range`、
    `Json`、`Channel`、`JoinHandle`、`Mutex`/`MutexGuard`、`RwLock`/`RwReadGuard`/`RwWriteGuard`、
    `Condvar`、`Once`、`Int`/`Float`/`Bool`、裸指针；
  - 支持局部变量、参数、`self`、字段/调用链、索引、`?`、结构体字面量调用结果等接收者；
  - 未知接收者/类型变量返回空；按已输入前缀过滤；每个补全项带 `textEdit` 替换范围。
  - 实现方式：在光标处临时插入探针成员（`__lsp_probe__`）并补齐未闭合括号后重新解析/分析，
    从探针表达式的接收者节点读取类型（不依赖完美类型检查的后续语句）。
- **模式绑定与作用域补全**：`let`/`var`、`for`、`if let`、`while let`、`match` 分支（含结构体模式
  简写/嵌套/`..`）、lambda 参数；按词法作用域过滤（分支/循环变量不泄漏到作用域外）。
  模式绑定保留 hover（`name: Type`）与 definition。
- **结构体字面量/模式字段补全**：`Point { ... }` 内补全字段（排除已填写字段），支持不完整/未闭合源码。
- **`::` 路径补全**：用户 enum 变体（`Color::`、`Ordering::`）、结构体/枚举的关联函数（静态 `impl` 方法）、
  trait 关联类型（`Trait::`）、`Self::`（所在 impl/trait 的关联类型与静态方法）、
  内建 `Option::Some/None`、`Result::Ok/Err`、`Box::new`、`Mutex::new`、`RwLock::new`、
  `Condvar::new`、`Once::new`。
- **文档符号（`documentSymbol`）**：分层 `DocumentSymbol[]`（`range`/`selectionRange`/`detail`/`children`），
  覆盖 import、const、type alias、struct+字段、enum+变体、trait+方法+关联类型、
  impl 容器（`impl Type` / `impl Trait for Type`）+ 方法 + 关联类型绑定、test 块、顶层函数。
- **重命名（`prepareRename`/`rename`）**：
  - 顶层函数/结构体/枚举/trait/const/类型别名：沿 import 可达的 `.hydro` 文件收集声明与引用，
    返回按文件分组的 `WorkspaceEdit.changes`（仅 `.hydro` 文件，编辑按行列排序去重）；
  - 局部变量/参数/模式绑定/`for` 变量/lambda 参数：在顶层函数、impl/trait 方法、test 块、
    const 内 lambda 中做词法作用域感知重命名；
  - 非可重命名目标（关键字、内建函数/类型、字段/方法/枚举变体引用、非法位置）返回 JSON-RPC 错误
    （`-32602`）并带明确消息；非法新名字（非标识符/关键字）同样报错。
  - 顶层重命名不会改枚举变体名、字段名、方法名或 `.`/`::` 后的名字。
- **健壮性**：畸形/不完整源码不崩溃；成员/字段/模式绑定补全通过“探针 + 补全括号”恢复声明并尽力分析；
  分析失败时通过安全类型视图（不引用已销毁的内建 `Option`/`Result`/`IterPair`/`Indexed` 声明）生成
  hover/补全文本；请求分发捕获异常并继续服务。

## 限制

- 成员/模式补全依赖光标之前（以及声明部分）能被解析/注册；若同一文件中光标之前存在语法或语义错误
  导致接收者类型无法解析，则返回空而不是猜测类型。
- `let` 解构 / 元组在当前语言中不存在；模式支持范围以 parser 现有模式语法为准。
- 暂不支持字段/方法/枚举变体/关联类型的重命名（返回明确错误）；暂不支持跨文件局部变量。
- 跨文件重命名读取的是 import 依赖的磁盘内容（当前打开但未保存的依赖缓冲区不参与），
  仅当前文档使用内存文本。
- 本基线语言没有关联常量与 `String::`/`AtomicU32::` 静态函数；`Type::` 补全对任何已声明
  enum/struct/impl 生效（后续新增的 `Ordering`/原子类型等会自动覆盖）。
- 仍为全量同步（`textDocumentSync=1`），无增量同步/code action/语义 token。

## 测试

- `tests/lsp/run_lsp_tests.py`：33 项扩展检查（可单独运行，也由 `tests/run_tests.py` 调用）。
- `tests/lsp/fixtures/{lib,extra,app}.hydro`：跨文件重命名夹具（2–3 文件、import 传递）。
- 加上 `tests/run_tests.py` 原有 13 项 LSP 检查，共 46 项 LSP 检查；
  `python3 tests/run_tests.py` 共 525 项通过。
