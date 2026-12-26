# Hydrogen 2.0 规范增量（草案）

> 状态：**M0 规划草案（2026-12-26）**；基线 [SPEC.md](SPEC.md) v1.2.0。本文件只记录 2.0 拟新增/调整的语义方向与**待冻结决策**，**尚未实现**，也不是最终规范；每项在进入对应里程碑前必须先冻结语法、语义、诊断码与测试。
>
> 全局原则：**保持 1.x 语言向后兼容**——新增能力走新增语法/新内建/新 trait，不改变既有 `.hydro` 程序的含义。任何破坏性变更必须先在 [DEPRECATIONS.md](DEPRECATIONS.md) 登记、经历弃用周期并配套迁移说明。

## 1. 通用新增：泛型约束与 trait 能力

状态：Proposed；优先级高；改动面：parser/type/sema/codegen/LSP/fmt/doc。

- **`where` 约束**：允许在 `fn`/方法/结构体/枚举/trait/impl/类型别名上写
  `where T: Trait, U: Trait<Int>`；与现有参数内 bound 语法等价，可混用；冲突/未知类型参数给出明确诊断（沿用 `H0xxx` 分类，新增码在实现前登记）。
- **泛型 trait 参数**：`trait Convert<T> { fn convert(self) -> T; }`；impl 与 bound 中可写 `Convert<Int>`；静态分派保持单态化；`dyn Convert<Int>` 按现有 `dyn Trait` 规则判断对象安全（方法接收者不能是泛型/无 `self` 等）。
- **泛型参数上的 trait 约束**：`struct Pair<T: Show, U: Show>` / `enum ...` 允许；枚举/结构体类型参数当前限制补齐。
- **supertrait**：`trait Sub: Super { ... }`；实现 `Sub` 必须能证明 `Super`；`dyn Sub` 可向上强转为 `dyn Super`（若对象安全）；方法解析按现有优先级。
- **关联类型默认值**：`trait Iter { type Item = Int; ... }`；impl 未指定时使用默认；指定则按现有投影规则检查约束。
- **明确不做**：高阶类型（HKT）、依赖类型、const 泛型表达式求值（见 §3 的受限 const）。

验收：新增语法有 fmt/LSP/doc/SPEC 更新与金标；既有 618 项端到端与 307 项 x64 不回归；编译失败用例覆盖非法约束/循环约束/对象安全。

## 2. `impl Trait`

状态：Proposed；依赖 §1；建议 M3 实施（不阻塞 M1/M2 自举最小集）。

- **参数位置**：`fn f(x: impl Show)` 等价于匿名类型参数 `fn f<T: Show>(x: T)`；可与显式泛型参数混用；`impl Trait` 参数是泛型参数（单态化），不可在同一函数中以不同具体类型复用同一个匿名参数（每个 `impl Trait` 独立）。
- **返回位置**：`fn make() -> impl Show` 返回不透明具体类型；调用方可使用 trait 约束内的方法，不可依赖具体类型名与未约束方法；编译器在单态化/具体调用点解析真实类型。是否允许 `-> impl Trait + ...` 多约束、是否与 `dyn Trait` 互转，待 M3 前冻结。
- **需同步**：类型打印/诊断（`impl Trait` 的保存格式）、LSP hover/completion、doc、方法解析与 trait 对象安全规则；与现有闭包/泛型推断交互（返回类型推断边界）。
- **开放问题**：是否需要 `impl Trait` 作为关联类型值（TAIT）——**暂不做**（2.x）；`impl Trait` 在结构体字段/类型别名中——**暂不做**。

## 3. 显式类型实参与 const 泛型

状态：Proposed；优先级中；需 parser 消歧与类型推断协作。

- **显式类型实参**：建议语法 `f::<Int>(x)`、`Type::<Int>::method(x)`（以 `::<...>` 与路径 `::` 区分）；用于当前只能由期望类型推断的泛型调用/构造器（如 `Option::None::<Int>`、`Map::<String, Int>::new()`）；无类型实参时保持 1.x 推断行为。
- **const 泛型**：
  - 建议最小集：`struct Buf<T, const N: Int>`、`fn fill<T, const N: Int>(...)`、`impl<T, const N: Int> ...`；实参为整数字面量或可见 `const` 整数值/简单整型常量表达式；`N` 在函数体内可作 `Int` 值使用（如作为数组长度约束参数），用于布局/单态化 key。
  - 限制（首版）：仅 `Int` 常量；不允许 const 字符串/浮点/结构体；不允许 const 泛型默认值（M3 前决定）；不能以 const 泛型参数做递归类型构造（单态化深度上限沿用现有机制）。
  - 需冻结：常量表达式语法/求值范围、错误码、fmt 输出、与 `Array` 内建类型的关系（不替换内建 `Array`，仅用户泛型结构体/函数可用）。
