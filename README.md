# Hydrogen (H)

**Hydrogen（H）是一个轻量、静态类型、无追踪 GC、AOT 编译的通用编程语言。**
编译器用 C++20 从零实现，提供两个后端：

- **C++ 后端（默认，完整语言）**：生成 C++20 代码并调用系统 C++ 编译器，覆盖全部语言特性与性能优化；按计划将作为过渡参考后端被原生后端取代并最终删除；
- **自研原生后端（`--backend=native`，ARM64）**：直接生成 AArch64 机器码、ELF64 可执行文件和纯系统调用运行时，**不调用 C/C++ 编译器、汇编器、链接器**；无 `extern` 的程序生成完全自包含的静态可执行文件（不依赖 libc/libm），含 `extern` 的程序生成动态链接 ELF 以调用 C/C++ 库。覆盖完整核心语言、并发（线程/Channel）、C/C++ FFI、JSON/文件/环境/时间/进程/TCP 与 `test` 模式（见 4.20）。

> 版本：0.5.0-dev（预开发，未发布；完全成型前保持 0.x，不发布 1.0.0）
> 版本策略：旧 1.0.0→0.2.0、1.1.0→0.3.0、1.2.0→0.4.0；0.1.0 不变。历史 0.1.0/0.2.0 源码快照未保留，GitHub 仅保留版本记录页；所有发布均为 pre-release。
> 源码仓库：https://github.com/XiaxiaStudio/hydrogen
> 编译器：`build/hydrogen`（C++20，release 构建约 1.8 MB）
> 测试：主干 `0.5.0-dev` 当前 291 项端到端检查全部通过（`0.4.0` 基线为 249 项）；另有原生编译失败探针、运行时模块自测（含线程/FFI/网络/FFI 阶段二）、ASan/UBSan、fuzz 冒烟与差分审计（0.5.0-dev 统一刷新中）

---

## 1. 快速开始

```bash
cd hydrogen
make                    # 构建编译器 build/hydrogen
make test               # 运行端到端测试套件（249 项）
make examples           # 运行 examples/ 下的示例
make bench              # 运行基准测试（H / C++ / Go / Java / Python / Node.js + 原生后端）
make test-sanitize      # ASan/UBSan 检查（编译器 + 生成代码 + 原生后端构建）
make fuzz               # 确定性 fuzz 冒烟测试

./build/hydrogen run examples/hello.hy
./build/hydrogen run examples/fizzbuzz.hy
./build/hydrogen build examples/hello.hy -o hello --release
./build/hydrogen run examples/http_server.hy 8080      # HTTP 服务（Ctrl-C 退出）
./build/hydrogen run examples/http_client.hy 127.0.0.1 8080 /
./build/hydrogen run examples/hello.hy --backend=native # 自研原生后端（ARM64）
```

项目模式（详见第 5 节）：

```bash
./build/hydrogen new myapp
cd myapp
../build/hydrogen run
../build/hydrogen build --release     # 输出 target/myapp
../build/hydrogen test
../build/hydrogen fmt --check
```

一个最小的 H 程序：

```hydrogen
fn main() {
    println("Hello, Hydrogen!")
}
```

带结构体、泛型、模式匹配和错误处理的例子：

```hydrogen
struct Point { x: Float, y: Float }

enum Shape {
    Circle(Float),
    Rect(Float, Float),
}

fn area(s: Shape) -> Float {
    match s {
        Shape::Circle(r) => PI * r * r,
        Shape::Rect(w, h) => w * h,
    }
}

fn parse_div(a: String, b: String) -> Result<Int, String> {
    let x = a.parse_int().unwrap_or(0)
    if b.parse_int().unwrap_or(0) == 0 {
        return Result::Err("division by zero")
    }
    Result::Ok(x / b.parse_int().unwrap_or(1))
}

fn main() {
    println("area = {}", area(Shape::Circle(2.0)))
    match parse_div("12", "3") {
        Result::Ok(v) => println("ok = {}", v),
        Result::Err(e) => println("error = {}", e),
    }
}
```

---

## 2. 当前状态（0.5.0-dev，预开发）

> `0.5.0-dev` 相对 `0.4.0` 的新增与变化：trait 默认方法、有界 Channel + `try_send`/`len`、TCP DNS/IPv6 连接、FFI 阶段二（头文件 ABI/原型校验/DSO 校验/SONAME/RUNPATH）、LSP 补全/文档符号/局部重命名、Array<Bool> 字节紧凑表示、运行时字复制/基数排序、闭式循环/递归 shrink-wrap/循环倒置/范围 for/寄存器提升等性能优化；测试 291 项通过。**下文第 2–9 节与基准细节仍以 `0.4.0` 发布内容为主，`0.5.0` 正式发布时会统一刷新**；新增内容以 [CHANGELOG 0.5.0-dev](docs/CHANGELOG.md) 为准。

已经实现并测试：

- **语言核心**
  - 词法/语法分析、错误诊断（文件:行:列 + 源码片段 + 插入符）
  - 静态类型检查、局部类型推断、泛型单态化/实例化、trait 静态分派
  - 基本类型：`Int`（64 位有符号）、`Float`（64 位双精度）、`Bool`、`String`、`Unit`、`Never`、`Json`
  - 复合类型：`Array<T>`、`Map<K, V>`、`struct`、`enum`（带负载）、`Option<T>`、`Result<T, E>`、`Channel<T>`、`JoinHandle`、函数类型
  - 不可变默认（`let`）、可变变量（`var`）、赋值/复合赋值、可变性检查
  - 函数、递归、泛型函数、泛型结构体/枚举、泛型方法、静态方法
  - 闭包、高阶函数、函数值、lambda、闭包按值捕获
  - `if`/`else` 表达式、`while`、`for`（`a..b`、`a..=b`、数组、字符串）、`loop`、`break`、`continue`
  - `match` 表达式、嵌套模式、穷尽性检查、不可达分支检查
  - `?` 操作符（Option / Result）
  - `trait` 声明、`impl Trait for Type`、泛型约束、trait 静态分派（无 `dyn Trait`）
  - 模块：`import "path"` / `import name`，递归加载，扁平命名空间
  - 常量、类型别名、`test "name" { ... }` 测试块
- **系统与并发能力**
  - 线程：`spawn(fn)` → `JoinHandle`、`join()`；线程内 panic 在 `join()` 时重新抛出
  - channel：`Channel<T>`（`send`/`recv`/`try_recv`/`close`/`is_closed`/`is_empty`），支持多生产者
  - C FFI：`extern "C" fn name(params) -> Ret;`，支持 `Int`/`Float`/`Bool`/`String` 参数与返回值；通过 `--include`/`--link` 或 `hydrogen.toml` 的 `[ffi]` 提供头文件与链接库
  - 标准库内建：JSON（`Json` 类型、`json_parse`/`json_stringify`/`json_stringify_pretty`、构造器与访问方法）、时间（`now_ms`/`monotonic_ms`/`sleep_ms`/`clock`）、进程（`exec`）、TCP（`tcp_listen`/`tcp_accept`/`tcp_read`/`tcp_write`/`tcp_close`/`tcp_connect`）
- **工具链**
  - CLI：`run`、`build`、`check`、`test`、`new`、`init`、`fmt`、`lsp`、`version`、`help`
  - 包/项目管理：`hydrogen.toml`、路径依赖、git 依赖（`rev` 可指定分支/标签/提交）、语义化版本约束（`^`/`~`/精确/`*`）、`hydrogen.lock`、缓存、`hydrogen new`/`init`
  - 格式化器：`hydrogen fmt`（保留注释/空行/换行结构，规范化缩进与空格；`--check` 用于 CI；幂等）
  - LSP（stdio JSON-RPC）：`initialize`/`shutdown`/`exit`、`didOpen`/`didChange`/`didSave`/`didClose` 诊断、`hover`（声明签名/表达式类型/内建函数签名）、`definition`、`formatting`
