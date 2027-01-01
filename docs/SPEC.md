# Hydrogen (H) 语言规范 v1.6.1

本文档描述 Hydrogen 1.6.0（在 1.0–1.5 基础上纳入 1.5.0 语言增量：泛型 trait、const 泛型、显式类型实参、基础 async/await，以及 1.6.0 的编译器设置与诊断本地化；语言保持 1.x 兼容）已实现的语法和语义。未标注“计划”的内容均已有端到端测试覆盖。

> 示例片段为了简洁可能省略外层 `fn`；实际程序中 `let`/`var`/表达式语句只能出现在函数、方法、测试块或块表达式内部，顶层只能放声明。

---

## 1. 源文件与词法

- 源文件扩展名：`.hydro`（1.1.0 起；1.0.0 使用 `.hy`，现已不再接受），UTF-8 编码；`import` 可省略扩展名（自动补全 `.hydro`）。平台门控模块以 `.linux.hydro`/`.windows.hydro` 结尾（构建约定，非语言语法）。
- 注释：`//` 行注释；`/* ... */` 块注释（可嵌套）。
- 标识符：`[A-Za-z_][A-Za-z0-9_]*`。
- 关键字：

```text
fn let var if else while for in loop break continue return
match struct enum impl trait import const type true false test extern
```

- 字符串字面量：双引号；转义 `\n \t \r \0 \\ \" \' \xHH \u{...}`。
- 整数字面量：十进制，或 `0x`/`0b`/`0o` 前缀；支持下划线；范围是 64 位有符号整数。
- 浮点字面量：带小数点或指数；`Float` 为 64 位双精度。
- 布尔字面量：`true`、`false`。
- 运算符与标点：

```text
( ) { } [ ] , ; : :: . .. ..= => -> = + - * / % == != < <= > >=
&& || ! & | ^ ~ << >> += -= *= /= %= &= |= ^= <<= >>= ? _
```

- `#` 用于属性语法（`#[repr(C)]` 等，见 §4.3）；`unsafe`、`as`、`mut` 是上下文关键字（只在 `unsafe { ... }`/`unsafe fn`、`expr as Type`、`*mut T` 等特定位置按关键字解析，仍可作为普通标识符使用）。

### 1.1 语句终止与换行

- 语句可以用 `;` 结束，也可以在行尾/`}` 前省略分号。
- 在 `(...)`、`[...]`、函数调用参数、数组/Map/结构体字面量内部，换行不终止表达式。
- 二元运算符和方法链若要跨行，运算符必须放在上一行末尾，或整体放在括号中。例如：

```hydrogen
let x = (a
    + b)

let y = a +
    b
```

以下写法会被解析为两条语句，而不是一条：

```hydrogen
let y = a
+ b
```

- `return` 后的表达式必须在同一行；`return` 单独一行表示返回 `Unit`。
- `if`/`if let`/`match`/`while let`/块表达式作为语句时可以省略分号。
- `if`/`if let`/`while`/`while let`/`for`/`match` 的条件或 scrutinee 顶层不允许直接写结构体字面量（避免与块 `{` 歧义）；需要时用括号包起来，例如 `if p == (Point { x: 1, y: 2 }) { ... }`。

---

## 2. 程序结构

```ebnf
program   := item*
item      := import | fn | struct | enum | impl | trait | const | type | test
import    := 'import' (String | Ident) ';'?
```

- 顶层声明顺序无关；函数、类型、常量可以先使用后定义。
- 一个程序可以有多个文件（通过 `import`），所有顶层声明进入同一个扁平命名空间。
- 普通程序必须有 `fn main()`（无参数，返回 `Unit` 或 `Int`）。`check` 和 `test` 模式不要求 `main`。
- 没有可见性修饰符；所有顶层声明在程序内可见（通过导入合并）。

---

## 3. 类型

```ebnf
type := '(' [type (',' type)*] ')' '->' type
      | 'fn' '(' [type (',' type)*] ')' '->' type
      | 'dyn' Ident
      | Ident ['<' type (',' type)* '>']
      | Ident ['<' type (',' type)* '>'] '::' Ident {'::' Ident}
      | '<' type 'as' Ident '>' '::' Ident {'::' Ident}
```

- `dyn Trait` 是 trait 对象类型（见 §7.1）。`dyn` 是上下文关键字：仅在类型位置后面紧跟一个标识符时解析为 trait 对象，否则仍按普通类型名解析（兼容旧代码中名为 `dyn` 的用户类型）。
- `Base::Item` 与 `<Base as Trait>::Item` 是关联类型投影（见 §7.2）：`Self::Item`、`T::Item`（`T` 带声明 `Item` 的 trait 约束）、具体类型 `Wrap::Item`、嵌套 `T::Inner::Item`，以及用 `as` 限定 trait 的 `<T as Container>::Item`。投影可用在方法参数/返回值/方法体、结构体/枚举字段、函数签名、类型别名、局部类型标注和泛型实参（如 `Option<Self::Item>`、`Array<T::Item>`）中；具体基类型的投影会在类型检查时归一化为 impl 中绑定的类型。

| 类型 | 语义 |
|---|---|
| `Int` | 64 位有符号整数 |
| `Float` | 64 位 IEEE-754 双精度 |
| `Bool` | 布尔 |
| `String` | 不可变 UTF-8 字符串（字节索引） |
| `Unit` | 单元类型 |
| `Never` | 发散类型；只允许作为函数/闭包返回类型或表达式类型 |
| `Array<T>` | 动态数组 |
| `Box<T>` | 内建堆装箱：单个 8 字节堆单元，持有 `T` 负载；用于递归类型与显式堆间接（值语义，复制时深克隆） |
| `dyn Trait` | trait 对象：堆单元持有 vtable 指针与负载，支持动态分派；见 §7.1 |
| `Map<K, V>` | 哈希表；`K` 应为可哈希类型（`Int`/`Float`/`Bool`/`String`） |
| `Set<T>` | 插入顺序确定的去重集合（内建；堆句柄；`T` 必须可结构相等且可深克隆；构造 `Set { ... }` / `Set::new()`；见 §8“Set<T>”） |
| `Option<T>` | 内建泛型枚举，`Some(T)` / `None` |
| `Result<T, E>` | 内建泛型枚举，`Ok(T)` / `Err(E)` |
| `Json` | 内建 JSON 值类型（null/bool/int/float/string/array/object） |
| `Channel<T>` | 线程安全的多生产者/多消费者队列（内建；无界或有界） |
| `JoinHandle` | `spawn()` 返回的线程句柄（内建） |
| `Mutex<T>` | 互斥锁共享句柄（内建；堆单元：futex 锁字/持有者线程 id/负载槽；复制句柄共享同一把锁） |
| `MutexGuard<T>` | 已加锁的互斥锁句柄（`m.lock()`/`cv.wait(g)` 返回；`get()`/`set(v)`/`unlock()`） |
| `RwLock<T>` | 读写锁共享句柄（内建；多个并发读者或一个写者） |
| `RwReadGuard<T>` / `RwWriteGuard<T>` | 读/写守卫句柄（`get()`/`unlock()`；写守卫另有 `set(v)`） |
| `Condvar` | 条件变量共享句柄（内建） |
| `Once` | 一次性初始化单元共享句柄（内建） |
| `AtomicBool` / `AtomicU8` / `AtomicU16` / `AtomicU32` / `AtomicU64` / `AtomicUsize` | 原子共享句柄（内建；bump 分配的 8 字节对齐 8 字节单元，访问宽度 1/1/2/4/8/8 字节；`load`/`store`/`swap`/`compare_exchange`/`compare_exchange_weak`/`fetch_*`；复制句柄共享同一单元；见 §14.5） |
| `Ordering` | 内存序标量类型（内建；只有 `Ordering::Relaxed`/`Ordering::Acquire`/`Ordering::Release`/`Ordering::AcqRel`/`Ordering::SeqCst` 五个常量，运行时为 `Int` 表示；见 §14.5） |
| `Allocator` | 内建 trait（保留名）：全局分配器钩子接口 `alloc(self, size: Int) -> *mut Bool` / `dealloc(self, ptr: *mut Bool, size: Int)`；由 `#[global_allocator]` 工厂函数返回的类型实现；见 §14.7 |
| `Iterator<T>` | 内建惰性迭代器值（堆状态机；`next()` 产出 `Option<T>`，见 §8.1） |
| `IterPair<A, B>` | 内建泛型结构体 `{ first: A, second: B }`（`zip`/`Map.iter()` 的元素类型，见 §8.1） |
| `Indexed<T>` | 内建泛型结构体 `{ index: Int, value: T }`（`enumerate` 的元素类型，见 §8.1） |
| `(A, B) -> R` / `fn(A, B) -> R` | 函数类型 |
| `*const T` / `*mut T` | 裸指针（原始地址，8 字节）；`*const T` 只读、`*mut T` 可写；见 §14 |
| `Base::Assoc` / `<Base as Trait>::Assoc` | 关联类型投影；归一化为匹配 trait impl 的绑定类型（见 §7.2） |
| `struct` / `enum` | 用户定义类型 |
| 类型别名 | `type Name = Type`；可用于类型标注、构造、静态方法调用和模式匹配；不支持泛型别名 |

- 没有隐式数值转换；`Int` 和 `Float` 不互通。
- 没有 `null`。
- `Never` 可以赋给任意类型（在 `return`、分支、`panic` 等上下文）；`panic()`、`exit()`、不返回的函数具有 `Never`。
- 递归值类型（结构体/枚举通过字段/枚举负载按值直接或间接包含自身，包括经由 `Array`/`Map`/`Set`/`Option`/`Result`/内建 `IterPair`/`Indexed` 等不带 Box 的容器以及类型别名）不支持，报错 `recursive value type is not supported (break the cycle with Box<T>)`。只有通过堆间接——`Box<T>`、`Iterator<T>`、`Channel<T>`、同步原语（`Mutex<T>`/`RwLock<T>`/守卫等）或 `Atomic*` 共享句柄——才能形成递归类型（`Iterator<T>` 是不透明的堆状态机指针，其布局不包含 `T`，因此 `struct Node { v: Int, it: Iterator<Node> }` 合法；`struct Node { next: Mutex<Option<Node>> }` 同样合法），例如 `struct Node { value: Int, next: Option<Box<Node>> }`：`Box<T>` 的负载在每个单元中固定占 8 字节槽（聚合类型按值槽存堆指针），类型布局始终有限。`Atomic*` 是固定宽度句柄、不参与按值包含（且不是泛型，不能写成 `Atomic<Node>`）。`Box<Never>` 非法（`Never` 仅允许作为返回类型）。
- 兼容性：如果程序自己声明了名为 `Box` 的结构体、枚举或类型别名（例如旧代码中的 `struct Box<T> { value: T }`），该声明会在整个程序中遮蔽内建 `Box<T>`（`Box::new`、`Box<T>` 等都解析到用户类型）；只有未声明同名类型时 `Box<T>` 才表示内建堆装箱类型。
- `Map` 的键类型在类型检查阶段检查具体类型；泛型键（如 `Map<T, Int>`）在实例化时必须支持相等比较，否则类型检查报错（Map 按结构相等线性扫描，不要求哈希）。
- `Set<T>` 的元素类型在类型检查阶段检查：支持 `Int`/`Float`/`Bool`/`String`/`Unit`/`Json`/裸指针/`dyn Trait`，以及由支持类型组成的 `Array`/`Box`/`Map`/`Set`/结构体/枚举（`Option`/`Result` 递归检查）；函数、`Iterator`、`Channel`、`JoinHandle`、同步原语、原子类型/`Ordering`、`Range`、`Never` 等被拒绝，报 `Set element type must be equality-comparable and cloneable (got ...)`。`Set` 是保留的内建类型名（不能声明同名用户类型）。`Set<T>` 在 ARM64 与 x86-64 Linux 原生后端实现；x86-64 Windows 目标在生成代码前整体拒绝（见 §8“Set<T>”）。
- 同步原语句柄 `Mutex<T>`/`MutexGuard<T>`/`RwLock<T>`/`RwReadGuard<T>`/`RwWriteGuard<T>`/`Condvar`/`Once` 是共享堆句柄（与 `Channel`/`JoinHandle` 类似）：复制只复制指针，不深克隆锁/负载、也不会再次加锁；详见 §8“同步原语”。

---

## 4. 声明

### 4.1 变量

```hydrogen
let x = 1                 // 不可变
let y: Int = 2            // 不可变，带类型
var z = 3                 // 可变
var w: Float = 1.0
```

- 必须初始化。
- 同一作用域不能重复声明同名变量；嵌套块可以遮蔽外层变量。
- 函数参数不可变。
- 闭包捕获外层变量时按值捕获；在闭包内修改被捕获变量是编译错误。

### 4.2 函数

```ebnf
fn := 'unsafe'? 'fn' Ident generic_params? '(' params ')' ('->' type)? block
params := [param (',' param)* ','?]
param := 'var'? Ident ':' type | 'self'
```

- 返回类型省略时是 `Unit`（不推断函数返回类型；lambda 可以推断）。
- `self` 只能作为方法/ trait 方法的第一个参数。
- 没有函数重载；顶层函数名必须唯一。
- `main` 不能有参数，返回 `Unit` 或 `Int`。
- 函数可在类型参数之后声明 const 泛型参数（`fn fill<const N: Int>(...)`，见 §6）；`main` 与 `extern` 函数不能带 const 泛型参数。
- 自由函数可声明为 `async fn f(...) -> R { ... }`（也支持 `unsafe async fn`）；调用返回 `Task<R>`（立即在 worker 线程开始执行），函数体内可用 `.await` 等待 `Task<T>` 并取得 `T`（失败/取消时 panic）。`async` 仅在 `fn` 前作为上下文关键字识别；async 方法、trait 方法、async 块/闭包和 `async main` 不支持。转义/线程模型见 §8 `Task<T>` 与 §12。
- `unsafe fn` 的函数体是 unsafe 上下文（可做裸指针解引用/指针算术/volatile 访问/调用 unsafe 函数）；在 safe 代码中调用 `unsafe fn`（或 unsafe 方法）是编译错误，见 §14。

### 4.3 结构体

```hydrogen
struct Point { x: Float, y: Float }
struct Empty {}
```

- 字段必须有类型；不能重复。
- 结构体声明前可写 `#[repr(C)]`、`#[repr(packed)]`、`#[repr(align(N))]`（可组合 `#[repr(C, align(16))]`）控制内存布局；默认布局保持不变；详见 §14.4。`repr` 属性只支持结构体/枚举声明（枚举上的 `repr` 会报错）。顶层函数可携带系统钩子属性 `#[panic_handler]` / `#[global_allocator]`（见 §14.7）；顶层 `extern` 声明可携带 `#[link_name = "symbol"]`（见 §4.9）；其他属性/位置报错。
- 结构体字面量必须给出全部字段（顺序任意）：

```hydrogen
let p = Point { x: 1.0, y: 2.0 }
```

- 结构体字面量通过字段类型推断类型实参；const 泛型实参无法从字段推断，必须从变量标注、返回类型或类型别名等期望类型获得，否则报错 `cannot infer the const arguments of struct 'Buf'; add a type annotation`。
- 如果结构体字段是函数类型，可以直接用 `obj.field(args...)` 调用；同名方法优先于函数字段。

### 4.4 枚举

```hydrogen
enum Shape {
    Circle(Float),
    Rect(Float, Float),
    Point,
}
```

- 至少一个变体；变体名不能重复。
- 构造：`Shape::Circle(2.0)`；无负载变体：`Shape::Point` 或 `Shape::Point()`。
- 枚举是带标签联合；模式匹配必须穷尽。

### 4.5 `impl` 与 `trait`

```hydrogen
impl Point {
    fn dist(self, other: Point) -> Float { ... }
    fn origin() -> Point { Point { x: 0.0, y: 0.0 } }
}

impl<T> Wrapper<T> { ... }          // 泛型固有实现

trait Show { fn show(self) -> String }
impl Show for Point { fn show(self) -> String { ... } }
impl<T: Show> Show for Wrapper<T> { ... }

trait Greeter {
    fn name(self) -> String
    fn greet(self) -> String { "Hello, " + self.name() + "!" }
}
impl Greeter for Point {
    fn name(self) -> String { "Point" }
    // greet 可省略，使用默认实现
}

trait Convert<T> {                  // 泛型 trait：参数可用于方法/关联类型/默认方法
    fn convert(self) -> T
}
impl Convert<Int> for Point { fn convert(self) -> Int { self.x } }
impl Convert<String> for Point { fn convert(self) -> String { "point" } }
fn to_int<T: Convert<Int>>(x: T) -> Int { x.convert() }

trait Container {
    type Item;
    type Key: Show;                 // 关联类型可带 trait 约束
    fn first(self) -> Option<Self::Item>;
    fn with<U: Show>(self, f: fn(Int) -> U) -> U { f(0) }  // 方法级泛型参数
}
impl Container for Point {
    type Item = Int;
    type Key = String;
    fn first(self) -> Option<Self::Item> { Option::Some(self.x) }
}
impl<T: Show> Container for Boxed<T> {
    type Item = T;
    type Key = Int;
    fn first(self) -> Option<Self::Item> { Option::Some(self.value) }
}
```

- 固有方法/静态方法用 `impl Type { ... }`。
- trait 实现用 `impl Trait for Type { ... }` 或 `impl<...> Trait for Type { ... }`。
- 实例方法有 `self`；没有 `self` 的是静态方法，通过 `Type::method(...)` 调用。
- 实例方法和静态方法都可以带自身泛型参数（`impl<T> Wrapper<T> { fn map<U>(...) }`）；trait 声明与 trait 实现中的方法也可以带方法级泛型参数（`fn map<U: Show>(...)`），调用时从实参/期望类型推断类型实参（见 §7.2）。
- 每个类型的方法名不能重复（跨多个 impl 也如此）。
- 静态方法名不能与枚举变体名冲突。
- trait 方法必须带 `self`；trait 不能声明关联函数（无 `self` 的方法）。trait 可声明关联类型、方法级泛型参数与 trait 级泛型参数（`trait Convert<T> { ... }`，见 §6/§7.2）；带关联类型或泛型方法的 trait 不是对象安全的，不能用作 `dyn Trait`（见 §7.1）。泛型 trait（`trait T<X>`）与带泛型实参的 supertrait 冻结为不能作为 `dyn` trait object（对象安全诊断），但可正常用于静态分派。
- trait 方法可以只写签名（必须由每个实现提供），也可以带函数体（默认方法）。实现可以省略带默认体的方法，也可以提供同名方法覆盖它；覆盖方法的签名必须与 trait 声明一致。缺少没有默认体的方法仍报错。
- 默认方法体可访问 `self`、调用同一 trait 的其他方法（默认方法或必须实现的方法）、使用参数/返回类型以及 `Self`（表示实现类型）；默认方法体在 trait 自身的抽象 `Self` 上做类型检查，不能访问具体实现的字段或固有方法。
- 省略默认方法时，语义分析会按每个 impl 的目标类型替换 `Self` 与 impl 泛型参数，为该 impl 生成默认方法的副本，其分派与代码生成方式与普通 trait 实现方法相同；默认方法的调用点解析（包括 `T: Trait` 泛型约束上的调用）与 trait 声明方法一致。
- trait 实现中的方法必须与 trait 声明签名一致（含方法级类型参数的数量；对应类型参数必须保留 trait 声明的全部约束），且不能多出方法。
- trait 实现必须为 trait 声明的每个关联类型提供绑定（`type Item = Int;`），不能缺失、重复或绑定 trait 未声明的关联类型；绑定类型必须满足关联类型声明的 trait 约束（如 `type Item: Show;`）。绑定类型中可使用 `Self`、impl 泛型参数与其他关联类型（如 `type Left = Self::Right;`）；递归的关联类型定义报错。
- trait 实现自身可带泛型参数和约束；trait 实现中的方法可带方法级类型参数，数量和位置必须与 trait 声明一致（实现可增加额外约束，但必须保留 trait 声明的约束）。
- 泛型 trait 的实现写作 `impl Convert<Int> for Foo { ... }` 或 `impl<T> Convert<T> for Foo<T> { ... }`；trait 实参数量必须与声明一致，实参必须满足 trait 参数的约束。方法签名按 `Self` 与 trait 实参代入后与 trait 声明比较。
- trait 实参不相交时，同一 trait 可对同一类型多次实现（例如 `impl Convert<Int> for Foo` 与 `impl Convert<String> for Foo` 可共存；`Foo` 上 `x.convert()` 按期望类型消歧）；若目标类型与 trait 实参重叠（包括泛型实现覆盖具体实参，如 `impl<T> Convert<T> for Foo` 与 `impl Convert<Int> for Foo`）则报 `trait 'Convert<Int>' is already implemented for 'Foo'`。非泛型 trait 维持既有规则：对同一个类型定义只能实现一次。
- trait 实现目标可以是结构体、枚举、原始类型（`Int`/`Float`/`Bool`/`String`），或内建 `Box<T>`（如 `impl<T: Show> Show for Box<T>`）；同一 trait 对内建 `Box` 只能有一个实现（通常写成泛型实现）。内建 `Box<T>` 不支持用户编写固有 `impl Box<T>`（`Box` 仅提供内建 `get`/`set`；需要额外方法时可实现 trait）。

### 4.6 类型别名与常量

```hydrogen
type Number = Int
const LIMIT: Int = 100
const GREETING = "hello"
const ORIGIN: Point = Point { x: 0, y: 0 }
```

- 类型别名不支持泛型参数。
- 别名目标可以是关联类型投影（例如 `type WrapItem = Wrap::Item;`；具体基类型的投影按其 trait impl 归一化，见 §7.2）。
- 类型别名可用于：
  - 类型标注（`let x: Alias = ...`、函数参数/返回值、结构体字段等）；
  - 结构体/枚举构造（`Alias { ... }`、`Alias::Variant(...)`）；
  - 静态方法调用（`Alias::method(...)`）；
  - 模式匹配路径（`Alias::Variant`），但别名目标类型必须与 scrutinee 类型匹配。
- 别名到函数/数组/Map/原始类型时，仍可在类型标注位置使用；构造和静态方法只适用于别名到结构体/枚举的情况。
- 常量必须有初始化表达式；类型可省略，由表达式推断。
- 常量初始化表达式在首次使用时惰性求值（实现为函数局部静态变量）；常量之间的直接循环依赖在编译期检测。
- 常量初始化可以包含块、`if`、`match`、lambda 等表达式（不再限制为简单字面量）。
- 常量初始化应避免通过函数调用形成循环（例如 `const A = f()` 且 `f` 读取 `A`）；直接的常量循环会在编译期检测，跨函数的初始化循环属于未定义行为。
- 常量初始化表达式中不能使用 `return`。
- 常量名不能与函数名或内建名冲突。

### 4.7 测试块

```hydrogen
test "addition" {
    assert(1 + 1 == 2)
}
```

- 只在 `hydrogen test` 中生成测试入口；普通 `run/build` 忽略。
- 测试失败（`assert` 失败或 `panic`）会被测试框架捕获，其他测试继续执行。
- 导入文件中的测试块也会被包含在测试运行中。

### 4.8 导入

```hydrogen
import "lib/util.hydro"
import util
```

- 字符串路径或标识符（自动补 `.hydro`）。
- 相对路径相对于当前文件目录解析；找不到时回退到当前工作目录和 `src/`。
- 扁平命名空间，不支持命名空间别名/选择性导入。
- 重复导入去重；循环导入不会无限递归。
- 无法解析的导入是编译错误。

### 4.9 `extern` 声明、调用约定与 `#[link_name]` 符号

```hydrogen
extern "C" fn strlen(s: String) -> Int;
extern "C" fn sin(x: Float) -> Float;
extern "aapcs64" fn atoi(s: String) -> Int;      // aarch64-linux：与 "C" 相同
extern "sysv" fn abs(x: Int) -> Int;             // x86_64-linux：与 "C" 相同

#[link_name = "strlen"]
extern "C" fn my_strlen(s: String) -> Int;       // H 名 my_strlen -> C 符号 strlen
```

- **ABI 字符串**：支持 `extern "C"`、`"aapcs64"`、`"sysv"`、`"win64"`。`"C"` 是目标平台的 C ABI：aarch64-linux 为 AAPCS64，x86_64-linux 为 System V AMD64。`"aapcs64"`（aarch64-linux）与 `"sysv"`（x86_64-linux）是与 `"C"` 完全相同的 ABI 的显式别名：只做目标校验/文档标注，不改变代码生成、参数/返回转换或 ABI 元数据优先级。未知 ABI 字符串报 `unknown extern ABI '<name>' (supported: "C", "aapcs64", "sysv", "win64")`。
- **目标矩阵**（跨 ABI 调用未实现，以下均为明确诊断而非静默生成错误代码）：

  | 目标 | 接受 | 拒绝（清晰诊断） |
  |---|---|---|
  | `aarch64-linux` | `"C"`、`"aapcs64"` | `"sysv"`：`extern "sysv" ABI is not supported for the aarch64-linux target (use extern "C" or extern "aapcs64")`；`"win64"`：`extern "win64" ABI is not supported yet (...)` |
  | `x86_64-linux` | `"C"`、`"sysv"` | `"aapcs64"`：`extern "aapcs64" ABI is not supported for the x86_64-linux target (use extern "C" or extern "sysv")`；`"win64"`：同前 |
  | `x86_64-windows` | `"C"`（Win64 ABI；`"win64"` 在 Sema 仍统一拒绝） | `"sysv"`/`"aapcs64"`：`x64 backend: extern "sysv" ABI is not supported for the x86_64-windows target (use extern "C")` 等；variadic 原型：`variadic C functions are not supported by the x86_64-windows target yet` |

  `"win64"` 当前在所有目标都不可用（Windows FFI 即 `extern "C"`/Win64 ABI；别名拼写由前端统一拒绝），由前端统一拒绝；`"sysv"`/`"aapcs64"` 的跨目标误用由后端按目标拒绝（前端 `hydrogen check` 与目标无关，因此接受这些 ABI 字符串；交叉编译到另一 Linux 目标可正常工作）。
- **`#[link_name = "symbol"]`**：只允许写在顶层 `extern` 声明上；每个声明最多一次；参数必须是单个非空字符串字面量。误用诊断：非 `extern` 顶层函数或写在结构体/枚举/trait/impl/const/type/import/test 上报 `attribute '#[link_name]' is only supported on extern functions`；同一项重复报 `duplicate '#[link_name]' attribute`；非字符串/缺参数报 `attribute '#[link_name]' requires a string literal argument: #[link_name = "symbol"]`；空串报 `#[link_name] symbol must not be empty`（属性在解析期保持宽松，由 Sema 诊断，fmt/LSP 仍可解析）。语义：H 侧名字与调用点不变，导入的 C 符号改为映射后的符号：动态 ELF 的 `.dynsym`/PLT/GOT 导入、DSO 符号校验（缺失时诊断给出 H 名与映射符号，如 `extern "C" function 'my_strlen' (link_name 'missing') is not defined by the linked libraries (...)`) 、`--include` 头文件原型匹配与签名校验、`--ffi-abi`/`[ffi.abi]` 覆盖与内置 ABI 表查询均以 C 符号名为准；多个 H 声明可映射到同一 C 符号（共用一次导入），不同符号清理出的 PLT 标签冲突仍是编译错误。可与 `extern "C"`/`"aapcs64"`/`"sysv"` 任意组合，例如 `#[link_name = "strlen"] extern "sysv" fn slen(s: String) -> Int;`（x86_64-linux）。
- 声明没有函数体，以 `;` 或换行结束；带函数体报 `extern functions cannot have a body`（Sema 诊断；fmt/LSP 仍可解析）。
- 参数类型支持 `Int`、`Float`、`Bool`、`String`；返回类型另可为 `Unit`；不支持泛型、结构体、枚举、指针或函数类型。
- `String` 参数转换为 C 字符串指针（`c_str()`）；返回 `String` 时复制返回的 `const char*`（`NULL` 转为空串）。
- 调用点需要可见的 C 头文件：通过 `--include <header>`、`hydrogen.toml` 的 `[ffi] includes` 提供；链接库通过 `--link <lib>` 或 `[ffi] libs` 提供。Windows 宿主上额外搜索 `INCLUDE`/`CPATH`/`C_INCLUDE_PATH`、Windows SDK 与常见 MSYS2/MinGW 目录及 `hydrogen.exe` 旁 `include/`；找不到标准头时容错（内置 ABI 表与 H 返回类型回退，`--ffi-abi` 仍可覆盖），详见 [WINDOWS_HOST.md](WINDOWS_HOST.md) §4.3。头文件用轻量 C 原型扫描器解析（支持嵌套引号 include、`extern "C"`、属性噪声、多行声明；跳过宏生成/模板/结构体按值等复杂构造）；`--include` 非空校验仍保留。
- 唯一后端（原生）对每个含 `extern` 的程序生成动态链接 ELF（ld.so/PLT/GOT），无 `extern` 时保持静态自包含 ELF。`--link` 支持 `libc`/`libm` 默认及 `m/stdc++/gcc_s/pthread/dl/rt` 映射、用户 `.so` 名/路径/`-l<name>`；定位到的用户库解析 ELF64 `.dynsym` 校验被调用符号（缺失报编译错误，映射符号见 `#[link_name]`）、读取 SONAME 写入 `DT_NEEDED`、路径库写入 `DT_RUNPATH`。
- ABI 优先级：CLI `--ffi-abi name=kind` > `hydrogen.toml` 的 `[ffi.abi]` > 头文件可映射原型 > 内置表（`strlen` u64、`atoi/abs` s32、`sin/cos` f64 等）> 默认（`Int` raw 64、`Float` f64、`Bool` bool、`String` cstr、`Unit` void）。可映射类型：int/long/size_t/uint32_t/uint64_t/pid_t 等整数、double、bool、`char*`/`const char*`、`void`、void*/其他指针（按 H 的 `Int` 句柄）；C `float`、long double、`__int128` 及未知按值 typedef 报错/跳过并回退。原型不兼容（参数个数、Int↔非 char* 整数/指针、Float↔double、Bool↔bool、String↔char*、Unit↔void、变参前缀）报带位置的编译错误（含规范化 C 签名与头文件位置）。
- C/C++ 互操作：C 函数直接调用；C++ 共享库用 `extern "C"` 包装导出（参数/返回用 `int64_t`/`double`/`bool`/`const char*`，对象用 `int64_t` 句柄；异常必须在包装内 catch 并转为错误码），也可直接用修饰名字面名调用；`--link stdc++ --link <libfoo.so>`。异常不得穿越 H 帧；H 不使用 `__libc_start_main`，不运行 atexit/C++ 静态析构/stdio flush；FFI 调用目前仅保证主线程安全；>8 参数、结构体/枚举按值、回调/函数指针、数据符号不跨 FFI。
- `extern` 函数名优先于同名内建函数（例如可覆盖 `sin`）。

---

## 5. 表达式与语句

### 5.1 块

```hydrogen
{
    let a = 1
    let b = 2
    a + b        // 尾表达式，块的值
}
```

- 块可以有若干语句和至多一个尾表达式（最后一个没有分号的表达式）。
- 没有尾表达式时：
  - 如果最后一条语句必然退出（`return`/`break`/`continue`/发散表达式/无 `break` 的 `loop`），块类型为 `Never`；
  - 否则为 `Unit`。
- 块中可以使用 `return`、`break`、`continue`、`?`。

### 5.2 `if` 与 `if let`

