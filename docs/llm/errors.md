# H 常见错误与修复对照（实测）

> 面向编码 Agent 的“看到报错怎么办”手册。消息文本与诊断码均来自 2026-12-26 的 1.2.0 集成版 `hydrogen`（仓库 `build/hydrogen`，1.2.0，md5 `4d4923bf…`，构建 18:32；含 GC 对齐守卫与最终分类器），用 `check`/`build`/`run`/`test` 实测；同一份输入可用以下命令复现：
>
> ```bash
> hydrogen check bad.hydro                    # 人类可读诊断
> hydrogen check bad.hydro --message-format=json   # stderr 单行 JSON
> hydrogen explain H0200                      # 该码的说明/修法
> ```
>
> 诊断码只按错误类别稳定，**同一消息的归类可能随集成版变化**；请优先读 `message` 与 `= help:`，再用 `explain` 求细节。若代码与本文不一致，以当前二进制的实测为准，并向 lead 报告。

## 1. 诊断长什么样

人类可读格式（stderr，退出码 1）：

```text
path.hydro:2:18: error: [H0200] type mismatch: expected Int, found String
      let x: Int = "hi"
                   ^
  = help: types must match exactly; use to_float()/to_int()/str() conversions
```

`--message-format=json`（或 `--message-format json`，用于 `check`/`build`/`run`/`test`）把每条诊断作为**一行 JSON** 写到 stderr，stdout 与退出码不变：

```json
{"severity":"error","code":"H0200","title":"类型不匹配（type mismatch）","message":"type mismatch: expected Int, found String","file":"/abs/path/bad.hydro","line":2,"column":18,"source":"    let x: Int = \"hi\"","help":"types must match exactly; use to_float()/to_int()/str() conversions"}
```

字段：`severity`(目前恒 `error`)、`code`、`title`(中文短标题)、`message`(原始消息)、`file`/`line`/`column`(1 基)、`source`(出错源码行，可空)、`help`(一行修法)。一次运行可能输出多行，逐行解析；运行时 panic **不是** JSON 诊断。

运行时 panic：stderr `panic: <msg>`，退出码 101；`hydrogen test` 把失败测试记为 stderr `test <name> ... FAILED: <msg>`，汇总在 stdout，退出码 1。

## 2. 速查表

