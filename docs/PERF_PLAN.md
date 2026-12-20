# Hydrogen 原生后端性能分析与优化路线图

> **历史文档（0.5.0-dev 备注）**：本文撰写时项目还有 C++ 参考后端并以其/早期原生后端为基线做指令与周期剖析；C++ 后端已于 0.5.0-dev 彻底移除，原生后端成为唯一后端。下文的历史基线、行号与对比数据保留用于说明优化路线与设计依据；当前实测以 `benchmarks/RESULTS.md` 为准。

> 任务：`task-13`（仅分析/文档，不改生产 `src/`）。  
> 基线：Hydrogen 0.3.0（0.3.0 基线快照）+ 2026-12-19 06:31 构建的 `build/hydrogen`。  
> 实测环境：ARM64 Linux（BCM2712 / Cortex-A76，4 核，~2.39 GHz），g++ 14.2.0；  
> 官方墙钟基线见 `benchmarks/RESULTS.md`；本文的指令/周期数用 `perf_event_open` 实测（见 §1.3）。  
> 说明：写作期间工作树有并行未提交改动（线程运行时、测试模式、以及 `native_codegen.cpp` 中刚起步的
> 轻量寄存器提升/分支快速路径原型，见 §2.8）。除 §2.8 明示的 08:46 快照外，本文的基线实测数字来自 06:31 的构建（不包含这些改动）；
> 生产代码行号以 0.3.0 基线为准，后续以函数名为准。

---

## 0. 结论摘要（TL;DR）

1. **差距不是“某个单点慢”，而是“指令数 × 内存行为 × 算法/数据布局”叠加**。以指令数/周期数衡量：
   - `fib`：指令 3.2x、周期 5.5x（每次递归 36 条指令 vs C++ 约 8 条，且全部走内存栈槽/调用栈搬运）。
   - `sieve`：指令 1.9x、周期 6.5x（IPC 0.89 vs C++ 3.05）；**根因是 `Array<Bool>` 每个元素占 8 字节（80 MB vs C++ `vector<bool>` 的 1.25 MB）**，即使完美代码生成也到不了 ≤2x。
   - `sort`：指令 5.0x、周期 4.1x；**80% 指令在堆排序，其中约 58% 是比较器回调开销**（77.6M 次比较 × 10 条指令 ≈ 776M；整个基准 1.65B）。另外 `h_rt_realloc` 逐字节复制还额外贡献约 134M 指令。
   - `loop_sum`：17 条/迭代 × 5000 万 = 850M 指令；C++ 被 g++ 闭式折叠成 O(1)（仅 1.48M 指令，主要是启动）。**真实循环**对比时，C++（`volatile n`）为 250M 指令 / 69M 周期（~29 ms）。
2. **达到 ≤2x C++ 的必经项**（按投入产出比排序）：
   - 条件/分支融合（condition context）+ 调用参数/返回去栈化 + 数组寻址与立即数直接代码生成；
   - 局部标量驻留寄存器（目标导向代码生成，减少 `mov`/槽读写，而不只是把 `ldur/stur` 换成 `mov`）；
   - `Array<Bool>` 位打包（sieve 的硬前提；字节打包只能到 ~2–3x C++，位打包才能到 ~1.0–1.3x）；
   - 排序运行时去掉逐比较回调：Int/Float 内联比较 + introsort（可选 Int 基数排序）；比较器总成本 776M 条指令，内联后可省约 466M 条；
   - 运行时字节级复制改为 8 字节字复制（`realloc`/`str_concat`/`str_eq`/`str_cmp`/`copy_block`/数组浅克隆），并把 `Array.push` 快路径内联到代码生成。
3. **达到 ≤1.2x C++**：
   - `sieve`、`sort` 在 M2（位打包 + 线性代码生成 + introsort）可望落到 ~1.0–1.4x；
   - `fib` 在标准优化（寄存器分配 + 分支/调用优化）下预计 ~1.3–1.6x；要稳定 ≤1.2x 需要额外的递归优化（shrink-wrap / 自递归变换；g++ 把 `fib` 变成“循环 + 单次递归 + 展开”），否则建议如实报告 ~1.3–1.5x；
   - `loop_sum`：不实现闭式/常量折叠就**不可能** ≤2x C++（O(1) vs 5000 万循环）；建议实现通用的归纳变量求和闭式（带回绕语义保护），并**同时**报告真实循环版本（对 Go/Java 和 C++ 真实循环都更快/持平）。
4. **普通语言级运行时热点（4 个基准之外）**：Map 是线性扫描 + 每键 `blr` 回调（4000 次插入+查询 = 385M 指令 / 66.6 ms）；数组浅克隆 25 指令/元素（20M 元素 = 500M 指令 / 116 ms）；`format("{}", i)` 约 292 指令/次；String 拼接/比较逐字节。Map 哈希化、字符串构建器、bulk clone 对真实程序收益极大。
5. **不建议先做**：全量 SSA、图着色、大规模内联、x86-64 适配、激进循环向量化。先把上述 P0/P1 做完，再按收益决定是否上 LIR 线性扫描、内联和闭式循环。

---

## 1. 基线、工具与测量方法

### 1.1 官方基线（`benchmarks/RESULTS.md`，2026-12-19）

| 基准 | native (ms) | C++ -O3 (ms) | native / C++ | 编译 (ms) | ELF (KB) |
|---|---:|---:|---:|---:|---:|
| fib | 159.78 | 29.60 | 5.40x | 2.9 | 68.1 |
| loop_sum | 135.85 | 0.97 | 140.57x | 2.8 | 68.1 |
| sieve | 422.12 | 68.31 | 6.18x | 2.9 | 68.3 |
| sort | 716.15 | 182.96 | 3.91x | 3.1 | 68.2 |

Go/Java 参考（同一 RESULTS.md）：fib 56.63 / 88.51 ms，loop_sum 35.80 / 71.16 ms，sieve 159.73 / 211.03 ms，sort 246.83 / 339.64 ms。

### 1.2 指令数与周期数实测（06:31 构建；08:13–08:25，机器负载 ~0.6–1.0）

墙钟时间受共享机器和其他 agent 影响很大（同一二进制在 08:40 复测时因内存带宽争用，sieve/sort 墙钟可翻倍，但指令数不变）。下表的**指令数/周期数**才是归因依据：

| 基准 | native 指令 | native 周期 | native IPC | C++ 指令 | C++ 周期 | C++ IPC | 指令比 | 周期比 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| fib | 761,448,819 | 382,248,974 | 1.99 | 238,007,194 | 69,901,170 | 3.41 | 3.20x | 5.47x |
| sieve | 940,376,599 | 1,052,353,078 | 0.89 | 492,952,772 | 161,356,215 | 3.05 | 1.91x | 6.52x |
| sort | 1,652,525,659 | 1,774,202,600 | 0.93 | 328,464,993 | 429,182,198 | 0.77 | 5.03x | 4.13x |
| loop_sum | 850,001,700 | 324,144,249 | 2.62 | 1,484,548 | 1,311,594 | 1.13 | 572x | 247x |

`loop_sum` 的 C++ 参考被 g++ 完整折叠（`loop_sum.cpp` 中 `const int64_t n = 50000000`，输出为常量）。为公平衡量真实循环，另编了 `volatile int64_t n` 的 C++ 版本（probe 里的 `variants/loop_sum_real.cpp`）：

| loop_sum 变体 | 指令 | 周期 | IPC | 实测墙钟 |
|---|---:|---:|---:|---:|
| H native（当前 while 循环） | 850,001,700 | 324,144,249 | 2.62 | 135.8 ms |
| C++ -O3（折叠，官方参考） | 1,484,548 | 1,311,594 | 1.13 | 0.97 ms（官方） |
| C++ -O3（`volatile n`，真实循环） | 250,093,061 | 69,391,172 | 3.60 | 28.8 ms |

即真实循环下 H 是 C++ 的 3.4x 指令、4.7x 周期；离 Go（35.8 ms，含启动）只差约 3.8x，寄存器化到 5 条/迭代并展开后可持平/超过。

其余基础设施（本次构建）：编译 3.2–3.4 ms/文件；ELF 69.8 KB，其中 RX 段 33.5 KB（`0x82d4`）、RW 段 4.2 KB（`0x1092`）——文件大小 ~64 KB 来自两个 PT_LOAD 的 64 KB 对齐，RX 段还有约 30 KB 余量可放新运行时而不增大文件。

峰值 RSS（`wait4` rusage）：sieve 77.8 MB vs C++ 5.8 MB（80 MB 的 8 字节 Bool 数组）；sort 31.7 MB vs C++ 18.5 MB（旧缓冲区不回收）；fib/loop_sum ~6 MB vs 5.8 MB。

### 1.3 测量/反汇编方法

- `perf_event_open(PERF_COUNT_HW_INSTRUCTIONS / PERF_COUNT_HW_CPU_CYCLES, exclude_kernel=1)`，对子进程整进程计数；`/proc/sys/kernel/perf_event_paranoid=2` 下无需 root，也无需 `perf` 工具。工具在 `tests/tools/perf_probe/icount.c`。
- ELF 无节头/符号：用 `aarch64-linux-gnu-objdump -D -b binary -m aarch64 --adjust-vma=0x400000 <elf>` 反汇编（文本段 vaddr = 0x400000 + 文件偏移）。
- 对 `fib`/`sieve`/`sort` 用反汇编路径 + C++ 镜像计数程序（`variants/sort_counts.cpp` 等）建立**可验证的解析指令模型**，与实测总数核对到 <0.1%（见 §2）。
- 复现：`python3 tests/tools/perf_probe/probe.py`（详见 §8 与 `tests/tools/perf_probe/README.md`）。

---

## 2. 热点真正的构成（基于代码与实测）

### 2.1 当前代码生成模型（0.3.0 基线）

`NativeCodegen`（`src/native_codegen.cpp`）是 AST 直接遍历的栈式代码生成器：

- 每个局部/临时占一个 8 字节帧槽（`allocSlot()` L482），通过 `stLocal`/`ldLocal`（L516/L527，`stur/ldur [x29,#-off]`）读写；`>256` 字节后改走 `x16` 地址计算。*（WIP 工作树中已改为寄存器映射；见 §2.8。）*
- 表达式求值统一以 `X0`/`D0` 为结果寄存器（`evalExpr` L2165）：二元运算先把左值搬到 `X1`，非简单右操作数还要 `pushX(X0)`（`sub sp,sp,#16; str`）再 `popX(X1)`（L569/L574）；赋值/Unit 语句以及 `for`/`while` 末尾都会补一条 `movz x0,0`（死结果，L1883 `genStmt`、L1950 `evalWhile`、L1976 `evalFor`、L2606 `evalAssign`）。
- 条件永远物化为 0/1 再 `cbz`：`if`/`while` 调 `evalExpr` 得 `X0` 再 `cbz`（L2944 `evalIf`、L1950），比较走 `cmp; cset`（L2417 `evalBinary`），从不使用标志位直接分支。
- 调用：`emitArgSetup`（L3206）对每个参数 `eval → sub sp,sp,#16; str`；`loadCallRegs`（L3248）再从 `[sp+off]` 载入 `x0..x7`；`bl` 后 `add sp`。方法调用 `emitCallWithReceiver`（L3274）更重：接收者/每个参数先写帧槽，再逐个 push 到 SP，再从 SP 载入寄存器。闭包调用 `emitClosureCallSlot`/`evalClosureCall`（L3379）另加 `ldr x16,[x9]; addi x8,x9,#8; blr x16`。
- 数组访问 `evalIndex`（L2813）/`evalAssign`（L2606）快速路径：边界检查（`ldr len; cmp; b.cc; panic`），`emitLoadElem/emitStoreElem`（L~590）用 3 条 `add` 做 `idx*8` 再 `addi x3,arr,#16` 再 `add`（共 5–6 条地址指令），且每次重新从槽载入数组指针。
- 值语义：`evalOwned`（L2156）在 let/赋值/返回等路径按 `isFreshExpr`（L2123）决定是否 `emitCloneValue`；克隆辅助 `emitCloneHelper`（L757）按元素循环；`h_copy_block` 由 `emitCopyBlockHelper`（L721）生成，**逐字节**复制。
- 运行时：`h_rt_alloc`（`native_runtime.cpp` L340）bump + `mmap` 16 MB 区域（06:31 构建无锁；当前工作树已加全局自旋锁，见 §2.7）；`h_rt_realloc`（L392）、`h_rt_str_concat`（L494）、`h_rt_str_eq`（L203）、`h_rt_str_cmp`（L233）均**逐字节循环**；`h_rt_arr_push`（L556）每次调用保存 4 个 callee-saved 并做容量检查/增长；`h_rt_arr_sort`（`native_rt_str.cpp` L270 `emitArrSort`）是堆排序 + 函数指针比较器；`h_rt_arr_sort_int`（`native_runtime.cpp` L658）已存在但 **codegen 未使用**（`emitArrayMethod` 的 `sort` 对所有类型都调用通用 `h_rt_arr_sort` + `ensureCmpHelper`，L5137 附近）。
- Map（`native_rt_map.cpp`）：`h_rt_map__find`（L79）线性扫描，每个条目经 `h_rt_map__eq`（L57）`blr` 一次 eq 回调；`set` = find + 可能扩容 + append。参数/返回值布局见 `src/native_rt_map.hpp`。

