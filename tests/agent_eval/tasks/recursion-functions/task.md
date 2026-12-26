# 任务：函数、递归与相互递归（recursion-functions）

## 目标
实现若干递归函数并输出结果，练习：函数定义与多参数调用、递归基例与递归步、尾递归式写法、相互递归、在递归中使用提前 `return`。

## 约束
- 不读取 stdin/args/环境变量/文件。
- 把完整程序写入工作目录下的 `main.hydro`，`fn main() -> Int` 返回 `0`。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对，退出码必须为 0。
- 必须真正用递归实现各函数（不要用循环或闭式公式代替；评测只看输出，但这是任务要求）。
- 参数规模都很小，不需要记忆化或优化。

## 需要实现的函数与输出（按顺序）
1. `factorial(n)`：`n <= 1` 返回 1，否则 `n * factorial(n - 1)`。打印
   `factorial=<factorial(5)> <factorial(10)> <factorial(0)>`。
2. `gcd(a, b)`：欧几里得递归 `b == 0` 时返回 `a`，否则 `gcd(b, a % b)`。打印
   `gcd=<gcd(1071, 462)> <gcd(81, 27)>`。
3. `fib(n)`：朴素递归，`n < 2` 返回 `n`，否则 `fib(n - 1) + fib(n - 2)`。打印
   `fib=<fib(10)> <fib(20)> <fib(0)>`。
4. `pow_int(base, exp)`：递归整数幂（`exp == 0` 返回 1，否则 `base * pow_int(base, exp - 1)`）。打印
   `pow=<pow_int(2, 10)> <pow_int(3, 4)>`。
5. `digit_sum(n)`：递归数位和（`n < 10` 返回 `n`，否则 `n % 10 + digit_sum(n / 10)`）。打印
   `digitsum=<digit_sum(0)> <digit_sum(123456789)>`。
6. 相互递归 `is_even(n)` / `is_odd(n)`：`n == 0` 时分别返回 `true` / `false`，否则互相调用 `n - 1`。注意 `is_even` 要调用 `is_odd`，`is_odd` 要调用 `is_even`（在 H 中同文件函数声明顺序无关）。打印
   `mutual=<is_even(10)> <is_odd(10)> <is_even(7)> <is_odd(7)>`。
7. `hanoi(n, from, to, via)`：递归返回把 `n` 个盘子从 `from` 移到 `to`（借助 `via`）所需的移动次数。`n == 0` 时用 `return 0` 提前返回；否则递归两个子问题再加 1。打印
   `hanoi=<hanoi(3, "A", "C", "B")> <hanoi(10, "A", "C", "B")>`。
8. `sum_to(n)`：用提前 `return` 写 `n == 0` 基例，否则返回 `n + sum_to(n - 1)`。打印
   `sumto=<sum_to(100)>`。

最后 `main` 返回 `0`。不要输出其他内容；Bool 按默认 `true`/`false` 打印。

## 提示
- H 函数体最后一个无分号表达式是返回值；也可以用 `return expr`。
- 同文件内函数可以任意顺序定义并互相调用。
- 函数名、参数表必须与上面一致（评测只比对输出，但按此实现最直接）。

## 自测
`hydrogen run main.hydro`，或 `python3 tests/agent_eval/run_agent_eval.py --task recursion-functions --solution-dir <包含 main.hydro 的目录>`。