| 码 | 典型触发 | 第一条修法 |
|---|---|---|
| `H0001` | 文件/import 找不到 | 路径相对当前文件；查 `.hydro` 扩展名、`hydrogen.toml` |
| `H0002` | CLI 用法错误 | 用 `hydrogen help`；注意程序参数放 `--` 后 |
| `H0101` | 非法字符（如 `@`） | 检查拼写/运算符；H 无宏和 `&` 引用 |
| `H0102` | 字符串/注释未闭合 | 补 `"` 或 `*/` |
| `H0103` | 缺少分隔符/期望 token | 看 caret 位置；如 `\u{...}` 需花括号 |
| `H0104` | 非法字面量/转义 | 修数字或 `\xHH`/`\u{...}` |
| `H0200` | 类型不匹配 | 无隐式转换；用 `.to_float()`/`.to_int()`/`str()`/`int()` |
| `H0201` | 运算符不适用 | 两边类型/种类一致；字符串只用 `+` |
| `H0202` | 参数/占位符数量不对 | 数 `{}`；`panic` 只收 1 个参数 |
| `H0203` | `?` 错误类型不匹配 | 让返回类型与 `?` 的 Err/None 一致 |
| `H0204` | 值不可格式化/容器元素类型不合规 | 可打印类型；`Map` 键限四种基本类型；`Set` 元素须可比较可克隆 |
| `H0300` | 未知标识符/类型 | 检查拼写、声明、import、作用域 |
| `H0301` | 没有该字段/方法/关联项 | 查 SPEC/STDLIB 的方法表；注意 `String` 无 `.to_int()` |
| `H0302` | 重复定义 | 改名或合并；函数/类型/方法不能重名 |
| `H0303` | 绑定只读 | 用 `var`；参数/`self`/模式绑定/闭包捕获不能改 |
| `H0304` | 保留名/位置非法 | 改名（`Map`/`Set`/`String` 等保留）；`break` 放循环内 |
| `H0400` | `match` 未穷尽 | 补 `_` 或覆盖全部变体/范围 |
| `H0401` | 不可达分支 | 删掉 catch-all 后的分支 |
| `H0402` | 模式类型/绑定错误 | 模式与值类型一致；绑定不能重名；or-pattern 不绑定 |
| `H0403` | `for`/range 用法错误 | 只能迭代 Array/String/range/Iterator；不能边迭代边改根数组 |
| `H0500` | trait 实现/约束错误 | 补方法、签名带 `self`、满足 `T: Trait` 约束 |
| `H0501` | trait 非对象安全 | `dyn Trait` 不能有泛型方法/关联类型/`Self` 参数或返回 |
| `H0502` | 递归值类型 | 用 `Box<T>` 打断值包含环 |
| `H0503` | 泛型/类型参数错误 | 补/删类型实参；泛型 trait 参数与泛型别名不支持 |
| `H0600` | `extern`/ABI/FFI 声明错误（含缺 header） | 只用 `extern "C"`（Linux 另有 aapcs64/sysv）；extern 不能有函数体；补 `--include` |
| `H0601` | 属性/系统钩子错误 | 每个钩子最多一个；签名精确；`repr` 只用于结构体 |
| `H0700` | unsafe/裸指针用法错误 | 把解引用/指针算术/`unsafe fn` 调用放进 `unsafe` 块或函数 |
| `H0701` | 原子内存序/同步用法错误 | load 不用 Release、store 不用 Acquire；`Condvar.wait` 传 `MutexGuard` |
| `H0801` | 超出编译器限制 | 拆表达式/减少嵌套或递归（如 512 层表达式） |
| `H0802` | 当前目标/后端不支持 | 换回默认/ARM64 目标或避开特性（Windows 拒绝项见 §3.8） |
| `H0900` | 未分类（含分类器缺口） | 看消息；可报告 lead；见 §4 |
| `H0901` | 宿主/子进程运行错误 | 检查 `HYDROGEN_QEMU` 与目标（当前 CLI 常直接打印 `hydrogen: cannot run ...`） |

## 3. 逐码对照（真实消息 + 最小正/误例）

### 3.1 文件、命令行与词法：H0001 / H0002 / H0101–H0104

**H0001 文件/导入**

```text
error: [H0001] cannot resolve import 'nope.hydro'
  = help: check the path, import location, or hydrogen.toml entry
```

`import` 相对**当前文件**；先查拼写与相对路径。缺失输入文件报 `file not found`（无源码位置）。

**H0002 命令行用法**

当前 CLI 直接打印 `hydrogen: unknown run option '--bogus'`（退出码 2）或 `hydrogen: error: unknown target 'sparc' ...`（退出码 1），**不带 `[H0002]`**；H0002 是分类表/`explain` 中的类别。程序参数须放在 `--` 之后；`run/build/check/test/new --help` 不是合法选项。

**H0101 非法字符**

```text
error: [H0101] unexpected character '@'
  = help: unexpected token/character; check delimiters and keywords near the caret
```

如 `let y = x @ 2;`：H 没有 `@` 运算符，改成合法运算。H 也没有宏（`println!` 会报错）、没有 `&x` 引用（`&` 位与运算符只在表达式位置）。

**H0102 未闭合字面量**

```text
error: [H0102] unterminated string literal
  = help: close the string or block-comment literal
```

**H0103 缺少分隔符/期望 token**

```text
error: [H0103] expected '{' after \u
error: [H0103] expected top-level declaration, found 'let'
error: [H0103] expected expression, found ';'
error: [H0103] expected ')', found '}'
  = help: a delimiter or keyword is missing before this point
```

