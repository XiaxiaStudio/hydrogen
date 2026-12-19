# Hydrogen x86-64 Linux 原生后端（设计契约与实施状态）

> 状态（0.5.0-dev）：x86-64 **编码器/ELF 生成器**（`src/x64.*`）、**MVP 系统调用运行时**（`src/x64_runtime.*`）与 **MVP 代码生成器**（`src/x64_codegen.*`）已完成；x86-64 通过 `--target=x86_64-linux` 选择（在 ARM64 主机上交叉编译产物用 `qemu-x86_64-static` 验证），在 x86-64 主机上 `auto`/默认目标即 x86-64。ARM64 仍是 ARM64 主机的默认目标且行为不变；x86-64 尚未覆盖全部语言特性（见 §8），也尚未发布。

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
  - `Map`/`Json` 等复杂运行时布局与 ARM64 运行时一致（后续阶段移植）。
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
- 明确暂不支持（阶段二起）：`struct`/`enum`/`Option`/`Result`/`match`、闭包/函数值、泛型、trait、Map、`for` over 字符串/数组、JSON/IO/时间/进程/TCP、`extern "C"`/FFI、线程/Channel、`test` 模式。程序用到这些应给出清晰 `NativeUnsupported` 而非崩溃。

## 7. 验证

- `tests/x64/`：x86-64 专用用例（`.hy` + `.out`/`.exit`/`.err`）与 `tests/x64/run_x64_tests.py`：用 `build/hydrogen build --target=x86_64-linux` 构建，用 `QEMU_X86_64` 环境变量或自动探测 `/tmp/x64tools/qstatic/usr/bin/qemu-x86_64-static`、`qemu-x86_64-static`、`qemu-x86_64` 运行；校验 stdout/exit/stderr；验证产物为 EM_X86_64、无 PT_INTERP（无 FFI），并验证构建时 `PATH=/nonexistent`/无 CXX 也成功。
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

已知限制（阶段二及以后）：§6 明确未支持的构造（struct/enum/Option/Result/match、闭包/函数值、泛型、trait、Map/Json、IO/时间/进程/网络/线程、FFI、`test` 模式）以及 Float `%`、`round`/`pow`/三角/对数/指数、`eprintln`、String 索引、`for` over 数组/字符串、嵌套数组、运行时 `args()` 均未实现；`str`/`println` 不支持 Float 格式化；数组仅支持 Int/Float/Bool/String 元素。`x86_64-linux` 的 `test` 模式会报 `x64 backend: test mode not yet supported`。

验证（ARM64 主机交叉编译 + qemu-x86_64-static）：

- `python3 tests/x64/run_x64_tests.py`：56 项全部通过（27 个正向/panic 夹具 + 14 个不支持负例 + 15 项 CLI/ELF 检查）。正向夹具在 `PATH=/nonexistent CXX=/nonexistent` 下编译与运行，并校验 ELF64/EM_X86_64/ET_EXEC、无 PT_INTERP、恰好两个 PT_LOAD（R|X、R|W）、构造 `--target` 各别名、未知目标拒绝、`check --target`、x64 test 模式诊断、`run` 在交叉主机上缺 `HYDROGEN_QEMU` 的明确报错、设置 `HYDROGEN_QEMU` 时的执行，以及宿主默认目标。
- ARM64 回归（后续合并 match guards 后）：`python3 tests/run_tests.py` **316/316**；`python3 tests/native_diff.py --write-report` **196/196**；`./build/hydrogen fmt --check --quiet` 通过；`python3 tests/stability_smoke.py` **44/44**；`X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py` 通过（`src/x64.*` 未改动）。
- `panic_oom` 夹具在 x64 下稳定输出 `panic: out of memory` 并退出 101；ARM64 后端随后亦已修复同一极端输入（容量/分配溢出检查，`tests/run/oom_filled` 回归），两目标均不再段错误。
- 交叉验证局限：所有 x64 验证均在 ARM64 主机 + qemu-x86_64-static 上完成；x86-64 主机本地直接执行与默认目标路径已实现，但本环境无 x86-64 主机，尚未实机运行。
