# Hydrogen 编译器架构与实现

本文档说明 Hydrogen 0.5.0-dev（预开发）的实现方式，以及若干关键设计决策。语言语义见 [SPEC.md](SPEC.md)。

---

## 1. 总览

```text
.hy 源文件
   │  递归 import 解析
   ▼
Lexer（手写）
   ▼
Parser（递归下降 + Pratt 表达式解析）
   ▼
AST
   ▼
Sema（名称解析、类型检查、类型推断、trait 检查、模式穷尽性）
   ▼
NativeCodegen（AST → AArch64 机器码；唯一的 H 后端）
   ▼
纯系统调用运行时模块（编译器发射的机器码）+ ELF64 生成器
   ▼
无 extern：静态自包含 ELF（不依赖 libc/libm）
有 extern：动态链接 ELF（ld.so + C/C++ 库，FFI）
```

工具链外围：`manifest.cpp`（项目/依赖/lockfile）、`fmt.cpp`（格式化器，`fmt`）、`lsp.cpp`（LSP 服务器，`lsp`）、`main.cpp`（CLI 与驱动）。

编译器本身是 C++20 程序，位于 `src/`，只依赖 C++ 标准库，不依赖 LLVM、ANTLR、Bison 等第三方库；编译器启动后不依赖外部文件，原生运行时发射器与机器码编码器均编译进单一二进制。**H 程序的唯一后端是自研原生后端**：0.5.0-dev 起已彻底移除原 C++ 代码生成后端、生成 C++ 运行时与嵌入流程；H 程序不再生成 C++，构建/运行不需要 `g++`、汇编器、链接器、libc 或 libm（FFI 程序按运行时需求动态链接 C/C++ 库）。编译器自身仍以 C++20 实现并用 C++ 编译器构建，直到未来自举。

---

## 2. 源码组织

| 文件 | 职责 |
|---|---|
| `src/common.hpp/.cpp` | `SourceLoc`、`CompileError`、诊断格式化、文件读取 |
| `src/lexer.hpp/.cpp` | 手写词法分析器；Token 包含位置、字面量值；支持嵌套块注释 |
| `src/ast.hpp` | AST 节点：表达式、语句、模式、声明、类型语法；同时存放语义分析后填充的解析信息（类型、目标、ref_kind 等） |
| `src/parser.hpp/.cpp` | 递归下降解析器；表达式用分层递归实现优先级；支持可选分号/换行终止、`if`/`match` 表达式、lambda、泛型、trait/impl |
| `src/types.hpp/.cpp` | 类型表示、类型替换、打印；类型变量/类型参数 |
| `src/sema.hpp/.cpp` | 语义分析：注册类型/函数/trait/impl/常量、解析类型、类型检查、统一/推断、模式穷尽性、trait 约束/默认方法注入、常量依赖 |
| `src/manifest.hpp/.cpp` | `hydrogen.toml` 解析（TOML 子集）、路径/git 依赖解析与版本约束、`hydrogen.lock`、缓存、`new`/`init` 骨架 |
| `src/fmt.hpp/.cpp` | 格式化器：词法 + 语法校验、注释扫描、基于 token 的逐行布局、缩进/空格规范化、幂等输出 |
| `src/lsp.hpp/.cpp` | LSP 服务器：stdio JSON-RPC、文档分析（复用 Lexer/Parser/Sema）、诊断、hover、definition、formatting、completion、documentSymbol、prepareRename/rename |
| `src/hjson.hpp` | 编译器内部的精简 JSON 值/解析器（供 LSP JSON-RPC 使用；不用于生成 H 程序） |
| `src/arm64.hpp/.cpp` | 自研 AArch64 机器码编码器（原子/TLS 指令、FMA、约 120 条指令形态、标签/fixup）、静态 ELF64 生成器（双 PT_LOAD、64 KB 对齐）与动态 ELF 生成器（PT_INTERP/PT_DYNAMIC/DT_HASH/DT_RUNPATH/PLT/GOT/eager binding） |
| `src/native_runtime.hpp/.cpp` | 原生基础运行时：纯系统调用机器码（write/mmap/exit_group、打印、分配器、字符串/数组基础、args、panic） |
| `src/native_rt_str.hpp/.cpp` | 原生字符串/数组辅助（完整 String/Array 方法、parse_int/parse_float、基数排序等） |
| `src/native_rt_float.hpp/.cpp` | 原生 Float 格式化（精确 15 位有效数字 `%g`） |
| `src/native_rt_map.hpp/.cpp` | 原生 Map 运行时（线性扫描 + eq/clone 回调） |
| `src/native_rt_io.hpp/.cpp` | 原生 env/read_line/文件/时钟/sleep/exec 运行时 |
| `src/native_rt_json.hpp/.cpp` | 原生 JSON 运行时（parse/stringify/pretty/eq/访问器 + 最短往返浮点） |
| `src/native_rt_math.hpp/.cpp` | 原生数学函数（sin/cos/tan/log/exp/pow） |
| `src/native_rt_net.hpp/.cpp` | 原生 TCP/DNS/IPv6 运行时（listen/accept/read/write/close/connect；/etc/hosts、resolv.conf、UDP A/AAAA、TCP 回退与重试） |
| `src/native_rt_thread.hpp/.cpp` | 原生线程/Channel/JoinHandle 运行时（clone/futex/TPIDR_EL0；无界与有界 channel、try_send/len/阻塞 send/close 唤醒） |
| `src/native_ffi.hpp/.cpp` | 原生 FFI 头文件原型解析/ABI 推断/原型校验、DSO 符号校验、`--link`/`--include`/`--ffi-abi`/`[ffi.abi]`、SONAME/RUNPATH、PLT 标签 |
| `src/native_rt_ffi.hpp/.cpp` | 原生 FFI 运行时辅助（`h_rt_str_to_cstr`；仅 FFI 路径发射） |
| `src/x64.hpp/.cpp` | x86-64 机器码编码器 + 静态 ELF64 生成器（已接入 x64 后端） |
| `src/x64_runtime.hpp/.cpp` | x86-64 纯系统调用核心运行时（write/exit/panic/alloc/i64_to_str/str_*/arr_* 等） |
| `src/pe64.hpp/.cpp` | PE32+（x86-64 Windows）EXE 映像写入器（独立基础，未接入代码生成；见 §8.4b） |
| `src/x64_codegen.hpp/.cpp` | x86-64 原生后端代码生成（阶段三 b：标量/控制流/函数/栈参数、字符串/数组基础与迭代/索引/完整方法集/数组非闭包方法、struct/enum/Option/Result/match/guard/or-pattern、Float/聚合格式化、位精确数学、const、深克隆/相等、args/动态格式/eprintln） |
| `src/native_codegen.hpp/.cpp` | 原生后端代码生成：AST → AArch64 机器码（值模型、泛型单态化、闭包、值语义、内建/方法、辅助函数按需发射、性能优化） |
| `src/main.cpp` | CLI、import 加载、构建目录管理、项目模式、原生后端驱动（直接写 ELF）、运行/测试子进程 |
| `src/x64.cpp` 等 | 见上表；无其他语言后端 |

编译器 release 构建产物 `build/hydrogen` 约 1.9 MB，包含格式化器、LSP 与原生后端编码器/运行时发射器/代码生成；没有嵌入的 C++ 运行时头文件。

---

## 3. 前端

### 3.1 词法分析

- 手写字符扫描；维护行列号；所有 Token 带 `SourceLoc`。
- 支持 `//`、可嵌套 `/* ... */`。
- 数字：`0x`/`0b`/`0o`/十进制、下划线、浮点指数；使用 `stoll`/`stod` 检查范围。
- 字符串：处理转义、`\xHH`、`\u{...}` 并编码为 UTF-8；不支持多行字符串（换行报错）。
- 错误立即抛出 `CompileError`（带位置），CLI 打印源码行和插入符。

### 3.2 语法分析

- 声明：`import`、`fn`、`struct`、`enum`、`impl`、`trait`、`const`、`type`、`test`。
- 表达式优先级分层；赋值右结合；`if`、`match`、块和 lambda 是表达式；`while`/`for`/`loop` 是语句。
- 分号可选：通过“上一个 Token 的行号”和“表达式嵌套深度”判断语句边界；在括号/方括号/调用参数/字面量内部不按换行终止。方法调用点号后的 `(` 也会检查是否同一行，避免把下一行的括号误认为方法调用。
- 类型语法同时支持 `(A, B) -> R` 和 `fn(A, B) -> R`；嵌套泛型用 `>>` Token 拆分处理。
- 结构体/枚举/参数/实参等允许尾随逗号。
- `impl` 解析：先解析一个类型；若后面是 `for`，前面是 trait 名，后面是目标类型；否则是固有实现。
- trait 方法必须无函数体，以 `;` 或换行结束。