- **自研原生后端（ARM64，`--backend=native`，0.4.0）**
  - 自写 AArch64 机器码编码器（约 110 条指令形态，含 FMA/fmod 辅助）与 ELF64 生成器（双 `PT_LOAD`，64 KB 段对齐，兼容 4/16/64 KB 页内核）
  - 纯系统调用运行时模块（全部机器码，仅 Linux 系统调用；无 FFI 时不依赖 libc/libm）：`native_runtime`（分配器/数组/字符串/打印/panic/args + 线程安全锁 + 线程感知 panic）、`native_rt_str`（字符串与数组辅助、parse_int/parse_float 含 hex-float）、`native_rt_float`（精确 15 位 `%g` 浮点格式化）、`native_rt_map`、`native_rt_io`（env/read_line/read_file/write_file/now_ms/monotonic_ms/sleep_ms/clock/exec 含 ENOEXEC 回退）、`native_rt_json`（parse/stringify/pretty/eq/访问器 + 最短往返浮点）、`native_rt_math`（sin/cos/tan/log/exp/pow + glibc 规则 NaN 传播）、`native_rt_net`（TCP IPv4/`localhost`）、`native_rt_thread`（clone/futex 线程、Channel、JoinHandle）、`native_rt_ffi`（String→C 字符串辅助）；各模块带独立自测（`tests/tools/`）
  - **并发（0.4.0）**：`spawn`/`JoinHandle.join`/`Channel<T>` 全部方法；worker 用 `TPIDR_EL0` 标识，panic 在线程内捕获、join 时在主线程重抛（输出/退出码与参考一致）；`clone`/`futex`/`mmap`、原子指令与线程安全分配器
  - **C/C++ FFI（0.4.0）**：仅含 `extern` 的程序生成动态 ELF（`PT_INTERP`/`PT_DYNAMIC`/`DT_NEEDED`/`DT_HASH`/`JUMP_SLOT`/PLT/GOT/eager 绑定）；`--include` 非空校验、`--link`（默认 libc/libm；m/stdc++/gcc_s/pthread/dl/rt 映射；用户 `.so`/路径）、`--ffi-abi name=kind` 覆盖 C ABI 返回宽度；H String↔C 字符串转换；C++ 共享库经 `extern "C"` 包装或直接修饰名；`h_ffi_entry` 在 C 调用期间桥接 glibc TCB（TPIDR_EL0）与 H 线程状态；FFI v1 仅主线程
  - **test 模式（0.4.0）**：`hydrogen test --backend=native`，每个 test 在 worker 线程运行，失败/panic 捕获为 `FAILED: msg`，其余继续，输出/退出码对齐参考
  - 代码生成（v2 + 0.4 性能优化）：完整核心语言（结构体/枚举/match/Option/Result/?/闭包/泛型单态化/trait 静态分派/Map/全套方法/值语义/惰性常量/左到右求值/精确 fmod/NaN 比较/eprintln/动态 format）；0.4.0 加入标量局部变量寄存器提升（X19–X28 共 10 个）、整数复合赋值/二元运算/比较直接寄存器操作、while/if 条件分支融合、0/1 参数与叶子参数调用去栈、Int 数组 `sort` 直连 `h_rt_arr_sort_int`
  - 示例：`examples/` 全部 9 个示例均可用原生后端运行（hello/fizzbuzz/fib/shapes/errors/word_count/json_tool/http_server/http_client）
  - 未支持/限制：TCP DNS/IPv6/TLS；FFI 仅主线程（C 调用不运行 atexit/C++ 静态析构/stdio flush）；>8 参数；无 SSA/内联/循环优化（性能优化进行中，见第 3 节与 `docs/PERF_PLAN.md`）；x86-64 H 后端未实现；`--backend=auto` 仅在极少数限制（如 >8 参数）回退 C++ 后端
- **x86-64 基础设施（独立交付）**
  - `src/x64.*`：x86-64 编码器 + 静态 ELF64 生成器；`tests/tools/x64_selftest.*` 经 objdump/capstone 反汇编对照与 qemu-x86_64 实跑验证（152 指令用例/251 指令/290 检查/4 ELF 夹具）
  - 尚未接入 H 代码生成：x86-64 H 后端未实现，`src/x64.*` 当前不进主构建（详见 `tests/tools/x64_notes.md`）
- **测试与质量**
  - 249 项端到端检查：48 运行测试、1 测试块、47 编译失败诊断、11 CLI、8 项目/包管理、19 原生后端、**48 原生运行测试差分（全部 run 测试原生通过）**、**44 原生语义探针**、**3 原生 test 模式**、8 格式化器、4 HTTP、8 LSP
  - `tests/native_diff.py` 差分审计与 `tests/native_diff_report.md`（参考 `--backend=cpp` vs `--backend=native`，run+probe+compile_fail）；`tests/native_probes/`
  - 运行时模块独立自测（`tests/tools/rt_{str,float,map,io,json,math,net,thread}_test`、`ffi_prod_test`、`ffi_proto`、`perf_probe`）与 x86-64 编码器自测
  - ASan/UBSan：编译器前端扫描、原生后端构建扫描（含 run/探针）、生成代码运行代表性测试
  - fuzz 冒烟：随机字节、随机 token 流、示例变异（含原生后端构建），共 270 次编译器运行
  - 基准：H / C++ / Go / Java / Python / Node.js + 原生后端，输出跨语言校验一致
- **文档**：README、语言规范、编译器架构、路线图、版本记录、基准结果、原生差分审计报告

尚未实现/明确限制（详见第 8 节与 [docs/ROADMAP.md](docs/ROADMAP.md)）：

- 原生后端已覆盖并发（线程/Channel）、C/C++ FFI 与 test 模式；仍缺 TCP DNS/IPv6/TLS、FFI 仅主线程、>8 参数/结构体/回调 FFI；性能仍明显慢于 `-O3` C++（见第 3 节；优化路线见 `docs/PERF_PLAN.md`）；x86-64 H 后端与自举尚未实现；C++ 后端仍为默认，按计划将在原生完全可用后移除
- `dyn Trait`、trait 默认方法、关联类型、泛型 trait 方法、`impl Trait`、运算符重载
- 递归值类型、宏、反射、`unsafe` 块
- 正则、TLS、调试器集成（DWARF/gdb）、包注册表/发布
- 完整 IDE 功能（补全、重命名、文档符号等）

---

## 3. 性能

基准环境：ARM64 Linux（Raspberry Pi，16 KB 页），g++ 14.2，Go 1.27.5，OpenJDK 21.0.13（Corretto），Python 3.13，Node.js 26；3 次全新进程运行的中位数，输出经跨语言校验一致（`benchmarks/run_bench.py`）：

| 基准 | H (ms) | C++ (ms) | Go (ms) | Java (ms) | Python (ms) | Node.js (ms) |
|---|---:|---:|---:|---:|---:|---:|
| fib(35) | 29.67 | 29.85 | 56.60 | 81.20 | 2100.32 | 210.63 |
| loop_sum(5e7) | 0.89 | 1.01 | 35.77 | 71.45 | 7774.89 | 464.29 |
| sieve(1e7) | 52.02 | 68.62 | 159.64 | 218.13 | 222.77 | 207.04 |
| sort(2e6) | 189.45 | 182.97 | 246.80 | 345.12 | 2978.76 | 2575.17 |

加速比（H 更快时 > 1）：

| 基准 | H / C++ | H / Go | H / Java | H / Python | H / Node.js |
|---|---:|---:|---:|---:|---:|
| fib | 1.01x | 1.91x | 2.74x | 70.79x | 7.10x |
| loop_sum | 1.14x | 40.27x | 80.43x | 8751.92x | 522.63x |
| sieve | 1.32x | 3.07x | 4.19x | 4.28x | 3.98x |
| sort | 0.97x | 1.30x | 1.82x | 15.72x | 13.59x |

**原生后端基准（`--backend=native`，ARM64 自包含静态 ELF，无外部工具链；5 次取中位数，编译时间含全部运行时模块）：**

