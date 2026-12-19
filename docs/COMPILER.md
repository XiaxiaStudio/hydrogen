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
├── 默认后端：Codegen（C++20 代码生成） → program.cpp + h_runtime.hpp → g++ -O2/-O3 → 动态链接可执行文件
└── 原生后端：NativeCodegen（AST → AArch64 机器码） + 自研运行时 → ELF64 静态可执行文件
                                      （不调用 C++ 编译器、汇编器、链接器、libc）
```

工具链外围：`manifest.cpp`（项目/依赖/lockfile）、`fmt.cpp`（格式化器，`fmt`）、`lsp.cpp`（LSP 服务器，`lsp`）、`main.cpp`（CLI 与驱动）。

编译器本身是 C++20 程序，位于 `src/`，只依赖 C++ 标准库，不依赖 LLVM、ANTLR、Bison 等第三方库。编译器启动后不依赖外部文件：运行时头文件在构建时被嵌入编译器二进制（`tools/embed_runtime.py`），在生成代码时写到构建目录。

### 为什么当前后端生成 C++20 而不是纯 C

原计划（P0/P1）是先写一个纯 C 后端，再在 P4 做自研原生 SSA 后端。实际实现时做了以下权衡：

- 语言目标包含泛型、ADT/模式匹配、trait、闭包、字符串/数组/Map、Option/Result、错误处理等。用纯 C 实现这些需要自行实现大量运行时数据结构、类型擦除/单态化代码生成、内存管理、闭包环境、变体分发等，工程量会显著拖慢语言和工具链的交付。
- 生成 C++20 可以直接复用 C++ 的模板（泛型实例化）、`std::variant`（带标签联合）、`std::function`（闭包）、`std::string`/`std::vector`/`std::unordered_map`、RAII 内存管理和成熟的优化器，从而在较短时间内得到一个功能完整、性能接近 C++ 的实现。
- 生成的代码仍然是“C 系”的、可由系统 C++ 编译器直接编译为原生代码，没有解释器/JIT/VM 运行时。
- 代价是依赖系统 C++ 编译器、生成代码使用 GNU 语句表达式扩展、以及编译时间受 g++ 影响。纯 C 后端不再单独推进；无外部工具链的目标由自研原生后端承担（ARM64 已在 0.4.0 覆盖完整核心语言、并发、C/C++ FFI、test 模式与主要运行时；x86-64 编码器/ELF 已就绪、待接入代码生成）。

当前后端可以看作“C 后端路线”的 C++ 变体；它生成的代码不是用户手写的 C++，而是带有统一命名和运行时约定的内部代码。

---

## 2. 源码组织

| 文件 | 职责 |
|---|---|
| `src/common.hpp/.cpp` | `SourceLoc`、`CompileError`、诊断格式化、文件读取 |
| `src/lexer.hpp/.cpp` | 手写词法分析器；Token 包含位置、字面量值；支持嵌套块注释 |
| `src/ast.hpp` | AST 节点：表达式、语句、模式、声明、类型语法；同时存放语义分析后填充的解析信息（类型、目标、ref_kind 等） |
| `src/parser.hpp/.cpp` | 递归下降解析器；表达式用分层递归实现优先级；支持可选分号/换行终止、`if`/`match` 表达式、lambda、泛型、trait/impl |
| `src/types.hpp/.cpp` | 类型表示、类型替换、打印；类型变量/类型参数 |
| `src/sema.hpp/.cpp` | 语义分析：注册类型/函数/trait/impl/常量、解析类型、类型检查、统一/推断、模式穷尽性、trait 约束检查、常量依赖 |
| `src/codegen.hpp/.cpp` | 生成 C++20：类型定义、trait 分派类模板、函数/方法、表达式、模式匹配、入口和测试框架 |
| `src/manifest.hpp/.cpp` | `hydrogen.toml` 解析（TOML 子集）、路径/git 依赖解析与版本约束、`hydrogen.lock`、缓存、`new`/`init` 骨架 |
| `src/fmt.hpp/.cpp` | 格式化器：词法 + 语法校验、注释扫描、基于 token 的逐行布局、缩进/空格规范化、幂等输出 |
| `src/lsp.hpp/.cpp` | LSP 服务器：stdio JSON-RPC、文档分析（复用 Lexer/Parser/Sema）、诊断、hover、definition、formatting |
| `src/arm64.hpp/.cpp` | 自研 AArch64 机器码编码器（含原子/TLS 指令、FMA、约 120 条指令形态、标签/fixup）、静态 ELF64 生成器（双 PT_LOAD、64 KB 对齐）与动态 ELF 生成器（PT_INTERP/PT_DYNAMIC/DT_HASH/PLT/GOT/eager binding） |
| `src/native_runtime.hpp/.cpp` | 原生后端基础运行时：纯系统调用机器码（write/mmap/exit_group、打印、分配器、字符串/数组基础、args、panic） |
| `src/native_rt_str.hpp/.cpp` | 原生运行时字符串/数组辅助（完整 String/Array 方法、parse_int/parse_float、堆排序） |
| `src/native_rt_float.hpp/.cpp` | 原生 Float 格式化（精确 15 位有效数字 `%g`） |
| `src/native_rt_map.hpp/.cpp` | 原生 Map 运行时（线性扫描 + eq/clone 回调） |
| `src/native_rt_io.hpp/.cpp` | 原生 env/read_line/文件/时钟/sleep/exec 运行时 |
| `src/native_rt_json.hpp/.cpp` | 原生 JSON 运行时（parse/stringify/pretty/eq/访问器） |
| `src/native_rt_math.hpp/.cpp` | 原生数学函数（sin/cos/tan/log/exp/pow） |
| `src/native_rt_net.hpp/.cpp` | 原生 TCP 运行时（listen/accept/read/write/close/connect；IPv4/localhost） |
| `src/native_rt_thread.hpp/.cpp` | 原生线程/Channel/JoinHandle 运行时（clone/futex/TPIDR_EL0、TPIDR 线程身份、panic 捕获与 join 重抛） |
| `src/native_ffi.hpp/.cpp` | 原生 FFI ABI 表（C 返回宽度）、`--link`→DSO 映射、PLT 标签、`--ffi-abi` 覆盖 |
| `src/native_rt_ffi.hpp/.cpp` | 原生 FFI 运行时辅助（`h_rt_str_to_cstr`；仅 FFI 路径发射） |
| `src/x64.hpp/.cpp` | x86-64 机器码编码器 + 静态 ELF64 生成器（独立交付，未接入主构建） |
| `src/native_codegen.hpp/.cpp` | 原生后端代码生成 v2：AST → AArch64 机器码（8 字节值槽、泛型单态化、闭包、值语义、内建全套、辅助函数按需发射） |
| `src/main.cpp` | CLI、import 加载、构建目录管理、项目模式、C++ 后端驱动、原生后端驱动（直接写 ELF）、运行/测试子进程 |
| `runtime/h_runtime.hpp` | header-only 运行时（约 1,700 行）：`Option`/`Result`、`Unit`/`Bottom`、打印/格式化、集合/字符串/数值、I/O、panic、线程/channel、时间/进程/TCP、JSON |
| `tools/embed_runtime.py` | 把运行时头文件写成 C++ raw string 字面量 `src/runtime_embedded.hpp` |

编译器 release 构建产物 `build/hydrogen` 约 1.8 MB（1,828,664 字节，含嵌入的 C++ 运行时头文件、格式化器、LSP 与原生后端运行时/代码生成）；原生后端编码器、运行时发射器与代码生成合计约 19,200 行 C++，全项目 `src/` 约 35,400 行（含生成的嵌入运行时）。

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

## 5. 代码生成

### 5.1 命名约定

所有用户名称加前缀，避免与 C++ 关键字/运行时名称冲突：

| H 实体 | C++ 名称 |
|---|---|
| 局部变量/参数 | `h_l_<name>` |
| 结构体字段 | `h_f_<name>` |
| 顶层函数 | `h_fn_<name>` |
| 结构体类型 | `h_struct_<name>` |
| 枚举类型 | `h_enum_<name>` |
| 常量 | `h_const_<name>` |
| 固有方法 | `h_m_<Type>_<method>` |
| trait 分派类 | `h_trait_<Trait>` |
| trait 实现函数 | `h_traitimpl_<Trait>_<Type>_<method>` |
| trait 分派静态方法 | `h_m_<method>` |
| 泛型参数 | `H_T0`, `H_T1`, ... |
| 临时变量 | `h_tmp_N` |

枚举变体：嵌套包装类型 `h_v_<Variant>_t`，工厂函数 `h_make_<Variant>`；`Option`/`Result` 在运行时中使用相同约定。

### 5.2 类型映射

| H 类型 | C++ 类型 |
|---|---|
| `Int` | `int64_t` |
| `Float` | `double` |
| `Bool` | `bool` |
| `String` | `std::string` |
| `Unit` | `h::Unit` |
| `Never` | `h::Bottom` |
| `Array<T>` | `std::vector<T>` |
| `Map<K,V>` | `std::unordered_map<K,V>` |
| `struct` | `h_struct_Name<...>` |
| 用户 `enum` | `h_enum_Name<...>` |
| `Option<T>` | `h::Option<T>` |
| `Result<T,E>` | `h::Result<T,E>` |
| 函数类型 | `std::function<R(Args...)>` |
| 类型参数 | `H_T<index>` |

函数参数：`Int`/`Float`/`Bool`/`Unit` 按值传递；其他类型（String、容器、结构体、枚举、函数、类型参数）按 `const T&` 传递。函数类型本身在 `std::function` 中使用按值参数类型；生成函数/闭包时使用 `const T&` 形参，可转换为 `std::function<R(T)>`。

### 5.3 类型定义顺序

- 收集所有用户结构体/枚举之间的依赖（字段类型、泛型实参、函数类型返回类型等）。
- DFS 拓扑排序，先输出依赖；同时输出所有前向声明以支持相互引用的类型参数/容器场景（递归值类型已被语义分析拒绝）。
- 结构体生成字段、默认 `operator==`。
- 枚举生成变体包装结构体、`std::variant`、工厂函数、默认 `operator==`。
- 为每个用户类型生成 `operator<<`，使用 `h::print_one` 递归格式化；这样 `println`/`format` 可以打印结构体/枚举/嵌套容器。

### 5.4 泛型

- 使用 C++ 函数/类模板，不在 H 层做单态化展开。
- 顶层函数/方法/静态方法的模板头包含其类型参数数量。
- 方法自身类型参数的索引从 impl 类型参数数量之后开始（`H_T<impl_count + i>`），这样方法函数模板的模板头可以按 `[impl 参数..., 方法参数...]` 统一编号。
- 调用点使用语义分析得到的类型实参列表，显式写成 `h_fn_name<...>` / `h_m_Type_method<...>`；这样不依赖 C++ 模板实参推导与 H 推断完全一致。
- 泛型函数作为值使用时，同样带显式类型实参。
- 结构体/枚举实例化使用 `h_struct_Name<...>` / `h_enum_Name<...>`；`Option`/`Result` 使用运行时模板。

### 5.5 trait 静态分派

- 每个 trait 生成主模板声明：

```cpp
template <class H_Self>
struct h_trait_Show;
```

- 每个 trait 实现生成一个类模板特化（泛型实现是偏特化）：

```cpp
template <>
struct h_trait_Show<h_struct_Point> {
    static std::string h_m_show(const h_struct_Point& h_l_self) {
        return h_traitimpl_Show_Point_show(h_l_self);
    }
};