### 3.3 AST 与语义标注

AST 节点除语法信息外，还保存语义分析结果，供代码生成直接使用：

- 每个表达式有 `TypePtr type`。
- 标识符有 `ref_kind`（局部/常量/函数/内建/内建常量/枚举构造器/静态方法）、`ref_name`、`ref_impl`、`ref_variant`、`ref_type_args`。
- 方法调用有 `method_kind`（固有/trait/内建）、`method_impl`、`method_trait`、`method_builtin`、`method_type_args`、`method_mutating`。
- 模式有解析后的枚举定义、变体索引、类型。
- lambda 有解析后的参数类型和返回类型。
- 函数/方法/结构体/枚举有解析后的类型、泛型 owner id、类型参数信息。

这样做的好处是代码生成阶段不需要再做名称解析或类型推断，只需要按约定翻译。

---

## 4. 语义分析

### 4.1 注册顺序

1. 内建枚举 `Option<T>`、`Result<T, E>`（合成的 `EnumDecl`，带 `builtin` 标记）。
2. 用户 struct/enum 名称、类型参数个数、owner id；检查类型命名空间冲突。
3. 类型别名名称。
4. 解析 struct 字段、enum 变体字段（递归解析类型表达式；别名按需展开）。
5. 解析所有别名（这样即使别名从未使用，递归别名也会被诊断）。
6. 注册 trait：解析方法签名；`Self` 是 owner 为 trait 的特殊类型参数。
7. 注册顶层函数签名（类型参数约束、参数类型、返回类型；`main` 约束）。
8. 注册常量名称与可选类型标注。
9. 注册 impl：
   - 解析 impl 类型参数及约束；
   - 解析目标类型；
   - 检查 trait/固有实现规则、重复实现、重复方法、静态方法/变体冲突；
   - 解析方法签名（含方法自身类型参数）；
   - trait 实现逐方法校验签名一致性；
   - 记录 `method_index` 和 impl 在全局 impl 列表中的索引。
10. 检查递归值类型（按字段类型收集依赖，DFS 检测环）。
11. 检查常量初始化表达式（按依赖递归，记录拓扑顺序 `const_order`）。
12. 检查顶层函数体、impl 方法体、测试块。

### 4.2 类型表示与统一

`Type` 的 kind：

```text
Int Float Bool String Unit Never
Struct Enum Array Map Function TypeParam TypeVar Range
```

- `TypeParam`：声明处的刚性类型参数，带 `owner_id`、`index`、`name`、`bounds`。
- `TypeVar`：推断用的柔性变量，带可变绑定；`pruneType` 跟随绑定。
- `Struct`/`Enum`：指向声明并携带类型实参；`Array`/`Map`/`Function` 递归携带子类型。
- `unify(a,b)`：
  - 绑定未绑定的 TypeVar（带 occurs check）；
  - TypeParam 只与相同 owner/index 的 TypeParam 统一；
  - 结构体/枚举要求同一 def 且实参逐一统一；
  - Array/Map/Function 递归统一；
  - `Never` 是严格类型，但 `requireAssignable` 允许 `Never` 赋给任何类型；
  - 没有隐式数值转换。
- 泛型调用：为每个类型参数创建 fresh TypeVar，替换参数/返回类型；用实参和期望类型统一推断；推断完成后要求所有类型参数已解析，并检查 trait 约束。
- `typeToString` 用于错误信息。
- 类型替换 `substituteType` 同时用于泛型实例化、结构体字段类型实例化、trait 签名匹配。

### 4.3 名称解析与作用域

- 作用域栈保存局部变量（类型、可变性、声明时 lambda 深度）。
- 顶层名称：函数、常量、类型、trait、别名、内建函数。
- 局部变量可遮蔽全局名称；同一作用域重复声明报错；嵌套块可遮蔽。
- 闭包深度：进入 lambda 时 `current_lambda_depth_++`；赋值检查要求变量声明深度等于当前深度，因此捕获变量只读。
- 函数/方法的参数放入作用域；方法还放入 `self`。
- 常量按需递归检查，检测直接循环依赖并生成 `const_order`；代码生成时每个常量是一个返回 `const T&` 的访问器函数，内部使用函数局部静态变量实现首次使用时的惰性初始化。

### 4.4 语句与块类型

- `let`/`var`：检查初始化表达式；带标注时以标注为期望类型；无标注时要求表达式类型不含未解析 TypeVar。
- 块：无尾表达式时，如果最后一条语句“必然退出”，类型为 `Never`，否则 `Unit`。`blockAlwaysExits` 检查 `return`/`break`/`continue`、类型为 `Never` 的表达式/块/无 break 的 `loop`。
- 循环：
  - `loop` 若在“当前循环层级”没有 `break`（排除嵌套循环和 lambda），类型为 `Never`；
  - `break`/`continue` 只能在循环内；lambda 会重置循环深度。
- `for` 支持 Range/Array/String；Range 只允许直接作为 `for` 的迭代器，其他位置报错。
- `return`：检查当前函数/闭包返回类型；`return;` 仅在返回 `Unit` 时合法；返回 `Never` 的函数必须发散。

### 4.5 表达式检查要点

- 二元/一元运算在类型检查时决定结果类型；`Never` 操作数会使整个表达式类型为 `Never`（逻辑运算 `&&`/`||` 的右操作数例外，保持短路类型）。
- 函数调用：
  - 顶层函数：直接实例化、检查实参、推断类型实参、检查约束；
  - 内建函数：单独的类型规则（`print`/`format` 可变参数、`len`、`filled_array` 等）；
  - 枚举构造器：`Enum::Variant(...)` 或无负载 `Enum::Variant`，从实参/期望类型推断枚举类型实参；
  - 静态方法：`Type::method(...)`，推断 impl 和方法类型参数；
  - 函数值调用：检查 `callee` 类型为函数类型。
- 方法调用：
  - 先检查接收者；
  - 内建集合/字符串/Option/Result/数值/布尔方法；
  - 用户结构体/枚举：固有方法优先，然后 trait 实现；
  - 类型参数：在其约束 trait 中查找；
  - 原始类型：内建方法（若存在）优先，然后 trait 实现；
  - 多个 trait 同名方法歧义报错；
  - 修改集合的方法要求接收者可写。
- `?`：根据外层函数/闭包返回类型检查 Option/Result 规则；Result 错误类型必须统一。
- 赋值：目标必须是可写位置；复合赋值检查操作数类型；字符串索引赋值报错；Map 读取缺失键和数组/字符串越界是运行时 panic。
- 字符串/数组/Map 索引、字段访问、结构体字面量、Map 字面量、数组字面量、lambda、`if`、`match` 等均有明确的期望类型传播规则。
- 结构体/Map/数组/泛型构造在无期望类型且无法从内容推断时报错（例如空数组、`Option::None`、`[]` 等）。
- `Never` 实参：允许调用，调用整体类型为 `Never`，代码生成阶段只求值到第一个发散实参；类型参数推断会跳过 `Never` 实参。`Never` 不能作为二元/一元运算的普通操作数（除发散本身）。

### 4.6 模式匹配与穷尽性

模式检查 `checkPattern`：

- 绑定模式在当前 arm 的作用域声明不可变变量；同一模式中绑定名不能重复。
- 枚举变体模式要求接收者是枚举类型，路径必须是 `Enum::Variant`，变体存在，子模式数量与字段数一致；字段类型按枚举实参替换后递归检查子模式。
- 字面量模式要求接收者类型匹配（Int/Bool/String）。
- 通配符/绑定在顶层视为 catch-all；catch-all 之后的分支报不可达。

穷尽性由 `patternsCover(types, rows)` 实现，是一个模式矩阵递归算法：

- 输入：列类型列表和模式行（每行一个模式列表）。
- 空类型列表：有行即覆盖。
- 空行：不覆盖。
- 首列是枚举：对每个变体，把行特化到该变体（通配符行保留剩余列；匹配该变体的行展开子模式 + 剩余列），递归检查所有变体。
- 首列是 Bool：分别对 false/true 特化，递归检查两者。
- 其他类型（Int/String/Unit/结构体/数组/Map/函数/类型参数）：只有通配符/绑定行参与默认矩阵，递归检查剩余列；因此 Int/String 匹配必须提供通配符。
- 这支持嵌套枚举穷尽性（例如 `Option<Option<Int>>` 的 `Some(Some(x))`/`Some(None)`/`None`），同时拒绝遗漏情况。

### 4.7 Trait 与约束检查

