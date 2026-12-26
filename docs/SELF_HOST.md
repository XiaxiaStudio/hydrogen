# 自举架构与实施计划（2.0）

> 状态：**M0 + 2.0 MVP-0 自举最小闭环 + M1 H 前端对齐完成（2026-12-27）**。已落地 H 编写的低层子集编译器 `selfhost/hsc.hydro`（aarch64-linux stage0→stage1→stage2→stage3 自举，stage2==stage3），以及完整 H 前端的多块：**H 词法分析器**（当前 862/862 语料 + 20 边界 token 差分 21/21）、**诊断分类/JSON**（375 条消息逐字节一致）、**完整 H 解析器 + 扁平 arena AST**（2649 行；parse-only **28/28** 合成 + **862/862** 语料一致；AST 自测 1/1）、**AST 结构差分**（82/82 合成 + **862/862** 语料逐字节一致；证明 AST 字段/位置对齐，而不只是接受/拒绝）、**parser 变异 fuzz**（**1000/1000** 与 C++ parse-only 一致）、**H 类型系统/sema 与 check JSON**（`types.hydro` 1004 行、`sema.hydro` 11554 行、`check_dump.hydro` 370 行；官方 **330/330** check 夹具与全语料 **862/862** `check --message-format=json` 输出逐字节一致）。M1 前端对齐已完成，H 后端/运行时与自举 gate（M2）尚未完成。依据 [2.0_PLAN.md](2.0_PLAN.md)：自举是 2.0 的硬门槛（M2 不通过不宣布 2.0），C++20 编译器在过渡期保留为 bootstrap 与差分 oracle；**语言保持 1.x 兼容**。
>
> 相关：[SPEC_2.0_DELTA.md](SPEC_2.0_DELTA.md)、[SPEC.md](SPEC.md)、[ROADMAP.md](ROADMAP.md)、[AGENTS.md](../AGENTS.md)。

## 1. 现状基线（2026-12-26，1.2.0）

- 编译器为 C++20：`src/` 共 **27 个 `.cpp` + 33 个 `.hpp`，约 94,778 行**（`85,047` 行 cpp + `9,731` 行 hpp；`wc -l` 实测）。
- 最大模块：`x64_runtime.cpp` 20,995、`x64_codegen.cpp` 11,836、`native_codegen.cpp` 11,227、`sema.cpp` 7,271、`lsp.cpp` 4,300、`native_rt_net.cpp` 3,325、`native_rt_json.cpp` 3,124、`native_rt_str.cpp` 2,725、`native_ffi.cpp` 2,182、`native_runtime.cpp` 2,100、`parser.cpp` 1,959。
- 目标：Linux ARM64（完整）、Linux x86-64（全语言面）、Windows x86-64（W0–W5）；三个运行时（含 GC）由编译器发射的机器码模块实现，不依赖外部汇编器/链接器/C 运行时（FFI 程序动态链接除外）。
- 测试基线：`tests/run` 134、`tests/compile_fail` 199、`tests/test_blocks`、`tests/x64` 307、Windows 宿主 62、`tests/windows` 768、games 38、GC 两套（arm64 14 / x64 34）、stability 44、`release_check.py` 18 步。
- 工具链：`run/build/check/test/fmt/doc/explain/tour/doctor/mcp/lsp`、项目/依赖（`hydrogen.toml`/lock/git）、npm 双平台包（linux-arm64 + win32-x64，1.2.0 已发布）。

## 2. 自举定义与硬门槛

**自举**定义为：

1. 编译器源码以 H 编写（`selfhost/`）；C++ 版在 M2 前保留为 **stage0 bootstrap / 差分参考**。
2. **bootstrap 链**：`C++ hydrogen (stage0)` 编译 `selfhost/` → `H hydrogen (stage1)`；`stage1` 编译 `selfhost/` → `stage2`；`stage2` 能继续编译自身与全量测试。
3. **验收（M2 gate）**：H 版 `hydrogen` 通过 `tests/run_tests.py`（618+）、`tests/x64/run_x64_tests.py`（307）、Windows 宿主 `host_tests.py`（62+）、`tests/windows`、GC/稳定性/games、Agent 评测/教程示例、MCP/LSP 等现有门禁；且 bootstrap 可复现（同一源码、同一环境，stage1/stage2 的行为与产物在确定性检查下一致）。
4. C++ 编译器在 M2 通过前不删除；通过后仍可保留为可选参考构建，直到 2.0 发布确认。

## 3. 策略：分阶段移植 + 差分驱动

- **不一次性重写**：按前端 → 工具链 → 后端/运行时阶段推进；每个阶段以 C++ 版为 oracle 做差分测试（[tests/selfhost/run_selfhost_diff.py](../tests/selfhost/run_selfhost_diff.py) 已提供 M0 骨架）。
- **自举源码只用已稳定的 H 子集**：`selfhost/` 先只依赖 1.2.0 已有语言/运行时能力；[SPEC_2.0_DELTA.md](SPEC_2.0_DELTA.md) 的新特性在 C++ 参考实现落地并有金标后再引入，避免自举与语言扩展互相阻塞。
- **保持 C++ 版持续全绿**：每个 H 侧提交都要保证参考编译器门禁不回归；两边行为差异先以差分报告定位。
- **确定性**：编译器输出、诊断顺序、缓存路径与运行时资源必须可复现；`Map`/`Set` 顺序未指定的集合在自举源码中必须显式排序（不可依赖迭代顺序）。
- **性能预算**：H 版先保证正确性；M2 后单独设编译时间/内存基线（目标不超过 C++ 版的合理倍数，后续优化，见 2.0_PLAN C）。

