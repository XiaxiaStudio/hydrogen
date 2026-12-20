# Hydrogen x86-64 机器码编码器 + 静态 ELF64 生成器 — 实现与验证报告

对应任务：`task-4`（x86-64 机器码编码器 + 静态 ELF64 生成器，新模块）
模块位置：`src/x64.hpp`、`src/x64.cpp`（命名空间 `x64`）
测试/工具：`tests/tools/x64_selftest.cpp`、`tests/tools/x64_selftest.py`、本文件

> 验证环境：本机为 ARM64 Linux（Debian 13 trixie）。仓库自带环境的 `objdump` 只支持
> `aarch64/arm`，不支持 `i386:x86-64`；本报告中的反汇编验证使用解包到 `/tmp/x64tools`
> 的交叉 binutils、capstone 以及可选的 qemu-x86_64 用户态模拟器（均不属于仓库文件）。
> 详见 §2。

---

## 1. 交付物、写作用域与状态

| 文件 | 内容 |
|---|---|
| `src/x64.hpp` | 公开 API、`Mem`/`Reg`/`Xmm`/`Cond`/`RoundMode`/`Image` 定义、编码与 ELF 布局约定说明 |
| `src/x64.cpp` | 指令编码器、标签/数据、fixup、`buildElf` 静态 ELF64 生成器 |
| `tests/tools/x64_selftest.cpp` | C++ 自测驱动：152 个指令用例（251 条指令）、290 项结构/金字节/ELF/错误测试、4 个 ELF 夹具（含 195 项运行时自检的 `prog.elf`） |
| `tests/tools/x64_selftest.py` | 验证编排：编译运行 C++ 驱动；用 GNU objdump（必需之一）+ capstone（可选第二反汇编器）逐条比对预期助记符/操作数；独立解析 ELF + `readelf -h -l`；可选 qemu 运行夹具 |
| `tests/tools/x64_notes.md` | 本报告（API、指令矩阵、验证证据、未实现项与风险、集成指南） |

**写作用域声明**：仅新增/修改了 `src/x64.hpp`、`src/x64.cpp` 和 `tests/tools/x64_*`。
没有修改 `Makefile`、`src/main.cpp`、`src/arm64.*`、`src/native_*`、`src/lsp.*`、
`tests/run_tests.py`、`docs/README`，也没有运行 `make`。C++ 测试按任务要求独立用
`g++ -std=gnu++20 -O1 -Isrc ...` 编译。本模块尚未接入主构建（集成时由 lead 决定）。

**当前状态**：全部验证通过。

```
x64 selftest: 290 checks, 0 failures; 152 instruction cases, 4 fixtures
[disasm] 152 cases, 251 instructions verified against objdump(...) + capstone(5.0.7); 0 failed cases
[elf] 4 fixtures checked (own ELF parser + readelf -h -l: 4/4; capstone code/RIP-target check: 41 RIP operands)
[qemu] minimal.elf: exit=5, stdout='' OK
[qemu] hello.elf: exit=42, stdout='Hello, x86-64!\n' OK
[qemu] layout.elf: exit=9, stdout='layout-ok\n' OK
[qemu] prog.elf: exit=0, stdout='ok\n' OK

ALL CHECKS PASSED
```

---

## 2. 测试命令与结果

### 2.1 本机工具事实与准备

* 本机 `objdump -i | grep i386` 为空（binutils 2.44 仅构建了 aarch64/arm 目标）。
* 本机无 `pip`、无 `llvm-objdump`/`ndisasm`；`readelf`（宿主 Debian binutils 2.44）可解析任意架构的 ELF，可直接验证 x86-64 ELF。
* 为完成任务，在 `/tmp/x64tools`（仓库外）准备了：

| 工具 | 来源/位置 | 用途 |
|---|---|---|
| `x86_64-linux-gnu-objdump` 2.44 | Debian `binutils-x86-64-linux-gnu_2.44-3_arm64.deb`，解包到 `debx/`；运行时需 `LD_LIBRARY_PATH=/tmp/x64tools/debx/usr/lib/aarch64-linux-gnu`（脚本会自动处理） | 主反汇编验证（`-D -b binary -m i386:x86-64 -M intel`） |
| capstone 5.0.9 wheel（模块自报 5.0.7） | PyPI `capstone-5.0.9-py3-none-manylinux_2_17_aarch64...whl`，解包到 `capstone_pkg/` | 独立第二反汇编器 + 指令边界/ELF 代码 RIP 目标检查 |
| `qemu-x86_64-static` 7.2.22 | Debian bookworm `qemu-user-static_7.2+dfsg-7+deb12u18+b3_arm64.deb`，解包到 `qstatic/` | **额外**的端到端语义/ELF 加载验证（任务并未要求执行 x86-64 程序；本机无此工具时脚本会自动跳过） |

在允许安装的常规 x86-64/ARM64 开发机上，等价准备方式：

```sh
# 反汇编器（二选一或都装）
apt-get install binutils-x86-64-linux-gnu      # 提供 x86_64-linux-gnu-objdump
pip install capstone                            # 或在 venv 中安装
# 可选：运行时验证
apt-get install qemu-user-static                # 或 qemu-user
# readelf 通常随 binutils 自带
```

### 2.2 一键验证命令（本机）

```sh
cd /home/xiaxia212/hydrogen
X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py
```

脚本会自动：编译 C++ 驱动到临时目录 → 运行并导出 `cases.bin`/`cases.json`/4 个 ELF 夹具 →
objdump + capstone 验证全部 251 条指令 → 自解析 ELF + `readelf -h -l` → qemu 运行 4 个夹具 →
汇总并返回退出码（0 通过，1 失败）。`--keep` 可保留临时目录。

### 2.3 独立 C++ 编译与运行（不依赖 Python/外部反汇编器）

```sh
g++ -std=gnu++20 -O1 -Isrc tests/tools/x64_selftest.cpp src/x64.cpp -o /tmp/x64_selftest
/tmp/x64_selftest                      # 只跑 C++ 自身 290 项检查（金字节/数据/ELF/fixup/错误路径）
/tmp/x64_selftest --dump /tmp/x64cases  # 同时导出 cases.bin/cases.json 和 4 个 ELF 夹具，供 Python 验证
```

无 `--dump` 时 `fixtures` 仍会被构建（`buildElf` 被完整执行），只是不写文件。

### 2.4 其他验证模式（均已实测）

| 命令/模式 | 结果 |
|---|---|
| `X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py` | 默认：objdump + capstone + readelf + qemu，全部通过 |
| `... --no-capstone` | 仅 objdump 验证 251 条指令 + readelf + qemu，通过 |
| `env -i PATH=/usr/bin:/bin HOME=$HOME PYTHONPATH=/tmp/x64tools/capstone_pkg python3 tests/tools/x64_selftest.py --no-qemu` | 仅 capstone（无 x86 objdump、无 qemu）验证 251 条指令 + ELF 代码 RIP 目标，通过 |
| `python3 tests/tools/x64_selftest.py --objdump /tmp/x64tools/debx/usr/bin/x86_64-linux-gnu-objdump --no-qemu` | 显式指定 objdump（脚本自动推导同目录 libopcodes 的 `LD_LIBRARY_PATH`），通过 |
| 无任何 x86-64 反汇编器（`env -i PATH=/usr/bin:/bin ...`） | 明确报错 “no x86-64 disassembler available: need GNU objdump ... and/or Python capstone”，退出码 1（不会静默通过） |
| ASan+UBSan：`g++ -std=gnu++20 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -Isrc tests/tools/x64_selftest.cpp src/x64.cpp -o /tmp/x64_selftest_san && ASAN_OPTIONS=detect_leaks=0 /tmp/x64_selftest_san --dump /tmp/x64cases_san` | 0 错误，退出码 0 |
| `g++ ... -Wall -Wextra -Wpedantic -Wshadow -c src/x64.cpp` 及 selftest | 零警告 |

脚本参数/环境变量：

* `--tools-dir DIR` / `X64_TOOLS_DIR`：`DIR/debx/usr/bin/x86_64-linux-gnu-objdump`、`DIR/capstone_pkg`、`DIR/qstatic/usr/bin/qemu-x86_64-static` 的本地副本目录。
* `--objdump`/`X64_OBJDUMP`、`--readelf`/`X64_READELF`、`--qemu`/`X64_QEMU`、`X64_CAPSTONE_PATH`：显式覆盖工具路径。
* `--bin PATH`：使用已编译的 `x64_selftest`；`--no-qemu`、`--no-capstone`、`--keep`。
* 工具探测顺序：显式参数 → 环境变量 → `tools-dir` → `PATH`；objdump 会用 `mov rax,rdi; ret` 探测实际可用性（因此宿主仅 aarch64 的 `objdump` 会被拒绝）。

---

## 3. API 概览

命名空间 `x64`；主类 `x64::Asm`（与 `a64::Asm` 风格类似，但按 x86 语义采用 Intel 操作数顺序）。
`x64::Image` 是 `x64::Asm::Image` 的命名空间级别别名，两种写法均可用。

### 3.1 基本类型

* **GPR（`enum Reg : int`）**：`RAX=0, RCX=1, RDX=2, RBX=3, RSP=4, RBP=5, RSI=6, RDI=7, R8=8 ... R15=15`。
* **XMM（`enum Xmm : int`）**：`XMM0 ... XMM15`（SSE2 标量 double）。
* **条件码（`enum Cond : uint32_t`）**：x86 4 位条件码：

| 值 | 规范名 | 含义（`cmp lhs, rhs` 即 `lhs-rhs` 的 flags；`ucomisd` 另见 §4.5） | 兼容别名 |
|---|---|---|---|
| 0x0/0x1 | `O` / `NO` | 溢出 / 未溢出 | |
| 0x2/0x3 | `B` / `AE` | 无符号低于 (CF=1) / 高于等于 (CF=0) | `CS`/`CC` |
| 0x4/0x5 | `E` / `NE` | 相等 (ZF=1) / 不等 (ZF=0) | `EQ` |
| 0x6/0x7 | `BE` / `A` | 无符号低于等于 / 高于 | `LS`/`HI` |
| 0x8/0x9 | `S` / `NS` | 符号 (SF=1) / 非符号 | `MI`/`PL` |
| 0xA/0xB | `P` / `NP` | 偶校验 (PF=1) / 奇校验 (PF=0) | |
| 0xC/0xD | `L` / `GE` | 有符号小于 / 大于等于 | `LT` |
| 0xE/0xF | `LE` / `G` | 有符号小于等于 / 大于 | `GT` |

  `invertCond(c)`（`c ^ 1`）与 `swapCond(c)`（交换比较左右操作数后的等价条件：`L↔G, LE↔GE, B↔A, BE↔AE`，其余不变）为内联辅助函数。
* **`RoundMode`**：`Nearest=0, Floor=1, Ceil=2, Trunc=3`（`roundsd` 的立即数）。
* **`Mem`**：内存操作数描述：

