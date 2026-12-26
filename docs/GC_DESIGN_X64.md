# Hydrogen x86-64 运行时保守 GC 设计（x86_64-linux + x86_64-windows）

> 状态：**已实现并默认启用**（x86-64 Linux 与 x86-64 Windows PE64）。
> 共享语义（常量、大小类、阈值、三形态、线程门控、禁用条件）以
> [`docs/GC_DESIGN.md`](GC_DESIGN.md) 为权威；本文记录 x64 特有的实现、与
> ARM64 的差异、x64 侧验证结果与限制。
> 最后更新：2026-12-26；验证二进制 `/tmp/build-gc-x64/hydrogen`
> （`make -j4 BUILD_DIR=/tmp/build-gc-x64`，工作树源码）。

## 1. 改动范围

新增：

- `src/x64_gc.hpp`：x86-64 共享 GC/分配器机器码发射器
  （`emitX64GcRuntime`、`emitX64AllocRuntime` 及 OS 映射辅助
  `emitGcOsMap`/`emitGcOsUnmap`）。Linux 与 Windows 共用同一份实现，OS 差异只
  在 `mmap/munmap`（Linux 系统调用）与 `VirtualAlloc/VirtualFree`（Windows API，
  Win64 ABI + 48 字节影子空间 + 16 字节栈对齐）之间。
- `tests/gc/x64_*.hydro`（11 个夹具 + `.out` 金标；含 2026-12-26 回归新增的
  `x64_unaligned_ptr`）、`tests/gc/run_gc_x64.py`（Linux + 可选真实 Windows
  验证，并把 `tests/run/game_codecs.hydro` 作为 `corpus/game_codecs` 回归）、
  本文档。

修改：

- `src/x64_runtime.cpp`：
  - 删除旧的 Linux bump 分配块与 Windows `emitX64WinAlloc`；
  - `emitX64Runtime` 在 GC 元数据区（`h_gc_meta_lo .. h_gc_meta_hi`）内发射全部
    x64 GC 全局量（含 1024 项区域表与 4352 槽空闲链头），随后调用
    `emitX64GcRuntime` + `emitX64AllocRuntime`（两种目标统一）；
  - `_start` / `h_entry` 在调用 `h_main` 之前把当前 RSP 存入 `h_stack_top`；
  - 线程存活计数 `h_gc_threads`（LOCK XADD）：Linux 在 `clone` 之前 +1、clone
    失败 −1、worker 正常退出与 worker panic 退出各 −1；Windows 在
    `CreateThread` 之前 +1、创建失败 −1、`h_win_thread_entry` 正常结束与 worker
    panic 路径各 −1；
  - `h_rt_raw_alloc` 入口置 `h_gc_disabled=1`（sticky）。
- `src/x64.cpp`：`buildElf` 与 `buildDynamicElf` 在解析 fixup 之前自动绑定
  `h_data_lo=0`、`h_data_hi=data.size()`（若未显式绑定）；动态 ELF 的
  GOT/PLT/dynsym 等动态表在更晚追加，不进入数据段根范围。
- `src/x64_win.cpp`：`buildPe64` 在解析 fixup 之前自动绑定 `.data` 的
  `h_data_lo=0`、`h_data_hi=data.size()`。
- `src/x64_codegen.cpp`：Windows KERNEL32 导入表新增 `VirtualFree`（回收旧标记
  工作栈用）。
- `tests/windows/run_windows_tests.py`：`KERNEL32_IMPORTS` 同步加入
  `VirtualFree`；`h_entry` 字节模式期望同步为新的序言
  `and rsp,-16; mov [rip+h_stack_top], rsp; call h_main; ...`（非 FFI 21→29 字节；
  FFI 入口前缀 7 字节）。这两项都是 Windows 结构测试对新运行时的必要同步。

## 2. 堆布局与大小类（x64 实现）

与共享语义一致：

- 块头保持 16 字节：`[chunk+0]=tag`（0=区域堆块，1=自定义分配器块）、
  `[chunk+8]=total`（含头），payload=`chunk+16`；String 长度位于
  `[chunk+16]`、数据指针=`chunk+24`。16 字节对齐、零初始化。
- `total = max(32, roundUp16(size + 16))`；`total > 4096` 时再向上圆整到 4 KiB。
  最小 32 保证 payload ≥ 16：空闲链 `next` 存在 `chunk+16`。
- 大小类：`32..4096` 按 16 字节步长（`idx=(total>>4)-1`，1..255）；
  `4096 < total <= 16 MiB` 按 4 KiB（`idx=256+(total>>12)-2`，256..4350）；
  `> 16 MiB` 走单条 `h_gc_free_large` 链，**first-fit、不切分**，复用更大块时
  块头 `total` 不变、整块 payload 清零，返回的 payload 仍满足请求。
- 空闲链头是 `.data` 里一个连续的 4352×8 字节数组 `h_gc_free_lists`；槽 0 与
  4351 保留不用。巨型块头 `h_gc_free_large` 独立一槽。

x64 特有的放置方式：

- **元数据在 `.data`**（`h_gc_meta_lo .. h_gc_meta_hi`，连续布局）：
  `h_heap_ptr`、`h_heap_end`、`h_stack_top`、`h_rt__alloc_lock`、
  `h_gc_region_count`、`h_gc_cur`、`h_gc_alloc_bytes`、`h_gc_threshold`、
  `h_gc_live_bytes`、`h_gc_disabled`、`h_gc_running`、`h_gc_abort`、
  `h_gc_threads`、`h_gc_work_base/top/end`、`h_gc_free_large`、
  `h_gc_regions`（1024 × 48 字节）、`h_gc_free_lists`（4352 × 8 字节）。
  合计约 84 KiB 静态数据。该区间**不参与数据段根扫描**：区域表里的
  `base/top/end` 与空闲链头都是指向堆内部的指针，若被当作根会造成假保留。
  区间外的普通全局（`h_argc/h_argv`、`h_alloc_ready/h_alloc_self`、FFI 全局、
  codegen 的 `const` 单元等）照常扫描。