- trait 方法签名解析时，`self` 类型为 `Self` 类型参数；其他参数/返回类型可引用 `Self`。
- 实现签名校验：把 trait 方法签名中的 `Self` 替换为目标类型，逐参数和返回类型与实现签名统一。
- trait 实现自身的类型参数可带约束；匹配 trait 实现时，`matchTypePattern` 绑定 impl 类型参数后，递归检查这些参数的约束（`typeImplementsTrait`）。
- `typeImplementsTrait(concrete, trait)`：
  - 若 concrete 是 TypeParam：检查其 bounds；
  - 否则遍历所有 trait impl，目标模式匹配后检查 impl 类型参数约束。
- 泛型函数/方法/静态方法调用点调用 `checkTraitBounds`。
- 泛型 impl 的约束在方法调用/静态调用时检查。

---

## 5. 驱动与构建流程

`src/main.cpp`：

1. **项目模式**：未给输入文件时，`findManifestUpward` 查找最近的 `hydrogen.toml`，`resolveProject` 解析路径/git 依赖、校验版本、写入 `hydrogen.lock`、收集 `src/` 搜索路径与 `[ffi]` 配置；`entry` 默认 `src/main.hy`。
2. `loadFile` 递归解析 import：规范化路径、已加载集合去重（支持循环导入）、词法/语法分析后合并声明；按导入文件目录、项目搜索路径、当前目录、`src/` 查找；找不到报错。
3. `Sema::run()`。
4. 调用 `NativeCodegen`（唯一后端）：`compileToNative()` 生成最终 ELF 字节，写入目标路径并 `chmod 0755`；**不启动任何子进程**（测试中把 `PATH`/`CXX` 指向不存在路径也能构建）。无 `extern` 的程序生成静态自包含 ELF；有 `extern` 的程序生成动态链接 ELF。原生不支持的构造抛出 `NativeUnsupported`，CLI 以 `native backend: ...` 诊断并返回非零。
5. `run` 使用 `execv` 替换当前进程；`test` 用 `fork`/`waitpid` 运行测试二进制并聚合结果（测试块在原生 test 模式中以 worker 线程执行，捕获 panic 后继续）。
6. 错误通过 `CompileError` 抛出，CLI 打印带源码片段的诊断并返回非零。

**CLI 兼容性**：`--backend=native` 仍被接受（无操作）；`--backend=cpp`、`--backend=auto`、`--emit-cpp` 会被明确拒绝并提示 C++ 后端已移除；`--release` 保留为兼容无操作；`-g`/`--debug` 为 `aarch64-linux` 静态 ELF 发射 DWARF v4 调试信息（`.symtab`/`.debug_info`/`.debug_line`，不改机器码；详见 docs/DEBUG.md）；`--release`/`--debug` 保留为无操作（原生输出始终为优化机器码）。`--include`/`--link`/`--ffi-abi` 配置 FFI；`build -o`、`test` 目录递归、`new`/`init`/`fmt`/`lsp` 行为不变。

附加子命令：`fmt`（`fmt.cpp`）、`lsp`（`lsp.cpp`）、`new`/`init`（`manifest.cpp`）。

---

## 6. 测试与验证

稳定性保障、边界与验证记录见 [STABILITY.md](STABILITY.md)。

- 发布门禁脚本：`tests/release_check.py`（`--full` 追加 sanitizer/fuzz/x64 数学/PE64 自测；`--remote-host win` 追加真实 WSL x64 与远程运行器自测；`--require-remote` 把远程失败计入门禁；生成 `tests/release_check_report.md`（不入库））。门禁步骤（2026-12-19 扩充后 12 步）：build、fmt-check、run-tests、golden-audit、x64-suite、x64-corpus、stability、large-frame、games（38 项）、win-structural（174 项）、remote-selftest（20 项，fake ssh）、x64-selftest；`--full` 追加 sanitizers、fuzz-smoke、x64-math、pe64-selftest；`--remote-host win` 追加真实 WSL/Windows 检查。。
- 端到端测试：`tests/run_tests.py`（当前 **618 passed, 0 failed**）
  - `tests/run/*.hy`（134）：默认（原生）后端运行并比对 stdout/exit/stderr；支持 `.args`、`.in`、`.exit`、`.err`、`.flags`。
  - `tests/test_blocks/*.hy`（1）：`hydrogen test`（原生 test 模式）。
  - `tests/compile_fail/*.hy`（199）：必须失败，且诊断包含 `.err` 中的子串（含 match guard/or-pattern、range/struct 模式穷尽性与字段/类型/绑定规则、Box/递归类型规则、dyn Trait 对象安全/强制转换规则、关联类型/泛型 trait 方法规则、if let/while let 类型/作用域）。
  - CLI 检查（11）：version/help/build/默认原生输出、`--emit-cpp` 已移除报错、check/no-main/test 目录/args+stdin/缺失文件/缺失 import。
  - 项目检查（8）：`new`、`run`、`build`、`test`、`init`、路径依赖+lockfile、版本不匹配、git 依赖+缓存。
  - 原生后端检查（19）：15 个 `tests/native/*.hy` 运行测试 + `--backend=native` 自包含 ELF 验证（无 PATH/CXX、ELF64 AArch64、无 PT_INTERP）+ **默认后端（不传 `--backend`）无 PATH/CXX 仍生成静态 ELF** + 已移除的 `--backend=cpp` 被拒绝 + >8 参数（many_params_supported）成功运行。
  - 原生运行测试（134）：全部 `tests/run/*.hy`（含 `ffi_demo`、`threads`、`thread_panic`、`bounded channel` 等）由原生后端运行并逐字节比对 golden 输出。
  - 原生 test 模式（3）：`native_test/test_blocks`、`native_test/directory`、`native_test/failure_capture`（失败/panic 捕获后继续并 exit 1）。
  - 语义探针（51）：`tests/native_probes/*.hy` 逐项与 `.out/.exit/.err` 比对（并发/Channel/线程 panic、JSON 最短浮点、parse_float hex、运行时 IO 边界、clock 纪元、DNS/TCP 探针等）；`tests/native_probes/compile_fail/` 4 个诊断探针。
  - 格式化器检查（8，含仓库整体 `fmt --check`）、HTTP 示例检查（4）、LSP 检查（46 项：新增成员/模式/路径补全、嵌套 documentSymbol、跨文件/作用域 rename、prepareRename 拒绝、畸形文档健壮性；含 completion/documentSymbol/prepareRename/rename 后共 13 项）。
- 真机/跨平台验证（2026-12-19）：`tests/tools/remote_run.py`（SSH 远程夹具运行器，Linux/Windows/WSL 传输）与 `remote_run_selftest.py`（23 项自测通过）；`--platform wsl --host win` 在真实 x86-64 Linux 内核（WSL2）上运行 `tests/x64` 正向/panic 夹具 **107/107** 与 `--suite corpus`（run+probes）**103/103 通过、30 跳过**（合并 Map/模式后的复验；此前 98/98 与 90/90 通过）；真实 Windows 上 PE64 导入冒烟（`GetStdHandle`/`WriteFile`/`ExitProcess`）输出 `Hello from PE64 on Windows!`、退出码 7。
- `tests/native_diff.py`：冻结 golden 的原生后端回归审计（参考 oracle 为仓库中的 `.out/.exit/.err`/编译失败 `.err`），**403/403 passed**（run 134 + probes 51 + native 15 + compile_fail 199 + probe_compile_fail 4），生成 `tests/native_diff_report.md`；不再构建 C++ 参考实现。
- `tests/x64_corpus_audit.py`：200 个语言用例跨目标审计（199 金标一致、1 明确不支持（aapcs64 ABI）、0 崩溃/其他失败）；`tests/tools/x64_math_test.cpp` 将 x64/ARM64 数学运行时逐位比对（默认 10,873 例，0 不一致）；
- `tests/x64/run_x64_tests.py`（独立）：**294 passed**（233 正向/panic 夹具 + 7 FFI 动态夹具 + 10 FFI 元数据/负例检查 + 3 跨目标 ABI 检查 + 1 unsupported 负例 + 21 CLI/ELF + 13 Windows 构建/拒绝检查；交叉构建 `PATH/CXX=/nonexistent`、ELF64 EM_X86_64/ET_EXEC/无 PT_INTERP/双 PT_LOAD 校验、qemu-x86_64 运行；覆盖聚合/枚举/match/guard/or-pattern、数组/字符串迭代与方法、Float/聚合格式化与位精确数学、String 完整方法、Array 非闭包方法、闭包/函数值/高阶方法、泛型函数/泛型数据/方法、trait 派发/默认方法、实例/静态方法、const、args、动态格式、eprintln、if let/while let）；
- `tests/tools/pe64_selftest.{cpp,py}`（独立 PE64 写入器测试：1082 C++ 检查、3802 Python 检查、10 夹具；含确定性 CheckSum、`.rsrc` 版本资源/应用清单、禁用选项、字节级 golden）；
- `tests/tools/`：运行时模块独立自测（`rt_str_test`、`rt_float_test`、`rt_map_test`、`rt_io_test`、`rt_json_test`、`rt_math_test`、`rt_net_test`、`rt_thread_test`、`rt_barr_test`、`rt_sort_test`、`rt_word_test`）、`ffi_prod_test`、`ffi_stage2_test`、`ffi_proto/`、`perf_probe/` 与 x86-64 编码器自测（`x64_selftest`）；测试专用参考辅助在 `tests/tools/ref_ops.hpp`，不属于编译器或生成程序运行时。
- **稳定性测试**：`tests/stability_smoke.py`（44 组对抗输入：深嵌套、超长 token、畸形字节、深 import、递归多态实例化、并发/JSON/panic 运行时压力；检查超时/信号/stderr 大小）；Parser/Sema/import 深度保护与泛型实例化总量/类型深度上限防止栈溢出/无限展开崩溃；`formatDiagnostic` 截断超长消息与源码行
- `make test-sanitize`：用 ASan/UBSan 构建编译器，扫描前端检查、原生构建与代表性程序运行管线（通过）；`make fuzz`：`tests/fuzz_smoke.py` 确定性随机字节/token/示例变异（含原生构建，270 次运行 0 失败）。
- 基准：`benchmarks/run_bench.py`（native-only；对比手写 C++ `-O3` 参考及 Go/Java/Python/Node.js），结果写入 `benchmarks/RESULTS.md` 与 `benchmarks/latest_results.json`。
- 尚无 C++ 单测框架/覆盖率/CI 配置；x86-64 已纳入独立测试脚本（294 项）、跨目标审计与数学逐位差分；尚未覆盖完整语言/运行时。