### 2.2 fib：36 条/内部调用，29% 在搬参数

反汇编 `fib`（`0x4081fc`–`0x408290`）的递归路径：

```
prologue: stp x29,x30; mov x29,sp; sub sp,sp,#16; stur x0,[x29,#-8]        (4)
cond:     ldur x0,[x29,#-8]; mov x1,x0; mov x0,#1; cmp x1,x0; cset x0,le; cbz x0,else  (6)
else:     ldur x0; mov x1,x0; mov x0,#1; sub x0,x1,x0                       (4)
call1:    sub sp; str x0,[sp]; ldr x0,[sp]; bl fib; add sp                  (5)
save:     sub sp; str x0,[sp]                                               (2)
arg2:     ldur x0; mov x1,x0; mov x0,#2; sub x0,x1,x0                       (4)
call2:    sub sp; str x0,[sp]; ldr x0,[sp]; bl fib; add sp                  (5)
restore:  ldr x1,[sp]; add sp; add x0,x1,x0                                 (3)
epilogue: mov sp,x29; ldp x29,x30; ret                                      (3)
```

调用次数：`fib(35)` 共 `2*F(36)-1 = 29,860,703` 次调用，其中叶子 `L = F(36) = 14,930,352`（走 15 条路径），内部节点 `I = 14,930,351`（走 36 条路径）。

解析模型：`15*L + 36*I = 761,447,916`，加启动/打印 903 条 = **761,448,819**，与实测完全一致。

| 组成 | 每条路径指令 | 出现次数 | 动态指令 | 占比 |
|---|---:|---:|---:|---:|
| 帧建立/销毁（stp/mov/sub + mov sp/ldp/ret） | 6 | 29.86M | 179.16M | 23.5% |
| 参数落槽（入口 `stur x0`） | 1 | 29.86M | 29.86M | 3.9% |
| 条件物化（`ldur n; mov x1; mov #1; cmp; cset; cbz`） | 6 | 29.86M | 179.16M | 23.5% |
| `n-1`/`n-2` 计算（ldur/mov/mov/sub ×2） | 8 | 14.93M | 119.44M | 15.7% |
| 调用参数/中间结果栈搬运（call1 5 + save 2 + call2 5 + restore 3） | 15 | 14.93M | 223.96M | 29.4% |
| 叶返回（`ldur n` + `b`） | 2 | 14.93M | 29.86M | 3.9% |

合计 `761,447,916` 条（加启动/打印 903 条 = 实测 `761,448,819`）。非叶 36 条 = 帧 6（stp/mov/sub + mov sp/ldp/ret）+ 参数落槽 1 + 条件 6 + 计算 8 + 栈搬运 15；叶 15 条 = 帧 6 + 参数落槽 1 + 条件 6 + 返回 2。

参照：C++ `-O3` 的 `fib` 只有 238M 指令 / 69.9M 周期；反汇编显示 g++ 把双重递归变换成“循环 + 单次递归 + 展开”的形态，平均每次调用等价仅 ~8 条指令、IPC 3.4。**H 若只做常规寄存器分配/调用优化，每次调用最低也只能到 ~14–15 条指令**（cmp+b.le 2、帧保存 3、`mov x19,x0`、`sub/bl`×2、`mov`、`add`、恢复/返回 ~4）。因此 fib 的 ≤2x 可达，≤1.2x 需要超出常规的递归优化或压缩帧保存，见 §5。

### 2.3 loop_sum：17 条/迭代，C++ 折叠为 O(1)

`main` 循环体（`0x4081c4`–`0x408204`，精确 17 条）：

| 部分 | 指令 | 明细 |
|---|---|---|
| 循环条件 | 6 | `ldur i; mov x1,x0; ldur n; cmp; cset le; cbz` |
| `s += i` | 5 | `ldur s; ldur i; add; stur s; movz x0,0` |
| `i += 1` | 5 | `ldur i; mov x0,#1; add; stur i; movz x0,0` |
| 回边 | 1 | `b` |

`17 × 50,000,000 = 850,000,000`（实测 850,001,700，+1700 启动/打印）。其中 2 条 `movz x0,0` 是死结果，条件 6 条可压到 2 条；最小循环为：

```
head: cmp x_i, x_n
      b.gt end
      add x_s, x_s, x_i
      addi x_i, x_i, #1
      b head
```

即 5 条/迭代（250M 指令），在 IPC 2.8–3 时 ~85–90M 周期 ≈ 35–38 ms；若要稳定快于 Go（35.8 ms 含启动），需再展开/多累加器（4x 展开 ~2.8 条/迭代）或闭式优化。

**公平性判断**：g++ 对 `const int64_t n = 50000000` 做了闭式计算（1.48M 指令，输出即常量），而 `volatile n` 的 C++ 真实循环是 250M 指令 / 69M 周期（28.8 ms）。所以：
- 不实现闭式 → 与官方 `loop_sum` 的 0.97 ms 永远差 ~30–40x；
- 实现通用的归纳变量求和闭式（不是按基准名特判）→ native 也可折叠到 ~1 ms，与官方 C++ 可比；
- 同时必须增加/报告**真实循环**指标（probe 里的 `loop_sum_real` 已带 `args()` 防止被常量传播折叠），否则会掩盖真实循环性能。建议在最终 RESULTS.md 中同时列出两列，并沿用之前“loop_sum C++/H 含闭式优化”的如实标注。

### 2.4 sieve：65% 在标记循环，28% 在计数循环，且受 80 MB 布局拖累

实测分解（完全可解析验证）：

| 阶段 | 动态指令 | 占比 | 说明 |
|---|---:|---:|---|
| `filled_array`（10,000,001 元素） | 60.0M | 6.4% | `h_rt_arr_filled` 6 条/元素 循环 |
| 外层 `p` 循环 | 0.1M | 0.01% | 3161 次（p=2..3162），446 个素数进入内层 |
| 内层标记 `is_prime[j]=false` | 616.95M | 65.6% | 22,850,051 次 × 27 条 |
| 末尾计数 `for i in 2..=n` | 263.32M | 28.0% | 10,000,000 × 26 条 + 664,579 素数 × 5 条 |
| **合计** | **940.38M** | 100% | 实测 940,376,599 |

内层 27 条明细（`0x408394`–`0x408414`）：

| 部分 | 指令 | 明细 |
|---|---:|---|
| 条件 `j <= n` | 6 | `ldur j; mov x1,x0; ldur n; cmp; cset; cbz` |
| 边界检查 + 地址 | 12 | `ldur arr; mov x1,x0; ldur j; ldr len; cmp; b.cc; mov; 3×add(*8); add x3,arr,#16; add` |
| 写入 false + 死结果 | 3 | `movz x0,0; str; movz x0,0`（`str` 可直接用 `xzr`） |
| `j += p` | 5 | `ldur j; ldur p; add; stur j; movz x0,0` |
| 回边 | 1 | `b` |

最终计数循环 26 条/迭代（素数 +5 条自增计数），和式 `26*10M + 5*664,579 = 263.32M` 与实测差 <0.01%。

**数据布局实验（关键）**：用同一 C++ 算法只改 Bool 数组表示（`variants/sieve_layout.cpp`，`g++ -O3`）：

| Bool 表示 | 指令 | 周期 | 墙钟 | 相对官方 C++（vector<bool>） |
|---|---:|---:|---:|---:|
| `vector<bool>`（1 bit/元素，1.25 MB） | 538.6M | 177.1M | 74.8 ms | 1.0x |
| `vector<uint8_t>`（1 B/元素，10 MB） | 107.4M | 359.2M | 148.5 ms | 2.0x |
| `vector<int64_t>`（H 当前 8 B/元素，80 MB） | 132.9M | 799.3M | 354.2 ms | 4.7x |

结论：**H 当前的 8 字节 Bool 数组即使换成最完美的代码生成，C++ 自身的 8 字节版本也需要 799M 周期（是官方 C++ 的 4.5x），不可能 ≤2x**；字节打包也只能到 ~2x；**位打包是 sieve 达到 1.2–1.5x 的必要条件**。H 当前 940M 指令/1052M 周期里，指令数只比 C++ vector<bool> 多 1.75x，但周期多 5.9x（IPC 0.89 vs 3.05），差异几乎全部来自内存足迹。注意这也会把 sieve RSS 从 77.8 MB 降到 ~7 MB。

### 2.5 sort：80% 在堆排序，58% 在比较器回调

实测分解（`sort.hydro` n=2,000,000）：

| 阶段 | 动态指令 | 占比 | 说明 |
|---|---:|---:|---|
| 生成（LCG + push） | 234.22M | 14.2% | 循环体 26 条×2M = 52M；`h_rt_arr_push` 24 条×2M = 48M；`h_rt_realloc` 逐字节复制 ≈ 134M |
| `arr.sort()` | 1,330.30M | 80.5% | 堆排序 + comparator |
| 校验和循环 | 88.00M | 5.3% | 44 条×2M |
| **合计** | **1,652.53M** | 100% | 与实测 1,652,525,659 一致 |

生成阶段：`h_rt_realloc` 在容量 4→8→…→1,048,576→2,097,152 的扩容中共复制 `8*(4+8+…+1,048,576)+19*16 ≈ 16.78 MB`，逐字节循环 8 条/字节 → **134.2M 指令**（占生成阶段 57%，占整个 sort 8%）。`h_rt_arr_push` 每次调用 24 条（含 4 个 callee-saved 保存/恢复）；push 快路径可内联，慢路径才调用运行时。校验和 44 条/迭代，可用寄存器化 + 常量除法强度削减压到 ~10–12 条。

排序阶段：用 `variants/sort_counts.cpp` 精确复现堆排序算法路径，得到 `sift_steps=41,095,447`、`comparisons=77,586,536`、`swaps=40,095,447`。反汇编 `h_rt_arr_sort`（`0x400d80`，`emitArrSort`）显示每次比较的代价：

```
ldr x0,[x22,x26,lsl #3]; ldr x1,[x22,x27,lsl #3]; blr x20; cmp x0,#0; b.ge ...   (5 条调用点)
h_cmp_Int: cmp x0,x1; cset x2,gt; cset x3,lt; sub x0,x2,x3; ret                   (5 条 helper)
```

即 **77.59M × 10 = 775.9M 条指令（58.3% 的排序阶段、47% 的整个基准）花在比较器调用上**；其余堆引擎/交换/循环约 554M 条。另外 `h_rt_arr_sort_int`（内联 Int 比较的专用堆排序）已存在于 `native_runtime.cpp` 但从未被 codegen 选中。

算法对照（同输入，`variants/sort_phases.cpp`）：`std::sort` 只需 51,896,385 次比较（堆排序的 1/1.50），且 `std::sort` 本身 282.5M 指令 / ~367M 周期。C++ 分阶段：生成 27.5M 指令、`std::sort` 282.5M、校验和 20.0M（合计 328.5M）。H 对应阶段是 8.5x / 4.7x / 4.4x。

因此 sort 的路线很清晰：
1. 去掉每比较 `blr`+helper 的 10 条开销（内联原生比较）→ 排序阶段约 864M 指令（-35%）；
2. 换 introsort/pdqsort（比较次数 ~52M，与 `std::sort` 同级）→ 排序阶段 ~300M 指令、~400–450M 周期；
3. 生成/校验和循环寄存器化 + 常量 `%` 强度削减 + push 内联 + `realloc` 字复制 → 生成+校验和从 322M 指令降到 ~60–80M；
4. 合计 ~400–500M 指令 / ~450–550M 周期 ≈ 190–230 ms（~1.05–1.25x C++）；若对 Int 用基数排序（可选，4 趟 16-bit，需要 16 MB 临时缓冲）可进一步到 ~80–120 ms。

### 2.6 运行时微基准（4 个基准之外，06:31 构建）

