# Hydrogen 路线图

> **2027-01-01 范围重定（方案 2，已发布）**：`1.5.0` 已在 C++ 参考编译器上完成原 2.0 语言增量并发布；**H 自举不作为 1.5.0 门槛**，冻结为实验性/后续目标。1.5.0 交付：泛型 trait、const 泛型最小集、显式类型实参补齐（Map::new）、用户 Iterator 设计门冻结（1.5.0 不实现）、基础 async/await + 最小结构化并发；参考全量门禁与 Windows 云端验证通过。详见 [2.0_PLAN.md](2.0_PLAN.md) §12 与 [RELEASE_NOTES_1.5.0.md](RELEASE_NOTES_1.5.0.md)。


> **2027-01-02**：1.5.1 补全 npm 包内 `examples/`/`stdlib/`/`docs/`；**1.6.0** 新增编译器设置与 en/zh-CN 诊断（`hydrogen config`、`hydrogen.toml [compiler]`、`--lang`/`HYDROGEN_LANG`；见 [SETTINGS.md](SETTINGS.md) 与 [RELEASE_NOTES_1.6.0.md](RELEASE_NOTES_1.6.0.md)）。
> **2027-01-02**：1.6.1 补全中文帮助（`hydrogen help`、`config`/`doctor`/`fmt`/`doc`/`tour`/`explain --help`、`explain --list` 标题/提示随 `lang` 切换）。
> **版本号（2027-01-01 用户确认）**：中间里程碑继续 1.4.x（当前 1.4.26）；**最终 MVP 发布版本号为 `1.5.0`**（原 2.0.0 发布目标改按 1.5.0 发布，文中「2.0」指最终 MVP 范围/计划名）；`v1.5.0` 不提前占用。
> **2027-01-01 状态**：**1.4.26 已发布**（M3 首批语言增量（参考+H：where/关联类型默认值/supertrait+dyn 向上强转/struct·enum bound/impl Trait/显式类型实参）+ H x86_64-linux 后端首版（`hc_x64.hydro`，CLI **46/46**）+ H GC 堆 512 MiB（bootstrap 过渡 `bootstrap-1.4.26`）；reference run_tests 690、tooling 46、x64 307、fmt 1520；H `run_hc_checks` **1861**、`hc_x64` **24/24**、CLI **46/46**、LSP H **33/33**、M1 379+**1516**；fixpoint boot1==boot2==boot3 **3,730,393 B `eb1f37fa…`**；npm latest=1.4.26+provenance（gitHead 4472515f…）、Release hc-aarch64-linux 3,730,393 B eb1f37fa…、npm-publish 53109151546 / selfhost-checks 53108488479 success、seed 更新至 v1.4.26，提交 747317c；selfhost-checks 53111179397 success）；npm latest+provenance、GitHub Release + `hc-aarch64-linux` 3,539,577 B `7ed44765…`、selfhost CI run 53074990599、seed 更新至 1.4.25；H LSP 语义查询补全——helper gzip+base64 内嵌、completion/hover/definition/documentSymbol/rename/formatting/diagnostics；tests/lsp H **33/33**、参考 test_lsp 13/13；CLI **45/46**（仅剩 x86_64 build）；reference run_tests 634、tooling 46、x64 307、fmt 1422；H run_hc_checks 1734、M1 **1418**、survey 142；fixpoint 3,539,577 B `7ed44765…`（hc-boot-1424）、check_dump 1,976,219 B `0cf2b612…` 不变；Windows 云端 1.4.25 host 62/62、PE 768/768）；1.4.24 已发布（M2 CLI 阶段 3b 部分；npm latest+provenance、GitHub Release + `hc-aarch64-linux` 3,510,913 B `a9061d8b…`、selfhost CI run 53067865467、seed 更新至 1.4.24；H `hydrogen lsp` 框架与诊断——hc_lsp.hydro 嵌入 helper/Content-Length 帧/initialize/shutdown/exit/didOpen-Change-Save-Close/publishDiagnostics；`run_cli_checks.py` **45/46**（仅剩 x86_64 build）、run_tests 634、tooling 46、x64 307、fmt 1422、`run_hc_checks.py` **1734**、M1 **338+1418**、survey **142**、fixpoint 3,510,913 B `a9061d8b…`（hc-boot-1423）、check_dump 1,976,219 B `0cf2b612…` 不变；Windows 云端 1.4.24 host 62/62；LSP 语义查询仍为后续（task-94 继续），tests/lsp H 2/27）；1.4.23 已发布（M2 CLI 阶段 3a；npm latest+provenance、GitHub Release + `hc-aarch64-linux` 3,487,457 B `0d0048c6…`、selfhost CI run 53062727937、seed 更新至 1.4.23；H `hydrogen mcp` 完成——JSON-RPC/8 tools/resources/超时/canonical JSON；test/fmt/doc 对齐；`run_cli_checks.py` **43/46**、run_tests 634、tooling 46、x64 307、fmt 1421、`run_hc_checks.py` **1734**、M1 **338+1417**、survey **142**、fixpoint 3,487,457 B `0d0048c6…`（hc-boot-1422）、check_dump 1,976,219 B `0cf2b612…` 不变；Windows 云端 1.4.23 host 62/62）；1.4.22 已发布（M2 CLI 阶段 2d；npm latest+provenance、GitHub Release + `hc-aarch64-linux` 3,441,313 B `50d42381…`、selfhost CI run 53057321342、bootstrap seed 更新至 1.4.22；H FFI `--link`/`--ffi-abi` 与项目 `[ffi]` libs/abi、test diamond 去重、git 旧 lock checkout；AST 节点 261,738、`AST_MAX_NODES` 1,048,576；`run_cli_checks.py` **41/46**、run_tests 634、tooling 46、x64 307、fmt 1421、`run_hc_checks.py` **1734**、M1 **338+1417**、survey **142**、fixpoint 3,441,169 B `84b1e228…`、check_dump 1,976,219 B `0cf2b612…`；Windows 云端 host 62/62、PE 768/768）；1.4.21 已发布（M2 CLI 阶段 2c；npm latest+provenance、GitHub Release + `hc-aarch64-linux` 3,433,129 B `ae9fd312…`、selfhost CI run 53046736992；完整 fmt 移植、项目显式 deps/缓存名/semver、test-mode 缓存 hash/import test blocks、doc 470 symbols 0 diff；`run_cli_checks.py` **37/42**、run_tests 634、tooling 46、x64 307、`run_hc_checks.py` **1725**、survey **142**、M1 **338+1414**、fixpoint 3,433,009 B `db5cd310…`、check_dump 1,976,219 B `0fb5dbe0…` 不变）；1.4.20 已发布（M2 CLI 阶段 2b；npm latest + provenance、GitHub Release + `hc-aarch64-linux` 3,104,921 B `ba8cc7c7…`、selfhost CI run 53039809700；test-mode worker runner、项目 path/git 依赖+lock、doc impl、explain 全量、tour；`run_cli_checks.py` **34/39**、run_tests 634、tooling 46、x64 307、`run_hc_checks.py` **1725**、survey **142**、M1 **338+1414**、fixpoint 3,104,809 B `8243c571…`、check_dump 1,976,219 B `0fb5dbe0…` 不变）；1.4.19 已发布（M2 CLI 阶段 2 子集；npm latest + provenance、GitHub Release + `hc-aarch64-linux` 3,000,577 B `4db9e6f4…`、selfhost CI run 53033314595）；`run_cli_checks.py` **29/34**、run_tests 634、tooling 46、x64 307、`run_hc_checks.py` **1725/1725**、tests/run **142/142**、M1 **338+1414**、fix1==fix2==fix3 3,000,473 B `f4d8bd05…`、check_dump 1,976,219 B `0fb5dbe0…`；参考侧 M3 where/关联类型默认值/supertrait/struct·enum 泛型 bound/impl Trait 参数/显式类型实参在隔离分支待合并移植）；1.4.18 已发布（宿主 OS 原语 + CLI 阶段 1；npm latest + provenance、GitHub Release + `hc-aarch64-linux` 2,926,745 B `ccf3fb99…`、selfhost CI run 53025587030）；1.4.17 已发布；其余历史里程碑见 [2.0_PLAN.md](2.0_PLAN.md) §11 与 [CHANGELOG.md](CHANGELOG.md)。Windows 测试迁移到云端 `winsrv`（101.34.245.83，Windows Server 2022；后续仅云端，不再使用局域网 `win`）；1.4.21 host_tests 62/62、PE 远程套件 768/768。

