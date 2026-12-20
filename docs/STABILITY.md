# Hydrogen 稳定性（Stability）

Hydrogen 的定位是**可长期使用、出错可预期**的编译型语言；稳定性与功能、性能同等优先。本文记录当前的稳定性保障、验证方式、已验证结果与明确不作为保证的边界。

## 1. 设计原则

1. **编译器绝不因输入而崩溃或挂起**：任何畸形/超大/深嵌套输入都必须以带位置的 `CompileError`（退出码 1）或正常成功结束，而不是信号终止、栈溢出或无限编译。
2. **诊断有界**：错误消息与源码片段长度有上限；超长单行、超长 token、超深嵌套不会产生无界输出。
3. **运行时错误显式 panic**：越界、除零/模零、非法移位、`assert`、`panic`、非法 channel 操作等以固定格式 `panic: <msg>` 输出到 stderr 并退出 101；不静默继续。
4. **测试与验证先于发布**：每个语言特性/修复必须有端到端测试；破坏性重构必须通过完整回归、冻结 golden、sanitizer 与 fuzz。
5. **未实现特性显式报错**：未支持的构造给出 `NativeUnsupported`（`native backend: ...` / `x64 backend: ...`）诊断，不生成错误代码、不回退到其他语言后端。

## 2. 编译器防崩溃措施

| 风险 | 措施 |
|---|---|
| 深层括号/块/if/数组/类型/模式导致解析器栈溢出 | Parser `NestGuard` 限制语法嵌套深度 **256**，超限报 `code is nested too deeply (limit 256)` |
| 超长左结合表达式链/深层 AST 导致 Sema 栈溢出 | Sema `DepthGuard` 限制递归深度 **512**（表达式/语句/块/类型/模式），超限报 `code is nested too deeply (limit 512)` |
| 深层 import 链导致加载递归栈溢出 | `loadFile` 限制 import 嵌套深度 **256**，超限报 `import nesting too deep (limit 256)` |
| 递归多态实例化导致无限代码生成/挂起 | 原生代码生成 `pushWork` 总量上限 **8192**，实例化类型深度上限 **32**；递归多态递归（如 `fn f<T>(x: T) { f([x]) }`）在编译期快速报错 |
| 超大字面量/标识符/源码行导致巨大诊断 | `formatDiagnostic` 限制消息长度 400 字符、源码行窗口 240 字符并加 `...`，caret 仍指向原位置 |
| 巨长语句/多函数/多局部变量 | 线性迭代处理或给出明确上限诊断（如原生帧 >4080 字节报错）；不会崩溃 |
| LSP 非法 `Content-Length`/坏 JSON/垃圾帧 | 严格数字校验、64 MiB 上限、坏帧忽略；畸形输入不抛未捕获异常 |
| 格式化器面对大文件/超深输入 | 超大单行 O(n) 处理；超深嵌套由 Parser 深度保护给出诊断 |

## 3. 运行时稳定性

- **纯系统调用运行时**：非 FFI 程序不依赖 libc/libm；堆由 mmap bump allocator 提供，分配失败（OOM）先释放锁再 panic；线程栈 mmap/clone 失败同样 panic 而非继续损坏状态。
- **并发**：`Channel` 有界/无界实现使用自旋锁 + FIFO + futex 事件字；`send` 等待期间 close 会被唤醒并 panic，不会丢唤醒；worker panic 在 join 时重抛；`h_rt_alloc` 线程安全。
- **边界检查**：数组/字符串索引、切片、除零/模零、移位范围、`filled_array`/容量等按语言规范检查并 panic；普通数组容量上限 2^28 元素、单次分配上限 4GiB，`h_rt_alloc`/`h_rt_arr_new`/`h_rt_arr_filled`/push 增长在算术前拦截回绕与超大请求（`filled_array(1, INT64_MAX)` 曾 SIGSEGV，现 `panic: out of memory` exit 101）；原生 sort 使用 mmap 临时缓冲失败时回退原地堆排序。
- **短路求值（条件融合）**：`&&`/`||` 仅在两侧均为可融合的简单比较/变量/字面量时走分支融合；复合表达式回退通用短路求值。修复 `if (1+1==3) && (1/0==0)` 误入 then、`if (1+1==2) && (1/0==0)` 不触发除零的 bug；`cond_shortcircuit*` 回归覆盖副作用与 while 条件。

