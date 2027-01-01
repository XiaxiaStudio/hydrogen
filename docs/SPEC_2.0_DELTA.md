# Hydrogen 2.0 规范增量（草案）

> **2027-01-01 范围重定（方案 2）**：本文件 §1–§5 的语言增量是 `1.5.0` 的交付主体（在 C++ 参考编译器上实现）；H 自举侧移植冻结为实验性/后续目标，不作为 1.5.0 门槛。

> 状态：**M0 规划草案（2026-12-26；M3 首批增量与泛型 trait 参数已实现，2027-01-01）**；基线 [SPEC.md](SPEC.md) v1.2.0。本文件记录 2.0 拟新增/调整的语义方向与**待冻结决策**；部分条目已在 M3 落地（见 §8），其余未实现，本文件也不是最终规范；每项在进入对应里程碑前必须先冻结语法、语义、诊断码与测试。
>
> 全局原则：**保持 1.x 语言向后兼容**——新增能力走新增语法/新内建/新 trait，不改变既有 `.hydro` 程序的含义。任何破坏性变更必须先在 [DEPRECATIONS.md](DEPRECATIONS.md) 登记、经历弃用周期并配套迁移说明。

## 1. 通用新增：泛型约束与 trait 能力

状态：Proposed；优先级高；改动面：parser/type/sema/codegen/LSP/fmt/doc。

- **`where` 约束**：允许在 `fn`/方法/结构体/枚举/trait/impl/类型别名上写
  `where T: Trait, U: Trait<Int>`；与现有参数内 bound 语法等价，可混用；冲突/未知类型参数给出明确诊断（沿用 `H0xxx` 分类，新增码在实现前登记）。
- **泛型 trait 参数**（2027-01-01 已实现，见 §8）：`trait Convert<T> { fn convert(self) -> T; }`；impl 与 bound 中可写 `Convert<Int>`；静态分派保持单态化；`dyn` 泛型 trait 冻结为拒绝（对象安全诊断，见 §8）。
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

- **显式类型实参**：建议语法 `f::<Int>(x)`、`Type::<Int>::method(x)`（以 `::<...>` 与路径 `::` 区分）；用于当前只能由期望类型推断的泛型调用/构造器；无类型实参时保持 1.x 推断行为。**实现状态（2027-01-01）**：函数、枚举构造器/变体、泛型结构体/枚举静态方法、`Box::new`、`Set::new`、`Map::new`（`Map::<K, V>::new()` / `Map::new::<K, V>()`，并支持期望类型推断）已支持；其余内建按需补齐。
- **const 泛型（最小集，2027-01-01 设计冻结并已实现）**：
  - 允许在 **struct、自由函数、固有 impl 块** 的泛型参数表中声明 `const NAME: Int`，且必须写在全部类型参数之后（先类型参数、后 const 参数）；`enum`、`trait`、类型别名、trait impl 与方法级 const 参数不支持（前两者诊断 `const generic parameters are only supported on structs, functions, methods and impl blocks`；trait impl/方法级诊断分别见下）。impl 的 `N` 在其实例方法签名与函数体内可见。
  - 使用处泛型实参按“类型实参在前、const 实参在后”的顺序书写，例如 `Buf<Int, 8>`、`Buf<T, N>`、`fill::<Int, 4>()`、`Buf::<Int, 8>::make(...)`；结构体类型标注、函数显式类型实参、泛型静态方法前缀、类型别名目标均适用。
  - const 实参首版仅接受：**非负整数字面量**、当前可见的 `const NAME: Int` 顶层常量（初始化可由整数/其他 Int 常量和 `+ - * / % << >> & | ^` 等整型表达式构成）、或当前作用域中的 const 泛型参数 `N`（用于把外层 N 传下去）。命名非法实参诊断 `const argument for parameter 'N' must be a non-negative integer literal or integer constant`；负数字面量/浮点/布尔等非类型 token 出现在泛型实参位置由 parser 报 `expected type name` 类语法错误。
  - const 实参必须显式写全：有 const 参数的泛型函数调用不支持推断/省略（报 `generic function 'f' has const generic parameters; call it with explicit type and const arguments`，函数值使用报 `generic function 'f' with const parameters must be called directly`）；泛型静态方法在无 `Type::<...>` 前缀且 impl 带 const 参数时同样无法推断；实例方法从接收者类型绑定 impl 的 const 参数。结构体字面量从期望类型/别名取得 const 实参，无期望类型时报 `cannot infer the const arguments of struct 'Buf'; add a type annotation`。
  - 函数/方法体内的 `N` 可作为普通 `Int` 值使用（如循环上界、算术 `N + 1` 等）；`N` 不是运行时变量/参数，不能赋值，不占调用实参。
  - 类型与单态化：`Buf<Int, 8>` 与 `Buf<Int, 16>` 是不同具体类型；每个 const 实参组合独立单态化（标记/标签包含 const 值）；`size_of`/`align_of` 按字段类型计算（首版不支持用 N 决定内置 Array 长度，故同一 struct 不同 N 的布局相同，但类型身份不同）；不加入内置 `Array<T, N>`，不替换/改变 `Array<T>`。
  - 限制：不允许 const 泛型默认值；`enum`/`trait`/类型别名/trait impl/方法级 const 参数不支持；既有 trait/dyn 规则不变；递归实例化沿用现有深度/实例化上限。
  - 诊断（首版，实测分类）：`const generic parameter 'N' must have type Int` → H0200；`const generic parameters are only supported on structs, functions, methods and impl blocks` → H0503；`const argument for parameter 'N' must be a non-negative integer literal or integer constant` → H0800；`generic function 'f' has const generic parameters; call it with explicit type and const arguments` → H0503；`const generic parameters on methods are not supported yet` / `const generic parameters are not supported on trait impls` / `... trait methods` → H0802；`main() cannot be generic` → H0900；const 实参个数错误使用组合消息 `type 'Buf' expects N type argument(s) and M const argument(s), got K`（H0503）。详见 DIAGNOSTICS。
  - 已同步：parser/AST/types/sema/ARM64+x64 codegen/LSP/fmt/SPEC；测试：`tests/run/const_generics.hydro`（struct/函数/impl/静态与实例方法、K 常量、外层 N 传递、类型别名、`Buf::<...>::make`）+ 9 个 compile_fail 夹具（参数类型、arity、非法 const 实参、类型身份、enum 位置、函数显式实参、struct 字面量推断、方法级 const 参数、main 泛型）。fmt 幂等与 x64 目标已手动验证。
