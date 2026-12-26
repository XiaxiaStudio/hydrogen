# 任务：if/while/for/loop 控制流（control-flow）

## 目标
用 H 的控制流完成若干小计算并按固定格式输出：`if`/`else if`/`else` 表达式、`while`、`for i in a..b`、`for i in a..=b`、无限 `loop` + `break`、`continue`、嵌套循环，以及 `if` 表达式的值。

## 约束
- 不读取 stdin/args/环境变量/文件；不使用递归。
- 把完整程序写入工作目录下的 `main.hydro`，`fn main() -> Int` 返回 `0`。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对，退出码必须为 0。
- 只使用 H 语言内建能力。

## 输出规格（按顺序）
1. `classify=<a> <b> <c>`
   定义 `fn classify(n: Int) -> String`：`n < 0` 返回 `"neg"`，`n == 0` 返回 `"zero"`，否则返回 `"pos"`；依次对 `-3`、`0`、`9` 调用。
2. `sum1to100=<s>`
   用 `for i in 1..=100` 累加求和。
3. `evens=<n>`
   用 `for i in 0..20` 统计其中偶数的个数（`i % 2 == 0`）。
4. `skip3=<s>`
   用 `for i in 1..=10` 累加，遇到 3 的倍数用 `continue` 跳过。
5. `collatz27=<steps>`
   定义 `fn collatz_steps(n: Int) -> Int`：从 `x = n` 开始，用 `while x != 1` 循环；`x` 为偶数时 `x = x / 2`，否则 `x = 3 * x + 1`；每轮 `steps += 1`；返回步数。打印 `collatz_steps(27)`。
6. `digitsum=<sum>`
   定义 `fn digit_sum(n: Int) -> Int`：用 `loop` + `break` 逐位取 `n % 10` 求和，`x = x / 10`，当 `x == 0` 时 `break`。打印 `digit_sum(9875)`。
7. `table=<sum>`
   用两层嵌套 `for i in 1..=3`、`for j in 1..=3` 累加所有 `i * j`。
8. `loop=<k>`
   用 `var k = 0` 和 `loop { k += 1; if k >= 4 { break } }`，打印 `k`。
9. `label=<big|small>`
   令 `sum` 为第 2 行求出的和；用 `if` 表达式：`sum > 5000` 时取 `"big"`，否则 `"small"`，打印结果。

最后 `main` 返回 `0`。不要输出其他内容。

## 提示
- H 的 `if`、块都是表达式，最后一个无分号的表达式是块的值；`for` 的 `a..b` 是左闭右开，`a..=b` 是闭区间。
- 循环体内可修改外层的 `var` 变量（但 `for` 迭代数组/字符串时不能修改被迭代的根变量；本题只迭代整数范围）。

## 自测
`hydrogen run main.hydro`，或 `python3 tests/agent_eval/run_agent_eval.py --task control-flow --solution-dir <包含 main.hydro 的目录>`。
