# Hydrogen (H) 速查表（Agent 版）

> 1.2 阶段一集成版实测；所有 `hydrogen` 块均在 `/tmp` 运行通过。完整语义见 `docs/SPEC.md`，错误对照见 `docs/llm/errors.md`。

## 1. 骨架与声明

```hydrogen
const LIMIT: Int = 10
type Id = Int
struct Point { x: Int, y: Int }
enum Color { Red, Rgb(Int, Int, Int) }
trait Show { fn show(self) -> String }
impl Show for Point {
    fn show(self) -> String { format("({}, {})", self.x, self.y) }
}
test "point" { assert(Point { x: 1, y: 2 }.show() == "(1, 2)") }

fn main() { println("Hello, {} {}", LIMIT, Point { x: 1, y: 2 }.show()) }
```

- `.hydro`；`main` 无参,返回 `Unit`或 `Int`；顶层只放声明；语句换行或 `;` 结束；`return expr` 须同行。
- `let` 只读/`var` 可写；参数、`self`、模式绑定只读(无 `var self`；方法不能改 `self` 字段)；`const` 惰性一次；`type` 别名非泛型。
- `struct` 全字段字面量；`enum` 带负载；`trait` 有默认方法/`dyn Trait`/关联类型/泛型方法；无重载；`test` 只在 `hydrogen test` 运行；泛型 `fn id<T>(x: T) -> T { x }`；`Option::None`/空 `Map`/`Set` 常需标注。

## 2. 类型、字面量、转换

- 类型：`Int`(64 位) `Float`(f64) `Bool` `String`(UTF-8 字节) `Unit` `Never` `Array<T>` `Map<K,V>` `Set<T>` `Option<T>` `Result<T,E>` `Json` `Channel<T>` `JoinHandle` 等。
- 字面量：`0x`/`0b`/`0o`、`_`、`1_234.5e-2`；转义 `\n \t \r \0 \\ \" \' \xHH \u{...}`(不是 `\uXXXX`)。
- **无隐式转换**：`i.to_float()`、`f.to_int()`(向零截断)、`str(x)`、`int(s)`/`float(s)`(失败 panic)、`parse_int()`/`parse_float()` 返回 `Option`；`String` 无 `.to_int()`。
- 溢出回绕；`Int / 0`、`% 0`、越界、`unwrap` 失败 panic(stderr `panic: msg`,退出 101)；负除法向零截断(`-7/2 == -3`,`-7%2 == -1`)；移位量 0..63。
- Float 默认 15 位有效数字去尾零；格式串只支持 `{}`(无 `{:?}`/`{:.2f}`)；`panic(msg)` 只收 1 参。

## 3. 控制流与模式匹配

```hydrogen
struct P { x: Int, y: Int }
fn main() {
    var i = 0; while i < 3 { i += 1 }
    let x = if i == 3 { 10 } else { 0 }
    for n in 0..3 { println("n={}", n) }
    let p = P { x: 0, y: 5 };
    let tag = match p {
        P { x: 0, y } if y > 3 => "y-big",
        P { x: 0, y: _ } => "y",
        P { x: _, y: _ } => "other",
    };
    if let Option::Some(v) = Option::Some(7) { println("v={}", v) }
    println("{} {}", x, tag)
}
```

- `match` 必须穷尽；分支 `pat => expr,`(块/末分支可省逗号)；支持守卫、or-pattern `p1 | p2`(内部不能绑定变量)、Int 范围 `1..=9`、结构体、数组模式 `[a, b, c]`；`if`/`match`/块是表达式。
- `for` 只接受 Int 范围、`Array`、`String`(按字节)、`Iterator`；不能 `for x in set`/`map`(用 `values()`/`iter()`)；循环体不能改被迭代的根数组(先 `a.slice(0, a.len())` 或 `for x in a.iter()` 快照)。

## 4. Option、Result 与 `?`

```hydrogen
fn twice(x: Result<Int, String>) -> Result<Int, String> {
    let n = x?;
    Result::Ok(n * 2)
}
fn main() {
    println("{}", match twice(Result::Ok(21)) { Result::Ok(v) => v, Result::Err(e) => -1 });
    let o: Option<Int> = Option::None;
    println("{}", o.unwrap_or(0));
}
```

- `Option::Some/None`、`Result::Ok/Err`；`?` 只用于返回 Option/Result 的函数,容器与错误类型须匹配外层；无 `ok_or`/`unwrap_or_else`/`is_some_and`。
- `Option`：`is_some` `is_none` `unwrap` `unwrap_or` `expect` `map` `and_then`；`Result`：`is_ok` `is_err` `unwrap` `unwrap_err` `unwrap_or` `expect` `map` `map_err`。
- `panic(msg)`、`assert(cond[, msg])`、`exit(n)` 返回 `Never`。