| 微基准（`tests/tools/perf_probe/micro/`） | 工作负载 | 墙钟 | 指令 | 周期 | 单次成本 | 根因 |
|---|---|---:|---:|---:|---:|---|
| map_micro | 4000 次插入 + 4000 次查询 | 66.6 ms | 385.4M | 144.6M | ~48K 指令/操作 | `h_rt_map__find` 线性扫描 + 每键 `blr` eq 回调（~16M 次键比较） |
| clone_micro | 200 × 100k Int 数组 let 深拷贝（20M 元素） | 116.0 ms | 500.6M | 220.4M | 25 指令 / 11 周期/元素 | `emitCloneHelper` 逐元素 load/store + 槽状态；浅元素本可整块复制 |
| alloc_micro | 300k 次 `[i]` 数组字面量 | 6.2 ms | 27.9M | 9.1M | ~93 指令/分配（含循环） | `h_rt_arr_new`+push+`h_rt_alloc`；06:31 版无锁；当前工作树已加自旋锁 |
| format_micro | 200k 次 `format("{}", i)` | 10.7 ms | 58.4M | 20.2M | ~292 指令/次 | int→String 堆分配、空串拼接再分配/复制、无 builder |
| concat_micro | 5000 次递增 `s = s + "x"` | 15.0 ms | 100.5M | 29.6M | ~8 指令/字节复制 | `h_rt_str_concat` 逐字节循环；`str_eq`/`str_cmp`/`realloc`/`copy_block` 同样问题 |

Map 的 O(n²) 对 JSON/word_count/配置表等真实程序是灾难：4000 条目的插入已经要扫 ~8M 条目；哈希化后应降到 ~5–15M 指令（60x 量级）。

### 2.7 当前工作树新增的分配器锁（需要计入）

未提交的线程运行时把 `h_rt_alloc` 改成全局自旋锁保护（`native_runtime.cpp` 当前 diff）：快路径新增 `movAbs(lock) + movz + ldaxr + cbnz + stlxr + cbnz + b`（acquire）和 `movAbs(lock) + movz + stlr`（release），`movAbs` 每条 4 指令，**约 +16 条指令/分配**，且多核竞争时会 `yield`。对 alloc_micro 类程序是 ~20% 指令增量；对大量小对象/Map/JSON 更明显。建议：
- 加一个全局 `h_threads_active` 标志（`spawn` 时 `stlr 1`）；主线程 `ldar` 读到 0 时走无锁快路径；worker 或标志非 0 时走锁路径。逻辑上安全：只有已存在线程能创建新线程，标志发布前的所有分配都在单线程上下文；`stlr/ldar` 保证可见性。
- 或给每个线程用 TPIDR_EL0 指向独立的 arena/状态，彻底去掉全局锁。
- 重新测 `alloc_micro` 与 Map/JSON 路径验证收益。

实测（08:46 重建后，`probe.py --section micro`）：`alloc_micro` 从 27.9M 升到 30.9M 指令（300k 次分配，约 +10 条/分配）；`format_micro` 从 58.4M 升到 63.6M（每次 format 约 2 次分配）。与上述锁开销估算一致。

### 2.8 与在研改动的衔接（工作树原型评审，截至 08:39）

写作时 `src/native_codegen.cpp` 正在加入（未提交；08:46 已用工作树重建过一次 `build/hydrogen`）：
- `promoteEnabled_` / `slotReg_` / `savedRegs_`：轻量 scalar-local 寄存器提升（x19–x28）；`stLocal/ldLocal` 对已提升槽改为 `mov`；`emitFastIntCompare/Arith/CompoundAssign` 和 `emitCondBranch` 已开始做直接比较/算术分支与原地复合赋值。
- 08:46 重建后还看到：单参数调用快速路径、叶子参数的寄存器直传（`emitCallLabel` 多参数 fast path 已开始）、`for`/`while` 条件分支融合已接入。工作树持续变化，下面的评审基于 08:39–08:46 可见版本。

方向是对的，建议在集成前补齐以下点（详见 §3、§4）：
1. **“槽→寄存器映射”本身不减指令数**：`ldLocal(X0, iSlot)` 变成 `mov x0,x21`，`stLocal(X0, sSlot)` 变成 `mov x21,x0`，每条 1 指令换 1 条；省的是内存延迟/端口。必须配合目标导向代码生成（`s += i` → `add x_s,x_s,x_i`；`i += 1` → `addi`；条件直接 `cmp+b.cond`），才能把 loop_sum 17 条真正降到 5 条。当前 `emitFastInt*`/`emitCondBranch` 正是在补这块，应优先覆盖所有热点形态并保留通用回退。
2. **保存所有“计划中”寄存器**：`emitPrologueAndParams` 目前按“标量局部+参数数量（上限 10）”预先保存全部 callee-saved；小函数/短生命周期局部会白付 save/restore。应按实际分配/实际使用保存，并成对 `stp/ldp`；对 leaf 函数可完全省帧。
3. **地址被取用的局部**：`emitPlaceAddr` 当前对已提升槽直接 `unsupported("cannot take the address ...")`，会把原本能跑的程序变成编译失败（例如 `s.field`、数组方法 `beginMut` 的通用路径、将来 `arr[i] = ...` 的泛化路径）。应改为“按需溢出到帧槽”或把这类局部排除出提升集合。
4. **lambda / helper 未提升**：`emitLambdaBody` 清空 `slotReg_` 且 `promoteEnabled_=false`，`helperPrologue` 也没有；闭包体（map/filter 回调）是高频路径，应支持。`match` 绑定目前 `allowPromote=false` 是保守的，可后续放开。
5. **寄存器作用域不回收**：`popScope` 不归还寄存器，函数内 10 个以上不同作用域标量会按出现顺序抢完名额；应按热点（循环深度×使用次数）分配，并允许生命周期不重叠的局部复用。
6. **X20 的归属**：任务书早期约定 X20 保留给线程状态；但当前 `src/native_rt_thread.cpp` 已改用 **TPIDR_EL0** 保存线程状态，并声明“X20 是普通 callee-saved，X19–X28 全部保持”。WIP `kRegs[]` 已包含 20。两种约定二选一，**合入前请 lead 确认**：
   - 若以 TPIDR_EL0 方案为准（推荐，线程状态不占 GPR）：可放开 X20，可用 callee-saved 池为 `x19–x28`（10 个）；必须确认所有 runtime 模块（含 JSON/IO/math/thread）都保存/恢复 X19–X28、且不再依赖 X20 传状态。
   - 若保留 X20：池为 `x19, x21–x28`（9 个），并确保 `native_runtime.cpp` 的 panic/thread 路径一致。
   文档其余部分按“安全默认 9 个 + 若 TPIDR 落地则 10 个”表述。
7. **浮点寄存器约束**：`native_rt_math.cpp` / `native_rt_float.cpp` 使用 `D8–D12` 作为临时寄存器且未保存（它们是 AAPCS64 callee-saved）。因此**当前不能把 Float 局部长期放在 D8–D15 跨调用存活**。若要支持 FP 寄存器分配，需先让所有 runtime 模块只用 D0–D7 或保存/恢复 D8–D15；否则 Float 局部跨调用仍应落帧槽。当前 WIP 把 Float 标量提升到 GPR 保存位模式（`fmovXD`/`mov`），安全但多一次搬运。

**08:46 重建快照（工作树部分 P0/WIP，非最终；`probe.py --section bench --runs 1`，机器有负载）**

| 基准 | native ms | native 指令 | native 周期 | IPC | 相对 06:31 基线指令/周期 | C++ 同次 ms |
|---|---:|---:|---:|---:|---:|---:|
| fib | 115.03 | 492,702,559 | 216,826,410 | 2.27 | -35% / -43% | 29.87 |
| sieve | 375.53 | 778,411,253 | 891,652,272 | 0.87 | -17% / -15% | 68.53 |
| sort | 712.94 | 1,642,525,169 | 1,704,785,090 | 0.96 | -0.6% / -4% | 183.03 |
| loop_sum | 42.09 | 350,002,084 | 100,006,455 | 3.50 | -59% / -69% | 1.24（折叠） |

解读：
- **fib** 的指令数已到本文 M1 预估的 470–520M 区间（说明条件融合 + 算术/参数快路径有效），但 IPC 2.27 vs C++ 3.41，墙钟 ~3.85x；剩余差距在调用栈搬运/帧保存，需完整 P0-3 与 M2 的寄存器化/目标代码生成。
- **loop_sum** 已从 17 条/迭代降到 7 条（350M），42 ms；接近 Go（35.8 ms），距 M2 的 5 条（~35 ms）和闭式/展开目标还有空间。IPC 3.5 已经很高，下一步靠展开/闭式。
- **sieve** 指令降到 778M（内层 20 条、计数循环 ~22 条），但内存 80 MB 使 IPC 仅 0.87；P0-4（寻址/死结果）还能降指令，但要到 ≤2x 必须做 P1-3（Bool 位打包）。
- **sort** 几乎没有变化（1.64B）：P0-5/6/7（字复制、push 内联、排序内联比较/introsort）尚未落地，这正是 sort 的下一步重点。
- 重建后的运行时锁也反映在微基准：`alloc_micro` 27.9M→30.9M 指令（+10 条/分配），`format_micro` 58.4M→63.6M（每次 format 约 2 次分配），与 §2.7 的估算一致；P0-8 的无锁快路径应尽早做。

（注：08:51 工作树再次重建后，`sort_nosort` 已从 1.56B 降到约 1.03B 指令，`sieve_nocount` 608M、`sort_gen` 230M；改动仍在快速推进。本节/§1 的基线数字用于归因与验证方法，不代表最新工作树的数值；每阶段请以最新构建重跑 `probe.py`。）

---

## 3. 优化路线图与优先级

### 3.1 原则与约束

- **语义不变**：H Int 为 64 位二进制补码回绕（`-fwrapv` 语义），`/`、`%` 除零必须 panic，移位越界 panic，数组越界 panic，Float NaN 比较、值语义深拷贝、参数/字段求值从左到右、闭包按值捕获、`?`/panic 路径、Map 无顺序保证但 JSON 键排序等，全部以 C++ 后端与现有 235 项测试/差分探针为准。
- **ABI**：生成函数可破坏 x0–x18/x30 与 d0–d7（当前约定；FP 寄存器修改需先解决 §2.8.7）；x19–x28（或除 X20 外）、SP 必须在所有函数返回时保持；运行时 helper 遵循同样约定。闭包调用 `x8=closure+8, x9=closure, xlr=code`。
- **不针对基准作弊**：不按函数名/路径做特判；所有优化对任意 H 程序生效。`loop_sum` 的闭式必须是通用归纳变量分析并带语义保护；`sort` 的算法升级是标准库级改进，且需说明与 `std::sort`（introsort）的算法差异。
- **编译时间/体积预算**：当前 ~3.3 ms/文件、ELF ~70 KB；目标 M2 后编译 ≤6 ms、ELF ≤100 KB（新增运行时若超过 RX 段 30 KB 余量需重新评估对齐布局），之后每阶段回归监控。
- **先测量再优化**：每项优化必须用 `probe.py` + 现有基准 + 指令/周期归因验证；墙钟在共享机器上不可靠，最终报告用安静环境的 5 次中位数 + 指令/周期。
- **向后兼容**：native 仍须通过 `tests/native_diff.py`、`tests/native_probes`、`tests/native` 与 `make test`；`--backend=auto` 回退语义不变。

### 3.2 M0：工具、基线与 WIP 收口（1–2 天）

- 固化 `tests/tools/perf_probe/`（icount、probe.py、变体/微基准）与本文档。
- 把在研的 `promoteEnabled_`/`emitCondBranch`/`emitFastInt*` 按 §2.8 的 7 点补齐（尤其地址取用、lambda、只保存使用过的寄存器、X20 约定确认）；重建后重测 4 基准与微基准，记录新基线。
- 在 CI/文档中固定度量协议（§5.3）。

**退出条件**：工作树改动可编译；`make test` 全过；probe 数字可复现；本文的基线表更新或加注。

### 3.3 M1：直接代码生成 + 运行时快赢（约 1.5–2 周）

目标：去掉“结构性浪费”（栈式参数/条件物化/逐字节复制/逐比较回调/每次 push 的运行时调用），把指令数降 35–45%；不改变算法和数据布局。

