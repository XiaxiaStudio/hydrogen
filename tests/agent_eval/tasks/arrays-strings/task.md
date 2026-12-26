# 任务：数组操作与字符串字节语义（arrays-strings）

## 目标
练习 H 的 `Array<T>` 与 `String` 内建方法，以及字符串的 UTF-8 字节语义：`len`/`slice`/索引/`chars()` 都以字节计。

## 约束
- 不读取 stdin/args/环境变量/文件。
- 把完整程序写入工作目录下的 `main.hydro`，`fn main() -> Int` 返回 `0`。
- 评测命令：`hydrogen run main.hydro`；stdout 逐字节比对，退出码必须为 0。
- 数组是值语义；修改数组的方法只能对可变（`var`）数组调用。如果对 `let` 绑定调用 `sort`/`push` 等会编译失败，请按需声明为 `var`。
- 迭代数组/字符串的 `for` 循环体内不要修改被迭代的根变量（如需修改先复制）。

## 操作顺序与输出规格（严格按顺序执行并打印）
1. `var xs = [5, 3, 8, 1, 9, 2]`；`for` 循环求和，打印 `sum=<和>`。
2. 对 `xs` 调用 `sort()`（升序），打印 `sorted=<xs>`（数组默认格式如 `[1, 2, 3]`）。
3. 打印 `slice=<xs.slice(1, 4)> contains=<xs.contains(8)> first=<xs.first()> last=<xs.last()>`。
   注意此时 `xs` 是第 2 步排序后的数组；`first()`/`last()` 返回 `Option`，按默认格式打印（`Some(...)` / `None`）。
4. 依次执行：`xs.push(7)`；`let removed = xs.remove(0)`；`xs.insert(2, 6)`；`xs.reverse()`。然后打印
   `mutated=<xs> removed=<removed> len=<xs.len()>`。
5. 计算：
   - `mapped = xs.map(|x| x * 2)`
   - `evens = xs.filter(|x| x % 2 == 0)`
   - `total = xs.reduce(0, |acc, x| acc + x)`
   打印 `map=<mapped> filter=<evens> reduce=<total> any=<xs.any(|x| x > 8)> all=<xs.all(|x| x > 0)> find=<xs.find(|x| x == 6)>`。
6. `let words = ["pear", "fig", "apple", "kiwi"]`；打印 `join=<words.join("-")>`。
7. `let s = "  HeLLo, Hydrogen!  "`；`let t = s.trim()`；打印
   `trim='<t>' len=<t.len()> upper=<t.to_upper()> lower=<t.to_lower()>`（`trim` 结果两侧的单引号是字面量）。
8. 打印 `starts=<t.starts_with("HeLLo")> ends=<t.ends_with("!")> has=<t.contains("Hydro")> replace=<t.replace("Hydrogen", "World")> repeat=<"ab".repeat(3)>`。
9. 打印 `split=<"a,b,,c".split(",")>`（`Array<String>` 的默认格式）。
10. 打印 `parse=<"42".parse_int()> <"-7".parse_int()> <"3.5".parse_float()>`。
11. 打印 `badparse=<"4x".parse_int()> <"x".parse_float()>`。
12. `let u = "héllo"`（源码直接写 UTF-8 字符 é，U+00E9）；打印
    `bytes=<u.len()> slice=<u.slice(1, 3)> chars=<u.chars().len()>`。
    H 的 String 是 UTF-8 字节序列：`len`、`slice`、索引、`chars()` 都按字节计；`slice(1, 3)` 正好取出 é 的两个字节。
13. 定义 `fn count_vowels(s: String) -> Int`：用 `for c in s` 遍历单个字节字符串，统计 ASCII 元音 `a`、`e`、`i`、`o`、`u` 的个数。打印 `vowels=<count_vowels("education")>`。
14. 打印 `index=<"abcdef"[0]> <"abcdef"[5]>`（单字节字符串）。
15. 定义 `fn reverse_ascii(s: String) -> String`：用 `for c in s` 逐个字节取出并拼到结果前面（或用其他方式反转 ASCII 字符串）。打印 `reverse=<reverse_ascii("hydrogen")>`。

最后 `main` 返回 `0`。不要输出其他内容。Bool 按 `true`/`false`，`Option` 按 `Some(x)`/`None` 打印。

## 提示
- 数组 `sort()` 只对 `Int`/`Float`/`String` 元素可用；本题只有 Int。
- `reduce` 的参数顺序是 `reduce(init, |acc, x| ...)`。
- `String` 的 `replace(from, to)` 会替换所有出现；`split` 保留空段（所以 `"a,b,,c".split(",")` 有 4 个元素，其中一个是空串）。
- `parse_int()`/`parse_float()` 返回 `Option`。

## 自测
`hydrogen run main.hydro`，或 `python3 tests/agent_eval/run_agent_eval.py --task arrays-strings --solution-dir <包含 main.hydro 的目录>`。
