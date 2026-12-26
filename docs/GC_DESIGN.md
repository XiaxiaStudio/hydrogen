# Hydrogen 原生运行时保守 GC 设计

> 状态：**已实现并默认启用**（ARM64 Linux；x86-64 Linux/Windows 见 `docs/GC_DESIGN_X64.md`）。
> 本文是跨后端共享语义的权威说明；ARM64 细节、实测数据与 x64 移植 checklist 也在本文。
> 最后更新：2026-12-26（`/tmp/build-gc-arm64/hydrogen`，618 项主测试 + 12 项 runtime_safety 全过）。

## 1. 范围与目标

H 的原生后端（ARM64 / x86-64）运行时 `h_rt_alloc` 原先只做 bump 分配，长运行程序（逐帧数组、字符串拼接、Map/Set/JSON 中间值）RSS 会线性增长。本工作为原生运行时加入：

- mmap 区域式堆 + 块头（tag / 总大小）；
- 按大小类的空闲链表复用（含 `>16 MiB` 的大块 first-fit 链）；
- **保守（conservative）标记-清除 GC**：不要求编译器提供精确栈图，也不改 H 的语义与运行时 ABI；
- 只在**单线程（无 H worker 存活）**且没有 `raw_alloc` / 自定义全局分配器的程序里启用；否则保守地永久禁用；
- 新回收逻辑与原有分配 ABI 完全兼容（返回 payload 指针、零初始化、16 字节对齐、块不可移动）。

非目标（明确不做）：

- 不做压缩/移动（因此任何已分配块地址在存活期间不变；`addr_of`、裸指针、C 代码持有的地址不会失效）；
- 不做析构/finalizer/弱引用（H 没有这些语言概念）；
- 不做精确根（可接受保守保留；见 §10.6）；
- 不回收线程栈、`raw_alloc` 映射、运行时元数据映射（`mmap` 的 region 表/位图/标记栈）；
- 不试图与 libc/pthread 等外部代码共享对象图（H 值只应存在 H 能看到的堆/栈/数据段里）。

## 2. 共享语义（x64 必须与 ARM64 对齐）

以下常量/策略是两端可观察行为与阈值的一致性约定；实现内部字段布局（如空闲块 payload 里的 region entry 缓存）可因后端而异。

| 项目 | 约定 |
|---|---|
| 块头 | 16 字节：`[chunk+0]=tag`（0=区域堆块，1=自定义分配器块），`[chunk+8]=total`（含 16 字节头）。用户 payload 指针 = `chunk+16`。 |
| String / 闭包环境 | `[chunk+16]` 起是 8 字节头（String 长度 / 闭包代码指针），数据或捕获从 `chunk+24` 开始；所以 H String 数据指针、闭包 `env` 指针 = `chunk+24`。 |
| 对齐与圆整 | `total = max(32, roundUp16(size+16))`；`total > 4096` 时再 `roundUp(total, 4096)`。块头 `total` 分配后不再改变。 |
| 最小块 | 32 字节（payload ≥ 16，空闲链表要放 `next` 与 region entry 缓存）。 |
| 区域 | `mmap` 匿名可读写区域，大小 `max(16 MiB, roundUp(total, 4096))`；不回 `munmap`（只增不减），区域数上限 1024。 |
| 区域位图 | 每 8 字节堆空间 1 bit；`block bitmap`（1=该地址是已分配块起点）与 `mark bitmap`（同索引，1=本轮已标记）各 `size/64` 字节，紧邻存放。 |
| 区域表项 | 64 字节：`base/end/top/size/block_bitmap/mark_bitmap`。元数据整体（区域表 1024×64 + 4352×8 空闲链头）在首次分配时懒 `mmap`，不占 ELF 数据段。 |
| 小类 | `total` 32..4096、步长 16：`idx = (total >> 4) - 1`，共 254 类（槽 1..255）。 |
| 4 KiB 类 | `4096 < total ≤ 16 MiB`、4 KiB 圆整：`idx = 256 + (total >> 12) - 2`（槽 256..4350）。 |
| 巨大块 | `total > 16 MiB`：单条 `h_gc_large_free` 链，**first-fit、不切分**；优先满足 `block_total ≥ need` 的第一个块。 |
| 空闲块 | payload[0]=next，payload[8]=所属 region entry（ARM64 实现缓存；x64 可用等价内部字段，但语义上必须能 O(1) 找回区域）。 |
| 零初始化 | 新 mmap 区域天然为零；**复用块必须整块 payload 清零**（GC 放入空闲链时不清零，复用分配前清零）。 |
| 分配计数 | `alloc_bytes += 本次请求的圆整后 total`（bump、各类复用、巨大块复用都计；巨大块被复用时按请求值而非块实际大小计）。自定义分配器路径不计。 |
| GC 阈值 | 初始 8 MiB；一次成功清扫后 `threshold = max(8 MiB, live_bytes * 2)`。 |
| `live_bytes` | 本轮 marked 块的 `total`（含块头）之和。 |
| GC 触发点 | `h_rt_alloc` 在拿到分配锁后、决定本次分配的来源**之前**，若 `alloc_bytes >= threshold` 且 GC 可用（未禁用、非重入、`h_thread_count == 0`）则同步执行一次完整 GC。 |
| 线程门控 | `h_thread_count` 为 H `spawn()` 创建且尚未退出的 worker 数；GC 仅在它为 0 时运行。仅主线程收集，worker 栈永不被扫描。 |
| 禁用条件（sticky） | `raw_alloc` 首次调用；`#[global_allocator]` 程序从启动起；`h_stack_top == 0`（手写 `_start` 的运行时测试）；标记栈 mmap/扩容失败。禁用后只分配、不回收。 |
| 根 | 主线程栈 `[当前 SP, h_stack_top)`（含 GC 自己的寄存器保存区）、整个 H 可写数据段 `[h_data_lo, h_data_hi)`。 |
| 候选指针形态 | (1) `w = chunk+16`（payload 指针）；(2) `w = chunk+24`（String 数据 / 闭包 env）；(3) 任意落在 `chunk+16 .. chunk+total`（半开）内的内部指针。仅当最近一个 `≤ w` 的已分配块起点覆盖 `w` 时成立；块头、块尾及块外地址不视为引用。**形态 (1)/(2) 只接受 8 字节对齐的 `w`；任何未对齐 `w`（如 String 字节指针 `chunk+25`）一律走形态 (3)**——否则 `(w-delta-base)>>3` 向下取整会命中真实块起点的位，把 `chunk+1` 误当块起点。 |
| 标记栈 | 初始 `mmap` 2 MiB；满时 `mmap` 加倍 + 拷贝 + `munmap` 旧映射；扩容失败 → `h_gc_abort=1`，本轮**不清扫**并永久禁用 GC。 |
| 清扫 | 按区域 `[base, top)` 顺序、用 `[chunk+8]` 步进：
marked → 清 mark 位、`live_bytes += total`；unmarked 且 block-start 位为 1 → 清 block-start 位、按大小类入空闲链（或巨大链）；unmarked 且 block-start 位为 0 → **跳过**（该块上次已 free、仍在链上；绝不能重复入链）。 |
| 中止 | 标记栈扩容失败时本轮不遍历、不清位、不改阈值；`alloc_bytes = 0`；GC 永久禁用。mark 位会在下次（若还有）GC 开始时统一清零。 |
| 重入 | GC 期间 `h_gc_in_progress=1`，且 GC 自身不调用 `h_rt_alloc`（只用直接 `mmap/munmap/svc`）；分配锁全程持有。 |