状态更新：2026-12-26（**1.2.0 已发布到 npm（latest=1.2.0）**；后续大版本规划见 [2.0_PLAN.md](2.0_PLAN.md)：M0 规划/差分骨架 + **2.0 MVP-0 自举最小闭环**已交付——`selfhost/hsc.hydro` 低层子集编译器在 aarch64-linux 完成 stage0→stage1→stage2→stage3 自举（stage2==stage3，`run_hsc_checks.py` 39/39）；完整 H 编译器与 M2 gate 仍未达成；M1 前端已交付 H 词法分析器（`selfhost/src/lexer.hydro`，853 语料 + 20 边界 token 差分 21/21）、诊断分类/JSON（375 消息一致）与完整 H 解析器/AST（`selfhost/src/{ast,parser}.hydro`，28 合成 + 862 语料 parse-only 差分 4/4 通过；AST 自测 1/1），AST 结构差分 82 合成 + 862 语料逐字节一致（4/4）与 parser 变异 fuzz 1000/1000 通过；H 类型系统/sema（`types.hydro` 1004 行、`sema.hydro` 11554 行）与 `check_dump.hydro`（370 行）在官方 330/330 check 夹具与全语料 862/862 上与 C++ 参考 check JSON 逐字节一致（M1 前端对齐完成；2026-12-27 发布 1.3.0 到 npm/GitHub Release，预编译二进制仍为 C++ 参考；**M2 早期垂直切片**：H 编译器 `hc`（`hc.hydro` 1508 行 + `a64.hydro` 469 行 + `hc_rt.hydro` 96 行）真实编译/运行 Int/Bool/控制流/递归/打印子集，`run_hc_checks.py` 154/154；已发布 1.4.0 到 npm/GitHub Release；后续 hc 扩展 String/通用数组/方法/Float/unsafe 裸指针/运行时 I/O/GC 并 **达成完整自编译 stage1==stage2==stage3（1,852,743 字节、sha256 `9f98899f…`，约 27.4s/阶段）**；`run_hc_checks.py` 514/514（M1 全语料 975/975）；已发布 1.4.1 与 1.4.2（M2 后端扩展/跨自举关键路径；npm latest 1.4.2 + GitHub Release v1.4.2），已发布 1.4.3（自举里程碑：stage1==stage2==stage3、514/514、975/975；npm latest + GitHub Release）；>8 参数/Array.sort 与完整 H 前端 check_dump 可由 hc 编译（stage0/stage1 产物一致、330/330 + 978/978 check JSON；529/529、978/978）已发布 1.4.4（npm latest + GitHub Release）；完整 M2 全量门禁/1.5.0、剩余语言面/工具链仍待做）。1.2 阶段一工具链/GC + 阶段二 Windows 原生编译器宿主、npm Linux ARM64 + Windows x64 双平台预编译；**1.1.0** 于 2026-12-20 发布；**1.0.0** 2026-12-20 正式发布）。

**1.0 范围与跨平台设计（2026-12-19 扩展）**：[1.0_PLAN.md](1.0_PLAN.md)（能力对齐其他语言、系统编程语言能力、应用/游戏 profile、里程碑与退出标准）与 [CROSS_PLATFORM.md](CROSS_PLATFORM.md)（目标矩阵、Windows x86-64 PE64、**SSH→Windows 真机验证**、Linux x86-64 真机与图形/音频后端）。**H 只是编程语言：OS/内核/UEFI/引导/驱动/用户态项目不纳入 H 计划**（用户确认）。