```cpp
struct Mem {
    int base = -1;      // 基址寄存器，-1 表示无
    int index = -1;     // 变址寄存器，-1 表示无；RSP 不能作 index（R12 可以，走 REX.X）
    int scale = 1;      // 1/2/4/8
    int32_t disp = 0;   // 位移
    bool rip = false;   // RIP 相对
    std::string symbol; // RIP 相对符号（由 buildElf 回填 disp32）
    static Mem at(int base, int32_t disp = 0);                 // [base+disp]
    static Mem indexed(int base, int index, int scale = 1, int32_t disp = 0); // [base+index*scale+disp]
    static Mem ripDisp(int32_t disp);                          // [rip+disp]（原始位移）
    static Mem ripSym(const std::string& symbol);              // [rip+symbol]（rel32 fixup）
};
```

  `Mem::indexed(-1, index, scale, disp)` 生成 `[index*scale+disp32]`（无基址，绝对低 2GB 地址，编码合法但一般用于表/常量，不推荐放运行期地址）。base/index 可自由组合（除 index==RSP）。
* **`Image`**：

```cpp
struct Image {
    std::vector<uint8_t> bytes;   // 完整 ELF 文件镜像
    uint64_t entry = 0;           // e_entry
    uint64_t codeBase = 0;        // code offset 0 的虚拟地址
    uint64_t dataBase = 0;        // data offset 0 的虚拟地址
    uint64_t codeFileOffset = 0;  // 代码在文件中的偏移（= pageAlign）
    uint64_t dataFileOffset = 0;  // 数据在文件中的偏移
    uint64_t codeSize = 0;        // 代码字节数
    uint64_t dataSize = 0;        // 逻辑数据字节数（为空时文件里 RW 段仍保留 1 字节 0 载荷）
};
```

### 3.2 `Asm` 方法一览

**标签与数据**（与 `a64::Asm` 同名同语义）：

```cpp
std::string newLabel(const std::string& prefix = "L"); // ".L_0" 形式，全局唯一
void bind(const std::string& label);                   // 绑定代码偏移
void dataBind(const std::string& label);               // 绑定数据偏移
void dataAlign(size_t alignment);                      // 数据 0 填充到对齐（2 的幂）
size_t here() const; size_t dataHere() const;          // 当前代码/数据字节偏移
std::string addString(const std::string& s);           // H 字符串：label 处 u64 长度，label+8 处字节，尾部 NUL；8 对齐
std::string addBytes(const std::string& bytes);        // 原始字节，8 对齐，无头
std::string addGlobal(const std::string& name, uint64_t initial = 0); // 8 对齐命名 qword
std::string addQword(uint64_t value);                  // 8 对齐匿名标签 qword（double 位模式等）
void dataDword(uint32_t v);                            // 当前位置追加 LE u32（不自动对齐）
void dataQword(uint64_t v);                            // 当前位置追加 LE u64
```

**数据传送**：

```cpp
void movImm(int reg, uint64_t value);       // 自动选 mov r32,imm32 / mov r64,imm32 / movabs
void mov(int dst, int src);                  // mov dst, src
void mov(int dst, const Mem& src);           // mov dst, [mem]
void mov(const Mem& dst, int src);           // mov [mem], src
void movLoad(int dst, int base, int32_t disp = 0);
void movStore(int base, int32_t disp, int src);
void mov32(int dst, int src);                // mov dst32, src32（零扩展到 64）
void mov32Imm(int dst, uint32_t value);      // mov dst32, imm32（零扩展到 64）
void movAbs(int dst, const std::string& symbol);      // movabs dst, symbol（ABS64 fixup）
void movSymbol(int dst, const std::string& symbol);   // mov dst, [rip+sym]
void movSymbolStore(const std::string& symbol, int src); // mov [rip+sym], src
void lea(int dst, int base, int32_t disp = 0);
void lea(int dst, const Mem& m);
void leaSymbol(int dst, const std::string& symbol);   // lea dst, [rip+sym]
void ldr(int dst, int base, int32_t disp = 0);  void ldr(int dst, const Mem&); // = movLoad/mov
void str(int src, int base, int32_t disp = 0);  void str(int src, const Mem&); // = movStore/mov
void ldrb(int dst, int base, int32_t disp = 0); void ldrb(int dst, const Mem&); // = movzx dst, byte [mem]
void strb(int src, int base, int32_t disp = 0); void strb(int src, const Mem&); // = mov byte [mem], src8
void movzx8(int dst, int src);   void movzx8(int dst, const Mem&);  // 字节零扩展到 64
void movsx8(int dst, int src);   void movsx8(int dst, const Mem&);  // 字节符号扩展到 64
void movsx32(int dst, int src);                                     // movsxd 32->64
```

**整数运算（64 位）**：

```cpp
void add(int dst, int src); void sub(int dst, int src);
void and_(int dst, int src); void or_(int dst, int src); void xor_(int dst, int src);
void cmp(int lhs, int rhs);   // 按 lhs-rhs 置 flags
void test(int lhs, int rhs);  // lhs & rhs 置 flags（无结果）
void addImm(int dst, int32_t imm); void subImm(int dst, int32_t imm);
void andImm(int dst, int32_t imm); void orImm(int dst, int32_t imm); void xorImm(int dst, int32_t imm);
void cmpImm(int lhs, int32_t imm); void testImm(int lhs, int32_t imm);
void imul(int dst, int src);            // dst *= src
void imulImm(int dst, int32_t imm);     // dst *= imm
void imul(int dst, int src, int32_t imm); // dst = src * imm
void cqo(); void cdq();
void idiv(int src); void div(int src);  // 除数为 src；RAX=商, RDX=余数（需先 cqo / 清零 RDX）
void neg(int reg); void not_(int reg); void inc(int reg); void dec(int reg);
void shlImm(int dst, uint8_t count); void shrImm(int dst, uint8_t count); void sarImm(int dst, uint8_t count);
void shlCl(int dst); void shrCl(int dst); void sarCl(int dst); // 变量移位：计数在 CL
```

**控制流与标志**：

```cpp
void jmp(const std::string& label);              // E9 rel32
void jcc(Cond c, const std::string& label);      // 0F 8x rel32（全部 16 个条件）
void call(const std::string& label);             // E8 rel32
void jmpReg(int reg); void callReg(int reg);     // FF /4, FF /2
void ret(); void push(int reg); void pop(int reg); void syscall();
void nop(); void int3(); void ud2();
void align(size_t alignment, uint8_t fill = 0x90); // 用 fill 填充到 2 的幂对齐（默认 NOP）
void setcc(Cond c, int dst);                     // 置 dst 的低字节为 0/1（dst 为 GPR 编号）
void cmov(Cond c, int dst, int src);             // 条件移动 64 位 GPR
void b(const std::string& label);                // = jmp（AArch64 风格别名）
void bcond(Cond c, const std::string& label);    // = jcc（AArch64 风格别名）
```

**SSE 标量 double**：

```cpp
void movqToXmm(int xmmDst, int gprSrc);    // movq xmmDst, gprSrc；清零 xmmDst 高 64 位
void movqFromXmm(int gprDst, int xmmSrc);  // movq gprDst, xmmSrc
void movsd(int dst, int src);              // xmm <- xmm（低 64 位；高 64 位清零）
void movsd(int dst, const Mem& src);       // xmm <- double [mem]
void movsd(const Mem& dst, int src);       // double [mem] <- xmm
void addsd(int dst, int src); void subsd(int dst, int src);
void mulsd(int dst, int src); void divsd(int dst, int src);
void sqrtsd(int dst, int src);
void ucomisd(int lhs, int rhs);            // 有序/无序标量比较，按 lhs-rhs 置 ZF/PF/CF
void cvtsi2sd(int xmmDst, int gprSrc);     // signed int64 -> double
void cvttsd2si(int gprDst, int xmmSrc);    // double -> signed int64，向零截断
void xorpd(int dst, int src);              // 128 位异或（符号位翻转）
void andpd(int dst, int src);              // 128 位与（清符号位/掩码）
void roundsd(int dst, int src, RoundMode mode); // SSE4.1 舍入到整数（见 §6 风险）
```

**帧占位（便于移植现有 native codegen 的 `emitFrameSubPlaceholder`/`patchFrameSub` 模式）**：

```cpp
size_t emitFrameSubPlaceholder();          // 固定 7 字节 `sub rsp, imm32` 占位：48 81 EC 00 00 00 00
void patchFrameSub(size_t at, uint32_t frameSize); // 回填 imm32（校验前缀）
```

**ELF 输出**：

```cpp
Image buildElf(const std::string& entryLabel,
               uint64_t loadBase = 0x400000,
               uint64_t pageAlign = 0x1000);
```

### 3.3 操作数与错误约定

* **操作数顺序为 Intel 顺序**：`dst` 在前，`src` 在后。`add(RAX, RBX)` 表示 `RAX += RBX`；`cmp(lhs, rhs)` 置 `lhs - rhs` 的 flags；`mov(dst, Mem::at(base, disp))` 载入 qword。
* 所有 GPR 指令默认 64 位；32 位仅 `mov32`/`mov32Imm`/`movsx32`（以及 `movsd` 的 double 语义），8 位仅 `strb`/`setcc`/`movzx8`/`movsx8` 所涉及的字节操作数。
* **8 位寄存器**用 64 位寄存器编号的“低字节”表示：`RAX`→AL、`R8`→R8B、`RSP`→SPL、`RBP`→BPL、`RSI`→SIL、`RDI`→DIL。编码器在需要时自动加 REX 前缀（`setcc`/`strb` 的操作数在 4..7 时强制 REX；`movzx8`/`movsx8` 因目标 64 位始终有 REX.W）。**不支持 AH/CH/DH/BH**，也不支持 16 位操作数。
* **立即数**：`addImm/subImm/andImm/orImm/xorImm/cmpImm` 取 `int32_t`，按 x86 语义符号扩展到 64 位；能放入 `int8_t` 时用紧凑的 `83 /ext ib`，否则 `81 /ext id`。`testImm` 始终 `F7 /0 id`（符号扩展 32 位）。`imul(dst,src,imm)`/`imulImm` 能放 `int8_t` 用 `6B`，否则 `69`。超过 32 位的常量请用 `movImm`（或先 `movImm` 到临时寄存器再 `add`）。
* **`movImm(reg, value)` 的确定性选择**（便于审查/预测长度）：
  1. `value <= 0xFFFFFFFF`：`mov r32, imm32`（5/6 字节，零扩展；`reg>=8` 加 REX.B）。注意负数如 `-1` 不以该规则处理（其 `uint64_t` 值大于 `0xFFFFFFFF`）。
  2. 否则若值落在有符号 32 位范围（此时等价于 `value >= 0xFFFFFFFF80000000`）：`REX.W C7 /0 id`（`mov r64, imm32`，符号扩展，7 字节）。
  3. 否则：`REX.W B8+rd imm64`（`movabs`，10 字节）。
  `movImm` 不修改 flags。`movAbs(reg, symbol)` 始终发 10 字节 `movabs` 并登记 `ABS64` fixup（代码/数据符号均可）。