| ID | 改动 | 主要位置 | 预计收益 | 风险 |
|---|---|---|---|---|
| **P0-1** | 条件/分支融合：`if`/`while`/`for` 与逻辑与/逻辑或/取反/比较直接用标志分支（Int/Float/String/数组等），仅在需要值上下文时物化 0/1 | `evalIf`、`evalWhile`、`evalFor`、`evalBinary`、新增 `emitCondBranch`/`emitCompareBranch` | loop_sum 条件 6→2；fib 条件 6→2；sieve 内层/计数条件各 -2~4；sort 循环条件 | 低：语义分支方向/NaN/短路求值需逐项测试 |
| **P0-2** | 死结果消除：语句/void 上下文不生成 `movz x0,0`（赋值、push、循环/块尾部 Unit） | `genStmt`、`evalBlock`、`evalAssign`、`evalWhile`/`evalFor`、`emitArrayMethod`、`emitBuiltinCall` | loop_sum -2/iter；sieve 内层 -3；计数循环 -1；普遍每语句 -1 | 低：需维护“结果是否需要”上下文 |
| **P0-3** | 调用参数/返回去栈化：从左到右求值，简单参数延迟直接装入目标寄存器；复杂参数进 callee-saved/临时槽；删除 `sub sp/str/ldr/add sp`；方法调用接收者同改 | `emitArgSetup`、`loadCallRegs`、`emitCallLabel`、`emitCallWithReceiver`、`evalClosureCall`、`emitClosureCallSlot` | fib 每次内部调用 -15 条（224M 指令≈29%）；所有调用/方法大幅降低；方法接收者不再反复 push/pop | 中：求值顺序、Float/Int 混合、8 参数上限、panic/Never 路径 |
| **P0-4** | 数组寻址/立即数：`emitLoadElem/emitStoreElem` 用 `addi + ldrReg/strReg`；预计算 `arr+16`；二元/比较/复合赋值支持小立即数（`addi/subi/cmpi`）与 `lsl #3` 索引 | `emitLoadElem/StoreElem`、`evalIndex`、`evalAssign`、`evalBinary`、`applyBinaryOp`；`arm64` 增 `ldrbReg/strbReg`（字节打包需要） | sieve 内层 12→4~5（地址/边界）；sort 校验和/生成循环；数组密集循环普遍 -20~30% | 低：越界与负索引语义保持不变 |
| **P0-5** | 运行时字复制：`realloc`/`str_concat`/`str_eq`/`str_cmp`/`copy_block` 用 8 字节块复制/比较，尾部字节处理；数组浅克隆整块复制 | `h_rt_realloc`、`h_rt_str_concat`、`h_rt_str_eq`、`h_rt_str_cmp`、`emitCopyBlockHelper`、`emitCloneHelper` 浅元素分支 | sort 生成 -120M 指令（realloc）；clone 20M 元素从 500M→~60–80M；concat 5–8x；字符串比较长串大幅加速 | 低：长度非 8 倍数、8 字节对齐、重叠复制（realloc 源/目标不重叠） |
| **P0-6** | 内联 `Array.push` 快路径：本地数组 `len<cap` 时直接存值/自增，慢路径回退 `h_rt_arr_push`；保留 `map[key].push` 的 `commitArr` | `emitArrayMethod` 的 `push`（含 directSlot 与 `beginMut` 路径） | sort 生成 -~40M 指令；普通 push 循环 24 条调用→~8–10 条 | 中：容量增长/重新赋值/值语义/commitArr 语义 |
| **P0-7** | 排序专用快路径：`sort` 选 `h_rt_arr_sort_int`/`_float`/`_string`；至少在运行时内联 Int/Float 比较（去掉 `blr`+helper） | `emitArrayMethod` 的 `sort`、`ensureCmpHelper`、`native_rt_str.cpp::emitArrSort`、`native_runtime.cpp::h_rt_arr_sort_int` | 排序阶段约 -466M 指令（1.33B→~0.86B，-35%）；sort 总体 -28% | 中：Float NaN 比较语义、字符串比较器、现有 sort 测试/差分 |
| **P0-8** | 分配器无锁快路径：`h_threads_active` 标志或 TPIDR arena；避免单线程程序为每次分配付自旋锁 | `native_runtime.cpp::h_rt_alloc`、`native_rt_thread.cpp::spawn` | 抵消当前 +16 条/分配的回归；alloc_micro -20%+；Map/JSON 小对象路径 | 中：线程安全/内存序（`stlr/ldar`）、spawn 边界 |
| **P0-9** | 静态闭包对象：无捕获的函数引用/无捕获 lambda 用数据段静态闭包，不再每次求值分配 8 字节对象 | `evalExpr` 的 `RefKind::Function`、`evalLambda` | 回调/函数值场景去掉每求值分配；普通程序收益，基准影响小 | 低 |

**M1 预期**（完整 P0 项后的模型估计）：fib 761M→~470–520M 指令（墙钟 ~2.5–3.5x，取决于 IPC；08:46 部分实测 493M/2.3 IPC）；sieve 940M→~400–500M 指令，但受 80 MB 内存限制周期仍 ~700–800M（~3.5–5x C++；08:46 部分实测 778M/892M 周期）；sort 1652M→~950–1000M（需 P0-5/6/7；~2.3–2.7x；当前 08:46 尚未做运行时项仍 1.64B/3.9x）；loop_sum 850M→~250–350M（~35–45 ms；08:46 实测 350M/42 ms）。**M1 还不能达成 ≤2x 全线**，主要卡在 sieve 布局与 sort 算法（以及 fib 的 IPC）。

### 3.4 M2：寄存器分配/线性代码生成 + Bool 位打包 + 排序算法（约 2–3 周）

目标：全线 ≤2x C++（sieve/sort 争取 ≤1.3x），快于 Go/Java（真实循环口径）。

| ID | 改动 | 主要位置 | 预计收益 | 风险 |
|---|---|---|---|---|
| **P1-1** | 目标导向表达式代码生成：`evalInto(e, dstReg)`/值驻留寄存器；局部复合赋值与条件原地生成；按热点做局部寄存器分配（见 §4.1）；leaf/按需保存 callee-saved；地址取用按需溢出 | `evalExpr`/`evalBinary`/`evalAssign` 局部快路径、`evalIndex`、`genStmt`、`emitPrologueAndParams`/`finishFunction`、`evalFor`；新增 `evalInto`/`ExprContext` | fib 36→~14–15 条/内部调用（~254–270M 指令，1.3–1.6x C++）；loop_sum 17→5 条（~35–40 ms，展开后 ~20 ms）；sieve 计数循环 26→~6–7；sort 生成/校验和 ~3–4x | 高：跨 235 测试、值语义、闭包、panic/求值顺序；建议分步合入并保持通用回退 |
| **P1-2** | 线性扫描/CFG 活跃度（若 P1-1 的静态热点分配遇到溢出/压力问题再上）：LIR 或 AST 上的活跃区间；调用者/被调用者保存分类；spill 代价按循环深度 | 新增（可选 `src/native_lir.*` 或 codegen 内部 `LocalAlloc`）；`emitPrologueAndParams`/`finishFunction` | 消除不必要 mov/保存；复杂函数/多局部场景；让 P1-1 可扩展 | 高：实现量大、调试成本；先做静态热点分配可覆盖 90% 基准 |
| **P1-3** | `Array<Bool>` 位打包：1 bit/元素；所有 Array<Bool> 操作统一处理（布局/索引/赋值/push/pop/insert/remove/slice/clone/eq/for/map/filter/reduce/any/all/find/contains/first/last/filled_array/len） | `evalArrayLit`、`evalIndex`、`evalAssign`、`evalFor`、`emitArrayMethod`、`emitCloneHelper`、`emitEqHelper`、`emitBuiltinCall(filled_array)`、`native_runtime.cpp` 新 helper；`arm64` 补 32-bit ldr/str、ubfx/bfi 等 | sieve：内层 27→~10–11 条指令，足迹 80MB→1.25MB；预计周期 1052M→~150–220M（~65–95 ms，~1.0–1.4x C++）；RSS 78MB→~7MB | 高：触碰所有数组路径；需完整语义探针；可先做字节打包（更简单、~2–3x）再升级位打包 |
| **P1-4** | sort 换 introsort/pdqsort：Int/Float 内联比较、median-of-3/ninther、插入排序阈值、深度限制回退堆排序；String 用专用 h_rt_str_cmp 路径；可选 Int 基数排序（4×16-bit，16MB 临时缓冲） | `native_rt_str.cpp`（新 `h_rt_arr_sort_int/_float/_string`，替代/扩展 `emitArrSort`）、`emitArrayMethod` sort、`h_rt_arr_sort_int` | sort 排序阶段 1.33B→~300M 指令（~400–450M 周期）；整基准 ~190–230 ms（~1.05–1.25x C++）；基数排序可选到 ~0.4–0.6x | 中：边界（空/1/2/重复/已排序/负数/INT64_MIN/MAX/NaN String 空前缀）、非稳定排序语义已允许 |
| **P1-5** | 小函数/小内建内联与尾调用（可在 M2 后半）：直接静态调用的小 AST 内联（尝试一次、参数成局部、保留值语义）；`return f(args)` 尾调用（含自递归循环化）；>8 参数恢复支持 | `evalCall`、`emitFunction`、`ensureFunction`/新内联器、`genStmt(Return)`、`emitArgSetup`/`loadCallRegs` | 基准收益有限（fib 递归不宜内联；sort/sieve 无小函数）；语言级/真实程序明显；尾调用降低栈深 | 中：代码膨胀/编译时间、泛型/trait/闭包/值语义；限制阈值与递归 |

**M2 预期**：fib ~40–50 ms（1.3–1.6x）；sieve ~65–95 ms（1.0–1.4x）；sort ~190–240 ms（1.05–1.3x）；loop_sum 真实循环 ~25–40 ms（快于 Go 35.8 ms 或持平，快于 Java 71 ms），折叠后仍需 M3。

### 3.5 M3：循环/常量优化、Map 哈希与运行时完善（约 2–3 周）

| ID | 改动 | 主要位置 | 预计收益 | 风险 |
|---|---|---|---|---|
| **P2-1** | 常量折叠/传播/DCE：字面量算术（回绕语义）、`if const`、`let` 不可变常量传播、清理不可达分支/无用赋值；不消除仍有 panic 的路径（`/0`、越界等） | 新优化 pass（可 AST 级 `src/native_opt.*`）或 `evalBinary`/`evalExpr` 常量路径 | 通用程序收益；使 `loop_sum` 的 `n` 常量可传播；`1+1` 等 | 低–中：回绕/NaN/panic 语义 |
| **P2-2** | 强度削减：乘 2^k→`lsl`、有符号常量除法/取模→乘法高位+修正（`smulh`/`umulh` 需加入 `arm64`）、`i*8`→`lsl #3`、循环归纳强度削减 | `applyBinaryOp`/`evalBinary`、新增优化 pass、`arm64` | sort 生成/校验和的 `% 2147483647`/`% 1000000007`（各 2M 次 sdiv）→~10–20M 周期；普通整型代码 | 中：INT64_MIN/-1、负数取模符号、除零仍 panic；参考 Hacker's Delight/LLVM 算法 |
| **P2-3** | 归纳变量求和闭式：识别 `for/while` 中 `i += c`、比较 `i <= n`、累加 `s += a*i+b` 的循环，用 128 位中间量计算精确回绕和；边界保护（`n` 接近 INT64_MAX、步长、负数、溢出）不满足时回退真实循环 | 新循环优化 pass + `loop_sum` 模式；配合 P2-1 常量传播 | loop_sum 折叠后 ~1 ms（官方 C++ 0.97 ms，~1.0x）；通用范围求和/累加循环 | 中–高：回绕语义/溢出/无限循环边界；需随机差分 vs C++ 后端 |
| **P2-4** | 循环优化：`for ..=` 归一化为半开区间（带溢出保护）、循环展开/多累加器重结合（loop_sum 真实循环）、LICM（数组长度/指针/不变量）、边界检查消除（范围分析：sieve 的 `j<=n` 与 `i in 2..=n`） | `evalFor`、循环优化 pass | loop_sum 真实循环 5→~2.8 条/iter（~15–20 ms，超过 Go/C++ 真实循环）；sieve 内层再去 2–3 条/iter；普遍循环 | 中：语义保持（溢出/可变数组长度） |
| **P2-5** | Map 哈希表：开放寻址（容量 2^k，负载 ≤0.7，tombstone/rehash）；codegen 生成 `ensureHashHelper(T)`（Int mix、String FNV-1a、Bool/Float/Struct/Enum/Array 组合）；eq 回调仅碰撞时调用；更新 Map ABI 及 JSON 调用点 | `native_rt_map.cpp`（重写 find/set/get/remove/clone/keys/values）、`native_rt_map.hpp`、`evalIndex`/`evalAssign`/`evalMethodCall` 中 Map 路径、`ensureEqHelper` 旁新增 hash helper、`native_rt_json.cpp` | map_micro 385M→~5–15M 指令（60x 量级）；JSON/word_count/配置类程序巨大提升 | 中：hash 质量/碰撞/自定义键类型/字符串键、`keys/values` 顺序无保证但测试需核对、remove 语义 |
| **P2-6** | String/format/print builder：可增长字节 builder（预分配/增长）、Int/Bool 直接写入、`println`/`print` 直接格式化到缓冲后一次 `write`；`format` 只分配最终串 | `native_runtime.cpp`/`native_rt_str.cpp` 新 `h_rt_str_builder*`；`emitFormat`、`emitPrintLike`、`emitDynamicFormat`、`emitFormatHelper`、`emitToStrBits`/`emitStrFromSlot` | format_micro 292→~60–80 指令/次；CLI/日志/JSON/HTTP 输出路径；减少堆分配 | 中：动态格式校验/错误消息、Float 格式、Unicode 字节长度 |
| **P2-7** | JSON/IO：stringify 用 builder、解析用哈希 Map、escape 扫描按字/8 字节；stdout 缓冲（4KB）或 writev；HTTP server 响应拼接 | `native_rt_json.cpp`、`native_rt_io.cpp`、`native_runtime.cpp` | 真实程序（JSON/HTTP/日志）显著；基准影响小 | 中：逐字节输出测试（现有 json/io 测试） |
| **P2-8** | 值语义/克隆：数组浅克隆 bulk copy（P0-5 已做）；深克隆循环用 `ldrReg/strReg` + 内联基元；Option/Result 小对象分配优化（可考虑 `Option<Int>` 栈内联，风险大，暂缓）；长期 GC/RC/arena 方案评估 | `emitCloneHelper`、`emitEqHelper`、Option 构造路径；`native_runtime` 分配器 | clone_micro 进一步；真实程序参数传递/集合操作 | 低–中；GC 为长期架构议题（见 §4.5） |