---

## 7. 关键设计决策与取舍

| 决策 | 原因 | 代价 |
|---|---|---|
| 唯一自研原生后端（0.5.0-dev 移除 C++ 后端） | 自主可控、无外部工具链/运行时依赖、可直接针对 H 语义做优化 | 需要自行维护编码器、运行时、ABI 与优化；启动时功能覆盖需逐步补齐 |
| 值语义 + 无 GC | 可预测、无停顿、无生命周期标注、无循环引用 | 大对象复制可能变慢（部分由 const 引用/移动优化缓解）；不能共享可变状态 |
| 闭包按值捕获且捕获变量只读 | 避免悬垂引用/数据竞争；实现简单 | 不能写 `counter += 1` 式闭包；需要显式状态对象 |
| trait 静态分派（单态化；支持默认方法） | 无虚表、可内联、支持泛型实现 | 没有运行时多态/`dyn Trait` |
| 可选分号 + 换行终止 | 接近脚本语言的书写体验 | 跨行运算符/方法链需要遵循换行规则；解析器需跟踪嵌套深度 |
| 模式穷尽性用模式矩阵 | 支持嵌套枚举、guard（不计入穷尽性）与 or-pattern 展开的精确检查；步数预算 500k | 实现比“枚举变体集合”复杂；or-pattern 暂禁变量绑定；不支持范围/结构体模式；`if let`/`while let` 解析期脱糖为 match/loop（带 `MatchSugar`/synthetic 标记镜像 if/while 类型规则） |
| 纯系统调用运行时 + bump allocator | 无 libc/libm 依赖，静态 ELF 自包含；实现简单 | 堆/线程栈不回收；长期运行/大量线程需注意内存 |
| FFI 动态 ELF + 头文件原型解析/DSO 校验 | 保留 C/C++ 互操作且无需构建工具链；错误在编译期暴露 | 复杂 C 声明/typedef/按值结构体/回调/变参等需限制或后续扩展；FFI 仅主线程 |
| 编译器自身用 C++20 实现 | 开发效率高、复用成熟标准库 | 构建编译器仍需 C++ 编译器；未来自举 |

---

## 8. 自研原生后端（ARM64）

原生后端位于 `src/arm64.*`、`src/native_runtime.*`、`src/native_rt_*.{hpp,cpp}`、`src/native_ffi.*` 与 `src/native_codegen.*`，不依赖任何外部工具链生成可执行文件。0.5.0-dev 起是默认且唯一后端，覆盖完整核心语言、并发（线程/Channel，含 trait 默认方法与有界 Channel）、C/C++ FFI（头文件 ABI 推断/原型校验/DSO 校验/RUNPATH）、test 模式以及 JSON/文件/环境/时间/进程/TCP（含 DNS 解析与 IPv6 客户端）/数学内建；并已移除全部 C++ 后端与生成运行时。

### 8.1 机器码编码器与 ELF 生成器（`arm64.*`）

- `a64::Asm` 直接产出 32 位 AArch64 指令字：`movz/movk/movImm`、加减乘除、`msub`、逻辑/移位、`cset/csel`、`b/bl/b.cond/cbz/cbnz/ret`、加载/存储（无符号偏移、`ldur/stur`、寄存器偏移、`ldrb/strb`、`stp/ldp` 前/后索引）、浮点（`fadd/fsub/fmul/fdiv/fmadd/fmsub/fneg/fabs/fsqrt/fcmp/scvtf/fcvtzs/frint*`）、`svc`、`brk`。
- 两遍解析：分支 fixup（B/BL imm26、B.cond/CBZ/CBNZ imm19）与绝对地址 fixup（`movz`+`movk` 四个 16 位块）；标签表分别记录代码与数据偏移。
- ELF64 静态可执行文件：两个 `PT_LOAD`（RX 代码/头，RW 数据），无 `PT_INTERP`、无 section header；`e_machine = EM_AARCH64`。
- 段对齐 64 KB：本机内核页大小为 16 KB（Raspberry Pi 内核），若数据段按 4 KB 对齐会与代码段共享同一物理页，第二个 RW 映射会把代码页改成不可执行导致入口 SEGV；64 KB 对齐同时兼容 4/16/64 KB 页内核。代价是 ELF 至少约 64 KB。
- 运行时不链接 libc/libm：所有系统调用通过 `svc #0`（`write=64`、`exit_group=94`、`mmap=222` 等）。

### 8.2 纯系统调用运行时模块

每个模块由独立 C++ 文件发射 AArch64 机器码，遵守统一 ABI：参数 `x0..`/`d0..`，结果 `x0`/`d0`，保留 `x19–x30` 与 `SP`，堆内存只来自基础 bump allocator；模块间按需互相调用（标签在 ELF 构建期解析）。各模块均带独立自测（`tests/tools/rt_*_test.cpp`，生成 ELF 运行并对照测试专用参考辅助 `tests/tools/ref_ops.hpp` / 宿主参考实现；该参考辅助不属于编译器或生成程序运行时）。

