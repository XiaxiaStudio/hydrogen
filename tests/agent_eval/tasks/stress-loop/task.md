# 任务：长循环与字符串拼接压力（stress-loop）

## 目标
在 H 中写一个 200,000 次迭代的热循环：每轮做多次整数转字符串与字符串拼接，并累加校验和与总长度。该任务同时检验对长生命周期的 `var` 累加器、`for` 范围、取模运算和字符串分配的理解（bump allocator 不回收，注意不要留下无用的巨型字符串/数组），并由评测的超时机制限制总耗时。

## 约束
- 不读取 stdin/args/环境变量/文件；不要输出耗时（非确定）。
- 把完整程序写入工作目录下的 `main.hydro`，`fn main() -> Int` 返回 `0`。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对；退出码必须为 0。
- 评测超时：15 秒（参考解远快于此，但不要让单轮分配无界增长；不要把全部 200k 个字符串存进数组）。
- 整数溢出按 64 位回绕；中间结果控制在正数范围内避免溢出（本规格内不会溢出）。

## 精确算法（必须逐字节输出一行）
```
var checksum = 0
var total_len = 0
for i in 0..200000 {
    let s = str(i) + ":" + str(i % 7) + ":" + str((i * 31) % 1000)
    checksum = (checksum * 31 + s.len()) % 1000000007
    total_len += s.len()
}
```
最后**只打印一行**：
`iterations=200000 checksum=<checksum> total_len=<total_len>`
（`checksum`、`total_len` 为上面循环结束时的 `Int` 值。）

说明：
- `s` 是每轮新建的短字符串，例如 `i=0` 为 `"0:0:0"`，`i=10` 为 `"10:3:310"`。
- `s.len()` 是字节长度（本任务只有 ASCII 字符，等于字符数）。
- `(i * 31) % 1000` 为 0..999 的非负数；`i % 7` 为 0..6。
- 循环结束后不要在循环里保存 `s`；累加器只有 `checksum` 和 `total_len`。

## 提示
- `str(Int)` 把整数转成十进制字符串；`+` 对 `String` 拼接。
- 取模 `%` 对非负整数结果为非负；`1000000007` 是素数但本任务不需要特殊性质，只是防止 `checksum` 无限增大。
- 请确保 `for i in 0..200000` 是左闭右开（0 到 199999 共 200,000 次）。
- 如果运行超时或内存不足，检查是否把字符串/数组保留在循环外或误用了无界增长。

## 自测
`time hydrogen run main.hydro`，或
`python3 tests/agent_eval/run_agent_eval.py --task stress-loop --solution-dir <包含 main.hydro 的目录>`。