## 3. 堆块布局与对象形态

所有 H 堆值都来自 `h_rt_alloc`（或自定义分配器钩子），GC 不关心类型，只扫描 payload 中的 8 字节字。常见形态：

- **String**：`chunk+16 = 长度`，数据从 `chunk+24` 开始。H 侧的 String 值就是数据指针（`chunk+24`），因此取长度是 `[ptr-8]`。字面量字符串在数据段，不是堆块。
- **Array/Map/Set/Json/闭包对象/Box/struct/enum/tuple 单元/Channel/同步单元/线程状态/迭代器状态/`dyn Trait` 对象**：H 值是指向 payload 起点（`chunk+16`）的指针；内部字段、数组元素、哈希桶数组、闭包捕获、vtable 指针等都在 payload 中，被 GC 按 8 字节字扫描。
- **Array\<Bool\>**：紧凑位图放在 payload 内，同样整块扫描（只会保守多保留，不会漏）。
- **闭包**：对象 payload[0]=代码地址（非堆指针，忽略），payload[8..]=捕获；调用时把 `env = 对象+8`（即 `chunk+24`）传给 lambda 体，因此捕获访问是 `[env+index*8]`。
- **字符串数据/闭包 env 形态**是 `chunk+24` 快速路径的来源。

GC 只要求：H 可访问的指针都存放在 (a) 主线程栈、(b) 数据段、(c) 其他已标记堆块的 payload、(d) 寄存器（收集入口保存的 x0..x30）这四类位置之一；且**不移动块**。

## 4. 区域、位图与元数据

- `h_gc_init_meta`：懒 `mmap` 0x19000 字节，前 65536 字节是 1024 项区域表，随后是 4352 个 8 字节空闲链头。失败返回 1，调用方释放分配锁并 `panic: out of memory`。
- 每次新建区域：`mmap` 区域本体，再 `mmap` 大小为 `region_size/32` 的位图块（前半 block bitmap，后半 mark bitmap）。区域表槽位不足（≥1024）或任一次 mmap 失败 → 释放锁后 `panic: out of memory`（干净退出 101，不崩溃）。
- 新区域第一块必然是区域 base，`block bitmap[0]` 置位。
- 区域 `top` 只增；块从 base 到 top 连续排列，可以仅用每个块头的 `total` 顺序遍历——清扫不依赖位图枚举（位图用于 O(1) 校验/标记与内部指针回溯）。
- 区域和位图永不 `munmap`；元数据映射独立于 H 堆，不计入所有 GC 计数，也永不被 GC 清扫。

## 5. 分配路径（`h_rt_alloc`）

1. 校验 `size ≤ kMaxAllocBytes`（4 GiB），否则 `panic: out of memory`；`size` 为 0 也会得到最小 32 字节块。
2. `total = max(32, roundUp16(size+16))`；若 `total > 4096` 再 `roundUp(total, 4096)`。
3. 写锁（test-and-test-and-set 自旋锁）。
4. 懒初始化 GC 元数据（首次分配；失败则解锁 + OOM panic）。
5. **GC 触发判断**：`alloc_bytes >= threshold` 且未禁用且非重入且 `h_thread_count==0` → 保存 LR 到 `h_gc_alloc_lr`、`bl h_gc_collect`（GC 保存/恢复 x0..x30，故 `x1=total` 与 `x10=锁地址` 保持不变）。
6. 选择空闲链：小类 / 4 KiB 类 / 巨大 first-fit 链。
   - 命中：摘下 head（或从巨大链 unlink），按目标类缓存 region entry，重新置 block-start 位，**整块 payload 清零**，`alloc_bytes += 请求 total`，解锁返回。巨大块若实际大于请求，`total` 头保持实际大小，payload 全清零。
   - 未命中：bump；当前区域放不下则新建区域（见 §4）并从 base 切出首块。新区域内存天然为零，bump 块不再额外清零。
7. 新 bump 块：写 `[chunk+0]=0`（tag=0）、`[chunk+8]=total`，置 block-start 位，推进 `h_heap_ptr` 与区域 `top`，`alloc_bytes += total`。
8. 解锁返回 `chunk+16`。

说明：