## 2.0 规划与 MVP-0（草案，2026-12-26；软件版本仍 1.2.0）

- 见 [2.0_PLAN.md](2.0_PLAN.md)（M0 决策/SPEC 增量草案/弃用清单/差分骨架/里程碑）与 [SELF_HOST.md](SELF_HOST.md) §9。
- **2.0 MVP-0（自举最小闭环）**：`selfhost/hsc.hydro`（H 编写的低层 H 子集编译器，无 AST 直接生成 aarch64-linux 静态 ELF）由 C++ `hydrogen` 构建为 stage1，stage1 编译自身得 stage2，stage2 编译自身得 stage3；stage2/stage3 字节一致（41536 字节，md5 `8bd5a9740553e82de9ad786f715a55c2`），4 个低层夹具与参考运行结果一致；`python3 tests/selfhost/run_hsc_checks.py` **39/39**。
- **边界**：仅低层子集与 aarch64-linux，无 String/数组/结构体/泛型/trait/闭包/运行时 GC/诊断/x86-64/Windows；不是完整 2.0，不替代 M1 前端差分与 M2 自举 gate；语言 1.x 兼容不变。

## 1.2.0 — 已发布到 npm（2026-12-26；1.2 阶段一 + 阶段二）

- **范围与完成状态**：[1.2_PLAN.md](1.2_PLAN.md)（原 1.5 计划调整为 1.2.0）；Windows 宿主细节见 [WINDOWS_HOST.md](WINDOWS_HOST.md)；变更见 [CHANGELOG.md](CHANGELOG.md)。
- **阶段一（工具链/Agent/GC）**：`docs/learn/` 教程 + `hydrogen tour`、`H0xxx` 诊断码 + `explain` + `--message-format=json`、`doc`/`doctor`/`new --template`、MCP/Agent 知识包、保守标记-清除 GC + 大小类空闲链表（ARM64/x86-64 Linux/Windows）与运行时长稳。
- **阶段二（Windows 原生编译器宿主）**：`hydrogen.exe` 在 Windows 11 x64 原生运行（`src/host.hpp` 宿主抽象、默认目标 `x86_64-windows`、`run`/`test` 直接执行 PE、UTF-8 manifest、Windows FFI 头搜索）；62 项 Windows 宿主测试 + 11/11 夹具。
- **版本与 npm**：版本号统一为 `1.2.0`；npm 包 `@xiaxia212/hydrogen@1.2.0` 已发布（latest=1.2.0，2026-12-26），同时含 `prebuilds/linux-arm64/hydrogen` 与 `prebuilds/win32-x64/hydrogen.exe`；Linux/Windows 从 registry 安装验证通过。GitHub tag/Release 待补。
- 语言保持 1.x 兼容；破坏性语言调整仍留待 2.0（见 [1.0_PLAN.md](1.0_PLAN.md) §7 与 2.0 讨论）。

## 1.1.0 — 已发布（2026-12-20；源文件扩展名 `.hy` → `.hydro`，breaking）

- 唯一源文件扩展名 `.hydro`；`import` 自动补全、平台门控后缀 `.linux.hydro`/`.windows.hydro`、默认入口 `src/main.hydro`、`hydrogen new`/`init` 模板、fmt/test/LSP 扫描、全部测试夹具/golden/脚本/文档同步；783 个 `.hy` 文件重命名；不再接受 `.hy`。
- 目的：避开 GitHub Linguist 中已注册的 Hy 语言（`.hy`）扩展名冲突，便于后续向 Linguist 提交 Hydrogen 语言条目。
- 兼容性：1.0.0 的 `.hy` 源文件与显式带 `.hy` 的 `import` 需改为 `.hydro`；`hydrogen.toml` 的 `entry`/脚本路径同步更新；其余语言语义、ABI、产物格式不变。
- 验证与发布结果见 [RELEASE_NOTES_1.1.0.md](RELEASE_NOTES_1.1.0.md) 与 [RELEASE_CHECKLIST.md](RELEASE_CHECKLIST.md) §6。

## 1.0.0 — 已发布（2026-12-20；含 0.5.0-dev 起全部变更）

稳定性保障与验证矩阵见 [STABILITY.md](STABILITY.md)。

在 `0.4.0` 基础上完成：

