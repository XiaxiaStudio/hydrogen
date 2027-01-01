# 第 4 章：泛型、trait 与迭代器

> 目标：会用泛型函数/结构体/枚举与 trait 约束，理解静态分派与 `dyn Trait` 的区别，能用闭包和迭代器写出简洁的数据处理代码，并用 `Box<T>` 表达递归类型。
> 预计时间：50–70 分钟。前置：[第 2 章](02-collections-and-strings.md)、[第 3 章](03-errors-and-testing.md)。

## 4.1 泛型函数、结构体与枚举

```hydrogen
fn identity<T>(x: T) -> T {
    x
}

struct Wrapper<T> {
    value: T,
}

impl<T> Wrapper<T> {
    fn get(self) -> T {
        self.value
    }

    fn map<U>(self, f: fn (T) -> U) -> Wrapper<U> {
        Wrapper { value: f(self.value) }
    }
}

enum Either<A, B> {
    Left(A),
    Right(B),
}

fn main() {
    println("{} {}", identity(42), identity("hi"))
    let w = Wrapper { value: 3 }
    println("{} {}", w.get(), w.map(|x| x * 2).get())
    let e: Either<Int, String> = Either::Left(7)
    let text = match e {
        Either::Left(n) => "left " + str(n),
        Either::Right(s) => "right " + s,
    }
    println("{}", text)
}
```

- 泛型参数写在 `<>` 中：`fn identity<T>(x: T) -> T`、`struct Wrapper<T>`、`enum Either<A, B>`、`impl<T> Wrapper<T>`；方法还可以有方法级类型参数（`fn map<U>(...)`）。
- 类型实参由实参和期望类型**推断**，不写 `identity::<Int>(1)`（用户函数/方法不支持 turbofish；只有 `size_of::<T>()`、`align_of::<T>()`、`offset_of::<T>("field")` 使用显式类型实参）。
- 结构体/枚举的类型参数**不能**带 trait 约束；约束写在函数、impl 或方法上：`fn show_twice<T: Describe>(v: T)`、`impl<T: Show> Show for Wrapper<T>`。多个约束用 `+`（如 `<T: Show + Describe>`，每个 trait 都必须已声明）。
- 泛型按具体类型单态化：同一泛型函数用 `Int` 和 `String` 调用会生成各自的代码；类型检查在实例化时完成。没有 `where` 子句、没有 `const` 泛型。
- 在泛型函数体内，只能调用约束 trait 提供的方法或普通运算；例如 `T: Describe` 才能写 `v.describe()`。
- 泛型函数作为值使用时需要函数类型上下文（`let f: fn (Int) -> Int = identity`）；泛型构造器（如 `Option::None`）需要类型上下文。

## 4.2 trait、静态分派与 `dyn Trait`

```hydrogen
trait Describe {
    fn describe(self) -> String
    fn loud(self) -> String {
        self.describe().to_upper()
    }
}

struct Point {
    x: Int,
    y: Int,
}

struct Robot {
    id: Int,
}

impl Describe for Point {
    fn describe(self) -> String {
        format("Point({}, {})", self.x, self.y)
    }
}

impl Describe for Int {
    fn describe(self) -> String {
        "Int(" + str(self) + ")"
    }
}

impl Describe for Robot {
    fn describe(self) -> String {
        "Robot#" + str(self.id)
    }
}

fn show_twice<T: Describe>(v: T) -> String {
    v.describe() + " / " + v.loud()
}

fn render_all(items: Array<dyn Describe>) -> String {
    var out = ""
    for item in items {
        out = out + item.describe() + ";"
    }
    out
}

fn main() {
    let p = Point { x: 1, y: 2 }
    println("{}", show_twice(p))
    println("{}", show_twice(7))

    // dyn Trait 需要类型标注（或期望类型）来触发转换
    let d: dyn Describe = Point { x: 3, y: 4 }
    println("{}", d.describe())
    let items: Array<dyn Describe> = [Point { x: 5, y: 6 }, Robot { id: 9 }, 12]
    println("{}", render_all(items))
}
```