- **ARM64 大帧长偏移局部加载**：`ldLocal` 在栈槽偏移 >256B 时原先用 X16 计算地址，会覆盖调用方暂存的 LHS（大函数中 Int 算术/比较/条件读到栈地址垃圾；由 x64 阶段三 a 对照测试发现）。现改为在目标寄存器自身计算地址；新增 `long_slot_ops`、`large_frame_repro` 回归（修复前必现错误，修复后与 x64 输出一致）；另有 `tests/x64_large_frame_diff.py` 随机大帧差分（20 例 + 先前 60 例对抗生成，ARM64 与 x64 输出/退出码/错误 0 差异）。
- **`Array<Never>` 字符串辅助空标签**：`a.map(|x| panic("boom"))` 产生 `Array<Never>`，`emitStrHelper` 对 Never 元素调用 `ensureStrHelper` 返回空标签并 `bl ""`，汇编报 `undefined symbol ''`；现空标签时输出占位 `<never>`（该路径运行期不可达），`map_panic_lambda` 回归通过（panic 101）。
- **`if let` / `while let`**：解析期脱糖为 match/loop；synthetic 通配分支不参与不可达诊断；scrutinee 每轮求值一次；绑定只读且仅 then/body 可见；模式矩阵/深度/预算保护沿用 match；LSP 对模式绑定 hover/definition 不崩溃；11 个 compile_fail 与 3 个 probe 覆盖类型/作用域/panic。
- **x86-64 Linux 阶段三 e（Map、IO/JSON 已完成）**：`x64_codegen/x64_runtime` 采用与 ARM64 相同的栈槽暂存/16B 对齐/callee-saved 约定；OOM/负容量/溢出先行校验；不支持构造抛 `x64 backend: ...`；值聚合按具体类型深克隆/相等；guard 匹配后求值/false 落入下一分支；or-pattern 左到右短路；Map 布局 32B header/16B entry、线性扫描、缺失 key panic `key not found`、增长溢出前 panic out of memory、值语义深克隆与顺序无关相等、`Map {}` 空字面量需类型标注、`for` 迭代 Map 由 sema 拒绝；数组/字符串 for 与索引边界检查；动态格式串 panic 与 ARM64 一致；NaN min/max 与 ARM64 golden 一致；- **x86-64 Linux 阶段三 e（Map、IO/JSON 已完成）**：`x64_codegen/x64_runtime` 采用与 ARM64 相同的栈槽暂存/16B 对齐/callee-saved 约定；OOM/负容量/溢出先行校验；不支持构造抛 `x64 backend: ...`；值聚合按具体类型深克隆/相等；guard 匹配后求值/false 落入下一分支；or-pattern 左到右短路；Map 布局 32B header/16B entry、线性扫描、缺失 key panic `key not found`、增长溢出前 panic out of memory、值语义深克隆与顺序无关相等、`Map {}` 空字面量需类型标注、`for` 迭代 Map 由 sema 拒绝；数组/字符串 for 与索引边界检查；动态格式串 panic 与 ARM64 一致；NaN min/max 与 ARM64 golden 一致；Float 格式化/位精确数学（软件 FMA）与 ARM64 逐位一致；String/Array 方法边界与 panic 一致；闭包/函数值按值捕获（聚合深克隆）、间接调用 ABI（R10 环境指针 + RAX）、高阶方法边界/短路/值语义与 ARM64 一致；泛型单态化/工作队列上限（深度 32/预算 8192，超限清晰诊断、无挂起/崩溃）、泛型数据/方法、trait 派发/默认方法、实例/静态方法、接收者/实参求值顺序与调用边界克隆、多 trait 选择与 inherent 优先级与 ARM64 一致；`tests/x64/run_x64_tests.py` **307 项通过**；跨目标审计（`tests/x64_corpus_audit.py`）200 用例 **199 金标一致 / 1 明确不支持 / 0 崩溃超时**。
- **无共享可变状态**：值语义与按值捕获减少数据竞争面；`spawn` 是唯一创建线程的方式。
- **match guard/or-pattern**：带 guard 分支不计入穷尽性；模式矩阵步数预算 500,000（超限诊断而非指数挂起）；or-pattern 暂禁变量绑定以防绑定不一致；Parser/Sema 深度保护覆盖新模式递归。
- **Array<Bool> 位打包（0.5.0-dev）**：`[len, cap, 64-bit words...]`（LSB-first），容量上限 2^48 并对增长/越界/负容量/尾部位清零做检查；`rt_barr_test` 覆盖 0..130 与 63/64/65 边界、panic 消息与 ASan/UBSan，`bool_array_edges` 覆盖切片/反转/克隆/Map 值转换等；sieve 176.42→79.32ms（位打包 → 常量存储特化 → 表达式内块寄存器提升；配对 107.48→78.76ms）、RSS 9.7→5.9MB。

