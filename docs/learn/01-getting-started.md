# 第 1 章：入门

> 目标：能独立写出并运行一个带函数、变量、分支和循环的 H 程序。
> 预计时间：30–45 分钟。前置：[学习路径索引](README.md)。

H 是静态类型、AOT 编译的语言：源文件以 `.hydro` 结尾，`./build/hydrogen run` 会先编译成原生可执行文件再运行。本章只使用入门所需的核⼼语法；集合、错误处理、泛型等内容在后续章节展开。

## 1.1 第一个程序

新建 `hello.hydro`：

```hydrogen
fn main() {
    println("Hello, Hydrogen!")
}
```

在仓库根目录运行：

```bash
./build/hydrogen run hello.hydro
# 输出：Hello, Hydrogen!
```

- 每个普通程序都必须有 `fn main()`，不能带参数；它可以返回 `Unit`，也可以返回 `Int` 作为进程退出码（`fn main() -> Int { ...; 0 }`）。
- `println` 是内建函数，不是宏：不要写成 `println!(...)`。`println(值)` 打印一个值并换行；`println("{} {}", a, b)` 用 `{}` 占位；`print` 不换行；`eprintln` 写标准错误。
- `run` 之后可以跟编译器参数（如 `--include`、`--link`）；程序自己的参数放在 `--` 之后（第 5 章）。同一目录的 `examples/learn/01_hello.hydro` 是配套示例。

## 1.2 变量与类型

```hydrogen
fn main() {
    let language = "Hydrogen" // 不可变，类型由初始化表达式推断为 String
    var year: Int = 2026 // 可变，显式标注类型
    year += 1
    let ratio: Float = 1.5
    let enabled: Bool = true
    println("{} {} {} {}", language, year, ratio, enabled)

    // Int 与 Float 之间没有隐式转换，必须显式转换
    println("{}", year.to_float() / 2.0)
    println("{}", int(ratio))
}
```

- `let` 绑定不可变，`var` 绑定可变。赋值目标必须是可变变量、可变结构体字段或可变数组/Map 元素。
- **必须初始化**；同一作用域不能重复声明同名变量，内层块可以遮蔽外层变量；函数参数不可变。
- 没有顶层 `let`/`var`。顶层只能放声明（`fn`、`struct`、`enum`、`impl`、`trait`、`const`、`type`、`import`、`extern`、`test`）。

| 类型 | 含义 | 字面量示例 |
|---|---|---|
| `Int` | 64 位有符号整数 | `42`、`-7`、`0xFF`、`1_000_000` |
| `Float` | 64 位 IEEE-754 双精度 | `1.5`、`2.0`、`1e-3` |
| `Bool` | 布尔 | `true`、`false` |
| `String` | 不可变 UTF-8 字符串（按字节索引） | `"hi"` |
| `Unit` | 单元类型，唯一值是 `()` | 无 |

- 没有 `null`；可空性用 `Option<T>` 表达（第 3 章）。
- `Int` 溢出按 64 位补码回绕；`Int / 0`、`Int % 0` 触发 panic。`Float` 打印使用 15 位有效数字（`2.0` 打印为 `2`）。
- 转换：`x.to_float()` / `x.to_int()`、`float(i)` / `int(f)`、`str(x)`；`int("abc")` 会 panic，安全解析用 `"abc".parse_int()`（返回 `Option<Int>`）。

## 1.3 运算符与表达式

```hydrogen
fn main() {
    println("{} {} {}", 7 / 2, 7 % 2, 7.0 / 2.0)
    println("{} {} {}", 2 + 3 * 4, (2 + 3) * 4, 1 << 4)
    // && 和 || 短路：右侧的 1 / 0 不会求值
    println("{} {} {}", 3 < 5 && 5 <= 5, true || (1 / 0 == 0), !false)
    println("{} {}", "Hy" + "drogen", 10 == 10)

    var x = 10
    x -= 3
    x *= 2
    println("{}", x)
}
```