- `if cond { ... }` 或 `if cond { ... } else { ... }` 或 `else if ...`。
- `if` 是表达式；没有 `else` 时类型为 `Unit`，有 `else` 时分支类型必须兼容。
- 条件必须是 `Bool`。
- `if let pattern = expr { ... } [else { ... }]`：先求值 `expr`（scrutinee）一次，若匹配 `pattern`，在 then 块内绑定模式变量并求值 then 块；否则求值 `else` 分支（没有 `else` 时为空操作，结果为 `Unit`）。
  - `pattern` 的语法与 `match` 完全相同（见 5.4）：通配符 `_`、绑定、Int/Bool/String 字面量、Int 范围模式（`lo..hi`、`lo..=hi`、`..hi`、`..=hi`、`lo..`）、结构体模式（`Point { x, y: pattern, .. }`）、`Enum::Variant(...)` 嵌套模式、or-pattern（or-pattern 内仍不允许变量绑定）；`if let` 不支持守卫（`pattern if guard` 会报 `match guards are not supported in 'if let'`，需要守卫时请用 `match`）。
  - 模式类型兼容性/诊断与 `match` 相同；由于隐式存在 `_ => else` 通配分支，**不要求**模式穷尽，也不报告非穷尽错误。若用户模式本身不可反驳（如 `x`、`_`），隐式通配分支只是永远不可达，不报 unreachable 错误。
  - 模式绑定为只读变量（与 `match` 相同），仅在 then 块（及其嵌套闭包）内可见；`else` 分支不能引用这些绑定。绑定遵循值语义：聚合类型在逃逸出 then 块（赋值、返回、闭包捕获等）时按值克隆。
  - `if let` 是表达式，可用在任意表达式位置（`let x = if let ... { ... } else { ... }`、函数参数等）。带 `else` 时两个分支类型必须兼容（与 `if` 相同）；不带 `else` 时是 `Unit`，then 块也必须为 `Unit`/`Never`（与无 else 的 `if` 相同，因此 `let x: Int = if let Option::Some(v) = o { v }` 报 `expected Unit, found Int`）。
  - 支持 `else if let ...` 与 `else if ...` 链：`else` 后可直接跟另一个 `if let`/`if`，按顺序尝试，直到 `else { ... }`。
  - 等价脱糖：`if let p = e { a } else { b }` ≡ `match e { p => a, _ => b }`（无 `else` 时 `_ => {}`）；因此求值顺序、绑定作用域、类型检查、`break`/`continue`/`return`/`?` 语义与 `match` 一致。诊断位置指向 `if let`/模式等原始源码位置。

### 5.3 `while`、`while let`、`for`、`loop`

- `while cond { ... }`：条件 `Bool`。
- `while let pattern = expr { ... }`：每次迭代先求值 `expr`（scrutinee）一次；若匹配 `pattern`，在本次迭代体内绑定模式变量并执行循环体，然后进入下一次迭代；若不匹配则退出循环。循环体必须以 `Unit`（或 `Never`）为类型（与 `while` 相同）。
  - 模式语法（含范围模式与结构体模式）、类型兼容性/诊断、只读绑定、or-pattern 限制与 `match`/`if let` 相同；不支持守卫（报 `match guards are not supported in 'while let'`）。
  - scrutinee 每轮重新求值一次（在循环体之前），因此可用 `var o: Option<T> = ...; while let Option::Some(x) = o { ...; o = next }` 之类的写法，或调用每轮返回 `Option`/`Result`/枚举的函数。
  - 循环体内的 `break`/`continue`/`return`/`?` 正常工作：`break` 退出整个 `while let` 循环，`continue` 跳到下一次迭代（重新求值 scrutinee），`return`/`?` 返回到外层函数；嵌套的 `while let`/`for` 互不影响。循环体内可以遮蔽外层同名变量。
  - 等价脱糖：`while let p = e { body }` ≡ `loop { match e { p => body, _ => break } }`。
- `for i in a..b { ... }`：`Int`，不含 `b`；`a..=b` 含 `b`。
- `for x in array { ... }`：遍历 `Array<T>` 元素。
- `for c in string { ... }`：遍历字符串的每个字节，元素是单字节 `String`。
- `for x in it { ... }`：`it` 是 `Iterator<T>` 值时每次迭代调用其状态机的 `next` 并绑定元素（类型 `T`）；`break`/`continue`/`return`/`?` 与其他循环一致，可嵌套。可迭代表达式只求值一次；若它表示已有位置（变量/字段/数组元素等），循环使用其**快照副本**（深克隆），因此循环不会消耗原迭代器，也允许在循环体内修改源变量（例如向被 `iter()` 的数组 `push`）。`for` 循环本身也接受 `Array`/`String`/range 直接迭代（原有语义不变）；`Iterator<T>` 只有在用 `iter()`/`into_iter()`/适配器显式构造后才会出现在 `for` 中（`for x in array` 不会隐式复制数组）。
- `loop { ... }`：无限循环；没有 `break` 时类型为 `Never`。
- `break`/`continue` 只在循环内有效；lambda 内的 `break` 不能跳出外层循环。
- 在 `for x in array/string` 的循环体内不能修改被迭代的变量（或其根变量，例如 `obj.arr` 中的 `obj`），否则报错；需要修改时先复制，例如 `for x in arr.slice(0, arr.len())`。（对 `Iterator<T>` 可迭代值不适用：循环使用快照副本。）

### 5.4 `match`

```hydrogen
match value {
    pattern => expr,
    pattern if guard => expr,
    pattern if guard => { ... },
    pattern => { ... },
}
```

- 模式：
  - `_`：通配符；
  - `name`：绑定整个值；
  - 整数字面量（可带负号）、布尔字面量、字符串字面量；
  - Int 范围模式：`lo..hi`（含 `lo`、不含 `hi`）、`lo..=hi`（含两端），以及开区间形式 `..hi`（`< hi`）、`..=hi`（`<= hi`）、`lo..`（`>= lo`）；缺省的一侧表示 `Int` 域该侧的全部值。
    - `lo`/`hi` 必须是带可选负号的整数字面量（如 `-5..-1`、`-5..=9`）；标识符、字符串、布尔、Float 等简单边界记法会报 `range pattern bounds must be integer literals`（错误位置指向范围模式起始处）；无法解析为简单边界的写法（如括号/运算表达式）报语法错误。
    - 只允许匹配 `Int`；对 String/Bool/枚举等类型使用报 `range pattern cannot match value of type ...`。边界按有符号 64 位整数比较（`>= lo` 且 `< hi` / `<= hi`）。
    - 反向或空范围报 `range pattern has reversed or empty bounds`：`lo..=hi` 要求 `lo <= hi`，`lo..hi` 要求 `lo < hi`；`..hi` 在 `hi` 为 `Int` 最小值时也为空。开区间边界按完整 `Int` 域（`INT64_MIN..=INT64_MAX`）解释。
    - 范围模式可出现在分支顶层、枚举负载、结构体字段、or-pattern 备选以及 `if let`/`while let`（脱糖后的 `match`）中；`..` 单独出现不是合法模式（只作为结构体模式的 rest 字段或数组模式的 rest 元素）。
  - 结构体模式：`TypeName { x, y: pattern, .. }`。
    - `TypeName` 必须是结构体类型名，或解析到同一结构体的类型别名；scrutinee 不是结构体时报 `struct pattern cannot match value of type ...`，名字不匹配时报 `struct pattern 'B' does not match struct 'A'`。没有 `::` 限定的 `Name { ... }` 被解析为结构体模式。
    - 字段可写简写 `x`（绑定该字段，等价于 `x: x`）或 `x: pattern`（字段模式可任意嵌套：字面量、范围、or-pattern、枚举负载、嵌套结构体模式等）；字段书写顺序任意。
    - `..` 忽略其余字段，必须位于字段列表最后（允许其后有一个尾逗号）；如 `Point { x, .. }`、`Point { .. }`。未写 `..` 时必须列出全部字段，否则报 `missing field 'y' in struct pattern for 'Point' (add '..' to ignore the remaining fields)`；未知字段报 `struct 'Point' has no field 'z'`；重复字段报 `duplicate field 'x' in struct pattern for 'Point'`。
    - 字段模式按结构体声明顺序检查，绑定只读、作用域与普通模式相同；泛型结构体按实例化后的字段类型检查；空结构体写 `Empty {}`；带 `..` 的模式中未列出的字段等价于 `_`。
    - 结构体模式可嵌套在枚举负载、结构体字段、or-pattern 备选以及 `if let`/`while let` 中。
  - 数组模式：`[p1, p2, ...]`，可选取 rest 元素 `..` / `..name`，例如 `[a, b]`、`[first, ..rest]`、`[..init, last]`、`[a, .., z]`、`[..]`。
    - 语法：方括号内是以逗号分隔的元素模式（元素模式可为任意嵌套模式：字面量、范围、or-pattern、绑定、结构体模式、枚举模式、嵌套数组模式等）以及至多一个 rest 元素 `..` 或 `..name`；允许尾逗号。rest 元素可位于任意位置：`..` 之前是前缀模式、之后是后缀模式，分别匹配数组开头/结尾的固定长度元素，中间剩余切片由 rest 覆盖（`[first, ..rest]` 绑定除首元素外的尾部；`[..init, last]` 绑定除末元素外的头部；`[a, .., z]` 忽略中间元素）。`..name` 把中间切片绑定为新的 `Array<T>` 快照（元素深克隆），裸 `..` 忽略中间切片，`.._` 等价于裸 `..`。`[..]`（或 `[..rest]`）匹配任意长度数组，`[..]` 对所有 `Array<T>` 不可反驳。
    - 解析：`..` 仅当后跟 `,`、`]` 或“标识符 + `,`/`]`”时作为 rest 解析（因此 `[..rest]`、`[..init, last]`、`[a, .., z]` 是 rest）；`..5`、`..=5`、`..hi`、`lo..hi` 仍按范围模式解析。`[..x]` 是 rest 绑定而 `[..5]` 是开区间范围模式。
    - 类型检查：被匹配值必须是 `Array<T>`，否则报 `array pattern cannot match value of type ...`；每个元素模式按元素类型 `T` 检查（嵌套规则同普通模式），rest 绑定变量类型为 `Array<T>`。固定长度模式 `[p1, ..., pn]` 要求数组长度恰为 n；带 rest 的模式要求长度至少为前缀数 + 后缀数；`[..]` 不检查长度。
    - 绑定：元素绑定/rest 绑定只读、作用域与普通模式相同，可在 guard 与分支体中使用；重名报 `duplicate pattern binding 'x'`（rest 绑定与元素绑定同名同样报错）；多个 rest 报 `an array pattern may contain at most one rest pattern '..'`。
    - 值语义：模式匹配不消耗、不修改被匹配数组；元素绑定与 rest 绑定都是深克隆（绑定出的结构体/数组/枚举等聚合与源数组元素互不影响，反之亦然）。匹配按“长度检查 → 前缀元素 → 后缀元素 → rest 绑定”的顺序进行。
    - 可用位置：`match`、`if let`/`while let`（解析期脱糖为 `match`）、guard（绑定在 guard 中可见）、结构体/枚举/`Option`/`Result` 负载、嵌套数组模式、泛型函数/结构体（实例化后按具体 `T` 检查）；or-pattern 备选同样可包含数组模式（但不允许其中出现绑定，规则同其它 or-pattern）。
  - `Enum::Variant` 或 `Enum::Variant(p1, p2, ...)`，可嵌套；
  - or-pattern：`p1 | p2 | ...`，可用于分支顶层（`0 | 1 => ...`）和枚举参数内部（`Option::Some(0 | 1)`、`Pair::P(0 | 1, 2 | 3)`）；备选按从左到右尝试，第一个匹配的备选生效。
  - 同一套模式语法也用于 `if let` 与 `while let`（见 5.2、5.3）；它们没有 guard，且隐式带一个 `_` 通配分支（`else`/`break`）。
- 枚举变体模式必须写全 `Enum::Variant`。
- or-pattern 的备选目前不允许包含变量绑定（`_` 通配符、字面量、范围模式可以；结构体模式作为备选时其字段（包括简写字段与嵌套子模式）也不得包含任何绑定，例如 `Point { x: a, y: _ } | Point { x: _, y: 0 }` 会被拒绝）；否则报错 `or-pattern bindings are not supported yet; use separate arms or a guard`。需要绑定变量时请拆成多个分支或使用守卫。不支持前导 `|` 或模式分组括号；备选本身只能是模式原子（字面量、范围模式、通配符、结构体模式或枚举模式；绑定被本规则禁止）。
- 守卫：`pattern if guard => body`，`guard` 必须是 `Bool`（或 `Never`）类型的表达式（否则类型错误）。
  - 守卫只在 `pattern` 匹配成功后才求值；守卫为 `false` 时继续尝试后面的分支（不执行该分支 body，模式绑定不会泄漏到后续分支）；为 `true` 时才执行 body。守卫表达式可以产生副作用或 panic，且对一次成功的模式匹配只求值一次（or-pattern 的多个备选匹配成功后也只求值一次）。
  - 该分支模式绑定的变量在守卫和 body 中都可见；绑定只在当前分支作用域内有效，不会遮蔽后续分支或 `match` 之外的变量。
  - 守卫不影响穷尽性：带守卫的分支不计入穷尽性检查，未带守卫的分支仍必须覆盖所有情况。例如 `match x { _ if true => 1 }` 报 non-exhaustive；`match b { true if c => 1, false => 2 }`（`b: Bool`）也报 non-exhaustive，因为 `true` 分支带守卫。
- 穷尽性由模式矩阵算法检查（`sema.cpp` 的 `patternsCover`），并对范围模式、结构体模式与数组模式做了扩展：
  - 通配符/绑定覆盖剩余情况；or-pattern 展开为多个备选参与检查（例如 Bool 上 `true | false` 穷尽，`Option<Bool>` 上 `Option::Some(true | false)` + `Option::None` 穷尽；嵌套在枚举参数中的 or-pattern 同样参与）。
  - `Int` 列按有符号 64 位域做精确区间划分：字面量视为单点，`lo..hi` 为 `[lo, hi-1]`、`lo..=hi` 为 `[lo, hi]`、`..hi` 为 `< hi`、`..=hi` 为 `<= hi`、`lo..` 为 `>= lo`。仅当每个取值都被未带守卫的分支覆盖（存在后续结构体/枚举字段时，要求该取值下剩余列也被覆盖）才通过。因此 `..0 => ..., 0.. => ...`、`..=9 => ..., 10.. => ...`、`0..=9 => ..., 10..=19 => ..., _ => ...` 都穷尽（前两者不需要 `_`）；`0..=9 => ...` 或 `0..=9 => ..., 10..=19 => ...` 单独出现报 non-exhaustive（负数以及 `>= 20` 未覆盖）；`..=9223372036854775807 => ...` 覆盖整个 `Int` 域，因而无需 `_`。
  - 结构体列按乘积类型展开为每个字段一列（声明顺序；由 `..` 省略的字段是通配符）：所有字段都不可反驳的结构体模式（如 `Point { x, y }`、`Point { x, y: _ }`、`Point { .. }`）等价于通配符；含可反驳字段的结构体模式必须与其他分支/通配符一起覆盖所有情况。例如 `Point { x: 0, y } => ..., Point { x: _, y } => ...` 穷尽；只用 `Point { x: 0, y } => ...` 报 non-exhaustive；嵌套结构体/枚举字段、结构体中的范围字段与 or-pattern 同样按列展开（如 `Point { x: 1.., y: 1.. }`、`Point { x: ..0, y: 0 }` 等 9 个分支覆盖 `{x<0,x=0,x>0} × {y<0,y=0,y>0}` 时无需通配符）。
  - 数组列按长度与元素模式检查：固定长度模式只覆盖该长度；rest 模式 `[pre, .., suf]` 覆盖所有长度 `>= pre+suf`，并对前缀/后缀位置施加元素约束（中间元素无约束）。算法对每个有限长度 `L < tailStart` 展开为 L 个元素列递归检查；`tailStart` 之后的全部长度合并为“前 K 列 + 后 M 列”（K/M 为最大前缀/后缀数；足够长时中间无约束列不影响覆盖）。数组列位于结构体/枚举展开后的多列矩阵中时，剩余列仍按矩阵规则一并检查。因此：
    - `[a, ..rest]` 单独出现**不**穷尽（长度 0 未覆盖）；固定长度/rest 模式未能覆盖所有长度时必须加 `_` 或 `[..]`。`[] => ..., [a, ..rest] => ...` 对任意 `Array<T>` 穷尽（长度 0 与长度 >=1 分别覆盖）。
    - `[] => 0, [true, ..rest] => ..., [false, ..rest] => ...` 对 `Array<Bool>` 穷尽（长度 0；长度 >=1 的首元素 true/false 覆盖，rest 元素任意）。
    - `[] => ..., [_] => ..., [true, true] => ..., [true, false] => ..., [false, true] => ..., [false, false] => ..., [_, _, _] => ..., [_, _, _, ..] => ...` 对 `Array<Bool>` 穷尽（长度 0/1/3 固定；长度 2 的 4 种 Bool 组合；长度 >=4 的 rest）。
    - `[0, ..]`、`[1..=9, ..]`、`[_, ..]`、`[]` 对 `Array<Int>` 穷尽。
    - `[..]` 与 `[..name]`（无元素模式的 rest 数组模式）是数组上的不可反驳模式，等价于通配符（`[..name]` 同时绑定整个数组的快照）。
    - 为控制矩阵规模，有限长度最多展开 512 个（超过时保守地报 non-exhaustive，不会误报穷尽）；矩阵/区间/长度展开受有界预算保护，超限报 `match patterns are too complex to check exhaustiveness`。
  - 数组匹配的 non-exhaustive 诊断保留 `non-exhaustive match; add a wildcard '_' arm or cover every case` 前缀，并追加 `(array patterns require a '_' catch-all arm unless every length and element is covered)`。
  - 带守卫的分支不计入穷尽性（规则与之前一致）：例如 `..=9 if cond => ..., 10.. => ...` 仍报 non-exhaustive。
  - 枚举负载中嵌套结构体/范围模式在对应变体分支展开后按上述规则继续检查（如 `Option::Some(..0)`、`Option::Some(0..=9)`、`Option::Some(10..)`、`Option::None` 穷尽）。矩阵/区间划分受有界预算保护，超限报 `match patterns are too complex to check exhaustiveness`。
- 不可达分支诊断：不带守卫的通配符/绑定（包括由通配符/绑定组成的 or-pattern，如 `_ | 1`）以及所有字段都不可反驳的结构体模式（如 `Point { x, y }`、`Point { x, y: _ }`、`Point { .. }`，以及包含它们的 or-pattern）、无元素模式的 rest 数组模式（`[..]`、`[..name]`，以及包含它们的 or-pattern）之后的分支不可达，报错；带守卫的通配符/结构体模式/数组模式分支（`_ if c`、`Point { .. } if c`、`[..] if c`）不会使后续分支不可达，因为守卫可能为 `false`。固定长度数组模式或带元素约束的 rest 数组模式（如 `[a]`、`[a, ..rest]`）不是 catch-all，不会触发后续分支的不可达诊断。范围模式即使覆盖整个 `Int` 域（如 `..=9223372036854775807`）当前也不作为 catch-all 触发后续分支的不可达诊断（保守，不影响穷尽性）。当前仍不检查重复字面量、重复/重叠范围或重复结构体模式造成的不可达（例如 `0..=9 => ..., 5..=15 => ..., _ => ...` 可通过，按分支顺序优先匹配）。
- `match` 是表达式；分支体是表达式，可以是块。

### 5.5 lambda

```hydrogen
|x| x + 1
|x: Int, y: Int| -> Int { x + y }
|| 42
```

- 参数可带类型标注；没有标注时从期望的函数类型推断。
- 返回类型可标注；否则从期望函数类型或 body 推断。
- 没有上下文且参数无标注时报错。
- 闭包按值捕获外层变量；被捕获变量只读。
- 没有 `mutable` 闭包捕获修改；闭包内部声明的 `var` 可正常修改。

### 5.6 `?`

- `expr?` 要求 `expr` 是 `Option<T>` 或 `Result<T, E>`。
- 在返回 `Option` 的函数/闭包中：`Option<T>` 的 `None` 会提前 `return Option::None`；`Some(v)` 得到 `v`。
- 在返回 `Result` 的函数/闭包中：`Result<T, E>` 的 `Err(e)` 会提前返回 `Err(e)`；`E` 必须与函数返回类型的错误类型一致；`Ok(v)` 得到 `v`。
- 外层返回类型不匹配时报错。

### 5.7 赋值

- 赋值是表达式，类型为 `Unit`。
- 目标：可变变量、可变结构体字段、可变数组元素、可变 Map 元素。
- `let` 变量、参数、被闭包捕获的外层变量不可赋值。
- 复合赋值：`+= -= *= /= %= &= |= ^= <<= >>=`。
- `+=` 支持 `Int`、`Float`、`String`；`-= *= /= %=` 支持 `Int`/`Float`；位运算/移位复合赋值仅支持 `Int`。
- 不能给字符串索引赋值（字符串不可变）。
- `Map` 的 `m[k] = v` 插入/覆盖；`m[k] += v` 要求键已存在。

### 5.8 运算符优先级

从低到高：

1. 赋值（右结合）
2. 范围（仅用于 `for`）
3. `||`
4. `&&`
5. `== !=`
6. `< <= > >=`
7. `|`
8. `^`
9. `&`
10. `<< >>`
11. `+ -`
12. `* / %`
13. 一元 `- ! ~`
14. 后缀：调用、`.field`、`.method(...)`、`[index]`、`?`

类型规则：

| 运算 | 操作数 | 结果 |
|---|---|---|
| `+` | `Int+Int` / `Float+Float` / `String+String` | 同类型 |
| `- * / %` | `Int` 或 `Float`（两边同类型） | 同类型 |
| `& \| ^ << >>` | `Int` | `Int` |
| `< <= > >=` | `Int` / `Float` / `String`（两边同类型） | `Bool` |
| `== !=` | 可比较类型（基本类型、String、Array、Map、结构体、枚举、`Box<T>`；两边同类型；`Box<T>` 按负载结构比较） | `Bool` |
| `&& \|\|` | `Bool` | `Bool`（短路） |
| 一元 `-` | `Int` / `Float` | 同类型 |
| 一元 `!` | `Bool` | `Bool` |
| 一元 `~` | `Int` | `Int` |
| 一元 `*` | `*const T` / `*mut T`（需 unsafe） | `T`（裸指针解引用） |
| `expr as Type` | `Int` ↔ `*const T`/`*mut T`，指针 ↔ 指针，`Int` ↔ `Int` | `Type`（显式转换；无隐式数值转换） |

- `as` 转换的优先级介于一元运算符与乘除之间（`-x as Int` 是 `(-x) as Int`，`*p as Int` 是 `(*p) as Int`）；`*const T`/`*mut T` 见 §14。`*mut T` 在期望类型为 `*const T` 的位置可隐式转换（地址值复制）。

数值语义：

- 整数运算溢出按 64 位二进制补码回绕（编译生成代码使用 `-fwrapv`）。
- `Int / 0`、`Int % 0` 触发 panic；`INT64_MIN / -1` 回绕为 `INT64_MIN`，`INT64_MIN % -1` 为 0。
- `Float % Float` 使用 `fmod`；`Float / 0.0` 遵循 IEEE-754。
- 移位计数必须在 `0..63`；否则 panic。左移按 64 位无符号位模式回绕。
- 没有隐式数值转换。
- 函数值、`Never`、`Range` 不能比较相等。
- 结构体/枚举的相等是逐字段结构相等；包含函数字段的结构体/枚举不能比较。

---

## 6. 泛型

- 泛型参数可出现在 `fn`、`struct`、`enum`、`impl` 和实例方法上。
- trait 方法可声明方法级泛型参数（`fn map<U: Show>(...)`）；trait 实现中的同名方法必须带相同数量的方法级类型参数并保留 trait 声明的约束（见 §7.2）。
- trait 本身可声明类型参数（`trait Convert<T> { fn convert(self) -> T; }`，可带约束 `trait Convert<T: Show>`）；参数在 trait 方法签名、关联类型、默认方法体与 supertrait 实参中可见（见 §7.2）。
- 形式：`<T, U: Trait1 + Trait2>`。
- 结构体/枚举的类型参数可带 trait 约束（`struct Pair<T: Show, U: Show>`；1.4.26 起支持，实例化时检查）。
- 类型实参通过实参和期望类型推断；无法推断时报错。
- 显式类型实参以 `::<...>` 提供（如 `foo::<Int>()`、`Option::<Int>::Some(1)`、`Type::<T>::assoc(...)`、`Box::<T>::new(x)`；1.4.26 起支持自由函数/枚举构造器/泛型静态方法与 Box）。
- 泛型函数作为值使用时必须有函数类型上下文。
- 泛型方法调用：接收者绑定 impl 的类型参数，方法自身类型参数从参数/期望类型推断。
- 泛型静态方法：impl 类型参数和方法类型参数都必须能从参数/期望类型推断；否则报错。
- 类型参数约束在调用点检查（bound 中可写泛型 trait 实参，如 `T: Convert<Int>`、`where T: Convert<Int>`；缺/多实参报 `trait 'X' expects N type argument(s), got M`）；trait 实现的约束（如 `impl<T: Show> Show for Box<T>`）在 trait 匹配时检查；泛型 trait 的参数约束（`trait Convert<T: Show>`）在 impl 注册后检查其实参。
- 关联类型投影（`Self::Item`、`T::Item`、`<T as Container>::Item`、`Wrap::Item`）是类型层面的表达式：`T::Item` 要求 `T` 带有声明 `Item` 的 trait 约束；具体基类型的投影在类型检查时归一化为匹配 impl 的绑定类型（见 §7.2）。投影可出现在函数/方法签名、结构体/枚举字段、类型别名、局部标注与泛型实参中。

### 6.1 const 泛型（最小集，仅 `Int`）

- 声明：`struct Buf<T, const N: Int> { ... }`、`fn fill<const N: Int>(...)`、`impl<T, const N: Int> Buf<T, N> { ... }`（固有 impl）。const 参数必须写在全部类型参数之后，类型只能是 `Int`；声明的参数名不得与类型参数/函数参数重名。
- 使用：泛型实参按“类型实参在前、const 实参在后”的顺序给出并必须写全（有 const 参数的函数调用不支持只写一部分实参，也不支持省略后推断；如 `Buf<Int, 8>`、`fill::<4>()`、`Buf::<Int, 8>::make(...)`）。const 实参仅接受非负整数字面量、当前可见且类型为 `Int` 的顶层 `const`（初始化表达式为可求值的整数常量表达式）或外层 const 泛型参数；负数字面量/浮点/布尔等非类型 token 在实参位置是语法错误，命名非法实参报 `const argument for parameter 'N' must be a non-negative integer literal or integer constant`。
- 函数/方法体内的 `N` 是编译期 `Int` 值，可用于表达式（循环上界、算术等），不能赋值；不作为运行期参数。
- 类型与单态化：`Buf<Int, 8>` 与 `Buf<Int, 16>` 是不同的具体类型，分别单态化（符号名包含 const 值）；同一字段布局的前提下布局仍由字段类型决定。不加入内建 `Array<T, N>`，`Array<T>` 行为不变。
- 结构体字面量与类型别名：`Buf { ... }` 的 const 实参从期望类型获得；`type Buf4 = Buf<String, 4>` 可作为期望类型/构造/标注别名使用。
- 限制（首版）：`enum`、`trait`、类型别名与 trait impl 不支持 const 参数；方法级 const 参数不支持（`impl<const N: Int>` 的 `N` 在方法签名和方法体内可见）；不支持 const 泛型默认值；不支持负数/任意常量表达式作为 const 实参；递归类型仍按现有规则处理。违反声明位置/类型报清晰诊断（见 `docs/DIAGNOSTICS.md`）。

---

## 7. Trait 与分派

- trait 方法声明可以只写签名（必须实现）或带默认方法体（实现可省略或覆盖）。
- trait 方法可带方法级泛型参数（`fn map<U: Show>(...)`），trait 可声明关联类型（`type Item;`）；二者都只支持静态分派/单态化，不能用于 `dyn Trait`（见 §7.1 与 §7.2）。
- trait 可声明泛型参数（`trait Convert<T>`）；`impl Convert<Int> for Foo`、`T: Convert<Int>`、`where T: Convert<Int>`、supertrait `trait Sub: Convert<Int>` 与 `impl Trait` 参数（`fn f(x: impl Convert<Int>)`）均可写实参；分派保持静态单态化。trait 实参用于匹配 impl 与方法签名代入（见 §7.2）；`dyn` 泛型 trait 被冻结为拒绝（见 §7.1）。
- 默认方法体可调用同 trait 的其他方法（含其他默认方法）以及 `Self`；默认方法在 `Self` 抽象类型上独立检查，因此不能依赖某个实现的字段或固有方法。
- 省略的默认方法会按 impl 目标替换 `Self`/impl 泛型后参与静态分派与代码生成，覆盖的方法优先于默认实现。
- 方法调用解析：
  1. 接收者为类型参数：在其约束 trait 中按 bound 的 trait 实参代入方法签名（含方法级泛型参数）；接收者为关联类型投影（如 `T::Item`）：在其关联类型的 trait 约束中查找方法；
  2. 接收者为用户结构体/枚举：先找固有方法，再找 trait 实现；
  3. 接收者为原始类型：先找内建数值/布尔/字符串方法（如果存在），再找 trait 实现；
  4. 多个 trait/impl 提供同名方法时按期望返回类型唯一消歧（如 `let n: Int = x.convert()` 在 `impl Convert<Int> for Foo` 与 `impl Convert<String> for Foo` 间选择前者）；无法唯一确定时报歧义错误（`ambiguous trait method 'convert' for type 'Foo' (implemented by traits ...); add a type annotation to select one`）。
- 除 `dyn Trait` 外，分派是静态的：`show_twice<T: Show>(x)` 在实例化时选择 `T` 的 `Show` 实现；`dyn Trait` 的 trait 对象分派见 §7.1。
- `impl Show for Point` 的方法（以及默认方法体）可通过 `dyn Show` 动态调用（见 §7.1）；`dyn Trait` 上只能调用该 trait 声明的方法。
- 内建方法名优先于同名 trait 方法（例如 `String.len` 优先于 `impl SomeTrait for String { fn len... }`）。

---

### 7.1 `dyn Trait` 特征对象

`dyn Trait` 是 trait 对象类型：值的具体类型在编译期被擦除，方法调用通过 vtable 在运行期动态分派。

**语法与类型位置**

- `dyn Trait` 可用于所有类型位置：局部变量（`let`/`var`）、函数/方法/闭包/lambda 参数与返回值、结构体/枚举字段、枚举变体负载、`Array<dyn Trait>`、`Map<K, dyn Trait>` 值、`Option<dyn Trait>`、`Result<dyn Trait, E>`、`Box<dyn Trait>`、类型别名（`type AnyShow = dyn Show`）、泛型实参（如 `Wrap<dyn Show>`）、函数类型（`fn(dyn Show) -> String`）以及嵌套（`dyn` 负载内可再含 `dyn` 字段/返回值）。
- trait 名不能直接当类型使用：`let d: Show = ...` 报 `trait 'Show' cannot be used as a type; use 'dyn Show'`；`dyn` 后的名字必须是已声明的 trait，否则报 `unknown trait 'X' in 'dyn X'`。
- `dyn Trait` 不能作为 `Map` 键（报 `map key type must be ... (got dyn Trait)`），也不能用于 `< <= > >=` 排序（报 `operator '<' requires matching Int, Float, or String operands, found dyn Trait and dyn Trait`）。`==`/`!=` 的规则见下。
- `dyn Trait` 值可用于 `==`/`!=`、`str`/`println`/`format`/`{}`/动态格式/`eprintln`；可赋给同类型 `dyn Trait`；不能直接与具体类型比较或相互转换到另一个 `dyn` trait。`dyn` 递归值类型是允许的（负载经堆单元间接，不参与值递归检查），例如 `struct Node { v: Int, next: Option<dyn Show> }` 且 `impl Show for Node`。