* **`Mem` 规则**：
  * 有基址时自动选择 `mod=00`（disp==0 且非 RBP/R13）、`mod=01`（disp8）、`mod=10`（disp32）。
  * 基址为 RSP/R12 时自动加 SIB（index=4）；基址为 RBP/R13 时即使 disp==0 也使用 `mod=01 disp8=0`（避免被解释为 RIP 相对）。
  * 带 index 时用 SIB，支持 scale 1/2/4/8；index 为 R12 合法（REX.X=1），index 为 RSP 非法（抛异常）。
  * 无基址 + index：`mod=00 rm=100 SIB(base=101) disp32`；无基址且无 index 且非 RIP 非法。
  * `Mem::ripDisp(disp)`/`Mem::ripSym(sym)`：`mod=00 rm=101 disp32`；符号形式不允许同时带 disp，且由 `buildElf` 回填 rel32。
* **标签命名空间**：`codeLabels`（`bind`）与 `dataLabels`（`dataBind`/`addString`/`addBytes`/`addGlobal`/`addQword`）。`movAbs`/`leaSymbol`/符号 `Mem` 及 `movSymbol*` 先查代码标签、再查数据标签；`jmp`/`jcc`/`call` 只能指向代码标签。
* **异常**：
  * `std::invalid_argument`：非法寄存器/XMM/条件码、非法 `Mem`（如 index=RSP、scale 非 1/2/4/8、无基址无 index、非 RIP 带 symbol、RIP 带 base/index/disp+symbol）、空标签、非 2 的幂对齐、`align`/`dataAlign` 非法、`roundsd` mode 越界、`patchFrameSub` 偏移/前缀错误、`buildElf` 的 `pageAlign`/`loadBase` 非法、空 symbol 等。
  * `std::runtime_error`：未定义符号、直接分支/调用指向数据标签、rel32 越界（±2 GiB）、入口标签缺失/指向数据/不在已发射代码内、`buildElf` 内部 fixup 越界等。
* **确定性**：除 fixup 回填外无随机性；同一 `Asm` 上 `buildElf` 可多次调用（见 §3.6）。

### 3.4 数据布局与 H 字符串

`addString(s)` 与 `a64::Asm::addString` 完全一致：

```
data 偏移:   label+0 .. +7        label+8 .. +8+len-1   label+8+len
内容:        u64 little-endian len  UTF-8 bytes         0x00
             （8 字节对齐；返回 label 指向长度头；字符从 label+8 开始）
```

例：`addString("hi")` 在偏移 0 处产生 `02 00 00 00 00 00 00 00 68 69 00`。
`addBytes`/`addGlobal`/`addQword` 均先 `dataAlign(8)`；`dataDword`/`dataQword` 在当前数据偏移直接追加（不自动对齐，方便构造结构体/数组）。`dataAlign(16)` 后由 `addQword` 放入的 16 字节掩码在 `dataBase` 16 字节对齐的前提下自然 16 对齐。

### 3.5 ELF64 生成（`buildElf`）

布局（`pageAlign` 默认 `0x1000`，`loadBase` 默认 `0x400000`）：

| 文件偏移 | 大小 | 内容 |
|---|---|---|
| `0` | 64 | Elf64_Ehdr（`ELFCLASS64`、`ELFDATA2LSB`、`ET_EXEC`、`EM_X86_64`=62、`e_phoff=64`、`e_phentsize=56`、`e_phnum=2`、无 section header） |
| `64` | 112 | 2 × Elf64_Phdr |
| `176 .. codeFileOffset-1` | 0 填充 | `codeFileOffset = alignUp(176, pageAlign)`（`pageAlign>=0x1000` 时即 `pageAlign`） |
| `codeFileOffset` | `code.size()` | 代码；`codeBase = loadBase + codeFileOffset`；`e_entry = codeBase + codeLabels[entryLabel]` |
| `codeFileOffset+codeSize .. dataFileOffset-1` | 0 填充 | `dataFileOffset = alignUp(codeFileOffset+codeSize, pageAlign)` |
| `dataFileOffset` | `payload = max(1, data.size())` | 数据；`dataBase = loadBase + dataFileOffset` |

两个程序头（`PT_LOAD`，`p_paddr=p_vaddr`，`p_align=pageAlign`）：

| 段 | 类型/标志 | `p_offset` | `p_vaddr` | `p_filesz` / `p_memsz` |
|---|---|---|---|---|
| #0 | PT_LOAD, **R\|X** (5) | 0 | `loadBase` | `codeFileOffset + codeSize`（同时映射 ELF 头、程序头、填充和代码） |
| #1 | PT_LOAD, **R\|W** (6) | `dataFileOffset` | `dataBase` | `payload`（无数据时为 1 字节 0，保持 RW 段有效） |

* **无 PT_INTERP**、无重定位、无动态链接、无 section header、无 PT_GNU_STACK（见 §6 风险）。
* `pageAlign` 必须为 2 的幂且 `>= 0x1000`；`loadBase % pageAlign == 0`；`entryLabel` 必须是位于 `[0, codeSize)` 内的代码标签，否则 `buildElf` 抛异常。
* 两个段的 `p_offset` 与 `p_vaddr` 都按 `pageAlign` 对齐；段在文件与内存中不重叠；`entry` 位于 RX 段内。
* `dataBase` 天然至少 16 字节对齐（`loadBase` 与 `dataFileOffset` 都是 `pageAlign` 的倍数，`pageAlign>=0x1000`），因此 `dataAlign(16)` 的常量适合 SSE 对齐要求。
* `Image` 中除 `bytes/entry/codeBase/dataBase` 外还导出 `codeFileOffset/dataFileOffset/codeSize/dataSize`，方便测试与未来工具定位。
* 若在无数据的情况下仍希望保留 2 个 `PT_LOAD`（任务要求“至少两个 PT_LOAD”），采用 1 字节 0 填充使第二段非空；`Image::dataSize` 仍报告逻辑数据大小 0。

`readelf -h -l` 实际输出摘录（`minimal.elf` / `hello.elf` / `layout.elf`）：

```
-- minimal.elf
  Type:                              EXEC (Executable file)
  Machine:                           Advanced Micro Devices X86-64
  Entry point address:               0x401000
  Number of program headers:         2
  LOAD           0x0000000000000000 0x0000000000400000 0x0000000000400000
  LOAD           0x0000000000002000 0x0000000000402000 0x0000000000402000
-- hello.elf（节选）
  Entry point address:               0x401000
  LOAD   offset=0         vaddr=0x400000  filesz=0x102f  R E  align=0x1000
  LOAD   offset=0x2000    vaddr=0x402000  filesz=0x18    RW   align=0x1000
-- layout.elf（自定义 loadBase=0x10000000、pageAlign=0x10000、entry 偏移 1）
  Entry point address:               0x10010001
  LOAD   offset=0         vaddr=0x10000000 filesz=0x10059 R E align=0x10000
  LOAD   offset=0x20000   vaddr=0x10020000 filesz=0x20    RW  align=0x10000
```

全部夹具 `readelf -l | grep -c INTERP` 为 0。

### 3.6 Fixup 机制

`Fixup::Kind` 三种：

| Kind | 登记者 | 字段位置 `at` | 回填公式 | 目标约束 |
|---|---|---|---|---|
| `Branch32` | `jmp`/`jcc`/`call` | 指令中 rel32 字段首字节 | `disp32 = target - (codeBase + at + 4)` | 必须是代码标签 |
| `Rip32` | 任意带 `Mem::ripSym(sym)` 的指令（`leaSymbol`/`movSymbol`/`movSymbolStore`/`movsd`/`mov` 等） | disp32 字段首字节（指令末尾） | 同上 | 代码或数据标签 |
| `Abs64` | `movAbs` | imm64 字段首字节 | 直接写入 `target`（64 位） | 代码或数据标签 |

`at` 相对代码起点；`next = at + 4` 对所有 rel32 字段成立（rel32 总是在指令末尾）。范围检查用无符号模 2^64 残差判断是否落在有符号 32 位范围（`<= 0x7FFFFFFF` 或 `>= 0xFFFFFFFF80000000`），越界抛 `std::runtime_error`。`movAbs`/RIP 符号在代码标签与数据标签中解析（代码优先）。

`buildElf` **原地回填 `code` 中的 fixup**，并可多次调用：分支/RIP 位移与 `loadBase` 无关（保持不变），`movAbs` 的绝对地址会按新的 `loadBase` 重新回填；每次返回的 `Image` 是独立拷贝。已发射的代码偏移与标签不会改变，因此序列化后再换 `loadBase` 构建是安全的。若命中未定义符号或分支到数据标签，抛 `std::runtime_error`（回填前先检查，不会产出坏镜像）。

---

## 4. 指令矩阵

验证图例：**D** = 在 `cases` 中逐条反汇编并由 objdump（+capstone）比对；**G** = C++ 结构测试中有金字节/编码断言；**R** = `prog.elf` 中在 qemu 下实际运行校验；**E** = ELF 结构测试/夹具/fixup 解码校验；**S** = 结构测试/错误路径测试。
说明：所有已实现的指令编码都在 `cases`（D）中验证；`movAbs` 的 `movabs` 编码形态由 `movImm` 的 movabs 用例验证，其符号回填由 E 与 `hello.elf`/`prog.elf` 运行验证（否则没有 `movImm` 用例之外的裸 `movabs` 特例）。`align`/`nop`/`int3`/`ud2` 的语义见备注。

### 4.1 整数 / 数据传送 / 控制流

