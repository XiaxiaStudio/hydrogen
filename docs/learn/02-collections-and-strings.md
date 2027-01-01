# 第 2 章：集合、字符串与模式匹配

> 目标：熟练使用 `Array`、`String`、`Map`、`Set`、`struct`、`enum` 与 `match`，并理解 UTF-8 字节语义和值语义。
> 预计时间：45–60 分钟。前置：[第 1 章](01-getting-started.md)。

## 2.1 `Array<T>`

```hydrogen
fn main() {
    // 修改方法要求接收者是 var 变量
    var xs = [3, 1, 2]
    xs.push(4)
    xs.sort()
    println("xs={} len={} first={} last={}", xs, xs.len(), xs.first(), xs.last())
    println("contains={} at={} slice={}", xs.contains(2), xs[1], xs.slice(1, 3))

    // 高阶方法接收闭包：元素是值，不是下标
    let doubled = xs.map(|x| x * 2)
    let evens = xs.filter(|x| x % 2 == 0)
    let sum = xs.reduce(0, |acc, x| acc + x)
    println("{} {} {}", doubled, evens, sum)

    var words = ["a", "b"]
    words.push("c")
    println("{}", words.join("-"))

    // 值语义：赋值、传参、返回都是独立副本
    var copy = xs
    copy.push(99)
    println("xs={} copy={}", xs, copy)

    // 下标越界、insert/remove 越界都会 panic
    xs.insert(0, 9)
    let removed = xs.remove(1)
    println("removed={} after={}", removed, xs)
}
```

要点：

- `Array<T>` 方法：`len`、`is_empty`、`push`、`pop`（返回 `Option<T>`）、`insert(i, x)`、`remove(i)`（返回被删元素）、`clear`、`reverse`、`sort`（仅 `Int`/`Float`/`String` 元素）、`contains`、`first`/`last`（`Option<T>`）、`slice(start, end)`、`join(sep)`（仅 `Array<String>`）、`map`/`filter`/`reduce`/`any`/`all`/`find`。
- `slice(start, end)` 会钳制越界范围（`start < 0` 当 0、`end > len` 当 `len`、`start > end` 为空），但 `xs[i]` 越界会 panic。
- 修改方法（`push`/`pop`/`insert`/`remove`/`clear`/`reverse`/`sort`）要求接收者可写：`var` 变量、可变字段或可变元素；对 `let` 变量或函数参数调用会编译失败。
- `Array<Bool>` 按位打包，不能对其元素取地址（第 5 章）。

## 2.2 `String` 与 UTF-8 字节语义

**H 的 `String` 按 UTF-8 字节索引和切片，不按 Unicode 码点。** 这是本章最重要的坑。

```hydrogen
fn main() {
    let s = "  Hydrogen  "
    println("'{}' len={}", s.trim(), s.trim().len())
    println("{} {} {}", s.trim().to_upper(), s.trim().to_lower(), s.contains("dro"))
    println("{} {}", "a,b,c".split(","), "banana".replace("na", "NA"))
    println("{} {}", "ab".repeat(2), format("{}={}", "key", 1))
    println("{} {} {}", "42".parse_int(), "2.5".parse_float(), "x".parse_int())

    // "é" 占 2 个 UTF-8 字节，所以 "héllo" 是 6 字节
    let word = "héllo"
    println("bytes={} pieces={}", word.len(), word.chars().len())
    println("first={} first_len={}", word[0], word[0].len())
    println("prefix_slice={} cjk_bytes={}", word.slice(0, 3), "中文".len())
    println("byte_at_1={} equals_e={}", word[1].len(), "é" == "e")
}
```