**强制转换（coercion）**

- 从实现 `Trait` 的具体类型 `T` 到 `dyn Trait` 的转换由**期望类型驱动**，支持所有期望类型为 `dyn Trait` 的位置：`let d: dyn Trait = x`、`var d: dyn Trait = x`、赋值 `d = x`、函数/方法/闭包实参、`return`、结构体字面量字段、枚举构造负载、数组字面量元素、Map 字面量值/索引赋值、`Option::Some(x)`/`Result::Ok(x)`/`Result::Err` 的负载、`Box::new(x)`（期望 `Box<dyn Trait>` 时驱动 `dyn` 负载）等。
- 要求 `T` 实现了 `Trait`（包括泛型 impl、`impl<T: Trait> Trait for Box<T>` 之类的实现、来自默认方法的实现）；若 `T` 是带 `Trait` 约束的类型参数（`T: Trait`）也可以转换（在单态化时按实际类型生成 vtable；若实际类型参数本身就是同一个 `dyn Trait`，则原样传递）。
- 类型不满足时报 `type 'T' does not implement trait 'Trait'; cannot coerce to 'dyn Trait'`。
- 没有 `as` 或强制转换语法，也不做隐式推断：`let d = x`（`x` 为具体类型）推断为 `x` 的具体类型而不是 `dyn Trait`；必须写类型标注或处于期望类型为 `dyn Trait` 的上下文。对无标注的具体类型变量仍然静态找方法/固有方法。
- 具体类型到 `dyn Trait`、`dyn Trait` 到同一 `dyn Trait`、`dyn Trait` 到自身（经变量/参数/返回）都支持；不支持 `dyn A` 到 `dyn B` 的向上/交叉转换（`cannot coerce trait object 'dyn A' to 'dyn B'`）。

**表示与 vtable 布局（ARM64 原生后端）**

- trait 对象值是一个 8 字节堆指针（运行时堆分配，可被 GC 回收；见 §11.1），指向对象单元：`[0] = vtable 指针`，`[8] = 负载槽`。负载槽使用具体类型 `T` 的普通 8 字节值表示（`Int`/`Bool` 原始值、`Float` 位模式、`String`/结构体/枚举/数组/Map 为指针、`Box` 为单元指针等）。
- 每次 coercion 点按具体负载类型在编译期生成 vtable（相同具体负载类型的 vtable 可能重复生成，但共享同一个类型 id）：`[0] = 类型 id`（每个具体负载类型唯一）、`[1] = clone thunk`（`x0=负载 -> x0=深克隆负载`）、`[2] = eq thunk`（`x0=a, x1=b -> Bool`；`0` 表示负载不可比较）、`[3] = str thunk`（`x0=负载 -> String`；`0` 表示不可打印）、`[4+i] = trait 中第 i 个声明方法的调用入口`（按声明顺序，含默认方法）。
- 方法入口即该 trait 对具体类型 `T` 的实现的编译结果（默认方法按 impl 目标替换 `Self`/泛型后的副本）；接收者为 `Float` 时调用约定不同（具体方法从 `D0` 取 `self`，trait 对象调用把负载放 `X0`），编译器为该组合生成转发 thunk 重排参数；其它类型直接使用方法标签。`dyn Trait` 的克隆/相等/格式化由运行期共享 helper 按 vtable 槽分派。

**动态分派**

- 接收者静态类型为 `dyn Trait` 时，`d.method(args...)` 在 trait 声明的方法（抽象或默认）中按名字查找并按声明顺序的 vtable 槽调用；支持任意参数/返回类型：`Int`/`Float`/`Bool`/`String`/`Unit`、结构体/枚举等聚合、`Array`/`Map`、`Option`/`Result`、闭包/函数值、`Json`、其他 `dyn Trait` 对象、`Box` 等（与具体方法支持的类型一致）。
- trait 默认方法体中对 `self.other()`（同 trait 抽象方法或默认方法）的调用同样按动态分派执行；默认方法返回 `dyn Trait`（自身或其它 trait）也可用（例如 `fn as_dyn(self) -> dyn ThisTrait { self }`）。
- 同一类型可实现多个 trait，各自拥有独立 vtable；两个 trait 声明同名方法时通过接收者的静态类型 `dyn T1` / `dyn T2` 区分；trait 对象上只可见其 trait 声明的方法，其它方法（含具体类型固有方法、mutating 方法、其他 trait 的方法）报 `no method 'x' on trait object 'dyn Trait' (only methods declared by trait 'Trait' can be called dynamically)`。
- 泛型函数带 trait 约束时可被实例化为 `dyn Trait`（`fn twice<T: Show>(x: T) -> String` 调用 `twice(d)`，`T = dyn Show`；`fn show_all<T: Show>(items: Array<T>)` 可传 `Array<dyn Show>`）；实例化后的方法调用走动态分派。反之 `dyn Trait` 也可传给期望 `dyn Trait` 的普通函数、存入闭包捕获、经 `Array.map`/`Option.map`/`Option.unwrap`/Map 值操作流动。
- 接收者按引用传入 trait 方法（参数传递规则与普通方法一致）；`self` 在 trait 方法体内不可变，不能通过 trait 对象修改其负载。

**值语义与克隆**

- trait 对象遵循值语义：所有复制路径都会深克隆 trait 对象单元与负载，副本之间不共享负载。coercion 时若源表达式表示已有位置（变量/字段/索引等），先把负载深克隆进新对象单元；字面量/构造/调用等新值直接移动入单元。
- 复制/存储/返回路径包括 `let`/`var` 初始化、赋值、函数/方法/闭包实参（存储/返回时）、`return`/函数尾表达式、结构体字面量字段、枚举构造负载、数组/Map 字面量元素与索引赋值、`Option::Some`/`Result::Ok`、`Option`/`Result` 方法与模式绑定逃逸、`Option.map`/`Array.map` 结果、`Box` 的单元克隆与 `Box::new`/`get`/`set`、闭包捕获、`const`/常量读取、trait 方法返回值等。
- `let copy = d` 产生独立对象单元与负载；标量/String 负载 clone thunk 为直通（String 不可变，共享字节安全）；聚合/枚举/`Box`/`Array`/`Map` 等用其深克隆 helper；负载内嵌套的 `dyn` 字段通过其 vtable clone thunk 递归克隆。

**相等（`==` / `!=`）**

- 两边必须都是同一个 `dyn Trait` 类型（`dyn` 与具体类型或不同 `dyn Trait` 比较是编译错误）；也可用于含 `dyn` 字段/元素的结构体/枚举/数组/Map（递归按上述规则）。
- 运行期按 vtable 类型 id 比较：两侧具体负载类型不同 → `==` 为 `false`、`!=` 为 `true`（不要求负载可比较）。
- 两侧具体负载类型相同且负载可比较（基本类型、String、Json、`Box`、结构体/枚举/数组/Map 的所有组成部分可比较，包括嵌套 `dyn` 字段）→ 调用 eq thunk 做结构相等。
- 两侧具体负载类型相同但负载不可比较（例如结构体/枚举包含函数字段，或嵌套 `dyn` 负载不可比较）→ 运行期受控 panic：`cannot compare trait objects: concrete payload type is not equality-comparable`（退出码 101，不会返回随意的布尔值；同一个对象与自身比较同样 panic）；不同具体类型之间比较不会 panic。

**格式化**

- `str`/`println`/`format`/`{}`/动态格式/`eprintln` 输出负载具体类型的正常格式化结果（不加前缀）：例如 `let d: dyn Show = Dog { name: "Rex", age: 3 }` 打印 `Dog { name: "Rex", age: 3 }` 的结构体格式 `Dog { name: Rex, age: 3 }`，`dyn Show` 负载 `42` 打印 `42`，枚举负载打印其变体形式；`str(d)`、`format("{}", d)` 同样。
- 若具体负载类型不可打印（如结构体/枚举包含 `Channel`/`JoinHandle`/`Range` 或同步原语句柄 `Mutex`/`RwLock`/`Condvar`/`Once`/守卫等没有字符串 helper 的字段），vtable 的 str thunk 为空，输出字面量 `<unprintable>`（不崩溃）；嵌套在负载结构体中的函数字段按普通结构体格式化规则输出 `<unprintable>`；顶层函数类型不能实现 trait。嵌套 `dyn` 字段按其自身动态 str thunk 格式化。负载结构体含同步原语句柄时，深克隆共享句柄（不深克隆锁），其 vtable 的 eq thunk 为空（`==` 在运行时按不可比较 trait 对象规则 panic）。

**对象安全（object safety）**

- trait 声明本身的要求（所有 trait 一致，与是否用作 `dyn` 无关）：
  - trait 可声明泛型参数（`trait T<X>`）并用于静态分派（见 §7.2），但泛型 trait 不能用作 `dyn Trait`：`dyn T<Int>` 报 `trait 'T' is not object safe: generic traits cannot be used as trait objects; use a generic type parameter with a trait bound instead`（`dyn T` 缺实参先报 `trait 'T' expects 1 type argument, got 0`）；带泛型实参的 supertrait 同样使 `dyn Sub` 被拒绝（`... generic supertrait 'Convert<Int>' cannot be used in a trait object ...`）；`-> impl T<Int>` 返回位置同样拒绝（`impl Trait` 参数位置是匿名类型参数，不受限）。
  - 每个方法必须以 `self` 为第一个参数（trait 方法不能是关联函数/静态方法）：`fn f()` 报 `trait method 'f' must take self as its first parameter`。
  - trait 可声明关联类型与泛型方法（静态分派合法），但含这些声明的 trait 用作 `dyn Trait` 时不是对象安全：
    - 含关联类型：`dyn Container` 报 `trait 'Container' is not object safe: trait declares associated type 'Item'; associated types are not supported in trait objects`。
    - 含方法级泛型参数：`dyn Mapper` 报 `trait 'Mapper' is not object safe: method 'map' is generic; a trait object cannot dispatch to a generic method`。
- 仅当 trait 被用作 `dyn Trait` 时需要对象安全（未用作 `dyn` 的 trait 可有 `-> Self` 等方法并继续静态/泛型分派）；在 trait 方法签名全部解析后检查，不满足时报 `trait 'T' is not object safe: ...`：
  - 方法的非 `self` 参数类型不能提及 `Self`：`fn merge(self, other: Self) -> String` 报 `... method 'merge' parameter 2 uses Self; only the self receiver may be Self`。
  - 方法返回类型不能提及 `Self` 或包含 `Self` 的类型（如 `-> Self`、`-> Option<Self>`、`-> Array<Self>`）：报 `... method 'x' returns Self (or a type mentioning Self); a trait object cannot dispatch to a method whose result type depends on the concrete type`。
  - 默认方法体内部可以临时使用 `Self`（只要签名不含 `Self`，如 `let copy: Self = self`）。
- 关联函数：trait 中不存在无 `self` 的方法，因此 `Trait::func(...)` 或 `let f = Trait::func` 报 `trait 'Trait' has no associated functions: trait methods take self and are called on a 'dyn Trait' value`；`dyn` 值只可调用 trait 声明的方法（无该方法时报 `no method 'x' on trait object 'dyn Trait' ...`），具体类型的静态/固有方法不能通过 `dyn` 调用。
- 变异规则：trait 方法的 `self` 按值且不可变，与普通函数参数一样不能在方法体内修改：对 `self` 字段赋值报 `cannot mutate assignment target: 'self' is immutable`，在 `self` 上调用 mutating 内建方法（如 `self.items.push(x)`、`self.box.set(x)`）报 `cannot mutate receiver of mutating method '...': 'self' is immutable`；`var d: dyn Trait` 只能整体重新赋值 `d = other`（不能修改负载字段）。不提供 `&mut self` / mutating trait 方法；`Box<dyn Trait>` 的 `set` 按 Box 规则要求可变接收者。因此 trait 对象不会暴露负载的可变别名。

**限制（ARM64 原生后端）**

- `dyn Trait` 在 ARM64、x86-64 Linux 与 x86-64 Windows 原生后端实现；x64 的对象安全诊断、vtable 动态分派、值语义深克隆、动态相等/格式化见 docs/X64_BACKEND.md §20。
- 不支持：泛型 trait/带泛型实参的 supertrait 用作 `dyn Trait`（对象安全诊断，冻结为拒绝；静态分派与 `impl Trait` 参数可用）、带关联类型或泛型方法的 trait 用作 `dyn Trait`（对象安全诊断）、把 `dyn Trait` 作为 Map 键或排序、无期望类型标注的隐式推导、trait 方法与 `self` 之外使用 `Self` 的方法、通过 `dyn` 调用固有/静态/mutating 方法、`dyn Trait` 作为 `impl` 目标。
- trait 对象单元与 vtable 由运行时堆分配（同 `Box`/闭包等；不可达时由 GC 回收，见 §11.1）；`var d = ...; d = ...` 旧对象在不可达后可被回收。
- 对象只按 trait 声明的 vtable 槽分派，不提供 `dyn Trait` 到具体类型的向下转换；`Box<dyn Trait>` 只能通过 `get()`/`set()` 整体读写负载。

```hydrogen
trait Show { fn show(self) -> String }
trait Greeter {
    fn name(self) -> String
    fn greet(self) -> String { "Hello, " + self.name() + "!" }
}
struct Dog { name: String, age: Int }
struct Cat { name: String }
impl Show for Dog { fn show(self) -> String { self.name + ":" + str(self.age) } }
impl Show for Cat { fn show(self) -> String { "cat " + self.name } }
impl Greeter for Dog { fn name(self) -> String { "Dog " + self.name } }
impl Show for Int { fn show(self) -> String { "i" + str(self) } }

fn show_all(xs: Array<dyn Show>) -> String {
    var out = ""
    for x in xs { out = out + x.show() + ";" }
    out
}
fn make_greeter(n: Int) -> dyn Greeter { Dog { name: "D" + str(n), age: n } }

fn main() {
    let a: dyn Show = Dog { name: "Rex", age: 3 }
    let b: dyn Show = Cat { name: "Mog" }
    let c: dyn Show = 7
    println("{}", a.show())              // Rex:3
    println("{}", b)                     // Cat { name: Mog }
    println("{}", show_all([a, b, 9]))   // Rex:3;cat Mog;i9;
    println("{}", make_greeter(2).greet()) // Hello, Dog D2!
    let g: dyn Greeter = Dog { name: "Fido", age: 5 }
    println("{}", g.greet())             // Hello, Dog Fido!
    println("{} {} {}", a == a, a == b, a == c) // true false false
    let copy: dyn Show = a               // 独立深浅克隆
    println("{}", copy.show())
}
```

### 7.2 关联类型与泛型 trait 方法

H 支持 trait 关联类型与方法级泛型参数（静态分派）。二者是后续用户自定义 `Iterator`/`IntoIterator` 协议的基础（见 §8.1）。

**关联类型声明与绑定**

```hydrogen
trait Container {
    type Item;
    type Key: Show;                 // 可选 trait 约束，可多个：Show + Tag
    fn first(self) -> Option<Self::Item>;
    fn key(self) -> Self::Key;
}
struct Wrap { value: Int }
impl Container for Wrap {
    type Item = Int;
    type Key = String;
    fn first(self) -> Option<Self::Item> { Option::Some(self.value) }
    fn key(self) -> Self::Key { "wrap" }
}
struct Boxed<T> { value: T }
impl<T: Show> Container for Boxed<T> {
    type Item = T;
    type Key = Int;
    fn first(self) -> Option<Self::Item> { Option::Some(self.value) }
    fn key(self) -> Self::Key { 0 }
}
```

- trait 体可含多个 `type Name;` / `type Name: Trait1 + Trait2;` 声明，与签名/默认方法任意排列；同一 trait 内重复声明报 `duplicate associated type 'Item' in trait 'Container'`，约束引用未声明 trait 报 `unknown trait 'X' in bound of associated type 'Item'`。
- trait impl 必须用 `type Name = Type;` 绑定每个声明的关联类型：缺失报 `trait impl for 'Container' is missing associated type 'Item'`；重复报 `duplicate associated type 'Item' in impl of trait 'Container'`；trait 未声明该名称报 `trait 'Container' has no associated type 'Thing'`；固有 `impl` 中出现 `type` 绑定报 `associated types are only allowed in trait impls`。
- 绑定类型中可用 `Self`、impl 的泛型参数与其他关联类型（如 `type Left = Self::Right;`）；类型可为泛型参数（`type Item = T;`，此时 `impl<T: Show> Container for Boxed<T>` 必须满足关联类型约束）。
- 关联类型约束在全部 impl 注册后检查：`type Item: Show;` 而绑定类型不实现 `Show` 时报 `type 'Int' does not implement trait 'Show' required by associated type 'Item' of trait 'Container'`。
- 递归关联类型定义（`type Item = Self::Item;`、`type Item = Array<Self::Item>;`、互递归绑定）报 `recursive associated type 'Item' of trait 'Container' for type 'Wrap'`。
- trait 可声明关联类型默认值（`type Item = Int;`，impl 省略绑定时继承）；支持声明级 `where` 子句与泛型 trait 参数（`trait Convert<T>`）。泛型 trait 的关联类型与投影：未限定 `Foo::Out` 需要唯一匹配 impl，否则报歧义；限定 `<Foo as Convert<Int>>::Out` 按实参选 impl；impl 绑定/默认类型中 `Self` 与 trait 参数按实参代入（见 §4.5 与 [SPEC_2.0_DELTA.md](SPEC_2.0_DELTA.md) §8）。

**投影类型与归一化**

- 投影形式：`Self::Item`、`T::Item`、`Wrap::Item`、`Boxed<Int>::Item`、嵌套 `T::Inner::Item` 与限定形式 `<T as Container>::Item`。投影可用在方法参数/返回值/默认方法体、结构体/枚举字段、函数签名、类型别名、局部类型标注和泛型实参（`Option<Self::Item>`、`Array<T::Item>` 等）中。
- 解析规则：未限定 `Base::Item` 要求 `Item` 在 `Base` 的约束 trait 中唯一声明（类型参数/关联类型投影），或由 `Base` 已实现的 trait 唯一声明（具体类型）；多个 trait 都声明时报歧义并可用 `<Base as Trait>::Item` 消歧（`ambiguous associated type 'Item' for type 'Wrap' (declared by traits 'A', 'B'); use '<Wrap as Trait>::Item'`）。`T::Item` 中 `T` 无声明 `Item` 的 trait 约束时报 `type parameter 'T' has no trait bound declaring associated type 'Item' (add a trait bound that declares it)`；`<T as Container>::Item` 要求 `T` 带 `Container` 约束，否则报 `type parameter 'T' is not bounded by trait 'Container' required by projection '<T as Container>::Item'`。
- 归一化：基类型为具体类型（`Wrap`、`Boxed<Int>` 等）时，按匹配的 trait impl 的关联类型绑定替换并代入 impl 的类型实参，递归归一化（含 `type Item = T::Item;` 这类泛型 impl 绑定）。基类型为类型参数（`T::Item`）或符号投影时保持符号形式，随单态化/实例化再归一化。类型相等、可赋值检查与统一（unification）先归一化两侧，因此具体 `T` 的 `T::Item` 与其 impl 绑定类型等价（如 `first_of(w)` 的结果可赋给 `Int`）；调用点从实参与期望类型推断函数/方法类型实参并归一化返回类型。
- 具体基类型没有实现声明该关联类型的 trait 时报 `no associated type 'Item' for type 'Wrap' (no implemented trait declares it)`；限定形式报 `type 'Wrap' does not implement trait 'Container' required by associated type projection 'Wrap::Item'`。
- `Self::Item` 在 trait impl 方法签名/方法体或默认方法体中始终指向正在实现的 trait 的关联类型，即使目标类型还实现了其他声明同名关联类型的 trait；在 impl 外部对具体类型写未限定 `Wrap::Item` 而多个已实现 trait 都声明 `Item` 时报歧义。
- 关联类型约束可作为投影类型值的约束：`type Item: Show;` 时 `T::Item` 可调用 `Show` 的方法（`v.show()`），并可传给要求 `X: Show` 的泛型参数；`type Item: Container;` 时还可继续投影 `T::Item::Foo`。
- 结构体/枚举字段、别名与函数签名中的具体投影在全部 impl 注册后归一化（与声明顺序无关）；递归值类型检查以归一化后的类型为准。
- 默认方法体中对 `Self::Item` 的使用在 trait 抽象 `Self` 上独立检查；省略的默认方法按各 impl 的 `Self`/关联类型绑定生成副本并静态分派。

**泛型 trait 方法**

```hydrogen
trait Mapper {
    fn value(self) -> Int;
    fn map_with<U>(self, f: fn(Int) -> U) -> U { f(self.value()) }
    fn convert<U: Show>(self, f: fn(Int) -> U) -> String { "conv:" + f(self.value()).show() }
}
struct Inc { base: Int }
struct Dec { base: Int }
impl Mapper for Inc { fn value(self) -> Int { self.base } }
impl Mapper for Dec {
    fn value(self) -> Int { self.base }
    fn map_with<U>(self, f: fn(Int) -> U) -> U { f(0 - self.base) }  // 覆盖默认泛型方法
}
fn apply_twice<T: Mapper>(m: T, delta: Int) -> Int { m.map_with(|v| v + delta) }
```

- trait 方法可带 `<U, V: Show + Tag>` 形式的方法级类型参数；方法类型参数与 `Self`、trait 实现/泛型 impl 类型参数一起进入类型作用域。方法级类型参数名不能是保留类型名或 `Self`，不能重复。
- impl 中对应方法必须带相同数量的方法级类型参数（否则报 `method 'map' has wrong number of type parameters for trait 'Mapper'`），并保留 trait 声明中该位置类型参数的全部约束（否则报 `method 'map' type parameter 'U' is missing trait bound 'Show' from trait 'Mapper'`）；可实现额外约束。参数/返回类型按位置代入后必须与 trait 签名归一化后一致（不一致报 `method 'map' ... does not match trait signature`）。
- 调用解析与推断：`x.map(...)` 在具体接收者上解析到其 trait impl 方法，在类型参数接收者（`T: Mapper`）上解析到约束 trait 的方法，在关联类型投影接收者（`T::Item`）上解析到其关联类型约束的方法；方法级类型实参从实参与期望类型（包括返回类型）推断，无法推断时报 `cannot infer type parameter 'U' of method 'map'`；推断后检查方法级类型参数的 trait 约束（如 `type 'Bad' does not implement trait 'Show' required by 'U'`）。实参个数/类型不符按普通方法规则报错。
- 分派：与普通 trait 方法相同，全部为静态分派；按具体 trait impl 和推断出的方法类型实参单态化，泛型函数/方法体内的调用在实例化时递归单态化。
- 默认泛型方法体在 trait 的抽象 `Self` 与方法类型参数上独立检查；省略时按每个 impl 的 `Self`、impl 类型参数与方法类型参数克隆检查，可调用闭包/函数参数与其他方法；覆盖的方法优先。
- `dyn Trait` 对含泛型方法（或关联类型）的 trait 报对象安全错误，不支持动态分派。

**限制**

- 仅静态分派：带关联类型或方法级泛型参数的 trait 不能用作 `dyn Trait`（对象安全诊断见 §7.1）；泛型 trait 参数（`trait T<X>`）仍不支持。
- 没有关联类型默认值、没有 `where` 子句或关联类型等式约束、没有高阶类型；没有显式类型实参语法（`x.map::<Int>(...)` 不可用），类型实参完全由实参与期望类型推断。
- 关联类型不能用于 `dyn Trait`；投影不能以 `dyn Trait` 为基类型。
- x86-64 后端已支持关联类型与泛型 trait 方法（见 docs/X64_BACKEND.md §21）。
- 关联类型与泛型 trait 方法是用户自定义 `Iterator`/`IntoIterator` 协议的前置基础；H 目前仍缺 mutating 接收者方法（`next` 需要可变位置）与 `for` 协议集成，因此 `Iterator<T>` 仍为内建状态机（§8.1）。

## 8. 内建类型方法

### 8.1 迭代器协议（`Iterator<T>`）

H 的迭代器是**内建惰性状态机**：`Iterator<T>` 值是一个 8 字节堆指针，指向一条链式迭代器状态（源迭代器或适配器），每次 `next()` 产出一个 `Option<T>`。H 已有关联类型与泛型 trait 方法（§7.2），但迭代器**不是**用户可实现的 trait：尚缺 mutating 接收者方法（`next` 需要可变位置）以及 `IntoIterator`/`for` 协议集成，因此 `Iterator<T>` 是预置类型（名字保留，不能再声明同名类型），`IntoIterator` 语义由 `Array`/`String`/`Map`/`Range` 的 `iter()`/`into_iter()` 方法以及 `for` 循环直接接受 `Iterator<T>` 提供。用户定义类型的迭代器暂时不支持（见“限制”）。

**构造（源迭代器）**

- `Array<T>.iter() -> Iterator<T>`（`into_iter()` 同义）：对数组的**快照**（深克隆）做惰性迭代；`Array<Bool>` 的位打包表示同样支持。
- `String.iter() -> Iterator<String>`（`into_iter()` 同义）：按 UTF-8 字节迭代，每项是新分配的单字节 `String`（与 `for c in string` 一致）。
- `(a..b).iter()` / `(a..=b).iter()`（`into_iter()` 同义）：惰性整数范围迭代器，含/不含右端点与 `for i in a..b` 一致；range 表达式本身仍不是一等值（只能直接用于 `for` 或紧跟 `.iter()`/`.into_iter()`），不能保存到变量。
- `Map<K, V>.iter() -> Iterator<IterPair<K, V>>`（`into_iter()` 同义）：按未指定顺序产出键值对 `{ first: K, second: V }`；`Map.keys_iter() -> Iterator<K>`、`Map.values_iter() -> Iterator<V>` 分别只产出键/值。Map 迭代器在创建时通过 `keys()`/`values()` 的等价路径复制键值（快照），之后修改 Map 不影响已创建的迭代器。
- `Set<T>.iter() -> Iterator<T>`（`into_iter()` 同义）：按**插入顺序**产出集合元素；迭代器在创建时通过 `values()` 的等价路径深克隆元素（快照），之后修改 Set 不影响已创建的迭代器。
- `it.into_iter()`（`it: Iterator<T>`）：返回 `it` 的快照副本（值语义复制；原始迭代器状态不变）。

**惰性适配器**（均返回新的 `Iterator<...>`，不推进/不消耗接收者；接收者为位置时先深克隆快照，为临时值（调用/适配器结果）时移动）

| 方法 | 结果 | 语义 |
|---|---|---|
| `map(f: fn(T) -> U) -> Iterator<U>` | 元素一一映射；`U` 由闭包返回类型或期望类型推断 |
| `filter(f: fn(T) -> Bool) -> Iterator<T>` | 仅保留 `f` 为 `true` 的元素 |
| `filter_map(f: fn(T) -> Option<U>) -> Iterator<U>` | `Some(v)` 产出 `v`，`None` 跳过 |
| `take(n: Int) -> Iterator<T>` | 最多产出前 `n` 项；`n <= 0` 立即为空且**不会**从子迭代器拉取任何元素；子迭代器先结束后不再拉取 |
| `skip(n: Int) -> Iterator<T>` | 惰性跳过前 `n` 项（`n <= 0` 不跳过）；跳过动作在首次 `next` 时发生，不会多拉取 |
| `zip(other: Iterator<U>) -> Iterator<IterPair<T, U>>` | 以较短一方结束；每轮先取左再取右（右方为空时左方已前进一项，与常见 zip 语义一致） |
| `enumerate() -> Iterator<Indexed<T>>` | 每项 `{ index: Int, value: T }`，下标从 0 开始 |
| `chain(other: Iterator<T>) -> Iterator<T>` | 先产出左方全部元素，再产出右方（要求元素类型相同） |
| `rev() -> Iterator<T>` | **急切**物化：把（有限）迭代器收集为新数组、原地反转后返回数组迭代器；副作用在调用 `rev()` 时发生，作用于快照副本 |

`IterPair<A, B>` 与 `Indexed<T>` 是普通的内建泛型结构体：支持字段访问（`p.first`/`p.second`、`e.index`/`e.value`）、结构体字面量构造、结构体模式匹配（`match e { Indexed { index, value } => ... }`）、克隆、`==`/`!=`（元素可比较时）与格式化。其名字保留，用户不能声明同名类型。

**消费操作**

| 方法 | 结果 | 语义 |
|---|---|---|
| `next() -> Option<T>` | `Some(item)` / `None` | 唯一会**原地推进**接收者的方法；要求接收者为可变位置（`var` 变量、可变字段/元素等），否则报 `cannot mutate receiver of mutating method 'next': ...`（与 `Array.pop`/`Box.set` 一致） |
| `collect() -> Array<T>` | 消费全部元素 | 返回新数组；元素类型即 `Iterator<T>` 的 `T`，期望类型可驱动外层推断（如 `let xs: Array<Int> = it.collect()`） |
| `count() -> Int` | 消费全部元素 | 元素个数 |
| `any(f: fn(T) -> Bool) -> Bool` | 短路 | 任一元素满足即 `true`，否则 `false`（空迭代器为 `false`） |
| `all(f: fn(T) -> Bool) -> Bool` | 短路 | 所有元素满足为 `true`（空迭代器为 `true`） |
| `find(f: fn(T) -> Bool) -> Option<T>` | 短路 | 第一个满足条件的元素 |
| `fold(init: U, f: fn(U, T) -> U) -> U`（`reduce` 同义） | 消费全部元素 | 以 `init` 为初值从左到右累积；空迭代器返回 `init` |
| `last() -> Option<T>` | 消费全部元素 | 最后一个元素（空迭代器 `None`） |
| `nth(n: Int) -> Option<T>` | 短路 | 第 `n` 个元素（从 0 开始）；`n < 0` 或越界返回 `None` |

**值语义与所有权**

- 迭代器值遵循 H 值语义：复制（`let`/`var` 初始化、赋值、传参、返回、存入结构体/数组/Option/Map 等）会深克隆状态机——子迭代器递归深克隆、源迭代器持有的数组深克隆；适配器捕获的闭包本身不可变，按指针共享。
- 因此任意两个迭代器值互不影响：`var b = a; a.next()` 不推进 `b`；`for x in a` 不消耗 `a`；`a.map(f)`/`a.collect()` 等不改变 `a`（快照语义）。手动推进只能通过 `next()`（需要可变位置）。
- 惰性适配器只在消费时拉取子迭代器；`take`/`skip`/`any`/`all`/`find`/`nth` 在满足条件后立即停止拉取（`take(0)` 完全不拉取），短路不会多产生副作用。
- `Iterator<T>` 可用于局部变量、函数/方法/lambda 参数与返回值、结构体/枚举字段、`Array<Iterator<T>>`、`Map<K, Iterator<T>>`、`Option<Iterator<T>>`、`Result<Iterator<T>, E>`、泛型实参（如 `fn drain<T>(it: Iterator<T>)`、`Wrapper<Iterator<Int>>`）与类型别名；泛型上下文按具体实例单态化，`Iterator<T>` 中的类型参数随泛型替换。
- 克隆/移动规则与其它聚合类型一致：从已有位置读取并存储/传参/返回时深克隆，新构造的迭代器值（`.iter()`/适配器/`next` 结果直接传入）直接移动。闭包按值捕获迭代器时同样深克隆，捕获的迭代器只读（不能在闭包内调用 `next()`；可在闭包内用 `for x in captured_it`，它使用快照副本）。