- 分配锁也保护线程运行时的 Channel/spawn 分配路径（见 `native_rt_thread.cpp`），因此 GC 在锁内运行时其他分配者被挡住；`h_thread_count==0` 又保证没有 H worker 会持锁等待或访问 H 堆。
- `h_rt_realloc` 仍是“alloc 新块 + 拷贝 min(old,new) payload”；旧块成为垃圾，等后续 GC 回收。分配新块时若触发 GC，旧指针此时在调用者保存的寄存器/栈槽里（`h_rt_realloc` 的 `saveRegs` 帧或调用者的 promoted/栈槽），因此会被标记；即使旧值只在一个临时寄存器，也会出现在 GC 入口保存的 x0..x30 中。
- 自定义全局分配器（`#[global_allocator]`）程序：`h_gc_disabled` 编译期即为 1；`h_alloc_ready` 置位后 `h_rt_alloc` 走用户钩子（16 字节圆整、整块清零、tag=1），GC 从不碰 tag=1 块（它们不在区域表里，也永远不会被扫描/释放）。工厂返回前（`h_alloc_ready==0`）仍用区域分配器 bootstrap，也不收集。
- `h_rt_raw_alloc` 入口即 sticky 置 `h_gc_disabled=1`；它返回独立 `mmap` 映射（页圆整、`[chunk+8]=映射长度`、payload 从 chunk+16 开始），`raw_free` 直接 `munmap`。`raw_alloc` 与 GC 永不共存：用户可能只把 H 指针放在 raw 块里，GC 的区域表看不到这些地址。

## 6. GC 触发、阈值与 `alloc_bytes`

- 初始 `h_gc_threshold = 8 MiB`，`h_gc_alloc_bytes = 0`。
- 每次实际分配（bump 或复用）都累加请求的圆整后 `total`；自定义分配器路径不计（反正禁用）。
- 一次完成的清扫后：`h_gc_live_bytes = Σ marked total`，`h_gc_threshold = max(8 MiB, live_bytes * 2)`，`h_gc_alloc_bytes = 0`。
- 这样在 live 很小时 GC 至少每分配 8 MiB 触发一次；live 大时阈值随存活量放大，避免抖动但允许堆增长到约 `live + 2*live`。
- 中止（标记栈扩容失败）时 `alloc_bytes=0`、阈值不变、GC 永久禁用。
- 触发判断只做少量全局加载，n 次小分配的总开销 ≈ 每分配多十几次指令；无分配或未达阈值的路径不做 GC 工作。

## 7. 根集合与保守候选校验

### 7.1 栈根

`_start` 在任何调用/栈调整之前把初始 SP 存入 `h_stack_top`（ARM64 上 `str(SP,...)` 会编码成 XZR，需经通用寄存器拷贝；`arm64.cpp`/`native_runtime.cpp` 已处理）。收集时扫描 `[当前 SP, h_stack_top)` 的全部 8 字节字：

- GC 入口先 `subi SP, 0x200` 保存 x0..x30；这块保存区位于扫描范围最底部，所以**所有通用寄存器**（包括调用者保存寄存器、X29/X30、promoted 局部）都是根。
- 调用者帧中实际存活的 promoted 局部在 X19–X28 中（栈槽里可能是旧值）；寄存器保存区保证当前值被扫描。栈槽里的旧值/新值同时被扫，只会保守保留。
- 未经过 H `_start` 的手写测试程序（`tests/tools/*_test.cpp` 中的 `_start`）没有写 `h_stack_top`；收集入口发现为 0 就把 `h_gc_disabled=1` 并立即返回，绝不在未知栈布局上扫描。运行时工具测试因此保持原有行为。

### 7.2 数据段根

`arm64.cpp` 的 `buildElf` / `buildDynamicElf` 在发射前自动把 `h_data_lo=0`、`h_data_hi=data.size()` 写入 data labels（如果用户没有显式绑定）。扫描整个 `[h_data_lo, h_data_hi)`，覆盖：

- H 全局变量与惰性 `const` 单元（单元本身是堆块，数据段里是它的指针）；
- 运行时全局（`h_heap_ptr`、`h_gc_*`、字符串字面量等）、vtable/函数指针常量（不是堆指针，校验时被忽略）；
- 闭包/全局缓存里的 H 值。

动态 ELF 的 GOT/动态表在 `h_data_hi` 之后追加，**不扫描**；它们只包含代码/libc 地址和字符串常量，不会出现 H 堆指针。H 的 `extern` 静态数据也不通过数据段根发现（见 §10.4）。

### 7.3 `h_gc_mark_word` 的三形态

对每个候选字 `w`（跳过 0）：

1. **payload 指针**（仅当 `w` 是 8 字节对齐）：`w-16` 在某个区域的 `[base, top)` 内，且位图中该位置是已分配块起点（block-start=1）→ 该块。
2. **String/闭包 env 指针**（仅当 `w` 是 8 字节对齐）：`w-24` 同样校验 → 该块。
3. **任意内部指针**：只在 `[base, top)` 内取 `j=(w-base)>>3`，从 block bitmap 的 bit `j` 开始**向低位**找最近的已分配块起点（先掩码当前字到 `bitpos`，再逐字向前；跨字时必须重置位索引为 63，避免无符号下溢产生假块地址）；找到 chunk 后校验 `w < chunk + total`（半开区间）。因为块在区域内连续排列，如果最近的已分配块起点不覆盖 `w`，`w` 必在该块之后的空闲块里，更早的块不可能覆盖它，可直接放弃。

**对齐规则**：`w` 不是 8 字节对齐时必须跳过形态 1/2 直接进入形态 3。形态 1/2 用 `(w-delta-base)>>3` 向下取整查询 block-start 位；未对齐的 `w` 会落到真实块起点的同一位（例如 `w = chunk+25` 时 `w-24 = chunk+1` 的位索引仍是 `chunk`），从而把 `chunk+1` 误判为块起点并压入标记栈；扫描该伪 chunk 时 `[chunk+1+8]` 读出的“total”是真实 total 与 payload 字节的混合，可能极大，导致扫描越过区域末尾崩溃（2026-12-26 `game_codecs.hydro` 回归的根因；x64 与 ARM64 都要有该守卫）。形态 3 对未对齐 `w` 仍能定位并校验包含它的真实 chunk，因此保留语义不变。

只有落在实际已分配块内部（payload 范围）的指针才会标记；块头地址、块尾（one-past-end）、区域外地址、整数/代码/栈/数据地址都不标记。标记时计算块内 bit 索引 `j=(chunk-base)>>3`，若 mark bitmap 对应位已置则直接返回（去重）；否则置位并把 chunk 压入标记栈。

> 保守性：整数/字符串字节/旧栈槽恰好等于某个合法 payload 地址时会被当成指针，保留对应块（可能连带整张图）。这是可接受的假阳性，不会漏掉真指针（真指针一定满足三形态之一）。

## 8. 标记与工作栈