**M3 预期**：`loop_sum` 官方口径 ~1 ms（≤2x C++）；真实循环 ~15–25 ms（快于 Go 35.8 与 C++ 真实 28.8）；fib 若未做递归变换 ~1.3–1.5x；sieve/sort 维持/改善到 ~1.0–1.3x；程序级（Map/JSON/format）大幅改善。

### 3.6 优先级总览

| 优先级 | 项目 | 阶段 | 工作量估计 | 风险 | 主要受益基准/场景 |
|---|---|---|---|---|---|
| P0 | 条件分支融合、死结果、调用去栈、数组寻址/立即数、字复制、push 内联、排序内联比较、分配器快路径、静态闭包 | M1 | 1.5–2 周 | 低–中 | 全部基准 + 普通程序；fib/sort/loop_sum 显著 |
| P1 | 目标导向寄存器代码生成/局部寄存器分配（+线性扫描）、Bool 位打包、introsort/radix sort、内联/尾调用 | M2 | 2–3 周 | 中–高 | fib/sieve/sort 达到 ≤2x→~1.2x；Go/Java |
| P2 | 常量折叠/传播、强度削减、归纳闭式、循环展开/LICM/边界消除、Map 哈希、String builder/JSON/IO | M3 | 2–3 周 | 中–高 | loop_sum 折叠、真实程序和语言质量 |

---

## 4. 关键设计细节

### 4.1 局部变量寄存器分配

**可用寄存器（当前 ABI）**

| 寄存器 | 角色 | 可用性/约束 |
|---|---|---|
| x0–x7 | 参数/返回值、调用者保存 | 可作表达式临时；调用后失效 |
| x8 | 闭包环境指针 | 仅闭包体需要；调用会破坏，需存帧槽（现有 `envSlot_`）；非闭包可作临时 |
| x9 | 闭包指针（调用时） | 调用外可作临时 |
| x10–x15 | 调用者保存 | 表达式临时首选；跨调用不可存活 |
| x16–x17 | 汇编器临时（大偏移 `ldLocal` 用 x16、`emitLoadElem` 用 x16/x17、`movAbs` 自身） | 保留；若重构消除这些用法可释放 |
| x18 | 平台寄存器 | 不要使用 |
| x19, x21–x28（若 X20 放开则 x19–x28） | 被调用者保存 | **跨调用局部变量池**；函数入口保存、出口恢复；运行时 helper 均保持 |
| x20 | 线程状态（旧约定）或普通 callee-saved（TPIDR 新方案） | 需 lead 按 §2.8.6 确认；安全默认保留 |
| x29/x30 | 帧指针/链接寄存器 | 现有帧模型使用；x30 必须保存（非叶）；x29 可后续改 SP 相对帧省去 |
| SP | 栈指针 | 16 字节对齐；不要用 `mov` 取 SP（用 `addi`） |
| d0–d7 | 浮点参数/结果/调用者保存 | 当前表达式求值只保证 d0/d1 可用 |
| d8–d15 | AAPCS64 被调用者保存 | **当前不能被代码生成当 callee-saved 使用**：math/float 运行时把 D8–D12 当 scratch 且不保存（§2.8.7）；需先修运行时 |
| d16–d31 | 调用者保存 | 可作浮点临时（如扩展 Float 代码生成），但运行时 helper 目前假定只破坏 d0–d15，需确认 |

**推荐分配策略（由简到繁）**

1. **静态热点局部分配**（先做，覆盖基准 90%）：
   - 收集函数内所有标量局部/参数（Int/Bool/String 指针；Float 需按 §2.8.7 处理）；
   - 排除取地址的（当前 `emitPlaceAddr` 路径）、被闭包按引用捕获的（H 按值捕获，实际只需创建时读值，通常可保留；但保守可先排除）；
   - 权重 = `Σ 使用次数 × 10^循环深度`；按权重降序取前 N 个（N≤9 或 10）放入 callee-saved；其余留帧槽；
   - 入口只保存**实际被分配**的寄存器（成对 `stp/ldp` 或帧槽），出口恢复；leaf 且无溢出可完全省略帧；
   - 变量读：直接用其寄存器（若目标不同才 `mov`）；变量写：若能目标导向生成则直接写入该寄存器；
   - 复合赋值/自增（`i += 1`、`s += i`）直接生成 `addi/add x_r,x_r,x_other`；比较直接 `cmp` 并融合分支。
2. **目标导向的表达式求值**（和 1 一起做，是减指令数的关键）：
   - 增加 `evalInto(e, dstReg)`：例如 `x = a + b` 直接 `add x_x, x_a, x_b`；`checksum = (checksum + (i+1)*arr[i]) % M` 直接在 `x_checksum` 上累积；
   - 临时寄存器从 x9–x15/x0–x7 分配（调用会破坏，需按活跃性选择）；压力大时用帧临时槽（预分配，避免 SP push/pop）；
   - 不为每个表达式强制经 `X0`/`D0`：二元运算操作数可来自任意寄存器或立即数；只有调用/返回边界才必须落在 ABI 寄存器；
   - 条件上下文（`emitCondBranch`）与值上下文分离；void 上下文不生成结果。
3. **线性扫描/CFG 活跃度**（当静态热点分配出现压力/溢出或复杂函数时）：
   - AST → 简单 LIR（基本块 + 虚拟寄存器 + 显式调用/分支/返回），按 RPO/循环嵌套线性化；数据流求 live-in/live-out；构建区间（循环区间加权）；线性扫描分配 x19–x28（或除 x20）与调用者临时；区间跨越调用则只能选 callee-saved，否则优先 caller-saved；
   - spill 槽按区间复用帧槽；参数/返回值在入口/出口做并行移动（可先限制为顺序移动 + 临时寄存器，避免 ABI 寄存器冲突）；
   - 这是长期正解，但对 4 个基准，静态热点分配 + 目标导向求值已足够；先交付 1/2，再评估 3。

**帧与序言/尾声**

- 现有 `x29` 帧 + `stp x29,x30` + `sub sp`（`emitPrologueAndParams`/`finishFunction`）；保留低风险。
- 优化：只保存使用的 callee-saved（成对 `stp/ldp`，需要 `arm64` 增加带 SP 偏移的 stp/ldp 或逐对 `stpPre`）；leaf/短函数无帧；把 `mov x29,sp`/`mov sp,x29` 省掉可改为 SP 相对槽寻址（可再省 1–2 条/调用，且 x29 可释放为普通 callee-saved）。
- `fib` 的 base-case shrink-wrap：在保存帧之前先 `cmp x0,#1; b.le ret`，只有非 base 才建立帧（需要代码生成器识别“函数入口即单分支早返回”的形态；收益约 4–6 条/非 base 路径）。g++ 的 `fib` 变换远超 shrink-wrap，见 §5 风险说明。

**地址取用/闭包/异常路径**

- 被 `emitPlaceAddr` 取地址的局部：分配时标记 `addressTaken`，不放入寄存器（留在帧槽）；或在使用点按需 spill 回槽并失效其寄存器版本。绝不能像 WIP 那样对可编译程序抛 `unsupported`。
- lambda/helper：`emitLambdaBody` 应启用同一分配器（闭包体常是 map/filter 热循环），helper 若用临时槽也需正确保存 callee-saved（当前 helper 没有使用 x19–x28，改造时注意）。
- panic 路径：panic 不返回；寄存器/帧不需要在 panic 前恢复（但 `h_rt_panic` 在 worker 线程会 exit_thread，不影响其他线程）。

### 4.2 调用约定、内联与闭包

**参数传递（保持左到右求值）**

- 目标：删除“所有参数先 push 到 SP 再 load 回寄存器”的往返。方案：
  - 先求值有副作用的复杂参数，保存到“待定区”：优先使用未占用的 callee-saved 临时（例如预留 x12–x15 之外），或帧内预分配的参数槽（比 SP push 少 `sub/add sp`）；
  - 简单参数（字面量、寄存器局部、常量）延迟到调用前直接装入目标寄存器（不改变副作用顺序，因为它们没有副作用）；
  - 按 ABI 将参数装入 x0–x7/d0–d7；最后 `bl`；
  - 无参数/单参数调用（fib、常见方法）几乎零额外搬运：`sub x0,x19,#1; bl fib`。
- 方法/接收者：接收者在参数 0；按同样方式求值接收者与参数；`beginMut` 的 map 接收者仍需回写，但可避免 SP push/pop。
- 闭包调用：`ldr x16,[x9]; addi x8,x9,#8; blr x16`；参数布局同直接调用。闭包对象创建：无捕获的 lambda/函数引用用静态闭包（数据段 `[code_ptr]`），零分配；捕获 lambda 才 `h_rt_alloc(8+8*n)`。
- >8 个参数：当前直接 `unsupported`；按自有约定支持：前 8 个在 x0–x7，其余放调用者栈（`[sp,#0]`、`[sp,#8]`…，16 字节对齐），被调用者用 x29 帧访问（`[x29,#16+...]`）；需要同步 `emitArgSetup`/`loadCallRegs`/`emitPrologueAndParams` 与测试。属于语言完整性/普通代码需求，工作量小–中。
- 尾调用：`return f(args)`（直接静态函数且返回类型一致）：求值参数到 ABI 寄存器 → 恢复本函数帧/callee-saved → `b f`（无需 `bl/ret`）。自递归尾调用可在函数体内做循环（更优，避免反复序言）；注意参数寄存器与 callee-saved 的并行移动。对 fib 无帮助（非尾递归），对栈深度/函数式代码有用。
- 内联：
  - 只内联**直接静态调用**到小函数（AST 节点数阈值，如 ≤20，且不含循环/递归/闭包创建；尝试 1–2 层）；参数按 let 绑定语义（成临时局部，按值语义克隆规则处理）；先做非泛型 Int/简单函数，再扩展。
  - 内建函数优先内联/快路径（`len` 已有；`abs/min/max` 已有；`sort`/`push`/`format` 按 §3/§4.5 走运行时快路径）。
  - 基准的直接受益有限（fib 不应内联、sieve/sort 无小函数），但普通程序/方法封装收益大；避免代码膨胀和编译时间上升。
- 闭包/字段函数调用：静态闭包减少分配；`FieldFunction` 取字段后间接调用不变；若高阶函数接收的是字面 lambda（如 `arr.map(|x| ...)`），可做“lambda 内联特化”（把闭包调用点展开成内联循环体），收益大但复杂度高，放 M3+。

### 4.3 表达式/线性代码生成与通用优化

- **上下文**：每个表达式有三种使用方式：值（需要结果寄存器）、条件（需要跳转）、无效（语句/Unit，只要副作用）。用 `evalExprInContext`/`evalInto` 实现，避免“先算 0/1 再判”和死 `movz`。
- **立即数**：`applyBinaryOp`/`evalBinary` 对右操作数为常量时用 `addi/subi/cmpi`（12 位无符号；负数/大常量用 `movImm` 或拆成 `sub`）；`i += 1`、`i <= n`（n 在寄存器则 `cmp`）、`x * 2^k`→`lsl`。`arm64::Asm` 需补：带移位的 `add/sub`（用于 `arr + i*8`）、`ldrb/strb` 寄存器索引形式（字节/位打包）、32-bit load/store、`ubfx/bfi`（位打包）、`smulh/umulh`（常量除法/大乘法）、带 SP 偏移的 `stp/ldp`、可选 post-index load/store。
- **数组访问**：`emitLoadElem` 当前 5 条（3 add + addi + add）；改为 `addi tmp, arr, #16`（或基址直接存 `dataPtr=arr+16`）+ `ldrReg dst, data, idx`，2 条；`emitStoreElem` 同理。`evalFor` 数组遍历、`slice`/`insert`/`remove` 的移位循环都受益。
- **边界检查**：保留语义；把数组长度载入循环不变量寄存器（LICM/局部缓存），内层循环每迭代 `cmp idx,len; b.hs panic` 2 条；范围分析（`for i in 2..=n` 与 `j <= n` 的 n=len-1 关系、循环内无长度变化）可消除检查；必须先证明无别名/长度不变（数组可变方法 push/pop/remove/insert 不可跨检查改写长度）。
- **常量折叠/传播**：AST 层面先做局部折叠（Int 回绕/浮点/布尔/字符串字面量拼接、`if const`、`while false`）；再做不可变 `let` 常量传播（注意与循环闭式结合才能折叠 loop_sum）；不能删除仍有语义的 panic 路径（如常量 `/0` 应保留运行时 panic 或产生等价 trap/报错）。
- **强度削减**：常量乘除/取模；`x % 2^k` 对负数取模需要符号修正（`and`+`bic` 或 `sub` 修正）；`/` 常量用 magic multiply + 修正；`INT64_MIN / -1`、除零必须保持语义。sort 的 `% 2147483647` / `% 1000000007` 两处各 2M 次，收益可见。
- **DCE/不可达**：不做 SSA 也可做表达式树/语句级；删除赋值后无读的纯表达式（保持副作用语义，如函数调用不删）；删除不可达分支；删除未使用的 helper（当前已按需发射）。
- **循环**：半开区间归一化（`..=` 带 `end==INT64_MAX` 保护）；归纳变量强度削减（`i*8` 提升为指针递增）；LICM（数组长度/基址/不变量）；展开与重结合（先做 `loop_sum` 类累加循环 4x + 多累加器，再考虑通用展开阈值）；边界检查消除。

