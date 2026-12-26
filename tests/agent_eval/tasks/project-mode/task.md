# 任务：项目模式——hydrogen.toml、src/ 导入与入口（project-mode）

## 目标
在 H 的**项目模式**下工作：评测工作目录含 `hydrogen.toml`（`[package] name = "inventory"`、`entry = "main.hydro"`）以及 `src/format.hydro`、`src/model.hydro`。评测运行器在项目根目录执行**不带文件参数**的 `hydrogen run`（即 `hydrogen run`），编译器会读取最近的 `hydrogen.toml`、以 `entry` 为入口，并搜索项目 `src/` 解析导入。

## 约束
- 不读取 stdin/args/环境变量；不要修改 `hydrogen.toml` 与 `src/` 下的文件。
- 把解答写入工作目录根下的 `main.hydro`（`hydrogen.toml` 的 `entry` 指向它）。
- 评测命令：`hydrogen run`（在项目根，不带文件参数）；stdout 逐字节比对，退出码必须为 0。
- 评测环境只是普通文件系统上的临时目录（没有 git 依赖、没有网络）。
- 先阅读 `src/model.hydro` 与 `src/format.hydro` 了解可用的类型与函数，不要重复实现它们。

## 项目内容（请自行查看源文件确认签名）
- `src/format.hydro`：`money(cents: Int) -> String`（把“分”格式化为 `元.角分`，如 125 → `1.25`）；`pad_left(s: String, width: Int) -> String`（左侧补空格到至少 width 字节）。
- `src/model.hydro`：`import "format.hydro"`；定义 `struct Item { name: String, qty: Int, cents: Int }` 及方法 `total(self) -> Int`（返回 `qty * cents`）；定义 `receipt(items: Array<Item>) -> String`（每行商品明细，最后一行 `TOTAL <金额>`；`receipt` 返回的字符串中末行前带 `\n`，行尾不带 `\n`）。
- 导入是扁平命名空间：`main.hydro` 导入 `model.hydro` 后，`model.hydro` 又导入的 `format.hydro` 中的声明（如 `money`）也在同一命名空间可见；但本题只需要 `Item` 与 `receipt`。

## 需要实现的 main.hydro
1. 用 `import "model.hydro"` 导入模型模块（项目 `src/` 是导入搜索路径；从根目录的 `main.hydro` 也可以用 `import "src/model.hydro"`，两者指向同一文件）。
2. 构造数组 `items`（按此顺序）：
   - `Item { name: "pen", qty: 2, cents: 125 }`
   - `Item { name: "ink", qty: 1, cents: 450 }`
   - `Item { name: "pad", qty: 3, cents: 299 }`
3. `println("{}", receipt(items))` 打印收据全文（多行；由 `receipt` 生成，不要手工拼）。
4. 再打印一行 `total_cents=<三个 item 的 total() 之和>`（用 `items[0].total() + items[1].total() + items[2].total()` 计算）。
5. `fn main() -> Int` 返回 `0`。

## 输出（程序的 stdout 必须逐字节匹配）
- 收据前 3 行为 `receipt(items)` 生成的明细行（商品名左补空格到 8 字节、` x<qty>`、价格列、金额列），第 4 行为 `TOTAL <总金额>`；
- 第 5 行为 `total_cents=<分>`；
- 不要额外输出空行或调试信息。

## 提示
- 项目模式：不带文件参数运行 `hydrogen run` 时会从当前目录向上查找 `hydrogen.toml`，入口为 `entry` 指定的 `main.hydro`；`hydrogen.toml` 的包名/版本仅作元数据。
- 直接运行 `hydrogen run main.hydro` 也可以，但评测使用的是项目模式（不带文件参数），所以不要依赖文件名以外的 cwd 假设。
- 本地自测：在任务工作目录执行 `hydrogen run`。

## 自测
`python3 tests/agent_eval/run_agent_eval.py --task project-mode --solution-dir <包含 main.hydro 的目录>`（运行器会把 `hydrogen.toml` 与 `src/` 放入临时工作目录并以项目模式运行）。