- 根扫描：栈、数据段各按 8 字节字调用 `h_gc_mark_word`。
- 标记栈：初始 2 MiB（`mmap`，首次收集时懒建立），保存待扫描的 chunk（不是 payload 指针）。在 `h_gc_collect` 内以 `top` 指针管理。
- 处理循环：弹出 chunk → 扫描 `[chunk+16, chunk+total)` 每个 8 字节字 → `h_gc_mark_word`。字符串按字扫描（可能把字符串内容里的字节模式当成指针，保守多保留）。
- 栈满：`h_gc_work_grow` 以 `mmap` 分配两倍大小、拷贝 `[base, top)`、更新 `base/top/end`、`munmap` 旧映射；随后重试当前 push。
- 扩容/首次 mmap 失败：`h_gc_abort=1`。当前 GC 继续把已有栈项标完（新标记会直接返回），但**不清扫**，在清扫入口检查到 abort 后永久禁用 GC、重置 `alloc_bytes`。这保证失败时不会误回收任何对象。
- 去重保证每个已标记块至多入栈一次（mark 位先置再 push），因此工作栈最大深度 ≤ 存活块数（不是边数）。

## 9. 清扫

按区域表顺序、每区域 `[base, top)`，从 `chunk=base` 开始按 `[chunk+8]` 步进：

1. 读 `total`、计算 `j=(chunk-base)>>3`。
2. 若 mark bit=1：清 mark 位，`live_bytes += total`，继续下一块（存活）。
3. 否则读 block-start 位：
   - 若为 0：该块上次已释放并在空闲链上（空闲块不会被标记，因为 mark 只发生在 block-start=1 的块上）→ **跳过**，保持它在链表中的位置不变。**不能再次 push**；否则链表出现重复节点，之后会把仍被使用的存活块再次分发出去（§12 记录了该问题的现场）。
   - 若为 1：清 block-start 位，按类：
     - `total ≤ 4096`：小类 `(total>>4)-1`；
     - `total ≤ 16 MiB`：4 KiB 类 `256+(total>>12)-2`；
     - 否则：插入 `h_gc_large_free` 单链（payload[0]=next，payload[8]=region entry）。
     - 各链均头插（LIFO）；同时写 `payload[0]=old_head`、`payload[8]=entry`。
4. 区域遍历完更新 `live_bytes`、阈值、清零 `alloc_bytes`，清 `h_gc_in_progress`，恢复 x0..x30 返回。

清扫不移动块、不修改存活块内容；mark 位只对本轮清扫所见的块清零，所有 mark 位在下一轮收集开始时又统一清零（应对中止轮次遗留的 mark 位）。

## 10. 启用条件、禁用与限制

### 10.1 线程

- `h_rt_thread_spawn` 在 `clone` **之前** `bl h_rt_live_inc`（原子 +1）；clone 失败路径 `bl h_rt_live_dec`；worker 正常退出（wake 之后、`exit_thread` 之前）与 worker panic 退出（wake 之后、`exit_thread` 之前）各 `bl h_rt_live_dec`。
- `h_rt_live_inc/dec` 只改 x9..x12，保留其余调用者寄存器；线程运行时在保存帧内调用它们。
- 只要 `h_thread_count != 0`，`h_rt_alloc` 不做 GC；worker 栈从不扫描。最后一个 worker 递减后不再触碰 H 堆，随后只执行 `exit_thread`。
- 代价：并发阶段（主线程 + worker）不回收，worker 存活期间的分配峰值可能高于 GC 启用时；worker 全部退出后主线程的下一次分配会按阈值继续收集。
- 线程取消/未 join 的 worker 若一直运行，会持续阻止 GC。H 的 `JoinHandle` 建议 join（现有测试/示例均如此）。

### 10.2 自定义全局分配器

- 编译期知道程序有 `#[global_allocator]` 时，`h_gc_disabled=1` 从启动起生效。
- 工厂返回前使用区域分配器 bootstrap（GC 仍禁用）；之后所有分配走用户 `alloc/dealloc` 钩子，tag=1 块不在区域表、永不被 GC 扫描或回收。
- `h_rt_realloc` 对 tag=1 块走 alloc-new + copy + dealloc-old；tag=0 的 bootstrap 块走 alloc-new + copy（旧块留给 GC，但 GC 在这里永远禁用，等价于不回收）。
- 因此：自定义分配器程序的回收完全由用户 allocator/`dealloc` 负责；H 只保证“零初始化 + 16 字节对齐 + 大小圆整”。

### 10.3 `raw_alloc` / `raw_free`

- 第一次 `raw_alloc` 即永久 `h_gc_disabled=1`；`raw_free` 只 `munmap` 自己的映射。
- 原因：raw 块不在区域表，GC 无法扫描其中的 H 指针；若允许 GC 运行，只存在于 raw 块里的对象会被误回收。所以两者永不同时启用。
- `raw_alloc` 返回的块有隐藏头（`[chunk+8]=mmap 长度`），payload 从 chunk+16 起；它不是 H 堆对象，不能把 `addr_of` 结果当成 H 指针交给 GC 管理。

### 10.4 FFI、C 代码与外部线程

- H 值以普通地址传给 C（如 `h_rt_str_to_cstr` 返回的字符指针）时，GC 不知道 C 侧保存的副本。**同步 FFI 调用期间** GC 不会运行（单线程、主线程在 C 里）；但若 C 把指针保存到自己的全局/异步线程/回调并在 H 调用返回后继续使用，该对象可能被回收。
- 只在 C 侧长期持有的 H 分配必须从 H 侧保持可达（例如保存在 H 全局/数组里），或使用 `raw_alloc`（同时禁用 GC）/自定义分配器（禁用 GC）。
- libc/外部 `pthread` 创建、非 H `spawn()` 的线程不受 `h_thread_count` 跟踪；它们不应访问 H 堆。H 的 FFI 限制本身也只支持主线程调用。
- 动态 ELF 的 GOT/`.dynsym`/PLT 不在数据段根范围内；其中没有 H 堆指针。

### 10.5 手写 `_start` 与运行时工具测试