- 验收：显式实参可修复推断歧义；const 泛型结构体/函数单态化输出与手写特化等价；非法实参/溢出/非 const 表达式诊断清晰；不改变既有无显式实参代码的解析/类型推断。2027-01-01 实测：`run_tests` 732/732、tooling 46/46、x64 308/308、fmt 干净；`tests/x64/const_generics.hydro` 同步覆盖 x64 后端。

## 4. 用户自定义 `Iterator` / `IntoIterator`（设计门冻结，2027-01-01）

状态：**设计门已冻结（2027-01-01）**；**1.5.0 不实现用户自定义迭代器**，推迟到 2.x（依赖“可变接收者方法”语言扩展）。实现前需重新评审并补充测试矩阵；现有内建协议与 1.x 程序不受影响。

### 4.1 冻结结论

1. **命名冲突处理**：内建 `Iterator<T>` 类型名保留，不得被 trait/用户类型占用；1.x 所有内建迭代器、适配器与方法（`map`/`filter`/`collect` 等）保持原样。用户迭代器使用新 trait：`trait Iter<T> { fn next(mut self) -> Option<T>; }` 与 `trait IntoIterator<T> { type IterState: Iter<T>; fn into_iter(self) -> Self::IterState; }`（`Iter` 与内建 `Iterator<T>` 不冲突；`IntoIterator` 新名）。
2. **接收者可变性**：`Iter<T>::next` 使用可变接收者 `mut self`（调用位置的迭代器须为 `var`，与 `Map.insert`/`Set.insert` 等 mutating 方法一致）。因此实现前必须先在 SPEC 冻结用户定义类型的 mutating receiver 语义（当前仅内建方法支持）；未引入前 1.5.0 不实现用户迭代器。
3. **`for` desugar**：`for x in expr { body }` 对非内建可迭代类型先解析 `IntoIterator<T>` 并脱糖为：

   ```hydro
   var __it = expr.into_iter()
   loop {
       match __it.next() {
           Some(x) => { body }
           None => break
       }
   }
   ```

   内建 `Array`/`String`/`Map`/`Range`/`Iterator<T>` 快路径保持现有实现与优化；`break`/`continue`/`return`/`?` 在 body 中按普通循环/函数控制流工作；`for` 变量作用域限定在 body；支持嵌套/重复迭代（每次 `into_iter()` 独立取得值语义副本）。