误：`let x = "\u00e9";` → 正：`let x = "\u{00e9}";`（Unicode 转义必须写 `\u{...}`，1–6 位十六进制）。顶层只能放声明：`fn main() {}` 后写 `let y = 2;` 会报 `expected top-level declaration, found 'let'`。`&x` 不是 H 语法（无引用），报 `expected expression, found '&'`。当前集成版把解析器的 `expected X, found Y` 归入 H0103。

**H0104 非法字面量/转义**

```text
error: [H0104] invalid integer literal
error: [H0104] invalid \u escape in string
error: [H0104] invalid \x escape in string
```

误：`0xZZ`、`"\u{zz}"`、`"\xZZ"`。正：`0xFF`、`"\u{00e9}"`、`"\x41"`；字符串还支持 `\'`。

### 3.2 类型与调用：H0200–H0204

**H0200 类型不匹配**

```text
error: [H0200] type mismatch: expected Int, found String
  = help: types must match exactly; use to_float()/to_int()/str() conversions
```

误：`let x: Int = "hi"`。正：`let x: Int = "hi".len()`（或 `42`）。H **没有隐式数值转换**：`Int`/`Float` 不混用，`if` 条件必须 `Bool`；用 `i.to_float()`、`f.to_int()`（向零截断）、`str(x)`、`int(s)`/`float(s)`（失败 panic）、`s.parse_int()`（返回 `Option`；`String` 没有 `.to_int()`）。

同一码还会接住部分解析/分类器错配（实测）：`expected top-level declaration, found 'let'`（顶层写语句）、`expected expression, found ';'`、`expected ')', found '}'`、`expected expression, found '&'`（`&x` 不是 H 语法）。看到 H0200 先读消息文本，不要只信码。

**H0201 运算符/操作数**

```text
error: [H0201] operator '-' requires matching Int or Float operands, found String and String
  = help: operator not defined for these operands; convert values first
```

误：`"a" - "b"`。正：`1 - 2` 或 `"a" + "b"`。`+` 对 `String` 是拼接；相等 `==` 要求可比较类型；函数值/`Iterator` 不能比较。

**H0202 参数个数 / 格式占位符**

```text
error: [H0202] format string expects 2 argument(s), got 1
error: [H0202] function 'f' expects 1 argument(s), got 2
error: [H0202] invalid format string: unmatched '{'
error: [H0202] builtin 'panic' expects 1 argument(s), got 2
```

误：`println("{} {}", 1)`、`f(1, 2)`（`fn f(a: Int)`）、`println("{:?}", 1)`、`panic("boom {}", 3)`。正：`println("{} {}", 1, 2)`、`f(1)`、`println("{}", 1)`、`panic("boom")`。格式串只支持 `{}` 与 `{{`/`}}`，**不支持 `{:?}`、`{:.2f}` 等说明符**；`panic` 只收一个参数，需要格式化时先 `format("...", ...)` 再 `panic(msg)`。

**H0203 `?` 错误类型不匹配**

```text
error: [H0203] '?' error type mismatch: Result error type is Int but enclosing function returns Result<Int, String>
  = help: make the error type match the function return type, or use match
```

误：`fn f(x: Result<Int, Int>) -> Result<Int, String> { let y = x?; Result::Ok(y) }`。正：把外层 Err 改成 `Int`，或 `let y = x.map_err(|e| "bad: " + str(e))?;`。`?` 只能用于返回 `Option`/`Result` 的函数，容器与错误类型必须匹配；`?` 用在 `Int` 上报 H0900（`'?' requires an Option or Result value, found Int`）。

**H0204 值不可格式化/容器类型要求**

```text
error: [H0204] value of type Mutex<Int> cannot be formatted
error: [H0204] map key type must be Int, Float, Bool, or String (got P)
error: [H0204] Set element type must be equality-comparable and cloneable (got Mutex<Int>)
```

