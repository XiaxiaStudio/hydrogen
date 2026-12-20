# Hydrogen x86-64 Linux 原生后端（设计契约与实施状态）

> 状态（1.1.0）：x86-64 **编码器/ELF 生成器**（`src/x64.*`）、**系统调用运行时**（`src/x64_runtime.*`）与 **代码生成器**（`src/x64_codegen.*`）已完成阶段三 e 的 Map、IO/时间/进程/环境、JSON、线程/Channel/TLS/test 模式、TCP/DNS/IPv6、C/C++ FFI/动态 ELF64、`Box<T>`/递归类型/`dyn Trait`/Int 范围/结构体模式、同步原语 `Mutex`/`RwLock`/`Condvar`/`Once`（含守卫与 `with`/`wait`/`call_once`），以及系统编程 L0 切片（`unsafe`/裸指针/`addr_of`/volatile/`size_of`/`align_of`/`offset_of`/`#[repr(C|packed|align(N))]`、原子类型 `AtomicBool`/`AtomicU8`/`AtomicU16`/`AtomicU32`/`AtomicU64`/`AtomicUsize`、`Ordering`、`fence`/`compiler_fence`）、数组模式（fixed/rest/nested/guard/`if let`/`while let`/泛型/`Array<Bool>`）、`Set<T>`（字面量/`Set::new`/全部方法/迭代器/无序相等/格式化/深克隆）与 no_std 风格系统钩子（`#[panic_handler]`/`#[global_allocator]` 工厂 + `Allocator`/`raw_alloc`/`raw_free`）：在阶段三 a/b/c/d 的标量/控制流/函数/数组/字符串、struct/enum/Option/Result/`?`/match/guard/or-pattern、Float 格式化与数学、聚合格式化、String/Array 方法、`const` 惰性初始化、闭包/lambda 与函数值、Array/Option/Result 高阶方法、泛型单态化、trait/impl 方法与静态方法之上，新增 `Map<K, V>` 运行时（`src/x64_runtime.*` 的 `h_rt_map_*`，布局/语义与 ARM64 `src/native_rt_map.cpp` 一致）与代码生成（字面量、索引读写/复合赋值、全部内建方法、格式化、相等、深克隆与值语义、`Map` 作为泛型类型实参/聚合字段/`const`、经 `map[key]` 的数组增长写回），并新增 IO/文件/时间/进程/环境运行时（`h_rt_env`/`h_rt_read_line`/`h_rt_read_file`/`h_rt_write_file`/`h_rt_now_ms`/`h_rt_monotonic_ms`/`h_rt_clock`/`h_rt_sleep_ms`/`h_rt_exec`，语义/错误文本与 ARM64 `src/native_rt_io.cpp` 逐字节一致）与 `Json` 运行时（`h_rt_json_*`，布局/解析/序列化/最短往返浮点/相等/访问器与 ARM64 `src/native_rt_json.cpp` 逐字节一致）及其代码生成接线。x86-64 通过 `--target=x86_64-linux` 选择（ARM64 主机交叉编译 + `qemu-x86_64-static` 验证；x86-64 主机为默认目标）。ARM64 默认目标与行为不变；当前覆盖与完整限制见 §14–§24：x86-64 Linux 语言面已无 `x64 backend:` 不支持项（跨目标审计 **194 用例：194 匹配 / 0 不支持 / 0 失败**，已支持项全部与 ARM64 golden 一致；`Iterator<T>` 协议、关联类型/泛型 trait 方法与 `Array.sort` 边界均逐字节一致；语言中并不存在用户自定义排序比较器——`sort()` 仅支持 Int/Float/String，与 ARM64 一致，详见 §21.3；同步原语 `Mutex`/`RwLock`/`Condvar`/`Once` 的运行时/布局/panic 文本/闭包 ABI 与 ARM64 一致，详见 §22；系统编程切片 `unsafe`/裸指针/volatile/布局/repr 与原子/Ordering/fence 的运行时/布局/panic 文本/指令语义与 ARM64 一致，详见 §23），x86-64 Linux 语言面已完整（含数组模式、`Set<T>`、系统钩子、调用约定/`#[link_name]`，详见 §24 与 SPEC §4.9；`tests/x64` **307/307**；语料 200 = 199 匹配 / 1 不支持（aapcs64 ABI 夹具），其余全语言面已覆盖）；Windows 目标 W0–W5 已真机验证（`tests/windows` 768 项 + `tests/x64` 173/173 可运行夹具 + games Windows 51；W5 图形/音频见 docs/WINDOWS_BACKEND.md §14；Windows 启用 unsafe/裸指针/volatile/布局/repr，原子/同步仍拒绝）（Winsock 网络/FFI DLL/图形音频；数组模式/`Set<T>`/系统钩子/系统编程切片/同步原语/原子在 Windows 目标保持清晰前置拒绝）、真实 x86-64 裸机验证与性能优化，未发布。

## 1. 目标与约束

- H 程序仍只由自研原生后端直接生成机器码与 ELF64；不调用外部汇编器、链接器、C/C++ 编译器，不依赖 libc/libm（FFI 程序将来按需动态链接 C/C++ 库）。
- x86-64 Linux 目标为静态非 PIE ELF64（`x64::buildElf`，`loadBase=0x400000`，两个 PT_LOAD：R|X 与 R|W；`pageAlign` 默认 4 KB）。
- 编译器自身是 C++20 程序：在 ARM64 主机上可交叉编译 `--target=x86_64-linux`；在 x86-64 Linux 主机上重新构建后，默认目标为 x86-64 并可本地 `run`/`test`。
- 架构实现文件：`src/x64_runtime.hpp/.cpp`（纯系统调用运行时发射器）、`src/x64_codegen.hpp/.cpp`（AST → x86-64 机器码）、`src/x64.*`（编码器/ELF）。ARM64 后端（`native_*`）保持独立。

## 2. 值与内存布局（与 ARM64 原生后端一致）

- 所有值在寄存器/栈槽中占 8 字节：
  - `Int`/`Bool`：原始 64 位值（Bool 规范化为 0/1）；`Unit`：0；
  - `Float`：IEEE-754 double 位模式（计算在 XMM 寄存器，内存/栈槽存位模式）；
  - `String`：指向 UTF-8 字节的指针；长度（u64）存于 `[ptr-8]`；
  - `Array<T>`：堆指针 `[0]=len(u64), [8]=cap(u64), [16+8*i]=元素槽`；
  - `Struct`：堆指针，第 i 字段在 `[8*i]`；`Enum`：`[0]=variant index, [8+8*i]=payload`；
  - `Map` 运行时布局与 ARM64 一致（32 字节 header + 16 字节 entry，阶段三 e 已移植）；`Json` 等其余复杂运行时后续移植。
- 堆内存由运行时 bump allocator 提供（mmap 大块，不回收）；字符串分配 `len+8`，返回 `base+8`，长度写在 `[base]`。

## 3. 调用约定（H-to-H 与 H-to-runtime 统一）

- **整数/指针参数寄存器**：`RDI, RSI, RDX, RCX, R8, R9`（最多 6 个，按声明顺序，包括方法的 `self`）。
- **Float 参数寄存器**：`XMM0..XMM7`（最多 8 个，按 Float 参数出现顺序独立计数）。
- **返回值**：整数/指针在 `RAX`，Float 在 `XMM0`。
- **闭包环境指针**：`R10`（调用闭包时传入；普通函数调用不要求；闭包函数入口把它存入栈槽）。
- **超过寄存器的参数**：与 ARM64 后端保持同一"调用者 16 字节槽暂存"模型：
  - 调用者先按从左到右求值所有参数，把第 i 个（共 n 个；i 按声明顺序，方法计 receiver）存入栈上暂存区地址 `S + 16*(n-1-i)`，其中 `S` 是 **call 之前的 RSP**（即调用者把暂存区放在当前 RSP 及其上方并保持 16 字节对齐；最常见是 `sub rsp, 16*n` 后从低到高写入，使第 n-1 个参数位于 `[rsp+0]`、第 0 个位于 `[rsp+16*(n-1)]`）。
  - `call` 压入 8 字节返回地址后，被调用者入口 `entry RSP = S-8`。被调用者执行标准序言 `push rbp; mov rbp, rsp` 后 `rbp = S-16`，因此第 i 个参数位于 `[rbp + 16 + 16*(n-1-i)]`。Float 的栈槽存原始位模式。
  - 前 6 个整数（非 Float）参数仍放入 `RDI..R9`，前 8 个 Float 参数仍放入 `XMM0..XMM7`；只有超出各自寄存器数量的参数从上述栈槽读取。调用者负责在调用后恢复 RSP。
- **栈对齐**：调用者执行 `call` 前必须保证 `RSP % 16 == 0`；被调用者入口 `RSP % 16 == 8`。标准序言 `push rbp; mov rbp, rsp; sub rsp, frame`（frame 为 16 的倍数）后 RSP 16 字节对齐。
- **callee-saved**：`RBX, RBP, R12, R13, R14, R15` 必须被生成函数和运行时辅助函数保持不变（除非按序言保存/恢复）。`RAX, RCX, RDX, RSI, RDI, R8-R11, R10, R11` 与 `XMM0-XMM15` 为 caller-saved，可被任何调用破坏。
- **系统调用**：`RAX=syscall号`，参数 `RDI, RSI, RDX, R10, R8, R9`；`syscall` 破坏 `RCX` 与 `R11`，返回值在 `RAX`（错误为 `-errno`）。运行时辅助函数入口先遵守 H 调用约定，内部再搬运到系统调用寄存器。
- **入口**：`_start`。Linux 启动时 `[RSP]=argc`、`RSP+8` 为 argv；对齐 RSP 后调用 `h_main`（无参数，返回 Int 退出码；或直接调用 `h_rt_exit`）。入口不调用 libc 的 `__libc_start_main`。

## 4. 核心运行时标签（MVP 契约）

以下标签由 `x64_runtime.*` 发射，遵守 §3 调用约定与 §2 布局（与 ARM64 语义一致）：

| 标签 | 参数 | 返回 / 行为 |
|---|---|---|
| `h_rt_write` | RDI=fd, RSI=buf, RDX=len | write 系统调用，重试 EINTR，返回 RAX |
| `h_rt_exit` | RDI=code | exit_group，不返回 |
| `h_rt_panic` | RDI=String 指针 | 向 stderr 写 `panic: <bytes>\n`，exit 101 |
| `h_rt_panic_oob` | — | panic `array index out of bounds` |
| `h_rt_assert_fail` | RDI=消息 String 指针或 0 | 0 时用 `assertion failed`，否则用消息，panic |
| `h_rt_alloc` | RDI=size | bump 分配（16 字节对齐），返回 RAX；OOM 时 panic |
| `h_rt_i64_to_str` | RDI=Int | 新 String，十进制（含 INT64_MIN、负号） |
| `h_rt_bool_to_str` | RDI=0/1 | 静态 String `"true"`/`"false"` |
| `h_rt_print_str` | RDI=String 指针 | 写到 stdout（fd=1） |
| `h_rt_print_bool` | RDI=0/1 | 打印 true/false |
| `h_rt_str_len` | RDI=String 指针 | 返回 `[ptr-8]` |
| `h_rt_str_eq` | RDI, RSI=String | 返回 0/1 |
| `h_rt_str_cmp` | RDI, RSI=String | 返回 -1/0/1（字节序） |
| `h_rt_str_concat` | RDI, RSI=String | 返回新 String |
| `h_rt_str_slice` | RDI=String, RSI=start, RDX=end | 返回新 String（越界钳制语义同 ARM64） |
| `h_rt_arr_new` | RDI=capacity | 返回 Array 指针（len=0） |
| `h_rt_arr_push` | RDI=arr, RSI=value bits | 必要时增长，返回 arr（新指针） |
| `h_rt_build_args` | — | 返回 `Array<String>`（argv[0..] 转 String）；可选 |

- 浮点格式化（`h_rt_float_to_str`）、更丰富字符串/数组方法、Map/JSON/IO/数学/网络/线程/FFI 运行时将在后续阶段移植，标签与 ARM64 保持一致。
- 运行时辅助函数内部若使用 `RBX/RBP/R12-R15`，必须按需保存恢复；不要求保持 `RBX` 等为特定语义之外的值。

## 5. 目标选择与 CLI

- 新增 `--target <value>`（`build`/`run`/`test`）：`auto`/`host`（默认，按编译主机选择：`__x86_64__` → x86_64-linux，否则 aarch64-linux）；`aarch64`/`arm64`/`aarch64-linux`；`x86_64`/`x86-64`/`x64`/`x86_64-linux`。未知值报错。
- `build --target=x86_64-linux` 生成 x86-64 静态 ELF；`run --target=x86_64-linux`：若编译器运行在 x86-64 主机可直接执行；在 ARM64 主机交叉运行时，若设置 `HYDROGEN_QEMU`（指向 `qemu-x86_64-static`）则通过它执行，否则报明确错误（提示用 `build` + qemu 或使用 x86-64 主机）。`test` 同理（x86-64 test 模式待后续）。
- `check` 与 `fmt` 与目标无关。ARM64 目标行为/测试必须保持完全不变。

## 6. MVP 语言覆盖（阶段一）

`x64_codegen` 首批支持（不支持的构造抛 `NativeUnsupported`，诊断 `x64 backend: ...`）：

- 类型：`Int`、`Float`（基础算术/比较/转换，浮点打印见后续）、`Bool`、`String`、`Unit`；局部变量 `let`/`var`（含遮蔽、赋值、复合赋值）。
- 表达式：整数字面量、浮点字面量、布尔、字符串字面量（含转义）、变量、一元 `-`/`!`、二元算术/比较/逻辑/字符串 `+` 与 `==`、`if/else` 表达式、块表达式、函数调用（含递归、参数与返回值、`return`）。
- 语句：`let`/`var`、赋值、`while`、`for i in a..b`/`a..=b`、`loop`、`break`、`continue`、块、表达式语句。
- 内建：`print`/`println`（字面量与 `{}` 占位符，参数支持 Int/Bool/String，简单格式 `{{`/`}}`）、`str`/`int`/`bool` 基础转换、`assert`（单/双参数）、`panic`、`exit`；`String.len`/`concat`（若时间允许再含 slice/trim/contains）。
- 数组：`Array<Int>` 字面量/`filled_array`/索引读写/`len`/`push`（若运行时 `arr_*` 已提供）。
- 阶段一暂不支持（阶段二已支持 struct/enum/Option/Result/`match`，其余见 §9.4）：闭包/函数值、泛型函数/trait、Map、`for` over 字符串/数组、JSON/IO/时间/进程/TCP、`extern "C"`/FFI、线程/Channel、`test` 模式。程序用到这些应给出清晰 `NativeUnsupported` 而非崩溃。

## 7. 验证

- `tests/x64/`：x86-64 专用用例（`.hydro` + `.out`/`.exit`/`.err`）与 `tests/x64/run_x64_tests.py`：用 `build/hydrogen build --target=x86_64-linux` 构建，用 `QEMU_X86_64` 环境变量或自动探测 `/tmp/x64tools/qstatic/usr/bin/qemu-x86_64-static`、`qemu-x86_64-static`、`qemu-x86_64` 运行；校验 stdout/exit/stderr；验证产物为 EM_X86_64、无 PT_INTERP（无 FFI），并验证构建时 `PATH=/nonexistent`/无 CXX 也成功。
- 现有 ARM64 测试（`python3 tests/run_tests.py`，297 项）、冻结 golden 审计（183 项）与 `fmt --check` 必须继续通过。
- x86-64 在真实 x86-64 Linux 主机/容器的验证在后续阶段加入（可用 Windows 侧 Docker 构建编译器并运行 x64 测试）。

## 8. 实施状态（MVP，0.5.0-dev）

`src/x64_runtime.*` 已按 §4 发射全部核心标签（`h_rt_write`（整缓冲写入、重试 EINTR、返回 0 或负 errno）、`h_rt_exit`、`h_rt_panic`、`h_rt_panic_oob`、`h_rt_assert_fail`、`h_rt_alloc`（mmap bump、16 字节对齐、16 字节块头、负数/超大/溢出与 mmap 失败均 `panic: out of memory`）、`h_rt_i64_to_str`（含 INT64_MIN）、`h_rt_bool_to_str`、`h_rt_print_str`、`h_rt_print_bool`、`h_rt_str_len`、`h_rt_str_eq`、`h_rt_str_cmp`、`h_rt_str_concat`、`h_rt_str_slice`（越界钳制）、`h_rt_arr_new`、`h_rt_arr_push`），并额外提供内部辅助 `h_rt_str_from_buf`、`h_rt_arr_filled`、`h_rt_arr_clone`、`h_rt_str_parse_int`。`h_rt_build_args` 暂未实现（`args()` 报 `NativeUnsupported`）。运行时只使用 caller-saved 寄存器与自有栈帧，保持 RBX/RBP/R12-R15 不变；调用前 RSP 保持 16 字节对齐。

`src/x64_codegen.*` 按 §3 约定（RDI..R9 / XMM0-7、RAX/XMM0 返回、调用者 16 字节槽暂存、被调用者 `[rbp+16+16*(n-1-i)]` 读取栈参数、16 字节栈对齐）把 Sema 后的 AST 直接编译为静态 ELF64。MVP 已覆盖：

- 值类型：`Int`、`Float`、`Bool`、`String`、`Unit`；`let`/`var`、遮蔽、赋值、复合赋值（`+= -= *= /= %= &= |= ^= <<= >>=` 及浮点 `+= -= *= /=`）。
- 表达式：整数/浮点/布尔/字符串字面量（含转义与 `\u{...}`）、变量、一元 `- ! ~ +`、算术/位运算/比较/逻辑短路、字符串 `+`/比较、`if/else` 与 `else if`、块表达式、函数调用（含递归、`return`）、数组字面量/索引读写。
- 语句与控制流：`while`、`for i in a..b` / `a..=b`（含 INT64_MAX 边界防溢出）、`loop`、`break`、`continue`、块、表达式语句。
- 内建：`print`/`println`（字面量格式串与 `{}`，支持 Int/Bool/String/Unit，`{{`/`}}` 转义；单参数直接格式化）、`format`（字面量格式串）、`str`（Int/Bool/String/Unit）、`int`（Int/Bool/Float/String，字符串与浮点带 H 语义的 panic 诊断）、`float`（Int/Float）、`abs`/`min`/`max`（Int/Float）、`sqrt`/`floor`/`ceil`、`len`、`filled_array`、`assert`（1/2 参数）、`panic`、`exit`。
- 函数：普通函数声明/调用/递归、0..N 参数（>6 个整数与 >8 个 Float 均经 16 字节栈槽传递，两个类别独立计数）、Float 参数/返回值、`Unit` 返回、`main() -> Int` 退出码。
- 数组：`Array<Int|Float|Bool|String>` 字面量、`filled_array`、索引读写（含负索引/越界的 `panic: array index out of bounds`）、`len`/`len()`/`is_empty()`、`push`（自动增长）；绑定/赋值/返回/元素存储时按 H 值语义克隆（`h_rt_arr_clone`），元素按 8 字节槽存放。
- 字符串方法：`len()`、`is_empty()`、`slice(start, end)`（钳制语义同 ARM64）。
- 诊断：不支持的构造抛出带源码位置的 `NativeUnsupported`，CLI 以 `x64 backend: ...` 输出并以非零码退出（不崩溃、不写出半成品二进制）；已覆盖 struct/enum/match、闭包/lambda、Map、泛型/常量、`for` over 数组/字符串、String 索引、数组比较、Float 格式化、动态格式串、FFI/`extern "C"`、`args()` 等负例。

阶段一已知限制（阶段二更新见 §9）：struct/enum/Option/Result/match 已在阶段二支持；闭包/函数值、泛型函数、trait、Map/Json、IO/时间/进程/网络/线程、FFI、`test` 模式，以及 Float `%`、`round`/`pow`/三角/对数/指数、`eprintln`、String 索引、`for` over 数组/字符串、嵌套数组、运行时 `args()` 仍未实现；`str`/`println` 不支持 Float/聚合格式化；数组仅支持 Int/Float/Bool/String 元素。`x86_64-linux` 的 `test` 模式报 `x64 backend: test mode not yet supported`。

验证（ARM64 主机交叉编译 + qemu-x86_64-static）：

- `python3 tests/x64/run_x64_tests.py`（阶段一）：56 项全部通过（27 个正向/panic 夹具 + 0 个不支持负例 + 15 项 CLI/ELF 检查；阶段二扩展为 75 项，阶段三 a 为 86 项，见 §9.5/§10.4）。正向夹具在 `PATH=/nonexistent CXX=/nonexistent` 下编译与运行，并校验 ELF64/EM_X86_64/ET_EXEC、无 PT_INTERP、恰好两个 PT_LOAD（R|X、R|W）、构造 `--target` 各别名、未知目标拒绝、`check --target`、x64 test 模式诊断、`run` 在交叉主机上缺 `HYDROGEN_QEMU` 的明确报错、设置 `HYDROGEN_QEMU` 时的执行，以及宿主默认目标。
- ARM64 回归（当前 main）：`python3 tests/run_tests.py` **320/320**；`python3 tests/native_diff.py --write-report` **198/198**；`./build/hydrogen fmt --check --quiet` 通过；`python3 tests/stability_smoke.py` **44/44**；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py` 通过（`src/x64.*` 未改动）。
- `panic_oom` 夹具在 x64 下稳定输出 `panic: out of memory` 并退出 101；ARM64 后端随后亦已修复同一极端输入（容量/分配溢出检查，`tests/run/oom_filled` 回归），两目标均不再段错误。
- 交叉验证局限：所有 x64 验证均在 ARM64 主机 + qemu-x86_64-static 上完成；x86-64 主机本地直接执行与默认目标路径已实现，但本环境无 x86-64 主机，尚未实机运行。

## 9. 阶段二实施状态：值聚合与模式匹配（0.5.0-dev）

> 本节记录阶段二的增量；`src/x64.*`（编码器/ELF 生成器）未改动，运行时固定标签集合不变，仅新增 4 条 panic 文案。§6/§8 中"struct/enum/Option/Result/match 暂不支持"的条目由本节更新。

### 9.1 值与内存布局（沿用 §2）

- `Struct`：堆指针，字段 `i` 位于 `[8*i]`，分配大小 `8 * 字段数`；`Enum`：堆指针，`[0]=variant index`，`[8+8*i]=payload 槽 i`，分配大小 `8 + 8 * max_payload_count`。`Option` 即内置枚举（`Some=0, None=1`），`Result` 即内置枚举（`Ok=0, Err=1`）；两者都占 2 个 8 字节槽。
- `Array` 布局不变。所有值在寄存器/栈槽中仍占 8 字节：Float 存 IEEE-754 位模式，聚合值以指针传递，但 H 值语义要求在所有"拥有值"的位置深拷贝（见 9.3）。嵌套 `Array`/`Struct`/`Enum`/`String` 字段均自然支持。
- 结构体/枚举分配统一走 `h_rt_alloc`（OOM、过大/溢出尺寸 panic `out of memory`）；数组构造/克隆走 `h_rt_arr_new`（容量上限与乘法溢出检查）；结构体字段数、枚举 payload 槽数在编译期做尺寸检查（异常大时报 `NativeUnsupported`）。

### 9.2 ABI 与新增代码生成辅助

- 运行时固定标签仍为 §4 所列；`src/x64_runtime.*` 仅新增四条 panic 文案数据：`non-exhaustive match`、`unwrap() called on None`、`unwrap() called on Err`、`unwrap_err() called on Ok`。原 `h_rt_arr_clone`（浅拷贝）保留为内部兼容辅助；代码生成器现在使用按具体类型发射的深克隆辅助以处理嵌套聚合。
- 代码生成器在用户函数之后按需发射两类辅助函数（标签命名空间 `h_clone_T<n>` / `h_eq_T<n>`，不与 `h_fn_*` / `h_rt_*` 冲突），遵循 §3 的 H 调用约定并保持 RBX/RBP/R12-R15 不变、调用前 RSP 16 字节对齐：
  - `h_clone_T<n>(RDI = value) -> RAX = deep copy`：Array 用 `h_rt_arr_new(len)` 重建并逐元素克隆；Struct 分配 `8*fields` 并逐字段复制/克隆；Enum 分配 `8+8*nslots`，复制 tag，并对**活动变体**的全部 payload 槽按位复制（原始类型/Float/String 指针）或递归克隆（Array/Struct/Enum）；原始类型不生成克隆辅助。
  - `h_eq_T<n>(RDI = a, RSI = b) -> RAX = 0/1`：支持 Int/Bool/String/Float/Unit/Struct/Enum/Array；Float 使用有序相等（NaN != NaN）；Enum 先比较 tag 再比较活动变体 payload；Struct/Array 递归比较（数组长度不同直接不等）。`!=` 在调用点对结果取反。

### 9.3 语言覆盖（阶段二）

- **结构体**：声明、字面量（字段顺序任意，按字面量书写顺序求值后写入声明槽位）、字段读取（含嵌套字段、数组元素字段、Float 字段）、字段简单赋值与复合赋值、字段整体赋值（深拷贝）、结构体相等/不等、空结构体、泛型数据结构体（如 `Box<Int>` / `Box<Box<Int>>`，无需泛型函数/方法）；结构体作为函数参数/返回值、数组元素、`filled_array` 元素与 `Array.push` 元素。
- **枚举 + Option/Result**：用户枚举 unit/单负载/多负载/嵌套负载构造（`E::V` 与 `E::V()`、`E::V(args)`）、泛型数据枚举、`Option::Some/None`、`Result::Ok/Err`；枚举相等（tag + 活动负载，含 Option/Result 及 Float NaN 语义）；构造器对聚合负载深拷贝；`?` 运算符（Option 的 None / Result 的 Err 提前返回，成功负载克隆，失败值克隆，可用于块、if/match 分支与循环内）；Option/Result 内建方法 `is_some`/`is_none`/`is_ok`/`is_err`/`unwrap`/`unwrap_err`/`unwrap_or`/`expect`（panic 文案与 ARM64 一致；`unwrap_or` 的默认参数急切求值，与 ARM64 相同）。
- **match**：Bool/Int（含负数字面量）/String 字面量模式、`_` 通配、标识符绑定（可遮蔽外层，绑定是 scrutinee 负载槽的只读视图，逃逸到 let/赋值/返回/实参/元素时按值深拷贝）、枚举变体模式及**嵌套**负载模式（如 `Wrap::W(Inner::Big(a, b))`、`Wrap::X(Option::Some(v))`）；按 arm 顺序求值并短路；表达式/块 arm；match 作为表达式支持 Int/Bool/String/Float/Struct/Enum/Array/Unit 结果；arm 中的 `return`/`break`/`continue` 正常工作；sema 穷尽性检查未覆盖的运行时兜底为 `panic: non-exhaustive match`。**guard 与 or-pattern（合并 match-guards 后支持）**：`pat if expr` 仅在模式匹配后求值，false 继续下一 arm（绑定在 arm 作用域内，不泄漏）；or-pattern `p1 | p2` 左到右短路，顶层及枚举参数内嵌套可用，暂禁变量绑定（与 ARM64 同一 sema 规则）；守卫不计入穷尽性；新增 `tests/x64/match_guards_or` 与 `match_guard_panic` 夹具（与 ARM64 输出一致）。仍未实现范围模式、结构体模式。
- **运算符/内建修正**：数组 `==`/`!=`（含嵌套数组、Float NaN 语义）现已支持；Float `min`/`max` 修正为 H 语义 `min(a,b) = a < b ? a : b`、`max(a,b) = a > b ? a : b`（使用有序比较选择，NaN 参与时选择第二个操作数；与 ARM64 golden `tests/native_probes/float_nan_compare` 一致）。`Array.push` 接收者从仅局部变量扩展为任意可变位置（局部变量、结构体字段、数组元素），增长后写回原位置。
- **值语义克隆位置**：`let`/`var` 绑定、赋值、函数实参、函数返回值（`return` 与尾表达式）、结构体字面量字段、枚举构造器负载、数组字面量元素、数组下标赋值、`Array.push` 元素、`filled_array` 每个元素、`Option`/`Result` 的 `unwrap`/`unwrap_err`/`unwrap_or`/`?` 成功负载；所有嵌套聚合递归深拷贝。String 不可变，按指针复制；Float/原始类型按位复制。

### 9.4 仍不支持（清晰 `NativeUnsupported`，诊断以 `x64 backend: ...` 输出且不写半成品二进制）

- 结构体/枚举/trait 的实例方法、静态方法（如 `p.sum()`、`Point::origin()`），以及结构体函数字段调用/闭包型方法（`Option.map`/`and_then`/`map_err`）；闭包/lambda/函数值整体仍不支持。
- 结构体/枚举/Option/Result 的格式化输出（`println("{}", p)`、`str(p)` 等）；Float 格式化、动态格式串同阶段一。
- 与阶段一相同的其余限制：Map/Json、IO/时间/进程/网络/线程、FFI/`extern "C"`、`test` 模式、泛型函数/泛型方法、const、字符串索引、`for` over 数组/字符串、`args()` 等。
- 本分支不支持的 match 扩展：范围模式、结构体模式（守卫与 or-pattern 已随 match-guards 合并支持）。

### 9.5 验证

- `make -j4`：成功，`-Wall -Wextra` 无警告。
- `python3 tests/x64/run_x64_tests.py`：**86 passed, 0 failed**（55 个正向/panic 夹具 + 0 个不支持负例 + 17 项 CLI/ELF 检查；原 56 项全部保留且通过；合并后新增 `match_guards_or`、`match_guard_panic`）。新增正向/panic 夹具：`structs`、`struct_clone`、`enums`、`match`、`option_result`、`try_op`、`array_compare`（原不支持负例改为正向）、`float_nan_compare`（NaN 比较与 `min`/`max` 回归，期望与 `tests/native_probes` golden 一致）、`cond_shortcircuit`、`cond_shortcircuit_panic`、`oom_filled`（拷贝自 ARM64 回归用例）、`panic_unwrap_none`、`panic_unwrap_err`、`panic_expect_none`、`panic_unwrap_err_on_ok`。不支持负例：移除已支持的 `struct`/`enum`/`array_compare`，新增 `struct_method`、`struct_static`、`struct_fn_field`、`struct_format`、`option_map`。
- 全量语言用例审计（`python3 tests/x64_corpus_audit.py`；`tests/run` + `tests/native` + `tests/native_probes` 共 137 个 `.hydro` 以 `--target=x86_64-linux` 构建并在 qemu 下运行）：**43 个编译成功，43/43 与 golden stdout/exit/stderr 一致**；94 个为清晰 `x64 backend:` NativeUnsupported（exit 1）；**0 崩溃/超时**。其中含 `tests/native_probes/option_result_flow`（`?`、`Option`/`Result` 方法、match）与 `float_nan_compare`。
- ARM64 回归（合并 match-guards + phase2 后）：`python3 tests/run_tests.py` **320 passed, 0 failed**；`python3 tests/native_diff.py --write-report` **198/198**；`python3 tests/stability_smoke.py` **44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py` 通过（`src/x64.*` 未改动）。
- ASan/UBSan：阶段二夹具在临时 sanitizer 编译器下 73/73 通过（无报告）；合并 guard/or-pattern 后最终 `tests/run_sanitizers.sh` 通过，含 x64 **86/86** 且无 ASan/UBSan 报告（见 docs/STABILITY.md）。
- 交叉验证局限同阶段一：所有 x64 运行验证均在 ARM64 主机 + `qemu-x86_64-static` 上完成，未在真实 x86-64 主机本地执行。

## 10. 阶段三 a 实施状态：迭代、字符串索引、`args()` 与动态格式化（0.5.0-dev）

> 本节记录阶段三 a 的增量；`src/x64.*`（编码器/ELF 生成器）与 ARM64 后端未改动。§9.4 中 `for` over 数组/字符串、String 索引、`args()`、动态格式串、`eprintln` 与部分 String 方法已由本节支持；其余不支持项不变。

### 10.1 运行时新增

- `_start` 在规范化 RSP 前从初始栈读取 `[RSP]=argc`、`RSP+8=argv` 存入全局 `h_argc`/`h_argv`。
- `src/x64_runtime.*` 新增固定标签（均遵守 §3 调用约定，保持 RBX/RBP/R12-R15，调用前 RSP 16 字节对齐）：
  - `h_rt_print_err_str(RDI=String)`：写 stderr（fd=2，经 `h_rt_write`）。
  - `h_rt_cstr_to_str(RDI=NUL 结尾字节)`：新 String（尾调用 `h_rt_str_from_buf`）。
  - `h_rt_build_args()`：由 `h_argc`/`h_argv` 构造 `Array<String>`（含 `argv[0]`）。
  - `h_rt_format_args(RDI=fmt String, RSI=Array<String>)`：运行期 `{}`/`{{`/`}}` 解析器；与 ARM64 相同的 "not enough arguments for format string" / "too many arguments for format string" / "invalid format string: unmatched '{'" / "invalid format string: unmatched '}'" panic。
  - `h_rt_str_trim`、`h_rt_str_to_upper`/`h_rt_str_to_lower`（ASCII 大小写）、`h_rt_str_contains`/`h_rt_str_starts_with`/`h_rt_str_ends_with`。
- 新增数据文案：`string index out of bounds` 及上述 4 条格式串 panic 文案。

### 10.2 语言覆盖（阶段三 a）

- **`for x in arr`**：数组表达式只求值一次；每次迭代从数组头重读长度（sema 已禁止修改被迭代根变量）并读取 8 字节元素槽（Float 原始位模式 / 聚合指针），支持空数组、`break`/`continue`、嵌套循环、循环变量遮蔽、元素为 String/Struct/Enum/Option/Array/Float 的数组；元素变量为只读视图，x64 在 `let`/赋值/实参/返回/结构体字段/数组元素等所有拥有值位置深克隆，保持 H 值语义（如 `var copy = row; copy.push(9)` 不影响被迭代数组元素）。**`for c in str`**：表达式只求值一次并在循环开始时快照长度；每次迭代分配 9 字节（8 字节长度头 + 1 字节）并产出长度为 1 的 String（UTF-8 字节语义）。range `for i in a..b`/`a..=b` 路径未改动。sema 的“不可在迭代期间修改被迭代根变量”诊断保持不变（`tests/native_probes/compile_fail/for_iter_modify_root.hydro` 两目标同样拒绝）。
- **String 索引 `s[i]`**：按字节索引，返回新分配的 1 字节 String；`i < 0` 或 `i >= len` 运行期 `panic: string index out of bounds`（exit 101，与 ARM64 相同）；对 String 索引赋值仍由 sema 拒绝。
- **`args()`**：返回 `Array<String>`，内容为 `argv[0..argc-1]`（`argv[0]` 为被执行的程序路径/名称）。支持无参数（len=1）、多个参数（含空串与含空格参数），以及 `hydrogen run ... -- a b` 经 qemu/本机转发参数。
- **动态格式串与 `eprintln`**：`print`/`println`/`eprintln`/`format` 的首参数为任意 String 表达式（非字面量）且参数 >=2 时，先求值格式串，再从左到右求值并转换每个参数（Int/Bool/String/Unit），构造 `Array<String>` 后调用 `h_rt_format_args`；与 ARM64 一致的 `{{`/`}}` 转义、`{}` 替换、参数数量不匹配及未配对花括号 panic。单参数 `print`/`println`/`eprintln` 直接输出值本身（即使该 String 含花括号，不解析占位符）；`format(fmt)` 单参数直接返回该 String；`eprintln` 始终追加换行并写 fd 2；零参数 `println()`/`eprintln()` 只写换行。字面量格式路径保持原有编译期校验与求值顺序。Float 与聚合类型格式化（含作为动态格式参数）仍报清晰 `NativeUnsupported`。
- **String 核心方法**：新增 `trim()`（ASCII 0x20/0x09–0x0D 两端裁剪）、`contains(sub)`（字节子串，空子串为 true）、`starts_with`/`ends_with`、`to_upper()`/`to_lower()`（ASCII）；输出与 ARM64 逐字节一致。仍不支持：`split`/`chars`/`replace`/`repeat`/`parse_int`/`parse_float`（清晰 `String method '...' is not supported by the x64 backend yet`）。