## 5. 集合与迭代器

| 类型 | 常用方法 |
|---|---|
| `String` | `len` `is_empty` `trim` `split` `contains` `starts_with` `ends_with` `replace` `to_upper` `to_lower` `repeat` `parse_int` `parse_float` `slice` `chars` `iter` |
| `Array<T>` | `len` `is_empty` `push` `pop` `insert` `remove` `clear` `reverse` `sort` `contains` `first` `last` `slice` `join`(仅 `Array<String>`) `map` `filter` `reduce(init,f)` `any` `all` `find` `iter` |
| `Map<K,V>` | `len` `is_empty` `insert` `get` `contains_key` `remove` `clear` `keys` `values` `iter` |
| `Set<T>` | `insert()->Bool` `remove()->Bool` `contains` `len` `is_empty` `clear` `values` `iter` |

- 修改方法要求 `var` 位置(对 `let`/参数调用报 H0303)；`let b = a; a.push(4)` 后 `b` 不变(值语义深拷贝)。
- `Set` 插入顺序/去重/线性扫描；`Set { ... }`/`Set::new()`/`Set::new::<T>()`；`Map` 顺序未指定；`Set` 在 ARM64/x86_64 Linux 可用,Windows 拒绝。
- 迭代器(快照/惰性)：`next()` 需 `var` 位置；适配器 `map filter filter_map take skip zip enumerate chain rev`；消费 `collect count any all find fold(init,f) last nth`；`rev` 急切,`collect` 仅 `Array`。
- 字符串按 UTF-8 **字节**：`len()` 字节数,`s[i]` 单字节 `String`,`slice`/`split`/`chars()` 按字节。
- 闭包 `|x: Int| x + 1` 按值捕获、捕获只读；独立闭包需参数类型,`.map(|x| x * 2)` 可推断；赋值/传参/返回/捕获深拷贝,共享可变用 `Mutex`/`Atomic*`/`Channel`。

## 6. 模块、项目与入口

- `import "lib.hydro"` 相对当前文件；顶层声明合并为**扁平命名空间**(无命名空间/别名,同名冲突报错,重复 import 去重)。
- 项目 `hydrogen.toml`：`[package] name/version/entry`、`[dependencies]`、`[ffi] includes/libs`、`[ffi.abi]`；`new`/`init`；无参数 `run/build/check/test` 用最近项目,入口 `src/main.hydro`,输出 `target/<name>`。
- `args()[0]` 是编译器缓存的生成二进制路径(如 `.hydrogen/run/...`)；程序参数从 `args()[1]` 起；另有 `env`/`read_line`/`read_file`/`write_file`/`exec`/`clock`/`now_ms`/`sleep_ms`。

## 7. unsafe、裸指针、原子与并发

```hydrogen
fn main() {
    var x: Int = 100
    unsafe {
        let p: *mut Int = addr_of_mut(x)
        *p += 1
        let bytes: *mut Bool = p as *mut Bool
        println("{} {} {}", x, (*bytes).to_int(), (*bytes.byte_add(1)).to_int())
    }
}
```

- 裸指针来自 `addr_of`/`addr_of_mut`、`0 as *const T`、整数/指针 `as`；解引用、指针算术、`read/write/read_volatile/write_volatile`、调用 `unsafe fn`、`raw_alloc`/`raw_free` 须在 `unsafe {}`/`unsafe fn` 中(否则 H0700)；无 `&x`/引用；无空指针/边界/对齐/生命周期检查。
- `*mut Bool` 是 1 字节视图：`(*p).to_int()` 返回原始字节值(如 `100`),不是 0/1。
- 原子：`Atomic*` + `load/store/swap/compare_exchange(_weak)/fetch_*`，`Ordering::Relaxed|Acquire|Release|AcqRel|SeqCst`(load 不能 Release、store 不能 Acquire,非法组合 H0701)。
- `Mutex::new`/`lock`/`with`；guard 的 `set` 需 `var g`；`unlock()` 手工(无 Drop)；`RwLock`/`Condvar`/`Once` 类似；`spawn` 返回 `JoinHandle`,`join()` 重抛 worker panic；`channel()`/`channel(n)`、`send/recv/try_send/try_recv/close`。

## 8. 标准库、JSON 与 FFI

