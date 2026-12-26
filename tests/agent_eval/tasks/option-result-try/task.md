# 任务：Option/Result 与 ? 错误传播（option-result-try）

## 目标
实现一个小型“安全计算器”的校验/解析函数，练习 `Option<T>`、`Result<T, E>`、`?` 提前返回、错误类型一致、`if let`、以及 `map`/`map_err`/`and_then`/`unwrap`/`unwrap_err`/`unwrap_or`/`is_ok`/`is_err`/`is_none` 等组合子。

## 约束
- 不读取 stdin/args/环境变量/文件。
- 把完整程序写入工作目录下的 `main.hydro`，`fn main() -> Int` 返回 `0`。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对，退出码必须为 0。
- 错误信息必须与下面完全一致（逐字符，包括空格与冒号）。

## 需要实现的函数
1. `fn parse_num(label: String, s: String) -> Result<Int, String>`
   - 用 `s.parse_int()`：成功返回 `Result::Ok(v)`；失败返回 `Result::Err("bad " + label + ": " + s)`。
2. `fn parse_pair(s: String) -> Result<Pair, String>`（先定义 `struct Pair { a: Int, b: Int }`）
   - `let parts = s.split(",")`；若 `parts.len() != 2`，返回 `Result::Err("missing comma: " + s)`。
   - 否则用 `?` 依次解析左、右两段：`parse_num("left", parts[0])?`、`parse_num("right", parts[1])?`；成功返回 `Result::Ok(Pair { a: a, b: b })`。
3. `fn checked_div(a: Int, b: Int) -> Result<Int, String>`
   - `b == 0` 返回 `Result::Err("divide by zero")`；否则 `Result::Ok(a / b)`。
4. `fn run(s: String) -> Result<Int, String>`
   - 用 `let p = parse_pair(s)?`，然后返回 `checked_div(p.a, p.b)`（注意 `?` 在 `Result<_, String>` 函数中的错误类型必须匹配）。
5. `fn describe(s: String) -> String`
   - 对 `run(s)` 做 `match`：`Ok(v)` → `"ok:" + str(v)`；`Err(e)` → `"err:" + e`。
6. `fn first_plus(arr: Array<Int>) -> Option<Int>`
   - `let x = arr.first()?`，成功返回 `Option::Some(x + 1)`（在返回 Option 的函数里用 `?`）。
7. `fn parse_first(items: Array<String>) -> Option<Int>`
   - 按顺序遍历；用 `if let Option::Some(n) = item.parse_int()` 找到第一个可解析项，返回 `Option::Some(n * 2)`；都不行则 `Option::None`。

## 输出（按顺序）
1. 对 `["12,3", "12,0", "12", "x,5", "12,x"]` 每个字符串打印
   `<输入> -> <describe(输入)>`。
2. 令 `o1 = Option::Some(21)`、`none: Option<Int> = Option::None`，打印
   `opt=<o1.map(|x| x * 2)> <o1.and_then(|x| Option::Some(x + 1))> <none.unwrap_or(99)> <none.is_none()>`。
3. 打印 `first_plus=<first_plus([10, 20])> <first_plus([])>`。
4. 打印 `parse_first=<parse_first(["x", "7", "8"])> <parse_first([])>`。
5. 令 `ok: Result<Int, String> = Result::Ok(5)`、`err: Result<Int, String> = Result::Err("boom")`，打印
   `map=<ok.map(|x| x + 1)> map_err=<err.map_err(|e| "E:" + e)> unwrap_or=<err.unwrap_or(-1)>`。
6. 打印 `unwrap=<ok.unwrap()> unwrap_err=<err.unwrap_err()>`。
7. 打印 `flags=<ok.is_ok()> <err.is_err()> <ok.is_err()> <err.is_ok()>`。

最后 `main` 返回 `0`。`Option`/`Result`/String 的默认打印格式：`Some(21)`、`None`、`Ok(5)`、`Err(boom)`。

## 提示
- `?` 只能用于返回 `Option` 的函数里传播 Option，或返回 `Result` 的函数里传播同一错误类型的 Result；`run` 里 `parse_pair(s)?` 与 `checked_div` 的错误类型都是 `String`。
- `and_then` 的闭包必须返回 `Option`；`map` 的闭包返回普通值。
- `Option::None` 在 `let` 上需要类型标注（如 `let none: Option<Int> = Option::None`），否则无法推断类型参数。

## 自测
`hydrogen run main.hydro`，或 `python3 tests/agent_eval/run_agent_eval.py --task option-result-try --solution-dir <包含 main.hydro 的目录>`。
