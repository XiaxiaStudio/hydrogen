# FFI 动态 ELF 原型（独立于生产代码）

本目录是 `docs/FFI_DESIGN.md` 的可执行原型，**不修改** `src/`、`Makefile` 或
`tests/run_tests.py`。它验证原生后端 FFI 方案中最不确定的部分：

1. 在 AArch64 Linux 上从零构造可被系统 `ld.so` 加载的动态 ELF（无 liblinker、
   无 section 头、ET_EXEC 固定基址），通过 `PT_INTERP` + `PT_DYNAMIC` +
   `DT_NEEDED` + SysV `DT_HASH` + `.dynsym/.dynstr` + `.rela.plt`（`R_AARCH64_JUMP_SLOT`）
   和 eager binding 调用系统 libc/libm；
2. PLT 桩 `adrp x16, …; ldr x16, [x16, #got]; br x16; nop` + 3 个保留槽的 GOT；
3. H String（`[ptr-8]=len`、无 NUL）到 C `const char*` 的复制加 NUL 转换；
4. C `int` 返回值在 AArch64 上只有 `w0` 有效，原生后端必须按 C ABI 做 `sxtw`
   （否则负的 `int` 返回值会变成 43 亿）；
5. C++ 共享库互操作：`extern "C"` 包装、直接调用一个 Itanium 修饰名
   （`_ZN4demo5scaleEl`）、`libstdc++.so.6` / `libgcc_s.so.1` 传递依赖、DSO 全局
   构造函数（`DT_INIT_ARRAY`）在 `_start` 之前运行，以及 C++ 异常不可穿越
   H 帧（无 `.eh_frame`）的实测行为。

## 文件

| 文件 | 说明 |
| --- | --- |
| `ffi_demo_dynamic.cpp` | 原型生成器：复用 `src/arm64.*` 的 `a64::Asm` 编码器与 fixup 解析，自写动态 ELF 构建器，生成 4 种模式的目标 ELF |
| `proto_cpp_lib.cpp` | 作为 FFI 目标的用户 C++ 共享库（`extern "C"` 包装 + 一个裸 C++ 修饰符号 + 全局构造函数 + 异常探针） |
| `run_proto.sh` | 构建并运行全部原型步骤（生成器、C++ 库、3 个目标 ELF） |
| `inspect_dynamic_elf.py` | 不依赖 section 头解析生成的 ELF：程序头、`PT_DYNAMIC`、`.dynsym`、`.rela.plt`、GOT 槽位 |
| `results.txt` | `run_proto.sh` 的完整实跑输出 |
| `build/` | 运行产物（可删除重建） |

## 运行

```sh
# 在仓库根目录
tests/tools/ffi_proto/run_proto.sh
# 可选：查看动态表（生成文件没有 section 头）
python3 tests/tools/ffi_proto/inspect_dynamic_elf.py tests/tools/ffi_proto/build/ffi_demo_dynamic.elf
readelf -h -l -d tests/tools/ffi_proto/build/ffi_demo_dynamic.elf
readelf -r --use-dynamic tests/tools/ffi_proto/build/ffi_demo_dynamic.elf
LD_DEBUG=bindings tests/tools/ffi_proto/build/ffi_demo_dynamic.elf 2>&1 | grep 'binding file'
```

生成器用法：

```sh
tests/tools/ffi_proto/build/ffi_demo_dynamic <ffi|cpp|cpp-noext|throw> <output-elf>
```

- `ffi`：等价于 `tests/run/ffi_demo.hydro`，调用 libc `strlen/atoi/abs`、libm `sin/cos`。
- `cpp`：调用用户 C++ 共享库；`DT_NEEDED = libc.so.6, libm.so.6, libstdc++.so.6, libffi_proto_cpp.so`，
  运行时需 `LD_LIBRARY_PATH=build`。调用点：
  `cpp_add`（`extern "C"`）、`cpp_str_len`（内部用 `std::string`）、
  `_ZN4demo5scaleEl`（`namespace demo { long scale(long); }` 的 Itanium 修饰名）、
  `cpp_throw_caught`（`extern "C"` 包装内捕获 C++ 异常）、`cpp_static_init_ran`
  （用户 DSO 的全局构造函数已在 `_start` 前运行）。