误：`println("{}", mutex)`；`let m: Map<P, Int> = Map {};`；`let s: Set<Mutex<Int>> = Set::new();`。正：打印 `mutex.lock().get()`；`Map<String, Int>`；`Set<Int>`。`Map` 键只用四种基本类型；`Set` 元素须可比较且可克隆（拒绝函数/Iterator/Channel/Mutex/Atomic 等）。`join()` 用于 `Array<Int>` 时当前归 H0900（`join() requires an Array<String>, found Array<Int>`）。

### 3.3 名字与可变性：H0300–H0304

**H0300 未知标识符/类型**

```text
error: [H0300] unknown identifier 'y'
error: [H0300] unknown type 'Foo'
  = help: unknown name: check spelling, imports, or scope
```

先查拼写/作用域/`import`；`if let`/`while let`/`match` 的绑定只在对应分支/块内可见。**H 的字符串没有 `.to_int()`**（报 H0301），用 `int(s)` 或 `s.parse_int()`。

**H0301 无此字段/方法**

```text
error: [H0301] struct 'P' has no field 'y'
error: [H0301] no method 'to_int' on type 'String'
  = help: no such field/method/associated item; check the type's docs
```

误：`p.y`（结构体只有 `x`）；`"1_000".to_int()`。正：`p.x`；`int("1000")` 或 `"1000".parse_int()`。方法表见 `docs/llm/cheatsheet.md` §5 与 `docs/SPEC.md` §8。

**H0302 重复定义**

```text
error: [H0302] duplicate function 'f'
error: [H0302] duplicate type name 'P'
```

函数/类型/方法不能重名；重命名或合并。结构体字段也不能重名。

**H0303 只读绑定**

```text
error: [H0303] cannot mutate assignment target: 'x' is immutable
  = help: binding is immutable: declare with 'var' or copy first
```

`let x = 1; x = 2;` → 改 `var x = 1;`。同样规则适用于：

- 函数参数：`fn f(x: Int) { x = 1; }`（参数只读；先 `var y = x;`）。
- `self`：`impl P { fn set(self) { self.x = 1; } }`（`self` 只读，且不支持 `var self`；返回新值，或用 `Mutex` 等共享句柄）。
- 模式绑定：`if let Option::Some(v) = o { v = 2; }`。
- 闭包捕获：`let f = || { x = 2; };`（闭包按值捕获，捕获变量只读）。
- 可变方法接收者：`let s: Set<Int> = Set::new(); s.insert(1);` 报 `cannot mutate receiver of mutating method 'insert': 's' is immutable`；用 `var s`。

**H0304 保留名/位置非法**

```text
error: [H0304] type name 'Map' is reserved
error: [H0304] type alias name 'Map' is reserved
error: [H0304] break is only allowed inside a loop
```

改掉保留类型名（`Int`/`Float`/`Bool`/`String`/`Unit`/`Never`/`Array`/`Map`/`Set`/`Option`/`Result`/`Channel`/`JoinHandle`/`Json`/`Box`/`Mutex` 等）；`break`/`continue` 放循环内。顶层 `let`/`return` 当前报 H0200（`expected top-level declaration, found ...`），不是 H0304。

### 3.4 模式与循环：H0400–H0403

**H0400 `match` 未穷尽**

```text
error: [H0400] non-exhaustive match; add a wildcard '_' arm or cover every case
  = help: match is not exhaustive: add missing arms or a '_' arm
```

误：只写 `Color::Red => ...`。正：补齐 `Color::Green` 或加 `_ => ...`。带 guard 的分支不计入穷尽性；Int 范围需要覆盖所有值或加 `_`。

**H0401 不可达分支**

```text
error: [H0401] unreachable match arm after a catch-all pattern
```

`_ => ...` 之后不能再有分支；删掉或调整顺序。