- **`native_runtime.*`（基础运行时）**：`h_rt_write`、`h_rt_exit`、`h_rt_panic`（`panic: <msg>` 到 stderr，退出 101）、`h_rt_i64_to_str`/`h_rt_bool_to_str`、`h_rt_str_concat/str_eq/str_cmp`、`h_rt_alloc/realloc`（bump allocator，`mmap` 16 MB region；0.3.0 修复了分配总大小跨 `mmap` 调用被长度覆盖、导致每次分配重复 mmap 与 `realloc` 复制 16 MB 的缺陷）、`h_rt_arr_new/push/filled`、`h_rt_build_args`、`h_rt_print_str` 等。
- **`native_rt_str.*`**：String/Array 辅助标签：`h_rt_arr_clone_shallow/slice/contains/sort/reverse/clear/join/pop/insert/remove`（排序为原地堆排序 O(n log n)，比较函数由 codegen 生成）；`h_rt_str_slice/trim/contains/starts_with/ends_with/replace/to_upper/to_lower/repeat/split/chars/hash`；`h_rt_str_parse_int`、`h_rt_str_parse_float`（0.4.0 新增 hex-float、精确次正规舍入与 ERANGE 分类；核心 `h_rt_str_parse_float_core` + stod 语义/JSON 语义包装；仍保留十进制 >19 位有效数字的极少数 1 ulp 限制与超长精确次正规返回 None 的限制）。
- **`native_rt_float.*`**：`h_rt_float_to_str(x0=bits)` 精确十进制 15 位有效数字 `%g` 格式化（大整数精确提取、round-half-even、±0/inf/nan、科学计数与 `%g` 阈值）；40 万+ 随机/边界用例与 glibc/C++ `setprecision(15)` 逐字节 0 差异。
- **`native_rt_map.*`**：`Map` 头 32B `[len, cap, entries, 0]`，entries 16B `[key,value]` 线性扫描；`new/len/clear/get/set/remove/contains/keys/values/clone`；`eq_fn`/`clone_fn` 回调；Map 键序与 C++ 参考的 `unordered_map` 一致不作保证（JSON 序列化单独按键排序）。
- **`native_rt_io.*`**：`env`、`read_line`、`read_file`（0.4.0 对齐：目录 → `Ok("")`）、`write_file`（创建模式 0666，对齐 ofstream/fopen）、`now_ms`、`monotonic_ms`、`sleep_ms`、`clock`（0.4.0 对齐：首次调用为纪元、返回自首次调用的单调秒）、`exec`（`pipe2`+`clone`+`dup3`+`execve`+`wait4` 捕获 stdout；PATH 搜索；0.4.0 增加 ENOEXEC `/bin/sh` 回退与 fork/pipe/wait 错误文本对齐）；envp 通过 `h_argv`/`h_argc` 惰性推导，也可由自写 `_start` 调 `h_rt_init_env`。
- **`native_rt_json.*`**：JSON 节点为 16 字节 `[tag,payload]`（Null/Bool/Int/Float/String/Array/Map）；`h_rt_json_*` 构造器、`parse`（错误消息与字节位置对齐 C++ `JsonParser`，含 `\uXXXX`/代理对/UTF-8；浮点解析用 `h_rt_str_parse_float_json`，对齐 strtod-finite 的下溢/次正规）、`stringify`/`stringify_pretty`（对象键排序、2 空格缩进、转义）、`eq`、`is_*`/`as_*`（`as_float` 接受 Int）、`get/at/len`。0.4.0 起浮点序列化实现**最短往返**（精确十进制展开 + round-trip 搜索 + libstdc++ to_chars 的 fixed/scientific 规则，与 `std::to_chars` 逐字节一致；1500+ 随机/定向与 11594 个离线值 0 mismatch）；不再依赖 float 模块。
- **`native_rt_math.*`**：`h_rt_sin/cos/tan/log/exp/pow` 双精度实现（纯机器码约 990 条指令 + 168B 2/pi 表）：sin/cos 为 Cody-Waite+FMA 三部分缩减与 19/18 阶多项式，|x|≥2^52 走 Payne-Hanek；tan=sin/cos；log 用 m∈[√½,√2)+atanh 级数（次正规先归一化）；exp 用 2-part ln2 缩减+14 阶多项式+分段 2^k 缩放（含次正规/溢出边界）；pow 实现 C99 特殊值语义、整数二进制幂、负指数倒数与 exp/log 回退。0.4.0 起 NaN 传播按 glibc 规则（一元 NaN 保留符号/payload 并 quiet；定义域错误/±inf → 规范 qNaN；pow 特殊值/NaN 顺序与 libm 逐位一致，新增 53 个 bit-exact 用例）。独立测试 11092 数值用例 + 20+ seeds + NaN 用例通过；常规误差 sin/cos ≤1 ulp、tan ≤3、log ≤2、exp ≤1、pow 普通 ≤~1e-14 相对；大参数/极端指数等限制见头文件。
- **`native_rt_net.*`**：`h_rt_tcp_listen/accept/read/write/close/connect`；错误文本对齐规范；`connect` 支持 IPv4/IPv6 字面量、`localhost`、`/etc/hosts`、`/etc/resolv.conf` nameserver（可用 `H_RESOLV_CONF`/`H_DNS_PORT` 注入测试）、UDP A/AAAA 查询（CNAME/压缩指针/TC→TCP 回退/超时重试/多服务器回退）；`write` 使用 `MSG_NOSIGNAL`；`tcp_read(maxBytes<=0)` 映射为 4096（clamp 1MiB）；无 TLS/DoT/DNS 缓存；`tcp_listen` 仍 IPv4；独立自测 457 checks 与 HTTP 示例端到端通过。
- **`native_rt_thread.*`**：纯系统调用 AArch64 线程/Channel 运行时。`clone`（tls 参数在 x3 → `CLONE_SETTLS`）创建线程，独立 1MiB mmap 栈；`TPIDR_EL0` 保存当前线程状态（主线程 `_start` 清 0、worker = ThreadState*），`h_rt_panic` 据此在线程内捕获消息、置 done、futex wake、`exit(93)` 而不终止进程；`JoinHandle` 共享状态，`join` 在主线程重抛，`join_capture` 返回消息指针；`Channel<T>` 支持无界与有界容量（`channel<T>(capacity)`，capacity<=0 panic；满时 `send` 阻塞由 futex 序列字唤醒；`try_send`/`len`），自旋锁 + FIFO 链表，`send` 可按类型 clone_fn 深拷贝，close 唤醒全部等待者；`h_rt_alloc` 全局自旋锁线程安全。独立自测覆盖有界/无界/关闭/唤醒/panic。
- **`native_ffi.*` / `native_rt_ffi.*`**：C ABI 返回宽度表（`atoi/abs` s32→sxtw、`strlen` u64、`sin/cos` f64、`atol/labs/...` 等，未登记 Int 默认 raw 64 位）与 `--ffi-abi name=kind` 覆盖；`--include` 头文件轻量原型解析/ABI 推断/兼容性校验（优先级 CLI `--ffi-abi` > manifest `[ffi.abi]` > 原型 > 内置表 > 默认）；`--link`→DSO 定位与映射（默认 libc+libm，m/stdc++/gcc_s/pthread/dl/rt，用户 `.so`/路径/`-l`，缺失/`.a` 报错）；解析 ELF64 `.dynsym` 校验被调用符号，读取 SONAME 写入 `DT_NEEDED`，路径库写入 `DT_RUNPATH`；`h_rt_str_to_cstr` 生成 NUL 结尾副本（仅 FFI 路径发射）。`src/arm64.*` 的 `buildDynamicElf` 生成 ET_EXEC 动态 ELF（6 phdr、PT_DYNAMIC/DT_HASH/JUMP_SLOT/PLT/GOT、eager binding、数据段 64K 对齐）。FFI 模式入口 `h_ffi_entry` 先保存 ld.so 建立的 glibc TCB 到 `h_ffi_tcb` 再跳 `_start`，每次 C 调用前在 `h_ffi_prev_state` 与 TPIDR_EL0 间切换，返回后恢复；无 extern 的静态路径不发射这些代码。详细设计见 `docs/FFI_DESIGN.md`。

### 8.3 代码生成（`native_codegen.*`）

0.3.0 重写为 v2 值模型/调用约定；0.4.0 增加并发/FFI/test 模式与性能快速路径：