- 验收：显式实参可修复推断歧义；const 泛型结构体/函数单态化输出与手写特化等价；非法实参/溢出/非 const 表达式诊断清晰；不改变既有无显式实参代码的解析/类型推断。

## 4. 用户自定义 `Iterator` / `IntoIterator`

状态：Proposed；高风险，M3 设计门；与现有内建迭代器协议的关系需先冻结。

- 现状：`Iterator<T>` 是内建惰性状态机（堆状态 + `next_fn`/`clone_fn`），`for` 只接受 `Array`/`String`/`Iterator`/范围；不能由用户实现 trait 给自定义类型接入 `for`。
- 方向：引入用户可见的 `Iterator`/`IntoIterator` trait（或明确保留内建 `Iterator<T>` 并通过新 trait 适配），使用户类型可被 `for` 消费；要求：
  - 不破坏已有内建 `Iterator<T>` 适配器/方法（`map`/`filter`/`collect` 等）与 1.x 程序。
  - 状态推进语义必须与 H 值语义兼容（当前方法接收者 `self` 只读；需要决定是否引入可变接收者 `mut self`（方法内可变）或函数式 `next(self) -> Option<(Item, Self)>`）。
  - 单个集合被反复迭代/嵌套迭代/闭包捕获/`?` 早退行为一致；不得引入隐藏引用或破坏 GC 可见性。
- 待冻结决策：接收者可变性语法；`Iterator` 与 `Iterator<T>` 命名冲突处理；`for` 的 desugar 规则；与 `dyn Trait`/泛型约束的组合；GC/克隆开销；LSP/fmt/doc。
- **未冻结前不实现**；先以设计文档 + 测试矩阵评审。

## 5. 基础 `async/await` 与结构化并发

状态：Proposed；2.0 仅做**最小可用集**；完整生态（async 标准库、第三方运行时、async trait 全矩阵）留 2.x；建议 M3 设计门。

- 目标：支持 `async fn`、`.await`、以及结构化并发的任务取消/超时/`select`（最小集：`join`/`cancel`/`timeout`），与现有线程/Channel 并发共存；不引入 GC 不安全的栈/引用逃逸。
- 建议（待冻结）：`async fn f(x: T) -> R` 返回可等待任务/状态机值；`.await` 只能在 `async` 上下文；顶层/同步代码通过显式 executor/`block_on`（名称/位置待定）驱动；`async` 块可选；取消为协作式（检查点/`select`/超时）；不承诺无栈协程或特定性能指标。
- 关键前置决策：状态机布局与 GC 标记（保守 GC 下如何保证挂起帧引用可达）；单线程 executor 线程池/阻塞 IO 的集成；`Channel`/TCP 的异步适配；错误/panic 传播；无 `async` 代码的二进制/运行时大小不回归（可裁剪模块）。
- 验收（进入实现前）：设计文档 + 取消/超时/panic/GC 压力测试矩阵 + 性能/内存基线；所有 1.x 测试不回归。

## 6. 兼容性与诊断

- 所有新增语法/诊断必须保持 **1.x 源文件无需修改即可编译**（新增保留字需先审计：`where`、`async`、`await`、`const` 等关键字的兼容处理——优先上下文关键字，避免破坏现有标识符）。
- 新诊断码沿用 `H0xxx` 分类体系并在 `docs/DIAGNOSTICS.md`/`explain` 中登记；新特性必须有：正例金标、compile-fail 用例、fmt 幂等、LSP 基础支持、doc 提取、SPEC 更新与 `tests/agent_eval`/learn 文档同步检查。
- 运行 `python3 tests/selfhost/run_selfhost_diff.py`（差分）与 `python3 tests/release_check.py`（全量门禁）作为每个里程碑的回归要求。

## 7. 待确认清单（M0 后跟踪）

| 项 | 建议默认 | 状态 |
|---|---|---|
| `where`/泛型 trait/约束/supertrait/关联类型默认值 | 2.0 做 | 待用户确认 / 进入 M3 前冻结 |
| `impl Trait` 参数/返回 | 2.0 做（M3），TAIT/字段暂不做 | 待确认 |
| 显式类型实参 `::<>` | 2.0 做 | 待确认 |
| const 泛型最小集（仅 Int） | 2.0 做 | 待确认（表达式范围待冻结） |
| 用户 Iterator/IntoIterator | 2.0 先做设计门；实现可 2.0 或 2.x | 高风险待评审 |
| 基础 async/await + 结构化并发最小集 | 2.0 做（M3）；完整生态 2.x | 待确认 |
| 关键字策略 | 上下文关键字优先 | 待确认 |
