# 自举架构与实施计划（2.0）

> 状态：**M0 + 2.0 MVP-0 + M1 前端对齐 + M2 自举/完整前端/泛型/traits/dyn Trait/线程/atomics 与同步原语/通用 const/数组模式/Never/Map/Set/Iterator/Box/格式化/闭包/impl（2027-01-01；1.4.19 已发布）**。已落地：H 低层自举种子 `selfhost/hsc.hydro`；完整 H 前端（1414 文件语料：词法 21/21、parser 4/4、AST 4/4、check 官方 338/338 + 全语料 1414/1414 逐字节一致）；**M2 H 原生编译器 `hc`**（`hc.hydro` 32579 + `hc_layout.hydro` 269 + `hc_layout_patch.hydro` 35 + `hc_tcp_src.hydro` 2 + `hc_host_src.hydro` 2 + `a64.hydro` 745 + `hc_rt.hydro` 2670 + `hc_runtime_src.hydro` 35 行/209.1KB；216 正 .hydro 夹具 + helpers + 312 负 .hydro 夹具 + 2 examples；`run_hc_checks.py` **1725/1725**；Float/String/通用 Array/方法/match/Option/Result/`?`/struct/enum/**通用 lazy const（Float/PI、Array/Map/Set/Box/struct/enum/Option/Result、函数值/闭包、Channel/JoinHandle）**/import/unsafe 裸指针/raw_alloc/运行时 I/O 内建/GC/>8 参数/Array.sort/impl 固有方法/`self`/静态关联函数/type alias/闭包/函数类型与函数值/高阶调用/组合子/Box<T>/聚合格式化/format/assert/read_line/常用方法/泛型函数/结构体/枚举/泛型 impl 与泛型方法单态化/Map<K,V>/Set<T>/Iterator<T> 与适配器/for-in/IterPair/Indexed/**数组模式（rest/嵌套/泛型/穷尽性）**/静态 traits/trait impl/default 方法/泛型约束/关联类型与投影/dyn Trait 对象/**Never/if-let-else**/spawn/JoinHandle/Channel<T>/Atomic*/Ordering/fence/Mutex/RwLock/Condvar/Once/now_ms/monotonic_ms/clock/bootstrap `raw_alloc_keepgc`）：**自编译 fixpoint 成立**（**fix1==fix2==fix3 3,000,473 B、sha256 `f4d8bd05c0126706d3bfe4918c30113a003b8d65a91135c0a64d86e1e2f6e74b`**；v1.4.18 bootstrap `hc-boot-1418`（ccf3fb99）→ fix1==fix2==fix3 f4d8bd05 3,000,473 B（106/105/105s）；v1.4.12 固定种子门禁 hc_h1 4db9e6f4 3,000,577 B）；**完整 H 前端 `check_dump.hydro` 1,976,219 B、sha256 `0fb5dbe00e965a99645a8142c557e1b02af1640b95809e427897f74f8b45f9c7`（stage0/stage1 产物一致，官方 338/338 + 全语料 1414/1414 逐字节一致；因 H sema 注册 ProcessOutput/宿主内建而较 1.4.17 增大）**；CI 门禁使用 v1.4.12 H bootstrap 资产（1.4.15 首次 run 52980993350 因 const_channel 夹具竞态 1537/1538，夹具改为先 join 再 recv（`2460482`）后复跑 run 52981525029 通过；1.4.15 发布 `hc-aarch64-linux` 2,686,641 B `ff0b7f19…`）。M1 完成、M2 自举/完整前端/泛型/集合/迭代器/静态 traits/dyn Trait/线程与 Channel/atomics 与同步/通用 const/数组模式/Never 已达成；完整 tests/run 调查 **142/142 通过、0 mismatch**；CLI 差分 **29/34**（剩余 MCP/LSP 4 项与 x86_64 build）；M2 全量门禁/1.5.0、剩余语言面（const dyn、泛型 trait、显式类型实参、const 泛型、用户 Iterator、基础 async、lock poisoning/AtomicI*/AtomicPtr/timed wait；H 侧待移植 M3 的 where/supertrait/关联类型默认值/struct·enum 泛型 bound/impl Trait 参数）、H CLI 阶段 2b/3（test-mode/项目依赖/lock/[ffi]/searchPaths/完整 fmt·doc·explain/tour、MCP/LSP；task-91 → task-89）、x86_64/Windows 与 M3 2.0 语言增量待做。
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
    a64.hydro              H 手写 AArch64 整数/浮点编码、分支 fixup、数据池/ELF64 构建（601 行）
    hc_rt.hydro            H 垂直切片内嵌运行时（print/str/数组/字符串/Float fmod/raw_alloc/raw_free/256MiB 保守标记-清扫 GC/堆/panic；1787 行）
    hc_runtime_src.hydro   嵌入到每个目标程序的 H 运行时辅助源（%.15g Float 格式化、精确 parse_float/parse_int、syscall 文件/exec 包装等；12 行/34.3 KB）
    hc.hydro               H 原生编译器：解析 AST + 类型检查 + 栈机式代码生成 + 运行时 I/O/GC 集成（9597 行；已自编译 stage1==stage2==stage3）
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
  run_check_checks.py      M1 check 驱动构建 + 330 夹具/全语料 975 check JSON 差分
  run_hc_checks.py         M2 垂直切片：H hc 与 C++ 参考编译/运行 95 个根夹具 + 2 个 examples（514 项；含 GC/I/O/import helpers）
  hc/                      95 个 M2 根夹具 + 9 个 helper + 2 个真实 examples 金标（.hydro/.out/.exit/.err）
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
| **M1 — H 前端对齐（进行中）** | H 实现诊断/词法/语法/AST/类型/sema 与 CLI `check`（及可选的 `fmt`/`doc`）；`selfhost/src/` 由 stage0 构建 | 对全部 `tests/compile_fail/*.hydro` 与 `tests/run/*.hydro` 的 `check --message-format=json` 与 C++ 参考逐字节一致（或差异全部有明确记录/已修复）；LSP/编辑器可用前端库 roadmap。**已完成词法**（975/975 语料 + 20 边界 token 差分 21/21）、**诊断分类/JSON**（375 消息一致）、**解析器 + AST**（2649 行；28/28 合成 + 975/975 语料 parse-only 一致；AST 自测通过）、**AST 结构差分**（82/82 合成 + 975/975 语料逐字节一致）、**parser fuzz**（1000/1000 一致）、**类型/sema + check JSON**（types 1004 + sema 11554 + check_dump 370 行；官方 **330/330** + 全语料 **975/975** check 输出逐字节一致）——M1 前端对齐完成；**M2 自举达成**（`hc.hydro` 经 hc 编译链 stage1==stage2==stage3 逐字节一致；`run_hc_checks.py` **514/514**，含真实 examples/fib+fizzbuzz） |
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

## 11. M2 H 原生编译器 `hc`：已完整自编译（2026-12-27）

