# 任务：结构体、枚举与模式匹配（struct-enum-match）

## 目标
用 `struct` + `impl`（方法与静态方法）、带负载的 `enum`、`match` 的多种模式（字面量、绑定、`_`、guard、or-pattern、Int 范围模式、结构体模式与 `..`/字段简写）、`if let` 与 `while let` 完成一组固定查询并输出。

## 约束
- 不读取 stdin/args/环境变量/文件。
- 把完整程序写入工作目录下的 `main.hydro`，`fn main() -> Int` 返回 `0`。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对，退出码必须为 0。
- `match` 必须穷尽；带 guard 的分支不参与穷尽性；同一分支里范围模式不要与闭区间语法写混（`a..b` 是左闭右开，`a..=b` 闭区间，`..x` 小于 x，`a..` 大于等于 a）。
- 注意 `match` 分支的逗号/块写法按 H 语法。

## 需要实现的类型与输出（按顺序）
1. `struct Item { name: String, price: Int, qty: Int }`，并实现：
   - 方法 `fn total(self) -> Int`：返回 `self.price * self.qty`。
   - 静态方法 `fn make(name: String, price: Int) -> Item`：返回 `qty` 为 1 的 Item（字段名与参数同名时可用 `name: name` 写法）。
   构造数组 `items = [Item { name: "pen", price: 120, qty: 3 }, Item::make("ink", 450), Item { name: "pad", price: 990, qty: 2 }]`；
   对每个 item 打印一行 `<name> x<qty> = <total>`；最后打印 `grand=<所有 total 之和>`。
2. `enum Shape { Circle(Int), Rect(Int, Int), Triangle(Int, Int), Point }`，实现：
   - `fn area2(self) -> Int`：`Circle(r)` 返回 `r * r * 314 / 100`；`Rect(w, h)` 返回 `w * h`；`Triangle(b, h)` 返回 `b * h / 2`；`Point` 返回 0。
   - `fn label(self) -> String`（用带 guard 的 match）：
     - `Circle(r)`，`r == 0` → `"degenerate-circle"`；`r > 10` → `"big-circle:<r>"`；其余 → `"circle:<r>"`；
     - `Rect(w, h)`，`w == h` → `"square:<w>"`；其余 → `"rect:<w>x<h>"`；
     - `Triangle(b, h)` → `"triangle:<b>x<h>"`；
     - `Point` → `"point"`。
   对 `[Shape::Circle(2), Shape::Circle(20), Shape::Rect(3, 4), Shape::Rect(5, 5), Shape::Triangle(6, 7), Shape::Point]` 依次打印 `<label> area2=<area2>`。
3. `struct Point { x: Int, y: Int }`，实现 `fn quadrant(p: Point) -> String`（用结构体模式 + guard）：
   - `Point { x: 0, y: 0 }` → `"origin"`；
   - `x == 0` 且 `y > 0` → `"north"`；`x == 0` 其余 → `"south"`；
   - `y == 0`（且 x 不限）→ `"on-x"`；
   - `x > 0 && y > 0` → `"q1"`；`x > 0`（其余）→ `"q4"`；`y > 0`（其余）→ `"q2"`；其余 → `"q3"`。
   对点 `(0,0), (0,5), (0,-5), (3,0), (2,3), (-2,3), (-2,-3), (2,-3)` 依次求 quadrant，用空格连接、去掉尾部空格后打印 `quadrants=<...>`（顺序与给出顺序一致）。
4. `fn grade(score: Int) -> String`（用范围模式）：`< 0` → `"invalid"`；`0` → `"zero"`；`1..10` → `"low"`；`10..=20` → `"mid"`；`>= 21` → `"high"`。
   对 `-5, 0, 1, 9, 10, 20, 21, 100` 生成 `<score>=<grade>`，用空格连接后打印 `grades=<...>`。
5. `fn describe_int(n: Int) -> String`（用 or-pattern、guard、通配符）：`0` 或 `1` → `"tiny"`；偶数 → `"even:<n>"`；其余 → `"odd:<n>"`。
   对 `-4, 0, 1, 2, 7, 8` 生成结果，用逗号连接后打印 `describe=<...>`。
6. `var stack = [1, 2, 3]`；用 `while let Option::Some(v) = stack.pop() { ... }` 把弹出的值依次放入 `popped` 数组；循环结束后打印 `popped=<popped> stack=<stack>`（`stack` 应为空数组）。
7. 用 `if let Shape::Rect(w, h) = Shape::Rect(6, 8) { ... }` 打印 `iflet=<w * h>`。

最后 `main` 返回 `0`。数组/字符串/整数按默认格式打印（`[1, 2, 3]`、`true` 等）。

## 提示
- 结构体模式字段顺序任意，字段简写 `Point { x, y }` 等价于绑定；`Point { .. }` 可做兜底。
- `..0` 表示小于 0，`21..` 表示大于等于 21；负数范围字面量如 `-5..0` 是允许的。
- `if let` 的绑定只在 then 块内可见；`while let` 每轮重新求值 scrutinee。
- Item 的 `make` 是静态方法，用 `Item::make(...)` 调用；普通方法用 `it.total()`。

## 自测
`hydrogen run main.hydro`，或 `python3 tests/agent_eval/run_agent_eval.py --task struct-enum-match --solution-dir <包含 main.hydro 的目录>`。