## 4. 仓库布局（MVP-0 已落地，完整版仍按 M1/M2 扩展）

```text
selfhost/
  hsc.hydro                2.0 MVP-0：H 编写的低层子集自举编译器（自包含源码）
  sys.h                    hsc 的 stage0 FFI 原型头（read/write/mmap）
  src/
    token.hydro            H 词法 token/位置/结果模型（镜像 src/lexer.hpp）
    lexer.hydro            H 词法分析器（完整 token/转义/注释/数字校验）
    lexer_dump.hydro       测试驱动：输出规范 token 流
    diag.hydro             H 诊断分类（H0xxx/title/help）、JSON 转义与 JSON 诊断格式化
    diag_dump.hydro        诊断差分测试驱动
    ast.hydro              AST 扁平 arena 布局（32 slots/node、NK_*/EK_*/SK_*/PK_* 常量、访问器）
    parser.hydro           H 完整解析器（2649 行；镜像 src/parser.cpp；完整语法 + 行敏感 + 256 嵌套限制）
    parse_dump.hydro       parse-only 驱动 + AST 布局自测（test 块）
    ast_dump.hydro         AST 结构 dump 驱动（与 C++ AST dump oracle 逐字节对比）
    types.hydro            H 类型表示 arena/interner/打印、unify、类型模式匹配/替换（1004 行）
    sema.hydro             H 语义分析：名称/类型/trait/impl/模式/内建/unsafe/可变性等（11554 行）
    check_dump.hydro       H `check --message-format=json` 驱动（import 加载、诊断 JSON；370 行）
    a64.hydro              H 手写 AArch64 指令编码/分支 fixup/数据池/ELF64 构建（500 行）
    hc_rt.hydro            H 垂直切片内嵌运行时（print/str/数组/字符串方法/堆/panic；848 行）
    hc.hydro               H 早期原生编译器：解析 AST + 子集类型检查 + 栈机式代码生成（7061 行；String/通用 Array/方法/match/Option/Result/?/struct/enum/const/import）
tests/selfhost/
  run_hsc_checks.py        MVP-0 端到端与自举闭环检查（stage0→stage1→stage2→stage3）
  hsc/*.hydro              低层子集夹具（exit42/arith_control/bool_bits/hello）
  run_lexer_checks.py      M1 词法差分检查（H lexer vs C++ oracle；语料 853 文件 + 20 例）
  token_dump.cpp           C++ 词法 oracle（开发/测试工具，链接 src/lexer.cpp）
  run_diag_checks.py       M1 诊断 JSON 差分（H diag vs C++ common.cpp oracle）
  diag_dump.cpp            C++ 诊断 oracle（链接 src/common.cpp）
  run_parser_checks.py     M1 解析器 parse-only 差分（28 合成 + 862 语料；H vs C++ oracle）
  run_ast_checks.py        M1 AST 结构差分（82 合成 + 862 语料；H ast_dump vs C++ ast_dump）
  ast_dump.cpp             C++ AST 结构 dump oracle（链接 src/lexer.cpp + src/parser.cpp）
  run_fuzz_checks.py       M1 parser 变异 fuzz（确定性变异，对比 C++ parse-only oracle）
  run_check_checks.py      M1 check 驱动构建 + 330 夹具/全语料 954 check JSON 差分
  run_hc_checks.py         M2 垂直切片：H hc 与 C++ 参考编译/运行 80 个根夹具 + 2 个 examples（414 项；多文件 import 夹具含 helper）
  hc/                      80 个 M2 根夹具 + 9 个 import helper + 2 个真实 examples 金标（.hydro/.out/.exit/.err）
  parse_only.cpp           C++ parse-only oracle（lexer + parser，无 sema）
  run_selfhost_diff.py     M0/M1 参考↔候选差分骨架
  run_m0_checks.py         M0 契约检查入口
```

完整的 M1/M2 前端/后端模块（词法、语法/AST、类型、sema、宿主、各目标代码生成与 CLI/LSP/工具链）将在 MVP-0 之后按里程碑继续加入 `selfhost/`；届时可把 `hsc.hydro` 的低层实现经验拆分为模块。

- 模块边界按现有 C++ 分层镜像，但允许为 H 重写更合理的内部表示（不要求逐行翻译）；对整型宽度、字符串字节语义、Map 顺序与错误路径必须与 SPEC/金标一致。

## 5. 里程碑（与 2.0_PLAN 对齐）