**H0402 模式类型/绑定错误**

```text
error: [H0402] string pattern cannot match value of type Int
error: [H0402] array pattern cannot match value of type Int
error: [H0402] duplicate pattern binding 'x'
```

模式必须与值类型一致；数组模式只匹配 `Array`（Windows 目标不支持）；or-pattern 内不能绑定变量（`Some(x) | None` 报错，改为两个分支或先 `match`）。

**H0403 for / range / 迭代期间修改**

```text
error: [H0403] range expressions are only allowed directly in for loops
error: [H0403] for loop expects an Array, String, or range (or an Iterator), found Int
error: [H0403] cannot mutate receiver of mutating method 'push': 'a' is being iterated over by an active for loop
```

误：`let r = 0..5;`；`for x in 5 {}`；`var a = [1,2,3]; for x in a { a.push(x); }`。正：range 直接写在 `for i in 0..5`；迭代 `Array`/`String`/`Iterator`；需要改根数组时先复制 `let copy = a.slice(0, a.len());`（或 `for x in a.iter()` 快照）。`for x in set`/`map` 也不允许（用 `values()`/`iter()`）。

### 3.5 trait 与泛型：H0500–H0503

**H0500 trait 实现/约束**

```text
error: [H0500] trait impl for 'T' is missing method 'f'
error: [H0500] type 'P' does not implement trait 'Show' required by 'T'
error: [H0500] trait method 'show' must take self
```

补齐 trait 方法、签名（首参 `self`）与返回类型；泛型调用处必须满足约束（或给 `P` 实现 `Show`）。同一消息还可能是 `method 'alloc' return type does not match trait signature`、`ambiguous trait method`。

**H0501 trait 非对象安全**

```text
error: [H0501] trait 'T' is not object safe: method 'f' is generic; a trait object cannot dispatch to a generic method
  = help: trait is not object-safe for dyn Trait; use generics or change the trait
```

`dyn Trait` 不能包含泛型方法、关联类型、或签名里出现 `Self`（除接收者）；改用泛型参数 `fn g<T: T>(x: T)` 或改成非泛型方法。

**H0502 递归值类型**

```text
error: [H0502] recursive value type is not supported (break the cycle with Box<T>)
  = help: recursive value type: break the cycle with Box<T>
```

误：`struct Node { next: Node }`。正：`struct Node { value: Int, next: Option<Box<Node>> }`。`Box<T>`、`Iterator<T>`、`Channel<T>`、同步句柄可打断值包含环。

**H0503 泛型/类型参数**

```text
error: [H0503] type 'Option' expects 1 type argument(s), got 2
```

误：`Option<Int, Int>`。正：`Option<Int>`。泛型类型实参靠推断；`Option::None`、空 `Map`/`Set` 常需类型标注。消息还可能是 `cannot infer type parameter`、`generic traits are not supported yet`。

### 3.6 FFI、属性与系统钩子：H0600 / H0601

**H0600 extern / ABI 声明**

```text
error: [H0600] unknown extern ABI 'stdcall' (supported: "C", "aapcs64", "sysv", "win64")
error: [H0600] extern functions cannot have a body
error: [H0600] attribute '#[link_name]' is only supported on extern functions
error: [H0600] native backend: extern function 'strlen' requires at least one header (use --include <header> or [ffi] includes in hydrogen.toml)
```

只用支持的 ABI 字符串；`extern "C" fn f(...) -> T;` 不能带函数体；`#[link_name = "c_symbol"]` 只放在 `extern` 声明前；FFI 必须至少一个 `--include`/`[ffi] includes`（即使 `strlen`/`sin`）；该检查只在 build/run 生效，`check` 不报。x64 Linux 上 `extern "aapcs64"` 报 H0802（`x64 backend:` 前缀）。

**H0601 属性/钩子**