| 指令 | API | 形式与备注 | 验证 |
|---|---|---|---|
| `mov r, imm` | `movImm` | r32 imm32 / r64 imm32（符号扩展）/ movabs；不置 flags | D G R |
| `movabs r, imm64` | `movImm`（值不满足前两规则）/ `movAbs(r, symbol)` | 10 字节；`movAbs` 带 ABS64 fixup | D（movImm）E/R（movAbs） |
| `mov r, r` | `mov(dst, src)` | `89 /r`，r/m64,r64 | D G R |
| `mov r, [mem]` | `mov(dst, Mem)` / `movLoad` / `ldr` | `8B /r`；disp8/disp32、SIB、RIP、RSP/R12/RBP/R13 特例 | D G R |
| `mov [mem], r` | `mov(Mem, src)` / `movStore` / `str` | `89 /r` | D G R |
| `mov r, [rip+sym]` | `movSymbol` | `8B 05 disp32` + Rip32 | D E R |
| `mov [rip+sym], r` | `movSymbolStore` | `89 05 disp32` + Rip32 | D E R |
| `mov r32, r32` | `mov32` | `89 /r`（无 REX.W）；零扩展到 64 | D G R |
| `mov r32, imm32` | `mov32Imm` | `B8+rd id`；零扩展到 64 | D G R |
| `lea r, [base+disp]` / `[base+index*s+disp]` / RIP | `lea` / `leaSymbol` | `8D /r`，REX.W；不访问内存 | D G R |
| `movzx r64, r/m8` | `movzx8` / `ldrb` | `REX.W 0F B6 /r`；字节→64 零扩展 | D G R |
| `movsx r64, r/m8` | `movsx8` | `REX.W 0F BE /r` | D G R |
| `movsxd r64, r/m32` | `movsx32` | `REX.W 63 /r` | D G R |
| `mov byte [mem], r8` | `strb` | `88 /r`；低字节 4..7 强制 REX（SPL/BPL/SIL/DIL） | D G R |
| `add/sub/and/or/xor/cmp/test r,r` | `add/sub/and_/or_/xor_/cmp/test` | `01/29/21/09/31/39/85 /r`，REX.W | D G R |
| `add/sub/and/or/xor/cmp r, imm8/imm32` | `addImm/subImm/andImm/orImm/xorImm/cmpImm` | `83 /ext ib`（可放 int8）或 `81 /ext id`（符号扩展） | D G R |
| `test r, imm32` | `testImm` | `F7 /0 id`（符号扩展） | D G R |
| `imul r, r/m` | `imul(dst, src)` | `0F AF /r`；dst *= src | D G R |
| `imul r, r/m, imm8/imm32` | `imul(dst, src, imm)` / `imulImm` | `6B /r ib` 或 `69 /r id` | D G R |
| `cqo` / `cdq` | `cqo` / `cdq` | `48 99` / `99`；分别符号扩展到 RDX:RAX / EDX:EAX | D G R |
| `idiv r` / `div r` | `idiv` / `div` | `F7 /7` / `F7 /6`，REX.W；RAX=商, RDX=余数 | D G R |
| `neg/not/inc/dec r` | `neg/not_/inc/dec` | `F7 /3,/2`；`FF /0,/1`，REX.W | D G R |
| `shl/shr/sar r, imm8` | `shlImm/shrImm/sarImm` | `C1 /4,/5,/7 ib`（总是 imm8 形式，count=1 也用 C1） | D G R |
| `shl/shr/sar r, cl` | `shlCl/shrCl/sarCl` | `D3 /4,/5,/7` | D G R |
| `jmp rel32` | `jmp` / `b` | `E9 cd`；前向/后向/负位移 | D G R |
| `jcc rel32` | `jcc(c, label)` / `bcond` | `0F 80+cc cd`；全部 16 条件 | D G R |
| `call rel32` | `call` | `E8 cd` | D G R |
| `jmp r` / `call r` | `jmpReg` / `callReg` | `FF /4` / `FF /2`；REX.B 支持 R8-R15 | D G R |
| `ret` | `ret` | `C3` | D G R |
| `push r` / `pop r` | `push` / `pop` | `50+rd` / `58+rd`；R8-R15 加 REX.B | D G R |
| `syscall` | `syscall` | `0F 05` | D G R |
| `setcc r8` | `setcc(c, reg)` | `0F 90+cc /0`；全部 16 条件；低字节 4..7 强制 REX | D G R |
| `cmovcc r, r` | `cmov(c, dst, src)` | `REX.W 0F 40+cc /r`；全部 16 条件 | D G R（运行时抽测 4 项：L/G、普通/扩展寄存器） |
| `nop` / `int3` / `ud2` | `nop`/`int3`/`ud2` | `90` / `CC` / `0F 0B` | D G（`nop` 在 layout.elf 执行；`ud2` 仅不可达路径） |
| 对齐填充 | `align(n, fill)` | 填充 `fill`（默认 0x90；0xCC 即 int3）到代码偏移的 2 的幂倍数 | D G |
| `sub rsp, imm32`（帧占位） | `emitFrameSubPlaceholder` / `patchFrameSub` | 固定 7 字节 `48 81 EC id`，发射后回填 | D G R |

### 4.2 SSE 标量 double

| 指令 | API | 形式与备注 | 验证 |
|---|---|---|---|
| `movq xmm, r64` | `movqToXmm` | `66 REX.W 0F 6E /r`；清零 xmm 高 64 位 | D G R |
| `movq r64, xmm` | `movqFromXmm` | `66 REX.W 0F 7E /r`（xmm 在 reg 字段） | D G R |
| `movsd xmm, xmm` | `movsd(dst, src)` | `F2 0F 10 /r`；复制低 64 位并清零高 64 位 | D G R |
| `movsd xmm, m64` | `movsd(xmm, Mem)` | `F2 0F 10 /r` | D G R |
| `movsd m64, xmm` | `movsd(Mem, xmm)` | `F2 0F 11 /r` | D G R |
| `addsd/subsd/mulsd/divsd` | `addsd/subsd/mulsd/divsd` | `F2 0F 58/5C/59/5E /r`；dst op= src | D G R |
| `sqrtsd` | `sqrtsd(dst, src)` | `F2 0F 51 /r` | D G R |
| `ucomisd` | `ucomisd(lhs, rhs)` | `66 0F 2E /r`；置 ZF/PF/CF，见 §4.5 | D G R |
| `cvtsi2sd xmm, r64` | `cvtsi2sd` | `F2 REX.W 0F 2A /r`，有符号 64 位整数→double | D G R |
| `cvttsd2si r64, xmm` | `cvttsd2si` | `F2 REX.W 0F 2C /r`，double→有符号 64 位，向零截断 | D G R |
| `xorpd` | `xorpd(dst, src)` | `66 0F 57 /r`（128 位异或；符号翻转） | D G R |
| `andpd` | `andpd(dst, src)` | `66 0F 54 /r`（128 位与；清符号位） | D G R |
| `roundsd`（**SSE4.1**） | `roundsd(dst, src, RoundMode)` | `66 0F 3A 0B /r ib`；mode 0=最近偶数、1=向下、2=向上、3=截断 | D（4 模式 + 扩展寄存器）G（floor/trunc）R（全部模式） |

### 4.3 数据 / 标签 / fixup / ELF API

| API | 要点 | 验证 |
|---|---|---|
| `newLabel/bind/dataBind/here/dataHere` | 标签命名空间、偏移跟踪；`here`/`dataHere` 为字节偏移 | G（含直接断言） |
| `addString` | H 字符串：u64 长度头 + 字节 + NUL，8 对齐，字符在 label+8 | G E R（hello/layout/prog） |
| `addBytes`/`addGlobal`/`addQword`/`dataDword`/`dataQword`/`dataAlign` | 8 对齐/原始字节/qword/LE 追加/对齐填充 | G E R（addQword 双精度常量、全局数组） |
| `emitFrameSubPlaceholder`/`patchFrameSub` | 7 字节固定长度占位，回填 imm32，前缀校验 | D G R（`fn_sum_frame`） |
| `buildElf(entry, loadBase, pageAlign)` | 头部/phdr/布局/fixup 回填/空数据/入口偏移/自定义 2 MiB 对齐/多次重建/错误路径 | G E R（4 夹具 + qemu） |
| `invertCond`/`swapCond` | 条件取反/交换左右操作数后的等价条件 | G |

### 4.4 编码选择速查（维护者用）

* ALU reg-reg 统一用 `r/m, r` 形式（`01/29/21/09/31/39/85`），ModRM.reg=源、rm=目的；`mov` 用 `89`/`8B`，`lea` 用 `8D`；`test`/`cmp` 的操作数顺序为 Intel 顺序（`lhs-rhs`）。
* 立即数：ALU 用 `83`（imm8）优先，否则 `81`；`mov r64, imm32` 用 `C7 /0`；`test` 用 `F7 /0`；`imul` 用 `6B`/`69`；移位立即数固定 `C1`（不优化为 `D1`）；`mov r32, imm32` 用 `B8+rd`。
* 分支固定 rel32：`jmp E9`、`jcc 0F 8x`、`call E8`（不做 short rel8 松弛）；`align` 用单字节 `fill` 重复。
* 间接跳转/调用：`jmp/call r64` 为 `FF /4`、`FF /2`（无 REX.W，与 GNU as 一致）；`push/pop r` 为 `50+rd`/`58+rd`。
* 条件指令：`setcc 0F 90+cc`，`cmov 0F 40+cc`（REX.W），`jcc 0F 80+cc`。均为条件码值直接相加。
* SSE：`movq` 用 `66 REX.W 0F 6E/7E`；`movsd` 用 `F2 0F 10/11`；算术 `F2 0F 5x`；`ucomisd`/`xorpd`/`andpd`/`roundsd` 用 `66` 前缀；`cvtsi2sd`/`cvttsd2si` 用 `F2 REX.W 0F 2A/2C`。
* 8 位操作数的 REX 规则：低字节 4..7 只有在没有 REX 时才是 AH/CH/DH/BH；编码器在 `setcc`/`strb` 对 4..7 强制发 REX（`0x40` 或带扩展位），在 `movzx8`/`movsx8` 中因 `REX.W=1` 天然有 REX，故一律按 SPL/BPL/SIL/DIL 语义处理。

### 4.5 浮点比较、取负/绝对值与舍入（未来后端必读）

**`ucomisd lhs, rhs` 置位规则**（按 Intel 语义，`lhs-rhs`）：

| 关系 | ZF | PF | CF | 可直接用的 `setcc`/`jcc` 条件 |
|---|---|---|---|---|
| `lhs > rhs`（有序） | 0 | 0 | 0 | `A`(CF=0,ZF=0)、`AE`(CF=0)、`NE` |
| `lhs < rhs`（有序） | 0 | 0 | 1 | `B`(CF=1)、`BE`、`NE` |
| `lhs == rhs` | 1 | 0 | 0 | `E`、`AE`、`BE` |
| 无序（任一为 NaN） | 1 | 1 | 1 | `P`、`E`、`B`、`BE` 均为真；`A`、`AE`、`NP` 为假 |

**重要**：NaN 时 `E`/`B`/`BE` 原始标志均为真，因此：

* C 风格有序 `<`：`ucomisd(b, a); setcc(A, r)`（或 `ucomisd(a,b); jb unordered...` 需再判 `P`）；`A` 在无序时为假，且交换操作数后 `A` 等价于 `a < b`。
* C 风格有序 `<=`：`ucomisd(b, a); setcc(AE, r)`。
* C 风格有序 `>`：`ucomisd(a, b); setcc(A, r)`；`>=`：`ucomisd(a, b); setcc(AE, r)`。
* C 风格 `==`：需 `E && NP`（或先 `jcc(P, notEqual)` 再 `jcc(E, equal)`）；`!=` 用 `NE || P`（例如 `jcc(P, ne); jcc(NE, ne)`），不能只用 `setne`（NaN 时 ZF=1 使 NE 为假，而 C 中 `NaN != x` 为真）。
* `prog.elf` 中已对 2.5/1.25/2.5/NaN 的这些原始标志行为及有序 `<` 惯用法逐一断言（`checks` 列表可见）。

**`fneg` / `fabs`（任务建议的 `xorpd`/`andpd` 方案）**：编码器不隐藏常量池，推荐序列：

```
; 准备一次（可在函数 prologue 或需要时）：
movImm(R11, 0x8000000000000000)   ; 或从 data 中 addQword 的常量
movqToXmm(XMM15, R11)              ; 高 64 位被清零
movImm(R11, 0x7FFFFFFFFFFFFFFF)
movqToXmm(XMM14, R11)              ; 高 64 位为 0
; -x（就地）：xorpd(XMM0, XMM15);   ; XMM0 ^= sign mask（低 64 位翻符号，高 64 位保持 0）
; |x|（就地）：andpd(XMM0, XMM14);   ; XMM0 &= 0x7fff...（清符号，高 64 位保持 0）
; 若要拷贝并取负：movsd(XMM1, XMM0); xorpd(XMM1, XMM15);
```