| 基准 | native (ms) | native / C++ | 编译 (ms) | ELF (KB) |
|---|---:|---:|---:|---:|
| fib(35) | 90.73 | 3.04x | 3.1 | 68.7 |
| loop_sum(5e7) | 41.90 | 41.35x | 3.0 | 68.7 |
| sieve(1e7) | 387.75 | 5.65x | 3.0 | 68.9 |
| sort(2e6) | 613.58 | 3.35x | 3.2 | 68.7 |

> 0.2.0 对应数据为 fib 233.16ms/7.88x、loop_sum 252.87ms/249.45x、sieve 450.35ms/6.60x、sort 960.13ms/5.26x；0.3.0 为 fib 159.78ms/5.40x、loop_sum 135.85ms/140.57x、sieve 422.12ms/6.18x、sort 716.15ms/3.91x。0.4.0 通过标量局部变量寄存器提升、整数快速路径/分支融合/调用去栈与 Int 排序快路径进一步降低到上表；`loop_sum` 仍受 C++ 闭式优化影响（真实循环 C++ 约 29ms、H 约 42ms），Array<Bool> 位打包、排序内联/内省排序、运行时字复制等尚未实施（见 `docs/PERF_PLAN.md`）。

**如何理解这些数字（诚实说明）：**

- H 默认生成 C++20 并交给 `g++ -O3`，所以相对手写 C++ 参考实现基本持平（0.96x–1.31x，互有胜负），不是全面更快。
- **对 Go/Java**：当前 4 个基准全部超过 10%–30% 目标（Go 最低 1.30x、Java 最低 1.82x；几何平均约 4.19x / 6.40x）。注意 `loop_sum` 的差距部分来自 C++/H 的循环被优化成闭式求和，而 Go/Java 执行真实循环；即使剔除该基准，fib/sieve/sort 对 Go 为 1.30x–3.07x、对 Java 为 1.82x–4.19x。短基准包含 Go 进程启动与 JVM 启动时间。Go/Java 工具链是在本轮验证时下载到 `~/toolchains/` 的，不在仓库内。
- 对 Python/Node.js 快约 4x–7600x，主要来自 AOT 编译与无解释/JIT 预热。
- **原生后端**（`--backend=native`，无 extern 时自包含静态 ELF，无外部工具链）：0.4.0 通过标量局部变量寄存器提升（X19–X28）、整数/条件/调用快速路径与 Int 排序快路径，把 0.3 的 3.9–6.2x 改善为：`fib` 3.04x、`sieve` 5.65x、`sort` 3.35x（`loop_sum` 为 41.35x，主因是 C++ 的闭式求和优化；真实循环约 29ms C++ vs 42ms H）；编译约 3.0–3.2 ms，ELF 约 68.7–68.9 KB（含 64 KB 段对齐填充与新增线程/FFI 运行时）。尚未做 Array<Bool> 位打包、排序内联/内省排序、SSA/内联/循环优化，路线见 `docs/PERF_PLAN.md`。
- 基准方法：同一算法、同一输入、全新进程、包含启动时间；C++ 参考实现 `-O3 -DNDEBUG`；先热身一次，再取 3 次中位数；所有语言输出必须一致。

**轻量指标（当前实测）：**

- 编译器单二进制：release 构建约 1.8 MB（1,828,664 字节；含 LSP、格式化器、原生后端各运行时模块与嵌入的 C++ 运行时）
- Hello World：C++ 后端动态二进制约 72 KB；原生后端静态 ELF 约 69 KB
- 运行时：约 1,700 行 header-only C++（C++ 后端）；原生后端编码器/运行时发射器/代码生成约 19,000 行 C++（生成纯 AArch64 机器码：基础运行时 + 字符串/浮点/Map/IO/JSON/数学/TCP/线程/FFI 模块）（生成纯 AArch64 机器码：基础运行时 + 字符串/浮点/Map/IO/JSON/数学/TCP 模块）
- 无 tracing GC、无 JIT、无后台线程、无强制运行时服务
- 编译 Hello World：C++ 后端约 2–2.6 秒（主要是 g++ 启动与编译，含基准中 2.5 秒左右）；原生后端约 3 毫秒
- H 编译器本身零第三方依赖，仅使用 C++ 标准库

---

## 4. 语言速览

> 以下示例片段中的 `let`/`var`/表达式语句默认位于函数体内；顶层只能放声明（`fn`、`struct`、`enum`、`impl`、`trait`、`const`、`type`、`import`、`extern`、`test`）。

### 4.1 命名与符号

- 关键字：`fn let var if else while for in loop break continue return match struct enum impl trait import const type true false test extern`
- 标识符：`[A-Za-z_][A-Za-z0-9_]*`；`_` 在模式中是通配符；`Enum::Variant` 访问变体；类型名/变量名不能以保留类型名命名。
- 保留类型名：`Int Float Bool String Unit Never Array Map Option Result Channel JoinHandle Json`。
- 注释：`// ...` 与可嵌套的 `/* ... */`。
- 字符串：UTF-8，支持转义 `\n \t \r \\ \" \0` 和 `\uXXXX`（含代理对）。

### 4.2 类型

- 基本：`Int`、`Float`、`Bool`、`String`、`Unit`、`Never`、`Json`
- 复合：`Array<T>`、`Map<K, V>`（键可哈希）、`Option<T>`、`Result<T, E>`、`Channel<T>`、`JoinHandle`、结构体、枚举、函数类型 `fn(A, B) -> R`。
- `Unit` 值为 `()`；`Never` 是发散类型（`panic`/`exit`/无限 `loop`/`return`/`break`/`continue` 等）。
- 没有隐式数值转换：`Int` 与 `Float` 不混用；用 `float(i)` / `int(f)` 显式转换。

### 4.3 变量与作用域

```hydrogen
let x = 10          // 不可变
var y: Int = 20     // 可变
y += x
```

- `let` 不可变，`var` 可变；赋值/复合赋值目标必须是可变变量、可变结构体字段或可变数组/Map 元素。
- 变量在声明它的块及其嵌套块中可见（词法作用域）；内层可遮蔽外层。
- 没有顶层 `let`/`var`；顶层只允许声明。

### 4.4 函数、方法、静态方法

```hydrogen
fn add(a: Int, b: Int) -> Int { a + b }

struct Point { x: Float, y: Float }

impl Point {
    fn dist(self, other: Point) -> Float {
        let dx = self.x - other.x
        let dy = self.y - other.y
        (dx * dx + dy * dy).sqrt()
    }
    fn origin() -> Point { Point { x: 0.0, y: 0.0 } }  // 静态方法
}
```

- 函数体最后一个表达式是返回值（无分号）；`return expr` 可提前返回；没有返回值时类型为 `Unit`。
- 方法用 `self` 作为第一个参数；`self` 始终是值语义（复制）；修改字段需 `var` 接收者？——当前 `self` 按值传入，修改字段只在方法内部有效（不写回调用者）。
- 静态方法通过 `Point::origin()` 调用。

### 4.5 泛型

```hydrogen
fn identity<T>(x: T) -> T { x }
fn show_twice<T: Show>(v: T) -> String { v.show() + " / " + v.show() }

struct Box<T> { value: T }
impl<T> Box<T> {
    fn get(self) -> T { self.value }
}
```

- 泛型函数/结构体/枚举/impl/实例方法/静态方法/方法自身类型参数；trait 约束在调用点检查。
- 没有显式类型实参语法；类型实参由实参和期望类型推断。泛型构造器（如 `Option::None`）需要类型上下文。
- 类型别名不支持泛型参数；结构体/枚举类型参数不能带 trait 约束。

### 4.6 枚举、模式匹配与 Option/Result

```hydrogen
enum Shape {
    Circle(Float),
    Rect(Float, Float),
}

fn area(s: Shape) -> Float {
    match s {
        Shape::Circle(r) => PI * r * r,
        Shape::Rect(w, h) => w * h,
    }
}
```