- 区域表项 48 字节：`+0 base`、`+8 end`、`+16 top`、`+24 block_bitmap`、
  `+32 mark_bitmap`、`+40 保留 0`。所有字段在区域创建时一次性写入。
- 区域本体与位图都直接用 **OS 映射**（绝不经过 `h_rt_alloc`）：
  区域大小 `max(16 MiB, total)`；位图用**一次**映射分配
  `2 * (region_size / 64)` 字节，前半为 block bitmap、后半为 mark bitmap
  （每 8 字节堆空间 1 bit）。`h_gc_regions` 满（1024 个区域）或映射失败时释放
  分配锁并 `panic("out of memory")`（退出 101，不崩溃）。
- 区域永不释放/回缩；`top` 只增。`h_gc_cur` 指向当前 bump 区域表项；
  `h_heap_ptr/h_heap_end` 保留原语义，分别对应当前区域 bump 顶与区域末。
  区域 `top` 在两种时刻同步：切换区域前（旧区域）与 GC 开始前（当前区域）。
- `> 16 MiB` 的请求若不能从巨型链满足，则新建**专属区域**（大小 = 该 total）；
  该区域只含这一块。释放后进入巨型链（不 unmap 区域）。

分配路径（`h_rt_alloc`，详见 §3/§4）：

1. 尺寸上限检查（同旧实现，超限直接 OOM panic）。
2. 自定义分配器分支（仅 Linux 编译期存在）：`h_alloc_ready != 0` 时走原
   alloc-new/zero/tag=1 逻辑，语义与旧实现完全一致；否则按“未就绪”走下面的
   区域分配（此时 `h_gc_disabled` 在自定义分配器程序里从启动起就是 1）。
3. 圆整、加锁、GC 触发判断。
4. 小/中类空闲链弹出 → 整段 payload 清零（长度按块头 `total-16`）→
   置 block-start 位（`h_gc_set_block_bit` 扫区域表按地址定位）→ 返回；
   空闲链为空则走 bump；bump 不够则同步旧 `top`、开新区域、在 base 放第一块。
5. 成功路径把**请求的圆整后 total** 累加到 `h_gc_alloc_bytes`（共享规则：巨型块
   复用时按请求值而非块实际大小计），解锁、恢复全部寄存器、返回 payload。
6. 分配到的块永远零初始化：bump 新页来自 OS 天然为零；空闲链复用显式清零
   `total-16` 字节 payload（含巨型块整块）。

## 3. GC 触发、阈值与启用条件

- 触发点：`h_rt_alloc` 在取得 `h_rt__alloc_lock` 之后、决定分配来源之前。
- 初始阈值 8 MiB；一次完成清扫后 `threshold = max(8 MiB, live_bytes * 2)`，
  `alloc_bytes = 0`。`live_bytes` = 本轮标记到的所有块 `total` 之和。
- 跳过 GC 的条件（全部在锁内检查）：
  `h_gc_disabled != 0`（`raw_alloc` 用过 / 自定义分配器编译期禁用 /
  标记栈失败 / `h_stack_top == 0` 自禁用）、`h_gc_running != 0`（防重入）、
  `h_gc_threads != 0`（有存活 worker）、`h_alloc_ready != 0`（自定义分配器已
  就绪，冗余保险）、`alloc_bytes < threshold`。
- 自定义分配器：编译期即把 `h_gc_disabled` 初始化为 1（与 ARM64 一致），
  tag=1 块不在区域表、永不被扫描/清扫。bootstrap 分配走区域路径但 GC 不运行。
- `h_rt_realloc` 语义保持：tag=1 → alloc-new + copy + 用户 `dealloc`；tag=0 →
  alloc-new + copy `min(oldTotal,newTotal)-16`，旧块留给 GC。GC 在
  `h_rt_realloc` 内部调用 `h_rt_alloc` 时触发的场景下，旧指针保存在
  `h_rt_realloc` 自己的栈槽 `[RBP-8]`，位于被扫描的栈范围内，因此旧块本轮
  不会被回收（`tests/gc/x64_live_set.hydro` 的 20k 数组增长覆盖了这条路径）。
- 触发判断只做若干全局量加载与比较；未达阈值的分配不进入 GC 代码。

## 4. 根与保守候选校验（x86-64 细节）

### 4.1 通用寄存器

x64 有 16 个 GPR（RSP 除外 15 个）。`h_rt_alloc` 在入口**第一条指令序列**就把
`RAX, RCX, RDX, RBX, RBP, RSI, RDI, R8..R15`（共 15 个，120 字节）全部压栈，
之后才做任何可能破坏调用者寄存器的操作；`h_gc_collect` 入口再保存同样 15 个
寄存器。栈扫描范围 `[当前 RSP, h_stack_top)` 自然覆盖这两段保存区以及调用者
帧，所以调用点上的全部 GPR（包括 caller-saved 寄存器里可能残留的堆指针）都是
根。`RSP` 本身不入栈（栈指针不是堆指针）；XMM 寄存器不扫描（H 的 Float 不是
指针，运行时不把堆指针放进 XMM）。保存区布局固定：以 `RBP` 为锚，
`[rbp+0]=R15 ... [rbp+112]=RAX`；返回时把结果写回 `[rbp+112]` 再依次 pop，因
此所有寄存器（含 callee-saved）都恢复到入口值，仅 `RAX` 为返回值。