```hydrogen
fn main() {
    let xs = [1, 2, 3, 4, 5]
    let evens = xs.iter().filter(|x| x % 2 == 0).map(|x| x * 10).collect()
    println("{}", evens)                              // [20, 40]
    println("{}", (0..5).iter().skip(1).take(2).collect()) // [1, 2]
    let pairs = ["a", "b"].iter().zip([1, 2].iter()).collect()
    for p in pairs { println("{}={}", p.first, p.second) }
    for e in "hi".iter().enumerate() { println("{} {}", e.index, e.value) }
    var it = xs.iter()
    while let Option::Some(v) = it.next() { println("next {}", v) }
    let total = [1, 2, 3].iter().fold(0, |acc, x| acc + x)
    println("{}", total)                              // 6
}
```

**限制（ARM64 原生后端）**

- 不支持用户自定义迭代器/`IntoIterator` trait 实现（关联类型与泛型 trait 方法已具备，但仍缺 mutating 接收者方法，无法安全表达 `next`，且 `for` 只识别内建 `Iterator<T>` 状态机）；`Iterator<T>` 只能是内建状态机。循环/迭代只覆盖内建源与适配器；用户结构体可作为元素类型、迭代器容器或闭包捕获。
- 不支持 `DoubleEndedIterator`/惰性反向迭代：`rev()` 会先物化（要求有限迭代器）；`rev` 对无限或带副作用且被提前终止的链会先消费完。
- 没有 `sum`/`min`/`max`/`flat_map`/`peekable`/`step_by`/`position`/`take_while`/`skip_while` 等其它适配器；`collect` 只收集为 `Array<T>`（不支持收集为 `Map`/`Set`/`String` 等）。
- `Iterator<T>` 不实现 `==`/`!=`（不能比较）、不能 `str`/`println("{}")` 格式化、不能作为 `Map` 键、不能作为 `dyn Trait` 负载（不支持为用户类型以外实现 trait；内建 `Iterator` 不支持 trait 实现）。
- 无法从外部构造 `Iterator<T>` 的值（没有构造器字面量），只能由内建源/适配器产生；`next()` 不能用于临时值（如 `[1, 2].iter().next()` 报可变位置错误，需要先绑定 `var`），与 `Array.pop()` 等 mutating 内建方法规则一致。
- 迭代器状态机节点、`IterPair`/`Indexed` 值由运行时堆分配（同 `Box`/闭包；不可达时由 GC 回收，见 §11.1）；每次深克隆复制状态与源数组。
- x86-64 后端已支持迭代器协议（见 docs/X64_BACKEND.md §21）。

### Box<T>

`Box<T>` 是内建堆装箱类型（未声明同名用户类型时生效，见 §3），用于递归类型与显式堆间接。`Box<T>` 的值是一个 8 字节堆单元（运行时堆分配，可被 GC 回收；见 §11.1），单元内存放负载的 8 字节值槽（与后端正常的值表示一致：`Int`/`Bool` 原始值、`Float` 位模式、`String`/聚合/枚举/数组/Map 为指针或对象表示）。

```hydrogen
let b = Box::new(42)              // Box<Int>
let s = Box::new("hello")         // Box<String>
let nested: Box<Box<Int>> = Box::new(Box::new(1))
var cell = Box::new(Point { x: 1, y: 2 })
cell.set(Point { x: 3, y: 4 })    // 要求 cell 是可变位置
let p = cell.get()                // 返回负载的深克隆
```

- 构造：`Box::new(expr)`。`T` 从 `expr` 推断，也可由期望类型（如 `let b: Box<Option<Int>> = Box::new(Option::None)`、函数参数/返回值）驱动推断；无法推断时报错。`expr` 表示已有位置时深克隆入新单元，新值（字面量、构造、调用结果等）直接移动。`Box::new` 不是普通函数值，不能不带调用使用（`let f = Box::new` 报错）。
- `b.get() -> T`：返回负载的深克隆；修改返回值不影响 Box 内部。聚合与 `String` 负载按值语义拷贝（`String` 不可变，共享字节是安全的）。
- `b.set(v) -> Unit`：用 `v` 的深克隆替换单元负载。`set` 是 mutating 方法：接收者必须是可变位置（`var` 变量、可变结构体字段/数组元素/Map 元素；`let` 变量、参数、常量、闭包按值捕获的变量、临时值如 `Box::new(1).set(2)` 或 `b.get().set(...)` 都不允许，报 `cannot mutate receiver of mutating method 'set': ...`）。
- 不提供 `take()`；`get()` 返回克隆，`set` 覆盖负载。
- 值语义：所有复制路径都会深克隆 Box 单元及其负载——`let`/`var` 初始化、赋值、函数/方法/闭包参数（接收者按引用传递但被调用方不可修改，参数不可变）、返回、结构体字面量字段、枚举构造负载、数组字面量元素、`filled_array`、Map 字面量/插入值、闭包捕获、常量读取（`const` 使用）、`Option`/`Result` 的 payload 操作（`unwrap`/`map`/`and_then`/`?`/模式绑定逃逸等）。因此对同一个 Box 的 `set` 绝不会影响它的任何副本（`var c = b; c.set(1)` 后 `b` 不变）。通过 `b.get()` 得到的是副本，不能借它修改原 Box。
- 相等：`Box<T>` 的 `==`/`!=` 按负载结构比较，要求 `T` 可比较相等。泛型上下文中的未约束类型参数（如 `fn eq<T>(a: Box<T>, b: Box<T>) -> Bool { a == b }`）与普通相等规则一致，报 `operator '==' is not defined for Box<T> and Box<T>`。
- 格式化：`str`/`println`/`format`/动态 `{}`/`eprintln` 输出规范形式 `Box(<payload>)`，`<payload>` 为负载类型的正常格式化，例如 `Box(42)`、`Box(hello)`、`Box([1, 2])`、`Box(Point { x: 1, y: 2 })`、`Box(Node { value: 1, next: Some(Box(Node { value: 2, next: None })) })`、`Box(Box(1))`。负载不可打印（如函数类型）时与普通不可打印类型一样报 `cannot be formatted`。
- 类型位置：`Box<T>` 可用于结构体/枚举字段、函数/方法/lambda 参数与返回值、局部类型标注、`Array<Box<T>>`、`Map<K, Box<T>>` 值、`Option<Box<T>>`/`Result<Box<T>, E>`、泛型参数/实参、类型别名以及嵌套（`Box<Box<T>>`、`Box<Option<Box<Node>>>`）。不能作为 `Map` 键（不可哈希）；不能索引或访问字段（只能整体绑定或 `.get()` 取负载）。`Box<dyn Trait>` 同样可用：`Box::new(d)` 深克隆 trait 对象负载；`get()` 返回独立的 trait 对象克隆；`set(new_d)`（mutating，要求可变位置）用克隆替换整个 trait 对象负载；`Box<dyn Trait>` 本身也可以作为实现了 `Trait` 的负载再被 `dyn Trait` 装箱（若存在 `impl<T: Trait> Trait for Box<T>`）。
- 泛型与辅助函数：`Box<T>` 像其它聚合类型一样按具体实例化生成 `h_clone_*`、`h_eq_*`、`h_str_*` 辅助函数（如 `Box<Int>` 为 `h_clone_BiZ`/`h_eq_BiZ`/`h_str_BiZ`，命名与其它类型共用同一实例化队列/上限）；递归类型通过 `Box` 形成的辅助函数环在编译期按“先注册标签再生成”的方式处理，可正常生成且运行时只遍历有限值。
- 递归规则：只有 `Box` 能打断值包含环；直接按值递归（包括经 `Array`/`Map`/`Option`/`Result` 或别名）仍报 `recursive value type is not supported (break the cycle with Box<T>)`。多态递归（类型实参每层增长的递归，如 `Box<W<Array<T>>>`）受实例化类型深度上限 32 约束。
- 循环不可构造：`Box` 单元的内容只能通过 `Box::new`（克隆/移动负载）和 `set`（克隆参数）写入；`get` 返回负载的克隆；`Box` 值不暴露单元地址，也没有引用/指针。因此无法让单元引用自身或已被其它 Box 拥有的单元，运行时不会出现环；递归结构（链表/树）的 `clone`/`==`/格式化只在有限值上递归并正确终止。`Box` 单元由运行时堆分配，不可达后由 GC 回收（见 §11.1）。
- 用户 `impl`：内建 `Box<T>` 不支持固有 `impl Box<T>`；trait 实现受支持，例如：

```hydrogen
trait Show { fn show(self) -> String }
impl<T: Show> Show for Box<T> {
    fn show(self) -> String { "Box<" + self.get().show() + ">" }
}
```

  `impl<T: Show> Show for Box<T>` 后 `show_twice(Box::new(42))` 等泛型约束（`T: Show`）调用可正常工作。
- x86-64 后端已支持 `Box<T>`/`Box::new`（见 docs/X64_BACKEND.md §20）。用户显式声明的 `struct Box<T>` 等会遮蔽内建类型，此时程序不能在同一文件中使用内建 `Box<T>` 递归。

### Array<T>

`len`, `is_empty`, `push(x)`, `pop() -> Option<T>`, `insert(i, x)`, `remove(i) -> T`, `clear`, `reverse`, `sort`, `contains(x)`, `first() -> Option<T>`, `last() -> Option<T>`, `slice(start, end) -> Array<T>`, `join(sep)`（仅 `Array<String>`）, `map(f) -> Array<U>`, `filter(f) -> Array<T>`, `reduce(init, f) -> U`, `any(f) -> Bool`, `all(f) -> Bool`, `find(f) -> Option<T>`。

- `sort` 仅支持 `Int`、`Float`、`String` 元素。
- `contains` 要求元素可比较相等。
- 修改方法要求接收者可写。
- `slice` 会钳制越界范围：`start < 0` 视为 0，`end < 0` 视为 0，`end > len` 视为 len，`start > end` 视为空。
- 索引越界触发 panic。

### String

`len`, `is_empty`, `trim`, `split(sep)`, `contains(sub)`, `starts_with(prefix)`, `ends_with(suffix)`, `replace(from, to)`, `to_upper`, `to_lower`, `repeat(n)`, `parse_int() -> Option<Int>`, `parse_float() -> Option<Float>`, `slice(start, end)`, `chars() -> Array<String>`。

- 字符串按 UTF-8 字节处理；`chars()` 按字节拆分，不是按 Unicode 码点。
- 索引 `s[i]` 返回单字节 `String`；越界 panic。
- `slice` 范围钳制规则同数组。

### Map<K, V>

`len`, `is_empty`, `insert(k, v)`, `get(k) -> Option<V>`, `contains_key(k)`, `remove(k) -> Option<V>`, `clear`, `keys() -> Array<K>`, `values() -> Array<V>`。

- `insert` 覆盖已有键；`remove` 返回被删除值的 `Option`。
- `keys`/`values` 顺序未指定。
- 索引 `m[k]` 读取不存在的键触发 panic；`m.get(k)` 安全返回 `Option`。
- 空表构造：`Map {}`（空字面量，需要期望类型或类型标注）；`Map::new()`（空表，键/值类型由期望类型 `Map<K, V>` 推断，如 `let m: Map<String, Int> = Map::new()`、`fn f() -> Map<String, Int> { Map::new() }`）；也支持显式类型实参 `Map::new::<String, Int>()` 与 `Map::<String, Int>::new()`。无期望类型且无类型实参时报 `cannot infer the key/value types of Map::new(); add a type annotation (e.g. let m: Map<String, Int> = Map::new())`；键类型必须为 `Int`/`Float`/`Bool`/`String`（与 Map 字面量/类型规则一致）。`Map::new` 是静态构造器而非函数值，单独写 `Map::new` 报 `static method 'Map::new' must be called`。

### Set<T>

`Set<T>` 是内建的**插入顺序确定的去重集合**：元素唯一、按插入顺序遍历，堆句柄（运行时堆分配，可被 GC 回收；见 §11.1），像 `Map`/`Array` 一样遵循 H 值语义（所有复制路径深克隆集合及其元素）。在 ARM64 与 x86-64 Linux 原生后端实现；x86-64 Windows 目标在生成代码前整体拒绝（见本节末）。

**元素类型**

- `T` 必须可结构相等且可深克隆：`Int`、`Float`、`Bool`、`String`、`Unit`、`Json`、裸指针 `*const T`/`*mut T`、`dyn Trait`，以及由这些类型组成的 `Array`/`Box`/`Map`/`Set`/结构体/枚举（`Option`/`Result` 的负载递归检查；泛型 `Set<T>` 中未约束的类型参数在泛型体内允许，实例化后按具体类型检查）。
- 被拒绝的类型：函数类型、`Iterator<T>`、`Channel<T>`、`JoinHandle`、`Mutex`/`MutexGuard`/`RwLock`/`RwReadGuard`/`RwWriteGuard`/`Condvar`/`Once`、`Atomic*`/`Ordering`、`Range`、`Never`，以及字段/负载中包含这些类型的结构体/枚举；诊断统一为 `Set element type must be equality-comparable and cloneable (got <type>)`（嵌套结构体/枚举字段中的不支持元素在程序类型定义解析完成后同样递归拒绝）。
- `Set` 是保留的内建类型名（与 `Map` 一样不能声明同名用户结构体/枚举/类型别名）。

**构造**

- 字面量：`Set {}`（空集，需要期望类型或类型标注，否则报 `cannot infer the type of an empty set; add a type annotation`）、`Set { 1, 2, 3 }`（元素类型由元素或期望类型推断；重复元素只保留第一次出现，插入顺序为源顺序中首次出现的顺序）。
- `Set::new()`：空集，`T` 由期望类型推断（如 `let s: Set<Int> = Set::new()`、`fn f() -> Set<Int> { Set::new() }`）；无期望类型时报 `cannot infer the element type of Set::new(); add a type annotation (e.g. let s: Set<Int> = Set::new())`。也支持 turbofish `Set::new::<Int>()`。
- `Set::new` 是静态构造器而非函数值：单独写 `Set::new` 报 `static method 'Set::new' must be called`。

**方法**

| 方法 | 结果 | 语义 |
|---|---|---|
| `insert(v)` | `Bool` | 新元素追加到末尾并返回 `true`；按元素相等已存在时不修改、返回 `false`。mutating 方法，接收者必须是可变位置（同 `Map.insert`；`let` 变量/参数/临时值报 `cannot mutate receiver of mutating method 'insert': ...`）。 |
| `remove(v)` | `Bool` | 删除相等元素并返回 `true`，后续元素前移以保持插入顺序；不存在返回 `false`。mutating。 |
| `contains(v)` | `Bool` | 按元素相等查找。 |
| `len()` | `Int` | 元素个数。 |
| `is_empty()` | `Bool` | 是否为空。 |
| `clear()` | `Unit` | 清空（`len = 0`，保留内部缓冲）。mutating。 |
| `values()` | `Array<T>` | 按插入顺序返回元素数组的深克隆快照。 |
| `iter()` / `into_iter()` | `Iterator<T>` | 按插入顺序的快照迭代器（元素深克隆，可继续 `.map`/`.filter`/`.collect` 等适配器/消费操作；创建后修改原 Set 不影响迭代器）。 |

- 内建 `len(set)` 函数同样返回元素个数。
- 不直接支持 `for x in set`：`for` 的可迭代表达式只接受 `Array`/`String`/`Iterator`/range；请用 `set.values()` 或 `set.iter()`（`for v in s.values()`、`for v in s.iter()` 或 `while let Option::Some(v) = it.next()`）。

**相等、顺序与格式化**

- `==`/`!=`：集合语义的无序相等——两边长度相等，且一边的每个元素都能在另一边按结构相等找到；插入顺序不影响结果（`Set { 1, 2, 3 } == Set { 3, 2, 1, 1 }` 为 `true`）。`Set<T>` 与其它类型比较不是合法运算（报类型错误）。
- 元素相等规则与 `Map` 键一致：`Float` 用 IEEE 比较（`+0.0 == -0.0`；`NaN != NaN`，因此 NaN 元素永远查不到/删不掉，重复插入 NaN 会追加新槽，`Set { nan } == Set { nan }` 为 `false`）；`String` 按内容；结构体/枚举/数组/Map/Set 递归结构相等；`dyn Trait` 使用 vtable 的 eq thunk（不可比较的具体负载在运行时报可控 panic，与普通 `dyn` 比较一致）。
- 顺序确定：`insert` 追加到末尾，`remove` 保持其余元素相对顺序，`clear` 重置；`values()`/`iter()`/格式化都按该插入顺序产出。
- 格式化：`str`/`println`/`format`/`eprintln`/动态 `{}` 输出 `Set([e1, e2, ...])`（空集为 `Set([])`；元素按各自类型格式化，如 `Set([Point { x: 1, y: 2 }])`）。元素类型不可格式化时（如裸指针）报 `value of type Set<...> cannot be formatted`（`isPrintableType` 递归检查元素类型）。

**值语义与容器位置**

- 所有复制路径都深克隆集合及其元素：`let`/`var` 初始化、赋值、函数/方法/闭包参数、返回、结构体/枚举字段、数组字面量元素、`Map` 字面量值/插入、`Option::Some`/`Result::Ok`/`Result::Err` 负载、`Box::new`/`Box.set`、闭包按值捕获、`const` 读取。`let b = a; b.insert(x)` 不影响 `a`；`insert(v)`/`Set { ... }` 对来自已有位置的元素深克隆（对临时值移动）；`values()`/`iter()` 返回独立快照。
- `Set<T>` 可用于结构体/枚举字段、`Array<Set<T>>`、`Map<K, Set<T>>`、`Option<Set<T>>`、`Result<Set<T>, E>`、`Box<Set<T>>`、泛型参数/实参、类型别名、函数/方法/lambda 参数与返回值、`const` 初始化（`const DEFAULTS: Set<Int> = Set { 5, 6 }`；与其它 const 一样不能包含原子/同步类型）。嵌套 `Set<Set<T>>` 支持克隆、相等与格式化（`Set([Set([1, 2]), Set([3])])`）。
- 递归值类型检查把 `Set<T>` 视为按值包含（与 `Map` 相同）：`struct Node { s: Set<Node> }` 报 `recursive value type is not supported (break the cycle with Box<T>)`；可用 `Box` 打破环。

**限制（ARM64）**

- 线性扫描（无哈希）：`insert`/`contains`/`remove` 为 O(n)；与 `Map` 一样以正确性优先。
- 内存来自运行时堆分配器：集合头 32 字节 + 元素数组（容量 4/8/16… 增长，旧缓冲在不可达后由 GC 回收；见 §11.1）；`remove`/`clear` 只调整长度。
- 不提供集合代数运算（`union`/`intersection`/`difference`/`is_subset`/`from_iter`/`map`/`filter` 等），也不支持排序/有序比较（`<`/`>` 报错）；`Set<T>` 不能作为 `Map` 键（`Map` 键只接受 `Int`/`Float`/`Bool`/`String`，报 `map key type must be ...`）；不能用 `for x in set` 直接迭代；没有 `dyn Trait` 的内建 `impl`（用户不能为内建 `Set` 声明 `impl`）。
- 泛型：`Set<T>` 在内建函数/方法/结构体/枚举/lambda 中随具体实例化单态化；泛型上下文中的 `Set<T>` 相等/格式化依赖实例化后的 `T`。

**x86-64 / Windows**

- `Set<T>` 在 ARM64 与 x86-64 Linux 原生后端实现（x64 细节见 docs/X64_BACKEND.md §24）；Windows 目标在生成代码前整体拒绝：`x64 backend: Set<T> is not supported by the x86_64-windows target yet`，不产生输出文件。

```hydrogen
struct Point { x: Int, y: Int }

fn main() {
    var s = Set { 3, 1, 2, 1 }          // Set<Int>, 插入顺序 [3, 1, 2]
    println("{}", s)                    // Set([3, 1, 2])
    println("{} {}", s.insert(4), s.insert(1))  // true false
    println("{} {} {}", s.contains(2), s.remove(3), s.remove(9))  // true true false
    println("{}", s.values())           // [1, 2, 4]
    let empty: Set<Int> = Set::new()
    println("{} {}", empty.is_empty(), s == Set { 4, 2, 1 })  // true true
    var pts: Set<Point> = Set::new()
    pts.insert(Point { x: 1, y: 2 })
    println("{} {}", pts.contains(Point { x: 1, y: 2 }), pts)  // true Set([Point { x: 1, y: 2 }])
}
```

### Option<T>

`is_some`, `is_none`, `unwrap`, `unwrap_or(default)`, `expect(msg)`, `map(f)`, `and_then(f)`。

### Result<T, E>

`is_ok`, `is_err`, `unwrap`, `unwrap_err`, `unwrap_or(default)`, `expect(msg)`, `map(f)`, `map_err(f)`。

### Json

`is_null`, `is_bool`, `is_int`, `is_float`, `is_string`, `is_array`, `is_object`；`as_bool() -> Option<Bool>`, `as_int() -> Option<Int>`, `as_float() -> Option<Float>`（整数也会转成 `Float`）, `as_string() -> Option<String>`, `as_array() -> Option<Array<Json>>`, `as_object() -> Option<Map<String, Json>>`；`get(key) -> Option<Json>`（对象字段）, `at(i) -> Option<Json>`（数组元素）, `len() -> Int`（字符串字节数/数组元素数/对象字段数；其他类型为 0）, `to_string() -> String`（紧凑 JSON）, `to_pretty() -> String`（2 空格缩进）。

- `Json` 支持 `==`/`!=`（按结构比较；浮点按数值相等）；可用 `println("{}", j)` 输出紧凑 JSON。
- 对象键在序列化时按字典序输出；非有限浮点数序列化为 `null`；浮点使用最短往返表示，整数值的浮点追加 `.0`。
- `json_parse` 支持标准 JSON（含 `\uXXXX` 与代理对）；错误返回 `Err("JSON parse error at byte N: ...")`；嵌套深度上限 512。
- `json_object` 接受 `Map<String, Json>`；`json_array` 接受 `Array<Json>`。

### Channel<T>

`channel<T>() -> Channel<T>`（无界）或 `channel<T>(capacity)`（有界；`capacity: Int`，运行时表达式，`capacity > 0` 时队列最多容纳 `capacity` 个值，`capacity <= 0` 时立即 panic `channel capacity must be positive`）。无参形式保持无界兼容；两种形式都需要类型上下文或标注（如 `let ch: Channel<Int> = channel()`、`let ch: Channel<Int> = channel(4)`）。

`send(x) -> Unit`（无界时立即入队；有界已满时阻塞直到有空位；在已关闭 channel 上 panic `send() on a closed channel`——等待期间 channel 被关闭也会被唤醒并 panic，不丢唤醒）, `try_send(x) -> Bool`（非阻塞：入队返回 `true`；有界已满返回 `false`；已关闭时与 `send` 一样 panic，不静默丢弃）, `recv() -> T`（阻塞；关闭且为空时 panic `recv() on a closed empty channel`；关闭后已排队的值仍按 FIFO 先被消费完）, `try_recv() -> Option<T>`（非阻塞；空队列返回 `None`，关闭不改变此行为）, `close() -> Unit`（幂等；唤醒所有等待者；已排队值仍可接收）, `is_closed() -> Bool`, `is_empty() -> Bool`, `len() -> Int`（当前队列中的值数量；有界 channel 上始终 `<= capacity`）。

- 多个生产者/消费者并发 `send`/`recv` 安全，FIFO 顺序；有界 channel 队列长度不会超过 `capacity`。
- 限制：不支持 `select`、发送/接收超时、取消或动态调整容量；关闭后不能重新打开；队列节点由运行时堆分配（有界满时 `try_send` 分配的节点被丢弃，之后可由 GC 回收；worker 存活期间 GC 不触发，见 §11.1）。

### JoinHandle

`join() -> Unit`：等待线程结束；线程内未捕获的 panic 在 `join()` 时重新抛出。

### Task<T>、async/await 与最小结构化并发（1.5.0）

`async fn f(args...) -> R` 返回 `Task<R>`；调用即启动（eager，基于 worker 线程 + watcher 线程），`.await` 等待并返回 `R`（任务 panic/取消时以原错误消息/`task cancelled` panic）。`Task<T>` 是共享句柄式值（复制共享同一任务）；任务结果通道为**单消费者**，每个任务结果应由 `.await`、`block_on`、`timeout`、`join_all` 或 `select` 之一消费一次。

- `.await`：仅在 async 函数体内、点号后识别；async 上下文外 `Task.await` 报 `'.await' is only allowed inside async functions`（其他结构体的 `await` 字段保持普通字段访问，1.x 兼容）。
- `block_on(task: Task<T>) -> T`：同步上下文等待并返回结果，失败/取消 panic。
- `Task<T>.cancel() -> Unit`：协作式取消；在任务入口与每个 `.await` 检查点生效（等待子任务时级联取消子任务）；CPU 长循环不会被强制中断。
- `Task<T>.timeout(ms: Int) -> Option<T>`：轮询等待（1 ms 间隔）；成功返回 `Some(v)`，失败/取消 panic，超时请求取消并返回 `None`；`ms <= 0` 表示不超时。
- `join_all(tasks: Array<Task<T>>) -> Array<Result<T, String>>`：按输入顺序收集每个任务结果，不因单个失败 panic。
- `select(tasks: Array<Task<T>>) -> Option<TaskResult<T>>`：返回并消费首个已完成任务的结果；`TaskResult<T> { index: Int, result: Result<T, String> }`；空数组返回 `None`；不取消其余任务；被消费的任务不可再次等待。
- 任务失败/panic 通过 watcher 捕获写入 `Result::Err(message)` 并可在 `.await`/`block_on` 重新 panic 或由 `join_all`/`select` 返回；`Task`/`TaskResult` 与内部 `__` 名称由编译器 prelude 保留（用户同名将报重复定义）。
- 代价与限制：每个任务使用 2 个 OS 线程（worker + watcher）、1 ms 轮询；任务线程存活期间运行时 GC 不触发；无无栈协程、无异步 IO/TCP adapter、无 `Drop`/取消安全析构、结果不可多消费者、无线程级强制取消。未使用 async 的程序不发射 prelude 泛型函数。

### 同步原语（Mutex / RwLock / Condvar / Once）

L0 同步原语（ARM64 与 x86-64 Linux 原生后端；Windows 目标明确不支持，见本节末）。所有锁/条件变量/Once 均为共享句柄：`let m2 = m`、赋值、传参、返回、闭包捕获、放入 `Array`/`Map`/结构体/`Box` 或 `dyn Trait` 负载等只复制指向堆上同步单元的指针，**不会**深克隆负载、重新初始化锁或复制出独立锁。因此同一把锁/条件变量/Once 可在多个 `spawn` 线程间共享；负载按值语义存放在锁单元内，通过守卫 `get()`/`set()` 或 `with()` 读写（聚合负载在 `get`/`set`/`with` 边界深克隆，Float 存位模式，Unit 存 0）。

```hydrogen
fn main() {
    let counter = Mutex::new(0)
    let once = Once::new()
    var hs: Array<JoinHandle> = []
    for w in 0..4 {
        hs.push(spawn(|| {
            once.call_once(|| { println("init once") })
            for i in 0..100 {
                let _v = counter.with(|v| v + 1)
            }
        }))
    }
    for h in hs { h.join() }
    println("counter={}", counter.with(|v| v)) // counter=400

    let rw = RwLock::new([1, 2])
    let r = rw.read()
    println("read={}", r.get())
    r.unlock()
    var w = rw.write()
    w.set([3, 4])
    w.unlock()

    let flag = Mutex::new(false)
    let cv = Condvar::new()
    let t = spawn(|| {
        sleep_ms(10)
        var g = flag.lock()
        g.set(true)
        g.unlock()
        cv.notify_all()
    })
    var g = flag.lock()
    while !g.get() { g = cv.wait(g) }
    g.unlock()
    t.join()
}
```

**`Mutex<T>` / `MutexGuard<T>`**

- `Mutex::new(value) -> Mutex<T>`：分配锁单元并存入 `value`（借用的聚合值深克隆，新值移动；`Float`/`Unit`/聚合/闭包/句柄/`dyn Trait` 均可作为 `T`）。`T` 由实参推断，或由期望类型推断负载（如 `let m: Mutex<Option<Int>> = Mutex::new(Option::None)`）；无法推断时报错 `cannot infer the type of the Mutex::new payload; add a type annotation`。`Mutex::new` 必须被调用，不能作为函数值。
- `m.lock() -> MutexGuard<T>`：阻塞直到获得互斥锁（快速路径原子 `ldaxr/stlxr`，竞争路径在锁字上 `futex(FUTEX_WAIT)` 休眠并由解锁者唤醒；支持任意多等待者）。同一线程重复锁定同一把锁会 panic `cannot lock a Mutex already held by this thread`（检测到自死锁）。
- `m.try_lock() -> Option<MutexGuard<T>>`：非阻塞；成功返回 `Some(guard)`，被占用返回 `None`。
- `m.with(f: fn(T) -> T) -> T`：等价于 `lock` → 把负载的深克隆传给 `f` → 把 `f` 的返回值存回锁单元 → `unlock` → 返回新负载的拥有副本（聚合值再深克隆一份）。闭包必须返回与负载相同的类型；`T` 为 `Float` 或 `Unit` 时同样可用。适合计数器自增：`m.with(|v| v + 1)`。注意闭包体在锁内执行；若在工作线程中 panic，线程直接退出且锁保持锁定（无回滚/解锁，见“限制”）。
- `MutexGuard<T>` 是已加锁的凭据（表示内部保存锁指针，不单独分配内存）：`g.get() -> T`（返回负载深克隆）；`g.set(v)`（**mutating 方法**：`g` 必须是可变位置，如 `var g = m.lock()`；把 `v` 的拥有副本存入负载）；`g.unlock() -> Unit`（释放互斥锁，非 mutating，可直接对 `let g = m.lock()` 调用）。守卫是句柄：复制守卫（`let g2 = g`）得到指向同一把已持有锁的第二个句柄，不会再次加锁；逻辑上只应解锁一次。解锁后继续使用旧守卫属于用户错误（无借用检查器；锁可能已被其他线程获取）。未持有锁的线程调用 `unlock()`（包括重复解锁）panic `cannot unlock a Mutex not held by this thread`。
- 值语义与所有权：复制 `Mutex<T>` 永不克隆负载；`g.get()` 返回的聚合副本修改后不影响锁内负载，需 `g.set(...)`/`m.with(...)` 写回。`Box::new(m)`、结构体字段、`Array<Mutex<T>>`、`Map<K, Mutex<T>>` 中的句柄同样共享同一把锁。

**`RwLock<T>` / `RwReadGuard<T>` / `RwWriteGuard<T>`**