4. **值语义与 GC**：`into_iter(self)` 按值消费（与普通参数一样深克隆/移动规则）；迭代器状态是所有者值（可用 `Box`/`Array`/裸指针等显式堆状态），不引入隐藏引用、悬垂指针或不可见栈帧；`var` 迭代器局部变量位于栈上，保守 GC 可见其持有指针。用户迭代器对象与状态遵循既有深克隆/相等/格式化规则（默认不支持 `==`/格式化，除非用户实现）。
5. **`dyn` / 泛型**：首版不支持 `dyn Iter<T>` 与 `dyn IntoIterator<T>`（可变接收者 + 对象安全交互留待后续）；通过泛型约束与单态化使用。尝试 `dyn` 时按对象安全规则给诊断；不改变现有 `dyn Trait` 规则。
6. **与内建迭代器适配器/`Iterator<T>` 的关系**：首版用户 `Iter<T>` 不自动接入内建 `Iterator<T>` 的 `map`/`filter`/`collect` 适配器，也不把内建 `Iterator<T>` 包装成 `Iter<T>`；`for` 与手写 `.next()` 可用。后续若要桥接，走新适配 trait/方法并保持 1.x 兼容。
7. **LSP/fmt/doc/诊断**：实现时同步补 LSP hover/completion、fmt 幂等、doc 提取与 `H0xxx` 诊断；新增关键字优先上下文处理；测试需覆盖正/负用例、嵌套/早退/值语义/GC 压力。本轮 1.5.0 只冻结本设计，不新增语法/诊断/测试。

### 4.2 推迟理由与风险

- 核心前提是用户定义可变接收者方法与 `for` 协议集成，涉及 parser/types/sema/codegen/LSP/GC 全链路；在 1.5.0 剩余窗口内实现风险高、收益可由显式循环/`Iterator<T>` 内建替代。
- 1.x 兼容硬约束：内建 `Iterator<T>` 名称与适配器已有大量用户；不重命名、不复用该名称作 trait。
- 2.x 实现前需评审：`mut self` 语法与所有权/深克隆交互、`IntoIterator` 的关联类型推断、用户迭代器与 `?`/`Never`/泛型约束的组合、性能与 GC 矩阵。

## 5. 基础 `async/await` 与结构化并发（Frozen + Implemented，2027-01-01）

状态：**已冻结并实现（参考编译器）**。首版明确采用**线程支持的 eager task + 显式等待**模型（非无栈状态机、非工作窃取 executor）；在现有 `spawn`/`Channel`/`JoinHandle` 运行时之上实现，未使用 async 的程序不发射任何 async 运行时函数。

### 5.1 语法与类型

- `async fn f(args...) -> R { body }`（也接受 `unsafe async fn`）；`async` 只在 `fn` 前作为上下文关键字识别，现有名为 `async` 的函数/变量仍可用。仅**自由函数**支持 async；async 方法与 trait 方法、`async` 块/闭包、`async main` 不支持（`async methods are not supported yet; use an async free function` / `main() cannot be async`）。
- 调用 `async fn` 返回 `Task<R>`；`async fn` 在调用时立即启动（eager），**不**等待 body 完成。无返回类型时 `R = Unit`。
- `.await` 仅在 async 函数体内、作为点号后的后缀时识别为等待运算符；1.x 中 `.await` 于其他上下文（以及普通结构体字段名 `await`）保持字段访问语义。对非 `Task<T>` 使用 `.await` 报类型错误（`expected Task<...>, found ...`）；在 async 函数外对 `Task<T>` 写 `.await` 报 `'.await' is only allowed inside async functions`。
- `async fn` 参数在调用时按值快照（闭包按值捕获）；函数体内可使用普通语句、循环、`return`、`match`、`?` 等。
- 泛型与 const 泛型 async fn 可用：`async fn id<T>(x: T) -> T`、`async fn f<const N: Int>() -> Int`；调用与普通泛型函数一致（`id::<String>("x")`、`f::<4>()`，类型参数可推断时省略）。

### 5.2 `Task<T>` 接口（prelude 提供，参照 [SPEC.md](SPEC.md) §8）

