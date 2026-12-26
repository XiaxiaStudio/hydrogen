# 任务：线程与 Channel——spawn/join 与阻塞收发（threads-channel）

## 目标
使用 H 的并发内建：`channel<T>()`（无界）/`channel<T>(capacity)`（有界）、`spawn(fn() -> Unit)`、`Channel::send`/`recv`/`len`、`JoinHandle::join`。用有界 Channel 做生产者-消费者求和，再验证无界 Channel 的排队与 `len()`。

## 约束
- 不读取 stdin/args/环境变量/文件。
- 把完整程序写入工作目录下的 `main.hydro`，`fn main() -> Int` 返回 `0`。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对，退出码必须为 0。
- 结果必须**确定性**：不要让输出依赖线程调度顺序；本任务只打印最终求和与固定顺序出队结果（不要打印时间、地址或竞态顺序）。
- 线程内的 panic 会在 `join()` 时重抛；不要触发 panic。`channel(capacity)` 的 capacity 必须为正。

## 程序行为（按顺序）
1. 创建一个容量为 4 的有界整型 Channel：`let ch: Channel<Int> = channel(4)`。
2. `let h = spawn(|| { for i in 1..=10 { ch.send(i * i) } })`
   - 闭包按值捕获 `ch` 句柄（Channel 是共享队列的句柄，按值捕获后仍指向同一个 channel）。
   - 子线程依次发送 1、4、9、…、100（`i * i`，`i` 从 1 到 10）。
3. 主线程循环 10 次接收：`for _ in 0..10 { sum += ch.recv() }`，累加到 `sum`。
   - `recv()` 阻塞直到有值；容量 4 使子线程在队列满时阻塞，形成背压，不会丢值。
4. `h.join()` 等待子线程结束；打印 `sum_sq=<sum>`（1²+2²+…+10²）。
5. 创建一个无界 Channel：`let q: Channel<String> = channel()`；`q.send("alpha")`；`q.send("beta")`。
   - 打印 `drain=<q.recv()> <q.recv()> len=<q.len()>`。
   - 注意 `println` 的参数从左到右求值：前两个 `recv()` 依次弹出 `"alpha"`、`"beta"`，此时 `q.len()` 为 0。
6. 返回 `0`。

## 提示
- `Channel<T>` 的类型参数在 `let ch: Channel<Int> = channel(4)` 中标注；`channel()` 无参数是无界，`channel(n)` 有界。
- `spawn` 的参数是 `fn() -> Unit` 闭包；它返回 `JoinHandle`，调用 `join()` 才会等待线程结束（不 join 可能提前结束）。
- `send`/`recv` 是阻塞的；`try_recv()` 非阻塞返回 `Option<T>`（本题不需要）。
- `for _ in 0..10` 中的 `_` 是通配模式，循环 10 次。

## 自测
`hydrogen run main.hydro`，或
`python3 tests/agent_eval/run_agent_eval.py --task threads-channel --solution-dir <包含 main.hydro 的目录>`。