- `RwLock::new(value) -> RwLock<T>`：语义同 `Mutex::new`（负载拥有存储、期望类型可驱动推断、无法推断时同类报错）。
- `rw.read() -> RwReadGuard<T>`：共享读锁；无写者时多个读者可同时持有；写者持有期间阻塞。同一线程已持有该锁写锁时再 `read()` 会 panic `cannot read-lock a RwLock while this thread holds its write lock`（检测到自死锁）。
- `rw.write() -> RwWriteGuard<T>`：独占写锁；等待所有读者与写者释放后获得。同一线程重复 `write()`（或自己持有读锁时 `write()`）不会立即返回——**持有写锁时重复写会 panic** `cannot write-lock a RwLock already held by this thread`；**自己持有读锁时再请求写锁属于未检测的自死锁**（文档化限制，见下）。
- `rw.try_read() -> Option<RwReadGuard<T>>`、`rw.try_write() -> Option<RwWriteGuard<T>>`：非阻塞尝试（`try_write` 要求当前无读者、无写者）。
- `RwReadGuard<T>`：`get() -> T`（深克隆）、`unlock() -> Unit`。`RwWriteGuard<T>`：`get() -> T`、`set(v)`（mutating，要求 `var` 守卫，深克隆存入）、`unlock() -> Unit`。
- 解除读锁时若最后一个读者离开（计数归 0）唤醒全部等待者；解除写锁总是唤醒全部等待者（`FUTEX_WAKE INT_MAX`），因此唤醒不会丢失，但无写者优先策略（持续有新读者时等待的写者可能饥饿）。非法解锁 panic：`cannot unlock a RwLock not held for reading` / `cannot unlock a RwLock not held for writing`（读解锁在锁空闲或处于写锁状态时可检测；若在其它读者仍持锁时重复释放读守卫，则无法检测且会破坏读者计数——属用户错误。写解锁总是校验本线程是否为当前写者）。
- 读锁**不排斥**同线程的其它读锁（同线程可多次 `read()`，需逐个 `unlock()`）；写锁与任何读/写锁互斥。`RwLock` 句柄复制共享同一把读写锁。

**`Condvar`**

- `Condvar::new() -> Condvar`；`cv.wait(guard: MutexGuard<T>) -> MutexGuard<T>`：`guard` 必须是 `MutexGuard<T>`（来自某把 `m.lock()`；`RwLock` 守卫、Int 等类型在编译期报 `Condvar.wait expects a MutexGuard, found ...`）。`wait` 在持有 `m` 时快照条件变量序号，释放 `m`，在序号字上 futex 等待（`notify_*` 改变序号，关闭丢失唤醒窗口；允许虚假唤醒），被唤醒后重新获得 `m` 并返回重新加锁的守卫句柄（即传入的同一把锁）。调用方必须在 `while` 循环中重新检查谓词（`while !cond { g = cv.wait(g) }`），离开临界区前 `g.unlock()`。若传入未持有的/属于其它状态的守卫，解锁检查会 panic（`cannot unlock a Mutex not held by this thread` 等）。
- `cv.notify_one() -> Unit`：序号原子加一并 `FUTEX_WAKE(1)`（唤醒至多一个等待者）；`cv.notify_all() -> Unit`：序号原子加一并 `FUTEX_WAKE(INT_MAX)`（唤醒全部等待者）。可在持锁或不持锁时调用（推荐在持锁修改谓词后调用；不持锁调用也不丢失唤醒，但谓词同步由调用方负责）。没有 `wait_timeout`/定时等待。

**`Once`**

- `Once::new() -> Once`；`once.call_once(f: fn() -> Unit) -> Unit`：跨线程保证 `f` 恰好执行一次。首个调用者以原子 `ldaxr/stlxr` 把状态从 fresh 改为 running 并执行 `f`（闭包 ABI：无参数，`X9`=闭包对象、`X8`=捕获区）；其它并发调用者在状态字上 futex 等待，`f` 返回后首个调用者以 release 发布 done 并唤醒全部等待者，所有调用返回。`f` 必须返回 `Unit`（否则类型检查报 `type mismatch: expected Unit, found ...`）；`f` 内按值捕获句柄/不可变数据（闭包本身不可修改捕获变量）。已完成后的再次 `call_once` 直接返回、不再执行 `f`。
- `once.is_done() -> Bool`：acquire 读取状态是否为 done（`Once::new()` 后为 `false`；初始化完成后为 `true`）。多个 `Once`/被闭包捕获的 `Once` 句柄共享同一单元（复制句柄不复制状态）。

**限制与约定（ARM64）**

- 无 `Drop`/RAII：H 没有析构器，守卫必须显式 `unlock()` 或用 `Mutex.with(...)` 自动释放；`Once`/锁单元由运行时堆分配（不可达后可由 GC 回收；线程存活期间 GC 不触发，见 §11.1）；线程栈由 mmap 分配且不回收（`Mutex<T>` 单元 32 字节、`RwLock<T>` 24 字节、`Condvar`/`Once` 16 字节；守卫即锁指针，无额外分配）。
- 无 poisoning：负载没有 poisoned 标记；工作线程在持锁（或 `Mutex.with`/`Once.call_once`/`Condvar.wait` 重加锁）期间 panic 时 `h_rt_panic` 直接退出该线程而不展开，锁保持锁定（其它等待者可能永远阻塞）；`Once` 初始化 panic 时状态停留在 running，后续 `call_once` 永久阻塞。主线程 panic 退出整个进程（退出码 101）。请避免在临界区/初始化闭包内 panic。
- 非重入：`Mutex` 不可重入；同线程重锁会 panic（若锁已被自己持有）；跨锁顺序死锁、`RwLock` 持读锁请求写锁、`Condvar.wait` 未持锁等由用户负责（后两者中前者未检测会阻塞、后者在解锁检查处 panic）。
- 不支持：定时等待/超时、`try_wait`、`Condvar` 与 `RwLock` 配合等待、读写锁升级/降级、优先级/公平性保证、线程取消、`Mutex::take`/`deref` 借用；`MutexGuard`/`RwReadGuard`/`RwWriteGuard` 不能逃逸为更长生命周期的借用（守卫离开作用域不会自动释放，仍是显式句柄）。句柄与守卫不实现 `==`/`!=`、不能比较/排序、不能格式化（`str`/`println` 报 `value of type ... cannot be formatted`）、不能作为 `Map` 键、不能作为 trait 实现目标（`impl Trait for Mutex<T>` 等编译错误）；`T` 在整个程序中在编译期单态化为具体类型（泛型函数/结构体中的 `Mutex<T>` 在实例化时展开）。
- 递归值类型：同步原语句柄是堆间接，和 `Box<T>`/`Iterator<T>` 一样不参与按值包含关系（可用于打断递归，如 `struct Node { next: Mutex<Option<Node>> }` 合法；但锁/守卫本身不能比较或格式化）。`dyn Trait` 负载结构体中的同步句柄按共享句柄克隆（不深克隆锁），该负载在 vtable 中不可比较（动态 `==` 时 panic）且不可打印（`<unprintable>`）。
- Windows 目标：未实现同步原语，给出清晰诊断且不生成代码（x86-64 Linux 与 ARM64 语义一致，见 docs/X64_BACKEND.md §22）：
  - `x64 backend: variable 'm': type 'Mutex<Int>' is not supported by the x64 backend yet`（值/变量/参数/字段/返回类型等触发；Windows 目标为 `... not supported by the x86_64-windows target yet`）；
  - `x64 backend: sync primitives (Mutex/RwLock/Condvar/Once) are not supported by the x64 backend yet`（构造器 `Mutex::new`/`RwLock::new`/`Condvar::new`/`Once::new`；Windows 目标为 `... by the x86_64-windows target yet`）；
  - `x64 backend: sync primitive method 'lock' on 'Mutex<Int>' is not supported by the x64 backend yet`（临时值上的方法调用）。
- LSP 为 `Mutex`/`MutexGuard`/`RwLock`/`RwReadGuard`/`RwWriteGuard`/`Condvar`/`Once`、构造器 `Mutex::new`/`RwLock::new`/`Condvar::new`/`Once::new` 与方法 `lock`/`try_lock`/`with`/`unlock`/`read`/`write`/`try_read`/`try_write`/`wait`/`notify_one`/`notify_all`/`call_once`/`is_done` 提供 hover 文本。

### 数值/布尔方法

- `Int`: `abs`, `to_float`, `to_string`
- `Float`: `abs`, `sqrt`, `floor`, `ceil`, `round`, `sin`, `cos`, `tan`, `log`, `exp`, `pow`, `to_int`, `to_string`
- `Bool`: `to_string`, `to_int`

---

## 9. 内建函数

见 README 的“内建函数”表。关键语义：

- `print/println/eprintln`：0 个参数允许（`println` 输出换行）；1 个参数按值输出；2+ 个参数时第一个必须是格式字符串，`{}` 替换为后续参数，`{{`/`}}` 输出字面花括号。占位符数量不匹配在运行时 panic。
- 当格式字符串是字面量时，`{}` 占位符数量、未匹配的 `{`/`}` 会在编译期检查；变量格式字符串在运行时检查。
- `str(x)`：将值格式化为字符串；不可打印类型（如函数值）在泛型上下文中输出 `<unprintable>`。
- `int(String)` / `float(String)` 解析失败时 panic；`parse_int`/`parse_float` 方法安全返回 `Option`。
- `assert(cond)` / `assert(cond, msg)` 失败触发 panic。
- `panic`/`exit` 返回 `Never`。
- `read_file`/`write_file` 返回 `Result`。
- `args()` 返回 `[程序路径, ...参数]`；当前原生实现中第 0 项是编译缓存里的临时二进制路径（不是原始源文件名），不要依赖它做展示。Windows 宿主上该路径及 `build` 默认输出带 `.exe` 后缀。
- `env(name)` 返回 `Option<String>`。
- `read_line()` 读到 EOF 返回 `None`。
- `clock()` 返回进程启动后的秒数。
- `filled_array(value, count)` 返回包含 `count` 个 `value` 的数组；`count < 0` 时 panic。
- 时间：`now_ms()` 为 Unix 毫秒；`monotonic_ms()` 为单调毫秒；`sleep_ms(ms)` 睡眠（`ms <= 0` 立即返回）；`clock()` 返回进程启动后的秒数。
- 进程：`exec(cmd, args)` 启动子进程并捕获 stdout；退出码为 0 返回 `Ok(stdout)`，否则 `Err("command failed with exit code N")` 或 `Err("command failed with signal N")`；启动失败返回 `Err`。
- TCP：`tcp_listen(port)`、`tcp_accept(fd)`、`tcp_connect(host, port)` 返回 `Result<Int, String>`（fd）；`tcp_read(fd, max_bytes)` 单次读取当前可用数据（最多 `max_bytes`，上限 1 MiB；EOF 返回空串）；`tcp_write(fd, data)` 写完全部数据；`tcp_close(fd)` 关闭连接。错误信息包含 `errno` 描述。`SIGPIPE` 被忽略。
- JSON：`json_parse(text) -> Result<Json, String>`；`json_stringify(j) -> String`；`json_stringify_pretty(j) -> String`；构造器 `json_null()`, `json_bool(b)`, `json_int(i)`, `json_float(f)`, `json_string(s)`, `json_array(a)`, `json_object(m)`。
- 并发：`spawn(f) -> JoinHandle`（`f: fn() -> Unit`，启动系统线程）；`channel<T>() -> Channel<T>`（无界）或 `channel<T>(capacity) -> Channel<T>`（有界，`capacity` 为运行时 `Int` 表达式且需 `> 0`）；需要类型上下文或标注，如 `let ch: Channel<Int> = channel()` 或 `let ch: Channel<Int> = channel(4)`。

### 9.1 宿主 OS 内建函数（2.0 M2；ARM64 Linux 与 x86-64 Linux）

供 H 编译器 CLI/工具链使用的附加宿主原语（1.x 兼容，纯追加）。`ProcessOutput` 是预置内建结构体（保留名，用户不可重声明），字段与顺序固定：`exit_code: Int`、`stdout: String`、`stderr: String`、`timed_out: Bool`（默认 8 字节槽布局：偏移 0/8/16/24，`timed_out` 为 1 字节布尔；可作为普通结构体访问字段、比较、格式化、克隆）。测试见 `tests/run/host_*.hydro` 与同名 `.out`/`.in`。

**目标覆盖**：`aarch64-linux` 与 `x86_64-linux` 完整实现（语义一致；x86-64 已用 qemu-x86_64 验证与 ARM64 逐字节同输出）；`x86_64-windows` 上除 `host_target()`（返回 `"x86_64-windows"`）外均在代码生成期报明确诊断：
`x64 backend: builtin '<name>' is not supported by the x86_64-windows target yet (implemented on aarch64-linux and x86_64-linux)`（不生成无效代码，不影响未使用这些内建函数的 Windows 程序）。

**通用约定**：
- 路径错误信息格式：`<prefix><path>: <strerror(errno)>`；`strerror` 文本为 glibc 风格（包含 1/2/9/11/12/13/14/16/17/20/21/22/23/24/28/30/34/36/38/39/40 等常见 errno；未知 errno 为 `Unknown error <N>`）。
- 路径均为原始字节（不要求 UTF-8）；空路径对 `read_dir`/`canonical_path` 返回 `Err`，对 `is_file`/`is_dir` 返回 `false`；`remove_dir_all("")` 返回 `Ok(Unit)`；`create_dir_all("")` 返回 `Err("failed to create directory: : No such file or directory")`。
- `is_file(path)` / `is_dir(path)`：`newfstatat(AT_FDCWD, path, ..., 0)`，跟随符号链接（等同 `std::filesystem::is_regular_file`/`is_directory`）；仅 `S_IFREG`/`S_IFDIR` 为真，任何 stat 失败（不存在、权限、悬空链接、空路径）均返回 `false`，不抛错。
- `read_dir(path) -> Result<Array<String>, String>`：`openat(O_RDONLY|O_DIRECTORY|O_CLOEXEC)`（跟随指向目录的符号链接，文件/缺失报错）；`getdents64`（32 KiB 缓冲，retry `EINTR`）收集目录项，排除 `.` 与 `..`，按原始字节无符号字典序升序排序（前缀短者在前，如 `.hidden`, `10.txt`, `2.txt`, `Z.txt`, `a.txt`）；每项为独立 `String`；返回 `Ok(Array<String>)`（空目录 `Ok([])`）。错误：`cannot open directory: <path>: <strerror>`（open 失败，如缺失/非目录）、`failed to read directory: <path>: <strerror>`（getdents 失败）。
- `create_dir_all(path) -> Result<Unit, String>`：等价 `mkdir -p`，逐前缀 `mkdirat(..., 0777)`（受 umask 影响）；已存在且为目录（含指向目录的符号链接）视为成功；尾随 `/` 接受；任何已存在但非目录的成分返回 `Err("failed to create directory: <path>: File exists")`（errno `EEXIST`；含直接对文件路径调用或父成分是文件）；其他 mkdir/stat 失败返回 `Err("failed to create directory: <path>: <strerror>")`；空路径 `Err(...: No such file or directory)`。
- `create_dir(path) -> Result<Unit, String>`：单层 `mkdirat(..., 0777)`；已存在（`EEXIST`）报错；错误前缀 `failed to create directory: `。
- `remove_file(path) -> Result<Unit, String>`：`unlinkat(..., 0)`；不存在也报错；错误前缀 `failed to remove file: `；不删除目录。
- `remove_dir_all(path) -> Result<Unit, String>`：类似 `rm -rf`；不存在（`ENOENT`，含空路径）返回 `Ok(Unit)`；普通文件或符号链接（无论指向文件/目录）只删除链接本身（`unlinkat(..., 0)`），绝不跟随符号链接；真实目录递归删除内容后 `unlinkat(..., AT_REMOVEDIR)`；符号链接指向的外部目录保持不变；子目录内不可读时传播 `read_dir` 的 `Err` 文本；删除/`rmdir` 失败返回 `Err("failed to remove: <path>: <strerror>")`（`ENOENT` 竞态仍视为成功）。进入时先去除末尾多余的 `/`（根 `/` 除外），因此 `remove_dir_all("link/")` 同样只删除符号链接自身而不跟随到目标目录（顶层路径中的 `link/.`、`link/..` 等中间成分仍按内核路径解析规则处理）。
- `chmod(path, mode: Int) -> Result<Unit, String>`：`fchmodat(AT_FDCWD, path, mode, 0)`，跟随符号链接；`mode` 取低权限位（如 `493` = 0755、`420` = 0644）；失败 `Err("failed to change mode: <path>: <strerror>")`。
- `cwd() -> String`：`getcwd`（缓冲 4096 起，`ERANGE` 时翻倍至 1 MiB）；成功返回绝对路径，失败返回空串 `""`（无错误类型）。
- `canonical_path(path) -> Result<String, String>`：真实路径解析（等价 `realpath`，路径必须存在）：`openat(O_PATH|O_CLOEXEC)` 后 `readlinkat("/proc/self/fd/<fd>")`，解析全部符号链接与 `.`/`..`，返回绝对路径（无尾随 `/`，根为 `/`）；缺失/无权限/`/proc` 不可用返回 `Err("failed to resolve path: <path>: <strerror>")`；结果超过 1 MiB 返回 `Err(...: File name too long)`。需要 `/proc` 已挂载。
- `self_exe_path() -> String`：`readlinkat("/proc/self/exe")`（缓冲 4096 起，最多 1 MiB）；成功返回可执行文件绝对路径，失败返回空串 `""`。
- `host_target() -> String`：编译期目标名，`"aarch64-linux"` / `"x86_64-linux"` / `"x86_64-windows"`（由代码生成直接内联为常量字符串；无需运行时）。
- `read_stdin(max: Int) -> String`：从 fd 0 读取至多 `max` 字节（`max <= 0` 立即返回空串）；读到 EOF 或读错误结束（`EINTR` 重试），返回已读字节；保留任意字节（含 NUL），不按行/UTF-8 处理；缓冲从 `min(max, 4096)` 起按需翻倍（不超过 `max`）。
- `run_inherit(cmd: String, args: Array<String>) -> Result<Int, String>`：PATH 搜索（`cmd` 含 `/` 时仅按该路径执行；否则按 `PATH` 以 `:` 分隔的各目录搜索，未设置 `PATH` 时默认 `/bin:/usr/bin`，空成分表示 `.`）；`fork+execve`，子进程继承 stdin/stdout/stderr；`ENOEXEC`（无 `#!` 脚本/格式不匹配）时按 `execvp` 回退用 `/bin/sh <candidate> <args...>`；子进程与父进程间用 `O_CLOEXEC` 错误管道区分 exec 失败与命令自身退出 127。成功返回 `Ok(status)`：正常退出为退出码 `0..255`，被信号杀死为 `128 + signal`；exec 失败（所有候选均失败）返回 `Err`：最终 errno 为 `ENOENT` 时 `Err("command not found: <cmd>")`，否则 `Err("failed to execute command: <cmd>: <strerror>")`；`pipe2`/`fork`/`wait4` 失败分别 `Err("pipe: <strerror>")`、`Err("fork: <strerror>")`、`Err("wait: <strerror>")`。不超时；不创建新进程组。
- `capture_process(cmd: String, args: Array<String>, cwd: String, stdin: String, timeout_ms: Int) -> Result<ProcessOutput, String>`：`fork+execve`（PATH/ENOEXEC 规则同 `run_inherit`），stdin/stdout/stderr 均通过 `pipe2(O_CLOEXEC)` 连接；父进程向 stdin 管道写入 `stdin` 全部字节（空串表示立即关闭写端，子进程读 EOF；每次 `poll` 后最多写 4096 字节保证不阻塞），并用 `poll` 并发排空 stdout/stderr（避免大流量死锁；输出缓冲从 4096 起翻倍）。
  - `cwd` 为空串表示继承当前目录；否则子进程 `chdir(cwd)`，失败返回 `Err("cannot change directory: <cwd>: <strerror>")`。
  - `timeout_ms <= 0` 表示不超时；`> 0` 时用 `CLOCK_MONOTONIC` 计算截止时间，`ppoll` 等待；超时后向子进程所在进程组发送 `SIGKILL`（子进程 `setpgid(0,0)`；失败时回退仅杀直接子进程），`wait4` 回收，再把 stdout/stderr 管道剩余数据读至 EOF，返回 `Ok(ProcessOutput { exit_code: 124, stdout, stderr, timed_out: true })`（不是 `Err`；已收集及杀后管道中残留输出均保留）。
  - 正常结束（含非零退出/被信号杀死）返回 `Ok(ProcessOutput { exit_code, stdout, stderr, timed_out: false })`，`exit_code` 规则同 `run_inherit`（退出码或 `128+signal`）。
  - 启动失败（在进入轮询前通过错误管道判定）：`ENOENT` → `Err("command not found: <cmd>")`；其他 → `Err("failed to execute command: <cmd>: <strerror>")`；`pipe2`/`fork`/`poll`/`wait4` 失败 → `Err("pipe: ...")`、`Err("fork: ...")`、`Err("poll: ...")`、`Err("wait: ...")`；chdir 失败见上。
  - SIGPIPE：父进程写 stdin 期间仅在当前线程临时屏蔽 `SIGPIPE`（`fork` 之后设置，子进程继承调用前的默认处置/掩码，不受影响），若子进程提前关闭 stdin，`write` 返回 `EPIPE` 时停止写入并正常继续；返回前恢复调用者原信号掩码，并消费本次写入产生的 pending `SIGPIPE`（若调用前该线程已屏蔽 `SIGPIPE`，则保留 pending 状态不消费）。因此该内建函数不依赖调用进程忽略 `SIGPIPE`。
- `temp_dir() -> String`：环境变量 `TMPDIR` 非空时取之，否则 `"/tmp"`。
- `process_id() -> Int`：`getpid()`。

---

## 10. 错误模型与 panic

- 可恢复错误：`Option<T>` / `Result<T, E>` + `?`。
- 不可恢复错误：`panic(msg)`、`assert` 失败、越界、除零、Map 缺失键、`unwrap` 失败、格式字符串错误等，触发 `PanicError`。
- 同步原语 panic 消息（稳定）：`cannot lock a Mutex already held by this thread`、`cannot unlock a Mutex not held by this thread`、`cannot read-lock a RwLock while this thread holds its write lock`、`cannot write-lock a RwLock already held by this thread`、`cannot unlock a RwLock not held for reading`、`cannot unlock a RwLock not held for writing`。无 poisoning：负载不带中毒状态；worker 线程持锁期间 panic 会直接退出并使锁保持锁定（其他等待者可能永久阻塞，见 §8 同步原语限制）。
- 普通程序未捕获 panic 时打印 `panic: <msg>` 到 stderr，退出码 101。
- 测试框架捕获 panic 并继续执行其他测试。
- `exit(n)` 直接以 `n` 退出。
- H 没有异常语法；用户代码不能 throw/catch。

---

## 11. 内存模型

- 所有 H 值具有值语义；赋值、传参、返回不共享可变状态（实现可使用移动/常量引用优化）。
- 没有引用与 `null`；不存在悬垂引用。裸指针（`*const T`/`*mut T`）是显式 unsafe 边界的地址值：复制只复制地址、不深克隆也不改变所指内存的别名关系；其有效性/对齐/别名由调用者保证（编译器不跟踪生命周期，也不做借用检查），详见 §14。
- 原生运行时堆由**区域式分配器 + 大小类空闲链表 + 保守标记-清除 GC** 管理（1.2 阶段新增；详见 §11.1 与 `docs/GC_DESIGN.md` / `docs/GC_DESIGN_X64.md`）：不可达堆块会被回收并复用，长时间运行的内存分配循环不再线性增长；不移动对象（`addr_of`/裸指针在对象可达期间地址稳定）。
- 闭包按值捕获，不能修改捕获变量；闭包内部可以有局部可变状态。
- `Box<T>` 单元、闭包环境、迭代器状态、`dyn Trait` 对象/vtable、`Channel` 节点、同步原语/原子单元等都是同一运行时堆块，遵循 §11.1 的 GC 规则（可达则保留、不可达则回收）；Box 在每次复制时深克隆单元与负载，没有共享的可变单元（同步原语/原子/Channel 句柄除外，它们是显式共享句柄）。
- 不能构造引用环（`Box` 不暴露单元地址且写入只来自克隆/移动）；但 `Array`/`Map`/`Set`/`Box` 等仍可能通过共享句柄（`Mutex`/`Channel`/闭包）间接形成环，GC 的标记-清除可正确处理环。
- 同步原语单元由运行时堆分配：`Mutex<T>` 32 字节（锁字/持有者 id/保留/负载槽）、`RwLock<T>` 24 字节（状态字/写者 id/负载槽）、`Condvar` 16 字节（序号）、`Once` 16 字节（状态）；守卫值就是锁指针（无独立分配）。`Mutex<T>` 负载在单元内占 8 字节槽，聚合负载保存堆指针并按值语义在 `get`/`set`/`with` 时深克隆；复制 `Mutex`/`RwLock`/`Condvar`/`Once`/守卫句柄只复制指针，因此它们是显式共享的可变单元（唯一的显式共享状态例外，与 `Channel` 相同）。H 没有析构/Drop，守卫需显式 `unlock()`（或使用 `Mutex.with`）；守卫复制不重新加锁，重复解锁 panic。
- 原子单元（§14.5）同样由 bump 分配器分配且不回收：每个 `Atomic*::new` 分配一个 8 字节、8 字节对齐的单元（`AtomicBool`/`AtomicU8`/`AtomicU16`/`AtomicU32`/`AtomicU64`/`AtomicUsize` 单元大小相同，仅访问宽度不同）；复制 `Atomic*` 句柄只复制指针，因此它们是显式共享的可变单元（与 `Channel`/`Mutex` 相同），多线程通过原子操作读写同一单元。`Ordering` 是 8 字节 `Int` 表示的标量值（复制的是值本身，不是共享句柄）。原子操作不建立 H 值之间的深克隆/所有权关系，也不受“值语义不共享可变状态”约束（与同步原语/`Channel` 一样是显式共享状态）。

### 11.1 垃圾回收（保守标记-清除，1.2 阶段）

- **分配器**：堆内存来自匿名 `mmap`（Windows：`VirtualAlloc`）区域（≥16 MiB，按需增长；区域表 1024 项；区域不归还 OS）。块头 16 字节：`[0]=tag`（0=区域堆块，1=自定义全局分配器块）、`[8]=total`（含头，16 字节对齐；>4096 向上圆整到 4 KiB）；用户 payload = `chunk+16`。释放块按大小类（≤4096 每 16 字节一类；4 KiB..16 MiB 每 4 KiB 一类；>16 MiB 单独 first-fit 链不切分）进入空闲链表；复用前整块清零（保持零初始化语义）。
- **阈值与触发**：初始阈值 8 MiB；累计分配字节（本次请求圆整后 total）达阈值时，在 `h_rt_alloc` 入口（持分配锁、决定本次分配来源之前）同步执行 GC。清扫后 `threshold = max(8 MiB, live_bytes * 2)`（`live_bytes` 为本轮标记块 total 之和；含块头）。
- **根集合**：① 当前线程全部通用寄存器（在进入分配/GC 路径时保存到栈上，由栈扫描覆盖）；② 主线程栈 `[当前 SP, h_stack_top)`（`_start` 在调用 `h_main` 前捕获初始 SP）；③ H 可写数据段 `[h_data_lo, h_data_hi)`（链接/映像写出时绑定）；④ 已标记块的全部 payload（迭代标记，含非法值/字符串字节的保守扫描）。
- **候选指针（保守三形态）**：对每个 8 字节字 `w`：(1) `w-16` 是已分配块的起始（payload 指针）；(2) `w-24` 是已分配块的起始（String 数据指针 / 闭包 env）；(3) `w` 落在某区域 `[base, top)` 内且能定位到包含它的已分配块（`addr_of`/裸指针算术产生的块内偏移内部指针）。**对齐规则**：形态 (1)/(2) 只对 8 字节对齐的 `w` 检查；未对齐的 `w`（如 String 数据字节内部指针 `chunk+25`、payload 字节指针 `chunk+17`）跳过 (1)/(2) 直接进入形态 (3)，否则 `(w-delta-base)>>3` 向下取整会误命中相邻块起点、把 `chunk+1` 当块起始压栈（2026-12-26 修复；夹具 `arm64_gc_unaligned` / `x64_unaligned_ptr`）。命中则标记该块并压入标记栈。**保守性**：整数/字符串字节/旧栈槽中形似指针的值可能让垃圾被保留（只多不少，不会漏掉可达对象）；`raw_alloc` 用户块不在区域表内、绝不参与 GC。
- **清扫**：按区域顺序 `[chunk+8]` 步进：marked → 清 mark、计入 `live_bytes`；unmarked 且 block-start 位为 1 → 清位并放入空闲链；unmarked 且 block-start 位为 0（已在上轮释放、仍在空闲链）→ 跳过（空闲链节点唯一的不变式）。tag=1 块不处理。
- **启用条件**：仅当 `h_thread_count == 0`（所有 `spawn` worker 已退出）、未安装自定义 `#[global_allocator]`（`h_alloc_ready == 0`）、从未调用 `raw_alloc`（sticky 禁用）、非手写 `_start`（`h_stack_top != 0` 或等价检查）、且未进入 GC 重入时运行。任一条件不满足时 GC 不触发（线程存活期间分配照常增长，全部 join 后恢复回收）；`raw_alloc`/自定义分配器下永久禁用；GC 自身不调用 `h_rt_alloc`（标记栈/元数据用直接 mmap/VirtualAlloc）。
- **不变量**：不移动对象；不改变值语义与深克隆规则；`h_rt_realloc` 仍分配新块+拷贝（tag=1 块调用用户 `dealloc` 钩子；tag=0 旧块留待 GC 回收）；标记栈扩容失败时本轮不清扫并永久禁用 GC；线程栈（1 MiB mmap）、区域本身、GC 元数据不回收。
- **限制**：保守保留可能延迟垃圾回收（含字符串内形似指针的字节、死栈槽）；worker 存活期间不回收；外部 C 线程/异步 C 代码持有的 H 指针不受保护；不释放区域（峰值高水位保留）；>16 MiB 大块首次适配不切分可能产生内部碎片；手写 `_start` 的独立测试可安全禁用 GC。
- 设计与实测数据见 `docs/GC_DESIGN.md`（ARM64）与 `docs/GC_DESIGN_X64.md`（x86-64 Linux/Windows）；专项测试 `tests/gc/run_gc_arm64.py`、`tests/gc/run_gc_x64.py` 与 `tests/runtime_safety/run_safety_tests.py`。

---

## 12. 运行时与平台