- 变体可带负载；模式支持通配符 `_`、绑定、Int/Bool/String 字面量、`Enum::Variant(...)` 与嵌套模式。
- `match` 必须穷尽（模式矩阵检查）；不支持 guard、or-pattern、范围模式、结构体模式。
- `Option<T>`：`Option::Some(v)` / `Option::None`；`Result<T, E>`：`Result::Ok(v)` / `Result::Err(e)`。
- `?` 用于 Option/Result 提前返回；Result 的错误类型必须与外层返回类型一致。

### 4.7 Trait

```hydrogen
trait Show { fn show(self) -> String }

impl Show for Point {
    fn show(self) -> String { format("({}, {})", self.x, self.y) }
}

fn print_twice<T: Show>(v: T) -> String { v.show() + " / " + v.show() }
```

- trait 是静态分派（编译期单态化/类模板特化），没有 `dyn Trait`。
- 不支持 trait 默认方法、关联类型、泛型 trait 方法、`impl Trait`。
- trait 实现必须完整实现所有方法且签名匹配；允许 `impl Show for Box<Int>` 这类具体泛型实例。

### 4.8 闭包与函数值

```hydrogen
let double = |x| x * 2
let answer = || 42
let arr = [1, 2, 3, 4]
println("{}", arr.filter(|n| n % 2 == 0).map(|n| n * n))
```

- 闭包按值捕获外部变量；被捕获变量在闭包内只读（不能修改捕获变量）。
- 无捕获闭包生成空捕获，有捕获闭包按值复制；函数名可作为函数值使用。
- 泛型函数作为值需要函数类型上下文；函数值之间不能比较相等，也不能直接打印（输出 `<unprintable>`）。

### 4.9 模块与导入

```hydrogen
import "lib/util.hy"
import util2
```

- 路径相对于当前文件所在目录解析；项目模式下也搜索项目 `src/` 与项目根。
- 所有导入文件的顶层声明进入同一个扁平命名空间；不支持命名空间/别名导入。
- 重复导入自动去重；循环导入通过已加载集合处理；同名声明冲突在语义分析阶段报错。

### 4.10 常量、类型别名、测试块

```hydrogen
const LIMIT: Int = 100
const GREETING = "hi"
type Number = Int

test "addition" {
    assert(1 + 1 == 2)
}
```

- `const` 可以带类型标注或推断类型；初始化表达式惰性求值（首次使用时，函数局部静态变量），直接循环依赖在编译期报错。
- 类型别名可用于类型标注、结构体/枚举构造、静态方法调用和模式匹配；别名不支持泛型参数。
- 结构体中类型为函数值的字段可直接用 `obj.field(args...)` 调用（如果没有同名方法）。
- 字面量格式字符串的 `{}` 数量在编译期检查；变量格式字符串在运行时检查。
- `test "name" { ... }` 只在 `hydrogen test` 中编译为测试入口；普通 `build/run` 会忽略测试块。

### 4.11 控制流

- `if cond { ... } else { ... }` 是表达式；没有 `else` 时类型为 `Unit`。
- `while cond { ... }`、`loop { ... }`、`for x in iterable { ... }` 是语句。
- `for` 支持：`for i in a..b`、`for i in a..=b`（边界 `Int`）、`for x in array`、`for c in string`（UTF-8 字节对应的单字节 `String`）。
- `loop` 若没有 `break`，类型为 `Never`。
- 块表达式的最后一个表达式（没有分号）是块的值；没有尾表达式时，如果块必然退出则类型为 `Never`，否则为 `Unit`。
- 迭代数组/字符串时，循环体不能修改被迭代的根变量；需要修改时先复制（如 `arr.slice(0, arr.len())`）。

### 4.12 内存与错误模型

- 值语义：赋值、传参、返回都会产生独立的值；没有引用、指针、空指针。
- 没有 tracing GC；内存由值的作用域和 C++ RAII 自动管理；不能构造引用环。
- 闭包捕获按值复制；不会出现悬垂引用。
- 错误处理：`Option`/`Result` + `?`；`panic(msg)` 用于不可恢复错误，未捕获时打印 `panic: ...` 并以 101 退出。
- `assert(cond)` / `assert(cond, msg)` 失败时触发 panic；`exit(code)` 直接退出。
- 没有异常；H 代码不能 throw/catch。

### 4.13 运算符

优先级从低到高：

1. 赋值：`= += -= *= /= %= &= |= ^= <<= >>=`（右结合）
2. 范围：`..`、`..=`（仅用于 `for`）
3. 逻辑或 `||`
4. 逻辑与 `&&`
5. 相等 `== !=`
6. 比较 `< <= > >=`
7. 位或 `|`
8. 位异或 `^`
9. 位与 `&`
10. 移位 `<< >>`
11. 加减 `+ -`
12. 乘除模 `* / %`
13. 一元 `- ! ~`
14. 后缀：调用 `()`、方法/字段 `.`、索引 `[]`、`?`

- `Int / Int`、`Int % Int` 对 0 触发 panic；`INT64_MIN / -1` 按回绕处理。
- `Float % Float` 使用 `fmod`；`Float / 0.0` 产生 IEEE 浮点结果。
- `+` 对 `String` 是拼接；其他算术运算不做隐式类型转换。
- `&&`、`||` 短路。
- `== !=` 对基本类型、字符串、数组、Map、结构体、枚举、`Json` 可用；函数值、`Never`、`Range` 不可比较。
- 位运算和移位只支持 `Int`；移位计数必须在 0..63（否则 panic）。
- 整数溢出回绕（不 panic）；赋值表达式返回 `Unit`。
- `Map` 索引读取不存在的键会 panic；`m[k] = v` 插入/覆盖；`m[k] += v` 要求键已存在；安全获取用 `m.get(k)`。

### 4.14 内建函数

| 函数 | 说明 |
|---|---|
| `print(...)`, `println(...)`, `eprintln(...)` | 0 个参数：换行/空；1 个参数：按值输出；2+ 个参数：第一个为格式字符串，支持 `{}` 占位符，`{{`/`}}` 转义 |
| `format(fmt, args...)` | 返回格式化字符串 |
| `len(x)` | `String`/`Array`/`Map` 的长度 |
| `str(x)`, `int(x)`, `float(x)` | 类型转换；`int("...")` 非法时 panic |
| `abs(x)`, `min(a,b)`, `max(a,b)` | 数值辅助 |
| `sqrt`, `pow`, `floor`, `ceil`, `round`, `sin`, `cos`, `tan`, `log`, `exp` | 浮点数学函数 |
| `panic(msg)`, `exit(code)` | 触发 panic / 退出，类型 `Never` |
| `assert(cond)` / `assert(cond, msg)` | 断言，失败 panic |
| `args()` | 返回 `Array<String>`，包含程序名和参数 |
| `env(name)` | 返回 `Option<String>` |
| `read_line()` | 从标准输入读一行，返回 `Option<String>` |
| `read_file(path)` / `write_file(path, content)` | 返回 `Result<String,String>` / `Result<Unit,String>` |
| `clock()` | 进程启动后的单调秒数（`Float`） |
| `filled_array(value, count)` | 创建含 `count` 个相同值的数组 |
| `now_ms()`, `monotonic_ms()`, `sleep_ms(ms)` | 墙上时钟毫秒、单调毫秒、睡眠 |
| `exec(cmd, args)` | 执行程序并捕获 stdout；`Result<String, String>`（非零退出/失败为 Err） |
| `json_parse(text)` | `Result<Json, String>` |
| `json_stringify(j)`, `json_stringify_pretty(j)` | `Json -> String`（紧凑/2 空格缩进；对象键按字典序） |
| `json_null()`, `json_bool(b)`, `json_int(i)`, `json_float(f)`, `json_string(s)`, `json_array(a)`, `json_object(m)` | 构造 `Json` 值 |
| `tcp_listen(port)`, `tcp_accept(fd)` | `Result<Int, String>`（fd） |
| `tcp_read(fd, max_bytes)` | `Result<String, String>`（最多读取 max_bytes 字节，EOF 返回空串） |
| `tcp_write(fd, data)`, `tcp_close(fd)` | `Result<Unit, String>` |
| `tcp_connect(host, port)` | `Result<Int, String>`（fd；含 DNS 解析） |
| `spawn(fn)`, `channel<T>()` | 线程与 channel（见 4.18） |
| `PI` | 圆周率常量（`Float`） |