- `trait` 声明一组方法；`impl Trait for Type { ... }` 实现它。没有默认体的方法必须实现；带默认体的方法（如 `loud`）可以省略或覆盖。一个 trait 对同一类型只能实现一次，也可以为 `Int`/`String`/`Box<T>` 等实现自定义 trait。
- 泛型约束 `T: Describe` 的调用是**静态分派**：编译器为每个具体 `T` 选择对应实现（单态化），性能与直接调用相同。
- `dyn Describe` 是 **trait 对象**：具体类型在运行期才确定，方法经 vtable 动态分派。它必须由**期望类型**驱动转换：`let d: dyn Describe = Point { ... }`、`Array<dyn Describe>` 元素、函数参数/返回、结构体字段等；`let d = Point { ... }` 仍然是具体的 `Point`，不是 trait 对象。trait 名本身不能当类型用（`let x: Describe` 报错，要写 `dyn Describe`）。
- 对象安全（能用作 `dyn Trait` 的条件）：每个方法以 `self` 为第一参数；方法不能是泛型；trait 不能声明关联类型；方法的参数/返回不能提及 `Self`。不满足时会报 `trait ... is not object safe`。`dyn` 上只能调用该 trait 声明的方法，不能调用具体类型的固有/静态方法，也没有向下转型。
- `dyn Trait` 是堆单元 + vtable，遵循值语义（复制时深克隆负载），可用 `==`/`!=`（两边必须是同一个 `dyn Trait` 类型）和 `{}` 格式化（经负载的格式化；不可打印时输出 `<unprintable>`）。对象单元由运行时堆分配，不可达后由 GC 回收（见 SPEC §11.1）。
- trait 目前不支持常量、关联函数（无 `self` 的方法）、`impl Trait`、supertrait 或泛型 trait 参数。关联类型与方法级泛型 trait 方法已实现，但只能静态分派（不是对象安全的），详见 [SPEC §7.2](../SPEC.md)。

## 4.3 闭包与函数值

```hydrogen
fn apply_twice(x: Int, f: fn (Int) -> Int) -> Int {
    f(f(x))
}

fn make_adder(n: Int) -> fn (Int) -> Int {
    |x| x + n
}

fn main() {
    let inc = make_adder(1)
    println("{}", inc(5))
    println("{}", apply_twice(3, |x| x * x))
    // 函数类型：fn (参数类型, ...) -> 返回类型
    let add: fn (Int, Int) -> Int = |a, b| a + b
    println("{}", add(2, 3))

    // 闭包按值捕获创建时的变量；之后外部变量再变化不影响它
    var factor = 10
    let scale = |x: Int| x * factor
    factor = 20
    println("{} {}", scale(3), factor)
    println("{}", [1, 2, 3].map(scale))
}
```

- 闭包写法：`|x| x + 1`、`|x: Int, y: Int| -> Int { x + y }`、`|| 42`。参数/返回类型可标注；无标注时从**期望的函数类型**推断（`map`、函数参数、带类型的 `let`）；没有上下文又没有参数标注会报错。
- 闭包按值捕获外部变量，捕获的是创建闭包时的副本；**不能在闭包内修改被捕获的变量**（编译错误）。闭包内部自己声明的 `var` 可以正常修改。
- 函数类型写作 `fn (A, B) -> R`（`fmt` 会在 `fn` 后加空格）。函数名可以直接作为函数值使用，只要上下文给出函数类型。
- 函数值不能比较 `==`/`!=`，不能格式化（打印为 `<unprintable>`），也不能作为 `Map` 键。
- 闭包可以嵌套、作为参数/返回值传递、存进数组/结构体/Option 等；`map`/`filter`/`reduce` 等标准方法都接收闭包。

## 4.4 迭代器

```hydrogen
fn main() {
    let xs = [1, 2, 3, 4, 5, 6]
    let evens = xs.iter().filter(|x| x % 2 == 0).map(|x| x * 10).collect()
    println("{}", evens) // [20, 40, 60]
    println("{}", xs.iter().fold(0, |acc, x| acc + x)) // 21
    println("{}", (1..=4).iter().rev().collect()) // [4, 3, 2, 1]
    println("{}", xs.iter().skip(1).take(3).collect()) // [2, 3, 4]
    println("{} {}", xs.iter().any(|x| x > 5), xs.iter().all(|x| x > 0))
    println("{}", xs.iter().find(|x| x % 3 == 0).unwrap()) // 3

    let pairs = ["a", "b"].iter().zip([1, 2].iter()).collect()
    for p in pairs {
        println("{}={}", p.first, p.second)
    }

    // 只有 next() 会推进迭代器本身；collect 使用快照
    var it = xs.iter()
    println("{}", it.next().unwrap()) // 1
    let rest = it.collect()
    println("{} {}", rest, it.next())
}
```