- `tests/tools/rt_*_test.cpp` 这类手写 `_start` 的运行时单元测试不设置 `h_stack_top`，收集入口自动禁用 GC；它们仍按原逻辑运行（包括手动 `mmap` 的测试场景）。
- 任何直接嵌入 `emitNativeRuntime()` 但不经过 `emitNativeStart` 的程序同理：不扫描未知栈，安全优先。

### 10.6 保守保留与不可达检测

- 保守 GC 可能因整数、旧栈槽、字符串字节模式、已死对象字段中的残留指针而保留块；最坏情况是某些垃圾长期不被回收，但不会回收仍可达对象。
- 没有“立即回收”保证：垃圾至少到下一次阈值触发的收集才释放；阈值/`live_bytes` 规则见 §6。
- `h_rt_realloc` 的旧块、已 drop 的局部、过期 Map/Set 内部数组等都依赖后续 GC。

### 10.7 平台/工具限制

- 当前 ARM64 Linux 完整启用；x64 Linux/Windows 对齐情况见 `docs/GC_DESIGN_X64.md`。
- 单块最大 4 GiB（更大会 `panic: out of memory`）；区域数上限 1024，区域不释放，堆地址空间只增。
- 区域/元数据/工作栈 `mmap` 失败时：元数据/区域/位图失败 → 干净 OOM panic（退出 101）；标记栈/扩容失败 → 保守中止本轮并永久禁用 GC（程序继续运行，内存可能继续增长）。
- 没有压缩，因此极端碎片化（大量不同大小类的交替存活）时 RSS 可能高于 live；first-fit 巨大链不切分，可能浪费大块内部空间。

## 11. 正确性论证

不变式（设 GC 启用、锁内、无 worker、`h_gc_in_progress` 仅在 GC 内）：

- **I1 块头**：每个区域从 base 到 top 的块按 `[chunk+8]=total` 连续，`total ≥ 32`、16 字节对齐、块头 tag=0；`h_heap_ptr` 与 region top 一致。
- **I2 block bitmap**：bit `j=(chunk-base)>>3` 为 1 当且仅当 `chunk` 是当前已分配的块起点；bump 分配/复用分配置 1，清扫释放清 0；空闲块为 0。
- **I3 mark bitmap**：只对已分配块（block bit=1）置 1，且只在当前收集轮；每个块至多入栈一次。
- **I4 空闲链**：链表中每个节点 block bit=0，且每个空闲块至多出现在一条链中一次；已分配块绝不在任何链表中。清扫的“已 free 跳过”规则（§9）维持该不变式，复用/切分时从链中摘下并置 block bit。
- **I5 根覆盖**：主线程所有 H 值在栈（含寄存器保存区）或数据段；worker 不存在；因此在标记阶段每个可达对象都能被某个根字/已标记对象字段递归到达。
- **I6 三形态完备**：任何指向已分配块内部的 H 指针，地址必等于 `chunk+16`、`chunk+24` 或落在 `chunk+16..chunk+total`；前两者仅由形态 1/2 在 `w` 8 字节对齐时覆盖（未对齐 `w` 即使数值接近 `chunk+16`/`chunk+24` 也直接走形态 3），否则形态 3 的最近分配起点必为该 chunk（因为该 chunk 起点 ≤ w 且块连续，最近起点不可能是更早的块），且 `w < chunk+total` 成立。指针到块头/块尾不属于 H 值（H 不产生这种指针），被拒绝。
- **I7 不移动**：分配后块地址与内容（除非成为空闲块后被复用）不变；因此根扫描与标记期间无需写屏障、无并发修改。
- **I8 无分配重入**：GC 路径只 `mmap/munmap/svc`，不调用 `h_rt_alloc`；`h_gc_in_progress` 与分配锁双保险。
- **I9 清扫正确性**：标记阶段结束时，mark 位 ⊆ 可达块；清扫只释放“已分配且未标记”的块。由 I5/I6 所有可达块必被标记，故不会回收存活对象；未被标记且仍被程序使用的唯一可能是根不在扫描范围（§10 列出的禁用/限制场景），这些场景下 GC 不会运行。

终止性：每轮收集标记栈有限（≤ 区域总块数），清扫按 `total` 向前步进（`total ≥ 32`）必终止；每次收集至少释放此次 `alloc_bytes` 产生的垃圾（除非假阳性保留），阈值规则保证在持续分配下 GC 会周期性触发。若工作栈增长失败，则永久禁用，退化为原始 bump/不回收行为，不会无限重试。

## 12. 实现细节（ARM64）

### 12.1 源码与集成点

- `src/native_gc.hpp`（新增）：`hgc::emitNativeGcRuntime(Asm&)` 发射 `h_gc_init_meta`、`h_gc_work_grow`、`h_gc_mark_word`、`h_gc_collect`；常量见文件头。
- `src/native_runtime.cpp`：
  - `emitNativeRuntime` 顶部新增 GC 全局（`h_stack_top`、`h_gc_disabled`、`h_gc_in_progress`、`h_gc_regions`、`h_gc_freelists`、`h_gc_region_count`、`h_gc_cur_region`、`h_gc_alloc_bytes`、`h_gc_threshold`、`h_gc_live_bytes`、`h_gc_large_free`、`h_gc_work_base/top/end`、`h_gc_abort`、`h_gc_alloc_lr`、`h_thread_count`）；`h_gc_threshold` 初始 8 MiB，`h_gc_disabled` 在 `customAllocator` 时为 1。
  - `h_rt_alloc` 改为区域/大小类/GC 分配器（保留自定义 allocator 路径与 OOM 语义）；新增 `h_rt_live_inc/dec`；`h_rt_panic` worker 退出路径调用 `h_rt_live_dec`；`h_rt_raw_alloc` 入口置 sticky disable；文件末尾调用 `hgc::emitNativeGcRuntime(a)`。
  - `emitNativeStart` 最前面捕获 SP 到 `h_stack_top`。
- `src/arm64.cpp`：静态/动态 ELF 构建时若未绑定，自动绑定 `h_data_lo`/`h_data_hi`（动态 ELF 在追加动态表之前绑定，故不扫描动态表）。
- `src/native_rt_thread.cpp`：spawn clone 前 +1、clone 失败路径 -1；worker 正常退出与 `h_rt_panic` worker 路径在 `exit_thread` 前 -1。