- 标准库(导入相对当前文件,如仓库根 `"stdlib/..."`)：`regex`：`Regex::new/is_match/find/find_all/replace_all/group_count`、`Match { start, end }`(按字节)；`datetime`：`from_unix_ms/to_unix_ms/parse_iso8601/format_iso8601/now_utc`(UTC)；`log`：`Logger::new(LogLevel::Info)/stderr/with_sink/with_timestamps`、`log_debug/info/warn/error`；`httpc`：`parse_url/build_request/parse_response/http_get/http_post`(无 TLS)。
- 内建 JSON：`json_parse`/`json_stringify`/`json_stringify_pretty`/`json_null|bool|int|float|string|array|object`；`Json`：`is_*`/`as_*`/`get`/`at`/`len`/`to_string`/`to_pretty`。

```hydrogen
extern "C" fn strlen(s: String) -> Int;
extern "C" fn sin(x: Float) -> Float;
#[link_name = "abs"]
extern "C" fn c_abs(x: Int) -> Int;
fn main() {
    println("{} {} {}", strlen("hello"), (sin(PI / 2.0) * 1000.0).to_int(), c_abs(-7))
}
```

- FFI：`extern "C" fn f(...) -> T;`(Linux 另有 ARM64 `aapcs64`/x64 `sysv`)+`#[link_name = "c_symbol"]`；仅 `Int/Float/Bool/String`；不支持 C `float`、按值结构体/枚举、回调、数据符号、变参封装；仅主线程；含 `extern` 的程序为动态 ELF。
- FFI 需至少一个 `--include <h>` 或 `[ffi] includes`（即使 `strlen`/`sin`），否则 build/run 报 `requires at least one header`（H0600；`check` 不查）；`--link <lib>`/`[ffi] libs`。

## 9. CLI、诊断与限制

```text
hydrogen run f.hydro [--target ...] [--include h --link lib] [-- args...]
hydrogen build f.hydro -o out   hydrogen check f.hydro [--message-format=json]
hydrogen config list|get K|set K V|unset K|path   # 编译器设置（1.6.0）
hydrogen test [file|dir]  hydrogen fmt [--check]  hydrogen doc [--format markdown|json]
hydrogen explain <code|topic>  hydrogen tour [--self-test]  hydrogen doctor
hydrogen new <name> --template basic|cli|lib  hydrogen init  hydrogen lsp
```

- 诊断：`path:line:col: error: [Hxxxx] msg` + 源码行 + `^` + `= help:`；`--message-format=json` 每条诊断一行 JSON 到 stderr（字段见 `docs/DIAGNOSTICS.md`）。
- 编译器设置（1.6.0）：`hydrogen config list|get KEY|set KEY VALUE|unset KEY|path`；键 `lang`（en/zh-CN）、`color`（auto/always/never）、`default-target`（auto/aarch64-linux/x86_64-linux/x86_64-windows）、`message-format`（human/json）；优先级 `--lang`/`--color`/`--default-target` > `HYDROGEN_*` 环境变量 > `hydrogen.toml [compiler]` > 全局配置 > 默认。`lang=zh-CN` 时诊断与 `hydrogen help`/子命令 `--help` 均为中文（1.6.1）。详见 `docs/SETTINGS.md`。
- `hydrogen help` 总览；`run/build/check/test/new --help` 报 unknown option(exit 2),`fmt/doc/explain/tour/doctor --help` 可用；失败退出码 1、用法 2、panic 101。
- 原生后端唯一；`--emit-cpp`/`--backend=cpp|auto` 已移除；`--release` 无操作；`-g` 仅 aarch64-linux。
- `--target` 默认宿主(Linux:aarch64/x86_64-linux；Win:x86_64-windows 可 run/test)；异平台产物只可 build；ARM64:x86_64-linux run/test 需 `HYDROGEN_QEMU=qemu-x86_64-static`；Win 拒绝 `Set`/数组模式/原子/同步/系统钩子（H0802），支持 unsafe/裸指针/线程/Channel/TCP/FFI；`check` 与目标无关。
- 无引用/异常/宏/`async`/`impl Trait`/自定义 Iterator/运算符重载/`HashSet`；`Map` 键限 `Int/Float/Bool/String`。
- **GC**：保守标记-清除+空闲链表(ARM64/x64/Windows)。单线程不可达堆块回收复用；**不回收**线程栈(1 MiB mmap)/区域映射/`raw_alloc` 块；worker 存活/`raw_alloc`/自定义分配器时禁用；范例 `examples/gui_demo.hydro`；`raw_free` 非通用管理。
