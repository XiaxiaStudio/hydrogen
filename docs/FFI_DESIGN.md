# Hydrogen 原生后端 C/C++ FFI（动态链接）设计与原型

> **0.5.0-dev 备注**：本文第 0–10 节记录 FFI 设计演进历史，其中“C++ 参考后端”相关内容仅作历史背景；该后端已在 0.5.0-dev 彻底移除，当前唯一后端为自研原生后端（ARM64）。FFI 当前实现、优先级与限制以第 11 节（及后续更新）为准。

> 状态：设计草案 + 独立原型已在 ARM64 Linux 实跑验证。
> 范围：本文件 + `tests/tools/ffi_proto/`；**不修改**生产 `src/`、`Makefile`、`tests/run_tests.py`。
> 目标用例：`tests/run/ffi_demo.hydro`（`extern "C" strlen/atoi/abs/sin/cos`，
> `--include string.h --include stdlib.h --include math.h`，与 libm 链接）。
> 实测环境：Raspberry Pi 5 (aarch64)、Linux 6.18.65+rpt-rpi-2712、glibc 2.41、
> g++ 14.2、GNU ld 2.44（16 KB 页内核；原型 `p_align=0x10000` 同时覆盖 4/16/64 KB 页）。

## 0. 结论摘要（TL;DR）

1. **静态路径完全保留**：只有当程序中存在至少一个 `extern "C"` 声明（且按现有语义提供了
   `--include`）时，原生后端才切换到动态 ELF 产物；没有任何 `extern` 的程序继续走现有
   `a64::Asm::buildElf` 的两段式静态 ELF（ET_EXEC，无 `PT_INTERP`，纯系统调用运行时），
   已有测试与 ELF 布局不变。
2. **动态 ELF 方案**：ET_EXEC（基址 `0x400000`，与静态路径一致）、6 个程序头
   （PT_PHDR / PT_INTERP `/lib/ld-linux-aarch64.so.1` / PT_LOAD R|X / PT_LOAD R|W /
   PT_DYNAMIC / PT_GNU_STACK）、无 section 头。动态段包含 `DT_NEEDED`、
   SysV `DT_HASH`、`DT_STRTAB/DT_SYMTAB/DT_STRSZ/DT_SYMENT`、`DT_PLTGOT`、
   `DT_JMPREL/DT_PLTRELSZ/DT_PLTREL=DT_RELA`、`DT_FLAGS=DF_BIND_NOW`、
   `DT_FLAGS_1=DF_1_NOW`、`DT_BIND_NOW`、`DT_NULL`。所有函数导入都用
   `R_AARCH64_JUMP_SLOT`（1026），由系统 `ld.so` 在启动时 **eager** 解析写入 GOT；
   不需要 lazy resolver，也不依赖 `__libc_start_main`。
3. **PLT/GOT**：GOT 3 个保留槽 + 每导入符号一个 8 字节槽；PLT 桩为
   `adrp x16, page(GOT slot); ldr x16, [x16, #lo12]; br x16; nop`（16 字节对齐），
   调用点 `bl plt_<symbol>`。`DT_PLTGOT` 指向 GOT 首地址，重定位 `r_offset` 指向各槽。
4. **ABI**：沿用原生后端现有调用约定（非 Float 在 x0–x7，Float 在 d0–d7，栈 16B 对齐，
   `Float` 是 double 位模式）；`String` 在进入 C 之前复制为 `len+1` 字节并加 NUL
   （H 字符串 `[ptr-8]=len`、无 NUL 保证），C 返回 `char*` 用已有
   `h_rt_cstr_to_str` 复制回 H String（NULL → 空串）；`Unit` 忽略返回值；`Bool`
   归一化为 0/1。
5. **最容易踩的坑是 C 返回类型宽度/符号性**：H 的 `extern` 声明只有 `Int`，而 C 侧
   `atoi/abs` 返回 32 位 `int`（AArch64 只保证 `w0`，高 32 位未定义/常被零扩展），
   `strlen` 返回 64 位 `size_t`。C++ 后端靠头文件里的原型在 `static_cast<int64_t>(call)`
   时自动做符号扩展；原生后端没有 C 编译器，因此必须有 **C ABI 元数据**。
   推荐阶段一：内置常用 libc/libm 符号表（`atoi/abs` 标 `s32`，`strlen` 标 `u64`）；
   未登记符号的 `-> Int` 默认按 64 位原样读取，并可用 `[ffi] abi` 覆盖表登记
   （包装层约定返回 `int64_t`/`long`）；阶段二可解析头文件。原型的 `cpp-noext`
   反例实测：对一个返回 `int` 的函数不做 `sxtw` 时 `-17` 变成 `4294967279`；
   详见 5.3 的取舍说明。
6. **C/C++ 互操作策略**（用户已确认保留 C/C++ FFI）：
   - **推荐且阶段一即支持**：C++ 库用 `extern "C"` 包装导出 C ABI 函数，H 侧保持
     `extern "C"` 声明；`--link stdc++` 映射 `libstdc++.so.6`，用户库 `--link` 按
     文件名/路径映射；`libstdc++.so.6` 的传递依赖 `libgcc_s.so.1/libm.so.6/libc.so.6`
     由 `ld.so` 自动加载。原型已实跑用户 C++ 库的 `extern "C"` 函数与 `std::string`
     内部使用。
   - **直接调用 Itanium 修饰的 C++ 符号**：机制上完全可行（原型直接调用
     `_ZN4demo5scaleEl` = `demo::scale(long)` 并得到 21），但 H 类型无法反推出 C++ 重载/
     参数类型，因此需要显式“H 名 → 修饰符号”的映射或未来的 `extern "C++"` 声明；
     适合作为阶段二的可选逃生口，不推荐作为默认接口。
   - **异常边界**：C++ 异常**绝不能**穿越 H 帧。原生 H 帧没有 `.eh_frame`/CFI，原型中
     异常逃出 `extern "C"` 包装直接触发 `std::terminate` + SIGABRT（退出码 134）。
     包装层必须 `try/catch (...)` 并返回错误码/哨兵；H 的 panic 也不 unwind，而是
     `exit_group(101)`。
   - **对象边界**：`std::string`、容器、带虚表/析构的对象、按值返回的非平凡类型、
     引用（由 C++ 隐式取地址）都不能直接跨边界；用 `const char*` / `int64_t` 句柄
     （包装层内部转 `void*`）/标量 / double 传递。原型验证了用户 DSO 的全局构造函数
     会由 `ld.so` 在 `_start` 之前运行（`cpp_init=1`），但 H 不经过
     `__libc_start_main`，退出用原始 `exit_group`，因此 `atexit`、C++ 静态析构、
     stdio flush 不会发生。
7. **工作量预估**：阶段一（ffi_demo 可原生运行 + 静态路径零回归）约 550–750 行生产代码
   （`arm64.*` 动态构建器 300–400 行、`native_codegen` 150–250 行、`native_runtime` 约 50 行
   asm、`main` 约 20 行、ABI 表 100–150 行），风险集中在 C ABI 宽度、字符串所有权和
   测试环境（需要 g++/共享库）。阶段二（通用 C 共享库 + 头文件 ABI + DSO 校验）约
   400–600 行；阶段三（C++ 库完善 + 修饰符号映射 + 可选 libc 初始化）约 200–400 行。
8. **原型验证**：`tests/tools/ffi_proto/run_proto.sh` 已在本机通过：从零生成
   `ffi_demo_dynamic.elf`，输出与 `tests/run/ffi_demo.out` 逐字节一致
   （`strlen=8` / `atoi=83` / `abs=7 sin=0 cos=1`）；C++ 共享库模式输出
   `cpp_add=42`、`cpp_add_neg=-17`、`cpp_str_len=8`、`cpp_scale=21`、`cpp_catch=-1`、
   `cpp_init=1`；`LD_DEBUG=bindings` 显示 5 个符号分别绑定到 libc/libm。

---

## 1. 现状与参考行为

### 0.3 语言/前端对 FFI 的约束

- `extern "C" fn name(params) -> Ret;` 没有函数体；SPEC 4.9 规则：只支持 `extern "C"`，
  调用点需要可见的 C 头文件（`--include` / `hydrogen.toml` 的 `[ffi] includes`），
  链接库用 `--link` / `[ffi] libs`。
- `src/sema.cpp::registerFunctions` 已做全部 H 侧类型检查：
  - 参数只允许 `Int`、`Float`、`Bool`、`String`；
  - 返回只允许 `Int`、`Float`、`Bool`、`String`、`Unit`；
  - `main` 不能是 extern，extern 不能是泛型。
  - 因此**原生后端无需重新做 H 侧签名推断**，可直接使用 `FnDecl::resolved_params` /
    `resolved_ret`（注意泛型实参 `subst_` 对 extern 不可能非空）。
- `extern` 函数名优先于同名内建：`registerFunctions` 允许与内建同名的 extern；调用点
  `Sema::checkCall` 先查 `res_.functions` 再查 `builtin_funcs_`，因此 `ffi_demo` 的
  `sin/cos` 会被解析成 `RefKind::Function`（不是 `RefKind::BuiltinFunc`）。原生后端的
  `evalCall` 必须在 `RefKind::Function` 分支里识别 `fn->is_extern`，不能误走内建数学
  实现。C++ 参考后端同样生成对 C `sin/cos` 的调用并通过测试。
- 头文件要求只在 C++ 后端的 `Codegen::generate` 里检查：有 extern 但 `ffi_includes_`
  为空时报 `extern function '...' requires at least one header (...)`。原生后端应保持
  同样的用户可见约束（见 6.5）。

### 0.4 C++ 参考后端的行为（`emitExternWrappers`）

`src/codegen.cpp::emitExternWrappers` 为每个 extern 生成一个 H 命名空间里的 C++ 包装：

```cpp
// 以 extern "C" fn atoi(s: String) -> Int 为例（H 名为 h_fn_atoi，C 名为 atoi）
int64_t h_fn_atoi(std::string s) {                 // H 侧签名：参数/返回是 H 类型
  return static_cast<int64_t>(atoi(s.c_str()));    // 调用 C 原型；按 C 原型转换
}
```

关键语义（这些是原生后端要对齐的“参考行为”）：

| H 侧类型 | 包装对参数的处理 | 包装对返回的处理 |
| --- | --- | --- |
| `Int` | 直接传 H 的 `int64_t` 实参；具体 C 原型若是 `int`/`long`/指针，由 C++ 编译器做隐式转换 | `static_cast<int64_t>(call)`；**转换宽度/符号性由 `--include` 头文件里的 C 原型决定**（`int` 符号扩展，`size_t` 零扩展/64 位保持） |
| `Float` | `static_cast<double>`，d 寄存器 | `static_cast<double>(call)`；只支持 C `double`（H Float 是 double 位模式） |
| `Bool` | C++ `bool` 实参 | `static_cast<bool>(call)`，非零归一化为 1 |
| `String` | 传 `arg.c_str()`（`std::string` 的 NUL 结尾缓冲区） | `const char* r = call; return r ? std::string(r) : std::string();`（复制，NULL → 空串） |
| `Unit` | — | 忽略返回值，返回 `h::Unit{}` |

其他事实：

- `#include` 的头文件在生成的 C++ 文件顶部直接 `#include <...>`；函数原型因此在
  `atoi`、`abs` 等**调用点**可见，C++ 编译器才做上述返回宽度转换。也就是说：
  **H 的 extern 声明决定 H 侧类型，C 头文件决定 C 侧类型，两者在包装里汇合。**
- `hydrogen build/run` 用 `g++` 链接生成的 C++：实测 `g++ -v` 的链接行是
  `... -lstdc++ -lm -lgcc_s -lgcc -lc ...`。`tests/run/ffi_demo.flags` 只有
  `--include string.h --include stdlib.h --include math.h`，**没有 `--link m`**；
  C++ 用例能链接 `sin/cos` 是因为 g++ 驱动默认加了 `-lm`。这直接决定了原生后端的
  默认 DSO 集合应包含 `libm.so.6`（见 6.4）。

### 0.5 原生后端现状（撰写时点）

- 入口 `src/arm64.*`：`a64::Asm` 自研编码器 + `buildElf` 生成**静态、自包含** ELF：
  ET_EXEC、`loadBase=0x400000`、两个 `PT_LOAD`（RX：头+代码；RW：数据，按 64 KB 对齐），
  无 `PT_INTERP`、无动态段、无重定位；`p_align=0x10000` 覆盖 4/16/64 KB 页内核。
- 程序入口 `emitNativeStart`（`src/native_runtime.cpp`）：
  `_start` 从 `[sp]` 读 argc、`sp+8` 读 argv，写入全局 `h_argc/h_argv`，调用 `h_main`，
  最后 `h_rt_exit`（`exit_group` syscall）。无 libc、无 `__libc_start_main`。
- 运行时全部由编译期发射的 AArch64 机器码组成，直接做 Linux 系统调用
  （`write`/`mmap`/`exit_group`/`clone`/socket 等）。
- 值表示与调用约定（`src/native_codegen.hpp` 顶部注释）：
  - `Int/Bool` 原始 64 位；`Float` IEEE-754 double 位模式（槽里存位、D 寄存器里运算）；
  - `String`：指向不可变 UTF-8 字节的指针，长度在 `[ptr-8]`，**不保证 NUL 结尾**；
  - `Unit`：`x0=0`；数组/结构/枚举/Map/闭包均为堆指针（本次 FFI 不涉及）；
  - 非 Float 参数在 `x0–x7`，Float 参数在 `d0–d7`（分类各自计数）；返回在 `x0` 或 `d0`；
  - 生成代码可 clobber `x0–x18`、`x30`（以及 d 寄存器/NZCV）；`x19–x28` 由生成代码
    与运行时 helper 保持不破坏（helper 自行 save/restore）；参数求值先压入 16 字节槽，
    调用前再装寄存器，保证 `SP` 在 `bl` 时 16 字节对齐；超过 8 个整数或 8 个 Float
    参数的调用当前直接 `unsupported`。
- 目前 `NativeCodegen::ensureFunction` 对 `fn->is_extern` 直接抛
  `NativeUnsupported("extern \"C\" functions are not supported by the native backend yet")`；
  `tests/run_tests.py` 的 `NATIVE_UNSUPPORTED_RUN` 也把 `ffi_demo` 排除在原生差分之外。
- 驱动 `src/main.cpp`：`BuildOptions` 已有 `includes`/`libs`（来自 `--include`/`--link`
  与 `hydrogen.toml` 的 `[ffi]`）；`compileToNative` 目前只传 `searchPaths`（以及
  testMode），不把 includes/libs 交给 `NativeCodegen`；`Codegen`（C++ 后端）才使用它们。
- `extern` 支持之外，原生后端还在持续演进（近期并发改动：`native_rt_thread.cpp`
  用裸 `clone` 实现 `spawn`，新线程**没有 glibc TLS**；`generate(bool testMode)` 支持
  native test 模式）。设计需与这些变化兼容，见风险节。

### 1.4 差距与设计目标

1. 动态链接产物：让 `ensureFunction` 支持 extern、生成 PLT/GOT 与动态 ELF；
2. C ABI 语义：参数/返回/字符串转换/返回宽度；
3. DSO 选择：默认 libc/libm、`--link` 映射（含 `stdc++`、用户 `.so`）；
4. C++ 互操作边界与策略；
5. 静态路径零回归（无 extern 时与现在完全一致）；
6. 阶段化：先 ffi_demo，再通用 C 共享库，再 C++ 共享库。

---

## 2. 总体方案与静态路径保证

### 2.1 判定树

```
存在 extern 函数声明？
├─ 否 → NativeCodegen::generate() 走现有静态路径：
│        asm_.buildElf("_start")；不发射任何 FFI helper/动态表；输出字节不变
└─ 是 → 检查 --include 非空（同 C++ 后端；缺失 → 与 C++ 后端一致的错误）
         → 收集所有被调用（或声明）的 extern 符号 → 生成 PLT 标签与导入表
         → 正常生成 H 代码与运行时（与静态路径相同的代码生成）
         → 额外发射 FFI 运行时 helper（h_rt_str_to_cstr）
         → asm_.buildDynamicElf("_start", imports, neededLibs)
         → 输出：ET_EXEC + PT_INTERP + PT_DYNAMIC + eager JUMP_SLOT 的动态 ELF
```

- “存在 extern 声明”以 `sem_.top_functions` 中 `fn->is_extern` 为准（sema 已把
  `import` 进来的文件合并进 `prog.functions`）。即使 extern 声明未被调用也进入动态
  路径，逻辑简单、可预测。
- 不引入新的 `--ffi` 开关：extern 本身就是开关；`--backend=auto` 在原生后端无法处理
  某个 FFI 子特性（例如 >8 参数、未来未支持类型）时仍抛 `NativeUnsupported` 回退 C++
  后端；纯静态程序在 auto 下行为不变。
- `testMode`：`NativeCodegen::generate(bool testMode)` 的 test 运行器同样可以走动态
  产物；若 test 文件不含 extern 则仍静态。阶段一可先把“testMode 且存在 extern”也走
  同一动态路径，无需特判。

### 2.2 静态路径不受影响的保证方式

1. **分支隔离**：`NativeCodegen::generate` 只在检测到 extern 时调用
   `buildDynamicElf`；否则调用现有 `buildElf`，参数与调用顺序不变。
2. **惰性发射**：`h_rt_str_to_cstr` 等 FFI helper、动态表、PLT 桩都只在 FFI 分支
   发射；静态程序的 `asm_.code`/`asm_.data` 内容与现在逐字节一致。
3. **`buildElf` 重构保持语义**：把 `buildElf` 内的 fixup 解析循环抽成
   `resolveFixups(codeBase, dataBase)`（只移动代码，不改逻辑/异常文本），`buildElf`
   继续使用同一布局与同样的写入序列；动态构建器复用 `resolveFixups`。静态输出应
   逐字节不变（可用前后二进制比对验证）。
4. **测试**：
   - 现有 `tests/run_tests.py` 全量（当前 235 项）必须全过；原生差分里所有静态用例
     输出一致。
   - 新增回归：对一个无 extern 的示例，解析产物确认 `e_phnum==2`、无 `PT_INTERP`/
     `PT_DYNAMIC`，或保存修改前后的 native 二进制做字节比较（`cmp`）。
   - 把 `ffi_demo` 从 `NATIVE_UNSUPPORTED_RUN` 移除，加入原生差分；新增原生 FFI 探针
     （见第 9 节测试清单）。
5. **驱动**：`compileToNative` 增加 includes/libs 透传参数（旧调用可给默认空值）；
   只影响原生 FFI 路径，C++ 后端路径不动。

### 2.3 总体架构图

```
                         ┌───────────────────────────────┐
 test.hydro ──loadFile──▶ Program ──Sema──▶ SemaResult          │
                         │                                    │
                         ▼                                    │
                  NativeCodegen (asm_)                        │
        ┌────────────────┴────────────────┐                  │
        │ 静态无 extern                     │ 有 extern         │
        ▼                                  ▼                  │
  a64::Asm::buildElf               a64::Asm::buildDynamicElf   │
  2 PT_LOAD, 2 phdr               6 phdr + GOT/PLT + 动态表    │
        │                                  │                  │
        ▼                                  ▼                  │
   静态 ELF（纯 syscall）          动态 ELF（系统 ld.so + libc/libm/libstdc++/用户 .so）
```

---

## 3. 动态 ELF 的精确结构

下面的布局是**建议的生产实现布局**（在原型验证的机制上把数据段改为页对齐，避免原型
为复用 `buildElf` 而产生的 `0x100E0` 偏移错位；差异见第 8 节）。

### 3.1 文件与地址布局（建议生产值）

常量：`LOAD_BASE = 0x400000`、ELF 头 `64` 字节、程序头 `56` 字节 × **6** 个、
`CODE_OFF = 64 + 6*56 = 0x190`、`codeBase = LOAD_BASE + CODE_OFF = 0x400190`。

| 区域 | 文件偏移 | 虚拟地址 | 大小 | 权限/说明 |
| --- | --- | --- | --- | --- |
| ELF header + 6 program headers | `0x000000` | `0x400000` | `0x190` | PT_LOAD#1 覆盖；`AT_PHDR=0x400040` |
| 代码（H 运行时 + 用户代码 + helper + PLT 桩） | `0x190` | `0x400190` | `codeBytes` | R\|X；PLT 桩追加在代码末尾、16 字节对齐 |
| 填充（0） | `0x190+codeBytes` | — | 到 `DATA_OFF` | 不映射进 memsz（落在两段之间的页内空洞） |
| 数据段 | `DATA_OFF` | `DATA_BASE = LOAD_BASE + DATA_OFF` | `dataBytes` | R\|W；见下 |
| （无 section 头） | — | — | — | `e_shoff=0, e_shnum=0`；`readelf` 仍可从程序头/`PT_DYNAMIC` 读取 |

- `DATA_OFF = alignUp(0x190 + codeBytes, 0x10000)`；小程序的 `dataBase = 0x410000`。
  用 64 KB 对齐（与静态后端一致）保证 4K/16K/64K 页内核都满足
  `p_offset ≡ p_vaddr (mod p_align)`，且两段不共享页。
- 数据段内建议顺序（先放原有 `asm_.data`：H 字符串字面量、全局变量、scratch；再放
  动态结构，全部相对 `DATA_BASE` 计算）：
  1. 原有 H 数据（`asm_.data`，偏移 0 起；`movAbs` 的 fixup 解析到 `dataBase+offset`）；
  2. `GOT`（8 字节对齐，3 个保留槽 + 每导入 1 槽）；
  3. `.dynstr`；4. `.dynsym`；5. SysV hash；6. `.rela.plt`；7. `.dynamic`；
  8. （阶段二）`.rela.dyn`；9. `PT_INTERP` 字符串。
  （原型为了先算 GOT 偏移，先放 GOT 再放字符串；顺序不影响正确性，只要 8 字节对齐。）
- 动态结构 v1 全部放 RW 段（没有 RELRO）。后续可拆出 R 段做 RELRO，v1 以简单正确为先。
- 无 section 头是合法的：内核与 `ld.so` 只看 ELF 头/程序头/动态段；`file`、`readelf -h/-l`、
  `readelf -d`、`readelf -r --use-dynamic`、`ldd`、`LD_DEBUG` 均可工作（原型实测）。
  若需要 `gdb`/`objdump` 友好，可在 `DATA_OFF` 之后追加 section 头（`e_shoff` 指向它，
  不属于任何 PT_LOAD），不影响运行；但注意末尾不要覆盖数据。v1 不生成。
- 文件大小 = `DATA_OFF + dataBytes`；`p_filesz == p_memsz`（v1 无 BSS；H 数据全在
  `asm_.data`）。原型文件因 64 KB 对齐约 66–67 KB，远小于载荷本身。

**ELF 头字段（偏移单位：字节）**