- 算术：`+ - * / %`（`Int` 或 `Float`，两边类型必须一致）；`+` 也用于 `String` 拼接；`Float % Float` 使用 `fmod`。
- 比较：`< <= > >=` 用于同类型的 `Int`/`Float`/`String`；`== !=` 还支持数组、Map、结构体、枚举（按结构比较）。
- 逻辑：`&& || !`，操作数必须是 `Bool`，`&&`/`||` 短路。
- 位运算：`& | ^ << >> ~`，只支持 `Int`；移位计数必须在 `0..63`，否则 panic。
- 赋值 `=` 与复合赋值 `+= -= *= /= %= &= |= ^= <<= >>=` 的**类型是 `Unit`**；两边类型必须严格一致。
- 优先级从紧到松：后缀（调用、`.`、`[]`、`?`）→ 一元 `- ! ~` → `* / %` → `+ -` → 移位 → 位运算 → 比较 → 相等 → `&&` → `||` → 赋值；范围 `..`/`..=` 只用于 `for` 等位置。拿不准就加括号。
- 没有自增/自减运算符：写 `x += 1`，没有 `x++`。

## 1.4 控制流

```hydrogen
fn main() {
    // if 是表达式，可用于赋值或直接作为返回值
    let n = 7
    let kind = if n % 2 == 0 { "even" } else { "odd" }
    println("{} is {}", n, kind)

    // while：先判断条件再执行循环体
    var countdown = 3
    while countdown > 0 {
        print("{} ", countdown)
        countdown -= 1
    }
    println("liftoff")

    // loop + break/continue
    var total = 0
    var i = 0
    loop {
        i += 1
        if i > 5 {
            break
        }
        if i == 3 {
            continue
        }
        total += i
    }
    println("total={}", total)

    // for + range：a..b 不含 b，a..=b 含 b
    for k in 1..=3 {
        print("{} ", k)
    }
    println()
}
```

- `if` 的条件必须是 `Bool`（没有“非零即真”）。有 `else` 时 `if` 是表达式，两个分支类型必须兼容；没有 `else` 时类型是 `Unit`。因此 `let x = if c { 1 } else { 2 }` 合法，`let x = if c { 1 }` 不合法。
- 块的最后一条**没有分号**的表达式是块的值；加了分号就变回 `Unit`。
- `while cond { ... }`、`loop { ... }`、`for x in 可迭代值 { ... }` 是语句。`break`/`continue` 只对循环有效，不能在闭包内跳出外层循环。
- `for` 支持范围（`a..b`、`a..=b`，边界是 `Int`）、`Array<T>`、`String`（按 UTF-8 字节迭代，每个元素是单字节 `String`）和内建迭代器（第 4 章）。
- 循环体不能修改正在被 `for` 迭代的数组/字符串根变量；需要修改时先复制，如 `for x in xs.slice(0, xs.len())`。

## 1.5 函数

```hydrogen
fn add(a: Int, b: Int) -> Int {
    a + b
}

fn greet(name: String) {
    println("Hello, {}!", name)
}

fn fib(n: Int) -> Int {
    if n <= 1 {
        n
    } else {
        fib(n - 1) + fib(n - 2)
    }
}

fn main() -> Int {
    println("add={}", add(2, 3))
    greet("H")
    println("fib(10)={}", fib(10))
    0
}
```

- 语法：`fn 名称(参数: 类型, ...) -> 返回类型 { 函数体 }`。省略 `->` 表示返回 `Unit`。
- 函数体最后一个表达式是返回值（不要加分号）；也可以提前 `return 表达式`。`return` 后的表达式必须在同一行；单独写 `return` 表示返回 `Unit`。
- 顶层函数的声明顺序无关（可以先使用后定义、递归、互相调用）。
- 没有函数重载，也没有默认参数；顶层函数名必须唯一。函数参数不可变。
- 没有可见性修饰符；没有 `do...while`、`switch`，多路分支用 `match`（第 2 章）。
- 没有异常；错误处理用 `Option`/`Result`/`panic`（第 3 章）。

## 1.6 注释与代码风格

- 行注释：`// ...`；块注释：`/* ... */`，块注释可以嵌套。
- 语句末尾的分号大多可以省略；但让“最后一条表达式”决定函数/块的值时，**不要**在它后面加分号。
- 换行不会自动续接二元表达式或方法链：跨行时把运算符/`.` 放在上一行末尾，或整体放进括号。`let x = 1 +` 换行写 `2` 可以；把 `+ 2` 或 `.iter()` 写在下一行开头会被解析失败（第 4 章迭代器示例请保持方法链在同一行或让 `.` 结尾）。
- 推荐用 `./build/hydrogen fmt 文件或目录` 统一格式；`fmt --check` 只检查不修改（需要修改时以非零状态退出）。格式化器保留注释和原始换行结构，不主动重排长行。
- 命名风格：函数/变量 `snake_case`，类型 `PascalCase`，常量 `UPPER_SNAKE_CASE`（非强制，但与仓库示例一致）。