- 方法：`len`、`is_empty`、`trim`、`split(sep) -> Array<String>`、`contains`、`starts_with`、`ends_with`、`replace(from, to)`、`to_upper`、`to_lower`、`repeat(n)`、`parse_int() -> Option<Int>`、`parse_float() -> Option<Float>`、`slice(start, end)`、`chars() -> Array<String>`。
- `s.len()` 是字节数；`s[i]` 返回第 `i` 个字节（一个单字节 `String`），越界 panic；`slice` 的边界也是字节下标。
- `chars()` **不是**按 Unicode 码点拆分：它和 `for c in s` 一样逐字节产出单字节字符串。多字节字符会被拆成多个“字符”；`"héllo".chars().len()` 是 6，不是 5。
- 字符串不可变：不能给 `s[0]` 赋值。拼接用 `+`，格式化用 `format(fmt, ...)` 或 `println`。
- 解析：`parse_int`/`parse_float` 失败返回 `Option::None`；内建 `int("...")` 失败会 panic。`str(x)` 把值转成字符串。

## 2.3 `Map<K, V>` 与 `Set<T>`

```hydrogen
fn main() {
    // Map：普通代码中键只能是 Int/Float/Bool/String
    var ages = Map { "ada": 36, "linus": 54 }
    ages.insert("grace", 85)
    ages["ada"] += 1 // 复合赋值要求键已存在
    println("ada={} missing={} has_grace={}", ages["ada"], ages.get("nobody"), ages.contains_key("grace"))
    let old = ages.remove("linus")
    println("removed={} len={}", old, ages.len())

    // 遍历顺序未指定：排序后再输出
    var names = ages.keys()
    names.sort()
    println("names={} values_len={}", names, ages.values().len())

    // Set：去重，values()/打印按插入顺序
    var s = Set { 3, 1, 3, 2 }
    let first_insert = s.insert(1) // 1 已存在
    let second_insert = s.insert(4)
    println("{} {} {} {}", s, first_insert, second_insert, s.contains(2))
    println("values={}", s.values())
    s.remove(3)
    println("after={}", s)
}
```

- `Map`：`len`、`is_empty`、`insert(k, v)`（覆盖已有键）、`get(k) -> Option<V>`、`contains_key(k)`、`remove(k) -> Option<V>`、`clear`、`keys()`、`values()`。
- `m[k]` 读取不存在的键会 **panic**（`panic: key not found`）；安全读取用 `m.get(k)`。`m[k] = v` 插入/覆盖；`m[k] += v` 要求键已存在。
- 普通（非泛型）代码中，键类型只能是 `Int`、`Float`、`Bool`、`String`；用结构体等作键会报 `map key type must be Int, Float, Bool, or String, found ...`。泛型 `Map<T, V>` 在实例化时才检查键要求（SPEC §3），入门阶段请先用这四种键。
- `Map` 的 `keys()`/`values()`/打印顺序**未指定**（当前是线性扫描，不保证哈希顺序）；需要稳定输出时先 `sort()` 或不要依赖顺序。
- `Set<T>`：`Set { 3, 1, 3 }`（重复元素只保留第一次出现）、`Set::new()`（需要类型标注或期望类型）、`insert(v) -> Bool`、`remove(v) -> Bool`、`contains(v)`、`len`、`is_empty`、`clear`、`values() -> Array<T>`、`iter()`/`into_iter()`。
- `Set` 的 `values()`/迭代/打印按**插入顺序**；`==` 是无序集合相等；它是线性扫描（无哈希），`insert`/`contains`/`remove` 是 O(n)。
- `Set` 不能直接 `for x in set`，用 `set.values()` 或 `set.iter()`；不能作 `Map` 键，也不支持集合代数运算。
- 平台：`Set<T>` 在 `aarch64-linux` 与 `x86_64-linux` 可用（`x86_64-windows` 拒绝）；与其它容器一样是值语义（`let b = a` 深克隆，修改 `b` 不影响 `a`）。

## 2.4 `struct`

```hydrogen
struct Point {
    x: Int,
    y: Int,
}

impl Point {
    fn dist2(self, other: Point) -> Int {
        let dx = self.x - other.x
        let dy = self.y - other.y
        dx * dx + dy * dy
    }
}

fn main() {
    var p = Point { x: 3, y: 4 }
    println("{} {}", p.x, p.dist2(Point { x: 0, y: 0 }))
    p.x += 1
    let q = p // 值语义：q 是独立副本
    p.y = 100
    println("{} | {}", p, q)
}
```