### 10.3 仍不支持（清晰 `NativeUnsupported`，`x64 backend: ...` 且不写半成品二进制）

- 与阶段二相同：结构体/枚举/trait 方法、静态方法、结构体函数字段、闭包/函数值、`Option.map`/`and_then`/`map_err`、Map/Json、IO/时间/进程/网络/线程、FFI/`extern "C"`、`test` 模式、泛型函数/方法、const、Float 格式化、聚合格式化、范围模式、结构体模式。
- 本阶段新增路径的限制：上述未实现的 String 方法；Float 与聚合类型的动态格式参数仍为编译期清晰 `NativeUnsupported`；非数组/字符串可迭代对象由 sema 拒绝。

### 10.4 验证

- `make -j4`：成功，`-Wall -Wextra` 无警告。
- `python3 tests/x64/run_x64_tests.py`：**86 passed, 0 failed**（55 个正向/panic 夹具 + 0 个不支持负例 + 17 项 CLI/ELF 检查）。新增正向/panic 夹具：`for_loops`、`string_index`、`dynamic_format`、`eprintln`、`args`、`panic_string_oob`、`panic_string_oob_neg`、`panic_fmt_not_enough`、`panic_fmt_too_many`、`panic_fmt_unmatched_open`、`panic_fmt_unmatched_close`（期望输出/退出码/stderr 均由 ARM64 `./build/hydrogen run` 生成并核对）；移除已支持的负例 `for_array`/`string_index`/`args`/`dynamic_format`/`trim`，新增负例 `string_split`、`dynamic_format_float`、`dynamic_format_struct`。CLI 新增 `cli/args-with-arguments`（经 qemu/本机传入 `alpha`、`beta gamma`、空串 3 个参数）与 `cli/run-with-program-args`（`run --target=x86_64-linux -- alpha "beta gamma"`，交叉主机经 `$HYDROGEN_QEMU`）。另对 32 组动态格式边界输入及 String 方法边界输入做了与 ARM64 的逐字节差分，全部一致。
- 全量语言用例审计（`python3 tests/x64_corpus_audit.py`；当前 137 个 `.hydro`）：**43 个编译成功，43/43 与 golden stdout/exit/stderr 一致**；94 个为清晰 `x64 backend:` NativeUnsupported（exit 1）；**0 崩溃/超时**。其中阶段二基线为 135 用例 / 34 金标一致 / 101 不支持；阶段三 a 解锁 7 个用例并新增 2 个 ARM64 大帧回归夹具（x64 均与 golden 一致）。
- ARM64 回归：`python3 tests/run_tests.py` **320 passed, 0 failed**；`python3 tests/native_diff.py --write-report` **198/198**；`python3 tests/stability_smoke.py` **44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py` 通过。合并后修复 ARM64 `ldLocal` 长偏移覆盖 X16 的误编译（新增 `tests/run/long_slot_ops`、`large_frame_repro`；x64 输出与 ARM64/golden 一致）。
- ASan/UBSan：`bash tests/run_sanitizers.sh` 通过（sanitizer 编译器下 x64 86/86，无 ASan/UBSan 报告）。
- 交叉验证局限同阶段一/二：所有 x64 运行验证均在 ARM64 主机 + `qemu-x86_64-static` 上完成；x86-64 主机本地执行路径已实现，但本环境无 x86-64 主机，未实机运行。

## 11. 阶段三 b 实施状态：Float 数学/格式化、聚合格式化、String/Array 方法与 `const`（0.5.0-dev）

> 本节记录阶段三 b 的增量；`src/x64.*`（编码器/ELF 生成器）与 ARM64 后端未改动。§10.3 中“Float 格式化、聚合格式化、String `split`/`chars`/`replace`/`repeat`/`parse_int`/`parse_float`、Array 非闭包方法、`const`”已由本节支持，§10.3 其余限制保持不变。

### 11.1 运行时与数学（与 ARM64 逐位一致）

- `src/x64_runtime.*` 新增标签（均遵守 §3 调用约定，保持 RBX/RBP/R12-R15 与 RSP，调用前 RSP 16 字节对齐）：
  - `h_rt_float_to_str(RDI=double bits) -> String`：与 ARM64 运行时一致的 15 位有效数字 `%g` 风格格式化（固定/科学计数阈值、去尾零、`0`/`-0`/`inf`/`-inf`/`nan`）。
  - `h_rt_fmod(RDI=a bits, RSI=b bits) -> bits`：精确 IEEE-754 fmod（二进制定点长除），服务 Float `%`。
  - `h_rt_sin`/`h_rt_cos`/`h_rt_tan`/`h_rt_log`/`h_rt_exp`/`h_rt_pow`：ARM64 参考算法（`src/native_rt_math.cpp`）的逐步骤移植。sin/cos/tan 使用 Cody-Waite（三分量 pi/2，FMA 约减）+ 修正循环，`|x| >= 2^52` 切换到 Payne-Hanek（只读 1344-bit 2/pi 表、32-bit limb 乘法、62-bit 小数窗口），随后同一组 19/18 阶 Taylor 多项式与象限对称；log 归一化 m∈[sqrt(1/2),sqrt(2))，u=(m-1)/(m+1) 的 11 项 atanh 级数 + 两段 ln2；exp 用两段 ln2 约减 + 14 阶多项式 + `2^k` 及次正规/上溢两段缩放；pow 完整实现 ARM64 的特殊值、静默/信号 NaN 传播、整数指数二进制幂、负指数溢出回退与 `exp(y*ln x)` 一般路径。
  - x86-64 基线无 FMA3，因此模块内发射软件 IEEE-754 FMA 辅助 `x64_fma(a,b,c)` / `x64_fmsub(a,b,c)`：106-bit 精确乘积 + 192-bit 对齐累加器 + sticky 位，单次 round-to-nearest-even（含次正规、溢出、符号零、NaN/Inf、tie-to-even）。ARM64 源码中的每个 `fmadd`/`fmsub` 在 x64 端都有唯一对应的 `x64_fma`/`x64_fmsub` 调用，故结果**逐位**一致（不是 1-2 ulp 近似）。辅助函数只用基准 SSE2/整数指令并保持被调用者保存寄存器，不破坏 XMM 值。
  - 其余：`h_rt_option_some`/`h_rt_option_none`（Option 构造）、`h_rt_str_split`/`chars`/`replace`/`repeat`/`parse_int_opt`/`parse_float`、`h_rt_arr_sort`（Int/Float/String 元素按比较辅助原地排序）；`Array` 的 contains/first/last/pop/clear/reverse/slice/insert/remove/join 由 codegen 组合既有运行时与比较/克隆辅助实现。
  - 新增 panic 文案：`insert index out of bounds`、`remove index out of bounds`、`repeat count must be non-negative`；`int()`/`float()` 转换的 `invalid Int string: "..."` / `invalid Float string: "..."` 与边界 panic 沿用既有标签。

### 11.2 语言覆盖（阶段三 b）

- **Float 格式化与数学**：`{}`/`str`/`format`/动态格式串/`eprintln` 均可打印 Float（包括 `0`/`-0`/`inf`/`nan`/极大极小子正规量级）；`int`/`float`/`to_int`/`to_float`；Float `%`（fmod）、`round`/`sqrt`/`floor`/`ceil`/`abs`/`min`/`max` 与 `sin`/`cos`/`tan`/`log`/`exp`/`pow`。大角度三角与 pow 精度与 ARM64 逐位一致（如 `sin(1e10)`、`pow(0.5, 0.3)`、`pow(10, 308)`/`pow(10, -309)`）。`min`/`max` 保持 H 的 NaN 选择语义（`a < b ? a : b` / `a > b ? a : b`）。
- **聚合格式化**：Struct（`Point { x: 1, y: 2.5 }`）、Enum（`Circle(1.5)`、`Rect(2, 3)`、unit 变体 `Dot`）、Option/Result（嵌套 `Some(Some(3))`/`Some(None)`/`Ok(Err(inner))`）、Array（`[1, 2, 3]`，元素递归、嵌套数组、含字符串不加引号）、Unit（`()`）在 `print`/`println`/`eprintln`/`format`/`str`、字面量与动态格式串中的输出；`str(aggregate)` 与 ARM64 逐字节一致。
- **String 方法**：`split`（空分隔符按 UTF-8 字节拆分、多字节分隔符、重叠/连续/首尾分隔符、空串）、`chars`（逐字节单字节 String）、`replace`（空 `from` 返回原串、重叠匹配从左到右）、`repeat`（0 → 空串，n<0 panic）、`parse_int`（整串必须消耗：拒绝前导/尾随空白、符号后无数字、尾随字符、空串、hex/下划线；接受 `+`/`-`、前导零；INT64_MIN/MAX 边界；溢出或非法返回 `None`）、`parse_float`（整串必须消耗：十进制/小数/指数、`inf`/`infinity`/`nan` 大小写不敏感、hex float `0x1.8p1`；溢出/非零下溢/非法返回 `None`；`-0.0` 保留符号）；以及既有 `trim`/`contains`/`starts_with`/`ends_with`/`to_upper`/`to_lower`/`slice`/索引。
- **Array 非闭包方法**（`Int`/`Float`/`String`/`Bool` 元素）：`len`/`is_empty`/`push`/`contains`（用按具体类型的相等辅助，含 NaN 语义与聚合元素）/`first`/`last`/`pop`（返回 `Option<T>`）/`clear`/`reverse`/`slice`（负起点/终点钳制到 0、end 钳制到 len、start>end 得空数组）/`insert`/`remove`（越界或负索引以 `insert/remove index out of bounds` panic，exit 101）/`sort`（仅 Int/Float/String，升序，比较辅助处理 Float 的 -0.0/0.0 与 NaN）/`join`（仅 `Array<String>`，空/多字符分隔符、空数组得空串）。数组赋值/传参/返回/嵌套元素仍保持值语义深克隆；`Array<Array<T>>` 打印/相等正常。
- **`const`**：模块级常量按需惰性初始化且仅求值一次（读取时若全局 cell 为空则求值一次并写入 8 字节 cell）；支持跨常量前向引用、调用函数初始化、`Float`/`String`/`Struct`/`Array`/`Enum` 值；读取常量后在使用位置按值语义克隆（与 ARM64 一致，首用前不产生初始化副作用）。
- **参数求值与打印语义**：字面量格式的 `print`/`println`/`eprintln`/`format` 先从左到右求值全部参数到原始槽，再按格式串转换与输出，因此 `println("{} {}", a, a.pop())` 等数组别名场景与 ARM64 一致；动态格式串、单参数打印与 `str()` 维持 ARM64 的立即求值/转换顺序。`Array.first`/`last`/`pop` 对 Float 数组返回正确位模式（修复 WIP 中误读 XMM0 残留值的问题）。

### 11.3 仍不支持（清晰 `x64 backend: ...`，exit 1 且不写半成品二进制）

- 闭包/lambda/函数值整体（含 `Option.map`/`and_then`/`map_err`、结构体函数字段、高阶 `Array.map`/`filter`/`reduce`/自定义比较器）。
- 泛型函数/泛型方法与 trait/impl 实例方法、trait 默认方法、静态方法（含枚举静态方法）；`Option`/`Result` 的 `map` 等闭包方法。
- `Map`/`Json`、IO/文件/时间/进程/网络/TCP/线程/Channel、FFI/`extern "C"`、`test` 模式。
- match 范围模式与结构体模式（守卫/or-pattern 已支持）；其余同 §10.3。
- 运行时仍为单线程主线程模型；堆为 bump allocator（不回收/无 GC）。交叉验证仍限于 ARM64 主机 + `qemu-x86_64-static`（本环境无真实 x86-64 主机）。

### 11.4 验证

- `make -j4`：成功，`-Wall -Wextra` 无警告。
- `python3 tests/x64/run_x64_tests.py`：**102 passed, 0 failed**（72 个正向/panic 夹具 + 13 个不支持负例 + 17 项 CLI/ELF 检查）。阶段三 b 将 6 个原不支持负例转为正向：`const`、`float_format`、`dynamic_format_float`、`struct_format`、`dynamic_format_struct`、`string_split`（期望由 ARM64 后端生成并逐字节核对）；新增正向夹具 `float_math`（大角度三角 `sin/cos/tan(1e10)`、`pow(0.5, 0.3)`、log/exp/pow/round/sqrt/floor/ceil/fmod/NaN 边界）、`float_format_edges`、`aggregate_format`、`string_methods`、`array_methods`、`const_lazy`；新增 panic 夹具 `panic_array_insert`、`panic_array_insert_neg`、`panic_array_remove`、`panic_array_remove_neg`、`panic_string_repeat`（`.exit=101`、panic 文案均取自 ARM64）；新增不支持负例 `array_map`、`array_filter`、`trait_method`、`json_value`、`thread_handle`，保留 `closure`/`extern`/`generic`/`map`/`option_map`/`struct_fn_field`/`struct_method`/`struct_static`。
- 数学位级差分：`tests/tools/x64_math_test.cpp` 将同一批 `[op,a,b,c]` 用例分别编译成 x64 ELF 与 ARM64 ELF 并比较原始 64 位结果（sin/cos/tan/log/exp/pow 对 ARM64；软件 FMA 对宿主 `std::fma`）：默认 **10,873 例 0 不一致**；另跑 3 组随机种子 × `--count 500` 共 **36,877 例 0 不一致**，4 组随机种子 × `--count 1000` 共 **63,438 例 0 不一致**（合计 111,188 例；每组 FMA 覆盖 8,000 组边界三元组加随机三元组）。独立 C++ 原型另对软件 FMA 做 603,375 组随机/特殊值（含次正规、抵消、tie、NaN/Inf、溢出）与 `std::fma` 位级对比，0 不一致。另以临时差分 H 程序核对 199 个 Float 格式化值与 432 行随机 String/Array 方法输出，x64 与 ARM64 逐字节一致。
- 全量语言用例审计（`python3 tests/x64_corpus_audit.py`，137 个 `.hydro`：`tests/run` + `tests/native_probes` + `tests/native`）：**65 个编译成功且 65/65 与 golden stdout/exit/stderr 一致**；72 个为清晰 `x64 backend:` NativeUnsupported（exit 1）；**0 崩溃/超时**（阶段三 a 为 43/94，阶段三 b 解锁 22 个用例）。
- ARM64 回归：`python3 tests/run_tests.py` **320 passed, 0 failed**；`python3 tests/native_diff.py --write-report` **198/198**；`python3 tests/stability_smoke.py` **44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py` 通过（`src/x64.*` 未改动）。
- ASan/UBSan：`bash tests/run_sanitizers.sh`（sanitizer 编译器下前端扫描、native 与 x64 全部夹具）通过，x64 **102/102**、无 ASan/UBSan 报告。
- 交叉验证局限同前：所有 x64 运行验证均在 ARM64 主机 + `qemu-x86_64-static` 上完成，未在真实 x86-64 主机本地执行。

## 12. 阶段三 c 实施状态：闭包/函数值与高阶方法（0.5.0-dev）

> 本节记录阶段三 c 的增量；`src/x64.*`、`src/x64_runtime.*`（**未新增任何运行时标签**）、ARM64 后端与解析/语义分析未改动。§11.3 中“闭包/lambda/函数值整体（含 `Option.map`/`and_then`/`map_err`、结构体函数字段、高阶 `Array.map`/`filter`/`reduce`/`any`/`all`/`find`）”已由本节支持，§11.3 其余限制保持不变。

### 12.1 闭包/函数值表示与 ABI

- **表示**：`fn (…)-> T` 类型的值是一个堆块指针（`h_rt_alloc` 分配，16 字节对齐，不回收）：`[0]=fn_ptr`，`[8+8*i]=capture_i`。命名函数作为值时为 8 字节块 `[fn_ptr]`（无捕获）。捕获为**按值只读**：创建闭包时把每个捕获写入环境块，聚合捕获（Array/Struct/Enum）递归深克隆；Int/Bool/Float/String/函数值按位或指针复制。环境创建后不可变（sema 禁止修改被捕获变量，x64 对写入也给出清晰诊断），因此函数值在绑定/赋值/传参/返回/字段/数组/枚举负载中只复制指针，不做深克隆。
- **间接调用 ABI**（延续 §3）：
  - 被调用闭包指针装入 `R11`；代码地址 `RAX = [R11]`；**隐藏环境参数 `R10 = closure + 8`**（首个捕获槽地址；无捕获时指向块尾，不被读取）；`call rax`（`FF /2`）。
  - 用户参数完全沿用 §3：调用者从左到右求值，把第 i 个（共 n 个）存入 `[RSP + 16*(n-1-i)]`；前 6 个非 Float 参数装 `RDI/RSI/RDX/RCX/R8/R9`，前 8 个 Float 参数装 `XMM0..XMM7`，超出部分留在栈槽由被调用者从 `[rbp + 16 + 16*(n-1-i)]` 读取；`call` 前 `RSP % 16 == 0`；返回值整数/指针在 `RAX`、Float 在 `XMM0`。
  - 闭包入口序言同普通函数（`push rbp; mov rbp, rsp; sub rsp, frame`），随后把 `R10` 存入隐藏帧槽；读取捕获 `i` 为 `[env + 8*i]`（Float 位模式装入 `XMM0`）。生成代码保持 `RBX/RBP/R12-R15` 不变；`RAX/RCX/RDX/RSI/RDI/R8-R11` 为调用者保存。
- **求值与值语义**：闭包表达式先于实参求值，实参从左到右；聚合实参在闭包调用边界深克隆（比 ARM64 的只读视图更保守，语义等价）；lambda 体返回值按值深克隆（与命名函数一致）；聚合捕获在创建时深克隆，之后外部修改不影响闭包。`Option`/`Result` 高阶方法的负载传播/克隆规则与 ARM64 一致（`Result.map` 的 Err 负载、`map_err` 的 Ok 负载克隆；`Option.map` 的 None 不产生负载；`and_then` 透传闭包返回的 Option）。
- **发射方式**：闭包创建代码内联发射（分配环境块、写 `fn_ptr`、克隆捕获）；lambda 体通过延迟队列在全部用户函数之后发射（标签 `lambdaN`），嵌套 lambda 追加到队列；每个 lambda 独立帧、独立返回标签（支持 `return`、`?` 与 lambda 内的循环/`break`/`continue`）。

### 12.2 语言覆盖（阶段三 c）

- **Lambda/闭包**：`|x| expr`、`|x: T| -> T { … }`、块体/表达式体、零参、多参（含 >6 整数与 >8 Float 栈槽参数）、显式参数/返回类型、立即调用、嵌套 lambda、闭包返回闭包、闭包捕获并调用外层捕获/参数（三层及以上）；按值捕获 Int/Float/Bool/String/Unit/Struct/Enum/Option/Result/Array/函数值及任意嵌套聚合；`for`/`while` 循环内创建的闭包捕获每次迭代的当前值；`return`/`break`/`continue`/`?` 在闭包体内可用；Unit 返回闭包。`fn` 类型被接受为值类型（含嵌套在高阶/泛型数据结构中的函数类型，前提是不涉及泛型函数/trait/Map）。
- **函数值**：命名函数作为值（绑定、`filled_array`、数组元素、结构体字段、枚举负载、`Option`/`Result` 负载、`map`/`reduce`/`if`/`match` 结果、`const` 初始化、作为实参/返回值）；函数类型局部变量与重新赋值；函数类型参数/返回值；函数类型结构体字段及 `h.f(args)` 调用（含嵌套字段、数组元素字段、结构体复制后共享闭包指针）；`Option<fn>` / `Result<fn, E>` / `Array<fn>` 的创建、匹配绑定调用、切片/反转/first/last/pop/insert/remove；函数值嵌套在可打印聚合（数组/结构体/枚举）中输出 `<unprintable>`（与 ARM64 一致）；直接打印/格式化函数值、函数值相等/排序由 sema 拒绝。
- **高阶方法**：
  - `Array.map/filter/reduce/any/all/find`：接收者只求值一次并快照长度（同 ARM64），闭包只求值一次；空数组（map/filter → 空数组，reduce → 初值，any=false，all=true，find=None）；Int/Float/Bool/String/Struct/Enum/Array 元素与结果；嵌套高阶调用；`map` 产生函数值/Unit；`any`/`all` 短路（结果决定后不再调用闭包）；`filter`/`find` 保留元素按值克隆，`reduce` 初值按值拥有，`find` 返回 `Option<T>`（Some 负载克隆）。
  - `Option.map/and_then`、`Result.map/map_err`：命名函数值或闭包；Float/聚合/函数值/Unit 结果；闭包内 `?`；None/Err 分支与克隆规则同上。
- **诊断**：泛型函数值、`extern "C"` 函数值、实例/静态/trait 方法与结构体方法（含携带闭包参数的 `method_closure`）、`Map`/`Json`、`Channel`/`JoinHandle`、FFI、`test` 模式等仍为清晰 `x64 backend: …` NativeUnsupported。

### 12.3 仍不支持

- 泛型函数/泛型方法/trait 与实例方法/静态方法（含 trait 默认方法）、`Map`/`Json`、IO/文件/时间/进程/网络/TCP/线程/Channel、FFI/`extern "C"`、`test` 模式；match 范围模式与结构体模式（守卫/or-pattern 已支持）；其余同 §11.3。其余含闭包的语料（`functions`、`closures_loops`、`map_fn`、`collections`、`more`、`readme_sample`、泛型/线程/Channel 用例等）均因上述非闭包原因保持清晰 NativeUnsupported。
- 交叉验证局限同前：全部 x64 验证在 ARM64 主机 + `qemu-x86_64-static` 下完成，未在真实 x86-64 主机本地执行。

### 12.4 验证

- `make -j4`：成功，`-Wall -Wextra` 无警告。
- `python3 tests/x64/run_x64_tests.py`：**110 passed, 0 failed**（84 个正向/panic 夹具 + 9 个不支持负例 + 17 项 CLI/ELF 检查）。阶段三 c 将 5 个原不支持负例转为正向：`closure`、`array_map`、`array_filter`、`option_map`、`struct_fn_field`（期望输出由 ARM64 `./build/hydrogen run` 生成并逐字节核对）；新增正向夹具 `closures`、`function_values`、`hof_array`、`hof_option_result`；新增 panic 夹具 `panic_closure_unwrap`、`panic_closure_panic`、`panic_fn_field_unwrap`（`.exit=101`、panic 文案与 ARM64 一致）；新增不支持负例 `method_closure`（携带闭包参数的方法仍不支持）；保留 `extern`/`generic`/`json_value`/`map`/`struct_method`/`struct_static`/`thread_handle`/`trait_method`。
- 全量语言用例审计（`python3 tests/x64_corpus_audit.py`，137 个 `.hydro`）：**73 个编译成功且 73/73 与 golden stdout/exit/stderr 一致**；64 个为清晰 `x64 backend:` NativeUnsupported（exit 1）；**0 崩溃/超时**（阶段三 b 为 65/72；阶段三 c 解锁 8 个用例：`tests/run/const_lambda`、`higher_order_values`、`reduce_fn`、`errors`、`match_neg`、`bool_array`，以及 `tests/native_probes/array_methods_hof`、`closure_capture_value`）。
- ARM64 回归：`python3 tests/run_tests.py` **320 passed, 0 failed**；`python3 tests/native_diff.py --write-report` **198/198**（报告仅时间戳/哈希/耗时变化，已恢复以免无意义 churn）；`python3 tests/stability_smoke.py` **44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py` 通过（`src/x64.*` 未改动）；`python3 tests/x64_large_frame_diff.py` **cases=20 failures=0**。
- 语义差分：除夹具外，另对闭包/高阶语义的多组临时程序（多重/嵌套捕获、捕获函数值与聚合、循环内闭包、10 参数闭包、20 捕获、结构体函数字段、`Option`/`Result` 高阶方法、`?`/`return`/`break`/`continue` 于闭包内、panic 路径、`Array<Never>` 空数组高阶调用等）分别用 ARM64 `./build/hydrogen run` 与 x64+qemu 运行并逐字节比对，输出一致。（注：ARM64 后端自身在未标注类型的 `a.map(|x| panic(...))` 上存在独立的汇编器符号错误；x64 在该输入下正常产生 runtime panic 101，本分支未改 ARM64。）
- ASan/UBSan：`bash tests/run_sanitizers.sh` 通过（sanitizer 编译器下前端扫描、native 后端构建扫描、native 程序管线扫描与 x64 全部夹具），x64 **110/110**，无 ASan/UBSan 报告。

## 13. 阶段三 d 实施状态：泛型、trait 与实例/静态方法（0.5.0-dev）

> 本节记录阶段三 d 的增量。**只改动 `src/x64_codegen.cpp`**；`src/x64.*`（编码器/ELF 生成器）、`src/x64_runtime.*`（未新增任何运行时标签）、ARM64 后端（`src/native_*`）与解析/语义分析均未改动。§12.3 中“泛型函数/泛型方法/trait 与实例方法/静态方法（含 trait 默认方法）”已由本节支持，§12.3 其余限制保持不变。

### 13.1 单态化、类型替换与延迟发射

- **类型替换**：`concrete(t)` 现在与 ARM64 的 `concrete()` 一样，在 `pruneType` 之前先按当前函数/方法的类型参数替换表 `subst_`（键为 `typeParamKey(owner_id, index)`，owner_id 区分函数、impl 与 trait）做 `substituteType`。由于 x64 代码生成的所有布局/类型查询都经 `concrete()`，泛型函数/方法体内局部变量、实参、返回类型、字段/枚举载荷、match/模式绑定、`?` 负载、闭包参数/返回类型、`Array<T>`/`Option<T>`/`Result<T,E>` 等都会解析为具体类型。无法解析的 `TypeParam` 不再静默生成错误代码，而是产生清晰的 `x64 backend: ... type parameter '...' was not resolved ...`。
- **函数单态化**：`ensureFunction(fn, typeArgs)` 以 `fn 名 + 各具体类型实参的结构键（typeKey）` 去重，为每个具体类型实参组合分配唯一标签（非泛型函数保持 `h_fn_<name>` / `h_main`；泛型实例为 `.x64gfn_<n>_<name>`，前导 `.` 保证不会与任何用户函数 `h_fn_*` 标签冲突）。非泛型顶层函数仍按旧行为在入口处全部发射（保留对不可达函数中不支持构造的诊断）；泛型函数只在被调用/作为值/在 `const` 初始化中实际引用时按需实例化。
- **方法单态化**：`ensureMethod(impl, methodIdx, typeArgs)` 对 `(impl 下标, 方法下标, impl 类型实参 + 方法类型实参)` 去重；`typeArgs` 顺序与 sema 写入的 `ref_type_args` / `method_type_args` 一致（impl 类型参数在前，方法级类型参数在后，统一使用 impl 的 owner_id 索引）。标签为 `.x64m_<n>_<impl>_<method>`。
- **统一工作队列**：函数、方法与 lambda 体都进入 FIFO 工作队列，循环排空直到没有新任务；因此“泛型函数调用泛型函数”“相互递归的泛型函数”“泛型函数内创建 lambda”“lambda 内再调用泛型函数/方法”“方法体内引用另一个泛型实例”等链式实例化都会被完整发射。每个 lambda 任务记录创建处外围函数/方法的 `subst_` 快照，lambda 体发射时恢复该替换表，保证泛型函数/方法内部的 lambda 以及 trait 默认方法里的 lambda 使用正确的具体类型。
- **限制（与 ARM64 对齐，均为清晰 `x64 backend:` 诊断、exit 1、不写半成品二进制）**：类型实参嵌套深度上限 32（`generic function/method instantiation type is nested too deeply (limit 32); recursive polymorphic recursion is not supported`）；工作队列任务上限 8192（`too many generic/helper instantiations (limit 8192); ...`）。多态递归（如 `fn f<T>(x: T) { f([x]) }`）在任一后端都以该诊断拒绝，不会挂起或耗尽内存。类型实参本身超出 x64 值类型范围（如 `Map`、`Channel`、`Json`、`JoinHandle`）时，在单态化入口以该类型清晰的 `... are not supported by the x64 backend yet` 拒绝。

### 13.2 语言覆盖（阶段三 d）

- **泛型函数**：类型参数与推断后的显式 `ref_type_args`；同一泛型函数以 Int/Float/Bool/String/Unit/Struct/Enum/Array/函数类型实例化；泛型函数调用泛型函数（含方法内、闭包内）、递归与相互递归泛型函数、同类型参数缓存去重；嵌套实例化（`Array<T>` 形参、`Array<Array<T>>`、泛型函数返回 `Array<T>`/`Option<T>`/`Result<T, String>`/`Box<T>`/`Pair<A,B>`）；泛型函数内的 `?`、`match`（含守卫/or-pattern）、`if let`/`while let`、`for` 循环（数组元素类型为 `T`）、`return`；泛型函数内创建并调用 lambda、返回闭包（含捕获 `T`、泛型聚合、循环变量）、闭包内 `?`；泛型函数作为值（函数类型上下文中的 `let f: fn(Int) -> Int = id;`、数组/结构体字段、实参/返回值）、泛型实参为函数类型；`const` 初始化中调用泛型函数/方法（惰性求值逻辑不变）；泛型函数内调用 Array/Option/Result 高阶方法与用户方法/trait 方法；泛型函数调用静态方法并依赖期望返回类型推断。
- **泛型 struct/enum**：`impl <T> Box<T>` / `impl <A, B>` 的实例方法与关联函数（静态方法）、方法级类型参数（含 `U: Trait` 约束及在方法体内调用 `u.method()`）、泛型枚举的实例/静态方法与构造器、泛型枚举 trait impl、嵌套泛型（`Box<Box<T>>`、`Pair<Box<A>, Array<B>>`）、方法返回/接收 `Self` 或泛型聚合、递归方法与泛型递归方法。
- **实例方法与静态方法**：struct/enum 的 `impl` 实例方法（`self` 为第 0 个参数）与关联函数（含 `Type::foo(...)`、枚举静态方法、同一类型多个 `impl` 块、泛型 impl 的静态方法按期望类型推断）；`self` 按值语义处理——调用方在方法调用边界克隆聚合接收者，实参同样在边界克隆，方法体按普通函数读取 `self` 局部；接收者先求值，随后实参从左到右求值；接收者位于 RDI（若为 Float 则 XMM）且与显式实参一起按统一 x64 ABI 暂存（超过 6 个整数/8 个 Float 的实参走 16 字节栈槽），已在 `>6` 整数参数与 `>8` Float 参数（含 trait impl for Float 的 `self`）场景验证。
- **trait 与静态分派**：`impl Trait for Type`（struct/enum/Int/Float/Bool/String）；具体类型上的 trait 方法直接调用；泛型函数中 `fn f<T: Trait>(x: T) { x.method() }` 按 `T` 的实际具体类型静态解析到对应 impl；trait 默认方法（未覆盖时由 sema 注入 impl，覆盖时使用覆盖版本）、默认方法调用其它默认/覆盖方法、默认方法接收/返回 `Self`、默认方法带闭包参数与内部 lambda/闭包（含捕获 `self`）、`var`/`if`/`match` 等完整语句；泛型 trait impl（`impl <T: Bound> Trait for Box<T>`，含类型参数约束链与嵌套 `Wrapper<Wrapper<...>>`）；同一类型实现多个同名方法 trait 时，通过泛型 bound 的 trait 名选择正确实现；具体接收者上 inherent 方法优先于 trait 方法（sema 语义），泛型 bound 下按 bound 的 trait 分派；trait 默认方法与泛型函数/方法互相调用；trait 方法参数/返回值含泛型聚合与函数值；`str`/`format` 在泛型类型为函数值时输出 `<unprintable>`（与 ARM64 一致；对静态已知函数类型直接 `str`/打印仍由 sema 拒绝）。**trait 中的泛型方法**仍由 sema 拒绝（`generic methods are not supported in trait impls yet`）；若内部路径遇到 `method_type_params` 非空也会给出清晰 `x64 backend: generic trait methods are not supported ...`。
- **trait impl 解析**：`resolveTraitImpl` 按与 ARM64 相同的匹配规则（Struct/Enum 指针身份 + 类型实参递归匹配、Array/Map/Function 递归、impl 类型参数绑定与重复绑定一致性）从 `sem_.trait_impls` 找到实现并绑定 impl 类型实参；trait 方法标签与 impl 实例方法共用 `ensureMethod`。
- **运行时**：未新增运行时标签；沿用既有的按具体类型克隆/相等/字符串化/比较辅助（`h_clone_T*`/`h_eq_T*`/`h_str_T*`/`h_cmp_T*`）与 `h_rt_*`，泛型实例的具体类型实参在辅助键中自然区分。
- **方法/泛型值语义与顺序**：接收者与实参的聚合克隆遵循既有 x64 约定（比 ARM64 的只读视图更保守但语义等价）；接收者/实参求值顺序与 ARM64 一致（接收者先，随后从左到右）；方法返回聚合时按值克隆（由 `emitFunctionBody` 统一处理）。

### 13.3 仍不支持（清晰 `x64 backend: ...`，exit 1 且不写半成品二进制）

- `Map`/`Json`、IO/文件/时间/进程/网络/TCP/线程/Channel/JoinHandle、FFI/`extern "C"`、`test` 模式（CLI 检查）；多态递归超过深度 32 或实例化任务超过 8192；trait 泛型方法（sema 先行拒绝）；trait 方法作为值/方法值（sema 语义范围内不可达，保留防御性诊断）；`Option`/`Result` 的闭包方法之外未实现的方法；其余同 §10.3/§11.3/§12.3。`print_generic` 因 `str(fn)` 支持已解锁；`bool_array_edges`/`bool_array_full`/`basic`/`control`/`misc`/`many_params` 等仍因 `Map` 等非本节特性保持清晰 NativeUnsupported。

### 13.4 验证

- `make -j4`：成功，`-Wall -Wextra` 无警告。
- `python3 tests/x64/run_x64_tests.py`：**123 passed, 0 failed**（98 个正向/panic 夹具 + 8 个不支持负例 + 17 项 CLI/ELF 检查）。阶段三 d 将 5 个原不支持负例转为正向：`generic`、`trait_method`、`struct_method`、`struct_static`、`method_closure`（期望输出由 ARM64 `./build/hydrogen` 生成并逐字节核对）；新增正向夹具 `generics_advanced`、`generic_methods`、`generics_control`、`traits_dispatch`、`methods_basic`；新增 panic 夹具 `panic_generic_unwrap`、`panic_trait_default`、`panic_method_oob`、`panic_generic_lambda`（`.exit=101`、`.err` 均取自 ARM64 输出）；新增不支持负例 `polymorphic_recursion`（多态递归深度诊断）、`io`（`write_file`）、`generic_map`（泛型实例化遇到 `Map` 类型实参）、`channel`（`Channel<Int>`）；保留 `extern`/`json_value`/`map`/`thread_handle`。
- 全量语言用例审计（`python3 tests/x64_corpus_audit.py`，143 个 `.hydro`）：**105 个编译成功且 105/105 与 golden stdout/exit/stderr 一致**；38 个为清晰 `x64 backend:` NativeUnsupported（exit 1）；**0 崩溃/超时**。基线（阶段三 c，143 个 `.hydro`）为 79 个 golden 一致 / 64 个不支持；本阶段解锁 26 个：`tests/run/alias2`、`concrete_trait_impl`、`functions`、`generic_enum`、`generic_enum_static`、`generic_infer`、`generic_method_generic_fn`、`generic_methods`、`generics`、`generics_more`、`import_main`、`many_params_methods`、`many_params_mixed`、`match_guards`、`more`、`print_generic`、`readme_sample`、`trait_default_methods`、`traits`、`traits_generic_more`、`traits_more`、`types_order`，以及 `tests/native_probes/enum_value_semantics`、`eval_order_calls`、`struct_value_semantics`、`trait_default_dispatch`。剩余 38 个均因 Map/Json/IO/时间/通道/线程/FFI 等非本节特性保持清晰 NativeUnsupported（其中 `print_generic` 由函数值 `str` 一并解锁）。
- ARM64/合并后回归：`python3 tests/run_tests.py` **364 passed, 0 failed**；`python3 tests/native_diff.py --write-report` **237/237**（报告仅时间戳/哈希/耗时变化，已恢复以免无意义 churn）；`python3 tests/stability_smoke.py` **44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py` 通过（`src/x64.*` 未改动）；`python3 tests/x64_large_frame_diff.py` **cases=20 failures=0**。
- 语义差分（未提交的临时程序，ARM64 `./build/hydrogen build --target=aarch64-linux` 直接运行 vs x64 build + `qemu-x86_64-static`，逐字节比较 stdout/stderr/exit code）：覆盖泛型递归/相互递归、泛型调泛型与泛型枚举/结构体、泛型函数内闭包与闭包内泛型调用、`?`/match 守卫/or-pattern/`if let`/`while let`/`for` 于泛型函数、泛型函数值、泛型方法/静态方法、方法级类型参数、多个 trait bound、同名 trait 方法按 bound 分派、trait 默认方法（含闭包捕获 `self`、`Self` 返回、泛型 impl）、泛型 `Array<Bool>`、const 中调用泛型、接收者/实参求值顺序、方法 panic/越界 panic、多参数（>6 整数与 >8 Float）等场景，输出与退出码全部一致；polymorphic recursion 两个后端均以同类清晰诊断（exit 1）拒绝。
- ASan/UBSan：`bash tests/run_sanitizers.sh` 通过（sanitizer 编译器下前端扫描、native 后端构建扫描、native 程序管线扫描与 x64 全部夹具），x64 **123/123**，无 ASan/UBSan 报告。
- 交叉验证局限同前：所有 x64 运行验证均在 ARM64 主机 + `qemu-x86_64-static` 上完成，未在真实 x86-64 主机本地执行。

