# 第 3 章：错误处理与测试

> 目标：用 `Option`/`Result` 表达可恢复错误，知道何时用 `panic`，并能写、跑 `test` 块。
> 预计时间：30–40 分钟。前置：[第 1 章](01-getting-started.md)、[第 2 章](02-collections-and-strings.md)。

H 没有异常（没有 `throw`/`catch`）。可恢复错误用返回值表达：可能没有值用 `Option<T>`，可能失败并带原因用 `Result<T, E>`；不可恢复的错误用 `panic`/`assert`。`?` 负责把错误向上传递。

## 3.1 `Option<T>`

`Option<T>` 只有两个变体：`Option::Some(v)` 和 `Option::None`。

```hydrogen
fn first_digit(s: String) -> Option<Int> {
    if s.len() == 0 {
        return Option::None
    }
    // parse_int() 返回 Option<Int>；? 在 None 时让整个函数提前返回 None
    let d = s.slice(0, 1).parse_int()?
    Option::Some(d)
}

fn main() {
    println("{}", first_digit("7up")) // Some(7)
    println("{}", first_digit("up")) // None
    println("{}", first_digit("7up").map(|d| d + 10)) // Some(17)
    println("{}", Option::Some(4).and_then(|x| Option::Some(x * 2))) // Some(8)
    println("{}", first_digit("up").unwrap_or(-1)) // -1
}
```

- 方法：`is_some()`、`is_none()`、`unwrap()`、`unwrap_or(default)`、`expect(msg)`、`map(f)`、`and_then(f)`。
- `unwrap()` 在 `None` 上 panic（`panic: unwrap() called on None`）；`expect("需要值")` 失败时 panic 消息就是你给的字符串。能处理的情况优先用 `match`/`map`/`and_then`/`unwrap_or`。
- 标准库风格里 `parse_int()`/`parse_float()`/`get()`/`first()`/`pop()` 都返回 `Option`。
- `Option::None` 单独出现时通常需要类型上下文：`let o: Option<Int> = Option::None`，或通过函数返回类型/比较的另一边推断。

## 3.2 `Result<T, E>`

`Result<T, E>` 有 `Result::Ok(v)` 和 `Result::Err(e)`；错误类型 `E` 由你决定（通常用 `String`）。

```hydrogen
fn parse_nonzero(s: String) -> Result<Int, String> {
    let n = match s.parse_int() {
        Option::Some(v) => v,
        Option::None => {
            return Result::Err("not an integer: " + s)
        }
    }
    if n == 0 {
        return Result::Err("zero is not allowed")
    }
    Result::Ok(n)
}

fn double_parsed(s: String) -> Result<Int, String> {
    let n = parse_nonzero(s)? // Err 会原样提前返回
    Result::Ok(n * 2)
}

fn main() {
    println("{}", double_parsed("21")) // Ok(42)
    println("{}", double_parsed("x")) // Err(not an integer: x)
    println("{}", double_parsed("0")) // Err(zero is not allowed)
    match double_parsed("7") {
        Result::Ok(v) => println("ok {}", v),
        Result::Err(e) => println("err {}", e),
    }
    println("{}", double_parsed("x").map_err(|e| "failed: " + e))
    println("{}", double_parsed("x").unwrap_or(-1))
}
```

- 方法：`is_ok()`、`is_err()`、`unwrap()`、`unwrap_err()`、`unwrap_or(default)`、`expect(msg)`、`map(f)`、`map_err(f)`。
- `?` 用在返回 `Result` 的函数中：`Ok(v)` 得到 `v`，`Err(e)` 直接返回 `Err(e)`。错误类型必须与外层函数的 `E` 完全一致，否则报 `'?' error type mismatch`。
- `?` 不会在 `Option` 和 `Result` 之间自动转换：`Option` 的 `?` 只能用于返回 `Option` 的函数，`Result` 的 `?` 只能用于返回 `Result` 的函数。需要转换时用 `match` 显式处理（如上）。
- `Result::Ok(2)` 在无法推断错误类型时会报 `cannot infer type argument 2 of enum 'Result'; add a type annotation`；加变量/返回类型标注即可，例如 `let r: Result<Int, String> = Result::Ok(2)`。
- 内建函数中返回 `Result` 的有：`read_file`、`write_file`、`exec`、`json_parse`、`tcp_*` 等（见 [README](../../README.md) §4.14、§4.19）。