- 结构体字面量必须给出全部字段（顺序任意），字段类型由声明决定；结构体打印为 `Point { x: 4, y: 100 }` 形式。
- `impl Type { ... }` 中的实例方法第一个参数是 `self`，静态方法没有 `self`，用 `Type::method(...)` 调用。
- `self` 按值传入且不可变：在方法里不能给 `self.x` 赋值，也不能修改调用者的对象。需要“修改”时返回新值（如 `fn moved(self) -> Point { ... }`），或直接在调用方修改 `var` 变量/字段。
- 字段访问 `p.x`、赋值 `p.x = 3` 要求 `p` 的根变量是 `var`。
- 递归值类型（结构体直接或经 `Array`/`Option` 等按值包含自己）非法；需要递归时用 `Box<T>` 打断环（第 4 章）。

## 2.5 `enum` 与 `match`

```hydrogen
enum Shape {
    Circle(Int),
    Rect(Int, Int),
    Dot,
}

impl Shape {
    fn area(self) -> Int {
        match self {
            Shape::Circle(r) => 3 * r * r,
            Shape::Rect(w, h) => w * h,
            Shape::Dot => 0,
        }
    }
}

fn describe(n: Int) -> String {
    match n {
        0 => "zero",
        1 | 2 => "small",
        3..=9 => "medium",
        x if x < 0 => "negative",
        _ => "large",
    }
}

fn main() {
    let shapes = [Shape::Circle(2), Shape::Rect(3, 4), Shape::Dot]
    for s in shapes {
        print("{} ", s.area())
    }
    println()
    println("{} {} {} {}", describe(0), describe(2), describe(7), describe(40))
    println("{}", describe(-5))
}
```

- 枚举变体可带零个或多个负载；构造写 `Shape::Circle(2)`、`Shape::Rect(3, 4)`，无负载变体写 `Shape::Dot`（也可写 `Shape::Dot()`）。
- `match` 是表达式，必须**穷尽**（否则报 `non-exhaustive match`）；每个分支 `模式 [if 守卫] => 表达式`，分支体可以是块。不可达的通配符后面的分支也会报错。
- 模式：`_` 通配符、变量绑定、`Int`/`Bool`/`String` 字面量、`Enum::Variant(...)` 嵌套、or-pattern（`1 | 2`，备选内**不能**绑定变量）、`Int` 范围模式（`0..10` 不含 10、`0..=10` 含两端、`..0`、`10..`、`..=9`；边界必须是整数字面量）、结构体模式（见下）。
- 守卫 `pattern if cond => ...` 只在模式匹配后求值；带守卫的分支不计入穷尽性。
- `if let pattern = expr { ... } else { ... }` 与 `while let pattern = expr { ... }` 复用同一套模式语法，不要求穷尽，适合只关心一种情况时使用。
- 数组模式 `[a, b]`、`[first, ..rest]`、`[..]` 在 `aarch64-linux` / `x86_64-linux` 可用（`x86_64-windows` 报不支持）；`[..]` 匹配任意长度，可作兜底。

结构体模式与 `if let`：

```hydrogen
struct Point {
    x: Int,
    y: Int,
}

fn main() {
    let p = Point { x: 3, y: 0 }
    let where_ = match p {
        Point { x: 0, y } => "on y-axis",
        Point { x, y: 0 } => "on x-axis at " + str(x),
        Point { .. } => "elsewhere",
    }
    println("{}", where_)

    if let Point { x, y: 0 } = p {
        println("x-axis: {}", x)
    } else {
        println("not on x-axis")
    }
}
```

- 结构体模式 `Point { x, y: 0 }`：简写字段 `x` 绑定字段，`y: 0` 精确匹配字段，`..` 忽略剩余字段（必须放最后）；字段顺序任意。省略 `..` 时必须列出全部字段。
- `if let`/`while let` 绑定只读；`while let` 的右侧表达式每轮都会重新求值。`if let` 不支持守卫，需要守卫时用 `match`。
- `match` 的 `scrutinee` 只求值一次；`if`/`while`/`match` 的条件位置直接写结构体字面量会有歧义，需要时加括号。