掩码也可以用 `addQword(bits)` + `movsd(XMM15, Mem::ripSym(maskLabel))`（`movsd` 会清零高 64 位；`xorpd`/`andpd` 是 128 位操作，必须保证高 64 位掩码为 0 或高 64 位本身为 0）。`prog.elf` 用 `addQword` + `movsd` 加载 0x8000.../0x7fff... 并验证 `4.0 → -4.0 → 4.0`。

**舍入**：`roundsd` 为 SSE4.1 指令（非基线 SSE2）。`RoundMode::Floor/Ceil/Trunc` 分别对应现有 AArch64 后端的 `frintm/frintp/frintz`，`Nearest` 为“最近偶数”。现有 native 后端的 `round()` 使用 AArch64 `frinta`（half away from zero，C `round` 语义），**本模块没有提供 `frinta` 语义封装**；若未来 x86 后端要精确实现 C `round`，需要额外的分支/修正序列或运行时辅助函数（见 §6），不能直接用 `roundsd Nearest` 代替。

### 4.6 AArch64 → x86-64 移植映射（现有 `native_codegen.cpp` 用到的模式）

| AArch64 API/指令 | x86-64 建议 |
|---|---|
| `movz/movk/movImm(rd, imm)` | `movImm(reg, imm)`（常量选择；注意长度可变） |
| `mov(rd, rm)` | `mov(dst, src)` |
| `add(rd,rn,rm)` / `addi(rd,rn,imm)` | `add`（先安排 dst=rn）；`addImm`；三操作数需先拷贝 |
| `sub` / `subi` | `sub` / `subImm` |
| `mul(rd,rn,rm)` | `imul(dst, src)`（低 64 位语义与 `mul` 相同） |
| `sdiv/udiv` + `msub`（取商/余数） | `cqo; idiv(src)`（RAX 商、RDX 余）或清零 `RDX; div(src)`；余数在 RDX；**先判除零**，必要时判 `INT64_MIN / -1` |
| `and_/orr/eor/mvn` | `and_/or_/xor_/not_` |
| `lslv/lsrv/asrv` | 计数放 `RCX` 后 `shlCl/shrCl/sarCl`（或常量用 `shlImm/shrImm/sarImm`）；**先按 H 语义检查 count < 64**（x86 自动 mod 64） |
| `cmp/cmpi` + `cset` | `cmp/cmpImm` + `setcc(c, reg)` + `movzx8(reg, reg)`（得 64 位 0/1） |
| `csel(rd,rn,rm,cond)` | 需要 0/1 选择时可用 `cmov` + 预置/拷贝，或分支；`cmov(c,dst,src)` 仅“条件为真则搬移” |
| `b` / `bl` / `bcond` / `cbz` / `cbnz` | `jmp`（或 `b`）/ `call` / `jcc` / `test reg,reg`+`jcc(E/NE, ...)`（`test` 不破坏寄存器） |
| `ret` / `svc` / `brk` | `ret` / `syscall` / `ud2` 或 `int3` |
| `ldr/str`（[rn+off]） | `ldr`/`str` 或 `mov`+`Mem::at`；`ldr(rt, rn, off)`/`str(rt, rn, off)` 参数顺序与 AArch64 一致 |
| `ldur/stur`（负偏移） | 同 `ldr/str`，自动 disp8（RBP/R13 特例自动处理） |
| `ldrReg/strReg`（[rn+rm*8]） | `mov(rt, Mem::indexed(rn, rm, 8))` / `mov(Mem::indexed(rn, rm, 8), rt)` |
| `ldrb/strb` | `ldrb/strb`（字节零扩展载入 / 低字节存储） |
| `stpPre/ldpPost`（保存/恢复寄存器对） | `push/pop`（成对调用保持 16 字节栈对齐）或 `subImm(RSP, ...)` + `mov` 到 `[RSP+off]`；RBP/RBX/R12-R15 为 callee-saved（若遵循 SysV） |
| `movAbs(rd, sym)` | `movAbs(reg, sym)`；若数据在 ±2 GiB 内可改用 `leaSymbol`/`movSymbol` 更短 |
| `fmovDX/fmovXD`（D↔X 位传递） | `movqToXmm(xmm, gpr)` / `movqFromXmm(gpr, xmm)` |
| `fadd/fsub/fmul/fdiv/fsqrt` | `addsd/subsd/mulsd/divsd/sqrtsd` |
| `fneg/fabs` | `xorpd`/`andpd` + 掩码 XMM（§4.5） |
| `fcmp` + `cset` | `ucomisd` + `setcc`/`jcc`，**注意 NaN 与有序比较**（§4.5） |
| `scvtf` / `fcvtzs` | `cvtsi2sd` / `cvttsd2si` |
| `frintm/frintp/frintz`（floor/ceil/trunc） | `roundsd(..., Floor/Ceil/Trunc)`（SSE4.1，见风险） |
| `frinta`（round half away） | 无直接指令；需辅助序列/运行时（见 §6） |
| `emitFrameSubPlaceholder`/`patchFrameSub` | 同名 API（7 字节 `sub rsp, imm32`） |
| `movz(X0, 0)` 等零值 | `movImm(reg, 0)`（`mov r32,0`，不破坏 flags） |

---

## 5. 验证方法与结果

### 5.1 反汇编验证：152 个用例 / 251 条指令

`x64_selftest.cpp` 的 `buildCases` 用 `x64::Asm` 发射 152 个小型代码块（覆盖 §4 每一行 API 的正常/边界/扩展寄存器/特殊寻址形式），并附带 **Intel 语法预期文本**（逐条指令）。关键设计：

* 所有用例连续发射到同一个 `Asm`，在导出前调用 `buildElf("_cases_entry")` 真实回填全部 fixup，因此 `jmp/jcc/call` 的 rel32 与 RIP 相对符号位移是**真实计算后的字节**；反汇编在基址 0 上观察，分支目标即标签在 blob 内的偏移，RIP 操作数显示原始 disp32（预期文本用 `target_offset - next_instruction_offset` 计算，支持负位移）。
* 期望文本用 Intel 语法书写（与 API 操作数顺序一致）。Python 对 objdump/capstone/期望文本统一做规范化后再精确比较：去 `# target` 注释、去 `<...>` 注解、小写、去空白（逗号/指针/操作数间）、把 `0x...`/十进制按有符号 64 位规范成十进制（因此 objdump 的 `0xfffffffffffffffb` 与 capstone 的 `-5` 等价）、折叠 `+-`、去掉 SIB scale 1（objdump 显示 `*1`，capstone 不显示）、去掉 `[reg+0]` 零位移（objdump 显示 `+0x0`，capstone 省略）。
* **GNU objdump**：`x86_64-linux-gnu-objdump -D -b binary -m i386:x86-64 -M intel cases.bin`。按指令起始地址映射到各用例区间，要求数量、起始偏移与规范化文本全部匹配。
* **capstone**（可选第二反汇编器）：以 `CS_ARCH_X86/CS_MODE_64` 线性反汇编 `cases.bin`，额外检查**精确指令边界**——每个用例区间必须从 `offset` 开始、被完整覆盖到 `offset+size`、无跨用例指令；并检查全长无解码间隙。
* 独立模式实测：objdump-only、capstone-only 均 251/251 通过；两者同时可用时分别比对（等价于互相交叉验证）。
* 152 个用例包含全部 16 个 `jcc`、16 个 `setcc`、16 个 `cmov` 条件、4 个 `roundsd` 模式、全部 SIB/REX/位移特例、全部 `movImm` 分支、前向/后向分支与负位移、负/正 RIP 位移、`frame` 占位回填等。预期文本与规范化代码见 `tests/tools/x64_selftest.py`（`canon()`）。

### 5.2 C++ 结构测试：290 项

`/tmp/x64_selftest` 不依赖外部工具即可运行 290 项断言，覆盖：

* **金字节**：100 条核心指令/编码的精确十六进制（如 `mov rax,rbx`=`4889d8`、`mov rax,[r8+r9*8+0x10]`=`4b8b44c810`、`mov rax,[r9*8+0x10]`=`4a8b04cd10000000`、`mov rax,[r11+r12*4+7]`=`4b8b44a307`、`lea r10,[r11+r12*4+7]`=`4f8d54a307`、`mov r9,INT32_MIN`=`48c7c1...` 等；另有 `movImm` 三种形态、`movzx/movsx/strb` 的 SPL/DIL/R8B 规则、所有 SSE 编码）。
* **数据布局**：`addString` 长度头/字节/NUL/8 对齐/自动标签、`addBytes` 8 对齐、`addGlobal` 小端、`addQword`、`dataBind`/`dataDword`/`dataQword`、`dataAlign` 0 填充、`here`/`dataHere`/`newLabel` 唯一性、非法对齐抛异常。
* **ELF 字段与段**：逐字段校验 ELF 头（magic/class/data/type/machine/version/entry/phoff/shoff/flags/ehsize/phentsize/phnum/shentsize/shnum/shstrndx）、两个 phdr 的 type/flags/offset/vaddr/paddr/filesz/memsz/align、offset 与 vaddr 模 `p_align` 同余、文件/内存不重叠、入口在 RX 段内、代码与数据载荷逐字节一致；校验无 PT_INTERP（两个 phdr 均为 PT_LOAD）。
* **fixup 回填**：对同一份代码中的 `call`、`jmp`、`jcc`、`leaSymbol`、`movSymbol`、`movSymbolStore`、`movsd` RIP、`movAbs`（数据与代码目标）逐一按公式解码镜像字段验证；随后用 `loadBase=0x10000000` 二次 `buildElf`，验证绝对地址被重新回填而 rel32 位移不变、第一次的 `Image` 字节不受影响。
* **特殊布局**：入口在代码偏移 1；无数据代码段（RW 段 filesz/memsz=1、payload 字节为 0、`dataSize=0`）；`pageAlign=0x200000`、`loadBase=0x20000000`（2 MiB 对齐布局、p_align、跨 2 MiB 段间隙的 RIP 位移与 movAbs 回填）。
* **错误路径**：缺失/数据/越界/空代码入口、未定义符号、分支到数据标签、RIP rel32 越界（`pageAlign=4 GiB`）、非法 `pageAlign`/`loadBase`、非法寄存器/XMM/条件码、各类非法 `Mem`、空标签、`align`/`dataAlign` 非法、`patchFrameSub` 错误、`roundsd` mode 4、空 symbol；异常类型精确匹配 `invalid_argument`/`runtime_error`。
* **其他**：`align` NOP/INT3 填充与对齐 no-op、帧占位回填、`invertCond`/`swapCond`。

ASan+UBSan 构建运行全部 290 项检查与夹具构建无任何报告（退出码 0）；`-Wall -Wextra -Wpedantic -Wshadow` 编译 `src/x64.cpp` 与测试驱动零警告。