| 里程碑 | 内容 | 退出标准 |
|---|---|---|
| **M0** | 计划/决策冻结；SPEC 增量草案；本架构；弃用清单；差分骨架与 M0 检查入口 | `tests/selfhost/run_m0_checks.py` 通过；文档审阅 |
| **2.0 MVP-0 — 自举最小闭环（2026-12-26 已交付）** | H 编写低层子集编译器 `selfhost/hsc.hydro`：Int/Bool/裸指针 8 字节解引用/函数/递归/`let`/`var`/`if`/`else`/`while`/`return`/`unsafe`/`extern "C"` read·write·mmap 系统调用；输出 aarch64-linux 静态 ELF（单 PT_LOAD，入口 0x400000+offset，代码在 0x400078 起） | `run_hsc_checks.py` **39/39**：stage0 构建 stage1；stage1→stage2→stage3；stage2==stage3 字节一致（41536 字节）；4 个夹具与参考输出/退出码一致；**仅自举种子，不替代 M1/M2 gate** |
| **M1 — H 前端对齐（进行中）** | H 实现诊断/词法/语法/AST/类型/sema 与 CLI `check`（及可选的 `fmt`/`doc`）；`selfhost/src/` 由 stage0 构建 | 对全部 `tests/compile_fail/*.hydro` 与 `tests/run/*.hydro` 的 `check --message-format=json` 与 C++ 参考逐字节一致（或差异全部有明确记录/已修复）；LSP/编辑器可用前端库 roadmap。**已完成词法**（954/954 语料 + 20 边界 token 差分 21/21）、**诊断分类/JSON**（375 消息一致）、**解析器 + AST**（2649 行；28/28 合成 + 954/954 语料 parse-only 一致；AST 自测通过）、**AST 结构差分**（82/82 合成 + 954/954 语料逐字节一致）、**parser fuzz**（1000/1000 一致）、**类型/sema + check JSON**（types 1004 + sema 11554 + check_dump 370 行；官方 **330/330** + 全语料 **954/954** check 输出逐字节一致）——M1 前端对齐完成；**M2 早期垂直切片可用并扩展**（`hc.hydro` 编译/运行 Int/Bool/控制流/递归/打印/String/通用 Array/方法/match/Option/Result/`?`/struct/enum/const/import，154→**414/414**，含真实 examples/fib+fizzbuzz） |
| **M2 — 自举 gate** | 完成代码生成/运行时发射/宿主操作/`build`/`run`/`test`/`fmt`/`doc`/`explain`/`doctor`/`tour`/`mcp`/`lsp`；三目标（先 aarch64-linux，再 x86_64-linux、x86_64-windows） | bootstrap 链 stage0→stage1→stage2 成功；stage1/stage2 通过全量门禁与 Windows 真机测试；确定性/可复现记录 |
| **M3** | 语言增量/async/FFI/调试信息/性能（见 2.0_PLAN、SPEC_2.0_DELTA）；H 版同步实现新特性 | 各特性金标 + 既有测试不回归 |
| **M4** | 发布 2.0：清理弃用项、安装包、发布说明、tag/Release | 门禁全绿 + 发布检查清单 |

> M1/M2 的具体周期取决于 H 语言侧宿主能力补齐（§6）与后端实现量；不设不可靠的日历承诺，按里程碑验收推进。

## 6. 前置能力与风险（M1/M2 前必须闭环）

已确认的 H 1.2 能力（可直接用于自举）：`struct`/`enum`/模式匹配/泛型/trait/`dyn Trait`/`Box<T>`/`Array`/`Map`/`Set`/`String`（字节语义）、闭包、内建 `Iterator<T>`、线程/Channel、GC、`read_file`/`write_file`（`Result`）、`args`/`env`/`read_line`/`exec`、`exit`/`panic`/`assert`、`unsafe`/裸指针/FFI。

需在 M1/M2 早期验证并补齐的**宿主/运行时能力**（通过 H 标准库内建扩展或 FFI 绑定，均不改变语言语义）：

1. **目录与文件系统元数据**：列目录、文件/目录存在性、创建目录、删除/重命名（构建缓存/输出目录、项目/依赖扫描、fmt/doc/test 递归需要）；当前公开内建只有 `read_file`/`write_file` 与进程 `exec`。
2. **二进制安全的文件/字节缓冲**：编译器需精确写 ELF64/PE32+ 字节（含 NUL/任意字节），并高效拼接大块字节；需验证 `String` 字节构造/索引在任意字节与 NUL 上的行为，必要时补充字节缓冲 API（保持 1.x 兼容）。
3. **更完整的进程/环境接口**：编译 `run`/`test` 需要子进程 stdio 继承/管道、退出码/信号、超时与工作目录；当前 `exec(cmd,args)` 仅返回 stdout/Result 文本，需扩展或通过宿主内建实现。
4. **确定性工具**：源码路径规范化/相对路径、文件遍历排序、诊断排序与 JSON 字段顺序；测试/文档生成依赖可复现输出。
5. **性能/内存**：H 版编译器需处理 9 万+ 行输入与大函数代码生成；保守 GC、布局/数组访问与字符串拼接开销需在 M1 后建立基准与优化路径。
6. **跨平台宿主**：Windows 路径/UTF-8/`.exe`、PE 输出与 FFI DLL 绑定；自举编译器自身也需先由 C++ 版交叉/本地构建到 Windows 运行（可复用现有 Windows 宿主语义）。
7. **错误与诊断**：H 版应复用现有 `H0xxx` 分类器/JSON 结构/`explain` 数据，避免用户体验漂移；`explain` 文案可先用 H 数据表实现，确保与参考一致或差异有记录。

## 7. 验证与 CI 入口