- `Task<T>` 是共享句柄式值：复制 `Task` 共享同一任务；任务结果通道是**单消费者**，每个任务的结果只应由 `.await`、`block_on`、`timeout`、`join_all`、`select` 之一消费一次。
- `.await`（async 上下文）与 `block_on(task)`（同步上下文）：等待并返回 `T`；任务失败（panic）或被取消时以原错误消息 / `task cancelled` panic。
- `task.cancel() -> Unit`：协作式取消请求；在任务入口与每个 `.await` 检查点生效；若任务正在 `.await` 子任务则同时 `child.cancel()` 级联，然后 panic("task cancelled")。CPU 长计算不会被打断；取消后结果可能仍为 `Ok`（若在检查点前完成）。
- `task.timeout(ms: Int) -> Option<T>`：轮询（1 ms 间隔）；成功完成返回 `Some(v)`；失败/取消按错误消息 panic；`ms <= 0` 表示不超时；超时后请求取消该任务并立即返回 `None`（不等待任务退出）。
- `join_all(tasks: Array<Task<T>>) -> Array<Result<T, String>>`：按输入顺序等待并收集每个结果，不因单个失败 panic。空数组返回空数组。
- `select(tasks: Array<Task<T>>) -> Option<TaskResult<T>>`：轮询（1 ms 间隔），返回第一个已完成任务的结果并**消费**它；`TaskResult<T> { index: Int, result: Result<T, String> }`（定义在 prelude，`index` 为输入下标）；空数组立即 `None`；不取消其余任务。已被 `select` 消费的任务不可再次等待。
- 任务失败传播：worker panic 由 watcher 线程通过内部 `__join_capture`（runtime `h_rt_thread_join_capture`）捕获并写成 `Err(message)`；panic 跨多个 `.await`/任务链逐级传播，最终由 `block_on`/`.await` panic 或由 `join_all`/`select` 以 `Result::Err` 返回。

### 5.3 运行时模型与 GC

- 实现：async fn 在 sema 中降糖为普通函数 `fn f(...) -> Task<R> { __task_spawn::<R>(|__cancel: Channel<Bool>| -> R { <body> }) }`；`.await` 在 parser 中降糖为内部 `__await_check(task, __cancel)` 调用。prelude 定义 `Task<T>`、`TaskResult<T>`、`__task_spawn`、`__wait_result`、`__await_check`、`block_on`、`join_all`、`select` 与 `impl<T> Task<T> { cancel, timeout }`；`__join_capture` 为新内部 builtin（不暴露运行时新原语，复用现有线程/Channel/JoinHandle API）。
- **每个任务使用 2 个 OS 线程**（worker 运行 body；watcher 等待并捕获 worker panic），任务完成后 worker 被 watcher join，watcher 自身结束（detached）。等待/超时/select 以 `sleep_ms(1)` 轮询；这是首版的性能/资源代价，不承诺高性能或低线程数。
- 状态机/栈安全：没有无栈状态机、没有引用逃逸；任务参数在启动时按值克隆进闭包，结果通过 `Channel<Result<T,String>>` 传递；任务线程存活期间运行时 GC 不触发（与 `spawn` 相同）；Task 句柄/通道/结果均为堆对象，线程全部退出后按保守 GC 规则可达性回收。线程栈仍为 1 MiB mmap、不回收。
- 与现有线程/Channel 并发共存；Channel 的 `send/recv` 等阻塞操作在 async 任务中仍会阻塞该 worker 线程（首版无异步 IO adapter；`Channel`/TCP 适配留后续版本）。

### 5.4 验收与测试