## 3.3 `panic`、`assert` 与退出码

写错了、或者继续执行没有意义时，用 `panic("原因")` 或 `assert`。`panic`/`exit` 的类型是 `Never`（发散），可以用在需要任意类型的表达式位置。

```hydrogen
fn main() {
    let xs = [1, 2, 3]
    assert(xs.len() == 3)
    assert(xs.contains(2), "2 should be present")
    println("checks passed")
}
```

```text
# 未捕获的 panic：stderr 打印 "panic: 原因"，进程退出码 101
$ ./build/hydrogen run bad.hydro
panic: division by zero
$ echo $?
101
```

- `assert(cond)` 失败：`panic: assertion failed`；`assert(cond, msg)` 失败：`panic: msg`。
- `exit(code)` 直接以 `code` 退出，不打印 `panic:`；适合命令行工具自定义退出码。
- 除了显式 `panic`/`assert`，这些情况也会触发 panic：整数除零、数组/字符串下标越界、`Map` 缺失键、`unwrap()` 失败、`int("abc")` 解析失败、`filled_array` 负数等。
- `fn main() -> Int` 返回的 `Int` 就是进程退出码；`main` 正常返回时退出码为 0。

## 3.4 `test` 块与 `hydrogen test`

`test "名称" { ... }` 是测试块：它只在 `hydrogen test` 中运行，`run`/`build` 会忽略它。

```hydrogen
// 一个测试文件：不需要 main。
fn add(a: Int, b: Int) -> Int {
    a + b
}

test "addition" {
    assert(add(2, 3) == 5)
    assert(add(-1, 1) == 0)
}

test "strings" {
    assert("abc".len() == 3)
    assert("a,b".split(",").len() == 2)
}
```

把上面的内容保存为 `demo_test.hydro`，运行 `./build/hydrogen test demo_test.hydro`，输出形如：

```text
== demo_test.hydro ==
test addition ... ok
test strings ... ok
2 passed, 0 failed
all test files passed
```

行为与约定（均为实测）：

- `hydrogen test 文件.hydro` 运行该文件中的测试块；`hydrogen test 目录` 递归查找 `.hydro` 文件；`hydrogen test`（不带参数）在项目模式下使用 `tests/test_blocks`（或 `tests`，见第 5 章）。
- 每个测试在 worker 线程中执行。失败（`assert`/`panic`）会被捕获并记为失败，**其他测试继续运行**。
- 通过的测试在 stdout 打印 `test <名称> ... ok`；失败在 stderr 打印 `test <名称> ... FAILED: <消息>`；最后打印 `<passed> passed, <failed> failed` 和 `all test files passed`（有失败则是 `N test file(s) failed` 并退出非零）。
- 测试文件**不需要 `main`**；反过来，只有测试块、没有 `main` 的文件不能直接用 `hydrogen run`，会报 `no main function found`。
- 导入文件里的 `test` 块也会被包含进测试运行。
- 测试块可以调用被测试的普通函数；断言用 `assert`/`assert(cond, msg)`，或 `match` 后在不该出现的分支 `panic`。

一个完整的测试文件示例（仓库自带）：

```bash
./build/hydrogen test tests/test_blocks/core.hydro
# == tests/test_blocks/core.hydro ==
# test addition ... ok
# ...
# 4 passed, 0 failed
# all test files passed
```

## 3.5 写测试的建议

- 优先测试纯函数：同样的输入必须得到同样的输出，不依赖时间、随机数、网络、文件系统或环境变量。
- 一个测试只验证一件事；名称写清楚场景（如 `test "parse_positive rejects zero"`）。
- 用边界值：空输入、0、负数、最大/最小值、非法字符串、恰好不满足条件的值。
- 测试要覆盖错误分支：返回 `Result::Err` 时断言 `.is_err()`，或 `match` 后检查错误消息。
- 测试输出只用于调试；不要把测试断言建立在会变化的输出（时间、地址、Map 遍历顺序）上。需要稳定输出时先排序（第 2 章）。
- 测试失败信息会显示在 stderr；在 CI 中同时检查退出码和 `passed`/`failed` 行。

## 常见错误与坑