### 4.4 loop_sum 闭式与公平性（详细）

- **闭式识别（通用模式，非基准特判）**：`while i <= n { s += f(i); i += c }` 或 `for i in a..=b`，其中 `f(i)` 为仿射 `alpha*i + beta`（`c>0` 常量、`alpha/beta` 为循环不变量，先做常量折叠/传播）。计算迭代次数 `t = (n - i0)/c + 1`（`i0 <= n` 且 `n - i0` 不溢出；`n` 为可变时加守卫/回退）。求和 `s += t*alpha*(i0 + (t-1)c/2) + t*beta`，用 128 位中间量并最后取模 2^64（H `Int` 回绕语义）；若中间量超出 128 位或边界不满足（`n` 接近 `INT64_MAX`、`c` 非正、`i` 可能回绕），回退到真实循环。
- **与常量传播链**：`n=50000000` 为不可变 `let` → 传播为常量 → `t` 和 `s` 均为常量 → 折叠成一条 `movImm`。官方 `loop_sum` 因此 ~1 ms（与 C++ 折叠版同级），同时该优化对通用求和循环有效。
- **公平性**：C++ 参考本身是折叠的；native 只有具备同类优化才可比。为避免“只赢在折叠”，必须同时报告 `loop_sum_real`（`args()`/`volatile` 阻止折叠）：
  - C++ 真实循环（volatile n）：~29 ms，250M 指令/69M 周期；
  - native 目标：M1 ~35–45 ms（接近 Go 35.8/超过 Java 71），M2/M3 展开后 ~15–25 ms（快于 C++ 真实循环与 Go）；
  - 折叠版：~1 ms，与 C++ 折叠版 ~1x。
  最终 `benchmarks/RESULTS.md` 建议增加 `loop_sum_real` 行/列并保留原有 `loop_sum` 与说明。**不要**为了 let `loop_sum` 变快而对单一基准做模式匹配；闭式优化是编译器常规优化（gcc 也做）且必须可回退。
- **不推荐**：在常量传播前用解释器跑 50M 次循环（编译时间爆炸）；用闭式但没有溢出/回绕保护。

### 4.5 运行时优化细节

1. **分配器**：
   - 当前工作树的锁按 §2.7 加单线程快路径（`h_threads_active` 用 `stlr/ldar`）或 TPIDR 每线程 arena。
   - 保持 bump 16 字节对齐、16 MB mmap 区域；可考虑把 `movAbs` 全局地址改为 `adrp+add` 两指令（当前 `movAbs` 4 条，`h_rt_alloc` 每次要访问 3 个全局地址 + 锁 = 多 ~20 条）；`arm64` 加 `adrp/add` 或让 `movAbs` 优化 32 位偏移范围（0x400000/0x410000 区域可用 `adrp+add` 2 条）。这能同时缩减所有运行时访问全局的开销，风险低。
   - **无 GC/不回收**：bump 分配器永不释放；`realloc` 复制后旧块泄漏；数组增长累计旧缓冲、clone 产生垃圾。基准中 sort RSS 31.7MB vs C++ 18.5MB 已体现。短期：数组初始容量/增长策略、`realloc` 字复制、减少不必要 clone（`isFreshExpr` 已做）可缓解；长期需要引用计数/arena/GC 方案（不属于本轮基准目标，但 native 作为唯一后端时应列入路线图）。
2. **复制/比较原语**：实现共享的 `h_rt_memcpy/str_eq/str_cmp` 字级实现（8 字节对齐；尾部逐字节）；`h_rt_realloc` 用 8 字节块拷贝（16.78MB→2.1M 次迭代）；`h_copy_block`、`str_concat`、克隆辅助共用；注意源/目标重叠（realloc 不重叠；concat 新分配；copy_block 不重叠）。测试覆盖长度 0..33、非 8 倍数、重叠禁止、字符串内嵌 NUL/UTF-8。
3. **数组**：
   - `push` 内联快路径（§3.3 P0-6）；`slice` 直接分配精确 cap 并 bulk copy（替换逐元素 push）；`insert/remove` 用 `ldrReg/strReg` 移位；`first/last` 的 Option 16 字节分配可保留；`contains` 对 Int/Bool/Float 内联比较，避免每元素 `bl eq`；`map/filter/reduce/any/all/find` 的闭包调用开销是另一热点（见闭包/内联）。
   - `Array<Bool>` 位打包（§4.6）。
4. **排序**：见 §2.5/§3.4。实现要点：
   - 为 `Int`/`Float`/`String` 各生成专用排序例程（在 `native_rt_str.cpp` 用 C++ 模板/生成器发射），标量比较内联；`String` 比较用 `h_rt_str_cmp` 直接调用或字级比较；
   - introsort 结构和 `std::sort` 同级（median-of-3/ninther + 插入排序 + 堆排序深度兜底）；非稳定允许（SPEC 未承诺稳定）；
   - Int 可选基数排序：`n` 大（如 ≥1<<16）时 4 趟 16-bit LSD；signed 映射 `key ^ (1ULL<<63)`；直方图 65536×8=512KB 用 `h_rt_alloc`（或静态/栈外）；第二缓冲 `n*8`；小数组/introsort 回退；注意 bump 内存峰值 +16MB（可接受）与正确性（负数、重复、INT64_MIN/MAX）。
   - 保留通用 `h_rt_arr_sort(x0=arr, x1=cmp)` 供 JSON/内部或未来泛型排序；`emitArrayMethod sort` 按元素类型选择专用标签，不再生成 `ensureCmpHelper`（或仅 String 用）。
5. **Map**：§3.5 P2-5。哈希函数应基于 H 相等语义：Int 恒等/混合、Float 位模式（NaN：eq 语义是 fcmp EQ，NaN != NaN，哈希需一致但碰撞仅影响性能，可用位模式混合）、String FNV-1a（已有 `h_rt_str_hash`）、Bool 0/1、Struct 按字段组合、Enum tag+payload、Array 逐元素（需与 `==` 的递归 eq 一致；若 Array 不可作 Map key 则无需）。
6. **String/format/IO/JSON**：§3.5 P2-6/P2-7。`format` 动态路径（非字面量）当前 `emitDynamicFormat` 逐段解析/拼接；改为 builder 逐段追加，保持错误消息与参数计数检查。`print`/`println` 对 Int/Bool 直接格式化（避免 `h_rt_i64_to_str` 分配）到栈缓冲后 `write`；stdout 缓冲减少 syscall。`h_rt_i64_to_str` 可换常量除法（除以 10 用 magic）。
7. **函数值与闭包**：静态闭包（§4.2）；无捕获 lambda 的代码指针也可放静态；带捕获 lambda 仍需 `h_rt_alloc`；高阶数组方法可用闭包调用快路径（避免参数槽→寄存器搬运，直接 ABI 传参）。
8. **Option/Result**：每次 `Some/None/Ok/Err` 都 `h_rt_alloc(16)`（`emitMakeOptResult`），在 `first()/last()/pop()/find()/parse_int()` 等路径高频分配；`Option<Int>` 可考虑栈内联表示（大改，风险高，暂缓）；可做小对象分配优化/池化（bump 本身快；当前主要瓶颈是调用/复制不是分配）。

### 4.6 `Array<Bool>` 位打包方案（sieve 的关键）

**布局**：`Array<Bool>` 的 `data` 区按 64 位字打包（bit i = `data[i>>6] >> (i&63) & 1`），`len` 在 `[0]`，`cap` 以元素计或字计（需在 header 明确；建议 cap 按元素，实际分配 `ceil(cap/64)*8`，不对外暴露）。空/1 元素仍分配 header。`filled_array(true,n)` 初始化为全 1（首个字按 n 截断或尾部位保持 0 以保证越界/遍历安全）；`false` 清零。

**需要适配的操作**（全部按元素类型 `T=Bool` 分支，codegen 静态可知，runtime 辅助只在已知类型的 helper 中生成）：
- 索引读/写：`arr[i]`/`arr[i]=v`（`evalIndex`、`evalAssign` 的 array fast path 与通用 `emitPlaceAddr` 路径）；边界检查同普通数组；
- `evalFor` over Array<Bool>（逐位解包，或按字循环）；
- `emitArrayMethod`：`len/is_empty/push/pop/insert/remove/clear/reverse/contains/first/last/slice/map/filter/reduce/any/all/find`（`sort` Bool 不支持）；`join` 仅 String 数组；
- `evalArrayLit`（`[true,false,...]` 填充位）；
- `filled_array`（`evalBuiltinCall`）；
- `emitCloneHelper`（浅/深：位数组无嵌套元素，直接复制 `ceil(len/64)*8` 字节；注意 cap）；
- `emitEqHelper`（按位比较，尾部掩码）；
- `emitStrHelper`/`evalToStrBits`（若支持打印 Array 则需展开；当前可能不支持）；
- `emitArrayMapFilterReduce` 等（元素读写均经上述 helper 即可统一）；
- `emitCopyBlockHelper`/运行时 `h_rt_arr_clone_shallow`、`h_rt_arr_slice`（`native_rt_str.cpp`）——后者按 8 字节槽假设；需为 Bool 数组单独实现或让 codegen 不走这些通用路径。
- `Array<Array<Bool>>`、Struct 含 `Array<Bool>` 克隆/相等递归均自动走类型化 helper；`Map<Array<Bool>,V>` 若有 hash 也需对应。
- JSON 不直接使用 `Array<Bool>`（Json 有自己的节点），无冲突。

**指令数与收益**：
- 内层 `is_prime[j]=false`：`lsr wordIdx, j, #6; lsl bit, j, ...`（或 `lslv mask, 1, j` 低位）；`ldr w, [base, wordIdx, lsl #3]`；`bic w, w, mask`；`str w,...`；`add j,j,p`；`cmp j,n`；`b.le` ≈ 10–12 条，但内存 1.25 MB 驻留 L2，IPC 高（C++ bit 版 538M 指令却仅 177M 周期，IPC 3.0）；H 若达 ~250–300M 指令、IPC 2–2.5 → ~120–150M 周期 ≈ 55–70 ms（**低于 C++ 参考 68 ms 量级**，即 ~1.0x）。
- 最终计数循环：按位解包/掩码测试 ~7–9 条/元素，10M → ~80–90M 指令；填充 ~156k 字，可忽略。
- 预计 sieve 总指令从 940M→~350–400M，周期从 1052M→~150–250M（65–105 ms，**~1.0–1.5x C++**），RSS ~7 MB。
- **分阶段**：若一次性位打包风险太大，先做 **1 字节/元素的字节打包**（只需在数组访问处换成 `ldrb/strb` + `add` 地址、clone/eq 按 len 字节复制/比较）：内层 ~6 条、足迹 10MB；C++ u8 对照是 148.5 ms（2.2x 官方），H 预计 ~180–250 ms（2.6–3.6x）——能过 2x 仍不够稳，因此字节打包只是中间验证，最终目标仍是位打包。注意字节打包也必须同步修改所有 `Array<Bool>` 操作（不能只在索引路径特判，否则 clone/eq/slice 会语义错误）。

**编码器补充**（`src/arm64.hpp/.cpp`）：32 位 `ldr/str`（`ldr w`/`str w`）、`ldrb/strb` 寄存器索引、`ubfx/bfi` 或 `lsl/and` 组合位操作、`tst`（或 `and+cbz`）、`bic`/`orr` 立即数形式（可先 `movz` mask 寄存器）、`adrp/add`（可选）。位打包实现前先加这些指令的编码自测（可复用 `tests/tools/x64_selftest` 的风格，用 objdump 核对）。