- `python3 tests/selfhost/run_hsc_checks.py [--compiler build/hydrogen] [--keep-work]`：**2.0 MVP-0 自举检查**（aarch64-linux；其他宿主打印 SKIP 并退出 0）：stage0 构建 `selfhost/hsc.hydro` → stage1；stage1 编译自身 → stage2；stage2 编译自身 → stage3；校验 stage2==stage3、静态 aarch64 ELF 结构、stage1/stage2/stage3 三份编译器对 `tests/selfhost/hsc/*.hydro` 产出相同 ELF，并与参考 `hydrogen` 的 stdout/退出码一致。实测 2026-12-26：**39 passed / 0 failed**。
- `python3 tests/selfhost/run_selfhost_diff.py --reference build/hydrogen --candidate <H版或参考>`：对 `check --message-format=json`（compile_fail + run 可前端检查用例）与 `build`+运行（纯输出 run 夹具）做参考/候选逐字节/退出码差分；默认 `--suite smoke`，`--suite all` 跑全部可枚举前端用例。M0 以参考==候选做自洽烟测，并验证能够检测到人为差异。
- `python3 tests/selfhost/run_m0_checks.py [--with-npm]`：M0 契约检查（文档/版本/自举差分/可选 npm 包自检）；可由任意 CI 直接调用（当前仓库未启用托管 CI 配置文件）。
- 长期门禁：`tests/release_check.py` 保持 1.x 回归；M2 门禁将替换/扩展为 H 版编译器驱动全部测试（保留 C++ 参考回归对照）。

## 8. 决策记录（2026-12-26，用户确认启动 M0，按建议默认执行）

- 自举作为 **2.0 硬门槛**（M2 gate）。
- **语言 1.x 向后兼容**；不做无收益破坏；清理项只走弃用周期（见 [DEPRECATIONS.md](DEPRECATIONS.md)）。
- 自举采用 **分阶段/H 前端先行**，C++ 版保留为 bootstrap 与 oracle，不一次性重写。
- `async/await` 以**基础最小集在 2.0（M3）**、完整生态 2.x 推进；用户 Iterator/IntoIterator 先做设计门。
- 1.2.x 维护与 2.0 M0/M1 可并行，但 2.0 不基于未验证的平台声明发布。

## 9. 2.0 MVP-0：H 自举最小闭环（2026-12-26 交付）

用户指令“直接进行到 2.0 MVP”后交付的第一个真实自举闭环；**范围有意收窄为低层 H 子集**，用于验证“H 能承载编译器、能编译自身、bootstrap 链可复现”，不宣称完整 2.0 或 M2 达成。

### 9.1 编译器与语言子集

- 源码：`selfhost/hsc.hydro`（H 编写；当前 1515 行 / 约 37 KB；`hydrogen fmt` 格式化）；`selfhost/sys.h` 为 stage0 构建所需的最小 FFI 头（`read/write/mmap` 以 `long` 参数声明）。
- CLI：无参数，**stdin 读一份 `.hydro` 源码，stdout 写 aarch64-linux 静态 ELF**；退出码 0 成功、1 语法/内部错误标记、2 空输入。无诊断文本（MVP 限制）。
- 支持：`fn`（≤8 参数，`-> Int/Bool` 或 Unit）、`let`/`var`（可选类型标注）、赋值、`if/else`（含 `else if`）、`while`、`return`、块/`unsafe` 块、`const` 顶层常量、前向/递归调用；表达式含整数（十进制/`0x`）、`+ - * / %`、`& | ^ << >>`、`== != < <= > >=`、`&& || !`、一元 `-`/`*`、`as` 转换（Int/裸指针）；`extern "C" fn` 仅识别 `read`→syscall 63、`write`→64、`mmap`→222（stage0 链接 libc 实现；自编译产物内联系统调用，不依赖 libc/解释器）。
- 生成代码约定：全部值 64 位；调用约定 x0..x7 传参、x0 返回；函数序言保存 x29/x30/x19/x20，分配 8192 字节帧（x19 为帧基址，x19+slot*8 本地槽，最多 1024 槽）；表达式求值使用 x0 累加 + 16 字节栈压栈/弹栈；分支/调用/返回 fixup 两遍回填。ELF64：ET_EXEC/EM_AARCH64，固定加载基址 `0x400000`，单 PT_LOAD（R|X，offset 0），代码起始文件偏移 120（0x78），`_start` 在全部函数之后发出：`bl main; mov x8,#93; svc #0`。无数据段、无重定位、无动态链接。
- 编译器自身实现：固定 8 MiB `mmap` 匿名 arena；输入缓冲区 0x0..0x7E000，输出 ELF 缓冲区 0x80000 起，函数/常量/局部/返回·调用 fixup 表与状态块固定在 0x480000..0x500000 之后；ptr↔Int+`unsafe` 直接内存访问，避免在 stage2 依赖任何 H 运行时内建。词法/语法直接递归下降发码（无 AST），换行作为语句边界（TK_NL），缩进无关。

### 9.2 自举链与验证（2026-12-26，aarch64-linux）

- `python3 tests/selfhost/run_hsc_checks.py` → **39 passed / 0 failed**：
  - stage0 `build/hydrogen` 以 `--include selfhost/sys.h` 构建 stage1（动态 FFI ELF）；stage1 读自身源码产出 stage2（41536 字节，md5 `8bd5a9740553e82de9ad786f715a55c2`）；stage2 产出 stage3；**stage2 == stage3 字节一致**；
  - stage1/stage2/stage3 三份编译器对 `tests/selfhost/hsc/{exit42,arith_control,bool_bits,hello}.hydro` 产出的 ELF 逐字节一致，并且运行结果与参考 `hydrogen` 一致：exit42→退出码 42；arith_control（递归 fib + 算术/控制流）→20；bool_bits（`&& || !`、位运算、移位、比较）→22；hello（mmap+裸指针写入+write 系统调用）→stdout `hello!\n`、退出码 0；
  - 所有产物经脚本校验：ELF64 LE、ET_EXEC、EM_AARCH64(183)、单 PT_LOAD(offset 0/vaddr 0x400000/filesz==len/align 0x1000)。
