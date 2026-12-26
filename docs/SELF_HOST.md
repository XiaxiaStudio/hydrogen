# 自举架构与实施计划（2.0）

> 状态：**M0 规划（2026-12-26）**；尚未开始 H 版编译器实现。依据 [2.0_PLAN.md](2.0_PLAN.md)：自举是 2.0 的硬门槛（M2 不通过不宣布 2.0），C++20 编译器在过渡期保留为 bootstrap 与差分 oracle；**语言保持 1.x 兼容**。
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

## 4. 建议仓库布局（M1 开始落地）

```text
selfhost/                  H 编写的自举编译器源码（M1 起逐步加入）
  src/main.hydro           CLI 入口（check/build/run/test/fmt/... 分阶段启用）
  src/diag.hydro           诊断/分类/JSON 输出（对齐 H0xxx）
  src/lexer.hydro          词法
  src/parser.hydro         语法 + AST
  src/types.hydro          类型表示/解析/布局
  src/sema.hydro           语义分析/单态化/诊断
  src/emit_*.hydro         代码生成与 ELF/PE/运行时发射（M2）
  src/host.hydro           编译器宿主操作（文件、目录、进程）封装
  tests/                   自举专用夹具（M1+）
tests/selfhost/            差分与 M0/M1/M2 门禁脚本（M0 已建骨架）
```

- 模块边界按现有 C++ 分层镜像，但允许为 H 重写更合理的内部表示（不要求逐行翻译）；对整型宽度、字符串字节语义、Map 顺序与错误路径必须与 SPEC/金标一致。

## 5. 里程碑（与 2.0_PLAN 对齐）

| 里程碑 | 内容 | 退出标准 |
|---|---|---|
| **M0（本次）** | 计划/决策冻结；SPEC 增量草案；本架构；弃用清单；差分骨架与 M0 检查入口 | `tests/selfhost/run_m0_checks.py` 通过；文档审阅 |
| **M1 — H 前端对齐** | H 实现诊断/词法/语法/AST/类型/sema 与 CLI `check`（及可选的 `fmt`/`doc`）；`selfhost` 由 stage0 构建 | 对全部 `tests/compile_fail/*.hydro` 与 `tests/run/*.hydro` 的 `check --message-format=json` 与 C++ 参考逐字节一致（或差异全部有明确记录/已修复）；LSP/编辑器可用前端库 roadmap |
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

## 7. 验证与 CI 入口（M0 已提供）

- `python3 tests/selfhost/run_selfhost_diff.py --reference build/hydrogen --candidate <H版或参考>`：对 `check --message-format=json`（compile_fail + run 可前端检查用例）与 `build`+运行（纯输出 run 夹具）做参考/候选逐字节/退出码差分；默认 `--suite smoke`，`--suite all` 跑全部可枚举前端用例。M0 以参考==候选做自洽烟测，并验证能够检测到人为差异。
- `python3 tests/selfhost/run_m0_checks.py [--with-npm]`：M0 契约检查（文档/版本/自举差分/可选 npm 包自检）；可由任意 CI 直接调用（当前仓库未启用托管 CI 配置文件）。
- 长期门禁：`tests/release_check.py` 保持 1.x 回归；M2 门禁将替换/扩展为 H 版编译器驱动全部测试（保留 C++ 参考回归对照）。

## 8. 决策记录（2026-12-26，用户确认启动 M0，按建议默认执行）

- 自举作为 **2.0 硬门槛**（M2 gate）。
- **语言 1.x 向后兼容**；不做无收益破坏；清理项只走弃用周期（见 [DEPRECATIONS.md](DEPRECATIONS.md)）。
- 自举采用 **分阶段/H 前端先行**，C++ 版保留为 bootstrap 与 oracle，不一次性重写。
- `async/await` 以**基础最小集在 2.0（M3）**、完整生态 2.x 推进；用户 Iterator/IntoIterator 先做设计门。
- 1.2.x 维护与 2.0 M0/M1 可并行，但 2.0 不基于未验证的平台声明发布。