| 偏移 | 字段 | 值 |
| --- | --- | --- |
| 0 | `e_ident[0..3]` | `7f 45 4c 46` |
| 4 | `EI_CLASS` | 2（ELFCLASS64） |
| 5 | `EI_DATA` | 1（ELFDATA2LSB） |
| 6 | `EI_VERSION` | 1 |
| 7 | `EI_OSABI` | 0（SYSV） |
| 16 | `e_type` | 2（ET_EXEC） |
| 18 | `e_machine` | 183（EM_AARCH64） |
| 20 | `e_version` | 1 |
| 24 | `e_entry` | `codeBase + codeLabels["_start"]`（若 test 模式入口仍是 `_start`） |
| 32 | `e_phoff` | 64 |
| 40 | `e_shoff` | 0 |
| 48 | `e_flags` | 0 |
| 52 | `e_ehsize` | 64 |
| 54 | `e_phentsize` | 56 |
| 56 | `e_phnum` | **6** |
| 58 | `e_shentsize` | 64（无 section 时惯例填 64，`e_shnum=0`） |
| 60 | `e_shnum` | 0 |
| 62 | `e_shstrndx` | 0 |

**为什么选 ET_EXEC 而不是 ET_DYN/PIE（v1）**

- 现有静态后端与原型都是固定基址 `0x400000`；`a64::Asm::movAbs` 直接把数据/代码
  标签编成绝对地址，无需任何 `RELATIVE` 重定位；
- 内核/`ld.so` 完全支持非 PIE 的动态可执行文件（原型已验证）；
- 代价：无 ASLR（与现有静态二进制一致），若未来要 PIE，需要把数据地址改为
  `adrp` 相对寻址并把数据中的绝对指针改成 `R_AARCH64_RELATIVE`（见 3.6、9.4）。

### 3.2 程序头表（6 个）

| # | 类型 | p_flags | p_offset | p_vaddr | p_filesz / p_memsz | p_align | 说明 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 0 | `PT_PHDR` (6) | R (4) | `0x40` | `0x400040` | `6*56 = 0x150` | 8 | 声明自身；内核另算 `AT_PHDR` |
| 1 | `PT_INTERP` (3) | R (4) | `DATA_OFF+interpOff` | `DATA_BASE+interpOff` | `strlen("/lib/ld-linux-aarch64.so.1")+1 = 0x1b` | 1 | 解释器路径（含 NUL） |
| 2 | `PT_LOAD` (1) | R\|X (5) | `0` | `0x400000` | `0x190 + codeBytes` | `0x10000` | 头+代码+PLT |
| 3 | `PT_LOAD` (1) | R\|W (6) | `DATA_OFF` | `DATA_BASE` | `dataBytes` | `0x10000` | 数据/GOT/动态表 |
| 4 | `PT_DYNAMIC` (2) | R\|W (6) | `DATA_OFF+dynOff` | `DATA_BASE+dynOff` | `dynEntries*16` | 8 | 动态数组 |
| 5 | `PT_GNU_STACK` (0x6474e551) | R\|W (6) | 0 | 0 | 0 / 0 | 16 | 显式声明不可执行栈 |

- `p_paddr` 与 `p_vaddr` 相同；`PT_GNU_STACK` 其它字段为 0。
- 顺序沿用常见链接器顺序（PHDR/INTERP/LOAD/LOAD/DYNAMIC/GNU_STACK）；Linux 内核与
  glibc `ld.so` 不要求 `PT_INTERP` 必须排在 `PT_LOAD` 之前，但保持惯例。
- 第 2 段 `p_filesz` 必须至少覆盖 ELF 头 + 程序头（`AT_PHDR` 落在其中）；第 1 个
  `PT_LOAD` `p_offset=0` 且 `p_vaddr=LOAD_BASE`，于是内核计算
  `AT_PHDR = loadBias + e_phoff = 0x400040`。
- `DATA_OFF` 必须 64 KB 对齐且 `p_vaddr = LOAD_BASE + DATA_OFF`，因此
  `p_offset ≡ p_vaddr (mod 0x10000)` 自动成立。
- 不需要 `PT_GNU_RELRO`、`PT_TLS`、`PT_NOTE`、`PT_GNU_EH_FRAME`。

### 3.3 内核与 ld.so 启动流程（auxv 要求）

1. 内核读 ELF 头/程序头 → 建立两个 PT_LOAD 映射 → 看到 `PT_INTERP`，把
   `/lib/ld-linux-aarch64.so.1`（通常经 `/lib` → `/lib/aarch64-linux-gnu/`）映射进来。
2. 内核为动态链接器准备栈：`sp` 指向原始布局 `argc, argv[], NULL, envp[], NULL, auxv[]`；
   auxv 至少包含 `AT_PHDR`（本程序程序头虚址 `0x400040`）、`AT_PHENT=56`、`AT_PHNUM=6`、
   `AT_PAGESZ`、`AT_ENTRY=0x400190+off(_start)`、`AT_BASE`（ld.so 加载基址）、
   `AT_HWCAP`、`AT_RANDOM`、`AT_UID/EUID/GID/EGID`、`AT_SECURE`、`AT_SYSINFO_EHDR` 等。
   这些全部由内核生成，本 ELF 无需额外准备任何启动参数。
3. 控制权交给 ld.so 的 `_start`（AArch64 ELF 入口约定：x0 未定义，`sp` 指向上述布局）。
4. ld.so 通过 `AT_PHDR/AT_PHNUM` 找到我们的 `PT_DYNAMIC`，按 `DT_NEEDED`
   广度优先加载依赖（libc/libm/libstdc++/用户库，各自继续加载其 `DT_NEEDED`），
   建立全局符号查找作用域。
5. ld.so 完成重定位：
   - 先处理各对象（包括本程序）的 `.rela.dyn`（若存在 `DT_RELA`）；
   - 再处理 `DT_JMPREL`（本程序为 eager，因为 `DT_FLAGS |= DF_BIND_NOW` 且
     `DT_FLAGS_1 |= DF_1_NOW`；`DT_BIND_NOW` 也设了）。对每条
     `R_AARCH64_JUMP_SLOT` 在全局作用域查符号（考虑符号版本、IFUNC/`STT_GNU_IFUNC`
     解析、弱符号等），把最终地址写入 `r_offset`（GOT 槽）。找不到符号时
     ld.so 报 `symbol lookup error: ...: undefined symbol: <name>` 并退出（通常 127）。
6. ld.so 为主线程建立 TLS：分配 TCB、初始化静态 TLS、在 AArch64 上设置
   `TPIDR_EL0`；随后按依赖顺序运行各 DSO 的 `DT_PREINIT_ARRAY`（仅主程序）、
   `DT_INIT`/`DT_INIT_ARRAY`（libc、libstdc++、用户 C++ 库的全局构造函数都在此时运行）。
   原型 `cpp_init=1` 即验证了用户 DSO 全局构造函数在 `_start` 之前运行。
7. ld.so 跳转到 `e_entry`，**保持原始 `sp` 布局**；我们的 `_start` 仍从 `[sp]` 读 argc、
   `sp+8` 读 argv，无需任何改动。（本设计不依赖 x0/x1 传入 argc/argv；AArch64 上
   ld.so 跳转用户入口时的 x0 值不属于稳定 ABI，继续用 `sp` 读取。）
8. 若 ld.so 需要 `DT_DEBUG`（例如部分调试器通过 `_r_debug` 接入），这是可选的；
   本设计不发射 `DT_DEBUG`，不影响运行（原型的 `LD_DEBUG=bindings` 仍能看到
   `_r_debug` 绑定到 ld.so，说明 ld.so 自身正常工作）。

### 3.4 `PT_DYNAMIC` 项（生产版）

`Elf64_Dyn` 每项 16 字节：`d_tag`（u64）+ `d_un`（u64，地址或整数）。顺序不敏感
（除 `DT_NULL` 结束）；建议如下：

| Tag | 值 | d_un | 何时发射 | 说明 |
| --- | --- | --- | --- | --- |
| `DT_NEEDED` (1) | 顺序见 6.4 | 库名在 `.dynstr` 内的偏移 | 每个依赖一个 | `--link` 映射结果 + 默认 libc/libm，去重 |
| `DT_HASH` (4) | — | SysV hash 表的**虚址** | 总是 | 本原型用 SysV；见 3.5 |
| `DT_STRTAB` (5) | — | `.dynstr` 虚址 | 总是 | `DT_NEEDED` 名与符号名共用 |
| `DT_SYMTAB` (6) | — | `.dynsym` 虚址 | 总是 | 导入符号表（v1 只含 `SHN_UNDEF` 导入） |
| `DT_STRSZ` (10) | — | `.dynstr` 字节数 | 总是 | 含结尾 NUL |
| `DT_SYMENT` (11) | — | 24 | 总是 | `sizeof(Elf64_Sym)` |
| `DT_PLTGOT` (3) | — | GOT 首地址（虚址） | 总是 | 3 保留槽 + 导入槽；eager 时 ld.so 不写 GOT[1]/[2] |
| `DT_JMPREL` (23) | — | `.rela.plt` 虚址 | 有导入 | 与 `DT_PLTRELSZ` 配套 |
| `DT_PLTRELSZ` (2) | — | `N*24` | 有导入 | N = 导入函数数 |
| `DT_PLTREL` (20) | — | 7（`DT_RELA`） | 有导入 | AArch64 只有 RELA |
| `DT_RELA` (7) | — | `.rela.dyn` 虚址 | 仅当 `.rela.dyn` 非空（阶段二） | GLOB_DAT/RELATIVE 等 |
| `DT_RELASZ` (8) | — | `.rela.dyn` 字节数 | 同上 | 不含 PLT 重定位 |
| `DT_RELAENT` (9) | — | 24 | 同上（或总是给 24 也无害） | `sizeof(Elf64_Rela)` |
| `DT_FLAGS` (30) | — | 0x8（`DF_BIND_NOW`） | 总是 | 强制 eager |
| `DT_FLAGS_1` (0x6ffffffb) | — | 0x1（`DF_1_NOW`） | 总是 | 双保险（不同 loader/旧 glibc） |
| `DT_BIND_NOW` (24) | — | 0 | 总是 | 第三种 eager 标记；glibc 认任意一种 |
| `DT_RUNPATH` (29) | — | 字符串在 dynstr 的偏移 | 可选/阶段二 | 用户库搜索路径（`$ORIGIN` 等） |
| `DT_SONAME` (14) | — | — | 否 | 仅共享库自身需要，可执行文件不用 |
| `DT_INIT`/`DT_FINI`/`DT_INIT_ARRAY` | — | — | 否 | 本程序没有需要初始化的 C 代码；依赖库自己的 init 由 ld.so 处理 |
| `DT_DEBUG` (21) | — | 0 | 否 | 可选调试用；省略不影响运行 |
| `DT_NULL` (0) | — | 0 | 最后一项 | 结束标志 |

- 原型 `ffi` 的 15 项：2×NEEDED + HASH/STRTAB/SYMTAB/STRSZ/SYMENT + PLTGOT/PLTRELSZ/
  PLTREL/JMPREL + FLAGS/FLAGS_1/BIND_NOW + NULL；`cpp` 模式 17 项（4×NEEDED）。
- 不发射 `DT_VERNEED`/`DT_VERDEF`：对 DSO 的未版本化引用由 ld.so 绑定到该符号的
  **默认版本**（glibc 的 `@@GLIBC_x.y`）；原型 `LD_DEBUG=bindings` 显示
  `strlen/atoi/abs/sin/cos` 均为 normal symbol，正确解析。
- 不发射 `DT_TEXTREL`：代码段无重定位（Eager JUMP_SLOT 只写 GOT 所在的 RW 段）。

### 3.5 `.dynstr` / `.dynsym` / hash 表

**`.dynstr`**：以 `\0` 开头，依次追加所有 `DT_NEEDED` 库名、所有导入符号名（各以
`\0` 结尾）；`DT_STRSZ` = 总字节数。原型 `ffi` 为 45 字节。
（阶段二若需要 `DT_RUNPATH`/`DT_SONAME`/导出符号名，也追加在这里。）

**`.dynsym`**（`Elf64_Sym`，24 字节）：

| 偏移 | 字段 | 值（v1 导入符号） |
| --- | --- | --- |
| 0 | `st_name` (u32) | 在 `.dynstr` 的偏移 |
| 4 | `st_info` (u8) | `(STB_GLOBAL << 4) \| STT_FUNC` = `0x12` |
| 5 | `st_other` | 0（DEFAULT） |
| 6 | `st_shndx` (u16) | 0（`SHN_UNDEF`） |
| 8 | `st_value` | 0 |
| 16 | `st_size` | 0 |

- 索引 0 必须是全零项（`STN_UNDEF`）；导入符号从 1 开始编号，`r_info` 的符号索引
  必须与之对应。
- 若阶段二要为 **DSO 数据符号**（如某个全局变量）建 `GLOB_DAT`，`st_info` 用
  `STB_GLOBAL/STT_OBJECT` 或 `STT_NOTYPE`、`st_shndx=SHN_UNDEF` 均可，关键是名字。
- 若阶段二导出 H 函数/回调（`STB_GLOBAL/STT_FUNC`、`st_value=code地址`），需要
  非零 `st_shndx`（可用 `SHN_ABS`，或维护一个虚拟 section 索引）并配合 hash 表；
  v1 不导出任何符号，hash 表仅用于满足加载器/工具对动态符号表的完整性要求。
- 符号多于 65535 个的 `st_name` 溢出、重复导入去重等边界：导入数在编译期
  `imports` 集合里天然唯一（同名 extern 会被 sema 拒绝重复声明）；阶段二若引入
  symbol alias，按最终 C 符号名去重。

**SysV hash（`DT_HASH`）**：

```
nbucket, nchain, bucket[nbucket], chain[nchain]      // 全部 u32 小端
nchain = 1 + N（等于 .dynsym 项数，含索引 0）
elf_hash(name):
  h = 0
  for c in name bytes: h = (h<<4) + c; g = h & 0xf0000000; if g: h ^= g>>24; h &= ~g
插入（对每个符号 i=1..N，包括 SHN_UNDEF 导入）：
  b = elf_hash(name) % nbucket
  chain[i] = bucket[b]; bucket[b] = i
chain[0] = 0
```

- `nbucket` 取 2 的幂（原型取 4，小表足够；可 `max(8, next_pow2(N/2))`）。
  v1 中没有人会按名字在**本程序**里查找符号（我们是主程序，导入解析在 ld.so 里
  直接按 `.dynsym` 的 `st_name` 做，不查我们的 hash），但生成合法 hash 表可避免
  加载器/工具检查失败，并为未来 `dlsym`/回调导出做好准备。
- **GNU hash（`DT_GNU_HASH`）**：glibc/musl 都支持，但算法（bloom filter + 桶 +
  chain）更复杂；v1 选 SysV hash（简单、通用），阶段二若导出符号或工具链要求可切换/
  同时发射。注意两者都只是符号查找加速结构，不影响 JUMP_SLOT 的 eager 解析。

### 3.6 重定位类型与 `.rela.plt` / `.rela.dyn`

`Elf64_Rela`（24 字节）：`r_offset` (u64)、`r_info` (u64)、`r_addend` (i64)。
`r_info = (symbol_index << 32) | relocation_type`。AArch64 相关常量（与
`/usr/include/elf.h` 一致）：

| 名称 | 数值 | 语义 | 本方案 |
| --- | --- | --- | --- |
| `R_AARCH64_ABS64` | 257 | 绝对 64 位地址 `S + A` | 不使用（ET_EXEC 直接编绝对地址） |
| `R_AARCH64_COPY` | 1024 | 把 DSO 数据符号复制到可执行文件 BSS（非 PIE 直接访问全局变量时链接器生成） | **避免**；访问 C 全局变量用 `GLOB_DAT`（指针槽）或包装访问函数 |
| `R_AARCH64_GLOB_DAT` | 1025 | 在 GOT 类槽写入符号地址 `S`（可指向函数或数据） | 阶段二按需用于数据符号/取地址 |
| `R_AARCH64_JUMP_SLOT` | 1026 | PLT/GOT 槽写入函数地址（eager 解析） | **v1 所有导入函数** |
| `R_AARCH64_RELATIVE` | 1027 | `*r_offset = load_base + r_addend` | ET_EXEC 且无指针数据时不需要；PIE 时必需 |
| `R_AARCH64_TLS_DTPMOD64` / `TLS_DTPREL64` / `TLS_TPREL64` | 1028 / 1029 / 1030 | TLS 静态/动态模型重定位 | 不使用 |
| `R_AARCH64_TLSDESC` | 1031 | TLS 描述符（编译器 `-mtls-dialect=desc` 生成） | 避免：不直接导入 TLS 变量 |
| `R_AARCH64_IRELATIVE` | 1032 | 本对象内的 IFUNC 解析（`*r_offset = resolver(base+addend)`） | 不发射；来自 DSO 的 IFUNC 导入由 ld.so 在解析 `JUMP_SLOT` 时内部完成 |

- **`.rela.plt`**：`N` 项，每项
  `{r_offset = gotBase + 24 + 8*i, r_info = ((i+1)<<32) | 1026, addend = 0}`。
  v1 只生成这一个数组；`DT_JMPREL` 指向它，`DT_PLTRELSZ=24N`，`DT_PLTREL=7`。
  **不要**同时把 `JUMP_SLOT` 条目放进 `DT_RELA` 数组，否则 eager loader 会处理两次
  （虽对 JUMP_SLOT 可能幂等，但语义错误且浪费）。
- **`.rela.dyn`**（阶段二添加 `GLOB_DAT`/`RELATIVE` 时）：单独数组，`DT_RELA` 指向它、
  `DT_RELASZ` 为字节数、`DT_RELAENT=24`。`GLOB_DAT` 的 `r_offset` 是一个 8 字节
  RW 槽（GOT 保留区或专门的数据槽），`addend=0`；`RELATIVE` 的 `r_offset` 是数据段内
  指针槽，`addend` 是目标虚址（ET_DYN 时由 ld.so 加 load bias）。
- **IFUNC 导入**：`strlen` 在 glibc 中是 `STT_GNU_IFUNC`。ld.so 在解析我们
  `JUMP_SLOT` 时把 `strlen` 解析到最终实现地址（原型 `LD_DEBUG` 与运行结果均正确），
  我们不需要 `IRELATIVE`（它只用于在**本对象定义**的 IFUNC）。
- **TLSDESC 规避**：H 不直接引用 `errno` 等 TLS 变量；调用 libc 函数时由 ld.so 建立
  主线程 TLS（`TPIDR_EL0`）并由 libc 自己访问，因此我们既不需要 TLS 段，也不需要
  TLSDESC/DTPMOD 重定位。若未来要导入 `__errno_location`（返回指针），它是普通函数，
  走 JUMP_SLOT；若未来要直接读写某个 TLS 变量，再单独设计（不建议）。
- `r_addend` 对 `JUMP_SLOT`/`GLOB_DAT` 为 0；`RELATIVE` 为目标地址。
- 重定位目标都在 RW 段（GOT/数据槽）；代码段不写，无 `DT_TEXTREL`。

### 3.7 动态 ELF 中“不需要”的东西

- 无 section 头、无 `.shstrtab`、无 `PT_NOTE`/build-id；
- 无 `DT_INIT`/`DT_FINI`/`DT_INIT_ARRAY`（H 可执行文件没有 C 初始化代码；依赖库的
  初始化由 ld.so 完成）；
- 无 `DT_VERNEED`/`DT_VERDEF`（未版本化引用绑定默认版本）；
- 无 `PT_TLS`/`PT_GNU_RELRO`/`PT_GNU_EH_FRAME`/`.eh_frame`（H 帧不可 unwind）；
- 无 `DT_RPATH`；阶段二可按需加 `DT_RUNPATH`（例如 `$ORIGIN` 指向用户库目录）。

### 3.8 加载器错误行为（v1 无编译期校验时的预期）

- 需要的库不在默认搜索路径/`LD_LIBRARY_PATH`：
  `error while loading shared libraries: libfoo.so.6: cannot open shared object file...`，
  退出码通常 127。
- 库加载成功但符号找不到（例如 `--link` 少了包含该符号的库，或拼写错误）：
  `symbol lookup error: <path>: undefined symbol: <name>`，退出码 127。
- 阶段二在编译期解析 DSO 的 `.dynsym` 后，可在编译时给出
  `extern symbol 'foo' was not found in the linked libraries (...)` 等诊断（见 6.4）。
- **`dlopen`/`dlsym` 属后续阶段**：v1 的 extern 全部在进程启动时由 `DT_NEEDED` +
  eager `JUMP_SLOT` 绑定，不支持运行时动态加载新库。`dlopen` 需要 H 运行时/包装层
  管理句柄、**调用返回的函数指针**（现有 H 闭包 ABI 不是 C 函数指针 ABI，不能直接
  `blr` 调用一个裸 C 函数指针而不包装），并处理错误字符串、符号版本与线程安全；
  建议由 C/C++ 包装库在内部完成 `dlopen`/`dlsym` 并暴露固定的 `extern "C"` 函数
  （H 只调用包装函数，不直接调用函数指针），真正的 H 级 `dlopen` 留到阶段四评估。

---

## 4. PLT/GOT 机制与 eager/lazy 选择

### 4.1 GOT 布局

GOT 位于数据段，8 字节对齐，设其虚址为 `G = DATA_BASE + gotOff`：

| 槽 | 地址 | 初值 | 用途 |
| --- | --- | --- | --- |
| GOT[0] | `G+0x00` | 0 | 保留（lazy 时通常放 `_DYNAMIC`，v1 不用） |
| GOT[1] | `G+0x08` | 0 | 保留（lazy 时 ld.so 写 `link_map*`） |
| GOT[2] | `G+0x10` | 0 | 保留（lazy 时 ld.so 写 resolver 地址） |
| GOT[3+i] | `G+0x18+8i` | 0 → ld.so 写最终地址 | 第 i 个导入符号（`R_AARCH64_JUMP_SLOT` 的 `r_offset`） |

- `DT_PLTGOT = G`。eager 绑定下 glibc 的 `elf_machine_runtime_setup` 不会写
  GOT[1]/GOT[2]；保留 3 个槽沿用 System V ABI 惯例、便于未来 lazy，且使 GOT 偏移
  与原型一致（`rela.plt[0]` 的 `r_offset = G+0x18`，原型实测）。
- 导入表按符号名去重；`i` 即 `.dynsym` 索引 `i+1`。GOT 槽只需 8 字节对齐（`ldr`
  的 `lo12` 以 8 字节缩放），且整个 GOT 在数据段映射内。

### 4.2 PLT 桩（16 字节）

对第 `i` 个导入，桩地址 `P`（代码段内，16 字节对齐），槽地址 `S = G + 0x18 + 8*i`：

