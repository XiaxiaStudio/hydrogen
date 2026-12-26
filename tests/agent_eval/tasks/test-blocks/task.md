# 任务：测试块——让提供的测试通过（test-blocks）

## 目标
评测工作目录已提供 `tests/verify.hydro`，其中包含 6 个 `test "<名字>" { assert(...) }` 测试块，并通过 `import "../main.hydro"` 导入你写的模块。你需要实现 `main.hydro` 中的 6 个函数，使 `hydrogen test tests` 全部通过。这是 H 的 test 模式：测试块只在 `hydrogen test` 下编译运行，每个测试失败会打印 `FAILED` 并以非零退出码结束。

## 约束
- **不要修改 `tests/verify.hydro`**；评测每次都会用原始文件覆盖它。你的交付物只有 `main.hydro`。
- 把实现写入工作目录下的 `main.hydro`。本任务不需要 `fn main()`（test 模式下测试块才是入口；写了 `main` 也不会被调用）。
- 评测命令：在项目根目录运行 `hydrogen test tests`；stdout 必须逐字节匹配；退出码必须为 0。
- 不要读取 stdin/args/环境变量/文件；不要输出额外内容（测试块里没有 `println`，你的函数也不应打印）。
- 请先阅读 `tests/verify.hydro` 了解每个函数的确切断言。

## 需要实现的函数（在 main.hydro 中，供 tests/verify.hydro 导入）
1. `fn normalize_name(name: String) -> String`
   去掉首尾空白（`trim`）→ 转小写（`to_lower`）→ 把所有空格替换为 `-`（`replace(" ", "-")`）。
   注意 `"  a  b"` 中间有连续两个空格：每个空格都替换为一个 `-`。
2. `fn word_count(s: String) -> Int`
   用 `split(" ")` 按空格切分，统计**非空**片段个数。空串返回 0；`"  a  b "` 返回 2。
3. `fn safe_div(a: Int, b: Int) -> Result<Int, String>`
   `b == 0` 返回 `Result::Err("divide by zero")`，否则返回 `Result::Ok(a / b)`（H 的整数除法向零截断）。
4. `fn first_even(nums: Array<Int>) -> Option<Int>`
   顺序查找第一个偶数，找到返回 `Option::Some(n)`，没有返回 `Option::None`。
5. `fn c_to_f(c: Int) -> Int`
   摄氏转华氏，整数运算：`c * 9 / 5 + 32`（测试只覆盖结果为整数的输入：0、100、-40）。
6. `fn sum_positive(nums: Array<Int>) -> Int`
   只累加正数（`n > 0`），忽略 0 与负数。

## 预期的测试输出（形如）
```
== tests/verify.hydro ==
test normalize_name ... ok
test word_count ... ok
test safe_div ... ok
test first_even ... ok
test temperature ... ok
test sum_positive ... ok
6 passed, 0 failed
all test files passed
```
（测试名称与顺序由 `tests/verify.hydro` 决定；你不需要也不应该改它。）

## 提示
- 导入 `../main.hydro` 后，其顶层函数在 `tests/verify.hydro` 中直接可见；不要在 `main.hydro` 里重复定义 `test` 块或 `main`。
- `assert(cond)` 失败会 panic，但 test 模式会把 panic 捕获为 `FAILED` 并继续其他测试；最终退出码非零。
- `String` 的 `trim()`、`to_lower()`、`replace(from, to)`、`split(sep)` 都是内建方法。
- `Result` 的 `unwrap()` 在 `Ok` 时返回值；`is_err()` 用于断言错误分支。

## 自测
`hydrogen test tests`（在任务工作目录），或
`python3 tests/agent_eval/run_agent_eval.py --task test-blocks --solution-dir <包含 main.hydro 的目录>`。