### 5.3 ELF 夹具、`readelf` 与 qemu 运行

`x64_selftest.cpp` 生成 4 个 ELF 夹具，`x64_selftest.py` 对每个夹具做三层验证：

1. **独立 ELF 解析器**（纯 Python `struct`）：逐字段校验 ELF 头/两个 phdr/文件大小/段重叠/同余/入口范围/RW 段非空；按 manifest 中的布局元数据（`loadBase`、`pageAlign`、`codeFileOffset`、`dataFileOffset`、标签偏移）重新推导并核对；校验 `strings` 中每个 H 字符串的 u64 长度头、字节、NUL、8 对齐；校验全文件 `readelf -h -l` 文本（x86-64、EXEC、entry、恰好 2 个 LOAD、R E 与 RW、无 INTERP）。
2. **capstone ELF 代码检查**：在真实 `codeBase` 反汇编整个代码段，要求字节精确解码无间隙，并验证 **41 个 RIP 相对内存操作数**的运行时目标地址全部落在代码段或数据段范围内（独立验证 ELF 级 RIP fixup 回填）。
3. **qemu 运行**（可选，自动探测；`--no-qemu` 可跳过）：`chmod +x` 后执行，比较 stdout 与退出码；若退出码落在 `checks` 范围（1..195），自动把失败检查名打印出来。

| 夹具 | 布局/特性 | 运行时预期 | 结果 |
|---|---|---|---|
| `minimal.elf` | 无数据；默认 `loadBase=0x400000`/4 KiB 页；纯 `syscall` | stdout `""`，exit 5 | ✅ exit=5, stdout `''` |
| `hello.elf` | 默认布局；`addString("Hello, x86-64!\n")` + `movAbs` 取数据地址 + `movSymbol` 读长度 + `write`/`exit_group`；含不可达 `ud2`；代码 47 B，数据 24 B | stdout `"Hello, x86-64!\n"`，exit 42 | ✅ exit=42 |
| `layout.elf` | 自定义 `loadBase=0x10000000`、`pageAlign=0x10000`（64 KiB）、入口在代码偏移 1；`leaSymbol`/`movSymbol`/`movSymbolStore` 跨 64 KiB 段间隙访问 H 字符串与全局 `g_value`（`dataBase=0x10020000`）；代码 89 B，数据 32 B | stdout `"layout-ok\n"`，exit 9 | ✅ exit=9 |
| `prog.elf` | 默认布局；自检程序，代码 6779 B、数据 168 B；**195 个运行时检查**（见下） | stdout `"ok\n"`，exit 0 | ✅ exit=0 |

**`readelf` 证据**（实际输出摘录）：

```
$ readelf -h -l /tmp/x64cases/hello.elf
  Type:                              EXEC (Executable file)
  Machine:                           Advanced Micro Devices X86-64
  Entry point address:               0x401000
  Number of program headers:         2
  LOAD  0x0000000000000000 0x0000000000400000 0x0000000000400000
        0x000000000000102f 0x000000000000102f  R E    0x1000
  LOAD  0x0000000000002000 0x0000000000402000 0x0000000000402000
        0x0000000000000018 0x0000000000000018  RW     0x1000
```

`hello.elf` 代码（`objdump -D -b binary -m i386:x86-64 -M intel --adjust-vma=0x401000`，对代码切片）——可见 `movAbs` 指向数据标签地址 `0x402000`、`addImm 8` 指向 H 字符串字符、`movSymbol` 生成的 RIP 相对读取解析到 `0x402000`（长度头）：

```
401000: b8 01 00 00 00       mov    eax,0x1
401005: bf 01 00 00 00       mov    edi,0x1
40100a: 48 be 00 20 40 00 00 00 00 00  movabs rsi,0x402000
401014: 48 83 c6 08          add    rsi,0x8
401018: 48 8b 15 e1 0f 00 00 mov    rdx,QWORD PTR [rip+0xfe1]  # 0x402000
40101f: 0f 05                syscall
401021: b8 e7 00 00 00       mov    eax,0xe7
401026: bf 2a 00 00 00       mov    edi,0x2a
40102b: 0f 05                syscall
40102d: 0f 0b                ud2
```

`hello.elf` 数据段（`dataFileOffset=0x2000`）：`0f 00 00 00 00 00 00 00`（u64 长度 15）`Hello, x86-64!\n 00`。

`layout.elf` 代码（`--adjust-vma=0x10010000`）——入口偏移 1、RIP 相对跨 64 KiB 段间隙到 `0x10020000`、全局 `g_value` 在 `0x10020018`、条件跳转目标正确：

```
10010000: 90                    nop
10010001: b8 01 00 00 00       mov    eax,0x1
10010006: bf 01 00 00 00       mov    edi,0x1
1001000b: 48 8d 35 ee ff 00 00 lea    rsi,[rip+0xffee]       # 0x10020000
10010012: 48 83 c6 08          add    rsi,0x8
10010016: 48 8b 15 e3 ff 00 00 mov    rdx,QWORD PTR [rip+0xffe3] # 0x10020000
1001001d: 0f 05                syscall
1001001f: 48 8b 05 f2 ff 00 00 mov    rax,QWORD PTR [rip+0xfff2] # 0x10020018
10010026: 48 83 c0 01          add    rax,0x1
1001002a: 48 89 05 e7 ff 00 00 mov    QWORD PTR [rip+0xffe7],rax # 0x10020018
10010031: 48 8b 3d e0 ff 00 00 mov    rdi,QWORD PTR [rip+0xffe0] # 0x10020018
10010038: 48 39 f8             cmp    rax,rdi
1001003b: 0f 84 0c 00 00 00    je     0x1001004d
...
```

（`layout.elf` 入口 `0x10010001` 直接证明非零入口偏移、64 KiB 对齐和 RIP 相对回填在真实加载地址下正确；qemu 运行通过。）

**`prog.elf` 的 195 个运行时检查**（每项在执行前把唯一 id 装入 R14，失败路径 `exit_group(id)` 退出；因此失败会通过 qemu 退出码精确定位到 manifest `checks` 列表中的描述）：

* `movImm` 各形态（0、`0xffffffff` 零扩展、-1、INT32_MIN 符号扩展、INT64_MIN、movabs、r8d、r15）；`mov32`/`mov32Imm` 零扩展；`movzx8`/`movsx8`/`movsx32` 与字节内存符号扩展；`movLoad`/`movStore`/`ldr`/`str` 别名。
* 整数 ALU：`add/sub/and/or/xor/cmp/test` 全部 reg/imm 变体、`imul` 2/3 操作数与 `imulImm`、`neg/not/inc/dec`、`shl/shr/sar` 立即数与 CL 形式（含负数算术右移）、`cqo`/`cdq`、`idiv` 正负商余、无符号 `div`、`test`/`cmpImm` 标志。
* **全部 16 个条件码**：`jcc` 每个条件各测“成立”“不成立”（37 项，含溢出、无符号/有符号边界、奇偶、相等）；`setcc` 对同样 37 组操作数验证 0/1；`cmov` 成立/不成立/扩展寄存器（4 项）。
* 内存与数据：RIP 读/写全局 `g_counter`、SIB `[base+index*8]` 读/写 `g_arr`、`movAbs` 取 `g_arr` 地址、`lea` 地址、`movLoad`/`movStore`、H 字符串长度/字节/索引字符、`strb`/`ldrb` 索引写读（AL/R8B/DIL）、`RSP` 相对 `str/ldr`。
* 调用与栈：递归 `fn_fact_rec(6)=720`、`push/pop` 保持调用者 RBX、使用帧占位回填与 `ldr/str` 局部变量的 `fn_sum_frame(10)=55`、`push/pop r15→r12`、`leaSymbol` 取代码地址 + `callReg`、`jmpReg` 尾调用、`jmp` 跳过毒指令。
* SSE2 double：`addsd/subsd/mulsd/divsd/sqrtsd`（经验证为精确整数值后 `cvttsd2si` 检查）、`cvtsi2sd`/`cvttsd2si` 往返（正负）、`movqToXmm`/`movqFromXmm`（扩展寄存器 XMM8/R9/R10）、`movsd` reg-reg、`movsd` 栈槽存取、`xorpd` 取负（4.0→-4.0）、`andpd` 取绝对值（-4.0→4.0）、`ucomisd` 对 2.5/1.25/2.5/NaN 的 `A/B/AE/E/BE/P/NP` 标志与有序 `<` 惯用法（19 项：16 项原始标志 + 3 项有序 `<`）、`roundsd` 四个模式对 2.5/-2.5/3.5 的结果（9 项）。

### 5.4 覆盖审计

* 所有**已实现的指令发射方法**都在 153 个反汇编用例或 ELF/结构测试中出现并被验证；所有公开 API 至少被一个测试调用。
* 运行时覆盖（qemu）：整数/控制/内存/字符串/调用/栈/SSE2/roundsd 的主要语义；`int3` 仅用于对齐填充（不执行）、`ud2` 仅不可达路径、`cdq` 验证了 EDX→RDX 的零扩展行为、`align` 仅结构/反汇编验证。
* 未在 qemu 中直接执行的组合：`pageAlign=0x200000` 仅结构测试（64 KiB 在 qemu 中运行）；`Branch32` 越界（需 >2 GiB 代码，无法在测试中构造；同一范围检查代码路径已由 `Rip32` 越界测试覆盖）；`align` 填充区未执行；`setcc`/`strb` 的 SPL/BPL 仅反汇编验证（R8B/DIL 有运行时验证）。

---

## 6. 未实现项、已知限制与风险

### 6.1 指令 / 编码范围（明确未实现）

* **16 位操作数**（`movzx16`、16 位 ALU/加载/存储等）；也不支持 **AH/CH/DH/BH** 高字节寄存器（字节操作数只能寻址低字节；RSP/RBP/RSI/RDI 低字节经 REX 编码为 SPL/BPL/SIL/DIL）。
* **32 位 ALU/移位/乘除/条件移动/加载存储**：仅 `mov32`/`mov32Imm`/`movsx32` 与 `strb`/`ldrb`/`movzx8`/`movsx8` 等跨宽度形式；没有 `add32`、`mov r32, [mem]`、`mov [mem], r32`、`movd` 等。Hydrogen 当前原生后端全部值槽为 8 字节，故不影响主路径；若未来需要 32 位位运算/窄类型再补。
* **内存操作数形式的 ALU/移位/乘法/除法/inc/dec/neg/not**：`add/sub/and/or/xor/cmp/test/imul/idiv/div/...` 仅支持寄存器操作数；没有 `add [mem], reg`、`imul reg, [mem]` 等（`mov`/`lea`/`ldrb`/`strb`/`movsd` 及符号 RIP 形式可用内存操作数）。
* **SSE/AVX**：仅标量 double 的 SSE2 子集 + 1 条 SSE4.1 `roundsd`；没有 128 位向量加载/存储（`movaps`/`movdqu`）、打包运算、`minss/maxss/minsd/maxsd`、`comisd`、`cvtsd2si`/`cvtsi2sd` 32 位形式、`movd`、`movapd`、`pxor`、`andps`/`orps`、AVX/AVX-512、float32、FMA；没有 `frinta`（C `round`）语义封装、`fneg`/`fabs` 语义封装（用 §4.5 的 `xorpd`/`andpd` 序列）。
* **字符串/原子/系统指令**：无 `rep movsb`/`stos`、`cpuid`/`rdtsc`、`int`/`iret`、`enter`/`leave`、`lahf`/`sahf`、`bswap`、BMI/`popcnt`/`tzcnt`（原子操作仅有内存目标 `xchg`（隐含 LOCK）与 `lock cmpxchg`；见 §5 的 `xchg`/`lock cmpxchg` 用例与 `atomic.elf`）。
* **短分支/分支松弛**：`jmp/jcc/call` 固定 rel32（无 rel8 短跳），代码体积略大；`align` 仅单字节填充（无多字节 NOP）；无自动 short jump 优化。
* **外部符号/动态链接**：不支持 `extern` 标签、重定位、PLT/GOT、共享库、PIE；只能全部代码+数据在同一个 `Asm` 内自包含（与现有 ARM64 原生后端一致）。`movAbs` 只能指向本 `Asm` 内标签。