```
P+0x0: adrp x16, page(S)          ; 编码 0x90000000 | immlo<<29 | immhi<<5 | 16
P+0x4: ldr  x16, [x16, #S & 0xFFF] ; 编码 0xF9400000 | ((S&0xFFF)>>3)<<10 | 16<<5 | 16
P+0x8: br   x16                   ; 0xD61F0200
P+0xC: nop                        ; 0xD503201F（16 字节对齐/填充）
```

- `adrp` 的页差：`delta = ((S & ~0xFFF) - (P & ~0xFFF))`（有符号），`imm = delta >> 12`；
  `immlo = imm & 3`，`immhi = (imm >> 2) & 0x7FFFF`。范围 ±4 GB，本布局
  （`0x400xxx` 到 `0x410xxx`）远在范围内。
- `ldr` 无符号偏移按 8 字节缩放：把 `(S & 0xFFF) >> 3` 放进 12 位 `imm12` 字段（字节偏移
  不超过 32760，本布局的 GOT 页内偏移 < 4096）；因此 GOT 槽必须 8 字节对齐（`S & 0x7 == 0`）。
- `br x16` 不修改 `x30`；调用点用 `bl plt_<symbol>` 进入桩，C 函数执行 `ret` 时
  `x30` 仍是调用点返回地址，等价于直接调用 C 函数。桩只 clobber `x16`（IP0，调用者
  保存寄存器）；`x17` 甚至不用，留给未来。
- 桩放在代码末尾（`codeLabels` 里绑定 `plt_<symbol>`），调用点的 `bl` fixup 在
  `resolveFixups` 阶段解析到桩地址。生产实现中 `buildDynamicElf` 可在解析 fixup 前
  追加桩并把标签插入 `codeLabels`（原生代码生成器只负责发射 `bl("plt_"+name)` 的
  fixup；标签可以尚未存在，`resolveFixups` 时再定义）。原型采用“DL 构建器
  末尾 bind + 直接 `code.push_back` 四个原始指令字”的做法，调用点 `bl` 的 fixup
  由 `buildElf` 解析（原型实测）。
- 若未来改为直接 GOT 间接调用（`adrp x16, GOT; ldr x16,[x16,#slot]; blr x16`），可省
  PLT 桩但每个调用点 3 条指令；当前 `bl plt` 每次 1 条 `bl`，PLT 桩共享，代码更小，
  也保留了以后升级 lazy 的余地。

### 4.3 eager 还是 lazy

**v1 选择 eager binding**：

- 动态项同时设置 `DT_FLAGS |= DF_BIND_NOW (0x8)`、`DT_FLAGS_1 |= DF_1_NOW (1)`、
  `DT_BIND_NOW (24)`（三重标记覆盖不同 loader/版本；glibc 2.41 实测任一即可）。
- ld.so 在启动时遍历 `DT_JMPREL`，把所有 `JUMP_SLOT` 解析成最终地址写入 GOT，然后才
  运行初始化并跳转到 `_start`。程序运行期间 GOT 不再变化。
- 好处：
  - 不需要 lazy resolver 桩（`PLT[0]`）、不需要 ld.so 在 GOT[1]/GOT[2] 写入
    `link_map`/resolver、不需要生成 `x16=&GOT slot` 的 lazy ABI 序列；
  - 符号缺失在启动时就报错，而不是在首次调用时；
  - IFUNC/版本解析行为与 eager 完全一致，原型已验证 `strlen`（IFUNC）与 `sin/cos`
    （弱符号）均正确；
  - 对 H 的“短进程、直接 syscall”风格没有可感知启动成本。
- 不需要 `DT_PLTGOT` 指向 `GOT[0]` 的 lazy 语义，但 `DT_PLTGOT` 仍应设置（部分 loader
  会读取）。

**未来若需要 lazy**（不推荐在 v1 做）：需要扩展 PLT[0] 为
“保存 `x16/x17` → 从 GOT[1] 取 `link_map`、GOT[2] 取 resolver → 传 `&GOT slot` 并跳
resolver”的标准 AArch64 序列，去掉上述 NOW 标记，并让 `ld.so` 的
`elf_machine_runtime_setup` 接管 GOT[1]/GOT[2]；调用点与 GOT 布局可保持不变。
本设计不做，因为 eager 更简单、可预测且性能足够。

### 4.4 符号哈希/查表在运行时的作用

- 本程序是主可执行文件，`ld.so` 解析**我们的导入**时直接读 `.dynsym` 的 `st_name` 和
  `.dynstr`，不查询我们的 hash 表；hash 表服务于“其他对象按名字查找本程序导出符号”
  （v1 无导出）以及工具检查。
- 阶段二若导出 H 函数作为回调，需要正确实现 SysV/GNU hash 并把函数符号放入
  `.dynsym`（`st_value` = 代码虚址），同时决定 `SHN_ABS` 或虚拟 section 索引；这不在
  ffi_demo 范围。

---

## 5. 调用约定与 FFI 语义

### 5.1 原生 H 调用约定 vs AAPCS64（Linux AArch64）

| 项目 | H 原生（现有） | AAPCS64（C/C++ 被调方） | FFI 结论 |
| --- | --- | --- | --- |
| 整数/指针参数 | `x0–x7`，按声明顺序计数 | `x0–x7` | 一致；分类计数独立 |
| 浮点参数 | `Float`=double，`d0–d7`，按声明顺序计数 | `v0–v7`（double 用 `d0–d7`） | 一致；H 只有 double，不支持 C `float` |
| 返回值 | 整数 `x0`，Float `d0`，Unit `x0=0` | 整数 `x0`，double `d0`，大对象经 `x8` 间接返回 | 一致（`x8` 间接返回 v1 不支持） |
| 栈参数 | >8 个整数或 >8 个 Float 直接 `unsupported` | 第 9 个起按 8 字节槽放栈上 | v1 同样拒绝；C 栈参数阶段二再加 |
| 栈对齐 | 每次 `bl` 前 `SP` 16 字节对齐；参数求值以 16 字节槽压栈 | 公有接口要求 `SP` 16 字节对齐 | 一致；现有 `emitArgSetup` 压栈天然满足 |
| 被调方保存 | `x19–x28` 不被生成代码/运行时 helper 破坏；`x29/x30` 按帧保存 | `x19–x28`、`v8–v15` 低 64 位、`SP` | 两边都保留 `x19–x28`；H 不使用 v8–v15 作为跨调用值 |
| 调用方可破坏 | `x0–x18`、`x30`、NZCV、d 寄存器（生成代码不跨调用持有活跃值，活跃值在栈槽） | `x0–x18`、`x30`、NZCV、`v0–v7/v16–v31` | 一致；extern 调用按“clobber x0–x18/x30/NZCV/d 寄存器”处理 |
| `x16/x17` | 生成代码可用作临时/PLT 用 `x16` | IP0/IP1，调用方可破坏 | PLT 桩用 `x16`；C 返回后不依赖其值 |
| `x18` | 生成代码当前不使用 | platform register；Linux 上不保证跨调用保留 | 视为 clobbered；H 不跨调用持有 |
| `x8` | 闭包调用时放 env 指针；普通调用无意义 | 间接结果（sret）指针；syscall 号（H 运行时内部用） | 普通 extern 调用不依赖 `x8`；不支持 C++ 按值大对象返回 |
| 条件标志 | 调用后不依赖 | 可被破坏 | 一致 |

结论：**现有 H 原生调用约定在寄存器分类/顺序、栈对齐和 callee-saved 集合上与
AAPCS64 兼容**（ffi_demo 的五个函数全部适配）。需要额外做的是：`String` 转换、
按 C 返回宽度做扩展、以及 `Bool`/`Unit` 的归一化。

### 5.2 H 类型 ↔ C/C++ ABI 映射

v1 只支持“同类别”的参数（H 声明与 C 原型在参数类别上一致；不做 C++ 后端的隐式
数值转换）：

| H 类型 | C/C++ 参数侧 | 传参 | C/C++ 返回侧 | 返回处理（v1） |
| --- | --- | --- | --- | --- |
| `Int` | `int`/`long`/`long long`/`size_t`/`ssize_t`/枚举/指针（句柄约定） | 64 位值在 `xN`；C 读 `wN` 时只取低 32 位（H 的负数在 xN 中已是完整 64 位补码，低 32 位正确） | 整数类型 | 由 ABI 元数据决定：`s32`→`sxtw x0,w0`；`u32`→`mov w0,w0`（零扩展）；`s64`/`u64`/指针→原样；默认见 5.3 |
| `Float` | `double` | 位模式 `fmov dN, xM`（现有 `loadCallRegs`） | `double` | 留在 `d0`；H 表达式求值以 `d0` 为结果，无需转换 |
| `Bool` | `bool`/`int`（0/1） | `xN` 低位为 0/1 | `bool`/整数 | `cmp w0, #0; cset x0, NE`：低 32 位非零归一化为 1（对齐 C++ `static_cast<bool>`） |
| `String` | `const char*`/`char*` | 先 `h_rt_str_to_cstr` 复制 `len+1` 加 NUL，再把 `char*` 放 `xN` | `const char*`/`char*` | `NULL`→空 H 字符串；否则 `h_rt_cstr_to_str` 扫描 NUL 复制成 H String |
| `Unit` | `void`（参数不允许 Unit；sema 只允许四种参数类型） | — | 任意/`void` | 忽略返回值，令 `x0=0`（H Unit 表示） |

**v1 不支持**（sema 已挡住一部分，其余需在原生后端显式诊断）：

- 结构体/枚举/数组/Map/闭包/函数类型跨 FFI；C `float`/`long double`/`__int128`；
  C 指针（除 `char*` 语义）——需要句柄时在包装层用 `int64_t` 往返 `void*`；
- C++ 引用、按值返回非平凡对象（`std::string`、`std::vector` 等）、可变参数、回调函数
  指针、多个返回值、TLS 变量直接导入；
- 超过 8 个整数/指针参数或 8 个 double 参数（与现有 native 限制一致）；
- C 参数类型与 H 声明类别不一致（例如 H `Int` 实参传给 C `double` 形参）：C++
  后端会隐式转换，原生不会；包装层必须让签名类别一致。

**句柄约定（C++ 对象）**：H 没有指针类型，但 `Int` 是 64 位、经 `x` 寄存器传递。
C++ 库可以导出

```c
// 包装层（C++ 库内，extern "C"）
extern "C" int64_t obj_new(const char* path);        // 返回 (int64_t)(uintptr_t)new Obj(path)
extern "C" int64_t obj_get(int64_t h, const char* k); // 内部 (Obj*)(uintptr_t)h
extern "C" void obj_free(int64_t h);                 // delete
```

H 侧 `extern "C" fn obj_new(path: String) -> Int; extern "C" fn obj_get(h: Int, k: String) -> Int; ...`
可以安全地往返句柄；但 64 位指针返回值必须确保 ABI 表/覆盖把返回标为 64 位
（`s64`/`u64`），不能按 `s32` 截断。**不要**让 H 直接 `extern "C" fn malloc(...) -> Int`
把裸指针当整数运算；只能原样回传。

### 5.3 C ABI 元数据：返回宽度/符号性（本设计的关键风险点）

问题：H 的 `extern` 声明只有 `Int`，而 C 侧类型在头文件里：

| ffi_demo 符号 | C 原型（libc/libm） | 返回宽度 | 正确读取 |
| --- | --- | --- | --- |
| `strlen` | `size_t strlen(const char*)` | 64 位无符号 | `x0` 原样（原型标记 `S64`） |
| `atoi` | `int atoi(const char*)` | 32 位有符号 | `sxtw x0, w0` |
| `abs` | `int abs(int)` | 32 位有符号 | `sxtw x0, w0` |
| `sin`/`cos` | `double sin(double)` | double | `d0` 原样 |

C++ 后端为何“自动正确”：生成的包装里调用 `atoi(...)` 时，C++ 编译器看到头文件
原型返回 `int`，`static_cast<int64_t>(call)` 会做符号扩展。原生后端没有 C 编译器，
**必须自己知道 C 侧返回类型**。

实测证据（AArch64 调用约定只保证 32 位返回值在 `w0` 有效，高 32 位是未定义的；
本机 g++ 14.2 对返回 `int` 的函数写 `w0` 时会把 `x0` 高位置零）：

- 原型 `cpp` 模式的 `cpp_add(-20, 3)` 返回 `int(-17)`：做 `sxtw` 得到 `-17`；
- 原型 `cpp-noext` 模式去掉 `sxtw`：输出 `4294967279`（`0x00000000FFFFFFEF`）；
  `cpp_throw_caught(-5)` 的 `int(-1)` 变成 `4294967295`。
- 注：本机 glibc 的 `atoi` 恰好通过 `strtol` 路径在 `x0` 留了完整符号扩展值，所以
  “不 sxtw 的 ffi_demo”在本机不一定出错；但这是实现巧合，不是 ABI 保证，不能依赖。

**方案（分阶段）**：

1. **阶段一：编译器内置 C ABI 表**（`src/native_ffi.hpp` 或 `native_codegen.cpp` 内
   的静态表，约 100–150 行）。每项：`symbol → {retKind, dsoHint}`，`retKind ∈
   {s32, u32, s64, u64, f64, cstr, bool, void}`。表覆盖 ffi_demo 的五个符号以及常用
   libc/libm 函数（见下）。`dsoHint` 供阶段二自动选择 `DT_NEEDED` 用。
2. **未登记符号的默认**：`-> Int` 按 **64 位原样（raw）** 读取；`-> Bool` 归一化；
   `-> Float` 按 double；`-> String` 按 `char*`→复制；`-> Unit` 忽略。理由：C ABI 对
   32 位返回的高位没有定义，任何默认都是启发式；raw 对 `long`/`int64_t`/`size_t`/
   指针返回是正确的，也与“用户包装层返回 64 位整数”的约定一致。**直接调用未登记
   的自定义 C 库中返回 `int` 的函数时，负值可能出错**：请使用包装层返回
   `int64_t`/`long`，或在 `[ffi] abi` 覆盖表登记为 `s32`（见第 3 点）。
   （备选：默认 `s32`。团队若更倾向“未登记即按 C 常见 `int`”，可改默认值，但必须
   同步调整包装层约定与文档；本设计推荐 raw + 明确覆盖。）
3. **用户覆盖（阶段一即可加，约 20–30 行）**：`hydrogen.toml` 的 `[ffi] abi` 或
   CLI `--ffi-abi name=s32`，例如 `atoi = "s32"`、`my_long_fn = "s64"`。解析器已有
   TOML 子集（`manifest.cpp`）；CLI 复用 `parseSharedOption`。覆盖优先于内置表，
   内置表优先于默认。
4. **阶段二：从头文件获得 C 原型**。可行做法与坑：
   - 直接扫原始头文件：glibc 的 `sin/cos` 在 `math.h` 中**不是**字面量声明，而是
     `__MATHCALL_VEC (sin,, (_Mdouble_ __x))` 经 `bits/mathcalls.h` 宏展开，原始文本
     扫描找不到；`size_t`/`__THROW`/attribute 等也需处理。只能作为简单用户头文件的
     启发式。
   - 调用系统 C 预处理器/编译器（如 `cc -E -P`）取得展开后的原型再解析：准确但引入
     编译期外部工具依赖（与原生后端“无外部工具链”的目标冲突）。只应在 FFI 模式、
     且作为可选 `--ffi-headers` 或环境探测失败时回退内置表；对 C++ 头文件预处理代价
     高、类/重载复杂，不推荐自动解析 libstdc++ 头。
   - 维护编译器内置 ABI 表（阶段一）作为无工具依赖的默认；这是推荐主线。
5. **ABI 检查与诊断**：当内置表登记 `retKind=s32` 而 H 声明返回 `Float` 等不兼容
   组合时，v1 可报错或按 5.2 的转换矩阵处理（推荐只支持兼容组合，不兼容时报
   `NativeUnsupported`，`auto` 回退 C++）；用户覆盖与 H 声明冲突也要报错。

**建议的内置表条目（阶段一，节选）**：

| 符号 | C 原型（AArch64 glibc 2.41 / LP64） | retKind | DSO 提示 |
| --- | --- | --- | --- |
| `strlen` | `size_t (const char*)` | `u64` | libc |
| `atoi` | `int (const char*)` | `s32` | libc |
| `abs` | `int (int)` | `s32` | libc |
| `sin`, `cos` | `double (double)` | `f64` | libm |
| `atol` | `long (const char*)` | `s64` | libc |
| `strtol` | `long (const char*, char**, int)` | `s64` | libc（H 无法传 `char**`，实际应包装） |
| `labs`, `llabs` | `long`/`long long` | `s64` | libc |
| `strcmp`, `strncmp`, `memcmp` | `int (...)` | `s32` | libc |
| `getpid`, `getppid`, `rand` | `int (...)` | `s32` | libc |
| `read`, `write` | `ssize_t (...)` | `s64` | libc（fd 句柄/缓冲区需包装） |
| `open`, `close` | `int (...)` | `s32` | libc |
| `sqrt`, `pow`, `fabs`, `floor`, `ceil`, `exp`, `log` | `double (double[/double])` | `f64` | libm |
| `getenv` | `char* (const char*)` | `cstr` | libc（NULL 与空串都变成 `""`，需注意） |
| `puts`, `putchar` | `int (...)` | `s32` | libc |
| `time` | `time_t (time_t*)` | `s64` | libc（指针参数需包装） |

表应只收录“参数类型也能由 H 的 Int/Float/Bool/String 对应表示”的直接可调用函数；
带 `char**`、缓冲区指针、可变参数（`printf`）、结构体指针的函数即使返回类型已知，
也不适合直接 `extern "C"` 调用，应通过 C/C++ 包装层。

### 5.4 String 转换：H String ↔ `const char*`

- H String 布局：`ptr` 指向 UTF-8 字节，长度在 `[ptr-8]`（8 字节小端），**没有 NUL
  结尾保证**。运行时由 `h_rt_str_concat`/`h_rt_str_slice` 等生成的字符串只分配
  `len+8` 字节（无结尾 0）；只有 `.data` 里的字面量由 `Asm::addString` 恰好追加了 0，
  不能依赖。
- 传参：`h_rt_str_to_cstr(x0 = H String ptr) -> x0 = char*`，在 FFI 模式下发射
  （伪代码）：

  ```
  h_rt_str_to_cstr:
    ; 保存 x19..x21（frame 16B 对齐）
    x19 = x0
    x20 = [x19, #-8]        ; len（若 x19==0 可防御性置 0）
    x0 = x20 + 1
    bl h_rt_alloc           ; bump allocator；16B 对齐；OOM 走 h_rt_panic
    x21 = x0
    ; 逐字节复制 x21[0..len) = x19[0..len)（ldrb/strb 循环）
    strb wzr, [x21, x20]    ; 结尾 NUL
    x0 = x21
    ; 恢复 x19..x21 并 ret
  ```

  代码量与现有 `h_rt_cstr_to_str` 相近（约 40–60 行 asm/发射代码）。与 C++ 后端的
  `.c_str()` 语义对齐：C 看到的是 NUL 结尾副本；且因为 H 字符串不可变、每次调用都
  复制，C 即使把 `char*` 当可变缓冲区写坏，也不会影响 H String。
- 返回值：C 返回 `char*`（可能为 NULL）。`h_rt_cstr_to_str` 已存在于
  `src/native_runtime.cpp`（当前用于 `argv` 转换）：从 x0 扫描 NUL 求长度、分配
  `len+8`、写入长度头与字节、返回 H 字符串指针。停止字符是第一个 NUL；若 C 返回
  二进制数据（含内嵌 NUL）会被截断，v1 不支持（需要 `ptr+len` 新 API）。
- `NULL` 处理对齐 C++ 包装：`if (x0 == 0) { loadStringPtr(X0, ""); } else { bl
  h_rt_cstr_to_str; }`。空串与 NULL 在 H 侧不可区分，与 C++ 参考行为一致。
- 所有权/生命周期：
  - 传入 C 的副本由 H 的 bump allocator 分配、永不 `free`；C 不得 `free` 它。
    因为 H 不回收字符串，C 保留该指针到调用之后仍然有效（但不应依赖）。
  - C 返回的 `char*` 会被 H **复制**；H 不会 `free` 原指针。若 C 返回
    `malloc`/`new` 的缓冲区，包装层负责释放（推荐返回静态/线程局部/调用者提供的
    缓冲区，或另导出 `free` 函数）；否则泄漏（H 无析构器）。C 返回指向已释放/栈上
    数据的指针是未定义行为。
  - 若 C 需要输出缓冲区，H 无法传可写缓冲区指针（String 是只读值）；应使用包装层
    “输入 String → 返回 String”或句柄 + 多次调用。
- 性能：每次 String 实参一次分配+复制（bump allocator 很快，无 free）；阶段二可对
  纯只读调用、已知字面量做零拷贝优化，但必须能证明 NUL 结尾（例如给 `addString`
  加标记），默认不安全，不建议。
- 嵌入 NUL、非 UTF-8 字节：H String 是字节串，C 看到截断到第一个 NUL；与 C++ 后端
  `std::string::c_str()` 行为一致（C++ 也会截断）。需要二进制数据时用长度参数 API，
  当前无指针/长度类型，需包装层特殊设计（阶段三）。

### 5.5 Float ↔ double 位模式

- H `Float` 就是 IEEE-754 binary64（double）位模式；在槽/内存中是 64 位位模式，
  在寄存器里是 `D` 寄存器。现有 `emitArgSetup` 对 Float 实参 `fmovXD(X16, D0)` 存位、
  `loadCallRegs` 用 `fmovDX(D0+di, X16)` 装入 d 寄存器，和 C `double` 传参完全一致。
- 返回值：C 在 `d0` 返回 double 位模式；H 表达式求值约定 Float 结果就在 `D0`
  （`evalCall` 之后由调用者 `fmovXD` 存槽），因此直接保持 `d0`，**不做任何转换**。
  原型的 `sin/cos` 就是 `fmov d0, xzr`（0.0）→ `bl plt_sin` → `d0`；
  为了打印整数结果用 `fcvtzs x22, d0` 把 0.0/0.2 转成 0/1（这是演示代码的打印
  处理，不是 FFI 转换）。
- 只支持 C `double`。C `float` 返回在 `s0`（v0 低 32 位）、参数也在 v 寄存器低 32 位，
  按 double 解释会得到错误位模式；若 C 库只有 `float` 接口，需包装层转换为 double
  （`sinf` → `double sin((double)x)`），或在阶段二支持 `f32` ABI 表项（`fcvt d0,s0`/
  `fcvt s0,d0`）。
- 位模式不丢 NaN payload/符号零：H 不修改位模式，C 的 double 位模式原样往返。

### 5.6 栈、寄存器与 clobber 细节