### 4.15 内建方法

**Array<T>**

`len`, `is_empty`, `push(x)`, `pop() -> Option<T>`, `insert(i, x)`, `remove(i) -> T`, `clear`, `reverse`, `sort`（元素为 `Int`/`Float`/`String`）, `contains(x)`, `first() -> Option<T>`, `last() -> Option<T>`, `slice(start, end) -> Array<T>`, `join(sep)`（`Array<String>`）, `map(f) -> Array<U>`, `filter(f) -> Array<T>`, `reduce(init, f) -> U`（注意签名：`reduce(U, fn(U, T) -> U)`，即 `arr.reduce(0, |acc, x| acc + x)`）, `any(f)`, `all(f)`, `find(f) -> Option<T>`。

**String**

`len`, `is_empty`, `trim`, `split(sep) -> Array<String>`, `contains(sub)`, `starts_with(prefix)`, `ends_with(suffix)`, `replace(from, to)`, `to_upper`, `to_lower`, `repeat(n)`, `parse_int() -> Option<Int>`, `parse_float() -> Option<Float>`, `slice(start, end)`, `chars() -> Array<String>`。

**Map<K, V>**

`len`, `is_empty`, `insert(k, v)`, `get(k) -> Option<V>`, `contains_key(k)`, `remove(k) -> Option<V>`, `clear`, `keys() -> Array<K>`, `values() -> Array<V>`。

**Option<T>**

`is_some`, `is_none`, `unwrap`, `unwrap_or(default)`, `expect(msg)`, `map(f)`, `and_then(f)`。

**Result<T, E>**

`is_ok`, `is_err`, `unwrap`, `unwrap_err`, `unwrap_or(default)`, `expect(msg)`, `map(f)`, `map_err(f)`。

**Json**

`is_null`, `is_bool`, `is_int`, `is_float`, `is_string`, `is_array`, `is_object`；`as_bool/as_int/as_float/as_string/as_array/as_object -> Option<...>`（`as_float` 对整数返回 `Some(float)`）；`get(key) -> Option<Json>`（对象）、`at(i) -> Option<Json>`（数组）、`len() -> Int`（字符串字节数/数组/对象大小）、`to_string()`、`to_pretty()`。
`Json` 实现了 `==`/`!=`，可直接 `println("{}", j)` 输出紧凑 JSON；解析错误返回 `Err("JSON parse error at byte N: ...")`。

**Channel<T>**

`send(x)`, `recv() -> T`, `try_recv() -> Option<T>`, `close()`, `is_closed()`, `is_empty()`。

**JoinHandle**

`join()`（等待线程结束；线程内 panic 会在此重新抛出）。

**数值/布尔**

- `Int`: `abs`, `to_float`, `to_string`
- `Float`: `abs`, `sqrt`, `floor`, `ceil`, `round`, `sin`, `cos`, `tan`, `log`, `exp`, `pow`, `to_int`, `to_string`
- `Bool`: `to_string`, `to_int`

> 修改集合的方法（`push`、`insert`、`remove`、`clear`、`reverse`、`sort`、`Map.insert`、`Map.remove`、`Map.clear`）要求接收者是可变的；对 `let` 变量或不可变值调用会报编译错误。

### 4.16 入口与退出码

- 普通程序必须有 `fn main()`；不能有参数；可以返回 `Unit` 或 `Int`（作为退出码）。
- `panic` 未捕获时退出码 101；`exit(n)` 使用指定退出码。
- 测试模式下不需要 `main`。

### 4.17 C FFI（`extern "C"`）

```hydrogen
extern "C" fn strlen(s: String) -> Int;
extern "C" fn sin(x: Float) -> Float;
```

- 仅支持 `extern "C"`；参数与返回类型支持 `Int`/`Float`/`Bool`/`String`（返回还可为 `Unit`）；不支持结构体/指针/泛型。
- `String` 参数传 `const char*`（`c_str()` 指针），返回 `String` 时复制返回的 C 字符串（`nullptr` 转为空串）。
- 需要至少一个头文件：`--include <header>`（可多次）或 `hydrogen.toml` 的 `[ffi] includes = [...]`；链接库用 `--link <lib>` 或 `[ffi] libs = [...]`。
- 编译期为 `extern` 函数生成 C ABI 包装层并调用真实 C 符号；同名内建函数可被 `extern` 覆盖（如 `sin`）。
- **原生后端（0.4.0）**：含 `extern` 的程序生成动态链接 ELF（`/lib/ld-linux-aarch64.so.1` + libc/libm/用户库），无 `extern` 的程序保持静态自包含 ELF。默认链接 libc + libm；`--link m/stdc++/gcc_s/pthread/dl/rt` 映射到对应 DSO；用户库用 `.so` 名或路径（未知裸名报错）。C 返回宽度由内置表（`strlen` u64、`atoi/abs` s32、`sin/cos` f64 等）决定，未登记的 `Int` 默认按 64 位 raw；可用 `--ffi-abi name=kind`（`s32|u32|s64|u64|f64|cstr|bool|void|raw`）覆盖。H String 参数复制为 NUL 结尾 `char*`；返回 `char*` 复制为 H String（NULL→空串）。
- **C++ 库**：推荐用 `extern "C"` 包装导出 C ABI 函数（参数/返回用 `int64_t`/`double`/`bool`/`const char*`；对象用 `int64_t` 句柄；异常必须在包装内 `try/catch` 转错误码）；`--link stdc++ --link <libfoo.so>`。也可直接用字面修饰名作 `extern` 名（如 `_ZN4demo5scaleEl`）调用 C++ 符号。C++ 异常不得穿越 H 帧；H 不使用 `__libc_start_main`，不运行 atexit/C++ 静态析构/stdio flush（库需自行 flush）。原生 FFI 目前仅保证主线程安全。

### 4.18 并发：线程与 channel

```hydrogen
fn main() {
    let ch: Channel<Int> = channel()
    let handles = [
        spawn(|| { for i in 0..100 { ch.send(i) } }),
        spawn(|| { for i in 100..200 { ch.send(i) } }),
    ]
    var sum = 0
    for _ in 0..200 { sum += ch.recv() }
    for h in handles { h.join() }
    println("sum={}", sum)
}
```

- `spawn(fn() -> Unit)` 创建系统线程并返回 `JoinHandle`；`channel<T>()` 创建无界多生产者/多消费者队列（C++ 后端：`std::mutex` + `condition_variable` + `deque`；原生后端：clone/futex 自旋锁 + FIFO 链表 + futex 事件字，`TPIDR_EL0` 线程身份）。
- `send` 在已关闭 channel 上 panic；`recv` 阻塞直到有数据或 channel 关闭（关闭且空时 panic）；`try_recv` 非阻塞返回 `Option<T>`。
- 线程内 panic 被捕获并在 `join()` 时重新抛出；`JoinHandle` 析构时若线程仍可 join 会 detach。
- C++ 后端与 C++20 运行时共享；`spawn` 需要 `-pthread`（已默认加入）。原生后端（0.4.0）完整支持 `spawn`/`join`/`Channel` 全部方法，`threads`/`thread_panic` 测试原生通过。

### 4.19 JSON、时间、进程与 TCP

```hydrogen
let j = json_parse("{\"name\":\"hydrogen\",\"tags\":[\"fast\",\"light\"]}")
match j {
    Result::Ok(v) => println("{}", v.to_pretty()),
    Result::Err(e) => println("error: {}", e),
}
```