- 复跑方式：`python3 tests/selfhost/run_hsc_checks.py`（非 aarch64-linux 宿主打印 SKIP 退出 0）。

### 9.3 已知限制（MVP 边界，不是 2.0 完成）

- **不是完整语言**：不支持 String/Float、struct/enum/match、数组/Map/Set、泛型/trait/impl、闭包、`for`/`loop`、import、println/read_file/write_file、panic/`?`、线程/GC/FFI 其它函数、x86-64/Windows 目标；仅 aarch64-linux 原生 ELF（固定基址、不可 PIE）。
- **无诊断与错误恢复**：只置错误标记并返回 1；错误输入可能产生部分产物；无 `H0xxx`/JSON/源码位置输出；不等价于 M1 前端对齐。
- **语义边界**：一般 H 的除法/取模零与移位计数越界 panic 未实现（直接使用 ARM64 sdiv/asrv 行为）；仅 8 字节指针读写，无 `*mut Bool` 字节视图、对齐/越界检查；`~` 一元、复合赋值、`?` 等未实现；函数参数上限 8、局部槽上限 1024、源码上限 516 KB、输出上限 4 MB；无注释块 `/* */`（仅 `//`）；换行作为语句边界（不保证分号/多语句同行组合）。
- **不是 M2 gate**：完整 H 前端/后端/工具链、全量门禁、三平台与语言增量（M1/M2/M3）仍未完成；C++ 编译器继续作为 stage0/oracle 与 1.2.0 发布二进制。§6 的目录/进程/二进制缓冲/性能/诊断/跨平台能力对完整 H 编译器依然需要补齐。

### 9.4 下一步

1. 在 MVP-0 的固定 arena/直接发码经验上拆分模块，先补字节缓冲/String/数组与诊断输出，向 M1 的完整 H 前端和 `check --message-format=json` 差分推进。
2. 扩展后端至更多 H 运行时（String/Array/Map/struct/enum/闭包/GC/FFI）与 x86-64-linux / x86-64-windows；保持 stage2·stage3 自举固定点与参考差分。
3. 上述完成并通过 M2 gate 前，不宣布 2.0 正式版；语言增量（SPEC_2.0_DELTA）仍在 M3 推进。

## 10. M1 进展（2026-12-26）

### 10.1 H 词法分析器（已完成并与 C++ 参考逐 token 对齐）

- 新增 `selfhost/src/token.hydro`：完整 77 个 `TokKind`（顺序/名称与 `src/lexer.hpp` 一致）、`Token`、`LexError`、`LexResult`（`Option<LexError>`）。
- 新增 `selfhost/src/lexer.hydro`：按 `src/lexer.cpp` 逐条移植的 `tokenize(source: String) -> LexResult`；覆盖完整关键字/运算符/标点、`line`/`col` 跟踪、`//` 与嵌套 `/* */` 注释、十进制/`0x`/`0b`/`0o` 整数与下划线、十进制浮点/指数与范围错误、字符串转义（`\n\t\r\0\\\"\'`、`\xHH`、`\u{...}` 及 UTF-8 编码）、整数范围（十进制有符号 64 位；二/八/十六进制无符号 64 位回绕）、首个词法错误定位与消息。
- H 自身限制的处理：完整 token dump/text 以 H `String` 字节直出；`\xHH`/`\u` 通过 256 字节 `BYTE_CHARS` 查表构造任意字节；浮点解析使用 `String.parse_float() -> Option<Float>`（避免 `float()` 越界 panic，范围判定与 C++ `std::stod` 在本项目边界样例上一致）；整数用带溢出检查的手工累积（避免依赖有符号解析差异）。
- 新增 `selfhost/src/lexer_dump.hydro`（读文件参数→规范 token 流输出）与 `tests/selfhost/token_dump.cpp`（C++ oracle，直接链接 `src/lexer.cpp`）；新增 `tests/selfhost/run_lexer_checks.py`。
- 验证（2026-12-26，aarch64-linux，`build/hydrogen` 1.2.0）：`python3 tests/selfhost/run_lexer_checks.py` → **21 passed / 0 failed**：`tests/`、`examples/`、`stdlib/`、`selfhost/` 共 **853/853** 个 `.hydro` 文件 token dump 逐字节一致；**20/20** 合成边界（全运算符、转义/Unicode/NUL、数值基数/下划线/64 位边界、浮点正常/越界/下溢、嵌套注释、未终止字符串/注释、非法转义、非法字符、空文件）一致；`hydrogen fmt --check selfhost/src` 通过。

### 10.2 H 诊断分类与 JSON（已完成并与 C++ 参考逐字节对齐）

- 新增 `selfhost/src/diag.hydro`：`DiagnosticInfo`；`json_escape`（`" \ \n \r \t` 与全部 0x01–0x1F 控制字节 `\u00xx`；NUL 截断语义与 C++ `CompileError::what()` 一致）；`classify_diagnostic` 完整移植 `src/common.cpp`（32 个 H0xxx 码、`x64/native backend:` 前缀、所有 hasSub/startsWith 分支及顺序）；`title_for_code`（`src/explain.hpp` 标题表）；`short_help_for_code`；`format_diagnostic_json`（字段顺序/转义/line·column clamp 与 `formatDiagnosticJson` 一致）。
- 新增 `selfhost/src/diag_dump.hydro`、`tests/selfhost/diag_dump.cpp`（链接 `src/common.cpp` 的 C++ oracle）与 `tests/selfhost/run_diag_checks.py`。
- 验证（2026-12-26，aarch64-linux，`build/hydrogen` 1.2.0）：`python3 tests/selfhost/run_diag_checks.py` → **1 passed / 0 failed，375 条消息**：373 条精选 + `tests/compile_fail/*.err` 实际错误子串 + 全控制字节（含 NUL 截断）与引号/反斜杠/Unicode 源行，H JSON 输出与 C++ oracle 逐字节一致。