- 调用点现有实现（`emitArgSetup`/`loadCallRegs`/`emitCallLabel`）：参数按从左到右
  求值，各占 16 字节槽压栈，再按分类装入 `x0..`/`d0..`，`bl`，`addi sp, sp, 16*n`
  清栈。`n` 个槽使 `SP` 在 `bl` 时保持 16 字节对齐；即使 `n=0`，`_start`/函数帧
  的 `SP` 仍是 16 字节对齐。
- 对 extern 调用复用同一机制，只在“求值之后、压栈之前”对 `String` 实参调用
  `h_rt_str_to_cstr`（helper 本身遵守 AAPCS64，不破坏 x19–x28；此前已压栈的实参
  不受影响），最后 `bl plt_<symbol>`。
- PLT 桩只改 `x16` 并跳转；目标 C 函数可以 clobber `x0–x18`、`x30`、NZCV、`d0–d7`、
  `d16–d31`，保留 `x19–x28`、`d8–d15` 低 64 位、`SP`。H 的生成代码本来就不跨调用
  持活跃寄存器值（一切在帧槽），且不触碰 x19–x28，因此安全。
- `x30`（LR）：`bl plt` 把返回地址写入 `x30`，PLT 桩不改它，C 函数在其序言保存并
  返回；H 调用者若自己的函数帧需要 LR 已按现有帧保存。
- 异常/信号不会改变上述约定；`SP` 在调用期间由被调方维护。

### 5.7 启动、TLS/errno、libc 初始化、线程

- **ld.so 先于 `_start` 运行**：主线程 TLS 已由 ld.so 建立（AArch64 `TPIDR_EL0`），
  libc/libm/libstdc++/用户 DSO 的 `DT_INIT` 已运行；因此调用 libc 函数时其内部
  `errno`/TLS 访问具备前提（如 `__errno_location`、locale、malloc 的线程缓存等；原型
  未单独测 errno，但 `std::string` 内部的 malloc/异常路径工作正常）。
  原型已经验证 `strlen/atoi/abs/sin/cos`、`std::string`（`cpp_str_len`）与用户 DSO
  全局构造函数（`cpp_init=1`）在只经过 ld.so、没有 `__libc_start_main` 的情况下
  正常工作。
- **没有 `__libc_start_main`**：H 不使用 libc 的 `crt1.o`，`_start` 自行从 `[sp]` 读
  argc/argv 并调用 H main，结束用 `exit_group` 系统调用。这意味着：
  - 不运行 `atexit`/`__cxa_atexit` 处理器，不调用 C++ 静态析构，不 flush libc
    stdio/FILE 缓冲（H 运行时自己用 `write` syscall，不经过 stdio）。如果被调 C/C++
    库内部使用 `stdio` 缓冲输出，包装层应在返回前 `fflush`，或使用无缓冲/直接
    `write` 的实现。
  - `__libc_start_main` 才做的 libc 初始化（如 `__libc_init_first`、程序名
    `program_invocation_name`、locale 某些全局、pthread 的某些主线程状态）未显式
    执行。对 ffi_demo 的纯函数与简单 C++ 包装（原型）没有影响；对依赖完整 libc
    初始化的函数（`getopt` 的全局 `optind` 实际上是静态初始化；`locale`/`iconv`/
    `pthread_create` 等）应在阶段三评估。
  - 若阶段三需要完整 libc 初始化，可让 `_start` 改为调用 libc
    `__libc_start_main(main_thunk, argc, argv, 0, 0, rtld_fini=0, stack_end)`，由
    libc 调用一个 C ABI 的 `main_thunk`（保存 argc/argv 到 `h_argc/h_argv`、调用
    `h_main`、返回退出码），并用 libc `exit` 结束以跑 atexit/flush。代价：引入
    `__libc_start_main` 导入、改变 `_start` 流程、需要处理 H 的 panic 退出路径与
    libc exit 的交互（H panic 目前直接 `exit_group(101)`，可不改）。v1 不做，保持
    与静态运行时一致的简单入口。
- **errno 可访问性**：ld.so 设好 TLS 后，libc 函数内部读写 errno 正常。H 没有
  指针/`errno` 语法，无法直接读取 `errno`；需要时由 C/C++ 包装函数把 errno 作为
  返回值或输出；若要直接调用 `__errno_location`，它返回 `int*`，H 无法解引用，
  不建议。**不要**让 H 导入 TLS 变量（会需要 TLSDESC 重定位），不在此设计范围。
- **线程（重要，与近期原生并发改动交互）**：当前 `src/native_rt_thread.cpp` 的
  `spawn` 用裸 `clone` 创建线程并分配独立栈，**没有为新线程建立 glibc TLS/TCB**。
  若在 H 的 spawn 线程里调用需要 TLS/errno/锁的 libc/C++ 函数（malloc、printf、
  std::string、异常等），行为未定义甚至崩溃。v1 约束：**FFI 调用只保证在主线程
  安全**；文档与 `--backend=native` 的说明应明确。后续若要支持线程内 FFI，需要
  (a) 原生线程改用 libc `pthread_create`（通过 FFI 自身或特殊导入）或
  (b) 在 clone 子线程里按 glibc TLS ABI 建立 TCB（复杂、非公开 ABI，不推荐），
  并处理 `errno`/异常/DSO 线程安全。阶段三评估；在此之前不要把 `spawn` 与 FFI
  混用。主线程上 `h_argc/h_argv`、TLS、`errno` 均可用。
- **阶段一生产实现补充（2026-12-19 落地）**：原生线程运行时用 `TPIDR_EL0`
  区分主线程（0）与 worker（ThreadState*），而 ld.so 在进入 `_start` 前把
  glibc TCB 放在 `TPIDR_EL0`。为两者兼容，FFI 程序的 ELF 入口改为
  `h_ffi_entry`（位于 `_start` 之前）：它先用 `mrs` 把 ld.so 的 TCB 保存到全局
  `h_ffi_tcb`，再跳 `_start`；`_start` 仍将 `TPIDR_EL0` 清零供 H 运行时使用。
  每次 `bl` 调用 C/C++ 导入前，codegen 先保存当前 H 线程状态（主线程 0）到
  `h_ffi_prev_state`，把 `h_ffi_tcb` 装入 `TPIDR_EL0`，调用返回后恢复 H 状态。
  因此 H 代码、`h_rt_panic` 与线程运行时仍看到原语义，只有 C 调用期间
  libc/libstdc++ 看到合法 TCB。实测 `strlen/atoi/abs/sin/cos`、libstdc++
  `std::string`、用户 C++ 共享库与包装内异常捕获均正常；无 extern 的静态 ELF
  不产生 `h_ffi_entry`/`h_ffi_tcb`/`h_rt_str_to_cstr`。**限制**：worker 线程调用
  extern 仍不保证安全（桥接会装入主线程 TCB，未做运行时拦截）；FFI v1 仅保证
  主线程。长期方案是让原生线程改用真正的 glibc/pthread TLS，或 FFI 线程入口
  单独建立 TCB。
- **malloc 两套分配器**：H 堆是 `h_rt_alloc` 的 mmap bump allocator；libc/C++ 库用
  自己的 malloc。两边互不释放对方内存。H 传给 C 的 String 副本由 H 分配、C 不能
  free；C 返回给 H 的 String 由 H 复制、原缓冲区由 C 管理。避免跨边界传递需释放
  的缓冲区指针（除非包装层明确 free）。

### 5.8 异常、panic 与栈展开边界

- **H 没有 unwind 信息**：原生代码由 `a64::Asm` 直接发射，没有 `.eh_frame`/CFI/
  `.gcc_except_table`。C++ 异常从 C++ 库抛出后，若尝试穿越 H 帧，libgcc 的
  unwinder 找不到 FDE，无法继续展开，最终 `std::terminate`（原型 `throw` 探针：
  `terminate called after throwing an instance of 'std::runtime_error'`，
  SIGABRT，退出码 134 / Python 视图 -6）。
- **C++ 包装层必须捕获所有异常**：

  ```cpp
  extern "C" int64_t h_do_work(int64_t x) {
      try { ...; return result; }
      catch (const std::exception& e) { return -1; }  // 或填写错误槽
      catch (...) { return -2; }
  }
  ```

  包装内部可以自由抛/捕获（`cpp_throw_caught` 在包装内抛出并捕获 `std::exception`
  成功返回 -1，说明 libgcc_s 对 C++ 帧的展开正常）；只要异常不跨出 `extern "C"`
  边界即可。可以在 H 侧约定错误码、或额外导出 `const char* last_error()`（H 复制
  成 String）。`noexcept` 不改变“异常不可跨 H 帧”的规则（`noexcept` 抛异常会直接
  terminate）。
- **H panic**：现有 `h_rt_panic` 打印 `panic: ...` 后 `exit_group(101)`，不 unwind；
  若此时栈上有 C++ 帧（例如未来 C++ 回调 H 函数且 H panic），C++ 析构不会运行，
  这是已知语义（与进程 `_exit` 类似）。v1 没有“C++ 调用 H 回调”的路径，H 只调用
  C++ 顶层函数，H panic 发生在 C++ 返回之后或纯 H 路径，无 C++ 活跃帧。
- **`longjmp`/`setjmp`**：不要从 C++ 库 `longjmp` 穿回 H（它会跳过 C++ 帧析构并
  破坏 H 栈约定）；包装层内部自用可以。
- 阶段三若要支持“异常穿越 H”（不推荐），需要为所有 H 帧生成完整 CFI/`.eh_frame`
  并让 H 栈帧符合 unwind ABI，工作量大且与性能目标冲突；应坚持“包装层捕获”的
  契约。

---

## 6. codegen / driver 接入点与实施细节

> 说明：撰写时 `src/` 正被并行修改（native test 模式、线程运行时等）。以下按函数/
> 数据结构职责描述改动；行号会变化，接口名以当前代码为准。

### 6.1 驱动（`src/main.cpp`）

1. `BuildOptions` 已有 `includes`、`libs`（来自 CLI 的 `--include`/`--link` 与项目
   `hydrogen.toml` 的 `[ffi] includes/libs`，`applyProjectOptions` 合并）。
2. 给 `NativeCodegen` 增加 FFI 选项（或在 `compileToNative` 里构造）：

   ```cpp
   struct NativeFfiOptions {
       std::vector<std::string> includes;  // 仅用于“存在性检查”与未来头文件解析
       std::vector<std::string> libs;      // --link 原始值（含 manifest）
   };
   // main.cpp
   std::vector<uint8_t> compileToNative(const fs::path& input,
                                        const std::vector<fs::path>& searchPaths,
                                        bool testMode,
                                        const NativeFfiOptions& ffi);
   // buildFile(): compileToNative(input, opts.searchPaths, testMode, {opts.includes, opts.libs})
   ```

3. `buildFile` 的 `try/catch (NativeUnsupported)` 语义保持不变：
   - 用户错误（extern 缺 `--include`、不支持的 FFI 组合、无法映射的 `--link`）可以让
     原生后端抛 `CompileError` 或 `NativeUnsupported`：`--backend=auto` 时前者直接
     报错（C++ 后端也会以同样原因失败），后者回退 C++。建议对“native 暂不支持但
     C++ 后端可以处理”的情况抛 `NativeUnsupported`（例如未来遇到未支持的头文件
     ABI 解析），对“需求本身非法”抛 `CompileError`（例如 `--link` 为空、缺
     `--include` 且 C++ 后端也报错）。实现时与现有 `Codegen::generate` 的文本对齐，
     避免测试差异。
4. `--emit-cpp` 仍强制 C++ 后端，不受影响；`test`/`run` 的参数解析已传
   includes/libs。`cmdRun` 的 `.flags` 处理无需改动（`ffi_demo.flags` 已经是
   `--include` 列表）。若后续加 `--ffi-abi`/`--ffi-symbol`，在 `parseSharedOption`
   加分支，写入 `BuildOptions` 并透传。
5. 帮助文本与 SPEC/COMPILER/ROADMAP 的“原生后端暂不支持 FFI”描述由 lead 同步更新
   （不在本任务写入范围）。

### 6.2 原生代码生成（`src/native_codegen.hpp/.cpp`）

1. **状态/选项**：

   ```cpp
   struct NativeFfiOptions { std::vector<std::string> includes, libs; };
   struct ExternImport {
       std::string symbol;       // C 符号名 = 最终 modname / extern 名（v1）
       CAbiRet ret;              // s32/u32/s64/u64/f64/cstr/bool/void（5.3 表/覆盖）
       bool declaredInTable;
   };
   NativeFfiOptions ffi_;
   bool ffiMode_ = false;                 // 是否存在 extern 声明
   std::vector<ExternImport> imports_;    // 按首次调用的顺序收集
   std::unordered_map<std::string, size_t> importIndex_;
   ```

2. **动态/静态分支**：在 `NativeCodegen::generate(bool testMode)` 开头扫描
   `sem_.top_functions` 找 `is_extern`，设 `ffiMode_`；若 `ffiMode_`：
   - 检查 `ffi_.includes` 非空（否则按 6.5 报错）；
   - 计算 `neededLibs`（6.4 的映射器；`--link` + 默认）；
   - 发射 FFI 运行时 helper（5.4 的 `h_rt_str_to_cstr`；可在 `emitNativeRuntime` 之后
     单独调用 `emitNativeFfiRuntime(asm_)`，或让它惰性发射——只影响 FFI 路径）；
   - 正常走现有运行时/代码生成/`ensureMain`/`emitNativeStart`；
   - 结束时若 `ffiMode_` 调 `asm_.buildDynamicElf("_start", imports_, neededLibs)`，
     否则维持 `asm_.buildElf("_start")`。
   - 注意 `imports_` 是在 `evalCall`/`emitExternCall` 实际发射调用时收集的（懒发射
     的 H 函数只会注册可达 extern）；若声明了 extern 但程序未调用任何 extern，
     `imports_` 为空，`buildDynamicElf` 必须能处理 `N=0`（省略 `DT_JMPREL/PLTRELSZ/
     PLTREL`，GOT 仍 3 个保留槽；仍生成动态头/`DT_NEEDED` 默认库）。
   - test 模式（`testMode=true`）若 extern 被调用也一样走动态路径；`_start` 入口
     仍是 `emitNativeStart` 生成的 `_start`（test 运行器由它调用）。
3. **`ensureFunction`**：目前对 `fn->is_extern` 抛 `NativeUnsupported`；应改为
   “extern 不应到达这里”（由 `evalCall` 拦截），或保留一个内部错误断言。不要把
   extern 当普通 H 函数实例化（没有函数体、名字是 C 名、无 mangle）。
4. **`evalCall` 的 `RefKind::Function` 分支**（sema 已保证 extern 优先于内建同名，
   所以 `sin/cos` 会到这里）：

   ```cpp
   FnDecl* fn = it->second;
   if (fn->is_extern) { emitExternCall(fn, paramTypes, e->args); return; }
   // 现有 H 函数调用路径...
   ```

5. **`emitExternCall` 伪代码**：

   ```
   symbol = fn->name                    // v1：C 名 = extern 名（阶段二可映射修饰符号）
   import = getOrAddImport(symbol)      // 查 ABI 表/覆盖/默认；PLT 标签 = "plt_" + symbol
   paramTypes = concrete(fn->resolved_params)  // 若 subst_ 非空不可能（sema 禁止泛型 extern）
   retType = concrete(fn->resolved_ret)
   // 1) 参数：复用 emitArgSetup 的求值/压栈，但对 String 做转换（cAbi=true 变体）
   //    从左到右：evalExpr(arg); 若 param 为 String: bl h_rt_str_to_cstr; 压 16B 槽
   //    Float: fmovXD(X16,D0) 后压槽；Int/Bool: 压 x0
   //    若 int 参数数>8 或 float 参数数>8 → unsupported（现有 emitArgSetup 已检查）
   loadCallRegs(paramTypes)             // x0.. / d0.. 分类装入
   asm_.bl("plt_" + symbol)
   asm_.addi(SP, SP, 16 * args.size())  // 先清栈
   // 2) 返回转换
   switch (retType.kind) {
     case Int:   applyCIntegerReturn(import.ret); break; // sxtw / mov w0,w0 / raw
     case Bool:  asm_.cmpW0Imm0(); asm_.cset(X0, NE); break; // 32 位非零→1
     case Float: /* d0 原样 */ break;
     case String:
        // cbz x0, empty; bl h_rt_cstr_to_str; b done; empty: loadStringPtr(X0, "");
        break;
     case Unit:  asm_.movz(X0, 0); break;
   }
   ```

   - `emitArgSetup`/`loadCallRegs` 可加一个 `bool cAbiStrings=false` 参数，只有
     extern 调用传 `true`；普通 H 调用与闭包调用路径完全不改（保护静态路径）。
   - `sxtw` 等新增指令：`a64::Asm` 目前没有 `sxtw`，可加
     `void sxtw(int xd, int wn)`（编码 `0x93407C00 | (wn<<5) | xd`）与 32 位
     `cmp w0,#0` 辅助（或用原始的 `subs wzr,w0,#0` 编码）；`cset` 已有。
   - `applyCIntegerReturn`：
     `s32` → `sxtw x0,w0`；`u32` → `mov w0,w0`（编码 `0x2A0003E0 | (w0<<16) | w0`，
       写 w0 零扩展 x0）；`s64`/`u64` → 无操作；其他 ABI 与 H 返回不兼容时按 5.3
       在编译期报错。
   - 若 H 返回 `Float` 而 C 返回整数：5.2 v1 报 `NativeUnsupported`（或阶段二加
     `scvtf d0,x0` 转换）；若 H 返回 `Int` 而 C 返回 double：v1 报不支持（C++
     后端允许但 ffi_demo 不需要）。
   - `Bool` 归一化的 32 位比较：`subs wzr, w0, #0`（编码 `0x7100001F`）后
     `cset x0, NE`；这样 C 返回 `bool`（低字节 0/1，w0 可能带无关位）或 `int`
     （w0 非零即真）都按“低 32 位非零”处理，与常见编译器行为一致。

6. **ABI 表**：建议独立成头文件 `src/native_ffi.hpp`（header-only，避免改 Makefile；
   或者如果 lead 同意新 `.cpp` 则加 `src/native_ffi.cpp` 并更新 `Makefile` 的 `SRCS`）。
   函数：`std::optional<CAbiRet> lookupCAbi(const std::string& symbol)`、
   `std::vector<std::string> mapLinkLibraries(const std::vector<std::string>& libs,
   bool& ok, std::string& err)`、可选的用户覆盖解析。表与映射见 5.3/6.4。
7. **`h_rt_str_to_cstr`**：放在 `src/native_runtime.cpp` 的新函数
   `emitNativeFfiRuntime(Asm&)`（或 `native_rt_str.cpp`），仅 FFI 路径调用。可复用
   `saveRegs/restoreRegs` 工具与已有 `h_rt_alloc`。现有 `h_rt_cstr_to_str` 已在
   `emitNativeRuntime` 无条件发射，直接复用，无需改动静态产物（若为了最小化 FFI
   之外产物也可以保持现状）。
8. **`ffiMode_` 下的 `h_argc/h_argv`**：不改；`_start` 仍从 `[sp]` 读。

### 6.3 `a64::Asm` 动态 ELF 构建器（`src/arm64.hpp/.cpp`）

建议在 `a64::Asm` 上新增成员（可访问私有 `fixups_`/`codeLabels`/`data`）：

```cpp
struct DynamicImport { std::string symbol; };   // 或者直接 vector<string>
struct DynamicElfOptions {
    std::vector<std::string> imports;   // 按 GOT/PLT 槽顺序；JS 索引 i+1 进 .dynsym
    std::vector<std::string> needed;    // DT_NEEDED 顺序（已由 6.4 映射/去重）
};
Image buildDynamicElf(const std::string& entryLabel,
                      const DynamicElfOptions& opts,
                      uint64_t loadBase = 0x400000);
```

实现步骤（精确且避免原型中“复用 buildElf 地址”的技巧）：

1. 估算最终代码大小：`stubBase = alignUp(code.size()*4, 16)`；
   `finalCodeBytes = stubBase + 16 * N`；`codeBase = loadBase + 0x190`；
   `DATA_OFF = alignUp(0x190 + finalCodeBytes, 0x10000)`；
   `dataBase = loadBase + DATA_OFF`（此时 `dataBase` 已确定，且 64 KB 对齐）。
2. 追加动态数据到 `data` 末尾（不要移动已有 H 数据）：GOT（3+N 槽，8 字节对齐）、
   `.dynstr`、`.dynsym`、hash、`.rela.plt`、`.dynamic`、（可选）`.rela.dyn`、
   interp 字符串；所有指针按 `dataBase + offset` 写。记录 offsets/sizes。
   此时已有数据标签的 offset 不变；`movAbs` fixup 的目标地址就是
   `dataBase + dataLabels[label]`。
3. 追加 PLT 桩到 `code`：对每个 import，`bind("plt_"+symbol)`（在 `stubBase` 处
   16 字节对齐）→ 发射 4 个原始指令字（编码见 4.2，用 `dataBase+gotOff+24+8i`
   计算）。这会把调用点 `bl("plt_"+symbol)` 的 BL26 fixup 目标解析到桩地址。
4. 调用抽取出的 `resolveFixups(codeBase, dataBase)`（与 `buildElf` 共用同一实现，
   含 B26/BL26/B19/CBZ/CBNZ/ABS 全部类型与范围检查）。
5. 构造并写出 ELF 头 + 6 个程序头 + 代码 + 数据（布局见 3.1/3.2），返回
   `Image{bytes, e_entry=codeBase+codeLabels["_start"], codeBase, dataBase}`。
6. 边界/错误：`N` 很大导致代码超过 64 KB 时 `DATA_OFF` 自动增到 `0x20000`，逻辑
   不变；若 `imports` 重名应在更上层去重；`N=0` 时省略 `JMPREL` 相关动态项并
   不发射桩；`adrp` 范围检查（±4 GB）与 `ldr` 的 8 字节对齐检查；数据/代码段
   大小用 `uint64_t`。
7. 将 `buildElf` 中的 fixup 循环抽成私有 `resolveFixups(uint64_t codeBase,
   uint64_t dataBase)`；`buildElf` 的其余逻辑（布局、写入、`segAlign=0x10000`、
   错误文本）保持不变。这是静态路径零回归的关键。
8. 可选的调试：`e_shoff=0`；若未来要 `readelf -s` 等，另行追加 section 头，不影响
   加载器。

> 为什么不让 `buildDynamicElf` 直接复用 `buildElf` 的 Image：`buildElf` 的程序头
> 数量固定为 2，且数据偏移按 `alignUp(0xb0+codeBytes,0x10000)` 计算（即数据基址
> 会带 `0x…E0` 的错位）；动态版本需要 6 个程序头与代码偏移 `0x190`，还要在数据中
> 追加动态表。抽出 `resolveFixups` 后直接构造更清晰、数据段还能页对齐。原型为了
> 不改 `src/` 采用了“buildElf 解析 fixup + 重排头”的技巧（见第 8 节），生产实现
> 不应沿用该错位。