- `cpp-noext`：与 `cpp` 相同但去掉 C `int` 返回值的 `sxtw`，作为 ABI 元数据必要性的
  反例。
- `throw`：调用 `cpp_throw(1)` 让 C++ 异常尝试穿越 `_start`（无 unwind 信息），
  预期得到 `std::terminate` + `SIGABRT`（退出码 134 / Python 视图 -6）。

## 实跑结果（完整见 `results.txt`）

```
== [4/7] run ffi_demo equivalent ==
strlen=8
atoi=83
abs=7 sin=0 cos=1
ffi_demo output matches tests/run/ffi_demo.out

== [5/7] generate and run C++ shared-library program ==
cpp_add=42
cpp_add_neg=-17
cpp_str_len=8
cpp_scale=21
cpp_catch=-1
cpp_init=1
C++ shared-library output matches expected

== [6/7] negative control: cpp-noext (no sxtw on C int returns) ==
cpp_add=42
cpp_add_neg=4294967279      # 0x00000000FFFFFFEF：C++ 返回 int(-17)，w0 写入零扩展了 x0
cpp_str_len=8
cpp_scale=21
cpp_catch=4294967295        # 0x00000000FFFFFFFF：int(-1)
cpp_init=1

== [7/7] exception-crossing probe ==
throw probe exit code: -6 (-6 = SIGABRT)
  terminate called after throwing an instance of 'std::runtime_error'
    what():  boom
```

其它验证（见 `docs/FFI_DESIGN.md` 第 8 节）：

- `file`：`ELF 64-bit LSB executable, ARM aarch64, dynamically linked,
  interpreter /lib/ld-linux-aarch64.so.1, no section header`。
- `ldd` 只列出 `libc.so.6`、`libm.so.6` 与 `/lib/ld-linux-aarch64.so.1`（C++ 模式还列出
  `libstdc++.so.6`、`libffi_proto_cpp.so`、传递依赖 `libgcc_s.so.1`）。
- `LD_DEBUG=bindings` 显示 `strlen/atoi/abs` 绑定到 libc、`sin/cos` 绑定到 libm；
  `strlen` 在 libc 中是 IFUNC，仍由 `ld.so` 正确解析到实现地址。
- `readelf -l`：6 个程序头（PHDR/INTERP/LOAD/LOAD/DYNAMIC/GNU_STACK），
  `PT_LOAD` 的 `p_align=0x10000`，满足 4K/16K/64K 页内核的 `p_offset ≡ p_vaddr (mod p_align)`。

## 实现说明与和生产实现的差异

- 原型用 `a64::Asm` 生成指令/数据，并调用其 `buildElf` **仅用于解析分支与
  `movAbs` fixup**；随后丢弃其 ELF 头，用原型自己的程序头、GOT/PLT 和动态表重建
  文件。为了复用 `buildElf` 的地址，原型布局是
  `codeBase=0x400190`、`dataBase=0x4100e0`（文件偏移 `0x100e0`）。生产实现会把
  fixup 解析抽成 `resolveFixups(codeBase, dataBase)` 并直接由
  `buildDynamicElf()` 生成，数据段可放在页对齐偏移（如 `0x410000`），不需要这个
  偏移错位。
- 原型只有 `R_AARCH64_JUMP_SLOT`（eager）；没有 `GLOB_DAT/RELATIVE` 数据重定位，
  也没有 section 头。见设计文档中这些结构的生成规则。
- 原型的字符串转换 `h_to_cstr` 复制到固定的 256 字节 scratch（demo 字符串很小）；
  生产实现应从 `h_rt_alloc` 分配 `len+1` 并使用 H 的 bump allocator。H 字符串数据
  有意不带 NUL（`addHStringNoNul` 在末尾放 `'X'`），以证明转换不是靠字面量巧合。
- 原型的导入符号、DSO 列表与 C ABI 返回宽度按模式硬编码（`Import{name, CRet}`），
  不代表生产编译器如何从源码/`--link`/符号表推导；生产方案见设计文档第 4、6 节。
- 只有 main 线程模型：原型没有使用 H 的 `spawn` 线程（原生线程是裸 `clone`，没有
  glibc TLS，见设计文档风险节）。