- **值模型**：统一 8 字节槽；Int/Bool 原始值；Float IEEE-754 位模式；String 指针（长度在 `[ptr-8]`）；Array `[len,cap,data...]`；Struct 字段槽；Enum/Option/Result/Json 16 字节标签块（tag+payload 槽）；Map 运行期头指针；Closure `[code_ptr, captures...]`；Unit=0。
- **调用约定**：非 Float 参数依次 `x0–x7`，Float 参数依次 `d0–d7`；返回 `x0`/`d0`；闭包环境指针放 `x8`。**>8 参数**：所有 H-to-H 调用由调用者按 16B 栈槽从右/声明顺序暂存参数（`[entry SP + 16*(n-1-i)]`），前 8 个整数/浮点仍走寄存器（<=8 ABI 不变），超出参数由被调用者按 `[x29 + 16 + 16*(n-1-i)]` 读取（Float 读原始位模式）；方法 receiver 计入参数序号；>8 参数时禁用递归 shrink-wrap；`emitCallWithReceiver`/lambda/闭包调用统一该布局。C `extern "C"` 仍走 C ABI/寄存器限制。0.3.0 生成代码不碰 `x19–x28`（运行时按 AAPCS 保留）；0.4.0 起标量局部变量可提升到 `x19–x28`（共 10 个，含原 X20；线程身份改用 TPIDR_EL0），函数按需保存/恢复这些 callee-saved 寄存器。
- **泛型/方法**：泛型函数、方法、结构体/枚举、trait impl 单态化；类型替换表 `subst_`；按需实例化队列 `work_`；trait 静态分派解析 `trait_impls`；内建方法、固有/静态方法、trait 方法、字段函数调用。
- **值语义**：`needsClone`（Array/Struct/Enum/Map）+ `isFreshExpr` 判定；参数/self 借用，逃逸/赋值/返回时克隆；`evalOwned`；数组/映射方法对元素按需克隆；结构体/枚举嵌套复制经 `h_copy_block`/clone helper。
- **辅助函数按需发射**：clone/eq/str/cmp/fmod/format 等 helper 通过工作队列生成；String/Int/Float/Bool/Json 等格式与比较 helper 复用运行时标签；动态格式字符串由生成代码构造参数数组并调用 `h_rt_format_args`（对齐 `h::format` 的 `{}`/`{{`/`}}`/错误消息）。
- **语言覆盖**：`let`/`var`、块、`if`/`else`、`while`、`loop`、`for`（范围/数组/字符串）、`break`/`continue`/`return`/`?`、`match`（含嵌套）、结构体、枚举、泛型、trait、闭包/函数值（按值捕获、嵌套 lambda、const lambda、字段函数）、`Array`/`String`/`Map`/`Option`/`Result`/`Int`/`Float`/`Bool`/`Json` 的完整方法与内建、`eprintln`、`print/println/format`（字面量与动态）、`str/int/float` 转换、panic/assert/exit、`args`、`env/read_line/read_file/write_file/now_ms/monotonic_ms/sleep_ms/clock/exec`、JSON 全套、TCP 全套、数学函数。
- **求值顺序**：与 g++ 参考后端实测一致：调用参数/接收者/`println`/`format` 参数自左到右；二元运算左侧先求值；`println` 参数先全部求值存槽再按格式输出（从而保持引用可见性，如 `println("{} {}", a2, a2.pop())` 与参考一致）。
- **常量**：惰性初始化一次并缓存（数据段全局指针槽 → 首次使用求值、堆槽保存、后续直接读取）。
- **优化（0.3.0 基础轮）**：简单右操作数（字面量/局部变量/一元）直接寄存器运算避免栈往返；局部变量 `=`/复合赋值直接槽操作；局部数组 `push`/变更方法直接槽写回；数组索引读写快速路径；方法接收者先求值后参数；`Array.sort` 改走运行时 O(n log n) 堆排序；按需 helper 避免重复代码；动态格式单次拼接。
- **优化（0.5.0-dev）**：Array<Bool> 位打包（1 bit/元素；sieve 176.42→107.21ms 配对 1.65x）+ Bool 数组常量存储特化（`emitStoreBoolConst`）+ 表达式内块局部变量纳入寄存器提升计划（`walkExprBlocks`；sieve →79.32ms、sort →103.00ms、RSS 9.7→5.9MB）；>8 参数调用者栈槽暂存 + 被调用者 `x29` 相对读取；泛型/helper 实例化总量上限 8192 与类型深度上限 32。
- **优化（0.4.0 第一轮）**：标量局部变量（Int/Bool/Float/String，含参数/let/var/for 迭代变量）按函数静态计数提升到 `x19–x28`（10 个 callee-saved 寄存器，按需在序言保存/尾声恢复；`ldLocal`/`stLocal` 透明重定向到寄存器；模式绑定/闭包/聚合变量不入寄存器）；整数复合赋值（`+=/-=/*=/&=|=|^=/=/=/%/<=/>>=`）直接寄存器操作（小立即数用 addi/subi，除/模/移位保留零与范围检查 panic 语义）；整数二元算术/比较与 while/if 整数条件分支融合（免物化 0/1）；0/1 参数调用直接 `bl`，多参数叶子直接装入 x0–x7/d0–d7（免栈搬运）；Int 数组 `sort` 直连运行时 `h_rt_arr_sort_int`（免比较器回调）。未做：Array<Bool> 位打包、排序内联/内省排序、运行时字复制、SSA/图着色、内联、循环优化（见 `docs/PERF_PLAN.md`）。
- **并发**：`spawn`/`channel` 内建与 `Channel<T>` 方法、`JoinHandle.join()` 直接调用运行时 `h_rt_thread_spawn/join` 与 `h_rt_channel_*`；`send` 按元素类型传 clone 回调；闭包作为 `spawn` 参数使用现有 `evalLambda` 堆闭包。
- **FFI**：`NativeCodegen` 增加 `NativeFfiOptions`（includes/libs/ffiAbi）；存在 `extern` 声明时 `generate()` 走动态 ELF 分支：收集 import、按 ABI 表决定返回扩展、生成 PLT 标签、String 参数经 `h_rt_str_to_cstr`、返回值按 S32/U32/Bool/Float/CStr/Unit 处理；调用点 `bl h_plt_<sym>`；入口 `h_ffi_entry` + `h_ffi_tcb`/`h_ffi_prev_state` 完成 glibc TCB 与 H 线程状态切换；无 extern 程序走原静态 ELF 路径（不发射 FFI 辅助）。
- **test 模式**：`generate(true)` 不要求用户 `main`；每个 `test` 块发射为 `h_test_<index>` 函数（普通无边参数 ABI）；`h_main` 为测试运行器：分配 8B 闭包槽填入测试函数地址 → `h_rt_thread_spawn` → `h_rt_thread_join_capture`；成功打印 `test <name> ... ok`，失败打印 `test <name> ... FAILED: <msg>` 到 stderr 并继续；结束打印 `N passed, M failed`，有失败返回 1；无测试打印 `no tests found` 返回 0；输出格式对齐 C++ 参考。
- **错误与限制**：未支持构造抛 `NativeUnsupported`（带位置，顶层诊断 `native backend: ...`）；没有回退后端。当前已知限制包括 FFI 主线程/C float/按值结构体/回调/数据符号/C ABI >8 参数等；详见 README 第 8 节与 `tests/native_diff_report.md`。

### 8.4b x86-64 Windows PE32+ 映像写入器（`src/pe64.*`，独立基础）

- 0.5.0-dev 新增 `pe64::Builder`：生成 PE32+ EXE（DOS/COFF/OptionalHeader64、对齐章节、`.bss`、导入表 IDT/ILT/IAT/Hint-Name、多 DLL 去重、DIR64 `.reloc` 与 preferred VA 登记、导入 stub `FF 25 rel32`）；`Layout` 提供 RVA/IAT/stub/VA 查询，确定性输出、错误以 `std::invalid_argument("pe64: ...")` 报告。
- 验证（PE 元数据加固后）：`make test-pe64` → C++ **1082** checks；Python 独立解析/布局模型/SHA-256 golden **10 夹具 3802 检查**（含 CheckSum 重算、`.rsrc`/版本资源/清单）；`file` 识别全部为 PE32+ x86-64；**无 Windows/Wine 运行验证**。
- 尚未接入编译器/Windows ABI；`src/x64.*` 无 GS 段前缀（TEB/PEB 访问）；完整设计、ABI 对比（H 内部调用约定 + kernel32/MS ABI 适配层）与限制见 [PE64_DESIGN.md](PE64_DESIGN.md)。

### 8.4 x86-64 编码器与 ELF 生成器（`src/x64.*`，已接入 x64 MVP）

- `x64::Asm`：完整 x86-64 整数/控制流指令、常用 SSE2 浮点（`movsd/addsd/subsd/mulsd/divsd/sqrtsd/ucomisd/cvtsi2sd/cvttsd2si` 等）、RIP 相对/SIB/符号寻址、分支与绝对地址 fixup、帧占位回填；`x64::Image buildElf` 生成静态 ET_EXEC ELF64（两个 `PT_LOAD`：RX、RW；支持 4 KB/64 KB/2 MB 页对齐，无 `PT_INTERP`）。
- 独立自测：`tests/tools/x64_selftest.cpp`（152 指令用例/251 条指令、290 项结构/金字节/ELF/错误检查与 4 个 ELF 夹具）与 `x64_selftest.py`（objdump+capstone 反汇编比对、readelf/自解析 ELF、可选 qemu-x86_64 实际执行；本机借助 `/tmp` 外部工具验证通过：290 checks 0 failures、4 个 ELF 夹具在 qemu 下运行正确）。
- **已接入 H 编译器**：`x64.*` 进入主构建，供 `src/x64_runtime.*` 与 `src/x64_codegen.*` 生成 x86-64 静态 ELF（见 8.6）。完整 API、未实现指令与移植指南见 `tests/tools/x64_notes.md`。

### 8.5 验证与基准

- 测试见第 6 节：`tests/native/` 19 项、`native_run_parity` 48 项、`tests/native_probes/` 44 项、`native_test` 3 项、`tests/native_diff.py` 冻结 golden 审计、各运行时模块独立自测（含线程/FFI/DNS）、sanitizer/fuzz。
- 基准（ARM64，对比见 [benchmarks/RESULTS.md](../benchmarks/RESULTS.md)）：原生后端是唯一后端（不再有生成的 C++ 列），C++ 列仅为手写 `-O3` 参考；0.5.0-dev 最新：fib 51.86ms、loop_sum 0.16ms、sieve 79.32ms、sort 103.00ms；对 C++ sort 快 1.78x、loop_sum 快 5.72x、sieve 慢约 1.15x、fib 慢约 1.73x；对 Go 4 项均更快（fib 1.09x）；对 Java 全胜；详见 RESULTS.md。