### 6.4 `--link` → `DT_NEEDED` 映射与默认库

1. **默认库**：只要走 FFI 路径，`DT_NEEDED` 默认包含 `libc.so.6` 与 `libm.so.6`
   （去重后）。理由：
   - C++ 参考后端 `g++` 默认链接 `-lstdc++ -lm`，`ffi_demo.flags` 没有 `--link m`
     也能用 `sin/cos`；原生后端必须有自己的等价默认。
   - libc 是 C ABI 基础；libm 在 glibc 上独立于 libc（`sin/cos` 导出在
     `libm.so.6`，原型 `LD_DEBUG` 实测绑定到 libm）。
   - 代价是任何 FFI 程序都多加载一个 libm（启动成本很小）；阶段二可以根据内置表
     `dsoHint`/符号所属库只加需要的库。
2. **`--link` 值规范化**：
   - 去掉首尾空白；若以 `-l` 开头则去除（接受 `--link -lm` 与 `--link m` 两种写法，
     与 C++ 后端的 `-l<lib>` 行为对齐）；
   - 若含 `/`（路径）或包含 `.so`（如 `libfoo.so`、`libfoo.so.1`）：直接作为
     `DT_NEEDED` 值（带 `/` 时 `ld.so` 按路径加载；不含 `/` 时按 soname 搜索）；
   - 若以 `lib` 开头且形如 `lib*.so*`：原样使用；
   - 否则查映射表：

     | `--link` 值 | DT_NEEDED | 说明 |
     | --- | --- | --- |
     | `c` | `libc.so.6` | 默认已有 |
     | `m` | `libm.so.6` | 默认已有 |
     | `stdc++` | `libstdc++.so.6` | C++ 标准库；传递依赖 libgcc_s/libm/libc |
     | `gcc_s` | `libgcc_s.so.1` | 通常由 libstdc++ 传递加载，显式加无害 |
     | `pthread` | `libc.so.6`（glibc ≥ 2.34 合并） | 当前环境还有兼容桩 `libpthread.so.0`，但符号在 libc；旧 glibc 需阶段二 soname 扫描 |
     | `dl`、`rt` | `libc.so.6`（同上合并） | 兼容桩存在，不额外依赖 |
     | 其他 `name` | 阶段一启发式 `lib<name>.so.6`；阶段二扫描标准目录并读 `DT_SONAME` | 失败则报错并提示使用 `.so` 文件名/路径 |

   - 解析失败/空值/静态库（`.a`）→ 编译期报错（原生后端无法把 `.a` 链入自生成 ELF；
     可让 `auto` 回退 C++ 后端）。
3. **顺序与去重**：`DT_NEEDED` 顺序 = 用户在 CLI/manifest 中给出的 `--link` 顺序
   （映射后、去除已出现项）→ 追加 `libc.so.6`、`libm.so.6`（若尚未出现）。用户库
   在前可以在符号冲突时优先（`ld.so` 广度优先查找）；默认 libc/libm 在后。若
   `--link c` 显式出现则 libc 按其在用户列表中的位置提前，不重复追加。
4. **库搜索路径**：
   - 系统库（libc/libm/libstdc++/libgcc_s）由 `ld.so` 的默认缓存/目录找到；
   - 用户库：v1 仅支持 `LD_LIBRARY_PATH`、系统目录、或 `--link` 给出带 `/` 的路径
     （DT_NEEDED 带斜杠时 `ld.so` 按该路径加载；原型用 `LD_LIBRARY_PATH=build`
     加载 `libffi_proto_cpp.so`）。**v1 不发射 `DT_RUNPATH`**；阶段二可加
     `[ffi] rpath` 或 `--rpath` 生成 `DT_RUNPATH`（`$ORIGIN` 等）并把字符串放
     `.dynstr`。
   - C++ 后端的 `-L` 搜索路径概念在原生 v1 没有；用户需把库放到标准目录、设置
     `LD_LIBRARY_PATH`、或传路径。
5. **`--link stdc++` 的 C++ 细节**：
   - `libstdc++.so.6` 自身依赖 `libgcc_s.so.1`、`libm.so.6`、`libc.so.6`；`ld.so`
     会传递加载并运行其初始化（原型 `ldd` 可见 `libgcc_s.so.1`）。异常/展开依赖
     `libgcc_s.so.1`，在 C++ 库内抛出并捕获异常时由它处理（原型 `cpp_throw_caught`
     验证）；异常一旦逃出 H 帧则 terminate（5.8）。
   - `stdc++` 的直接 `DT_NEEDED` 并非调用用户 C++ 库的硬性条件（用户库自身会
     `NEEDED libstdc++.so.6`），但加入后与 C++ 后端 `-lstdc++` 语义一致，也为未来
     直接引用 libstdc++ 导出的 C ABI 符号/内联模板实例化（不推荐）留余地。
   - 版本：`libstdc++.so.6` 的 GLIBCXX_3.4.x 由系统提供；用户库在构建机与运行机
     需 ABI 兼容。符号版本未在 H 侧表达，未版本化引用绑定默认版本。
   - 若用户 C++ 库用了 `libgcc_s` 之外的运行时（如 `libatomic`、`libtbb`），需通过
     `--link` 显式加对应 DSO（阶段二按用户库 `DT_NEEDED` 自动补全通常不必要，
     `ld.so` 已会传递加载用户库自己的依赖）。
6. **AOT 校验（阶段二）**：可写一个轻量 ELF 读取器：
   - 在 `/lib/aarch64-linux-gnu`、`/usr/lib/aarch64-linux-gnu`、`/lib`、`/usr/lib`
     （及 `LD_LIBRARY_PATH`/用户路径）查找 `lib<name>.so*`，读 `PT_DYNAMIC` 的
     `DT_SONAME` 得到精确 `DT_NEEDED`；
   - 读候选 DSO 的 `.dynsym`，确认每个 extern 符号存在；找不到则编译期报错；
   - 可按内置表 `dsoHint` 或符号归属自动决定默认库（例如仅使用 libc 符号时不必加载
     libm）。
   - 这些检查纯文件解析，不依赖外部工具，适合作为阶段二增强；v1 先让 `ld.so` 在
     运行时报告错误。

### 6.5 `--include` 在原生后端怎样处理

- **语义约束**：沿用 C++ 后端——只要存在 extern 声明，就必须至少提供一个
  `--include`（或 `[ffi] includes`），否则编译失败。原生后端在 `ffiMode_` 时检查
  `ffi_.includes` 非空；错误信息与 C++ 后端保持一致（或抛 `NativeUnsupported`
  让 `auto` 回退到 C++ 后端，由后者给出同样的诊断）。
- **v1 不解析头文件内容**：H 侧签名已由 sema 从 `extern` 声明解析；C 侧返回宽度由
  内置 ABI 表/覆盖/默认决定（5.3）；`#include` 头文件在原生后端仅作为“用户声明了
  使用了 C 接口”的源码级约束与未来解析入口，不参与生成的 ELF。这与 C++ 后端的
  “头文件仅用于 `#include` 和 C 编译器检查原型”在效果上一致，但少了 C 编译器的
  原型校验：
  - 用户必须保证 H 的 extern 签名与头文件声明在参数类别、返回类别上匹配；
  - 若头文件里的函数原型返回 `int` 而未在内置表/覆盖中，且 H 声明 `-> Int`，
    raw 默认会读高 32 位（5.3）——v1 靠文档 + 覆盖表；阶段二可用头文件解析/校验
    消除。
- **为什么不能简单扫原始头文件**：`sin/cos` 在 glibc `math.h` 中由
  `__MATHCALL_VEC` 宏经 `bits/mathcalls.h` 生成，原始文本里没有
  `extern double sin(...)`；因此“读 --include 指定文件找原型”对标准头不可行。
  可选路径：
  1. 内置 ABI 表（推荐，v1）；
  2. 用户 `[ffi] abi` 覆盖（推荐，v1 可选）；
  3. 阶段二可选的预处理辅助（`cc -E -P`，需用户显式开启，失败回退内置表）；
  4. 阶段二可选的简单用户头文件扫描，仅作为补充。
- **`--include` 的路径/尖括号/引号**：C++ 后端会把 `<...>`/`"..."` 剥掉再
  `#include <...>`；原生后端 v1 不需要解析路径，只要求列表非空；仍应对空字符串做
  防御。manifest `[ffi] includes` 与 CLI 合并逻辑已存在。
- **不改变 `--link` 语义**：`--include` 不隐式推导库；库由 `--link`/默认表决定。
  （阶段二可用头文件/符号位置辅助推导。）

### 6.6 C++ 声明/符号的接入点（详见第 7 节）

- v1 的 H 侧 `extern "C"` 声明保持不变；C++ 库的 `extern "C"` 包装导出的就是 C 符号，
  编译器无需知道它是 C 还是 C++ 编译的。
- 若阶段二允许直接调用 Itanium 修饰符号，建议只在符号名解析层加映射（例如
  `hydrogen.toml` 的 `[ffi] symbols` / `--ffi-symbol H名=符号名`），而**不改变**
  H 侧类型/ABI 规则；`emitExternCall` 用映射后的符号名注册 import/PLT/GOT。
  更完整的 `extern "C++"` 语法是阶段三的语言设计项（见 7.2）。

### 6.7 诊断与 `--backend=auto`

- 编译期（原生后端）建议的错误/回退分类：
  | 情况 | 处理 |
  | --- | --- |
  | 存在 extern 但缺少 `--include` | `CompileError`/`NativeUnsupported`；与 C++ 后端文本一致 |
  | >8 整数/8 Float 参数 | 复用现有 `unsupported`（`NativeUnsupported`），`auto` 回退 C++ |
  | 不支持的 FFI 类型组合（参数类别无法映射、H 返回与 C ABI 不兼容） | `NativeUnsupported`（回退 C++） |
  | `--link` 值非法/空/静态库/无法映射 | 用户错误 `CompileError`（C++ 后端也会链接失败） |
  | 未登记 `-> Int` 符号 | 默认 raw（文档化）；可选 warning；用户覆盖/包装 |
  | 运行时找不到 DSO/符号 | `ld.so` 错误（退出 127），阶段二前移为编译期校验 |
- `auto` 行为：ffi_demo 走原生并成功（不再回退）；遇到阶段一不支持的 FFI 形态回退
  C++ 后端（仍能运行）；静态程序完全不受影响。
- `--backend=native` 明确报 `native backend: <reason>`（沿用 `NativeUnsupported` 的
  `formatDiagnostic` 路径）。

### 6.8 ffi_demo 的完整 lowering 示例

源码：`extern "C" fn strlen(s: String) -> Int; atoi(String)->Int; abs(Int)->Int;
sin(Float)->Float; cos(Float)->Float;`。调用：

```
println("strlen={}", strlen("hydrogen"))
println("atoi={}", atoi("123") + atoi("-40"))
println("abs={} sin={} cos={}", abs(-7), sin(0.0), cos(0.0))
```

1. sema：5 个 extern 函数进入 `res_.functions`；参数/返回通过类型检查；`sin/cos`
   调用解析为 `RefKind::Function`（extern 覆盖同名内建）。`--include` 列表非空。
2. 驱动：`compileToNative` 收到 `includes = {string.h, stdlib.h, math.h}`、
   `libs = {}`；`NativeCodegen` 进入 `ffiMode_`。
3. DSO 映射：`libs` 空 → 默认 `DT_NEEDED = [libc.so.6, libm.so.6]`。
4. 代码生成（按调用顺序注册 import，去重）：
   - `strlen`：import 索引 0，ABI `u64`（表）；实参 `"hydrogen"` → String 指针 →
     `bl h_rt_str_to_cstr` → 压槽 → 装 x0 → `bl plt_strlen` → 清栈 → 结果 x0 原样存
     `strlen` 结果槽；
   - `atoi`、`atoi`、`abs`：各 import 一次（atoi 只注册一次，两次调用复用同一 PLT/GOT），
     返回后 `sxtw x0, w0`；`atoi("123")`、`atoi("-40")` 的结果相加；
   - `sin`、`cos`：返回 double 留在 d0；实参 0.0 通过 `fmov d0, xzr` 准备；
   - 字符串/数字格式化仍用现有 H 运行时（`h_rt_print_*` 等），不经过 libc。
5. 动态 ELF：
   - 静态数据（H 字符串字面量、格式化文本等）仍在 `asm_.data` 开头；
   - GOT：3 保留槽 + 5 槽（`strlen, atoi, abs, sin, cos`）；
   - `.rela.plt`：5 条 `R_AARCH64_JUMP_SLOT`，符号索引 1..5；
   - `DT_NEEDED` 2 条；动态表 15 项（与原型一致）；
   - PLT 桩 5 × 16 字节追加在代码末尾；
   - ET_EXEC，`codeBase=0x400190`，`dataBase=0x410000`（小代码时），
     `PT_INTERP="/lib/ld-linux-aarch64.so.1"`。
6. 运行：内核加载 ld.so；ld.so 解析 5 个 JUMP_SLOT（`strlen` IFUNC 解析、`atoi/abs`
   libc、`sin/cos` libm）；TLS 建立；跳 `_start`；H 运行输出
   `strlen=8`、`atoi=83`、`abs=7 sin=0 cos=1`；`exit_group(0)`。

---

## 7. C++ 互操作方案

用户已确认 FFI 保留 **C/C++ 互操作**（不是只支持 C）。原生后端不生成 C++ 代码，
也不链接 libstdc++ 来“编译”H；它做的是生成一个动态 ELF 去调用**已经由 C 或 C++
编译好的共享库**。因此 C++ 互操作的关键不是名称修饰解析，而是：

1. 怎么让 C++ 库导出 H 能调用的稳定 ABI（推荐 `extern "C"` 包装）；
2. 怎么让动态 ELF 找到并加载 libstdc++/用户 C++ 库；
3. 怎么处理异常、对象/字符串 ABI、初始化/析构与运行时边界；
4. 若确实要直接调 C++ 修饰符号，编译器如何知道符号名与 ABI。

### 7.1 支持矩阵（v1 与后续）

| 目标 | 方式 | 状态 |
| --- | --- | --- |
| libc/libm 的纯函数（`strlen/atoi/abs/sin/cos` 等） | `extern "C"` + 内置 ABI 表 + 默认 libc/libm | **阶段一（原型已验证）** |
| 用户 C 共享库，`extern "C"` 函数 | `extern "C"` + `--link` 映射/路径 + ABI 表/覆盖/包装约定 | 阶段一可做（原型 C++ 库模式同一机制）；通用校验在阶段二 |
| 用户 C++ 共享库，`extern "C"` 包装 | 包装层导出 C ABI；`--link stdc++` + 用户库；`libstdc++/libgcc_s` 由 ld.so 传递加载 | **推荐默认路径**；原型已验证 `cpp_add/cpp_str_len/cpp_throw_caught/cpp_static_init_ran` |
| 直接调用 C++ Itanium 修饰符号（如 `_ZN4demo5scaleEl`） | 显式符号映射（`[ffi] symbols` / `--ffi-symbol`）或未来 `extern "C++"`；按 H 声明的标量 ABI 传参 | 机制已验证（原型）；编译器入口建议阶段二做显式映射 |
| 直接访问 `std::string`/容器/对象/虚表/引用/按值非平凡返回 | 不支持；用 `const char*`、句柄（`int64_t`↔`void*`）、标量包装 | 不支持（v1/阶段三前） |
| C++ 异常穿越 H 帧 | 不支持；包装层 `try/catch (...)` 返回错误码 | 明确禁止；原型实测 terminate/134 |
| C++ 全局构造函数（用户 DSO/libstdc++） | ld.so 在 `_start` 前运行依赖的 `DT_INIT_ARRAY` | **可用**；原型 `cpp_init=1` |
| `atexit`/C++ 静态析构/stdio flush | `exit_group` 不执行 | 不可用；包装层显式清理/flush，或阶段三改用 libc `exit`/`__libc_start_main` |
| C++ 回调 H 函数/闭包 | 需导出 H 符号与 C 函数指针兼容的 ABI、处理闭包 env、异常/栈 | 阶段三/不支持 |
| 可变参数 C/C++ 函数（`printf` 等） | 无 H 语法支持；用固定参数包装 | 不支持 |

### 7.2 推荐路径：`extern "C"` 包装 + `--link stdc++`

#### 7.2.1 包装书写规则

在 C++ 共享库中把需要暴露给 H 的接口写成 `extern "C"` 函数（注意：`extern "C"` 在
命名空间内也仍是 C 链接、不修饰名字）：

```cpp
// my_cpp_lib.cpp  →  g++ -std=gnu++20 -O2 -fPIC -shared \
//                     -Wl,-soname,libmy_cpp.so my_cpp_lib.cpp -o libmy_cpp.so
#include <string>
#include <stdexcept>

namespace mylib {
struct Handle { std::string state; /* ... */ };
}

extern "C" int64_t my_open(const char* path) {          // 返回 int64_t，不是 int
    try {
        auto* h = new mylib::Handle{std::string("opened:") + path};
        return static_cast<int64_t>(reinterpret_cast<uintptr_t>(h));
    } catch (...) { return 0; }                         // 0 表示失败；不要抛过边界
}
extern "C" int64_t my_status(int64_t handle) {          // 句柄往返
    if (!handle) return -1;
    auto* h = reinterpret_cast<mylib::Handle*>(static_cast<uintptr_t>(handle));
    return static_cast<int64_t>(h->state.size());
}
extern "C" void my_close(int64_t handle) {
    if (!handle) return;
    delete reinterpret_cast<mylib::Handle*>(static_cast<uintptr_t>(handle));
}
extern "C" int64_t my_process_str(const char* s) {      // 输入 H String 的副本
    try {
        std::string tmp(s);                             // 可以在内部任意用 STL
        return static_cast<int64_t>(tmp.size());
    } catch (...) { return -1; }
}
```

H 侧：

```h
extern "C" fn my_open(path: String) -> Int;
extern "C" fn my_status(h: Int) -> Int;
extern "C" fn my_close(h: Int) -> Unit;
extern "C" fn my_process_str(s: String) -> Int;
```

约定（原生后端 + C++ 库）：

- **返回整数一律用 64 位类型**（`int64_t`/`uint64_t`/`long`（LP64 下 64 位）/
  `size_t`）以匹配默认 raw 读取；若确实返回 `int` 等 32 位，务必在 `[ffi] abi`
  登记或让包装返回 64 位。原型为了演示 ABI 宽度问题故意让 `cpp_add` 返回 `int`
  并登记为 `s32`。
- 参数只用 H 能表示的类别：`int64_t`/`long`/指针（句柄）、`double`、`bool`、
  `const char*`（来自 H String 的只读副本）。C++ 引用形参无法直接由 H 传（没有
  地址概念），包装层改成值/指针/句柄。`std::string`、`std::vector` 等只允许在
  包装函数**内部**使用，不能出现在 `extern "C"` 签名上（`std::string` 按值返回会
  经隐藏 `sret` 指针与析构，H 无法表达，且 libstdc++ ABI 配置敏感）。
- 输入 `const char*`：H 在调用前复制 `len+1` 字节并加 NUL；包装层只读，不能假定
  它是原 H 字符串、不能写坏（虽然写也不影响 H，但会造成语义错误）、不能 `free`。
- 输出 `const char*`：H 会立即复制到新 H String，NULL 变 `""`；包装层需保证指针
  在调用期间有效。用 `std::string` 临时值 `return s.c_str()` 是**错误**的（调用返回
  后 dangling）；应返回静态/线程局部缓冲区、或 H 复制前仍有效的缓冲、或改为
  “调用者提供名称/句柄”的获取方式。若分配了内存，包装层负责释放（H 不 free）。
- 句柄：`int64_t` 与 `uintptr_t` 互转；0 作为失败/空句柄；H 不能解引用。
- 异常：包装层必须捕获所有异常并转换为错误码/哨兵；绝不能让异常逃出
  `extern "C"` 边界（5.8）。C++ 析构/RAII 在包装函数内部正常执行（因为异常和返回
  都在 C++ 帧内完成）；跨函数持有的对象用句柄 + `close` 释放，因为 H 没有 RAII，
  进程退出也不会运行 C++ 析构（`exit_group`）。
- 线程：只用主线程（5.7）；包装层内部如需线程，必须自行用 C++/libc 线程库并确保
  TLS 初始化，不能用 H `spawn` 线程调用。
- 初始化：C++ 库的全局构造函数由 ld.so 在 `_start` 前运行（原型 `cpp_init=1`）；
  依赖 `__libc_start_main` 的初始化（locale/stdio 某些全局）不在 v1 保证内；包装
  内部使用 `std::string` 等已验证可用；若库用 `std::cout`/`printf` 缓冲输出，需自行
  flush，因为进程以原始 `exit_group` 结束。
- 头文件：H 侧的 `extern "C"` 声明与 C++ 库的包装签名需人工保持一致；可把原型的
  `--include` 指向一个描述包装的 C 头文件（当前原生后端不解析其内容，仅作约定与
  未来 ABI 解析入口）。

#### 7.2.2 链接与运行

- H 构建：`--link stdc++ --link ./build/libmy_cpp.so`（或 soname + `LD_LIBRARY_PATH`）。
  映射结果 `DT_NEEDED = [libmy_cpp.so, libstdc++.so.6, libc.so.6, libm.so.6]`（顺序
  取决于用户 `--link` 与默认尾；用户库自身还会带 `libstdc++.so.6/libgcc_s.so.1/
  libc.so.6` 的 `DT_NEEDED`，ld.so 去重并传递加载）。若用户库已声明依赖
  libstdc++，主程序不显式 `--link stdc++` 也能运行，但推荐显式写出以匹配 C++ 后端
  `-lstdc++` 语义并明确依赖。
- **直接调用 libstdc++ 的 C++ API 不在支持范围**（`std::string`/`std::cout`/容器等
  修饰符号）：它们涉及对象构造/隐藏返回指针/异常/ABI 配置，H 类型无法表达。libstdc++
  在方案中只作为用户 C++ 库的运行时依赖被 `ld.so` 加载（以及显式 `--link stdc++`
  的 `DT_NEEDED`），或若其导出纯 C ABI 的标量函数才可能通过符号映射调用。需要
  stdlib 功能时，在 C++ 包装函数**内部**使用。
- 运行时：`LD_LIBRARY_PATH`（或系统安装路径、或 `--link` 带 `/` 的路径）找到用户
  库；原型用 `LD_LIBRARY_PATH=build`。v1 无 `DT_RUNPATH`（阶段二可加 `$ORIGIN`）。
- `libstdc++.so.6` 的 `GLIBCXX_3.4.x` 版本、`libgcc_s.so.1` 的 unwinder 需在运行
  环境存在；异常捕获依赖 `libgcc_s.so.1` 被加载（作为 libstdc++ 的依赖自动加载，
  原型 `ldd` 可见）。C++ 库应在构建时固定 soname 与 ABI，不要跨不同 libstdc++
  ABI 混用（`_GLIBCXX_USE_CXX11_ABI` 等）。