- **交付文件**：`selfhost/src/a64.hydro`（601 行：整数/浮点/位操作 AArch64 编码、分支 fixup、数据池/ELF64）、`hc_rt.hydro`（1787 行：print/str、字符串/数组/Float fmod、**256 MiB 保守标记-清扫 GC + 空闲链表/合并/大小类**、`raw_alloc`/`raw_free`（独立 mmap）、panic 桩、`hc_rt_str_from_buf`）、`hc_runtime_src.hydro`（12 行/34.3 KB：嵌入目标程序的 syscall-only H 运行时辅助源：精确 Float 格式化/解析、`args/env/read_file/write_file/exec` 包装）、`hc.hydro`（28401 行：驱动、多文件 loader、const 求值器、General 类型表（Int/Bool/Float/String/Array/struct/enum/Option/Result/指针）、unsafe 上下文、栈机式代码生成、I/O 内建、GC 运行时发射）；`tests/selfhost/run_hc_checks.py`（含 `.args`/`.env` sidecar）、`tests/selfhost/hc/` 95 个根夹具 + 9 个 helper + 2 个 examples。
- **端到端能力**：`./build/hydrogen build selfhost/src/hc.hydro -o /tmp/hc_h`；`/tmp/hc_h <in.hydro> -o <out>` 或 `hc_h build ...` 生成静态 aarch64-linux ELF64（`write`/`exit_group`/`mmap`/`munmap` 系统调用，无 libc/外部工具）；`hc` 消费 H lexer/parser AST。
  - **基础/控制流**：Int/Bool/Float/String 参数/返回、`let/var`、作用域/不可变检查、复合赋值、算术/比较/逻辑短路/位运算/一元运算、`if/else`、`while`/`loop`/`for`、`break/continue/return`、块表达式、直接调用/递归/互递归、8 参数调用、`exit(n)`、`main()->Int`/Unit、`print/eprint/println/eprintln`、`panic(String)`、除零/模零/移位越界/转换越界/负 repeat/负 filled_array panic 与参考文本一致。
  - **Float**：64 位 IEEE 8 字节槽/精确字面量；`+ - * / %`（fmod）、一元 `-`、比较/复合赋值；聚合内与指针；`to_int`/`to_float`；`str`/`{}` 按参考 `%.15g` 精确格式化（随机 324 位型 + 120 字面量验证）；`int`/`float`/`abs`/`min`/`max`/`sqrt`/`floor`/`ceil`/`round`/`pow`（整数与 0.5 指数）；`String.parse_int`/`parse_float`（精确十进制大整数舍入、十六进制、inf/nan、None 规则）；数组/struct/enum/Option/Result `==`/`!=` 结构相等。
  - **String/通用数组/方法**：`+`/`+=`/比较、`str`/`len`、`.slice`（钳制）、`.contains`/`.starts_with`/`.ends_with`、`.split`、`.replace`、`.repeat`（负数 panic）、`.to_lower`、`s[i]`；`Array<T>`（Int/Bool/Float/String/struct/enum/Option/Result/嵌套 Array/指针）字面量/空数组/推断/期望传播、索引读写复合、push/pop（->Option）、for-in、slice、contains、join；深拷贝值语义与副本隔离。
  - **match/错误处理/结构类型/import**：`match`（字面量/绑定/Option::Some/None/Result::Ok/Err/嵌套/or/范围/守卫）、`if let`/`while let`、Option/Result 方法/unwrap panic/`?`；struct/enum 字段读写复合、任意顺序字面量、单元/元组变体、前向引用/递归值类型拒绝、结构/枚举/指针模式；const（Int/Bool/String/表达式/跨文件）；import（递归/去重/扁平命名空间/跨文件重名/循环拒绝/行号映射）。
  - **unsafe/裸指针/raw**：`*mut T`/`*const T`、`unsafe fn`/`unsafe {}` 上下文检查、`addr_of`/`addr_of_mut`（局部/字段/数组元素/解引用 place）、`*p` 读写/复合、`(*p).field`、casts（指针<->指针/Int、`raw_alloc` `*mut Bool`）、指针 `==`/`!=`/`is_null`/`add`/`sub`/`offset`/`byte_add`/`byte_sub`/`read`/`write`/volatile 别名、`*mut Bool` 原始字节视图、`raw_alloc`（直接 mmap、16 字节对齐、零初始化、<=0 null）/`raw_free`（munmap 页取整）。
  - **任意参数数量与 Array.sort（2026-12-27 新增）**：参数 0..7 仍走 x0..x7 快路径；第 8 个起调用方左到右求值入帧临时槽，逆序压 16 字节栈槽（`[sp]=arg8` 等，保持 16 字节对齐，压栈到调用间不分配/GC），被调方从 `[x29+16+16*(i-8)]` 读入并先于复合克隆载入全部参数；无 `HC_MAX_PARAMS` 上限（受帧 65535B 限制），9–16 参数/递归/互递归/嵌套调用/混合聚合值语义与 GC 均验证。`Array.sort()`：原地升序、返回 Unit、要求可变 receiver；仅 Int/Float/String（Bool 与参考语义一样拒绝并报 `sort() requires Int, Float, or String elements, found Bool`）；Int 有符号升序、Float 参考比较器（-0.0/NaN 可见行为）、String 无符号字节字典序；三种编译期特化堆排运行时助手，不分配/不 GC；空/单元素 no-op。
  - **运行时 I/O 与内建**：`args()`（真实 argv，含 argv0）、`env(name)`（envp 查 `NAME=` -> Option<String>）、`read_file(path)`（openat/read，NUL/二进制/大文件/目录/缺失错误文本）、`write_file(path, bytes) -> Result<Unit,String>`（0666/umask，NUL/二进制，Unit payload 支持）、`exec(cmd, args)`（PATH 查找/绝对路径/argv/stderr 继承/env 继承/捕获 stdout/退出码/信号错误文本，pipe2+clone+dup3+execve+wait4）、`filled_array(value, n)`（泛型深拷贝数组，负数 panic）；`read_line`/`assert` 未实现。
  - **GC/值堆**：固定 256 MiB 托管堆 + 16 MiB 位图/元数据 + 64 MiB 标记栈；16 字节块头（chunk+16 用户指针，String 数据 chunk+24、length 仍在 `[ptr-8]`，数组/struct/box 相对 returned pointer 不变）；保守标记-清扫（栈 `[SP, initial SP x21)` + 寄存器现场/慢路径保存 `x3..x16,x0..x18,x29,x30`）；块起始/标记位图 + 内部指针定位到含块；不移动；大小类空闲链表（<=4KiB 精确 16B 类、4KiB 桶到 16MiB、>16MiB 首适配）+ 相邻空闲合并 + 大块切分；首次阈值 8MiB，清扫后 `max(8MiB, 2*live)`；真实 live 超限才 `panic: out of memory`；`raw_alloc` 区域不被扫描/移动/回收。GC 探针验证 138 次回收、阶段2最大 live≈50.4MB；修复 3 个分配器/清扫 bug（清空空闲表循环、take_free 起始字、4KiB 放大）并通过 57+ 次 GC 的链表/位图/环/范围校验。