- **语言/并发**：trait 默认方法；有界 Channel（`channel<T>(capacity)`）+ `try_send`/`len`/阻塞 send/close 唤醒；两后端一致测试
- **网络/FFI**：原生 TCP DNS 解析与 IPv6 client 连接（/etc/hosts、resolv.conf、UDP/TCP 回退、超时重试、mock DNS 457 checks）；FFI 阶段二（头文件 ABI 推断/原型校验、`[ffi.abi]`、DSO 符号校验、SONAME/DT_RUNPATH、ffi_stage2_test 96 项）
- **性能**：Array<Bool> 位打包 1 bit/元素 + **Bool 数组常量存储特化** + **表达式内块局部变量寄存器提升**（sieve 176.42→79.32ms、RSS 9.7→5.9MB）；运行时字复制、6×11-bit 基数排序（sort ~103ms）、push/alloc 快路径；闭式求和循环（loop_sum 0.16ms）、递归基例 shrink-wrap（fib 51.86ms）、循环倒置、范围 for 直接寄存器、frame-slot 溢出、Array/Map 指针局部提升、>8 参数栈传参
- **>8 参数支持**：原生后端支持任意数量 H 函数/方法/闭包/lambda 参数（前 8 个走寄存器，超出部分经调用者栈槽；C extern FFI 仍受限）
- **工具链**：LSP completion/documentSymbol/prepareRename/rename（局部变量）；版本策略调整（全部 0.x 预开发、pre-release）；`tests/native_diff.py` 改为冻结 golden 回归审计；`benchmarks/run_bench.py` 改为 native-only 口径
- **默认后端切换与 C++ 后端彻底移除**：删除 `src/codegen.*`、`runtime/h_runtime.hpp`、`tools/embed_runtime.py` 与构建期嵌入运行时流程；原生后端成为默认且唯一后端；`--backend=cpp|auto`、`--emit-cpp` 明确拒绝；`hydrogen test` 默认走原生 test 模式；LSP 改用独立 `src/hjson.hpp`；H 程序不再生成 C++、不再需要 g++/汇编器/链接器/libc/libm（FFI 按需动态链接 C/C++ 库）
- **Windows PE64 映像写入器**：`src/pe64.*` PE32+ EXE 写入器（章节/导入表/基址重定位、`FF 25` 导入 stub、确定性 PE CheckSum、`.rsrc` 版本资源 VS_VERSION_INFO + asInvoker/dpiAware 应用清单）；1082 C++ + 3802 Python 结构检查、10 夹具/6 夹具 SHA-256 通过；无 Windows/Wine 运行验证、未接入编译器/GS 段/ABI 适配；设计见 `docs/PE64_DESIGN.md`
- **x86-64 Linux 原生后端阶段三 e 完成（全语言面：Map/IO/JSON、线程/test、TCP/DNS/IPv6、FFI/动态 ELF、Box/dyn/范围/结构体模式、迭代器协议、关联类型/泛型 trait 方法、同步原语、系统编程切片与钩子、数组模式、Set、调用约定/`#[link_name]`）**：阶段一/二/三 a/三 b/三 c（`--target`、纯系统调用运行时、标量/聚合/枚举/Option/Result/`?`/match/guard/or-pattern、数组/字符串迭代与完整方法、Array 非闭包方法、Float/聚合格式化、位精确 Float 数学、`const`、args、动态格式、eprintln、闭包/函数值/间接调用 ABI、Array 与 Option/Result 高阶方法）+ 阶段三 d（泛型函数单态化、泛型 struct/enum 方法、impl 实例/静态方法、trait 静态分派与默认方法、方法级类型参数与约束、统一工作队列）+ 阶段三 e 的 Map<K,V>（Map 字面量/索引/复合赋值、len/is_empty/insert/get/contains_key/remove/clear/keys/values、格式化、顺序无关相等、深克隆/值语义、泛型与聚合键、闭包/函数值、`const`、Map 内数组增长写回；运行时 32 字节 header/16 字节 entry、线性扫描、相等/克隆回调）；`tests/x64/run_x64_tests.py` **307 passed**（234 正向/panic + 2 负例 + 24 CLI/ELF）；跨目标审计 200 用例：182 金标一致、6 明确 `x64 backend:` 不支持、0 崩溃（线程/Channel 解锁 18 例、IO/JSON 解锁 6 例、清理参数克隆后 game_codecs 通过；迭代器 4 例不支持）；x64 语言面全部完成（199/200 语料匹配，307 项 x64 测试；见 docs/X64_BACKEND.md §17–§21）
- **Int 范围模式与结构体模式（ARM64）**：`lo..hi`/`lo..=hi`/开区间、负整数边界；`Type { x, y: pattern, .. }`（shorthand、嵌套、or/guard、if-let/while-let）；sema 区间矩阵穷尽性/结构体 product 穷尽性与不可达 arm 诊断；LSP 模式绑定 hover/definition/rename；+2 run、+20 compile_fail；x64 给出明确 `x64 backend:` 不支持诊断
- **`if let` / `while let`**：解析期脱糖为 `match`/`loop`（`MatchSugar` + `MatchArm::synthetic`），镜像 if/while 类型规则；支持 `else if let`/`else if` 链、or-pattern/嵌套模式、绑定作用域/只读、`break`/`continue`/`return`/`?`；LSP 模式绑定 hover/definition；+2 run、+3 probe、+11 compile_fail 夹具
- **正确性/稳定性修复**：`Array<Never>` 字符串辅助空标签崩溃（`a.map(|x| panic("boom"))` 曾报 `native assembler: undefined symbol ''`，现 `Never` 元素用占位输出且运行时 panic 101；`map_panic_lambda` 回归）；条件融合短路 bug（`&&`/`||` 复合比较不再误入 then 或跳过 RHS；`cond_shortcircuit*`）；数组容量整数溢出（`filled_array(1, INT64_MAX)` 曾 SIGSEGV；现容量上限 2^28、单次分配上限 4GiB，超限 `panic: out of memory`；`oom_filled`）；**ARM64 大帧长偏移 `ldLocal` 在栈槽 >256 字节时用 X16 计算地址覆盖 LHS（大函数 `a*b`/比较产生栈地址垃圾）**——改为在目标寄存器自身计算地址，新增 `long_slot_ops` 与 `large_frame_repro`（与 x64 输出一致）；match guard/or-pattern 与模式矩阵 500k 预算、相邻穷尽性空行修复
- **match guard 与 or-pattern**：`pat if expr`（匹配后求值，不计入穷尽性，false 落入下一分支）与 `p1 | p2`（顶层/嵌套枚举参数，暂禁绑定）；模式矩阵预算 500k；相邻穷尽性空行 bug 修复；+3 运行测试 +6 compile_fail；
- **Box<T> 与递归类型（ARM64）**：内建 `Box<T>`（堆单元、`Box::new`/`get`/`set`、值语义深克隆、结构相等、`Box(<payload>)` 格式化）、通过 Box/Option<Box<T>> 的递归 struct/enum（链表/二叉树）、trait impl for Box<T>、用户自定义同名 Box 作用域遮蔽、LSP hover/completion；+3 run、+10 compile_fail；x64 明确不支持诊断
- **dyn Trait 特征对象（ARM64）**：`dyn Trait` 类型/强制转换/对象安全诊断、堆对象+vtable 动态分发（默认方法/多 trait/泛型 bound）、深克隆值语义、相等/格式化、`Box<dyn Trait>`、LSP、SPEC §7.1；+4 run、+12 compile_fail；x64 明确不支持
- **游戏/应用 profile（纯 H 库，Linux ARM64/x64 + Windows W5）**：`stdlib/gfx/` 画布（RGBA8888、value Canvas 与 GfxCmd 列表/光栅器）、8x8 位图字体与 UTF-8 占位、PNG 编解码（zlib inflate 支持 stored/fixed/dynamic、PNG 过滤 0–4、ct 0/2/3/4/6 深度 8）、BMP 8/24/32 编解码、WAV PCM16 解码、CRC32/Adler32、输入脚本/边沿检测、无头帧捕获/哈希；X11 后端经 FFI（`x11.hydro` + 最小头，`--link X11` 编译通过；无 DISPLAY 时清晰错误）；示例 `examples/games/{snake,tetris,pong}.hydro`（无头脚本化 + 交互模式）；`tests/run/game_*` 4 项 golden 与 `tests/games/run_game_tests.py` 38 项（资源/像素哈希/确定性/错误路径）；`docs/GAME_DEV.md`。限制：bump allocator 不回收、X11 仅 Rect/Line/Point 呈现（无 XImage blit）、PNG 仅 8 位非隔行、真实窗口交互需桌面手动验证；**音频已完成**（`audio.hydro` 纯 H 混音器 + `alsa.hydro` ALSA FFI 后端 + 示例 `--audio`，`null` 插件/无设备错误路径验证，真实扬声器待桌面试听；WinMM 属 W5）
- **x64 聚合实参共享（性能/正确性）**：不再在函数/方法/闭包调用边界克隆聚合实参（值语义在 let/赋值/return/聚合字面量/闭包捕获/可变更新处克隆），消除数组实参递归的 O(n²) 内存；x64 语料 `game_codecs` 通过（199/200 金标一致），新增 `tests/x64/recursive_array_args.hydro`
- **测试与稳定性**：**618 passed, 0 failed**；冻结 golden 回归审计 **403/403**；x64 专项 **307/307**；跨目标审计 200 用例（182 金标一致/0 明确不支持/0 崩溃）；真实 x86-64 验证：WSL2 上（较早基线）`tests/x64` 正向/panic **107/107**、run+probes **103/103 通过/30 跳过**，当前 main 复验待 `win` 主机开机；真实 Windows 上 `tests/windows` 142 项 + `tests/x64` 106/106 通过、PE64 导入冒烟通过；game 测试运行器 **38 checks**；x64 数学逐位差分 10,873 例（累计 111,188 例）0 不一致；Parser/Sema/import 深度保护、泛型实例化上限与有界诊断修复栈溢出/挂起；44 组 stability smoke；20,000 例变异 fuzz 0 崩溃/挂起；ASan/UBSan 通过；基准 `fib 51.86ms / loop_sum 0.16ms / sieve 79.32ms / sort 103.00ms`（详见 `benchmarks/RESULTS.md`）