## 常见错误与坑

- **把 `String` 当字符数组**：`s[i]`、`len()`、`slice`、`split` 都以字节为单位；`"中"[0].len()` 是 1，`"中".len()` 是 3，`"中".chars().len()` 是 3。要处理“字符”，请按 UTF-8 规则自行解码，或使用 `stdlib`/现有库工具。
- **`let` 集合不能修改**：`let xs = [1]; xs.push(2)` 报 `cannot mutate receiver of mutating method 'push'`。
- **`m[k]` 缺失键 panic**：不确定是否存在时用 `m.get(k)` 并把 `Option` 处理掉。
- **依赖 `Map` 的遍历顺序**：`keys()`/`values()` 顺序未指定；测试/输出前先排序，或只做与顺序无关的判断。
- **`for` 里修改被迭代数组**：`for x in xs { xs.push(x) }` 报 `'xs' is being iterated over by an active for loop`；先复制，如 `for x in xs.slice(0, xs.len())`。
- **`match` 不穷尽 / or-pattern 绑定**：漏掉 `_` 或某个枚举变体会报错；`1 | x => ...` 这类带绑定的 or-pattern 暂不支持（报 `or-pattern bindings are not supported yet`），拆成多个分支或改用守卫。
- **值语义的复制成本**：赋值、传参、返回都会深克隆聚合值；大数组/大字符串在循环里反复复制可能很慢，也会持续产生堆分配（GC 会回收不可达块，但长循环仍有高水位与扫描开销，见第 6 章）。函数参数本身是只读的，不会就地修改调用方数据。

## 练习

### 练习 1：统计单词出现次数

把 `"the cat and the hat"` 按空格切分，用 `Map<String, Int>` 统计每个单词出现次数，并按单词字典序打印。

<details>
<summary>参考答案</summary>

```hydrogen
fn main() {
    let words = "the cat and the hat".split(" ")
    var counts: Map<String, Int> = Map {}
    for w in words {
        match counts.get(w) {
            Option::Some(n) => {
                counts.insert(w, n + 1)
            }
            Option::None => {
                counts.insert(w, 1)
            }
        }
    }
    var keys = counts.keys()
    keys.sort()
    for k in keys {
        println("{} {}", k, counts[k])
    }
}
```

注意 `Map {}` 空字面量需要类型标注（或期望类型），否则无法推断 `K`/`V`。

</details>

### 练习 2：枚举计算器

定义 `enum Op { Add, Sub, Mul }` 和 `fn apply(op: Op, a: Int, b: Int) -> Int`，用 `match` 实现三种运算；在 `main` 中对 `(7, 3)` 依次应用三种运算并打印结果。

<details>
<summary>参考答案</summary>

```hydrogen
enum Op {
    Add,
    Sub,
    Mul,
}

fn apply(op: Op, a: Int, b: Int) -> Int {
    match op {
        Op::Add => a + b,
        Op::Sub => a - b,
        Op::Mul => a * b,
    }
}

fn main() {
    for op in [Op::Add, Op::Sub, Op::Mul] {
        println("{}", apply(op, 7, 3))
    }
}
```

</details>

## 延伸阅读

- [语言规范](../SPEC.md) §3 类型、§4.3 结构体、§4.4 枚举、§5.4 `match`、§8 内建类型方法（`Array`/`String`/`Map`/`Set`）。
- [README](../../README.md) §4.5–§4.6、§4.11、§4.13、§4.15。
- 示例：[tests/run/collections.hydro](../../tests/run/collections.hydro)、[tests/run/match_range_patterns.hydro](../../tests/run/match_range_patterns.hydro)、[tests/run/match_struct_patterns.hydro](../../tests/run/match_struct_patterns.hydro)、[tests/run/set_basics.hydro](../../tests/run/set_basics.hydro)；配套示例 `examples/learn/03_arrays_maps_sets.hydro`、`04_structs_enums_match.hydro`、`05_strings_utf8.hydro`。
- 下一章：[第 3 章：错误处理与测试](03-errors-and-testing.md)。
