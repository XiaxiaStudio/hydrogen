# 任务：打印与格式化基础（print-format）

## 目标
使用 H 的 `print`、`println`、`format`、`str`、`int`、`float` 输出一张固定的小票摘要，练习：
- 字面量格式字符串中的 `{}` 占位符与多个参数；
- `{{` / `}}` 花括号转义；
- `format(...)` 返回字符串；
- `print` 不换行、`println()` 空行；
- 显式类型转换（Int/Float/String/Bool 之间）。

## 约束
- 不读取任何输入（stdin、args、环境变量、文件都不要用）。
- 把完整程序写入工作目录下的 `main.hydro`，入口为 `fn main() -> Int`，成功时返回 `0`。
- 评测命令：`hydrogen run main.hydro`。stdout 逐字节比对，退出码必须为 0，stderr 不检查。
- 只使用 H 语言与内建能力；不要调用外部程序或网络。

## 输出规格（必须逐字节一致）
程序用 `println` 按下面顺序输出 8 行（每行描述中的 `<...>` 只是说明，不是要打印的字面量）：

1. `Hydrogen x 3 @ 2.5 = 7.5`
   - 变量：`name = "Hydrogen"`，`qty = 3`（Int），`price = 2.5`（Float）。
   - 用 4 个 `{}` 依次打印 name、qty、price，以及总价 `float(qty) * price`。
2. `braces {} and ok`
   - 用 `{{` 和 `}}` 让格式串输出字面花括号，最后一个 `{}` 填入字符串 `"ok"`。
3. `1-2-3 5`
   - 用 `format("{}-{}-{}", 1, 2, 3)` 得到 `1-2-3`，在同一行再打印它的字节长度（`len`）。
4. `no newline then newline`
   - 先 `print("no newline")`，再 `print(" then newline")`，最后调用一次无参数的 `println()` 结束该行。
5. `int=42 float=1.5 bool=true`
   - 用 3 个 `{}` 依次打印 Int `42`、Float `1.5`、Bool `true`。
6. `str=7 int=12 float=3`
   - 用 3 个 `{}` 依次打印 `str(7)`、`int("12")`、`float(3)`。
7. `empty=[]`
   - 输出固定文本 `empty=[]`。
8. 一个空行（只有换行符）。

最后 `main` 返回 `0`。除上述内容外不要输出任何其他字节（包括行首/行尾多余空格、额外空行）。

## 提示
- H 的 Float 默认以 15 位有效数字打印并去掉多余尾零，所以 `float(3)` 打印为 `3`，`2.5 * 3.0` 打印为 `7.5`。
- `println()` 无参数时只输出一个换行。

## 自测
在包含 `main.hydro` 的目录中运行 `hydrogen run main.hydro`，或使用评测运行器：
`python3 tests/agent_eval/run_agent_eval.py --task print-format --solution-dir <包含 main.hydro 的目录>`。
