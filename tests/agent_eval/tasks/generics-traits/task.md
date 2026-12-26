# 任务：泛型、Trait 与默认方法（generics-traits）

## 目标
实现两个 trait（含默认方法）、若干具体 impl、泛型 struct（`Box<T>`、`Pair<A, B>`）及带 trait 约束的泛型 impl 与泛型函数，按固定格式输出。

## 约束
- 不读取 stdin/args/环境变量/文件。
- 把完整程序写入工作目录下的 `main.hydro`，`fn main() -> Int` 返回 `0`。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对，退出码必须为 0。
- H 的 trait 是静态分派（编译期单态化），没有 `dyn Trait`；trait 约束写在类型参数上，如 `fn f<T: Describe>(x: T)`。
- 字符串拼接用 `+`，整数转字符串用 `str(...)`。

## 需要实现的内容
### trait 与类型
- `trait Describe`：
  - 必需方法 `fn label(self) -> String`；
  - 默认方法 `fn describe(self) -> String` 返回 `"[" + self.label() + "]"`；
  - 默认方法 `fn describe_twice(self) -> String` 返回 `self.describe() + self.describe()`。
- `trait Score`：必需方法 `fn score(self) -> Int`。
- `struct Box<T> { value: T }`：为满足 `T: Describe` 的 `Box<T>` 实现 `Describe`：`label` 返回 `"Box(" + self.value.label() + ")"`（其余用默认方法）。
- `Int` 实现 `Describe`：`label` 返回 `"int:" + str(self)`；实现 `Score`：`score` 返回 `self`。
- `String` 实现 `Describe`：`label` 返回 `"str:" + self`；实现 `Score`：`score` 返回 `self.len()`（字节数）。
- `struct Item { name: String, price: Int }` 实现 `Describe`：
  - `label` 返回 `"item:" + self.name`；
  - **覆盖** `describe` 返回 `self.label() + "@" + str(self.price)`；
  - 实现 `Score`：`score` 返回 `self.price`。
- `struct Pair<A, B> { first: A, second: B }`：
  - `impl<A: Describe, B: Describe> Describe for Pair<A, B>`：`label` 返回 `self.first.label() + "+" + self.second.label()`（`describe` 用默认方法）；
  - `impl<A: Score, B: Score> Score for Pair<A, B>`：`score` 返回 `self.first.score() + self.second.score()`。
- 泛型函数 `fn total_score<T: Score>(items: Array<T>) -> Int`：遍历数组累加 `it.score()` 并返回。
- 泛型函数 `fn describe_all<T: Describe>(items: Array<T>) -> String`：遍历数组，把每个 `it.describe()` 后接 `";"` 拼成字符串返回。

### 输出（按顺序，每行用 `{}` 打印对应表达式）
1. `(5).describe()`
2. `(5).describe_twice()`
3. `Item { name: "pen", price: 120 }.describe()`（注意 Item 覆盖了 describe）
4. `"hello".score()`
5. `total=<total_score([1, 2, 3, 4])> <total_score([Item { name: "a", price: 10 }, Item { name: "b", price: 35 }])>`
6. `strings=<total_score(["ab", "cde", "f"])>`
7. `Box { value: 7 }.describe()`
8. `describe_all([Box { value: 5 }, Box { value: 7 }])`
9. `Box { value: Pair { first: 1, second: 2 } }.describe()`
10. `pair_score=<total_score([Pair { first: 1, second: 2 }, Pair { first: 3, second: 4 }])>`
11. `describe_all([Pair { first: 1, second: "two" }, Pair { first: 3, second: "four" }])`

最后 `main` 返回 `0`。输出中不要出现额外空行或空格。

## 提示
- 第 3 行不能用 `describe_twice()`；第 1、2 行才用 Int 的默认/覆盖行为。
- 泛型 impl 的约束写在 `impl<...>` 上，如示例：`impl<T: Show> Show for Box<T>`。
- `Box { value: 7 }.describe()` 没有显式类型标注时由结构体字面量和 trait impl 推断 `Box<Int>`。
- `Array<String>`、`Array<Item>` 作为 `total_score` 的实参时由元素类型推断 `T`。

## 自测
`hydrogen run main.hydro`，或 `python3 tests/agent_eval/run_agent_eval.py --task generics-traits --solution-dir <包含 main.hydro 的目录>`。