**仍属后续版本（0.5.x–1.0）**：x86-64 Linux 全语言面完成（307 测试、语料 199/200）；Windows W0–W5 已实现并真机验证（交互桌面人工验证 pending）；待真实 x86-64 裸机验证记录与 L1 特性（内联汇编/naked、freestanding、变量/类型调试信息、Map 哈希等）及性能优化（fib/调用优化、边界检查消除、Map 哈希、SSA/内联等）。**1.0 范围已扩展**：把主流语言的编程能力（语言/类型系统、标准库、工具链、系统编程语言能力、应用/游戏 profile）纳入 1.0 计划，并设计跨平台与 SSH→Windows 真机验证；见 [1.0_PLAN.md](1.0_PLAN.md) 与 [CROSS_PLATFORM.md](CROSS_PLATFORM.md)。

---

## 0.4.0 — 上一版本（2026-12-19）

在 0.3.0 基础上补全原生后端可用性并启动性能优化；官方测试 **249 项全部通过**（48/48 run 测试原生通过，44/44 探针，4/4 编译失败探针，native test 3 项）；全量差分审计 96/96 通过（0 mismatch/0 unsupported）。已完成：

- **原生并发**：纯系统调用 AArch64 线程/Channel 运行时（clone/futex/TPIDR_EL0 TLS 线程身份、线程安全分配器、Channel 全方法、JoinHandle join/join_capture、worker panic 捕获与主线程重抛）；`threads`、`thread_panic` 原生通过
- **原生 test 模式**：`hydrogen test --backend=native`，每个 test 在 worker 线程运行并捕获 panic，输出/退出码对齐参考；`native_test` 3 项检查
- **原生 C/C++ FFI**：动态 ELF（PT_INTERP/PT_DYNAMIC/DT_HASH/DT_NEEDED/JUMP_SLOT/PLT/GOT/eager binding）、C ABI 元数据表 + `--ffi-abi`、`--link` 映射、String↔C 字符串转换、`h_ffi_entry` TLS 桥接；ffi_demo 与自建 C/C++ 共享库（extern "C" 包装、libstdc++、异常捕获）原生通过；无 extern 程序仍为静态自包含 ELF
- **运行时对齐**：tcp_read(<=0)→4096、clock 首调用纪元、read_file 目录、write_file 0666、exec ENOEXEC 回退、parse_float hex/下溢/JSON core、JSON 浮点最短往返（对齐 to_chars）、数学 NaN 传播按 glibc 规则
- **性能第一轮**：标量局部变量寄存器提升（X19–X28 共 10 个）、整数复合赋值/二元运算/比较直接寄存器、while/if 条件分支融合、0/1 参数与叶子参数调用去栈、Int 排序快路径（h_rt_arr_sort_int）；fib/loop_sum/sort/sieve 均有改善（详见 CHANGELOG 与 benchmarks/RESULTS.md）
- **设计与分析**：`docs/FFI_DESIGN.md`（C/C++ FFI 完整设计与实现记录）、`docs/PERF_PLAN.md`（指令/周期级剖析与优化路线图，P0/P1 待实施）
- **GitHub 备份**：仓库公开于 https://github.com/XiaxiaStudio/hydrogen