## 14. 阶段三 e 实施状态：`Map<K, V>`（0.5.0-dev）

> 本节记录阶段三 e 的增量。**只改动 `src/x64_codegen.{hpp,cpp}` 与 `src/x64_runtime.{hpp,cpp}`**（以及本文件与 `tests/x64/**`）；`src/x64.*`（编码器/ELF 生成器）、ARM64 后端（`src/native_*`）、解析/语义分析与既有测试脚本均未改动。§13.3 中的 `Map` 限制由本节解除，§13.3 其余限制保持不变（`Json`/`Channel`/线程/IO/时间/网络/FFI/`test` 模式）。

### 14.1 运行时（`src/x64_runtime.*`）

- 新增标签（语义与布局与 ARM64 `src/native_rt_map.cpp` 一致）：`h_rt_map_new`、`h_rt_map_len`、`h_rt_map_clear`、`h_rt_map_get`、`h_rt_map_contains`、`h_rt_map_set`、`h_rt_map_remove`、`h_rt_map_keys`、`h_rt_map_values`、`h_rt_map_clone`，以及内部 `h_rt_map__eq`/`h_rt_map__find`/`h_rt_map__reserve`/`h_rt_map__push_entry`。
- 布局：32 字节 header `[0]=len, [8]=cap, [16]=entries, [24]=reserved`；entry 为 16 字节 `(key, value)`；线性扫描 + 相等回调 `eq_fn(RDI=stored_key, RSI=query_key) -> RAX != 0`；容量按 `0 -> 4 -> 8 -> 16 ...` 翻倍，新缓冲由 `h_rt_alloc` 分配并复制活动 entry（旧缓冲不回收；`cap*16` 溢出/超限前以 `panic: out of memory` 退出）；`clone_fn(RDI=slot) -> RAX=cloned`（0 表示按位复制）。
- x64 单整数返回值约定下第二个结果放 `RDX`：`get`/`remove` 返回 `RAX=value, RDX=found`；`set` 返回 `RAX=old_value, RDX=replaced`。`keys`/`values` 返回按当前存储顺序填充的新 Array（`clone_fn != 0` 时逐项克隆）；`clone` 保留顺序并用每类型克隆回调深拷贝 key/value（`eq` 参数仅为与 ARM64 ABI 对齐，未使用）。全部 helper 遵守 §3：保留 RBX/RBP/R12–R15，调用回调/运行时前 RSP 16 字节对齐，跨回调状态保存在自身栈帧。
- 新增 panic 文案 `key not found`（`X64RuntimeData::msgKeyNotFound`）。

### 14.2 语言覆盖（`src/x64_codegen.*`）

- **字面量与索引**：`Map { k: v, ... }`（重复键保留首次存储的 key 槽与顺序、只替换 value；空 `Map {}` 需类型标注）；`m[k]` 读（缺失 key 运行期 `panic: key not found`，exit 101）；`m[k] = v`；复合赋值 `+= -= *= /= %= &= |= ^= <<= >>=`（与 ARM64 相同求值顺序：map → key → 读旧值（缺失先 panic）→ 右侧表达式；Int/Float/String/Bool 规则与普通变量一致）；`len(m)` 内建。
- **内建方法**（sema 的完整集合）：`len`、`is_empty`、`insert`（set 语义：已存在 key 只替换值）、`get`（返回 `Option<V>`，Some 负载对聚合深克隆）、`contains_key`、`remove`（返回 `Option<V>`，被移除值所有权移入 Some，不再克隆；其余 entry 顺序按“末项填洞”改变）、`clear`（len=0，保留容量与 entry 缓冲）、`keys`、`values`（新数组，按当前存储顺序；聚合值/聚合 key 逐项深克隆）。
- **key 类型**：`String`/`Int`/`Bool`/`Float`（Float 使用有序相等：`-0.0 == 0.0`、`NaN` 永不命中，`-0.0` 作为存储 key 时格式化保留 `-0`）；泛型实例化可达成的聚合 key（struct/enum/Array/Map）按结构相等与深克隆工作，与 ARM64 一致。
- **value 类型**：任意 x64 值类型——Int/Float/Bool/String/Unit、struct、enum、Option/Result、Array、嵌套 Map、函数值/闭包；`str`/`println`/`eprintln`/`format`/动态格式串格式化 `{k: v, ...}`（当前存储顺序、递归格式化，函数值输出 `<unprintable>`，与 ARM64 一致）；`==`/`!=` 为顺序无关结构相等（长度相等 + 每个 key 在对方中存在且值相等）。
- **值语义**：`let`/赋值/实参/返回值/结构体字段/枚举负载/数组元素/`filled_array`/闭包捕获等拥有位置深克隆 Map（独立 entry 缓冲、聚合值递归克隆）；`get` 的 Some 负载克隆、`remove` 所有权转移；`const` Map 按需惰性初始化且读取后在使用位置克隆；`m[k]` 读返回只读视图，后续拥有位置克隆。Map 的相等/克隆/字符串化辅助按具体类型生成（`h_eq_T*`/`h_clone_T*`/`h_str_T*`，键含嵌套类型），与既有泛型/闭包/trait 辅助共用同一命名空间和队列。
- **组合场景**：Map 作为函数参数/返回值、泛型函数/方法与泛型 struct/enum 的类型实参或字段、trait 方法/关联函数、闭包参数/返回值/捕获、`Option`/`Result` 负载（`?`、`if let`/`while let`、`match` 与 guard、`map`/`and_then`/`map_err`）、Array 高阶方法（`map`/`filter`/`reduce`/`find`/`any`/`all`）、`const` 初始化（含数组值）全部工作。经 `map[key].push/insert/pop/clear/reverse/sort` 修改 Map 中的数组时，`push`/`insert` 的数组增长结果按 `h_rt_map_set` 写回（缺失 key panic `key not found`），其余原地修改；`map[key].field = ...` 与 `map[key].arr.push(...)` 等链式位置同样工作。Map 作为 `for` 迭代对象由 sema 拒绝（与 ARM64 相同）。

### 14.3 仍不支持（清晰 `x64 backend: ...`，exit 1 且不写半成品）

- `Json`、`Channel`/线程/`JoinHandle`、IO/文件/时间/进程/网络/TCP、FFI/`extern "C"`、`test` 模式；Int 范围模式与结构体模式（语言层 ARM64 已实现，x64 给出 `range patterns are not supported ...` / `struct patterns are not supported ...` 诊断，`tests/run/match_range_patterns.hydro`、`match_struct_patterns.hydro` 计入明确不支持）；其余同 §10.3/§11.3/§12.3/§13.3。Map 本身已无专属负例：`tests/x64/unsupported/` 保留 6 个真负例（`channel`、`extern`、`io`、`json_value`、`polymorphic_recursion`、`thread_handle`）；`generic_map` 与 `map` 已转为正向夹具。

### 14.4 验证