template <class H_T0>
struct h_trait_Show<h_struct_Box<H_T0>> {
    static std::string h_m_show(const h_struct_Box<H_T0>& h_l_self) {
        return h_traitimpl_Show_Box_show<H_T0>(h_l_self);
    }
};
```

- 调用点生成 `h_trait_Show<T>::h_m_show(receiver, args...)`。
- 泛型函数中 `T` 是 `H_Tn` 时，分派在模板实例化时解析；类型检查已保证约束成立。
- 不使用虚函数/虚表，所以是静态分派；`dyn Trait` 未实现。

### 5.6 控制流表达式与 GNU 语句表达式

`if`、`match`、块表达式可能包含 `return`、`break`、`continue`、`?`。如果用 lambda/IIFE 实现表达式，这些控制流会错误地作用于 lambda，而不是外层函数/循环。因此代码生成使用 GNU 语句表达式：

```cpp
({ Type h_tmp{}; if (cond) { ... h_tmp = ...; } else { ... } h_tmp; })
```

- `return` 在语句表达式内会从外层函数返回（GCC 语义）。
- `break`/`continue` 会作用于外层循环。
- `?` 生成语句表达式，直接 `return` 错误值。
- 块表达式无尾表达式且类型为 `Unit` 时，最后放 `h::Unit{};`；类型为 `Never` 时放 `h::unreachable_bottom();`。
- 语句表达式依赖 GNU 扩展，生成代码使用 `-std=gnu++20` 编译。

### 5.7 模式匹配代码生成

- 先把 scrutinee 绑定到 `const auto& h_tmp = expr;`（生命周期延长到语句表达式结束）。
- 每个 arm 生成条件表达式和绑定声明：
  - 枚举变体：`std::holds_alternative<typename T::h_v_X_t>(h_tmp.v)`；
  - 嵌套子模式：对 `std::get<typename T::h_v_X_t>(...)._i` 继续递归；
  - 字面量：`==` 比较；
  - 绑定：`const auto& h_l_name = valueExpr;`。
- 分支链为 `if / else if / else`；类型检查保证穷尽，最后仍保留 `else { h::panic("non-exhaustive match"); }` 作为安全网。
- 结果变量默认构造，分支赋值为表达式值；`Never` 分支不赋值（直接发散）。
- 因为使用语句表达式，arm 体中的 `return`/`break`/`continue` 行为正确。

### 5.8 内建方法与运行时辅助

- 集合/字符串/Map/Option/Result/数值/布尔方法在语义分析中解析为 `method_builtin`，代码生成映射到 `h::` 命名空间下的函数或运行时成员函数。
- 字面量格式字符串在语义分析阶段检查 `{}` 数量与花括号配对；变量格式字符串由运行时 `format` 检查。
- `Array<Bool>` 的 `arr_map`/`arr_reduce`/`arr_filled` 以及 `Array<fn>` 的 `arr_push`/`arr_insert`、`Map<K, fn>` 的 `map_insert`/`map_set` 在代码生成/运行时中使用显式目标类型或独立的值模板参数，避免 lambda 类型与 `std::function` 目标类型不一致。
- `Array<Bool>` 映射到 `std::vector<bool>`；`h::at` 使用 `decltype(auto)` 返回代理引用，`print_one` 对 `std::vector<bool>::reference` 有专门重载。
- `Map` 索引：
  - 读取用 `h::map_get`（不存在时 panic）；
  - 写入用 `h::map_set`（插入/覆盖）；
  - 复合赋值/可变方法接收者用 `h::map_get_mut`（不存在时 panic）。
- 除法/取模用 `h::idiv`/`h::imod` 检查除零；浮点 `%` 用 `std::fmod`。
- 移位用 `h::shl`/`h::shr` 检查计数范围并避免有符号左移 UB。
- 整数溢出依赖编译选项 `-fwrapv`。
- 打印/格式化统一通过 `h::print_one`：bool/float 专门格式化，其余通过 `os << value`；C++20 `requires` 检测不可打印类型并输出 `<unprintable>`，避免泛型打印导致编译失败。

### 5.9 函数/方法/静态方法

- 顶层函数生成 `h_fn_name`；方法生成自由函数 `h_m_Type_method`（包括 `self` 参数）；trait 实现生成 `h_traitimpl_...`。
- 输出顺序：类型定义 → 类型 `operator<<` → trait 主模板 → 函数/方法/trait 实现/常量访问器原型 → trait 特化 → 常量访问器定义 → 函数/方法定义 → 测试函数 → 入口。
- 常量访问器为：

```cpp
const T& h_const_X() {
    static const T h_value = <initializer>;
    return h_value;
}
```

  这样常量初始化可以包含块/`if`/`match`/lambda 等任意表达式（访问器是函数作用域），也避免了跨函数依赖时的静态初始化顺序问题（首次使用时初始化）。`const_order` 仍用于生成顺序，访问器原型保证互相引用可见。

  这样安排的好处：
  - 函数之间可相互递归；
  - 常量初始化可调用函数；
  - trait 特化可调用已声明但未定义的实现函数；
  - 函数定义可调用已定义的 trait 分派。
- 方法自身类型参数的索引从 impl 类型参数之后开始（`H_T<impl_count + i>`），因此方法模板头统一为 `[impl 参数..., 方法参数...]`。
- 结构体函数字段的直接调用（`obj.field(args...)`）在语义分析中解析为 `MethodKind::FieldFunction`，代码生成 `(receiver).h_f_field(args...)`。
- 类型别名在语义分析阶段解析；构造、静态方法和模式匹配使用别名目标类型，代码生成不需要知道别名名字。
- 闭包捕获在语义分析阶段按变量引用收集（`lambda_captures`）：无捕获时生成 `[]`，有捕获时生成 `[=]`；嵌套 lambda 的捕获会向上传播到外层 lambda，保证 C++ 生成正确。这也允许顶层常量初始化中的无捕获 lambda 使用 `[]`。
- 测试块生成 `h_test_N()`，测试入口逐个调用并捕获 `h::PanicError`/`std::exception`。
- 普通入口生成 C++ `main`，调用 `h::init(argc, argv)`、`h_fn_main()`，捕获 panic 并返回 101/102。

---

## 6. 运行时

`runtime/h_runtime.hpp` 是 header-only C++20，主要内容：

- `h::PanicError`、`h::Bottom`（可转换为任意类型的发散值）、`h::Unit`。
- `h::Option<T>` / `h::Result<T,E>`：`std::variant` 实现；工厂函数、`is_some`/`is_ok`、`unwrap*`、`expect`、`map`、`and_then`、`map_err`。
- `print_one`、`format`、`print`/`println`/`eprintln`：格式化支持 `{}`、`{{`、`}}`；参数数量不匹配抛 `PanicError`。
- 数值转换、数学函数、断言、除法/取模/移位辅助。
- 数组/字符串/Map 方法辅助；`at` 边界检查；`arr_filled`、`arr_map`/`filter`/`reduce`/`any`/`all`/`find` 等。
- `args`、`env`、`read_line`、`read_file`、`write_file`、`clock`；时间 `now_ms`/`monotonic_ms`/`sleep_ms`。
- 线程与 channel（`std::thread`、`std::mutex`、`std::condition_variable`、`std::deque`）：`spawn_thread` 捕获线程内异常并在 `join()` 重新抛出；`Channel<T>` 为无界多生产者/多消费者队列。
- 进程与网络：`exec_capture`（`fork`/`execvp`/`pipe` 捕获 stdout 与退出状态）、`tcp_*`（POSIX socket + `getaddrinfo`；`h::init` 忽略 `SIGPIPE`）。
- JSON：`h::Json`（值语义，内部 `shared_ptr` 管理嵌套 array/object；`std::map` 保存对象以确定性排序）、递归下降解析器（支持 `\uXXXX` 与代理对、深度限制 512）、紧凑/缩进序列化（`std::to_chars` 最短浮点表示）。
- 不包含 tracing GC、JIT、线程池或 async 运行时；只有显式 `spawn` 才创建线程。

运行时的 `print_one` 泛型定义放在 `operator<<` 前向声明之后，确保容器/`Option`/`Result`/用户类型都能被递归打印；用户类型的 `operator<<` 生成在全局命名空间，通过 ADL 找到。

---

## 7. 驱动与构建流程

`src/main.cpp`：

1. **项目模式**：未给输入文件时，`findManifestUpward` 查找最近的 `hydrogen.toml`，`resolveProject` 解析路径/git 依赖、校验版本、写入 `hydrogen.lock`、收集 `src/` 搜索路径与 `[ffi]` 配置；`entry` 默认 `src/main.hy`。
2. `loadFile` 递归解析 import：规范化路径、已加载集合去重（支持循环导入）、词法/语法分析后合并声明；按导入文件目录、项目搜索路径、当前目录、`src/` 查找；找不到报错。
3. `Sema::run()`。
4. 按 `--backend` 选择后端：
   - `cpp`（默认）/`auto` 回退：`Codegen::generate(testMode)` 生成 C++ 源码，写入 `.hydrogen/<kind>/<stem>_<hash>/{h_runtime.hpp,program.cpp}`，调用 `g++`（或 `$CXX`）：`-std=gnu++20 -fwrapv -w -pthread`，默认 `-O2`，`--release` 为 `-O3 -DNDEBUG`，`--debug` 为 `-O0 -g`，`-I<builddir>` 包含运行时头文件。
   - `native`/`auto` 首选：`NativeCodegen::generate()` 直接生成 ELF 字节，写入目标路径并 `chmod 0755`；不启动任何子进程（测试中把 `PATH`/`CXX` 指向不存在路径也能构建）。原生不支持的构造抛出 `NativeUnsupported`：`--backend=native` 时报 `native backend: ...` 诊断；`--backend=auto` 时回退 C++ 后端；Sema 错误不触发回退。
5. `run` 使用 `execv` 替换当前进程；`test` 用 `fork`/`waitpid` 运行测试二进制并聚合结果（`test` 模式目前仅支持 C++ 后端）。
6. 错误通过 `CompileError` 抛出，CLI 打印带源码片段的诊断并返回非零。

`--emit-cpp` 跳过 C++ 编译，直接把生成的 C++ 源码写到标准输出（强制 C++ 后端）。

附加子命令：`fmt`（`fmt.cpp`）、`lsp`（`lsp.cpp`）、`new`/`init`（`manifest.cpp`）。

---

## 8. 测试与验证

- 端到端测试：`tests/run_tests.py`
  - `tests/run/*.hy`（48）：运行并比对 stdout/exit/stderr；支持 `.args`、`.in`、`.exit`、`.err`、`.flags`。
  - `tests/test_blocks/*.hy`（1）：`hydrogen test`。
  - `tests/compile_fail/*.hy`（47）：必须失败，且诊断包含 `.err` 中的子串。
  - CLI 检查（11）：version/help/build/emit-cpp/check/no-main/test 目录/args+stdin/缺失文件/缺失 import。
  - 项目检查（8）：`new`、`run`、`build`、`test`、`init`、路径依赖+lockfile、版本不匹配、git 依赖+缓存。
  - 原生后端检查（19）：15 个 `tests/native/*.hy` 运行测试 + 自包含 ELF 验证（无 PATH/CXX、ELF64 AArch64、无 PT_INTERP）+ `auto` 使用原生/回退 + 不支持错误。
  - 原生运行测试差分（48）：全部 `tests/run/*.hy`（48 个，含 `ffi_demo`、`threads`、`thread_panic`）用 `--backend=native` 运行并与 `.out/.exit/.err` 逐字节比较。
  - 原生 test 模式（3）：`native_test/test_blocks`、`native_test/directory`、`native_test/failure_capture`（失败/panic 捕获后继续并 exit 1）。
  - 语义探针（44）：`tests/native_probes/*.hy` 逐项与 `.out/.exit/.err` 比对（含 0.4.0 新增并发/线程 panic/JSON 最短浮点/parse_float hex/运行时 IO/clock 探针）；另有 `tests/native_probes/compile_fail/` 4 个诊断一致探针（由 `tests/native_diff.py` 覆盖）。
  - 格式化器检查（8，含仓库整体 `fmt --check`）、HTTP 示例检查（4）、LSP 检查（8）。
- `tests/native_diff.py`：全量差分/审计脚本（参考 `--backend=cpp` 与 `--backend=native`；run 48 + probe 36 + compile_fail 4），可生成 `tests/native_diff_report.md` 与 JSON 结果；`--only` 可复现单项。
- `tests/tools/`：运行时模块独立自测（`rt_str_test`、`rt_float_test`、`rt_map_test`、`rt_io_test`、`rt_json_test`、`rt_math_test`、`rt_net_test`、`rt_thread_test`）、`ffi_prod_test`、`ffi_proto/`、`perf_probe/` 与 x86-64 编码器自测（`x64_selftest`）。
- 当前通过：**249 项**（48+1+47+11+8+19+48+44+3+8+4+8）；另有 4 个原生编译失败探针与独立模块自测通过（以 `python3 tests/run_tests.py` 输出为准）。
- `make test-sanitize`：用 ASan/UBSan 构建编译器（包含新增模块），扫描所有测试/示例的前端，构建全部原生测试，并用带 sanitizer 的生成代码运行代表性程序（含 JSON/系统内建/并发）；当前通过。
- `make fuzz`：`tests/fuzz_smoke.py`，确定性随机字节/token 流/示例变异（含原生后端构建），当前 270 次编译器运行 0 失败。
- 基准：`benchmarks/run_bench.py`，覆盖 fib/loop_sum/sieve/sort，对比 C++/Go/Java/Python/Node.js，并测量原生后端；输出校验一致；结果写入 `benchmarks/RESULTS.md` 和 `benchmarks/latest_results.json`。
- 还没有：C++ 单元测试框架、覆盖率统计、CI 配置（已有 `tests/native_diff.py` 差分矩阵与独立模块自测）、调试器集成测试。

---

## 9. 关键设计决策与取舍

| 决策 | 原因 | 代价 |
|---|---|---|
| 生成 C++20 而不是纯 C | 快速实现完整功能、复用成熟优化器/容器/RAII | 依赖 C++ 编译器；生成代码含 GNU 语句表达式；不是自研后端 |
| 值语义 + 无 GC | 可预测、无停顿、无生命周期标注、无循环引用 | 大对象复制可能变慢（部分由 const 引用/移动优化缓解）；不能共享可变状态 |
| 闭包按值捕获且捕获变量只读 | 避免悬垂引用/数据竞争；实现简单 | 不能写 `counter += 1` 式闭包；需要显式状态对象 |
| trait 静态分派（类模板特化） | 无虚表、可内联、支持泛型实现 | 没有运行时多态/`dyn Trait` |
| 可选分号 + 换行终止 | 接近脚本语言的书写体验 | 跨行运算符/方法链需要遵循换行规则；解析器需跟踪嵌套深度 |
| 模式穷尽性用模式矩阵 | 支持嵌套枚举的精确检查 | 实现比“枚举变体集合”复杂；不支持守卫/or-pattern |
| 运行时 header-only | 无独立库构建/安装；编译器自包含 | 生成 C++ 包含较多标准头，编译时间约 2 秒/程序 |
| 内建 `Option`/`Result` 在编译器中 | 与 `?` 和模式匹配紧密集成 | 不能由用户重新定义；trait 实现受限 |

---

## 10. 自研原生后端（ARM64）

原生后端位于 `src/arm64.*`、`src/native_runtime.*`、`src/native_rt_*.{hpp,cpp}`、`src/native_ffi.*` 与 `src/native_codegen.*`，不依赖任何外部工具链生成可执行文件。0.4.0 起覆盖完整核心语言、并发（线程/Channel）、C/C++ FFI、test 模式以及 JSON/文件/环境/时间/进程/TCP/数学内建。

### 10.1 机器码编码器与 ELF 生成器（`arm64.*`）

- `a64::Asm` 直接产出 32 位 AArch64 指令字：`movz/movk/movImm`、加减乘除、`msub`、逻辑/移位、`cset/csel`、`b/bl/b.cond/cbz/cbnz/ret`、加载/存储（无符号偏移、`ldur/stur`、寄存器偏移、`ldrb/strb`、`stp/ldp` 前/后索引）、浮点（`fadd/fsub/fmul/fdiv/fmadd/fmsub/fneg/fabs/fsqrt/fcmp/scvtf/fcvtzs/frint*`）、`svc`、`brk`。
- 两遍解析：分支 fixup（B/BL imm26、B.cond/CBZ/CBNZ imm19）与绝对地址 fixup（`movz`+`movk` 四个 16 位块）；标签表分别记录代码与数据偏移。
- ELF64 静态可执行文件：两个 `PT_LOAD`（RX 代码/头，RW 数据），无 `PT_INTERP`、无 section header；`e_machine = EM_AARCH64`。
- 段对齐 64 KB：本机内核页大小为 16 KB（Raspberry Pi 内核），若数据段按 4 KB 对齐会与代码段共享同一物理页，第二个 RW 映射会把代码页改成不可执行导致入口 SEGV；64 KB 对齐同时兼容 4/16/64 KB 页内核。代价是 ELF 至少约 64 KB。
- 运行时不链接 libc/libm：所有系统调用通过 `svc #0`（`write=64`、`exit_group=94`、`mmap=222` 等）。

### 10.2 纯系统调用运行时模块

每个模块由独立 C++ 文件发射 AArch64 机器码，遵守统一 ABI：参数 `x0..`/`d0..`，结果 `x0`/`d0`，保留 `x19–x30` 与 `SP`，堆内存只来自基础 bump allocator；模块间按需互相调用（标签在 ELF 构建期解析）。各模块均带独立自测（`tests/tools/rt_*_test.cpp`，生成 ELF 运行并对照 `runtime/h_runtime.hpp` 或宿主参考实现）。

- **`native_runtime.*`（基础运行时）**：`h_rt_write`、`h_rt_exit`、`h_rt_panic`（`panic: <msg>` 到 stderr，退出 101）、`h_rt_i64_to_str`/`h_rt_bool_to_str`、`h_rt_str_concat/str_eq/str_cmp`、`h_rt_alloc/realloc`（bump allocator，`mmap` 16 MB region；0.3.0 修复了分配总大小跨 `mmap` 调用被长度覆盖、导致每次分配重复 mmap 与 `realloc` 复制 16 MB 的缺陷）、`h_rt_arr_new/push/filled`、`h_rt_build_args`、`h_rt_print_str` 等。
- **`native_rt_str.*`**：String/Array 辅助标签：`h_rt_arr_clone_shallow/slice/contains/sort/reverse/clear/join/pop/insert/remove`（排序为原地堆排序 O(n log n)，比较函数由 codegen 生成）；`h_rt_str_slice/trim/contains/starts_with/ends_with/replace/to_upper/to_lower/repeat/split/chars/hash`；`h_rt_str_parse_int`、`h_rt_str_parse_float`（0.4.0 新增 hex-float、精确次正规舍入与 ERANGE 分类；核心 `h_rt_str_parse_float_core` + stod 语义/JSON 语义包装；仍保留十进制 >19 位有效数字的极少数 1 ulp 限制与超长精确次正规返回 None 的限制）。
- **`native_rt_float.*`**：`h_rt_float_to_str(x0=bits)` 精确十进制 15 位有效数字 `%g` 格式化（大整数精确提取、round-half-even、±0/inf/nan、科学计数与 `%g` 阈值）；40 万+ 随机/边界用例与 glibc/C++ `setprecision(15)` 逐字节 0 差异。
- **`native_rt_map.*`**：`Map` 头 32B `[len, cap, entries, 0]`，entries 16B `[key,value]` 线性扫描；`new/len/clear/get/set/remove/contains/keys/values/clone`；`eq_fn`/`clone_fn` 回调；Map 键序与 C++ 参考的 `unordered_map` 一致不作保证（JSON 序列化单独按键排序）。
- **`native_rt_io.*`**：`env`、`read_line`、`read_file`（0.4.0 对齐：目录 → `Ok("")`）、`write_file`（创建模式 0666，对齐 ofstream/fopen）、`now_ms`、`monotonic_ms`、`sleep_ms`、`clock`（0.4.0 对齐：首次调用为纪元、返回自首次调用的单调秒）、`exec`（`pipe2`+`clone`+`dup3`+`execve`+`wait4` 捕获 stdout；PATH 搜索；0.4.0 增加 ENOEXEC `/bin/sh` 回退与 fork/pipe/wait 错误文本对齐）；envp 通过 `h_argv`/`h_argc` 惰性推导，也可由自写 `_start` 调 `h_rt_init_env`。
- **`native_rt_json.*`**：JSON 节点为 16 字节 `[tag,payload]`（Null/Bool/Int/Float/String/Array/Map）；`h_rt_json_*` 构造器、`parse`（错误消息与字节位置对齐 C++ `JsonParser`，含 `\uXXXX`/代理对/UTF-8；浮点解析用 `h_rt_str_parse_float_json`，对齐 strtod-finite 的下溢/次正规）、`stringify`/`stringify_pretty`（对象键排序、2 空格缩进、转义）、`eq`、`is_*`/`as_*`（`as_float` 接受 Int）、`get/at/len`。0.4.0 起浮点序列化实现**最短往返**（精确十进制展开 + round-trip 搜索 + libstdc++ to_chars 的 fixed/scientific 规则，与 `std::to_chars` 逐字节一致；1500+ 随机/定向与 11594 个离线值 0 mismatch）；不再依赖 float 模块。
- **`native_rt_math.*`**：`h_rt_sin/cos/tan/log/exp/pow` 双精度实现（纯机器码约 990 条指令 + 168B 2/pi 表）：sin/cos 为 Cody-Waite+FMA 三部分缩减与 19/18 阶多项式，|x|≥2^52 走 Payne-Hanek；tan=sin/cos；log 用 m∈[√½,√2)+atanh 级数（次正规先归一化）；exp 用 2-part ln2 缩减+14 阶多项式+分段 2^k 缩放（含次正规/溢出边界）；pow 实现 C99 特殊值语义、整数二进制幂、负指数倒数与 exp/log 回退。0.4.0 起 NaN 传播按 glibc 规则（一元 NaN 保留符号/payload 并 quiet；定义域错误/±inf → 规范 qNaN；pow 特殊值/NaN 顺序与 libm 逐位一致，新增 53 个 bit-exact 用例）。独立测试 11092 数值用例 + 20+ seeds + NaN 用例通过；常规误差 sin/cos ≤1 ulp、tan ≤3、log ≤2、exp ≤1、pow 普通 ≤~1e-14 相对；大参数/极端指数等限制见头文件。
- **`native_rt_net.*`**：`h_rt_tcp_listen/accept/read/write/close/connect`；错误文本对齐参考；`connect` 仅支持 IPv4 字面量与 `localhost`（无 DNS/IPv6/TLS）；`write` 使用 `MSG_NOSIGNAL` 避免 SIGPIPE；0.4.0 起 `tcp_read(maxBytes<=0)` 对齐 C++ 参考映射为 4096（再 clamp 1MiB）；已验证 `examples/http_server.hy`、`http_client.hy` 端到端原生运行。
- **`native_rt_thread.*`**：纯系统调用 AArch64 线程/Channel 运行时。`clone`（tls 参数在 x3 → `CLONE_SETTLS`）创建线程，独立 1MiB mmap 栈；`TPIDR_EL0` 保存当前线程状态（主线程 `_start` 清 0、worker = ThreadState*），`h_rt_panic` 据此在线程内捕获消息、置 done、futex wake、`exit(93)` 而不终止进程；`JoinHandle` 共享状态，`join` 在主线程重抛，`join_capture` 返回消息指针；`Channel<T>` 为自旋锁 + FIFO 链表 + futex 事件字（正确 EAGAIN/EINTR/lost-wakeup），`send` 可按类型 clone_fn 深拷贝；`h_rt_alloc` 全局自旋锁线程安全。独立自测 `tests/tools/rt_thread_test.cpp`。
- **`native_ffi.*` / `native_rt_ffi.*`**：C ABI 返回宽度表（`atoi/abs` s32→sxtw、`strlen` u64、`sin/cos` f64、`atol/labs/...` 等，未登记 Int 默认 raw 64 位）与 `--ffi-abi name=kind` 覆盖；`--link`→DSO 映射（默认 libc+libm，m/stdc++/gcc_s/pthread/dl/rt，用户 `.so`/路径，未知裸名报错）；`h_rt_str_to_cstr` 生成 NUL 结尾副本（仅 FFI 路径发射）。`src/arm64.*` 的 `buildDynamicElf` 生成 ET_EXEC 动态 ELF（6 phdr、PT_DYNAMIC/DT_HASH/JUMP_SLOT/PLT/GOT、eager binding、数据段 64K 对齐）。FFI 模式入口 `h_ffi_entry` 先保存 ld.so 建立的 glibc TCB 到 `h_ffi_tcb` 再跳 `_start`，每次 C 调用前在 `h_ffi_prev_state` 与 TPIDR_EL0 间切换，返回后恢复；无 extern 的静态路径不发射这些代码。详细设计见 `docs/FFI_DESIGN.md`。

### 10.3 代码生成（`native_codegen.*`）

0.3.0 重写为 v2 值模型/调用约定；0.4.0 增加并发/FFI/test 模式与性能快速路径：

- **值模型**：统一 8 字节槽；Int/Bool 原始值；Float IEEE-754 位模式；String 指针（长度在 `[ptr-8]`）；Array `[len,cap,data...]`；Struct 字段槽；Enum/Option/Result/Json 16 字节标签块（tag+payload 槽）；Map 运行期头指针；Closure `[code_ptr, captures...]`；Unit=0。
- **调用约定**：非 Float 参数依次 `x0–x7`，Float 参数依次 `d0–d7`；返回 `x0`/`d0`；闭包环境指针放 `x8`；0.3.0 生成代码不碰 `x19–x28`（运行时按 AAPCS 保留）；0.4.0 起标量局部变量可提升到 `x19–x28`（共 10 个，含原 X20；线程身份改用 TPIDR_EL0），函数按需保存/恢复这些 callee-saved 寄存器。
- **泛型/方法**：泛型函数、方法、结构体/枚举、trait impl 单态化；类型替换表 `subst_`；按需实例化队列 `work_`；trait 静态分派解析 `trait_impls`；内建方法、固有/静态方法、trait 方法、字段函数调用。
- **值语义**：`needsClone`（Array/Struct/Enum/Map）+ `isFreshExpr` 判定；参数/self 借用，逃逸/赋值/返回时克隆；`evalOwned`；数组/映射方法对元素按需克隆；结构体/枚举嵌套复制经 `h_copy_block`/clone helper。
- **辅助函数按需发射**：clone/eq/str/cmp/fmod/format 等 helper 通过工作队列生成；String/Int/Float/Bool/Json 等格式与比较 helper 复用运行时标签；动态格式字符串由生成代码构造参数数组并调用 `h_rt_format_args`（对齐 `h::format` 的 `{}`/`{{`/`}}`/错误消息）。
- **语言覆盖**：`let`/`var`、块、`if`/`else`、`while`、`loop`、`for`（范围/数组/字符串）、`break`/`continue`/`return`/`?`、`match`（含嵌套）、结构体、枚举、泛型、trait、闭包/函数值（按值捕获、嵌套 lambda、const lambda、字段函数）、`Array`/`String`/`Map`/`Option`/`Result`/`Int`/`Float`/`Bool`/`Json` 的完整方法与内建、`eprintln`、`print/println/format`（字面量与动态）、`str/int/float` 转换、panic/assert/exit、`args`、`env/read_line/read_file/write_file/now_ms/monotonic_ms/sleep_ms/clock/exec`、JSON 全套、TCP 全套、数学函数。
- **求值顺序**：与 g++ 参考后端实测一致：调用参数/接收者/`println`/`format` 参数自左到右；二元运算左侧先求值；`println` 参数先全部求值存槽再按格式输出（从而保持引用可见性，如 `println("{} {}", a2, a2.pop())` 与参考一致）。
- **常量**：惰性初始化一次并缓存（数据段全局指针槽 → 首次使用求值、堆槽保存、后续直接读取）。
- **优化（0.3.0 基础轮）**：简单右操作数（字面量/局部变量/一元）直接寄存器运算避免栈往返；局部变量 `=`/复合赋值直接槽操作；局部数组 `push`/变更方法直接槽写回；数组索引读写快速路径；方法接收者先求值后参数；`Array.sort` 改走运行时 O(n log n) 堆排序；按需 helper 避免重复代码；动态格式单次拼接。
- **优化（0.4.0 第一轮）**：标量局部变量（Int/Bool/Float/String，含参数/let/var/for 迭代变量）按函数静态计数提升到 `x19–x28`（10 个 callee-saved 寄存器，按需在序言保存/尾声恢复；`ldLocal`/`stLocal` 透明重定向到寄存器；模式绑定/闭包/聚合变量不入寄存器）；整数复合赋值（`+=/-=/*=/&=|=|^=/=/=/%/<=/>>=`）直接寄存器操作（小立即数用 addi/subi，除/模/移位保留零与范围检查 panic 语义）；整数二元算术/比较与 while/if 整数条件分支融合（免物化 0/1）；0/1 参数调用直接 `bl`，多参数叶子直接装入 x0–x7/d0–d7（免栈搬运）；Int 数组 `sort` 直连运行时 `h_rt_arr_sort_int`（免比较器回调）。未做：Array<Bool> 位打包、排序内联/内省排序、运行时字复制、SSA/图着色、内联、循环优化（见 `docs/PERF_PLAN.md`）。
- **并发**：`spawn`/`channel` 内建与 `Channel<T>` 方法、`JoinHandle.join()` 直接调用运行时 `h_rt_thread_spawn/join` 与 `h_rt_channel_*`；`send` 按元素类型传 clone 回调；闭包作为 `spawn` 参数使用现有 `evalLambda` 堆闭包。
- **FFI**：`NativeCodegen` 增加 `NativeFfiOptions`（includes/libs/ffiAbi）；存在 `extern` 声明时 `generate()` 走动态 ELF 分支：收集 import、按 ABI 表决定返回扩展、生成 PLT 标签、String 参数经 `h_rt_str_to_cstr`、返回值按 S32/U32/Bool/Float/CStr/Unit 处理；调用点 `bl h_plt_<sym>`；入口 `h_ffi_entry` + `h_ffi_tcb`/`h_ffi_prev_state` 完成 glibc TCB 与 H 线程状态切换；无 extern 程序走原静态 ELF 路径（不发射 FFI 辅助）。
- **test 模式**：`generate(true)` 不要求用户 `main`；每个 `test` 块发射为 `h_test_<index>` 函数（普通无边参数 ABI）；`h_main` 为测试运行器：分配 8B 闭包槽填入测试函数地址 → `h_rt_thread_spawn` → `h_rt_thread_join_capture`；成功打印 `test <name> ... ok`，失败打印 `test <name> ... FAILED: <msg>` 到 stderr 并继续；结束打印 `N passed, M failed`，有失败返回 1；无测试打印 `no tests found` 返回 0；输出格式对齐 C++ 参考。
- **错误与限制**：未支持构造抛 `NativeUnsupported`（带位置，`--backend=native` 报 `native backend: ...`，`auto` 回退 C++）。已知限制见 README 4.20/8 与 `tests/native_diff_report.md`。

### 10.4 x86-64 编码器与 ELF 生成器（`src/x64.*`，独立交付）

- `x64::Asm`：完整 x86-64 整数/控制流指令、常用 SSE2 浮点（`movsd/addsd/subsd/mulsd/divsd/sqrtsd/ucomisd/cvtsi2sd/cvttsd2si` 等）、RIP 相对/SIB/符号寻址、分支与绝对地址 fixup、帧占位回填；`x64::Image buildElf` 生成静态 ET_EXEC ELF64（两个 `PT_LOAD`：RX、RW；支持 4 KB/64 KB/2 MB 页对齐，无 `PT_INTERP`）。
- 独立自测：`tests/tools/x64_selftest.cpp`（152 指令用例/251 条指令、290 项结构/金字节/ELF/错误检查与 4 个 ELF 夹具）与 `x64_selftest.py`（objdump+capstone 反汇编比对、readelf/自解析 ELF、可选 qemu-x86_64 实际执行；本机借助 `/tmp` 外部工具验证通过：290 checks 0 failures、4 个 ELF 夹具在 qemu 下运行正确）。
- **尚未接入 H 编译器**：H 的 x86-64 后端（`native_codegen` 的 x86-64 版本及 x86-64 运行时）尚未实现；`x64.*` 当前不进主构建。完整 API、未实现指令与移植指南见 `tests/tools/x64_notes.md`。

### 10.5 验证与基准

- 测试见第 8 节：`tests/native/` 19 项、`native_run_parity` 48 项、`tests/native_probes/` 44 项、`native_test` 3 项、`tests/native_diff.py` 差分审计、各运行时模块独立自测（含线程/FFI）、sanitizer/fuzz。
- 基准（ARM64，对比见 [benchmarks/RESULTS.md](../benchmarks/RESULTS.md)）：0.4.0 第一轮优化后原生与 `-O3` C++ 的差距进一步缩小（fib 约 3.1x、sieve 约 5.6x、sort 约 3.2x；`loop_sum` 受 C++ 闭式优化影响不具可比性；真实循环接近 Go），编译约 3 ms、ELF 约 69 KB；剩余优化见 `docs/PERF_PLAN.md`。

## 11. 工具链模块

### 11.1 包管理与项目（`manifest.*`）

- TOML 子集解析器：`[package]`（name/version/entry）、`[dependencies]`（字符串 path 或 `{ path, git, rev, version }` 内联表）、`[ffi]`（includes/libs 数组）；支持注释、转义、数组。
- `resolveProject`：递归解析依赖图（有环检测）、路径依赖相对清单目录解析、git 依赖克隆/检出到 `.hydrogen/deps/<name>-<hash>/`、版本约束检查（`^`/`~`/精确/`*`）、`hydrogen.lock` 读写与锁定 commit 复用、同名依赖不同来源检测、搜索路径收集。
- `new <name>`：创建 `hydrogen.toml`、`src/main.hy`、`tests/test_blocks/basic.hy`、`.gitignore`；`init` 在现有目录补齐（不覆盖已有 `main.hy`）。
- 项目模式 CLI：`run/build/check/test` 在无输入文件时自动定位最近清单；`build` 输出 `target/<name>`；`test` 默认 `tests/test_blocks`；`fmt` 默认整个项目目录。

### 11.2 格式化器（`fmt.*`）

- 词法+语法校验后，把 token 与注释（`//`、嵌套 `/* */`）按源码偏移排序、按行分组。
- 保留原始换行结构（保证语句边界与语义不变）、最多一个连续空行、多行块注释原样保留。
- 缩进：花括号深度 + 括号内 +1；行首闭括号回退一级；行尾续接运算符/行首运算符/`.` 链增加续行缩进。
- 空格规则：关键字/标识符/字面量、调用 `(`、索引 `[`、泛型 `<...>`（向前扫描判定，避免与比较混淆）、`::`/`.`/`..`、一元 `- ! ~`、`|x|`/`||` 闭包、`=>`/`->`、逗号/分号/冒号等。
- 幂等：对全部示例、仓库测试、新增文件格式化后再次 `--check` 通过，并且全量测试仍通过，证明不改变语义。

### 11.3 LSP（`lsp.*`）

- 复用编译器的 Lexer/Parser/Sema 与 `h::Json`（`runtime/h_runtime.hpp`）处理 JSON-RPC；`Content-Length` 分帧，stdout 仅输出协议消息。
- 文档分析：从内存文本解析根文件，按 import 递归加载磁盘依赖（相对路径 + 项目 `src/`），语义分析后把 `CompileError` 转为 LSP 诊断（`severity=1`、`source=hydrogen`、文件为诊断所在文件；若错误在导入文件则对该文件 URI 发布，并对当前文档发送空诊断）。
- `hover`：从 AST 收集声明签名（函数/方法/结构体/枚举/trait/常量/别名/字段/变体/参数/局部声明）与表达式类型（按 `(line, col)` 索引），并内置常用内建函数签名表；返回 markdown 代码块与 token 范围。
- `definition`：按名称匹配声明位置，优先同文件、位置在引用之前且最近的局部声明；返回目标 URI 与范围。
- `formatting`：调用 `formatHydrogenSource`，返回整文档替换编辑；语法错误时返回 `null`。
- 能力：`textDocumentSync=1`（全量）、`documentFormattingProvider`、`hoverProvider`、`definitionProvider`。
- 未实现：补全、重命名、文档符号、代码操作、增量同步、workspace 级符号/诊断清理。

---

## 12. 后续工作

见 [ROADMAP.md](ROADMAP.md)。0.4.0 之后优先级：

1. 原生后端补全与性能：TCP DNS/IPv6；FFI 阶段二/三（[ffi] abi、头文件解析/校验、数据符号/回调、`--ffi-symbol`、线程内 FFI）；按 `docs/PERF_PLAN.md` 实施 P0/P1（Array<Bool> 位打包、排序内联/内省排序、运行时字复制、Array.push 内联、Map 哈希、字符串构建器、目标导向代码生成等）；性能目标接近 C++ 参考并快于 Go/Java。
2. 切换默认后端并彻底移除 C++ 后端/外部语言工具链（固化 golden、删除 `codegen.*`/`h_runtime.hpp`/embed 流程；编译器自身仍用 C++20 构建直到自举）。
3. 新功能（默认顺序）：语言特性（trait 默认方法、`dyn Trait`、关联类型、递归类型/Box、泛型 trait 方法、`impl Trait`、迭代器协议、有界 channel/结构化并发）→ 标准库（正则、HTTP 高级封装、日期时间、压缩、日志）→ 工具链（LSP 补全/重命名、调试器 DWARF、包注册表）。
4. x86-64 Linux 原生后端（复用 `x64.*`，Windows Docker 实机验证）→ x86-64 Windows 目标（PE64）。
5. 自举与质量：CI 矩阵、持续基准、差分测试、覆盖率。