### 7.3 直接调用 C++ 修饰符号（Itanium C++ ABI）

原型 `cpp` 模式验证了机制：`namespace demo { long scale(long); }` 的导出符号是
`_ZN4demo5scaleEl`；生成的 ELF 的 `.dynsym`/`.dynstr` 直接使用这个字符串，PLT/GOT
与 JUMP_SLOT 机制对 C 和 C++ 符号完全一样，`LD_DEBUG=bindings` 显示
`binding file ... to build/libffi_proto_cpp.so: normal symbol '_ZN4demo5scaleEl'`，
调用返回 `7*3=21`。因此“动态 ELF 只能调 C 名字”不是限制；真正的限制是**编译器
需要知道符号名与参数/返回的 C++ 类型**。

**Itanium 修饰名的事实**：

- 名字编码函数名、命名空间、类、参数类型（`i`=int、`l`=long、`d`=double、`b`=bool、
  `PKc`=const char*、`R`=引用等）；**返回类型不在修饰名里**（非模板函数）；
- 重载函数各有不同修饰名；模板实例、内联函数、`static`/匿名命名空间/隐藏 visibility
  符号可能不在 `.dynsym` 中；`c++filt`/`nm -D --demangle` 可查看；
- 类成员函数隐含 `this` 指针参数（成员函数修饰名以类名编码；调用时 `x0` 传 this），
  虚函数调用还依赖 vtable（H 无法构造对象/取 vtable），构造/析构有特殊 ABI（返回
  this、hidden flag、`operator new`、异常清理等），不宜直接调。

**直接调用可用的子集**：导出的自由函数或非虚成员函数，参数/返回仅含
`int/long/int64_t/uint64_t/指针（包括 const char*、引用按指针传递）/double/bool`，
且不抛异常、不按值返回非平凡对象。H 的 `Int` 64 位可传 `long`/指针/句柄；`Float`
→ double；`Bool` 低字节；`String`→`const char*` 副本。返回类型必须由 H 声明 +
ABI 元数据确定（修饰名不提供返回类型）；`int` 返回仍需 `s32` 扩展。

**编译器如何获得符号名（建议）**：

1. **显式符号映射（阶段二，推荐的最小改动）**：在项目配置或 CLI 中声明
   “H 侧名字 → C 符号名”：

   ```toml
   [ffi]
   libs = ["stdc++", "./libmy_cpp.so"]
   includes = ["my_cpp.h"]
   [ffi.symbols]
   demo_scale = "_ZN4demo5scaleEl"
   ```

   对应 `extern "C" fn demo_scale(x: Int) -> Int;`。编译器在注册 import 时使用映射
   后的符号名（PLT 标签用内部编号，不直接把 `$`/特殊字符拼进汇编标签），H 侧签名
   与 ABI 元数据仍按 H 声明处理。代价小、可控、错误显式；用户用
   `nm -D --defined-only lib.so | c++filt` 查符号。也可加 CLI `--ffi-symbol name=sym`。
2. **`extern "C++"` 声明语法（阶段三，语言设计项）**：例如声明里带显式 C++ 参数
   类型拼写（`extern "C++" fn foo(x: int) -> long;`）由编译器按 Itanium 规则 mangle
   并做重载解析。问题：H 的 `Int`/`Float` 与 C++ `int/long/int64_t/double` 的映射
   需要新增类型拼写或约定；C++ 头文件/命名空间/模板/引用/const 重载复杂；收益
   有限（包装层已经解决）。**不推荐在近期做**。
3. **从 DSO `.dynsym` 自动发现/反修饰**：修饰名缺少返回类型，无法判断重载与
   `int`/`long` 宽度，也无法验证 H 参数类型是否匹配；只能作为工具提示
   （`--ffi-list-symbols`），不能安全自动绑定。

**建议**：默认并长期推荐 `extern "C"` 包装；阶段二加入显式符号映射作为对“没有 C
包装的 C++ 库”的逃生口。原型已证明调用本身可行，不需要为 C++ 引入新的重定位或
ABI 机制。

### 7.4 C++ 对象/字符串/异常边界的检查清单

- [ ] `extern "C"` 包装签名只含 `int64_t`/`long`/`double`/`bool`/`const char*`/`void`；
  返回整数优先 64 位。
- [ ] 所有 C++ 异常在包装内捕获；没有 `throw` 逃出；`noexcept` 不代替捕获。
- [ ] 不在签名上传/返 `std::string`、容器、类对象、引用、`unique_ptr` 等；对象用
  句柄 + create/destroy。
- [ ] 返回 `const char*` 的生命周期覆盖到 H 复制完成；不在 `std::string` 临时对象的
  `c_str()` 上返回；需要释放的由包装层释放。
- [ ] 包装内部可以使用 STL/RAII/异常；跨调用状态用句柄显式管理。
- [ ] 不依赖进程退出时运行 C++ 析构/`atexit`；必要时 flush 输出。
- [ ] 不把 H `spawn` 线程与 FFI 混用（主线程限制）。
- [ ] 库以 `-fPIC -shared -Wl,-soname,...` 构建，ABI/libstdc++ 版本匹配；运行时能
  找到库（系统目录/`LD_LIBRARY_PATH`/路径）。

### 7.5 C++ 测试建议（阶段三）

- 在 `tests/` 下用 `g++` 构建一个小 C++ 共享库（`extern "C"` 包装、句柄、`std::string`
  内部使用、全局构造、捕获异常、一个故意逃逸的异常探针），H 测试通过 `--link`
  与 `LD_LIBRARY_PATH` 运行。测试环境已有 g++（C++ 后端必需）；纯原生发行版测试
  可把该测试标记为需要 `g++`/libstdc++，失败时跳过并报告原因。
- 注意 `--backend=auto` 下 ffi_demo 不应再回退 C++；C++ 共享库测试可同时跑
  `--backend=native` 与 auto。
- 把“异常逃逸导致 SIGABRT”的探针作为**负向测试**（期望非零/信号），不要放入
  正常 run 用例期望 0。

---

## 8. 原型实现、命令与实测结果

原型位于 `tests/tools/ffi_proto/`（详见该目录的 `README.md` 与 `results.txt`），
**不修改任何生产文件**。它复用 `src/arm64.*` 的 `a64::Asm` 指令编码与 fixup 解析，
但动态 ELF 的构建完全由原型自己的代码完成。

### 8.1 构建与运行

```sh
cd /home/xiaxia212/hydrogen
tests/tools/ffi_proto/run_proto.sh

# 或手动：
g++ -std=gnu++20 -O2 -Wall -Wextra -Isrc \
    tests/tools/ffi_proto/ffi_demo_dynamic.cpp src/arm64.cpp \
    -o tests/tools/ffi_proto/build/ffi_demo_dynamic

# 用户 C++ 共享库（作为 FFI 目标，不是目标 ELF）
g++ -std=gnu++20 -O2 -fPIC -shared -Wl,-soname,libffi_proto_cpp.so \
    tests/tools/ffi_proto/proto_cpp_lib.cpp \
    -o tests/tools/ffi_proto/build/libffi_proto_cpp.so

# 生成目标 ELF（全部由原型代码生成，未调用 ld/编译器来链接目标）
tests/tools/ffi_proto/build/ffi_demo_dynamic ffi tests/tools/ffi_proto/build/ffi_demo_dynamic.elf
tests/tools/ffi_proto/build/ffi_demo_dynamic cpp tests/tools/ffi_proto/build/ffi_cpp_dynamic.elf
tests/tools/ffi_proto/build/ffi_demo_dynamic throw tests/tools/ffi_proto/build/ffi_throw_probe.elf

# 运行
tests/tools/ffi_proto/build/ffi_demo_dynamic.elf
LD_LIBRARY_PATH=tests/tools/ffi_proto/build tests/tools/ffi_proto/build/ffi_cpp_dynamic.elf

# 查看动态结构（文件没有 section 头）
python3 tests/tools/ffi_proto/inspect_dynamic_elf.py tests/tools/ffi_proto/build/ffi_demo_dynamic.elf
readelf -h -l -d tests/tools/ffi_proto/build/ffi_demo_dynamic.elf
readelf -r --use-dynamic tests/tools/ffi_proto/build/ffi_demo_dynamic.elf
LD_DEBUG=bindings tests/tools/ffi_proto/build/ffi_demo_dynamic.elf 2>&1 | grep 'binding file'
```

注：目标 ELF 只由 `ffi_demo_dynamic` 的 C++ 代码（作为生成器）写出；生成器本身用
g++ 编译，`libffi_proto_cpp.so` 是“被调用的用户库”，系统 ld.so/libc/libm/libstdc++
在运行目标时使用。原型的 `ffi_demo_dynamic.cpp` 里，代码段由 `a64::Asm` 发射，动态
头/程序头/GOT/PLT/动态表由自定义构建器生成。

### 8.2 原型生成器关键代码（节选）

**H String → C 字符串**（原型的固定 scratch 简化版；生产实现用 `h_rt_alloc`）：

```cpp
// h_to_cstr(x0 = H String ptr) -> x0 = NUL-terminated copy
a.bind("h_to_cstr");
a.ldur(X1, X0, -8);           // len at [ptr-8]
a.movAbs(X2, scratch);
a.movz(X3, 0);
a.bind(loop);
a.cmp(X3, X1); a.bcond(GE, done);
a.add(X4, X0, X3); a.ldrb(X5, X4, 0);
a.add(X6, X2, X3); a.strb(X5, X6, 0);
a.addi(X3, X3, 1); a.b(loop);
a.bind(done);
a.add(X4, X2, X1);
a.strb(XZR, X4, 0);           // NUL
a.mov(X0, X2); a.ret();
```

**PLT 桩生成**（生产实现同公式；原型直接在 `code` 末尾追加 4 个原始指令字）：

```cpp
for (size_t i = 0; i < N; ++i) {
    std::string label = "plt_" + imports[i].name;
    as.bind(label);
    uint64_t stubV = codeBase + (uint64_t)as.code.size() * 4;
    uint64_t slotV = gotV + (3 + i) * 8;
    uint64_t pageDelta = (slotV & ~0xFFFULL) - (stubV & ~0xFFFULL);
    int64_t imm = (int64_t)pageDelta >> 12;
    uint32_t immlo = (uint32_t)(imm & 3);
    uint32_t immhi = (uint32_t)(((uint64_t)imm >> 2) & 0x7FFFF);
    as.code.push_back(0x90000000u | (immlo << 29) | (immhi << 5) | 16u); // adrp x16
    uint32_t lo12 = (uint32_t)((slotV & 0xFFF) >> 3);
    as.code.push_back(0xF9400000u | (lo12 << 10) | (16u << 5) | 16u);    // ldr x16,[x16,#lo12]
    as.code.push_back(0xD61F0200u);                                      // br x16
    as.code.push_back(0xD503201Fu);                                      // nop
}
```

**动态段条目**（`ffi` 模式实际生成 15 项）：

```cpp
dyn.push_back({1, neededOff[i]});   // DT_NEEDED（libc.so.6 / libm.so.6）
dyn.push_back({4, hashV});          // DT_HASH
dyn.push_back({5, dynstrV});        // DT_STRTAB
dyn.push_back({6, dynsymV});        // DT_SYMTAB
dyn.push_back({10, dynstr.size()}); // DT_STRSZ
dyn.push_back({11, 24});            // DT_SYMENT
dyn.push_back({3, gotV});           // DT_PLTGOT
dyn.push_back({2, 24 * N});         // DT_PLTRELSZ
dyn.push_back({20, 7});             // DT_PLTREL = DT_RELA
dyn.push_back({23, relaV});         // DT_JMPREL
dyn.push_back({30, 0x8});           // DT_FLAGS = DF_BIND_NOW
dyn.push_back({0x6ffffffb, 0x1});   // DT_FLAGS_1 = DF_1_NOW
dyn.push_back({24, 0});             // DT_BIND_NOW
dyn.push_back({0, 0});              // DT_NULL
```

**重定位项**：`r_offset = GOT slot`、`r_info = ((i+1)<<32) | 1026`、`r_addend = 0`；
**GOT** 前 3 槽保留；**hash** 为 SysV 4 桶；**dynsym** 6 项（null + 5 个
`STB_GLOBAL/STT_FUNC/SHN_UNDEF`）。完整的 `.dynstr/.dynsym/hash/rela/dynamic` 构造、
`h_print_int`、`_start` 及 4 种模式见 `ffi_demo_dynamic.cpp`。

**`atoi`/`abs` 返回后的 ABI 扩展**（原型显式按 `Import::ret` 做；生产由 ABI 表驱动）：

```cpp
em.call("atoi");          // bl plt_atoi
em.extendS32();           // sxtw x0, w0  （0x93407C00 | (wn<<5) | xd）
```

### 8.3 `ffi` 模式实跑结果

`run_proto.sh` 的 `[3/7]`、`[4/7]` 输出（`results.txt`）：

```
generated .../build/ffi_demo_dynamic.elf
  mode          : ffi (tests/run/ffi_demo.hydro equivalent)
  size          : 66827 bytes
  code base     : 0x400190 (file offset 0x190, 756 bytes, incl. 5 PLT stubs)
  data base     : 0x4100e0 (file offset 0x100e0, 1067 bytes)
  DT_NEEDED     : libc.so.6 libm.so.6
  imports       : strlen atoi abs sin cos
  DT_JMPREL     : 5 R_AARCH64_JUMP_SLOT entries, DT_PLTGOT at data+0x178, DT_DYNAMIC at data+0x320 (15 entries), PT_INTERP at data+0x410
== [4/7] run ffi_demo equivalent ==
strlen=8
atoi=83
abs=7 sin=0 cos=1
ffi_demo output matches tests/run/ffi_demo.out
```

`readelf -l`（6 个程序头；`p_align=0x10000`）：

```
  PHDR           0x0000000000000040 0x0000000000400040 ... R      0x8
  INTERP         0x00000000000104f0 0x00000000004104f0 ... R      0x1
      [Requesting program interpreter: /lib/ld-linux-aarch64.so.1]
  LOAD           0x0000000000000000 0x0000000000400000 0x0000000000000484 ... R E  0x10000
  LOAD           0x00000000000100e0 0x00000000004100e0 0x000000000000042b ... RW   0x10000
  DYNAMIC        0x0000000000010400 0x0000000000410400 0x00000000000000f0 ... RW   0x8
  GNU_STACK      0x0000000000000000 0x0000000000000000 0x0000000000000000 ... RW   0x10
```

`readelf -d`：

```
 0x0000000000000001 (NEEDED)   Shared library: [libc.so.6]
 0x0000000000000001 (NEEDED)   Shared library: [libm.so.6]
 0x0000000000000004 (HASH)     0x410358
 0x0000000000000005 (STRTAB)   0x410298
 0x0000000000000006 (SYMTAB)   0x4102c8
 0x000000000000000a (STRSZ)    45 (bytes)
 0x000000000000000b (SYMENT)   24 (bytes)
 0x0000000000000003 (PLTGOT)   0x410258
 0x0000000000000002 (PLTRELSZ) 120 (bytes)
 0x0000000000000014 (PLTREL)   RELA
 0x0000000000000017 (JMPREL)   0x410388
 0x000000000000001e (FLAGS)    BIND_NOW
 0x000000006ffffffb (FLAGS_1)  Flags: NOW
 0x0000000000000018 (BIND_NOW)
 0x0000000000000000 (NULL)     0x0
```

`readelf -r --use-dynamic`（5 条 `R_AARCH64_JUMP_SLOT`；符号索引 1..5）：

```
'PLT' relocation section at offset 0x410388 contains 120 bytes:
  Offset          Info           Type           Sym. Value    Sym. Name + Addend
000000410270  000100000402 R_AARCH64_JUMP_SL 0000000000000000 strlen + 0
000000410278  000200000402 R_AARCH64_JUMP_SL 0000000000000000 atoi + 0
000000410280  000300000402 R_AARCH64_JUMP_SL 0000000000000000 abs + 0
000000410288  000400000402 R_AARCH64_JUMP_SL 0000000000000000 sin + 0
000000410290  000500000402 R_AARCH64_JUMP_SL 0000000000000000 cos + 0
```

`ldd` 与 `LD_DEBUG=bindings`（`ld.so` 实际解析到了 libc/libm；`strlen` 是 IFUNC 也
被正确解析）：

```
	linux-vdso.so.1
	libc.so.6 => /lib/aarch64-linux-gnu/libc.so.6
	libm.so.6 => /lib/aarch64-linux-gnu/libm.so.6
	/lib/ld-linux-aarch64.so.1
      binding file ./build/ffi_demo_dynamic.elf [0] to /lib/aarch64-linux-gnu/libc.so.6 [0]: normal symbol `strlen'
      binding file ... to /lib/aarch64-linux-gnu/libc.so.6 [0]: normal symbol `atoi'
      binding file ... to /lib/aarch64-linux-gnu/libc.so.6 [0]: normal symbol `abs'
      binding file ... to /lib/aarch64-linux-gnu/libm.so.6 [0]: normal symbol `sin'
      binding file ... to /lib/aarch64-linux-gnu/libm.so.6 [0]: normal symbol `cos'
```

`inspect_dynamic_elf.py` 的节选（脚本从程序头/`PT_DYNAMIC` 直接解析，不依赖
section 头）：

```
ELF: type=2 (ET_EXEC) machine=183 (EM_AARCH64) entry=0x400288 phoff=0x40 phnum=6 shnum=0
interp: '/lib/ld-linux-aarch64.so.1'
dynstr: 45 bytes ...; 6 dynsym entries (DT_SYMENT=24); hash: nbucket=4, nchain=6
imports: [1]=strlen, [2]=atoi, [3]=abs, [4]=sin, [5]=cos
  rela.plt[0] offset=0x410270 (GOT+0x18) type=R_AARCH64_JUMP_SLOT sym=strlen addend=0
  ...
OK
```

### 8.4 `cpp` 模式：用户 C++ 共享库

`proto_cpp_lib.cpp`（完整源码见该文件）包含：

- `extern "C" int cpp_add(int, int)`（原型故意用 `int` 返回以演示 ABI 宽度）；
- `extern "C" int cpp_str_len(const char*)`：内部 `std::string`，验证 libstdc++；
- `namespace demo { long scale(long); }`：未包装，原型直接调用修饰符号
  `_ZN4demo5scaleEl`；
- `extern "C" int cpp_throw_caught(int)`：包装内 `throw/catch std::runtime_error`；
- `extern "C" void cpp_throw(int)`：故意让异常逃逸（负向探针）；
- 全局对象 `InitProbe` 的构造函数 + `cpp_static_init_ran()`，验证 ld.so 运行 DSO
  的 `.init_array`。

生成结果（`DT_NEEDED` 4 项、5 个 import、17 项动态表）：

```
  size          : 67019 bytes
  code base     : 0x400190 (file offset 0x190, 852 bytes, incl. 5 PLT stubs)
  data base     : 0x4100e0 (file offset 0x100e0, 1259 bytes)
  DT_NEEDED     : libc.so.6 libm.so.6 libstdc++.so.6 libffi_proto_cpp.so
  imports       : cpp_add cpp_str_len _ZN4demo5scaleEl cpp_throw_caught cpp_static_init_ran
```

运行输出（`LD_LIBRARY_PATH=build`）：

```
cpp_add=42
cpp_add_neg=-17
cpp_str_len=8
cpp_scale=21
cpp_catch=-1
cpp_init=1
```

`LD_DEBUG=bindings` 的绑定（C++ 修饰符号与 `extern "C"` 符号都直接由 ld.so 解析）：

```
binding file .../ffi_cpp_dynamic.elf [0] to build/libffi_proto_cpp.so [0]: normal symbol `cpp_add'
binding file ... to build/libffi_proto_cpp.so [0]: normal symbol `cpp_str_len'
binding file ... to build/libffi_proto_cpp.so [0]: normal symbol `_ZN4demo5scaleEl'
binding file ... to build/libffi_proto_cpp.so [0]: normal symbol `cpp_throw_caught'
binding file ... to build/libffi_proto_cpp.so [0]: normal symbol `cpp_static_init_ran'
```

`ldd` 显示传递依赖：

```
	libc.so.6 => /lib/aarch64-linux-gnu/libc.so.6
	libm.so.6 => /lib/aarch64-linux-gnu/libm.so.6
	libstdc++.so.6 => /lib/aarch64-linux-gnu/libstdc++.so.6
	libffi_proto_cpp.so => build/libffi_proto_cpp.so
	/lib/ld-linux-aarch64.so.1
	libgcc_s.so.1 => /lib/aarch64-linux-gnu/libgcc_s.so.1
```

### 8.5 ABI 宽度反例（`cpp-noext`）与异常探针（`throw`）

`cpp-noext` 去掉 `sxtw`，同一程序输出：

```
cpp_add=42
cpp_add_neg=4294967279      # 0x00000000FFFFFFEF（-17 被零扩展成 2^32-17）
cpp_str_len=8
cpp_scale=21
cpp_catch=4294967295        # 0x00000000FFFFFFFF（-1）
cpp_init=1
```

这就是 5.3 中“原生后端不能假设 C 返回宽度、必须用 ABI 元数据做扩展”的直接证据
（`cpp_add`/`cpp_throw_caught` 返回 `int`；`cpp_scale` 返回 `long` 不需要扩展）。

`throw` 探针调用 `cpp_throw(1)`（异常逃逸出 `extern "C"` 包装，尝试穿越 `_start`）：

```
throw probe exit code: -6 (-6 = SIGABRT)
throw probe stderr:
  terminate called after throwing an instance of 'std::runtime_error'
    what():  boom
```

说明 libgcc_s unwinder 能正常展开 C++ 包装内部帧（`cpp_throw_caught` 捕获成功），
但 H 帧没有 `.eh_frame`，异常无法穿过，最终 terminate/abort。结论：异常必须在
`extern "C"` 包装内捕获（7.2/7.4）。

### 8.6 原型与生产实现的差异