完整可运行版本见 `examples/learn/08_iterators.hydro`。

- 源：`Array.iter()`/`into_iter()`（快照）、`String.iter()`（逐字节）、`(a..b).iter()`/`(a..=b).iter()`、`Map.iter()`（`IterPair` 的 `first`/`second`）、`Map.keys_iter()`/`values_iter()`、`Set.iter()`（插入顺序）。
- 惰性适配器：`map`、`filter`、`filter_map`、`take`、`skip`、`zip`、`enumerate`（元素是 `Indexed` 的 `index`/`value`）、`chain`、`rev`（**急切**：物化后反转，要求有限迭代器）。
- 消费操作：`next()`（唯一原地推进的方法）、`collect()`（收集为 `Array<T>`，只支持数组）、`count`、`any`、`all`、`find`、`fold`/`reduce`、`last`、`nth`；`any`/`all`/`find`/`nth`/`take` 会短路。
- 迭代器是值语义：复制/传参/`for x in it` 都使用快照副本；`.map(...)`/`.collect()` 不消耗原迭代器。`next()` 要求可变位置（`var` 变量/可变字段/元素），否则报 `cannot mutate receiver of mutating method 'next'`。
- 迭代器不能 `==`/`!=`、不能格式化、不能作 `Map` 键；用户类型不能自己实现 `Iterator`/`IntoIterator`；没有 `sum`/`min`/`max`/`flat_map`/`step_by` 等。
- `for x in array` 不会隐式产生 `Iterator`（仍是原数组语义，循环体内不能修改根变量）；`for x in it` 才消费迭代器快照。

## 4.5 `Box<T>` 与递归类型

```hydrogen
struct Node {
    value: Int,
    next: Option<Box<Node>>,
}

fn sum(head: Option<Box<Node>>) -> Int {
    match head {
        Option::Some(b) => {
            let node = b.get()
            node.value + sum(node.next)
        }
        Option::None => 0,
    }
}

fn main() {
    let list = Option::Some(Box::new(Node {
        value: 1,
        next: Option::Some(Box::new(Node { value: 2, next: Option::None })),
    }))
    println("{}", sum(list)) // 3
    let b = Box::new(42)
    println("{} {}", b.get(), b) // 42 Box(42)
    var cell = Box::new(1)
    cell.set(2)
    println("{}", cell.get()) // 2
}
```

- `Box<T>` 是内建堆装箱：`Box::new(expr)` 创建；`b.get()` 返回负载的深克隆；`b.set(v)` 替换负载（**mutating**，要求 `b` 是可变位置）。Box 自身不暴露地址，不能 `&` 借用或解引用。
- 递归值类型（如 `struct Node { next: Option<Node> }`）会报 `recursive value type is not supported (break the cycle with Box<T>)`；用 `Box<Node>` 或 `Option<Box<Node>>` 打断按值包含环。
- Box 是值语义：`let copy = b` 深克隆负载；`copy.set(...)` 不影响 `b`；`==` 按负载结构比较；打印为 `Box(<payload>)`。
- 不能为内建 `Box<T>` 写固有 `impl Box<T>`；但可以写 trait 实现（如 `impl<T: Show> Show for Box<T>`）。
- 需要小心：如果程序自己声明了名为 `Box` 的结构体/枚举/别名，它在整个程序内**遮蔽**内建 `Box<T>`。初学阶段不要自定义名为 `Box` 的类型。
- Box 单元由运行时堆分配；1.2 阶段一起原生运行时带保守标记-清除 GC，不可达的 Box 单元会被回收复用（但保守扫描可能延迟回收，长循环仍应避免无谓的大对象深克隆；内存/GC 规则见 SPEC §11.1，实践见第 6 章）。

## 常见错误与坑