- **验证（2026-12-27，aarch64-linux，stage0 `build/hydrogen` 1.2.0）**：`python3 tests/selfhost/run_hc_checks.py` → **1623 passed / 0 failed**（203 正夹具 + helpers + 301 负夹具 + 2 examples × 参考构建/运行/hc 编译/严格 ELF/输出退出码/`build` 拼写；新增 many_params、many_params_gc、array_sort 夹具）；`fmt --check selfhost/src tests/selfhost/hc` 523 文件通过（全仓 1377）；M1 全语料 **1373/1373**（lexer 21/21、parser 4/4、AST 4/4、check 330+1373）；`tests/run_tests.py` 618/618；参考探针（2MB 文件、/dev/full、缺失/目录、exec echo/false/信号/缺失/路径/继承、filled_array 负数、>8 参数、sort 各类元素/负例等）与参考文本一致。
- **完整 H 前端由 hc 编译（2026-12-27 更新）**：`/tmp/hc_h selfhost/src/check_dump.hydro -o /tmp/check_h_hc` rc=0、**1,968,987 B、sha256 `9fb9d5359e276e4fe84eba15bec0a0cecd8e37e6b323de295e78a2e0daebc570`**（1.4.12 keepgc 后保持）；stage0/stage1 同一 sha256；两者官方 check 夹具 **330/330**、全 1252 文件语料 check JSON（rc/stdout/stderr 逐字节 vs 参考）**1215/1215、0 failed、37.3–37.8s**；stage0 hc_h 编译 check_dump 45.25s（参考 GC 保持开启，较旧 sticky-off 慢但内存低）、stage1 hc 37.57s。
- **impl 固有方法/`self`/静态关联函数与 type alias（2026-12-27 新增）**：`impl Type { fn m(self,...) ...; fn new(...) ... }`（用户 struct/enum，目标可为别名；首参 `self` 隐式 slot 0、类型=目标类型；方法/静态函数共享函数表但按类型解析；trait/泛型 impl/泛型方法/内建类型 impl/`Self` 明确拒绝）；`self` 值语义深拷贝、只读（`self.x=`/`self.nums.push` 拒绝）、可在 `match self`/字段/方法链/返回中使用；静态 `Type::new` 与实例 `x.m()` 分离，错误调用拒绝；接收者表达式（局部/字段/元素/字面量/构造器/方法链/if/match/block/`?`/cast/解引用）AST 类型推断；>8 总参数（含 self）沿栈 ABI；无需新运行时/GC 改动。`type Alias = ...` 支持原始类型/Array/Option/Result/指针/struct/enum/Unit、链式/前向引用、字段/参数/返回/const/构造器/模式/`Type::static`/`impl Alias`；循环/重名/保留字/未知目标诊断；import 可见。新增 4 个正夹具（impl_methods/impl_gc/type_alias/impl_imports）+ `_impl_lib` helper + 10 个负夹具（`negative/`，.needle 诊断匹配）；`run_hc_checks.py` 增加负夹具差分段（569=529+20+20）。
- **闭包/函数类型/函数值与组合子（2026-12-27 新增）**：函数类型 `fn(T,...) -> R` 与裸 `(T,...) -> R`（别名/参数/返回/字段/枚举/数组/Option/Result/指针），函数值 8 字节 GC 块 `[code_addr, captures...]`；顶层函数名作值、闭包 `|x: T| ...`/`|| ...`/块体、零/多参、显式/期望类型推断、返回类型推断、嵌套/返回闭包、方法内 `self` 捕获、unsafe 继承、循环/`break`/`continue`/match/`?`；按值捕获只读（写/`addr_of` 拒绝）、复合捕获创建时深克隆、返回闭包结果深拷贝、捕获环境 GC 保守扫描；间接调用隐藏 `x8` 环境指针、保持 x0..x7 + >8 栈参数 ABI、`blr`；通过变量/参数/字段（`v.field(args)`）/数组元素/返回值/立即调用/Option/Result/枚举载荷调用；顶层直接调用不变；unsafe/静态方法/内建函数作值拒绝。组合子：`Option.map/and_then`、`Result.map/map_err`、`Array.map/filter/reduce/any/all/find`（回调可为闭包/顶层函数值/字段函数/数组元素；无注解 lambda 参数按期望类型推断；回调 Eva 只求值一次、空数组仍求值回调、any/all/find 短路、复合元素深拷贝、reduce 返回克隆的初值）；`unwrap_or` 既有。新增 5 正夹具（closures/fn_values/closure_methods/closures_gc/combinators）+ 16 负夹具（捕获可变/捕获 push/捕获 addr_of/捕获 self/缺类型/重复参数/arity/函数值类型调用/非函数调用/回调类型/回调返回/unsafe/static fn 值/递归闭包等）；`run_hc_checks.py` 626（569 + 5×5 + 16×2）。
- **Box/聚合格式化/format/assert/read_line 与常用方法（2026-12-27 新增）**：内置 `Box<T>`（`Box::new/get/set`、深克隆值语义、经 Box 的递归值类型、相等/格式化/GC 描述符；Box 常量仍不支持）；聚合 `str`/`{}` 精确参考格式（Array/struct/enum/Option/Result/Unit/Box、嵌套、String、不可打印函数值 `<unprintable>`）；`format(fmt,args...)`（字面量编译期校验、动态运行时解析/panic、`{{`/`}}`）；`assert(cond[,msg])`（msg 仅失败求值、默认 `assertion failed`、exit 101）；`read_line()`（`Option<String>`，仅剥 LF、保留 CR、EOF/空行/长行语义，夹具 `.in` 支持）；参考支持方法：Array `is_empty/first/last/reverse/clear/insert/remove`、String `is_empty/trim/to_upper/chars`、Option/Result `expect`；新增 14 正夹具 + 29 负夹具（总计 128 正 + 55 负；`run_hc_checks.py` 754=626+14×5+29×2=626+70+58=754）。`check_dump` 由参考构建 hc 编译为 **1,968,723 B、sha256 `6a8862b8…`**，stage1 fixpoint hc 构建产物逐字节一致；官方 330/330 + 全语料 1057/1057 check JSON 一致。
- **泛型单态化（2026-12-27 新增）**：泛型函数（多类型参数、递归/互递归、泛型调用泛型、Array/Option/Result/Box/指针/函数类型、闭包/高阶回调、泛型函数值期望上下文、单态化缓存、嵌套上限 32）；泛型 struct/enum（字段/期望/参数/嵌套推导、多类型参数、嵌套泛型、别名到实例、模式匹配、格式化/相等/克隆/描述符/GC、经 Box 的同参递归；直接/增长值递归与多态递归嵌套诊断）；泛型固有 impl/方法（`impl <T> W<T>`、特化 `impl W<Int>`、部分 `impl <T> W<Option<T>>`、泛型方法/静态关联函数、普通类型上的泛型方法、重复方法/接收者/目标匹配/未绑定诊断）；声明期校验（未实例化也检查泛型函数/方法签名体、impl 目标、模板字段/变体）；显式自由调用 `f::<T>(...)` 为 hc 扩展（参考拒绝所有用户显式类型实参），方法 turbofish 同参考 parser 拒绝。新增 4 正夹具（generics_functions/structs_enums/impl_methods/gc_values）+ 24 负夹具（4 个 parser/corpus 边界为 `.hydro.txt`）；`run_hc_checks.py` **822/822**（754+4×5+24×2），fmt 全仓 1085 文件（selfhost/src+tests/selfhost/hc 231），M1 全语料 **1081/1081**。限制：traits/trait impl/trait bounds（trait 声明直接拒绝、未知 trait 报 unknown trait）、dyn Trait/关联类型/where/const 泛型/泛型别名/方法 turbofish 不支持；M1 H 前端对特化 impl 错误接收者诊断与参考不同（作为 `.hydro.txt` 负夹具保留，待前端 follow-up）。
- **Map/Set/Iterator（2026-12-27 新增）**：内建泛型 `Map<K,V>`、`Set<T>`、`Iterator<T>`、`IterPair<A,B>`、`Indexed`；`Set`/`Map` 字面量与 `Set::new()`（推断 + `::<Int>` turbofish；参考无 Map::new/for_each，hc 同样拒绝）；Set 全部方法（insert/remove/contains/len/is_empty/clear/values/iter/into_iter、len(set)、插入顺序、结构相等/NaN、深克隆、`Set([..])` 格式化、非法 key 诊断、递归检查）；Map 全部方法（insert/get/contains_key/remove/clear/keys/values/len/is_empty/iter/into_iter/keys_iter/values_iter、索引读写/复合赋值/字段 lvalue 变异、缺失 key panic、结构相等、格式化、keys 规则、闭包/函数值 value、递归检查）；迭代器源 Array/String/Set/Map/range 的 `.iter()/.into_iter()`（快照），`next`（可变接收者/临时值拒绝）、`collect`、`map/filter/filter_map/fold/reduce/count/any/all/find/skip/take/zip/enumerate`、for-in Iterator、惰性/短路/值语义/闭包/函数值；运行时按源码是否使用集合/迭代器选择附加 collection 扩展（普通程序保持 baseline 运行时）；新增 6 正夹具（collections_set/map/iterator/iterpair_indexed/generics、map_panic）+ 55 负夹具；`run_hc_checks.py` **962/962**（822+6×5+55×2），fmt 292（全仓 1146 文件），M1 全语料 **1142/1142**；上游 collections/iterators_core/map_struct/map_fn/reduce_fn/set_basics/set_generics_iter/infer_literals 8 项匹配参考输出（独立复测 5 项 PASS）。限制：const Set/Map 延后；Array.map 回调返回 Never 未支持；参考无 Map::new/Iterator.for_each。
- **静态 traits/impls/bounds/关联类型（2026-12-27 新增）**：trait 声明/实现（struct/enum/Int/Float/Bool/String/Box<T>）、默认方法/覆盖/Self；泛型约束（fn/方法/impl、多约束、调用/实例化检查）；固有方法/内建/ trait 方法优先级；泛型 impl/方法模板与目标匹配；关联类型（声明/约束/impl 绑定/泛型 impl 绑定、local/qualified/nested/Self 投影、字段/别名/签名、递归/缺失/歧义检查）；trait 声明/impl override/default body 校验（未使用 trait 也校验）；重复/缺失/多余/误用/ trait-as-type/静态 trait 调用诊断；link_name hook 拒绝。`a64.hydro` 改为 32 位 word 代码缓冲 + 原始 string-table 指针，降低自编译峰值 heap，输出 ELF 字节不变。新增 5 正夹具 + 40 负夹具（37 `.hydro` + 3 parser `.hydro.txt`）；`run_hc_checks.py` **1067/1067**（962+5×5+40×2），fmt 全仓 1188（selfhost/src+tests/selfhost/hc 334），M1 全语料 **1184/1184**；上游 trait 运行夹具 12/13 匹配参考（独立复测 12/12 PASS；set_elements 受 const Set 延后影响）；trait 相关 compile_fail needle 30/42 匹配（未匹配主要为 dyn 延后、Allocator/global_allocator hooks、generic impl 提前校验诊断差异）。限制：`dyn Trait` 显式拒绝（`dyn trait objects are not supported in this slice`）、supertraits/泛型 trait 声明/关联类型默认值仍 parser 拒绝、Allocator hooks 未支持。
- **dyn Trait 对象（2026-12-27 新增）**：`dyn Trait` 类型（局部/var/赋值/参数/返回/字段/枚举负载/Array/Option/Result/Map/Set/Box/别名/泛型实参/裸指针/闭包/函数值/嵌套组合）；期望类型驱动的强制转换（深克隆 payload 到 16 字节 GC cell `[vtable,payload]`；同 dyn 恒等；跨 dyn/缺 impl 错误；泛型 bound 与包装 payload）；vtable 按 `(trait, concrete)` 内联 `[type id, clone/eq/str thunks, 方法表]`，动态分发（default/overrides、方法收/返 dyn、Array<dyn>、>8 参数、Float payload、空 trait、多 trait 同名方法、链式 dyn 返回、裸指针接收者、泛型 `T=dyn`）；克隆/描述符 kind 15/GC（16 字节 cell）；dyn-aware collection 运行时扩展仅源码含 dyn 关键字时附加（普通程序与 check_dump 保持 baseline 字节）；相等（不同具体类型 false；同类型可比较则结构相等含嵌套 dyn；不可比较同类型受控 panic `cannot compare trait objects: concrete payload type is not equality-comparable`，exit 101）；格式化（payload 递归、`<unprintable>`、函数字段、嵌套 dyn 于 Map/Set/Box/Array/Option/Result）；对象安全/误用诊断（关联类型、泛型方法、Self 参数/返回/嵌套、未知/非 trait、trait-as-type、coercion、方法可见性、ordering、Map key、impl 目标、接收者变异；诊断位置指向 dyn token）；内建 `__hc_call_addr1/__hc_call_addr2`。新增 4 正夹具（dyn_dispatch/dyn_value_semantics/dyn_eq_panic/dyn_gc_stress）+ 27 负夹具；`run_hc_checks.py` **1141/1141**（1067+4×5+27×2），fmt 365（全仓 1219），M1 全语料 **1215/1215**；上游 dyn 运行夹具 `dyn_trait_basic`/`dyn_trait_advanced`/`dyn_trait_eq_panic` 匹配参考（独立复测 PASS）；13/13 dyn compile_fail needles 匹配；上游 trait 12/13（set_elements 受 const Set 影响）；broader trait/dyn/assoc/allocator compile_fail 39 项匹配 33（剩余 Allocator hooks + generic_trait_method_arg_mismatch 诊断差异）。限制：const dyn 不支持（常量仅 Int/Bool/String；参考接受）；supertraits/泛型 trait 声明/关联类型默认值仍 parser 拒绝；`Channel` 内建未支持致 `dyn_trait_value_semantics` 未编译；Allocator/global_allocator hooks 未支持；`generic_trait_method_arg_mismatch` 因泛型 impl body 提前校验诊断不同。
- **atomics 与同步原语（2026-12-27，1.4.14 新增）**：AtomicBool/AtomicU8/AtomicU16/AtomicU32/AtomicU64/AtomicUsize（8 字节 GC 共享 cell；`new/load/store/swap/compare_exchange(-weak)/fetch_add/sub/and/or/xor`；宽度截断/零扩展/回绕、Bool 0/1、fetch_* 拒绝等）；Ordering 类型/五常量/运行时动态 ordering 诊断/`fence`/`compiler_fence`（DMB ISH/ISHLD/ISHST）；Mutex<T>/MutexGuard<T>（new/lock/try_lock/with/get/set/unlock、自死锁与解锁 panic 文案、聚合 payload 深克隆、`with` panic 持锁）；RwLock<T> 与 RwReadGuard/RwWriteGuard（读写并发/写排他/try_read/try_write/guard get/set/unlock、非法读写与解锁 panic）；Condvar（new/wait/notify_one/notify_all、futex 序列协议 + pred 循环 + 多等待者）；Once（new/call_once/is_done、并发 claim/wait/done、重复调用抑制、初始化 panic 状态）；时间扩展 `now_ms`/`monotonic_ms`/`clock`（lazy epoch 存 GC 元数据尾）+ 既有 `sleep_ms`；原子机码 LDR/LDAR/STLR + LDXR/STXR + DMB ISHLD/ISHST，sync helper 用 TPIDR owner id + futex；原子/同步 cell 为 GC 堆块（8/32/24/16 字节），递归类型经 Mutex/RwLock/guard/Atomic/Ordering 允许；guards/atomic handles 浅拷贝；dyn payload 含 handle 显示 `<unprintable>` 且不可比较；const 含 atomics 拒绝（含推断初始化）；新增 18 正夹具 + 42 负夹具（145 新 fixture 文件，60 `.hydro`）；`run_hc_checks.py` **1437/1437**（1263+18×5+42×2），fmt 462（全仓 1316），M1 语料 **1312/1312**（lexer 21/21、parser 4/4、AST 4/4、check 330+1312）；上游原子/同步 **11/11** 夹具匹配，累计目标运行夹具 **29/29**（11 新 + 既有 thread/channel/iterator/dyn 18）通过，原子/同步 compile_fail **21/21** 匹配；`diag` 375、fuzz 300、run_tests 618/618、tooling 46/46。限制：`#[panic_handler]`/`#[global_allocator]`/内建 `Allocator` trait/hooks 延后；锁 poisoning、timed Condvar wait、AtomicI*/AtomicPtr、wait/wake/fetch_min/max 不在参考面/范围外；`const Channel/JoinHandle` 仍不支持；无类型 `Mutex::new(Option::None)` 沿用既有 Option 推断文案差异；混合多 handles 结构格式化字段选择与参考有差异（直接/单字段嵌套匹配）；线程栈保持映射。
- **线程与 Channel（2026-12-27，1.4.13 新增）**：`spawn(|| ...)`/命名函数值（期望 `fn() -> Unit`，闭包按值捕获）→ `JoinHandle`（可 join 多次、嵌套、放入 Array/Option/Map/Box/struct；worker panic 在 join 时向调用线程重抛，未 join 的 worker panic 静默；main panic `exit_group(101)`；worker 内 `args()`/`env()`/打印/文件 I/O 使用复制的初始栈指针）；`Channel<T>` 内建泛型类型与 `channel()`/`channel(cap)`（期望类型驱动；capacity<=0 panic `channel capacity must be positive`）：`send`/`try_send`/`recv`/`try_recv`/`close`/`is_closed`/`is_empty`/`len`，无界/有界阻塞、FIFO、close 唤醒阻塞收发、closed panic 文案（`send() on a closed channel`/`recv() on a closed empty channel` 等）、共享句柄（拷贝不深克隆，元素 send 时深克隆）、`Channel<Unit>`/函数/`dyn Trait`/`Channel`/`JoinHandle`/聚合与嵌套容器；`sleep_ms` 实现（EINTR 重试；ms<=0 no-op）；运行期真实 `clone(2)`（CLONE_VM|FS|FILES|SIGHAND|THREAD|SYSVSEM|SETTLS）+ 1MiB mmap 线程栈 + `futex(2)` + 线程 exit + `TPIDR_EL0` ThreadState；GC 管理 ThreadState/channel block/node；分配器加 spinlock（共享 bump 高水位存于 GC 元数据尾部），GC 仅在 worker 数 0 时收集、全部 join 后恢复；worker 存活 GC 门控与 post-join GC 压力验证；参考构建 hc_h 条件分支超范围修复（`Array<Bool>` 访问拆小函数 + 提前预热，不改变运行时行为）。新增 16 正夹具 + 21 负夹具（100 新 fixture 文件，37 新 `.hydro`）；`run_hc_checks.py` **1263/1263**（1141+16×5+21×2），fmt 402（全仓 1256），M1 语料 **1252/1252**；上游 12/12 线程/Channel 夹具匹配（含 thread_panic 子串语义）、4/4 `dyn_trait_*`（`dyn_trait_value_semantics` 通过）、13/13 dyn compile_fail；12/12 既有 trait/container 通过（`set_elements` 仍受 const Set 影响）。限制：atomics/Ordering/fence/Mutex/RwLock/Condvar/Once/Allocator hooks 延后；const Channel/JoinHandle 不支持（参考接受）；`now_ms`/`monotonic_ms`/`clock` 未支持；递归 `Channel<Node>` 按当前参考拒绝；线程栈 1MiB 不解除映射（SPEC §11.1/参考）。
- **bootstrap GC keepgc（2026-12-27，1.4.12 新增）**：参考编译器/运行时与 H sema、hc 新增 unsafe 内建 `raw_alloc_keepgc(size: Int) -> *mut Bool`：与 `raw_alloc` 相同的 mmap 原始块语义（16 字节对齐、零初始化、独立于 H 堆/全局分配器、`raw_free` 可释放），但**不设置 `h_gc_disabled`**，保持保守标记-清扫 GC 运行；块本身仍在 GC 区域表之外、不被扫描，因此不得只在其中保存 H 堆值。`parser.hydro`/`types.hydro`/`sema.hydro` 的整数 arena 迁移到 `raw_alloc_keepgc`（64+80+16+4 MiB 等），使参考编译器构建的 stage0 hc_h 在编译 hc.hydro 期间保持参考 GC 开启，内存大幅下降（本机 8GB 与 CI 标准链不再 OOM）；`raw_alloc` 的 sticky 关闭 GC 语义与既有测试保持不变；x64 Linux runtime 同步实现（x86_64-windows 与 `raw_alloc` 一样整体拒绝）；hc 将 `raw_alloc_keepgc` 作为 `raw_alloc` 别名（hc 自身 GC 不因 raw_alloc 关闭）；H check_dump/sema 同步识别该内建，官方 330/330 + 全语料 1215/1215 差分通过；check_dump 二进制因新增诊断字面量变为 1,968,987 B sha `9fb9d535…`（行为/输出不变）。
- **自编译链实测（独立复现，2026-12-27 1.4.13 更新）**：已发布 1.4.12 H bootstrap `hc-aarch64-linux`（2,512,649 B，sha256 `df978b3a…`）→ 当前 `hc.hydro`：**`fix1` 2,559,849 B、sha256 `7b9572aa59c0fed5c86ea1d5da1287ecb19b8bbb49c593b9c978626c194694bf`**（88s 本机独立复测；worker 记录 87.58s）；`fix1` → `fix2` 85.41s 同 sha；官方 `run_hc_frontend_checks.py --compiler /tmp/hbuild1412/hydrogen --hc /tmp/hc-aarch64-linux --with-stage1` 全通过：stage0 check_dump 1,968,987 B `9fb9d535…`（37.60s）、stage1 自编译 86.92s 同 sha、stage1 check_dump 37.11s 同 sha，330+1252 两阶段一致。**参考构建 hc_h 在本机 8GB 编译当前 hc.hydro 于 stage1 自编译 OOM（exit 137，约 2m09；1.4.12 基线同样 OOM）**，因此 CI selfhost gate 改为下载已发布 v1.4.12 `hc-aarch64-linux` 资产作为 H bootstrap（不再用参考构建 hc_h 做 stage1）；参考构建的 hc_h 仍由 CI 的 `run_hc_checks.py` 验证。
- **自编译链实测（2026-12-27 1.4.14 更新）**：v1.4.13 bootstrap `/tmp/hc-boot-1413-check`（2,559,849 B `7b9572aa…`）→ 当前源码 **fix1 2,648,745 B、sha256 `70b45a2b3cfb15271fddc41cf00cc8a9eeeae1f914556611ed5acf9b31d3e282`**（87.31s）；fix1→fix2 87.23s 同 sha；本机独立复测 88s 同 sha。v1.4.12 固定种子 `/tmp/hc-aarch64-linux`（2,512,649 B `df978b3a…`）→ 同 sha 88.25s（CI 兼容）。官方 `--hc /tmp/hc-aarch64-linux --with-stage1` 全通过：stage0/stage1 check_dump 均 1,968,987 B `9fb9d535…`，330+1312 两阶段一致，stage1 自编译 87.50s；worker 用 v1.4.13 种子同样全通过（4m4.6s）。
- **1.4.16 M2 系统/JSON/布局与钩子（2027-01-01 已发布）**：`repr` 感知布局（default/`repr(C)`/`repr(packed)`/`repr(align(N))`；`size_of`/`align_of`/`offset_of`；struct 字段加载/存储与新描述符；默认 struct 保持旧 8 字节路径使 check_dump 不变）；`#[panic_handler]` 自定义处理器（签名/返回 Never/重复/位置诊断；所有 panic 入口分发，进入处理器时临时禁用自定义分配器）；`trait Allocator` + `#[global_allocator]`（alloc/dealloc 校验、工厂调用、hook 启动、GC 禁用、reference-rounded hook 尺寸、OOM 路径、数组增长 dealloc；仅程序声明 Allocator impl/工厂时候选注册）；`Json` 类型/内建/方法/格式化/相等/parse/stringify/pretty（按需发射 JSON 运行时，raw 16 字节 tagged 节点）；`hc_layout.hydro`（269 行）与 `hc_layout_patch.hydro`（35 行）条件运行时补丁。新增 10 正夹具 +17 负夹具（含 systems_allocator_pool.stress=5）；`run_hc_checks.py` **1623/1623**（1538 + 10×5 + 17×2 + 1 stress = 1623）；fmt selfhost/src+tests/selfhost/hc 523（全仓 1377）；M1 语料 **1373/1373**（lexer 21/21、parser 4/4、AST 4/4、check 330+1373）；diag 375、fuzz 300、run_tests 618、tooling 46；tests/run 调查 **129/134 通过**（剩余 5：FFI 3、TCP 2）、0 mismatch；自编译 **fix1==fix2==fix3 2,787,025 B sha256 `475eef466ef5daf59232637bd4ffd66f3ef1108a2751d6b370a25d181bccdc2a`**（boot-1415→fix1 104s、fix2 107s、fix3 105s；seed12 门禁 stage1 hc_h1 2,787,041 B `8b6dbf08…`）；check_dump 1,968,987 B `9fb9d535…`（330+1373 两阶段一致）；限制：自定义分配器是 hc 堆上的忠实 hook/计数包装（GC 关闭，不替代 arena；dealloc 只在数组增长时触发，raw_alloc/raw_free 绕过；通用回收不调用 dealloc）；panic handler 入口临时禁用自定义分配器；JSON float 使用 hc 既有格式化（非 shortest-roundtrip，极端精度/高量级整数与参考不同，1e-400 拒绝）；默认 struct 程序保留 baseline codegen，声明任意 `#[repr]` 的模块切到新布局描述符；commit `2ab7864` / tag `v1.4.16`；npm-publish run 53005613155 成功（npm `@xiaxia212/hydrogen@1.4.16` latest+provenance，gitHead `2ab78645…`；GitHub Release `v1.4.16` 附 tarball 与 `hc-aarch64-linux` 2,787,041 B `8b6dbf08…`；registry 安装验证 version=1.4.16、hello 正常）；selfhost-checks run 53005597849 success（v1.4.12 H bootstrap → stage1 门禁 330+1373）。
- **限制/注意**：GC 为保守扫描（可能因栈/载荷中的指针样式字误保留；256MiB 固定堆无压缩/扩容，碎片可能提前耗尽；仅单线程/8字节栈槽/hc ABI；`raw_alloc` 区域不作为根且其中仅存 H 值不保活）；`hc` 语言子集仍有限（见下）；无 C ABI/线程/信号/FFI；`read_line`/`assert`/`format()`/`sin/cos/tan/log/exp`、任意分数 `pow`、顶层 Float 常量/PI、Float 字面量模式、十六进制 parse_float >13 位精确、聚合排序/整体打印、impl 方法/`self`/泛型/trait/闭包/Map/Set、type alias、>8 参数、基于 H sema 的完整诊断等未实现；指针布局为 8 字节槽非参考 repr(C)/packed，无 size_of/align_of/offset_of/repr；import 循环拒绝（参考容忍）；所有文件解析两遍；`hc` 仍是自举专用子集编译器，未覆盖完整 H 1.x 语言面；`sema.hydro` 仍缺 >8 参数等。
- **下一步（M2 全量门禁与 1.5.0）**：让 stage2/stage3 跑完整套件/门禁并验证自举可复现；补齐剩余 H 语言（impl 方法/self/泛型/trait/闭包/Map/Set/FFI/threads 等，先 >8 参数与 sema 自编译）；扩展 GC 压测/优化 27s 编译时间；随后 x86_64/Windows 移植与 2.0 语言增量（where/impl Trait/const 泛型/Iterator/async 等）；最终 2.0.0。