```text
error: [H0601] duplicate #[panic_handler] attribute (first handler is 'p1')
error: [H0601] panic handler 'on_panic' must have signature 'fn(String) -> Never'
error: [H0601] repr attributes are only supported on structs (not enums)
```

每个程序最多一个 `#[panic_handler]`/`#[global_allocator]`；panic handler 必须 `fn(String) -> Never`；`#[repr(...)]` 只用于结构体；`#[global_allocator]` 工厂必须无参并返回实现 `Allocator` 的具体类型。

### 3.7 unsafe、裸指针与原子：H0700 / H0701

**H0700 unsafe/裸指针**

```text
error: [H0700] dereferencing a raw pointer is unsafe and requires an unsafe block or unsafe fn
error: [H0700] calling unsafe function 'read' is unsafe and requires an unsafe block or unsafe fn
  = help: unsafe operation requires an unsafe block or unsafe fn
```

把 `*p`、`p + ...`、`p.read()`/`p.write()`、`p.read_volatile()`/`write_volatile()`、调用 `unsafe fn`、`raw_alloc`/`raw_free` 放进 `unsafe { ... }` 或 `unsafe fn`。取地址 `addr_of(x)`/`addr_of_mut(x)` 本身是安全操作；`&x` 不是 H 语法。指针转换 `p as Int`/`Int as *mut T`；无效/空/悬垂/未对齐解引用是 UB（无检查）。其他同码消息：`cannot cast 'String' to 'Int' (supported casts: ...)`、`addr_of requires a place expression`。

**H0701 原子内存序/同步**

```text
error: [H0701] invalid ordering for atomic load: 'Release' (load allows Relaxed, Acquire, or SeqCst)
error: [H0701] Condvar.wait expects a MutexGuard, found Int
  = help: invalid atomic ordering/sync usage; check SPEC atomics/sync rules
```

load 只允许 `Relaxed`/`Acquire`/`SeqCst`；store 只允许 `Relaxed`/`Release`/`SeqCst`；`compare_exchange` 的 failure 不能强于 success 且不能是 `Release`/`AcqRel`；`Condvar.wait(g)` 传 `m.lock()` 得到的守卫。`Atomic*` 的 `new/load/store/swap/compare_exchange(_weak)/fetch_*` 见 SPEC §14.5；同步原语见 SPEC §8。

### 3.8 目标/后端限制与其他：H0801 / H0802 / H0900 / 运行时

**H0801 超出编译器限制**

```text
error: [H0801] code is nested too deeply (limit 512)
```

表达式/嵌套过深、泛型实例化过多等；拆表达式或减少嵌套。多态递归（`fn grow<T>(x: T) { grow([x]) }`）在 build 时会是 `native backend: generic function instantiation type is nested too deeply (limit 32)...`，当前归 H0802（见 §4）。

**H0802 当前目标/后端不支持（`x64 backend:`/`native backend:` 前缀且消息含 not supported/unsupported）**

```text
error: [H0802] x64 backend: Set<T> is not supported by the x86_64-windows target yet
error: [H0802] x64 backend: array patterns are not supported by the x86_64-windows target yet
error: [H0802] x64 backend: atomic types/memory ordering are not supported by the x86_64-windows target yet
error: [H0802] x64 backend: variable 'm': type 'Mutex<Int>' is not supported by the x86_64-windows target yet
error: [H0802] x64 backend: no_std-style system hooks (panic handler, global allocator, raw_alloc/raw_free) are not supported by the x86_64-windows target yet
error: [H0802] x64 backend: extern "aapcs64" ABI is not supported for the x86_64-linux target (use extern "C" or extern "sysv")
error: [H0802] native backend: generic function instantiation type is nested too deeply (limit 32); recursive polymorphic recursion is not supported
```