- JSON：`Json` 值语义（内部 `shared_ptr` 管理嵌套数组/对象）；解析器支持 null/true/false/数字/字符串（含 `\uXXXX` 与代理对）/数组/对象，拒绝尾随字符、前导零、非法转义；序列化对象键按字典序（确定性输出），非有限浮点数输出 `null`；浮点数使用最短往返表示（`std::to_chars`），整数值的浮点追加 `.0` 以保持类型往返。
- 进程：`exec(cmd, args)` 用 `fork`/`execvp` 捕获子进程 stdout；退出码 0 返回 `Ok(stdout)`，否则 `Err("command failed with exit code N")`。
- TCP：POSIX socket + `getaddrinfo`；`SIGPIPE` 在 `h::init` 中忽略，写关闭连接返回 `Err`；`tcp_read` 单次最多读 `max_bytes`（上限 1 MiB），返回当前可用字节（EOF 为空串）。
- 示例：`examples/http_server.hy`（`/`、`/health`、404，支持 `--once`）、`examples/http_client.hy`、`examples/json_tool.hy`。

### 4.20 原生后端支持范围（`--backend=native`，ARM64）

原生后端直接用 AArch64 机器码与 ELF64 输出可执行文件，不调用任何外部工具链；无 `extern` 的程序为静态自包含 ELF（不依赖 libc/libm），含 `extern` 的程序为动态链接 ELF（调用 C/C++ 库）。运行时由编译器发射的纯系统调用机器码模块构成。当前（0.4.0）覆盖：

- **完整核心语言**：`Int`/`Float`/`Bool`/`String`/`Unit`/`Never`、`Array<T>`、`Map<K, V>`、`struct`、`enum`、`Option`/`Result`/`?`、闭包/函数值/字段函数、泛型单态化、trait 静态分派、模块、常量（惰性初始化一次）、类型别名；全部控制流与模式匹配；`Array`/`String`/`Map`/`Int`/`Float`/`Bool` 方法；值语义（深拷贝、借用/逃逸判定）；`print/println/eprintln/format`（字面量与动态格式串）、`str/int/float`、`abs/min/max/sqrt/floor/ceil/round/sin/cos/tan/log/exp/pow`、`filled_array`、`args`、`assert/panic/exit`；浮点 15 位有效数字打印/格式化、精确 `fmod`、NaN 比较、left-to-right 求值顺序。
- **并发（0.4.0）**：`spawn(fn) -> JoinHandle`、`JoinHandle.join()`、`Channel<T>`（`send`/`recv`/`try_recv`/`close`/`is_closed`/`is_empty`）；worker 用 `TPIDR_EL0` 标识，panic 在线程内捕获、join 时主线程重抛；`h_rt_alloc` 线程安全。
- **C/C++ FFI（0.4.0）**：`extern "C"` 声明（Int/Float/Bool/String/Unit）；`--include` 非空校验、`--link`（libc/libm 默认，m/stdc++/gcc_s/pthread/dl/rt 映射，用户 `.so`/路径）、`--ffi-abi name=kind` 覆盖 C ABI 返回宽度（内置表：strlen=u64、atoi/abs=s32、sin/cos=f64 等；未登记 Int 默认 raw 64 位）；String 参数复制为 NUL 结尾、返回 char* 复制为 H String（NULL→空串）。C++ 共享库用 `extern "C"` 包装（异常不得穿越 H 帧；`--link stdc++`）；也可用字面修饰名直接调用。FFI 程序动态链接，**仅主线程**（`h_ffi_entry` 桥接 glibc TCB 与 H 线程状态）；不运行 atexit/C++ 静态析构/stdio flush。
- **test 模式（0.4.0）**：`hydrogen test --backend=native`，每个 test 在 worker 线程运行，失败/panic 捕获为 `FAILED: msg` 并继续其余测试，输出/退出码对齐参考。
- **运行时内建**：`env/read_line/read_file/write_file`、`now_ms/monotonic_ms/sleep_ms/clock`（首调用纪元）、`exec`（捕获 stdout/PATH 搜索/ENOEXEC shell 回退）、全部 JSON 内建与 `Json` 方法（`==`/打印/嵌套数组与 Map；最短往返浮点序列化对齐 `to_chars`）、`tcp_listen/tcp_accept/tcp_read/tcp_write/tcp_close/tcp_connect`（IPv4 字面量与 `localhost`）。
- **示例**：`examples/` 全部 9 个示例均可用原生后端运行（默认 `make examples` 仍走 C++ 后端）。
- **仍不支持/限制**：
  - TCP 的 DNS/IPv6/TLS（`tcp_connect` 仅 IPv4 字面量与 `localhost`）；FFI v1 仅主线程、无头文件解析/自动 ABI 推断、无数据符号/回调/可变参数、`--link` 未知裸名报错；`--include` 仅非空校验；`_start`+`exit_group` 不运行 atexit/C++ 静态析构/stdio flush。
  - JSON/parse_float：0.4.0 已按参考实现最短往返与 hex-float/下溢对齐；极端边界仍建议以差分报告为准。
  - 数学：`sin/cos/tan`（Cody-Waite+FMA；|x|≥2^52 走 Payne-Hanek）、`log`/`exp`/`pow` 自研纯机器码；常规误差 sin/cos ≤1 ulp、tan ≤3、log ≤2、exp ≤1、pow 普通 ≤~1e-14 相对；|x|≥2^52 结果接近 0 时相对误差退化；NaN 传播按 glibc 规则（0.4.0）；pow 极端指数不保证正确舍入。
  - 性能：0.4.0 已加入寄存器提升/快速路径/分支融合/调用去栈/Int 排序快路径，但仍慢于 `-O3` C++（见第 3 节）；Array<Bool> 位打包、排序内联/内省排序、运行时字复制、SSA/内联/循环优化等见 `docs/PERF_PLAN.md`。
  - 运行时堆内存来自 bump allocator（不回收）；线程栈 1MiB 不回收；Channel 无界、无取消/select。
- **x86-64**：`src/x64.*` 编码器与 ELF 生成器已交付并验证（qemu + Windows Docker 实机运行），尚未接入 H 代码生成；H 的 x86-64 后端未实现。
- 原生产物不依赖 C++/汇编器/链接器/libc：编译器直接写出机器码与 ELF；运行时通过 `svc #0` 系统调用（FFI 程序按需动态链接 C/C++ 库）；错误输出与 C++ 后端一致的 `panic: ...` 并以 101 退出。性能见第 3 节。

---

## 5. 命令行

```text
hydrogen run [file.hy] [--release|--debug] [--backend cpp|native|auto] [--include hdr] [--link lib] [-- program-args...]
hydrogen build [file.hy] [-o output] [--release|--debug] [--emit-cpp] [--backend cpp|native|auto] [--include hdr] [--link lib]
hydrogen check [file.hy]
hydrogen test [file.hy|dir ...] [--release|--debug] [--include hdr] [--link lib]
hydrogen new <name>
hydrogen init
hydrogen fmt [--check] [--quiet] [file.hy|dir ...]
hydrogen lsp
hydrogen version
hydrogen help
```

