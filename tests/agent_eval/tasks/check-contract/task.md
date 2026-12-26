# 任务：类型契约——泛型栈、枚举状态机与 trait（check-contract）

## 目标
本任务使用 `hydrogen check`（只做词法/语法/类型检查的前端校验，**不生成也不运行程序**）。你要写出一个类型完全正确的程序，覆盖 H 前端最容易出错的契约：泛型 struct 的方法与 `new()` 推断、泛型 trait 实现、带约束的 trait 方法、穷尽的枚举 `match`、`Option`/`Result` 组合、`?` 的错误类型一致、`if let`、闭包/迭代器/数组内建方法。

## 约束
- 不读取 stdin/args/环境变量/文件（评测不会运行程序）。
- 把完整程序写入工作目录下的 `main.hydro`。
- 评测命令：`hydrogen check main.hydro`。成功时 stdout 恰好为一行 `ok: main.hydro`，退出码 0；本任务**只检查编译前端**，因此任何类型错误/非穷尽 match/错误的 `?` 错误类型都会失败。
- 不要输出/依赖运行时行为来通过；但参考解是完整可运行的程序（`fn main() -> Int`），你也应给出可运行实现而不是空壳。

## 必须定义的类型与函数（名字与签名必须一致，评测虽只编译，但请遵守契约）
```hydrogen
trait Describe {
    fn describe(self) -> String
    fn twice(self) -> String          // 默认方法：self.describe() + " | " + self.describe()
}

struct Stack<T> { items: Array<T> }

impl<T> Stack<T> {
    fn new() -> Stack<T>              // 空栈
    fn push(self, v: T) -> Stack<T>   // 返回压入后的新栈（值语义）
    fn pop(self) -> Stack<T>          // 移除栈顶；空栈时原样返回
    fn peek(self) -> Option<T>        // 栈顶元素或 None
    fn len(self) -> Int
    fn is_empty(self) -> Bool
}

impl Describe for Stack<Int> { /* "Stack(<len>)" */ }
impl Describe for String { /* "String(<self>)" */ }

enum Op {
    Push(Int),
    Pop,
    Clear,
}

fn apply(stack: Stack<Int>, op: Op) -> Result<Stack<Int>, String>
// Push(v) → Ok(stack.push(v))
// Pop → 空栈返回 Err("pop on empty stack")，否则 Ok(stack.pop())
// Clear → Ok(空栈)

fn run_ops(ops: Array<Op>) -> Result<Int, String>
// 依次执行 ops；Pop 时若栈非空把栈顶值累加到 popped_sum（在真正 pop 之前取 peek 值），
// 然后调用 apply(stack, op)? 更新栈。返回 Ok(popped_sum)。

fn main() -> Int
// 用 ops = [Op::Push(4), Op::Push(7), Op::Pop, Op::Push(2), Op::Pop, Op::Pop] 调用 run_ops，
// 用 match 打印 "popped_sum=<v>" 或 "err: <e>"；
// 构造 var s: Stack<Int> = Stack::new()，s = s.push(1).push(2)，打印 "{} {}"（s.describe(), s.peek()）；
// 再打印 "{}"（"abc".twice()）；返回 0。
```

## 考察点（前端规则）
- `Stack::new()` 没有显式类型实参：需要从 `let/var` 标注、函数返回类型等上下文推断 `T`；`impl<T> Stack<T>` 中的方法使用 `Self` 类型参数一致。
- `let empty: Stack<Int> = Stack::new()` 这类标注在嵌套构造（`Result::Ok(empty)`）中很重要。
- `match op { ... }` 必须覆盖 `Push`/`Pop`/`Clear` 三个变体；`match` 分支块与表达式分支的逗号语法按 H 规则。
- `run_ops` 中 `?` 只能在返回 `Result<Int, String>` 的函数内传播同错误类型 `String` 的 Result；`if let Option::Some(v) = stack.peek()` 的绑定只在 then 块内可见。
- `trait` 的默认方法 `twice` 可以被 `Stack<Int>`、`String` 的实现直接使用；trait impl 必须实现所有必需方法。
- 闭包/方法参数类型推断；`Array<T>` 的 `push`/`pop` 需要可变接收者（方法内部用 `var s = self` 拷贝后修改）。
- 类型名 `Stack<T>` 的构造器 `Stack { items: [] }` 在泛型 `impl<T>` 中可推断 `T`。

## 提示
- `let _ = s.items.pop()` 可丢弃 `Option<T>` 返回值；空 `Array<T>` 用 `[]`。
- `s.push(1).push(2)` 链式调用返回值语义的新栈。
- 本题不会运行程序，因此 `main` 的实际输出不参与比较；但类型必须全部通过。参考解也是可运行的完整实现，建议你也把它写完整。

## 输出
`hydrogen check main.hydro` 的 stdout 为 `ok: main.hydro`（由编译器输出，你无需自己打印）。

## 自测
`hydrogen check main.hydro`，或
`python3 tests/agent_eval/run_agent_eval.py --task check-contract --solution-dir <包含 main.hydro 的目录>`。