### 6.2 ELF 限制

* 无 section header（`e_shoff=0`）；`objdump -d` 不能直接反汇编 ELF 文件（需按文件偏移切出代码段后用 `-b binary`，或使用 readelf/gdb/qemu；测试即如此做）。无符号表/调试信息。
* 仅 `ET_EXEC` 固定地址、非 PIE；`loadBase` 必须页对齐，且在真实 Linux 上应高于 `mmap_min_addr`（默认 0x10000，常见用 0x400000）。不能加载到与其他映射冲突的地址。
* **无 PT_GNU_STACK**：仅两个 `PT_LOAD`（与 `a64` 模块一致，也满足任务“至少两个 PT_LOAD、无 PT_INTERP”）。某些内核/安全配置下缺少 PT_GNU_STACK 会被视为可执行栈或产生告警；若未来有需要，可增加一个 `PT_GNU_STACK`（`PF_R|PF_W`）程序头（需同步更新测试对 `e_phnum` 的断言）。qemu 下运行正常。
* 第一段 `PT_LOAD` 同时映射 ELF 头和代码（R|X，`offset=0`）；这是小型自包含静态 ELF 的常见做法（类似 `ld -N`），但不如“头 R、代码 RX、数据 RW”三段布局“现代”；任务要求至少两个 `PT_LOAD`，当前实现保持简单。若未来需 W^X 严格或内核校验，可扩展为 3 段。
* 空数据时 RW 段保留 1 字节 0（`Image::dataSize=0` 仍表示逻辑大小）；若严格需要 filesz=0 可调整，但某些加载器对零长 PT_LOAD 不友好，故保留 1 字节。
* `pageAlign` 必须是 2 的幂且 ≥ 4 KiB；`loadBase % pageAlign == 0`。极大 `pageAlign`（如 >2 GiB）可能让 RIP rel32 越界（`buildElf` 会抛 `runtime_error`，不会生成坏镜像；已在测试中覆盖）。
* 无 `e_flags`/ABI 版本扩展；不设置 `PT_NOTE`/build-id。

### 6.3 语义 / 集成风险（未来后端必须处理）

* **除零与溢出**：x86 `idiv`/`div` 除零触发 `#DE`（SIGFPE），而现有 AArch64 后端在 H 层先判除零并 `panic`；未来 x86 代码生成必须在 `idiv/div` 前显式检查除数（以及有符号 `INT64_MIN / -1` 溢出，x86 同样 `#DE`，AArch64 `sdiv` 返回 `INT64_MIN` 不陷阱——需按 H 语义决定是否守卫）。
* **移位计数**：x86 硬件对 64 位操作数把计数 mask 到 6 位（`count & 63`）；H 语义要求 count 在 0..63 否则 panic，未来后端必须显式 `cmpImm(count, 64); jcc(B, ok); panic`（或等价检查）。
* **NaN / `ucomisd`**：见 §4.5。原始 `E/B/BE` 在 NaN 时为真，直接照搬 AArch64 `fcmp+cset` 的写法可能产生与 C++ 参考后端不一致的 NaN 比较结果；H 的 `tests/native_probes/float_nan_compare` 等差分测试可用来核对。建议 x86 后端用统一辅助序列实现 H 比较（或分支处理 `P`）。
* **`round()` 语义**：`roundsd Nearest` 是 ties-to-even，不是 C `round` 的 ties-away-from-zero；未来实现 `round` 需要辅助序列/运行时（例如对 `|x|` 做 `trunc(|x| + 0.5)` 并修正边界，或专门处理半整数）或者扩展编码器提供常量池 + 宏。
* **`roundsd` 需要 SSE4.1**：所有 x86-64 CPU 基线保证 SSE2，但 SSE4.1 是 2008 年后（Nehalem）才普遍具备；若目标环境必须 SSE2 基线，`floor/ceil/trunc` 需要 SSE2 序列或运行时辅助函数。当前 `prog.elf` 在 qemu 上验证了 `roundsd`，但若部署到老 CPU 需评估或提供回退。编码器把 `roundsd` 标注为 SSE4.1 扩展。
* **标量 SSE 的高 64 位**：`addsd/subsd/...` 只写低 64 位、保留目标高 64 位；`movsd`/`movq` 载入会清零高 64 位；`xorpd/andpd` 是 128 位操作。只要按本模块约定用 `movsd`/`movq` 初始化 double 并用“高 64 位为 0”的掩码，行为一致；若直接用 `movaps`/内存 128 位非零高位则需自行保证。`prog.elf` 的掩码即用 `addQword`+`movsd` 加载。
* **`movImm` 长度可变**：若代码生成器依赖固定指令长度（如直接按偏移回填非占位指令），请使用 `emitFrameSubPlaceholder`/`patchFrameSub` 或已知形态的 `subImm`；分支长度固定（rel32）不随距离变化，因此不需要分支松弛。
* **`addImm` 等 32 位立即数符号扩展**：立即数只能是 `int32_t`；对 `uint64_t` 范围内的大常量（如 `0xFFFFFFFF`）不能直接作为 `addImm` 正数操作数（会被当作 -1 的符号扩展），应 `movImm` 到临时寄存器再 `add`。
* **标签唯一性**：`bind`/`dataBind` 对同名标签会覆盖（与 `a64::Asm` 相同），不自检重复；未来代码生成请继续用 `newLabel` 或保证唯一名称。`buildElf` 要求入口标签位于已发射代码内（空代码/末尾标签会抛异常），比 arm64 更严格。
* **`buildElf` 原地回填**：会修改 `Asm::code`；多次调用会按最新 `loadBase` 重填绝对地址，但 `Image.bytes` 是独立副本。若在 `buildElf` 之后继续追加指令/数据，旧 fixup 仍有效（偏移不变），但建议一次发射完再构建。
* **默认 `loadBase=0x400000`**：适合普通 Linux 用户态；若在受限环境（`mmap_min_addr`、地址冲突、容器）运行，请选择合适 `loadBase`（须页对齐）。
* **工具/CI**：`x64_selftest.py` 的反汇编验证依赖 x86-64 objdump 或 capstone；本仓库环境未内置交叉 binutils/qemu（本次放于 `/tmp/x64tools`，非仓库内容）。在 x86-64 主机上可直接 `apt-get install binutils`（宿主 objdump 自带 i386:x86-64）+ `pip install capstone`，甚至无需 qemu 即可原生运行夹具做更真实验证。无可用反汇编器时脚本会明确失败（不会假通过）。

---

## 7. 如何被未来 x86-64 原生后端集成

### 7.1 构建接入（待 lead 决定；本次未改）

本模块按任务约束保持独立，未加入 `Makefile`。集成时需要：

1. 将 `src/x64.cpp` 加入 `Makefile` 的 `SRCS`（或未来 x86-64 后端专用目标）；`HEADERS := $(wildcard src/*.hpp)` 会自动包含 `x64.hpp`。
2. 新增 `src/native_codegen_x64.*` / `src/native_runtime_x64.*`（或等价命名），包含 `x64.hpp` 并持有 `x64::Asm`；现有 `a64` 后端与 `x64` 可并存，按构建目标或运行时选择。
3. 端口 `emitNativeRuntime` 等纯机器码运行时（`h_rt_*` 标签、`_start`、`syscall` 调用约定）；建议与 H 语言值布局保持一致（8 字节槽、String `[ptr-8]=len`、Array `[0]=len,[8]=cap,[16..]`）。

### 7.2 调用约定与栈帧建议

* 建议采用 **System V AMD64 ABI**（纯 syscall 静态程序不依赖 libc，但遵循 ABI 便于推理/调试/未来调用 C）：整数/指针参数 `RDI, RSI, RDX, RCX, R8, R9`，返回值 `RAX`（第二返回值 `RDX`）；浮点参数/返回值 `XMM0..XMM7`/`XMM0`；callee-saved：`RBX, RBP, R12-R15`；caller-saved：`RAX, RCX, RDX, RSI, RDI, R8-R11`；**`call` 前 RSP 必须 16 字节对齐**（函数入口 RSP ≡ 8 mod 16）；`syscall` 参数 `RAX=号, RDI, RSI, RDX, R10, R8, R9`（注意第 4 参数是 R10，不是 RCX），返回值 `RAX`，CLOBBER `RCX, R11`。
* 也可以沿用现有 H 原生后端自定义约定（参数在 RAX/RDI/...、返回值 RAX、Float 位模式在 RAX 或 XMM0）；关键是运行时与代码生成器一致，并保存 callee-saved。现有 AArch64 代码生成使用 `X0..X7` 作为整数参数、`D0..D7` 作为浮点参数、`X0/D0` 返回、`X19..` 保存寄存器；若想机械移植，最简单的映射是“整数参数 RAX,RBX,RCX,RDX,RSI,RDI,R8,R9，浮点 XMM0..；返回值 RAX/XMM0；保留 RBX,RBP,R12-R15”，但需注意 `mul/imul`、`div`、移位对 RAX/RDX/RCX 的隐式占用会与参数寄存器冲突，建议直接采用 System V 的参数寄存器（RDI/RSI/RDX/RCX/R8/R9 + XMM0-7）并允许代码生成先求值到栈/临时寄存器再装载（现有 AArch64 代码生成正是先 push 再按 ABI 装载）。
* 栈帧模式（与现有 `emitPrologueAndParams` 对应）：
  ```
  push(RBP); mov(RBP, RSP);
  size_t at = emitFrameSubPlaceholder();   // 发射中暂不知道局部变量数
  ... 函数体；局部变量用 [RBP-8], [RBP-16] ... 的 mov/ldr/str ...
  mov(RSP, RBP); pop(RBP); ret();
  patchFrameSub(at, align16(slots*8));      // 与 arm64 的 frame 对齐策略一致
  ```
  注意 `patchFrameSub` 固定 7 字节，可安全后填；`subImm(RSP, imm)` 也可用，但会按 imm8/imm32 变长，不适合“先发射后回填”。