- 目标平台：Linux ARM64（完整实现与测试平台）；Linux x86-64（阶段三 e 完成：Map、IO/时间/进程/环境 + JSON、线程/JoinHandle/Channel/TLS/panic 传播/`test` 模式、TCP/DNS/IPv6 网络、C/C++ FFI/动态 ELF64、`Box<T>`/递归类型、`dyn Trait` trait 对象、Int 范围/结构体/数组模式、`Iterator<T>` 协议、trait 关联类型/泛型 trait 方法、同步原语 Mutex/RwLock/Condvar/Once、系统编程切片 unsafe/裸指针/volatile/布局/repr/原子/Ordering/fence、系统钩子 panic_handler/global_allocator/raw_alloc、`Set<T>`、调用约定/`#[link_name]`；FFI 用 `--include`/`--ffi-abi`/`--link` 与 SysV ABI 含栈参数，见 docs/X64_BACKEND.md §16–§24；语料 199/200，仅 aapcs64 ABI 夹具为 x64 明确不支持；`tests/x64` 307 项；x64 运行验证在 ARM64+qemu 与 WSL2 真实内核完成、裸机 x86-64 待测）；x86-64 Windows（W0–W5 完成：PE64 生成、Win64 运行时 write/exit/alloc/entry、PE 元数据、args/stdin/env/文件/时间/exec、线程/TLS/Channel/JoinHandle/test 模式、Winsock2 TCP/DNS/IPv6、`extern "C"` FFI 动态加载 DLL/Win64 ABI、User32/GDI32/WinMM 图形音频后端与三示例无头 golden；支持 unsafe/裸指针/volatile/布局/repr；原子/同步原语/数组模式/`Set<T>`/系统钩子仍拒绝；真实 Windows 上 `tests/windows` 768 项 + `tests/x64` 173/173 可运行夹具 + games 51 通过；交互桌面人工验证 pending）。
- **唯一后端族：自研原生后端**（ARM64 完整，含 Int 范围/struct 模式、数组模式、`Set<T>` 集合、`Box<T>` 递归类型、`dyn Trait` trait 对象、关联类型/泛型 trait 方法、迭代器协议与游戏无头/音频库；x86-64 Linux 阶段三 e 完成：Map/IO/JSON、线程/Channel/TLS/test 模式、TCP/DNS/IPv6、FFI/动态 ELF、Box/dyn/范围/结构体模式、迭代器协议、关联类型/泛型 trait 方法，经 `--target=x86_64-linux` 选择；x86-64 Windows W0：PE64 生成，经 `--target=x86_64-windows` 选择）；编译器直接生成目标机器码与 ELF64 可执行文件，不调用 C/C++ 编译器、汇编器或链接器。无 `extern` 的程序为静态自包含 ELF（纯系统调用运行时，不依赖 libc/libm）；含 `extern` 声明（`extern "C"`/`"aapcs64"`/`"sysv"`，可带 `#[link_name]`）的程序为动态链接 ELF（ARM64 `/lib/ld-linux-aarch64.so.1`；x64 Linux `/lib64/ld-linux-x86-64.so.2` + C/C++ 库，eager binding）。
- 运行时由编译器发射的纯机器码模块实现（`write`/`mmap`/`exit_group`、clone/futex 线程与 Channel、`TPIDR_EL0`（ARM64）/FS base（x64）线程身份、文件、时钟、execve、socket、DNS 等 Linux 系统调用；x64 FFI 用动态 ELF 的 PLT/GOT + FS 桥接 glibc TCB；Windows 目标仅 Win64 运行时子集）。覆盖完整核心语言（含 trait 默认方法、递归类型/`Box<T>`、`dyn Trait` trait 对象与 vtable 动态分派）、并发（`spawn`/`JoinHandle`/无界与有界 `Channel`/`try_send`/`len`）、`Array<Bool>` 位打包（1 bit/元素）、JSON、文件/环境/时间/进程、TCP（IPv4、DNS 解析、IPv6 客户端、`localhost`）、数学、C/C++ FFI 与 `test` 模式。
- **C/C++ FFI**：`extern "C"` 标量/字符串声明，显式 ABI 字符串 `"aapcs64"`（仅 aarch64-linux，与 `"C"` 相同）与 `"sysv"`（仅 x86_64-linux，与 `"C"` 相同），以及 `extern` 声明上的 `#[link_name = "symbol"]` 符号映射（H 名 -> C 导入符号；`--include` 原型/`--ffi-abi`/内置 ABI 表/DSO 校验均按映射符号，未知符号诊断给出映射符号；见 §4.9）；`--include` 头文件可解析 C 原型并推断 ABI，`[ffi.abi]`/`--ffi-abi` 覆盖返回宽度，`--link` 支持标准库映射与用户 `.so`/路径；定位到的 DSO 解析 `.dynsym` 校验被调用符号，读取 SONAME 并生成 `DT_RUNPATH`。FFI 目前仅保证主线程；不运行 `__libc_start_main`/atexit/C++ 静态析构/stdio flush；`"win64"` 与跨 ABI 调用（如 `extern "sysv"` 在 aarch64-linux 或 `extern "aapcs64"` 在 x86_64-linux）明确拒绝，C `float`、结构体/枚举按值、回调、可变参数与数据符号不跨 FFI。
- **test 模式**：`hydrogen test`（原生 test 模式）为每个 `test` 块在 worker 线程运行，失败/panic 捕获为 `FAILED: msg` 后继续其余测试，输出与退出码符合规范。
- 无后台线程（除非用户 `spawn` 或 async 任务）、无 JIT；原生运行时带保守标记-清除 GC（§11.1）；非 FFI 产物不依赖 C/C++ 运行时或 libc/libm。async 任务由编译器 prelude 组合现有线程/Channel/`h_rt_thread_join_capture` 实现（每任务 2 线程、1 ms 轮询；未使用 async 不发射相关函数）。
- 系统编程切片（`unsafe` 块/函数、裸指针 `*const T`/`*mut T`、`addr_of`/`addr_of_mut`、`size_of`/`align_of`/`offset_of`、`#[repr(C)]`/`#[repr(packed)]`/`#[repr(align(N))]`、volatile 读写）在 ARM64、x86-64 Linux 与 x86-64 Windows 原生后端实现（ARM64 见 §14；x64 见 docs/X64_BACKEND.md §23；Windows W5 启用了 unsafe/裸指针/volatile/布局/repr）。原子类型 `AtomicBool`/`AtomicU8`/`AtomicU16`/`AtomicU32`/`AtomicU64`/`AtomicUsize`、`Ordering`、`fence`/`compiler_fence` 与同步原语（Mutex/RwLock/Condvar/Once）在 ARM64 与 x86-64 Linux 支持；x86-64 Windows 目标整体拒绝（`x64 backend: ... not supported by the x86_64-windows target yet`）。数组模式与 `Set<T>` 在 ARM64 与 x86-64 Linux 支持，x86-64 Windows 拒绝。
- 原生运行时堆由区域式分配器 + 空闲链表 + 保守标记-清除 GC 管理（§11.1）；`Box<T>` 单元、`Set<T>` 集合/元素数组、迭代器状态、`dyn Trait` 对象、`Channel` 节点、同步原语/原子单元等均由同一堆分配并在不可达后回收。线程栈（1 MiB mmap）与区域本身不回收；worker 存活期间 GC 不触发（全部 join 后恢复）；`raw_alloc` 或自定义 `#[global_allocator]` 下 GC 永久禁用；保守 GC 可能保留形似指针的垃圾；不释放区域（峰值 RSS 不回落）。Channel 支持无界与有界（容量 >0）；当前无 select/取消/任务超时/条件变量定时等待/锁 poisoning；FFI 仅主线程。
- 未支持/限制：FFI 的上述边界（含 C ABI >8 参数）；TLS；协议/标准库高级能力见第 13 节。H 函数/方法/闭包参数数量本身不受 8 个限制（前 8 个走寄存器，超出经调用者栈传递）。
- 实现限制（编译器稳定边界）：源码语法嵌套深度上限 256、语义递归深度上限 512、import 嵌套深度上限 256、泛型/helper 实例化总量上限 8192、实例化类型深度上限 32（递归多态递归在编译期报错）；超限给出带位置诊断而非崩溃。超长源码行与超长 token 的诊断消息做有界截断。

---

## 13. 未实现/计划中的特性

见 [ROADMAP.md](ROADMAP.md)。已实现：包管理/项目模式、格式化器、LSP（诊断/hover/definition/formatting/completion（成员/模式绑定/结构体字段/枚举变体/`Type::`/`Self::`）、嵌套 documentSymbol、跨导入文件顶层符号 rename 与作用域内局部 rename/prepareRename；数组模式 rest 绑定与 `Set<T>` 成员/`Set::new` 补全与 hover；46 项 LSP 检查，docs/LSP.md）、`if let`/`while let`（模式绑定条件与循环，解析期脱糖为 `match`/`loop`）、范围模式与结构体模式（ARM64 与 x86-64 Linux 后端且参与模式矩阵穷尽性检查；x64 见 docs/X64_BACKEND.md §24；Windows 明确拒绝）、数组模式（ARM64 与 x86-64 Linux 后端；固定长度/rest/嵌套/guard/or-pattern/`if let`/`while let`/泛型；rest 绑定为 `Array<T>` 深克隆快照；参与模式矩阵长度+元素穷尽性检查；x64 见 docs/X64_BACKEND.md §24；Windows 明确不支持诊断）、`Set<T>` 集合（ARM64 与 x86-64 Linux 后端；`Set { ... }`/`Set::new()`/`Set::new::<T>()`、`insert`/`remove`/`contains`/`len`/`is_empty`/`clear`/`values`/`iter`/`into_iter`、插入顺序确定、无序集合相等、`Set([...])` 格式化、深克隆值语义、泛型/结构体/枚举/数组/Map/Option 元素、`==`/`!=`、`len()` 与 `const` 支持；线性扫描、无哈希；x64 见 docs/X64_BACKEND.md §24；Windows 明确不支持诊断）、`Box<T>` 递归类型与堆间接（ARM64 与 x86-64 后端（Linux/Windows）；值语义、`Box::new`/`get`/`set`、结构相等、`Box(<payload>)` 格式化、`Box` 的 trait 实现）、`dyn Trait` trait 对象（ARM64 与 x86-64 后端（Linux/Windows）；vtable 动态分派、默认方法、值语义深克隆、动态相等/格式化、对象安全诊断、`Box<dyn Trait>`；LSP hover/definition 支持 dyn 类型与 dyn 方法调用）、关联类型与泛型 trait 方法（ARM64 后端；`type Item;`/`type Item: Show;` 关联类型声明、impl `type Item = ...;` 绑定、`Self::Item`/`T::Item`/`<T as Trait>::Item`/嵌套投影、具体基类型归一化与统一、默认方法、方法级泛型参数与推断/单态化、dyn 对象安全诊断、LSP hover/definition 支持；x64 明确不支持诊断）、迭代器协议（ARM64 后端；`Iterator<T>` 内建惰性状态机、`Array`/`String`/`Map`/`Range` 的 `iter()`/`into_iter()`、`map`/`filter`/`filter_map`/`take`/`skip`/`zip`/`enumerate`/`chain`/`rev` 适配器、`next`/`collect`/`count`/`any`/`all`/`find`/`fold`/`reduce`/`last`/`nth` 消费操作、`for x in it` 与快照值语义、`IterPair`/`Indexed` 内建结构体、LSP 方法 hover；x64 明确不支持诊断）、C/C++ FFI（头文件 ABI/DSO 校验）、原生后端完整核心语言/并发/JSON/时间/进程/TCP（含 DNS/IPv6 客户端）/数学与 test 模式、x86-64 Linux 后端（阶段三 e 完成：Map/IO/JSON、线程/Channel/TLS/test 模式、TCP/DNS/IPv6、FFI/动态 ELF64、Box/dyn/range/struct 模式、迭代器协议、关联类型/泛型 trait 方法全部接入；语料 172/172 金标一致）、同步原语 Mutex/RwLock/Condvar/Once（ARM64/x64；futex/原子原语、guard 句柄、with、Condvar 等待/通知、Once 初始化；Windows 明确不支持、系统编程 L0 切片（ARM64：`unsafe` 块/`unsafe fn`、裸指针 `*const T`/`*mut T`、`addr_of`/`addr_of_mut`、解引用/指针算术/空指针/整数↔指针转换、volatile 读写、`size_of`/`align_of`/`offset_of`、`#[repr(C)]`/`#[repr(packed)]`/`#[repr(align(N))]`、原子类型 `AtomicBool`/`AtomicU8`/`AtomicU16`/`AtomicU32`/`AtomicU64`/`AtomicUsize`、`Ordering` 常量与 `fence`/`compiler_fence`（load/store/swap/compare_exchange(-weak)/fetch_add/sub/and/or/xor；ARM64 无 LSE 的 LDR/LDAR/STLR/LDAXR/STLXR + DMB ISH 方案）；ARM64、x86-64 Linux 与 x86-64 Windows（Windows 于 W5 启用 unsafe/裸指针/volatile/布局/repr；原子/内存序在 Windows 仍拒绝）；见 §14）、系统编程 L0 钩子（ARM64 与 x86-64 Linux：`#[panic_handler]`、`#[global_allocator]`/`Allocator`、`raw_alloc`/`raw_free`；SPEC §14.7；x64 见 docs/X64_BACKEND.md §24；Windows 明确不支持）与 x86-64 Windows W0–W5（PE64 生成 + Win64 运行时 write/exit/alloc/entry + PE 元数据、args/stdin/env/文件/时间/exec、线程/TLS/Channel/JoinHandle/test 模式、Winsock2 TCP/DNS/IPv6、`extern "C"` FFI 动态加载 DLL/Win64 ABI、User32/GDI32/WinMM 图形音频后端 + 三示例无头 golden；真实 Windows 上 `tests/windows` 768 项 + `tests/x64` 173/173 可运行夹具 + games 51 通过；原子/同步原语/数组模式/Set/系统钩子仍拒绝；交互桌面人工验证 pending）、async/await 与最小结构化并发（`async fn`/`.await`/`Task<T>`/`block_on`/`join_all`/`select`/`cancel`/`timeout`，见 §8 与 §12；ARM64 与 x86-64 Linux 已测试，x86-64 Windows 目标可生成代码）。仍需后续版本：

- 类型系统/语言：泛型 trait 参数（`trait T<X>`）、关联类型默认值与 `where`/关联类型等式约束、`impl Trait`、`dyn Trait` 的 supertrait/向下转换、trait 关联函数与 mutating 接收者方法、运算符重载、用户自定义迭代器/`IntoIterator` trait 与更多适配器（`take_while`/`flat_map` 等）；宏、反射；async 完整生态（async 方法/trait 方法、async 块/闭包、无栈状态机/高性能 executor、异步 IO/TCP adapter、取消安全/多消费者任务结果、线程资源回收）。递归值类型只能在 `Box<T>` 处断开；`Box<T>` 的内建固有方法仅 `get`/`set`（无 `take`、无细粒度 `&mut` 借用/原地修改）。系统编程 §4.1 后续：有符号原子 `AtomicI*`/`AtomicPtr`、`Atomic*` 的 `wait`/`wake`/`fetch_min`/`fetch_max`/`get_mut`/`into_inner`、静态/常量原子初始化、内联汇编、naked 函数、`no_std` 风格 core、自定义分配器；调用约定的跨 ABI 调用与 `"win64"` ABI 别名（x86_64-windows 使用 `extern "C"` = Win64 ABI，已支持 W4 FFI）；x86-64 Windows 的原子/`Ordering`/`fence`、同步原语、数组模式、`Set<T>` 与系统钩子（`#[panic_handler]`/`#[global_allocator]`/`raw_alloc`/`raw_free`）实现；精确根（非保守 GC）/压缩 GC/区域回收/移动 GC。
- 原生后端：进一步性能优化（边界检查消除、Map 哈希、目标导向代码生成/内联/循环优化等，见 docs/PERF_PLAN.md）；完整位精确数学极端参数；线程内 FFI；更多 FFI 类型/数据符号/回调。同步原语后续：锁 poisoning、条件变量定时等待、锁公平性/写者优先、`RwLock` 升级/降级、`Mutex` 可重入或编译期借用检查（RAII 守卫）、x86-64/Windows 实现；当前无 Drop，守卫需显式 `unlock()` 或 `Mutex.with`。
- 工具链：LSP 字段/方法/变体重命名、代码操作、增量同步；x86-64 Linux/Windows 调试信息与变量/类型信息（ARM64 静态 ELF 已支持 `-g`/`--debug` 发射 DWARF v4 `.symtab`/`.debug_info`/`.debug_line` 与 gdb 行号/符号调试，无 `DW_AT_location`/类型信息；动态 FFI ELF 与 test 模式不发射；见 docs/DEBUG.md）；包注册表与发布；正则/TLS/加密/压缩/日期格式化标准库；Windows/macOS。
- 平台：x86-64 Linux 原生后端语言面完整（`tests/x64` 307 项；语料 200 = 199 匹配 / 1 不支持（aapcs64 ABI 夹具在 x64 上明确报 unsupported，不生成输出））；待真实 x86-64 裸机验证记录（WSL2 真实内核已验）；x86-64 Windows 为 W0–W5（PE64、args/stdin/env/文件/时间/exec、线程/TLS/Channel/JoinHandle/test 模式、Winsock2 TCP/DNS/IPv6、`extern "C"` FFI 动态加载 DLL、User32/GDI32/WinMM 图形音频后端与三示例无头 golden、unsafe/裸指针/volatile/布局/repr；原子/同步原语/数组模式/Set/系统钩子仍拒绝；真实 Windows 上 `tests/windows` 768 项 + `tests/x64` 173/173 可运行夹具 + games 51 通过；真实窗口/音频交互桌面人工验证 pending）。
- 自举。

---

## 14. 系统编程：`unsafe`、裸指针、volatile 与内存布局

H 提供"安全默认、显式底层"的系统编程能力（1.0_PLAN §4.1 的 L0 切片；ARM64、x86-64 Linux 原生后端实现；x86-64 Windows 于 W5 启用其中 unsafe/裸指针/volatile/布局/repr 子切片，原子/内存序仍拒绝）。safe 代码的规则完全不变；所有原始内存访问都必须写在显式 `unsafe` 边界内。本节覆盖 `unsafe`/裸指针/volatile/内存布局（§14.1–§14.4）与原子类型/内存序/屏障（§14.5；**安全操作，不需要 `unsafe`**）；§14.7 覆盖 `no_std` 风格系统钩子（`#[panic_handler]`、`#[global_allocator]` 自定义分配器与 `raw_alloc`/`raw_free`，**ARM64 与 x86-64 Linux**；x86-64 Windows 整体拒绝）；x64 的指令方案与差异见 docs/X64_BACKEND.md §23。

### 14.1 `unsafe` 块与 `unsafe fn`

```hydrogen
unsafe fn read(p: *const Int) -> Int {
    *p
}

fn main() {
    var x = 1
    let v = unsafe {
        let p: *mut Int = addr_of_mut(x)
        *p = *p + 1
        read(p)
    }
    println("{} {}", x, v)   // 2 2
}
```

- `unsafe { ... }` 是块表达式（值/类型规则与普通块相同），块内是 unsafe 上下文；可作为语句或任意表达式（`let v = unsafe { ... }`、`return unsafe { ... }` 等）。
- `unsafe fn name(...)`（顶层函数、`impl`/trait 方法均可）的函数体是 unsafe 上下文。
- 以下操作是 unsafe 操作，只允许在 unsafe 上下文（`unsafe` 块、`unsafe fn` 函数体，或其中定义的闭包/块）中出现，否则编译错误：
  - 裸指针解引用 `*p`（读）与解引用赋值 `*p = v`/`*p += v`（写）；
  - 裸指针算术 `p.add(n)`/`p.sub(n)`/`p.offset(n)`/`p.byte_add(n)`/`p.byte_sub(n)`；
  - 裸指针 `p.read()`/`p.write(v)`/`p.read_volatile()`/`p.write_volatile(v)`；
  - 调用 `unsafe fn` / unsafe 方法（`calling unsafe function 'f' is unsafe and requires an unsafe block or unsafe fn`）。
  - 调用 raw 内存内建 `raw_alloc`/`raw_free`（`calling unsafe function 'raw_alloc' is unsafe and requires an unsafe block or unsafe fn`；见 §14.7）。
- 安全代码中可以：声明/复制/传参/返回/存储裸指针，`addr_of`/`addr_of_mut` 取地址，整数↔指针/指针↔指针转换，`is_null()`，同类型指针的 `==`/`!=`。
- 诊断消息（稳定前缀）：`dereferencing a raw pointer is unsafe and requires an unsafe block or unsafe fn`、`pointer arithmetic on a raw pointer is unsafe and requires an unsafe block or unsafe fn`、`volatile read through a raw pointer is unsafe and requires an unsafe block or unsafe fn`、`reading through a raw pointer is unsafe ...`、`writing through a raw pointer is unsafe ...`、`calling unsafe function 'f' is unsafe ...`、`calling unsafe method 'm' is unsafe ...`。
- unsafe 上下文会传播进在 `unsafe` 块/`unsafe fn` 内定义的闭包（闭包体仍可做 unsafe 操作）；`unsafe` 是上下文关键字，`unsafe` 仍可作为标识符。

### 14.2 裸指针类型与操作

**类型**：`*const T`（只读）与 `*mut T`（可写），`T` 可为任意类型（基本类型、`String`、聚合、`Box`、`dyn Trait`、其他指针、泛型参数等）。可用于局部变量、参数/返回值、结构体/枚举字段、`Array`/`Map` 值、`Option`/`Result`、`Box`、闭包捕获、泛型实参与类型别名。

- 指针值是一个 8 字节地址（复制地址，不深克隆所指对象）；`*const T` 与 `*mut T` 是不同的类型，`*mut T` 在期望类型为 `*const T` 的位置可隐式转换（地址值原样复制），反向或跨 `T` 转换需要显式 `as`。
- `==`/`!=` 仅用于同类型裸指针，按地址比较；不支持 `< <= > >=` 排序、不能作为 `Map` 键、不能用 `str`/`println`/`format` 格式化（`value of type ... cannot be formatted`）。

**取地址**：

```hydrogen
var x = 1
let p: *mut Int = addr_of_mut(x)   // 指向 x 的 8 字节存储单元
let q: *const Int = addr_of(x)     // addr_of_mut 的结果也可隐式转 *const
let r: *const Int = 0 as *const Int // 空指针（地址 0）
```

- `addr_of(place)` 返回 `*const T`，`addr_of_mut(place)` 返回 `*mut T`；`place` 必须是变量（`addr_of_mut` 要求可变变量）、结构体字段、数组元素或裸指针解引用（`addr_of(*p)` 返回 `p` 的 `*const` 版本、`addr_of_mut(*p)` 要求 `p: *mut T`）。创建指针本身是安全操作。
- 不能对字面量/运算结果（`addr_of(1 + 2)` 报 `addr_of requires a place expression ...`）、字符串元素、`Array<Bool>` 元素（位打包无字节地址）或被闭包按值捕获的变量取地址。
- 指针的"值单元"布局：`Bool` 占 1 字节、`Unit` 占 0 字节、其余类型占 8 字节（`Int`/`Float`/`String`/指针/聚合句柄等）；`*const Bool` 的读写使用 `ldrb`/`strb`，其余使用 8 字节 `ldr`/`str`。H 的局部变量与数组元素仍是 8 字节槽（`Unit` 数组元素槽 8 字节；`Bool` 数组按位打包，元素不可取地址）。

**解引用与写入**：

```hydrogen
unsafe {
    let v = *q            // 读 T（对聚合类型按值克隆）
    *p = 42               // 写 T（要求 *mut T）
    *p += 1
    let w = p.read()      // 等价于 *p（显式方法形式）
    p.write(7)            // 等价于 *p = 7
}
```

- `*p` 的类型是 `T`；读聚合类型（结构体/枚举/数组/Map/Box/dyn/迭代器等）返回独立的值语义副本。对 `*p` 赋任意可赋值类型 `T` 的值（借用值按值语义克隆/移动）；`*p = v` 与 `*p += v` 等复合赋值可用（`T` 的复合赋值规则同普通变量）。
- 通过 `*const T` 写入是编译错误：`cannot assign through a '*const' pointer; use a '*mut' pointer`（`(*p).field = ...` 同）；`p.write(v)`/`p.write_volatile(v)` 也只允许 `*mut T`（`cannot write through a '*const' pointer; use a '*mut' pointer`）。
- 指针方法（`MethodKind::Builtin`）：
  - `p.is_null() -> Bool`：地址是否为 0（安全，任意指针）。
  - `p.add(n) -> *T`、`p.sub(n) -> *T`、`p.offset(n) -> *T`：按 `n * size_of::<T>()` 字节移动（`offset` 接受有符号 `n`；`add`/`sub` 的 `n` 也按二进制补码参与乘法；`T` 为 `Unit` 时 no-op）；需要 unsafe。
  - `p.byte_add(n)`/`p.byte_sub(n) -> *T`：按 `n` 字节移动；需要 unsafe。
  - `p.read() -> T`（`*const`/`*mut` 均可）、`p.write(v)`（仅 `*mut`）：非 volatile 读写；需要 unsafe。
  - `p.read_volatile() -> T`、`p.write_volatile(v)`（仅 `*mut`）：volatile 读写；需要 unsafe。
  - 其他方法名报 `no method '...' on raw pointer type '...'`；在非指针类型上调用这些方法按普通"无此方法"报错（如 `no method 'add' on type 'Int'`）。

**转换**：

```hydrogen
let p: *mut Int = addr_of_mut(x)
let addr: Int = p as Int
let back: *mut Int = addr as *mut Int
let bytes: *mut Bool = back as *mut Bool
let raw: *const Int = p            // 隐式 *mut -> *const
```

- `expr as Type` 仅支持：`Int` ↔ `*const T`/`*mut T`（`0 as *const T` 得到空指针）、裸指针 ↔ 裸指针（任意 `T`/可变性）、`Int` ↔ `Int`。其他组合报 `cannot cast 'A' to 'B' (supported casts: ...)`。没有隐式数值转换、没有指针↔`Float`/`Bool`/`String` 转换。
- `p as Int` 得到地址位模式；`(p as Int) as *mut T` 得到同一地址（与 `p == back` 为 `true`）；负整数转指针同样按位保留。

**空指针与未定义行为（契约）**：

- 对空指针解引用/读写、对无效/悬垂/未对齐（除布局允许的 1 字节 `Bool`、packed 字段非对齐访问外）地址解引用、越界指针算术、通过指针读取未初始化内存、同时创建冲突的 `*mut` 别名都是**未定义行为**；编译器不插入运行时空指针/对齐/边界检查（`null` 解引用可能崩溃或读到任意值）。`read`/`write` 不检查地址有效性。
- 不跟踪生命周期/借用：编译器不阻止悬垂指针、释放后使用或别名冲突；这些属于调用者契约。`addr_of_mut` 只做可变性检查（要求可变变量/可变字段根），不是借用检查。
- 指针与 `addr_of` 的结果指向真实内存：`repr(C)`/`repr(packed)` 结构体对象按 §14.4 的字节偏移实际分配和访问字段，因此 `addr_of_mut(s.field)` 得到的地址与 `offset_of::<S>("field")` 一致；对结构体局部变量 `addr_of(s)` 得到的是保存结构体句柄的 8 字节槽地址（不是字段区），要访问字段请用 `addr_of(s.field)`。数组元素的 `addr_of(arr[i])` 指向该元素 8 字节槽（`Array<Bool>` 不可取地址）。

### 14.3 volatile 读写

```hydrogen
var reg = 0
unsafe {
    let p: *mut Int = addr_of_mut(reg)
    p.write_volatile(0x1234)
    let a = p.read_volatile()
    p.write_volatile(a + 1)
}
```

- `p.read_volatile() -> T` 与 `p.write_volatile(v)` 生成实际的内存访问指令：每个 `read_volatile` 恰好发射一次 `ldr`/`ldrb`，每个 `write_volatile` 恰好发射一次 `str`/`strb`（`Float` 用 8 字节 `ldr/str` 搬位模式；`Bool` 用 1 字节；`Unit` 为空操作；聚合类型 `read_volatile` 返回克隆、`write_volatile` 存储克隆/移动的句柄）。native 后端不做死代码消除/重排/缓存，因此编译器不会删除或合并 volatile 访问。
- 仅保证"不省略、不重排的可见读写"；**不**附带硬件内存屏障/原子性/缓存属性（MMIO 的 device-memory 属性、DMA 顺序、多核可见性需后续原子/屏障能力，见 §13）。需要与设备寄存器交互时，请让每个 volatile 访问恰好一次。
- 与普通 `read`/`write`/解引用一样要求 unsafe 上下文；`write_volatile` 只允许 `*mut T`。

### 14.4 内存布局：`repr` 与 `size_of`/`align_of`/`offset_of`

```hydrogen
#[repr(C)]
struct Header { kind: Int, flags: Bool, size: Int }

#[repr(packed)]
struct Packed { flag: Bool, value: Int, tag: Bool }

#[repr(C, align(16))]
struct Aligned { x: Int }

fn main() {
    println("{} {} {}", size_of::<Header>(), align_of::<Header>(), offset_of::<Header>("size"))  // 24 8 16
    println("{} {} {}", size_of::<Packed>(), align_of::<Packed>(), offset_of::<Packed>("value")) // 10 1 1
    println("{} {}", size_of::<Aligned>(), align_of::<Aligned>())                              // 16 16
}
```

**属性语法**：`#[repr(...)]` 写在 `struct`（或 `enum`，但枚举被拒绝）声明前；支持 `C`、`packed`、`align(N)`，逗号分隔可组合 `#[repr(C, align(16))]`。`align(N)` 的 `N` 必须是 1..4096 的正的 2 的幂（否则 `repr(align(N)) requires a positive power-of-two alignment ...`）；`#[repr(C, packed)]` 报 `conflicting representation hints: 'C' and 'packed'`；`#[repr(packed, align(N))]` 同样冲突；`#[repr(packed(N))]` 报 `repr(packed(N)) is not supported; use 'repr(packed)'`；未知 hint 报 `unknown repr hint '...'`；属性只能出现在 `struct`/`enum` 前（`attributes are only supported on struct and enum declarations`）。枚举上的任何 `repr` 报 `repr attributes are only supported on structs (not enums)`。

**布局模型**：查询结果是编译期 `Int` 常量（不生成运行时计算），描述 H 值的逻辑存储布局（同时是 `repr(C)`/`repr(packed)` 结构体的实际运行时内存布局）：

| 类型 | `size_of` | `align_of` | 说明 |
|---|---|---|---|
| `Int` / `Float` | 8 | 8 | 值单元 8 字节 |
| `Bool` | 1 | 1 | 单字节 0/1 |
| `Unit` | 0 | 1 | 零大小 |
| `String`/`Array<T>`/`Map<K,V>`/`Box<T>`/`dyn Trait`/`Iterator<T>`/`Channel<T>`/`JoinHandle`/`Json`/同步原语/函数值/任意裸指针 | 8 | 8 | 堆句柄或地址 |
| 枚举（含 `Option`/`Result`） | 8 | 8 | 枚举值是堆句柄（payload 布局不影响 `size_of`） |
| 结构体 | 见下 | 见下 | 由 `repr` 决定 |