## 12. M2 CLI/工具链差距与实施路线（2026-12-31 侦察）

`hc` 在 1.4.15 仍只有 `hc <input.hydro> -o <output>`（`hc build ...` 同义），尚未实现参考编译器的完整 CLI；以下为 `src/main.cpp`、`tests/cli`、`tests/tools_cli`、`tests/run_tests.py` 与 `selfhost/src/hc.hydro` 对照所得路线（按依赖顺序，详细任务见共享任务板 task-87/88/89）。

- **现状与可复用件**：`tokenize`、`parse_source`、`run_sema`、`classify_diagnostic`/`format_diagnostic_json` 已与参考对齐，可复用；`check_dump.hydro` 与 `hc.hydro` 各有一套导入 loader 与检查器，需要抽出公共 loader 并统一诊断（`check` 用 sema.hydro；build/run 的检查器错误也须走同一分类/人类格式/`--message-format=json`）。缺人类诊断格式（路径:行:列 + 源码行 + `^` + `= help:`）、`--target/--include/--link/--ffi-abi/--release/-o/--`、项目模式、test-mode、fmt/doc/explain/doctor/tour/mcp/lsp。
- **阶段 1（task-87）**：CLI 骨架与错误码（未知选项/缺值 exit 1 vs 2、`version`/`help`/`ok:`/`built` 文本）；统一 loader；`check`/`build`/`run` 完整化（默认输出名、`.hydrogen/run|build/<stem>_<hash>`、子进程继承 stdio、args/stdin/退出码）；**宿主原语**（参考与 H 双侧，增量、1.x 兼容）：`read_dir`（字节排序、无 `.`/`..`）、`is_file`/`is_dir`、`create_dir_all`、`remove_dir_all`、`cwd`、`canonical_path`、`self_exe_path`、`host_target`、`read_stdin(max)`、`run_inherit(cmd,args)`、`capture_process(cmd,args,cwd,stdin,timeout_ms)`（`ProcessOutput{exit_code,stdout,stderr,timed_out}`，超时 kill→124）；`chmod`/临时目录/pid 可选。
- **阶段 2（task-88）**：`test` 与 `--test-mode`（worker 线程隔离/PROG_TESTS/panic 捕获/逐测试输出/汇总/目录递归/无测试 `no tests found`）；项目模式与 `new --template basic|cli|lib`/`init`（`hydrogen.toml`、entry、`[dependencies]` path/git+版本约束+`hydrogen.lock`、`[ffi]` includes/libs/abi、searchPaths）；`fmt`（token/注释/空行版式、`--check/--quiet`、递归跳过 `.hydrogen|target|.git|node_modules`、`fmt/repo_clean` 全仓逐字节）；`doc`、`explain`、`doctor`、`tour`（逐字对齐参考测试）。
- **阶段 3（task-89）**：`mcp`（JSON-RPC、8 工具、子进程双流捕获+30s 超时 124、资源根）与 `lsp`（Content-Length 帧、诊断/悬停/定义/补全/文档符号/重命名/格式化；需给 H sema 增加查询 API 或等价分析）；随后以 H 编译器驱动全量 CLI 门禁（run_tests 618+、tools_cli 46+、自举差分、run_hc_checks）。
- **验证夹具**：新增 `tests/selfhost/run_cli_checks.py`（参考 vs H 版逐字节 CLI 场景），`tests/selfhost/cli/`（args/stdin/cwd/诊断/test-pass-fail-none/项目/path dep/fmt/doc/explain/mcp session/lsp session），`tests/selfhost/hc/` 宿主原语夹具；逐步把 `tests/run_tests.py`、`tests/tools_cli/run_tooling_tests.py` 挂到 H 编译器上（`HYDROGEN_BIN`）。
- **风险**：诊断/退出码逐字对齐；loader 路径规范化与 `PWD` 不可靠（需 `cwd()`）；test-mode 依赖 H 线程/panic 捕获；fmt 全仓逐字节；LSP 需要 sema 查询接口；工具链加入后 hc 自编译时间/256MiB 堆需监控；`doctor/basic` 期望三目标字符串与 1.5 仅 aarch64 的冲突需明确；`-g`/DWARF 参考有而 hc 暂无（M2 全量门禁前需决定实现或文档化）。
- **1.4.17 M2 FFI/TCP 与完整 tests/run（2027-01-01 已发布）**：FFI `extern "C"`/`"aapcs64"`、`--include`、`#[link_name]`、libc/libm 返回宽度表、String/Int/Float ABI 适配、H 自建动态 ELF64（PT_INTERP/PT_DYNAMIC、DT_NEEDED libc/libm、SysV DT_HASH、PLTGOT/JMPREL/PLTRELSZ、BIND_NOW、GOT 间接 PLT；FFI+Json>64K RW 段 64K 对齐；非 FFI 静态 ELF 与 check_dump 不变）；TCP 运行时 `hc_tcp_src.hydro`（按需发射；`tcp_listen/accept/connect/read/write/close`；IPv4/IPv6 字面量/`localhost`、每次 connect 全新候选表、错误文案、read/write/accept 语义、`stdlib/httpc.hydro` 编译与 HTTP 解析金标）；新增 5 正（含 `.stress`）与 14 负夹具，`run_hc_checks.py` 支持 `.flags` 与动态 ELF 校验；**1677/1677**、tests/run **134/134（0 CF、0 mismatch）**、M1 语料 **1393/1393**（lexer 21/parser 4/AST 4/check 330+1393、diag 375、fuzz 300）、run_tests 618、tooling 46、fmt 全仓干净；fix1==fix2==fix3 2,845,497 B `5c3e8ae0…`（boot-1416 113/137/130s；负责人独立 stage1 144s 同 sha；seed12 hc_h1 2,845,489 B `56a39619…`）；check_dump 1,968,987 B `9fb9d535…`；限制：FFI 头文件不解析原型/返回宽度靠内建表/未知符号回退、eager import（含未调用 extern）、`--link`/自定义 DSO/`--ffi-abi` 未实现、FFI+线程未测（TPIDR_EL0 TLS）；TCP 无 DNS/`/etc/hosts`，listener IPv4 基础；commit `90219c5` / tag `v1.4.17`；npm-publish run 53014190151 成功（npm `@xiaxia212/hydrogen@1.4.17` latest+provenance，gitHead `90219c57…`；GitHub Release `v1.4.17` 附 tarball 与 `hc-aarch64-linux` 2,845,489 B `56a39619…`；registry 安装验证 version=1.4.17、hello 正常）；selfhost-checks run 53014182532 success（v1.4.12 H bootstrap → stage1 门禁 330+1393）。
- **1.4.18 M2 宿主 OS 原语 + CLI 阶段 1（2027-01-01 已发布）**：参考侧补齐 `read_dir`/`is_file`/`is_dir`/`create_dir_all`/`create_dir`/`remove_dir_all`/`remove_file`/`chmod`/`cwd`/`canonical_path`/`self_exe_path`/`host_target`/`read_stdin`/`run_inherit`/`capture_process`/`temp_dir`/`process_id` + 内建 `ProcessOutput`（aarch64/x86_64 Linux 完整，Windows 编译期拒绝；SPEC §9.1）；H 侧 `sema.hydro` 注册内建、`hc_host_src.hydro` syscall 运行时 + hc codegen/CLI；hc 支持 `version`/`help`/`build`/`check`/`run`（选项解析、人类/JSON 诊断、默认输出、`.hydrogen/run/<stem>`、`--` 参数/退出码/stdin、移除选项错误）；tests/run **142/142**、run_tests **634**、tooling 46、x64 **307**、run_hc_checks **1725/1725**、M1 **338+1414**、run_cli_checks **15/34**（19 项延后：fmt/doc/explain/doctor/tour/new/init/test/project/mcp/lsp + x86_64 build）、fmt 全仓干净；自编译 fix1==fix2==fix3 2,926,737 B `75e68db7…`（boot-1417 109/121/121s；负责人独立 stage1 108.8s 同 sha；seed12 hc_h1 2,926,745 B `ccf3fb99…`）；check_dump 1,976,219 B `0fb5dbe0…`（338+1414 两阶段一致）；限制：hc 的 check 复用编译管线+dummy main、run 用 shell 包装器且 stdout/stderr 结束后回放、缓存 `.hydrogen/run/<stem>`（非 hash）、仅 aarch64-linux target、项目/manifest 未实现、宿主 runtime 仅 aarch64-linux、用户自定义 ProcessOutput 诊断差异；commit `ce00c1f` / tag `v1.4.18`；npm-publish run 53025595052 成功（npm `@xiaxia212/hydrogen@1.4.18` latest+provenance，gitHead `ce00c1f9…`；GitHub Release `v1.4.18` 附 tarball 与 `hc-aarch64-linux` 2,926,745 B `ccf3fb99…`；registry 安装验证 version=1.4.18、hello 正常）；selfhost-checks run 53025587030 success（v1.4.12 H bootstrap → stage1 门禁 338+1414）。
- **1.4.19 M2 CLI 阶段 2 子集（2027-01-01 已发布）**：`hc` CLI 新增 `new`/`init`（basic/cli/lib 模板逐字节、非空/未知模板/已有 manifest 拒绝）、项目 `[package].entry/name` 发现与无参 check/run/build/`target/<name>`、`test`（文件/目录递归、项目默认路径、逐 test 合成 main 子进程、panic/assert 捕获、汇总/退出码与参考一致）、`fmt`（--check/--quiet/递归跳过/消息/空参数 H0103 诊断；仅单行简单函数体规范化）、`doc`（//! 与顶层 /// 符号、markdown/json/--out、目录扫描）、`explain`（--list/--json/大小写、H0200/H0700/mutability/strings/memory）、`doctor`（字段/项目检测/PATH/gcc/git/QEMU 对齐）；`version`/`help` 更新到 1.4.19；新增 `tests/selfhost/cli/README.md`；未实现：worker-thread test-mode/PROG_TESTS（--test-mode 忽略、测试 stdout 丢弃、-- 参数不转发、native_test 未移植）、项目依赖 path/git/版本约束/lock/[ffi]/searchPaths、完整 fmt/doc/explain、tour、MCP/LSP、x86_64 build（登记 task-91，task-89 依赖之）；无新 .hydro 夹具（M1 语料仍 1414）；run_cli_checks **29/34**（核心 15+阶段 2 全 14；剩 mcp×2、lsp×2、x86_64 build）、reference run_tests 634、tooling 46、x64 307、fmt 全仓 1418、run_hc_checks 1725/1725、survey 142/142、M1 338+1414；fix1==fix2==fix3 3,000,473 B `f4d8bd05…`（boot-1418 106/105/105s）；seed12 门禁 stage1 hc_h1 3,000,577 B `4db9e6f4…`；check_dump 1,976,219 B `0fb5dbe0…` 不变（338+1414 两阶段一致）；commit `ebe262b` / tag `v1.4.19`；npm-publish run 53033321256 成功（npm latest=1.4.19+provenance，gitHead `ebe262b3…`；GitHub Release 附 tarball 与 `hc-aarch64-linux` 3,000,577 B `4db9e6f4…`；registry 安装 version=1.4.19、hello 正常）；selfhost-checks run 53033314595 success（v1.4.12 bootstrap → stage1，338+1414）。
- **当前顺序**：task-85（systems/json；1.4.16 已发布）→ task-86（FFI/TCP；1.4.17 已发布）→ task-87（host 原语 + CLI 阶段 1；1.4.18 已发布）→ task-88（CLI 阶段 2 子集；1.4.19 待发布）→ task-91（CLI 阶段 2b 补齐）→ task-89（MCP/LSP + M2 gate）→ 1.5.0 M2 gate（aarch64-linux CLI/工具链/全量门禁）→ x86_64-linux/Windows 后端与 M3 语言增量 → 2.0.0。