### 4.2 主线程栈

- Linux `_start`：在 `and rsp, -16` 之后、任何调用（包括
  `#[global_allocator]` 工厂与 `h_main`）之前把 RSP 写入 `h_stack_top`。
- Windows `h_entry`：在 `and rsp, -16` 之后、`call h_main` 之前写入
  `h_stack_top`。
- 收集时扫描 `[当前 RSP, h_stack_top)` 的每个 8 字节字；范围从
  `h_gc_collect` 自己的栈帧底部（`RSP`）开始，包含收集器保存区、
  `h_rt_alloc` 保存区、所有调用者帧。
- 手写 `_start` 的运行时工具（如 `tests/tools/x64_math_test.cpp`）不设置
  `h_stack_top`：收集入口发现为 0 就把 `h_gc_disabled=1` 并直接返回（不扫描
  任何未知栈），与 ARM64 一致。
- 只扫描主线程栈；worker 存活期间 GC 被 `h_gc_threads != 0` 禁止，worker 栈
  永不扫描。

### 4.3 数据段

- 绑定：`buildElf` / `buildDynamicElf`（`src/x64.cpp`）与 `buildPe64`
  （`src/x64_win.cpp`）在解析 fixup 前自动写入 `h_data_lo=0`、
  `h_data_hi=data.size()`（若已存在则不覆盖）。
- 动态 ELF：`h_data_hi` 只覆盖程序自身数据，随后追加的 GOT/PLT/dynsym/rela
  等动态表不扫描（其中只有代码/libc 地址与字符串）。
- PE64：`h_data_lo/hi` 位于 `.data` 节内（RVA 由 `buildPe64` 解析，运行时
  `lea` 得到 preferred VA + RVA）；`.text`/`.idata` 等不扫描。
- 扫描 `[h_data_lo, h_gc_meta_lo)` 与 `[h_gc_meta_hi, h_data_hi)`（见 §2 的
  GC 元数据排除说明）。覆盖 H 全局、惰性 `const` 单元（其指针指向堆块）、
  FFI 运行时全局、字符串字面量等。GOT/动态表、`.text` 不扫描。

### 4.4 候选校验（三形态）

对每个 8 字节字 `w`：

1. **普通 payload 指针**（仅当 `w` 是 8 字节对齐时）：`w-16` 落在某区域
   `[base, top)` 且 block-start 位为 1 → 标记该块。
2. **String / 闭包 env 指针**（仅当 `w` 是 8 字节对齐时）：`w-24` 同上 →
   标记该块。
3. **内部指针**（`unsafe addr_of(arr[i])` / `addr_of(struct.field)` 等，以及
   **所有未对齐的 `w`**）：仅当 `w` 本身落在某区域 `[base, top)` 时，在 block
   bitmap 上从 `w` 的位索引开始向低位找最近的置位 bit（按 64 位 bitmap word 跳
   零字；进入前一个字时把位位置重置为 63，避免位移下溢），得到 chunk 后要求
   **`chunk + 16 <= w < chunk + total`**，否则视为非指针。块头地址
   `[chunk, chunk+16)`、块尾（one-past-end）、块间空闲区/区域外地址都不算根。
   “最近已分配块起点不覆盖 w”即可直接放弃：区域内的空闲块不会被标记，更早的
   已分配块一定在它之前结束，不可能覆盖 w。

> **对齐守卫（2026-12-26 回归修复）**：`mark_word` 在进入形态 1/2 的
> `deltaLoop` 之前执行 `test w, 7; jne interior`，未对齐的 `w` 直接走形态 3。
> 必须如此：形态 1/2 用 `(w-delta-base)>>3` 向下取整得到 bitmap 位索引；若
> `w` 未对齐（例如运行时/代码生成放进寄存器或栈槽的 String 数据字节指针
> `chunk+24+1 = chunk+25`，或任何 payload 偏移 +1..7 的保守内部指针），
> 则 `w-24 = chunk+1` 的位索引与真实 chunk 相同，会命中 chunk 的 block-start
> 位并把 `chunk+1` 当成块起始标记、压入工作栈；工作栈随后从 `chunk+1` 读
> `[chunk+9]`（真实 total 字段的高 7 字节 + payload 首字节）得到巨大的
> “total”，线性扫描越过区域末尾（崩溃 RIP 0x401672 即工作循环的
> `mov (%r12),%rdi`；实测工作栈条目低 3 位为 1，且恰等于真实 chunk+1）。未对齐字改走形态 3 后，按
> “最近 block-start 且覆盖 w”找回真实 chunk，仍能保守保留该块。
>
> 复现与覆盖：`tests/run/game_codecs.hydro` 的 `zlib_roundtrip`（先 300 字节再
> 70000 字节 inflate，`/tmp/repro_gc2.hydro`、`/tmp/repro_gc3.hydro` 为最小
> 复现）在 16 MiB 区域内产生大量数组增长/字符串拼接；GC 在该程序第二次
> inflate 时触发，旧实现在 `sweep` 前崩溃（SIGSEGV，guest 地址为区域末尾）。
> x64 新增回归夹具 `tests/gc/x64_unaligned_ptr.hydro`（两个仅通过
> `chunk+17` 与 `chunk+25` 保留的 worker 数组，分别覆盖形态 1 与形态 2），
> `run_gc_x64.py` 另把 `tests/run/game_codecs.hydro` 作为 `corpus/game_codecs`
> 固定回归；ARM64 的同类对齐隐患由 lead 在共享实现侧同步修复（见
> `docs/GC_DESIGN.md`）。

标记动作：计算 `j=(chunk-base)>>3`，若 mark bitmap 对应位已置则直接返回（去
重）；否则置位、`live_bytes += total`、把 chunk 压入标记工作栈。

