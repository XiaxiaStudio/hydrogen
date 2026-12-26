# 任务：Map 与 Set（map-set）

## 目标
练习 `Map<K, V>`（字面量、`insert`/`get`/`contains_key`/`remove`/`keys`/`len`、索引读写、嵌套 Map）和 `Set<T>`（字面量、`insert` 返回是否新插入、`remove` 返回是否存在、`values`、`len`、`contains`、相等比较）。

## 约束
- 不读取 stdin/args/环境变量/文件。
- 把完整程序写入工作目录下的 `main.hydro`，`fn main() -> Int` 返回 `0`。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对，退出码必须为 0。
- Map 的键迭代顺序/打印顺序未指定，**任何依赖 Map 迭代顺序的输出都必须先排序**（如对 `keys()` 得到的数组调用 `sort()`）。
- 读取不存在的键用 `m["k"]` 会 panic，应使用 `m.get(k)`（返回 `Option`）或 `contains_key`。
- `m[k] = v` 可插入或覆盖；`m[k] += v` 要求键已存在。修改 Map/Set 的绑定必须是 `var`。

## 输出规格（按顺序）
1. 令 `text = "the quick brown fox jumps over the lazy dog the fox"`；按空格 `split(" ")` 得到单词，用 `Map<String, Int>` 统计词频：
   - 已存在时 `counts[w] = counts[w] + 1`（经 `get` 判断），不存在时 `insert(w, 1)`。
   - 对 `counts.keys()` 排序，按 `词=次数` 用单个空格连接（末尾不留空格），打印 `freq=<...>`（按字典序：brown, dog, fox, jumps, lazy, over, quick, the）。
   - 打印 `distinct=<counts.len()> total=<text.split(" ").len()>`。
   - 打印 `has=<counts.contains_key("fox")> get=<counts.get("fox")> missing=<counts.get("cat")>`。
   - `let removed = counts.remove("the")`；打印 `removed=<removed> has_the=<counts.contains_key("the")> len=<counts.len()>`。
2. `var single: Set<Int> = Set { 5, 3, 5, 1, 3 }`（字面量中的重复元素只保留一次）：
   - 打印 `set=<single.values()> len=<single.len()> contains=<single.contains(3)>`。Set 保留插入顺序，`values()` 按插入顺序返回数组。
   - `let dup = single.insert(3)`；`let ins = single.insert(7)`；打印 `insert=<dup> <ins> values=<single.values()>`（`insert` 返回 `Bool`：元素原本不存在并新插入时为 `true`）。
   - `let rm1 = single.remove(3)`；`let rm2 = single.remove(3)`；打印 `remove=<rm1> <rm2> values=<single.values()>`（`remove` 返回 `Bool`：是否删除了元素）。
3. `var words: Set<String> = Set { "pear", "apple", "pear", "fig" }`；打印
   `words=<words.values()> len=<words.len()> eq=<words == Set { "pear", "apple", "fig" }>`。
4. 嵌套 Map：`var grid: Map<String, Map<String, Int>> = Map {}`；`grid.insert("row1", Map { "a": 1, "b": 2 })`；`grid.insert("row2", Map { "a": 3 })`；
   打印 `grid=<grid["row2"]["a"]> sum=<grid["row1"]["b"] + grid["row2"]["a"]>`。

最后 `main` 返回 `0`。数组/`Option`/Bool 用默认格式打印。

## 提示
- `Set<T>` 的 `insert(x)`/`remove(x)` 返回 `Bool`；`Map` 的 `insert` 无返回值，`remove` 返回 `Option<V>`，`get` 返回 `Option<V>`。
- `m.keys()`、`s.values()` 返回新数组；对其排序需要可变的 `var` 绑定（`var keys = counts.keys(); keys.sort()`）。字符串数组默认 `sort()` 按字典序。
- `Set { ... }` 字面量、`Set::new()` 都可用；Set 的相等比较基于元素集合。
- `text.split(" ")` 在本句子上不会产生空段。

## 自测
`hydrogen run main.hydro`，或 `python3 tests/agent_eval/run_agent_eval.py --task map-set --solution-dir <包含 main.hydro 的目录>`。