### 10.3 H 解析器与 AST（已完成；parse-only 与 C++ 参考逐字节对齐）

- 新增 `selfhost/src/ast.hydro`（399 行）：扁平 AST arena（节点 id≥1、0=none；32 slots/node：slot0=kind、slot1=line、slot2=col、其余 payload）；列表为 NK_LIST 链（构建时前插、结束时逆转为源码顺序）；NK_PAIR/NK_ARM/NK_TYPE_PARAM/NK_PARAM/NK_STRUCT_FIELD/... 专用节点；字符串与 Float 分别存 `ParseOutcome.strings`（下标 0=""）与 `floats` 侧表，节点存索引；根节点 `NK_PROGRAM`（`PROG_*` 槽位按类别）。
- 新增 `selfhost/src/parser.hydro`（2649 行）：完整移植 C++ `src/parser.cpp`：全部顶层声明（fn/extern/struct/enum/impl/trait/const/type/import/test 与属性 `#[repr/panic_handler/global_allocator/link_name]`）、类型（named/function/dyn/projection/pointer/泛型参数/`::<...>`）、模式（通配/绑定/字面量/枚举/or/Int 范围/结构体/数组/`..rest`）、表达式全部优先级/后缀（call/method/field/index/struct init/map/set/array/block/if/if-let/match/lambda/range/`?`/赋值/复合赋值）、语句与块（let/var/return/break/continue/while/while-let/for/loop/块表达式）、行敏感规则（`last_line`/`expr_continue`/`expr_nesting`）、类型上下文 `<<`·`>>` 拆分、嵌套深度限制 256、错误消息/位置完全对齐。解析状态用本地 struct + `addr_of_mut` 的 `*mut ParserState`；错误以 `Result<_, ParseErr>` + `?` 传播；`ParseOutcome` 含 ok/err_line/err_col/err_message/root/arena/arena_cap/tokens/strings/floats 与 `free_parse_outcome`。
- 新增 `selfhost/src/parse_dump.hydro`（287 行；读文件参数，输出 `OK\n` 或 `ERR\t<line>\t<col>\t<message>\n`；内嵌 `test "ast layout and traversal"` 自测约 50 断言）与 `tests/selfhost/run_parser_checks.py`、`tests/selfhost/parse_only.cpp`。
- 验证（2026-12-26，aarch64-linux，`build/hydrogen` 1.2.0）：`python3 tests/selfhost/run_parser_checks.py` → **4 passed / 0 failed**：**28/28** 合成有效/错误语法用例 + **858/858** 当前 `.hydro` 语料（tests/examples/stdlib/selfhost）与 C++ parse-only oracle 输出逐字节一致；`./build/hydrogen test selfhost/src/parse_dump.hydro` → **1 passed / 0 failed**（AST 节点/列表/类型/模式/表达式/if-let·while-let 脱糖/`<<`/`>>` 拆分/float 侧表/错误位置）；`hydrogen fmt --check selfhost/src` 通过。
- 已知边界（供 sema 使用）：`ParseOutcome.tokens` 保留 lexer 原始 token（`<<`/`>>` 用虚拟拆分标志，不在 token 表原地改写）；C++ AST 中由 sema 填充的语义字段（type/ref_kind/enum_def 等）不在解析产物中；单 `ParseOutcome` 预留 262144 节点×32 slots×8B=64 MiB `raw_alloc`（sticky 关闭 GC，当前语料远未用尽；耗尽报 `internal error: AST arena exhausted`）。后续可下调/按需增长以降低内存。

### 10.4 AST 结构差分、parser fuzz 与驱动硬化（已完成）

- 新增 `tests/selfhost/ast_dump.cpp`（693 行；C++ Lexer+Parser oracle，规范化输出全部语法 AST 字段：Program 声明类别/顺序、Fn/Struct/Enum/Trait/Impl/Const/TypeAlias/Test/Import、节点 line:col、类型（Named/Function/Dyn/Projection/Pointer/泛型参数/`::`/`<<`/`>>` 拆分）、Pattern 全字段（通配/绑定/字面量/枚举/or/Int 范围/结构体/数组 rest/重复 rest）、Expr/Stmt/Block/MatchArm/Lambda/属性 hooks/link_name/字面量转义（NUL/Unicode 逐字节））。
- 新增 `selfhost/src/ast_dump.hydro`（1078 行；从 H AST arena 输出逐字节相同格式；错误输出 `ERR<TAB>line<TAB>col<TAB>message`，成功首行 `PROGRAM`）。
- 新增 `tests/selfhost/run_ast_checks.py`（330 行；构建双方、逐字节比较、失败自动保留 work dir 与 mismatches.txt、可 `--skip-corpus/--filter/--keep-work/--compiler/--timeout`）。
- **验证（2026-12-26，aarch64-linux，`build/hydrogen` 1.2.0）**：`python3 tests/selfhost/run_ast_checks.py` → **4 passed / 0 failed**：**82/82** 合成 AST 用例 + **862/862** `.hydro` 语料（tests/examples/stdlib/selfhost）dump 逐字节一致；注入漂移自测（故意改 `PT_HAS_REST`）可检出并定位源码行；`run_parser_checks.py` 回归 28/28 + 862/862。
- 新增 `tests/selfhost/run_fuzz_checks.py`：确定性变异（截断/删除/token 与原始字节插入/替换/行复制交换），对比 H parse_dump 与 C++ parse-only。实测 **1000 passed / 0 failed（seed=1，300 为默认）**；发现并修复 NUL 字符错误消息的 C-string 截断差异（`parse_dump`/`lexer_dump` 现用 `truncate_nul`，与 C++ `what()`/诊断输出一致）。
- 驱动性能/健壮性：`lexer_dump` 从 `Array<String>.join("")` 改为逐行输出，避免 H `join` 的 O(n²)（在 31k token 的 `parser.hydro` 上 **30.9s → 0.06s**）；`lexer` 差分回归 **21 passed / 0 failed**（当前 **862/862** 语料 + 20 边界）；`parse_dump` 回归 **4 passed / 0 failed**（28/28 + 862/862）；`fmt --check selfhost/src` 12 文件通过。