> **正确性理由与代价**：H 的运行时值只有 payload 指针与 String/env 指针两种
> 规范形态；`unsafe` 代码可以合法持有任意块内偏移指针（例如像素缓冲区基址、
> 数组元素地址），若只按前两种形态校验，这些块在唯一引用是内部指针时会被误
> 回收并导致 UAF。第三形态只做“最近已分配块并覆盖 w”的保守判断：任何真实
> 指向已分配块 payload 内部的指针都满足它。代价是假阳性——栈/数据/旧字段中
> 恰好等于合法 payload 地址的整数、字符串字节序列等会多保留对应块（最多连带
> 整张可达图）；区域外的整数、代码地址、栈/数据地址不进入慢路径。正常
> payload/String 指针（8 字节对齐）命中前两种快速形态，第三形态处理所有未
> 对齐值与 `unsafe` 内部指针及少数残留值。

### 4.5 标记工作栈

- 首次需要时用 OS 映射分配 2 MiB 的 chunk 指针栈；满时 `mmap`/`VirtualAlloc`
  新映射（大小翻倍）、拷贝 `[base, top)`、释放旧映射（Linux `munmap`，
  Windows `VirtualFree`）。
- 分配/扩容失败：置 `h_gc_abort=1`（后续 `mark_word` 直接返回）；收集器在
  根扫描/工作循环中检查 abort，发现后转到终止路径：清零所有区域的 mark
  bitmap、`alloc_bytes=0`、阈值不变、`h_gc_disabled=1`、`h_gc_running=0`，
  本轮不清扫（堆内容不变，不会误回收）。
- 工作循环弹出 chunk，扫描 `[chunk+16, chunk+total)` 每个 8 字节字（字符串
  字节也扫）；深度链/环由显式工作栈迭代处理，不依赖机器递归栈，mark 位去重
  保证每块至多入栈一次。

## 5. 清扫

按区域表顺序对每个区域从 `base` 走到 `top`，用 `[chunk+8]` 的 `total` 步进：

1. `tag == 1` 的块直接跳过（按共享规则绝不触碰；区域里的块实际恒为 tag=0，
   此处只是防御）。
2. mark 位为 1：清 mark 位，保留 block-start 位（该块存活）。
3. mark 位为 0：**先测 block-start 位**。
   - 为 0：该块在之前的 GC 已释放，仍在空闲链上 → **跳过，不入链、不改位**
     （这是必须维持的不变式：空闲链节点唯一、已分配块不在链上；若重复入链，
     之后同一个块会被发出两次，存活对象被覆盖）。
   - 为 1：清 block-start 位，按 `total` 分类压入小/中/巨型空闲链
     （`next` 存在 `chunk+16`，头插 LIFO；巨型链复用 `h_gc_free_large`）。
4. 全部区域扫完后：`alloc_bytes=0`，`threshold=max(8 MiB, live_bytes*2)`，
   `h_gc_running=0`，恢复全部寄存器返回。

x64 与 ARM64 的等价差异：x64 在**标记阶段**累加 `live_bytes`（ARM64 在清扫
阶段累加，数值相同）；x64 在清扫/中止时清 mark 位（中止时清零全部 mark
bitmap），因此下一轮开始时 mark bitmap 必为全零，不需要额外的入口清位。

## 6. 入口/退出 ABI 与 Win64 细节

- `h_rt_alloc(RDI=size) -> RAX=payload`：入口 15 次 `push`（120 字节；入口
  `RSP%16==8` → 保存后 `RSP%16==0`），`mov rbp, rsp`，`sub rsp, 0x80`。
  `[rsp, rsp+0x20)` 保留给 Win64 影子空间；局部量位于 `[rbp-8..-0x60)`。
  调用 H 辅助（lock/unlock、`#[global_allocator]` 钩子、`h_gc_collect`、
  `h_gc_set_block_bit`）前 `RSP%16==0`；调用 `VirtualAlloc/VirtualFree` 前
  `RSP%16==0` 且 32 字节影子空间就绪。
- `h_gc_collect`：由 `h_rt_alloc` 在持锁且 `RSP%16==0` 时 `call` 进入（入口
  `RSP%16==8`）；再保存全部 15 个 GPR（120 字节）后 `RSP%16==0`，开 0x60 帧。
  它不调用 `h_rt_alloc`，只调用 `h_gc_scan_words`/`h_gc_mark_word`/
  `h_gc_work_grow` 及 OS 映射；不分配 H 堆。返回时恢复全部寄存器。
- x86-64 的 `call` 把返回地址压栈、`ret` 弹出，没有 ARM64 的 LR（x30）被内层
  调用覆盖的问题；`h_gc_mark_word` 内 `call h_gc_work_grow` 的返回地址始终在
  栈上，不需要像 ARM64 那样额外保存 x29/x30。`h_gc_mark_word` 保存/恢复
  `RBX/RBP/R12-R15`；`h_gc_set_block_bit` 只使用 caller-saved 寄存器；
  `h_gc_scan_words` 保存 `RBX/R12`。
- `h_gc_work_grow` 是 H ABI 函数：入口 8，`push rbp` 后 0，再压 5 个寄存器并
  `sub rsp, 0x48` 后 `RSP%16==0`，`[rsp, rsp+32)` 为 Windows 影子空间；
  Linux 用 `mmap/munmap` 系统调用，Windows 用 `VirtualAlloc/VirtualFree`。
- 系统调用/API 破坏的 caller-saved 寄存器在需要处由保存区/独立寄存器保护；
  `h_rt_alloc` 的 `total` 放在 `R12`（callee-saved，GC 与辅助函数都保持），
  结果经 `[rbp+112]`（保存的 RAX 槽）写回。