### 12.2 寄存器与链接寄存器

- `h_rt_alloc` 是叶子帧：调用 `h_gc_init_meta` / `h_gc_collect` 前把 X30 存入全局 `h_gc_alloc_lr`，调用后恢复；调用期间锁持有，全局槽不会被其他线程使用。
- `h_gc_collect` 入口保存 x0..x30（含 x29/x30）并作为栈根一部分；epilogue 恢复后 `ret`。GC 自身保存的 X30 是进入 collect 的返回地址，因此 collect 内的 `bl h_gc_mark_word` 不会破坏返回。
- `h_gc_mark_word` 由收集循环 `bl` 进入；它调用 `h_gc_work_grow` 时必须保存/恢复 X29/X30（`stp x29,x30,[sp,#-16]!` / `ldp ...; add sp`），否则 X30 被 grow 的 `bl` 覆盖，`mark_word` 的 `ret` 会跳回 grow 返回点，导致重复入栈/死循环/栈顶回退。**这是 ARM64 特有的坑**（x64 的 `call` 自动把返回地址压栈，无此问题，但如果手写汇编例外需检查）。
- `h_gc_work_grow` 保存 x0..x8、x19..x28（GC/标记器依赖它们），只破坏 x9..x17；栈保持 16 字节对齐；内部只用直接 `svc`，不调用 H 分配。
- `h_gc_init_meta` 保存 x1..x8（`h_rt_alloc` 把圆整后的 total 放在 x1），clobber x0、x9..x17；返回 x0=0 成功/1 失败。
- `h_rt_live_inc/dec` 只用 x9..x12，不破坏调用者保存的其他寄存器。

### 12.3 容易踩的编码细节

- `a.cmpi(reg, 4096)` 不可用：AArch64 12-bit 立即数无法编码 4096，会静默变成比较 0；`kSmallMaxTotal=4096` 相关比较全部通过 `movImm` 到寄存器后 `cmp`。空闲链分类与清扫分类同理。
- `str(SP, ...)` 汇编器编码为 XZR；保存初始 SP 必须先把 SP 拷到通用寄存器。
- 形态 3 向前扫描 block bitmap 时，处理完当前 bit 字后读前一个字必须把位索引重置为 63，否则会从当前 `<63` 的位开始向下扫，错过高位 set bit 并可能下溢成负索引。
- 清扫的空闲分支用同一个 `j` 同时检查 mark 位与 block-start 位（两者位图同索引），注意 `X14=1<<j` 在两个位图通用，不要写成 block-start 的 mask 而破坏判断。
- 位图清除/设置都按字读改写；GC 单线程、无并发标记，不需要原子位操作。

### 12.4 线程运行时补充

- `native_rt_thread.cpp` 中 spawn 的 clone 参数、TLS（`ThreadState*`）、futex 路径未改变；只在 clone 前/退出路径插入计数调用。
- `h_rt_panic` 的 worker 分支在写错误信息/`done=1`/futex wake 之后 `h_rt_live_dec`，之后只 `exit_thread`；此时 `ThreadState` 仍可能被主线程的 JoinHandle 引用，error String 在堆中会被扫描（只要 JoinHandle 可达）。
- 主线程 panic 路径仍走 `exit_group(101)`，无需递减；进程退出时 worker 自然消失。
- 若主线程在 worker 存活时退出（`h_rt_exit`/`exit`），进程结束，不触发 GC。

## 13. x64 移植 checklist

共享语义见 §2。x64 实现（Linux/Windows）至少确认：

1. 块头 16 字节（tag/total）、最小 32、16 字节圆整、>4096 再 4 KiB 圆整、String/闭包 env 的 `chunk+24` 形态；`h_rt_alloc` 返回零初始化 payload。
2. 区域 `max(16 MiB, roundUp(total,4096))`（Windows 用 `VirtualAlloc`、Linux 用 `mmap`）；区域表 1024 项、位图每 8 字节 1 bit、block/mark bitmap 同索引；区域不释放。
3. 大小类公式、4 KiB 类公式、`>16 MiB` first-fit 不切分；空闲块 `next` 字段布局与复用零清零。
4. 阈值 8 MiB / `max(8MiB, live*2)`、`alloc_bytes` 计每次请求 total、GC 在分配前且锁内触发、`h_gc_in_progress` 重入保护。
5. 根：主线程栈 `[SP, stack_top)` + 保存的全部 GPR；数据段 `[h_data_lo, h_data_hi)`（PE 注意 data 段布局与 GOT/IAT 不扫）；`stack_top` 在入口捕获；手写 `_start`/无 stack_top 时禁用。
6. 标记三形态：payload、String/env、任意内部指针（半开 `chunk+16..chunk+total`）。内部指针回溯位图时注意位索引下溢/跨字重置；x64 若用不同位图扫描算法须保持“最近已分配 block start 覆盖 w”判定。
7. 工作栈初始 2 MiB、倍增至 `mmap/VirtualAlloc` 新映射、拷贝 top、释放旧映射；失败 → abort 本轮 + 永久禁用；工作栈溢出检查在所有 push 路径。
8. **清扫必须跳过 block-start 位为 0 的块**（已 free 仍在链上），否则空闲链重复 → 存活块被提前复用 → 崩溃。这是本轮 ARM64 实测修掉的关键 bug；x64 请用专门测试覆盖“多轮 GC + 相同大小类复用 + 存活对象”，不要只测单轮。
9. 线程计数：H `spawn` 的 clone/thread 创建前原子 +1，失败/正常退出/worker panic 退出各 −1；`h_thread_count != 0` 不收集；worker 栈不扫描。Windows 注意线程创建失败路径与 TLS 退出路径都要减。
10. `raw_alloc`（Linux）sticky 禁用；自定义全局分配器从启动禁用、tag=1 块不进区域表也不被扫描；bootstrap 分配走区域路径但不收集。
11. `h_rt_realloc`/数组增长触发的 GC 必须能看到旧指针（调用者帧/寄存器保存/栈槽）；确保 GC 入口保存所有 GPR 到被扫描的范围内。
12. 极端 OOM：元数据/区域/位图失败干净 panic（退出 101 / Windows 对应），标记栈失败保守中止并禁用，不能段错误。
13. 对齐/页大小：x64 页面 4 KiB；`mmap` 大小向上取整，区域起始/位图指针按页对齐；Windows `VirtualAlloc` 粒度 64 KiB，区域逻辑大小与映射长度的处理与 Linux 一致（按 4 KiB 逻辑块圆整，映射按系统粒度）。
14. 验证套件：x64 应有对应的 GC 测试（参考 `tests/gc/x64_*.hydro` 与 `tests/gc/run_gc_x64.py`）覆盖垃圾循环 RSS、存活集、深/宽图、字符串/Map/Set/JSON、复用零初始化、内部指针、线程禁用/恢复、自定义分配器/raw_alloc、OOM。