## 12. M2 CLI 阶段 1 + 宿主 OS 原语（task-87，2027-01-01）

- **参考侧合并**：将隔离分支 `host-builtins-ref`（`72fb3e0`，基于 `45fcce8`）合入主工作区（1.4.18 提交）：`src/{sema,sema.hpp,lsp,native_codegen,native_rt_io,x64_codegen,x64_runtime}.cpp`、`docs/SPEC.md`、`tests/run/host_*`（8 组：paths/predicates/read_dir/fs_ops/read_stdin/read_stdin_bytes/run_inherit/capture_process）。参考编译器中新增 `read_dir`/`is_file`/`is_dir`/`create_dir_all`/`remove_dir`/`remove_file`/`create_dir`/`chmod`/`cwd`/`canonical_path`/`self_exe_path`/`host_target`/`read_stdin`/`run_inherit`/`capture_process`/`temp_dir`/`process_id` 与 `ProcessOutput`（aarch64-linux/x86_64-linux；Windows 明确拒绝）。参考侧本地构建于 `/tmp/hbuild1418/hydrogen`。
- **H 前端**：`selfhost/src/sema.hydro` 注册内建 `ProcessOutput` 结构体与全部宿主内建签名；`check_dump` 在 8 组 `tests/run/host_*` 上与参考逐字节一致，M1 全部语料（含新增 host 夹具与 H 源码）保持同参考一致。
- **H 后端（hc）**：新增 `selfhost/src/hc_host_src.hydro`（按需附加的 syscall-only H 运行时，含 `ProcessOutput` 声明）；`hc_source_uses_host` 扫描与 `hc_emit_host_builtin_call`。实现 `read_dir`（getdents64、字节排序、忽略 `.`/`..`）、`is_file/is_dir`（newfstatat）、`create_dir_all`/`create_dir`/`remove_dir_all`（O_NOFOLLOW、递归、符号链接安全）、`remove_file`、`chmod`、`cwd`、`canonical_path`（O_PATH + `/proc/self/fd`）、`self_exe_path`、`host_target`、`temp_dir`、`process_id`、`read_stdin`、`run_inherit`（PATH 查找、ENOEXEC shell 回退、信号/退出码、错误管道）、`capture_process`（四管道 + ppoll 事件循环、非阻塞 stdin/stdout/stderr、cwd、二进制 stdin/stdout、超时 kill+124、SIGPIPE 忽略/恢复、信号 128+sig、`ProcessOutput` 字段）。新增 `tests/selfhost/hc/host_*` 8 个正例与 4 个负例（arity/type）。
- **CLI 阶段 1**：hc 支持 `version`/`help`/无参 help/`build`/`check`/`run` 及旧式 `hc <in> -o <out>`；选项 `-o/--output`、`--message-format human|json`（`=` 或空格）、`--target`（bogus 报参考一致错误；check 目标无关；build/run 仅 aarch64-linux/auto/host）、`--include`、`--link`、`--ffi-abi`、`--release`/`-g`/`--debug`/`--test-mode` no-op，`--emit-cpp` 与 `--backend cpp` 报移除错误，未知 run 选项报 `hydrogen: unknown run option ...`（rc2）。人类诊断输出 `file:line:col: error: [Hxxxx] msg` + 源码行 + caret + help；JSON 诊断键序与参考一致（H0001/H0200/H0300/H0900）；`no main` 输出 `<native>:1:1: error: [H0900] native backend: no main function found (add 'fn main() { ... }')`。`check` 成功输出 `ok: <input>`；`build` 默认输出 `<stem>` 并打印 `built <output>`；`run` 编译到 `.hydrogen/run/<stem>`，通过 shell 包装器转发子进程 stdout（捕获回放）、stderr（临时文件回放）、继承 stdin、`--` 后参数与退出码；`check` 对无 main 文件合成为 dummy main 以完成语义检查。诊断源码行定位使用实际 `cwd`（`exec("pwd")`，不依赖继承的 `PWD`）。
- **验证（2027-01-01，aarch64-linux，参考 `/tmp/hbuild1418/hydrogen` 1.4.17+host）**：
  - 参考侧：`tests/run_tests.py` **634 passed, 0 failed**（618 基线 + 8 组 host_* + 主分支既有 CLI 测试增量）；`tests/tools_cli/run_tooling_tests.py` **46 passed**；负责人用 `/tmp/qemu-user/usr/bin/qemu-x86_64` 复跑 `tests/x64/run_x64_tests.py` **307/307**（独立复核）。
  - H 侧：`run_hc_checks.py --compiler /tmp/hbuild1418/hydrogen` **1725/1725**（负责人独立复测同）；`tests/run` survey（self-hosted `/tmp/hc87b_fix2`）**142 OK / 0 CF / 0 mismatch**（负责人独立复测同）；M1 **1414** 语料（lexer 21、parser 4、AST 4、check 338+1414、diag 375、fuzz 300 全通过；负责人用修复后的 `run_check_checks.py --compiler --full-corpus` 独立复测 338/338 + 1414/1414）；`run_cli_checks.py --reference /tmp/hbuild1418/hydrogen --candidate /tmp/hc87b_fix2` **15 passed / 19 failed**（19 项均为已声明延后或目标限制，见下；负责人独立复测同）；`fmt --check .` 通过，`git diff --check` 干净。
  - 自举：boot-1417 → fix1/fix2/fix3 均为 **2,926,737 B** sha256 `75e68db7b69ecdb1d6f21c12fad1dbc3213dadf9765c427e40f9c06542ad525f`（109/121/121 s；fix1==fix2==fix3；负责人独立 stage1 108.8s 同 sha）。seed12 门禁：check_dump **1,976,219 B** sha256 `0fb5dbe00e965a99645a8142c557e1b02af1640b95809e427897f74f8b45f9c7`，stage1 hc_h1 2,926,745 B `ccf3fb99…`；boot-1417 门禁：check_dump 同值，hc_h1 2,926,737 B `75e68db7…`；两 gate 均 338+1414 通过且 stage0/stage1 check_dump 逐字节一致（check_dump 因 H sema 新增 ProcessOutput/host 内建而较 1.4.17 的 1,968,987 B `9fb9d535…` 增大并更新，属预期变化）。
  - CLI 差异门禁 19 项未通过明细：18 项延后命令（`fmt_check_and_write`/`fmt_syntax_error`/`fmt_directory`、`explain`、`doc`/`doc_out_and_errors`、`doctor`/`project_doctor`、`new_templates`/`new_invalid_template`、`init_project`、`test_blocks`/`test_directory`、`project_commands`、`mcp_session`/`mcp_tools_call`、`lsp_session`/`lsp_diagnostics`）+ `check_and_build_targets`（`--target=x86_64-linux` 的 `build` 尚不支持；`check --target=x86_64-linux` 与 `--target=auto` 构建已通过）。