## 7. 线程门控与 worker 退出

- 计数 `h_gc_threads`：`LOCK XADD`（x86-64 没有 ARM64 的 ldxr/stxr 循环，
  用 `xadd64` 原子加减）。
- Linux：`h_rt_thread_spawn` 在 `clone` **之前** `+1`（子进程继承该计数）；
  clone 失败路径 `-1`；子线程正常完成（唤醒 joiner 之后、`SYS_exit` 之前）
  `-1`；`h_rt_panic` 的 worker 分支（futex wake 之后、`SYS_exit` 之前）`-1`。
- Windows：`h_rt_thread_spawn` 在 `CreateThread` **之前** `+1`，`CreateThread`
  失败路径 `-1`（`TlsAlloc` 失败发生在 +1 之前，无需减）；`h_win_thread_entry`
  正常完成（置 `done=1` 之后、`ExitThread` 之前）`-1`；`h_rt_panic` Windows
  worker 分支（置 `done=1` 之后、`ExitThread` 之前）`-1`。
- 主线程 panic 直接 `exit_group(101)` / `ExitProcess`，无需递减。
- 只要计数非 0，`h_rt_alloc` 不触发 GC；worker 全部退出后主线程下一次达到阈值
  的分配恢复收集。
- 已知边界：使用 `#[panic_handler]`（Linux）时 `h_rt_panic` 不区分 worker，直
  接调用用户 handler；若 worker 在那里 panic 并以异常方式终止而未经计数递减，
  计数会残留 >0，GC 保持禁用（安全，但不回收）。这沿用现有 panic handler 的
  worker 语义，不引入新的不正确行为。

## 8. 与 ARM64 实现的差异（语义一致，内部实现不同）

| 项目 | ARM64（`docs/GC_DESIGN.md`） | x86-64（本文） |
|---|---|---|
| 元数据放置 | 首次分配时懒 `mmap`（区域表 1024×64 + 4352×8 链头） | 固定放在 `.data`（区域表 1024×48 + 链头 4352×8 + 全局量，约 84 KiB），并从数据段根扫描中排除 |
| 区域表项 | 64 字节（含 size、payload 缓存的 region entry） | 48 字节（base/end/top/block_bmp/mark_bmp/保留） |
| 复用块定位区域 | 空闲块 `payload[8]` 缓存 region entry，O(1) 置 block 位 | 无 payload 缓存；`h_gc_set_block_bit` 线性扫区域表按地址范围定位（区域数通常 1–3） |
| `live_bytes` 统计 | 清扫阶段累加 | 标记阶段累加（值相同） |
| mark 位清理 | 清扫 + 下一轮入口统一清零 | 清扫时清已标记位；中止时清零全部 mark bitmap；下一轮入口无需再清 |
| 标记栈扩容返回地址 | 需保存/恢复 x29/x30（本轮修掉的 bug） | `call/ret` 自动处理，无此问题 |
| 线程计数原子操作 | ldxr/stxr 循环 | `LOCK XADD` |
| `raw_alloc` / 自定义分配器 | sticky 禁用 / 编译期禁用 | 同（x64 Windows 本就不支持系统钩子） |
| 根范围 | `[SP, stack_top)` + 整个可写数据段（元数据不在数据段） | 同，但跳过 `[h_gc_meta_lo, h_gc_meta_hi)` 的 GC 元数据 |
| Windows | 无 | PE64 数据段根、`VirtualAlloc/VirtualFree` + Win64 ABI/影子空间、`h_entry` 栈顶、`h_win_thread_entry`/worker panic 计数、PE 导入 `VirtualFree` |
| 测试/度量 | `tests/gc/run_gc_arm64.py`，`/proc` RSS | `tests/gc/run_gc_x64.py`：Linux 在 qemu 下用 guest `-strace` 映射计数（宿主 RSS 被 qemu 干扰），Windows 用 PowerShell `WorkingSet64`/`PeakWorkingSet64` |

一致项（逐条核对共享文档）：块头/tag/最小块/圆整、大小类公式与阈值、first-fit
巨型链、三形态（含内部指针半开区间 `chunk+16..chunk+total`）、阈值
`8 MiB` / `max(8 MiB, live*2)`、`alloc_bytes` 计请求的圆整 total、GC 在锁内
分配前触发、清扫跳过 block-start=0 的块、工作栈 2 MiB 倍增与失败 abort+禁用、
线程计数在创建前 +1 且失败/正常/panic 退出 −1、`count != 0` 不收集、
自定义分配器编译期禁用、`raw_alloc` sticky 禁用、`h_stack_top==0` 自禁用、
重入保护、`h_rt_realloc` 旧块交给 GC 且旧指针在栈上可见。

## 9. 限制与已知风险

- **保守保留**：整数/旧栈槽/字符串字节/已死对象字段中的残留地址可能保留本可
  回收的块；保守 GC 不保证垃圾在限定时间内被回收，只保证仍可达对象不被回收。
  第三形态内部指针规则进一步降低了类型化指针的误回收风险，代价是更多假阳性。
- **不移动/不压缩**：块地址在存活期间不变（`addr_of`/裸指针/C 持有的地址在有
  效期内不失效），但碎片化时 RSS 可能高于 live；峰值为 `live + 2*live` 量级
  （阈值）加上未触发的分配量。
- **巨型块（>16 MiB）**：first-fit 不切分，可能把明显更大的块发给较小请求；
  每次巨型分配若链上没有合适块就新建专属区域，区域表 1024 项、区域永不释放，
  因此同时存在 1024 个**不同尺寸**的巨型区域后会 `panic("out of memory")`
  （即使总内存还可申请）。重复分配同一尺寸的巨型块会复用链上块，不消耗新
  区域。已释放的专属区域不 unmap，仍占虚拟地址/提交内存。