- 正例：`tests/run/async_basic.hydro`（await、泛型/const 泛型 async、早期 return、值捕获、`block_on`、`join_all`、`select` 空/非空、`timeout` 成功/超时、取消级联、panic 捕获为 `Result::Err`）；`tests/run/async_gc_stress.hydro`（16 个任务/多轮分配 + GC 触发）；`tests/run/async_panic.hydro`（panic 跨父子任务传播到进程退出码 101）。
- 负例：`async_main`、`async_method`、`await_outside_async`、`await_non_task`。
- x64：`tests/x64/async_basic.hydro`；ARM64/x64 实测输出一致；`x86_64-windows` 目标构建通过，且同一 `async_basic` 可执行文件在真实 Windows Server 2022（winsrv）上运行输出与 ARM64 金标完全一致（2027-01-01 云端复核）。
- 兼容性：未使用 async 的既有测试全部通过；`.await` 与 `async` 保持上下文相关；预置 `Task`/`TaskResult` 与内部 `__` 名称为保留名（用户定义同名会报重复定义）。
- 已知限制（明确留到后续版本）：async 方法/trait 方法、async 块/闭包、状态机/无栈协程、异步 IO/TCP adapter、`select` 多路复用/取消安全析构（H 无 Drop）、任务结果多消费者、公平调度/无锁 executor、任务线程资源回收（watcher detached、线程栈不回收）。`select` 轮询间隔 1 ms；`.timeout` 遇到任务 panic 仍 panic。
- 验证记录（2027-01-01）：参考 `tests/run_tests.py` **742/742**、`tests/tools_cli/run_tooling_tests.py` **46/46**、`tests/x64/run_x64_tests.py` **309/309**、`fmt --check --quiet` 干净；`tests/x64/async_basic.hydro` 与 ARM64 输出一致；`x86_64-windows` 目标构建通过，真实 Windows 运行 `async_basic` 输出一致；`tests/compile_fail` 261 个夹具全部命中已登记类别（无 H0900）。性能基线（ARM64 宿主）：32 个空任务 `join_all` 内部 elapsed ≈2 ms、进程墙钟 ≈11 ms（`monotonic_ms` 采样，仅作首版参考）。

## 6. 兼容性与诊断

- 所有新增语法/诊断必须保持 **1.x 源文件无需修改即可编译**（新增保留字需先审计：`where`、`async`、`await`、`const` 等关键字的兼容处理——优先上下文关键字，避免破坏现有标识符）。
- 新诊断码沿用 `H0xxx` 分类体系并在 `docs/DIAGNOSTICS.md`/`explain` 中登记；新特性必须有：正例金标、compile-fail 用例、fmt 幂等、LSP 基础支持、doc 提取、SPEC 更新与 `tests/agent_eval`/learn 文档同步检查。
- 运行 `python3 tests/selfhost/run_selfhost_diff.py`（差分）与 `python3 tests/release_check.py`（全量门禁）作为每个里程碑的回归要求。

## 7. 待确认清单（M0 后跟踪）

| 项 | 建议默认 | 状态 |
|---|---|---|
| `where`/泛型 trait/约束/supertrait/关联类型默认值 | 2.0 做 | 已实现（参考）：where/关联类型默认值/supertrait/dyn 向上强转/struct·enum bound（参考+H，1.4.26）与泛型 trait 声明/实参/bound/impl/关联类型/supertrait（参考，2027-01-01）；H 侧泛型 trait 移植另派；`dyn` 泛型 trait 冻结为拒绝 |
| `impl Trait` 参数/返回 | 2.0 做（M3），TAIT/字段暂不做 | 已实现：参数位置单态化 + 返回位置单 bound dyn 对象；TAIT/字段未做 |
| 显式类型实参 `::<>` | 2.0 做 | 已实现：函数/枚举构造器/泛型静态方法/Box/Set::new/Map::new（2027-01-01）；其余内建按需补齐 |
| const 泛型最小集（仅 Int） | 2.0 做 | **已实现并冻结（2027-01-01，§3）**；仅 struct/自由函数/固有 impl，`Int` 非负常量或常量参数；测试见 §3 |
| 用户 Iterator/IntoIterator | 2.0 先做设计门；实现可 2.0 或 2.x | **设计门已冻结（2027-01-01，§4）；1.5.0 不实现，推迟 2.x** |
| 基础 async/await + 结构化并发最小集 | 2.0 做（M3）；完整生态 2.x | **已实现并冻结（2027-01-01，§5）**：`async fn`/`.await`/`Task<T>`/`block_on`/`join_all`/`select`/`cancel`/`timeout`；线程支持 eager task（每任务 2 线程 + 1 ms 轮询） |
| 关键字策略 | 上下文关键字优先 | where 已按上下文关键字实现；`async` 仅 `async fn`/`unsafe async fn` 前缀识别；`.await` 仅在 async 函数体内识别，其余上下文保持字段访问；`Task`/`TaskResult` 与 `__` 前缀为 prelude 保留名 |