* 函数调用：现有 AArch64 代码生成把参数逐个求值后 push，再按寄存器 ABI 装载、`bl`、最后 `add sp`。x86 可直接用 `push/pop` 或 `subImm(RSP, n*8)` + 槽存取；调用前保持 RSP 16 字节对齐（例如按偶数个 8 字节槽分配）。保留 callee-saved 寄存器（若函数使用 RBX/R12-R15，需在 prologue 保存/恢复）。
* 运行时辅助函数：与 AArch64 相同用代码内标签 + `call`/`ret`；所有 `h_rt_*` 在同一 `Asm` 中发射，`buildElf` 统一回填 rel32，无需重定位。`_start` 可取 `argc/argv`（Linux 入口 RSP 指向 argc，8(RSP) 为 argv[0]…；注意 `_start` 入口 RSP 16 对齐），可存入全局 `addGlobal("h_argc")` 等。
* 除法/取模/移位/除零/溢出检查见 §6.3；建议把公共检查/panic 序列封装成代码生成辅助函数，避免各处遗漏。

### 7.3 数据、字符串、全局、数组

* H 字符串直接用 `addString(s)`，运行时取指针：`leaSymbol(reg, label)`（±2 GiB 内更短）或 `movAbs(reg, label)` + `addImm(reg, 8)`；读长度：`movSymbol(rdx, label)` 或 `mov(rdx, Mem::at(reg, 0))`（若 reg=长度头地址，则 `[reg-8]` 读长度、`[reg]` 读首字节，与 H 布局一致：`ptr` 指向字节、`[ptr-8]=len`）。`layout.elf`/`hello.elf` 两种取法都已验证。
* 全局：`addGlobal(name, initial)` 返回标签；读写用 `movSymbol/movSymbolStore`（RIP 相对，短）或 `leaSymbol` + `mov/ldr`/`str`。
* 数组（`[0]=len, [8]=cap, [16..]` 8 字节槽）与 arm64 `ldrReg/strReg` 对应：`mov(rt, Mem::indexed(base, index, 8))` / `mov(Mem::indexed(base, index, 8), rt)`；元素地址 `[base + index*8 + 16]` 用 `lea(dst, Mem::indexed(base, index, 8, 16))` 或先 `addImm(base, 16)`。`prog.elf` 已验证 SIB `[base+index*8]` 读写。
* 字节缓冲/字符串逐字节：`ldrb(dst, base, disp)` / `ldrb(dst, Mem::indexed(base, index, 1, disp))` 与 `strb`；`prog.elf` 验证了索引字节读写与 R8B/DIL 低字节。
* double 常量：`addQword(std::bit_cast<uint64_t>(v))` 得标签，用 `movsd(xmm, Mem::ripSym(label))` 加载；或用 `movImm(gpr, bits) + movqToXmm`。掩码（符号位/绝对值）见 §4.5。

### 7.4 分阶段落地建议

1. **最小里程碑**：把现有 `native_codegen.cpp` 的整数/控制/数组/字符串/调用子集移植到 `x64::Asm`（指令一一对应，见 §4.6），配一个 x86 版 `emitNativeRuntime`（`write/exit/panic/print_int/print_str/alloc/...`，用 `syscall`）；用 `tests/native/*.hydro` 在 x86-64 实机或 qemu 上做差分测试。
2. **浮点**：移植 `Float` 算术/比较/转换/打印。`floor/ceil/trunc` 用 `roundsd`（评估目标 CPU 是否要求 SSE2-only）；`round` 单独实现 ties-away；`min/max` 可用 `ucomisd` + 分支或 `setcc`+`cmov`（注意 NaN 语义与 `-0.0` 等边界，与 C++ 参考后端差分核对）。
3. **增强编码器（按需）**：若运行时移植需要 32 位操作/内存 ALU，可在 `x64.hpp/cpp` 增加对应发射器（本模块的内部 `emitInsn` 已处理 REX/SIB/位移，扩展成本低）；如需要 `movaps`/向量常量池、`PT_GNU_STACK`、section header、短分支松弛等也可在此层扩展；为 `fneg/fabs`/`frinta` 提供语义辅助或常量池机制。
4. **测试**：继续复用本模块的 `cases` + 夹具模式：每新增指令在 `buildCases` 加用例并写预期 Intel 文本；运行时语义在 `prog.elf` 加检查（利用 `checks` 失败 id）；同时与 C++ 参考后端跑 `tests/native` 差分测试（未来可在 x86-64 主机直接运行，不需 qemu）。
5. **构建/CI**：在 x86-64 主机上可用宿主 `objdump`/`readelf` 原生验证；在 ARM64 开发机按 §2.1 配置交叉 binutils 或 capstone；qemu 仅作为可选运行时验证。

---

## 8. 任务要求对照（验收清单）

| 任务要求 | 实现/验证 |
|---|---|
| 新增 `src/x64.hpp`、`src/x64.cpp`，不改范围外文件 | ✅ 仅新增 2 个源码文件 + `tests/tools/x64_*`；未改 Makefile/main/arm64/native_*/lsp/run_tests/docs，未运行 make |
| 寄存器 RAX..R15、RSP/RBP 等（8/16 位可选） | ✅ 16 个 GPR + XMM0-15；8 位低字节用于 `setcc`/`strb`/`movzx8`/`movsx8`；16 位未实现（明确列出） |
| `mov` imm64/reg-reg/load/store（disp8/disp32）/`lea`/`movzx/movsx` | ✅ `movImm`（三形态）、`mov`、`movLoad/movStore`、`ldr/str`、`lea`、`movzx8/movsx8/movsx32/mov32`；含 SIB 变址 |
| `add/sub/imul/idiv/div/neg/inc/dec/and/or/xor/not/shl/shr/sar/cmp/test` | ✅ 全部 64 位 reg/imm、2/3 操作数 imul、CL/imm 移位；验证见 §4.1/§5 |
| `cqo/cdq`；`setcc`；`jcc` rel32；`jmp`；`call`；`ret`；`push/pop`；`syscall`；对齐 | ✅ 全部 16 条件 setcc/jcc/cmov；NOP/INT3 填充；`ud2` |
| double：movq/基本 SSE2 算术/比较/转换/xorpd/andpd | ✅ `movqToXmm/movqFromXmm`、`movsd`、`addsd..sqrtsd`、`ucomisd`、`cvtsi2sd/cvttsd2si`、`xorpd/andpd`；另提供 SSE4.1 `roundsd`（风险见 §6.3）；`fneg/fabs` 用 xorpd/andpd 序列并在 prog.elf 运行验证 |
| 分支/绝对地址 fixup：`bind`、`b`、`call`、`bcond`、`movAbs`、`leaSymbol` 等 | ✅ `jmp/b`、`jcc/bcond`、`call`、`movAbs`、`leaSymbol`、`movSymbol`、`movSymbolStore`、符号 RIP `Mem`；rel32 自动计算 + 范围检查 |
| ELF64：`buildElf(entryLabel, loadBase)`，EM_X86_64=62，≥2 PT_LOAD（RX/RW），无 PT_INTERP，可配置对齐，`Image{bytes,entry,codeBase,dataBase}` | ✅ `buildElf(entry, loadBase=0x400000, pageAlign=0x1000)`；2×PT_LOAD（RX 头+代码、RW 数据）；无 INTERP；4 KiB 默认/可配 64 KiB、2 MiB；Image 含要求字段及偏移/大小扩展；readelf 4/4 通过 |
| 数据：`addString`（H 布局：长度头 u64+字节，字符在 label+8）、`addBytes`、`addGlobal`、`dataDword` 等 | ✅ 与 `a64` 完全一致的 H 布局；`addBytes/addGlobal/addQword/dataDword/dataQword/dataBind/dataAlign`；hello/layout/prog 运行验证 |
| 反汇编验证每条指令（objdump/capstone） | ✅ 152 cases / 251 条指令，objdump 与 capstone 双反汇编器比对，全部通过；独立模式均验证 |
| `readelf -h -l` 检查 ELF 产物（machine/entry/无 INTERP/段布局） | ✅ 4 个夹具：自有解析器 + readelf 文本双重校验；无 PT_INTERP；段偏移/地址/大小/对齐/入口/同余/不重叠 |
| 测试放 `tests/tools/`；测试命令写进报告 | ✅ `tests/tools/x64_selftest.cpp/.py`；命令见 §2；报告即本文件 |
| 报告：API、指令矩阵、验证方法与结果、未实现/风险、集成方式 | ✅ 本文 §3–§7 |
| 质量优先：每个实现指令都被反汇编验证 | ✅ 见 §4/§5.4 覆盖审计；`movAbs` 符号回填通过 ELF 结构解码 + 夹具运行验证，movabs 指令编码由 `movImm` 用例反汇编验证 |
| 不运行 `make`、不改主构建 | ✅ 全部测试独立 `g++` 编译到 `/tmp` |

---

## 9. 附：复现本报告证据的命令

```sh
# 1) 默认完整验证
X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py

# 2) 仅 C++ 结构测试 + 导出夹具
g++ -std=gnu++20 -O1 -Isrc tests/tools/x64_selftest.cpp src/x64.cpp -o /tmp/x64_selftest
/tmp/x64_selftest --dump /tmp/x64cases

# 3) readelf 验证
readelf -h -l /tmp/x64cases/hello.elf
readelf -h -l /tmp/x64cases/layout.elf
readelf -l /tmp/x64cases/*.elf | grep -c INTERP        # 期望 0

# 4) 对反汇编用例/夹具代码做 objdump 验证
export LD_LIBRARY_PATH=/tmp/x64tools/debx/usr/lib/aarch64-linux-gnu
OBJ=/tmp/x64tools/debx/usr/bin/x86_64-linux-gnu-objdump
$OBJ -D -b binary -m i386:x86-64 -M intel /tmp/x64cases/cases.bin | head

# 5) 可选：qemu 直接运行夹具（需先 chmod +x）
chmod +x /tmp/x64cases/hello.elf
/tmp/x64tools/qstatic/usr/bin/qemu-x86_64-static /tmp/x64cases/hello.elf; echo "exit=$?"   # 42

# 6) 反汇编 ELF 中的代码段（夹具无 section header，需按 codeFileOffset/codeSize 切出）
python3 - <<'PY'
import json
m = json.load(open('/tmp/x64cases/cases.json'))
for name in ('hello.elf', 'layout.elf'):
    fx = m['fixtures'][name]
    b = open('/tmp/x64cases/' + name, 'rb').read()
    open('/tmp/x64cases/' + name + '.code', 'wb').write(
        b[fx['codeFileOffset']:fx['codeFileOffset'] + fx['codeSize']])
    print(name, 'entry=%#x' % fx['entry'], 'codeBase=%#x' % fx['codeBase'],
          'dataBase=%#x' % fx['dataBase'])
PY
$OBJ -D -b binary -m i386:x86-64 -M intel --adjust-vma=0x401000 /tmp/x64cases/hello.elf.code
$OBJ -D -b binary -m i386:x86-64 -M intel --adjust-vma=0x10010000 /tmp/x64cases/layout.elf.code
```