| 项目 | 原型 | 生产建议 |
| --- | --- | --- |
| ELF 布局 | `codeBase=0x400190`，`dataBase=0x4100e0`（为复用 `buildElf` 的 fixup 地址而错位）；数据在 `0x100e0` | `buildDynamicElf` 自己解析 fixup；`dataBase=0x410000`（页对齐），见 3.1 |
| fixup 解析 | 调用 `a64::Asm::buildElf` 得到已修补代码后重排 ELF 头 | 抽 `resolveFixups` 供两者共用 |
| 重定位 | 只验证 `R_AARCH64_JUMP_SLOT`；无 `.rela.dyn` | 按需加 `GLOB_DAT`/`RELATIVE`；阶段二 |
| 动态表位置 | 所有动态结构在 RW 数据段；无 section 头 | 同 v1；后续可拆 RO/RELRO 段、可选 section 头 |
| 字符串转换 | 固定 256B scratch（demo 字符串小）；H 字面量故意无 NUL | `h_rt_alloc(len+1)`；复用 `h_rt_cstr_to_str` 处理返回值 |
| ABI 元数据 | 生成器按模式硬编码 `Import::ret`，显式 `sxtw`；`cpp-noext` 反例 | 编译器内置 ABI 表 + 用户覆盖 + 默认 raw；H 返回类型驱动转换 |
| DSO 列表 | 按模式硬编码：`ffi`=libc/libm；`cpp`=+libstdc++/libffi_proto_cpp.so | `--link` 映射 + 默认 libc/libm；阶段二 soname/符号校验 |
| C++ 符号 | 硬编码 `_ZN4demo5scaleEl` 并用它做 import | 推荐包装；阶段二显式符号映射 |
| 多线程/errno | 只测主线程；`std::string` 正常 | 主线程限制；线程内 FFI 待阶段三 |
| 测试 | `run_proto.sh` + `results.txt` | `run_tests.py` 原生差分移除 ffi_demo 排除 + 新增探针 |

---

## 9. 实施计划、改动清单、风险与决策项

### 9.1 分阶段计划

#### 阶段一（M1，必须）：ffi_demo 原生可运行 + 静态零回归

1. `src/arm64.hpp/.cpp`：
   - 抽出 `resolveFixups(codeBase, dataBase)`（`buildElf` 行为逐字节不变）；
   - 新增 `buildDynamicElf(entryLabel, DynamicElfOptions, loadBase)`：按第 3/4/6.3 节
     生成 6 个程序头、GOT、PLT、`.dynstr/.dynsym/hash/.rela.plt/.dynamic`、interp，
     `N=0` 边界；
   - 新增 `sxtw(int xd, int wn)` 与 32 位 `cmp w0,#0`（或让 `native_codegen` 通过
     小工具发射原始编码）；可选 `adrp/ldr` helper 供测试。
2. `src/native_runtime.cpp/.hpp`（或 `native_rt_str.cpp`）：
   - `emitNativeFfiRuntime(Asm&)` 发射 `h_rt_str_to_cstr`（用 `h_rt_alloc`，~50 行
     asm）；复用已无条件发射的 `h_rt_cstr_to_str`。
3. `src/native_ffi.hpp`（新，header-only，避免改 Makefile）：内置 C ABI 表（5.3）、
   `--link` 映射（6.4）、可选用户 ABI 覆盖。
4. `src/native_codegen.hpp/.cpp`：
   - 构造/选项接收 includes/libs；`generate()` 划分静态/动态路径；
   - `evalCall` 的 extern 分支、`emitExternCall`、参数 String 转换、返回 ABI 转换、
     import 注册、PLT 标签（内部编号/清洗）、`--include` 检查、默认库；
   - 保留 `ensureFunction` 对意外 extern 的内部错误。
5. `src/main.cpp`：`compileToNative`/`NativeCodegen` 透传 includes/libs；错误分类
   （6.7）；如需 `--ffi-abi` 可在本阶段加（约 20 行）。
6. `tests/run_tests.py`（lead 负责）：`NATIVE_UNSUPPORTED_RUN` 移除 `ffi_demo`；新增
   原生差分覆盖；增加静态路径回归检查。
7. 验收：
   - `hydrogen run tests/run/ffi_demo.hydro --backend=native --include string.h --include
     stdlib.h --include math.h` 输出 `strlen=8/atoi=83/abs=7 sin=0 cos=1`、退出 0；
   - `--backend=auto` 也走原生并成功；
   - `python3 tests/run_tests.py` 全量通过（当前 235 项）；
   - 无 extern 的样例产物字节与改动前一致（或至少 `e_phnum==2` 且无
     `PT_INTERP/PT_DYNAMIC`）；
   - 缺 `--include` 的错误与 C++ 后端口径一致。

#### 阶段二（M2）：通用 C 共享库 + 编译期校验

1. `--link`：`DT_SONAME` 读取、标准目录/`LD_LIBRARY_PATH` 搜索、未知库名解析；
   符号存在性校验（读 `.dynsym`）；可选 `DT_RUNPATH`/`--lib-dir`；静态库 `.a` 拒绝。
2. C ABI 元数据：`[ffi] abi` 覆盖 + 可选 `--ffi-abi`；可选 `cc -E` 头文件解析
   （仅显式开启，失败回退内置表）；`--include` 简单用户头解析评估。
3. 重定位扩展：按需 `R_AARCH64_GLOB_DAT`（C 全局数据符号/函数地址取址）、
   `R_AARCH64_RELATIVE`（若引入数据指针），`.rela.dyn` 与 `DT_RELA` 系列。
4. 更多 ABI 转换：H 声明与 C 返回不兼容时的转换（如 int→double）或明确诊断；
   参数类型校验（若解析头文件）。
5. 测试：自建 C 共享库（可用 `gcc -shared` 在测试中构建或预置），覆盖：
   `int` 负数/`long` 64 位/`double`/`bool`/`char*` 返回、NULL 返回、String 非 NUL
   源字符串、空串、`Unit`；`GLOB_DAT` 数据访问；缺符号编译期错误；缺库/错误路径。
6. 验收：通用 C `.so` 通过 `extern "C"` 可调用且 ABI 宽度正确；错误在编译期尽量
   可诊断；已有全部测试通过。

#### 阶段三（M3）：C++ 共享库完善

1. `--link stdc++` 测试与 `libstdc++/libgcc_s` 传递依赖验证；用户 C++ 库构建/运行
   测试（`-fPIC -shared -Wl,-soname`、`LD_LIBRARY_PATH` 或阶段二 rpath）。
2. 显式 C++ 符号映射：`[ffi] symbols` / `--ffi-symbol`（H 名 → 修饰符号），PLT 标签
   内部编号；文档说明仅支持标量/指针子集、无返回类型信息、无异常跨越。
3. 句柄/字符串边界测试；异常包装捕获测试；逃逸异常负向探针（SIGABRT）；用户 DSO
   全局构造测试；`std::string` 内部使用测试（原型已覆盖，生产化）。
4. 评估/可选：libc 初始化（`__libc_start_main` + `exit`）、`atexit`/stdio flush、
   `DT_RUNPATH`、libstdc++ 直接 C ABI 符号、C++ 回调。
5. 线程与 FFI：至少明确禁止/文档化 `spawn` 内 FFI；可选把原生线程改为
   `pthread_create` 或为 clone 子线程建立 TLS（工作量大，需单独设计）。
6. 验收：C++ 包装库与直接修饰符号调用通过；异常边界有正向/负向测试；静态路径与
   ffi_demo 不回退。

#### 阶段四（可选/后续）

PIE/ASLR（ET_DYN + `RELATIVE`）、lazy binding、GNU hash、`dlopen/dlsym`、H 导出函数/
回调、TLSDESC/TLS、`cc -E` 头文件 ABI、rpath/版本脚本、`printf` 等可变参数包装约定、
x86-64 原生后端复用同一动态 ELF 设计（`src/x64.*` 目前只有静态 ELF 生成器，需要
对应 x86-64 重定位/PLT 设计，另立任务）。

### 9.2 改动清单与代码量预估（阶段一为主）

| 文件 | 改动 | 预估行数 | 风险/备注 |
| --- | --- | --- | --- |
| `src/arm64.hpp/.cpp` | 抽 `resolveFixups`；`buildDynamicElf`（布局、程序头、GOT/PLT、dynstr/dynsym/hash/rela/dynamic、interp、`N=0`）；`sxtw`/32 位比较辅助 | 350–500 | 中高：新 ELF 布局/偏移；原型已把风险降到低；重构必须保持 `buildElf` 字节不变 |
| `src/native_codegen.hpp/.cpp` | 选项/状态；`generate()` 静态/动态分支；`emitCall` extern 路径；String 转换与返回转换；import 注册；`--include` 检查；默认库调用 | 250–350 | 中：复用 `emitArgSetup` 时注意参数求值顺序/栈对齐/clobber；不要碰普通调用与静态数据布局 |
| `src/native_runtime.cpp/.hpp` | `emitNativeFfiRuntime` + `h_rt_str_to_cstr`（save/restore、`h_rt_alloc`、NUL） | 50–80 | 低：模式同现有 helper；只在 FFI 路径发射 |
| `src/native_ffi.hpp`（新） | 内置 ABI 表；`--link`→SONAME 映射；默认库/去重；可选用户覆盖解析 | 150–250 | 低：纯数据/字符串；表项与 glibc 原型需核对（AArch64 LP64） |
| `src/main.cpp` | `compileToNative` 透传 includes/libs；错误分类；可选 `--ffi-abi` | 20–50 | 低：与 lead 当前改动并行，注意合并 |
| `src/manifest.*`（可选） | `[ffi] abi`/`symbols` 解析 | 30–60 | 低；阶段一可先不做覆盖 |
| `tests/run_tests.py` | 移除 `ffi_demo` 排除；FFI 原生差分/静态回归/缺 include 负向测试；C/C++ 共享库测试（需 g++） | 60–150 | 中：测试环境需要 g++/libstdc++；纯原生发行版无 FFI 库测试时跳过并说明 |
| `tests/native/` 或 `tests/run/` 新用例 | C/C++ 探针所需的 `.hydro`、C/C++ 测试库源码、期望输出 | 100–250 | 中：`tests/run/*.hydro` 会被 C++ 后端也跑；C++ 库/ABI 探针建议放 `tests/native` 自定义 runner，避免破坏 C++ 参考后端 |
| `docs/`（lead） | SPEC/COMPILER/ROADMAP/CHANGELOG 更新 FFI 支持状态与限制 | — | 文档同步 |

合计阶段一约 **650–950 行**生产/测试代码（不含文档）；阶段二约 +400–600；阶段三约
+250–400。若把 ABI 表/映射拆到新 `.cpp`，需在 `Makefile` 的 `SRCS` 增加一项（lead
决定；header-only 可避免）。

### 9.3 测试清单（建议）

1. **既有全量**：`python3 tests/run_tests.py`（当前 235 项）全过；`make test`。
2. **静态路径回归**：
   - 无 extern 样例（如 `tests/run/basic.hydro`）改动前后 native 产物 `cmp` 相同，
     或解析确认无 `PT_INTERP/PT_DYNAMIC`、`e_phnum==2`；
   - `--backend=auto` 静态程序仍走原生；
   - `--emit-cpp`/C++ 后端测试不受影响。
3. **ffi_demo 原生差分**：`--backend=native` 与 `--backend=auto` 均输出
   `strlen=8\natoi=83\nabs=7 sin=0 cos=1\n`、退出 0；flags 从 `.flags` 读取（3 个
   `--include`）。
4. **错误/边界**：
   - 缺 `--include` 的原生报错与 C++ 后端口径一致；
   - 不存在的库/符号：阶段一由 ld.so 报 127（可选负向测试断言非零）；阶段二编译期
     错误；
   - `--link` 非法值/静态库；>8 参数回退/报错；`auto` 回退仍可用。
5. **ABI 语义**：用自建 C 共享库（测试时 `cc -shared -fPIC`）或内置表函数覆盖：
   - `int` 返回负数（需 `s32`，`[ffi] abi` 或内置表）；`long` 返回 >2^31（`s64`）；
   - `double` 参数/返回；`bool` 返回 0/1 与任意非零；`Unit`（void）；
   - `String` 实参：非 NUL 的运行时字符串（concat/slice 产物）传给 `strlen` 等于原长；
     空串；C 返回 `const char*`（含 NULL）→ H String；嵌入 NUL 的截断行为记录在案；
   - 句柄往返（`int64_t` ↔ 指针）与 NULL 句柄。
6. **C++ 共享库**：
   - `extern "C"` 包装的 `std::string` 内部使用、句柄 create/status/destroy、全局构造；
   - 直接修饰符号（`[ffi] symbols`）调用自由函数；`long` 返回；
   - 包装内捕获异常返回错误码；逃逸异常负向探针（SIGABRT/非零）；
   - `--link stdc++` 映射与传递依赖（`ldd`/运行）；无 `--link stdc++` 时用户库自带
     `DT_NEEDED` 也能运行（可选）。
7. **手动/证据**：`readelf -l/-d/-r --use-dynamic`、`ldd`、`LD_DEBUG=bindings`、
   `inspect_dynamic_elf.py`；原型脚本 `run_proto.sh` 保持在树内作为快速回归。
8. **性能/大小**（可选）：动态 ELF 额外约 64 KB 对齐填充 + 动态表（~1–2 KB）；对
   启动时间影响可忽略；benchmark 不应回退。

### 9.4 风险与缓解

| # | 风险 | 影响 | 缓解 | 阶段 |
| --- | --- | --- | --- | --- |
| 1 | **C 返回宽度/符号性元数据缺失或默认错误** | 负 `int` 变 43 亿 / 64 位值被截断；静默错误最危险 | 内置表覆盖常用 libc/libm；`[ffi] abi` 覆盖；包装约定返回 64 位；阶段二头文件解析/校验；原型 `cpp-noext` 反例与 ABI 测试 | 一/二 |
| 2 | `--include` 不解析，H 声明与 C 原型可能不一致 | 运行时错误/未定义行为 | 文档 + 表校验返回类别；阶段二可选解析/预处理器；包装层规范 | 一/二 |
| 3 | 没有 `__libc_start_main`，部分 libc/C++ 初始化缺失 | stdio 缓冲、locale、atexit、静态析构、pthread 等异常 | v1 只承诺纯函数与包装库；文档列明；包装层 flush/清理；阶段三评估 `__libc_start_main`/`exit` | 一/三 |
| 4 | **H `spawn` 线程没有 glibc TLS**，线程内调用 libc/C++ 不安全 | 崩溃/数据竞争 | v1 明确“FFI 仅主线程”；测试不混用；阶段三评估 pthread/TLS | 一/三 |
| 5 | C++ 异常/对象 ABI/生命周期跨界 | terminate/UB/泄漏 | 包装层捕获、C 视图、句柄、int64_t 返回、生命周期约定；原型正/负向验证；代码审查清单 | 一/三 |
| 6 | 用户共享库查找/版本/soname | 运行 127 或加载错库 | `--link` 精确 soname/路径 + `LD_LIBRARY_PATH`；阶段二 soname 扫描/rpath；文档 | 一/二 |
| 7 | `--link` 未知名称映射启发式猜错 | 运行错误 | 已知表 + 显式 `.so`/路径 + 阶段二 soname 扫描；错误可诊断 | 一/二 |
| 8 | 重构 `buildElf` 破坏静态路径 | 235 项测试回归 | 仅抽 fixup 循环、保持逻辑/异常文本；字节比对；全量测试 | 一 |
| 9 | String 转换分配/不回收/嵌入 NUL/所有权 | 内存增长、截断、C 侧误 free/悬垂 | bump allocator 不 free（短进程可接受）；文档明确所有权；`h_rt_cstr_to_str` 复制；NULL→空串；`const char*` 返回生命周期规则 | 一 |
| 10 | 原型式用途/数据段错位或 64K 对齐问题 | 加载失败/页面冲突 | 生产布局数据段页对齐（3.1）；`p_align=0x10000` 已在 16K 页内核验证；4K/64K 内核兼容 | 一 |
| 11 | ET_EXEC 无 ASLR | 安全加固不足 | v1 与静态后端一致；阶段四 PIE/RELATIVE，届时改数据寻址 | 四 |
| 12 | 测试环境缺 g++/libstdc++/用户库路径 | CI 失败 | 已有 C++ 后端依赖 g++；纯原生库测试可跳过并说明；把共享库构建脚本化 | 一/二/三 |
| 13 | 并发修改（lead 同时改 main/native_codegen/threads） | 合并冲突/回归 | 只在我们负责的文件内实现时先沟通；接口用 options 结构；频繁跑全量测试 | 一 |
| 14 | 符号名/标签碰撞、`$` 等特殊字符 | 汇编标签错误/符号错绑 | import 注册按 C 符号名去重；PLT 标签用内部编号，不直接拼符号；阶段二映射校验 | 一/二 |
| 15 | 用户 C 库 `int` 返回未登记（默认 raw） | 负值错误 | 文档强调包装返回 64 位 / `[ffi] abi`；阶段二头文件解析；可以在编译期对未登记 Int 返回发一次 warning（可选） | 一/二 |
| 16 | libc IFUNC/弱符号/版本差异 | 绑定错误 | eager 由 ld.so 处理（原型 `strlen` IFUNC、`sin/cos` 弱符号已验证）；不做自定义解析；阶段二 DSO 校验 | 一 |

### 9.5 需要 lead 决定的开放问题（建议默认值）

1. **未登记 `-> Int` 的默认**：raw 64 位（推荐，适配包装层 `int64_t`）还是 s32 符号
   扩展（适配直接调 C `int` 函数）？本设计取 raw + 内置表/覆盖；若选 s32 需同步
   调整 7.2 包装约定。
2. **是否在阶段一加入 `[ffi] abi`/`--ffi-abi` 用户覆盖**：建议加入（20–30 行），可让
   通用 C 库立刻规避默认风险；否则阶段一仅内置表，其他返回 `int` 的自定义 C 库需等
   阶段二。
3. **`--include` 语义**：v1 仅要求非空、不解析内容（推荐，匹配原型/内置表）；阶段二
   是否允许 `cc -E`（需外部工具）或只做内置表 + 覆盖。
4. **C++ 直接符号映射的语法/配置**：阶段二用 `[ffi] symbols` + `--ffi-symbol`
   （推荐）还是推迟到 `extern "C++"` 语法。
5. **libc 初始化/退出**：v1 保持 `_start` + `exit_group`（推荐；纯函数/包装库足够）
   还是阶段三直接上 `__libc_start_main` + `exit`（stdio/atexit/析构完整但改动大）。
6. **线程 + FFI 策略**：v1 文档限制主线程（推荐）；还是阶段三把原生线程改为
   `pthread_create`（需要与现有 clone/futex 运行时协调）。
7. **测试环境**：新增 C/C++ 共享库测试需要系统 `g++`/`libstdc++`（项目构建本身已
   需要 g++，但原生测试此前不依赖）；是否接受在 `run_tests.py` 中标记/跳过。
8. **`--link` 未知名称**：阶段一接受启发式 `lib<name>.so.6`（推荐同时支持显式
   `.so`/路径），还是直接要求已知表/.so/路径并由阶段二 soname 扫描兜底。
9. **`--link stdc++` 是否自动**：当检测到 C++ 库（`DT_NEEDED` 含 libstdc++）时是否
   自动加入主程序 `DT_NEEDED`；建议不自动（传递依赖已足够），仅尊重显式 `--link`。

### 9.6 静态路径验收清单（合并前逐项确认）

- [ ] `NativeCodegen::generate` 中仅当 `ffiMode_`（存在 extern）才调用
      `buildDynamicElf`；否则原样 `buildElf("_start")`。
- [ ] 静态程序不发射 `h_rt_str_to_cstr`、GOT、PLT、动态数据，`asm_.data` 布局不变。
- [ ] `buildElf` 的 fixup 重构只做提取，不改变任何分支/范围检查/错误文本/段布局。
- [ ] `emitArgSetup`/`loadCallRegs` 的普通调用/闭包调用路径默认参数保持原行为。
- [ ] `emitNativeRuntime`/`emitNativeStart` 未插入 FFI 专属指令。
- [ ] `python3 tests/run_tests.py` 全量通过（235 项，或 lead 更新后的总数）。
- [ ] `--backend=auto` 的静态/线程等回退行为不变；`--emit-cpp` 不变。
- [ ] 无 extern 样例 native 二进制与改动前逐字节一致（至少抽样 `basic.hydro`）。
- [ ] 缺 `--include` 的报错与 C++ 后端口径一致。
- [ ] 与 lead 并行修改的 `main.cpp`/`native_codegen.*`/线程运行时代码合并后重新
      全量验证（尤其 testMode）。

---

## 10. 附录

### 10.1 常量速查

**ELF 头字段偏移**：`e_ident=0`、`e_type=16`、`e_machine=18`、`e_version=20`、
`e_entry=24`、`e_phoff=32`、`e_shoff=40`、`e_flags=48`、`e_ehsize=52`、
`e_phentsize=54`、`e_phnum=56`、`e_shentsize=58`、`e_shnum=60`、`e_shstrndx=62`。
**程序头**（56 字节）：`p_type=0`、`p_flags=4`、`p_offset=8`、`p_vaddr=16`、
`p_paddr=24`、`p_filesz=32`、`p_memsz=40`、`p_align=48`。
**`Elf64_Dyn`**：`d_tag=0`、`d_un=8`（16 字节）。**`Elf64_Sym`**：`st_name=0`、
`st_info=4`、`st_other=5`、`st_shndx=6`、`st_value=8`、`st_size=16`（24 字节）。
**`Elf64_Rela`**：`r_offset=0`、`r_info=8`、`r_addend=16`（24 字节）。

**程序头类型**：`PT_LOAD=1`、`PT_DYNAMIC=2`、`PT_INTERP=3`、`PT_PHDR=6`、
`PT_GNU_STACK=0x6474e551`。**flags**：`PF_X=1`、`PF_W=2`、`PF_R=4`。
**ELF 类型/机器**：`ET_EXEC=2`、`ET_DYN=3`、`EM_AARCH64=183`。

**动态标签**：`DT_NULL=0`、`DT_NEEDED=1`、`DT_PLTRELSZ=2`、`DT_PLTGOT=3`、
`DT_HASH=4`、`DT_STRTAB=5`、`DT_SYMTAB=6`、`DT_RELA=7`、`DT_RELASZ=8`、
`DT_RELAENT=9`、`DT_STRSZ=10`、`DT_SYMENT=11`、`DT_INIT=12`、`DT_FINI=13`、
`DT_SONAME=14`、`DT_RPATH=15`、`DT_REL=17`、`DT_RELSZ=18`、`DT_RELENT=19`、
`DT_PLTREL=20`、`DT_DEBUG=21`、`DT_TEXTREL=22`、`DT_JMPREL=23`、`DT_BIND_NOW=24`、
`DT_INIT_ARRAY=25`、`DT_FINI_ARRAY=26`、`DT_INIT_ARRAYSZ=27`、`DT_FINI_ARRAYSZ=28`、
`DT_RUNPATH=29`、`DT_FLAGS=30`、`DT_PREINIT_ARRAY=32`、`DT_PREINIT_ARRAYSZ=33`、
`DT_GNU_HASH=0x6ffffef5`、`DT_FLAGS_1=0x6ffffffb`、`DT_VERNEED=0x6ffffffe`、
`DT_VERNEEDNUM=0x6fffffff`。
**`DT_FLAGS` 位**：`DF_BIND_NOW=0x8`（另有 `DF_ORIGIN=1`、`DF_SYMBOLIC=2`、
`DF_TEXTREL=4`）。**`DT_FLAGS_1` 位**：`DF_1_NOW=1`、`DF_1_NODELETE=8`、`DF_1_PIE=0x08000000`。
**`DT_PLTREL` 值**：`DT_RELA=7`。