- **项目模式**：当没有给出输入文件时，`run`/`build`/`check`/`test` 使用最近的 `hydrogen.toml`（向上查找），入口默认为 `src/main.hy`；`build` 默认输出 `target/<package name>`；`test` 默认使用 `tests/test_blocks` 或 `tests`；依赖通过项目 `src/` 作为导入搜索路径。
- **`--backend`**：`cpp`（默认，过渡参考后端）、`native`（自研原生后端，ARM64）、`auto`（原生优先，不支持时回退 C++）。`--emit-cpp` 仅用于 C++ 后端。
- **`--include <h>` / `--link <lib>` / `--ffi-abi name=kind`**：C/C++ FFI 配置（原生后端生成动态 ELF；`--ffi-abi` 覆盖 C 返回宽度，如 `atoi=s32`/`foo=u64`/`bar=cstr`）。
- **`run`**：编译并执行；`--` 之后的参数传给程序（`args()` 可见）。
- **`build`**：`-o` 指定输出；`--release` 使用 `-O3 -DNDEBUG`（原生后端忽略）；`--debug` 使用 `-O0 -g`；默认 `-O2`。`--emit-cpp` 输出生成的 C++ 源码到 stdout。
- **`check`**：只做词法/语法/类型检查。
- **`test`**：编译并运行测试块；支持目录递归查找 `.hy` 文件；`--backend=native` 用自研原生后端运行测试（每项测试在 worker 线程执行，失败/panic 被捕获后继续）。
- **`new <name>` / `init`**：创建项目骨架（`hydrogen.toml`、`src/main.hy`、`tests/test_blocks/basic.hy`）。
- **`fmt`**：格式化 `.hy` 文件（默认作用于当前项目/目录，跳过 `.hydrogen`、`target`、`.git`、`node_modules`）；`--check` 若有文件需要修改则以 1 退出；`--quiet` 减少输出。
- **`lsp`**：在 stdin/stdout 上运行 JSON-RPC 语言服务器（LSP 3.17 基础子集）：诊断、悬停（签名/类型/内建函数）、跳转定义、文档格式化。
- **`hydrogen.toml`**：

```toml
[package]
name = "app"
version = "0.1.0"
entry = "src/main.hy"

[dependencies]
util = { path = "../util", version = "^0.3.0" }
gitlib = { git = "https://example.com/gitlib.git", rev = "main", version = "~0.4.0" }

[ffi]
includes = ["string.h", "math.h"]
libs = ["m"]
```

  - 版本约束：精确版本、`^x.y.z`、`~x.y.z`、`*`；不满足时构建失败。
  - git 依赖克隆到 `.hydrogen/deps/`；`hydrogen.lock` 记录 source/version/rev/commit，后续构建复用锁定的 commit；变更 `rev`/`source` 会重新解析。
  - 当前限制：无 registry/发布命令；git 依赖需要系统 `git`；依赖冲突仅做同名不同源/版本检查。
- 环境变量 `CXX` 可指定 C++ 编译器（默认 `g++`）；原生后端不调用外部工具链。
- 构建产物在 `.hydrogen/` 下；生成的 C++ 和嵌入的运行时头文件会保留，便于排查问题。

---

## 6. 构建与测试

```bash
make                # 构建 build/hydrogen
make test           # 端到端测试（249 项）
make test-sanitize  # ASan/UBSan 检查（编译器前端 + 原生构建 + 生成代码运行）
make fuzz           # 确定性 fuzz 冒烟（270 次编译器运行）
make examples       # 运行示例（跳过需要手工交互的 HTTP 服务/客户端）
make bench          # 基准测试（自动探测 Go/Java/Node）
make clean          # 清理 build/、src/runtime_embedded.hpp、.hydrogen/
```

测试套件结构（共 249 项）：

- `tests/run/`（48）：运行测试（`.out` 期望输出；可带 `.args`、`.in`、`.exit`、`.err`、`.flags`）
- `tests/test_blocks/`（1）：测试块文件（`hydrogen test`）
- `tests/compile_fail/`（47）：编译失败诊断测试（stderr 必须包含 `.err` 子串）
- `tests/cli/`（11）：版本、帮助、构建/执行、`--emit-cpp`、check、无 main、测试目录、参数/stdin、缺失文件/导入
- `tests/native/`（19）：15 个原生运行测试 + 自包含 ELF 验证（无 PATH/CXX）、`auto` 使用原生、`auto` 回退 C++、原生不支持错误（>8 参数）
- 原生运行测试差分（48）：`native_run_parity` 用 `--backend=native` 运行全部 `tests/run/*.hy` 并逐字节比对（含 threads/thread_panic/ffi_demo）
- 原生语义探针（44）：`tests/native_probes/*.hy` 与参考 `.out/.exit/.err` 比对（含并发/Channel/线程 panic、JSON 最短浮点、parse_float hex、运行时 IO 边界、clock 纪元等；另有 4 个编译失败诊断探针由 `tests/native_diff.py` 覆盖）
- 原生 test 模式（3）：`native_test/test_blocks`、`native_test/directory`、`native_test/failure_capture`（失败测试捕获后继续并 exit 1）
- `tests/fmt/`（8）：格式化结果、`--check`、幂等、项目默认路径、语法错误不改文件、示例与仓库整体已格式化
- `tests/http/`（4）：示例构建、`/health`、404、客户端示例
- `tests/lsp/`（8）：initialize、干净诊断、hover 调用/局部变量、definition、formatting、错误诊断、shutdown
- `tests/native_diff.py`：C++ vs 原生全量差分/审计（run+probe+compile_fail），生成 `tests/native_diff_report.md`
- `tests/tools/`：运行时模块独立自测与 x86-64 编码器自测
- `tests/run_tests.py`：统一测试入口；`tests/run_sanitizers.sh`：ASan/UBSan；`tests/fuzz_smoke.py`：fuzz 冒烟

当前结果：**249 passed, 0 failed**（以 `python3 tests/run_tests.py` 输出为准）；`tests/native_diff.py` 全量差分 96/96 通过（48/48 run、44/44 probes、4/4 compile_fail；0 mismatch/unsupported）；`make test-sanitize`、`make fuzz`（270 次运行）通过；各 `tests/tools/rt_*_test`（含 rt_thread、ffi_prod_test）与 `x64_selftest` 通过。

**基准工具链**：`benchmarks/run_bench.py` 会探测 `go`、`java`/`javac`、`node`；也可通过 `GO`、`JAVA`、`JAVAC` 环境变量指定，或在 `~/toolchains/go/bin/go`、`~/toolchains/jdk-*/bin/` 下查找。本轮验证使用 Go 1.27.5 与 Corretto 21.0.13（均未随仓库分发）。

---

## 7. 目录结构

```text
hydrogen/
├── Makefile
├── README.md
├── docs/
│   ├── SPEC.md          语言规范
│   ├── COMPILER.md      编译器架构与实现
│   ├── ROADMAP.md       路线图
│   └── CHANGELOG.md     版本记录
├── src/
│   ├── common.hpp/.cpp  通用工具与诊断
│   ├── lexer.hpp/.cpp   词法分析
│   ├── ast.hpp          AST 定义
│   ├── parser.hpp/.cpp  递归下降 + 优先级分层解析器
│   ├── types.hpp/.cpp   类型表示与类型替换
│   ├── sema.hpp/.cpp    名称解析、类型检查、模式穷尽性、trait 检查
│   ├── codegen.hpp/.cpp C++20 代码生成（默认后端）
│   ├── manifest.hpp/.cpp 项目清单、依赖解析、lockfile、new/init
│   ├── fmt.hpp/.cpp     格式化器
│   ├── lsp.hpp/.cpp     LSP 服务器（JSON-RPC over stdio）
│   ├── arm64.hpp/.cpp   AArch64 机器码编码器 + ELF64 生成器
│   ├── x64.hpp/.cpp     x86-64 机器码编码器 + ELF64 生成器（独立交付，未接入主构建）
│   ├── native_runtime.hpp/.cpp 原生后端基础纯系统调用运行时
│   ├── native_rt_str.hpp/.cpp   原生字符串/数组辅助运行时
│   ├── native_rt_float.hpp/.cpp 原生 Float 格式化运行时
│   ├── native_rt_map.hpp/.cpp   原生 Map 运行时
│   ├── native_rt_io.hpp/.cpp    原生 env/IO/时间/exec 运行时
│   ├── native_rt_json.hpp/.cpp  原生 JSON 运行时
│   ├── native_rt_math.hpp/.cpp  原生数学函数运行时
│   ├── native_rt_net.hpp/.cpp   原生 TCP 运行时
│   ├── native_codegen.hpp/.cpp 原生后端代码生成（v2）
│   ├── main.cpp         CLI 与驱动
│   └── runtime_embedded.hpp  （构建时由运行时头文件生成）
├── runtime/
│   └── h_runtime.hpp    header-only C++ 运行时（含 JSON/时间/进程/TCP/并发）
├── tools/
│   └── embed_runtime.py 将运行时嵌入编译器二进制
├── examples/            示例程序（hello/fizzbuzz/fib/shapes/errors/word_count/json_tool/http_server/http_client + data.json）
├── benchmarks/          基准程序（.hy/.cpp/.go/.java/.py/.js）、运行脚本、RESULTS.md
└── tests/               端到端测试（run/compile_fail/cli/native/native_probes/native_diff/fmt/http/lsp/test_blocks/fuzz/sanitizer/tools）
```