- **`?` 用错函数类型**：报 `'?' on Option requires the enclosing function or closure to return Option`（`Result` 同理）。不要在 `main() -> Int` 里直接用 `?`；要么把逻辑放进返回 `Option`/`Result` 的辅助函数，要么显式 `match`。
- **错误类型不一致**：报 `'?' error type mismatch: Result error type is Int but enclosing function returns Result<Int, String>`；统一错误类型，或用 `map_err` 转换。
- **用 `unwrap()` 处理外部输入**：`unwrap()`/`expect()` 会把可恢复错误升级成 panic（退出码 101）。命令行输入、文件内容、解析结果用 `match`/`unwrap_or`/`?`。
- **把 `parse_int` 和 `int` 混淆**：`"x".parse_int()` 返回 `Option::None`；`int("x")` 触发 `panic: invalid Int string: "x"`。`float("x")` 同理。
- **类型推断失败**：`Option::None`、`Result::Ok(2)`、空数组 `[]` 需要上下文：加类型标注、作为已知返回类型的返回值，或写完整构造。
- **测试块没被执行**：`hydrogen run` 忽略 `test` 块；要运行测试必须用 `hydrogen test`。反向错误是用 `hydrogen test` 去跑只含 `main` 的文件（没有测试，不会执行 `main` 的逻辑）。
- **测试失败但脚本以为成功**：`hydrogen test` 失败时退出码非零（1），并把失败行写到 stderr；判断成功请同时看退出码和 `0 failed`。
- **在测试里调用 `exit(0)`**：`exit` 会直接结束整个测试进程，后面的测试不会执行；测试里用 `assert`/`panic`（会被框架捕获）。

## 练习

### 练习 1：带错误信息的解析

写一个测试文件，其中：
- `fn parse_positive(s: String) -> Result<Int, String>`：把字符串解析为 `Int`；非整数返回 `Err("not a number: " + s)`；`<= 0` 返回 `Err("not positive: " + str(n))`；否则 `Ok(n)`。
- 至少 3 个 `test` 块，覆盖成功、非整数、零/负数。

<details>
<summary>参考答案</summary>

```hydrogen
fn parse_positive(s: String) -> Result<Int, String> {
    let n = match s.parse_int() {
        Option::Some(v) => v,
        Option::None => {
            return Result::Err("not a number: " + s)
        }
    }
    if n <= 0 {
        return Result::Err("not positive: " + str(n))
    }
    Result::Ok(n)
}

test "parse_positive accepts positive integers" {
    assert(parse_positive("42") == Result::Ok(42))
    assert(parse_positive("1").unwrap() == 1)
}

test "parse_positive rejects non-numbers" {
    assert(parse_positive("x").is_err())
    assert(parse_positive("4.2").is_err())
}

test "parse_positive rejects zero and negatives" {
    assert(parse_positive("0").is_err())
    match parse_positive("-3") {
        Result::Ok(_) => assert(false, "negative must fail"),
        Result::Err(e) => assert(e.contains("not positive")),
    }
}
```

用 `./build/hydrogen test 你的文件.hydro` 运行。

</details>

### 练习 2：返回 `Option` 的第二个单词

写一个测试文件，其中 `fn second_word(s: String) -> Option<String>` 按空格切分字符串并返回第二个单词（下标 1）；不足两个单词时返回 `Option::None`。至少写 3 个断言覆盖 `Some`、`None` 和空串。

<details>
<summary>参考答案</summary>

```hydrogen
fn second_word(s: String) -> Option<String> {
    let parts = s.split(" ")
    if parts.len() < 2 {
        return Option::None
    }
    Option::Some(parts[1])
}

test "second_word" {
    assert(second_word("hello brave world") == Option::Some("brave"))
    assert(second_word("hello") == Option::None)
    assert(second_word("").is_none())
    assert(second_word("a b").unwrap() == "b")
}
```

</details>

## 延伸阅读

- [语言规范](../SPEC.md) §4.7 测试块、§5.4 `match`、§5.6 `?`、§9 内建函数、§10 错误模型与 panic。
- [README](../../README.md) §4.6、§4.10、§4.12、§4.16；`examples/errors.hydro` 是 `?` 与 `Result` 的完整示例。
- 测试夹具：[tests/test_blocks/core.hydro](../../tests/test_blocks/core.hydro)、[tests/run/errors.hydro](../../tests/run/errors.hydro)、[tests/run/panic.hydro](../../tests/run/panic.hydro)。
- 配套示例：`examples/learn/06_option_result.hydro`。下一章：[第 4 章：泛型、trait 与迭代器](04-generics-traits-and-iterators.md)。