## 4. 已验证结果（0.5.0-dev 当前提交）

- **端到端测试**：`python3 tests/run_tests.py` → **618 passed, 0 failed**（运行 134、原生运行 134、编译失败 199、CLI 11、项目 8、原生后端 19、语义探针 51、原生 test 3、格式化 8、HTTP 4、LSP 46、测试块 1）。
- **冻结 golden 回归审计**：`python3 tests/native_diff.py --write-report` → **403/403 passed**（run 134 + probe 51 + native 15 + compile_fail 199 + probe_compile_fail 4）。
- **稳定性冒烟（ASan 编译器亦通过）**：`python3 tests/stability_smoke.py` → **44 cases, 0 failures**：深嵌套/超长 token/畸形字节/无效 UTF-8/深 import/递归多态/超大单行格式化/畸形 LSP 帧/并发与 JSON/panic 运行时压力；每项检查超时、信号终止、stderr 上限。
- **fuzz**：`python3 tests/fuzz_smoke.py` → 270 次编译器运行 0 失败；可复现的大规模变异 fuzz `python3 tests/fuzz_campaign.py`（默认 5,000 例；`--cases/--seed` 可调）→ 5,000 例 + 2,000 例两轮 0 失败；`fuzz_smoke` 另以新种子 450 次运行 0 失败；此前 20,000 例变异 `hydrogen check` 与 3,000 例前缀 fuzz 0 崩溃、0 挂起、0 超时；ASan/UBSan 编译器下 `fuzz_campaign` 亦跑 2,000 例（`HYDROGEN_BIN=build/hydrogen_asan`）及修复后 1,000 例 0 失败。
- **ASan/UBSan**：`bash tests/run_sanitizers.sh` 覆盖前端扫描、原生构建扫描、代表性程序管线与 x64 测试（历史记录：288 项时通过无报告；W3 后待最终复核）；`HYDROGEN_BIN=build/hydrogen_asan python3 tests/stability_smoke.py` 44 cases 通过；`rt_barr_test` 亦在 ASan/UBSan 下通过。
- **格式化**：`./build/hydrogen fmt --check --quiet` 通过（含仓库全部 `.hy`）。
- **运行时模块自测**：`rt_net` 457 checks、`rt_str` 857 cases、`rt_word` 184、`rt_sort` 29、`rt_barr`、`rt_thread`、`rt_float`、`rt_map`、`rt_io`、`rt_json`、`rt_math`、`ffi_stage2` 96、`ffi_prod`。