- **`dyn Sub` 继承方法动态派发（新）**：supertrait 方法可在 `dyn Sub` 上调用（含多父 trait、默认方法、Float payload 的转发 thunk）；vtable 布局为自身方法后接父 trait 方法（含传递父 trait，重复祖先去重），方法调用/派发/超类型实现在 arm64 与 x64 两端一致；`tests/run/dyn_supertrait_methods.hydro`。`dyn Sub` → `dyn Super` 向上强转已实现（vtable 头部后附各祖先 trait 的 vtable 指针表，运行时零开销查找并可连续/多父向上强转；`tests/run/dyn_upcast.hydro`、`compile_fail/dyn_upcast_unrelated`）。

## 8. M3 首批语言增量实现（参考 + H，2027-01-01）

> 以下各项已在参考 C++ 编译器与 H 自举编译器（`hc`）中实现并通过正/负金标与回归（H 侧移植随 task-95 合入；此前记录的隔离分支 `m3-where` 已整合）。验证：参考 `run_tests.py` **690/690**、x64 套件 **307/307**、全仓 `fmt --check` **1520** 文件干净；H `run_hc_checks.py` **1861/1861**、M1 语料 **1516/1516**（官方 379/379）、前端 gate check_dump 2,062,891 B `ac23afc5…`（stage0/stage1 一致）、H 自编译 fixpoint **3,730,393 B `eb1f37fa…`**。