**AArch64 重定位**：`R_AARCH64_ABS64=257`、`R_AARCH64_COPY=1024`、
`R_AARCH64_GLOB_DAT=1025`、`R_AARCH64_JUMP_SLOT=1026`、`R_AARCH64_RELATIVE=1027`、
`R_AARCH64_TLS_DTPMOD64=1028`、`R_AARCH64_TLS_DTPREL64=1029`、
`R_AARCH64_TLS_TPREL64=1030`、`R_AARCH64_TLSDESC=1031`、`R_AARCH64_IRELATIVE=1032`。
`r_info = (sym_index << 32) | type`。
**符号绑定/类型**：`STB_GLOBAL=1`、`STB_WEAK=2`；`STT_OBJECT=1`、`STT_FUNC=2`、
`STT_GNU_IFUNC=10`；`SHN_UNDEF=0`、`SHN_ABS=0xfff1`。`st_info=(bind<<4)|type`。

**常用 AArch64 指令编码（本设计涉及的原始字）**：
- `sxtw xd, wn`：`0x93407C00 | (wn<<5) | xd`；
- `mov wd, wm`（`orr wd,wzr,wm`，零扩展）：`0x2A0003E0 | (wm<<16) | wd`；
- `subs wzr, w0, #0`（`cmp w0,#0`）：`0x7100001F`；
- `adrp x16, page`：`0x90000000 | (immlo<<29) | (immhi<<5) | 16`；
- `ldr x16, [x16, #lo12]`：`0xF9400000 | ((lo12>>3)<<10) | (16<<5) | 16`；
- `br x16`：`0xD61F0200`；`nop`：`0xD503201F`；`brk #0`：`0xD4200000`。

### 10.2 原型文件与结果位置

```
tests/tools/ffi_proto/
├── README.md                 原型说明、命令、结果摘要、与生产实现的差异
├── ffi_demo_dynamic.cpp      动态 ELF 生成器（ffi/cpp/cpp-noext/throw 四模式）
├── proto_cpp_lib.cpp         用户 C++ 共享库（extern "C" 包装 + 修饰符号 + 异常/构造探针）
├── run_proto.sh              构建并运行全部步骤（结果输出到 results.txt）
├── inspect_dynamic_elf.py    无 section 头解析器（程序头/PT_DYNAMIC/dynsym/rela/hash）
├── results.txt               run_proto.sh 的完整实跑输出
└── build/                    生成产物（可由 run_proto.sh 重建）
```

`results.txt` 包含 7 步：生成器构建、C++ 库构建、ffi ELF 生成、ffi 运行、cpp ELF
生成与运行、`cpp-noext` 负向对照、异常探针。关键输出已粘贴在 8.3–8.5 节。

### 10.3 `proto_cpp_lib.cpp` 完整源码

```cpp
// Minimal C++ shared library used by the FFI prototype.
// Built with:
//   g++ -std=gnu++20 -O2 -fPIC -shared -Wl,-soname,libffi_proto_cpp.so \
//       proto_cpp_lib.cpp -o build/libffi_proto_cpp.so
#include <stdexcept>
#include <string>

namespace demo {
long scale(long x) { return x * 3; }
}  // namespace demo

// Global constructor: ld.so runs the DT_INIT_ARRAY of shared libraries before
// it jumps to the executable's entry point, even though H never goes through
// __libc_start_main.  The prototype calls cpp_static_init_ran() to prove it.
static int g_ctor_ran = 0;
struct InitProbe {
    InitProbe() { g_ctor_ran = 1; }
};
static InitProbe g_init_probe;
extern "C" int cpp_static_init_ran() { return g_ctor_ran; }

extern "C" int cpp_add(int a, int b) { return a + b; }

// Uses libstdc++ / std::string internally; the caller only sees a C ABI.
extern "C" int cpp_str_len(const char* s) {
    std::string tmp(s);
    return static_cast<int>(tmp.size());
}

// Exceptions must not cross the H frame (H code has no .eh_frame unwind
// tables).  The wrapper catches everything and reports failure as a value.
extern "C" int cpp_throw_caught(int x) {
    try {
        if (x < 0) throw std::runtime_error("negative");
        return x * 2;
    } catch (const std::exception&) {
        return -1;
    }
}

// Deliberately lets an exception escape: only used by the "throw" probe to
// demonstrate what happens when an exception tries to unwind through a frame
// with no unwind information (std::terminate).
extern "C" void cpp_throw(int x) {
    if (x) throw std::runtime_error("boom");
}
```

说明：生产建议让包装的整数返回用 `int64_t`/`long`（7.2）；本原型故意保留
`cpp_add`/`cpp_throw_caught` 的 `int` 返回，以用 `cpp-noext` 反例展示 C ABI 返回宽度
问题，并在生成器的 import 表中将它们登记为 `s32`。

### 10.4 复现环境与验证命令

- 主机：`Linux raspberrypi 6.18.65+rpt-rpi-2712 aarch64`；glibc 2.41；
  `g++ (Debian 14.2.0-19) 14.2.0`；GNU ld 2.44；`/lib/ld-linux-aarch64.so.1`
  → `/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1`；`libstdc++.so.6`、`libgcc_s.so.1`
  在 `/lib/aarch64-linux-gnu/`。
- 一条命令复现：`tests/tools/ffi_proto/run_proto.sh`（退出码 0 即全部通过，除
  `throw` 探针按预期 SIGABRT 外没有失败步骤）。
- 关键检查命令：
  `file`、`readelf -h/-l/-d`、`readelf -r --use-dynamic`、`ldd`、
  `LD_DEBUG=bindings`、`python3 tests/tools/ffi_proto/inspect_dynamic_elf.py <elf>`、
  `nm -D --defined-only build/libffi_proto_cpp.so | c++filt`。

### 10.5 术语

- **DSO**：动态共享对象（`.so`）。
- **PLT/GOT**：过程链接表/全局偏移表；本设计用 16 字节 PLT 桩跳 GOT 槽。
- **eager binding**：加载时解析所有导入符号（本设计用 `DF_BIND_NOW`/`DF_1_NOW`）；
  lazy binding 则在首次调用时经 resolver 解析。
- **JUMP_SLOT/GLOB_DAT/RELATIVE/COPY/IRELATIVE**：AArch64 ELF 重定位类型（3.6）。
- **Itanium C++ ABI**：Linux 上 g++ 使用的 C++ ABI 与名字修饰规则（`_Z...`）。
- **IFUNC**：GNU 间接函数（`STT_GNU_IFUNC`），如 glibc 的 `strlen`，由加载器在
  重定位时选择实现。
- **H String**：原生后端的字符串表示（`[ptr-8]=len`，字节无 NUL 保证）。
- **C ABI 元数据**：本设计中描述 extern 符号的 C 侧返回宽度/符号性/DSO 来源的信息
  （内置表/用户覆盖/未来头文件解析）。

## 11. 阶段二实现记录（头文件 ABI 推断 + DSO 校验/RUNPATH）

本节记录 0.4.0 之后阶段二的实际落地，与第 5–9 节的原计划有出入之处以本节为准。
实现集中在 `src/native_ffi.hpp/.cpp`（解析器、签名校验、ELF 读取、库解析）、
`src/native_codegen.cpp`（优先级、校验触发、链接计划接入）、`src/arm64.*`
（`DT_RUNPATH`）、`src/manifest.*` / `src/main.cpp`（`[ffi.abi]` 与搜索路径）。

### 11.1 头文件解析

- `--include <header>` / `[ffi] includes` 现在会被真实读取解析（不再只是非空校验）。
- 搜索顺序：嵌套引号 `#include "..."` 时先查当前头文件目录；然后项目根目录/入口
  目录（`[ffi] includes` 所在项目）、`--include` 指定路径的 cwd 相对路径、源文件所在
  目录、`/usr/local/include`、`/usr/include`。`<...>` 与 `"..."` 装饰会被剥掉，
  绝对路径直接使用。
- 解析器是一个**轻量、非完整 C 预处理器**的启发式扫描器：
  - 去除 `//`、`/* ... */` 注释（保护字符串/字符字面量）、处理反斜杠续行；
  - 丢弃 `#...` 预处理行，但会跟随引号 `#include "local.h"`（深度上限 8、去重；
    尖括号系统头不跟随，避免展开宏密集的 glibc 头）；
  - 识别 `extern "C" { ... }` 透明块（以及 `extern "C"` 单声明前缀）；
  - 忽略 `__attribute__((...))` / `__declspec(...)` / `__asm__(...)` / `__THROW` /
    `__nonnull` / `__wur` / `__restrict` 等属性与宏噪声；
  - 支持多行原型、`const`/`volatile` 限定、指针、`void f(void)` 与 `f()` 零参、
    简单 `...` 可变参数、函数体定义（只取签名并跳过 `{...}`）；
  - 类型：`void`、`char`/`signed char`/`unsigned char`、`short`、`int`、
    `long`、`long long`（含 `signed`/`unsigned` 组合）、`size_t`、`ssize_t`、
    `ptrdiff_t`、`intptr_t`/`uintptr_t`、`int8_t`…`uint64_t`、`bool`/`_Bool`、
    `float`、`double`、`time_t`、`pid_t`、`off_t`、`mode_t`、`uid_t`/`gid_t`、
    `wchar_t`、`char *`/`const char *`、`void *`、其他标量指针；
  - **安全跳过**：typedef、结构体/类/命名空间/模板、按值传递的未知 typedef、
    函数指针参数/返回（`int (*cb)(int)`）、C++ 引用 `&`/`&&`、`long double`、
    `__int128`、宏生成的原型（如 glibc `math.h` 的 `__MATHCALL`，展开前文本不可读）
    以及无法平衡的畸形声明都会被跳过，不影响其余原型；每个函数名只保留首次出现。
- 缺失/不可读头文件保持旧行为：静默跳过（`--include` 仍只是“FFI 模式必须至少
  有一个头文件”的约束，不会因为拼错头文件名而硬失败）。此时该符号回退到内置表/覆盖/
  默认 raw，既有 `ffi_demo` 与只传库名不传文件等用法不受影响。
- 系统头（`string.h`/`stdlib.h`/`unistd.h`/`time.h` 等）可直接解析出 `strlen`
  (`size_t`)、`atoi`/`abs` (`int`)、`getenv` (`char *`)、`read`/`write` (`ssize_t`)
  等；`math.h` 的 `sin/cos` 是宏生成，解析不到时仍由内置表给出 `f64`。

### 11.2 ABI 推断优先级与映射

优先级（从高到低）：

1. 显式 `--ffi-abi name=kind`（CLI，覆盖一切）；
2. `hydrogen.toml` 的 `[ffi.abi]` 表（`name = "s32"` 等，CLI 会再覆盖它）；
3. 头文件中找到且**可映射**的同名原型；
4. 内置 libc/libm 表（`docs` 5.3 的 `strlen`/`atoi`/`abs`/`sin`/…）；
5. H 声明类别的默认：`Int`→raw 64 位、`Float`→`f64`、`Bool`→`bool` 归一化、
   `String`→`cstr`、`Unit`→`void`。

头文件原型 → ABI 返回类别映射：

| C 原型类型 | 类别 | 说明 |
| --- | --- | --- |
| `int`/`signed`/`int32_t`/`pid_t`/`wchar_t` | `s32` | 返回时 `sxtw` |
| `unsigned int`/`uint32_t`/`mode_t`/`uid_t`/`gid_t` | `u32` | 返回时零扩展 |
| `long`/`long long`/`ssize_t`/`int64_t`/`ptrdiff_t`/`time_t`/`off_t` | `s64` | 64 位原样 |
| `unsigned long`/`unsigned long long`/`size_t`/`uint64_t`/`uintptr_t` | `u64` | 64 位原样 |
| `double` | `f64` | `d0` |
| `char *` / `const char *`（含 `const` 修饰） | `cstr` | 参数复制加 NUL，返回 NULL→空串 |
| `bool`/`_Bool` | `bool` | 归一化 |
| `void` | `void` | H `Unit` |
| `void *` / 其他指针（含结构体指针、未知 typedef 指针） | `s64` | 指针/handle 约定，64 位原样 |
| `float`、`char`/`short` 及其 signed/unsigned 小整数返回 | 不推断 | 见下 |

- **C `float` 明确不支持**：H 的 `Float` 是 IEEE double。若头文件原型含 `float`
  参数/返回且 H 声明对应参数/返回为 `Float`（或其他不兼容类型），编译期报错并在
  诊断中说明“C 'float' is not supported: Hydrogen Float is an IEEE double; declare the
  C function with 'double' or wrap it”。
- `char`/`short`/`int8_t`/`int16_t` 等小整数**返回**没有安全的 ABI 扩展
  （`sxtw` 只保证 32 位），`inferAbiFromCProto` 返回“无映射”，于是回退到内置表 /
  `--ffi-abi` / 默认 raw；它们在**参数**位置仍与 H `Int` 兼容（H 传完整 64 位值，
  C 读低 8/16/32 位）。需要正确读取负的短整数返回时请用包装层返回 `int64_t`/`long`
  或 `--ffi-abi name=s32`（仅当 C 侧实际用 32 位且高位行为可接受时）。
- 头文件可映射的原型会覆盖内置表（例如头文件声明 `long abs(long)` 时推断 `s64`，
  不再使用内置 `abs -> s32`）。
- 头文件/显式覆盖推导出的 ABI 仍要与 H 声明的返回类别通过下面的兼容表检查；若与
  H 返回类型冲突则报错（含 `--ffi-abi` 与 H 类型冲突的旧诊断）。

### 11.3 原型校验（编译期）

对每个 `extern "C" fn name(...) -> ...;` 声明，若头文件解析出同名原型，则校验：

| H 类型 | 兼容的 C 类型 |
| --- | --- |
| `Int` | 所有整数类型（`int`/`unsigned`/`long`/`long long`/`size_t`/`ssize_t`/`intN_t`/`uintN_t`/`char`/`short`/`bool` 除外）与**非 `char*` 指针**（`void*`、结构体指针等，handle 约定） |
| `Float` | 仅 `double`（C `float` 明确报不支持） |
| `Bool` | 仅 `bool`/`_Bool` |
| `String` | 仅 `char *` / `const char *`（含 `char[]` 参数退化） |
| `Unit`（返回） | 仅 `void`（H 无 `Unit` 参数，sema 已拒绝） |

- 参数个数必须一致；可变参数原型（`int f(const char*, ...)`）要求 H 参数个数
  **不少于**命名参数个数，只校验命名前缀，额外参数不校验类型（H 的 `Int`/`Float`
  寄存器表示与 C 默认提升大体一致，但不提供格式串/额外参数的特殊支持）。
- 不兼容时抛 `CompileError`（不是 `NativeUnsupported`，`--backend=auto` 也不会
  静默回退），诊断包含：
  - H 源文件位置（`file:line:col` + 源码行）；
  - 出错的参数序号或返回类型；
  - 头文件原型的规范化签名，例如 `int sc_add(int, int)`；
  - 头文件路径与行号；C `float` 的附加说明。
- 未知/被跳过的原型（宏生成、函数指针参数、复杂 typedef 等）不参与校验，也不会
  被推断 ABI，保持旧的 fallback 行为。
- **枚举**：解析器不展开 `enum X` 的定义，按“未知按值类型”跳过（不推断、不校验）；
  H 仍可用 `Int` 声明并依赖默认 raw/内置表/覆盖调用返回正值的枚举函数，需要精确
  宽度/负值时用 `--ffi-abi` 或包装层。**指针**（`void*`、结构体指针、未知 typedef
  指针）与 H `Int` 互操作（handle 约定，见上表），`char*`/`const char*` 只对应
  `String`。

### 11.4 `--link` / `[ffi] libs` DSO 解析与符号校验

- 已知名字映射不变：`c`→`libc.so.6`、`m`→`libm.so.6`、`stdc++`→`libstdc++.so.6`、
  `gcc_s`→`libgcc_s.so.1`、`pthread`/`dl`/`rt`→`libc.so.6`；`-l` 前缀同样支持。
- 用户库定位：
  - 带 `/` 的路径（绝对或 cwd/项目相对）：找到即读 ELF；找不到保持旧行为（原样写
    入 `DT_NEEDED`）。
  - 裸名（`libfoo.so`、`libfoo.so.1`、`libfoo`）：依次搜索项目搜索路径（项目根、
    入口/头文件目录、cwd）、`LD_LIBRARY_PATH`、`/usr/lib/aarch64-linux-gnu`、
    `/lib/aarch64-linux-gnu`、`/usr/local/lib`、`/usr/lib`、`/lib`、`/usr/lib64`、
    `/lib64`。
  - `-l<name>`：搜索 `lib<name>.so` 及 `lib<name>.so.*`；找不到则报
    `CompileError`/`NativeUnsupported`（`auto` 可回退 C++ 后端），提示传 `.so` 路径
    或加入 `LD_LIBRARY_PATH`。
  - `.a` 静态库直接拒绝；定位到但无法解析为 ELF64（如 GNU ld 链接脚本）的裸名/路径库
    保持旧行为并跳过校验；`-l` 形式报错。
- ELF 读取（纯文件解析，不依赖外部工具）：校验 ELF64 小端；解析 `PT_LOAD` 做
  vaddr→文件偏移映射；读取 `PT_DYNAMIC` 的 `DT_STRTAB/DT_STRSZ/DT_SYMTAB/DT_SYMENT`、
  `DT_SONAME`、`DT_NEEDED`、`DT_RUNPATH`/`DT_RPATH`；符号数来自 `DT_HASH` 或
  `DT_GNU_HASH`（含 GNU 哈希链遍历）；`.dynsym` 中 `st_shndx != SHN_UNDEF` 且绑定为
  `STB_GLOBAL`/`STB_WEAK`/`STB_GNU_UNIQUE` 的符号视为已定义（IFUNC 亦算）。
- `DT_NEEDED` 与 `DT_RUNPATH`：
  - 定位并解析了 ELF 的用户库：`DT_NEEDED` 用其 `DT_SONAME`，没有 SONAME 时用文件
    basename；并把该库文件所在目录（规范化绝对路径）加入 `DT_RUNPATH`（多个目录
    以 `:` 连接，单条 `DT_RUNPATH` 项）。因此产物可从任意 cwd 运行，不依赖
    `LD_LIBRARY_PATH`。`$ORIGIN` 不作为发射值（统一用绝对目录）。
  - `DT_NEEDED` 顺序：用户库按 `--link`/`[ffi] libs` 顺序（映射后、去重），最后追加
    未出现的 `libc.so.6`、`libm.so.6`（与阶段一一致，用户库优先于 libc 解析符号）。
  - 未定位到的裸名/路径库按原样写入 `DT_NEEDED`，不加 `DT_RUNPATH`（保持兼容，
    运行期仍可由 `LD_LIBRARY_PATH` 找到）。
- 符号校验：对程序实际生成 PLT 导入的 extern 符号（即被调用的 extern），确认其
  在“已定位的显式库 + 其 `DT_NEEDED` 传递依赖闭包（有界 BFS、解析 `$ORIGIN` 与
  自身 RUNPATH/RPATH）+ libc/libm”中存在定义。缺失时报 `CompileError`，含 H 位置、
  符号名和已检查的库列表（如 `libstage2_c.so (/path/libstage2_c.so), libc.so.6 (...)`）。
  为避免误报，以下情况**跳过校验**：任一显式库未能定位/解析、libc 或 libm 未能定位、
  或任一已读取库的符号表无法枚举（缺哈希/截断）；未使用的 extern 声明不做符号校验。
- `src/arm64.cpp` 的 `buildDynamicElf` 在 `DynamicElfOptions::runpaths` 非空时把
  `dir1:dir2` 追加进 `.dynstr` 并发射 `DT_RUNPATH`（29）；`runpaths` 为空时输出与
  阶段一逐字节一致（不发射该 tag）。PT_DYNAMIC 其余顺序、GOT/PLT、`.rela.plt`、
  eager 绑定、`PT_INTERP`、6 个程序头均不变。

### 11.5 `[ffi.abi]` manifest 表

`hydrogen.toml` 新增可选节：

```toml
[ffi]
includes = ["mylib.h"]
libs = ["build/libmylib.so"]

[ffi.abi]
my_neg = "s32"
my_handle = "u64"
```

值为 `--ffi-abi` 支持的任意 kind（`s32|u32|s64|u64|f64|cstr|bool|void|raw` 及
既有别名）。生效顺序：内置表/头文件 < `[ffi.abi]` < CLI `--ffi-abi`。非字符串值
在加载 manifest 时报错。注意克隆/脚手架生成的 `hydrogen.toml` 不包含 `[ffi.abi]`，
需要时手动添加。

### 11.6 阶段二测试与限制

- 单元测试：`tests/tools/ffi_stage2_test.cpp`（g++ 手动编译，覆盖解析器、映射、
  签名校验、系统头、ELF 读取、库解析、`DT_RUNPATH` 生成，共 96 项检查）。
- 集成测试：`tests/tools/ffi_stage2/run_stage2.sh`（构造 C/C++ 共享库与 H 程序，
  覆盖头文件推断、`--ffi-abi`/头文件/内置表优先级、错误诊断、缺失符号、SONAME、
  无 SONAME、`LD_LIBRARY_PATH`、`-l`、任意 cwd 运行、缺失头、`[ffi.abi]`、
  `ffi_demo`、`ffi_prod_test.cpp` 与 `ffi_proto` 回归）。
- 仍不支持/限制：
  - C `float`（H `Float` 为 double）、结构体/联合/枚举按值跨 FFI、C++ 引用、
    函数指针/回调、C++ 重载/模板/修饰名自动解析（仍可把字面修饰名当 extern 名）；
  - 可变参数只做命名前缀校验，没有专门的格式串/类型提升封装；>8 整数或 >8 Float
    参数仍拒绝；不做隐式参数/返回类型转换（例如 H `Int` 传给 C `double` 会报不兼容）；
  - 头文件扫描不是完整预处理器：宏生成的声明、`#if` 条件分支的精确求值、
    复杂函数指针/typedef/数组参数可能被跳过；系统头和 C++ 头可能只解析出部分原型；
  - DSO 校验仅覆盖 `.so` 的动态符号表，不解析版本符号、不检测 libc 版本需求、
    不跟随 DT_NEEDED 中找不到的传递依赖、不解析静态库；
  - `DT_RUNPATH` 使用构建时绝对路径（不自动生成 `$ORIGIN` 相对路径）；
  - FFI 仍仅支持主线程（H `spawn` 线程无 glibc TLS）；`_start` 入口不运行
    `__libc_start_main`/atexit/stdio flush/C++ 静态析构；没有数据符号
    (`GLOB_DAT`/`RELATIVE`) 重定位。
