# 任务：命令行参数、环境变量与标准输入（args-env-stdin）

## 目标
使用 H 内建 `args() -> Array<String>`、`env(name) -> Option<String>`、`read_line() -> Option<String>`，处理命令行参数、环境变量和标准输入；练习 `parse_int()`/`unwrap_or`、`while let` 读到 EOF、数组 `slice`/`join`。

## 评测时的调用方式
评测运行器会这样启动程序（在工作目录中）：
- 程序参数：`alpha 3 5`（即 `args()` 返回 `[<程序路径>, "alpha", "3", "5"]`，长度 4；**`args()[0]` 是编译器生成的二进制路径，内容不确定，不要打印它**）
- 环境变量：`AGENT_EVAL_MODE=release`（未设置其他自定义变量）
- 标准输入（3 行，末尾有换行）：
  ```
  10
  20
  30
  ```
- 退出码必须为 0；stdout 逐字节比对。

## 程序行为（按顺序打印）
1. `argc=<args().len()>`。
2. `args=<args().slice(1, args().len()).join("|")>`（除程序路径外的参数用 `|` 连接）。
3. 把第 2、3 个程序参数（`args()[2]`、`args()[3]`）用 `parse_int()` 解析（失败按 0），求和后打印 `sum=<和>`。
   注意：先用 `a = args()` 保存数组，再下标访问；不要越界。
4. 用 `env("AGENT_EVAL_MODE")`：`Some(v)` 打印 `mode=<v>`，`None` 打印 `mode=unset`。
5. 打印 `missing_env=<env("AGENT_EVAL_UNSET_VAR").is_none()>`。
6. 用 `while let Option::Some(line) = read_line()` 逐行读取 stdin，直到 EOF：
   - 跳过空行（`line.len() == 0` 用 `continue`）；
   - 统计非空行数 `lines`、把所有行用 `parse_int().unwrap_or(0)` 求和 `total`、记住第一行内容 `first`；
   - 循环结束后**再调用一次** `read_line()` 应返回 `None`（已在 EOF）；打印
     `stdin_lines=<行数> stdin_sum=<和> first=<第一行>`，然后打印 `eof=<read_line().is_none()>`（应为 true）。
7. 返回 `0`。

## 提示
- `args()` 返回的数组包含程序路径作为第 0 项；评测只检查你打印出的内容，不要打印 `args()[0]`。
- 读取 stdin 时行尾换行符已被去掉（`read_line()` 返回不含 `\n` 的字符串）；EOF 时返回 `None`。
- `env()` 返回 `Option<String>`，未设置时为 `None`。
- `unwrap_or(0)` 可用于 `Option<Int>`；`while let` 的绑定每轮可见于循环体。
- 自测时可这样运行：
  `printf '10\n20\n30\n' | AGENT_EVAL_MODE=release hydrogen run main.hydro -- alpha 3 5`

## 自测
`python3 tests/agent_eval/run_agent_eval.py --task args-env-stdin --solution-dir <包含 main.hydro 的目录>`。