- **无法推断类型实参**：`let o = Option::None` 报 `cannot infer type argument 1 of enum 'Option'`，`let r = Result::Ok(2)` 报 `cannot infer type argument 2 of enum 'Result'`，`let xs = []` 报 `cannot infer the element type of an empty array`，泛型函数无法从参数推断 `T` 时报 `cannot infer type parameter ... of function ...`——都要求加类型标注/期望类型。加类型标注（`let xs: Array<Int> = []`）、给函数补返回类型，或提供期望类型。
- **对泛型值调用不存在的方法**：`fn f<T>(v: T) { v.describe() }` 报无此方法；需要约束 `fn f<T: Describe>(v: T)`。约束在调用点检查。
- **trait 方法同名歧义**：多个 trait 为同一类型提供同名方法时，编译器可能报歧义；用显式的实现函数或重构 trait。
- **以为 `let d = value` 就是 `dyn Trait`**：不会，它推断为具体类型；必须写 `let d: dyn Trait = value`。反向也不行：trait 名不能直接作类型。
- **`dyn` 上调用固有/静态方法**：只允许 trait 声明的方法；`dyn` 不支持向下转型、`impl Trait`、泛型方法或关联类型的方法。
- **在闭包里修改捕获变量**：报 `cannot mutate assignment target`（被捕获变量只读）。需要可变状态时把状态放在闭包内部，或使用 `Mutex`（第 5 章）等显式共享单元。
- **对临时迭代器调用 `next()`**：`[1, 2].iter().next()` 报 `cannot mutate receiver`；先 `var it = [1, 2].iter()`。
- **`rev()` 的急切性**：`rev()` 在调用时就消费完子迭代器；无限迭代器上会死循环。`collect` 只收集为 `Array`，不是 `Map`/`Set`/`String`。
- **把结构体或枚举改成递归后忘了 Box**：见上。
- **为基本类型实现 trait 的影响范围**：`impl Show for Int` 对整个程序生效，不能为同一个 trait/类型再写第二个实现。

## 练习

### 练习 1：带约束的泛型函数

定义 `trait Named { fn name(self) -> String }`，为 `struct Dog { name: String }` 和 `struct Cat { name: String }` 实现它（`Dog` 返回 `"dog:" + name`，`Cat` 返回 `"cat:" + name`）。写 `fn greet_all<T: Named>(items: Array<T>) -> String`，把每个名字用 `";"` 连接；在 `main` 中分别传入 `[Dog, Dog]` 与 `[Cat]` 并打印。

<details>
<summary>参考答案</summary>

```hydrogen
trait Named {
    fn name(self) -> String
}

struct Dog {
    name: String,
}

struct Cat {
    name: String,
}

impl Named for Dog {
    fn name(self) -> String {
        "dog:" + self.name
    }
}

impl Named for Cat {
    fn name(self) -> String {
        "cat:" + self.name
    }
}

fn greet_all<T: Named>(items: Array<T>) -> String {
    var out = ""
    for item in items {
        out = out + item.name() + ";"
    }
    out
}

fn main() {
    let dogs = [Dog { name: "Rex" }, Dog { name: "Fido" }]
    let cats = [Cat { name: "Mog" }]
    println("{}", greet_all(dogs))
    println("{}", greet_all(cats))
}
```

</details>

## 延伸阅读

- [语言规范](../SPEC.md) §6 泛型、§7 Trait 与分派、§7.1 `dyn Trait`、§7.2 关联类型与泛型 trait 方法、§8.1 迭代器协议、§8 `Box<T>`。
- [README](../../README.md) §4.5、§4.7–§4.8、§4.20。
- 示例：[examples/shapes.hydro](../../examples/shapes.hydro)、[tests/run/traits.hydro](../../tests/run/traits.hydro)、[tests/run/dyn_trait_basic.hydro](../../tests/run/dyn_trait_basic.hydro)、[tests/run/iterators_core.hydro](../../tests/run/iterators_core.hydro)、[tests/run/box_recursive_lists.hydro](../../tests/run/box_recursive_lists.hydro)、[tests/run/generic_enum.hydro](../../tests/run/generic_enum.hydro)。
- 配套示例：`examples/learn/07_generics_traits.hydro`、`08_iterators.hydro`、`09_box_and_closures.hydro`。
- 下一章：[第 5 章：模块、unsafe、FFI 与并发](05-systems-unsafe-ffi.md)。
