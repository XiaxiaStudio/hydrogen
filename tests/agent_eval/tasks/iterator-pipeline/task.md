# 任务：迭代器协议——惰性适配与消费（iterator-pipeline）

## 目标
使用 H 的迭代器协议（`Iterator<T>`）：从数组/字符串/Int 范围/Map 取得 `.iter()`，组合 `map`/`filter`/`take`/`skip`/`rev`/`chain`/`zip`/`enumerate` 等适配器，并用 `collect`/`next`/`fold`/`reduce`/`count`/`any`/`all`/`find`/`last`/`nth` 消费。

## 约束
- 不读取 stdin/args/环境变量/文件。
- 把完整程序写入工作目录下的 `main.hydro`，`fn main() -> Int` 返回 `0`。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对，退出码必须为 0。
- 迭代器是值语义（复制后各自独立前进）；适配器不修改原迭代器；`collect()` 返回 `Array`。
- 数组/Map 的 `iter()` 元素类型：`Array<T>` → `T`；`String` → 单字节 `String`；`Map<K,V>` → 具有 `.first`（键）/.second（值）字段的元素；`enumerate()` → 具有 `.index`/`.value` 字段的元素；`zip()` → 具有 `.first`/`.second` 字段的元素。

## 输出规格（按顺序，严格使用下列表达式与标签）
令 `let nums = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10]`。
1. `even_sq=< (0..=10).iter().filter(|x| x % 2 == 0 && x > 0).map(|x| x * x).collect() >`
2. `take_skip=< (0..10).iter().skip(2).take(3).collect() >`
3. `rev=< (1..=5).iter().rev().collect() >`
4. `chain=< nums.iter().take(2).chain([100, 200].iter()).collect() >`
5. `var it = [10, 20, 30].iter()`；打印 `next=<it.next().unwrap()> <it.next().unwrap()>`。
6. 继续用上面的 `it`：打印 `rest=<it.collect()> count=<[1, 2, 3, 4].iter().filter(|x| x % 2 == 0).count()>`。
7. `fold=<nums.iter().fold(0, |acc, x| acc + x)> reduce=<nums.iter().reduce(1, |acc, x| acc * x)>`
8. `any=<nums.iter().any(|x| x == 9)> all=<nums.iter().all(|x| x < 11)> find=<nums.iter().find(|x| x > 7)>`
9. `last=<nums.iter().last()> nth=<nums.iter().nth(3)>`
10. `let e = [10, 20, 30].iter().enumerate().collect()`；打印 `enumerate=<e.map(|it| str(it.index) + ":" + str(it.value))>`。
11. `let z = ["a", "b", "c"].iter().zip([1, 2].iter()).collect()`；打印 `zip=<z.map(|p| p.first + "=" + str(p.second))>`。
12. `strings=<"abc".iter().map(|c| c.to_upper()).collect()>`
13. `var m = Map { "b": 2, "a": 1, "c": 3 }`；`var keys = m.keys_iter().collect()`，对 `keys` 调用 `sort()` 后打印 `map_keys=<keys>`。
14. `var pairs = m.iter().map(|p| p.first + ":" + str(p.second)).collect()`，对 `pairs` 调用 `sort()` 后打印 `map_pairs=<pairs>`。
    （Map 的迭代顺序未指定，所以必须先排序再打印。）
15. `let empty: Array<Int> = []`；打印 `empty=<empty.iter().collect()> <empty.iter().fold(42, |acc, x| acc + x)>`。

最后 `main` 返回 `0`。`Option`/Array 按默认格式打印（`Some(3)`、`None`、`[1, 2, 3]`）。

## 提示
- `fold(init, |acc, x| ...)` 与 `reduce(init, |acc, x| ...)` 的参数顺序都是先初始值再闭包；`fold` 保留累积器类型，`reduce` 可改变类型。
- 范围的迭代器：`(a..b).iter()` 左闭右开，`(a..=b).iter()` 闭区间；也需要 `.iter()` 才能用适配器。
- `zip` 在较短一侧耗尽时停止；`enumerate` 的 `index` 从 0 开始。
- `Map::keys_iter()` 返回键的迭代器；`Map::iter()` 返回键值对元素（字段 `first`/`second`）。

## 自测
`hydrogen run main.hydro`，或 `python3 tests/agent_eval/run_agent_eval.py --task iterator-pipeline --solution-dir <包含 main.hydro 的目录>`。