- **x64 数学与格式化逐位一致**：`tests/tools/x64_math_test.cpp` 将 x64/ARM64 数学运行时（sin/cos/tan/log/exp/pow + 软件 FMA）对同一批输入比较原始 64 位结果：默认 10,873 例 + 多种子累计 111,188 例 0 不一致；199 个 Float 格式化值、432 行随机 String/Array 方法差分与 ARM64 逐字节一致；`tests/x64_large_frame_diff.py` 20 例随机大帧差分 0 差异。
- **真实 x86-64 验证（2026-12-20，最新 main fe2fcd1）**：经 `win` 主机上的 WSL2（`docker-desktop` 发行版，Linux x86-64 内核）运行 `tests/x64` 套件（`--exclude` 排除需动态 glibc 的 FFI 夹具与需 mock DNS 的夹具）**200 passed, 0 failed**；`--suite corpus`（run+probes，`--exclude ffi_demo`）**166 passed, 0 failed, 12 skipped**（跳过均为 x64 明确不支持：7 数组模式/Set + 5 系统钩子夹具；`ffi_demo` 需动态 glibc 而 `docker-desktop` 无）。WSL 环境无 `/lib64/ld-linux-x86-64.so.2`（动态 FFI 夹具不可运行）；裸机 x86-64 仍不可用。此前（2026-12-19，较早基线）：`tests/x64` **107/107**、corpus **103/103 通过、30 跳过**； qemu 用户态验证，裸机 x86-64 主机仍不可用。远程运行器自测（fake-ssh Linux 协议、真实 Windows 文件捕获、PE64 导入冒烟、WSL x64 子集）22–23 项通过；真实 Windows 上 PE64 导入 `GetStdHandle`/`WriteFile`/`ExitProcess` 的 hello 输出与退出码 7 实测正确。
- **游戏/图形 profile（ARM64 无头/纯 H 库）**：PNG/BMP/WAV 编解码对损坏/截断/超限输入返回清晰错误（尺寸/像素/内存上限、CRC/Adler 校验）；无头帧哈希确定性、脚本输入确定性、X11 无 DISPLAY 清晰错误；`tests/run/game_*` 4 项、`tests/games/run_game_tests.py` 38 项通过；真实窗口/音频未在桌面验证。
- **x64 聚合实参共享与减法修复**：ARM64 大立即数减法回归 `large_literal_sub`；x64 调用边界不再克隆聚合实参，值语义由 let/赋值/return/字面量/闭包捕获/可变更新保证；`tests/x64/recursive_array_args.hy` 与语料审计（166 = 159/7/0）验证。
- **真实 Windows 验证（2026-12-20，Windows W0–W5；下列 W0+W1 为历史记录）**：主机 `win`（Windows 11 专业工作站版）上，H 生成的 PE64 通过 `tests/windows/` 全部夹具 **424 项**（17 夹具：hello/panic 退出 101/assert/exit/eprintln/UTF-8/空/纯语言/JSON/args/env/stdin/files/time/clock/exec + 196 KiB 大输出；15 项 CLI）与 `tests/x64` 可构建夹具 **152/152**（与 Linux golden 逐字节一致；POSIX `exec` 相关夹具用 `.win.out` 覆盖）；W0 阶段曾验证 142 项 + 106/106（2026-12-19）；本地 Windows 目标结构/CLI 测试 **140 项**（W0 合并时；PE 元数据加固后 **288 项**，含 PE 头/节/导入/IAT/FF25 桩/入口序列 + 校验和/版本资源/清单，`x64_pe_test` 60 项）。运行目录为用户在 360 Safe 中设为信任区的 `F:\H`（`F:/H/hydrogen-remote`）；切换至该目录后 360 ESG 日志无新 HIPS 事件（此前 `%TEMP%` 运行时反复弹窗）。合并 W0 后的 ASan/UBSan 在 main 上通过（当时 x64 130/130；随后 IO/JSON、dyn Trait 与游戏库合并，x64 现为 307 项（W3 后），sanitizer 已在分支上通过、main 待最终复核）；ARM64/Linux 回归 513 tests / 403 golden / x64 288 / 语料 166=159+14。

## 5. 明确的边界（不作为保证）