---

## 5. 里程碑、目标与验收

### 5.1 阶段目标（以官方 baseline 与指令/周期模型为依据）

| 里程碑 | 内容 | fib | sieve | sort | loop_sum（官方口径） | loop_sum_real | 编译/ELF | 测试 |
|---|---|---|---|---|---|---|---|---|
| **M0** 基线 | probe + WIP 收口 | 现状 5.4x | 6.2x | 3.9x | 140x | 4.7x（vs C++ real） | 3.3ms / 70KB | 235 项 |
| **M1** 直接代码生成+运行时快赢 | P0-1..9 | ~2.5–3.5x（~470–520M 指令；08:46 部分实测 493M/3.85x） | ~3.5–5x（~400–500M 指令，周期受 80MB 限制） | ~2.3–2.7x（~950–1000M 指令；08:46 部分实测仍 1.64B/3.9x） | 不变（~136ms） | ~35–45ms（08:46 实测 42ms） | ≤5ms / ≤85KB | 全过 + 新探针 |
| **M2** 寄存器/线性代码生成 + Bool 位打包 + introsort | P1-1..5 | **~1.3–1.6x**（~40–50ms） | **~1.0–1.4x**（~65–95ms） | **~1.05–1.3x**（~190–240ms） | 不变（除非 P2-3 提前） | ~25–40ms（快于/持平 Go，快于 Java） | ≤6ms / ≤100KB | 全过 + 差分 + 专项 |
| **M3** 常量/强度/闭式 + Map/字符串/JSON | P2-1..8 | **~1.2–1.5x**（~35–45ms；≤1.2x 需递归优化，见下） | **~1.0–1.3x** | **~1.0–1.2x** | **~1.0x（~1ms，闭式）** | **~15–25ms（快于 C++ real 28.8 与 Go 35.8）** | ≤7ms / ≤120KB | 全过 + 随机差分 + fuzz/sanitize |

**fib 的 ≤1.2x 说明**：在常规优化下每条内部调用约 14–15 条指令（总 ~254–270M 指令，已达 C++ 238M 的 1.1x），但 H 每次调用多一次/两次分支+帧保存，IPC 预计 2.5–3.0（C++ 3.4）；预计 40–50 ms（1.35–1.7x）。要稳定 ≤1.2x（≤35.5 ms）需要：
- 在 base 检查后 shrink-wrap 帧（省 4–5 条/非 base）；
- 或实现自递归/尾递归累加器变换（参考 g++ 把 fib 变成“循环+单递归”的形态；这属于较激进的递归优化，应作为独立研究项，不在 M2 承诺内）；
- 或提高 IPC（减少分支/调用往返，用条件选择等）。
建议在 M2/M3 报告中如实列出 fib 的实测倍数；若未达 1.2x 不阻塞整体发布，但不要通过针对 fib 的特判来达标。

### 5.2 预期收益的依据（模型汇总）

- **fib**：M2 目标 ~254–270M 指令 = `14*I + 3*L` 或 `15*I + 3*L`（见 §2.2），相对当前 761M 为 -65%。周期 = 指令/预计 IPC（2.5–3.0）。C++ 238M/69.9M。
- **sieve**：位打包后内层 ~10–12 条×22.85M ≈ 230–274M，计数循环 ~70–90M，填充 ~10M → ~320–380M 指令；内存 1.25MB 使 IPC 回到 2+，预计 150–220M 周期（vs 当前 1052M，约 5–7x 周期改善）。对照 C++ bit 538M 指令/177M 周期（C++ 指令更多但 IPC 3.0）。
- **sort**：introsort 比较 ~52M（std::sort 对照）×（内联比较 ~4–6 条 + 分区/交换）≈ 300M 指令；生成/校验和 ~60–80M；合计 ~360–400M 指令，周期 ~450–550M（对照 C++ std::sort 282M 指令/367M 周期 + 生成/校验和 47M 指令/64M 周期 = 328M/431M）。H 多出的 15–30% 来自运行时/用户循环不如 g++ 极致，故目标 1.05–1.3x。
- **loop_sum**：真实循环 5 条/iter = 250M 指令，IPC 2.8 → 89M 周期 ≈ 37ms；展开 4x 多累加器 ~2.8 条/iter ≈ 140M 指令/45M 周期 ≈ 19ms；闭式 = O(1)。

### 5.3 度量与验收协议

- **墙钟**：安静机器、全新进程、每基准 5 次取中位数；同时报告 `benchmarks/RESULTS.md` 的官方 3 次中位数口径；记录 CPU 负载/频率（`cycles/ms` 可判断是否降频）。
- **指令/周期**：`probe.py`（perf_event_open），记录每进程总量与 IPC；**每次优化对比以指令数为主**（不受负载影响），内存受限基准（sieve/sort）同时看周期。
- **编译时间/ELF**：`hydrogen build <bench> --backend=native --release -o /tmp/...` 计时（5 次中位数），`ls -l` 大小 + `readelf -l` 段大小；预算见 §3.1。
- **RSS**：`wait4` rusage 记录，防止位打包/排序临时缓冲造成意外内存膨胀。
- **性能回归门禁**：M1/M2 每个合入项跑 4 基准 + 微基准 + `make test`；阶段末跑全量。墙钟门禁只在安静环境/固定频率下作为辅助，不因抖动误判。
- **公平性**：C++ 参考保留 `g++ -O3 -DNDEBUG -std=gnu++20 -fwrapv`；Go/Java 固定版本；新增 `loop_sum_real` 作为真实循环指标；报告中同时列出折叠版与真实版、以及是否使用了算法升级（introsort/基数排序、Map 哈希）——这些是标准库/运行时改进，不是语言特判，但必须透明。
- **输出正确性**：所有基准输出与 C++/Go/Java 版本逐字节一致；`sort` 结果与 `std::sort` 相同（非稳定但相同输入值排序结果确定；重复值无差异）；`loop_sum` 折叠版与真实版结果一致。

### 5.4 风险与回退

| 风险 | 影响 | 缓解/回退 |
|---|---|---|
| 寄存器分配/目标代码生成语义回归（值语义、求值顺序、panic、闭包、match、泛型） | 高 | 分小步合入；保留“所有新快路径失败时回退到现有栈式路径”的开关（编译期/环境变量或按形态判定）；每步跑 `make test` + `native_diff.py` + probes；专门增加地址取用/跨调用/Float 测试 |
| Bool 位打包改动面大、与现有 Array helper 冲突 | 高 | 先做字节打包验证路径；把所有 Array<Bool> 操作集中到类型化 helper；新增大量差分/边界探针；在 `Array<Array<Bool>>`、clone/eq/slice/for/map/filter 上重点测试；必要时以“Array<Bool> 专用运行时 helper”隔离 |
| 排序算法替换出现边界/NaN/重复稳定性问题 | 中 | 与 C++ std::sort 结果和现有 sort 测试逐项比对；空/1/2/重复/逆序/负数/INT64 极值/NaN；Int 基数排序先做随机差分再启用；保留堆排序作为深度兜底 |
| 闭式优化语义错误（回绕/无限循环/边界） | 中 | 128 位中间量 + 显式守卫 + 不满足回退；针对 `n` 随机（含 INT64_MAX/负值/0/步长>1）与 C++ 后端输出做差分；不要折叠含副作用/可能 panic 的循环体 |
| Map 哈希改动 ABI 牵连 JSON/测试 | 中 | 版本化/新增 hash 回调参数；保留线性扫描 fallback 开关；现有 map/json 测试全量回归；键类型 hash/eq 一致性单测 |
| 性能优化导致 ELF/编译时间超预算 | 低–中 | 新 helper 按需发射；合并重复排序/复制例程；监控 RX 33.5KB+30KB 余量；不无脑内联 |
| X20 约定不一致/线程 runtime 回归 | 中 | 合入前由 lead 确认 TPIDR_EL0 方案并统一所有 runtime 的 X19–X28 保存；加 `tests/tools/rt_thread_test` + 多线程分配压力测试；保留 X20 时用 9 寄存器方案 |
| 浮点寄存器 callee-saved 假设错误 | 中 | 暂不把 Float 跨调用放 D8–D15；若要做，先修 math/float 模块并加 ABI 自测（调用前后 D8–D15 不变） |
| 只优化基准、真实程序无改善 | 中 | 本文同时列出 Map/clone/format/concat 微基准与 JSON/IO/HTTP 路径；阶段验收包含微基准与真实程序用例 |

---

## 6. 建议代码改动点清单（文件/函数级）

> 行号为 0.3.0 基线，仅助定位；实现时以函数名为准。新增文件是否采用 LIR 由实施者决定（用静态热点分配可先不加文件）。

### 6.1 `src/native_codegen.cpp` / `.hpp`

| 函数/位置（基线行） | 改动 | 阶段 |
|---|---|---|
| `allocSlot/stLocal/ldLocal`（L482/516/527）、`loadSlotBits/loadSlotToResult/storeResultToSlot`（L546/551/560） | 保留帧槽回退；与局部寄存器映射/溢出集成（WIP 已有基础） | M0/M2 |
| `emitPrologueAndParams`（L1627）、`finishFunction`（L1663） | 只保存使用过的 callee-saved；成对保存；leaf/按需帧；shrink-wrap（可选）；帧槽/溢出 | M2 |
| `emitFunction`（L1680）、`emitLambdaBody`、`emitMethod`、`helperPrologue/Epilogue`（L~700） | lambda/helper 启用分配；内联入口；尾调用 | M2/M3 |
| `genStmt`（L1883）、`evalBlock`（L1948）、`genBlock`（L1936） | void/值上下文；死结果消除；局部声明分配权重 | M1/M2 |
| `evalWhile`（L1950）、`evalFor`（L1976）、`evalIf`（L2944） | 条件直接分支；半开区间归一化；for 变量/数组长度入寄存器；去掉尾部 `movz` | M1/M2 |
| `evalExpr`（L2165）、`evalUnary`（L2318）、`evalBinary`（L2417）、`applyBinaryOp`（L2338） | `evalInto`/值驻留；立即数运算/比较；短路条件；常量折叠/强度削减 | M1/M2/M3 |
| `evalAssign`（L2606） | 直接写目标寄存器（`s += i` / `i += 1`）；数组/Map 路径用新寻址；死结果 | M1/M2 |
| `evalIndex`（L2813）、`emitLoadElem/emitStoreElem`（L~590） | 缩放寻址 `ldrReg/strReg`；预计算 data 指针；Bool 打包读写；边界检查缓存/消除 | M1/M2 |
| `evalArrayLit`（L2875）、`evalBuiltinCall`（L3881，`filled_array`/`len`/`min`/`max`/`abs`/`print`/`format`） | Bool 数组初始化；快路径；打印/格式化 builder；内建内联 | M2/M3 |
| `emitArgSetup`（L3206）、`loadCallRegs`（L3248）、`emitCallLabel`（L3265）、`emitCallWithReceiver`（L3274）、`emitClosureCallSlot`、`evalClosureCall`（L3379）、`evalCall`（L3412） | 直接参数/接收者传递、去栈往返；>8 参数；尾调用；静态闭包；内联入口 | M1/M2/M3 |
| `emitCloneHelper`（L757）、`emitEqHelper`（L901）、`emitCmpHelper`（L1354）、`emitCopyBlockHelper`（L721） | 字复制；浅数组 bulk；Bool 打包；排序不再用 cmp helper（或仅 String）；hash helper（Map） | M1/M2/M3 |
| `emitArrayMethod`（L5137，尤其 `push`/`sort`/`slice`/`contains`/`insert`/`remove`/`first`/`last`/`map/filter/reduce`） | push 内联；sort 按类型专用；Bool 数组支持；bulk slice/clone；内联标量 contains | M1/M2 |
| `emitPrintLike`（L3735）、`emitFormat`（L3814）、`emitDynamicFormat`、`emitFormatHelper`（L1109）、`emitToStrBits`/`evalToStrBits`（L633）、`emitStrFromSlot`（L3686） | builder/直接写缓冲；少分配；动态格式一致 | M3 |
| `evalMethodCall`（L4729）、`emitMapMethod`（Map） | 哈希 Map ABI/hash helper；快路径 | M3 |
| 新增 `emitCondBranch`/`emitCompareBranch`/`evalInto`/`LocalAlloc`（或 `native_lir.*`/`native_opt.*`） | 条件/目标代码生成/局部分配/常量折叠/强度削减/闭式/内联 | M1–M3 |

### 6.2 `src/arm64.hpp` / `.cpp`

