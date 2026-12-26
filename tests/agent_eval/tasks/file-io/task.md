# 任务：文件读写与错误处理（file-io）

## 目标
使用 H 内建文件 API：`read_file(path) -> Result<String, String>`、`write_file(path, content) -> Result<Unit, String>`，完成读取、统计、写回、回读与缺失文件错误处理。所有相对路径都以当前工作目录（评测的临时工作目录）为基准。

## 约束
- 不读取 stdin/args/环境变量；不访问 `data/words.txt` 以外的输入文件，不写工作目录之外的路径（只写 `summary.txt`）。
- 工作目录下已提供 `data/words.txt`（多行 UTF-8 文本，含非 ASCII 字符），**不要修改/删除它**。
- 把完整程序写入工作目录下的 `main.hydro`，`fn main() -> Int` 返回 `0`。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对，退出码必须为 0。
- 字符串按 UTF-8 字节存储：`len()` 是字节数，不是字符数。

## 程序行为（按顺序）
1. 调用 `read_file("data/words.txt")`：
   - 若 `Result::Err(e)`：打印 `read failed: <e>` 并结束。
   - 若 `Result::Ok(text)`：
     - `let raw_lines = text.split("\n")`；把其中**非空**的行收集到 `lines`（空行不计，末尾换行产生的空串不计）。
     - 对每个非空行用 `split(" ")` 按空格切分，统计**非空**单词的总数 `words`。
     - 打印 `lines=<非空行数> words=<非空单词总数> bytes=<text.len()>`。
     - 构造一行摘要（**末尾带换行符 `\n`**）：
       `lines=<行数> words=<单词数> bytes=<字节数>`（即上面三个键值用单个空格分隔）。
     - 调用 `write_file("summary.txt", summary)`：成功打印 `write=ok`，失败打印 `write=err <错误信息>`。
     - 调用 `read_file("summary.txt")`：成功则取回内容并 `trim()` 后打印 `roundtrip=<内容>`，失败打印 `read=err <错误信息>`。
     - 调用 `read_file("data/missing.txt")`（该文件不存在）：若 `Err` 打印 `missing=err`，若意外 `Ok` 打印 `missing=unexpected`。
2. 返回 `0`。

## 说明
- 你不要把统计结果写死：必须实际读取提供的文件并用 `len()` 求字节数（文件包含 `é`（2 字节）与中文（每个 3 字节），所以 `bytes` 大于字符数）。
- `write_file` 只创建/覆盖文件，不会自动创建不存在的父目录；本题只写工作目录根下的 `summary.txt`。
- `Result` 用 `match` 处理；不要对缺失文件调用 `unwrap`（会 panic）。

## 自测
`hydrogen run main.hydro`（在包含 `data/words.txt` 的工作目录中），或
`python3 tests/agent_eval/run_agent_eval.py --task file-io --solution-dir <包含 main.hydro 的目录>`（运行器会自动放入 `data/words.txt`）。