- **用户程序无限递归/过深递归**：原生程序使用系统/线程栈，超过栈容量会由内核以 SIGSEGV 终止（与 C/Rust 等原生语言相同）；不会转为 H panic。请避免无界递归；线程栈固定 1 MiB。
- **bump allocator 不回收内存**：长期运行或大量分配/线程的程序 RSS 会增长；没有 GC。OOM 路径会 panic，但不能保证在系统内存耗尽时仍可运行。
- **编译期资源**：编译器没有内置超时/内存硬上限（由操作系统与调用方控制）；已对已知递归/展开路径设置上述结构上限，但不能证明任意恶意输入的最坏复杂度。
- **FFI 边界**：FFI 仅保证主线程安全；C `float`、按值结构体/枚举、回调、数据符号、可变参数、C ABI >8 参数、C++ 重载/模板不支持；不运行 `__libc_start_main`/atexit/静态析构/flush。
- **并发能力边界**：无 async/await、select、任务取消/超时、结构化并发；线程栈与队列节点不回收。
- **平台**：ARM64 Linux 完整（含 Int 范围/struct/数组模式：区间矩阵穷尽性/不可达 arm、struct product 矩阵、数组长度+元素矩阵、非字面量/非整数/反向/空区间/字段未知/重复/缺失/跨 or 绑定等诊断，嵌套/guard/if-let/while-let）；x86-64 Linux 全语言面完成（数组模式、`Set<T>`、系统编程切片与钩子、同步原语、调用约定/`#[link_name]` 均已支持；307 项 x64 测试、语料 199/200，仅 aapcs64 ABI 夹具为 x64 明确不支持；e2e 618、golden 403/403、windows local 765、真机 768、games 本地 38/Windows 51）；x86-64 Windows 为 **W0–W5**（PE64 生成、Win64 运行时 write/exit/alloc/entry、PE 元数据、栈 8 MiB；W1 args/stdin/env/文件/时间/exec；W2 线程/TLS/Channel/JoinHandle/worker panic 捕获/test 模式；W3 Winsock2 TCP/DNS/IPv6 + JSON/Map；W4 `extern "C"` FFI（LoadLibraryW/GetProcAddress、Win64 ABI、`--link` DLL）；W5 纯 H User32/GDI32/WinMM 图形音频后端 + 三示例无头 golden + Windows 启用 unsafe/裸指针/volatile/布局/repr；真实 Windows 上 `tests/windows` 768 项 + `tests/x64` 173/173 可运行夹具 + games 51 通过；F:/H 信任目录；真实窗口/音频交互桌面人工验证 pending）；尚未自举。
- **验证方法**：以上为端到端测试、冻结 golden、确定性稳定性冒烟、随机 fuzz 与 sanitizer 的实证结果，不构成形式化证明；尚无覆盖率门禁与 CI 自动化。
- **未实现语言特性**（`impl Trait`、泛型 trait 参数、async/await、运算符重载、宏/反射、有符号/指针原子、内联汇编/naked、`no_std` core 钩子、调用约定属性；数组模式/`Set<T>` 为 ARM64 专属，x64/Windows 明确诊断拒绝）以明确诊断拒绝，不保证与未来版本行为兼容。

## 6. 复现与扩展

```bash
make -j4
python3 tests/run_tests.py
python3 tests/native_diff.py --write-report
python3 tests/stability_smoke.py
python3 tests/fuzz_smoke.py                 # 可用 FUZZ_SEED/FUZZ_ITERS 扩大
python3 tests/fuzz_campaign.py              # 大规模变异 campaign（--cases/--seed）
python3 tests/x64_corpus_audit.py           # 166 个语言用例跨目标审计（金标一致或明确不支持）
python3 tests/x64_large_frame_diff.py       # 20 个随机大帧程序 ARM64 vs x64 逐字节差分
bash tests/run_sanitizers.sh                # 较慢：ASan/UBSan 编译器+扫描
./build/hydrogen fmt --check --quiet
```

稳定性回归流程：任何涉及 Parser/Sema/代码生成/运行时的修改都应同时运行上述命令；对新增错误路径补充 `tests/compile_fail` 或 `tests/run`（panic 用 `.exit=101` + `.err`）或 `tests/stability_smoke.py` 用例。