### 8.6 x86-64 Linux 原生后端 MVP（`x64_runtime.*`、`x64_codegen.*`）

0.5.0-dev 新增，`--target=x86_64-linux`（ARM64 主机交叉编译 + qemu-x86_64-static 验证；x86-64 主机默认目标即 x86-64）。完整 ABI/布局/范围契约见 [X64_BACKEND.md](X64_BACKEND.md)。

- **ABI**：与 §8.3 的 8 字节槽值模型/内存布局一致；整数/指针参数 `RDI,RSI,RDX,RCX,R8,R9`（6 个），Float 参数 `XMM0..XMM7`（8 个），返回 `RAX`/`XMM0`，闭包环境预留 `R10`；超出寄存器的参数由调用者按 16B 栈槽从右到左布局、被调用者按 `[rbp+16+16*(n-1-i)]` 读取；调用前 RSP 16 字节对齐；`RBX/RBP/R12-R15` 由被调用者保持。
- **运行时**：`x64_runtime.*` 纯系统调用（write/exit_group/mmap 等；`syscall` 破坏 RCX/R11），发射 `h_rt_write/exit/panic/panic_oob/assert_fail/alloc/i64_to_str/bool_to_str/print_str/print_bool/str_len/str_eq/str_cmp/str_concat/str_slice/arr_new/arr_push` 及内部辅助（`h_rt_arr_filled/arr_clone/str_from_buf/str_parse_int`）；`h_rt_alloc` 使用 mmap bump + 16B 块头，负数/超过 4GiB/溢出/mmap 失败均 `panic: out of memory`；`h_rt_write` 处理部分写与 EINTR；负容量/`filled_array` 超大 count 在算术前拒绝（不会回绕）。
- **代码生成**：`x64_codegen.*` 覆盖 Int/Float/Bool/String/Unit 字面量/变量/运算/比较/逻辑短路、`if/else`/`while`/`for range`/`loop`/`break`/`continue`/`return`、函数/递归/Unit 返回/>6 整数与 >8 Float 栈参数、`print/println/format` 字面量、`str/int/float/abs/min/max/sqrt/floor/ceil/len/filled_array/assert/panic/exit`、`Array<Int|Float|Bool|String>` 字面量/索引（越界 panic）/len/is_empty/push/值语义克隆、`String.len/is_empty/slice`；不支持的构造抛 `NativeUnsupported`（`x64 backend: ...`，不写半成品）。`x86_64-linux` 的 `test` 模式暂不支持。
- **阶段未覆盖**：struct/enum/Option/Result/`match`、闭包/函数指针、泛型/trait/常量、Map/Json、Float 格式化与高级数学、动态格式串、eprintln、IO/时间/进程/网络/线程/FFI、`args()`、数组 `sort`/比较/for 迭代、String 索引、嵌套数组；集合仅支持 4 种标量元素。
- **阶段二（已合入）**：struct（字面量/字段读写与复合赋值/嵌套/数组与函数字段值/相等/泛型数据）、enum、Option/Result（`?` 与 `is_some/is_none/is_ok/is_err/unwrap/unwrap_err/unwrap_or/expect`，panic 文案与 ARM64 一致）、match（字面量/绑定/嵌套负载/guard/or-pattern）；按具体类型发射深克隆 `h_clone_T<n>` 与相等 `h_eq_T<n>` 辅助（值语义覆盖绑定/赋值/实参/返回/字段/负载/数组元素/`push`/`filled_array`/`?`）；数组 `==`/`!=`；NaN 的 `min/max` 改为 ARM64 一致的 ordered-compare-select 语义（回归 `tests/x64/float_nan_compare`）。**仍不支持**：struct/enum 方法/静态方法/函数字段、Option/Result 闭包方法、闭包/函数值、泛型函数/trait/常量、Map/Json、Float/聚合格式化、动态格式串、String 索引、`for` over 数组/字符串、IO/时间/进程/网络/线程/FFI/`test` 模式、`args()` 等（明确 `x64 backend: ...`）。
- **阶段三 a（已合入）**：数组/字符串 `for` 迭代（值语义、break/continue、嵌套/遮蔽）；String 字节索引（`panic: string index out of bounds`）与 `trim`/`contains`/`starts_with`/`ends_with`/`to_upper`/`to_lower`；`args()`（`_start` 捕获 argc/argv + `h_rt_build_args`，支持 run 转发参数）；动态格式串（`print`/`println`/`eprintln`/`format` 的运行时 `{}`/`{{`/`}}` 解析与 4 条 panic，单参数直出规则）与 `eprintln`（fd 2）；仍不支持 `split`/`chars`/`replace`/`repeat`/`parse_int`/`parse_float`、Float/聚合格式化和动态格式的 Float/聚合参数。

- **阶段三 b（已合入）**：Float 格式化与聚合格式化（struct/enum/Option/Result/Array 嵌套）、Float `%`/round/sqrt/floor/ceil/abs/sin/cos/tan/log/exp/pow（移植 ARM64 算法 + 软件 IEEE-754 FMA，结果逐位一致）、String `split`/`chars`/`replace`/`repeat`/`parse_int`/`parse_float`、Array `contains`/`first`/`last`/`pop`/`clear`/`reverse`/`slice`/`insert`/`remove`/`sort`/`join`、`const` 惰性初始化一次；修复 Float 数组 `first/last/pop` 位模式与字面量格式参数从左到右原始求值顺序。仍不支持闭包/函数值、泛型函数/trait/impl/静态方法、Map/Json、IO/时间/进程/网络/线程/FFI、`test` 模式、Array 高阶方法/自定义比较器、range/struct 模式。
- **阶段三 d（已合入）**：泛型函数单态化（`ensureFunction` 按 fn + 具体类型结构键实例化；泛型调用泛型/递归/互递归/嵌套 `Array<T>`/Option/Result/struct/enum；泛型体内闭包/lambda、`?`/match（guard/or）/`if let`/`while let`/for；泛型函数作为值、函数类型类型参数、HOF、const 初始化）、泛型 struct/enum 的实例/关联/静态方法与方法级类型参数（含 trait 约束）、impl 实例方法与静态/关联函数（接收者作为第 0 参数、聚合调用边界克隆、求值顺序）、trait 静态分派（具体接收者与 `T: Trait` 约束）、默认方法（注入/覆盖、默认调用默认/被覆盖方法、`Self` 参数/返回、泛型 impl、多 trait 同名按约束选择、inherent 优先）、泛型 `str(fn)` 输出 `<unprintable>`；统一 FIFO 工作队列（函数/方法/lambda 按需发射，lambda 携带外层 subst 快照）；实例化深度 32 / 队列预算 8192（与 ARM64 对齐，超限清晰诊断，无挂起）。仍不支持：Map/Json、IO/时间/进程/网络/线程/FFI、`test` 模式、自定义比较器；range/struct 模式为语言层尚未实现。
- **阶段三 c（已合入）**：闭包/lambda（表达式体/块体、零参/多参、嵌套/返回、按值捕获、聚合深克隆、循环内捕获当次值、`return`/`?`/`break`/`continue`）、命名函数作为值（变量/参数/返回/结构体字段/数组/枚举/Option/Result/`const`/`filled_array`）与函数类型、间接调用 ABI（堆块 `[fn_ptr, capture...]`，`R11` 闭包、`RAX` 代码地址、`R10=closure+8` 隐藏环境参数，用户参数沿用 §3）、Array `map`/`filter`/`reduce`/`any`/`all`/`find`（空数组、短路、值语义克隆）与 Option/Result `map`/`and_then`/`map_err`；`if let`/`while let` 经 parser 脱糖复用 match/loop（无需 x64 改动，x64 跨目标运行与 ARM64 金标一致）。仍不支持：泛型函数/方法、trait/实例/静态方法、Map/Json、IO/时间/进程/网络/线程/FFI、`test` 模式、自定义比较器、range/struct 模式。
- **阶段三 e（Map，已合入）**：x64 `Map<K,V>` 运行时（32 字节 header/16 字节 entry、线性扫描、相等/克隆回调；new/len/clear/get/contains/set/remove/keys/values/clone）与代码生成（Map 字面量、索引读/赋值/复合赋值、len/is_empty/insert/get/contains_key/remove/clear/keys/values、格式化、顺序无关相等、深克隆/值语义、泛型与聚合键、闭包/函数值、`const`、Map 内数组增长写回）；x64 仍不支持 Json/IO/时间/进程/网络/线程/FFI/`test` 模式及 Int 范围/struct 模式（明确 `x64 backend:` 诊断）
- **阶段三 e（IO/JSON，已合入）**：x64 `read_file`/`write_file`/`env`/`read_line`/`now_ms`/`monotonic_ms`/`sleep_ms`/`exec`/`clock` 与 `Json` 运行时/代码生成（解析、序列化、pretty、最短浮点、访问器、相等、格式化），与 ARM64 逐字节一致；`Json` 共享运行时在 Windows 目标可用，Linux-only IO builtins 在 Windows 目标明确拒绝（W1 待做）。
- **dyn Trait 特征对象（ARM64，已合入）**：`dyn Trait` 类型/强制转换/vtable 动态分发/值语义/对象安全诊断/LSP；x64 明确不支持。
- **游戏 profile（ARM64/Linux，纯 H）**：`stdlib/gfx/`（Canvas/GfxCmd 光栅器、8x8 字体、PNG/BMP/WAV 编解码、zlib、CRC/Adler、输入脚本、无头捕获、X11 FFI 后端）、`examples/games/{snake,tetris,pong}.hy`、`tests/run/game_*` 4 项与 `tests/games/run_game_tests.py` 38 项、`docs/GAME_DEV.md`。
- **x64 聚合实参共享**：调用边界不再克隆聚合实参（值语义在 let/赋值/return/字面量/闭包捕获处克隆）；消除数组实参递归的 O(n²) 内存，`game_codecs` 在 x64 语料通过；回归 `tests/x64/recursive_array_args.hy`（x64 套件 204）。
- **验证**：`tests/x64/run_x64_tests.py` **294 passed, 0 failed**（233 正向/panic 夹具 + 7 FFI 动态夹具 + 10 FFI 元数据/负例检查 + 3 跨目标 ABI 检查 + 1 unsupported + 21 CLI/ELF + 13 Windows 构建/拒绝检查）；含 `PATH/CXX=/nonexistent` 构建、ELF 头/段校验、`HYDROGEN_QEMU` 正反例、目标别名/未知/默认目标；跨目标审计 `tests/x64_corpus_audit.py`：200 用例 **199 金标一致 / 1 明确 `x64 backend:` 不支持（aapcs64 ABI 夹具）/ 0 崩溃超时**（线程/Channel 解锁 18 例、IO/JSON 解锁 6 例、参数克隆消除后 game_codecs 通过；新增迭代器/游戏夹具计入不支持或匹配）；`tests/tools/x64_math_test.cpp` 默认 10,873 例（累计 111,188 例）与 ARM64 逐位一致；ASan/UBSan（`tests/run_sanitizers.sh` 含 x64 294 项）通过；ARM64 594/385 回归不变。当前交叉验证在 ARM64+qemu + WSL2 真实 x86-64 内核上完成，裸机 x86-64 主机直接执行路径已实现但本环境未实机验证。