## 14. 测试、实测与回归

> 以下数据来自 2026-12-26 的 `/tmp/build-gc-arm64/hydrogen`（ARM64 Linux 主机，未提交工作树）；基线为未改运行时的 `/tmp/gc-arm64-base/hydrogen`。RSS 用 `/tmp/maxrss`（读取 `VmHWM`）测得；时间取多次运行的最小值（GC 测试 3 次，基准 5 次）。

### 14.1 套件结果

- `python3 tests/run_tests.py`（HYDROGEN_BIN 指向新构建）：**618 passed, 0 failed**（含 `fmt/repo_clean`）。
- `python3 tests/runtime_safety/run_safety_tests.py`：**12 passed, 0 failed**（OOM 干净 panic ×2、panic ×4、longrun 字符串垃圾 3M、存活集、Box 链、Map/Set churn、线程后 GC、GUI demo bench 3000 帧；后者输出 `bench frames=3000 total_ms=18296 us_per_frame=6098 max_fps=163 checksum=8557831232`，RSS 13MB）。
- `python3 tests/gc/run_gc_arm64.py`：**14 passed, 0 failed**（新增 `arm64_gc_unaligned`；11 个测试程序，含动态 ELF/FFI；`systems_allocator_pool`/`systems_raw_alloc` 金标；10 个 ARM64 测试源的 `fmt --check`）。
- 运行时工具自测全部通过：`rt_str_test`（857 cases）、`rt_map_test`（313 checks）、`rt_thread_test`、`rt_barr_test`、`rt_sort_test`（29 cases）、`rt_io_test`、`rt_json_test`。
- 额外 OOM 冒烟：用 `ulimit -v` 限制虚拟地址空间，`60/30/24/20 MB` 下 GC 长循环仍成功并输出正确；`18 MB` 下退出码 101、`panic: out of memory`（无信号）。

### 14.2 GC 测试 RSS 对比（峰值，MiB）

| 程序 | 新（GC） | 基线（bump） | run_gc_arm64 上限 |
|---|---:|---:|---:|
| `arm64_gc_garbage`（100 万次数组+2 字符串） | 8.2–8.5 | 121.5 | 48 |
| `arm64_gc_live`（2000 数组+2000 字符串存活 + 80 万垃圾） | 9.0–9.2 | 49.5 | 32 |
| `arm64_gc_deep`（1500 节点 Box/Option 链 + 40 万垃圾） | 17.5–17.9 | 333.5 | 64 |
| `arm64_gc_wide`（30 万宽图 + 200 万垃圾，标记栈扩容） | 59.9–61.0 | 142.0 | 96 |
| `arm64_gc_collections`（Map/Set/JSON/字符串 2 万轮） | 8.5–8.7 | 55.5 | 32 |
| `arm64_gc_reuse`（Bool 数组 true→false 复用零初始化） | 8.0–8.5 | 51.0 | 24 |
| `arm64_gc_interior`（`addr_of_mut` 内部指针跨 GC） | 8.0–8.6 | 48.5 | 24 |
| `arm64_gc_threads`（4 轮 spawn/并发分配/join 后 GC） | 34.0–34.8 | 163.0 | 64 |
| `arm64_gc_mixed`（LCG 混合大小类 + 32 项环形存活集） | 8.0–8.5 | 33.5 | 24 |
| `arm64_gc_unaligned`（仅未对齐内部指针 chunk+17/chunk+25 保留两个 worker 数组 + ~12 MiB 垃圾风暴；对齐守卫回归） | 8.0–9.0 | （修复前 SIGBUS） | 32 |
| `arm64_gc_ffi`（动态 ELF + `strlen`；String 跨 GC） | 9.5 | 61.5 | 24 |

（GB 级基线值由 `/tmp/gc-arm64-base` 同源构建测得；`run_gc_arm64.py` 用 2ms 轮询 `/proc/<pid>/status` 的 VmHWM/VmRSS，表中为新脚本的 2–3 次重复运行峰值范围。）

### 14.3 运行时间（best，ms）

| 程序 | 新（GC） | 基线 | 说明 |
|---|---:|---:|---|
| `arm64_gc_garbage` | 126 | 96 | 分配密集；GC 在 8 MiB 阈值触发 |
| `arm64_gc_live` | 40 | 23 | 同 |
| `arm64_gc_deep` | 672 | 556 | 构建链的深拷贝为主 |
| `arm64_gc_wide` | 202 | 81 | 宽图标记 + 标记栈扩容 |
| `arm64_gc_collections` | 88 | 52 | Map/Set/JSON 分配 |
| `arm64_gc_reuse` | 72 | 55 | Bool 数组复用 |
| `arm64_gc_interior` | 35 | 22 | 小 |
| `arm64_gc_threads` | 250 | 131 | 并发阶段禁用 GC；join 后恢复 |
| `arm64_gc_mixed` | 35 | 22 | 小 |
| `arm64_gc_ffi` | 45 | 28 | 动态 ELF/FFI；短 |

分配密集的短循环约为基线 1.2–2.5×（GC 标记/清扫/复用清零/锁与大小类开销）；换来有界内存与 OOM 干净失败。长运行/大活的程序 GC 触发频率由 `threshold=max(8MiB, 2*live)` 控制。

### 14.4 示例/基准回归（best of 5）