**仍属后续版本（0.4.x / 0.5）**

- 原生运行时：TCP DNS/IPv6；FFI 阶段二/三（[ffi] abi、头文件解析/校验、数据符号/回调、`--ffi-symbol`、线程内 FFI）；剩余语义差异审计
- 性能（PERF_PLAN P0/P1/P2）：fib/调用与递归优化、边界检查消除、Map 哈希、字符串构建器、更多寄存器/目标导向代码生成、内联/循环优化等；目标接近 C++ 参考并在更多场景稳定快于 Go/Java（Array<Bool> 位打包已完成，见 0.5.0-dev）
- 新功能（默认顺序：语言特性→标准库→工具链）：trait 默认方法、`dyn Trait`、关联类型、泛型 trait 方法、`impl Trait`、迭代器协议（`Box<T>`/递归类型与 range/struct 模式已在 ARM64 落地）；有界 channel/结构化并发；正则/HTTP/日期时间/压缩/日志；LSP 补全/重命名、调试器 DWARF 等
- 切换默认后端并**彻底移除 C++ 后端**（固化 golden、删除 `codegen.cpp`/`h_runtime.hpp`/embed 流程，H 仅原生后端）
- x86-64 Linux 原生后端：阶段三 e 完成（307 项测试；全语言面：Map/IO/JSON、线程/Channel/TLS/test、TCP/DNS/IPv6、FFI/动态 ELF、Box/dyn/范围/结构体/数组模式、迭代器协议、关联类型/泛型 trait 方法、同步原语、系统编程切片与钩子、Set、调用约定/`#[link_name]`；语料 199/200 匹配，仅 aapcs64 ABI 夹具为 x64 明确不支持）；待真实 x86-64 裸机验证 → x86-64 Windows 目标（W0–W5 已完成并真机验证；交互桌面人工验证 pending）→ 自举

---

## 0.3.0 — 上一版本（2026-12-19）

在 0.2.0 基础上，把自研原生后端从“核心子集”推进到**完整核心语言 + 主要运行时内建**，并完成 x86-64 编码器基础设施。已完成：

**原生后端（ARM64，`--backend=native`）**

- 代码生成 v2：8 字节值槽、统一调用约定（`x0–x7`/`d0–d7`、闭包环境 `x8`）、泛型单态化、trait 静态分派、值语义深拷贝/借用判定、惰性常量、左到右求值顺序、动态 `format` 与 `eprintln`、辅助函数按需发射（clone/eq/str/cmp/fmod/format）
- 覆盖完整核心语言：结构体、枚举、`match`、`Option`/`Result`/`?`、闭包/高阶函数/字段函数、泛型、trait、`Map`、完整 `Array`/`String`/`Int`/`Float`/`Bool` 方法、浮点 `%`（FMSUB 精确余数 fmod）与 NaN 比较、浮点 15 位打印/格式化、`sort` O(n log n)
- 纯系统调用运行时模块（全部 AArch64 机器码，无 libc/libm）：`native_runtime`（基础，修复分配器 size 被 mmap 长度覆盖的缺陷）、`native_rt_str`、`native_rt_float`、`native_rt_map`、`native_rt_io`（env/read_line/文件/时钟/sleep/exec）、`native_rt_json`、`native_rt_math`（sin/cos/tan/log/exp）、`native_rt_net`（TCP listen/accept/read/write/close/connect）；各带独立自测（`tests/tools/rt_*_test`）
- 基础优化：简单右操作数寄存器运算、局部变量/数组索引/局部 push 快速路径、方法接收者求值顺序、`sort` 运行时堆排序、动态格式单次构造；原生基准从 0.2 的 5.3–7.9x C++ 改善到约 3.9–6.2x（未做寄存器分配/SSA/内联）
- 测试：`tests/native_probes/` 36 个语义探针、`tests/native_diff.py` 全量差分与 `native_diff_report.md`、`native_run_parity` 45 项、`tests/native/` 19 项；`make test` 共 **235 项**通过
- 示例：`examples/` 10 个示例均可原生运行（hello/fizzbuzz/fib/shapes/errors/word_count/json_tool/http_server/http_client/snake）

**x86-64 基础设施**

- `src/x64.hpp/.cpp`：x86-64 编码器（整数/控制流/SSE2 浮点/寻址/fixup）+ 静态 ELF64 生成器；`tests/tools/x64_selftest.*` 通过 objdump+capstone 反汇编对照与 qemu-x86_64 运行验证（152 指令用例/251 指令/290 检查/4 ELF 夹具）；尚未接入 H 代码生成，x86-64 H 后端未实现（见 `tests/tools/x64_notes.md`）

**仍属后续版本**

- 原生后端：线程/Channel（clone/futex 调度与运行时）、C FFI（动态链接）、TCP 的 DNS/IPv6、数学精度/大参数范围、JSON 浮点最短往返与 parse_float 19 位以上精度、寄存器分配/SSA/内联/循环优化（目标 ≤2x C++）、x86-64 H 后端与运行时、默认后端切换、自举

---

## 0.2.0 — 上一版本（2026-12-19）

0.2.0 是一个可用的稳定核心 + 完整工具链 + 实验性自研原生后端。已完成：

**语言核心**

- 词法/语法/AST/类型检查/诊断（文件:行:列 + 源码片段）
- 泛型、trait 静态分派、闭包、模块、常量、类型别名、测试块
- 模式匹配与穷尽性；`?`；`Option`/`Result`
- 线程（`spawn`/`join`）、channel、C FFI（`extern "C"`）
- JSON、时间、进程（`exec`）、TCP 内建
- 已修复的缺陷（节选）：泛型 trait impl 约束、闭包捕获向上传播、`for` 迭代期间修改保护、极值整数代码生成、切片负索引钳制、字面量推断增强、match 分支负数模式换行、保留类型名诊断、泛型枚举静态方法、具体泛型实例的 trait 实现等