---

## 9. 工具链模块

### 9.1 包管理与项目（`manifest.*`）

- TOML 子集解析器：`[package]`（name/version/entry）、`[dependencies]`（字符串 path 或 `{ path, git, rev, version }` 内联表）、`[ffi]`（includes/libs 数组）；支持注释、转义、数组。
- `resolveProject`：递归解析依赖图（有环检测）、路径依赖相对清单目录解析、git 依赖克隆/检出到 `.hydrogen/deps/<name>-<hash>/`、版本约束检查（`^`/`~`/精确/`*`）、`hydrogen.lock` 读写与锁定 commit 复用、同名依赖不同来源检测、搜索路径收集。
- `new <name>`：创建 `hydrogen.toml`、`src/main.hy`、`tests/test_blocks/basic.hy`、`.gitignore`；`init` 在现有目录补齐（不覆盖已有 `main.hy`）。
- 项目模式 CLI：`run/build/check/test` 在无输入文件时自动定位最近清单；`build` 输出 `target/<name>`；`test` 默认 `tests/test_blocks`；`fmt` 默认整个项目目录。

### 9.2 格式化器（`fmt.*`）

- 词法+语法校验后，把 token 与注释（`//`、嵌套 `/* */`）按源码偏移排序、按行分组。
- 保留原始换行结构（保证语句边界与语义不变）、最多一个连续空行、多行块注释原样保留。
- 缩进：花括号深度 + 括号内 +1；行首闭括号回退一级；行尾续接运算符/行首运算符/`.` 链增加续行缩进。
- 空格规则：关键字/标识符/字面量、调用 `(`、索引 `[`、泛型 `<...>`（向前扫描判定，避免与比较混淆）、`::`/`.`/`..`、一元 `- ! ~`、`|x|`/`||` 闭包、`=>`/`->`、逗号/分号/冒号等。
- 幂等：对全部示例、仓库测试、新增文件格式化后再次 `--check` 通过，并且全量测试仍通过，证明不改变语义。

### 9.3 LSP（`lsp.*`）

- 复用编译器的 Lexer/Parser/Sema 与独立 `src/hjson.hpp` 处理 JSON-RPC；`Content-Length` 分帧，stdout 仅输出协议消息。
- 文档分析：从内存文本解析根文件，按 import 递归加载磁盘依赖（相对路径 + 项目 `src/`），语义分析后把 `CompileError` 转为 LSP 诊断。
- `hover`：声明签名、表达式类型、内建函数签名；`definition`：同文件与导入/内置定位；`formatting`：调用 `formatHydrogenSource`。
- `completion`（`textDocument/completion`）：局部/参数/顶层声明/内建/`.` 成员/`::` 静态方法补全；`documentSymbol`：顶层与嵌套符号列表；`prepareRename`/`rename`：函数内局部变量/参数的作用域感知重命名（跨引用编辑）。
- 能力：`textDocumentSync=1`（全量）、`documentFormattingProvider`、`hoverProvider`、`definitionProvider`、`completionProvider`、`documentSymbolProvider`、`renameProvider`（含 prepareRename）。
- 限制：字段/方法/枚举变体/关联类型重命名未实现（返回清晰错误）；局部重命名仅当前文件；跨文件重命名读取依赖的磁盘内容（未保存依赖缓冲被忽略）；成员/模式补全依赖解析/注册能到达光标（同文件更早语法/语义错误时返回空而非猜测；不完整源码用探针+括号修复）；无 code action/语义高亮/增量同步/workspace 级诊断清理。

---

## 10. 后续工作

见 [ROADMAP.md](ROADMAP.md)。0.5.0-dev 已完成：C++ 后端移除、原生唯一后端、并发（含 trait 默认方法/有界 Channel）、TCP DNS/IPv6、FFI 阶段二、LSP 补全/符号/局部重命名、主要性能优化（Array<Bool> 位打包、基数排序、寄存器提升、闭式循环/递归 shrink-wrap、范围 for/循环倒置等）。后续优先级：

1. x86-64 后端补齐（**2026-12-20 已完成**：294 项测试；系统编程切片 unsafe/裸指针/volatile/布局/原子、同步原语均已接入；仅剩数组模式/Set x64 接入）；阶段三 e（阶段三 d + Map + IO/JSON + 线程/Channel/TLS/test 模式；聚合/枚举/match/guard/or-pattern、数组/字符串迭代与方法、闭包/函数值/高阶方法、泛型函数/泛型数据/方法、trait 派发/默认方法、实例/静态方法、Map、Float/聚合格式化、位精确数学、String 完整方法、Array 非闭包方法、const、args、动态格式、eprintln、if let/while let）基础上补齐剩余运行时（JSON/IO/时间/进程/网络/线程/FFI/test、自定义比较器；range/struct 模式属语言层未实现），并在真实 x86-64 主机验证 → x86-64 Windows PE64。
2. 性能：fib/调用优化、边界检查消除/目标导向代码生成、内联/循环优化、Map 哈希、字符串构建器、进一步 runtime 快路径；保持对 Go/Java 的优势并缩小与 C++ 的差距。
3. 新功能（默认顺序）：语言特性（`dyn Trait`、关联类型、泛型 trait 方法、`impl Trait`、迭代器协议、async/结构化并发；`Box<T>`/递归类型与 range/struct 模式已在 ARM64 落地）→ 标准库（正则、TLS、HTTP 高级封装、日期时间、压缩、日志）→ 工具链（LSP 顶层重命名/code action、DWARF 调试、包注册表）。
4. FFI 扩展：线程内 FFI、`--ffi-symbol`、数据符号、回调、可变参数、结构体/枚举按值映射。
5. 自举与质量：CI 矩阵、持续基准、差分/golden 回归、覆盖率。