### 10.5 H 类型系统、sema 与 check JSON（M1 前端对齐完成，2026-12-27）

- **新增文件**：
  - `selfhost/src/types.hydro`（1004 行）：类型 arena、字符串 interner、类型构造/打印、`unify`、类型模式匹配、类型变量替换。
  - `selfhost/src/sema.hydro`（11554 行）：真实 H 语义分析实现：类型解析/别名/递归值类型与 `Set` 校验；内建 `Option`/`Result`/`IterPair`/`Indexed`/`Allocator`；trait/impl/关联类型归一化与对象安全、trait impl 签名校验、系统钩子；常量、函数/方法/trait 默认 body、模式检查与穷尽性矩阵、内建函数/方法、unsafe/可变性/循环与逃逸检查等。
  - `selfhost/src/check_dump.hydro`（370 行）：`check` 驱动（多文件 import 递归加载/去重、词法/解析/语义错误 JSON、源码行、退出码）。
  - `tests/selfhost/run_check_checks.py`：构建 H `check_dump` + `run_selfhost_diff.py --skip-run --suite all`；`--full-corpus` 额外差分全部 `.hydro` 语料。
- **根因修复**：H 版原先延迟到 `register_traits` pass1 才创建 trait 关联类型声明记录，早于 `resolve_type_definitions`（struct/enum 字段与 alias 解析），使 `<Wrap as Container>::Item` 在早期解析时误报 `trait 'Container' has no associated type 'Item'`。改为在 `preregister_trait_names` 预创建 assoc records，pass1 复用并保留重复/约束校验顺序（+25/-8 行）。
- **验证（2026-12-27，aarch64-linux，`build/hydrogen` 1.2.1 参考）**：
  - `python3 tests/selfhost/run_check_checks.py` → **330/330** 官方 check 夹具逐字节一致（199 compile_fail + 131 tests/run）。
  - `python3 tests/selfhost/run_check_checks.py --full-corpus` → **330/330 + 862/862** 全部 `.hydro`（tests/examples/stdlib/selfhost）check JSON rc/stdout/stderr 逐字节一致（含 `tests/x64/assoc_types_edges.hydro`）。
  - 另验证 selfhost/src + examples 23/23 一致；`hydrogen fmt --check selfhost/src` 12 文件通过。
- **限制**：`check_dump` 只实现 `check` 的 JSON 诊断路径（未实现 human 格式、hydrogen.toml 项目搜索路径、symlink/dir 输入、`build`/`run`）；语义覆盖全部语料与 selfhost/examples，但不是 C++ `src/sema.cpp` 的逐行完整移植，语料外极端内建/属性路径可能仍有差异。M1 前端对齐里程碑已达成；后续补 H 后端/运行时、自举 gate 与完整 H CLI。

### 10.6 下一步（M2 自举与完整后端）

1. 扩展已完成 H 垂直切片（见 §11）到 String/Array/struct/enum/match、方法/泛型/闭包/GC 等完整语言面。
2. stage0→stage1→stage2 自编译、stage2==stage3 与全量门禁；随后 x86_64-linux/Windows 与工具链/CLI（human 诊断、项目模式、fmt/doc 等）。
3. 按 `2.0_PLAN.md` §11 持续小版本发布（M1 `1.3.0`、M2 切片 `1.4.0` 等）。

## 11. M2 早期垂直切片：H 原生编译器 `hc`（2026-12-27；通用数组/内建方法/const/import）