- **工作栈失败**：2 MiB 起倍增；若扩容/首次映射失败，本轮放弃并永久禁用 GC
  （程序继续按 bump/复用分配，可能继续增长），不会误回收。
- **线程**：只要有 worker 存活就不回收（并发阶段峰值可能明显高于单线程）；
  worker 栈不扫描；长时间不 join/持续运行的 worker 会阻止 GC。使用
  `#[panic_handler]` 且 worker 在其中异常终止时计数可能残留（见 §7）。
- **FFI/C 代码**：只有主线程栈、数据段与已标记堆块是根；C 侧全局/异步线程/回调
  长期持有的 H 堆指针不被发现（同步 FFI 调用期间 GC 不会运行；若 C 把指针存
  到自身全局并在返回后继续使用，需要 H 侧保活或改用 `raw_alloc`/自定义分配
  器禁用 GC）。动态 ELF 的 GOT/动态表不扫描。
- **系统钩子**：`#[global_allocator]` 程序从启动起禁用 GC（tag=1 块不在区域
  表）；`raw_alloc` 一经调用永久禁用 GC。两者在 x86_64-windows 上仍被前端拒绝。
- **区域表/位图映射失败**：干净 OOM panic（退出 101），不会段错误；但若地址
  空间耗尽发生在标记栈扩容，则按失败策略禁用 GC 而非 panic。
- **Windows 导入表**：所有 PE 程序现在多导入一个 `VirtualFree`（KERNEL32），
  `tests/windows/run_windows_tests.py` 的期望清单已同步；旧的外部工具若硬编码
  旧导入表需要更新。
- **测试度量**：在 aarch64 主机上用 qemu 跑 x86-64 Linux 时，宿主 RSS 受 qemu
  自身（翻译缓存/信号处理等）影响严重（同一 100k 分配循环的新旧实现都约
  160 MiB），不能作为堆大小证据；测试用 guest `-strace` 的 `mmap` 计数/总量
  判定。原生 x86-64 主机与 Windows 真机仍直接测 RSS/WorkingSet。
- **数据段/二进制体积**：x64 每个程序多出约 84 KiB 的 `.data` 元数据（未映射
  为独立页，实际 RSS 只按触及页计入）。

## 10. 测试与验证结果

验证环境：2026-12-26；构建 `make -j4 BUILD_DIR=/tmp/build-gc-x64`
（`/tmp/build-gc-x64/hydrogen`，g++ C++20）；主机 aarch64 Linux，x86-64 Linux
程序经 `/tmp/x64tools/qstatic/usr/bin/qemu-x86_64*` 运行；Windows 通过
`ssh win`（BatchMode）+ `scp` 在真实 Windows 主机执行。基线为同一工作树
`git archive HEAD` 构建的 `/tmp/build-gc-base/hydrogen`（旧 bump 分配器）。

### 10.1 套件回归

| 命令 | 结果 |
|---|---|
| `python3 tests/x64_corpus_audit.py`（`HYDROGEN_BIN=/tmp/build-gc-x64/hydrogen`） | **total=200 matched=197 unsupported=1 failures=0 skipped_dynamic=2** |
| `python3 tests/x64/run_x64_tests.py`（最终构建） | **307 passed, 0 failed**（`tcp_bulk` 端口由 lead 改为 39325，避开宿主 39320 占用） |
| `python3 tests/run_tests.py`（最终构建） | **618 passed, 0 failed** |
| `python3 tests/gc/run_gc_x64.py`（Linux 阶段） | **34 passed, 0 failed** |
| `python3 tests/gc/run_gc_x64.py --no-linux --host win` | **9 passed, 0 failed** |
| `python3 tests/windows/run_windows_tests.py --host win --remote-dir F:/H/hydrogen-remote` | **768 passed, 0 failed** |

> 2026-12-26 回归修复：`x64_corpus_audit.py` 发现 `tests/run/game_codecs.hydro`
> 在 `zlib 300` 之后崩于 `zlib 70000` 的 inflate；根因是 `mark_word` 形态 1/2
> 对未对齐 `w` 的位图位索引向下取整（见 §4.4 对齐守卫），修复后上述命令全部
> 通过。修复前 `tests/x64` 为 306/1，唯一失败是宿主 node 进程占用 39320 端口
> 导致的 `x64/tcp_bulk.hydro` 环境问题（基线相同）。

- `tests/x64_corpus_audit.py`：200 个 corpus 源，**0 failures**（197 个运行匹配
  金标、1 个 `x64 backend: ...` 不支持、2 个动态链接 FFI 跳过）；修复前唯一失败
  为 `tests/run/game_codecs.hydro`（SIGSEGV，见 §4.4）。
- Linux GC runner 的 34 项 = 11 个 GC 夹具 + 2 个运行时门禁回归
  （`tests/x64/systems_allocator_pool.hydro` 自定义分配器、
  `tests/x64/systems_raw_alloc.hydro` raw_alloc，stdout/stderr 金标一致）+
  `corpus/game_codecs`（`tests/run/game_codecs.hydro` 的 stdlib gfx 编解码
  回归）+ 11 个 `fmt --check` + 9 个 Windows PE 本地构建检查。
- Windows GC runner 的 9 项 = 9 个 Windows 可运行夹具（含 `x64_unaligned_ptr`；
  自定义分配器/raw_alloc 仅 Linux，按设计跳过）。