| 程序 | 基线时间 | 新时间 | 基线 RSS | 新 RSS | 输出 |
|---|---:|---:|---:|---:|---|
| `examples/hello.hydro` | 0.15 ms | 0.13 ms | 0.5 MiB | 0.5 MiB | `Hello, Hydrogen!` |
| `benchmarks/fib.hydro` | 51.7 ms | 53.9 ms | 0.5 MiB | 0.5 MiB | `9227465` |
| `benchmarks/loop_sum.hydro` | 0.18 ms | 0.17 ms | 0.5 MiB | 0.5 MiB | `1250000025000000` |
| `benchmarks/sieve.hydro` | 83.9 ms | 77.9 ms | 1.0 MiB | 1.0 MiB | `664579` |
| `benchmarks/sort.hydro` | 112.8 ms | 140.8 ms | 46.5 MiB | 47.0 MiB | `415938353` |

`sieve` 的 Bool 数组主要靠 `filled_array` 零初始化/位填充，改动后未见退化；`sort` 在数组增长过程中多次触发收集/旧块复用，约 +25% 时间，RSS 峰值主要由存活的 200 万元素数组决定（两者相近），无内存增长。hello/fib/loop_sum 的代码体积/启动差异在噪声范围内。

### 14.5 覆盖清单（对应任务验收）

- 垃圾循环 RSS 有界：`arm64_gc_garbage`；`runtime_safety` 的 `longrun_string_garbage_3m`（3M 次字符串拼接，RSS 8MB）。
- 存活集保留：`arm64_gc_live`、`runtime_safety/longrun_live_set_preserved`。
- 深链/嵌套：`arm64_gc_deep`、`runtime_safety/longrun_box_chain_preserved`。
- 宽图/标记栈扩容：`arm64_gc_wide`（30 万子数组，工作栈 2→4 MiB）。
- 字符串/Map/Set/JSON：`arm64_gc_collections`、`runtime_safety/longrun_map_set_churn`。
- 复用零初始化：`arm64_gc_reuse`（Bool 数组 false 填充依赖零内存；若复用不清零会读出 true）。
- 内部指针（第三形态）：`arm64_gc_interior`。
- 动态 ELF/FFI 数据段根：`arm64_gc_ffi`。
- 多线程：`arm64_gc_threads`（并发阶段禁用、join 后恢复）、`runtime_safety/longrun_threads_then_gc`；`tests/run` 的线程/Channel 用例随主套件通过。
- 自定义分配器/raw_alloc：`run_gc_arm64.py` 跑 `systems_allocator_pool`/`systems_raw_alloc` 金标；主套件中其他 systems 用例通过。
- 混合大小类/随机：`arm64_gc_mixed`。
- 未对齐内部指针（对齐守卫，`chunk+17`/`chunk+25` 仅通过内部指针保活）：`arm64_gc_unaligned`（修复前 SIGBUS）、x64 对应 `x64_unaligned_ptr`。
- OOM/panic 干净：`runtime_safety` 的 6 项 + §14.1 的 ulimit 冒烟。

## 15. 已知限制与后续

1. **最坏情况保留**：保守扫描，整数/字符串字节/旧栈槽可造成假阳性；无精确栈图/类型信息。后续可让 codegen 发射精确栈图或至少区分指针槽，但会改变 runtime ABI，本阶段不做。
2. **线程并发阶段不回收**：`h_thread_count != 0` 时禁用；worker 存活期间的垃圾只能等全部退出。后续若要并发回收，需要扫描所有 worker 栈（TLS 中的栈范围）并加安全点/停止世界，超出本阶段范围。
3. **外部 C 线程/异步 C 持有指针**：不受根扫描保护；需用户侧保持 H 可达或用禁用 GC 的机制。
4. **不释放区域**：峰值 RSS 不会回落；长时间运行多个不同 live 峰值会保留高水位。可后续增加空区域 `munmap`，但必须同步区域表/位图与空闲链。
5. **`h_rt_realloc` 的旧块要等下一轮 GC**；数组连续增长期间峰值可能包含旧块（直到触发收集）。`sort` 的时间回归即来自这里。
6. **巨大块 first-fit 不切分**：大块复用可能浪费内部空间；若大量 >16 MiB 的不同大小交替分配，碎片可能明显。可按需改为切分链或大小类。
7. **Windows**：ARM64 Linux 完整；x86-64 Linux/Windows 的 GC（包括线程门控、VirtualAlloc 映射、PE 数据段根）由 `gc-x64` 实现，见 `docs/GC_DESIGN_X64.md`。共享语义与本轮“空闲链去重/清扫跳过已 free 块”不变式需在 x64 侧一致落实。
8. **没有弱引用/析构/`Weak`**：H 语言无相应特性；`Box`/`Set`/迭代器/同步单元/线程栈的“不回收”旧说法已过时——其中堆对象（Box/Set/迭代器状态/同步单元堆块/ThreadState）现在随 GC 回收；只有线程栈（mmap）与 raw_alloc 映射/元数据映射不由 GC 回收。`Channel` 节点、闭包对象等堆块也会回收（只要没有保守假阳性保留）。

## 16. 变更记录（本轮）

- 新增 `src/native_gc.hpp`（GC 运行时发射器）。
- `src/native_runtime.cpp`：GC 全局、`h_rt_alloc` 区域/空闲链/GC 分配器、`h_rt_live_inc/dec`、worker panic 计数、`h_rt_raw_alloc` sticky disable、`_start` 栈顶捕获、接入 GC runtime。
- `src/arm64.cpp`：自动绑定 `h_data_lo/h_data_hi`（静态/动态 ELF；动态表不扫描）。
- `src/native_rt_thread.cpp`：spawn/退出/失败路径维护 `h_thread_count`。
- 新增 `tests/gc/arm64_gc_*.hydro`（10 个）与 `tests/gc/run_gc_arm64.py`。
- 修复（实现期）：`mark_word` 形态 3 位索引下溢；`_start` 用通用寄存器保存 SP；`cmpi 4096` 截断；清扫跳过已 free 块（空闲链重复 → 存活 String 被提前复用导致 segfault）；`mark_word` 调 `work_grow` 保存/恢复 LR。
- 与 x64 对齐：共享常量/阈值/三形态（含 8 字节对齐守卫：未对齐 w 跳过形态 1/2 走形态 3）/线程门控/禁用条件/alloc_bytes 计法均一致；x64 需同步“清扫跳过已 free 块”与根/标记栈失败语义（详见 §13）。