- **交付文件**：`selfhost/src/a64.hydro`（500 行）、`hc_rt.hydro`（848 行：print/str、数组 `arr_new/clone/get/set/push/pop`、字符串 `str_concat/eq/cmp/i64_to_str/bool_to_str/find_from/slice/index/to_lower/repeat`、64 MiB bump 堆/panic 桩）、`hc.hydro`（7061 行：驱动、多文件 loader、const 求值器、用户类型元数据、interned 类型/数组表、子集类型检查、栈机式代码生成）；`tests/selfhost/run_hc_checks.py`（270 行）与 `tests/selfhost/hc/` 80 个根夹具 + 9 个 import helper + 2 个 examples 金标。
- **端到端能力**：`./build/hydrogen build selfhost/src/hc.hydro -o /tmp/hc_h`；`/tmp/hc_h <in.hydro> -o <out>` 或 `hc_h build ...` 生成静态 aarch64-linux ELF64（仅 `write`/`exit_group`/`mmap`，无 libc/外部工具）；`hc` 消费 H lexer/parser AST。
  - **基础**：Int/Bool 参数/返回、`let/var`、作用域/不可变检查、复合赋值、算术/比较/逻辑短路/位运算/一元运算、`if/else`、`while`/`loop`/`for`、`break/continue/return`、块表达式、直接调用/递归/互递归、8 参数调用、`exit(n)`、`main()->Int`/Unit、`print/eprint/println/eprintln`、除零/模零/移位越界 panic。
  - **String**：字面量/参数/返回/局部/标注；长度前缀只读数据；不可变值共享；`+`/`+=`；比较；`str(Int/Bool/String)`、`len(s)`、`s.len()`；动态 `{}` 格式化；**内建方法** `.slice(start,end)`（参考钳制语义）、`.contains`/`.starts_with`/`.ends_with`（空/NUL/UTF-8）、`.split(delim)`（逐字节、尾随空段）、`.replace(old,new)`、`.repeat(n)`（负数 panic）、`.to_lower()`（ASCII）、`s[i]` 单字节 String（越界 panic）；特定 panic 文本/退出 101 与参考一致。
  - **for 范围**：`for i in a..b` / `a..=b`；真实 `examples/fib.hydro`、`examples/fizzbuzz.hydro` 输出/退出与参考一致。
  - **通用 Array<T>**：元素支持 Int/Bool/String/struct/enum/Option/Result/嵌套 Array（递归数组值类型拒绝）；任意深度带标注空数组、字面量推断/期望类型传播；索引读/写/复合（嵌套字段/索引链）；`len`/`.len()`、`push`、`pop -> Option<T>`（空 None）、`for x in a` 值迭代、越界 panic；**深度值语义**（构造/初始化/赋值/传参/返回/模式绑定/unwrap/`?`/push/pop/slice/索引写均递归克隆；副本修改隔离；String 共享不可变字节）；`slice(start,end)` 深拷贝+参考钳制；`contains` 结构相等（数组/struct/enum/Option/Result 递归）；`join(sep)` 对 `Array<String>`。
  - **match/if let/while let**：标量字面量/绑定/`Option::Some/None`/`Result::Ok/Err`/嵌套变体/or/Int 范围/守卫。
  - **Option/Result + `?`**：堆盒、值语义、`is_some/is_none/is_ok/is_err/unwrap/unwrap_err/unwrap_or`、unwrap panic、`?` 提前传播。
  - **用户 struct/enum**：字段读写/复合、任意字段顺序字面量、单元/元组变体构造、递归值类型拒绝、前向引用、结构/枚举模式、值语义深拷贝；enum 结构体变体受参考解析器限制（用元组变体携带 struct）。
  - **top-level const 与 import**：Int/Bool/String/表达式/跨文件常量编译期求值/循环检测/内联；相对路径递归 import/去重/扁平命名空间/跨文件重名检测/循环拒绝/错误 file:line 映射。
- **验证（2026-12-27，aarch64-linux，stage0 `build/hydrogen` 1.2.0）**：`python3 tests/selfhost/run_hc_checks.py` → **414 passed / 0 failed**（80 根夹具 + 2 examples × 参考构建/运行/hc 编译/严格 ELF/输出退出码/`build` 拼写）；`fmt --check selfhost/src tests/selfhost/hc` 104 文件通过；新增夹具后 M1 全语料 **954/954**（lexer 21/21、parser 4/4、AST 4/4、check 330+954）；`tests/run_tests.py` 618/618；8 个新夹具覆盖聚合/嵌套数组、深拷贝、数组/字符串方法、越界/索引/负 repeat panic。
- **限制**：64 MiB bump 堆**无 GC/不释放**；数组元素 8 字节槽（指针/标量），无引用/压缩；`Array<*mut T>` 需后续 unsafe 指针类型；无数组/结构体/枚举/Option/Result 的 `==`/排序（`contains` 内置结构相等除外）；无整体打印/格式化；无 String `for` 字节迭代、`trim`/`to_upper`/`parse_int`/`parse_float`/`chars`；无 Array `is_empty`/`insert`/`remove`/`clear`/`reverse`/`sort`/`first`/`last`/`map`/`filter`/`reduce`/`any`/`all`/`find`；无 Float/casts/unsafe/裸指针/raw_alloc/raw_free/线程/FFI；无 impl 方法/`self`/静态关联、泛型/trait/闭包、Map/Set/type alias；无编译期穷尽性/不可达诊断（未穷尽 match 运行期陷阱）；import 循环拒绝（参考容忍）；所有文件解析两遍；类型检查为 hc 自带子集检查器（未接入 H `run_sema` 语义表）；可执行位 best-effort `exec("chmod", ...)`。
- **自编译缺口探针**：`token.hydro` 当前仅缺 Float（字段 `float_value`）；`lexer.hydro` 需 Float/float 字面量、`int(c)`/`String.parse_float()`；`ast.hydro` 下一步需 `unsafe fn`/裸指针/`raw_alloc`；`parser/sema/hc` 还需 raw 指针/指针字段/`Array<*mut T>`、Float、GC/运行时内建、聚合打印/相等、AST 节点上限与两遍解析性能。
- **下一步**：unsafe/裸指针/`*mut T`/casts/`addr_of*`/`raw_alloc`/`raw_free`/`read`/`write`/volatile；Float；聚合整体打印/相等；GC/堆回收；type alias/impl 方法/泛型/trait/闭包/Map/Set；运行时内建；自编译与 M2 gate；随后 x86_64/Windows 与 2.0 语言增量。