- `make -j4`：成功，`-Wall -Wextra` 无警告。
- `python3 tests/x64/run_x64_tests.py`：**130 passed, 0 failed**（107 个正向/panic 夹具 + 6 个不支持负例 + 17 项 CLI/ELF 检查）。阶段三 e 将 `map`、`generic_map` 两个负例转为正向（期望输出取自 ARM64 后端）；新增正向夹具 `map_methods`、`map_value_semantics`、`map_generics`，新增 panic 夹具 `panic_map_missing_key`、`panic_map_assign_missing`、`panic_map_push_missing`、`panic_map_field_missing`（`.out`/`.err`/`.exit` 均由 ARM64 `./build/hydrogen build` + 直接运行生成并逐字节核对）。
- 全量语言用例审计（`python3 tests/x64_corpus_audit.py`，145 个 `.hydro`）：**118 个编译成功且 118/118 与 golden stdout/exit/stderr 一致**；27 个为清晰 `x64 backend:` NativeUnsupported（exit 1；Map 解锁 13 例，新增 2 个 match 模式用例为不支持）；**0 崩溃/超时**。阶段三 d 基线为 105 个 golden 一致 / 38 个不支持；本阶段解锁 13 个 Map 用例：`tests/run/basic`、`bool_array_edges`、`bool_array_full`、`closures_loops`、`collections`、`control`、`infer_literals`、`many_params`、`map_fn`、`map_struct`、`misc`，以及 `tests/native_probes/map_value_semantics`、`nested_value_semantics`。剩余 25 个全部因 Json/Channel/线程/IO/时间/FFI 保持清晰 NativeUnsupported。
- ARM64/合并后回归：`python3 tests/run_tests.py` **364 passed, 0 failed**；`python3 tests/native_diff.py --write-report` **237/237**（报告仅时间戳/哈希/耗时变化，已恢复以免无意义 churn）；`python3 tests/stability_smoke.py` **44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py` 通过（`src/x64.*` 未改动）；`python3 tests/x64_large_frame_diff.py` **cases=20 failures=0**。
- 语义差分（未提交的临时程序：ARM64 `./build/hydrogen build` + 直接运行 vs x64 build + `qemu-x86_64-static`，逐字节比较 stdout/stderr/exit code）：覆盖 Map 字面量/重复键/顺序、索引读写/复合求值顺序（含 key/value/map 表达式的副作用顺序）、全部内建方法、String/Int/Bool/Float 与聚合 key（含 `-0.0`/NaN 及聚合 key 深克隆）、聚合/嵌套/函数值/闭包值、Map 在 struct/enum/Option/Result/Array、`const`、参数/返回/泛型、泛型 struct/enum/trait/方法、`?`/`if let`/`while let`/match guard、闭包捕获/HOF、经 map index 的数组 `push`/`insert`/`pop`/`clear`/`reverse`/`sort` 与增长写回、大表（300 项）增长/删除/重插、动态格式串与 `eprintln`、以及 panic 路径（缺失 key 读、缺失 key 复合赋值、缺失 key 的数组 `push`/`insert`、缺失 key 的字段赋值、`get`/`remove` 的 None `unwrap`）等，stdout/stderr/exit code 全部一致。
- ASan/UBSan：`bash tests/run_sanitizers.sh` 通过（sanitizer 编译器下前端扫描、native 后端构建扫描、native 程序管线扫描与 x64 全部夹具），x64 **130/130**，无 ASan/UBSan 报告。
- 真实 x86-64 验证：经 SSH 在 `win` 主机的 WSL2（真实 x86-64 Linux 内核）上运行 `tests/x64` **107/107** 与 run+probes **103/103 通过、27 跳过**（`remote_run.py --platform wsl`，合并 Map/模式后复测）；裸机 x86-64 主机仍不可用；其余交叉验证在 ARM64 主机 + `qemu-x86_64-static` 上完成。

## 15. 阶段三 e 实施状态：IO/时间/进程/环境与 JSON（0.5.0-dev）

> 本节记录阶段三 e 的 IO/JSON 增量。改动集中在 `src/x64_runtime.{hpp,cpp}`（新增 IO/时间/进程运行时与 JSON 运行时，`h_rt_str_parse_float` 拆出核心与 JSON 包装，新增 `h_rt_realloc`）、`src/x64_codegen.cpp`（内置函数/Json 类型/方法/格式化/相等接线）、`tests/x64/**`、`tests/x64_corpus_audit.py` 与本文件。`src/x64.*`（编码器/ELF 生成器）、ARM64 后端（`src/native_*`）、解析/语义分析均未改动。§14.3 中 `Json`、IO/文件/时间/进程限制由本节解除；§14.3 其余限制（`Channel`/线程/`JoinHandle`、TCP/网络、FFI/`extern "C"`、`test` 模式、范围模式、结构体模式）保持不变。

### 15.1 运行时（`src/x64_runtime.*`）

- 新增 `emitX64IoRuntime`（全部为 Linux 系统调用，语义/错误文本与 ARM64 `src/native_rt_io.cpp` 一致）：
  - `h_rt_realloc(RDI=old, RSI=newsize)`：bump 分配新块并复制 `min(oldTotal,newTotal)-16` 字节负载（供 `read_line`/`read_file`/`exec` 管道与 JSON 写入缓冲增长）。
  - 文件：`h_rt_read_file`（`openat`/`read`/`close`；目录读取的 EISDIR 视为 EOF 得 `Ok("")`；错误 `cannot open file: ` / `failed to read file: `）、`h_rt_write_file`（`O_WRONLY|O_CREAT|O_TRUNC`、0666；循环写/重试 EINTR；错误 `cannot open file for writing: ` / `failed to write file: `）。
  - 环境/标准输入：`h_rt_env`（envp 由 `h_argc`/`h_argv` 惰性推导，精确匹配 `NAME=value`，空前缀/空值/未设置语义同 ARM64）、`h_rt_read_line`（逐字节 `read(0)`；剥离 `\n`、保留 `\r`；空行 `Some("")`；EOF 返回剩余字节或 `None`；EINTR 重试；内嵌 NUL 保留）。
  - 时间：`h_rt_now_ms`（CLOCK_REALTIME 毫秒）、`h_rt_monotonic_ms`（CLOCK_MONOTONIC 毫秒）、`h_rt_clock`（首次调用捕获 monotonic 纪元并返回 Float 秒，与 ARM64/`clock_epoch` 一致）、`h_rt_sleep_ms`（`nanosleep`，EINTR 重试，`ms <= 0` 立即返回）。
  - 进程：`h_rt_exec(cmd, args)`（`pipe2` + `clone(SIGCHLD)` fork 语义 + `dup3` 重定向子进程 stdout + `execve` PATH 搜索（空 PATH 分量视为 `.`，PATH 未设置默认 `/bin:/usr/bin`）+ ENOEXEC `/bin/sh` 回退 + `wait4`；返回 `Ok(stdout)` / `command failed with exit code N` / `command failed with signal S` / `pipe: `、`fork: ` + glibc strerror 文本）。
  - 内部辅助 `h_rt_io_make_block/_make_err1/_make_err2/_err_num/_to_cstr/_get_envp/_env_value_cstr/_build_candidates/_errno_str/_clock_ms/_clock_ns` 与 `h_rt_init_env(argc, argv)`。
- 新增 `emitX64JsonRuntime`（标签、布局、语义、错误文本与输出与 ARM64 `src/native_rt_json.cpp` 一致）：
  - 布局：Json = 8 字节指针指向 16 字节堆节点 `[tag, payload]`（0 Null / 1 Bool / 2 Int / 3 Float / 4 String / 5 Array / 6 Object = `Map<String,Json>`）；节点不可变，Json 值语义为共享指针（不克隆，与 ARM64 `needsClone` 相同）；`Result<Json,String>` / `Option<T>` 复用 16 字节 `[tag, payload]` 块。
  - 构造器 `h_rt_json_null/bool/int/float/string/array/object`：bool 规范化为 0/1；`array` 经 `h_rt_arr_clone` 浅拷贝元素槽；`object` 经 `h_rt_map_clone(map, h_rt_str_eq, 0, 0)` 复制 map。
  - 解析 `h_rt_json_parse`：ARM64 解析器逐步移植——字符串转义/`\uXXXX`/UTF-16 代理对/UTF-8 编码、拒绝未转义控制字符、严格 JSON 数字语法、整数优先（`h_rt_str_parse_int`）溢出回退 Float（`h_rt_str_parse_float_json`）、嵌套深度 >512 报错、重复对象 key 后者覆盖、错误格式 `JSON parse error at byte <pos>: <msg>` 与全部消息文本（含 `unexpected character 'c'`）与 ARM64 逐字节一致。
  - 序列化 `h_rt_json_stringify` / `h_rt_json_stringify_pretty`（别名 `to_string`/`to_pretty`）：对象键经 `h_rt_map_keys` + `h_rt_arr_sort(keys, h_rt_str_cmp)` 按字节序排序；字符串转义 `\" \\ \b \f \n \r \t`、其他 <0x20 字节为小写 `\u00xx`；Int 经 `h_rt_i64_to_str`；Float 经 `h_rt_json__format_double`——ARM64 最短往返格式化算法的逐步移植（精确大整数十进制数字提取、1..17 位精度二分查找、p-1 的 floor/ceil 边界检查、libstdc++ `to_chars` 风格固定/科学计数选择、JSON `.0` 规则；非有限 -> `null`、±0 -> `0.0`/`-0.0`），往返测试调用 `h_rt_str_parse_float_core`。
  - 相等 `h_rt_json_eq`（tag 必须相同，Int != Float；Float 有序 `==`（NaN 不等、±0 相等）；数组长度+逐元素；对象长度+每个 key 在对方存在且值相等（顺序无关））；谓词 `h_rt_json_is_*`；访问器 `h_rt_json_as_*`（`as_float` 接受 Int 并转换；`as_array`/`as_object` 返回拷贝）；`h_rt_json_get`/`h_rt_json_at`/`h_rt_json_len`。
- `h_rt_str_parse_float` 拆分为核心 `h_rt_str_parse_float_core(RDI=String) -> RAX=status(0 ok / 1 overflow / 2 underflow-inexact / 3 invalid), RDX=bits` 与既有 `h_rt_str_parse_float` 包装（仅 status 0 -> Some，保持 `std::stod`/ERANGE 语义不变）；新增 `h_rt_str_parse_float_json`（status 0/2 -> Some，strtod-finite 语义）。全部新 helper 遵守 §3 调用约定（保留 RBX/RBP/R12-R15，调用/系统调用前 RSP 16 字节对齐）。

### 15.2 代码生成（`src/x64_codegen.cpp`）

- `Json` 成为受支持值类型：`checkValueType` 接受 `TypeKind::Json`、`typeKey` 为 `j`、`needsClone` 保持 false（不可变节点共享，与 ARM64 一致），可作为局部/参数/返回值/字段/数组元素/Map 值/泛型类型实参/`const`。
- 内置函数：`env`、`read_line`、`read_file`、`write_file`、`now_ms`、`monotonic_ms`、`sleep_ms`、`exec`、`clock`（返回 XMM0 Float）、`json_parse`、`json_stringify`、`json_stringify_pretty`、`json_null`、`json_bool`、`json_int`、`json_float`、`json_string`、`json_array`、`json_object`。
- Json 方法：`is_null/is_bool/is_int/is_float/is_string/is_array/is_object`、`as_bool/as_int/as_float/as_string/as_array/as_object`、`get`、`at`、`len`、`to_string`、`to_pretty`（参数个数与类型由 sema 检查，未知方法给 `Json method '...' is not supported by the x64 backend yet`）。
- 相等：`==`/`!=` 走按类型 `h_eq_T*` 辅助（Json 辅助直接跳 `h_rt_json_eq`），嵌套在 struct/enum/Option/Result/Array/Map 中同样工作。
- 格式化：`print/println/eprintln/format/str`、字面量与动态格式串、聚合内嵌 Json、Array/Map 中的 Json 均经 `h_rt_json_stringify`（与 ARM64 一致：Json 输出紧凑 JSON；嵌套聚合中同样如此）。
- 值语义：Json 节点不可变，绑定/赋值/传参/返回/字段/元素共享节点指针；`Map<String,Json>`、`Array<Json>`、`json_object`/`json_array` 按 ARM64 规则复制容器并共享节点；`?`、`match`、`unwrap`、闭包捕获、`const` 等路径自然工作。
- 保持 `x64 backend:` NativeUnsupported：`Channel`/`spawn`/`JoinHandle`/线程、TCP/DNS（`tcp_*`）、FFI/`extern "C"`、`test` 模式、范围模式、结构体模式、多态递归深度/实例化上限等。

### 15.3 测试与夹具（`tests/x64/**`、`tests/x64_corpus_audit.py`）

- 原不支持负例 `io.hydro`、`json_value.hydro` 转为正向夹具（删除 `tests/x64/unsupported/io.{hy,err}`、`json_value.{hy,err}`）；新增不支持负例 `tcp.hydro`（`tcp_listen` 清晰 NativeUnsupported）。`tests/x64/unsupported/` 现保留 5 个负例（`channel`、`extern`、`polymorphic_recursion`、`tcp`、`thread_handle`）。
- 新增正向夹具（`.out`/`.exit`/`.err` 均取自 ARM64 后端实际运行结果，逐字节核对）：
  - `io`（移植 `tests/run/io.hydro`：`args()`、`write_file`/`read_file`、缺失文件、`read_line()`、`env("HYDROGEN_TEST_ENV")`、`.hydrogen` 目录；附 `.args`/`.in`）
  - `sys_builtins`（移植 `tests/run/sys_builtins.hydro`：`monotonic_ms`/`sleep_ms`/`now_ms`/`exec("echo")`/`exec("/bin/false")`）
  - `runtime_io_edges`（移植 `tests/native_probes/runtime_io_edges.hydro`：目录 read/write 错误、缺失命令、`/bin/true`、`/bin/false`、`/tmp`、ENOEXEC `./noexec_fixture` 的 `/bin/sh` 回退、缺失脚本）
  - `clock_epoch`（移植 `tests/native_probes/clock_epoch.hydro`）
  - `json_builtins`（移植 `tests/run/json_builtins.hydro`）、`json_shortest_float`（移植 `tests/native_probes/json_shortest_float.hydro`）、`json_value`（构造/解析/打印）、`json_types`（谓词/访问器/相等/pretty/嵌套 Array/Map/struct）、`json_parse_errors`（48 条解析错误与数字/字符串/unicode 边界）
- `tests/x64/run_x64_tests.py`：为正向夹具增加最小 `.args`（shlex 切分）与 `.in`（stdin）支持；运行工作目录预先创建 `.hydrogen/` 与可执行 `noexec_fixture`（无 shebang 的文本脚本，供 ENOEXEC 回退测试）；程序运行环境为 `HYDROGEN_TEST_ENV=yes`、`PATH=/usr/bin:/bin`（编译器构建仍用 `PATH=/nonexistent` 证明无外部工具链）。`tests/x64_corpus_audit.py` 同步：为 `tests/native_probes/runtime_io_edges.hydro` 准备 `.hydrogen/x64_audit_io/noexec_fixture` 工作目录，运行期设置 `PATH=/usr/bin:/bin`，并创建 `.hydrogen/`（供 `tests/run/io.hydro` 使用）。
- 差分核验（未提交的临时程序，ARM64 直接运行 vs x64 build + `qemu-x86_64-static`，逐字节比较 stdout/stderr/exit code）：IO 边界（env 空前缀/空值/未设置、read_line 空行/无换行/EOF、空文件/16 KB 文件/`/dev/full`/缺失目录、exec NUL 输出/6 KB 输出/退出码 42/信号 15/绝对路径/ENOEXEC/目录）；JSON（解析错误与数字/字符串/unicode 边界约 50 例、1000+ 随机与边界 double 的解析-反向格式化往返、深度 512/513 嵌套、300 元素数组、200 键对象、以及解析/格式化/访问器/构造器/pretty/Map/Array/struct/Option/Result/`?`/`str` 集成场景），全部逐字节一致。

### 15.4 验证

- `make -j4`（clean）：成功，`-Wall -Wextra` 无警告。
- `python3 tests/x64/run_x64_tests.py`：**139 passed, 0 failed**（116 个正向/panic 夹具 + 5 个不支持负例 + 17 项 CLI/ELF 检查；阶段三 e Map 基线为 130）。新增 7 个正向夹具（`sys_builtins`、`runtime_io_edges`、`clock_epoch`、`json_builtins`、`json_shortest_float`、`json_types`、`json_parse_errors`），2 个原负例（`io`、`json_value`）转为正向，新增 1 个不支持负例（`tcp`）。
- 全量语言用例审计（`python3 tests/x64_corpus_audit.py`，145 个 `.hydro`）：**124 个编译成功且 124/124 与 golden stdout/exit/stderr 一致**；21 个为清晰 `x64 backend:` NativeUnsupported（exit 1）；**0 崩溃/超时**（阶段三 e Map 基线 118/27；本阶段解锁 `tests/run/io`、`json_builtins`、`sys_builtins` 与 `tests/native_probes/clock_epoch`、`json_shortest_float`、`runtime_io_edges` 共 6 例）。剩余 21 个为 Channel/线程/FFI/范围模式/结构体模式的清晰 NativeUnsupported。
- ARM64/合并后回归：`python3 tests/run_tests.py` **364 passed, 0 failed**；`python3 tests/native_diff.py --write-report` **237/237**（报告仅时间戳/哈希/耗时变化，已恢复以免无意义 churn）；`python3 tests/stability_smoke.py` **44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py` 通过（`src/x64.*` 未改动）；`python3 tests/x64_large_frame_diff.py` **cases=20 failures=0**。
- 真实 x86-64 验证（WSL2）：`remote_run.py --host win --target x86_64-linux --platform wsl --suite x64` **116 passed, 0 failed, 0 skipped**；`--suite corpus`（run + probes 共 130 个夹具）**109 passed, 0 failed, 21 skipped**（21 个为清晰的 `x64 backend:` NativeUnsupported 构建诊断，与本地 corpus 审计一致）。
- ASan/UBSan：`bash tests/run_sanitizers.sh` 通过（sanitizer 编译器下前端扫描、native 后端构建扫描、native 程序管线扫描与 x64 全部夹具），x64 **139/139**，无 ASan/UBSan 报告。
- 交叉验证局限同前：除 WSL2 真实 x86-64 验证外，其余 x64 运行验证均在 ARM64 主机 + `qemu-x86_64-static` 上完成；裸机 x86-64 主机仍不可用。

## 16. x86-64 Windows W0 实施状态：PE64 目标与 Win64 运行时边界（0.5.0-dev）

> 本节记录 Windows 目标的 **W0** 增量（`--target=x86_64-windows`）。设计/阶段计划见 [WINDOWS_BACKEND.md](WINDOWS_BACKEND.md)，PE32+ 写出器契约见 [PE64_DESIGN.md](PE64_DESIGN.md)。W0 只覆盖控制台输出、panic/assert/exit 与纯语言运行时（字符串/数组/格式化/数学/parse/Map/闭包/泛型等复用既有 x64 代码生成与运行时）；args()/stdin/文件/环境/时间/线程/网络/FFI/test 模式属 W1+，在 Windows 目标上以清晰诊断拒绝或不提供。

### 16.1 目标接入与代码生成（`src/main.cpp`、`src/x64_codegen.*`、`src/x64.hpp`）

- **CLI**：`--target=x86_64-windows`（别名 `x86-64-windows`、`x64-windows`、`win64`）；`hydrogen build` 的默认输出为 `<stem>.exe`（项目为 `target/<name>.exe`），显式 `-o` 原样使用。`hydrogen run --target=x86_64-windows` 在当前（非 Windows）主机上给出清晰错误（提示 `hydrogen build` + 复制到 Windows/`remote_run.py`），不尝试执行 PE；`hydrogen test --target=x86_64-windows` 报 `x64 backend: test mode not yet supported for the x86_64-windows target`。自动/宿主默认目标不变（ARM64 主机默认 aarch64-linux，x86-64 主机默认 x86_64-linux）。
- **代码生成**：`X64Target { Linux, Windows }` 经 `X64Codegen::generate(testMode, target)`（默认 Linux）传给 `emitX64Runtime`/`emitX64Start`（默认参数保持既有调用者兼容）。H→H 调用约定、值布局、闭包/泛型/trait/Map 生成逻辑完全不变；仅 Windows 目标在发射前启用 `Asm::setRipRelativeAbs(true)`，使 `movAbs()`（函数指针/Map 辅助标签等）发射 `lea reg,[rip+sym]` 而不是 `movabs imm64`，从而 PE 映像不需要任何 DIR64 重定位（`buildElf` 默认行为逐字节不变）。
- **诊断**：`args()` 在 Windows 目标报 `x64 backend: args() is not supported by the x86_64-windows target yet (planned for W1)`；`extern "C"`/FFI 报 `x64 backend: extern "C" functions / FFI are not supported by the x86_64-windows target yet`；`test` 模式报 `x64 backend: test mode is not supported by the x86_64-windows target yet`；编译器统一以 `x64 backend: ...` 前缀输出诊断且不写半成品二进制。其余 x64 未支持特性沿用既有清晰诊断。

### 16.2 PE64 输出（`src/x64_win.cpp`、`src/x64.hpp`、`src/pe64.*`）

- `x64::Asm::buildPe64(entryLabel, imports, options)`（`src/x64_win.cpp`，链接 `src/pe64.cpp`）：
  - `.text` = `Asm::code` + 零/`0xCC` 填充到 8 字节 + 每个 import 一个 8 字节桩槽（`FF 25 rel32` + `90 90`，`pe64::Layout::importStub()` 回填指向 IAT 槽）；`.data` = `Asm::data`（RW，含运行时字符串/全局）；`pe64::Builder::addImports/addReloc/setEntry/plan/build` 组装头/导入表/`.idata`/`.reloc`。
  - 每个导入函数获得合成代码标签 `__imp_<function>`（运行时用普通 `call __imp_ExitProcess` 等 Branch32 调用），桩尾按 8 字节槽排列；同一函数从两个 DLL 导入会被拒绝，未导入的 `__imp_*` 引用给出 `undefined import symbol ...` 错误。
  - fixup 回填：Branch32/Rip32 按 PE RVA 计算（RIP = 字段 RVA + 4）；Abs64 仅在字段 8 字节对齐时写 `layout.preferredVa(targetRva)` 并 `addReloc(textId, off)`（生成 DIR64 重定位），未对齐时以清晰错误拒绝（W0 代码生成通过 RIP 相对 `movAbs` 避免该路径）。
  - W0 导入固定为 `KERNEL32.dll`：`ExitProcess`、`WriteFile`、`GetStdHandle`、`VirtualAlloc`（无 CRT、无 TEB/GS 访问）。
- 未在真实 Windows 上验证的路径：带 DIR64 的 ASLR 重定位加载（W0 生成物不含重定位、`RELOCS_STRIPPED`）、`.pdata`/异常展开、TEB/PEB、Delayload、DLL 导出等；`tests/tools/x64_pe_test.cpp` 在 Linux 上对 DIR64 字段/`.reloc` 条目做了结构验证。

### 16.3 Win64 运行时边界（`src/x64_runtime.*`）

只有 3 个 OS 边界 + 入口按平台不同（`emitX64Runtime(a, data, target)`/`emitX64Start(a, target)`），其余 `h_rt_*`（panic/oob/assert、字符串、数组、格式化、浮点数学、parse、Option/Result、Map、克隆/相等/字符串化辅助）**原样复用**：

| 标签 | Linux（默认，字节不变） | Windows（Win64 ABI） |
|---|---|---|
| `h_rt_write(fd=RDI,buf=RSI,len=RDX)` | `syscall write` 循环（EINTR/部分写） | fd 1/2 → `GetStdHandle(-11/-12)`；`WriteFile(h,buf,remaining,&written,NULL)` 循环；`push rbx; sub rsp,0x30`（32B shadow + `[rsp+0x20]` 第 5 参数 + `[rsp+0x28]` written）；成功/`len<=0` 返回 0，错误/不支持 fd/无进展返回 -1 |
| `h_rt_exit(code=RDI)` | `syscall exit_group` | `sub rsp,0x28; mov ecx,edi; call __imp_ExitProcess; ud2` |
| `h_rt_alloc(size=RDI)` | `mmap` bump（16MiB 阈值、16 字节头、OOM panic） | `VirtualAlloc(NULL, max(total,16MiB), MEM_COMMIT\|MEM_RESERVE=0x3000, PAGE_READWRITE=4)` bump；同样的 `kAllocSizeLimit`/回绕/OOM（`panic: out of memory`）语义与 16 字节头；`push rbx; sub rsp,0x20` |
| 入口 | `_start`：从 `[RSP]` 捕获 argc/argv，`and rsp,-16; call h_main; h_rt_exit` | `h_entry`：`and rsp,-16; call h_main; sub rsp,0x20; mov ecx,eax; call __imp_ExitProcess; ud2`（加载器入口 RSP%16==8 → call 前 0；返回后仍 0；shadow 32B 不改变对齐） |

- panic/assert/越界/OOM 文本与退出码 101 复用既有 `h_rt_panic`/`h_rt_assert_fail`/`h_rt_panic_oob`（只依赖 `h_rt_write`/`h_rt_exit`）；普通退出码为 `h_main` 返回值。`WriteFile` 对重定向文件句柄按字节写入；交互控制台按当前代码页解释 UTF-8 字节（文档限制，真机测试用文件重定向验证字节）。
- 受限/未实现（W1+）：`args()`（编译期清晰拒绝，入口不捕获命令行）、stdin/`read_line`、文件 IO、`env`、`clock`/`monotonic_ms`/`sleep`、`exec`、线程/TLS/Channel/JoinHandle、test 模式、Winsock/JSON、FFI、图形/音频——均未接入 Windows 目标；Linux x64 上的既有实现不受影响（本分支未改这些功能）。

### 16.4 验证（2026-12-19，ARM64 Linux 主机 + 真实 Windows 11 主机 `win`）

- `make clean && make -j4`：成功，`-Wall -Wextra` **0 警告**。
- Linux/ARM64 回归（合并 `main` `23201c0` 的 Box<T>/release_check 之后的最终树）：`python3 tests/run_tests.py` **380 passed, 0 failed**；`python3 tests/native_diff.py --write-report` **250/250**（仅报告 churn，已恢复）；`python3 tests/x64/run_x64_tests.py` **130 passed, 0 failed**；`python3 tests/x64_corpus_audit.py` **total=148 matched=118 unsupported=30 failures=0**；`python3 tests/stability_smoke.py` **44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py` **ALL CHECKS PASSED**（`buildElf` 指令/ELF 字节不变）；`python3 tests/x64_large_frame_diff.py` **cases=20 failures=0**；`make test-x64-math` **10873 cases, 0 mismatches**；`make test-pe64`（W0 时）**6 fixtures / 1640 Python checks, 0 failures**。（在基线 `ad8c69e` 上同一组测试为 364 / 237 / 130 / 145=118+27 / 44；合并 `main` 后的数字如上。）
- `python3 tests/tools/remote_run_selftest.py --windows-host win`：**22 passed, 0 failed**（在 360 告警出现前运行；含 Windows transport + `pe64_run_smoke`）；不带 Windows 主机的本地协议自测 **20 passed, 0 failed**。
- 本地 Windows 目标结构/CLI 测试：`python3 tests/windows/run_windows_tests.py` **158 passed, 0 failed**（9 个夹具的 PE 结构/校验和/资源清单 + 12 项 CLI/诊断 + `x64_pe_test` 60 项，零警告）；PE 元数据加固（确定性 CheckSum、`.rsrc` 版本资源/清单）已合入，`make test-pe64` **1082 C++ / 3802 Python / 10 fixtures**。
- 真实 Windows（在 360 告警出现前完成）：`python3 tests/windows/run_windows_tests.py --host win` **142 passed, 0 failed**：`tests/windows/` 的 hello（多行/print 无换行）、panic（stdout `before panic\n`，stderr `panic: boom\n`，退出 101）、assert（stderr `panic: custom assert message`，退出 101）、exit_code（退出 7）、eprintln（fd 2 正确）、utf8（`héllo, 世界, 🚀, αβγδ` 字节一致）、empty（空输出，退出 0）、pure（字符串/数组/格式/数学/parse/struct/闭包/泛型/Map/Option/Result，输出与 Linux 一致）、large（196608 字节单次写出，实测与期望字节一致）全部通过（`remote_run.py --fixture` / `--transport-test --expect-out-file`，PowerShell 文件重定向捕获 stdout/stderr/rc）。
- 真实 Windows 抽测 `tests/x64/*.hydro` 纯语言夹具（19 个：hello、arith、control、for_loops、funcs、cond_shortcircuit、strings、arrays、array_methods、map、closures、generics_advanced、traits_dispatch、float_math、dynamic_format、option_result、panic_plain、panic_oob、eprintln）：首轮 **18 passed, 1 failed**（`panic_oob` 被主机安全软件拦截，未产出 `rc.txt`），随后重试通过；另 `panic_div`、`panic_string_oob`、`panic_assert`、`panic_fmt_not_enough` 首轮通过，`panic_oob_neg` 第 2 次通过、`panic_oom` 第 3 次通过（首轮同为宿主拦截）。**完整 `tests/x64` 套件（除 `args`）从信任目录 `F:/H/hydrogen-remote` 重跑：106 passed, 0 failed**（`remote_run.py --host win --target x86_64-windows --platform windows --suite x64 --exclude args --remote-dir F:/H/hydrogen-remote`，2026-12-19；360 日志无新 HIPS 事件）。
- 主机安全软件：用户报告 `win` 上的 360 Safe 把测试 EXE 报为病毒。实测现象为 `Start-Process` / `cmd` 报“拒绝访问”、远程目录中上传的 `prog.exe` 消失且 `rc.txt` 未生成、同一夹具重试有时通过（详见 [WINDOWS_BACKEND.md](WINDOWS_BACKEND.md) §7.4）。未关闭/绕过/修改安全软件；收到指示后已停止真实 Windows 运行，后续需协调白名单测试目录并加固 PE 元数据。
- 合并后 main 上的 `bash tests/run_sanitizers.sh` 通过（x64 130/130）。
- 局限：真实 Windows 仅 Windows 11（`win`）；控制台 UTF-8 显示受代码页影响（重定向文件字节正确）；W0 生成物不含重定位（非 ASLR），Abs64/DIR64 路径仅本地结构单测、未真机验证；无 `.pdata`/SEH；PE 校验和/版本资源/清单已加固（合并 main 后；真实 Windows 复验待主机开机）；未在 Windows 本机编译/运行编译器本体（`hydrogen run/test --target=x86_64-windows` 仅给出清晰错误）。

## 17. 阶段三 e 实施状态：线程/JoinHandle、Channel/TLS、panic 传播与 `test` 模式（0.5.0-dev）

> 本节记录阶段三 e 的线程/Channel/test 模式增量。改动集中在 `src/x64_runtime.{hpp,cpp}`（新增 `emitX64ThreadRuntime`、线程感知 `h_rt_panic`、线程安全 `h_rt_alloc`、`_start` 清除 FS 基址）、`src/x64.hpp`/`src/x64.cpp`（新增 `Asm::xchg` 原子交换指令）、`src/x64_codegen.cpp`（`Channel<T>`/`JoinHandle` 类型、`spawn`/`channel` 内置函数、Channel/JoinHandle 方法、`generate(testMode=true)` 测试运行器）、`src/main.cpp`（移除 x64 `test` 模式的提前拒绝并把 `testMode` 传给 `X64Codegen`；Windows 的 `hydrogen test` 诊断保持不变）、`tests/x64/**` 与本文件。`src/x64_win.cpp`/`src/pe64.*`、ARM64 后端（`src/native_*`）、解析与语义分析均未改动。Windows 目标仍然在代码生成阶段以清晰 `x64 backend: ...` 诊断拒绝线程/Channel/JoinHandle/test 模式，且不向 PE 映像发射任何 Linux 系统调用辅助代码。

### 17.1 运行时设计（`src/x64_runtime.*`）

- **系统调用**（x86-64 Linux，裸 `syscall`，无 libc/pthread）：
  - `clone`（56）：`CLONE_VM|CLONE_FS|CLONE_FILES|CLONE_SIGHAND|CLONE_THREAD|CLONE_SYSVSEM|CLONE_SETTLS|CLONE_PARENT_SETTID|CLONE_CHILD_CLEARTID`；参数顺序按 x86-64 ABI 为 `flags=RDI, stack=RSI, parent_tidptr=RDX, child_tidptr=R10, tls=R8`（与 arm64 的 `x0..x4` 顺序不同）。子线程在 `clone` 返回后 `RAX==0`、`RSP==栈顶`。`CLONE_PARENT_SETTID`/`CLONE_CHILD_CLEARTID` 均指向 `ThreadState.tid`（偏移 40）。
  - `mmap`（9）：每线程 1 MiB 专用栈（`PROT_READ|PROT_WRITE`，`MAP_PRIVATE|MAP_ANONYMOUS`，fd=-1，offset=0），页对齐故栈顶 16 字节对齐；失败 panic `out of memory`，`clone` 失败 panic `failed to create thread`（均不持锁）。
  - `exit`（60）：结束调用线程（正常完成与 worker panic）；`exit_group`（231，`h_rt_exit`）只用于主线程 panic/显式 `exit()`。
  - `futex`（202）：`FUTEX_WAIT_PRIVATE`（128）/`FUTEX_WAKE_PRIVATE`（129），用于 join 的 `done` 字与 Channel 的 `seq` 字。
  - `arch_prctl`（158）：`ARCH_SET_FS`（0x1002）/`ARCH_GET_FS`（0x1003）。`emitX64Start` 在 `_start` 清除主线程 FS 基址为 0；`clone(CLONE_SETTLS)` 把 worker 的 `ThreadState*` 装入其 FS 基址。
  - `sched_yield`（24）：自旋锁竞争退避。
- **TLS/线程身份**：不占用任何通用寄存器（避免与运行时把 R12-R15 当临时寄存器冲突），也不依赖 libc TCB；`h_rt_panic` 在 Linux 上先 `arch_prctl(ARCH_GET_FS, &slot)` 读取当前线程的 FS 基址：为 0 即主线程 → 写 `panic: <msg>\n` 到 stderr 并 `exit_group(101)`；非 0 即 worker → `state = FS base`，把消息数据指针存入 `state->error`（偏移 24），以 x86 TSO release 语义写 `done=1`（偏移 32），`FUTEX_WAKE_PRIVATE` 唤醒 joiner，再 `exit(60)` 只结束本线程；不持锁、不分配堆、不写 stderr。`join()`/`join_capture()` 等待 `done` 后用原子 `xchg` 认领并清零 `error`，因此重复 `join()` 返回 0；`join()` 在调用线程上对非 0 错误重新调用 `h_rt_panic`（主线程 join 时输出 worker 的消息并 exit 101）。
- **锁与内存序**：`Asm::xchg(Mem, reg)` 新增编码 `xchg r/m64, r64`（0x87 /r，内存目标隐含 LOCK，作 acquire 全屏障）；`h_rt_thread__unlock` 用普通存储释放（x86 TSO release）；`h_rt_thread__lock` 为 test-and-test-and-set 自旋锁（竞争时 `sched_yield`）。`h_rt_alloc` 的整个 bump/mmap 扩展序列由全局自旋锁 `h_rt__alloc_lock` 保护，OOM 路径先释放锁再 panic；`h_rt_realloc` 复制到新块且不改旧块，天然线程安全。`h_rt_write` 只使用调用者保存寄存器与独立缓冲区，多线程并发写安全。
- **布局与语义（与 `src/native_rt_thread.hpp`/`native_rt_thread.cpp` 逐字段一致）**：`ThreadState` 64 字节 `[closure, stack_base, stack_size, error, done, tid, reserved, reserved]`；`Channel` 56 字节 `[lock, head, tail, closed, seq, cap, count]`（`cap==0` 无界，`cap>0` 有界）；队列节点 16 字节 `[value, next]`；`try_recv` 返回 16 字节 Option 块 `[tag(0=Some,1=None), payload]`。FIFO 链表队列；`seq` 是接收者（等数据/关闭）与有界发送者（等空位/关闭）共享的 futex 字：每次入队、每次有界出队、每次 close 在锁内递增 `seq` 后唤醒所有等待者（`FUTEX_WAKE_PRIVATE, INT_MAX`），等待者在锁内快照 `seq`、解锁后 `FUTEX_WAIT_PRIVATE`，醒后重新在锁内检查状态，避免丢失唤醒；无界 Channel 发送从不阻塞，出队不递增 `seq`。
- **公有标签**（H x64 调用约定：参数 RDI/RSI/RDX/…，结果 RAX，保留 RBX/RBP/R12-R15）：
  - `h_rt_thread_spawn(RDI=closure) -> RAX=handle`
  - `h_rt_thread_join(RDI=handle) -> RAX=0`（worker panic 时在调用线程重抛）
  - `h_rt_thread_join_capture(RDI=handle) -> RAX=错误消息数据指针或 0`（永不 panic，供 `test` 模式使用）
  - `h_rt_channel_new() -> RAX=Channel*`（无界）；`h_rt_channel_new_cap(RDI=capacity) -> RAX=Channel*`（`capacity<=0` panic `channel capacity must be positive`）
  - `h_rt_channel_send(RDI=ch, RSI=value, RDX=clone_fn_or_0)`、`h_rt_channel_try_send(...) -> RAX=0/1`（有界满返回 0；已关闭 panic `send() on a closed channel`；`clone_fn` 在锁外以 `RDI=value -> RAX=克隆值` 调用，节点也在锁外分配，OOM panic 不持锁）
  - `h_rt_channel_recv(RDI=ch) -> RAX=value`（阻塞；关闭且空 panic `recv() on a closed empty channel`；有界出队递增 `seq` 并唤醒阻塞发送者）
  - `h_rt_channel_try_recv(RDI=ch) -> RAX=Option block`（非阻塞；关闭后已入队值仍可排空，None 不 panic）
  - `h_rt_channel_close(RDI=ch)`（幂等；置 `closed=1`、递增 `seq`、唤醒所有等待者；阻塞发送者醒来后 panic）、`_is_closed`/`_is_empty`/`_len`
- **spawn 闭包 ABI**：闭包对象 `[0]=代码指针, [8...]=捕获槽`（与 §12 一致）。子线程入口经 `arch_prctl(ARCH_GET_FS)` 取回 `ThreadState*`，读取闭包指针，置 `R10=closure+8`、代码指针入 `RAX`，将 `RDI/RSI/RDX/RCX/R8/R9` 与 `XMM0-XMM7` 清零后 `call reg`；正常返回后置 `done=1`、唤醒 joiner、`exit(60)`。捕获按值在闭包创建时完成（聚合捕获深拷贝），worker 只读环境。
- **兼容性**：非线程程序在 `_start` 仅多一条 `arch_prctl(ARCH_SET_FS, 0)`；`h_rt_panic` 主线程路径行为/输出字节不变（panic 夹具全部通过）；`h_rt_alloc` 单线程语义与块布局（`[ret-8]=total`）不变。

### 17.2 代码生成与 CLI（`src/x64_codegen.cpp`、`src/main.cpp`）

- **类型**：`checkValueType` 接受 `TypeKind::Channel`（递归校验元素类型为值类型；Channel/JoinHandle 是 8 字节堆句柄，`needsClone=false` 按指针复制，不深拷贝共享句柄）与 `TypeKind::JoinHandle`（无类型实参）；`typeKey` 新增 `c[<elem>]`/`h`。可作为局部/参数/返回值/字段/数组元素（如 `Array<JoinHandle>`）/泛型实参/`const` 等。
- **内置函数**：`spawn(closure)` 求值闭包后 `call h_rt_thread_spawn`；`channel()`/`channel(cap)` 分别 `call h_rt_channel_new`/`h_rt_channel_new_cap`。
- **Channel 方法**：`send`/`try_send`（先求值接收者再求值值；Float 元素经位模式槽传递；聚合元素通过 `ensureCloneHelper` 生成 `h_clone_T*` 作为 `clone_fn` 传入；`send` 返回 Unit=0、`try_send` 返回 Bool）、`recv`（Float 结果从 RAX 位模式转回 XMM0）、`try_recv`（Option 块指针）、`close`（Unit=0）、`is_closed`、`is_empty`、`len`；未知方法给清晰 `Channel method '...' is not supported by the x64 backend yet`。`JoinHandle.join()` 调 `h_rt_thread_join`；未知方法同样清晰拒绝。
- **`test` 模式**：`X64Codegen::generate(testMode=true)` 不再拒绝 Linux x64；`main.cpp` 的 `compileToNative` 把 `testMode` 透传给 `X64Codegen::generate`，`cmdTest` 仅保留 Windows 目标的提前诊断（`x64 backend: test mode not yet supported for the x86_64-windows target`，与既有 Windows 测试一致）。测试模式下：
  - 不要求用户 `main`，也不发射用户 `main`；顶层非泛型函数改为按需发射（与 ARM64 一致），仅发射被测试体引用到的函数。
  - 每个 `test "name" { ... }` 发射为无参函数 `h_test_<index>`；生成的 `h_main` 是测试运行器（返回 Int：有失败为 1，否则 0），复用与 ARM64 `emitTestMain` 相同的协议：分配 8 字节闭包 `[h_test_<index>]` → `h_rt_thread_spawn` → `h_rt_thread_join_capture`；错误非 0 时向 stderr 写 `test <name> ... FAILED: <消息>\n` 并把 failed 计数加一；否则向 stdout 写 `test <name> ... ok\n` 并把 passed 计数加一；结束时输出 `<passed> passed, <failed> failed\n`；无测试时输出 `no tests found\n` 并返回 0。测试体在 worker 线程中运行，`assert`/`panic` 被捕获为该测试失败而不终止运行器，输出格式与退出码和 ARM64 逐字节一致。
- **Windows 目标**：`checkValueType` 对 `Channel<T>`/`JoinHandle` 报 `... is not supported by the x86_64-windows target yet`；`spawn()`/`channel()` 报 `spawn() / threads ...`/`channel() / Channel<T> ...`；`emitX64Runtime` 仅在 Linux 分支调用 `emitX64ThreadRuntime`，Windows PE 不包含线程/Channel 辅助代码；`h_rt_panic`/`h_rt_alloc` 的 Windows 版本保持原样（无 `arch_prctl`、无 alloc 锁）。

### 17.3 测试与夹具（`tests/x64/**`）

- 原不支持负例 `channel.hydro`、`thread_handle.hydro` 转为正向夹具（删除 `tests/x64/unsupported/channel.{hy,err}`、`thread_handle.{hy,err}`，新增 `tests/x64/channel.{hy,out}`、`thread_handle.{hy,out}`）。`tests/x64/unsupported/` 现保留 3 个负例：`extern`、`polymorphic_recursion`、`tcp`。
- 从 ARM64 运行/探针 golden 复制的正向夹具（`.out`/`.exit`/`.err` 与 ARM64 逐字节一致）：`threads`、`thread_panic`、`thread_panic_join`、`threads_shared`、`channel_basic`、`channel_bounded`、`channel_bounded_capacity_panic`、`channel_closed_panic`、`unbounded_channel_try_send`、`bounded_channel_try_send`、`bounded_channel_blocking`、`bounded_channel_multi`、`bounded_channel_recv_closed_panic`、`bounded_channel_closed_try_send_panic`；另新增 `channel_values`（Float 位模式、`Array`/struct/Option 元素经 `clone_fn` 深拷贝、Bool 有界 try_send、关闭状态；golden 由 ARM64 后端运行生成并逐字节核对）。
- `tests/x64/test_blocks/`：`core.hydro`（4 个通过的 test block）、`fail.hydro`（`bad` assert 失败 + `good` 通过）、`panic.hydro`（`boom` panic 捕获 + `fine` 通过）、`empty.hydro`（无测试，输出 `no tests found`）。
- `tests/x64/run_x64_tests.py`：把原 `cli/x64-test-mode-clear-error` 替换为 5 项 `test` 模式 CLI 检查：`cli/x64-test-mode-no-tests`（hello 无测试）、`cli/x64-test-mode-pass`（core.hydro 4 passed）、`cli/x64-test-mode-failure-capture`（fail.hydro：`1 passed, 1 failed`、stderr `test bad ... FAILED: assertion failed`、退出非 0）、`cli/x64-test-mode-panic-capture`（panic.hydro：`1 passed, 1 failed`、stderr `test boom ... FAILED: worker boom`、退出非 0）、`cli/x64-test-mode-empty-file`；跨架构主机上为 CLI 测试环境传入 `HYDROGEN_QEMU`。
- 差分核验：对 18 个线程/Channel 语料（`tests/run` 12 个 + `tests/native_probes` 6 个）与 `channel_values` 用 x64 build + `qemu-x86_64-static` 运行，stdout/stderr/退出码与 ARM64 golden 逐字节一致；另手工覆盖嵌套 spawn、重复 join（错误只被认领一次）、未 join 的 worker panic（进程仍退出 0）、`Channel<Float>`/`Channel<Array<Int>>`/`Channel<struct>`/`Channel<Option<Int>>`、多 worker 并发分配与有界阻塞收发。

### 17.4 验证（2026-12-19，ARM64 Linux 主机 + `qemu-x86_64-static`；`win` 主机关机，未做真实 x86-64/WSL 验证）

- `make clean && make -j4`：成功，`-Wall -Wextra` **0 警告**。
- `python3 tests/run_tests.py`：**402 passed, 0 failed**（与基线一致；未新增 `tests/run` 夹具）。
- `python3 tests/native_diff.py --write-report`：**TOTAL: 267/267 passed, 0 failed**（报告仅哈希/时间戳/耗时 churn，已恢复）。
- `python3 tests/x64/run_x64_tests.py`：**157 passed, 0 failed**（133 个正向/panic 夹具 + 3 个不支持负例 + 21 项 CLI/ELF 检查；基线为 138 = 116 + 5 + 17）。新增 17 个正向夹具（14 个语料复制 + `channel_values` + 2 个原负例转正），删除 1 个不支持负例，CLI 检查由 17 增至 21。
- `python3 tests/x64_corpus_audit.py`（153 个 `.hydro`）：**total=153 matched=143 unsupported=10 failures=0**（基线 125/28；解锁 18 个 Channel/线程用例：`tests/run` 的 `bounded_channel_blocking`、`bounded_channel_capacity_negative`、`bounded_channel_capacity_zero`、`bounded_channel_closed_try_send_panic`、`bounded_channel_close_recv_panic`、`bounded_channel_close_send_panic`、`bounded_channel_multi`、`bounded_channel_recv_closed_panic`、`bounded_channel_try_send`、`thread_panic`、`threads`、`unbounded_channel_try_send`，以及 `tests/native_probes` 的 `channel_basic`、`channel_bounded`、`channel_bounded_capacity_panic`、`channel_closed_panic`、`thread_panic_join`、`threads_shared`）。剩余 10 个均为清晰 `x64 backend:` NativeUnsupported：`Box<T>`（3：`box_recursive_lists`、`box_recursive_trees`、`box_value_semantics`）、`dyn Trait`（4：`dyn_trait_advanced`、`dyn_trait_basic`、`dyn_trait_eq_panic`、`dyn_trait_value_semantics`）、`ffi_demo`（FFI，1）、`match_range_patterns`/`match_struct_patterns`（2）。
- `python3 tests/stability_smoke.py`：**44 cases, 0 failures**。
- `./build/hydrogen fmt --check --quiet`：通过（全部 `.hydro` 可解析/已格式化）。
- `X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py`：**ALL CHECKS PASSED**。
- `python3 tests/x64_large_frame_diff.py`：**cases=20 failures=0**。
- `python3 tests/windows/run_windows_tests.py`（本地，无 `--host`）：**174 passed, 0 failed**；Windows 目标仍拒绝 `test` 模式（`cli/test-diagnostic` 通过）且 PE 结构检查未受线程/Channel 改动影响。
- `bash tests/run_sanitizers.sh`：通过（sanitized 编译器下前端/native/管线扫描 + x64 套件），x64 **157/157**，无 ASan/UBSan 报告。

### 17.5 剩余限制与注意

- 仍为清晰 `x64 backend:` NativeUnsupported：`Box<T>`、`dyn Trait`、FFI/`extern "C"`、范围模式、结构体模式（语言层已实现但 x64 未支持）、TCP/DNS（已由并行任务完成，见 §18）、多态递归深度/实例化上限；Windows 目标上的线程/Channel/JoinHandle/test 模式（设计如此）。
- 线程栈固定 1 MiB、无 guard page/栈溢出检测；bump 分配器不回收，线程栈与队列节点在进程退出前不释放（与 ARM64 一致，已 join 线程的栈有意不 munmap，因为子线程发布 `done=1` 后仍可能执行唤醒与 exit 的几条指令）。
- 无 detach、取消、超时等待或 channel select；Channel 单 `seq` futex 字导致唤醒所有等待者（惊群无害）；队列节点每值一个 16 字节节点（有界满时 `try_send` 的节点被放弃，bump 分配器不回收）。
- FS 基址由线程运行时独占（主线程 0、worker 为 `ThreadState*`），不提供其他 TLS 变量；其他运行时模块与代码生成不写 FS/GS。
- **合并 main 后复测（2026-12-19，含游戏 profile 与 x64 聚合实参共享）**：`run_tests` **410/0**、`native_diff` **271/271**、x64 套件 **158/158**（134 正向/panic + 3 unsupported + 24 CLI/ELF，含新增 `recursive_array_args`）、语料 **157 = 182 匹配 / 10 不支持 / 0 失败**、stability 44、games 38、windows 本地 174、fmt pass；聚合实参共享（见 §15/CHANGELOG）后 x64 线程/Channel/test 语义不变。
- 验证局限：本工作树所有 x64 运行验证均在 ARM64 Linux 主机 + `qemu-x86_64-static` 上完成；`win` 主机关机，未做真实 x86-64 裸机/WSL 验证；裸机 x86-64 的 `arch_prctl`/FS 与 clone/futex 行为依据 Linux x86-64 ABI 实现与 qemu 验证，未在真实 x86-64 硬件上复测。

## 18. 阶段三 e 实施状态：TCP/DNS/IPv6 网络（0.5.0-dev）

> 本节记录阶段三 e 的 TCP/DNS/IPv6 网络增量。改动集中在 `src/x64_runtime.cpp`（新增 `emitX64NetRuntime`，仅 Linux 目标发射）、`src/x64_codegen.cpp`（`tcp_*` 六个内置函数接线 + Windows 目标清晰拒绝）、`tests/x64/**`（原 `unsupported/tcp.hydro` 转正并新增 14 个正向夹具）、`tests/x64/run_x64_tests.py`（mock DNS 与 `.dns`/`.env` 夹具支持）与本文件。`src/native_*`（ARM64 后端）、`src/x64.*`、`src/x64_win.cpp`、`src/pe64.*`、解析/语义分析、Windows 代码生成逻辑均未改动。§15.2 中“TCP/DNS（`tcp_*`）保持 NativeUnsupported”的限制由本节解除；其余限制（`Channel`/线程/`JoinHandle`、FFI/`extern "C"`、`test` 模式、范围/结构体模式、x64 的 `Box`/`dyn Trait` 代码生成等）保持不变。

### 18.1 运行时（`src/x64_runtime.cpp` 的 `emitX64NetRuntime`）

- 逐函数移植 ARM64 `src/native_rt_net.cpp`（接口契约见 `src/native_rt_net.hpp`），标签、ABI、语义与错误文本同名同义：
  - 公开：`h_rt_tcp_listen(RDI=port) -> Result<Int,String>`；`h_rt_tcp_accept(RDI=fd)`；`h_rt_tcp_read(RDI=fd, RSI=maxBytes) -> Result<String,String>`；`h_rt_tcp_write(RDI=fd, RSI=data) -> Result<Unit,String>`；`h_rt_tcp_close(RDI=fd)`；`h_rt_tcp_connect(RDI=host String, RSI=port) -> Result<Int,String>`。Result 为 16 字节 `[tag,payload]` 块（tag 0 Ok/1 Err）；H 调用约定为 §3（RDI/RSI/RDX/RCX/R8/R9），第二整数返回值经 RDX。
  - 内部 helper 同名：`h_rt_tcp_make_block/_make_err1/_errno_msg/_make_errno/_str_from_buf/_parse_host/_memeq/_memeq_ci/_memcpy/_memzero/_parse_ipv4/_hexval/_parse_ipv6/_add_cand/_prepare_host/_connect_candidates/_read_file/_getenv/_dns_config/_hosts_lookup/_dns_build_query/_dns_name/_dns_exchange_tcp/_random_id/_dns_exchange/_dns_parse/_dns_resolve`。
  - 数据标签同 `h_net_*`（错误前缀/文本、`/etc/hosts`、`/etc/resolv.conf`、`/proc/self/environ`、`H_RESOLV_CONF`、`H_DNS_PORT`、`nameserver`、回环地址、errno→strerror 表）。
- 纯 Linux x86-64 系统调用（系统调用号与寄存器：第 4 参数 R10；`syscall` 破坏 RCX/R11）：`socket`/`connect`/`bind`/`listen`/`accept`/`sendto`/`recvfrom`/`setsockopt`/`ppoll`/`openat`/`read`/`close`/`getrandom`/`clock_gettime`/`getpid`；无 libc、无 getaddrinfo/解析库。核心运行时只调用既有 `h_rt_alloc`/`h_rt_str_concat`/`h_rt_i64_to_str`。
- 语义/文本（与 ARM64 一致）：
  - `tcp_listen`：端口 `0..65535`（否则 `Err("invalid port")`）；`socket(AF_INET, SOCK_STREAM)` + `SO_REUSEADDR`（失败忽略）+ bind `0.0.0.0:port` + `listen(fd,128)`；失败 `Err("socket: …"/"bind: …"/"listen: …")` 并在 bind/listen 失败时关闭 fd。
  - `tcp_connect`：端口越界 `Err("connect: invalid port")`；host 规范化（去 `[]`、ASCII 小写、去一个尾随 `.`、长度 1..255、可打印 ASCII）并分类：IPv4 字面量、IPv6 字面量（含 `::` 压缩与内嵌点分四段）、`localhost` → `[127.0.0.1, ::1]`、主机名（`/etc/hosts` 按文件顺序优先，再 DNS）。规范/语法/DNS 失败统一 `Err("connect: cannot resolve host <原 host>")`；候选按序 connect，全失败报最后一个 connect errno 的 `Err("connect: <strerror>")`（socket 错误仅在尚无错误时记录；无 errno 默认 ECONNREFUSED）。
  - `tcp_read`：`maxBytes <= 0` → 4096，上限 1 MiB；单次 `recvfrom`（EINTR 重试）；EOF → `Ok("")`；错误 `Err("read: …")`。
  - `tcp_write`：`sendto(MSG_NOSIGNAL)` 循环写完（部分写继续、EINTR 重试、返回 0 结束为 Ok、空串不 syscall）；错误 `Err("write: …")`（对端已关闭为 `write: Broken pipe`，不触发 SIGPIPE）。
  - `tcp_close`：`close`；错误 `Err("close: …")`；`tcp_accept` 错误 `Err("accept: …")`。
  - DNS 策略：`H_RESOLV_CONF`（经 `/proc/self/environ` 读取；设置时权威、无 nameserver 不回退）；否则 `/etc/resolv.conf`（最多 2048 字节；注释/空白/`nameserver` 最多 4 个，IPv4 或带/不带 `[]` 的 IPv6；其它关键字忽略）；缺失或无 nameserver 时回退 `127.0.0.1` 与 `8.8.8.8`；`H_DNS_PORT` 覆盖所有 nameserver（含 TCP 回退）的端口（默认 53，非法值忽略）。查询：RD=1 单问题，随机 ID（`getrandom`，回退时钟/pid），A 先于 AAAA；连接式 UDP socket + `ppoll` 1 s 超时、每服务器 2 次发送尝试、丢弃 <12 字节或 ID 不匹配的响应（最多收 4 次）；TC 位置位时同一服务器 DNS-over-TCP（2 字节长度、`SO_RCVTIMEO` 1 s、响应截断至 4096）；名称解码支持压缩指针（16 跳/255 字节/边界检查/小写化）、CNAME 链最多 8 跳（重扫答案区），仅接受当前目标名且 IN 类 A(4)/AAAA(16)；NXDOMAIN 终止；A 查询无任何服务器应答时跳过 AAAA；候选顺序 A 后 AAAA。
  - errno 文本表与 ARM64 完全相同（如 9 `Bad file descriptor`、32 `Broken pipe`、98 `Address already in use`、104 `Connection reset by peer`、111 `Connection refused`），未知 errno 为 `Unknown error <N>`。
- 与 ARM64 实现的有意/已知差异：
  - **每个 `tcp_connect` 入口清零工作区候选计数**（`ws+kOffCands`）。ARM64 版本未清零该栈上字段：同进程内多次 `tcp_connect` 会在上一次调用的候选后继续追加（`add_cand` 读到非零计数；达到 16 上限后静默丢弃新候选），导致后续主机名解析失败仍可能沿用旧候选报告 `connect: Connection refused`/`ok`（实测 ARM64 如此，C++ 参考运行时无此行为）。x64 每次解析使用全新工作区（确定性、与参考运行时一致）；单次连接/独立进程夹具与 ARM64 逐字节一致。
  - 其余按 ARM64 实际代码精确移植，包括主机名“纯数字”检查的实际分支顺序：循环遇到 `< '0'` 的字节（含 `.`）即提前跳到 hostname 校验，因此 `999.1.1.1`/`1.2.3`/`1.2.3.4.5` 等非合法 IPv4 字面量仍作为主机名进入 `/etc/hosts`+DNS 流程，而纯数字（如 `1234`）立即失败（与 `native_rt_net.hpp` 注释“纯数字/点立即失败”的描述不同，以实际 ARM64 代码行为为准；`tcp_numeric_hosts` 夹具在 `H_RESOLV_CONF` 指向缺失文件时验证两侧一致）。
  - `tcp_listen` 仍仅 IPv4 `0.0.0.0`；IPv6 仅客户端 connect；其它限制同 `native_rt_net.hpp`（无 TLS、无搜索域展开、无 DNS 缓存、顺序 DNS 查询等）。
- Windows 目标：`emitX64NetRuntime` 仅在 `target != X64Target::Windows` 时发射；Windows 目标不生成任何网络运行时或 Linux syscall helper。

### 18.2 代码生成（`src/x64_codegen.cpp`）

- `evalBuiltinCall` 新增 `tcp_listen(port)`、`tcp_accept(fd)`、`tcp_read(fd, maxBytes)`、`tcp_write(fd, data)`、`tcp_close(fd)`、`tcp_connect(host, port)`：求值顺序/参数个数与 ARM64 `native_codegen.cpp` 相同（两参数形式先求值 fd/host 存栈槽，再求值第二参数并装入 `RSI`，首参数装入 `RDI` 后调用 `h_rt_tcp_*`）；Result 布局/类型由既有 `Result<T,String>` 代码生成处理。
- Windows 目标在代码生成期以清晰诊断拒绝：`x64 backend: builtin 'tcp_<name>' is not supported by the x86_64-windows target yet (planned for W3)`，不写输出文件（Winsock W3 仍属未来）；手动验证 `tcp.hydro`/`tcp_dns_a.hydro` 在 `--target=x86_64-windows` 下均为该诊断且无 `.exe` 产物，而 `--target=x86_64-linux` 正常产出 ELF。

### 18.3 测试与夹具（`tests/x64/**`、`tests/x64/run_x64_tests.py`）

- 删除不支持负例 `tests/x64/unsupported/tcp.{hy,err}`，转为正向夹具 `tests/x64/tcp.hydro`（`tcp_listen(0)` → `ok`）；`tests/x64/unsupported/` 现保留 4 个负例（`channel`、`extern`、`polymorphic_recursion`、`thread_handle`）。
- TCP 正向夹具共 15 个（`tcp.hydro` 由原负例转正 + 14 个新增）；`.out` 均由 ARM64 原生后端在同环境下实际运行采集，并在 `--target=x86_64-linux` + qemu 下逐字节比对 stdout/exit/stderr 一致：
  - `tcp.hydro`：`tcp_listen(0)` → `ok`。
  - `tcp_loopback.hydro`：重复 listen（`bind: Address already in use`）、`connect("localhost")`、accept、write 11 字节、分块 read（5 + 余下）、对端关闭后 EOF `Ok("")`、空 write、close；关闭监听后同端口重新 listen、`connect("127.0.0.1")`、服务端写客户端读、`tcp_read(fd, 0)`（映射 4096）。
  - `tcp_bulk.hydro`：32 KiB 写入（`repeat` 构造）、4096 字节分块循环读到 EOF、累积比对与长度、EOF、关闭。
  - `tcp_peer_closed.hydro`：对端关闭后第一次 write 成功、read EOF，随后 write 返回 `write: Broken pipe`（`MSG_NOSIGNAL`，进程不被 SIGPIPE 杀死）。
  - `tcp_errors.hydro`：端口越界文本、IPv4/IPv6 完整/方括号/映射形式的 refused、非法 host（空格/空串/非法 IPv6/双 `::`/未闭合括号/方括号 IPv4/纯数字）解析错误、重复 listen、已关闭/非法 fd 的 accept/read/write/close 错误。
  - `tcp_numeric_hosts.hydro` + `.env`（`H_RESOLV_CONF=no_such_resolv.conf`）：`999.1.1.1`、`1.2.3`、`1.2.3.4.5`、`1.2.3.999`、`1..2`、`1234`、`999.` 的确定性解析失败（不依赖宿主 DNS）。
  - `tcp_resolv_missing.hydro` + `.env`、`tcp_resolv_empty.hydro` + `.env`：`H_RESOLV_CONF` 指向缺失文件/空文件（scratch 预创建 `empty_resolv.conf`）时主机名解析立即失败（权威、无回退）。
  - `tcp_dns_a.hydro`、`tcp_dns_cname.hydro`、`tcp_dns_multi.hydro`、`tcp_dns_tc.hydro`、`tcp_dns_retry.hydro`、`tcp_dns_v6.hydro`、`tcp_dns_errors.hydro`（各配空 `.dns` 标记）：回环 mock DNS（UDP+TCP 同端口）下 A 记录、大小写/尾点归一化、单跳/两跳 CNAME 链、TC→DNS-over-TCP 回退、错误 ID 丢弃重试（约 1 s 后成功）、AAAA `::1`（连接关闭端口 → `connect: Connection refused`）、NXDOMAIN/未知名/截断答案（`cannot resolve host`）。
- `tests/x64/run_x64_tests.py`：新增 `MockDnsServer`（127.0.0.1 上 UDP+TCP 同临时端口；按查询名/qtype/传输返回 A/AAAA/CNAME/TC/NXDOMAIN/错误 ID/截断答案）；`.dns` 夹具启动 mock 并注入 `H_RESOLV_CONF=<scratch>/mock_resolv.conf`（含注释/`search`/`options` 行与 `nameserver 127.0.0.1`，覆盖配置解析）+ `H_DNS_PORT=<port>`；`.env` 支持 `KEY=VALUE` 额外环境变量；scratch 预创建 `empty_resolv.conf`。既有夹具环境不变。
- 夹具使用固定回环端口 39311–39322（串行运行，无外部网络）。

### 18.4 验证

- `make clean && make -j4`：成功，`-Wall -Wextra` **0 警告**。
- `python3 tests/run_tests.py`：**402 passed, 0 failed**；`python3 tests/native_diff.py --write-report`：**267/267 passed, 0 failed**（仅时间戳/耗时报告 churn，已恢复 `tests/native_diff_report.md`）。
- `python3 tests/x64/run_x64_tests.py`：**152 passed, 0 failed**（131 个正向/panic 夹具 + 4 个不支持负例 + 17 项 CLI/ELF 检查；阶段三 e IO/JSON 基线 138 = 116+5+17）。
- `python3 tests/x64_corpus_audit.py`：**total=153 matched=125 unsupported=28 failures=0**（语料无 TCP 用例，与基线一致）。
- `python3 tests/stability_smoke.py`：**44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py`：**ALL CHECKS PASSED**；`python3 tests/x64_large_frame_diff.py`：**cases=20 failures=0**。
- `python3 tests/windows/run_windows_tests.py`（本地）：**174 passed, 0 failed**（真实 Windows 主机 `win` 按用户要求关机，未尝试远程运行）。
- `bash tests/run_sanitizers.sh`：通过；x64 夹具 **152/152**，无 ASan/UBSan 报告。
- 语义差分（未提交临时程序，ARM64 原生 vs x64+qemu，逐字节）：`/etc/hosts` 与 mock DNS 解析、CNAME/TC/错误 ID/NXDOMAIN/截断、IPv4/IPv6 字面量与 `localhost`、EOF/分块读写/大块写、对端关闭 `Broken pipe`、非法端口/host/fd 错误文本全部一致。真实 x86-64 主机验证未做（`win` 关机；交叉验证在 ARM64 主机 + `qemu-x86_64-static`）。

- **合并 main 后复测（2026-12-19，线程/Channel/TLS/test、游戏 profile、聚合实参共享与迭代器协议）**：`run_tests` **513/0**、`native_diff` **349/349**、x64 套件 **251/251**（212 正向/panic + 1 unsupported + 14 FFI 检查 + 24 CLI/ELF）、语料 **182 = 182 匹配 / 10 不支持 / 0 失败**、stability 44、games 38、windows 本地 174、fmt pass；Windows 目标仍以 W3 明确诊断拒绝 `tcp_*` 且不发射 Linux 网络辅助代码。

## 19. 阶段三 e 实施状态：C/C++ FFI（`extern "C"`）与动态 ELF64（0.5.0-dev）

> 本节记录阶段三 e 的 FFI 增量。改动集中在 `src/x64.hpp` / `src/x64.cpp`（动态 ELF64 构建器、PLT/GOT、`jmpIndirect` 编码）、`src/x64_codegen.hpp` / `src/x64_codegen.cpp`（`extern "C"` 调用求值、System V x86-64 参数/返回 ABI、FFI 运行时 helper、signature/DSO 校验接线）、`src/main.cpp`（把 `--include`/`--link`/`--ffi-abi`/搜索路径透传给 `X64Codegen`；ARM64 逻辑等价前移）、`src/native_ffi.cpp`（仅 `standardLibraryDirs()` 追加 `/usr/lib/x86_64-linux-gnu`、`/lib/x86_64-linux-gnu`，AArch64 路径保持在前）、`tests/x64/**`、`tests/x64/run_x64_tests.py`、`tests/x64_corpus_audit.py` 与本文件。`src/x64_runtime.*`、`src/x64_win.cpp`、`src/pe64.*` 未改动；ARM64 后端（`src/native_*` 其余文件）语义/输出不变。§14/§15/§17 中“FFI/`extern "C"` 不支持”的限制由本节解除；剩余限制见 §19.6。

### 19.1 动态 ELF64 构建器（`src/x64.*`）

- **触发条件**：程序中存在至少一个 `extern "C"` 声明时进入 FFI 模式（与 ARM64 一致），由 `Asm::buildDynamicElf("h_ffi_entry", opts)` 输出动态链接的非 PIE `ET_EXEC`；没有 `extern` 的程序继续走 `buildElf("_start")` 的两段式静态 ELF，不发射任何 FFI helper/全局/动态表。改动前后无 extern 的 `tests/x64/hello.hydro` 产物 SHA-256 逐字节相同；`buildElf` 只把 fixup 回填循环抽成共享的 `patchFixups(codeBase, dataBase)`（语义不变）。
- **镜像布局**（`loadBase=0x400000`、`pageAlign=0x1000` 与静态路径一致）：ELF64 头 + 6 个程序头（`PT_PHDR`、`PT_INTERP`、`PT_LOAD R|X`、`PT_LOAD R|W`、`PT_DYNAMIC`、`PT_GNU_STACK`），代码紧接程序头之后（`codeFileOff=0x190`，`codeBase=0x400190`），RW 段按 4 KB 页对齐；无 section 头。
- **PT_INTERP**：`/lib64/ld-linux-x86-64.so.2`（x86-64 glibc 标准解释器路径），字符串放在 RW 段并由 `PT_INTERP` 指向。
- **PT_DYNAMIC**（顺序与 ARM64 构建器一致，按 x86-64 语义适配）：`DT_NEEDED`（每个解析后的库；默认追加 `libc.so.6`、`libm.so.6`）、`DT_RUNPATH`（有定位到的用户库时，冒号连接的绝对目录）、SysV `DT_HASH`、`DT_STRTAB`/`DT_SYMTAB`/`DT_STRSZ`/`DT_SYMENT=24`、`DT_PLTGOT`、`DT_PLTRELSZ`/`DT_PLTREL=DT_RELA(7)`/`DT_JMPREL`（有导入时）、`DT_FLAGS=DF_BIND_NOW`、`DT_FLAGS_1=DF_1_NOW`、`DT_BIND_NOW`、`DT_NULL`。
- **GOT / `.rela.plt` / PLT**：GOT 放在 RW 段（程序自身数据之后）：3 个保留槽（`DT_PLTGOT` 指向其首址）+ 每导入符号一个 8 字节槽。`.rela.plt` 每项 24 字节：`r_offset = GOT 槽虚址`、`r_info = (symidx << 32) | R_X86_64_JUMP_SLOT(7)`（`symidx = i+1`，`.dynsym[0]` 为 null 项，其余 `STB_GLOBAL|STT_FUNC`/`SHN_UNDEF`）、`r_addend = 0`。因启用 eager 绑定（`DF_BIND_NOW`/`DF_1_NOW`/`DT_BIND_NOW`），`ld.so` 在入口前把所有 GOT 槽写成解析后的绝对地址，无需 lazy resolver 桩、也不依赖 `GOT[1]/GOT[2]`。PLT 桩为 16 字节槽：`jmp qword ptr [rip + got_slot]`（`FF 25 rel32`）+ NOP 填充，标签 `h_plt_<symbol>`（由共享 `ffiPltLabel` 生成），调用点 `call h_plt_<symbol>`；`src/x64.*` 为此新增 `Asm::jmpIndirect(Mem)`（`FF /4`）与 `Asm::buildDynamicElf`，`Rip32` fixup 同时支持代码/数据标签。
- **DSO 解析与校验复用共享代码**：`parseFfiHeaders`、`checkFfiSignature`、`parseFfiAbiOverrides`、`resolveFfiLibraries`、`validateFfiSymbols`（`src/native_ffi.cpp`）。`--link` 标准映射（`c`/`m`/`stdc++`/`gcc_s`/`pthread`/`dl`/`rt` 与 `-l<name>`）及用户 `.so`/路径定位、SONAME→`DT_NEEDED`、库目录→`DT_RUNPATH`、`.dynsym` 符号校验与错误文本与 ARM64 相同；缺失符号为 `CompileError`：`extern "C" function '<name>' is not defined by the linked libraries (searched: ...)`（带 H 源位置，exit 1 且不写二进制）。为让 x86-64 主机（以及本 ARM64 主机上的交叉校验）都能定位 libc/libm，`standardLibraryDirs()` 同时搜索 AArch64 与 x86-64 multiarch 目录；校验只看符号名/SONAME，与库的目标架构无关。
- **Windows 目标**：`--target=x86_64-windows` 仍以既有诊断 `extern "C" functions / FFI are not supported by the x86_64-windows target yet` 拒绝（exit 1、无 `.exe`、不生成 PE 动态导入），PE64 路径与 `tests/windows` 保持原样。

### 19.2 System V x86-64 ABI 与代码生成（`src/x64_codegen.cpp`）

- **参数分类**（与 ARM64 的两类独立计数一致）：非 Float（`Int`/`Bool`/`String`/指针）依次进 `RDI, RSI, RDX, RCX, R8, R9`，第 7 个起进栈；`Float`（C `double`）依次进 `XMM0..XMM7`，第 9 个起进栈。栈参数按声明顺序写入 8 字节槽（`[RSP+0]` 为第一个栈参数），整个栈参数区向上取整到 16 字节，保证 `call` 前 `RSP % 16 == 0`；`call` 压入返回地址后被调方在 `[rsp+8]` 看到第一个栈参数。**x64 支持任意多个整数/Float 参数**（ARM64 目前仍拒绝 >8；x64 是 X11 等后续能力的基础）。
- **求值与暂存**：参数从左到右求值，先存入 8 字节帧槽：`String` 调 `h_rt_str_to_cstr` 得到 NUL 结尾副本；`Float` 保留位模式；`Unit`/`Never` 置 0。随后把栈参数拷到调用栈参数区，`h_rt_ffi_enter` 切换 FS，再装载寄存器参数并 `call` PLT 桩，`h_rt_ffi_leave` 恢复 FS，最后回收栈参数区。
- **返回处理**（与 ARM64 逐条对齐）：
  - `Int`：`s32` → `movsxd rax, eax` 符号扩展；`u32`/`bool` → `mov eax, eax` 零扩展；`s64`/`u64`/`raw` → 原样 64 位。
  - `Bool`：`bool`/`int`/`raw` 结果按低 32 位判零（`mov eax,eax; test rax,rax; setne al; movzx rax,al`）；`s64`/`u64` 按完整 64 位判零（`cAbiIsWideInt`）。自定义 DSO 夹具验证了返回 2 → `true`、高 32 位为 1 而低 32 位为 0（`0x100000000`）→ `false`。
  - `Float`：C `double` 在 `XMM0`，与 H 表示一致，原样保留位模式。
  - `String`：C `char*` 为 NULL → 空 H 字符串（静态 `""` 的 `label+8`），否则 `RDI=rax; call h_rt_cstr_to_str` 复制 NUL 前字节为 H String（`h_rt_cstr_to_str` 复用 `src/x64_runtime.cpp` 既有实现）。
  - `Unit`：忽略 C 返回值，`rax=0`。
- **C ABI 元数据优先级**：`--ffi-abi name=kind` > `hydrogen.toml [ffi.abi]` > `--include` 头文件可映射原型 > 内置表（`strlen` u64、`atoi/abs` s32、`sin/cos` f64 等）> H 声明默认（`Int`→raw、`Float`→f64、`Bool`→bool 归一化、`String`→cstr、`Unit`→void）。全部复用共享代码，冲突/不兼容诊断文本与 ARM64 相同（如 `has C ABI return metadata that conflicts with its Hydrogen return type (use --ffi-abi name=kind to override)`）；头文件原型不兼容抛 `CompileError`（含 C 规范化签名与头文件位置，无 `x64 backend:` 前缀，与 ARM64 相同）；`--include` 缺失报 `x64 backend: extern function '<name>' requires at least one header (...)`；`-l` 找不到库/静态库报 `x64 backend: native FFI: ...`（内层文本与 ARM64 相同）。
- **未调用/未导入**：只有实际被调用的 extern 才登记 PLT 导入并参与符号校验（与 ARM64 一致）；`extern` 用作函数值仍清晰拒绝（`extern "C" function '...' as a value is not supported by the x64 backend yet`）。

### 19.3 FFI 运行时 helper 与 FS/TLS 桥（`emitFfiRuntime`，仅 FFI 模式发射）

- `h_rt_str_to_cstr(RDI=H String) -> RAX=char*`：H 字符串长度在 `[ptr-8]`、不保证 NUL 结尾（concat/slice 只分配 `len+8`），分配 `len+1` 字节 bump 内存、逐字节复制并补 NUL；空 H 指针按空串处理；副本归 H 堆所有（C 不得 `free`）。
- FS 基址桥（与 ARM64 的 `TPIDR_EL0` 方案对应）：H 线程运行时用 FS 基址区分主线程（0）与 worker（`ThreadState*`），而 `emitX64Start` 的 `_start` 会 `arch_prctl(ARCH_SET_FS, 0)`。动态 ELF 入口改为 `h_ffi_entry`：先 `arch_prctl(ARCH_GET_FS)` 把 `ld.so` 安装的 glibc TCB 存入全局 `h_ffi_tcb`，再跳 `_start`；每次 C 调用前 `h_rt_ffi_enter` 把当前 FS（主线程为 0）存入 `h_ffi_prev_state` 并 `ARCH_SET_FS` 切到 TCB，调用后 `h_rt_ffi_leave` 恢复并保留 `RAX`/`XMM0` 返回值。这样 `getenv`/`strerror` 等依赖 glibc TLS/`errno` 的函数可用，同时 H 的 `h_rt_panic`/线程状态判定不受影响（`tests/x64/ffi_string.hydro` 与 `ffi_dso.hydro` 验证）。
- 全局 `h_ffi_tcb`、`h_ffi_prev_state` 与上述 helper 只在 FFI 模式发射，静态产物不变。

### 19.4 测试与夹具（`tests/x64/**`、`run_x64_tests.py`、`x64_corpus_audit.py`）

- `tests/x64/unsupported/extern.{hy,err}` 转为正向夹具 `tests/x64/extern.hydro`（`.flags: --include stdlib.h`，`.out: 3`）；`tests/x64/unsupported/` 仅剩 `polymorphic_recursion`。
- 系统 libc/libm 正向夹具（`tests/x64/*.hydro` + `.flags`，由 `test_positive` 自动构建/检查/运行）：
  - `extern.hydro`：`abs(-3)`（头文件 `int abs(int)` → s32）。
  - `ffi_libc.hydro`：`strlen`（String 参数/`size_t` u64）、`atoi`/`abs`（s32）、`labs`（s64）、`strcmp`/`strncmp`（String 多参数 + s32）、H 运行时拼接产生的非 NUL 字符串与 UTF-8 字符串的 `char*` 转换。
  - `ffi_float.hydro`：`sin`/`cos`/`sqrt`/`pow`/`fabs`/`floor`/`ceil`（内置表 f64）与 `fma`/`ldexp`（未登记符号按默认 double；`ldexp` 混合 Float+Int 寄存器分类）。
  - `ffi_string.hydro`（+`.env` 设 `HFFI_PROBE_VAR=hello world`）：`strerror` 返回 C 字符串、`getenv` 命中与 NULL（→空串）、拼接字符串长度。
  - `ffi_abi_override.hydro`：`--include stdlib.h --ffi-abi atoi=u32` 覆盖头文件/内置表 → `atoi_u32=4294967256`。
- 自定义 DSO 夹具目录 `tests/x64/ffi/`：
  - `ffi_dso.s`：手写 x86-64 System V 汇编（无 libc、无重定位；整数函数用 32 位运算以复现 C `int` 返回高 32 位清零），经交叉 `as`/`ld` 一次性构建为已提交的 `libhffi_dso.so`（带 `DT_SONAME=libhffi_dso.so`）与 `libhffi_dso_nosoname.so`（无 SONAME）；测试期不需要 C 编译器、链接器或网络。`ffi_dso.h` 给出全部 C 原型（并声明未实现的 `hf_declared_only`）。
  - `ffi_dso.hydro`：`--include ffi_dso.h --link libhffi_dso.so`，覆盖头文件 ABI 推断（int→s32、unsigned int→u32、long long→s64、size_t→u64、double→f64、bool→bool、`const char*`→cstr、void→void）、负数、`utf8`/拼接 String 参数、C 字符串返回与 NULL、Bool 归一化（含低 32 位规则）、`Unit`、混合整数/浮点寄存器、6 个整数参数、10 个整数参数（4 个栈参数）、9 个 double 参数（1 个栈参数）、7 整数 + 9 double 的混合栈参数顺序（`[rsp+8]`/`[rsp+16]`）。
  - `ffi_override.hydro`：头文件声明 `int hf_neg(int)` + `--ffi-abi hf_neg=u32`（CLI 覆盖头文件 → `4294967422`），`hf_add` 仍用头文件 s32（`-17`）。
  - `ffi_missing.hydro` + `.err`：调用头文件声明但 DSO 未定义的 `hf_declared_only` → `extern "C" function 'hf_declared_only' is not defined by the linked libraries (searched: libhffi_dso.so (...), libc.so.6, libm.so.6)`，exit 1 且无二进制。
  - `ffi_bad_sig.hydro` + `.err`：H `Int` 参数对 C `double` → `parameter 1 has Hydrogen type 'Int', which is not compatible with C type 'double' in header prototype 'double hf_scale(double, double)'`（`CompileError`）。
  - `.flags` 中的 `{FFI_DIR}` 由 `tests/x64/run_x64_tests.py` 替换为绝对夹具目录。
- `tests/x64/run_x64_tests.py`：
  - `test_positive` 支持 `.flags`，按源码是否含 `extern "C"` 选择 `check_x64_elf`（静态）或新的 `check_dynamic_x64_elf`；动态夹具在 qemu 下运行时把 `QEMU_LD_PREFIX` 指向检测到的 x86-64 sysroot（`$X64_SYSROOT` 或 `/tmp/x64tools/x86root`；x86-64 主机直接运行系统 ld.so/libc）。
  - `parse_dynamic_x64_elf` 独立解析并校验：`ET_EXEC`/`EM_X86_64`、恰好 2 个 `PT_LOAD`（R|X + R|W）与页对齐同余、入口在 R|X 内、6 个程序头、`PT_PHDR`、`PT_INTERP == /lib64/ld-linux-x86-64.so.2`、`PT_DYNAMIC`（R|W）、`PT_GNU_STACK`（R|W）、`DT_HASH`、`DT_STRTAB`/`DT_STRSZ`/`DT_SYMTAB`/`DT_SYMENT=24`、`DT_NEEDED` 含 `libc.so.6`/`libm.so.6`、eager 绑定（`DF_BIND_NOW`/`DF_1_NOW`/`DT_BIND_NOW`）、`DT_PLTREL=7`、`DT_PLTGOT` 位于 RW 段、每个 `.rela.plt` 项为 `R_X86_64_JUMP_SLOT`、`r_addend=0`、GOT 槽 8 字节对齐且在 RW 段且不与 3 个保留槽重叠、符号项为 `STB_GLOBAL|STT_FUNC`/`SHN_UNDEF` 且名字非空。
  - `test_ffi`：运行 `tests/x64/ffi/*.hydro`（`.out` 正向 / `.err` 负向），外加检查：`ffi/dso-elf-metadata`（`DT_NEEDED == [libhffi_dso.so, libc.so.6, libm.so.6]`、`DT_RUNPATH == <fixture dir>`、17 个导入符号齐全）、`ffi/raw-default-abi`（无原型/无覆盖时 `hf_neg(7)=4294967422`、`hf_add(-20,3)=4294967279`）、`ffi/ffi-abi-s32-override`（显式 `s32` → `-7`/`-17`）、`ffi/dso-run-from-other-cwd`（从无关 cwd 经 `DT_RUNPATH` 运行）、`ffi/dso-no-soname-fallback`（无 SONAME 时 `DT_NEEDED` 取 basename + RUNPATH）、`ffi/link-m-mapping`（`--link m` → `libm.so.6`）、`ffi/missing-library`、`ffi/static-archive-rejected`、`ffi/include-required`、`ffi/windows-target-unsupported`。无 x86-64 sysroot 的交叉主机只做构建 + 动态 ELF 结构检查并打印跳过说明（不误报失败）。
  - 套件计数：**190 passed, 0 failed**（154 正向/panic 夹具 = 原 149 + 5 个系统 FFI 夹具；1 个 unsupported；14 项 FFI 检查 = 4 个 `tests/x64/ffi` 夹具 + 10 个专项；21 项既有 CLI/ELF 检查）。
- `tests/x64_corpus_audit.py`：语料 `ffi_demo` 解锁为匹配项；在 qemu 交叉运行时检测 x86-64 sysroot 并设置 `QEMU_LD_PREFIX`；无 sysroot 时动态产物计为 `skipped_dynamic`（不失败）。结果：**total=162 matched=149 unsupported=13 compiled_no_golden=0 failures=0**（基线 148 匹配 / 14 不支持；`ffi_demo` 由不支持转为匹配）。
- 本地运行环境说明：本工作树在 ARM64 Linux 主机 + `qemu-x86_64-static` 上验证；动态 FFI 夹具需要 x86-64 `ld.so`+libc，使用 `/tmp/x64tools/x86root`（Debian amd64 `libc6` 解包 + `lib64`/`lib` 符号链接，`X64_SYSROOT` 可覆盖）作为 `QEMU_LD_PREFIX`。该 sysroot 仅用于本地交叉运行，测试本身不联网、不需要外部工具链（`HYDROGEN` 构建在 `PATH=/nonexistent` 下完成）。

### 19.5 验证

- `make clean && make -j4`：成功，`-Wall -Wextra` **0 警告**。
- `python3 tests/run_tests.py`：**430 passed, 0 failed**（既有基线不变；`ffi_demo` 以 ARM64 原生路径照常通过）。
- `python3 tests/native_diff.py --write-report`：**286/286 passed, 0 failed**（仅报告时间戳/耗时 churn，已恢复）。
- `python3 tests/x64/run_x64_tests.py`：**190 passed, 0 failed**（见 §19.4）。
- `python3 tests/x64_corpus_audit.py`：**total=162 matched=149 unsupported=13 compiled_no_golden=0 failures=0**。
- `python3 tests/stability_smoke.py`：**44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py`：**ALL CHECKS PASSED**；`python3 tests/x64_large_frame_diff.py`：**cases=20 failures=0**。
- `python3 tests/windows/run_windows_tests.py`（本地）：**174 passed, 0 failed**（`cli/extern-rejected` 仍通过；`win` 主机关机，未做远程运行）。
- `bash tests/run_sanitizers.sh`：通过（含 x64 套件 **190/190**，无 ASan/UBSan 报告）。
- 额外手工烟测（未提交）：FFI 程序 `args()` 在动态 ELF 下仍读到 `argc/argv`（`argc=3`）；`--link` 相对路径 DSO 可定位；`hydrogen.toml` 的 `[ffi] includes/libs` + `[ffi.abi]` 在 x64 生效且 CLI `--ffi-abi` 覆盖之；`__errno_location()` 在 FS 桥下返回非空 TLS 指针；`hydrogen test --target=x86_64-linux` 的 FFI 测试块以 `HYDROGEN_QEMU`+`QEMU_LD_PREFIX` 运行通过；带 `--include/--link` 的无 extern 程序仍为逐字节相同的静态 ELF（无 `PT_INTERP`）。
- 顺带修复既有 `tests/x64/threads_shared.hydro` 的测试竞态（worker 在 `send` 后 `close`，主线程在 `join` 之前检查 `is_closed()`；重负载/sanitizer 下偶发 `closed=false`，原树与并行工作树均复现，普通编译器下 20 次运行失败 2 次；改为先 `h3.join()` 再打印，输出黄金不变，修复后 20/20 一致）。与 FFI 实现无关。
- 真实 x86-64 主机本地运行未做（`win` 主机按要求关机；本机为 ARM64 + qemu）。

### 19.6 限制与注意

- **仅主线程安全**：FFI 调用只保证主线程；`spawn` 出的 H worker 调用 C 时仍会切到主线程保存的 glibc TCB（`errno`/TLS 不按 worker 隔离，且全局 `h_ffi_prev_state` 不可重入），并发 FFI 调用不受支持（与 ARM64 相同）。
- 不运行 `__libc_start_main`/`atexit`/stdio flush/C++ 静态析构；`exit_group` 直接退出。`ld.so` 会在入口前运行依赖库的 `DT_INIT`/`INIT_ARRAY`（C++ 全局构造会执行），但析构不会执行。
- 类型边界同 ARM64：C `float`/`long double`/`__int128`、结构体/联合/枚举按值、C++ 引用、回调/函数指针、数据符号（`GLOB_DAT`/`RELATIVE` 重定位）、多返回值不支持；`--include` 解析为启发式扫描（宏生成原型如 `math.h` 的 `sin/cos` 依赖内置表/默认）。
- 可变参数：仅做头文件命名前缀校验（共享代码）；x64 **不设置 `AL`**（SysV 对可变参数函数要求 `AL` = 使用的向量寄存器数），因此直接把 H 调用接到 `printf` 等 C 变参函数不安全；应通过 `extern "C"` 包装层（同 ARM64 限制）。
- 动态产物为非 PIE `ET_EXEC`（固定 `0x400000`，与静态路径一致），不支持 PIE/ASLR 重定位；`DT_RUNPATH` 使用构建时绝对目录，不生成 `$ORIGIN`。
- `.dynsym` 仅含未定义函数导入（无导出/无版本符号）；DSO 符号校验只看符号名与 `DT_SONAME`，不校验目标架构/版本；交叉在 ARM64 主机上校验时使用宿主 `libc.so.6`/`libm.so.6` 的符号表（符号名与架构无关）。
- `tests/x64/ffi/*.so` 是已提交的 x86-64 夹具二进制（由 `ffi_dso.s` 用交叉 binutils 构建），仅在 x86-64 目标测试中使用；`--link stdc++` 等映射代码路径共享且已由 ARM64 测试覆盖，但本机无 x86-64 `libstdc++`，未做 x64 C++ 共享库端到端运行验证。
- 非 x86-64 主机上若既无 x86-64 sysroot 又用 qemu 交叉运行：FFI 夹具只做构建 + 动态 ELF 结构校验并跳过执行（打印 `note:`），语料审计对应项计入 `skipped_dynamic`；在 `X64_SYSROOT` 或 `/tmp/x64tools/x86root` 可用（或 x86-64 主机直跑）时执行完整比对。

## 20. 阶段三 e 实施状态：`Box<T>`/递归类型、`dyn Trait` trait 对象与 Int 范围/结构体模式（0.5.0-dev）

> 本节记录 x64 后端的语言特性补齐：内置 `Box<T>`（含递归类型）、`dyn Trait` trait 对象（动态分派、克隆、相等、格式化）以及 `Int` 范围/结构体模式。改动只集中在 `src/x64_codegen.cpp`；`src/x64_runtime.*`、`src/x64.*`、`src/x64_win.cpp`、`src/pe64.*`、`src/main.cpp`、ARM64 后端、解析/语义分析均未改动，也没有新增运行时标签（全部复用既有 `h_rt_alloc`/`h_rt_panic`/`h_rt_str_*`/`h_rt_float_to_str` 等）。§17.5/§18 中列出的 `Box<T>`/`dyn Trait`/范围模式/结构体模式 NativeUnsupported 限制由本节解除；剩余不支持为 FFI/`extern "C"` 与 `Iterator<T>` 协议（语料 5 个用例）。

### 20.1 `Box<T>` 与递归类型

- **表示（与 ARM64 一致）**：`Box<T>` 是 `h_rt_alloc(8)` 分配的 8 字节堆单元，`[0]` 存 payload 的普通 8 字节表示（Float 为位模式，Unit 为 0，结构体/枚举/数组/Map 为指针）。`Box::new` 在 `evalBuiltinCall` 实现：先求值 payload、对聚合 payload 深克隆（`maybeCloneValue`）后写入新单元；`Box::get()` 返回 payload 的深克隆（Float 从位模式转回 XMM0）；`Box::set(v)` 先求值接收者再求值 `v`、深克隆后写回单元，返回 Unit。方法路径与 ARM64 相同（`MethodKind::Builtin`）。
- **值语义**：`needsClone(Box)=true`；`emitCloneHelper` 的 Box 分支分配新 8 字节单元，对 payload 递归调用其 clone helper（标量直接拷贝）。因此 `let`/赋值/参数返回/结构体与枚举字面量/数组与 Map 元素/`filled_array`/闭包捕获/`const` 读取等所有既有拥有语义位置都会得到独立单元与深拷贝 payload；`get`+`set` 修改不会影响其它 Box 值（见夹具 `box_value_semantics`、`box_edge_cases`）。
- **相等与格式化**：`emitEqHelper` 的 Box 分支对两单元内 payload 调用 payload 的 eq helper（结构相等；Float 为有序相等，NaN != NaN）；`emitStrHelper` 的 Box 分支格式化为规范形式 `Box(<payload>)`，payload 可为 Int/Float/Bool/String/Unit/嵌套 Box/Option/枚举/结构体/数组/Map。
- **类型系统**：`checkValueType` 接受 `TypeKind::Box` 并递归校验 payload；Struct/Enum 检查维护活动类型集合（`typeKey`），使 `Option<Box<Node>>`、`Box<Option<Box<Tree>>>`、递归枚举、递归泛型结构体 `GNode<T>` 等通过 Box 闭合的递归类型在有限步内结束。`typeKey` 增加 `B[<payload>]`；clone/eq/str helper 队列按 `typeKey` 去重（先登记 label 再排队发射），递归类型的 helper 互相引用也能正常解析。
- **泛型与 trait**：`impl <T: Show> Show for Box<T>` 通过 `resolveTraitImpl` 的匹配规则（补充 `TypeKind::Box` 分支以绑定类型实参）找到实现；`Box<T>` 作为泛型函数/结构体/枚举实参、`const`、闭包捕获、模式绑定、`Option`/`Result` 的 `?`/`unwrap`/`map` 等路径均复用既有聚合处理。用户声明的 `struct Box<T>` 在 sema 层遮蔽内置 Box，x64 将其作为普通结构体处理（`box_shadow_struct` 夹具覆盖静态方法/自带 `get`/`set`/格式化/trait impl）。

### 20.2 `dyn Trait` trait 对象

- **表示（与 ARM64 一致）**：对象是 `h_rt_alloc(16)` 分配的 `[0]=vtable 指针, [8]=payload` 单元；vtable 为 `[0]=type id, [1]=clone thunk, [2]=eq thunk, [3]=str thunk, [4+i]=方法 i]`。type id 由 `dynTypeIdFor` 按 `typeKey`（结构类型含声明指针与类型实参）递增分配，同一具体 payload 类型在所有 coercion 点一致，不同类型不同。Float payload 以位模式存入 `[8]`。
- **coercion**：`evalExpr` 在入口识别 sema 标注的 `e->coerce_from`：临时按源类型求值（Float 位模式从 XMM0 搬到 RAX，Unit/Never 置 0），对需要克隆的聚合/Box/dyn 源深克隆以拥有 payload，再调用 `emitDynBox(from, dynT)` 构造 vtable（clone thunk：`needsClone(from)` 时用其 clone helper，否则 `h_dyn_identity`；eq/str thunk 分别由 `isDynComparable`/`isDynPrintable` 决定，不可用填 0；方法槽按 trait 声明顺序填入具体 impl 方法 label，Float 接收者用转发 thunk）。源类型已是同一 `dyn Trait` 时透传；payload 类型先经 `requireValueType` 校验（Windows 目标上含 Channel/JoinHandle 的 payload 仍给出清晰诊断）。该路径覆盖 let/赋值/参数/返回/结构体字段/枚举 payload/数组与 Map 字面量/`Option`/`Result`/`Box::new` 等所有期望类型位置。
- **动态分派**：`evalMethodCall` 的 `MethodKind::Trait` 分支在接收者为 `TypeKind::Dyn` 时调用 `emitDynMethodCall`：求值接收者与实参（与 ARM64 相同的从左到右顺序），取 payload 位模式作为第 0 个实参、参数类型按 trait 方法签名把 `Self` 替换为接收者 dyn 类型；参数按 x64 H 调用约定装入 RDI..R9 / XMM0..XMM7，超出部分留在 16 字节栈暂存区（与普通调用完全一致的布局，故 >6 整型/>8 Float 实参、默认方法、多 trait、同名方法、默认方法链式调用均工作）；方法指针从 vtable `[4+slot]` 读取后间接调用，返回 Float 保留在 XMM0。
- **Float 接收者转发 thunk**：具体 impl 方法以 `Float` 为 `self` 时，其 ABI 把 `self` 放在 XMM0 并使后续 Float 实参整体后移；而 trait 对象调用点把 payload 位模式放在首个整型实参寄存器。`emitDynMethodThunk` 按“trait 对象 ABI 入参（`[dyn, 其余实参]`）”保存实参，再按“具体方法 ABI（`[from, 其余实参]`）”重新暂存并装载寄存器后调用具体方法；>8 个 Float 实参的栈溢出位置同样正确（`dyn_trait_containers` 的 `manyf`/`as_dyn` 覆盖）。非 Float 接收者（Int/Bool/String/结构体等）ABI 一致，vtable 直接填具体方法 label。
- **共享 helper**：按需（首次涉及 dyn 类型时）在所有按类型 helper 之后发射 `h_dyn_identity(RDI=payload -> RAX=payload)`、`h_dyn_clone(RDI=obj -> RAX=新对象，调用 vtable[1] 深克隆 payload 后重新分配 16 字节单元)`、`h_dyn_eq(RDI=a, RSI=b -> RAX=0/1：type id 不同直接 0；相同则取 eq thunk，若为 0 则用静态字符串 `cannot compare trait objects: concrete payload type is not equality-comparable` 调 `h_rt_panic`（stderr `panic: ...`，退出码 101），否则调用 thunk)`、`h_dyn_str(RDI=obj -> RAX=String：str thunk 为 0 时返回静态字符串 `<unprintable>`，否则调用 thunk)`。helper 只使用 `h_rt_alloc`/`h_rt_panic`/静态字符串/既有字符串运行时，不发任何 Linux 系统调用，Windows PE 目标同样发射。
- **相等/格式化/克隆接线**：`evalCompare` 接受 `Box`/`Dyn` 操作数；`ensureEqHelper(Dyn)` 发射 `jmp h_dyn_eq` 的 helper，`ensureCloneHelper(Dyn)` 发射 `jmp h_dyn_clone`，`ensureStrHelper(Dyn)` 发射 `jmp h_dyn_str`；`emitValueToStr` 增加 Dyn（调用 `h_dyn_str`）并把 Box 并入聚合格式化路径。因为 vtable 的 str thunk 可能指向基础类型，`emitStrHelper` 补齐 Int/Float/Bool/String/Unit/Never 顶层分支（此前只有聚合类型会进入该 helper；例如 Int 尾跳 `h_rt_i64_to_str`、Float 尾跳 `h_rt_float_to_str`、String 直接返回 RDI、Unit 返回 `"()"`）。`isDynPrintable`/`isDynComparable` 逐字段递归（带活动集合防递归类型死循环），与 ARM64 一致：Function 字段可打印但不可比较，Channel/JoinHandle/Iterator 既不可打印也不可比较，dyn 字段视为可打印/可比较，因此 `WithFn` 经 str thunk 格式化为 `WithFn { f: <unprintable>, ... }`、`WithChan` 走 `<unprintable>`。
- **值语义**：`needsClone(Dyn)=true`，所以 `let`/赋值/返回/结构体与枚举/数组/Map/`Option`/`Result`/`Box<dyn>`/闭包捕获都会经 `h_dyn_clone` 复制对象并深克隆 payload（标量 payload 用 `h_dyn_identity`，String 共享不可变字节）；`Box<dyn Trait>` 由 Box clone helper 递归到 dyn clone；嵌套 dyn（payload 含 dyn 字段的结构体）由字段 eq/clone/str helper 递归处理；`Map`/`Array` 的相等与克隆经既有 eq/clone 回调接入 dyn helper。

### 20.3 Int 范围模式与结构体模式

- **范围模式**（`emitPatternMatch` 的 `IntRange`）：对 64 位有符号整数做边界比较——`lo..hi` 要求 `v >= lo && v < hi`，`lo..=hi` 要求 `v >= lo && v <= hi`，`..hi`/`..=hi` 只查上界，`lo..` 只查下界；使用 `range_has_lo`/`range_has_hi`/`range_inclusive`（Sema 已归一化）。`INT64_MIN`/`INT64_MAX` 边界、负数界限、嵌套在 Option/枚举 payload、or-模式组合、guard 均按 ARM64 语义生成。空/反向范围（如 `0..0`、`-1..-5`）由 sema 在代码生成前以 `range pattern has reversed or empty bounds` 拒绝（既有 `tests/compile_fail/match_range_*` 不受影响，两后端一致）；语法上单独的 `..` 不是合法模式（解析器要求至少一侧边界），开放范围用 `..hi`/`lo..`/`..=hi` 表达。
- **结构体模式**（`Struct`）：按 `structFieldTypes` 的声明字段顺序从结构体指针偏移 `i*8` 取字段到新栈槽并递归匹配（嵌套结构体/枚举/范围/字面量/绑定均递归）；Sema 已把 `..` 省略字段补为通配符并校验字段名/重复/`..`/别名类型名/泛型实参，故 `p->args` 与字段一一对应。`Empty {}`、泛型结构体（`Tagged<Int>`、`Wrap<Point>`）、类型别名模式名（`P2 { .. }`）、`origin: Point { .. }` 嵌套、or-模式中的结构体分支、guard、`if let`/`while let`（解析器脱糖为 `Match`）、单次求值 scrutinee 均工作。
- **guard/or/绑定顺序**：沿用既有 `evalMatch`——or-分支从左到右短路、首个匹配分支胜出（Sema 禁止 or 内绑定）；guard 只在模式匹配后求值一次，为假则跳到下一 arm；绑定槽位按字段/载荷顺序登记；未匹配兜底仍为 `non-exhaustive match` panic。

### 20.4 测试与夹具（`tests/x64/**`）

- **复制的语料夹具**（`.out`/`.exit`/`.err` 取自 `tests/run` 的 ARM64 golden，`dyn_trait_eq_panic` 的 `.err` 记为包含 `panic: ` 前缀的完整 stderr、`.exit` 为 101）：`box_recursive_lists`、`box_recursive_trees`、`box_value_semantics`（含 `.err` 的 `eprint: Box(3.5)`）、`dyn_trait_basic`、`dyn_trait_value_semantics`、`dyn_trait_advanced`、`dyn_trait_eq_panic`、`match_range_patterns`、`match_struct_patterns`（共 9 个）。
- **新增夹具**（`.out` 由 ARM64 原生后端在相同最小环境下运行采集，并与 `--target=x86_64-linux` + `qemu-x86_64-static` 的 stdout/stderr/exit 逐字节比对一致后落盘；均无 `.exit`/`.err`，即退出 0 且无 stderr）：
  - `box_edge_cases`：Float（NaN/±0.0）/String/Bool payload、`Box<Box<Int>>`、`Box<Option<Int>>`、`Box<Option<Box<Int>>>`、`Option<Box<T>>` 的 `?`/模式/`if let`、字段/数组/Map 中 `Box::set`、嵌套相等、`const`、`Box<Array>`/`Box<Map>`、`Box` trait impl、`str`/`format` 格式化。
  - `box_shadow_struct`：用户 `struct Box<T>` 遮蔽内置 Box 后的 `Box::new`/`get`/`set`/`with_tag`、字段访问、格式化与 trait impl。
  - `dyn_trait_containers`：dyn 位于数组/Map/Option/Result/`Box<dyn>`/泛型结构体/嵌套结构体；容器级 dyn 相等；`Box<dyn>` 值语义；Float 接收者默认方法（`scaled`/`add`/9 个 Int 实参的 `many`、10 个 Float 实参的 `manyf`、返回 dyn 的 `as_dyn`）；泛型函数/结构体以 dyn 实例化；闭包捕获/接受 dyn；Int/Float/String dyn payload 的格式化与相等（str/eq thunk）；`<unprintable>`（Channel 字段）与 Function 字段格式化。
  - `match_range_edges`：负数界限、`lo..`/`..hi`/`..=hi`/`lo..=hi`、`INT64_MIN`/`INT64_MAX`、单值包含范围 `-5..=-5`、`..=hi` 无下界、or-范围、guard（含副作用/只求值一次）、`if let`/`while let`、嵌套 Option/枚举范围模式。
  - `match_struct_edges`：嵌套结构体/枚举载荷结构体、`..` 省略、字段重命名与简写、绑定顺序、泛型/空结构体、类型别名模式名、guard、or-模式（结构体分支）、`if let`/`while let`、scrutinee 单次求值。
- `tests/x64/unsupported/` 保持 2 个负例（`extern`、`polymorphic_recursion`），无新增负例。
- 既有夹具 `threads_shared.hydro` 消除一处调度竞争：原代码在 `ch3.recv()` 后立即在同一条 `println` 实参里检查 `ch3.is_closed()`，而 worker 的 `close()` 可能尚未执行（高负载/qemu/消毒器下偶发 `closed=false`，与本次改动无关）；改为先 `recv()`、`join()` 后再检查 `is_closed()`，输出 golden 不变（50 次连续运行 0 抖动）。
- **计数**：`tests/x64/run_x64_tests.py` **186 passed, 0 failed** = 163 正向/panic 夹具 + 1 unsupported + 24 CLI/ELF 检查（基线 172 = 149 + 2 + 21，新增 14 个正向夹具：9 复制 + 5 新增）。`tests/x64_corpus_audit.py`：**total=162 matched=157 unsupported=5 failures=0**（基线 148/14；解锁 9 个：`box_recursive_lists`、`box_recursive_trees`、`box_value_semantics`、`dyn_trait_basic`、`dyn_trait_value_semantics`、`dyn_trait_advanced`、`dyn_trait_eq_panic`、`match_range_patterns`、`match_struct_patterns`；剩余 5 个：`tests/run/ffi_demo.hydro` 与 `tests/run/iterators_consumers.hydro`、`iterators_core.hydro`、`iterators_for_control.hydro`、`iterators_semantics.hydro`）。
- **差分抽测**（未提交临时程序，ARM64 原生 vs x64+qemu 逐字节）：`Result<Box<T>,String>`/`Option<Box<T>>` 的 `?`/`map`/`unwrap_or`、`Box<Result<...>>`、`Box<Box<dyn Show>>`、`Array<Box<dyn Show>>`/`Map<String,Box<dyn Show>>` 的克隆/相等/格式化、递归枚举 `List`、递归泛型结构体 `GNode<T>`、Box 闭包捕获全部一致。

### 20.5 验证

- `make clean && make -j4`：成功，`-Wall -Wextra` **0 警告**。
- `python3 tests/run_tests.py`：**430 passed, 0 failed**（与基线一致）。
- `python3 tests/native_diff.py --write-report`：**TOTAL: 286/286 passed, 0 failed**（仅时间戳/耗时报告 churn，已恢复 `tests/native_diff_report.md`）。
- `python3 tests/x64/run_x64_tests.py`：**186 passed, 0 failed**（163 正向/panic + 1 unsupported + 24 CLI/ELF）。
- `python3 tests/x64_corpus_audit.py`：**total=162 matched=157 unsupported=5 compiled_no_golden=0 failures=0**。
- `python3 tests/stability_smoke.py`：**44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py`：**ALL CHECKS PASSED**；`python3 tests/x64_large_frame_diff.py`：**cases=20 failures=0**。
- `python3 tests/windows/run_windows_tests.py`（本地）：**174 passed, 0 failed**；另手工以 `--target=x86_64-windows` 构建 `box_shadow_struct`、`box_edge_cases`、`match_range_edges`、`match_struct_edges`、`dyn_trait_basic`、`dyn_trait_advanced`、`match_range_patterns`、`match_struct_patterns` 均成功产出 PE 映像（dyn helper 只调用平台中立的 `h_rt_alloc`/`h_rt_panic`/静态数据，不发射 Linux 系统调用）。
- `bash tests/run_sanitizers.sh`：通过（sanitized 编译器下前端/native 扫描与 x64 全量夹具 186/186），无 ASan/UBSan 报告。
- 交叉验证局限：x64 运行验证均在 ARM64 Linux 主机 + `qemu-x86_64-static` 上完成；真实 x86-64 裸机与真实 Windows 主机未运行（`win` 关机）。

### 20.6 剩余限制与注意

- 仍为清晰 `x64 backend:` NativeUnsupported：FFI/`extern "C"`、`Iterator<T>` 协议（见上述 5 个语料用例）。`Box<T>`、`dyn Trait`、Int 范围模式、结构体模式在 Linux ELF 与 Windows PE 目标均已启用。
- bump 分配器不回收：dyn 对象/vtable、Box 单元与每次值语义克隆都不释放（与 ARM64 一致）。x64 在拥有语义位置无条件克隆（不区分 fresh 表达式），trait 对象 coercion 对源聚合总是深克隆（ARM64 对 fresh 源省略一次克隆）；语义逐字节一致，仅多出常数级复制开销；递归 Box 结构的大规模构造仍为线性空间、时间按值语义所需。
- `dyn` 相等仅在**相同 type id** 时调用 eq thunk；不同具体类型直接返回 false 而不 panic。同 id 但 payload 不可比较（如含 Function/Channel 字段）在 `==`/`!=` 时 panic（文本与退出码 101 同 ARM64）。`<unprintable>` 仅在格式化 str thunk 缺失时出现，方法分派仍正常。
- Float 接收者转发 thunk 只针对具体 impl 的 `self` 为 Float 的情形；非 Float 接收者直接使用具体方法 label。trait 方法签名中 `Self` 不能出现在非接收者位置（sema 对象安全限制），因此其余实参类型在 trait 对象 ABI 与具体方法 ABI 中一致。
- 范围模式语法不支持单独的 `..`（解析器限制，与 ARM64 相同）；空/反向范围由 sema 在代码生成前诊断（非 x64 代码生成职责）。
- 真实 Windows 主机执行未验证（`win` 关机）；本地 174 项 Windows 目标结构化/CLI 测试通过，PE 映像为结构检查而非运行验证。

### 20.7 合并 main 后最终复测（2026-12-20，关联类型 + 音频 + FFI）

- `run_tests` **513/0**；`native_diff` **349/349**；x64 套件 **251/251**（212 正向/panic + 1 unsupported + 14 FFI 检查 + 24 CLI/ELF）；语料 **182 = 182 匹配 / 10 不支持 / 0 失败**（当时剩余 7 例已由 §21 的迭代器协议与关联类型/泛型 trait 方法实现全部解锁；最终 172/182 匹配）；stability 44；games 38；windows 本地 174；fmt pass。FFI 与 Box/dyn/模式在同一树共存，`tests/x64/threads_shared.hydro` 竞态修复保留。

## 21. 阶段三 e 收尾：`Iterator<T>` 协议、关联类型/泛型 trait 方法与 Array 排序核查（0.5.0-dev）

> 本节记录 x64 后端最后三个语言面差距的关闭：内建 `Iterator<T>` 协议、trait 关联类型/泛型 trait 方法，以及文档中遗留的“Array 自定义比较器”。改动只集中在 `src/x64_codegen.cpp`：`src/x64_runtime.*`、`src/x64.*`、`src/x64_win.cpp`、`src/pe64.*`、`src/main.cpp`、ARM64 后端、解析/语义/类型层均未改动，也没有新增运行时标签（迭代器与 trait 派发全部复用既有 `h_rt_alloc`/`h_rt_arr_new`/`h_rt_arr_push`/`h_rt_map_keys`/`h_rt_map_values`/`h_rt_option_some`/`h_rt_option_none`/`h_rt_str_len` 与闭包间接调用 ABI）。§20 末尾剩余的 4 个迭代器语料与 3 个关联类型/泛型 trait 方法语料由本节解锁，跨目标审计达到 **172/172 全部金标一致、0 不支持、0 失败**。

### 21.1 `Iterator<T>` 协议

- **表示与状态机节点（与 ARM64 同构）**：迭代器值是 `h_rt_alloc` 分配的 8 字节槽堆指针，节点布局 `node[0]=next_fn`、`node[8]=clone_fn`、`node[16..]` 为各 kind 的状态槽（全部 8 字节 H 值槽，Float 元素以 IEEE-754 位模式传递）：
  - `next_fn(RDI=node) -> RAX=元素位模式, RDX=has_value(0/1)`：叶子迭代器从自身状态克隆出拥有所有权的元素（Array/Map 快照中的聚合元素深克隆），适配器把元素传给闭包或移动进 `IterPair`/`Indexed`；
  - `clone_fn(RDI=node) -> RAX=深拷贝节点`：递归克隆子迭代器、深克隆 Array 源持有的数组并复制计数器/剩余计数/状态标记；闭包（函数值）不可变，按指针共享。因此任意迭代器值在 `let`/赋值/返回/结构体与枚举/数组/Map/Option/Result/闭包捕获/泛型实例中的复制都得到独立状态机（值语义），`next` 只推进接收者本身（sema 要求可变 place，x64 不做快照克隆）。
  - 节点尺寸：Array/Map/Filter/FilterMap/Take/Skip/Zip/Enumerate 32 字节；String/Chain 40 字节；Range 48 字节（含 inclusive 标志与“已到末端”防回绕标记，使 `(INT64_MAX..=INT64_MAX).iter()` 只产出一次且永不溢出回绕）。
- **类型系统接线**：`checkValueTypeRec` 接受 `TypeKind::Iterator` 并递归校验元素类型；`needsClone(Iterator)=true`；`typeKey` 增加 `t[<elem>]`；`emitCloneHelper` 的 Iterator 分支调用节点 `[8]` 的 `clone_fn`（`mov RAX,[RDI+8]; call RAX`）。`Iterator` 自身仍与 ARM64 一样不可格式化、不可相等比较（sema 拒绝；若含 Iterator 字段的聚合到达格式化 helper，`emitStrHelper` 补上与 ARM64 一致的清晰诊断 `cannot format a value of type 'Iterator<...>'`，而不是输出空串）。
- **源**：`Array.iter()/into_iter()` 先对数组做深克隆快照（`evalOwned` 语义；`Array` 在迭代开始后被 `push`/索引赋值修改不影响迭代器，迭代器内部的元素聚合保持独立）；`String.iter()/into_iter()` 保存 String 指针、长度快照与字节下标，逐字节产出 1 字节 String（UTF-8 多字节按字节迭代，与 ARM64 相同）；`Map.keys_iter()/values_iter()/iter()/into_iter()` 通过既有 `h_rt_map_keys`/`h_rt_map_values`（带 clone 回调）构造快照数组，再包装为 Array 迭代器或两者的 Zip（元素为 `IterPair<K,V>`）；`(lo..hi).iter()/into_iter()`、`(lo..=hi).iter()` 左到右求值边界并构造 Range 迭代器。`for x in map` 仍由 sema 拒绝（与 ARM64 一致），只能经 `map.iter()`/`keys_iter()`/`values_iter()`。
- **适配器**（全部由队列按需发射按 `(kind, elem, inner, second)` 去重的专用 `next_fn`/`clone_fn`，标签 `.x64itn_N`/`.x64itc_N`）：
  - `map(f)`：保存子迭代器与闭包，`next` 调用子 `next_fn`，把子元素（owned）传给闭包，闭包结果（Float 从 XMM0 取位模式）作为新元素；元素类型可为任意值类型（含聚合/迭代器）。
  - `filter(f)`：循环拉取子元素直到闭包返回 true；`filter_map(f)`：循环拉取并把闭包返回的 `Option<U>` 的 Some payload 作为元素，None 继续（若子迭代器提前耗尽则结束）。
  - `take(n)`/`skip(n)`：`n<=0` 时 take 不拉取直接空、skip 不跳过直接传递（与 ARM64 相同；测试含负数）；take 在子迭代器提前耗尽时把剩余计数清 0 并结束；skip 计数同步在节点槽中。
  - `zip(other)`：每次 `next` 先后拉取左右；任一侧耗尽即结束（左先被拉取，因此右侧较短时左侧会多拉取并丢弃一个元素、左侧较短时右侧不再拉取；测试用 Channel 侧效应钉死该顺序，与 ARM64 逐字节一致）。
  - `enumerate()`：保存子迭代器与当前下标，每次产出 `Indexed<T>{index, value}` 并自增。
  - `chain(other)`：保存两个子迭代器与阶段标记；先耗尽 first，再切换到 second（不提前拉取 second）。
  - `rev()`：**急切语义**——先把（有限）迭代器完整 collect 进新数组，原地交换元素槽反转，再返回该数组的 Array 迭代器；因此 `rev()` 调用时即触发源上的全部副作用（Channel 测试确认），`rev().take(0)` 仍会完整物化源；`rev().rev()` 恢复原顺序。空/单元素/字符串/过滤后/链式 rev 均按此语义工作。
- **消费操作**：`next()` 返回 `Option<T>`（`h_rt_option_some`/`h_rt_option_none`，Float payload 以位模式存入并在 `unwrap` 时转回 XMM0）；`collect() -> Array<T>`（空数组起步逐个 `h_rt_arr_push`，元素按 owned 槽写入）；`count()`；`any(f)`/`all(f)`/`find(f)`（短路，空迭代器上 any=false、all=true、find=None）；`fold(init, f)`/`reduce(init, f)`（初始值先深克隆/拥有，闭包逐次产出新累加器；Float 累加器经 XMM0 往返，聚合/String 累加器正常持有；空迭代器返回初始值）；`last()`；`nth(n)`（`n<0` 直接 None；快照消费，不影响原迭代器；空或越界 None）。所有快照型消费者都先克隆接收者（见上），因此对同一迭代器多次 `collect`/`nth`/`last` 互不影响，只有 `next` 原地推进。
- **`for x in it`**：求值一次可迭代表达式并克隆为循环局部状态机（字段/变量/数组元素/Map 值位置均快照），每轮调用 `next_fn` 并把元素位模式存入循环变量（Float 元素在读取时转 XMM0）；`break`/`continue`/`return`/`?` 复用既有循环/返回标签，嵌套循环与适配器链（`rev`/`zip`/`enumerate`/`chain`/`filter` 等）均工作；`while let Option::Some(v) = it.next()` 同步工作。`for x in it` 不推进原变量，循环结束后原迭代器仍在起始位置（与 ARM64 相同）。
- **内建结构与聚合**：`IterPair<A,B>{first, second}` 与 `Indexed<T>{index, value}` 由 sema 注册为普通内置泛型结构体，x64 通过普通 struct clone/eq/str/字段访问/模式匹配路径处理（`zip` 与 `enumerate` 的 `next_fn` 直接 `h_rt_alloc(16)` 写入两个 8 字节槽）。迭代器值可放入 struct 字段（含泛型 struct `ItBox<T>`）、`Array<Iterator<T>>`、`Map<String, Iterator<T>>`、`Option`/`Result`/`Box`、枚举 payload、闭包捕获与返回值、泛型函数参数/返回值；所有拥有位置经 Iterator clone helper 深拷贝，节点不释放（bump 分配器）。
- **闭包调用与帧**：`next_fn`/`clone_fn` 由 `helperPrologue`/`helperEpilogue` 生成标准帧；闭包经既有 `emitClosureCallWithArgSlots`（R10=env、RAX=code、实参按 x64 H 调用约定暂存到 16 字节槽并装载 RDI..R9/XMM0..XMM7）调用，Float 结果/实参在 XMM0 与位模式槽之间转换。辅助函数按需进入既有工作队列（受 8192 实例化预算约束），其请求的 clone helper 进入既有队列随后由 `emitPendingHelpers` 发射。
- **Windows**：迭代器节点/辅助函数只调用平台中立的 `h_rt_alloc`/`h_rt_arr_new`/`h_rt_arr_push`/`h_rt_map_keys`/`h_rt_map_values`/`h_rt_option_some`/`h_rt_option_none`/`h_rt_str_len` 与静态字符串/闭包调用，不含系统调用；`movAbs` 在 Windows 目标自动走 RIP 相对 `lea`，因此 `Iterator<T>` 协议在 PE 目标同样可用（纯语言夹具 `iterators_core`、`iterators_semantics`、`iterator_edges` 已验证可产出 PE 映像；使用 `Channel` 的测试仍按 §17 给出既有的 Windows 不支持诊断）。

### 21.2 关联类型与泛型 trait 方法

- **移除入口守卫**：删除 `X64Codegen::run()` 开头对“含关联类型的 trait / 含泛型方法的 trait”的一揽子 `NativeUnsupported` 检查；所有 trait 都按既有静态分派路径编译。
- **投影归一化**：`concrete()` 在按当前 `subst_` 替换类型参数后调用 sema 的 `normalizeProjectionType(out, sem_)`，与 ARM64 `NativeCodegen::concrete()` 一致：单态化后的 `T::Item`、`T::Inner::Item`、`<T as Trait>::Item`、具体 `Wrap::Item`/`Boxed<String>::Item`、嵌套投影在每次布局/克隆/相等/格式化/参数类型查询前归一化为实现绑定的具体类型（泛型 impl 的绑定会继续代入 impl 类型实参）；符号投影（仍带未绑定 `TypeParam`）保持符号直到单态化。若仍有未归一的 `Projection`（语义层本应拒绝）到达代码生成，`checkValueTypeRec`/`typeKey` 给出清晰的 `unresolved associated type projection '...'` 诊断（对齐 ARM64 行为）。
- **trait 静态分派与泛型方法单态化**：`evalMethodCall` 的 `MethodKind::Trait` 分支（非 `dyn`）按 ARM64 的实现补齐：`typeArgs = implArgs + e->method_type_args`；校验方法类型实参数量与 `mi.method_type_params` 一致；用 impl 全部类型实参（impl 自身类型参数 + 方法级类型参数）构造 `msub` 代入方法签名参数类型，再经 `concrete()` 归一化；`ensureMethod(impl, mIdx, typeArgs)` 以 impl + 类型实参 + 方法类型实参为键单态化发射方法体（`emitMethod` 将 impl 类型参数绑定到 `owner_id` 的前 `type_param_count` 个索引、方法级参数绑定到后续索引，与 sema 的 `owner_id` 编号一致）。默认方法由 sema 克隆进每个 trait impl 的 `methods`；默认方法体中对 `Self::Item` 的引用与对自身/其它 trait 方法（含被 impl 覆盖的方法）的调用在具体 impl 的静态分派下解析，泛型 impl（如 `impl<T: Show> Container for Boxed<T>`）与泛型 trait 方法（如 `fn map_item<U: Show>(self, f: fn(Self::Item)->U)`）组合时按 `implArgs + [U]` 分别单态化。对象安全限制不变：带关联类型或泛型方法的 trait 不能被 `dyn`（sema 拒绝）。
- **impl 目标匹配**：`resolveTraitImpl` 的递归匹配规则补充 `TypeKind::Iterator`/`TypeKind::Channel`（与 `Array`/`Box`/`Map`/`Function` 一样递归匹配类型实参），使 Box/原始类型/泛型 struct 的 trait impl（测试覆盖 `impl Container for Int`、`impl Container for Box<Int>`、`impl<T: Show> Container for Boxed<T>` 等）正确绑定 `implArgs`；trait impl 目标本身仍受 sema 限制（struct/enum/Int/Float/Bool/String/Box）。
- **测试覆盖**：`assoc_types_basic`/`assoc_types_generic`/`generic_trait_methods` 三个语料解锁；新增 `assoc_types_edges` 覆盖自引用绑定 `type A = Self::B`、同一类型多 trait 同名关联类型的限定投影 `<Wrap as Container>::Item` vs `<Wrap as Named>::Item`、嵌套符号投影 `T::Inner::Item`/`<T::Inner as Container>::Meta`、关联类型出现在 struct 字段/数组/Option/Map/枚举 payload/类型别名/函数参数与返回/闭包参数类型、泛型 impl 的关联类型绑定为类型参数、泛型 trait 方法默认实现/覆盖/方法级 bound、默认方法链式调用被覆盖方法、原始类型与 Box 目标的 trait impl、关联类型上的 bound 直接方法调用（`v.show()` 经 `Item: Show`）等；与 ARM64 golden 逐字节一致。

### 21.3 Array `sort` 与“自定义比较器”核查

- **核查结论：语言中不存在用户自定义比较器**。`docs/SPEC.md` 的 Array 方法表写明 `sort` 无参数且只支持 `Int`/`Float`/`String` 元素；sema 的 `Array.sort` 分支为 `needArgs(0)` + `isOrderable(T)`（仅 Int/Float/String），对带比较器/闭包实参的调用在语义层直接报参数个数错误，对 struct/enum 等元素类型报 `sort() requires Int, Float, or String elements`；解析器也没有 `sort_by` 或比较器语法。ARM64 后端没有任何用户比较器代码路径：`sort` 只按元素类型选择 `h_rt_arr_sort_int`（Int）、`h_rt_barr_sort`（Bool，但 sema 不允许 Bool 排序）或 `h_rt_arr_sort` + `ensureCmpHelper(T)`（Float/String）。此前 README/SPEC 中“Array 自定义比较器”只是早期阶段计划条目的遗留措辞，从未成为语言特性；x64 后端也不存在对应的拒绝分支（本次未找到任何 `x64 backend:` 自定义比较器诊断）。
- **x64 现状与 ARM64 对照**：`x64_codegen` 的 `sort` 分支同样无参数，使用 `h_rt_arr_sort(RDI=arr, RSI=cmp)` 与 `ensureCmpHelper` 生成的按类型比较函数：Int 按有符号序、Float 按有序比较（unordered/NaN 返回 0）、String 字节序、Bool 按 0/1（sema 层与 ARM64 一样拒绝 Bool 排序）；`h_rt_arr_sort` 与 ARM64 参考实现同为原地堆排序。`array_sort_edges` 夹具对空数组/单元素/重复值/INT64 极值/已排序/逆序/70 元素混合、Float 负数/大数/NaN/±0.0（用 `1.0 / x` 观察 ±inf 证实 -0.0 与 0.0 的排序相对次序与 ARM64 一致）、String 字节序（含空串、前缀、大小写、UTF-8 多字节）、`orig` 与拷贝/别名的值语义、结构体字段与 Map 值中的数组排序、迭代器/`chars()`/Map `values_iter` 产出的数组排序、先 `push`/`insert`/`remove` 再排序等全部与 ARM64 逐字节一致（输出含 NaN 的具体位置）。既有 `array_methods`/`map_methods` 等排序夹具也保持通过。
- **保持现状**：未改动既有 `sort()` 行为与比较 helper；没有新增语言/sema/AST 支持以避免与 ARM64 行为分叉（ARM64 也不支持自定义比较器）。

### 21.4 测试与夹具（`tests/x64/**`、`tests/x64_corpus_audit.py`）

- **解锁语料（7 个）**：`tests/run/iterators_core`、`iterators_consumers`、`iterators_for_control`、`iterators_semantics`、`assoc_types_basic`、`assoc_types_generic`、`generic_trait_methods` 均以 x64 编译并经 qemu 运行与 ARM64 golden 逐字节一致。跨目标审计：**total=166 matched=166 unsupported=0 compiled_no_golden=0 failures=0**（基线 159/7）。
- **新增 `tests/x64` 夹具（4 个；`.out` 均由 ARM64 原生后端在相同最小环境下运行采集，并与 `--target=x86_64-linux` + `qemu-x86_64-static` 的 stdout/exit/空 stderr 逐字节比对一致后落盘；均无 `.exit`/`.err`）**：
  - `iterator_edges`：纯语言（不依赖 Channel/IO，可交叉编译到 Windows PE）的迭代器语义边界——数组/Map/struct/Option/Result/枚举 payload/Array/Map 值与闭包捕获的快照与复制独立性、`ItBox<T>`/`PairBox<A,B>` 泛型结构体字段、函数返回/泛型 `wrap`/`isolate`、`map` 返回 `Slot` 枚举与嵌套迭代器 `Array<Iterator<Int>>`、`take(0)`/负数 `take`/`skip`/超界、`zip` 两侧最短、`chain` 多种来源、`enumerate`+`zip`、`rev` 空/单元素/字符串/过滤/二次反转、`nth` 快照与负/越界、空迭代器上 `last`/`nth`/`find`/`any`/`all`/`count`/`fold`/`reduce`、String/Float/Bool/聚合元素经全部适配器/消费者、`(INT64_MAX..=INT64_MAX)`/`(INT64_MIN..=INT64_MIN+1)` 与负/逆范围、字符串 UTF-8 字节迭代、`for` over `rev().enumerate()`/`zip`/`skip().take()`/Map 值快照/结构体字段快照、嵌套循环、`while let`、`return`/`?`/`break`/`continue`、闭包捕获/返回/参数迭代器、`for x in h.it` 快照等。
  - `iterator_early_exit`：用 `Channel` 记录源闭包侧效应，验证 `take(0)` 不拉取、`skip(n).take(m)`、`find`/`any`/`all`/`nth` 短路与精确拉取次数、`filter_map` 首个匹配、`rev()` 急切物化（消费前已拉完；`rev().take(0)` 仍物化）、`zip` 左右侧的精确拉取（右侧短时左侧多拉取一个并丢弃、左侧短时右侧不多拉取、`zip(take(0))` 左侧拉一次右侧零次）、`chain` 切换时机、`for`+`break`、`count`/`fold`/`last` 全量消费、空源不拉取（输出与 ARM64 逐字节一致）。
  - `assoc_types_edges`：见 21.2 的覆盖清单（多个 trait/关联类型、限定与嵌套投影、泛型 impl、泛型 trait 方法默认/覆盖/方法级 bound、primitive/Box 目标 impl、自引用绑定、投影在聚合/别名/闭包参数中的使用等）。
  - `array_sort_edges`：见 21.3 的排序边界清单。
- `tests/x64/unsupported/` 保持 1 个负例（`polymorphic_recursion`）；未新增负例（迭代器/关联类型/泛型 trait 方法不再有 x64 专属不支持诊断）。
- **计数**：`tests/x64/run_x64_tests.py` **251 passed, 0 failed** = 212 正向/panic 夹具 + 1 unsupported + 14 FFI 检查 + 24 CLI/ELF 检查（基线 204 = 168+1+14+21，新增 4 个正向夹具）。
- **Windows 交叉构建**：纯语言夹具 `iterators_core`、`iterators_semantics`、`iterator_edges`、`assoc_types_basic`、`assoc_types_generic`、`generic_trait_methods`、`assoc_types_edges`、`array_sort_edges` 以 `--target=x86_64-windows` 均成功产出 PE 映像；`iterators_consumers`/`iterators_for_control`/`iterator_early_exit` 含 `Channel`，按 §17 既有诊断清晰拒绝（`type 'Channel<Int>' is not supported by the x86_64-windows target yet`），不产生半成品。Windows 本地 174 项结构化/CLI 测试保持通过。

### 21.5 验证

- `make clean && make -j4`：成功，`-Wall -Wextra` **0 警告**。
- `python3 tests/run_tests.py`：**513 passed, 0 failed**（与基线一致）。
- `python3 tests/native_diff.py --write-report`：**TOTAL: 349/349 passed, 0 failed**（仅时间戳/耗时/二进制哈希报告 churn，提交前已恢复 `tests/native_diff_report.md`）。
- `python3 tests/x64/run_x64_tests.py`：**251 passed, 0 failed**（212 正向/panic + 1 unsupported + 14 FFI 检查 + 24 CLI/ELF）。
- `python3 tests/x64_corpus_audit.py`：**total=166 matched=166 unsupported=0 compiled_no_golden=0 failures=0**。
- `python3 tests/stability_smoke.py`：**44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py`：**ALL CHECKS PASSED**；`python3 tests/x64_large_frame_diff.py`：**cases=20 failures=0**；`python3 tests/games/run_game_tests.py`：**38 passed, 0 failed**。
- `python3 tests/windows/run_windows_tests.py`（本地）：**174 passed, 0 failed**。
- `bash tests/run_sanitizers.sh`：通过（sanitized 编译器下前端/native 扫描与 x64 全量夹具 251/251；无 ASan/UBSan 报告）。
- 交叉验证局限同前：x64 运行验证均在 ARM64 Linux 主机 + `qemu-x86_64-static` 上完成；真实 x86-64 主机与真实 Windows 主机未运行（Windows 仅本地结构化/交叉构建验证）。

### 21.6 剩余限制与注意

- **语言面已无剩余 `x64 backend:` 不支持项**（x86-64 Linux）：迭代器协议、关联类型/泛型 trait 方法、Array `sort`（Int/Float/String）与既有全部特性均可编译运行；语料 172/172 一致。剩余工作仅为 x86-64 Windows 的 W1–W5（IO/线程/网络/FFI/test 模式/图形音频；含 `Channel`/线程的迭代器测试在 Windows 目标仍按 §17 清晰拒绝）、真实主机验证与性能优化。
- **`Array.sort` 没有用户比较器**：`sort()` 仅接受 0 个实参且元素限 Int/Float/String（与 sema/SPEC/ARM64 一致）；没有 `sort_by` 语法。不要把“Array 自定义比较器”当作 x64 缺失项；若未来语言层新增比较器，需要 parser/sema/ARM64/x64 同步设计。
- 迭代器 clone 保守：x64 对所有拥有位置统一深克隆（包括 fresh 表达式结果，如链式适配器的中间临时值），语义与 ARM64 一致但多常数级分配；节点与克隆不回收（bump 分配器）。`rev()` 需物化整个有限迭代器到数组（内存 O(n)，与 ARM64 一致）。
- 迭代器辅助函数的种类×元素类型组合计入既有 8192 工作队列预算，且类型深度上限 32（与 ARM64 对齐）；极端多元素类型的程序会得到清晰的 `too many generic/helper instantiations` 诊断。
- `zip` 在右侧较短时会先拉取并丢弃左侧一个元素，`skip`/`take` 的负数语义为 take 空、skip 不跳过，`rev` 急切物化，`for` 对迭代器变量/字段做快照——这些都与 ARM64 逐字节一致并被新夹具钉死，不能按“更直观”的语义随意更改。
- `Iterator<T>` 自身不可格式化/相等比较（sema 拒绝，与 ARM64 一致）；含 Iterator 字段的聚合的格式化在代码生成阶段以 `cannot format a value of type 'Iterator<...>'` 清晰诊断（对齐 ARM64 报错文本，仅前缀为 `x64 backend:`）。
- 真实 Windows 主机执行未验证（`win` 关机）；本地 174 项 Windows 测试与纯语言夹具的 PE 构建通过，PE 映像未在本机执行。

## 22. 阶段三 e 收尾：同步原语 `Mutex`/`RwLock`/`Condvar`/`Once`（0.5.0-dev）

> 本节记录 x86-64 Linux 后端对 ARM64 同步原语（commit `50139d1` / merge `99acd75`）的运行时与代码生成移植。改动集中在 `src/x64_runtime.cpp`（`emitX64ThreadRuntime` 末尾新增同步原语运行时块与布局常量）、`src/x64.hpp`/`src/x64.cpp`（新增 `Asm::cmpxchg`：显式 `LOCK CMPXCHG r/m64, r64`）、`src/x64_codegen.cpp`（Linux 目标移除同步原语前置/类型/方法/构造器拒绝，新增 `emitSyncMethod`、构造器代码生成与 `typeKey`/`checkValueTypeRec` 支持）、`tests/x64/**`、`tests/tools/x64_selftest.cpp`/`tests/tools/x64_notes.md` 与本文件。`src/native_*`（ARM64 后端）、`src/sema.cpp`/`src/parser.cpp`/`src/types.cpp`、`src/x64_win.cpp`/`src/pe64.*`、`src/main.cpp` 均未改动（类型/语义/LSP 直接复用）。Windows 目标继续以清晰诊断拒绝同步原语且不发射任何 Linux 同步辅助代码。§21.6 的“语料 172/172”由本节解除：6 个同步语料全部解锁，跨目标审计达到 **172/172 全部匹配、0 不支持、0 失败**。

### 22.1 运行时设计（`src/x64_runtime.cpp`）

- **布局与语义逐字段镜像 ARM64**（`src/native_rt_thread.hpp`/`native_rt_thread.cpp`）：
  - `Mutex<T>` 32 字节：`[0]` 锁字（futex 字：0 空闲 / 1 已锁无等待者 / 2 已锁且有等待者）、`[8]` 持有者 id、`[16]` 保留、`[24]` 负载槽。
  - `RwLock<T>` 24 字节：`[0]` 状态字（0 空闲；k>0 为读者数；`1<<31` 为写者位）、`[8]` 写者 id、`[16]` 负载槽。
  - `Condvar` 16 字节：`[0]` 序号 futex 字；`Once` 16 字节：`[0]` 状态（0 fresh / 2 running / 1 done）。
  - 守卫值就是锁指针本身（不额外分配）；同步单元由 bump 分配器分配且不回收。
- **线程身份/持有者 id**：`h_rt_sync__owner_id()` 以 `arch_prctl(ARCH_GET_FS, &slot)` 读取当前线程 FS 基址并 +1：主线程 FS=0 → id 1；worker 的 FS=`ThreadState*`（`clone(CLONE_SETTLS)` 安装）→ id `ThreadState*+1`（唯一且非 0）。与 ARM64 的 `TPIDR_EL0+1` 一一对应。
- **原子原语**：ARM64 的 `ldaxr/stlxr` 比较交换循环在 x86-64 上以 `LOCK CMPXCHG`（`Asm::cmpxchg`，显式 `F0` 前缀）实现；`ldar/stlr` 由 x86 TSO 的普通加载/存储承担；顺序（先清 owner 再释放锁字；旧锁字为 2 才 `FUTEX_WAKE`）与 ARM64 相同。**实现要点**：`XCHG` 内存目标隐含 LOCK，而 `CMPXCHG` 内存目标**不会**自动加锁——`Asm::cmpxchg` 显式发射 `F0 [REX.W] 0F B1 /r`；缺少该前缀会导致竞争下互斥失效（开发中实际观察到 `cannot unlock ... not held`/跨线程 owner 错乱，修复后 20 次并发压力测试全过）。`futex` 复用既有 `h_rt_thread__wait`（`FUTEX_WAIT_PRIVATE`）与 `h_rt_thread__wake`（`FUTEX_WAKE_PRIVATE, INT_MAX`）；`notify_one` 使用内部 `h_rt_sync__wake_one`（`FUTEX_WAKE_PRIVATE, 1`）。
- **公有标签**（H x64 调用约定：参数 RDI/RSI，结果 RAX；保留 RBX/RBP/R12–R15）：
  - `h_rt_mutex_new(RDI=payload bits) -> RAX=Mutex*`、`h_rt_mutex_lock(RDI=m) -> RAX=m`、`h_rt_mutex_trylock(RDI=m) -> RAX=1/0`、`h_rt_mutex_unlock(RDI=m) -> RAX=0`
  - `h_rt_rwlock_new(RDI=payload bits) -> RAX=RwLock*`、`h_rt_rwlock_read/try_read/read_unlock(RDI=rw)`、`h_rt_rwlock_write/try_write/write_unlock(RDI=rw)`
  - `h_rt_condvar_new() -> RAX=Condvar*`、`h_rt_condvar_wait(RDI=cv, RSI=mutex) -> RAX=mutex`、`h_rt_condvar_notify_one/notify_all(RDI=cv) -> RAX=0`
  - `h_rt_once_new() -> RAX=Once*`、`h_rt_once_is_done(RDI=once) -> RAX=0/1`、`h_rt_once_call_once(RDI=once, RSI=closure) -> RAX=0`
- **协议要点**：Mutex 快速路径 `cmpxchg 0->1`，竞争路径 `1->2` 后 `futex_wait(2)`；`try_lock` 仅 CAS 0→1（自锁返回 0，不 panic）；`unlock` 校验 owner、清 owner、释放锁字并在旧值 2 时唤醒全部等待者。RwLock 读者 CAS 递增、写者 CAS 0→`1<<31` 并记录 owner；读解锁减 1，归 0 时 `FUTEX_WAKE INT_MAX`；写解锁校验 owner、清状态后唤醒全部；同线程读锁不互斥；持写锁再 `read`/`write` → panic；持读锁请求写锁为未检测自死锁（与 ARM64 一致，文档化限制）。Condvar `wait` 在持锁时快照 seq、解锁、`FUTEX_WAIT(seq)`、重新加锁并返回同一守卫句柄（允许虚假唤醒，调用方在 `while` 中重查谓词）；`notify_one/all` 原子递增 seq 后分别 `WAKE 1`/`WAKE INT_MAX`。Once 以 CAS 0→2 认领，其他调用者在状态 2 上 futex 等待并重查；认领者以 `R10=closure+8`、`RAX=closure[0]`、零参数调用初始化闭包（x64 闭包 ABI），完成后以 TSO 发布状态 1 并唤醒全部；`is_done` 返回状态==1。
- **panic 文本**（与 ARM64 逐字节一致；主线程 panic 输出 `panic: <msg>` 并 exit 101，worker panic 经 join 重抛）：`cannot lock a Mutex already held by this thread`、`cannot unlock a Mutex not held by this thread`、`cannot read-lock a RwLock while this thread holds its write lock`、`cannot write-lock a RwLock already held by this thread`、`cannot unlock a RwLock not held for reading`、`cannot unlock a RwLock not held for writing`。无 poisoning；bump 分配器不回收；无超时等待/`try_wait`/读写锁升级/公平性保证。
- **发射范围**：同步原语运行时位于 `emitX64ThreadRuntime`（仅 Linux 目标发射）；Windows 目标不发射任何同步/线程辅助代码；`Asm::cmpxchg` 为平台中立指令编码。

### 22.2 代码生成（`src/x64_codegen.cpp`）

- **类型检查**：`checkValueTypeRec` 在 Linux 目标接受 `Mutex<T>`/`MutexGuard<T>`/`RwLock<T>`/`RwReadGuard<T>`/`RwWriteGuard<T>`（递归校验负载类型，支持 `dyn Trait`/聚合/闭包/嵌套句柄）与 `Condvar`/`Once`；Mutex/RwLock/守卫是 8 字节共享堆句柄，`needsClone=false` 按指针复制（负载不克隆、不重新加锁）；递归值类型可经同步句柄断开（如 `struct Node { next: Mutex<Option<Node>> }` 与 `struct Wrapper { items: Mutex<Array<Wrapper>> }`）。Windows 目标仍以 `... is not supported by the x86_64-windows target yet` 拒绝。
- **`typeKey`**：新增 `K[...]`/`G[...]`/`W[...]`/`R[...]`/`Y[...]`/`V`/`O`，使泛型单态化与辅助函数键区分 `Mutex<T>`/`RwLock<T>` 的负载类型（避免 `Mutex<Int>` 与 `Mutex<String>` 共用同一实例）。
- **构造器**（`evalBuiltinCall`）：`Mutex::new(v)`/`RwLock::new(v)` 求值负载并拥有（借用聚合深克隆，Float 存位模式，Unit 存 0）后调用 `h_rt_mutex_new`/`h_rt_rwlock_new`；`Condvar::new()`/`Once::new()` 调用对应分配器。期望类型可驱动 `Mutex::new(Option::None)` 等负载推断（sema 既有行为）。
- **方法**（`emitSyncMethod`）：`Mutex.lock/try_lock/with`（`with` 顺序与 ARM64 相同：求值接收者→求值闭包→加锁→负载深克隆→调用闭包→写回→再克隆返回值→解锁→返回拥有副本；闭包参数/返回值按 x64 H 调用约定，Float 经 XMM0/位模式转换）、`MutexGuard.get/set/unlock`、`RwLock.read/write/try_read/try_write`、`RwReadGuard.get/unlock`、`RwWriteGuard.get/set/unlock`、`Condvar.wait/notify_one/notify_all`、`Once.call_once/is_done`；`try_*` 返回 `Option`（`h_rt_option_some`/`none`）；`get` 深克隆聚合/`dyn` 负载，`set` 存入拥有副本；`unlock`/`notify_*`/`call_once`/`set` 返回 Unit=0；`wait` 返回重加锁的守卫句柄。
- **拒绝面**：Linux 上前置扫描（`run()`）、`checkValueTypeRec`、构造器与 `evalMethodCall` 的同步拒绝均移除或仅保留 Windows 分支；Windows 目标仍为：顶层签名/字段/常量前置扫描 `sync primitives (Mutex/RwLock/Condvar/Once) are not supported by the x86_64-windows target yet`；类型/变量/字段 `type '<T>' is not supported by the x86_64-windows target yet`；构造器为同一总诊断；临时值方法 `sync primitive method '<m>' on '<T>' is not supported by the x86_64-windows target yet`。含同步原语的 Windows 构建不产生 PE 产物；纯语言夹具的 PE 构建不受影响。
- **其它代码路径**：`isDynPrintable`/`isDynComparable` 对同步句柄返回 false（负载结构体含句柄时 vtable 的 str thunk 为空 → `<unprintable>`、eq thunk 为空 → 动态 `==` panic）；`emitCloneHelper` 对含同步句柄字段的结构体按指针复制字段（不深克隆锁）；`emitStrHelper` 对直接格式化同步句柄给出 `cannot format a value of type '...'`（sema 通常已先拒绝）；格式化/相等/Map 键/trait impl 目标等限制沿用 sema 与 ARM64 一致。

### 22.3 测试与夹具（`tests/x64/**`、`tests/tools/x64_selftest.cpp`）

- **解锁语料（6 个）**：从 `tests/run` 复制 `sync_mutex_counter`、`sync_rwlock`、`sync_condvar`、`sync_once`、`sync_guards_and_generics`、`sync_mutex_deadlock_panic`（`.hydro/.out/.err/.exit` 与 ARM64 golden 逐字节一致）到 `tests/x64/`；跨目标审计由 172/172（6 unsupported）变为 **172/172 matched、0 unsupported、0 failures**。
- **新增 x64 夹具（16 个；`.out`/`.err`/`.exit` 均由 ARM64 原生后端在相同最小环境下采集，并与 `--target=x86_64-linux` + `qemu-x86_64-static` 的输出/退出码/stderr 逐字节比对一致）**：
  - `sync_try_contention`：跨线程 `try_lock`/`try_read`/`try_write` 争用：持有期间 `try_lock` 失败、读者可并发 `try_read` 而 `try_write` 失败、释放后成功；同线程持锁 `try_lock` 返回 None 不 panic。
  - `sync_rwlock_readers_writer`：3 读者并发持锁、写者阻塞（`acquired.len()==0` + `try_write` None）、全部释放后写者独占并 `set`、读者重读见新值；同线程多个 `read()` 互不排斥、逐个释放后写者才可获取。
  - `sync_condvar_waiters`：5 等待者 `notify_all` 全部唤醒并检查谓词；3 等待者每 token 一次 `notify_one` 恰好唤醒一个（`remaining=0`）；同一互斥锁上两个 Condvar，错误 Condvar 的 `notify_all` 不会唤醒等待者，正确 Condvar 才释放。
  - `sync_once_many`：24 线程 `call_once`（初始化 `sleep_ms(10)` 后计数 1、24 次观测和为 24）；完成后再次 `call_once` 不再执行；`Once` 放在结构体中经拷贝/共享闭包/8 线程使用（计数 1）；两个独立 `Once` 互不共享。
  - `sync_payloads`：Mutex/RwLock 的 Float（含 NaN 位模式）、String、struct、Array、Map、enum、Option（含期望类型驱动的 `Mutex::new(Option::None)` 推断）、Bool、Unit 负载；`with` 深克隆/写回/返回副本；`get` 返回克隆修改不影响锁内负载；`set` 拥有存储；RwLock 读写守卫 get/set；守卫拷贝共享锁指针。
  - `sync_generic_mutex`：泛型函数 `make/id/wrap/with_lock/change/snapshot/rw_get/rw_set` 与泛型结构体 `Cell<T>`/`Pair<A,B>` 对 `Mutex<T>`/`RwLock<T>` 的单态化；`Mutex<Int>`/`Mutex<String>`/`Mutex<Float>` 作为类型实参经同一泛型函数与数组返回（验证 `typeKey` 区分负载）；`Mutex<Mutex<Int>>` 外层负载为内层句柄（复制共享内层单元）；`Array<Mutex<Int>>`、`Pair<Mutex<Int>, Mutex<String>>`、`RwLock<T>` 泛型读写。
  - `sync_mutex_dyn`：`Mutex<dyn Show>` 构造（期望类型驱动）、`get`/`with` 深克隆 trait 对象（负载结构体中的 Mutex 字段仍共享句柄，外部递增后 `d.show()` 可见）、`set` 经定向强制转换替换负载、trait 对象作为函数参数/返回值、负载结构体含 Mutex 时格式化为 `<unprintable>`。
  - `sync_recursion_handle`：`struct Node { next: Mutex<Option<Node>> }` 递归值类型与递归遍历/取值函数；拷贝结构体共享 `next` 锁单元但 `value` 独立；`struct Wrapper { items: Mutex<Array<Wrapper>> }` 经句柄递归的 `with` 深克隆/增长。
  - `sync_guard_copy`：守卫复制不重新加锁；`get`/`set` 经不同守卫拷贝共享同一锁与负载；拷贝解锁后别名可重新加锁；守卫作为函数参数（`read_guard`/`finish`）、由函数返回（`lock_it`/`read_it`）与作为 `Array<MutexGuard<Int>>` 元素共享同一锁指针。
  - 7 个 panic 夹具（`.err` 为完整稳定 panic 文本，`.exit`=101，`.out` 为 panic 前输出；与 ARM64 逐字节一致）：`sync_mutex_double_unlock_panic`（守卫拷贝二次解锁 `cannot unlock a Mutex not held by this thread`）、`sync_mutex_unlock_not_owner_panic`（worker 解锁主线程持有的锁，join 重抛同一文本）、`sync_rwlock_read_while_write_panic`（`cannot read-lock a RwLock while this thread holds its write lock`）、`sync_rwlock_write_while_write_panic`（`cannot write-lock a RwLock already held by this thread`）、`sync_rwlock_read_unlock_panic`（`cannot unlock a RwLock not held for reading`）、`sync_rwlock_write_unlock_panic`（`cannot unlock a RwLock not held for writing`）、`sync_condvar_wait_not_held_panic`（`cv.wait` 于已释放守卫 `cannot unlock a Mutex not held by this thread`）。
- **汇编器自测**：`tests/tools/x64_selftest.cpp` 新增 `xchg / lock cmpxchg memory` 反汇编用例（objdump+capstone 校验 `lock cmpxchg` 前缀与内存操作数）与 `atomic.elf` 夹具（qemu 中验证 `xchg` 旧值、`cmpxchg` 成功/失败时 ZF/RAX/内存结果及 CAS 自增循环，成功退出 13）；`tests/tools/x64_notes.md` 同步修正未实现指令说明。
- **回归计数**：`tests/x64/run_x64_tests.py` **230 passed, 0 failed** = **194** 正向/panic 夹具（172 + 22）+ 1 unsupported + 14 FFI 检查 + 21 CLI/ELF。

### 22.4 验证（2026-12-20，ARM64 Linux 主机 + `qemu-x86_64-static`；`win` 主机关闭）

- `make clean && make -j4`：成功，`-Wall -Wextra` **0 警告**。
- `python3 tests/run_tests.py`：**472 passed, 0 failed**（与基线一致）。
- `python3 tests/native_diff.py --write-report`：**TOTAL: 318/318 passed, 0 failed**（仅报告哈希/时间戳/耗时 churn，提交前恢复 `tests/native_diff_report.md`）。
- `python3 tests/x64/run_x64_tests.py`：**230 passed, 0 failed**（194 正向/panic + 1 unsupported + 14 FFI + 21 CLI/ELF；基线 208）。
- `python3 tests/x64_corpus_audit.py`：**total=172 matched=172 unsupported=0 compiled_no_golden=0 failures=0**（基线 166/6）。
- `python3 tests/stability_smoke.py`：**44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py`：**ALL CHECKS PASSED**（290 checks、153 instruction cases、5 fixtures，含 `atomic.elf`）；`python3 tests/x64_large_frame_diff.py`：**cases=20 failures=0**；`python3 tests/games/run_game_tests.py`：**38 passed, 0 failed**。
- `python3 tests/windows/run_windows_tests.py`（本地）：**174 passed, 0 failed**；Windows 目标仍以既有诊断拒绝同步原语且 PE 输出不变。
- `bash tests/run_sanitizers.sh`：通过（sanitized 编译器下前端/native 扫描 + x64 全量夹具 **230/230**，无 ASan/UBSan 报告）。
- 并发稳定性：全部 22 个同步夹具各重复运行 10 次（220 次）全部通过；`sync_mutex_counter` 等争用夹具在 `qemu-x86_64-static` 下无偶发失败。
- 跨实现差分：22 个同步夹具（含 6 个语料复制）的 ARM64 原生后端输出（stdout/stderr/退出码）与 x64+qemu 逐字节一致。

### 22.5 剩余限制与注意

- **x86-64 Linux 语言面已无剩余 `x64 backend:` 不支持项**（同步原语为最后一块）；x86-64 Windows 的 W0–W5（IO/线程/网络/FFI/图形音频）已实现（交互桌面人工验证 pending；原子/同步/Set/数组模式/钩子仍拒绝；同步原语在 Windows 目标保持清晰拒绝）、真实 x86-64 主机（含 WSL2/裸机）与真实 Windows 主机验证、性能优化。
- 同步原语无 poisoning（worker 在持锁/`with`/`call_once`/`Condvar.wait` 重加锁期间 panic 会让锁保持锁定或 Once 停在 running，其他等待者可能永久阻塞）；无 `Drop`/RAII，守卫需显式 `unlock()` 或 `Mutex.with`；无定时等待、`try_wait`、读写锁升级/降级、公平性保证；`RwLock` 写者可能饥饿；`Condvar` 只与 `Mutex` 配合。
- 守卫是裸锁指针：`MutexGuard`/`RwReadGuard`/`RwWriteGuard` 复制不重新加锁；`RwReadGuard` 拷贝重复解锁在仍有其它读者时无法检测且会破坏读者计数（与 ARM64 一致，属用户错误）；`Condvar.wait` 传入未持有的守卫会在解锁校验处 panic。
- 所有同步单元与线程栈由 bump 分配器分配且不回收（`Mutex<T>` 32B、`RwLock<T>` 24B、`Condvar`/`Once` 16B）；`Once` 初始化 panic 时状态停在 running，后续 `call_once` 永久阻塞；`with`/`call_once` 无回滚。
- 与 ARM64 的唯一实现差异是原子指令序列（x86-64 使用显式 `LOCK CMPXCHG` + TSO 普通加载/存储，而非 `ldaxr/stlxr/ldar/stlr`）与线程身份来源（`arch_prctl(ARCH_GET_FS)+1` 而非 `TPIDR_EL0+1`）；布局、futex 值/唤醒次数、panic 文本、闭包 ABI（初始化闭包无参数、x64 `R10=closure+8`）与语义一致。
- 性能注意：每次需要持有者 id 的操作（`lock`/`try_lock`/`unlock`、RwLock 读/写/解锁、`once` 之外的 `Condvar.wait` 重加锁等）都会调用一次 `arch_prctl(ARCH_GET_FS)` 读取 FS 基址并 +1（x86-64 基线指令集没有 `rdfsbase`；未使用 FSGSBASE 以避免额外 CPU 特性依赖）。语义正确、测试均在预算内，但临界区固定开销高于 ARM64 的 `TPIDR_EL0` 读取，属后续性能优化项（例如仅在需要 owner 校验的路径读取、或用 `rdfsbase` 探测/缓存线程 id）。
- 验证局限：本工作树所有 x64 运行验证均在 ARM64 Linux 主机 + `qemu-x86_64-static` 上完成；真实 x86-64 硬件/WSL2 与 Windows 主机未运行；`Asm::cmpxchg` 为新增编码器指令（`LOCK` 前缀 + `0F B1 /r`），已由 objdump/capstone 与 `atomic.elf` 验证，但未在真实 x86-64 CPU 上实测。

## 23. 系统编程 L0 切片：`unsafe`/裸指针/volatile/布局/repr 与原子/Ordering/fence（0.5.0-dev）

> 本节记录 x86-64 Linux 后端对 ARM64 系统编程 L0 切片（commit `033da6b` / merge `2dea17f`：unsafe/裸指针/volatile/布局/repr；commit `b41a0ec` / merge `780a983`：原子/Ordering/fence）的代码生成移植。改动集中在 `src/x64_codegen.cpp`、`src/x64.hpp`/`src/x64.cpp`、`tests/x64/**`、`tests/x64/run_x64_tests.py` 与本文件；`src/native_*`、`src/parser.cpp`、`src/sema.cpp`、`src/types.cpp`、`src/ast.hpp`、`src/x64_runtime.*`、`src/x64_win.cpp`、`src/pe64.*`、`src/main.cpp` 均未改动（语法、类型检查、布局计算、LSP、格式化全部复用共享实现）。`src/x64_runtime.*` 无需新增运行时辅助：bump 分配器 `h_rt_alloc` 已返回 16 字节对齐（因此原子单元 8 字节对齐）且永不回收、零初始化；`h_rt_panic` 已提供统一 panic 文本/exit 101。x86-64 Linux 语言面至此已无 `x64 backend:` 不支持项；`x86_64-windows` 目标继续在生成代码前整体拒绝系统编程切片（保留 `... are not supported by the x86_64-windows target yet` 诊断且不产出文件）。§22.4 的跨目标审计“172/172”由本节解除：10 个系统/原子语料全部解锁，达到 **182/182 matched、0 unsupported、0 failures**。

### 23.1 裸指针、`unsafe`、volatile 与 repr 布局（`src/x64_codegen.cpp`）

- **指针表示**：`*const T`/`*mut T` 是 64 位地址，活值在 RAX（与 Int 相同），栈槽/数组元素/结构体字段/枚举负载/Map 值均为 8 字节。`needsClone` 对指针为 false（复制地址，不深克隆所指对象）；`typeKey` 新增 `P(m|c)<pointee>Z`。`checkValueTypeRec` 在 Linux 目标递归校验 pointee 并接受指针（递归类型经指针断开，如 `struct Node { next: *const Node }` 由既有 `active` 集合截断），Windows 目标仍报 `type '...' is not supported by the x86_64-windows target yet`。
- **取地址**（`addr_of`/`addr_of_mut` 内建，`emitPlaceAddr`）：局部变量取 `lea RAX, [rbp-8*slot]`（即保存该变量 8 字节值/结构体句柄的槽地址，与 SPEC §14.2 一致）；结构体字段 = 求值基址（结构体句柄）+ `computeStructLayout` 偏移；数组元素 = 数组头 `arr+16+idx*8`（带无符号越界检查，越界 `panic: array index out of bounds`）；`*p` 直接返回指针值（`addr_of(*p)` 与 `p` 同址）。x64 后端原本就把所有局部变量和临时值放在 8 字节栈槽中，**没有任何标量寄存器提升**，因此取地址天然稳定，无需像 ARM64 那样为含 `addr_of` 的函数关闭提升。
- **解引用与写**：`Unary "*"` 读（`emitLoadThroughPtr`）：Bool `movzx8`，Float 读位模式进 XMM0，Unit 返回 0，其余（Int/指针/聚合句柄）8 字节 `mov`；聚合读返回借用句柄，所有所有权位置（let/赋值/返回/聚合字面量/闭包捕获/写指针等）仍由既有的 `maybeCloneValue` 按值深克隆，`p.read()` 则按 ARM64 显式克隆聚合。`*p = v`/`*p += v` 等复合赋值与 `p.write(v)` 按 `pointerValueWidth`（Bool 1 字节 `strb`、Unit 0 字节 no-op、其余 8 字节；Float 位模式 8 字节）写回；`read`/`read_volatile` 各发射恰好一条加载、`write`/`write_volatile` 各发射恰好一条存储（聚合为句柄加载/存储 + 克隆），编译器不做 DCE/重排。`(*p).field`、`arr[i].field`、`*p` 作为可变 place 均接入 `emitAssignToAddress`/`emitLValueAddr`。
- **指针方法**（`emitPointerMethod`）：`is_null`（地址==0，`sete`+`movzx8`）、`add`/`sub`/`offset`/`byte_add`/`byte_sub`（按 `n*typeSizeOf(pointee)` 或 1 字节缩放；pointee 为 `Unit` 时 no-op 但计数仍求值；负偏移按二进制补码）、`read`/`read_volatile`/`write`/`write_volatile`。求值顺序与 ARM64 相同（接收者先于参数；`write` 先地址后值）。
- **转换与比较**：`expr as Type` 求值操作数即完成——支持的 `Int`↔裸指针、裸指针↔裸指针、`Int`↔`Int` 在 x64 上都是保留 64 位位模式（无符号/截断语义与 ARM64 的 no-op 一致；H 只有 64 位 Int）。`*mut T`→`*const T` 隐式转换由共享 sema 改类型，代码生成原样传递地址。指针 `==`/`!=` 在 `evalCompare` 与 `emitEqHelper` 中按地址 `cmp`（结构体/数组/枚举内嵌指针字段的相等、trait 对象相等 thunk 也经此路径）；`isDynComparable` 对指针返回 true，与 ARM64 一致。
- **全类型位置**：指针可作为局部/参数/返回/结构体/枚举/Array/Map 值/Option/Result/Box/闭包捕获/泛型实参与 type key；代码生成的 `requireValueType`/`typeKey`/`checkInstantiationType` 均接受。指针不可格式化/排序/作 Map 键（共享 sema 拒绝；结构体内嵌指针在格式化辅助函数发射时报 `cannot format a value of type '...'`，与 ARM64 相同）。
- **布局/repr**：所有 x64 结构体字段访问改为 `computeStructLayout(sdef, args)`（`src/types.cpp` 共享，支持 `#[repr(C)]`/`#[repr(packed)]`/`#[repr(align(N))]`/组合与泛型实参实例化；默认布局保持 i*8、n*8、align 8、空结构体 0/1 不变）。字段存储宽度：Bool 1 字节、Unit 0 字节、其余 8 字节；偏移来自布局（`emitLoadFieldBits`/`emitStoreFieldBits`/`emitAddOffset`）。x86 允许非对齐 8 字节 `mov`，因此 `repr(packed)` 字段直接按偏移读写、无需拆分。已接入的**全部**结构体处理路径：
  - 字段读/写/复合赋值（`evalField`、`evalAssign`、`emitAssignToAddress`、`emitLValueAddr`、`emitPlaceAddr`）；
  - 结构体字面量（`evalStructInit` 按 `layout.size` 分配、按偏移/宽度存字段；`Addr_of` 字段偏移与 `offset_of` 一致）；
  - 深克隆辅助函数（`emitCloneHelper` 按 `layout.size` 分配并逐字段宽读写/克隆）；
  - 相等辅助函数（`emitEqHelper`）、格式化辅助函数（`emitStrHelper`）；
  - 结构体模式匹配（`emitPatternMatch` 按偏移/宽度取字段到临时槽）；
  - 函数字段调用（`FieldFunction` 分支按偏移/宽度取闭包句柄）；
  - `dyn Trait` 包装（vtable 的 clone/eq/str thunk 分别调用上述结构体辅助函数；`Box<dyn>`/`Array<dyn>` 等按动态克隆走同一路径）；
  - 数组/Box/Map/Option/Result/泛型/闭包内的结构体值（句柄为 8 字节，解引用路径经上述字段/克隆/相等/格式化辅助函数）。
- **布局查询**：`size_of::<T>()`/`align_of::<T>()`/`offset_of::<T>("field")` 由共享 sema 在编译期求值（含泛型实参实例化、指针 8/8、Atomic/Ordering 8/8、枚举句柄 8/8），x64 `evalBuiltinCall` 直接发射 `e->int_value` 立即数，无运行时计算。
- **限制**：字段偏移/结构体大小超 32 位（>2 GiB）的极端声明被明确拒绝（`struct field offset is too large for the x64 backend`，实际不可分配）；其余语义/UB 契约与 ARM64 一致（无生命周期/别名/空指针/对齐检查）。

### 23.2 原子类型、`Ordering` 与屏障（`src/x64_codegen.cpp`、`src/x64.hpp`/`src/x64.cpp`）

- **类型与句柄**：`checkValueTypeRec` 在 Linux 目标接受 `Atomic`/`Ordering`；`typeKey` 为 `Tb/Te/Th/Tw/Td/Tz`（Bool/U8/U16/U32/U64/Usize）与 `Q`；`needsClone=false`（复制句柄）。`Atomic*::new(v)`（`evalBuiltinCall`）求值后调用 `h_rt_alloc(8)`（16 字节对齐 bump 分配、零初始化、永不回收）得到 8 字节单元，并用普通窄存储（`strb`/`strh`/`mov32`/`mov`）写入截断后的初始值（`AtomicBool` 0/1）。句柄在结构体/Array/Map/Option/Result/Box/Mutex/dyn 负载/闭包捕获/递归类型中均按指针复制共享同一单元；`Ordering` 是 8 字节 Int 标量（0..4），`Ordering::Relaxed/Acquire/Release/AcqRel/SeqCst` 在 `evalIdent` 的 `BuiltinConst` 分支发射立即数；`const O: Ordering = ...` 经既有惰性常量路径存为 8 字节值。
- **宽度/截断/零扩展**：`AtomicBool`/`AtomicU8` 1 字节、`AtomicU16` 2 字节、`AtomicU32` 4 字节、`AtomicU64`/`AtomicUsize` 8 字节。值参数（`new`/`store`/`swap`/`compare_exchange` 的 current/new/`fetch_*` 操作数）经窄存储或寄存器掩码截断到宽度；加载用 `movzx8`/`ldrh`/`mov32`（零扩展）/`mov` 64 位；`AtomicU64`/`Usize` 读回完整位模式（高位为 1 时为负 Int）。`AtomicBool` 只支持 load/store/swap/CAS/weak，`fetch_*` 由共享 sema 拒绝。
- **x86-64 指令方案**（单元 8 字节对齐；`<w>` 为 1/2/4/8 字节，分别使用 AL/AX/EAX/RAX 与 8/16/32/64 位内存操作数；x86 TSO 下普通加载即 acquire、普通存储即 release）：

| 操作 / 序 | Relaxed | Acquire | Release | AcqRel | SeqCst |
|---|---|---|---|---|---|
| `load` | 类型化 `mov`/`movzx` | 同左（TSO 加载即 acquire） | —（sema 拒绝） | —（sema 拒绝） | 类型化 `mov` + `mfence`（保守，对应 ARM64 SeqCst load 后额外 DMB） |
| `store` | 类型化 `mov` | —（sema 拒绝） | 同左（TSO 存储即 release） | —（sema 拒绝） | 类型化 `mov` + `mfence` |
| `swap` | `xchg r/m<w>, r`（内存目标隐含 LOCK，满屏障） | 同左 | 同左 | 同左 | 同左 |
| `fetch_add`/`fetch_sub` | `lock xadd r/m<w>, r`（旧值在 r；`sub` 加二进制补码取负的操作数，均按模 2^宽度回绕） | 同左 | 同左 | 同左 | 同左 |
| `fetch_and`/`or`/`xor` | `lock cmpxchg r/m<w>, r` 循环（期望在累加器；失败取实际值重试；返回旧值） | 同左 | 同左 | 同左 | 同左 |
| `compare_exchange(_weak)` | 单次 `lock cmpxchg r/m<w>, r`（期望在 AL/AX/EAX/RAX；成功 `Result::Ok(旧值)`，失败累加器=实际值→`Result::Err(实际值)`） | 同左 | 同左 | 同左 | 同左 |

  - 所有带 LOCK 的 x86 指令本身是满内存屏障并参与全局 SeqCst 序；因此所有序的 RMW/CAS 使用同一 LOCK 序列（强于 Relaxed/Acquire/Release/AcqRel 所需，且满足 SeqCst），无需额外 `mfence`。`load`/`store` 的 SeqCst 额外加 `mfence` 是保守方案（简单且与 ARM64 保守 DMB 方案对应；x86 上 SeqCst load 其实可用普通 `mov`，SeqCst store 也可用 `xchg`，本实现选择 `mov`+`mfence`）。
  - `compare_exchange_weak` 与强版本相同（x86 单次 `lock cmpxchg` 不会虚假失败，弱版本直接等价于强版本，符合 SPEC 契约）。
  - `fetch_and/or/xor` 用 `lock cmpxchg` 循环而非“lock and/or/xor”是因为 x86 的 `and`/`or`/`xor` 不返回旧值（且 `lock and/or/xor` 不产生旧值）；循环每次从当前值计算新值（两侧均已零扩展/截断到宽度）并 `cmpxchg`，失败时把实际值零扩展后重试。`fetch_add/sub` 用 `lock xadd` 直接返回旧值；`swap` 用隐含 LOCK 的 `xchg` 返回旧值。
  - **动态序值校验**：非直接 `Ordering::X` 实参走运行时路径，指令序列与常量序相同（RMW/CAS 同 LOCK 序列；load/store 分支到类型化加载/存储并在 `==4` 时 `mfence`）。校验与 panic 文本逐字节镜像 ARM64：`load` 仅允许 0/1/4，否则 `invalid ordering for atomic load (load allows Relaxed, Acquire, or SeqCst)`；`store` 仅允许 0/2/4，否则 `invalid ordering for atomic store (store allows Relaxed, Release, or SeqCst)`；RMW 允许 0..4，否则 `invalid memory ordering value`；CAS 先校验两个序值范围（`invalid memory ordering value`），再校验 failure 仅允许 0/1/4（`invalid failure ordering for compare_exchange (failure must be Relaxed, Acquire, or SeqCst)`），最后校验 `failure=Acquire` 要求 success≠Relaxed、`failure=SeqCst` 要求 success=SeqCst（`failure ordering cannot be stronger than success ordering`），校验顺序与 ARM64 一致。
  - `fence(order)`：常量 `Relaxed` 不发指令、`Acquire`→`lfence`、`Release`→`sfence`、`AcqRel`/`SeqCst`→`mfence`；动态序在运行时判 0/1/2，其余（3/4）走 `mfence`（与 ARM64 动态分支一致）。`compiler_fence(order)`：五种序均合法、不发射机器指令（动态实参仍求值），仅返回 Unit=0。
  - **内存模型契约**：x86-64 TSO 下普通加载为 acquire、普通存储为 release；`lock xadd`/`lock cmpxchg`/`xchg` 为满屏障且构成全局 SC 序；SeqCst 的 load/store 追加 `mfence`；`fence` 语义如上。据此 Relaxed 访问 + `fence(Release)`/`fence(Acquire)`、Release/Acquire 原子对提供 happens-before（与 ARM64 相同的用户契约）；H 不做数据竞争检测。
- **新增 `Asm` 指令**（`src/x64.hpp`/`src/x64.cpp`；与既有 `cmpxchg`/`xchg` 并存）：
  - `ldrh`/`movzx16`（`0F B7 /r` + REX.W；`ldrh` 内存形式零扩展）、`strh`（`66 89 /r`）；`mov32(dst, Mem)`（`8B /r`，零扩展）与 `mov32(Mem, src)`（`89 /r`，截断低 32 位）；
  - `xchg8`（`86 /r`）、`xchg16`（`66 87 /r`）、`xchg32`（`87 /r`）；8 位寄存器的 4..7 号（SPL/BPL/SIL/DIL）按需强制 REX 前缀；
  - `xadd8`（`F0 0F C0 /r`）、`xadd16`（`66 F0 0F C1 /r`）、`xadd32`（`F0 0F C1 /r`）、`xadd64`（`F0 48 0F C1 /r`，REX.B/R 按需）；
  - `cmpxchg8`（`F0 0F B0 /r`）、`cmpxchg16`（`66 F0 0F B1 /r`）、`cmpxchg32`（`F0 0F B1 /r`）；既有 64 位 `cmpxchg` 为 `F0 48 0F B1 /r`；
  - `lfence`（`0F AE E8`）、`sfence`（`0F AE F8`）、`mfence`（`0F AE F0`）。
  - 所有新编码已用 capstone 5 与 GNU `x86_64-linux-gnu-objdump` 双反汇编逐条核对（前缀顺序：legacy `66`/`F0` 在 REX 之前；`lock xadd`/`lock cmpxchg` 显式 `F0`；`xchg` 内存目标不加 `F0` 因隐含 LOCK）；`tests/tools/x64_selftest.cpp` 未在本次改动范围内，既有 selftest 仍全过，新指令由 x64 原子夹具在 qemu 下实际执行验证。
- **Windows 目标**：`run()` 仅对 `x86_64-windows` 调用 `rejectSystemsConstructs`/`rejectAtomicConstructs`（保留原诊断：`unsafe blocks/functions, raw pointers, volatile access, layout queries, and repr attributes are not supported by the x86_64-windows target yet` 与 `atomic types/memory ordering are not supported by the x86_64-windows target yet`），不产出 PE 文件；`checkValueTypeRec`/构造器/方法层也保留 Windows 拒绝分支。纯语言 Windows 夹具行为不变。

### 23.3 测试与夹具（`tests/x64/**`、`tests/x64/run_x64_tests.py`）

- **解锁语料（10 个）**：从 `tests/run` 复制 5 个 `systems_*`（`systems_raw_ptr_basic`、`systems_raw_ptr_layout`、`systems_volatile`、`systems_layout_queries`、`systems_ptr_generics`）与 5 个 `systems_atomic_*`（`systems_atomic_counter`、`systems_atomic_cas`、`systems_atomic_widths`、`systems_atomic_fence_order`、`systems_atomic_handles`）的 `.hydro`/`.out` 到 `tests/x64/`，golden 与 ARM64 逐字节一致；跨目标审计由 **172 matched / 10 unsupported** 变为 **total=182 matched=182 unsupported=0 failures=0**（`compiled_no_golden=0`）。
- **新增 x64 夹具（8 个；`.out`/`.err`/`.exit` 均由 ARM64 原生后端采集，并在相同最小环境下与 `--target=x86_64-linux` + `qemu-x86_64-static` 输出/退出码/stderr 逐字节比对）**：
  - `systems_ptr_repr_edges`：repr(C)/packed/align(N)/嵌套/泛型结构体布局查询与指针偏移字段改写（含 unaligned 8 字节读写、对齐字段、`addr_of` 字段相对句柄偏移校验）；指针负偏移（`sub`/`offset(-1)`/`byte_sub`）、`Int` 往返（含 `-1 as *mut Int`）、指针↔指针转换、`*mut→*const` 隐式转换（含函数参数）、空指针/is_null、`Unit` 指针算术 no-op；packed 结构体指针缩放（`add(2)` = 2*size_of::<Packed>()）与 Bool 指针缩放、`*p` 复合赋值/读写/`read`/`write`、聚合解引用克隆语义、`addr_of_mut` 数组元素与 `addr_of(*p)`/`addr_of_mut(*p)`；volatile Bool/Int/Float 与 packed/聚合 volatile；指针在 repr(C) 结构体/Array/Map/Box/Option/闭包/泛型函数中；repr 结构体格式化/相等/克隆/模式匹配/数组元素克隆/Box repr 结构体；`*mut` 指针经 `ptr_id` 传参的隐式 coercion。
  - `systems_repr_dyn`：`dyn Trait` 负载为 repr(C) 与 repr(packed) 结构体时的 vtable clone/eq/str thunk（值语义克隆、动态相等、格式化、数组/Box 元素深克隆）。
  - `systems_atomic_edges`：AtomicBool/U8/U16/U32/U64/Usize 全部宽度截断/回绕/零扩展、`fetch_add/sub/and/or/xor` 旧值、swap、CAS/weak 成功与失败 `Result` 值、五种 `Ordering` 常量分别用于 load/store/swap/fetch/CAS、动态 Ordering 合法路径（load/store/swap/fetch/CAS 含动态 success/failure 组合）、`fence`/`compiler_fence` 全部常量与动态参数、Atomic 在 repr(C) 结构体/泛型结构体/Array 中共享句柄。
  - `systems_atomic_threads`：4 线程 `fetch_add`/`fetch_sub` 计数、3 线程 CAS 自旋计数、Release/Acquire + SeqCst fence 消息传递、跨线程共享结构体原子字段、3 线程 SeqCst `fetch_add`、Mutex 负载中的原子句柄共享。
  - 4 个动态序 panic 夹具（`.exit`=101，`.out` 为空，`.err` 与 ARM64 panic 输出逐字节一致）：`systems_ordering_panic_load`（`panic: invalid ordering for atomic load (load allows Relaxed, Acquire, or SeqCst)`）、`systems_ordering_panic_store`（`panic: invalid ordering for atomic store (store allows Relaxed, Release, or SeqCst)`）、`systems_ordering_panic_cas_fail`（`panic: invalid failure ordering for compare_exchange (failure must be Relaxed, Acquire, or SeqCst)`）、`systems_ordering_panic_cas_strength`（`panic: failure ordering cannot be stronger than success ordering`）。
- **Windows 拒绝检查（3 项 CLI 检查，`run_x64_tests.py::test_windows_systems_reject`）**：`windows-target-reject-pointers`（`systems_raw_ptr_basic.hydro`）、`windows-target-reject-repr`（`systems_raw_ptr_layout.hydro`）期望 systems 总诊断，`windows-target-reject-atomics`（`systems_atomic_widths.hydro`）期望 atomic 总诊断；均要求退出码 1、stderr 含目标专属诊断且不写输出文件。
- **夹具计数**：`tests/x64/run_x64_tests.py` **251 passed, 0 failed** = **212** 正向/panic 夹具（194 基线 + 18 新增：10 语料复制 + 8 新夹具）+ 1 unsupported + 14 FFI 检查 + **24** CLI/ELF（21 + 3 Windows 拒绝）。

### 23.4 验证（2026-12-20，ARM64 Linux 主机 + `qemu-x86_64-static`；Windows 主机关闭）

- `make clean && make -j4`：成功，`-Wall -Wextra` **0 警告**。
- `python3 tests/run_tests.py`：**546 passed, 0 failed**（与基线一致；含 `fmt/repo_clean`，新增夹具均已 `hydrogen fmt` 格式化）。
- `python3 tests/native_diff.py --write-report`：**TOTAL: 349/349 passed, 0 failed**（ARM64 后端未改动；仅报告哈希/时间 churn，提交前恢复 `tests/native_diff_report.md` 避免无关改动）。
- `python3 tests/x64/run_x64_tests.py`：**251 passed, 0 failed**（212 正向/panic + 1 unsupported + 14 FFI + 24 CLI/ELF；基线 230）。
- `python3 tests/x64_corpus_audit.py`：**total=182 matched=182 unsupported=0 compiled_no_golden=0 failures=0**（基线 172 matched / 10 unsupported）。
- `python3 tests/stability_smoke.py`：**44 cases, 0 failures**；`./build/hydrogen fmt --check --quiet` 通过；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py`：**ALL CHECKS PASSED**；`python3 tests/x64_large_frame_diff.py`：**cases=20 failures=0**；`python3 tests/games/run_game_tests.py`：**38 passed, 0 failed**。
- `python3 tests/windows/run_windows_tests.py`（本地）：**174 passed, 0 failed**（Windows 目标对系统编程切片/原子保持清晰拒绝且 PE 输出不变）。
- `bash tests/run_sanitizers.sh`：通过（sanitized 编译器下前端/native 扫描 + x64 全量夹具 **251/251**，无 ASan/UBSan 报告）。
- 跨实现差分：18 个新增/复制的系统与原子夹具的 ARM64 原生后端 stdout/stderr/退出码与 x64+qemu 逐字节一致；多线程夹具（`systems_atomic_threads`）在 x64 下重复运行 3 次输出稳定。

### 23.5 限制与剩余工作

- **x86-64 Linux 语言面**：系统编程 L0 切片已于本分支实现；数组模式/`Set<T>`/系统钩子/调用约定已并入 main（见 §24 与 SPEC §4.9）；确前置拒绝）。剩余 x86-64 Windows 的 W1–W5（IO/线程/网络/FFI/test 模式/图形音频；系统编程切片与同步原语在 Windows 目标保持清晰前置拒绝且不产出二进制）、真实 x86-64/Windows 主机实机验证与性能优化。
- **系统切片限制（与 ARM64 相同）**：无生命周期/别名/有效性/对齐/边界运行时检查；空指针解引用、悬垂/无效/越界指针、通过指针读写未初始化内存属 UB；无 `Drop`/RAII/借用检查/`&T`；`addr_of` 不能用于字面量/运算结果/字符串元素/Map 元素/`Array<Bool>` 元素/闭包按值捕获变量（共享 sema 诊断与 ARM64 一致；注意 x64 的数组元素槽实际均为 8 字节、`Array<Bool>` 并未位打包，但为跨后端一致仍保留该拒绝）；`repr` 仅作用于结构体，枚举布局固定为 8 字节堆句柄；无内联汇编/naked 函数/调用约定属性/`no_std` core。
- **原子/屏障限制（与 ARM64 相同）**：无 `AtomicPtr`、有符号/128 位原子、`fetch_min/max/nand/update`、`wait/wake`、`get_mut`/`into_inner`、静态/常量原子初始化；无 `Default`/`Clone`/`Drop`/格式化/相等/排序/Map 键/trait 实现；无按位置 SC 证明或形式化内存模型验证。`Ordering` 只有 5 个常量且不能运算/比较/转 Int，因此 `invalid memory ordering value`（RMW 动态序范围校验）与 CAS 校验分支中的越界路径在 H 源程序中不可达，仅作与 ARM64 相同的防御性保留。
- **x86 实现取舍**：SeqCst load/store 采用 `mov`+`mfence` 保守方案（非最小屏障）；RMW/CAS 一律为 LOCK 指令（满屏障，按序统一序列，无 ARM64 那样的 LDXR/STXR 独占重试或 LSE 优化）；`fetch_and/or/xor` 为 `lock cmpxchg` 循环（高竞争下可能自旋）；所有原子单元 8 字节、bump 分配不回收；无退避/yield。性能未调优（LOCK 前缀成本、普通 load/store 的 RMW 简化、SeqCst 两张 `mfence`）。
- **新增编码器指令验证范围**：`ldrh`/`strh`/`movzx16`/`mov32(mem)`/`xchg8/16/32`/`xadd8/16/32/64`/`cmpxchg8/16/32`/`lfence`/`sfence`/`mfence` 已由 capstone 与 GNU x86-64 objdump 反汇编核对并经 qemu 下原子夹具执行；`tests/tools/x64_selftest.cpp` 未修改（不在本次写入范围），真实 x86-64 CPU 上尚未实测；`Asm` 原有 `xchg`/`cmpxchg` 编码不变。
- **验证局限**：所有 x64 运行验证在 ARM64 Linux 主机 + `qemu-x86_64-static` 上完成；真实 x86-64 硬件/WSL2 与 Windows 主机未运行（`win` 主机关闭）。`x86_64-windows` 目标仅验证了清晰拒绝与无输出，未实现系统编程切片/原子（属 W1–W5 之后的 Windows 语言面工作）。

## 24. 收尾：数组模式、`Set<T>` 与 `no_std` 风格系统钩子（x86-64 Linux；0.5.0-dev）

本节补齐 x86-64 Linux 与 ARM64 原生后端之间最后的语言面差距；实现仅改动 `src/x64_codegen.cpp`、`src/x64_runtime.cpp`、`src/x64_runtime.hpp` 与 `tests/x64/**`（ARM64 后端、共享解析/语义分析 `parser`/`sema`/`types` 未改动）。x86-64 Windows 目标保持整程序清晰前置拒绝（`... is not supported by the x86_64-windows target yet`，不产出二进制）。

### 24.1 数组模式（`Pattern::Kind::Array`）

- 语义分析/解析共享 ARM64 路径：`Pattern` 的 `has_rest`/`rest_pos`/`rest_name`/`rest_has_binding`、模式矩阵穷尽性、`if let`/`while let` 脱糖为 `match`/`loop`、or-pattern/range/guard/struct/enum 嵌套均由共享前端处理。
- `emitPatternMatch` 的 Array 分支（`src/x64_codegen.cpp`）：数组布局 `[0]=len, [8]=cap, [16+8i]=槽`；固定长度模式检查 `len == n`，rest 模式检查 `len >= prefix + suffix`（`rest_pos` 为前缀个数，后缀 = `args.size() - rest_pos`）；前缀在下标 `0..prefix-1`，后缀在下标 `len-suffix..len-1`；元素模式递归匹配。
- 值语义：`patternHasBindings` 递归判断子模式（含嵌套 rest 绑定）是否引入绑定；若元素类型需要深克隆（`Array`/`struct`/`enum`/`Map`/`Set`/`Box`/`dyn`/`Iterator`）且子模式有绑定，则在匹配前调用 `ensureCloneHelper(elemT)` 深克隆元素，绑定不别名 scrutinee。rest 绑定 `..name` 构造新的 `Array<T>`：`[..all]` 直接克隆整个数组；其余情况 `h_rt_arr_new(n)` 建容量 n 的新数组、逐元素加载（下标 `prefix+i`）并按需深克隆后写入，长度设为 n；`..`/`.._` 不产生绑定。
- `Array<Bool>`：x64 数组槽统一为 8 字节（**不做位打包**，见 §23.5/§24.5），Bool 元素以 0/1 槽值参与字面量模式比较与绑定；因为位打包对 H 安全语言不可观测，所有数组模式夹具（含 `array_patterns_exhaustive` 的 Bool 字面量矩阵）与 ARM64 golden 逐字节一致。`addr_of` 对 `Array<Bool>` 元素的共享 sema 拒绝保持不变。
- `if let`/`while let`/guards 直接复用既有 `evalMatch`（parser 脱糖），嵌套数组模式在 struct/enum/Option/Result 负载中工作；深克隆绑定/rest 快照在被匹配数组随后被修改时保持独立。
- 移除了 Linux 的整程序前置拒绝；Windows 目标保留 `x64 backend: array patterns are not supported by the x86_64-windows target yet`。

### 24.2 `Set<T>`

- 运行时（`src/x64_runtime.cpp` 的 `emitX64SetRuntime`，布局/语义镜像 ARM64 `src/native_rt_map.cpp`）：32 字节头 `[0]=len, [8]=cap, [16]=entries, [24]=reserved`，8 字节元素槽，线性扫描；标签：`h_rt_set_new`, `h_rt_set_len`, `h_rt_set_clear`, `h_rt_set_contains`, `h_rt_set_insert`, `h_rt_set_remove`, `h_rt_set_values`, `h_rt_set_clone`（内部 `h_rt_set__find`/`__reserve`/`__push_entry`）。`new` 接受容量提示（负数按 0、上限 2^36），`reserve` 0→4 后倍增并经 `h_rt_realloc` 扩容；`remove` 删除后把后续槽整体左移一槽**保持插入顺序**；`values` 新建容量=len 的普通 `Array` 并按克隆回调复制；`clone` 新建集合逐元素克隆；相等回调复用 `h_rt_map__eq`（回调为 0 时按 64 位槽相等）。
- 代码生成（`src/x64_codegen.cpp`）：`checkValueTypeRec` 接受任意值类型元素（嵌套 `Set`/struct/enum/Option/Array/Map 等）；`typeKey` 为 `T[...]`；`needsClone` 包含 `Set`；`resolveTraitImpl`/`isDynPrintable`/`isDynComparable` 递归元素类型。
  - 字面量 `Set { ... }`：`evalSetLit` 分配空集合并按求值顺序 `insert`；元素按所有权规则深克隆（Float 以位模式槽传递）。
  - 构造：`Set::new()` 与 `Set::new::<T>()`（`evalBuiltinCall` 的 `Set::new`，`exprMentionsSystems` 原本已豁免该 turbofish）。
  - 方法：`emitSetMethod` 实现 `len`/`is_empty`/`insert`/`contains`/`remove`/`clear`/`values`/`iter`/`into_iter`；`insert`/`remove` 返回 Bool（`h_rt_set_insert`/`h_rt_set_remove` 的 1/0）；`iter`/`into_iter` 对 `values()` 数组做快照并包成 `Array` 迭代器节点（后续集合修改不影响已创建迭代器）。
  - 克隆/相等/格式化：clone 辅助调用 `h_rt_set_clone` 并传元素 clone 回调；`==`/`!=` 为**顺序无关**结构相等（先比长度，再对 a 的每个元素在 b 中 `h_rt_set_contains`，元素相等用 `ensureEqHelper`；Float 使用有序相等：`-0.0 == 0.0`、NaN 永不命中）；str 辅助输出 `Set([e1, e2, ...])`（按插入顺序递归格式化元素）；`len(set)` 内建调用 `h_rt_set_len`。
  - 值语义：`Set` 句柄在 `let`/赋值/返回/字段/数组/Map/闭包捕获/`const` 读取等拥有位置按 clone 辅助深克隆；集合作为 struct 字段/Map 值/Array 元素/泛型实参/闭包捕获与参数均可；`map[key].insert(...)` 直接修改 Map 槽中的集合头（头永不移动）。
- 移除了 Linux 的整程序前置拒绝；Windows 目标保留 `x64 backend: Set<T> is not supported by the x86_64-windows target yet`。

### 24.3 系统钩子（SPEC §14.7）：`#[panic_handler]`、`#[global_allocator]` 与 `raw_alloc`/`raw_free`

- 编译期接线：`src/x64_runtime.hpp` 新增 `X64RuntimeHooks`（`panicHandler`/`allocatorFactory`/`allocatorAlloc`/`allocatorDealloc`/`customAllocator`）；`emitX64Runtime`/`emitX64Start` 接收该结构（默认空，保持 `x64_math_test` 等既有调用方兼容）。`run()` 在发射运行时前从 `sem_.panic_handler`、`sem_.global_allocator_factory`、`sem_.global_allocator_impl` 取得标签（`ensureFunction`/`ensureMethod`）。无钩子时发射的代码与旧行为一致（默认 bump 分配器、默认 panic/exit 101、worker 捕获路径）。
- `#[panic_handler]`：`h_rt_panic` 在注册 handler 时不再发射默认 stderr/`exit_group(101)` 与 worker 捕获路径，而是 `sub rsp,8` 对齐后 `call handler`（RDI=消息 String，`[RDI-8]`=长度），随后 `ud2`（handler 类型为 `fn(String) -> Never`，防御性陷阱）。`h_rt_panic_oob`/`h_rt_assert_fail`/所有运行时 panic 与代码生成的 panic 调用都经 `h_rt_panic`，统一路由；**worker 线程 panic 也直接进入 handler**（在 worker 上运行；handler 的 `exit` 是 `exit_group`，终止进程）。
- `#[global_allocator]`：`_start` 在清 FS 后、调用 `h_main` 前调用工厂，将返回值写入 `h_alloc_self`，随后置 `h_alloc_ready = 1`；此前（工厂自身运行期间）的分配走 bootstrap bump 分配器。`h_rt_alloc` 在 `h_alloc_ready == 1` 时：`total = (size + 31) & ~15`，调用 `Allocator::alloc(self, total)`，返回 0 则 panic `out of memory`；成功则把整块（total 字节）清零、写 16 字节块头 `[tag=1, total]` 并返回 `chunk+16`（保持既有调用方依赖的零初始化语义与 16 字节对齐）。`h_rt_realloc` 对 tag==1 的自定义块执行 alloc-new（经 `h_rt_alloc` 即用户 alloc 钩子）+ 复制 `min(old_total, new_total)-16` 字节 + 调用 `Allocator::dealloc(self, old_chunk, old_total)`；bootstrap 块（tag==0）走默认复制路径且不交给用户 dealloc。为与 ARM64 一致并让自定义分配的数组/Map/Set 增长触发 dealloc：`h_rt_arr_push`、`h_rt_map__reserve`、`h_rt_set__reserve` 均经 `h_rt_realloc` 扩容（默认 bump 路径分配新块+复制，旧块泄漏；自定义路径释放旧块）。`h_rt_thread_join` 的 worker 错误重抛仍经 `h_rt_panic`。
- `raw_alloc`/`raw_free`：`h_rt_raw_alloc(RDI=size)` 直接 `mmap(MAP_PRIVATE|MAP_ANONYMOUS, RW)`，`total = (size + 16 + 4095) & ~4095`，`[ptr-8]=total`，返回 16 字节对齐且全零的 `chunk+16`；`size <= 0`、`size > 1 TiB` 或 mmap 失败返回 0（不 panic）；`h_rt_raw_free(RDI=ptr, RSI=size)` 对非空指针按 `[ptr-8]` 长度 `munmap(ptr-16, total)`，空指针为 no-op；二者完全不经过 H 堆与全局分配器（可在钩子中安全调用）。代码生成在 `evalBuiltinCall` 中实现 `raw_alloc(size)`（返回 `*mut Bool`）与 `raw_free(ptr, size)`（先求值 ptr、再求值 size，返回 Unit 0），仅 `unsafe` 上下文可调用，与 ARM64/共享 sema 一致。
- Windows 目标保留 `x64 backend: no_std-style system hooks (panic handler, global allocator, raw_alloc/raw_free) are not supported by the x86_64-windows target yet`；Linux 不再整程序拒绝。

### 24.4 夹具与计数

- 从 `tests/run` 逐字节复制的 12 个夹具（`.hydro`/`.out`/`.err`/`.exit` 与 ARM64 golden 相同）：`array_patterns_exhaustive`、`array_patterns_generics`、`array_patterns_match`、`array_patterns_sugar`、`set_basics`、`set_elements`、`set_generics_iter`、`systems_panic_handler`、`systems_panic_assert`、`systems_panic_oom`、`systems_allocator_pool`、`systems_raw_alloc`。
- 新增 9 个边界夹具（golden 由本仓库 ARM64 后端在本机 aarch64 Linux 生成，x64+qemu 输出/stderr/退出码逐字节对比一致）：
  - `array_patterns_edges`：前缀+中缀+后缀 rest、嵌套数组/结构体/enum 负载、`if let`/`while let`、guards、泛型 `Array<T>`、or/range 模式、深克隆快照独立性。
  - `array_patterns_bool_edges`：`Array<Bool>` 字面量矩阵、Bool 绑定/rest、嵌套 Bool 数组、guard/`if let`/`while let`、泛型、深克隆、`filled_array`。
  - `set_edges`：`Set<Float>`（`-0.0`/NaN）、`Set<String>`、struct 元素、嵌套 `Set<Set<Int>>`、Bool/Option 元素、插入顺序与删除重插、全部迭代器适配器（map/filter/count/rev/reduce/any/all）、快照独立、`len(set)`、`Map<String, Set<Int>>`、格式化。
  - `set_iter_edges`：数组/Map 元素、泛型 `build<T>`/`member<T>`、字符串/Float/struct 元素、`into_iter`/`values` 快照、删除缺失/重复插入/clear、嵌套集合迭代、`Box<Set>` 与闭包参数值语义。
  - `systems_panic_handler_edges`：函数深处 `panic(format(...))` 路由 handler，自定义 stdout 与退出码 13。
  - `systems_panic_worker_handler`：worker 线程 panic 直接进入 handler（stderr + 退出码 23）。
  - `systems_allocator_edges`：工厂期间 `format`/`eprintln` 使用 bootstrap bump；ready 后字符串/数组/Set/Map 分配与增长走 alloc/dealloc 钩子（首个 alloc/dealloc 打 stderr 标记）。
  - `systems_oom_handler_edges`：池耗尽 → OOM → `#[panic_handler]` 输出 `oom routed: out of memory` 并以 19 退出（无默认 stderr/101）。
  - `systems_raw_alloc_edges`：1/15/16/17/4095/4096/4097 字节对齐与零初始化、首尾字节/Int 往返、100000 字节大块全零与写回、`raw_alloc(0/-100/1TiB+1)` 返回 null、`raw_free(null)` no-op。
- `tests/x64/run_x64_tests.py` 新增 4 项 Windows 前置拒绝检查：数组模式、`Set<T>`、`#[panic_handler]`、`raw_alloc/raw_free`（均要求退出 1、诊断含 `x86_64-windows target yet`、不写二进制）。
- 计数（2026-12-20，ARM64 Linux 主机 + `qemu-x86_64-static`）：
  - `python3 tests/x64/run_x64_tests.py`：**275 passed, 0 failed**（232 个 `tests/x64/*.hydro` 正向/panic 夹具 + 4 个 `tests/x64/ffi/*.hydro` 夹具 + 10 项 FFI 元数据/负例检查 + 1 个 unsupported + 21 项 CLI/ELF + 7 项 Windows 目标拒绝；基线 251）。
  - `python3 tests/x64_corpus_audit.py`：**total=194 matched=194 unsupported=0 compiled_no_golden=0 failures=0**（基线 194 = 182 匹配 / 12 不支持 / 0 失败）。
  - 本次分支本地复测范围与结果见 §24.5；其余全量门禁（native_diff/stability/DWARF/PE64/x64_selftest/large_frame/windows/sanitizer）由 lead 在合并后统一运行。
- 区域定位（并行合并提示）：`src/x64_codegen.cpp` 的改动集中在类型辅助（`checkValueTypeRec`/`resolveTraitImpl`/`needsClone`/`typeKey`/`isDynPrintable`/`isDynComparable`）、`evalExprCore` SetLit、`evalSetLit`、`evalCompare`、`evalMethodCall` 的 Set 分派、`emitSetMethod`、`emitPatternMatch`（`patternHasBindings` + Array 分支）、`evalBuiltinCall`（`raw_alloc`/`raw_free`/`Set::new`/`len`）、`emitValueToStr`、`emitCloneHelper`/`emitEqHelper`/`emitStrHelper` 的 Set 分支、`run()` 的拒绝门与钩子收集；FFI 区域（`emitFfiRuntime`/extern 调用）未改动。`src/x64_runtime.cpp` 的改动集中在 `emitX64SetRuntime`（Map 运行时之后）、`emitX64IoRuntime` 的 `h_rt_realloc`、`emitX64Runtime` 的 panic/alloc/`_start`/`h_rt_raw_alloc`/`h_rt_raw_free`、以及 `h_rt_arr_push`/`h_rt_map__reserve`；`src/x64_win.cpp` 未改动。

### 24.5 限制、剩余工作与复测记录

- **x64 数组 Bool 表示**：x64 数组统一 8 字节槽、`Array<Bool>` 不位打包（与 ARM64 内部布局不同）；安全 H 语言不可观测，数组模式/迭代/格式化/相等/克隆行为与 golden 一致；依赖裸指针/`sizeof` 观察位打包的代码不在支持范围（`addr_of` 对 Bool 数组元素的共享 sema 拒绝保留）。
- **`Set<T>` 性能/范围**：线性扫描 `O(n)`（无哈希/负载因子），`insert`/`contains`/`remove` 每次线性比较；`remove` 保持顺序需移位 `O(n)`；`Set` 仍仅在 x86-64 Linux 与 ARM64 Linux 实现，Windows 前置拒绝；`Set` 迭代器为数组快照（`O(n)` 内存），无惰性无分配迭代；`Set` 不能用作 `Map` key（共享 sema 限制同 ARM64）。
- **系统钩子限制（与 ARM64 一致）**：钩子内不得分配 H 堆值（`format`/字符串拼接/数组构造/`Box::new`/`Atomic*::new`/带格式化参数的 `println` 等会递归进入分配器；可用 `raw_alloc`/`raw_free`/原子/字段/纯字面量 `eprintln`）；`self` 值拷贝不得克隆；默认 bump 分配器单次分配永不回收（自定义分配器下仅 `h_rt_realloc` 增长路径会调用 `dealloc`，单次直接分配仍随进程结束释放）；bootstrap（`h_alloc_ready==0`）分配永不交给用户 dealloc；`#[panic_handler]` 无 unwinding/清理，在 worker 线程上调用 handler 后 `exit` 会终止整个进程（handler 必须发散/退出）；`raw_alloc` 每次直接 mmap 一页起（小分配开销大）、`raw_free` 的 `size` 参数仅作契约（实际用隐藏头长度）、无 `mremap`/部分释放/可执行内存；无 freestanding 目标/自定义入口。
- **Windows 目标**：原子/同步原语、数组模式、`Set<T>`、系统钩子继续清晰前置拒绝且不产出二进制（W0–W5 已实现 IO/线程/网络/FFI/图形音频，unsafe/裸指针/volatile/布局/repr 于 W5 启用；原子/同步与 Set/数组模式/钩子待后续 Windows 语言面工作）；`windows` 本地测试预期保持 422（本次分支本地未复跑，由 lead 合并后复验）。
- **验证局限**：所有 x64 运行仍在 ARM64 Linux 主机 + `qemu-x86_64-static` 上完成；真实 x86-64 硬件/WSL2 与 Windows 主机未运行；性能未优化（Set 线性扫描、Bump 分配器、数组 `push` 的 realloc 复制旧容量等）。
- **本次分支本地复测记录（2026-12-20；按 lead 的加速要求跳过 sanitizer 与无关全量门禁，其余由 lead 合并后统一运行）**：`make clean` 后重新编译（`make -j4`，唯一一次中断后继续完成剩余目标）`-Wall -Wextra` **0 警告**；`python3 tests/x64/run_x64_tests.py` **275 passed, 0 failed**；`python3 tests/x64_corpus_audit.py` **total=194 matched=194 unsupported=0 compiled_no_golden=0 failures=0**；`python3 tests/run_tests.py` **594 passed, 0 failed**；`hydrogen fmt --check --quiet` 通过（新夹具已格式化）。未在本次分支本地复跑：`native_diff`、`stability`、`test-dwarf`、`test-pe64`、`x64_selftest`、`large_frame`、`windows` 本地、`run_sanitizers.sh`（基线分别为 385/385、44、272、通过、通过、20、422、通过；本次改动不触及 ARM64 后端与 Windows 输出路径，预期不变，交由 lead 合并后复验）。

## 25. 合并 main 后最终复测（2026-12-20，含 x64-parity/conv-abi/stdlib-l1/W2）

- 合并提交：`feat/x64-port`（554726c）+ `feat/conv-abi`（3276786）+ `feat/stdlib-l1`（6926055）+ `feat/win-w2`（d5dc3c1）→ main `aa2fe61`；相关文档/计数已同步。
- `tests/x64/run_x64_tests.py`（netns）：**307 passed, 0 failed**（234 正向/panic 夹具 + 7 `tests/x64/ffi/*.hydro` 动态夹具 + 12 FFI 元数据/负例 + 21 CLI/ELF + 33 Windows 构建/拒绝检查；W5 后）。
- `tests/x64_corpus_audit.py`（netns）：**total=200 matched=199 unsupported=1 compiled_no_golden=0 failures=0**（唯一 unsupported：`ffi_abi_aapcs64` —— aapcs64 为 aarch64-linux 专属 ABI，x64 明确拒绝；此前 12 个数组模式/Set/系统钩子夹具全部解锁）。
- `tests/run_tests.py`（netns）：**618 passed, 0 failed**（run 134/native_run 134/compile_fail 199/probes 51/CLI 11/project 8/native 19/native_test 3/fmt 8/HTTP 4/LSP 46/test block 1）；`tests/native_diff.py --write-report`：**403/403**。
- `make test-dwarf`：272 项通过；`make test-pe64`：3802 项通过；`tests/windows/run_windows_tests.py` 本地 **422** / 真机 `--host win --remote-dir F:/H/hydrogen-remote` **424**；`tests/stability_smoke.py` 44；`tests/games/run_game_tests.py` 38；`./build/hydrogen fmt --check --quiet` 通过。
- 新增功能：x64 数组模式/`Set<T>`/系统钩子（§24；12 语料 + 9 边界夹具 + 4 Windows 拒绝检查）；`extern "C"/"aapcs64"/"sysv"` ABI 校验 + `#[link_name]`（SPEC §4.9；+2 run/compile_fail 12/x64 FFI 夹具与 3 项跨目标 ABI 检查）；纯 H 标准库 `stdlib/{regex,datetime,log,httpc}.hydro`（+4 run 夹具，docs/STDLIB.md）；Windows W2（docs/WINDOWS_BACKEND.md §11；+8 tests/windows 夹具；真机 424）。
- 验证局限：x64 网络/并发/FFI 仍以 ARM64 主机 + `qemu-x86_64-static` 为主，WSL2 真实内核验证见 docs/STABILITY.md（上一轮 main 记录 200/0 + 166/0/12）；合并后尚未重跑 WSL/真实 Windows 全量（由 lead 在最终矩阵中复验）；sanitizer 在最终 main 上统一运行。