- **默认布局（无 `repr`）保持不变**：字段 i 位于字节偏移 `i*8`（每个字段一个 8 字节值槽）；`size_of = n*8`、`align_of = 8`（空结构体 `0/1`）。已有程序的行为/内存布局/金标完全不变。
- **`#[repr(C)]`**：字段按声明顺序做 C 风格布局——`Bool` 字段占 1 字节、对齐 1，`Unit` 字段占 0 字节、对齐 1，其余字段（含嵌套结构体/枚举/字符串/指针等值句柄）占 8 字节、对齐 8；每个字段前按该字段对齐向上取整插入填充；结构体对齐 = 最大字段对齐（至少 1）；结构体大小按该对齐向上取整。例：`{ flag: Bool, value: Int, tag: Bool }` → 偏移 0/8/16，`size 24 align 8`。
- **`#[repr(packed)]`**：结构体对齐 1，字段不做对齐填充，按各自存储大小（`Bool` 1、`Unit` 0、其余 8）紧挨排列，结构体大小 = 各字段大小之和。例：`{ flag: Bool, value: Int, tag: Bool }` → 偏移 0/1/9，`size 10 align 1`。packed 字段可能非对齐：运行时字段访问使用按字节计算的地址 + 普通 `ldr`/`str`/`ldrb`/`strb`（AArch64 普通内存支持非对齐访问；`Bool` 始终单字节）。
- **`#[repr(align(N))]`**：把结构体对齐提升为 `max(布局对齐, N)`，并据此向上取整结构体大小（可与 `C` 组合；不能与 `packed` 组合）。无 `C`/`packed` 时字段槽位不变，只提升对齐/大小。
- **泛型结构体**：布局查询按具体实参实例化后计算（如 `size_of::<Pair<Bool>>()` 走 `repr(C)` 的 `Bool` 规则得 2；`size_of::<Slot<Int>>()` 默认布局得 16）。布局查询要求类型在编译期完全具体：含未实例化类型参数/类型变量/关联类型投影/`Never` 时报 `cannot compute size_of of type 'T' at compile time (type must be concrete and sized)`（`align_of` 类似；`offset_of` 同样拒绝并报 `cannot compute offset_of ...`）。
- **运行时一致性**：`repr(C)`/`repr(packed)` 结构体对象按其布局大小分配、字段按布局偏移/宽度读写（`Bool` 1 字节，其余 8 字节），因此 `addr_of_mut(s.field)` 得到的地址与 `offset_of::<S>("field")` 完全一致；`offset_of` 对默认布局返回 `i*8`。`clone`/`==`/`str`/模式匹配/字段读写全部走同一布局。`size_of::<Struct>()` 是结构体对象布局大小（不是保存其句柄的 8 字节槽）；`*mut Struct` 解引用读取的是 8 字节句柄值单元，指针算术按 `size_of::<Struct>()` 缩放（对结构体对象指针通常直接使用 `addr_of_mut(s.field)`、`byte_add(offset_of::<S>(...))` 或字段指针）。

**布局查询内建**：

```hydrogen
size_of::<T>()              // T 的字节大小；T 为具体类型
align_of::<T>()             // T 的对齐；T 为具体类型
offset_of::<T>("field")     // 结构体 T 的字段 field 的字节偏移；字段名必须是字符串字面量
```

- 语法使用 turbofish `::<T>()`（目前显式类型实参只允许这三个内建；用于用户函数报 `explicit type arguments are only supported for size_of, align_of, and offset_of (got 'f')`）。类型实参可含泛型实参、指针、嵌套结构体（如 `offset_of::<Pair<Int>>("right")`、`size_of::<*const Int>()`）。
- `offset_of` 要求 `T` 是结构体（否则 `offset_of requires a struct type, found 'Int'`）、参数是字符串字面量（否则 `offset_of requires a field name string literal`）、字段存在（`struct 'Point' has no field 'z'`）。
- 三个内建结果都是编译期常量（可用于 `const` 初始化、数组长度表达式等普通 `Int` 表达式位置），不是函数值。
- 未支持：`repr` 于枚举、`repr(packed(N))`、位域/位操作内建、自定义对齐字段（`align` 只作用于整个结构体）、`offset_of` 嵌套路径（如 `"a.b"`）、布局查询的运行时类型参数。结构体/枚举字段布局在泛型替换后确定；`size_of::<dyn Trait>()` 返回 8（句柄），不查询具体负载。

### 14.5 原子类型、内存序与屏障（ARM64 与 x86-64 Linux；x86-64 Windows 拒绝）

**原子类型**（内建 prelude 类型，固定宽度、非泛型；安全操作，不需要 `unsafe`）：

| 类型 | 访问宽度 | 值类型 | 加载/截断语义 |
|---|---|---|---|
| `AtomicBool` | 1 字节 | `Bool` | 单元保存 0/1；只有 `load`/`store`/`swap`/`compare_exchange`/`compare_exchange_weak` |
| `AtomicU8` | 1 字节 | `Int` | 加载零扩展（0..255）；值参数截断到低 8 位 |
| `AtomicU16` | 2 字节 | `Int` | 加载零扩展（0..65535）；截断到低 16 位 |
| `AtomicU32` | 4 字节 | `Int` | 加载零扩展（0..4294967295）；截断到低 32 位 |
| `AtomicU64` | 8 字节 | `Int` | 完整 64 位位模式（高位为 1 时作为 `Int` 读回负数） |
| `AtomicUsize` | 8 字节 | `Int` | 与 `AtomicU64` 相同（64 位地址宽度） |
| `Ordering` | 8 字节（`Int` 表示） | 仅 5 个常量 | `Ordering::Relaxed`/`Acquire`/`Release`/`AcqRel`/`SeqCst` |

- 原子值是**共享堆句柄**（与 `Mutex`/`Channel` 相同）：`AtomicU32::new(v)` 在运行时堆上分配一个 8 字节、8 字节对齐的单元并写入初始值（截断到类型宽度）；该单元不可达后可被 GC 回收（见 §11.1）；复制句柄（`let b = a`、赋值、传参、返回、闭包捕获、放入 `Array`/`Map`/`Option`/`Box`/结构体/`Mutex` 负载/`dyn` 等）只复制指向同一单元的指针，不深克隆计数、不分配新单元。因此多线程/多副本共享同一个原子变量。`Atomic*` 与 `Ordering` 的 `size_of`/`align_of` 均为 8/8；`Atomic*` 是堆句柄（不参与按值包含关系）。`Atomic*`/`Ordering` 是保留类型名（用户声明同名 struct/enum/alias/类型参数报错 `type name 'AtomicU32' is reserved` / `type parameter name 'Ordering' is reserved`）。
- 原子句柄不能格式化（`println("{}", a)` 报 `value of type AtomicU32 cannot be formatted`）、不能 `==`/`!=`（`operator '==' is not defined for AtomicU32 and AtomicU32`）、不能比较/排序、不能作 `Map` 键（`map key type must be Int, Float, Bool, or String (got AtomicU32)`）、不能作为 trait 实现目标（`cannot implement traits for builtin type 'AtomicU32'`）、不能声明固有 `impl`（`inherent impl target must be a struct or enum type`），与 `Mutex`/`Channel` 等句柄一致。
- `Ordering` 是不透明标量类型：只有 5 个关联常量（`Ordering::Relaxed` 等），没有隐式 `Int` 转换（`a.load(1)` 报 `type mismatch: expected Ordering, found Int`）；未知常量报 `type 'Ordering' has no associated constant 'Fast' (expected Relaxed, Acquire, Release, AcqRel, or SeqCst)`；把常量当函数调用报 `Ordering::Relaxed is a constant, not a function`。`Ordering` 值可存入变量/常量/结构体字段/函数参数与返回值（运行时表示是 0..4 的 `Int`：Relaxed=0、Acquire=1、Release=2、AcqRel=3、SeqCst=4）；目前不能格式化/比较/算术/转成 `Int`。
- 构造：`AtomicU32::new(v)`（`v: Int`）与 `AtomicBool::new(b)`（`b: Bool`；`AtomicBool::new(1)` 是 `type mismatch: expected Bool, found Int`）。`Atomic*::new` 必须被调用（作为函数值报 `static method 'AtomicU32::new' must be called`）；参数个数/类型错误给出 `AtomicU32::new expects 1 argument, got N` / `type mismatch: expected Int, found String`；`AtomicU32::load` 等非静态方法报 `type 'AtomicU32' has no static method 'load'`。
- **值截断/零扩展**：所有值参数（`new`/`store`/`swap`/`compare_exchange(_weak)` 的 `current` 与 `new`/`fetch_*` 的操作数）都按位**截断**到原子类型的宽度（`AtomicU8::new(300)` 得到 44，`AtomicU16::new(70000)` 得到 4464，`AtomicU32::new(4294967296 + 5)` 得到 5，`AtomicU8::new(-1)` 得到 255）；加载把宽度内的位模式**零扩展**为 `Int`（`AtomicU8` 读到 0..255；`AtomicU64` 读到完整 64 位位模式）。`compare_exchange` 的 `current` 同样先截断再与当前值比较（`AtomicU8` 上 `compare_exchange(261, ...)` 比较的是 261 & 0xFF == 5），失败返回的 `Err` 是零扩展后的实际值。`AtomicBool` 的值只能是 `Bool`（`true`/`false` 存为 1/0）。

**方法**（除 `store` 返回 `Unit` 外均返回旧值/结果；方法调用不需要 `unsafe`）：

| 方法 | 签名（`T` 为值类型：`Bool` 或 `Int`） | 语义 |
|---|---|---|
| `load(order)` | `(Ordering) -> T` | 读取当前值（零扩展） |
| `store(v, order)` | `(T, Ordering) -> Unit` | 写入 `v`（截断到宽度） |
| `swap(v, order)` | `(T, Ordering) -> T` | 原子写入 `v` 并返回旧值 |
| `compare_exchange(cur, new, success, failure)` | `(T, T, Ordering, Ordering) -> Result<T, T>` | 当前值等于 `cur`（截断后）时写入 `new`（截断）并返回 `Result::Ok(旧值)`；否则不写入并返回 `Result::Err(实际值)`（零扩展） |
| `compare_exchange_weak(cur, new, success, failure)` | 同上 | 契约同上；实现内部在独占存储失败时重试，总是给出确定结果（等价于强版本），保留弱版本名字以兼容 Rust 风格代码 |
| `fetch_add(v, order)` / `fetch_sub(v, order)` | `(Int, Ordering) -> Int` | 原子加/减并返回旧值；按宽度回绕（模 2^宽度；`fetch_sub` 下溢回绕；`AtomicU64`/`Usize` 模 2^64） |
| `fetch_and(v, order)` / `fetch_or(v, order)` / `fetch_xor(v, order)` | `(Int, Ordering) -> Int` | 原子位运算并返回旧值（操作数/新值按宽度截断） |

- `AtomicBool` 只支持 `load`/`store`/`swap`/`compare_exchange`/`compare_exchange_weak`；`fetch_add`/`fetch_sub`/`fetch_and`/`fetch_or`/`fetch_xor` 报 `AtomicBool has no method 'fetch_add'`。未知方法报 `<类型> has no method '...'`（如 `AtomicU32 has no method 'fetch_min'`）。`compare_exchange(_weak)` 的 `current` 参数是值（不是可变引用），失败时通过 `Result::Err` 返回实际值；CAS 循环由用户显式写 `while` + `match`。原子操作本身不会 panic（除动态序参数校验失败，见下）。
- 方法也可在任意表达式上调用（如 `AtomicU32::new(1).load(Ordering::Relaxed)`、`arr[0].fetch_add(1, Ordering::Relaxed)`、结构体字段/泛型参数中的句柄）；原子句柄可作泛型实参、结构体/枚举字段、`Array`/`Map` 值、`Option`/`Result`/`Box` 负载与闭包捕获（共享单元不变）。

**内存序校验**（五个常量按 Rust 规则）：

| 上下文 | 允许的 `Ordering` | 非法时的编译错误（直写常量实参） |
|---|---|---|
| `load` | `Relaxed`、`Acquire`、`SeqCst` | `invalid ordering for atomic load: 'Release' (load allows Relaxed, Acquire, or SeqCst)`（`AcqRel` 同） |
| `store` | `Relaxed`、`Release`、`SeqCst` | `invalid ordering for atomic store: 'Acquire' (store allows Relaxed, Release, or SeqCst)`（`AcqRel` 同） |
| `swap` / `fetch_*` | 任意五者 | — |
| `compare_exchange(_weak)` 的 `success` | 任意五者 | — |
| `compare_exchange(_weak)` 的 `failure` | `Relaxed`、`Acquire`、`SeqCst` | `invalid ordering for compare_exchange failure: 'Release' (failure must be Relaxed, Acquire, or SeqCst)`（`AcqRel` 同） |
| `compare_exchange(_weak)` 的 `failure` 相对 `success` | `failure=Relaxed` 总是允许；`failure=Acquire` 要求 `success ∈ {Acquire, Release, AcqRel, SeqCst}`；`failure=SeqCst` 要求 `success=SeqCst` | `failure ordering 'SeqCst' cannot be stronger than success ordering 'Acquire'` |

- 实参是直接写出的 `Ordering::X` 常量时在**编译期**诊断（`hydrogen check` 即报错，不生成代码）。实参是变量/常量（如 `let o: Ordering = Ordering::Release; a.load(o)` 或 `const O: Ordering = Ordering::SeqCst`）时在**运行时**校验：非法用途/组合触发 panic，消息（稳定，`panic: ` 前缀由运行时添加）：`invalid ordering for atomic load (load allows Relaxed, Acquire, or SeqCst)`、`invalid ordering for atomic store (store allows Relaxed, Release, or SeqCst)`、`invalid failure ordering for compare_exchange (failure must be Relaxed, Acquire, or SeqCst)`、`failure ordering cannot be stronger than success ordering`、`invalid memory ordering value`（`Ordering` 只能取五个常量之一，最后一条仅防御非法内部值）。运行时的 `load`/`store`/RMW/CAS 动态序路径按序值分支到与常量序相同的指令序列（见下）。
- `fence(order)` 与 `compiler_fence(order)`（内建函数，参数必须为 `Ordering`，返回 `Unit`；`fence(1)` 报 `type mismatch: expected Ordering, found Int`）：`fence` 是**硬件内存屏障**：`Relaxed` 不发射指令，`Acquire` 发射 `dmb ishld`，`Release` 发射 `dmb ishst`，`AcqRel`/`SeqCst` 发射 `dmb ish`（动态序参数在运行时分支选择上述路径）；`compiler_fence` 是**编译器屏障**，五种序均合法，不发射机器指令（H 原生后端按源码顺序发射所有内存访问、不做跨语句重排/死存储消除，因此无需编译器指令；动态序参数仍被求值）；`fence`/`compiler_fence` 是保留内建名，不能重定义或作为函数值。

**ARM64 代码生成方案**（不使用 LSE/ARMv8.1 原子指令；所有 `Atomic*` 单元 8 字节对齐、由 `h_rt_alloc` 16 字节对齐分配）：

| 操作 / 序 | Relaxed | Acquire | Release | AcqRel | SeqCst |
|---|---|---|---|---|---|
| `load` | `ldr`/`ldrh`/`ldrb` | `ldar`/`ldarh`/`ldarb` | — | — | `ldar*`，随后 `dmb ish` |
| `store` | `str`/`strh`/`strb` | — | `stlr`/`stlrh`/`stlrb` | — | `stlr*`，随后 `dmb ish` |
| `swap`/`fetch_*` | `ldxr*`+`stxr*` 循环 | `ldaxr*`+`stxr*` 循环 | `ldxr*`+`stlxr*` 循环 | `ldaxr*`+`stlxr*` 循环 | `dmb ish`；`ldaxr*`+`stlxr*` 循环；`dmb ish` |
| `compare_exchange*` | 载入部分按 success/failure 是否需要 acquire 选 `ldxr*` 或 `ldaxr*`；存储部分按 success 是否需要 release 选 `stxr*` 或 `stlxr*`；不匹配路径 `clrex` | 同左 | 同左 | 同左 | 入口前、成功存储后、失败载入后各 `dmb ish` |

  - 宽度：`AtomicBool`/`AtomicU8` 用 `ldrb`/`strb`/`ldarb`/`stlrb`/`ldxrb`/`stxrb`/`ldaxrb`/`stlxrb`；`AtomicU16` 用 `ldrh`/`strh`/`ldarh`/`stlrh`/`ldxrh`/`stxrh`/`ldaxrh`/`stlxrh`；`AtomicU32` 用 `ldr w`/`str w`/`ldar w`/`stlr w`/`ldxr w`/`stxr w`/`ldaxr w`/`stlxr w`；`AtomicU64`/`AtomicUsize` 用 64 位形式。`Atomic*::new` 用普通窄存储（`strb`/`strh`/`str w`/`str`）写入初始值；`load` 的窄加载天然零扩展（`ldrb`/`ldrh`/`ldr w` 写 32/64 位寄存器并清零高位）。
  - RMW（`swap`/`fetch_*`）循环使用独占监视器（`ldxr*`/`stxr*` 或 `ldaxr*`/`stlxr*`）：`ldxr*`/`ldaxr*` 读旧值，寄存器内计算新值（`add`/`sub`/`and`/`or`/`eor` 或直接使用新值），`stxr*`/`stlxr*` 写回；状态寄存器 `Ws != 0` 表示独占存储失败（被其它核抢占），此时重试整个循环；成功时返回旧值。`stxr`/`stlxr` 的状态只写低 32 位（`W` 寄存器），`cbnz` 测试完整 64 位寄存器是安全的（写入 `W` 会清零高位）。
  - `compare_exchange(_weak)`：先载入当前值（独占），与截断后的 `current` 比较；相等则尝试独占存储 `new`（截断由窄存储完成），`stxr*`/`stlxr*` 失败时重试整个循环；成功返回 `Result::Ok(旧值)`；不相等时执行 `clrex` 清除本地独占监视器，返回 `Result::Err(实际值)`。SeqCst 在循环入口前、成功存储后、失败载入后各加 `dmb ish`。`current` 在比较前按宽度掩码（宽度 1/2/4 用 `and` 掩码，`AtomicBool`/64 位无需掩码）。
  - 动态序值路径：`load`/`store` 在运行时判序（`load` 允许值 0/1/4，`store` 允许 0/2/4；非法则 `h_rt_panic`），`order == 0` 走普通 `ldr*/str*`，否则 `ldar*`/`stlr*`，`order == 4` 追加 `dmb ish`；RMW 使用 `ldaxr*`+`stlxr*` 循环并在 `order == 4` 时前后加 `dmb ish`（acquire+release 强于 Relaxed/Acquire/Release，正确）；`compare_exchange` 在运行时校验两个序值及组合（非法 panic）后使用 acquire+release 独占对，并根据 `success == 4 || failure == 4` 条件加 `dmb ish`。
  - 正确性说明：ARMv8 的 `ldar`/`stlr`/`ldaxr`/`stlxr` 本身是 RCsc（对 C++11/SC 足够），本方案在此之上对 SeqCst **额外**加 `dmb ish` 全屏障（SeqCst load = `ldar`+`dmb ish`、SeqCst store = `stlr`+`dmb ish`、SeqCst RMW/CAS = 循环前后 `dmb ish`）。这比必要更保守但正确、实现简单；不假设 LSE/ARMv8.1 原子指令，也不依赖 RCpc 的 `ldapr`。Acquire/Release 的普通 load/store 使用 `ldar`/`stlr`（不带屏障）；AcqRel 的 RMW 使用 `ldaxr`/`stlxr`（不带屏障）。
- **内存模型契约**：原子操作之间、原子操作与 `fence` 之间提供上表所述的 ARMv8 内存序；普通（非原子）内存访问通过 `spawn`/`join`/`Channel`/`Mutex`/`RwLock`/`Condvar`/`Once`，或 acquire/release 原子对 + `fence` 建立 happens-before（如生产者 `payload.store(Relaxed); flag.store(true, Release)`，消费者 `while !flag.load(Acquire) {}` 后读 `payload`；或 Relaxed 访问 + `fence(Release)`/`fence(Acquire)`）。H 不提供数据竞争检测、引用/别名检查或按位置顺序证明；对同一内存位置混用原子与非原子访问、对同一原子变量使用不匹配的序/宽度，属于用户错误（与 Rust/C++ 相同）。SeqCst 采用上述保守 DMB 方案，在 ARMv8 上提供 SC 语义（未做形式化模型验证）。
- **测试覆盖**：`tests/run/systems_atomic_counter.hydro`（多线程 `fetch_add`/`fetch_sub` 计数与回绕）、`systems_atomic_cas.hydro`（CAS 循环/成功失败 `Result` 值/弱版本/自旋锁）、`systems_atomic_widths.hydro`（全部类型 + `AtomicBool` 的 load/store/swap/截断/回绕）、`systems_atomic_fence_order.hydro`（`fence`/`compiler_fence`、Acquire/Release 消息传递、多等待者自旋、SeqCst RMW）、`systems_atomic_handles.hydro`（共享句柄复制、泛型/结构体字段/数组/Map/Box/Option/Mutex 负载、递归类型中的句柄）；`tests/compile_fail/atomic_*.hydro` 覆盖非法序值、load/store/failure 序限制、失败序强于成功序、构造参数类型、序参数类型、未知方法、`AtomicBool` 不支持 `fetch_*`、格式化禁止、`const` 原子初始化拒绝；`tests/fmt/messy.*` 覆盖原子/序/屏障语法格式化。

**限制（原子与屏障）**：

- ARM64 与 x86-64 Linux 原生后端支持；x86-64 Windows 目标在生成代码前整体拒绝：`x64 backend: atomic types/memory ordering are not supported by the x86_64-windows target yet`，不产生输出。检查覆盖声明（函数签名/字段/枚举负载/常量/类型别名/测试块）与函数体（构造、方法调用、`Ordering::*`、`fence`/`compiler_fence`；只要程序任何位置提到原子/序类型即拒绝）。
- 无 `AtomicPtr`；无有符号原子（`AtomicI8`/`AtomicI16`/`AtomicI32`/`AtomicI64`/`AtomicIsize`）；无 128 位原子；无 `fetch_min`/`fetch_max`/`fetch_nand`/`fetch_update`；无 `wait`/`wake`（阻塞等待用 `Mutex`/`Condvar` 或自旋）；无 `get_mut`/`into_inner`/`as_ptr`/`from_ptr`；无静态/常量原子初始化：`const` 项的类型不能是/包含 `Atomic*`（报 `constant 'COUNTER' cannot have a type containing an atomic (create Atomic* values at runtime with Atomic*::new; const Ordering values are allowed)`；`Atomic*::new` 只能在运行时调用；`const O: Ordering = Ordering::Relaxed` 可用）；无 `Default`/`Clone`/`Drop`/格式化/相等/排序/`Map` 键/trait 实现；无 LSE 或 ARMv8.1 原子优化（不使用 `ldadd`/`cas`/`ldapr`）；无按位置的 SC 证明或形式化内存模型验证（方案如上，保守但正确）。
- `Ordering` 值不能在 H 中比较/格式化/打印/算术/转成 `Int`（只能作为原子方法、`fence`/`compiler_fence` 的参数传递或存入变量/字段/常量）；`fence`/`compiler_fence` 只能以 `Ordering` 为参数，不能作为函数值。
- 性能/资源：RMW 为独占监视器重试循环（高竞争时自旋，无退避/`yield`）；SeqCst 的额外 `dmb ish` 比 ARMv8 最小方案保守；每个 `Atomic*::new` 分配 8 字节（运行时堆，复用块由分配器清零，见 §11.1）；原子单元可达期间不被移动/回收。
- LSP hover 本切片未添加 `Atomic*`/`Ordering`/`fence`/`compiler_fence` 条目（`hydrogen check` 的诊断、`fmt` 格式化与运行/编译行为均已支持）。

### 14.6 限制与后端说明（系统编程切片）

- 在 ARM64、x86-64 Linux 与 x86-64 Windows 原生后端实现（Windows 于 W5 启用，与 x64 Linux 共用同一代码路径；见 docs/X64_BACKEND.md §23 与 docs/WINDOWS_BACKEND.md §14）；同步原语与原子在 Windows 仍清晰拒绝（`x64 backend: ... are not supported by the x86_64-windows target yet`）；数组模式/`Set<T>` 在 x86-64 Linux 已支持（x86-64 Windows 仍拒绝）。
- 不跟踪生命周期/别名/有效性；无运行时空指针/对齐/边界检查（§14.2 契约；`addr_of` 之后的 `read`/`write` 不做检查）。
- 无 `Drop`/RAII、无引用借用检查、无 `&T`/`&mut T`；`unsafe` 上下文传播进闭包（不是逐闭包的独立检查）。
- 原子类型/内存序/屏障（`fence`/`compiler_fence`）见 §14.5（ARM64 与 x86-64 Linux 支持，x64 采用 mov+lock/mfence 方案；x86-64 Windows 仍整体拒绝；有符号原子、`AtomicPtr`、`wait`/`wake`、`fetch_min`/`fetch_max`、静态初始化未支持；x86-64 Windows 目标整体拒绝：`x64 backend: atomic types/memory ordering are not supported by the x86_64-windows target yet`）；`no_std` 风格系统钩子（panic handler、全局分配器工厂、`raw_alloc`/`raw_free`）见 §14.7（仅 ARM64；x64 Linux 与 Windows 整体拒绝），它仍是 hosted 运行时上的钩子、不是 freestanding 目标；调用约定与 extern 符号见 §4.9（aarch64-linux 接受 `"C"`/`"aapcs64"`、x86_64-linux 接受 `"C"`/`"sysv"`，均支持 `#[link_name]`；`"win64"` 与跨 ABI 调用明确拒绝）；其余未支持：内联汇编、naked 函数、`no_std` libcore/freestanding 目标、alloc error handler；volatile 只保证访问不被优化掉，不自行提供硬件屏障（需要屏障时配合 `fence`/原子）。
- `addr_of`/`addr_of_mut` 不支持对 `Array<Bool>` 元素、字符串元素、常量/函数、被闭包按值捕获的变量取地址；`Array<Bool>` 的位打包表示没有字节地址。
- 裸指针不能格式化、不能排序、不能作 `Map` 键；没有指针→`Float`/`Bool` 转换；没有 `null_ptr::<T>()` 内建（用 `0 as *const T`）。
- 为支持取地址，包含 `addr_of`/`addr_of_mut` 调用的函数关闭标量局部变量的寄存器提升（性能影响仅限这类函数）。
- `repr` 属性只作用于结构体；枚举布局固定为 8 字节堆句柄。
- LSP hover 支持 `unsafe`/`as`/`mut`、`addr_of`/`addr_of_mut`、`size_of`/`align_of`/`offset_of`、`is_null`/`add`/`sub`/`offset`/`byte_add`/`byte_sub`/`read`/`write`/`read_volatile`/`write_volatile`（`read`/`write` 同时保留 RwLock 方法说明）；格式化器支持 `#[repr(...)]`、`*const`/`*mut`、`*p` 解引用、`as` 转换与 turbofish，且幂等。

### 14.7 `no_std` 风格系统钩子：panic handler、全局分配器与 raw 内存（ARM64 与 x86-64 Linux；x86-64 Windows 拒绝）

本小节是 1.0_PLAN §4.1 "`no_std` 风格 core / 自定义分配器" 的 L0 切片：**在 hosted Linux 运行时之上**提供 panic 接管、全局分配器钩子与 raw 内存内建（"no_std-style hooks"，不是 freestanding 目标；H 仍链接原生运行时、`_start` 与 Linux 系统调用，没有 `no_std` libcore/自定义入口，见"限制"）。仅 ARM64 原生后端实现；x86-64 Linux 与 x86-64 Windows 在生成代码前整体拒绝（见下）。

**`#[panic_handler]`（panic 接管）**：

```hydrogen
#[panic_handler]
fn on_panic(msg: String) -> Never {
    eprintln("custom panic: {}", msg)   // 只传 String 不分配堆内存
    exit(42)                            // exit(n) 返回 Never
}

fn main() {
    panic("boom")                       // 默认的 "panic: boom" + exit(101) 被抑制
}
```

- 语法：属性 `#[panic_handler]` 只能写在**顶层普通函数**上（`unsafe fn` 也可；不能是方法、`extern` 函数、结构体/枚举/trait/impl/const/type/test/import 等）；每个程序最多一个。重复报 `duplicate #[panic_handler] attribute (first handler is '<名字>')`；写在非顶层函数项上报 `attribute '#[panic_handler]' is only supported on top-level functions`（Sema 诊断；`fmt`/LSP 仍可解析此类声明）。
- 签名必须精确为 `fn(String) -> Never`：参数个数/类型不对、函数是泛型或 `extern` 报 `panic handler '<名字>' must have signature 'fn(String) -> Never'`；返回类型不是 `Never` 报 `panic handler '<名字>' must return Never`；函数体必须发散（否则仍报 `function '<名字>' is declared Never and must diverge`）。属性名 `panic_handler` 不是关键字，`panic` 等内建名仍不可重定义。
- 语义：注册后**所有** panic 都调用 handler，消息以 `String` 值（正常 H 字符串：数据指针 + `[ptr-8]` 长度）作为第一个参数传入；handler 返回 `Never`，因此默认行为——向 stderr 写 `panic: <msg>\n` 并以状态码 101 退出，或 worker 线程把消息记入 `ThreadState` 后由 `join` 重新 panic——**完全不执行**。覆盖的 panic 入口包括：显式 `panic(msg)`、`assert` 失败（`assertion failed` 或自定义消息）、数组/字符串/`insert`/`remove` 越界、除零/取模零、移位越界、`Map` 缺失键（`key not found`）、`unwrap`/`unwrap_err` 失败、格式字符串错误、非法 `Int`/`Float` 字符串、`filled_array` 负数/过大、`pow`/浮点转 `Int` 错误、非法 `Ordering` 值（如 `invalid ordering for atomic load ...`）、原子/同步/Channel 运行时错误（如 `send() on a closed channel`、`cannot lock a Mutex already held by this thread`、`failed to create thread`）、内存上限/分配失败（`out of memory`）以及 `h_rt_panic_oob` 冷路径等；它们最终都汇聚到 `h_rt_panic(msg=x0)`。
- 稳定调用路径：`h_rt_panic` 在编译期得知 handler 标签后直接 `bl <handler>`（`x0` = 消息 `String`）；handler 返回 `Never`，若生成代码意外落回则执行 `brk #1` 防御性陷阱。**主线程与 worker 线程的 panic 都在 panic 发生的线程上调用 handler**（handler 内 `exit(n)` 结束整个进程；handler 自行阻塞/循环则进程不再继续）。因此 `hydrogen test` 的"每测试 worker 捕获 panic 并报 FAILED"在注册 panic handler 后不再生效：测试中的 panic 直接进入 handler（`.out`/`.err` 与退出码由 handler 决定）。不展开栈、不运行析构/清理、不释放锁；handler 必须发散。
- 限制：handler 运行在可能已经 OOM 或持锁/半初始化的状态中；**不要在 handler 中做会分配 H 堆内存的操作**（`"{}"` 传 `String` 参数、`eprintln`/`println` 纯字面量/`String` 参数、`exit` 不分配；格式化 `Int`/`Float`、字符串拼接、数组/`Map` 构造会调用 `h_rt_alloc`，OOM 时可能递归失败）。没有 `#[alloc_error_handler]`：OOM 统一走 panic handler（或默认 panic）。
- 默认行为（未注册 handler）与之前完全一致：stderr `panic: <msg>\n` + `exit_group(101)`；worker 线程 panic 被 `join`/测试运行器捕获。

**`#[global_allocator]` 与内建 trait `Allocator`（自定义全局分配器）**：

```hydrogen
struct Pool {
    base: *mut Bool,
    cap: Int,
    used: AtomicUsize,
}

impl Allocator for Pool {
    fn alloc(self, size: Int) -> *mut Bool {
        let cur = self.used.fetch_add(size, Ordering::Relaxed)
        if cur + size > self.cap { return 0 as *mut Bool }   // null = 分配失败
        unsafe { self.base.byte_add(cur) }
    }
    fn dealloc(self, ptr: *mut Bool, size: Int) {
        // 归还/记账；本例子是 bump 池，不回收
    }
}

#[global_allocator]
fn make_pool() -> Pool {
    unsafe { Pool { base: raw_alloc(1048576), cap: 1048576, used: AtomicUsize::new(0) } }
}

fn main() {
    println("{}", "runtime heap allocations now use Pool")
}
```