- **限制**：CLI 的 `check` 复用 hc 编译管线并附加 dummy main，尚未替换为完整 `check_dump`/`sema.hydro` 前端，因此 codegen-only 限制/部分诊断分类可能与参考不同；`run` 通过既有 `exec` shell 包装器实现（为保持 seed12/boot-1417 自举兼容，hc 源码不直接调用新增宿主内建），stdout/stderr 在子进程结束后回放（非实时交织），stderr 末尾换行归一化，缓存路径为 `.hydrogen/run/<stem>`（非 `<stem>_<hash>`）；import 搜索路径/hydrogen.toml 项目模式未实现；target 仅 aarch64-linux。hc 宿主内建为 aarch64-linux syscall 实现，未解析任意 DNS/Windows（Windows 参考侧仅编译期拒绝）；用户自定义 `ProcessOutput` 在 hc 中会得到重名错误而非参考的 reserved 诊断；host runtime 仅在源码出现宿主内建/ProcessOutput 记号时附加，默认程序/check_dump 代码路径不受影响。

## 13. M2 CLI 阶段 2 子集（task-88，2027-01-01）

- **实现范围**（`selfhost/src/hc.hydro`；保持 seed12/1.4.18 自举兼容，新增 CLI 代码仅用既有 H 内建 + `exec` shell 辅助，不直接调用新增宿主内建）：
  - 版本/帮助更新到 1.4.18。
  - `explain`：`--list`、`--list --json`、`--json`、大小写不敏感；已内置 H0200/H0700 与 mutability/strings/memory 及未知查询错误——**数据库仅部分移植**（其余 code/topic 尚未内置）。
  - `doc`：文件/目录扫描、`--format markdown|json`/`--format=`、`--out`/`--out=`、未知格式错误；支持 `//!` 模块文档与顶层 `///` fn/struct/enum/test 符号（签名/行号/JSON 键序/markdown 版式按参考逐字节）；**未移植 impl 内方法、跨文件模块、全部注释归一化**。
  - `doctor`：version/host/default target/supported targets/hydrogen.toml 向上查找/编译器路径/PATH/gcc/git/HYDROGEN_QEMU/Next steps 与参考一致。
  - `new`/`init`：basic/cli/lib 三种模板逐字节（按项目名替换）；`new` 非空目录拒绝、未知模板 rc2；`init` 生成 hydrogen.toml/src/main.hydro/tests/test_blocks/basic.hydro、已有 hydrogen.toml 拒绝；目录/路径打印与参考一致。
  - `test`：`test <file|dir>` 与项目模式无参 `test`；递归 `.hydro`（find+字节排序）、逐 test block 生成临时合成 main 并通过本 hc 子进程编译运行，捕获 panic 文本/custom assert 消息，逐文件输出 `== path ==`/`test N ... ok`/`FAILED: msg`/`P passed, F failed`/`no tests found`/`all test files passed`/`N test file(s) failed`，项目默认 tests/test_blocks→tests→项目根。**不是 worker-thread test-mode**：`--test-mode` 仅忽略，尚未实现 PROG_TESTS 原生编译和 `--test-mode` 运行时；测试进程 stdout 被丢弃、`--` 后参数未转发。
  - 项目模式：`check`/`run`/`build` 无输入时向上查找 hydrogen.toml，读取 `[package].entry`/`name`，check/run 使用绝对 entry 路径，build 默认 `<project>/target/<name>`；项目 check/run/build 输出与参考一致。**未实现**依赖 path/git/版本约束与 hydrogen.lock、`[ffi] includes/libs/abi`、searchPaths、package 其他命令。
  - `fmt`：`--check`/`--quiet`/`-q`、文件与递归目录（跳过 .hydrogen/target/.git/node_modules、字节排序）、“已格式化/需重排/已格式化 N 个”消息、空参数表后 `{` 的 H0103 诊断与不修改文件。**仅实现单行简单函数体的规范化**；多行/注释/空白行/复杂表达式/struct/match 的完整 token/parser 格式化尚未移植（多行文件原样返回）。
  - `tour` 尚未实现（无 run_cli 场景，沿用未实现命令错误）；mcp/lsp 属 task-89；`--target=x86_64-linux` 的 build 仍不支持（aarch64-only）。