修法：Windows 目标避开 `Set`/数组模式/原子/同步/系统钩子（或用默认 ARM64 目标）；x64 Linux 不用 aapcs64；避免多态递归（`fn grow<T>(x: T) { grow([x]) }`）。**`check` 与目标无关，可能返回 `ok:`；目标拒绝与 FFI header 检查发生在 `build`/`run`，所以验证必须 build/run。** FFI 缺 header 现在是 H0600（见 §3.6）。

**H0900 兜底（原先的缺口已归类）**

```text
error: [H0203] '?' requires an Option or Result value, found Int
error: [H0200] lambda parameter 'y' needs a type annotation
error: [H0200] join() requires an Array<String>, found Array<Int>
```

修法分别为：`?` 只用于 Option/Result；独立闭包写 `|y: Int| x + y`（传给已知函数类型的高阶方法时可推断）；`a.map(|x| x.to_string()).join(",")`。199 个 `compile_fail` 夹具当前 0 个 H0900；若仍看到 H0900，先按消息修，若是编译器内部错误附最小复现报告。

**运行时 panic 与 test 失败**见下节。

## 4. 分类器现状与文档偏差（实测，供维护者）

以下不是“正确设计”，而是当前集成版的实际行为；Agent 遇到时按消息文本修，不要卡在码上。

1. **H0802 只用于“后端前缀 + not supported/unsupported”**：Windows 拒绝项（Set/数组模式/原子/同步/系统钩子）、x64 ABI 不支持、多态递归深度归 H0802；FFI 缺 header 归 **H0600**（此行为在集成版之间变过，务必实测）。其余 `x64 backend:`/`native backend:` 消息按各自文本重新分类。
2. **H0203 正常命中**：`'?' error type mismatch: ...` 报 H0203（较早的集成版曾误归 H0200；当前以 H0203 为准）。
3. **解析器 `expected X, found Y` 归 H0103**（如 `expected ')' , found '}'`、`expected top-level declaration, found 'let'`、`expected expression, found '&'`）；顶层 `let`/`return` 因此是 H0103，不是 H0304。`expected '{' after \u` 也是 H0103。
4. **H0900 兜底**：原先的缺口已归类（闭包参数缺标注 → H0200；`?` 用在非 Option/Result → H0203；`join()` 类型不匹配 → H0200，消息含 `, found Array<Int>` 且为类型形态）；199 个编译失败夹具 0 个 H0900。仍遇 H0900 时 `--message-format=json` 的 `help` 显示“internal or uncategorized error”，先按消息修；若是编译器内部错误附最小复现报告。
5. **H0303 的闭包捕获消息是 `'x' is immutable`**（不是 `'x' is captured by value ...`）；for 循环中修改根数组归 **H0403**（消息含 `active for loop`）。
6. **CLI 用法错误不是 `[H0002]` 诊断**：直接 `hydrogen: ...`（未知选项 exit 2；未知目标/`--emit-cpp` exit 1）。跨目标 `run`（PE 或缺少 `HYDROGEN_QEMU`）也是 `hydrogen: cannot run ...`（H0901 类别）。
7. README/SPEC/STDLIB 文档偏差已由 lead 同步修正：`\u{...}`/`\xHH`/`\'` 转义与 `0x`/`0b`/`0o`/`_` 字面量；`Set<T>`/迭代器方法表（README §4.15）；`self` 只读（`self.x = ...` 报 H0303）；`Set<T>` 在 x86-64 Linux 支持（仅 x86-64 Windows 拒绝）；Windows 已支持 TCP/DNS/IPv6（Winsock2）、unsafe/裸指针/volatile/布局/repr、线程/Channel；GC 新语义见 SPEC §11.1。

## 5. 运行时 panic 与测试失败

所有未捕获 panic：stderr `panic: <msg>`，退出码 **101**；`hydrogen test` 捕获单个测试的 panic 并继续。常见消息（实测）：