---

## 8. 已知限制

- **后端**：
  - 默认 C++ 后端生成 C++20，需要系统 `g++`（或 `$CXX`）和标准库；生成代码依赖 GNU 语句表达式，使用 `-std=gnu++20`。
  - 自研原生后端（ARM64）：完整核心语言、并发（线程/Channel）、C/C++ FFI（动态 ELF，仅 extern 程序）、test 模式、JSON/IO/时间/exec/TCP 内建已覆盖（见 4.20）；仍缺 TCP DNS/IPv6/TLS；FFI 仅主线程、无头文件解析/自动 ABI、无数据符号/回调/可变参数；性能优化进行中（当前约 `-O3` C++ 的 2–6 倍慢，路线见 `docs/PERF_PLAN.md`）；仅支持 ARM64 Linux；x86-64 仅有编码器/ELF 基础设施（`src/x64.*`，未接入 H 代码生成）；尚未自举。
  - 原生后端与 C++ 参考后端的剩余差异：TCP 缺少 DNS/IPv6 与相应错误路径；FFI 仅主线程/不运行 atexit/C++ 静态析构/stdio flush；数学极端参数/NaN payload 非全面 bit-exact；全部堆内存 bump 分配不回收；线程栈/Channel 无界不回收。0.4.0 已对齐 `clock()`（首调用纪元）、JSON 最短往返浮点、`parse_float` hex/下溢、`tcp_read(<=0)`、`read_file` 目录、`write_file` 模式、`exec` ENOEXEC 与 NaN 传播。
- **类型系统**：无递归值类型（可用 `Json` 处理递归数据）；无 `dyn Trait`、trait 默认方法、关联类型、泛型 trait 方法、`impl Trait`、运算符重载、宏、反射、`unsafe`。
- **闭包**：按值捕获，不能修改捕获变量；没有引用捕获。
- **泛型**：无显式类型实参语法；无 const 泛型；结构体/枚举类型参数不能带 trait 约束；`Map` 的泛型键需在实例化时是可哈希类型（否则可能在生成 C++ 阶段报错）；泛型构造器（如 `Option::None`）需要类型上下文，不会从后续实参/分支反向推断。
- **模式匹配**：不支持守卫、or-pattern、范围模式、结构体模式。
- **迭代**：`for` 循环迭代数组/字符串时，循环体不能修改被迭代的根变量；需要修改时先复制（例如 `arr.slice(0, arr.len())`）。
- **常量初始化**：常量是首次使用时的惰性初始化；直接循环依赖会报错，但通过函数调用形成的初始化循环未做检测，应避免。
- **字符串**：按 UTF-8 字节索引/切片，不按 Unicode 码点/字素簇处理；`String.split`/`slice` 以字节为单位；`chars()` 返回单字节字符串。
- **数值**：整数溢出回绕；没有溢出检查；浮点到整数转换在越界/非有限时 panic；整数除法除零 panic。
- **打印**：Map 的迭代顺序未指定（`Map` 使用 `std::unordered_map`）；字面量格式字符串的 `{}` 数量在编译期检查，变量格式字符串在运行时检查；`Json` 对象序列化按键排序。
- **并发**：`spawn`/channel 在 C++ 与原生后端均可用；无 async/await、无结构化并发、无有界 channel、无任务取消/select；原生线程栈与 Channel 节点不回收（bump/mmap 不释放）；`JoinHandle` 析构时分离未 join 的线程（原生不跟踪未 join 线程）。
- **FFI**：仅 `extern "C"` 标量/字符串参数与返回（Int/Float/Bool/String/Unit）；无结构体/指针/回调/可变参数/`unsafe`，>8 参数不支持；需要头文件（`--include`，原生仅非空校验）与链接库配置；C++ 库需 `extern "C"` 包装（异常不得穿越 H 帧）；原生后端 FFI 仅主线程，C ABI 返回宽度依赖内置表或 `--ffi-abi`，无数据符号/重定位与 rpath。
- **TCP/HTTP**：仅明文 TCP；无 TLS/HTTP 客户端高级库；`tcp_read` 单次返回当前可用字节，需自行循环组包；无 DNS 缓存；HTTP 示例仅用于演示；原生后端 TCP 仅支持 IPv4 字面量与 `localhost`（无 DNS/IPv6），`tcp_connect` 使用示例需 127.0.0.1。
- **工具链**：格式化器保留原始换行结构（不自动重排长行）；LSP 仅支持诊断/hover/definition/格式化（无补全、重命名、文档符号、代码操作）；无调试器/DWARF 集成；包管理无 registry/发布/离线 vendor 命令；无 Windows/macOS 支持（主要面向 Linux）。
- **性能承诺**：见第 3 节。H 默认后端对 C++ 基本持平（0.97x–1.32x）；对 Go/Java 在 4 个基准上为 1.30x–80x（几何平均约 4.19x / 6.40x，含 `loop_sum` 闭式优化因素）；对 Python/Node 显著更快。不能推广为“对所有程序都更快”。原生后端目前慢于 C++ 约 3.0–5.7 倍（真实循环接近 Go；`loop_sum` 闭式差异除外），优化路线见 `docs/PERF_PLAN.md`。
- **标准库**：无正则、TLS、加密、压缩、日期时间格式化、日志框架；进程/文件/环境 API 较基础。

---

## 9. 文档

- [语言规范](docs/SPEC.md)
- [编译器架构与实现](docs/COMPILER.md)
- [路线图](docs/ROADMAP.md)
- [版本记录](docs/CHANGELOG.md)
- [基准结果](benchmarks/RESULTS.md)
- [原生后端差分审计报告](tests/native_diff_report.md)
- [x86-64 编码器说明与移植指南](tests/tools/x64_notes.md)
- 运行时模块说明与自测：`tests/tools/rt_{str,float,map,io,json,math,net}_test.cpp`、`x64_selftest.cpp`

---

## 10. 设计立场

Hydrogen 的目标不是“功能最多的语言”，而是：

1. **小**：核心语法和运行时保持小；能用标准库/内建函数解决的不放进语法。
2. **可预测**：AOT、无 JIT、无 tracing GC、无隐藏线程（并发显式 `spawn`/`channel`）。
3. **安全默认**：不可变优先、无空指针、无未定义行为（在 H 语义层面）；错误用 `Option`/`Result` 表达。
4. **够快**：通过静态类型、值语义、无 GC、C++ 优化器后端，达到接近 C++ 的性能。
5. **自主可控**：默认 C++ 参考后端之外提供完全自研的原生后端（机器码 + ELF + 系统调用运行时）；0.4.0 已覆盖完整核心语言、并发、C/C++ FFI、test 模式与主要运行时；按计划将移除 C++ 后端/外部语言工具链，随后接入 x86-64 代码生成、优化性能并探索自举。
6. **可验证**：每个语言特性都有端到端测试；性能用基准说话，不用营销数字；已知限制明确记录。

“比普通语言快 10%–30%”是一个需要绑定比较对象、基准集和测量方法的承诺。当前版本报告：对 C++ 基本持平；对 Go/Java 在现有基准上快于 10%–30%（最低 1.30x / 1.82x）；对 Python/Node 显著更快；原生后端仍处于优化阶段（3.0–5.7x C++；目标接近 C++ 并快于 Go/Java）。