- 内建 trait `Allocator`（保留名；用户不能再声明同名 trait/struct/enum/alias/类型参数，报 `trait name 'Allocator' is reserved` 等）：

  ```hydrogen
  trait Allocator {
      fn alloc(self, size: Int) -> *mut Bool
      fn dealloc(self, ptr: *mut Bool, size: Int)
  }
  ```

  H 没有 `U8` 类型：**`*mut Bool` 就是 H 的 1 字节裸内存指针**（`ldrb`/`strb`、`size_of::<Bool>() == 1`、`p.add(n)` 移动 `n` 字节；`(*p).to_int()` 可读出原始字节 0..255）。`size` 以**字节**计。`Allocator` 是普通 trait（可被 `impl`、可用作泛型约束），trait impl 的常规检查照常生效：缺少方法报 `trait impl for 'Allocator' is missing method '<名字>'`，签名不匹配报 `method '<名字>' ... does not match trait signature`，未实现但被工厂返回的类型在 `#[global_allocator]` 校验中报错（见下）。
- **没有独立的 `realloc` 钩子**：运行时把重分配实现为 `alloc(new) -> 拷贝 min(old,new) 字节 -> dealloc(old)`，因此 allocator 只需实现 `alloc`/`dealloc`（bump/slab/buddy 均可；`impl` 中出现额外方法会报 `method 'realloc' is not part of trait 'Allocator'`）。拷贝由运行时完成，用户无需在 `realloc` 中处理运行时头部。
- 注册：`#[global_allocator]` 只能写在**顶层函数**上（工厂函数；不能是方法/`extern`/结构体/impl/trait/const/...，误用报 `attribute '#[global_allocator]' is only supported on top-level functions`）；每个程序最多一个（重复报 `duplicate #[global_allocator] attribute (first factory is '<名字>')`）。工厂签名必须为 `fn() -> T`：无参数、非泛型、非 `extern`（否则报 `global allocator function '<名字>' must take no parameters and be non-generic`）；`T` 必须是**具体、非 `Float`** 且实现了内建 `Allocator` 的类型（结构体/枚举/`Int`/`Bool`/`String`/`Box`；通常是 struct），否则报 `global allocator function '<名字>' must return a concrete non-Float type that implements the builtin 'Allocator' trait`；对应 `impl Allocator for T` 不能是泛型（`global allocator impl for type '...' must not be generic`）。工厂体按普通函数检查（可含 `unsafe` 块）。
- **静态注册与启动顺序**：注册是编译期属性，没有运行时"安装"调用。原生后端在 `_start` 中（清 `TPIDR_EL0`、保存 argc/argv 之后、调用 `h_main` 之前）调用一次工厂函数，把它返回的 8 字节 `T` 值存入运行时全局槽 `h_alloc_self` 并置 `h_alloc_ready = 1`；该值就是之后每次 `alloc`/`dealloc` 调用的 `self`（方法调用约定：`self` 在 `x0`，`size` 在 `x1`，`dealloc` 的 `ptr`/`size` 在 `x1`/`x2`）。**工厂自身运行期间（`h_alloc_ready == 0`）的堆分配仍走内部 bootstrap bump 分配器**（`mmap` 页，零初始化，永不回收），因此工厂可以安全地构造分配器值、`Atomic*` 单元、捕获数组等；工厂返回后的**所有**运行时堆分配都走用户钩子。工厂返回的分配器值及其在 bootstrap 区域里创建的对象不会位于用户分配器管理的内存中（`h_rt_realloc` 通过块头标记区分，不会把 bootstrap 块交给用户 `dealloc`，而是按默认路径拷贝到新块）。
- **`self` 与状态**：H 没有静态/可变全局变量，分配器状态放在 `T` 的字段里：`Atomic*` 共享句柄（线程安全计数/游标，`Atomic*::new` 在工厂里创建）或保存 `raw_alloc` 内存的裸指针字段（配合 `*mut Int` 等按 8 字节读写）。方法里的 `self` 只是值拷贝（H 方法参数按引用传递且不可变；**不要在钩子里克隆 `self`**，那会分配并递归进入分配器）；`Atomic*` 字段是共享单元，`fetch_add`/`load`/`store` 的修改对所有调用可见。
- **分配路由（覆盖范围）**：安装了全局分配器后，所有经由 `h_rt_alloc`/`h_rt_realloc` 的运行时堆增长都调用钩子：`String`（拼接、`str(Int/Float/Bool)`、`format` 结果、`read_line`/`read_file`/环境变量/`args` 等）、`Array<T>` 与位打包 `Array<Bool>`（构造、`push`/`insert`/`remove`/`slice`/`filled_array`/排序临时区、`Array` 深克隆）、`Map`/`Set` 的表与缓冲、`Box<T>` 单元与负载克隆、结构体/枚举值（字面量、构造、深克隆）、闭包环境与 lambda、迭代器状态机节点/适配器、`Channel`/`JoinHandle` 队列与线程状态（线程**栈**仍由线程运行时直接 `mmap`，不走用户分配器）、`Atomic*::new` 单元、`Mutex`/`RwLock`/`Condvar`/`Once` 单元、`dyn Trait` 对象/vtable 辅助分配、FFI 的 C 字符串转换、测试模式闭包/收集数组等。没有安装时默认 bump 分配器（原行为）不变。运行时**不回收**不可达的字符串/数组/Map/Box 等（与 bump 语义一致）；用户 `dealloc` 只在 `h_rt_realloc` 释放旧块时被调用。
- **钩子契约**：
  - 运行时传给 `alloc`/`dealloc` 的 `size` 总是 `16` 的正整数倍（`total = round_up(requested + 16, 16)`，其中 16 字节是运行时块头）；`alloc(size)` 必须返回**至少 16 字节对齐**的指针（`h_rt_alloc` 返回 `ptr + 16`，从而对 `repr(align(16))`/原子/双字访问保持 16 字节对齐），`size` 为 0 的请求不会出现；返回 `0 as *mut Bool`（null）表示失败，运行时以 `out of memory` panic（进入 panic handler 或默认路径）。
  - 运行时在 `alloc` 成功后**自行把整块清零**并写入块头，因此钩子返回的内存**无需零初始化**（允许重用已释放的内存）；`dealloc(ptr, size)` 的 `ptr` 是 `alloc` 返回的同一指针，`size` 与当初传给 `alloc` 的值完全相同。
  - 失败时运行时不调用 `dealloc`；`h_rt_realloc` 分配新块失败直接 panic（旧块保留）；成功则运行时拷贝 `min(old_total, new_total) - 16` 字节负载并调用 `dealloc(old_ptr, old_total)`。运行时不会把 bootstrap 块或非本分配器返回的指针传给 `dealloc`。
  - **线程安全**：钩子可能被多个线程并发调用（worker 线程分配、`spawn`/Channel、运行时并发路径）；`self` 在所有调用间共享（同一 8 字节值），分配器必须用原子操作/锁/`raw_alloc` 内存自行同步（示例用 `AtomicUsize::fetch_add`）。工厂只在主线程、`h_main` 之前调用一次。
  - **钩子内不要分配 H 堆值**：`alloc`/`dealloc` 内调用 `format`/字符串拼接/数组构造/`Box::new`/`Atomic*::new`/`spawn`/`println` 带 `Int` 格式化等会再次进入 `h_rt_alloc` 导致递归（或无限递归）；可用 `raw_alloc`/`raw_free`、原子操作、裸指针读写、字段访问和**纯 String/字面量**的 `eprintln`（不分配）。`dealloc` 同理。
- 诊断（稳定前缀）：`attribute '#[panic_handler]' is only supported on top-level functions`、`panic handler '<名字>' must have signature 'fn(String) -> Never'`、`panic handler '<名字>' must return Never`、`duplicate #[panic_handler] attribute (first handler is '<名字>')`、`attribute '#[global_allocator]' is only supported on top-level functions`、`global allocator function '<名字>' must take no parameters and be non-generic`、`global allocator function '<名字>' must return a concrete non-Float type that implements the builtin 'Allocator' trait`、`duplicate #[global_allocator] attribute (first factory is '<名字>')`、`global allocator impl for type '...' must not be generic`；trait impl 自身的 `missing method`/`does not match trait signature`/`not part of trait 'Allocator'`。
- 属性语法：`#[panic_handler]`、`#[global_allocator]` 均为无参数属性，可各写一行；与 `#[repr(...)]` 不能混用（报 `attribute '#[repr(...)]' is only supported on struct and enum declarations`）。

**`raw_alloc` / `raw_free`（raw OS 内存内建）**：

```hydrogen
unsafe {
    let p = raw_alloc(4096)              // *mut Bool；16 字节对齐、全零；失败返回 null
    if !p.is_null() {
        let words = p as *mut Int
        *words = 0x1122334455667788
        raw_free(p, 4096)                // 归还整块；raw_free(null, n) 是 no-op
    }
}
```

- 签名：`raw_alloc(size: Int) -> *mut Bool`、`raw_free(ptr: *mut Bool, size: Int)`（内建函数，不能重定义/作为函数值）。两者都是 **unsafe 操作**：在 safe 代码调用报 `calling unsafe function 'raw_alloc' is unsafe and requires an unsafe block or unsafe fn` / `raw_free` 同理。
- `raw_alloc(size)`：直接 `mmap(anonymous, private, RW)` 一页或更多页（`round_up(size + 16, 4096)`），返回**16 字节对齐、零初始化**的指针（`mmap` 页零 + 16 字节隐藏块头 `[ptr-8] = 映射长度`）；**完全不经过 H 堆与全局分配器**，因此分配器钩子可以安全调用（不会递归）。`size <= 0`、`size > 1 TiB` 或 `mmap` 失败返回空指针（不 panic；调用者自行处理）。`size` 为字节数；`p.add(n)` 按 1 字节步进（`*mut Bool`）；可用 `p as *mut Int` 等按 8 字节读写（`raw_free` 前需保证对齐）。
- **`raw_alloc_keepgc`（bootstrap/内部变体，1.4.12 新增）**：签名同 `raw_alloc`（`raw_alloc_keepgc(size: Int) -> *mut Bool`，同样必须位于 unsafe 上下文、同样的对齐/清零/失败语义与 `raw_free` 兼容）；区别是**不设置 `h_gc_disabled`**，保持保守 GC 运行（用于自举编译器的整数 arena：`selfhost/src/{parser,types,sema}.hydro`）。块仍在 GC 区域表之外、不被扫描，因此不得只在其中保存 H 堆值；普通程序仍应使用 `raw_alloc`（sticky 关闭 GC）。ARM64 与 x86-64 Linux 实现；x86_64-windows 随 `raw_alloc` 一起整体拒绝；H sema、`hc`（作为 `raw_alloc` 别名）支持。
- `raw_free(ptr, size)`：对 `raw_alloc` 返回的非空指针执行 `munmap`（`munmap` 长度取自隐藏块头；`size` 应与 `raw_alloc` 时一致，主要用于契约/文档，运行时并不依赖它）；`ptr` 为空时是 no-op。释放后再次使用该指针是未定义行为；不支持部分释放/`mremap`/可执行内存/固定地址映射。`raw_alloc`/`raw_free` 自身线程安全（直接系统调用），不保证返回内存与其它分配器块的关系。
- 与 `*mut Bool` 的字节语义：`*p` 读 1 字节原始值（作为 `Bool` 值保存该字节；`(*p).to_int()` 得到 0..255），`*p = true/false` 写 1/0；写任意字节请用 `p as *mut Int` 等更宽视图（对齐后）或逐字节 0/1。不要用 `Bool` 的打印/逻辑语义解释非 0/1 字节。

**限制与后端说明**：

- **ARM64 与 x86-64 Linux** 原生后端实现（x64 见 docs/X64_BACKEND.md §24）；x86-64 Windows 目标在代码生成前**整体拒绝**（不产生输出文件）：`x64 backend: no_std-style system hooks (panic handler, global allocator, raw_alloc/raw_free) are not supported by the x86_64-windows target yet`（扫描顶层属性与函数/常量/测试块中的 `raw_alloc`/`raw_free` 调用）。
- 仍是 **hosted** 运行时：程序由 `_start` 启动、使用 Linux 系统调用与原生运行时（`h_rt_*`）；没有 freestanding 目标、没有自定义入口/链接脚本/无 libc 目标、没有 `no_std` libcore/无分配容器库；`#[panic_handler]` 不提供 unwinding/清理；`#[global_allocator]` 不改变线程栈（线程运行时直接 `mmap` 1 MiB 栈）与启动时 bootstrap 区域。
- 本切片只交付**钩子**（panic handler、全局分配器、raw 内存）：没有 `#[no_std]` 属性/无分配执行模式，没有固定容量/无分配容器库（`Array`/`String`/`Map` 等仍依赖运行时堆），没有独立输出钩子（`print`/`println`/`eprintln` 仍写 `h_rt_write` 的 fd 1/2；panic handler 可自行接管 panic 输出）；no_std 风格 core 的其余部分（固定数组、无分配容器、基础 trait 集合）留待后续切片。
- 无 `#[alloc_error_handler]`（OOM 统一走 panic）；无 realloc 钩子（运行时组合 alloc+copy+dealloc）；无静态/全局分配器实例（必须提供工厂函数，因为 H 没有静态变量）；无按类型/按线程独立分配器；无对不可达对象调用 `dealloc`（运行时无 GC/无引用计数，bump 语义保留）。
- 分配器钩子可能并发调用：单线程程序可不加锁，但多线程程序必须自行同步（`Atomic*`/`Mutex`/`raw_alloc` 内存）；`self` 不得被克隆（会分配）；在钩子中调用会分配 H 堆值的内建/方法会递归。
- 测试覆盖：`tests/run/systems_panic_handler.hydro`（`#[panic_handler]` 接管显式 `panic`，自定义 stdout/退出码 9，stderr 为空证明默认 `panic: ...`+101 被抑制）、`systems_panic_assert.hydro`（`assert` 失败路由到 handler，消息 `assertion failed`，退出码 11）、`systems_panic_oom.hydro`（`#[global_allocator]` 池耗尽 → 运行时 `out of memory` → handler 退出码 17）、`systems_allocator_pool.hydro`（有界计数 bump 池：字符串/数组/闭包/Box/结构体/泛型/Map/线程并发全部走钩子；数组增长触发 `dealloc`；钩子首调打印 stderr 标记）、`systems_raw_alloc.hydro`（`raw_alloc`/`raw_free` 往返、16 字节对齐、零初始化、8 字节/字节视图、`raw_alloc(0/-5)` 返回 null、`raw_free(null)` 空操作）；`tests/compile_fail/panic_handler_*.hydro`（重复、参数类型、返回类型、属性写在结构体上）、`global_allocator_*.hydro`（重复、工厂带参数、返回类型未实现 `Allocator`）、`allocator_*.hydro`（缺少 `dealloc`、`alloc` 返回类型不匹配）、`raw_alloc_outside_unsafe.hydro`；`tests/fmt/messy.*` 覆盖两个属性、`Allocator` impl、工厂与 `raw_alloc`/`raw_free` 的格式化与幂等。


---

## 15. 诊断、文档与学习工具（1.2 阶段一）与 Windows 宿主（阶段二）

### 15.1 诊断码与输出格式

- 编译器所有加载/词法/语法/语义/后端错误带**稳定分类码** `H0xxx`（分类映射见 `src/common.cpp::classifyDiagnostic`；完整表与说明见 `docs/DIAGNOSTICS.md`）。
- 默认为人类可读格式（stderr）：

```text
path.hydro:2:18: error: [H0200] type mismatch: expected Int, found String
      let x: Int = "hi"
                   ^
  = help: types must match exactly; use to_float()/to_int()/str() conversions
```

- `check` / `build` / `run` / `test` 支持 `--message-format human|json`（默认 `human`）。`json` 模式下每条诊断向 stderr 输出一行 JSON：

```json
{"severity":"error","code":"H0200","title":"...","message":"type mismatch: expected Int, found String","file":"...","line":2,"column":18,"source":"    let x: Int = \"hi\"","help":"..."}
```

- `lang` 设置（1.6.0）：`en`（默认）或 `zh-CN`。中文模式下标签为 `错误:`/`帮助:`，help 与常见消息为中文；未翻译的消息回退英文。JSON 的 `code`/`severity`/`file`/`line`/`column`/`source` 不变，`message`/`help` 随语言本地化，`title` 为既有中文诊断标题。分类始终基于稳定英文消息。
- `color` 设置（1.6.0）：`auto`（默认，仅 POSIX stderr 终端且 `NO_COLOR` 未设置非空时着色；Windows 控制台 auto 关闭）、`always`、`never`。仅人类可读诊断着色；JSON 永不着色。
- 退出码约定不变：编译/加载失败 1；命令行用法错误 2；程序 `panic`/OOM 退出 101（stderr 以 `panic:` 开头）；`test` 失败 1。
- 运行时 panic 文本不属于编译诊断（不输出 `[Hxxxx]`）；`--message-format=json` 只影响诊断输出格式，不影响 stdout 或退出码。
- 诊断码按错误类别（而非具体消息文本）稳定：文件/IO `H0001`、CLI `H0002`、语法 `H01xx`、类型/运算/参数/格式 `H02xx`、名字/成员/可变性 `H03xx`、模式/match/for `H04xx`、trait/对象安全/递归类型/泛型 `H05xx`、FFI/属性钩子 `H06xx`、unsafe/裸指针 `H0700`、原子/同步 `H0701`、常量求值 `H0800`、限制 `H0801`、目标不支持 `H0802`、内部/宿主 `H09xx`。
- 后端拒绝消息（`x64 backend: ...` / `native backend: ...`）归类为 `H0802`（当前目标不支持）。
- `tests/tools_cli/run_tooling_tests.py` 对 `tests/compile_fail/` 全部夹具校验：均可解析为 JSON 且归类到已文档化、非 `H0900` 的诊断码，`docs/DIAGNOSTICS.md` 必须包含该码。

### 15.2 `hydrogen explain`

- `hydrogen explain <code>`：按码输出中文解释（原因、常见触发、修复建议、示例），如 `hydrogen explain H0200`、`hydrogen explain H0303`；`--json` 输出 `{"code","title","text"}`。
- `hydrogen explain <topic>`：概念主题（`mutability`、`value-semantics`、`strings`、`memory`、`closures`、`match`、`option-result`、`testing`、`modules`、`ffi`、`gui`、`settings`、`agent`）。`--list` 的标题与提示随 `lang` 本地化（1.6.1）。
- `hydrogen explain --list`（可加 `--json`）列出全部诊断码与主题；内容内嵌在编译器二进制中，离线可用。未知代码/主题退出码 1；未知选项退出码 2。

### 15.3 `///` 文档注释与 `hydrogen doc`

- `///` 行注释（连续行合并、空行分段）写在声明前即为其文档；文件顶部 `//!` 行为模块文档。文档注释不改变编译语义。
- 扫描的声明：`fn`、方法（`impl` 内，命名为 `Type::method`）、`struct`、`enum`、`trait`、`const`、`type`、`test`、`impl`、`extern fn`；属性和 `#[...]` 行不打断文档关联；跨行声明头会被合并为规范化签名。
- `hydrogen doc [--format markdown|json] [--out FILE] [file.hydro|dir ...]`：
  - Markdown：按文件分节，列出每个符号的标题、`hydro` 签名代码块、文档正文与位置；
  - JSON：单行 `{"symbols":[{"name","kind","signature","doc","file","line","documented"}]}`；
  - 无路径参数时扫描当前项目根（若找到 `hydrogen.toml`）或当前目录，跳过 `.hydrogen`、`target`、`.git`、`node_modules`。
- 标准库关键公开 API 已添加 `///` 文档（`stdlib/gfx/canvas.hydro`、`backend.hydro`、`headless.hydro` 与 `stdlib/{regex,datetime,log,httpc}.hydro` 入口符号）；其余符号仍会以签名+`documented:false` 列出。

### 15.4 `hydrogen tour`、`hydrogen doctor` 与项目模板

- `hydrogen tour [--list] [--lesson N] [--dir DIR] [--self-test]`：
  - 默认在 `./hydrogen-tour/` 生成 10 节课程的起始文件（已存在不覆盖），逐节编辑后按回车检查（`s` 跳过、`q` 退出）；
  - `--list` 列出课程；`--self-test` 用内置参考解逐节编译/运行并校验期望输出；
  - 覆盖：println、let/var 与算术、函数返回值、if/else、while 与数组、字符串方法、struct+impl、enum+match、Option+`?`、`test` 块。
- `hydrogen doctor`：打印版本、宿主平台、生效默认目标（`default-target` 设置，与宿主默认不同时额外显示宿主目标）、支持目标列表、有效设置及来源与配置文件路径、项目识别（`hydrogen.toml`）、编译器路径与是否在 `PATH` 中、gcc/git 可用性、`HYDROGEN_QEMU`，并给出下一步命令建议；仅做检查，不修改环境。
- `hydrogen new <name> [--template basic|cli|lib]`：
  - `basic`（默认）：与 `hydrogen init` 相同的最小骨架（`hydrogen.toml`、`src/main.hydro`、`tests/test_blocks/basic.hydro`）；
  - `cli`：带参数解析（`--name`、`--help`、位置参数）与测试的 CLI 模板；
  - `lib`：`src/lib.hydro`（struct/impl/函数/Option 返回）+ `src/main.hydro` 导入示例 + 3 个测试块；
  - 当前未提供独立 `gui` 项目模板（单二进制分发不含 stdlib/gfx；GUI 示例见 `examples/gui_demo.hydro` 与 `docs/learn/06-gui-and-games.md`）。

### 15.5 学习资料与 Agent 工具链

- 教程：`docs/learn/README.md` 与 6 章分级教程；可运行示例 `examples/learn/*.hydro` + `.out`，校验脚本 `tests/learn/check_learn_examples.py`（支持 `HYDROGEN_BIN`、`.flags`、`--skip-ffi`）。
- 错误对照：`docs/DIAGNOSTICS.md`（诊断码表/JSON/explain/doc）；`docs/llm/errors.md`（常见错误与修法）；`docs/llm/cheatsheet.md`（速查表）。
- Agent 指南：仓库根 `AGENTS.md`、`llms.txt`、`docs/llm/README.md`；评测任务集 `tests/agent_eval/`（25 题，含 `task.md`/`task.json`/`expected.out`/`solution/`）与运行器 `tests/agent_eval/run_agent_eval.py`（`--reference`、`--solution-dir`、`--json`）；说明见 `docs/AGENT_EVAL.md`。
### 15.6 `hydrogen mcp`（stdio MCP 服务器）

- 传输：stdin/stdout 上每行一个 JSON-RPC 2.0 消息（MCP stdio 约定；stdout 只输出协议消息，日志走 stderr）。
- 支持方法：`initialize`（回显 `protocolVersion`，声明 `capabilities.tools`/`resources`，`serverInfo.name="hydrogen"`）、`notifications/initialized`、`ping`、`tools/list`、`tools/call`、`resources/list`、`resources/templates/list`（空）、`resources/read`、`prompts/list`（空）；未知方法返回 `-32601`，非法 JSON 返回 `-32700`（id=null），未知工具 `-32602`，资源不存在 `-32002`。
- 工具（输入 JSON Schema `type:"object"`，结果 `{"content":[{"type":"text","text":...}],"isError":bool}`，文本含 `exit_code:` 与 stdout/stderr）：
  - `hydrogen_check {path, target?}` → `check <path> [--target] --message-format=json`；
  - `hydrogen_build {path, output?, target?}` → `build <path> [-o output] [--target] --message-format=json`；
  - `hydrogen_run {path, args?: string[], target?}` → `run <path> [--target] --message-format=json -- <args...>`（30s 超时，超时 kill 子进程并返回 124）；
  - `hydrogen_test {path?, target?}` → `test [path] [--target] --message-format=json`（120s 超时）；
  - `hydrogen_fmt {path, check?}` → `fmt [--check] <path>`；
  - `hydrogen_explain {query}` → 直接用内置表返回解释（不启动子进程）；
  - `hydrogen_doc {path?, format?}` → `doc --format=<markdown|json> [path]`；
  - `hydrogen_doctor {}` → `doctor`。
- 资源：从编译器可执行文件路径向上查找包含 `docs/SPEC.md` 与 `src/main.cpp` 的仓库根（或环境变量 `HYDROGEN_HOME`），列出并读取存在的文档：`hydrogen://AGENTS.md`、`hydrogen://docs/llm/cheatsheet.md`、`hydrogen://docs/llm/errors.md`、`hydrogen://docs/learn/README.md`、`hydrogen://docs/DIAGNOSTICS.md`、`hydrogen://docs/AGENT_EVAL.md`、`hydrogen://docs/SPEC.md`、`hydrogen://docs/STDLIB.md`、`hydrogen://README.md`。
- 测试：`tests/tools_cli/run_tooling_tests.py` 的 `mcp/*` 用例（握手、工具列表、explain/check/run 调用、未知工具、资源读取、非法 JSON）。

### 15.7 发布门禁

- 发布门禁新增步骤（`tests/release_check.py`）：`tooling-cli`、`learn-examples`、`agent-eval-reference`、`runtime-safety`、`gc-arm64`、`gc-x64`。

### 15.8 Windows 原生编译器宿主 `hydrogen.exe`（1.2 阶段二）

- 编译器本身可构建为 Windows 原生 PE64 可执行文件（MinGW-w64 交叉构建或 Windows 本机 MinGW 构建）；宿主平台抽象集中在 `src/host.hpp`：POSIX 保留 `fork/exec/waitpid`、`/proc/self/exe`、`/tmp`，Windows 使用 `CreateProcessW`、`GetModuleFileNameW`、`GetTempPathW`/`std::filesystem::temp_directory_path`、`GetCurrentProcessId`；`run`/`test` 在 Windows 上直接执行 PE 并返回其退出码，`--target auto/host` 在 Windows 宿主解析为 `x86_64-windows`（Linux x86-64 宿主仍为 `x86_64-linux`，ARM64 Linux 宿主仍为 `aarch64-linux`）。
- Windows 宿主可交叉 `build --target=x86_64-linux`/`aarch64-linux` 生成 ELF，但本机不能运行这些 ELF：`run`/`test` 给出明确错误。Linux 宿主上 `x86_64-windows` 仍只能 `build`（跨平台验证用 `tests/windows/run_windows_tests.py` 或新宿主的 `run_windows_host_tests.py`）。
- 子进程捕获（`tour`、MCP 工具）在 Windows 使用匿名管道 + `PeekNamedPipe`/`ReadFile` + 超时 `TerminateProcess`（返回 124）；`mcp`/`lsp` 的 stdio 协议与 Linux 一致。`resources/hydrogen.exe.manifest` 声明 `activeCodePage=UTF-8` + `longPathAware=true`，配合二进制 stdio/控制台 CP 65001 支持中文路径/参数/输出（Windows 10 1903+）。
- 构建：`Makefile.win`（Linux 交叉或 MSYS2 make）与 `build_windows.bat`（Windows cmd，MinGW-w64 `g++`/`windres`）；产物 `build/win/hydrogen.exe`（静态运行时）。测试：`tests/windows/host_tests.py`（在 Windows 上运行的自包含测试）与 `tests/windows/run_windows_host_tests.py`（Linux 端 SSH 上传并运行）；2026-12-26 真机 **62/62**，另有 `game_codecs` + 10 个 GC 夹具 **11/11**。范围、局限（Windows 本机构建脚本未在真机编译验证、git 依赖未专项验证、旧版 Windows 代码页、Linux 目标 FFI 交叉构建等）见 [WINDOWS_HOST.md](WINDOWS_HOST.md)。
- **版本 1.2.0 / npm 分发**：版本字面量统一为 `1.2.0`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`；原 1.5 阶段计划更名 1.2）；`@xiaxia212/hydrogen@1.2.0` npm 包改为单包双平台预编译：`prebuilds/linux-arm64/hydrogen` + `prebuilds/win32-x64/hydrogen.exe`，`os:["linux","win32"]`/`cpu:["arm64","x64"]`，Windows 安装生成 `hydrogen.cmd` shim；`prepack` 校验源码/包/双二进制版本后打包。2026-12-26 本地 `npm pack`（4,691,653 字节 tarball，6 文件）+ Linux 离线安装 + Windows 11 真机 `npm install -g` 实测通过（Windows 安装后的 exe 跑 `host_tests.py` 62/62）；同日已发布到 registry.npmjs.org（latest=1.2.0，dist.shasum `043b9e5c…`，从 registry 安装的 Linux/Windows 验证通过）；Github tag/Release 与局限（单包 os/cpu 组合限制）见 [WINDOWS_HOST.md](WINDOWS_HOST.md) §6。


### 15.9 编译器设置与 `hydrogen config`（1.6.0）

- 优先级：命令行参数（`--lang`/`--color`/`--default-target`，任意位置；`--message-format` 沿用既有选项）> 环境变量（`HYDROGEN_LANG`/`HYDROGEN_COLOR`/`HYDROGEN_DEFAULT_TARGET`/`HYDROGEN_MESSAGE_FORMAT`）> 项目 `hydrogen.toml [compiler]`（当前目录向上最近）> 用户全局配置 > 默认值。
- 设置项：`lang`（`en`/`zh-CN`，默认 `en`）、`color`（`auto`/`always`/`never`，默认 `auto`）、`default-target`（`auto`/`aarch64-linux`/`x86_64-linux`/`x86_64-windows`，默认 `auto`）、`message-format`（`human`/`json`，默认 `human`）。值大小写不敏感并规范化；别名见 `docs/SETTINGS.md`。
- 用户全局配置：`hydrogen config list|get KEY|set KEY VALUE|unset KEY|path` 管理；路径为 `$XDG_CONFIG_HOME/hydrogen/config.toml`（Linux，缺省 `~/.config/hydrogen/config.toml`）或 `%APPDATA%\hydrogen\config.toml`（Windows），可用 `HYDROGEN_CONFIG` 覆盖。文件为简单 TOML 子集（`key = "value"`，也接受 `[compiler]` 表）；未知键/非法值报错。
- 项目级：`[compiler]` 表（与 `[package]`/`[dependencies]`/`[ffi]` 并列）；未知键/非法值报 H0001（`hydrogen.toml [compiler] ...`）。普通构建/运行/检查/测试命令在读取项目时校验并报错。
- `default-target` 作用于未显式传 `--target` 的 `build/run/check/test`；显式 `--target` 始终优先。`hydrogen config` 的 `get/list` 返回合并后的有效值，`list` 在每项后标注来源（`cli`/`env`/`project`/`global`/`default`）并显示全局/项目配置文件路径。
- 环境变量非法值在启动时分命令前报错（退出码 2）；全局配置解析错误报路径/行号（退出码 1）；CLI 非法值退出码 2。`run -- <args>` 中 `--` 之后的参数不参与设置/编译器选项解析。
- 诊断本地化：`lang=zh-CN` 时标签、全部诊断码 help 与常见错误消息中文化；未覆盖的消息保持英文。`hydrogen explain` 内容本身为中文；`hydrogen help` 与 `fmt`/`tour`/`explain`/`doc`/`config`/`doctor` 的 `--help` 及 `explain --list` 标题/无参用法自 1.6.1 起随 `lang` 切换中文；未覆盖的 CLI 参数错误保持英文。
- 详见 [SETTINGS.md](SETTINGS.md)；测试见 `tests/tools_cli/run_tooling_tests.py` 的 `config/*`、`diag/zh-*`、`diag/color`、`doctor/settings` 等用例。
