# 任务：错误处理——panic 与失败退出码（panic-errors）

## 目标
理解 H 的不可恢复错误模型：`panic(msg)` 立即终止程序，未捕获时在 stderr 打印 `panic: <msg>` 并以退出码 101 结束；已写出的 stdout 保留。同时练习 `Option` 与 `match` 驱动的错误路径。

## 约束
- 不读取 stdin/args/环境变量/文件。
- 把完整程序写入工作目录下的 `main.hydro`。
- 评测命令：`hydrogen run main.hydro`。
- **该任务预期以非零退出码结束**：退出码必须恰好是 101；stdout 必须与期望逐字节一致；stderr 必须包含子串 `panic: invalid number: oops`。
- 不要在错误信息里加换行、前缀或额外标点；panic 的消息文本必须严格按下面构造。

## 程序行为（按顺序）
1. 定义 `fn divide_hundred(divisor: Int) -> Int`：
   - 若 `divisor == 0`，调用 `panic("division by zero: 100 / 0")`；
   - 否则返回 `100 / divisor`。
2. `main` 中定义 `let inputs = ["12", "5", "oops", "0"]`，按顺序遍历每个字符串 `s`：
   - 用 `s.parse_int()` 解析：`Option::Some(n)` 时打印一行 `100 / <n> = <divide_hundred(n)>`；
   - `Option::None` 时调用 `panic("invalid number: " + s)`。
3. 循环之后（正常不会到达）打印 `unreachable`，`main` 返回 `0`。

## 预期行为
- 前两个输入正常打印 `100 / 12 = ...` 和 `100 / 5 = ...`；
- 第三个输入 `"oops"` 解析失败，程序调用 panic，因此：
  - stdout 只有前两行（不要输出 `unreachable`）；
  - stderr 包含 `panic: invalid number: oops`；
  - 进程退出码为 101。
- 第四个输入 `"0"` 不会被处理。

## 提示
- H 没有异常/try-catch；`panic(msg)` 的类型是 `Never`，可直接用在需要 `Int` 的分支位置；`assert(cond, msg)` 失败也会 panic。
- `panic` 只接受 1 个参数（字符串），要拼接消息请用 `+` 或 `format`。
- 退出码：panic 未捕获 = 101；`exit(n)` 可显式退出。
- 不要在程序里用 `exit(101)` 冒充 panic 而不触发 panic：stderr 子串与 stdout 都会被检查。

## 自测
`hydrogen run main.hydro; echo "exit=$?"`（应看到 exit=101，stderr 有 `panic: invalid number: oops`），
或 `python3 tests/agent_eval/run_agent_eval.py --task panic-errors --solution-dir <包含 main.hydro 的目录>`。