- 本轮真实 Windows 套件（`--host win`，含本地结构测试与真机夹具执行）：
  **768 passed, 0 failed**（`/tmp/build-gc-x64/hydrogen`）。其中包含 W5
  `windows/gfx-win32-selftest` 与 `windows/gfx-hardware-probe`（窗口/音频设备
  真机探测）、`tests/windows/large.hydro` 196 KiB 输出、线程/Channel/test
  mode、TCP/DNS 与 FFI 夹具；未使用任何跳过项。

### 10.2 内存有界性（x86-64 Linux，qemu）

基线（bump）与新实现运行相同最终版夹具（qemu，`-strace` 统计 guest
`mmap(NULL, len, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0)` 中
`len >= 16 MiB` 的区域个数以及匿名 RW 映射总量；`-strace` 本身会略增耗时）：

| 夹具 | 新 GC：≥16 MiB 区域数 / 匿名 RW 总量 / 耗时 | 基线 bump：区域数 / 匿名 RW 总量 / 耗时 |
|---|---|---|
| `x64_garbage_loop`（~61 MiB 垃圾） | **1 / 18.5 MiB / 1.8 s** | 4 / 64.0 MiB / 1.7 s |
| `x64_live_set`（存活集 + ~19 MiB 垃圾） | **1 / 18.5 MiB / 1.7 s** | 2 / 32.0 MiB / 1.6 s |
| `x64_deep_chain`（200 Box 链 + 4000 层 Json + ~13 MiB 垃圾） | **1 / 18.5 MiB / 13.1 s** | 2 / 32.0 MiB / 12.6 s |
| `x64_strings_map_json`（~25 MiB 含 5000 字节填充串） | **1 / 18.5 MiB / 1.6 s** | 2 / 32.0 MiB / 1.5 s |
| `x64_reuse_zero`（~18 MiB Maps/数组/字符串） | **1 / 18.5 MiB / 2.4 s** | 2 / 32.0 MiB / 2.3 s |
| `x64_interior_ptr`（worker 内建对象 + ~16 MiB 垃圾） | **1 / 19.5 MiB / 1.5 s** | 2 / 33.0 MiB / 1.4 s |
| `x64_threads`（4 worker + 主线程 ~12 MiB） | 1 / 未统计（runner 不设内存断言）/ 1.8 s | 2 / 36.0 MiB / 1.7 s |
| `x64_large_block`（2 次 17 MB 字符串 + ~16 MiB 风暴） | **3 / 53.7 MiB / 2.9 s** | 5 / 82.4 MiB / 2.8 s |
| `x64_unaligned_ptr`（worker 数组 + ~12 MiB 风暴；正确性回归） | **1 / 19.5 MiB / 0.9 s** | （基线同量级；修复前 SIGSEGV） |
| `x64_raw_alloc` / `x64_custom_allocator` | GC 禁用（与基线同量级：0.3 s / 0.1 s） | 同 |

说明：新实现的 `18.5 MiB` = 16 MiB 区域 + 0.5 MiB 位图 + 2 MiB 标记工作栈；
`interior_ptr` 为 19.5 MiB（含 worker 1 MiB 栈等）。测试阈值
（`run_gc_x64.py`）：多数内存用例 guest 区域数 ≤ 1、匿名 RW 总量 ≤ 24 MiB；
`x64_large_block` 为 ≤ 3 个 ≥16 MiB 区域、≤ 60 MiB（qemu 下 worker 最后的
计数递减可能晚于 `join()` 返回，导致偶尔多一个专属 17 MB 区域；基线 5 个）。
上表也解释了 qemu 宿主 RSS（约 50–168 MiB）为何不能直接比较：同一 qemu 解释
开销远大于堆本身；原生 Windows 的 WorkingSet 见下。
（测试迭代数已按 qemu 速度缩放：每个夹具仍在 8 MiB 阈值之上分配 12–61 MiB，
保证触发多轮收集；`x64_garbage_loop` 在 qemu 下约 1.7 s。）

### 10.3 真实 Windows（PowerShell WorkingSet 采样）

`python3 tests/gc/run_gc_x64.py --no-linux --host win`（PE 由
`/tmp/build-gc-x64/hydrogen` 本地构建、scp 上传、PowerShell 启动并轮询
`WorkingSet64`/`PeakWorkingSet64`）：

| 夹具 | 峰值 WorkingSet（多次运行范围） | 上限 | stdout/exit |
|---|---|---|---|
| `x64_garbage_loop`（累计分配 ~61 MiB） | 14.0–14.4 MiB | 96 MiB | 一致 / 0 |
| `x64_live_set`（累计分配 ~19 MiB） | 4.6–15.4 MiB | 128 MiB | 一致 / 0 |
| `x64_deep_chain`（~14 MiB + JSON/Box） | 11.3–21.9 MiB | 128 MiB | 一致 / 0 |
| `x64_strings_map_json`（~25 MiB） | 13.9–14.0 MiB | 128 MiB | 一致 / 0 |
| `x64_reuse_zero`（~18 MiB） | 8.8–13.9 MiB（手工探测 14.7） | 128 MiB | 一致 / 0 |
| `x64_interior_ptr`（~16 MiB + worker 栈） | 2.6–14.4 MiB | 128 MiB | 一致 / 0 |
| `x64_threads`（~12 MiB + 4 worker 栈） | 14.0–15.6 MiB | 160 MiB | 一致 / 0 |
| `x64_large_block`（17 MB 块 ×2 + 16 MiB 风暴，累计 ~50 MiB） | 10.8–11.8 MiB（手工 `PeakWorkingSet64` 探测 18–26 MiB） | 128 MiB | 一致 / 0 |
| `x64_unaligned_ptr`（worker 数组 + ~12 MiB 风暴） | 7.2–10.8 MiB | 128 MiB | 一致 / 0 |