| 消息 | 触发（最小） | 修法 |
|---|---|---|
| `array index out of bounds` | `let a = [1,2,3]; a[5]` | 检查下标/`len()`；用 `get`/迭代器或先判界 |
| `string index out of bounds` | `"abc"[5]` | 同上；String 是字节索引 |
| `division by zero` | `1 / 0` | 除前判 0；用 `Option`/`Result` 表达 |
| `modulo by zero` | `5 % 0` | 同上 |
| `shift count out of range (expected 0..63)` | `1 << 64` | 移位量限制 0..63 |
| `remove index out of bounds` | `var a=[1,2,3]; a.remove(5)` | 检查下标 |
| `unwrap() called on None` | `(Option::None: Option<Int>).unwrap()` | `unwrap_or`/`match`/`?`；只对确定 `Some` 用 `unwrap` |
| `unwrap_err() called on Ok` | `Result::Ok(1).unwrap_err()` | 用 `match`/`is_err` 再取错误 |
| `expect` 的消息（如 `need a value`） | `o.expect("need a value")` | 同 unwrap；消息即传入字符串 |
| `assertion failed` | `assert(1 == 2)` | 修条件；可加自定义消息 `assert(cond, "msg")` |
| 自定义 assert 消息（如 `one is not two`） | `assert(1 == 2, "one is not two")` | 同上 |
| `key not found` | `let m: Map<String,Int> = Map {}; m["missing"]` | 用 `m.get(k)`/`contains_key` |
| `invalid Int string: "1_000"` | `int("1_000")` | `int(s)` 失败 panic；先校验或用 `s.parse_int()`（也返回 None for 下划线/0x） |
| `invalid Float string: "x"` | `float("x")` | 用 `s.parse_float()` |
| `Float value is out of Int range` | `1e300.to_int()` | 先检查范围；非有限值/越界 panic |
| `filled_array count must be non-negative` | `filled_array(0, -1)` | 负 count 非法 |
| `send() on a closed channel` | `ch.close(); ch.send(1)` | 关闭后不再发送；接收端消费已排队值 |
| `cannot lock a Mutex already held by this thread` | 同线程二次 `m.lock()` | 不重入；用 `try_lock` 或调整锁范围 |
| `not enough arguments for format string` | 变量格式串 `let f="{} {}"; println(f, 1)` | 变量格式串在运行时检查；补参数或改用字面量格式 |
| worker panic 在 `join()` 重抛（如 `worker failed`） | `let h = spawn(|| panic("worker failed")); h.join();` | 在 worker 内处理错误或让主线程捕获；join 会重新 panic（退出 101） |

`Int` 溢出**不** panic 而是回绕：`9223372036854775807 + 1` 打印 `-9223372036854775808`；负除法向零截断：`-7/2 == -3`、`-7%2 == -1`、`7%-2 == 1`。

`hydrogen test` 失败示例（stdout 汇总、stderr 失败行，退出码 1）：

```text
# stdout
== tests/test_blocks/t.hydro ==
test ok ... ok
1 passed, 2 failed
# stderr
test fails ... FAILED: math is broken
test panics ... FAILED: boom
1 test file(s) failed
```

## 6. 推荐修复流程

1. 先修**最早**一条错误（同一根因常触发后续多条）；运行 `hydrogen check f.hydro` 或 `build`（目标/FFI 检查需 build/run）。
2. 需要机器可读时：`hydrogen check f.hydro --message-format=json 2> diag.ndjson`，逐行取 `code`/`message`/`line`/`column`。
3. `hydrogen explain <code>` 看该类别的原因与修法；`hydrogen explain <topic>` 看 `mutability`/`strings`/`memory`/`ffi` 等主题。
4. 对照本文与 `docs/llm/cheatsheet.md` 的最小正例改；一次只改一个根因。
5. 改完重新 `check`、`run`/`test`（必要时 `build --target=...`），再 `hydrogen fmt`（提交前 `fmt --check`）。
6. 仍报 H0900/内部错误：保留最小复现（文件 + 完整命令 + 二进制版本/`doctor` 输出）报告 lead。