- **验证（2027-01-01，aarch64-linux，参考 `/tmp/hbuild1418rel/hydrogen` 1.4.18）**：
  - `run_cli_checks.py --reference /tmp/hbuild1418rel/hydrogen --candidate /tmp/hc88_fix2`：**29 passed, 5 failed, 34 total**；通过核心 15 + 全部 14 个阶段 2 场景（fmt×3、explain、doc×2、doctor×2、new×2、init、test×2、project_commands）；剩余仅 mcp×2、lsp×2 与 check_and_build_targets 的 x86_64 build。
  - 参考侧回归：`tests/run_tests.py` **634 passed**；`tests/tools_cli/run_tooling_tests.py` **46 passed**（MCP 资源测试要求参考二进制位于仓库内以定位 docs，复制到仓库根运行通过）；M1 **1414** 语料、官方 check **338**、lexer 21/parser 4/AST 4/diag 375/fuzz 300 全通过。
  - H 侧：`run_hc_checks.py --compiler /tmp/hbuild1418rel/hydrogen` **1725/1725**；`tests/run` survey（self-hosted `/tmp/hc88_fix2`）**142 OK / 0 CF / 0 mismatch**；`fmt --check .` 通过，`git diff --check` 干净。
  - 自举：boot-1418 → fix1/fix2/fix3 均 **3,000,473 B** sha256 `bbedc78c9600747353d28a836cfb801f466f7453bc43ee8fd387780d96694098`（124/98/98 s；fix1==fix2==fix3）。seed12 门禁：check_dump **1,976,219 B** sha256 `0fb5dbe00e965a99645a8142c557e1b02af1640b95809e427897f74f8b45f9c7`（未变），stage1 hc_h1 3,000,577 B `3b4907f1…`；boot-1418 门禁：check_dump 同值，hc_h1 3,000,473 B `bbedc78c…`；两 gate 均 338+1414 通过且 stage0/stage1 check_dump 逐字节一致。
- **新增目录**：`tests/selfhost/cli/README.md` 记录嵌入式 CLI 场景与当前通过/剩余清单；34 个场景夹具仍内嵌于 `run_cli_checks.py`，未额外增加 `.hydro` 夹具（保持 M1 语料 1414 计数不变）。