- **声明级 `where`（`a972bbe`）**：`fn`/方法/`impl` 支持 `where T: Trait + ...`，与内联 bound 合并且去重；未知类型参数、泛型 trait bound、struct/enum 上的 where bound 走既有诊断。测试：`tests/run/where_clause.hydro`、`compile_fail/where_struct_bound`、`where_unknown_trait`。
- **关联类型默认值（`52b1dbb`）**：`trait T { type Item: Show = Int; }`；impl 省略绑定继承默认（默认在 trait 作用域校验、impl 中以 `Self` 解析并走 bound/投影归一化），显式绑定覆盖默认；`Self::Item` 方法与泛型调用均可用。测试：`tests/run/assoc_type_default.hydro`。
- **静态 supertrait（`6dcc273`）**：`trait Sub: Super + Other`；未知/循环 supertrait 诊断；super bound 传递展开使 `T: Sub` 可用 `Super` 方法与约束，默认方法内 `self` 可调用 super 方法；实现 `Sub` 必须证明全部（传递）supertrait；trait object 绑定穿透（`dyn Sub` 可满足 `Super` 约束）。对象安全校验递归到全部 supertrait（`dyn Sub` 不再绕过父 trait 的 Self/泛型方法限制）。`dyn Sub` → `dyn Super` 运行时向上强转已支持（祖先 vtable 指针表，含多父/传递/连续强转）。测试：`tests/run/supertrait.hydro`、`compile_fail/supertrait_{missing,unknown,cycle}`。
- **显式类型实参（自由函数 turbofish）**：`f::<T>(args)` 支持显式提供类型实参（含返回位置推断困难的 `nothing::<Int>()`、泛型函数体内 `first::<T>(x)` 引用当前类型参数；数量/bound/未知类型校验）；测试：`tests/run/explicit_function_type_args.hydro`、`compile_fail/explicit_type_args_{bound,count,unknown}`、`tests/run/explicit_enum_type_args.hydro`、`compile_fail/explicit_enum_args_{bound,count}`。枚举构造器形式已支持：`Enum::Variant::<T>(args)` / 无参 `Enum::Variant::<T>` 与类型前缀 `Enum::<T>::Variant`（如 `Option::None::<Int>`、`Option::<Int>::Some(7)`、`Result::<Int, String>::Ok(5)`、带 bound 的泛型枚举，数量/bound 校验）；类型前缀 `Set::<T>::new()` 与泛型 struct 的静态方法 `Type::<T>::assoc(...)`（无 `self` 关联函数，含泛型函数体内引用当前类型参数、数量/trait bound 校验；`tests/run/explicit_generic_static.hydro`、`compile_fail/explicit_generic_static_{bound,count}`）亦支持。泛型 enum 的静态方法显式前缀 `Enum::<T>::assoc(...)` 亦支持（前缀与变体同名时仍按构造器解析；内置 Option/Result 构造器如 `Option::<T>::Some` 不受影响；`tests/run/explicit_generic_enum_static.hydro`、`compile_fail/explicit_generic_enum_static_{bound,count}`）。内建 `Box::<T>::new(x)` 显式类型实参亦支持（payload 类型校验/推断；`tests/run/explicit_box_type_args.hydro`、`compile_fail/explicit_box_type_args_{mismatch,count}`）。**未实现**：`Map::<K,V>::new` 等其余内建类型实参与普通 `Type::<T>` 表达式形式。
- **`impl Trait` 返回位置（新，dyn 对象实现）**：`fn f(...) -> impl Show` 以单 bound `dyn Show` 对象 cell 表示（保留 `impl Trait` 显示标记）；调用方只能通过 trait 方法/约束使用返回值，不能命名具体类型；支持自由函数、固有方法、泛型函数（`fn wrap<T: Show>(v: T) -> impl Show`）与 `impl Trait` 参数互通，返回非实现类型给出 `type 'Int' does not implement trait 'Show'; cannot coerce to 'impl Show'`；trait 需对象安全。**限制/冻结**：仅单 trait bound（多 bound 诊断 `impl Trait return position supports a single trait bound`）；采用动态分派而非具体类型单态化（与 `dyn Trait` 可互转）；字段/别名/局部标注中的 `impl Trait` 拒绝。测试：`tests/run/impl_trait_return.hydro`、`compile_fail/impl_trait_return`、`impl_trait_return_{multi,unknown}`、`impl_trait_field`。
- **`impl Trait` 参数位置（新）**：`fn f(x: impl Show)` 解析为独立匿名类型参数（单态化/方法解析与新特性一致；可多个参数、与显式泛型参数混用，方法/trait 方法参数亦支持；`impl Show + Debug` 多 bound）；字段/别名/局部等非参数非返回位置拒绝 `impl Trait is only supported in function parameter and return position`（H0503）。测试：`tests/run/impl_trait_param.hydro`、`compile_fail/impl_trait_{field,unknown}`。**未实现**：TAIT、LSP 完整 hover 显示。
- **struct/enum 泛型参数 bound（`2a8a9a2`）**：`struct Pair<T: Show, U: Show>`、`enum Wrap<T: Show>`（内联与 `where` 均可）；实例化延迟到 impl 注册后校验，覆盖显式类型标注、struct 字面量推断、enum 构造推断与泛型函数内使用；未知 trait 诊断。测试：`tests/run/generic_bounds.hydro`、`compile_fail/generic_bounds_{struct,enum,unknown}`、原 `where_struct_bound` 改为缺 impl 错误。
- **泛型 trait 声明与泛型 trait 参数（新，参考实现；H 侧另行移植）**：`trait Convert<T> { fn convert(self) -> T; }` 支持 trait 级类型参数（`trait Convert<T, U: Show>`）；参数可用于方法签名、关联类型声明/约束/默认值、默认方法体与 supertrait 实参。冻结语义与限制：
  - **声明**：`trait Name<T, U: Bound>`；`T`/`U` 在 trait 方法、关联类型与 supertrait 中可见；参数名不能为 `Self`、不能重复（`duplicate type parameter 'T'`），未知 bound trait 报 `unknown trait 'X'`；允许未使用的 trait 参数（可作为标记参数）；trait 参数 bound 在该 trait 的 impl 注册后校验其实参：`type 'Bool' does not implement trait 'Show' required by trait 'Convert' type parameter 'T' in impl of trait 'Convert'`。
  - **bound/实参位置**：`impl Convert<Int> for Foo { ... }`；`T: Convert<Int>`（内联泛型参数与 struct/enum 字段）、`where T: Convert<Int>`、supertrait（`trait Sub: Convert<Int>` / `trait Sub<U>: Convert<U>`）、`impl Trait` 参数（`fn f(x: impl Convert<Int>)`）均可写实参；缺/多实参报 `trait 'X' expects N type argument(s), got M`（H0503）。调用点 bound 检查消息带实参：`type 'A' does not implement trait 'Convert<String>' required by 'T'`。
  - **impl 与静态分派**：按接收者类型 + trait 实参匹配 impl，保持单态化；同一 trait 对同一目标类型可有多实现当且仅当 trait 实参（及目标类型实参）不重叠（`impl Convert<Int> for Foo` 与 `impl Convert<String> for Foo` 可共存）；重叠/重复（含泛型 impl 覆盖具体实参）报 `trait 'Convert<Int>' is already implemented for 'Foo'`（保守重叠判定：impl 自身类型参数视为通配）。impl 类型参数必须出现在目标类型或 trait 实参中。方法签名按 `Self` + trait 实参代入后与 trait 声明比较，沿用既有 `method 'x' ... does not match trait signature` / `is missing method` / `is missing associated type` 诊断。
  - **方法解析**：具体类型上同名方法由多个 impl 提供时，按期望返回类型消歧（`let n: Int = x.convert()` 选 `Convert<Int>`；`let s: String = x.convert()` 选 `Convert<String>`）；无法唯一确定报 `ambiguous trait method 'convert' for type 'Foo' (implemented by traits 'Convert<Int>', 'Convert<String>'); add a type annotation to select one`。类型参数/关联类型投影接收者用 bound 的实参代入方法签名（`fn f<T: Convert<Int>>(x: T) -> Int { x.convert() }`），多个 bound 提供同名方法时同样按期望返回类型消歧。`impl Trait` 参数等价于匿名类型参数 bound。
  - **默认方法与关联类型**：默认方法按每个 impl 的 `Self` + trait 实参生成并检查；trait 参数名在默认方法/关联类型默认值中绑定到 impl 的 trait 实参（手写 impl 方法中 impl 自身同名类型参数优先）。关联类型投影支持泛型 trait：未限定 `Foo::Out` 在唯一匹配 impl 时可用，多 impl 声明同名关联类型报歧义（`ambiguous associated type 'Out' for type 'Foo' (declared by traits 'Convert<Int>', 'Convert<String>'); use '<Foo as Trait>::Out'`）；限定 `<Foo as Convert<Int>>::Out`、泛型函数内 `<F as Convert<Int>>::Input`/`F::Input` 按实参匹配 impl，实参无对应 impl 报 `type 'Foo' does not implement trait 'Convert<String>' required by associated type projection ...`；关联类型约束（`type Item: Show;`）按实参代入校验。
  - **supertrait**：bound 展开按实参代入传递（`T: ToText` 隐含 `T: Convert<String>`，可用于方法解析与调用点检查）；impl `Sub` 必须证明目标类型实现每个 supertrait 实例，否则 `impl of trait 'Sub' for type 'A' requires trait 'Convert<Int>' to be implemented too`。
  - **`dyn`/`impl Trait` 返回冻结为拒绝**：泛型 trait、带实参的 supertrait 与 `-> impl Convert<Int>` 不能作为 trait object：`dyn Convert<Int>` 报 `trait 'Convert' is not object safe: generic traits cannot be used as trait objects; use a generic type parameter with a trait bound instead`（H0501；`dyn Convert` 缺实参先报实参数量 H0503）；`dyn Sub` 若 supertrait 含泛型实参报 `... generic supertrait 'Convert<Int>' cannot be used in a trait object ...`。泛型 trait 的 dyn vtable ABI 未定义，留待后续里程碑；非泛型 trait 的 `dyn` 规则不变；`impl Trait` 参数位置（静态分派）不受限。
  - **工具链**：fmt 沿用 token 级格式化（泛型 trait 声明/实参/where/限定投影可 `fmt --check`）；LSP trait 签名与类型参数显示包含 trait 泛型参数与 bound 实参；doc 输出不变（trait 签名显示参数）。
  - **测试**：正例 `tests/run/generic_trait.hydro`（参数化方法、多 impl、泛型函数/where/impl Trait bound、默认方法、trait 参数 bound）、`generic_trait_assoc.hydro`（关联类型/默认值/限定与未限定投影/多 impl 消歧）、`generic_trait_supertrait.hydro`（supertrait 实参与传递 bound 方法解析）。负例 `tests/compile_fail/generic_trait_{impl_missing_args,impl_extra_args,bound_missing_args,where_missing_args,bound_not_satisfied,duplicate_impl,overlapping_impl,signature_mismatch,missing_method,missing_assoc,ambiguous_method,dyn,dyn_missing_args,projection_args_mismatch,projection_ambiguous,duplicate_param,param_bound_missing,supertrait_missing,unknown_arg}`。验证：参考 `tests/run_tests.py` 与 `tests/tools_cli/run_tooling_tests.py`、`tests/x64/run_x64_tests.py`（见验收记录）。