Windows 进程 RSS 含 PE/运行时基础占用（约 3–5 MiB）+ 一个 16 MiB 区域（仅触及
页计入 WorkingSet）+ 0.5 MiB 位图 + 2 MiB 标记栈（仅触及页）。采样由 PowerShell
每 1 ms 读 `WorkingSet64`/`PeakWorkingSet64`；快速结束的夹具会因采样抖动略低
（`x64_large_block` 手工 `PeakWorkingSet64` 探测为 18–26 MiB），上表给出多次
运行的范围。关键是**累计分配量（16–61 MiB）远大于峰值 WorkingSet（≤ 26 MiB）**：
bump 分配器在 `garbage_loop` 会触及 ~61 MiB 并跨 4 个区域，因此这些数值证明
长循环在真实 Windows 上确实在有界内存内复用堆块。

### 10.4 性能抽样

- qemu 下各 GC 夹具：与基线相比总耗时差约 0.1 s 量级（见 §10.2 表格；主要
  时间花在 qemu 解释执行同一份 H 程序与 2 KiB 字符串拷贝上）。`deep_chain`
  的 12.8 s 主要来自 4000 层 `json_array`/`at` 与 200 节点 Box 链的 O(n²)
  值语义克隆，与 GC 无关（基线 12.6 s）。
- `x64_large_block`：新 2.9 s、基线 2.8 s（qemu），证明 >16 MiB 巨型链的
  first-fit 复用与零初始化路径正确。
- 对齐守卫只在 `mark_word` 入口增加 3 条指令（`test w,7; jne interior`），
  正常对齐根/字段路径开销可忽略；`x64_unaligned_ptr` 在 qemu 下 0.9 s、
  `corpus/game_codecs` 0.4 s。
- 每次分配新增开销：15 次 push/pop（保存/恢复全部 GPR）、一次锁、约 5 次
  全局量加载与比较、空闲链/区域表查询；未达阈值时不进入收集器。qemu 微基准：
  100k 次「4 字节串两次拼接」（200k 次分配，总分配量 < 8 MiB，不触发 GC）
  新实现 5.58 s、基线 5.47 s（3 次最小值），约 +2%；分配更少或触发回收时
  差异在噪声内（见 §10.2 各夹具耗时）。
- 收集本身：标记/清扫为 O(区域大小 + 存活块数 + 根字数)；典型单区域内
  收集在毫秒级；`x64_garbage_loop` 3 轮收集、`x64_live_set` 2 轮收集等的总
  耗时与旧 bump 路径基本持平（见上表）。
- Windows 真机耗时：各夹具均 < 1 s（PowerShell 启动与上传开销另计）。

### 10.5 在线/工具测试

- `tests/tools/x64_math_test.cpp` 使用手写 `_start`（不设置 `h_stack_top`）：
  收集器检测到 0 后自禁用，工具仍可构建运行（GC 路径不扫描未知栈）。
- `h_rt_realloc` 旧指针在栈上可见（`x64_live_set` 的 20k 整数数组成员增长、
  `x64_deep_chain` 的宽 Map 值数组、`x64_threads` 的 Channel/String 克隆）。
- 数据段根：`x64_live_set` 含一个 100 KiB 惰性 `const GLOBAL_TEXT`（值指针存放
  在 `.data` 的 const 单元），在风暴前后校验其长度；ELF 与 PE 两条数据段根
  路径都被覆盖。
- 多轮 GC + 同大小类复用 + 存活对象：`x64_garbage_loop`（5000 次迭代、
  3 轮以上收集）、`x64_reuse_zero`（先填满小/中/Map 类再复用并验证零初始化）、
  `x64_live_set`/`x64_strings_map_json`（大存活集跨多轮）、
  `x64_interior_ptr`（worker 栈消失后仅内部指针保活）、
  `x64_unaligned_ptr`（只通过未对齐 `chunk+17`/`chunk+25` 保留两个 worker
  数组，覆盖形态 1/2 的对齐守卫与形态 3 回溯）、
  `x64_threads`（worker 存活期间禁用，join 后主线程恢复收集）、
  `corpus/game_codecs`（stdlib gfx zlib/PNG/BMP/WAV/PPM 编解码的原始回归）。

## 11. 待同步到 SPEC/README/CHANGELOG 的要点

1. x86-64 Linux 与 x86-64 Windows 运行时现已默认启用保守 GC + 大小类复用；
   不再描述为“bump allocator，不回收”。
2. 语义与 ARM64 相同（见 `docs/GC_DESIGN.md` §2），包括三形态（含 `unsafe`
   内部指针保守保留）、**形态 1/2 只接受 8 字节对齐的 `w`、未对齐 `w` 必须走
   形态 3**、阈值、线程/`raw_alloc`/自定义分配器门控与 `realloc` 旧块语义。
3. Windows PE：导入表新增 KERNEL32 `VirtualFree`；`tests/windows` 期望清单已
   同步，文档中的导入列表（如 `docs/X64_BACKEND.md`、`docs/WINDOWS_BACKEND.md`
   若有列举）需更新。
4. 限制：>16 MiB first-fit 不切分、区域表 1024 项永不释放、线程存活期间不
   回收、FFI/C 全局指针不在根内、保守 GC 可能保留垃圾；qemu 下宿主 RSS 不
   适合作为堆大小证据。
5. 数据段约 84 KiB GC 元数据（.data），不参与根扫描；PE/ELF 数据段根边界
   自动由构建器绑定 `h_data_lo/h_data_hi`。
6. Windows 结构测试的 `h_entry` 字节模式（`and rsp,-16; mov [rip+h_stack_top],
   rsp; call h_main; ...`）与 `VirtualFree` 导入已同步；SPEC/WINDOWS_BACKEND
   文档中的导入表与入口序列描述需要更新。
