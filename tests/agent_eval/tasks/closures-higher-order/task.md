# 任务：闭包与高阶函数（closures-higher-order）

## 目标
练习 H 的闭包与函数值：返回闭包、函数作为参数/返回值、按值捕获、循环中捕获、柯里化、高阶数组方法（`map`/`filter`/`reduce`/`any`/`all`/`find`），以及把命名函数当作函数值传递。

## 约束
- 不读取 stdin/args/环境变量/文件。
- 把完整程序写入工作目录下的 `main.hydro`，`fn main() -> Int` 返回 `0`。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对，退出码必须为 0。
- 闭包按值捕获外部变量，且捕获的变量在闭包内只读；不能修改捕获变量。外层变量在闭包创建后修改，不影响已创建的闭包。
- 函数类型写法：`fn (Int) -> Int`；无参函数值类型 `fn () -> Int`。
- 必须真正使用闭包/函数值实现下面各计算（评测只看输出）。

## 需要实现的函数与输出（按顺序）
1. `fn double(x: Int) -> Int { x * 2 }`。
2. `fn make_adder(n: Int) -> fn (Int) -> Int`：返回捕获 `n` 的闭包 `|x| x + n`。
   打印 `add5=<make_adder(5) 调用 10> <make_adder(1) 立即调用 41>`（即 `add5(10)` 与 `make_adder(1)(41)`）。
3. `fn compose<A, B, C>(f: fn (A) -> B, g: fn (B) -> C) -> fn (A) -> C`：返回 `|x| g(f(x))`。
   令 `inc_then_double = compose(|x: Int| x + 1, |x: Int| x * 2)`；打印 `compose=<inc_then_double(10)>`。
4. `fn apply_twice<T>(x: T, f: fn (T) -> T) -> T`：返回 `f(f(x))`。
   打印 `apply=<apply_twice(3, |x| x * x)> double=<apply_twice(7, double)>`。
5. 令 `nums = [1, 2, 3, 4, 5]`：
   - 打印 `map=<nums.map(double)>`；
   - 打印 `filter=<nums.filter(|x| x % 2 == 1)>`；
   - 打印 `reduce=<nums.reduce(0, |acc, x| acc * 10 + x)>`（`reduce` 参数顺序为 `reduce(初始值, |acc, x| ...)`）；
   - 打印 `any=<nums.any(|x| x > 4)> all=<nums.all(|x| x > 0)> find=<nums.find(|x| x % 3 == 0)>`。
6. 捕获语义：`var outer = 10`；`let reader = || outer`；随后 `outer = 20`；打印
   `capture=<reader()> outer=<outer>`（闭包捕获的是创建时的值）。
7. 循环中创建闭包：`var fns: Array<fn () -> Int> = []`，`for i in 0..4 { fns.push(|| i * 10) }`；
   遍历 `fns` 调用并收集结果到 `out: Array<Int>`；打印 `loop_capture=<out>`（每轮迭代捕获当轮的值）。
8. 柯里化闭包：`let curried = |a: Int| |b: Int| a * 10 + b`；`let add7 = curried(7)`；
   打印 `curried=<add7(3)> <curried(2)(5)>`。
9. 直接调用匿名函数：打印 `direct=<(|x: Int| x + 1)(99)>`。
10. 函数值标注类型：`let str_len: fn (String) -> Int = |s| s.len()`；打印 `fn_value=<str_len("hydrogen")>`。

最后 `main` 返回 `0`。数组按默认格式 `[1, 2, 3]` 打印，Bool 为 `true`/`false`。

## 提示
- 返回闭包的函数签名要写全函数类型（如 `-> fn (Int) -> Int`）。
- 命名函数（如 `double`）可直接作为 `fn (Int) -> Int` 的值传入 `map`。
- 循环里 `|| i * 10` 捕获的是当轮 `i` 的值（每轮产生独立闭包），不会全部得到最后的 `i`。
- 闭包不能修改捕获变量；需要可变状态时用局部 `var` 于闭包内部或改用数组/返回值。

## 自测
`hydrogen run main.hydro`，或 `python3 tests/agent_eval/run_agent_eval.py --task closures-higher-order --solution-dir <包含 main.hydro 的目录>`。