- 新增：`ldrW/strW`（32-bit）、`ldrbReg/strbReg`、`add`/`sub` 带 `lsl #imm`、`cmp`/`addi` 大立即数辅助、`ubfx/bfi`（位打包）、`tst`、`mulh`（`smulh`/`umulh`，常量除法/基数排序）、带 SP 偏移的 `stp/ldp`（成对保存）、可选 `adrp/add`（全局地址 2 条替代 `movAbs` 4 条）、`ldrsb` 等。每项加编码自测（objdump 对照，可参考 `tests/tools/x64_selftest.py` 模式）。
- 注意 `mov(rd, SP)` 编码为 XZR 的陷阱；`movAbs` 当前 4 条指令，热路径全局访问多时值得优化。

### 6.3 `src/native_runtime.cpp`

- `h_rt_alloc`（L340）：单线程快路径/线程标志或 TPIDR arena；`adrp/add` 全局地址；保持 `mmap` 区域与 OOM 路径；确保线程锁释放（已有）。
- `h_rt_realloc`（L392）：8 字节块复制 + 尾部。
- `h_rt_str_concat`（L494）、`h_rt_str_eq`（L203）、`h_rt_str_cmp`（L233）：8 字节块 + 尾部；可抽公共 helper。
- `h_rt_arr_push`（L556）：保留慢路径；可减少保存寄存器（仅用 x0-x15 或按需保存）；与内联快路径配合。
- `h_rt_arr_filled`（L592）：Bool 位打包/字节打包分支（通过 codegen 选择不同 helper）；普通类型可用多元素展开。
- `h_rt_arr_sort_int`（L658）：升级/introsort/radix 或由 `native_rt_str.cpp` 新例程取代；确保 codegen 真正调用。
- `h_rt_i64_to_str`（L431）：常量除法或直接格式化到 builder；可选 `h_rt_str_builder_*`。
- 作为共享底层：`h_rt_memcpy`/`h_rt_memcmp`/builder（新标签，ABI 保存 x19–x28/SP；只用 x0–x18）。

### 6.4 `src/native_rt_str.cpp`

- `emitArrSort`（L270，`h_rt_arr_sort`）：保留通用 comparator 版本；新增 `h_rt_arr_sort_int/_float/_string`（introsort/radix）；`h_rt_arr_clone_shallow`、`slice`、`contains`、`first/last` 等：bulk/字复制、内联标量比较；`h_rt_str_slice/trim/replace/to_upper/...`：字复制（非基准，但普通程序）。
- `h_rt_str_hash` 已存在（供 Map/String哈希）。

### 6.5 `src/native_rt_map.cpp` / `.hpp`

- 重写 `h_rt_map__find`/`h_rt_map_set`/`get`/`contains`/`remove`/`keys`/`values`/`clone` 为开放寻址哈希表；header 增加状态/容量字段；新增 hash 回调参数或类型标签；同步 `native_rt_json.cpp` 所有 `h_rt_map_*` 调用（`ev_json` 对象键排序仍用 keys+sort）；`tests/tools/rt_map_test.cpp` 更新；保持值语义 clone 回调。

### 6.6 `src/native_rt_json.cpp` / `native_rt_io.cpp` / `native_rt_math.cpp`

- JSON：stringify/pretty 用 builder（避免 O(n²) 拼接）；解析用哈希 Map；escape/字面量扫描字级；浮点序列化限制见 runtime-parity 任务。
- IO：stdout 缓冲/批量写；`read_line`/`read_file` 的字复制；`exec` 缓冲。
- math/float：如需使用 D8–D15 作为 callee-saved，先改这些模块保存/恢复 D8–D15，或限制其只用 D0–D7。

### 6.7 测试/工具/文档

- `tests/tools/perf_probe/`（本文新增）：`icount.c`、`probe.py`、`variants/`、`micro/`、`README.md`。
- 新增差分探针（由后续实现任务添加）：`tests/native_probes/` 或 `tests/native/` 下 Bool 数组、寄存器分配/跨调用、尾调用/多参数、排序边界、Map 哈希、字符串字复制、闭式循环回绕等；`tests/native_diff.py` 自动覆盖。
- `benchmarks/RESULTS.md`：实现阶段更新 native 列，并建议增加 `loop_sum_real` 行/列与说明（本任务不改 benchmarks/）。
- `docs/COMPILER.md`/`docs/ROADMAP.md`：实现阶段同步寄存器约定（X20/TPIDR）、Bool 数组表示、排序算法、Map 哈希与限制。

---

## 7. 测试回归清单

### 7.1 每次改动必跑

```bash
make -j4                                  # 构建（注意与并行 agent 协调，避免同时写 build/）
make test                                 # 235 项：run/native/native_probes/cli/project/fmt/lsp 等
python3 tests/native_diff.py              # C++ vs native 差分：run 48 + probes 36 + compile_fail 4
# 或按需单项：python3 tests/native_diff.py --only <name>
# 运行时模块自测（改了运行时模块时）：
g++ -std=gnu++20 -O1 -Isrc tests/tools/rt_str_test.cpp src/native_rt_str.cpp src/native_runtime.cpp src/arm64.cpp -o /tmp/rt_str_test && /tmp/rt_str_test
# 其余 rt_{map,json,io,math,net,thread}_test 同理
bash tests/run_sanitizers.sh              # 前端/原生构建 sanitizer
python3 tests/fuzz_smoke.py               # fuzz smoke
python3 benchmarks/run_bench.py           # 安静环境、固定版本工具链；只读运行
python3 tests/tools/perf_probe/probe.py   # 指令/周期归因
```

### 7.2 各优化项专项回归

- **条件/分支融合**：`&&`/`||` 短路与副作用（`side()` 调用次数）、`!`、Float NaN 比较、String 比较、if/else 值 vs Unit、while/for 边界（0 次、1 次、INT64 极值）；差分 C++ 输出。
- **调用 ABI/参数**：参数从左到右副作用顺序（如 `f(g(), h())`，打印顺序）；0/1/8/>8 参数；Int/Float 混排；Unit/Never 参数；方法接收者求值顺序；`map[key].push` 的 `commitArr`；闭包调用；异常/panic 路径。
- **寄存器分配**：跨调用局部（递归、多次调用间使用）、>9 个标量局部/嵌套作用域、Short-circuit/分支合并处的活跃性、地址取用局部（字段/数组方法/嵌套修改）、Float 参数/局部、match 绑定、for 迭代变量、lambda/helper、deep recursion。
- **数组寻址/边界**：负索引/越界 panic 消息与退出码一致（`tests/native/panic_oob`）、长度 0/1、`i` 为负/非简单表达式、`for` 修改保护。
- **字复制/克隆**：字符串长度 0..33 与各种跨 8 字节边界；concat/eq/cmp（含 NUL/UTF-8）；`realloc` 增长 4→…；struct 大小 0/1/2/3/4/8/17 字段；数组浅克隆独立性与深克隆（嵌套数组/struct/Map）。
- **Bool 位打包**：`filled_array(true/false, n)` n=0/1/63/64/65/127/128/10M；索引读写边界；push/pop/insert/remove/slice/clone/eq/contains/first/last；`for x in bool_arr`；map/filter/reduce/any/all/find；`Array<Bool>` 作为参数/返回值/struct 字段/嵌套 `Array<Array<Bool>>`；值语义修改独立性；C++ 输出逐字节一致。
- **排序**：空/1/2/全相等/已排序/逆序/大量重复/负数/INT64_MIN/MAX/随机；Float 含 NaN（保持现有语义与 C++ 对照）；String 空串/前缀/长串/UTF-8；大数组内存；`sort` 方法调用后数组一致性；与 C++ `std::sort` 排序结果一致。
- **Map 哈希**：Int/String/Bool/Float/Struct/Enum/Array 键（若允许）；覆盖/删除/tombstone/扩容/清空；`keys()/values()` 内容集合正确；`Map == Map`；JSON 对象解析/序列化；`clone` 独立性；碰撞构造测试（同 hash 不同 key）；`rt_map_test` 全过。
- **闭式/常量折叠/强度削减**：`loop_sum` 折叠版与真实版一致；随机 `n`/起始值/步长（含负数、0、INT64_MAX/INT64_MIN+1、溢出回绕）与 C++ 后端输出比对；`/0`、`%0`、`INT64_MIN/-1`、负数取模、移位越界 panic 语义；不折叠有副作用的循环体；编译时间不因常量折叠爆炸。
- **内联/尾调用/多参数**：深递归不爆栈；泛型/trait/闭包中的内联正确性；`return f(...)` 尾调用结果/栈；参数多于 8 个。
- **运行时/格式**：`tests/run/json_builtins`、`fmt`、`io` 系列；`format` 动态/字面量/错误消息/参数过多过少 panic 逐字节；`println` Int/Bool/Float/String/Unit/结构体（支持范围内）输出；stdout 缓冲不丢输出；`exec`/TCP 测试（如改动 IO/网络）。
- **构建产物**：`readelf -l` 无 PT_INTERP；`--backend=native` 自包含（无 PATH/CXX 依赖）；ELF 大小/编译时间在预算内；不引入外部工具链依赖。

### 7.3 在实现任务中补充的测试文件

- `tests/native_probes/bool_array_*.hydro`（位/字节打包全套，含边界长度/克隆/相等/方法）；
- `tests/native_probes/sort_*.hydro`（极值/重复/NaN/String）；
- `tests/native_probes/regalloc_*.hydro`（跨调用/地址取用/作用域/参数顺序）；
- `tests/native/loop_fold_*.hydro`（闭式/回绕/回退）与 `tests/native/tailcall_*.hydro`、`multi_arg_*.hydro`；
- 运行时自测更新：`rt_map_test`（哈希/tombstone/碰撞）、`rt_str_test`（字复制边界）、`rt_json_test`（builder 后逐字节）；
- `tests/tools/perf_probe/probe.py` 作为性能回归辅助（不作为正确性测试门禁）。

---

## 8. 附录：复现命令与 `tests/tools/perf_probe/`

```bash
# 1) 构建探针（不修改仓库，所有产物在 /tmp）
python3 tests/tools/perf_probe/probe.py --runs 3
# 分节运行：
python3 tests/tools/perf_probe/probe.py --section bench
python3 tests/tools/perf_probe/probe.py --section variants
python3 tests/tools/perf_probe/probe.py --section micro

# 2) 手工测单文件（示例）
gcc -O2 tests/tools/perf_probe/icount.c -o /tmp/icount
./build/hydrogen build benchmarks/fib.hydro --backend=native --release -o /tmp/fib
/tmp/icount /tmp/fib

# 3) 反汇编（无节头二进制）
aarch64-linux-gnu-objdump -D -b binary -m aarch64 --adjust-vma=0x400000 /tmp/fib > /tmp/fib.asm

# 4) C++ 参考（与 benchmarks/run_bench.py 相同 flags）
g++ -O3 -DNDEBUG -std=gnu++20 -fwrapv benchmarks/fib.cpp -o /tmp/fib_cpp
/tmp/icount /tmp/fib_cpp
```

`tests/tools/perf_probe/` 内容：

| 文件 | 用途 |
|---|---|
| `icount.c` | `perf_event_open` 子进程指令/周期计数（无 root/无 perf） |
| `probe.py` | 一键构建并输出基准/阶段变体/C++ 对照/微基准表 |
| `variants/sort_gen.hydro` | sort 生成阶段（LCG+push） |
| `variants/sort_nosort.hydro` | 生成 + sort（无校验和） |
| `variants/sort_pushonly.hydro` | 纯 push 循环（量化 push/realloc） |
| `variants/sieve_fill.hydro` | filled_array + O(1) 写（量化填充） |
| `variants/sieve_nocount.hydro` | 填充 + 标记循环（无最终计数） |
| `variants/loop_sum_real.hydro` | 真实循环 loop_sum（args 防折叠） |
| `variants/sort_phases.cpp` | C++ sort 三阶段对照（gen/`+sort`/full） |
| `variants/sieve_layout.cpp` | C++ sieve 三种 Bool 布局（u8/i64/bit）对照 |
| `variants/loop_sum_real.cpp` | C++ `volatile n` 真实循环对照 |
| `variants/sort_counts.cpp` | 堆排序操作计数（比较/交换/sift 步数） |
| `micro/*.hydro` | Map/clone/alloc/format/concat 运行时微基准 |

**测量注意事项**：
- 共享机器上墙钟可因其他 agent/CPU 频率漂移 2–3x（本次写作期间 08:40 复测就出现过）；请以指令数/周期数和安静环境复测为准，并在报告中注明时间/负载。
- C++ 参考进程启动含 libc/stdio（~1M 指令）；H native 启动约 1–2K；对 `loop_sum` 折叠版这类 ~1ms 基准，启动差异不可忽略，需说明。
- `icount` 依赖 `perf_event_paranoid ≤ 2`；若受限，可退回用 `probe.py` 的墙钟 + 反汇编解析模型（本文的模型即由 `sort_counts.cpp` 等推导并已与实测核对）。

---

*本文档为分析/计划，不含生产代码改动；实现阶段请按 §6/§7 逐项落地并回填实测数据。*