**工具链**

- CLI：`run`/`build`/`check`/`test`/`new`/`init`/`fmt`/`lsp`/`version`/`help`
- 项目/包管理：`hydrogen.toml`、路径/git 依赖、版本约束、`hydrogen.lock`、缓存、`new`/`init`
- 格式化器：`hydrogen fmt`（幂等、保留注释/换行、`--check`）
- LSP：诊断、hover、definition、formatting、completion（成员/模式/路径）、嵌套 documentSymbol、局部与跨导入文件顶层 rename/prepareRename（46 项 LSP 检查；docs/LSP.md）
- 原生后端（ARM64，`--backend=native`，实验性）：自研机器码编码器、ELF64 生成器、纯系统调用运行时
  - 覆盖核心标量/字符串/数组/控制流/常量/部分内建；4 个基准和 fizzbuzz 可用原生后端运行
  - 不依赖 C/C++ 编译器、汇编器、链接器、libc/libm；ELF 约 64 KB，编译约 2 ms
  - 暂未覆盖结构体/枚举/match/闭包/泛型/trait/Map/并发/FFI/JSON/TCP；未优化（比 `-O3` C++ 慢 5–8 倍）；x86-64 未实现

**测试与基准**

- 154 项端到端检查全部通过：48 运行 + 1 测试块 + 47 编译失败 + 11 CLI + 8 项目 + 19 原生 + 8 格式化 + 4 HTTP + 8 LSP
- `make test-sanitize`（ASan/UBSan：前端、原生构建、生成代码运行）通过
- `make fuzz`（随机字节/token/示例变异，270 次编译器运行）0 失败
- 基准（ARM64 Linux，全新进程，3 次中位数，输出跨语言一致）：
  - H / C++：0.96x–1.31x（基本持平）
  - H / Go：1.30x–37.06x（几何平均约 4.1x）
  - H / Java：1.95x–73.24x（几何平均约 6.3x）
  - H / Python：4.27x–7641.60x；H / Node.js：4.01x–480.00x
  - 说明：`loop_sum` 中 C++/H 的循环被优化为闭式求和；Go/Java 含启动开销；完整数据见 [benchmarks/RESULTS.md](../benchmarks/RESULTS.md)

**文档**

- README、语言规范、编译器架构、路线图、变更记录、基准结果

---

## 原阶段计划（P0–P5）对照

| 阶段 | 状态 | 说明 |
|---|---|---|
| P0 规格与基准 | 已完成 | 规范、基准框架、垂直切片；后端由“纯 C”调整为“C++20 参考后端 + 自研原生后端” |
| P1 编译器 MVP | 已完成 | 词法/语法/语义/CLI/诊断/测试 |
| P2 核心语言完整化 | 已完成 | 泛型、枚举/模式匹配、trait、闭包、模块、Option/Result/`?`、FFI、并发、JSON/TCP、真实程序（JSON 工具、HTTP 服务/客户端、CLI 工具） |
| P3 性能达标 | 阶段完成（有保留） | 对 Go/Java 全部基准超过 10%–30% 目标；对 C++ 基本持平；对 Python/Node 显著更快。`loop_sum` 含闭式优化因素，已如实记录 |
| P4 原生后端 | 大部分完成（0.3.0） | ARM64 原生后端覆盖完整核心语言 + JSON/IO/时间/exec/TCP 内建，纯系统调用运行时，测试/差分/探针齐全；并发/FFI、深度优化、x86-64 H 后端、自举未完成 |
| P5 工具链与生态 | 大部分完成 | 包管理、格式化器、LSP 基础、标准库扩展、文档、测试/基准/sanitizer/fuzz 完成；调试器集成、包注册表/发布、完整 IDE 功能未完成 |

---

## 0.3.x — 原生后端收尾（0.3.0 后剩余）

0.3.0 已完成核心语言覆盖与主要运行时；收尾项：

- **并发**：基于 `clone`/`futex` 的原生线程与 Channel（`spawn`/`join`/`channel` 及 panic 传播），使 `tests/run/threads*` 原生通过
- **FFI**：原生后端 `extern "C"`（静态/动态链接或内置 libc 子集；至少支持测试用的 `strlen/atoi/abs/sin/cos` 等）
- **运行时补齐**：TCP DNS/IPv6；`clock()` 改为进程启动相对值；JSON 浮点 `to_chars` 最短往返与 parse_float 高精度；数学函数精度/大参数范围测试与文档化；exec ENOEXEC 回退等
- **性能**：表达式直接代码生成、寄存器分配（线性扫描）、内联、常量折叠/死代码消除、循环优化；目标把与 `-O3` C++ 差距从 ~4–6x 降到 ≤2x（挑战 ≤1.3x）
- **测试**：对剩余 unsupported 项补齐差分；运行测试原生化比例继续提升；CI 基准复测
- **x86-64**：复用 `src/x64.*` 实现 x86-64 版代码生成与运行时（见 0.4），并用 qemu/真机验证

退出标准：全部运行测试（除明确声明的 FFI/并发限制外）与示例在原生后端通过；基准差距 ≤2x；无外部工具链依赖的发布二进制可独立运行。

---

## 0.4 — x86-64 原生后端与自研工具链（预计 6–10 周）

- **已完成**：x86-64 机器码编码器 + 静态 ELF64 生成器（`src/x64.*`，SysV ABI 指令/寻址/SSE2，qemu 与反汇编验证；见 `tests/tools/x64_notes.md`）
- **待做**：把 `native_codegen` 移植为 x86-64 目标（或共享 IR 后端），配套 x86-64 运行时；复用 `x64::Asm` 并补齐 32 位/内存 ALU/round 等编码器缺口
- 自研汇编器/链接器（当前原生后端已不依赖它们；x86-64 后端同样无外部依赖）
- 更完整的 JIT 可选模式研究（非默认）
- 原生后端性能与 C++ 后端差距 ≤ 30%，Go/Java 对比在 CI 中固定版本复测