## 1.7 第一个完整程序

把函数、`if` 表达式、`for` 和 `println` 放在一起：

```hydrogen
// 打印 1..=15 的 FizzBuzz。
fn fizzbuzz(n: Int) -> String {
    if n % 15 == 0 {
        "FizzBuzz"
    } else if n % 3 == 0 {
        "Fizz"
    } else if n % 5 == 0 {
        "Buzz"
    } else {
        str(n)
    }
}

fn main() -> Int {
    for n in 1..=15 {
        println("{}: {}", n, fizzbuzz(n))
    }
    0
}
```

## 常见错误与坑

以下错误/运行时信息来自 `./build/hydrogen run` 的实际输出（路径和行号略）：

```text
error: [H0303] cannot mutate assignment target: 'x' is immutable
  = help: binding is immutable: declare with 'var' or copy first
```

忘记 `var` 是最常见的新手错误；闭包按值捕获的外部变量同样只读。

```text
error: [H0200] type mismatch: expected Int, found Float
  = help: types must match exactly; use to_float()/to_int()/str() conversions
```

H 不做隐式数值转换，`1 + 2.0`、`let x: Int = 1.5` 都会编译失败；`if 1 { ... }` 同样报 `expected Bool, found Int`。

```text
error: [H0200] type mismatch in function body: expected Int, found Unit
```

函数声明返回 `Int`，但函数体最后一行多了分号（或漏了尾表达式），函数体就变成 `Unit`。去掉多余分号，或显式写 `return`。

```text
hydrogen: unknown run option '--headless'
```

程序自己的参数要写在 `--` 之后：`./build/hydrogen run 程序.hydro -- --headless`；`--` 之前的参数是给编译器的。

运行时错误打印 `panic: 原因` 并以退出码 101 结束，常见的有 `panic: division by zero`、`panic: array index out of bounds`、`panic: key not found`、`panic: unwrap() called on None`、`panic: invalid Int string: "abc"`。

`println!` 不是 H 语法（H 没有宏），会得到 `expected ';' after expression` 一类的解析错误；请直接写 `println`。

## 练习

### 练习 1：三个数的最大值

写一个函数 `max3(a: Int, b: Int, c: Int) -> Int` 返回三个参数中的最大值，并在 `main` 中打印 `max3(3, 9, 5)`。

<details>
<summary>参考答案</summary>

```hydrogen
fn max3(a: Int, b: Int, c: Int) -> Int {
    var m = a
    if b > m {
        m = b
    }
    if c > m {
        m = c
    }
    m
}

fn main() {
    println("{}", max3(3, 9, 5))
}
```

</details>

### 练习 2：循环求和

用 `while` 计算 `1 + 2 + ... + 100` 并打印结果（应为 5050），然后改用 `for` 和范围 `1..=100` 再写一遍。

<details>
<summary>参考答案</summary>

```hydrogen
fn main() {
    var sum = 0
    var i = 1
    while i <= 100 {
        sum += i
        i += 1
    }
    println("while: {}", sum)

    var total = 0
    for k in 1..=100 {
        total += k
    }
    println("for: {}", total)
}
```

</details>

## 延伸阅读

- 仓库 [README](../../README.md) 的 §1「快速开始」、§4.1–§4.16「语言速览」。
- [语言规范](../SPEC.md) §1 词法、§2 程序结构、§3 类型、§4.1–§4.2、§5 表达式与语句、§9 内建函数。
- 现成示例：[examples/hello.hydro](../../examples/hello.hydro)、[examples/fizzbuzz.hydro](../../examples/fizzbuzz.hydro)、[examples/learn/01_hello.hydro](../../examples/learn/01_hello.hydro)、[examples/learn/02_functions_and_control.hydro](../../examples/learn/02_functions_and_control.hydro)。
- 下一章：[第 2 章：集合、字符串与模式匹配](02-collections-and-strings.md)。