退出标准：Linux x86-64 与 ARM64 上原生后端通过差分测试；CI 基准报告几何平均与置信区间。

---

## 未来 1.0 — 语言、系统编程、应用/游戏与跨平台完善（长期）

> 范围与退出标准以 [1.0_PLAN.md](1.0_PLAN.md) 为准；跨平台与真机验证设计见 [CROSS_PLATFORM.md](CROSS_PLATFORM.md)。当前仍处 `0.x` 预开发，1.0 是完成度标准而非日期承诺。

- **语言与类型系统（1.0 L0）**：`dyn Trait`（对象安全规则/vtable）、关联类型、泛型 trait 方法、`impl Trait`、迭代器协议（`Iterator`/`IntoIterator` + 适配器）、`Box<T>`/递归类型与 range/struct 模式（ARM64 已有，x64 待接入）、运算符重载（L1）、同步原语（Mutex/RwLock/Condvar/Once/原子/屏障）、`async`/`await` + 显式 executor（L1）
- **系统编程语言能力（1.0 新增）**：`unsafe` 块、裸指针、`volatile`、`repr(C)`/packed/对齐、原子与屏障、调用约定与链接期 extern 符号、内联汇编/naked 函数（L1）、`no_std` 风格 core、panic handler/分配器钩子、可选自定义入口/产物与 freestanding 编译目标（`x86_64-none`/`aarch64-none`，L1，仅语言/编译能力）。**H 只是编程语言，不包含 OS/内核/UEFI/引导/驱动/用户态项目**（如社区基于 H 构建，属独立项目）
- **标准库**：`Set`、Map 哈希/性能、同步原语（ARM64/x64 完成，Windows 待接入）、正则/HTTP/日期时间/压缩/日志（按优先级；1.0 L1）；TLS/密码学仅受审计库绑定（1.x）；JSON/文件/进程/网络/线程全平台对齐
- **应用与游戏开发 profile（1.0 新增，用户确认）**：窗口/键鼠输入、2D 软件画布/精灵/位图字体、PNG/BMP/WAV 资源与 PNG 截图、音频基础、游戏循环、无头渲染测试；Linux X11/ALSA（FFI 系统库）、Windows User32/GDI32/WinMM（系统 DLL）、所有目标无头帧缓冲；示例小游戏（贪吃蛇/俄罗斯方块/乒乓球）三平台运行；3D/引擎/着色器/物理/主机与移动游戏平台属 1.x；详见 [1.0_PLAN.md](1.0_PLAN.md) §11 与 [CROSS_PLATFORM.md](CROSS_PLATFORM.md) §5.3
- **工具链**：调试信息（DWARF）/gdb/lldb、LSP 完整（模式绑定/成员补全/跨文件重命名）、文档生成/覆盖率/可复现构建（评估）、远程执行/测试（`--remote`、`remote_run.py`）
- **平台**：Linux ARM64（Tier 1，已完成）、Linux x86-64（Tier 1，1.0 完整 + 真机）、**Windows x86-64（Tier 1，PE64：Win64 ABI/GS/kernel32/Winsock/线程/FFI DLL/User32+GDI32+WinMM 图形音频 + SSH 真机验证）**；可选 freestanding 编译目标（L1，仅语言/编译能力，不含 OS 项目）；Windows ARM64/macOS/WASM 属 1.x
- **自举（决策门）**：若要求“纯自研全链路”，用 H 重写编译器（C++ 编译器仅作 bootstrap，两阶段自举验证）必须作为 1.0 前置；否则属 1.x。见 [1.0_PLAN.md](1.0_PLAN.md) §7
- **验证矩阵**：三平台真机（Linux ARM64、Linux x86-64、Windows x86-64 SSH）+ 游戏无头像素 golden（三平台）+ 真实窗口/音频在交互桌面手动验证；发布门禁包含全量测试/golden 审计/跨目标审计/sanitizer/fuzz/稳定性/性能不回归

---

## 性能目标与验证方法

- **对 C++/Rust**：不承诺全面更快；目标 0.9x–1.1x。当前实测 0.96x–1.31x（互有胜负）。
- **对 Go/Java**：目标 1.10x–1.30x。当前 4 个基准：对 Go 1.30x–38.85x（几何平均约 4.15x）、对 Java 1.79x–77.22x（几何平均约 6.39x），全部超过目标；需注意 `loop_sum` 的闭式优化与 JVM 启动开销，后续在 CI 固定版本复测并报告中位数/几何平均/置信区间。
- **对 Python/Ruby/Lua**：通常一个数量级；当前对 Python 4.27x–7641.60x、对 Node.js 4.01x–480.00x。
- **原生后端**：0.3.0 已从 5.3–7.9x 改善到约 3.9–6.2x C++；目标 0.3.x 先 ≤ 2x，再 ≤ 1.3x；寄存器分配/内联/循环优化后重新测量并如实报告。
- **公平性**：同算法、同输入、固定版本、全新进程（或明确预热）、中位数/几何平均、启动时间与二进制大小、编译时间均报告；不针对单一语言做单向特化优化。
- **不可作弊**：不隐藏失败基准；新增优化同时受益于所有实现路线（C++ 后端通过 g++，原生后端通过自身优化）。

---

## 长期方向（1.0 之后）

- WASM 目标、macOS 原生目标、增量编译、REPL、JIT 可选模式
- 社区/独立项目：基于 H 语言能力构建的操作系统、游戏引擎、框架等（不属于 H 语言项目本身）
- 包生态与框架（Web、CLI、数据处理）
- 形式化语义/类型系统证明（可选研究）
- 自研 TLS/密码学（不建议；优先受审计库绑定）
