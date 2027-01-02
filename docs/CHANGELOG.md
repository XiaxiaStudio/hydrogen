# Changelog

> **版本策略**：1.0.0 于 2026-12-20 正式发布；**1.1.0 同日发布**（源文件扩展名改为 `.hydro`，breaking change）。0.1.0–0.5.0-dev 为 0.x 预发布阶段（GitHub Release 标记 pre-release）。1.x 遵循语义化版本；发布门禁见 [RELEASE_CHECKLIST.md](RELEASE_CHECKLIST.md)。历史 `0.1.0` 与 `0.2.0` 的源码快照未保留，仅保留版本记录页。

## 1.6.1 中文帮助（2027-01-02）

- **帮助文本本地化**：`hydrogen help`/`--help`/无参数与 `fmt`/`tour`/`explain`/`doc`/`config`/`doctor` 的 `--help` 在 `lang=zh-CN` 时输出中文（用法列表、后端/目标/Windows 限制/FFI/设置说明）；`explain --list` 标题 `诊断码：`/`主题：`、提示与无参数用法同步中文化；默认英文输出保持 1.6.0 原文。
- **语言来源**：与诊断一致（`--lang` > `HYDROGEN_LANG` > 项目 `[compiler]` > 全局配置 > `en`）；`docs/SETTINGS.md`、`SPEC.md`、`DIAGNOSTICS.md` 更新帮助语言说明。
- **版本/包**：`src/main.cpp`（4 处）、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`（1.6.1.0）、`npm/package.json` 同步 **1.6.1**；npm 包继续附带 `examples/`、`stdlib/`、`docs/`。
- **测试/验证**：tooling 新增 `help/zh-main`、`help/config-lang-precedence`、`help/command-zh`、`help/explain-list` → **65/65**；`release_check` **18/18**（run_tests 742、x64 309、games 38 等，fmt 干净）；winsrv host **62/62**；Linux 4,934,944 B sha256 `f851d2e5…`、Windows 8,819,585 B sha256 `aa80f812…`；Windows `--lang zh-CN help`/`config --help` 实测中文正常。
- **发布记录（2027-01-02）**：发布提交/标签 `4cd0217451f6167633b0a4ae9758545c443b23f6` / `v1.6.1`；Reference compiler checks run **53219119130** success；npm-publish run **53219360367** success（约 2m51s）；npm `@xiaxia212/hydrogen@1.6.1`（latest，provenance，gitHead `4cd0217…`，shasum `e7a0706a…`、integrity `sha512-qYlK8WLQatVO9lv7SvKYaOETz/YNKS3aJ8TYuOvoi7WTxVgRWX4zgkH3Qqbdo4uykxRa1AfPAEif/B+/QXRUKQ==`）；registry tarball 6,175,151 B sha256 `422f65b2347eeac4d9dea7e85e182c736cb181fea9bfd82b0700c7c96437e193`；GitHub Release `v1.6.1` 资产同名/同 sha256；registry 安装验证 version=1.6.1、中文 help/config --help 正常。

## 1.6.0 编译器设置与中文诊断（2027-01-02）

- **编译器设置（`hydrogen config`）**：新增 `src/settings.{hpp,cpp}`（简单 TOML 全局配置、校验/规范化、环境变量、四层合并）；`hydrogen config list|get KEY|set KEY VALUE|unset KEY|path`；项目 `hydrogen.toml [compiler]`（`Manifest::compiler`）；全局配置路径（Linux `$XDG_CONFIG_HOME`/`~/.config`、Windows `%APPDATA%`、`HYDROGEN_CONFIG` 覆盖）；优先级 CLI > 环境 > 项目 > 全局 > 默认。
- **设置项**：`lang`（en/zh-CN，别名 zh/cn/中文/en-US 等）、`color`（auto/always/never）、`default-target`（auto/aarch64-linux/x86_64-linux/x86_64-windows，别名 host/x64/win64 等）、`message-format`（human/json）。全局 CLI 参数 `--lang`/`--color`/`--default-target` 可在子命令前后；`run --` 后程序参数不被截获；`default-target` 作用于未显式 `--target` 的 build/run/check/test；`--message-format` 既有优先级保留；`doctor` 显示有效设置/来源/配置文件与配置后的默认目标。
- **中文诊断（en/zh-CN）**：`src/common.cpp` 增加语言/颜色存储、全部诊断码中文 help、约 150 条常见消息正则翻译（标签 `错误:`/`帮助:`）；未翻译回退英文；JSON 的 message/help 本地化，code/severity/file/line/column/source 不变，title 沿用既有中文标题；`color` 对 `error`/`help` 标签着色，JSON 不着色，`auto` 仅 POSIX TTY 且非空 NO_COLOR 禁用，Windows auto 关闭。
- **CLI/文档/工具**：`printUsage`/`doctor`/`explain` 新增 `settings` 主题；`docs/SETTINGS.md`；`SPEC.md`（v1.6.0 标题、§15.1/§15.2/§15.4/§15.9）、`DIAGNOSTICS.md`、`npm/README.md`；版本同步 1.6.0（5 文件）；H 自举/selfhost 未触碰。
- **测试**：tooling 新增 15 项（config defaults/path/set-get-list/normalize/unset/invalid/project-override/precedence/default-target/program-args、zh human/json/fallback、color、doctor settings）→ **61/61**；`run_tests.py`、x64、learn、release_check、host_tests 增加用户设置环境隔离（HYDROGEN_CONFIG 指向不存在文件、清除 HYDROGEN_* 变量）。
- **验证（2027-01-02）**：`release_check.py --skip-build` **18/18**（run_tests **742/742**、tooling **61/61**、learn 13/13、agent_eval 25/25、GC 14+34、x64 309/309、games 38/38 等；fmt 干净）；Linux/Windows 1.6.0 构建成功；winsrv host **62/62** 及 Windows 中文诊断/设置实测通过。
- **发布记录（2027-01-02）**：发布提交/标签 `3d76e62babc3735237898ffdac9f46535a099c88` / `v1.6.0`；Reference compiler checks run **53164535122** success；npm-publish run **53164823513** success（约 2m26s）；npm `@xiaxia212/hydrogen@1.6.0`（latest，provenance，gitHead `3d76e62…`，shasum `77cbc38b…`、integrity `sha512-83G7WTmj45rYDmWZmYzYFNKG6DSs7EaAFLV1hXvAuSOZCdRbsMvy+RVUWYzl1On92ZNuXS6YCjcsO5VSNSpafA==`）；registry tarball 6,166,027 B sha256 `5d7cb38e6bbc47e71991b513fb492df2c4a6465f592c567e62af9b01209707b9`；GitHub Release `v1.6.0` 资产同名/同 sha256；registry 安装验证 version=1.6.0、hello 与 `--lang zh-CN` 诊断正常。

## 1.5.1 npm 包补全 examples/stdlib/docs（2027-01-01）

- **npm 资源分发**：`npm/package.json` 的 `files` 新增 `examples/`、`stdlib/`、`docs/`；`npm/scripts/prepare-package.js` 在 prepack 阶段从仓库根复制这三处（跳过 `__pycache__`/`.DS_Store`）并打印文件数与大小。安装 npm 包后可直接运行包内示例/标准库，无需克隆仓库。
- **npm README / 版本**：包内 README 重写至 1.5.1（包根定位、GUI 示例 Linux/Windows 构建/无头运行、1.5.0 语言特性、H 冻结说明）；版本文件 `src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json` 同步 **1.5.1**；`.gitignore` 忽略打包生成的 `npm/examples/`、`npm/stdlib/`、`npm/docs/`。
- **验证**：本地 `release_check.py --skip-build` **18/18**（run_tests **742/742**、tooling 46/46、learn 13/13、agent_eval 25/25、GC 14+34、x64 309、games 38 等；fmt 干净）；Windows winsrv host **62/62**（winsrv 用 `build/win/hydrogen.exe` 1.5.1）；本地 `npm pack` 6,022,299 B / 153 文件（examples 42、stdlib 34、docs 71），本地安装后 version=1.5.1、hello 与包内 gui_demo 无头运行正常（hash=751b61435811749a）。
- **发布记录（2027-01-01）**：发布提交/标签 `fc0170675b05418977111f6f24679b23bcde03fa` / `v1.5.1`；Reference compiler checks run **53159801222** success；npm-publish run **53160071236** success（约 1m46s）；npm `@xiaxia212/hydrogen@1.5.1`（latest，provenance，gitHead `fc01706…`，shasum `4f0a608e…`）、registry tarball 5,972,080 B sha256 `e716e05811358965b9188dd6fc09bf76fbc08ee18219c2991d93bd03556658d5`；GitHub Release `v1.5.1` 资产同名/同 sha256；registry 安装验证 version=1.5.1、`examples/hello.hydro` 与包内 `gui_demo` 无头运行正常。

## 1.5.0 原 2.0 语言增量 MVP（参考编译器；H 自举冻结）（2027-01-01）

### Added / Changed

- **范围重定（方案 2，用户决定）**：1.5.0 改为在 C++ 参考编译器上完成原 2.0 语言增量并发布；H 自举冻结为实验性/后续目标，不作为 1.5.0 门槛。CI/发布改为 `reference-checks`（参考全量回归）与 npm Trusted Publishing（不再构建/要求 H bootstrap seed）；文档见 `docs/2.0_PLAN.md` §12、`docs/SPEC_2.0_DELTA.md`。
- **泛型 trait 声明**：`trait Convert<T>`、`impl Convert<Int> for X`、`T: Convert<Int>`、关联类型/supertrait/默认方法、静态分派单态化（ARM64+x64）与 `dyn` 拒绝/对象安全诊断；新增 4 正例 + 22 compile_fail。
- **显式类型实参补齐**：`Map::<K,V>::new()`、`Map::new::<K,V>()` 与期望类型推断；静态构造器误用归 `H0304`；新增 1 正例 + 4 compile_fail。
- **用户 `Iterator`/`IntoIterator` 设计门冻结**：保留内建 `Iterator<T>`；冻结 `Iter<T>`/`IntoIterator<T>` 协议、`for` desugar、值语义/GC/`dyn` 边界；1.5.0 不实现，推迟 2.x（依赖 `mut self` 可变接收者）。
- **const 泛型最小集（仅 Int）**：struct、自由函数、固有 impl 支持 `const NAME: Int`（类型参数之后）；实参为非负整数字面量/可见 Int 顶层常量/外层 const 参数且必须显式写全；`N` 在函数/方法体内作编译期 Int 值；不同 const 值为不同具体类型并分别单态化（ARM64+x64）；不引入内建 `Array<T,N>`。方法级 const 参数、trait impl/trait/enum/类型别名的 const 参数首版不支持。新增 `tests/run/const_generics.hydro`、`tests/x64/const_generics.hydro` 与 9 个 compile_fail；`SPEC.md` §6.1、`SPEC_2.0_DELTA.md` §3、`DIAGNOSTICS.md` 与 LSP/fmt 同步。
- **基础 async/await 与最小结构化并发**：`async fn`/`.await`（仅自由函数、上下文关键字，`.await` 在 async 上下文外保持字段访问兼容）；`Task<T>` 与 `block_on`、`join_all`、`select`、`Task.cancel`/`Task.timeout`；任务在调用时立即启动（线程支持 eager 模型），worker+watcher 双线程 + 1 ms 轮询，通过内部 `__join_capture` 捕获 worker panic 并跨 `.await`/任务链传播；取消为协作式并在 `.await` 检查点级联到子任务；结果通道单消费者。实现由 prelude 组合现有线程/Channel/JoinHandle（未使用 async 不发射相关泛型函数）。新增 `tests/run/async_basic.hydro`、`async_gc_stress.hydro`、`async_panic.hydro`（panic 传播 exit 101）、`tests/x64/async_basic.hydro` 与 4 个 compile_fail（async main/method、外部 await、非 Task await）；`SPEC.md` §4.2/§8/§12/§13、`SPEC_2.0_DELTA.md` §5、`DIAGNOSTICS.md`、`docs/learn/05-systems-unsafe-ffi.md` 与 LSP/doc/fmt 同步。限制：不支持 async 方法/trait 方法与 async 块/闭包、无异步 IO adapter/无栈状态机/高性能 executor、取消不强制终止 CPU 循环。
- 参考全量门禁（2027-01-01，`tests/release_check.py --skip-build`，QEMU/X64_TOOLS 已配置）：**18/18 步通过**——run_tests **742/742**、tooling **46/46**、learn **13/13**、agent_eval **25/25**、runtime-safety **12/12**、GC ARM64 **14/14** + x64 **34/34**、golden-audit **496/496**、DWARF **272/272**、x64 **309/309**、x64-corpus **231（228 matched / 1 unsupported / 0 failures）**、stability 44、large-frame 20、games **38/38**、win-structural **765/765**、remote-selftest 20、x64-selftest ALL CHECKS PASSED、fmt 干净；compile_fail 261 个全部命中已登记类别（无 H0900）。
- Windows 云端（winsrv，Windows Server 2022）：MinGW-w64 GCC 14-posix 交叉构建 `hydrogen.exe` 1.5.0（8,523,302 B，sha256 `f93cfd14…`；Linux ARM64 4,698,888 B）；host 测试 **62/62**（首次默认 TEMP 下 lesson-5 夹具 exe 被 Defender 误报拦截，改用排除目录 TEMP 后全过，环境问题非回归）；PE 远程套件 **768/768**；`async_basic` Windows 产物在 winsrv 运行输出与 ARM64 金标一致。
- 发布记录（2027-01-01）：发布提交/标签 `4de914781765f05e650ac394e92cc3c6948648a0` / `v1.5.0`；Reference compiler checks run **53147595474** success；npm-publish run **53147854733** success（约 2m24s）；npm `@xiaxia212/hydrogen@1.5.0`（latest，provenance，gitHead `4de9147…`，shasum `25b1131a…`）、registry tarball 4,947,449 B sha256 `5810f3837c67e4e95c44498202f531edd05489315e84866bc939c0d4df51617f`；GitHub Release `v1.5.0` 附同名/同 sha256 tarball（无 H 资产）；registry 安装验证 version=1.5.0、`examples/hello.hydro` 输出 `Hello, Hydrogen!`。

## 1.4.26 M3 首批语言增量 + H 512MiB GC + H x86_64-linux 后端（2027-01-01）

### Added / Changed

- **M3 语言增量（参考 C++ 与 H `hc` 同步，task-95 完成）**：
  - 声明级 `where`：`fn`/方法/`impl` 支持 `where T: Trait + ...`，与内联 bound 合并且去重；未知类型参数、泛型 trait bound、struct/enum 上的 where bound 走既有诊断（`tests/run/where_clause.hydro`、`where_clause_more.hydro` 等）。
  - 关联类型默认值：`trait T { type Item: Show = Int; }`；impl 省略时继承默认、显式绑定可覆盖；默认在 trait 作用域校验并在 impl 以 `Self` 解析，`Self::Item` 与泛型投影均可用（`tests/run/assoc_type_default.hydro`）。
  - supertrait：`trait Sub: Super + Other`；未知/循环诊断、bound 传递展开、impl 必须证明全部祖先、对象安全递归校验、`dyn Sub` 继承方法动态派发（多父/默认方法/Float payload thunk）、`dyn Sub → dyn Super` 向上强转（vtable 祖先指针表，支持多父/传递/连续强转）；arm64 与 x64 一致（`tests/run/supertrait.hydro`、`dyn_supertrait_methods.hydro`、`dyn_upcast.hydro`）。
  - struct/enum 泛型参数 bound：`struct Pair<T: Show, U: Show>`、`enum Wrap<T: Show>`（内联与 `where`），实例化/字面量/构造/泛型函数内使用均校验（`tests/run/generic_bounds.hydro`）。
  - `impl Trait`：参数位置（`fn f(x: impl Show)`，匿名类型参数单态化，可多参数/与显式泛型混用/多 bound，方法参数亦支持）；返回位置（单 bound，`dyn` 对象表示，保留 `impl` 显示，与参数互通；非实现类型/多 bound 给出明确诊断；字段/别名/局部等位置拒绝 `impl Trait is only supported in function parameter and return position`）。
  - 显式类型实参：`f::<T>(...)`、枚举构造器（`Enum::Variant::<T>`/`Enum::<T>::Variant`）、泛型静态方法（`Type::<T>::assoc`/`Enum::<T>::assoc`）、`Set::<T>::new`、`Box::<T>::new`；数量/bound/unknown 校验。
  - AST/诊断：H `ast_dump.hydro` 同步 M3 AST 字段（TYPE `traits`、TRAIT `supertraits`、ASSOC_TYPE `default_type`+`DEFAULT_TYPE` 子树、ImplTrait kind）、错误消息 NUL 截断（`diag.truncate_nul`），合成用例 82→98；分类器将 `impl Trait` 相关错误归 H0503、`cannot coerce trait object '...' to '...'` 归 H0500（参考 `src/common.cpp` 与 H `diag.hydro` 同步）。
  - 新增夹具：`tests/run/` 15 个正例、`tests/compile_fail/` 52 个负例、`tests/selfhost/hc/` 15 正 + 26 负；3 个旧负夹具升级为 M3 语义；`docs/SPEC_2.0_DELTA.md` §7/§8 更新为已实现状态。
- **H 编译器 x86_64-linux 后端首版**：新增 `selfhost/src/hc_x64.hydro`（2,034 行）把共享 AArch64 指令流翻译为 x86-64（含 emulated 寄存器文件、syscall 桥、静态 x86-64 ELF64 生成与运行时源码补丁）；`a64.hydro` 增加 `x64_mode` 分发；`hc.hydro` 支持 `--target=x86_64-linux`（别名 `x86_64`/`x86-64`/`x64`）、`check --target=x86_64-linux`、经 `$HYDROGEN_QEMU` 的 `run`，并清晰拒绝线程/Channel（含 `--test-mode`）与 `extern "C"` FFI。新增 `docs/X64_BACKEND_H.md`、`tests/selfhost/hc_x64/`（13 正 + 2 拒绝 + 24 项 `checks.py`）。`run_cli_checks.py` 由 45/46 → **46/46**（`check_and_build_targets` 转绿）。
- **H 运行时 GC 堆 256→512 MiB**（bootstrap 过渡）：`selfhost/src/hc_rt.hydro` 的 `HC_GC_HEAP_SIZE` 0x10000000→0x20000000、`HC_GC_META_SIZE` 0x1000000→0x2000000、`HC_GC_MARKSTACK_SIZE` 0x4000000→0x8000000；运行时全局区 `HC_GC_OFF_THREADS..HC_GC_OFF_DEALLOC_FN` 从 8,500,000+ 迁到 25,165,824+（24 MiB，block/mark 位图止于 16,812,096）。原因：256 MiB 非移动 GC 堆在 `Asm.code` 4→8 MiB 连续扩容时找不到 8 MiB 空洞（当时 live 仅 46.75 MiB；1.4.25 基线只是险过），M3 源码增长触发 OOM；临时参考运行时补丁仅用于本机引导验证、未进入仓库。`hc.hydro` 与 `docs/SELF_HOST.md` 注释同步；`gc_stress_alloc.hydro` 循环 300→600（分配量超过 512 MiB，输出不变）。新编译器 `_start` 实测映射 536,870,912 / 33,554,432 / 134,217,728 字节；H 侧自编译峰值 RSS ≈617 MB（旧 256 MiB seed 无法完成）。
- **Bootstrap 过渡**：v1.4.25 seed（256 MiB 堆）无法编译新源码；用 1.4.26 源码构建 H-built 512 MiB seed 作为 `bootstrap-1.4.26` 过渡预发布资产，两个 workflow 在发布前指向它，v1.4.26 发布后切换到 `v1.4.26/hc-aarch64-linux`。

### 验证（2027-01-01）

- **参考**：`tests/run_tests.py` **690/690**、`tests/tools_cli/run_tooling_tests.py` **46/46**、`tests/x64/run_x64_tests.py` **307/307**、`fmt --check` 全仓 **1520** 文件；M1：lexer **21**（1516 语料）、diag **401 消息**、parser **4**（1516）、AST **4**（1516）、fuzz **300**、check 官方 **379** + 全语料 **1516/1516**；LSP 参考 `run_tests.py::test_lsp` **13/13**。
- **H**：`run_hc_checks.py --compiler build/hydrogen` **1861/1861**（+15 正 / +26 负 M3 夹具）；`tests/selfhost/hc_x64/checks.py --compiler <seed>` **24/24**；`run_cli_checks.py --reference build/hydrogen --candidate <seed>` **46/46**；`tests/lsp/run_lsp_tests.py` H 候选 **33/33**；`run_hc_frontend_checks.py --compiler build/hydrogen --hc <seed> --with-stage1` 全过：check_dump **2,062,891 B `ac23afc5009afe55c45d65d454a82be67af7ea4631c1ba7df8dc0b7e0cbd45cf`**（stage0/stage1 逐字节一致），官方 379 + 全语料 1516 双阶段；tests/run 调查 **157/157**、0 mismatch。
- **自举 fixpoint**：过渡 512 MiB seed → 1.4.26 源码 boot1==boot2==boot3 **3,730,393 B `eb1f37fa393d5bc4a68db8641bf78f4a7920e086c6e51204c97fc7acae8253bf`**（183/177/166s，峰值 RSS 617,744 KB）；`hc-boot-1426` 即该二进制。
- **Windows 云端**：1.4.26 `hydrogen.exe`（8,349,149 B）host **62/62**；PE 远程套件 **768/768**（winsrv 串行运行，约 10 分钟）。注：winsrv 的 Defender 曾把新构建的 `channel` 与 gfx 探针 `prog.exe` 误报为 `Trojan:Win32/Wacatac.*!ml` 并隔离（2 例 `Start-Process` 找不到文件）；为 `C:\H\hydrogen-winpe`/`hydrogen-remote`/`hydrogen-winpe-test` 添加测试目录排除后过滤复跑与全量复跑均通过，属环境问题非代码回归。
- **发布（2027-01-01）**：commit `4472515` / tag `v1.4.26`；npm-publish run 53109151546 成功（3m46s）：npm `@xiaxia212/hydrogen@1.4.26`（latest、provenance、gitHead `4472515faeb28c33a432f3ebb0486ee8ca82dbf0`，shasum `243ad7dae5ec12ad7f92f19777999f26f7057be0`；registry 安装验证 version=1.4.26、`run examples/hello.hydro` 输出 `Hello, Hydrogen!`）、GitHub Release `v1.4.26` 附 tarball（4,808,389 B，sha256 `fed4b2619674f327fc0973bc0c6a9d2e6db56d0e819e8f3aeb94e349c1c0d128`，与 npm registry tarball 一致）与 `hc-aarch64-linux`（3,730,393 B，sha256 `eb1f37fa393d5bc4a68db8641bf78f4a7920e086c6e51204c97fc7acae8253bf`）；selfhost-checks run 53108488479 success（5m52s，`bootstrap-1.4.26` → stage1 门禁，379+1516 双阶段，check_dump `ac23afc5…`）。
- **Seed 切换**：`bootstrap-1.4.26` 过渡预发布资产（3,730,393 B `eb1f37fa…`）已发布并核验；两个 workflow 的 seed 已从它切换到 `v1.4.26/hc-aarch64-linux`（seed 切换提交 `747317c`；selfhost-checks run 53111179397 success，6m22s，v1.4.26 seed 拉取与 stage1 门禁全过）。

### 限制

- H `--target=x86_64-linux`：线程/Channel 与 `extern "C"` FFI 明确拒绝；Float 格式化/解析沿用共享运行时（非参考 x86-64 最短往返/次正规数语义）；`auto` 在 x86-64 宿主上仍默认 aarch64；`tests/x64` 调查 174 通过/47 跳过/12 失败（36 线程、6 FFI、5 前端缺口、2 Float、若干既有运行时缺口，详见 X64_BACKEND_H.md）。
- H 运行时 GC 仍为固定堆、非移动、保守标记-清扫；虚拟地址预留 512+32+128 MiB（RSS 由触达页决定）。
- M3 未实现：泛型 trait 声明、const 泛型、用户自定义 `Iterator`/`IntoIterator`、基础 `async/await`；`impl Trait` 返回仅单 bound 且用 `dyn` 对象表示；显式类型实参未覆盖 `Map::<K,V>::new` 等其余内建类型；trait 对象的 LSP 完整 hover 未补齐。
- H tooling 3 个既有非 MCP 失败不变；Windows H 编译器未做；M2 全量 gate/1.5.0 仍待后续里程碑。

## 1.4.25 M2 CLI 阶段 3b 完成：语义 LSP 补全（2027-01-01）

### Added / Changed

- **H `hydrogen lsp` 语义查询补全**（`selfhost/src/hc_lsp.hydro` + 明文源 `selfhost/src/hc_lsp_helper.hydro.txt` 3,434 行/114,906 B）：helper 以 gzip+base64（24,748 B）内嵌并在首次使用时解压/编译到 `/tmp/hydrogen-lsp-<version+hash>`（明文内嵌会使 H 前端 check hc.hydro 超过 30s 语料超时；压缩后约 20s）。实现 tokenizer/声明模型、局部与模式作用域、表达式/类型推断与成员/内建表（String/Array/Map/Option/Result/Box/Iterator/Json/Mutex/RwLock/Channel/Int、dyn trait、类型参数 bounds、`Self::`）、成员/前缀/struct 字段/enum 与路径补全、文档符号层级/范围、hover/definition（局部+顶层函数）、prepareRename 校验、跨文件 import 图整词 rename、带 shadowing 的局部/参数/模式/for rename、格式化（自身 fmt）、诊断（自身 check JSON + 参考一致 aarch64 ABI 错误过滤）；MCP/LSP/CLI 版本 1.4.25。
- **验证（2027-01-01）**：CLI 差分（`/tmp/hc25_fix1`）**45/46**（仅剩 x86_64 build；`lsp_session`/`lsp_diagnostics` 通过）；`tests/lsp/run_lsp_tests.py` H **33/33**（此前 2/27）；参考 `run_tests.py::test_lsp` 13/13；reference run_tests **634/634**、tooling **46/46**、x64 **307/307**、fmt **1422**；H `run_hc_checks` **1734/1734**、M1 **338+1418**、survey **142/142**；fixpoint `hc-boot-1424` → fix1==fix2==fix3 **3,539,577 B、sha256 `7ed447657fbac5ed8e0b7bd83a44fce0d1c6022fefd5e13af184fac072cadae0`**（145/119/113s）；gate `--hc hc-boot-1424 --with-stage1` 全过：**338+1418** 双阶段（48s），stage1 hc_h1 **3,539,577 B `7ed44765…`**，check_dump **1,976,219 B `0cf2b612…`** 不变；Windows 云端 1.4.25 `hydrogen.exe`（8,301,379 B）host **62/62**；PE 远程套件 **768/768**（2027-01-01 复核，约 10 分钟，含 gfx 硬件探测）。
- **task-94 完成**：LSP 会话/诊断/语义/重命名/格式化全部通过；M2 前端 gate 通过。
- **未完成/限制**：H 编译器 `--target=x86_64-linux` 仍未支持（x64 后端待实现）；LSP helper Linux-only、`didChange` 全量文档、语义分析器为自包含实现（覆盖当前 tests/lsp，不声称任意边界语法）；H tooling 3 个既有非 MCP 失败（`diag/compile-fail-corpus`、`diag/sample-code-mapping`、`doctor/bad-option`）。
- **发布（2027-01-01）**：tag `v1.4.25`（commit `1a5939f`）触发 npm-publish run 53074997413 成功（3m26s）：npm `@xiaxia212/hydrogen@1.4.25`（`latest=1.4.25`、SLSA provenance、gitHead `1a5939f0a3cf5e581cacdec95a0f0e02811df369`；registry 安装验证 version=1.4.25、hello 正常）、GitHub Release `v1.4.25` 附 tarball 与 `hc-aarch64-linux`（3,539,577 B，sha256 `7ed447657fbac5ed8e0b7bd83a44fce0d1c6022fefd5e13af184fac072cadae0`）；selfhost-checks run 53074990599 success（5m43s，v1.4.24 seed → stage1 门禁，338+1418 双阶段）；先前 WSL 文档提交 `36cac96` 的 selfhost-checks run 53072381165 也成功。
- **Bootstrap seed 更新**：两个 workflow 的 seed 从 v1.4.24 更新为 v1.4.25 `hc-aarch64-linux`（同 AST_MAX_NODES 1,048,576；资产已下载核验）。

## 1.4.24 M2 CLI 阶段 3b（部分）：LSP 框架与诊断（2027-01-01）

### Added / Changed

- **H `hydrogen lsp` 基础框架**（`selfhost/src/hc.hydro` + 新 `selfhost/src/hc_lsp.hydro` 38 行嵌入 helper 源）：由于参考 AArch64 后端存在 ±1MiB 条件分支限制，LSP 服务以嵌入源码形式由运行中的 `hydrogen` 编译到 `/tmp/hydrogen-lsp-<version+source hash>` 并通过继承 stdin/stdout（`/proc/$PPID/fd/0|1`）启动；实现 Content-Length 帧（CRLF、精确 body、EOF）、`initialize`（capabilities/serverInfo `hydrogen-lsp` 1.4.24）、`shutdown`/`exit`、`didOpen`/`didChange`/`didSave`/`didClose`、`textDocument/publishDiagnostics`（同目录临时文件调用自身 `check --message-format=json` 并映射 LSP range/severity/source）；未知请求返回 `null`/`[]` 占位。
- **版本**：`1.4.23` → **`1.4.24`**（5 个版本文件 + hc CLI/MCP serverInfo/LSP serverInfo）；新增 `hc_lsp.hydro`（M1 语料 1417→**1418**）。
- **验证（2027-01-01）**：CLI 差分（`/tmp/hc24_fix1`）**45/46**（`lsp_session`/`lsp_diagnostics` 通过；仅剩 `check_and_build_targets` x86_64 build）；reference `run_tests.py` **634/634**、tooling **46/46**、x64 **307/307**、fmt **1422**；H `run_hc_checks.py` **1734/1734**、M1 **338+1418**、survey **142/142**；fixpoint `hc-boot-1423` → fix1==fix2==fix3 **3,510,913 B、sha256 `a9061d8be55f0af7f17e567cfe9e9f6baeb85f97c35006d75888600f4205cbee`**（117/127/183s）；gate `--hc hc-boot-1423 --with-stage1` 全过：**338+1418** 双阶段，stage1 hc_h1 **3,510,913 B `a9061d8b…`**，check_dump **1,976,219 B `0cf2b612…`** 不变；Windows 云端 1.4.24 `hydrogen.exe`（8,301,379 B）host **62/62**（PE 1.4.22 768/768，未重跑）。
- **未完成/限制（task-94 保持 in_progress）**：LSP 语义查询（completion/hover/definition/documentSymbol/prepareRename/rename/formatting）仍为占位；`tests/lsp/run_lsp_tests.py` 对 H 候选 **2/27**（25 个语义失败）；跨文件 import 图/类型推断/occurrence 重命名未移植；M2 全量 gate 未完全绿；LSP helper 仅 Linux（`/proc`、`/bin/sh`、`/usr/bin/head`、`/tmp`），Windows H LSP 未覆盖；MCP 3 个既有非 MCP tooling 失败未处理。
- **发布（2027-01-01）**：tag `v1.4.24`（commit `1ce729a`）触发 npm-publish run 53067872748 成功：npm `@xiaxia212/hydrogen@1.4.24`（`latest=1.4.24`、SLSA provenance、gitHead `1ce729a16fc83c93b3c8ac2017c5153b83587b6f`）、GitHub Release `v1.4.24` 附 tarball 与 `hc-aarch64-linux`（3,510,913 B，sha256 `a9061d8be55f0af7f17e567cfe9e9f6baeb85f97c35006d75888600f4205cbee`）；selfhost-checks run 53067865467 success（v1.4.23 seed → stage1 门禁，338+1418 双阶段，check_dump `0cf2b612…`）。registry 安装验证：`npm install -g --prefix /tmp/npm1424 @xiaxia212/hydrogen@1.4.24` → version=1.4.24、`run examples/hello.hydro` 输出 `Hello, Hydrogen!`（tarball 短暂传播延迟后成功）。
- **Bootstrap seed 更新**：两个 workflow 的 seed 从 v1.4.23 更新为 v1.4.24 `hc-aarch64-linux`（已下载核验）。

## 1.4.23 M2 CLI 阶段 3a：MCP（2027-01-01）

### Added / Changed

- **H 编译器 `hydrogen mcp`**：newline-delimited JSON-RPC 2.0 stdio 服务器。支持 `initialize`（protocolVersion 回显/默认 2025-03-26，capabilities/serverInfo/instructions）、`ping`、`tools/list`（8 工具 + 参考逐字节 descriptions/inputSchemas）、`tools/call`、`resources/list`、`resources/read`、`resources/templates/list`、`prompts/list`、`notifications/initialized`、解析错误 `-32700`、未知方法 `-32601`、未知工具 `-32602`、缺失资源 `-32002`；自研严格 JSON 解析/转义（`\uXXXX`、代理对）与 canonical 排序键序列化，字符串/Unicode/控制字符/大资源文本与参考逐字节一致。
- **8 个 MCP 工具**：`hydrogen_check`、`hydrogen_build`、`hydrogen_run`（30s）、`hydrogen_test`（120s）、`hydrogen_fmt`、`hydrogen_explain`（直接表查询/大小写不敏感/未知静默）、`hydrogen_doc`、`hydrogen_doctor`；argv/超时与参考一致；`/bin/sh` 双流临时文件捕获，超时退出码 124 并追加 `[hydrogen mcp: command timed out after N ms and was killed]`、`isError:true`（35s 程序响应与参考一致）。
- **资源**：`HYDROGEN_HOME` 或自身可执行路径向上查找（docs/SPEC.md + src/main.cpp，最多 4 层）；9 个仓库文档按参考顺序返回 text/markdown；含 136 KB SPEC 文本与 `HYDROGEN_HOME` 场景逐字节一致。
- **连带 CLI 对齐（MCP 工具子进程暴露）**：`test` 接受 `--message-format` 并转发编译诊断 JSON、校验 `--target`、无参默认 tests/test_blocks→tests→cwd、缺失路径走子 build 输出 H0001；test-mode 原 `main` 重命名改为等长无冲突标识（`m0in…`），保持单行诊断列号；`fmt`/`doc` 对缺失/非 `.hydro`/空路径参数输出 `hydrogen: no .hydro files found` rc1。
- **版本**：`1.4.22` → **`1.4.23`**（5 个版本文件 + hc CLI version/help/doctor + MCP serverInfo 版本字符串）。
- **验证（2027-01-01）**：CLI 差分（`/tmp/hc23_fix1`，self-hosted）**43/46**（mcp×2 通过；剩 lsp×2、x86_64 build）；reference `run_tests.py` **634/634**、tooling **46/46**、x64 **307/307**、fmt **1421**；H `run_hc_checks.py` **1734/1734**（独立复跑）、M1 **338+1417**、survey **142/142**；fixpoint `hc-boot-1422` → fix1==fix2==fix3 **3,487,457 B、sha256 `0d0048c688c26f4abe246a54d9dcf18a793ac32fd19baaeecde841b667bd77da`**（113/123/147s）；gate `--hc hc-boot-1422 --with-stage1` 全过：**338+1417** 双阶段，stage1 hc_h1 **3,487,457 B `0d0048c6…`**，check_dump **1,976,219 B `0cf2b612…`** 不变；Windows 云端 1.4.23 `hydrogen.exe`（8,301,379 B）host 测试 **62/62**（PE 1.4.22 为 768/768，未重跑）。
- **限制**：MCP 仅 Linux 实现（H 编译器当前仅 aarch64-linux）；超时按退出码 124 判定；LSP 仍 not implemented（task-94）；MCP serverInfo/工具 schema 内嵌版本文本需随发布同步；H tooling 3 个非 MCP 既有失败（diag/compile-fail-corpus、diag/sample-code-mapping、doctor/bad-option）；x86_64 build 未支持。
- **发布（2027-01-01）**：tag `v1.4.23`（commit `bae2c41`）触发 npm-publish run 53062735591 成功：npm `@xiaxia212/hydrogen@1.4.23`（`latest=1.4.23`、SLSA provenance、gitHead `bae2c41799dd20efd85e49e3f4edc1c7730a55a3`；registry 安装验证 version=1.4.23、hello 正常）、GitHub Release `v1.4.23` 附 tarball 与 `hc-aarch64-linux`（3,487,457 B，sha256 `0d0048c688c26f4abe246a54d9dcf18a793ac32fd19baaeecde841b667bd77da`）；selfhost-checks run 53062727937 success（v1.4.22 seed → stage1 门禁，338+1417 双阶段，check_dump `0cf2b612…`）。
- **Bootstrap seed 更新**：两个 workflow 的 seed 从 v1.4.22 更新为 v1.4.23 `hc-aarch64-linux`（同 AST_MAX_NODES 1,048,576；新 release 资产已下载核验）。

## 1.4.22 M2 CLI 阶段 2d（2027-01-01）

### Added / Changed

- **FFI 链接**：H 编译器 `--link <lib>`/`--link=<lib>` 与项目 `[ffi] libs` 合并并写入动态 ELF `DT_NEEDED`/`DT_RUNPATH`；已知库名映射与参考一致（`c→libc.so.6`、`m→libm.so.6`、`stdc++→libstdc++.so.6`、`gcc_s→libgcc_s.so.1`、`pthread/dl/rt→libc.so.6`），默认补 `libc.so.6`/`libm.so.6`；用户 `.so` 按 cwd/项目/源目录/search 路径定位，`DT_NEEDED` 用 basename 并加 `DT_RUNPATH`；空库名/静态 `.a`/未知 `-lfoo` 诊断与参考一致（已验证 `--link m --link stdc++`、自定义 `libx.so` 的 `readelf -d` 与运行）。
- **FFI ABI**：`--ffi-abi name=kind`/`--ffi-abi=...` 与 `[ffi.abi]`（manifest 先、CLI 覆盖）应用到 extern 返回 ABI 推断/校验；支持 `s32/i32/int`、`u32`、`s64/i64/long`、`u64/size_t/usize`、`f64/double`、`cstr/char*/str`、`bool`、`void`、`raw`；非法格式/kind 与 H 返回类型冲突诊断对齐；`atoi=u32` 得到 `42947256` 类无符号结果（实测 `4294967256`）。新增 run_cli 场景 `ffi_link_abi`/`ffi_project_abi` 与 hc 夹具 `ffi_prod_abi`、`negative/ffi_abi_conflict`、`negative/ffi_link_unknown`。
- **test 导入去重**：`--test-mode` 复用 loader 的 import 扫描并维护全局 seen 集（规范化绝对路径去重），根文件 test 优先、随后 DFS 导入顺序，深度上限 32；diamond import 结果与参考逐字节一致（root, b, a, c）；新增 `test_diamond_imports`。
- **git 旧 lock checkout**：读取 `hydrogen.lock` 的 source/rev/commit；source 与配置 rev 匹配时 checkout lock commit（缓存目录命名仍 `<name>-<fnv1a(git+"\n"+rev)>`）；checkout 失败时 fetch --all --tags 重试；配置 rev 变化则用新 rev 并更新 lock；新增 `project_git_lock_commit` 场景。
- **AST 自举上限治理**：task-93 实现后合并源码 AST 节点 263,763（超旧 262,144 上限 1,619）致 boot-1421 `AST arena exhausted`；通过压缩/重构新增 FFI/ABI/manifest/doc/git/test 收集代码与移除 12 个未使用 helper，降至 **261,738**（低于旧 seed 上限 406），同时将 `selfhost/src/ast.hydro` 的 `AST_MAX_NODES` 提升至 **1,048,576**（4× 余量，供后续 MCP/LSP/M3）。check_dump 二进制仍 1,976,219 B，但 sha256 由 `0fb5dbe0…` 变为 **`0cf2b612dcc4792fb06d0dcfa39257f8bd87e513f558d54b64b7f6724516fcc2`**（AST 上限常量进入 parse 代码，属预期变化，stage0/stage1 一致）。
- **覆盖与文档**：`run_cli_checks.py` 新增 4 个场景共 **46**（**41/46**，剩余 mcp×2、lsp×2、x86_64 build）；新增 3 个 `.hydro` 夹具（M1 语料 **1417**）；`run_hc_checks.py` **1734/1734**；`tests/selfhost/cli/README.md` 与 `docs/SELF_HOST.md` §16 更新。
- **版本**：`1.4.21` → **`1.4.22`**（5 个版本文件 + hc CLI version/help/doctor）。
- **验证（2027-01-01）**：reference `run_tests.py` **634/634**、tooling **46/46**、x64 **307/307**（qemu）、fmt 全仓 **1421**；H 侧 M1 **338+1417**、`tests/run` survey **142/142**（`/tmp/hc22_fix1`）、`run_hc_checks.py` **1734/1734**（独立复跑确认）；fixpoint boot-1421 → fix1==fix2==fix3 **3,441,169 B、sha256 `84b1e228b6b2e42b79f5d8a38486689f3402d7004adfeb8baeef9c48d1452652`**（120/124/116s）；seed12 gate `--with-stage1` 全过（**338+1417** 双阶段，stage1 hc_h1 **3,441,313 B `50d42381099033983ff011bc5975c962b435375810bf0581b76fe30e116be2f1`**，check_dump `0cf2b612…` 双阶段一致）。
- **限制**：自定义共享库仅 basename DT_NEEDED（不解析 DT_SONAME/传递依赖/符号图）；多个 RUNPATH 只保留最后一个；`hydrogen test` 未转发 FFI 选项且 test-mode 线程未初始化 glibc TLS（测试线程内 libc FFI 会崩溃，build/run/check 正常）；MCP/LSP（task-89/94）、x86_64 build、Windows 1.4.22 重新验证待做；1.4.22 后 CI bootstrap seed 将更新至新 `hc-aarch64-linux`。
- **发布（2027-01-01）**：tag `v1.4.22`（commit `6f0bd3b`）触发 npm-publish run 53057328017 成功：npm `@xiaxia212/hydrogen@1.4.22`（`latest=1.4.22`、SLSA provenance、gitHead `6f0bd3b5e72e6c394b5633ca7003d4c72464f73f`；registry 安装验证 version=1.4.22、hello 正常）、GitHub Release `v1.4.22` 附 tarball 与 `hc-aarch64-linux`（3,441,313 B，sha256 `50d42381099033983ff011bc5975c962b435375810bf0581b76fe30e116be2f1`）；selfhost-checks run 53057321342 success（v1.4.12 seed → stage1 门禁，338+1417 两阶段，check_dump `0cf2b612…`）。
- **Bootstrap seed 更新**：`.github/workflows/selfhost-checks.yml` 与 `npm-publish.yml` 的 bootstrap 资产从 v1.4.12 更新为 v1.4.22 `hc-aarch64-linux`（AST_MAX_NODES 262144→1048576，后续 MCP/LSP/M3 不再受旧 262144 节点限制）；1.4.22 CI 仍由旧 seed 编译当前 261,738 节点通过。
- **Windows 云服务器验证（2027-01-01，1.4.22）**：MinGW-w64 GCC 14-posix 交叉构建 1.4.22 `hydrogen.exe`（8,301,379 B）；云端 `winsrv`（Windows Server 2022）`run_windows_host_tests.py --host winsrv` **62/62 通过**；完整 Windows PE 远程套件 `run_windows_tests.py --host winsrv` **768 passed, 0 failed**（含 42 夹具远程执行、large-196kib、gfx hardware probe：Session 0 window ok / null audio ok / num_devs=0）。
- **新 seed 门禁验证**：seed 更新提交 `303c67f` 触发 selfhost-checks run 53058238860 success（v1.4.22 `hc-aarch64-linux` seed 编译当前源，stage1 门禁 338+1417 双阶段）。

## 1.4.21 M2 CLI 阶段 2c（2027-01-01）

### Added / Changed

- **fmt 完整移植**：参考 `fmt.cpp` 的 token 布局/注释/空白行/续行/缩进规则移植进 hc（word/operator 间距、泛型 `<>`/闭包 `|`/指针 `*`/二元一元、行/块注释合并与多行块注释、括号缩进、续行、空行折叠、尾换行归一化）；`tests/fmt/messy.input.txt` → `messy.expected.txt` diff 0；`fmt --check tests/fmt tests/run`（143 文件）与 examples（28）干净；`run_tests` fmt/*（formats/check_clean/idempotent/check_dirty/project_default/syntax_error/repo_clean）通过；新增 `cli/fmt_full`（`run_cli_checks` 42 场景）。
- **项目模式**：`[ffi] includes` 现在对项目模式 extern 声明生效；显式文件调用（项目内）加载 `[dependencies]`/search paths/`[ffi] includes`；git 缓存目录命名改为参考算法 `<name>-<fnv1a(git+"\n"+rev)>`（验证 `gitlib-6db085dcfb0c8210`）；semver 对齐参考（空/`*`、精确串含 `-`/`+`、`^`/`~` 数值范围）；新增 `cli/project_explicit_dependency`。**剩余**：`[ffi] libs`/`[ffi.abi]` 尚未应用到 H 编译（H 后端缺 `--link`/`--ffi-abi` 动态库/ABI 覆盖）；git 旧 lock commit 精确 checkout 简化（按配置 rev）。
- **test/test-mode 缓存与导入**：实现 libstdc++ `std::hash<string>`（MurmurHash2 64-bit seed `0xc70f6907`，low32 十进制），`run`/`test` 缓存路径改为参考布局 `<cwd>/.hydrogen/<run|test>/<stem>_<hash>/<stem>`（共享工作目录验证 `hashprobe_3539849929`、`r_3438078103`、`t_3344882621` 逐字节一致）；`--test-mode` 递归收集 import 文件中的 test blocks（相对 importer/cwd/cwd/src，根先收集，深度≤32）；`hydrogen test` 编译失败输出（header + 原路径 H0200 + `N test file(s) failed`）对齐；新增 `cli/test_imported_blocks`。**剩余**：import 收集无全局 seen 集合（diamond 重复 import 可能重复 test blocks）。
- **doc 全量对齐**：补 `const`（含参考 contiguous-const 合并 quirk）、`extern fn`、`type`、`trait`、`unsafe fn`、impl 标签（保留 `Trait for Type`，方法前缀取 `for` 后类型）、多行声明/方法合并、声明行号、cwd/项目根相对显示路径；`doc --format=json stdlib` **470 symbols、0 diffs**（const 24/struct 31/fn 276/extern fn 77/impl 7/method 52/enum 3）；tools_cli doc/* 全部通过。
- **覆盖**：`run_cli_checks.py` 新增 `fmt_full`/`test_imported_blocks`/`project_explicit_dependency`，共 **42 场景**；CLI 差分 **37/42**（剩余 mcp×2、lsp×2、x86_64 build）；无新 `.hydro` 夹具（M1 语料仍 1414）；`tests/selfhost/cli/README.md` 更新；登记 task-93（CLI 阶段 2d：H FFI libs/abi、test 导入去重、git 旧 lock）→ task-89。
- **版本**：`1.4.20` → **`1.4.21`**（5 个版本文件 + hc CLI version/help/doctor）。
- **验证**：reference run_tests **634/634**、tooling **46/46**、x64 **307/307**、fmt 全仓 1418；H `run_hc_checks` **1725/1725**、survey **142/142**、M1 **338+1414**（task-92 于 1.4.20 参考）；`run_cli_checks` **37/42**；boot-1420 fixpoint **3,433,009 B、sha256 `db5cd310d8c7998a5d1da171a600813e7dec1ad8901a47f4e915281213c3b25a`**（123/131/130s，fix1==fix2==fix3）；check_dump 不变 **1,976,219 B `0fb5dbe0…`**；seed 门禁 1.4.20 为 hc_h1 3,433,129 B `a6e452e1…`（1.4.21 CI 待验证）。
- **发布（2027-01-01）**：tag `v1.4.21`（commit `6d28168`）触发 npm-publish run 53046744006 成功：npm `@xiaxia212/hydrogen@1.4.21`（`latest=1.4.21`、SLSA provenance、gitHead `6d2816819b22fc79e4ff053c6fa7f3f14beb752e`；安装验证 version=1.4.21、hello 正常）、GitHub Release `v1.4.21` 附 tarball 与 `hc-aarch64-linux`（3,433,129 B，sha256 `ae9fd312724efea16ca79001f389d540f118461f81d03635e0fde66670efe95c`）；selfhost-checks run 53046736992 success（v1.4.12 H bootstrap → stage1 门禁，338+1414 两阶段一致，check_dump `0fb5dbe0…`）。
- **Windows 云服务器验证（2027-01-01）**：用户开通云端 Windows Server 2022（`winsrv` 101.34.245.83，10.0.20348，后续 Windows 测试仅在云端进行，不再使用局域网 `win`）；部署便携 Python 3.12.10 到 `C:/H/python`；用提取的 MinGW-w64 GCC 14-posix 交叉构建 1.4.21 `hydrogen.exe`（8,301,379 B）；`run_windows_host_tests.py --host winsrv` **62/62 通过**（含 MCP/LSP、FFI、project/test/fmt）；修复 harness 在 OpenSSH 默认 PowerShell 下的目录创建/调用（`cmd /c` + 显式 PowerShell）。完整 Windows PE 远程套件（`run_windows_tests.py --host winsrv --remote-dir C:/H/hydrogen-winpe`）**768 passed, 0 failed**（含 42 个 Windows 夹具远程执行、large-196kib、gfx hardware probe：Session 0 window ok / null audio ok / num_devs=0）。

## 1.4.20 M2 CLI 阶段 2b（2027-01-01）

### Added / Changed

- **test / test-mode（worker-thread runner）**：`hc_rt_thread_join_capture` 运行时 + `JoinHandle.__hc_join_capture()` codegen 捕获 worker panic 而不重抛；`build/run --test-mode` 将根文件 test block 转换为 worker runner（每 test spawn + capture-join、逐 test ok/FAILED、`P passed, F failed`/`no tests found`/退出码、stdout 与 `--` 参数转发）；`hydrogen test` 改为每个文件编译成 test-mode worker runner 并执行（替换逐 test 合成 main 子进程）；`test --` 与参考一致拒绝；覆盖 tests/test_blocks core/目录（含 lib/helper）、`--backend=native`、tour lesson 10 自测与 `cli/test_mode_args`/`test_blocks`/`test_directory`/`project_commands`。**剩余**：缓存路径仍 `<stem>`（参考 `<stem>_<hash>/<stem>`）；test-mode 仅收集根文件 test block；test 编译失败输出可能不同。
- **项目模式（path/git 依赖 + lock + 搜索路径）**：`[dependencies]` 支持 path/git + `rev` + 基础 semver（`^`/`~`/`>=`/`=`）、依赖 `src` 根与 `searchPaths` 进入 import 搜索、`hydrogen.lock`（source/version/rev/commit 格式与参考一致）、版本不匹配 H0900；新增 `cli/project_path_dependency`，手动差分 path/git+lock+缓存重跑/版本诊断字节一致。**剩余**：`[ffi] includes/libs/abi` 尚未应用到 H 编译；项目内显式文件调用不加载项目 deps/search paths；git 缓存目录 `.hydrogen/deps/<name>`（参考 `<name>-<hash>`）；semver 仅子集（`*`/范围/prerelease 未处理）。
- **doc**：新增 `impl` 符号、方法（`Type::method`）、跨行 `fn` 签名、struct/enum/test 与 `//!` 模块文档；markdown/json/`--out`/目录扫描保持；新增 `cli/doc_impl`。**剩余**：stdlib 符号 369 vs 参考 470（const/type/trait 等未全）；绝对目录输入模块签名/路径为绝对（参考相对 cwd）。
- **explain 全量**：内置全部 **34 诊断码 + 12 主题**（human+JSON 共 46 项）；46 查询/小写/`--list`/`--list --json`/`--json`/未知查询手动差分 0 diff；新增 `cli/explain_full`。
- **tour 全量**：10 课数据与 `--list`/`--self-test`/`--lesson`/`--dir`/`--help`/交互（Enter 检查、s 跳过、q 退出、EOF、错误路径）；`tour --self-test` 与参考逐字节一致；新增 `cli/tour_basic`。
- **fmt**：仍仅单行简单函数体规范化 + `--check`/`--quiet`/`-q`/递归跳过/消息/H0103；3 个 CLI fmt 场景通过；**完整 token/parser/注释/空白行/struct/match/多行格式化仍未移植**。
- **覆盖**：`run_cli_checks.py` 新增 5 场景（explain_full/doc_impl/tour_basic/test_mode_args/project_path_dependency）及可选 cwd 支持，共 **39**；无新 `.hydro` 夹具（M1 语料仍 1414）；`tests/selfhost/cli/README.md` 更新；CLI 差分 **34/39**（剩余 mcp×2、lsp×2、x86_64 build）；登记 task-92（CLI 阶段 2c）补齐剩余，task-89 依赖之。
- **版本**：`1.4.19` → **`1.4.20`**（5 个版本文件 + hc CLI version/help/doctor 字符串）。
- **验证**：reference `run_tests.py` **634/634**、tooling **46/46**、x64 **307/307**、fmt 全仓 1418；H `run_hc_checks.py` **1725/1725**、tests/run survey **142/142**、M1 **338+1414**（task-91 验证，1.4.19 参考）；`run_cli_checks.py` **34/39**；boot-1419 fixpoint **3,104,809 B、sha256 `8243c571225ff43fd3bd17b460892337f2d069a370fb458ec11d63ba493606de`**（111/113/113s，fix1==fix2==fix3）；check_dump 不变 **1,976,219 B `0fb5dbe0…`**；seed 门禁 1.4.19 为 hc_h1 3,104,921 B `011ecd51…`（1.4.20 CI 待验证）。
- **发布（2027-01-01）**：tag `v1.4.20`（commit `14722ab`）触发 npm-publish run 53039819144 成功：npm `@xiaxia212/hydrogen@1.4.20`（`latest=1.4.20`、SLSA provenance、gitHead `14722ab989bb3b797822d9a83252e3c29c3c14a5`；安装验证 version=1.4.20、hello 正常）、GitHub Release `v1.4.20` 附 tarball 与 `hc-aarch64-linux`（3,104,921 B，sha256 `ba8cc7c7f30bbf72c64a65aac6df615c4d92e0198f2851e7935576c850b4597b`）；selfhost-checks run 53039809700 success（v1.4.12 H bootstrap → stage1 门禁，338+1414 两阶段一致，check_dump `0fb5dbe0…`）。

## 1.4.19 M2 CLI 阶段 2 子集（2027-01-01）

### Added / Changed

- **hc CLI 阶段 2 子集**（`selfhost/src/hc.hydro` 32579 行；`version`/`help` 更新到 1.4.19；仅用既有 H 内建 + `exec` shell 保持 seed12/1.4.18 自举兼容）：
  - `new`/`init`：basic/cli/lib 模板逐字节（按项目名替换）、`.gitignore`/`hydrogen.toml`/tests；非空目录拒绝、未知模板 rc2、已有 `hydrogen.toml` 拒绝；项目 `[package].entry/name`、无参 `check`/`run`/`build` 向上查找、`target/<name>` 默认输出。
  - `test`：文件/目录递归、项目默认 `tests/test_blocks→tests→项目根`；逐 test block 生成临时合成 main 并通过本 hc 子进程编译运行，捕获 panic/自定义 assert 文本，输出逐文件 `== path ==`/`test N ... ok`/`FAILED: msg`/汇总/退出码；`no tests found`/`all test files passed`/`N test file(s) failed` 与参考一致。
  - `fmt`：`--check`/`--quiet`/`-q`、文件/目录递归（跳过 `.hydrogen`/`target`/`.git`/`node_modules`、字节排序）、已格式化/需重排消息、空参数表 `{` 的 H0103 诊断且不改文件；**仅单行简单函数体规范化**，多行/注释/复杂结构待 task-91。
  - `doc`：`//!` 模块文档 + 顶层 `///` fn/struct/enum/test 符号，markdown/json/`--out`、目录扫描、未知格式错误；**无 impl 方法/跨行签名/完整归一化**。
  - `explain`：`--list`、`--list --json`、`--json`、大小写不敏感；内置 H0200/H0700、mutability/strings/memory 与未知查询错误；**其余 code/topic 待 task-91**。
  - `doctor`：version/host/default target/supported targets/hydrogen.toml 向上查找/编译器路径/PATH/gcc/git/HYDROGEN_QEMU/Next steps 与参考一致。
  - **未实现**：worker-thread test-mode/PROG_TESTS（`--test-mode` 仍忽略、测试 stdout 丢弃、`--` 参数未转发、`native_test/*` 未移植）；项目依赖 path/git/版本约束、hydrogen.lock、`[ffi] includes/libs/abi`、searchPaths；完整 fmt/doc/explain；`tour`；MCP/LSP（task-89）；`--target=x86_64-linux` build。已建 task-91 补齐 CLI 阶段 2b，task-89 依赖其完成。
- **测试/夹具**：`run_cli_checks.py` 对 `/tmp/hbuild1419rel/hydrogen`：**29/34 通过**（核心 15 + 全部 14 个阶段 2 场景；剩余 mcp×2、lsp×2 与 `check_and_build_targets` 的 x86_64 build）；无新增 `.hydro` 夹具，M1 语料仍 **1414**；reference `run_tests.py` **634/634**、tooling **46/46**、x64 **307/307**、fmt 全仓 1418；`run_hc_checks.py` **1725/1725**；tests/run survey **142/142**；M1 **338+1414**；`tests/selfhost/cli/README.md` 记录夹具/运行方式。
- **自举/门禁**：boot-1418 → fix1==fix2==fix3 **3,000,473 B、sha256 `f4d8bd05c0126706d3bfe4918c30113a003b8d65a91135c0a64d86e1e2f6e74b`**（106/105/105s）；seed12 门禁（`--with-stage1`）通过，stage1 hc_h1 **3,000,577 B `4db9e6f457a716c26b25a0d5e1998a4b7c41c052372b217dc81f32cbd20cf541`**，338+1414 两阶段一致；check_dump 不变 **1,976,219 B `0fb5dbe00e965a99645a8142c557e1b02af1640b95809e427897f74f8b45f9c7`**（stage0/stage1 一致）。
- **限制**：CLI `check` 仍复用 hc 编译管线+dummy main；`run` 经 shell 包装器、stdout/stderr 结束后回放、缓存 `.hydrogen/run/<stem>`；`run_inferit`/项目依赖/完整 fmt·doc·explain·tour/test-mode 待 task-91；Windows 真机测试暂停。
- **发布（2027-01-01）**：tag `v1.4.19`（commit `ebe262b`）触发 npm-publish run 53033321256 成功：npm `@xiaxia212/hydrogen@1.4.19`（`latest=1.4.19`、SLSA provenance、gitHead `ebe262b3ec2b52c62c4d8b4f1d75099a81b2336b`；安装验证 version=1.4.19、hello 正常）、GitHub Release `v1.4.19` 附 tarball 与 `hc-aarch64-linux`（3,000,577 B，sha256 `4db9e6f457a716c26b25a0d5e1998a4b7c41c052372b217dc81f32cbd20cf541`）；selfhost-checks run 53033314595 success（v1.4.12 H bootstrap → stage1 门禁，338+1414 两阶段一致，check_dump `0fb5dbe0…`）。

## 1.4.18 M2 宿主 OS 原语与 CLI 阶段 1（2027-01-01）

### Added / Changed

- **宿主 OS 原语（参考 C++ + H 自举编译器）**：`read_dir`、`is_file`、`is_dir`、`create_dir_all`、`create_dir`、`remove_dir_all`、`remove_file`、`chmod`、`cwd`、`canonical_path`、`self_exe_path`、`host_target`、`read_stdin`、`run_inherit`、`capture_process`（内建 `ProcessOutput { exit_code, stdout, stderr, timed_out }`）、`temp_dir`、`process_id`；aarch64-linux 与 x86_64-linux 完整实现、Windows 除 `host_target` 外明确拒绝（H0802/H0900 类诊断）；见 SPEC §9.1。
  - 参考侧：`src/{sema,sema.hpp,lsp,native_codegen,native_rt_io,x64_codegen,x64_runtime}.cpp` + `docs/SPEC.md`；8 组 `tests/run/host_*` 夹具（+16 项 run/native_run）。
  - H 侧：`selfhost/src/sema.hydro` 注册 `ProcessOutput` 与全部内建签名；新增 `selfhost/src/hc_host_src.hydro`（syscall-only：getdents64/newfstatat/mkdirat/unlinkat/fchmodat/getcwd/canonical_path O_PATH+`/proc/self/fd`/readlink/read_stdin/run_inherit/capture_process 四管道 ppoll/timeout SIGKILL+124/SIGPIPE 保护等）；8 个 H 正夹具 + 4 个负夹具。
- **hc CLI 阶段 1**：`version`/`help`/无参 help/`build`/`check`/`run` + 旧式 `hc <in> -o <out>`；`-o/--output`、`--message-format human|json`、`--target` 校验（check 目标无关；build/run 接受 aarch64-linux/auto/host）、`--include`/`--link`/`--ffi-abi`、`--release`/`-g`/`--debug`/`--test-mode`、`--emit-cpp`/`--backend cpp` 移除错误、`--` 参数、未知选项 rc2；人类诊断（path:line:col + 源码/caret/help）与 JSON 键序、no-main 文案；`check` 输出 `ok:`（无 main 时合成为 dummy main 后语义扫描）；`build` 默认 `<stem>` 并输出 `built <path>`；`run` 编译到 `.hydrogen/run/<stem>`，经 shell 包装器继承 stdin、传递 `--` 参数、退出码传播、stdout/stderr 回放；源码定位使用实际 `cwd`。
- **测试/夹具**：tests/run **142/142**（134 + 8 组 host）；run_tests **634/634**；tooling 46/46；x64 **307/307**（qemu 复核）；`run_hc_checks.py` **1725/1725**；M1 语料 **1414**（lexer 21、parser 4、AST 4、check 338+1414、diag 375、fuzz 300）；`run_cli_checks.py` **15/34**（通过 version/help/no-args/check/run/build/错误与选项场景；19 项为 fmt/doc/explain/doctor/tour/new/init/test/project/MCP/LSP 延后命令与 x86_64 build）。修复 `run_check_checks.py` 未向 `run_selfhost_diff.py` 传递 `--reference` 的 harness 缺陷。
- **自举/门禁**：fix1==fix2==fix3 **2,926,737 B、sha256 `75e68db7b69ecdb1d6f21c12fad1dbc3213dadf9765c427e40f9c06542ad525f`**（boot-1417 109s/121s/121s；负责人独立 stage1 108.8s 同 sha）；seed12 门禁 hc_h1 **2,926,745 B `ccf3fb99…`**；check_dump **1,976,219 B `0fb5dbe00e965a99645a8142c557e1b02af1640b95809e427897f74f8b45f9c7`**（330+1393 → 338+1414；H sema 注册 ProcessOutput/宿主内建导致增大）；两 seed 门禁通过，stage0/stage1 check_dump 逐字节一致。
- **限制**：hc `check` 复用编译管线+dummy main，尚非独立 check_dump 前端，部分 codegen-only 限制/诊断分类可能不同；`run` 使用既有 `exec` shell 包装器（为保持 boot-1417/seed12 可编译 hc 源码），stdout/stderr 在子进程结束后回放而非实时交织，stderr 末尾换行归一化，缓存路径为 `.hydrogen/run/<stem>`（非 `<stem>_<hash>`）；import 搜索路径/项目模式未实现；build/run 仅 aarch64-linux（x86_64 build 未支持）；宿主 runtime 为 aarch64-linux syscall 实现；用户自定义 `ProcessOutput` 在 hc 得到重名错误而非 reserved 诊断；Windows 真机测试暂停。
- **发布（2027-01-01）**：tag `v1.4.18`（commit `ce00c1f`）触发 npm-publish run 53025595052 成功：npm `@xiaxia212/hydrogen@1.4.18`（`latest=1.4.18`、SLSA provenance、gitHead `ce00c1f9df843e09df70288e221bf6cc50006d48`；安装验证 version=1.4.18、hello 正常）、GitHub Release `v1.4.18` 附 `xiaxia212-hydrogen-1.4.18.tgz` 与 `hc-aarch64-linux`（2,926,745 B，sha256 `ccf3fb99e7a69580b277a94f1bd9540ac00dca8c82ab88f1c1ca9e666f510870`）；selfhost-checks run 53025587030 success（v1.4.12 H bootstrap → stage1 门禁，338+1414 两阶段一致，check_dump `0fb5dbe0…`）。

## 1.4.17 M2 FFI 动态 ELF 与 TCP 运行时（2027-01-01）

### Added / Changed

- **FFI（`extern "C"` / `extern "aapcs64"`）**：H 编译器 `hc` 收集 extern 声明、校验 ABI/签名/#[link_name]/泛型/重复与缺少 `--include`；`--include <header>`/`--include=<header>` 至少一个头文件；`#[link_name = "..."]` 符号映射；libc/libm 返回宽度表（`strlen` U64、`atoi`/`abs` S32、`sin`/`cos` F64 等）；String 实参拷贝为 NUL 结尾 C 串、整数/指针参数 `x0..x7`、Float `d0..d7`、PCS 返回值适配（`sxtw`/`uxtw`/Float bits/char*→String/Bool/Unit）；按需动态 ELF64（ET_EXEC `0x400000`，PT_PHDR/PT_INTERP/PT_DYNAMIC/PT_GNU_STACK，RX/RW LOAD，`libc.so.6`/`libm.so.6` DT_NEEDED，SysV DT_HASH、dynsym/dynstr、PLTGOT/JMPREL/PLTRELSZ、BIND_NOW，按导入的 GOT 间接 PLT stub）；FFI+Json >64K 时 RW 段按 64K 边界移动；非 FFI 保持静态 ELF 与 check_dump 字节不变。
- **TCP 运行时（`hc_tcp_src.hydro`，仅引用 tcp_* 时发射）**：`tcp_listen`/`tcp_accept`/`tcp_connect`/`tcp_read`/`tcp_write`/`tcp_close` 类型与参数诊断；原始 Linux syscall 实现（无 libc）；IPv4 通配监听 + SO_REUSEADDR、每次 connect 全新候选表（修复旧候选残留）、IPv4/IPv6 字面量/`[::1]`/`localhost` 解析、参考错误文案（`connect: Connection refused` 等）、`tcp_read` <=0→4096/上限 1MiB/EINTR 重试/EOF→Ok("")、`tcp_write` MSG_NOSIGNAL 循环、`tcp_accept`；`stdlib/httpc.hydro` 全辅助函数可编译并匹配 HTTP 解析金标。
- **测试/夹具**：新增 5 个正夹具（`ffi_demo`、`ffi_abi_aapcs64`、`ffi_link_name`、`tcp_repeated_connect` 含 5-run `.stress`、`stdlib_httpc`）+14 个负夹具（FFI 10、TCP 4）；`run_hc_checks.py` 支持 `.flags` sidecar（shlex 传给参考与 hc）及动态 ELF 结构校验；`run_hc_checks.py` **1677/1677**（1623+54）；tests/run 全量调查 **134/134 通过、0 compile-fail、0 mismatch**；完整体验 M1 语料 **1393/1393**（lexer 21、parser 4、AST 4、check 330+1393、diag 375、fuzz 300）；run_tests 618/618、tooling 46/46、fmt 全仓干净。
- **自举/门禁**：fix1==fix2==fix3 **2,845,497 B、sha256 `5c3e8ae08c3b08b593d52e57fd23f91bfa56d3e7527b3f7a06e33005f6e55023`**（v1.4.16 bootstrap 113s/137s/130s；负责人独立 stage1 复测 2m24s 同 sha）；v1.4.12 种子门禁 hc_h1 **2,845,489 B `56a39619…`**；check_dump 不变 **1,968,987 B `9fb9d535…`**（330+1393 两阶段一致）；官方两 seed 门禁通过。
- **限制**：FFI 头文件仅用于满足 `--include` 要求，不解析原型；ABI/返回宽度基于内建 libc/libm 表，未知符号按 64 位 Int/double/CStr 回退；默认每个 extern 声明都生成 eager import（即使未调用）；`--link`/自定义 DSO/`--ffi-abi` 覆盖未实现；FFI 与线程组合未测试/不支持（TPIDR_EL0 TLS 交互）；TCP 只解析 IPv4/IPv6 字面量与 `localhost`，任意主机名不做 DNS（错误 `connect: cannot resolve host <host>`）；TCP listener 为 IPv4 基础。Windows 真机验证按用户要求暂停。
- **发布（2027-01-01）**：tag `v1.4.17`（commit `90219c5`）触发 npm-publish run 53014190151 成功：npm `@xiaxia212/hydrogen@1.4.17`（`latest=1.4.17`、SLSA provenance、gitHead `90219c57…`；安装验证 version=1.4.17、hello 正常）、GitHub Release `v1.4.17` 附 `xiaxia212-hydrogen-1.4.17.tgz` 与 `hc-aarch64-linux`（2,845,489 B，sha256 `56a39619d005d9d3456e0e75c179e5b341a26645597f8d9964db455188ac82ab`）；selfhost-checks run 53014182532 success（v1.4.12 H bootstrap → stage1 门禁，330+1393 两阶段一致，check_dump `9fb9d535…`）。

## 1.4.16 M2 系统/布局/Json/钩子（2027-01-01）

### Added / Changed

- **repr 感知布局**：`#[repr(C)]`、`#[repr(packed)]`、`#[repr(align(N))]`（可组合）；`size_of`/`align_of`/`offset_of` 与参考一致；struct 字段加载/存储/新描述符（Bool 1 字节/Unit 0/其他 8 字节 cell 模型；嵌套/枚举）；默认 struct 程序保留旧 8 字节路径，使 check_dump 字节不变。
- **`#[panic_handler]`**：顶层函数签名 `fn(String) -> Never`、重复/位置/返回类型诊断；所有 panic 入口（assert、OOB、除零、unwrap、OOM 等）分发；处理器入口临时禁用自定义分配器。
- **`trait Allocator` + `#[global_allocator]`**：alloc/dealloc 校验、工厂签名/返回类型/泛型限制、重复/位置/缺方法诊断；hook 启动、GC 禁用、reference-rounded `(size+31)&~15` 尺寸、null → OOM、数组增长 dealloc；仅声明 Allocator impl/工厂时注册 builtin trait。实现为 hc 堆上的 hook/计数包装（非 arena 替代；raw_alloc/raw_free 绕过；通用回收不调用 dealloc）。
- **Json**：`Json` 类型、json_* 内建（parse/stringify/pretty/null/bool/int/float/string/array/object）、方法与格式化/相等；按需发射 `HC_RUNTIME_EXT_JSON_SRC`（raw 16 字节 tagged 节点）；JSON 聚合通过条件 patch 描述符；float 用既有格式化（极端精度/量级与参考有差异，1e-400 拒绝，极大整数 token 溢出行为不同）。
- **模块/测试**：新增 `selfhost/src/hc_layout.hydro`（269 行）与 `hc_layout_patch.hydro`（35 行）；`hc.hydro` 29629 行、`hc_rt.hydro` 2670 行、`hc_runtime_src.hydro` 35 行/209.1KB；10 正 +17 负夹具（含 systems_allocator_pool.stress=5）；`run_hc_checks.py` **1623/1623**；fmt 523（全仓 1377）；M1 语料 **1373/1373**（lexer 21/21、parser 4/4、AST 4/4、check 330+1373）；diag 375；fuzz 300；run_tests 618/618；tooling 46/46；tests/run 调查 **129/134 通过、5 编译失败（FFI 3、TCP 2）、0 mismatch**。
- **自举/门禁**：fix1==fix2==fix3 **2,787,025 B、sha256 `475eef466ef5daf59232637bd4ffd66f3ef1108a2751d6b370a25d181bccdc2a`**（v1.4.15 bootstrap 104s/107s/105s）；v1.4.12 种子门禁 hc_h1 2,787,041 B `8b6dbf08…`；check_dump 不变 **1,968,987 B、`9fb9d535…`**（330+1373 两阶段一致）；官方两 seed 门禁通过。
- **预留/文档**：CLI 侦察已归档 `docs/SELF_HOST.md` §12，task-87/88/89 建立；`tests/selfhost/run_cli_checks.py` 24 场景自检通过；参考侧宿主 OS 原语在隔离分支 `host-builtins-ref`（72fb3e0，634/307 测试通过）待与 H 侧一起合并；Windows 真机测试按用户要求暂停。
- **发布（2027-01-01）**：tag `v1.4.16`（commit `2ab7864`）触发 npm-publish run 53005613155 成功：npm `@xiaxia212/hydrogen@1.4.16`（`latest=1.4.16`、SLSA provenance、gitHead `2ab78645…`；安装验证 version=1.4.16、hello 正常）、GitHub Release `v1.4.16` 附 `xiaxia212-hydrogen-1.4.16.tgz` 与 `hc-aarch64-linux`（2,787,041 B，sha256 `8b6dbf08d6c244e29aed87c5705419c7a472e8fabb38f35b61fe39b4527817be`）；selfhost-checks run 53005597849 success（v1.4.12 H bootstrap → stage1 门禁，330+1373 两阶段一致；初次 npm 查询短暂延迟后成功）。

## 1.4.15 M2 语言完备性（通用 const/数组模式/Never/求值顺序/OOM）与并发 lost-wakeup 修复（2026-12-31）

### Added / Changed

- **通用 lazy const**：首次使用一次初始化、依赖顺序、GC-rooted const cells/roots array；Int/Bool/String/Ordering 内联快路径保留；支持 Float/PI、Array/Map/Set/Box/struct/enum/Option/Result、函数值/闭包、泛型 ctor/fn、Channel/JoinHandle、未标注推断（保留 metadata）、map 字面量依赖扫描；const 负诊断与 PI 内建/重定义拒绝。
- **数组模式**：定长 `[a, b]`、`..rest`（快照绑定）、嵌套、泛型、if-let/while-let、穷尽性/不可达检查（对奇异跨 min/open group 保守）。
- **Never / if-let-else**：`Never` 返回类型、回调（含 `Array.map` 回调 Never）、运算符/let/if/while/if-let/while-let/match 诊断；`if let ... else` 链；上游 if-let compile_fail 对齐。
- **语义/诊断修复**：`types_order` 泛型 struct/enum 元数据交错修复；**复合参数延迟格式化**（参数左到右求值、格式化在参数求值后；标量快路径不变以保持 check_dump 字节一致；修复 `basic` 求值顺序）；`filled_array` >2^28 OOM panic `panic: out of memory` exit 101；`Array<String>` 只读参数共享优化（非泛型/非方法/标量返回；game_codecs 33.8s→0.043s，所有权语义验证）。
- **并发 lost-wakeup 修复（关键）**：`__hc_mutex_lock` slow path 原忽略 CAS(1→2) 结果后以 reload 值 futex 等待，可能在未设置 waiter bit 时睡在 expected=1，unlock(old==1) 不唤醒→偶发挂起（sync_mutex 1/40、sync_contention 旧 hc 7/20 超时）。修复：仅 state==2 或 CAS(1→2) 成功时以 expected=2 等待，CAS 失败则继续锁循环；RwLock read_unlock 在剩余低 31 位为 0 时唤醒 writer；Condvar wait 持锁下 acquire 加载 seq；审计 Once/channel/thread/allocator 协议。新增 `.stress` 可选侧车与 `sync_contention` 回归夹具（8×4000 Mutex ops+RwLock/Condvar/Once/channel；旧 hc 7/20 超时，新 hc 100/100；sync_mutex 820/820、rwlock/condvar/once/atomic/channel/thread/GC 压力零挂起）。
- **测试**：12 正 +20 负夹具；`run_hc_checks.py` **1538/1538**（1437+11×5+20×2+sync_contention 5+stress 1）；fmt selfhost/src+tests/selfhost/hc **494**（全仓 1348）；M1 语料 **1344/1344**（lexer 21/21、parser 4/4、AST 4/4、check 330+1344）；diag 375；fuzz 300；`run_tests.py` 618/618；tooling 46/46。完整 tests/run 调查：**122 OK / 12 compile-fail / 0 mismatch**（剩余 12：ffi_abi_aapcs64、ffi_demo、ffi_link_name、json_builtins、stdlib_httpc、tcp_repeated_connect、systems_allocator_pool、systems_layout_queries、systems_panic_assert、systems_panic_handler、systems_panic_oom、systems_raw_ptr_layout）。
- **自编译/门禁**：fix2==fix3 **2,686,625 B、sha256 `fb7b80057b5763c8ef9bc3273f42aa48f908fca8e4e391f76f7235bceb58de4a`**；bootstrap v1.4.14 `hc-boot-1414` → fix1 2,686,641 B `ff0b7f19…`（102s）→ fix2 95s → fix3 97s 同 sha；v1.4.12 固定种子同 fix1（CI 兼容）；官方 `--with-stage1` 门禁两 seed 均全通过；check_dump 不变 **1,968,987 B、`9fb9d535…`**（330+1344 两阶段一致）。
- **限制**：剩余 12 个 reference 夹具（FFI、json/tcp 内建、panic_handler/global_allocator/Allocator hooks、#[repr]/layout）待下一任务；const dyn/supertraits/泛型 trait/关联类型默认值未支持；lock poisoning/AtomicI*/AtomicPtr/timed Condvar 等范围外；数组穷尽性对奇异跨 min/open group 保守；FFI/CLI/工具链/x86_64/Windows/M3 2.0 增量与既有预编译二进制为 C++ 参考等限制不变。
- **发布（2026-12-31）**：tag `v1.4.15`（commit `15c5b82`）触发 npm-publish run 52981002766 成功：npm `@xiaxia212/hydrogen@1.4.15`（`latest=1.4.15`、SLSA provenance、gitHead `15c5b829…`；安装验证 version=1.4.15、hello 正常）、GitHub Release `v1.4.15` 附 `xiaxia212-hydrogen-1.4.15.tgz` 与 `hc-aarch64-linux`（2,686,641 B，sha256 `ff0b7f19…`）；selfhost-checks run 52980993350 首次因新夹具 `const_channel` 的调度竞态失败（1537/1538，`worker end` 与 `recv` 顺序非确定）；已将夹具改为先 join 再 recv（commit `2460482`），复跑 run 52981525029 **success**（4m 左右，v1.4.12 H bootstrap → stage1 门禁，330+1344 两阶段一致）。

## 1.4.14 M2 atomics 与同步原语（2026-12-27）

### Added / Changed

- **Atomics**：AtomicBool/AtomicU8/AtomicU16/AtomicU32/AtomicU64/AtomicUsize（8 字节 GC 共享 cell）；`new/load/store/swap/compare_exchange/compare_exchange_weak/fetch_add/sub/and/or/xor`；精确宽度截断/零扩展/回绕（U64 负位型、AtomicBool 0/1；AtomicBool 拒绝 fetch_*）；共享句柄可放入 struct/泛型 struct/泛型函数/Array/Map/Box/Option/闭包/dyn payload/递归 `Mutex<Option<Node>>`；CAS Result 契约与 CAS-loop/spinlock 线程压力；LDR/LDAR/STLR + LDXR/STXR + DMB ISH/ISHLD/ISHST；安全操作（无需 unsafe）；不可打印/不可比较、拒绝作 Set 元素/Map 键；const 含 atomics 拒绝（含推断初始化）。
- **Ordering/fence**：Ordering 标量类型与五常量（表达式/值/struct 字段/`const O: Ordering`/动态参数）；非法 ordering 的静态与运行时诊断/panic 文案；`fence`/`compiler_fence` 全部 ordering。
- **Mutex<T>/MutexGuard<T>**：`new` 期望类型驱动 payload 推断/深克隆；`lock/try_lock/with`；guard `get/set/unlock`、guard 拷贝/别名、`set` 变异接收者检查；payload 支持 Unit/Float/String/Option/Array/Box/struct/泛型/dyn/Atomic/Ordering；futex 锁 + 自死锁检测与精确 deadlock/unlock panic；`with` 闭包 panic 时锁保持持有。
- **RwLock<T>/RwReadGuard/RwWriteGuard**：`new/read/write/try_read/try_write`；guard `get/set/unlock`；并发读者+写者排他；try 状态语义；非法 read-after-write/unlock panic 文案；共享句柄/别名。
- **Condvar**：`new/wait/notify_one/notify_all`；mutex 释放/重获 + futex 序列协议、predicate 循环、多等待者唤醒、guard 类型检查。
- **Once**：`new/call_once/is_done`；并发 claim/wait/done、重复调用抑制、初始化 panic 保持 running 状态。
- **时间内建**：`now_ms`/`monotonic_ms`/`clock`（lazy epoch 存 GC 元数据尾）与既有 `sleep_ms`；仅时间源码也会选入并发运行时。
- **运行期/GC**：原子/同步 cell 为 GC 堆块（8/32/24/16 字节）；sync helper 用 TPIDR owner id（+1）+ futex；沿用 worker 存活不 GC、join 后恢复；递归类型经 Mutex/RwLock/guard/Atomic/Ordering 允许；guard/atomic handles 浅拷贝；dyn payload 含 handle 显示 `<unprintable>` 且不可比较。
- **测试**：18 正夹具 + 42 负夹具（145 新 fixture 文件，60 新 `.hydro`）；`run_hc_checks.py` **1437/1437**（1263+18×5+42×2）；fmt selfhost/src+tests/selfhost/hc **462**（全仓 1316）；M1 全语料 **1312/1312**（lexer 21/21、parser 4/4、AST 4/4、check 330+1312）；`run_tests.py` 618/618；tooling 46/46；diag 375；fuzz 300。上游原子/同步 11/11 运行夹具匹配；累计目标运行夹具 29/29（11 新 + thread/channel/iterator/dyn 18）；21/21 原子/同步 compile_fail 匹配。
- **自编译/门禁**：v1.4.13 bootstrap `hc-aarch64-linux`（7b9572aa）→ **fix1==fix2 2,648,745 B、sha256 `70b45a2b3cfb15271fddc41cf00cc8a9eeeae1f914556611ed5acf9b31d3e282`**（87.31s/87.23s）；v1.4.12 固定种子 → 同 sha 88.25s（CI 兼容）；官方 `--hc /tmp/hc-aarch64-linux --with-stage1` 全通过（stage0/stage1 check_dump 同 sha `9fb9d5359e276e4fe84eba15bec0a0cecd8e37e6b323de295e78a2e0daebc570`，1,968,987 B，330+1312）。
- **限制**：`#[panic_handler]`/`#[global_allocator]`/内建 `Allocator` trait/hooks 延后；锁 poisoning、timed Condvar wait、AtomicI*/AtomicPtr、wait/wake/fetch_min/max 不在参考面/范围外；`const Channel<T>`/`const JoinHandle` 仍不支持；无类型 `Mutex::new(Option::None)` 沿用既有 Option 推断文案差异；混合多 handles 结构格式化字段选择与参考有差异；线程栈保持映射；FFI、CLI/工具链、x86_64/Windows、M3 2.0 增量与既有预编译二进制为 C++ 参考等限制不变。
- **发布（2026-12-27）**：tag `v1.4.14`（commit `5e74556`）触发 npm-publish run 52105086608 成功：npm `@xiaxia212/hydrogen@1.4.14`（`latest=1.4.14`、SLSA provenance、gitHead `5e745561…`；安装验证 version=1.4.14、hello 正常）、GitHub Release `v1.4.14` 附 `xiaxia212-hydrogen-1.4.14.tgz` 与 `hc-aarch64-linux`（2,648,745 B，sha256 `70b45a2b…`）；selfhost-checks run 52105078502 success（4m51s：参考 stage0 构建 + M1/M2 hc 夹具 + v1.4.12 H bootstrap → stage1 门禁，330+1312 两阶段一致）。

## 1.4.13 M2 并发运行时：spawn/JoinHandle 与 Channel<T>（2026-12-27）

### Added / Changed

- **spawn / JoinHandle**：`spawn(|| ...)`/命名函数值（期望 `fn() -> Unit`，闭包按值捕获）→ `JoinHandle`；join 多次/嵌套 spawn/join；handle 放入 Array/Option/Map/Box/struct；worker panic 在 join 时向调用线程重抛（支持动态消息、嵌套传播），未 join 的 worker panic 静默；main panic `exit_group(101)`；worker 内 `args()`/`env()`/打印/文件 I/O 使用复制的初始栈指针；`sleep_ms`（EINTR 重试，ms<=0 no-op）。
- **Channel<T>**：内建泛型类型；`channel()`/`channel(cap)` 期望类型驱动构造（cap<=0 panic `channel capacity must be positive`）；`send`/`try_send`/`recv`/`try_recv`/`close`/`is_closed`/`is_empty`/`len`；无界/有界阻塞、FIFO、close 唤醒阻塞收发、closed panic 文案（`send() on a closed channel`、`recv() on a closed empty channel`、try_send/try_recv 语义）；共享句柄（拷贝不深克隆，元素 send 时深克隆）；`Channel<Unit>`/函数/`dyn Trait`/`Channel`/`JoinHandle`/聚合/嵌套容器；递归 `Channel<Node>` 按当前参考拒绝；格式化/相等/Set/Map-key 诊断匹配参考。
- **线程运行时（aarch64-linux）**：真实 `clone(2)`（CLONE_VM|FS|FILES|SIGHAND|THREAD|SYSVSEM|SETTLS）+ 1MiB mmap 线程栈 + `futex(2)` + 线程 exit + `TPIDR_EL0` ThreadState；GC 管理的 128B ThreadState/channel block/node；分配器 spinlock（共享 bump 高水位存 GC 元数据尾部），GC worker 存活门控、全部 join 后恢复；worker OOM 释放分配锁；线程栈不解除映射（SPEC §11.1/参考）。参考构建 hc_h 条件分支超范围修复（`Array<Bool>` 访问拆小函数并提前预热，不改变运行时行为）。
- **测试**：16 正夹具 + 21 负夹具（100 新 fixture 文件，37 新 `.hydro`）；`run_hc_checks.py` **1263/1263**（1141+16×5+21×2）；fmt selfhost/src+tests/selfhost/hc **402**（全仓 1256）；M1 全语料 **1252/1252**（lexer 21/21、parser 4/4、AST 4/4、check 330+1252）；`run_tests.py` 618/618。上游 12/12 线程/Channel 夹具匹配（`thread_panic` 为 `.err` 子串语义）；4/4 `dyn_trait_*` 运行夹具通过（含 `dyn_trait_value_semantics`）；13/13 `dyn_*` compile_fail 匹配；既有 trait/container 12/12 通过（`set_elements` 仍受 const Set 影响）。
- **自编译/门禁/发布链**：1.4.12 H bootstrap `hc-aarch64-linux`（2,512,649 B `df978b3a…`）→ `fix1` **2,559,849 B、sha256 `7b9572aa59c0fed5c86ea1d5da1287ecb19b8bbb49c593b9c978626c194694bf`**（87.58s）；`fix1` → `fix2` 85.41s 同 sha。官方 `run_hc_frontend_checks.py --hc /tmp/hc-aarch64-linux --with-stage1` 全通过：stage0/stage1 check_dump 同 sha `9fb9d5359e276e4fe84eba15bec0a0cecd8e37e6b323de295e78a2e0daebc570`（1,968,987 B；330/330+1252/1252）。参考构建 hc_h 在本机 8GB 编译当前 hc.hydro 于 stage1 自编译 OOM（基线 1.4.12 亦如此）；CI workflows（`.github/workflows/selfhost-checks.yml`、`npm-publish.yml`）改为下载已发布 **v1.4.12 `hc-aarch64-linux`** 作为 H bootstrap 验证/发布新 `hc-aarch64-linux` 资产（固定种子，未来需要时升级）。
- **限制**：atomics/Ordering/fence/Mutex/RwLock/Condvar/Once/Allocator hooks 延后；`const Channel<T>`/`const JoinHandle` 不支持（参考接受，hc 明确报错）；`now_ms`/`monotonic_ms`/`clock` 未支持；递归 `Channel<Node>` 按当前参考拒绝；线程栈 1MiB 不解除映射；FFI、CLI/工具链、x86_64/Windows、M3 2.0 增量与既有预编译二进制为 C++ 参考等限制不变。
- **发布（2026-12-27）**：tag `v1.4.13`（commit `400ee8b`）触发 npm-publish run 52094465274 成功：npm `@xiaxia212/hydrogen@1.4.13`（`latest=1.4.13`、SLSA provenance、gitHead `400ee8bff…`；安装验证 version=1.4.13、hello 正常）、GitHub Release `v1.4.13` 附 `xiaxia212-hydrogen-1.4.13.tgz` 与 `hc-aarch64-linux`（2,559,849 B，sha256 `7b9572aa…`）；selfhost-checks run 52094453890 success（4m32s：标准参考 stage0 构建 + M1/M2 hc 夹具 + 下载 v1.4.12 H bootstrap 的 bootstrap+stage1 前端门禁，330+1252 两阶段一致）；本地 `/tmp/hbuild1413/hydrogen` 回归 run_tests 618/618、tooling 46/46。

## 1.4.12 M2 bootstrap 修复：raw_alloc_keepgc 保持 GC + 恢复 stage0/stage1 自编译门禁（2026-12-27）

### Added / Changed

- **`raw_alloc_keepgc`（unsafe 内建）**：与 `raw_alloc` 相同的 mmap 原始块语义（16 字节对齐、零初始化、独立于 H 堆/全局分配器、`raw_free` 兼容），但**不设置 GC sticky 关闭**，保持保守标记-清扫运行；块仍不在 GC 区域表/不被扫描，不得只在其中保存 H 堆值。实现覆盖参考 C++ sema、ARM64 `native_runtime`/`native_codegen`、x86-64 Linux `x64_gc`/`x64_codegen`（Windows 随 `raw_alloc` 拒绝）；H sema 与 `hc` 同步支持（hc 将 keepgc 作为 `raw_alloc` 别名，hc 自身 GC 不因 raw_alloc 关闭）。
- **自举编译器 arena 迁移**：`selfhost/src/parser.hydro`、`types.hydro`、`sema.hydro` 的整数 arena 从 `raw_alloc` 改为 `raw_alloc_keepgc`；参考编译器构建的 stage0 `hc_h` 编译 `hc.hydro` 时参考 GC 保持开启，内存大幅下降（本机 8GB 成功；此前 1.4.10/1.4.11 参考 stage0 自编译因 sticky 关闭 GC 在 8GB/CI 8GB OOM）；`raw_alloc` 的既有关闭 GC 行为与 `tests/gc` 期望不变。
- **验证**：`run_hc_checks.py` **1141/1141**、`run_tests.py` 618/618、tooling 46/46、fmt selfhost/src+tests/selfhost/hc 365（全仓 1219）；M1 全语料 **1215/1215**（lexer 21/21、parser 4/4、AST 4/4、官方 check 330/330）。自编译：参考 stage0 hc_h（1,982,664 B sha `5f0ae10a…`）→ hc1（**122.72s**，本机 8GB 成功）；hc1 → hc2（84s）；**hc1==hc2：2,512,649 B、sha256 `df978b3a78f9137d98626c36aac246dacb174514dea69d22af0d7a845c7ec080`**；官方 `run_hc_frontend_checks.py --with-stage1`（新参考构建）全通过：stage0 hc 编译 check_dump 45.25s、stage1 自编译 122.72s、stage1 check_dump 37.57s，stage0/stage1 check_dump 同 sha `9fb9d5359e276e4fe84eba15bec0a0cecd8e37e6b323de295e78a2e0daebc570`（**1,968,987 B**；官方 330/330 + 全语料 1215/1215；sha/大小因 keepgc 内建字面量变化，行为/输出不变）。`raw_alloc_keepgc` 手工 ARM64 验证通过；x64 构建产物生成（本机无 qemu，未运行）。
- **1.4.11 回顾**：npm-publish run 52079909869 成功（npm `@xiaxia212/hydrogen@1.4.11`、GitHub Release `v1.4.11`）；selfhost-checks run 52079902032 失败于 stage1 自编译 `panic: out of memory`（参考 stage0 hc 编译 hc.hydro 超过 CI 8GB）；本版本修复并在 CI 复验。
- **限制不变**：const dyn、supertraits/泛型 trait/关联类型默认值/Allocator hooks、const Set/Map、FFI/线程、CLI/工具链、x86_64/Windows、M3 2.0 增量与既有保守 GC 256MiB/单线程/指针布局/预编译二进制为 C++ 参考等。
- **发布（2026-12-27）**：tag `v1.4.12`（commit `da9d467`）触发 npm-publish run 52082661941 成功：npm `@xiaxia212/hydrogen@1.4.12`（`latest=1.4.12`、SLSA provenance、gitHead `da9d467b…`；安装验证 version=1.4.12、hello 正常）、GitHub Release `v1.4.12` 附 `xiaxia212-hydrogen-1.4.12.tgz`；selfhost-checks run 52082654979 success（3m52s：标准参考 stage0 自编译链（keepgc，本机 8GB 不再 OOM）+ stage0/stage1 前端门禁，1141 hc 夹具 + 1215 语料）；本地 `/tmp/hbuild1412/hydrogen` 回归 run_tests 618/618、tooling 46/46、run_hc_checks 1141/1141。

## 1.4.11 M2 语言扩展：dyn Trait 对象（vtable/coercion/值语义/相等/格式化/对象安全）（2026-12-27）

### Added / Changed

- **dyn Trait 类型与强制转换**：`HC_TY_DYN`；`dyn Trait` 可用于局部/var/赋值/参数/返回/struct 字段/枚举负载/Array/Option/Result/Map/Set/Box/别名/泛型实参/裸指针/闭包/函数值/嵌套组合；期望类型驱动 coercion 把具体 payload 深克隆进 16 字节 GC cell `[vtable,payload]`；同 dyn 恒等；跨 dyn 与缺 impl 诊断；泛型 bound 与包装 payload（`Wrap<T>`/`Box<T>` 等）支持。
- **vtable 与动态分发**：按 `(trait, concrete)` 内联 `[type id, clone/eq/str thunks, 方法表]`；动态调用支持 default/override 方法、收/返 dyn、`Array<dyn>`、>8 参数栈传递、Float payload、空 trait、多 trait 同名方法、链式 dyn 返回、裸指针接收者、泛型 `T=dyn`；新增内部 `__hc_call_addr1/__hc_call_addr2`。
- **值语义/GC/相等/格式化**：dyn 纳入复合 clone 与描述符 kind 15，深拷贝贯穿 struct/enum/Array/Option/Result/Map/Set/Box/字段/get/set/闭包捕获；`HC_RUNTIME_EXT_DYN_COLLECTION_SRC` 仅源码含 dyn 关键字（字符串/注释外）时附加（普通程序与 `check_dump` 保持 baseline 字节）；相等：不同 concrete type false、同类型可比较按结构相等（含嵌套 dyn）、不可比较同类型受控 panic `cannot compare trait objects: concrete payload type is not equality-comparable`（exit 101）；格式化 payload 递归、`<unprintable>`、函数字段、嵌套 dyn。
- **对象安全/误用诊断**：关联类型、泛型方法、Self 参数/返回/嵌套、未知/非 trait、trait-as-type、coercion、方法可见性、ordering、Map key、impl 目标、接收者变异；诊断位置指向 `dyn` token。
- **测试**：4 正夹具（dyn_dispatch、dyn_value_semantics、dyn_eq_panic、dyn_gc_stress）+ 27 负夹具；`run_hc_checks.py` **1141/1141**（1067+4×5+27×2）；fmt selfhost/src+tests/selfhost/hc **365**、全仓 **1219**；M1 全语料 **1215/1215**（lexer 21/21、parser 4/4、AST 4/4、check 330+1215）；`run_tests.py` 618/618。上游 dyn 运行夹具 `dyn_trait_basic`/`dyn_trait_advanced`/`dyn_trait_eq_panic` 匹配参考（`dyn_trait_value_semantics` 受未支持 `Channel` 阻断）；13/13 dyn compile_fail needles 匹配；上游 trait 运行夹具 12/13（set_elements 受 const Set 影响）；broader trait/dyn/assoc/allocator compile_fail 39 项匹配 33（剩余 Allocator hooks 与 generic_trait_method_arg_mismatch 诊断差异）。
- **自编译/前端**：`check_dump` 不变 **1,968,723 B、sha256 `6a8862b8…`**（stage0/stage1 一致；330+1215 差分通过）；自编译 fixpoint 由 1.4.10 fixpoint g1（`ef1d25eb…`）引导：**hc1==hc2==hc3 2,512,265 B、sha256 `8dbb2990b2e029f543c46c7e6b88f0642572e380e2cb473e77fc535f6f1bbcff`**（≈81–83s；绝对路径自编译 83.46s 产同 sha）；官方 `run_hc_frontend_checks.py --with-stage1` 全通过。
- **限制**：`const dyn Trait` 不支持（常量仅 Int/Bool/String；参考接受，hc 报专用错误）；supertraits、泛型 trait 声明、关联类型默认值仍 parser 拒绝；Allocator/global_allocator hooks 未支持；`Channel` 内建未支持致 `dyn_trait_value_semantics` 未编译；`generic_trait_method_arg_mismatch` 因泛型 impl body 提前校验诊断不同；const Set/Map、FFI/线程、CLI/工具链、x86_64/Windows、M3 与既有保守 GC/指针布局/预编译二进制为 C++ 参考等限制不变。
- **发布（2026-12-27）**：tag `v1.4.11`（commit `b2fe263`）触发 npm-publish run 52079909869 成功（npm `@xiaxia212/hydrogen@1.4.11`、GitHub Release `v1.4.11` 附 tarball）；selfhost-checks run 52079902032 **失败**于 `M2 hc-built full frontend differential (stage0 + stage1)` 的 stage1 自编译（`panic: out of memory`，参考 stage0 hc 编译 hc.hydro 超过 CI 8GB）；1.4.12 以 `raw_alloc_keepgc` 修复并恢复门禁。

## 1.4.10 M2 语言扩展：静态 traits/impl/泛型约束/关联类型（2026-12-27）

### Added / Changed

- **静态 traits**：trait 声明（方法签名、默认方法）；`impl Trait for Type` 支持 struct/enum/`Int`/`Float`/`Bool`/`String`/`Box<T>`；默认方法/覆盖/`Self`；固有方法、内建方法与 trait 方法优先级；泛型 bounds（fn/方法/impl，多约束，调用/实例化检查）；泛型 impl/方法模板与无副作用目标匹配；trait 声明/impl override 参数、返回、类型参数、约束校验；未使用 trait 的默认体也校验；重复/缺失/多余/误用、trait-as-type、静态 trait 调用、link_name hook 拒绝等诊断。
- **关联类型**：`trait { type Item; }` 声明/约束、impl 绑定、泛型 impl 绑定；`T::Item` 本地/限定/嵌套/`Self::Item` 投影；字段/别名/签名中的投影；递归、缺失、歧义检查。
- **a64 代码缓冲**：32 位 word-oriented code buffer + 原始 string-table 指针，降低自编译峰值 heap（输出 ELF 字节不变）。
- **测试**：5 正夹具 + 40 负夹具（37 `.hydro` + 3 parser `.hydro.txt`）；`run_hc_checks.py` **1067/1067**（962+5×5+40×2）；fmt selfhost/src+tests/selfhost/hc **334**、全仓 **1188**；M1 全语料 **1184/1184**（lexer 21/21、parser 4/4、AST 4/4、check 330+1184）；`run_tests.py` 618/618。上游 trait 运行夹具 12/13 匹配参考（独立复测 12/12 PASS；`set_elements` 受 const Set 延后影响）；trait 相关 compile_fail needle 30/42 匹配（未匹配主要为 dyn 延后、Allocator/global_allocator hooks、generic impl 提前校验诊断差异）。
- **自编译/前端**：`check_dump` 不变 **1,968,723 B、sha256 `6a8862b8…`**（参考构建 hc、g1/g2/g3 与官方 stage0+stage1 门禁产物一致；330+1184 差分通过）。自编译 fixpoint **g1==g2==g3：2,441,969 B、sha256 `ef1d25eb7b86430ffc76ed984552f144262cb4e5265b4273af20a8c123315dd1`**（79/79/81s）；新 hc 绝对路径自编译 77.85s 产同 sha；**旧 1.4.9 fixpoint hc 直接编译最终源码在本机 256MiB heap 下 OOM**（旧 code buffer 需 32MiB 连续块，最大空闲块约 25.6MiB），经 inter2（2,443,593 B `5038a6bf…`，由预格式化功能快照 + 当前 a64 构建）过渡到 g1；官方 `run_hc_frontend_checks.py --with-stage1` 通过。
- **限制**：`dyn Trait` 对象显式拒绝（`dyn trait objects are not supported in this slice`；无 vtable/object-safety/coercion）；supertraits、泛型 trait 声明、关联类型默认值仍 parser 拒绝；`Allocator`/`global_allocator` hooks 未支持；`generic_trait_method_arg_mismatch` 因泛型 impl body 提前校验与参考诊断不同；const Set/Map、FFI/线程、CLI/工具链、x86_64/Windows、M3 2.0 增量与既有保守 GC/指针布局/预编译二进制为 C++ 参考等限制不变。
- **发布（2026-12-27）**：tag `v1.4.10`（commit `f9ff407`）触发 npm-publish run [52072670875](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52072670875) 成功；npm `@xiaxia212/hydrogen@1.4.10`（`latest=1.4.10`、SLSA provenance、gitHead `f9ff407c…`；传播延迟后安装验证通过）、GitHub Release `v1.4.10` 附 `xiaxia212-hydrogen-1.4.10.tgz`；selfhost-checks run [52072665362](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52072665362) success（标准参考 stage0 自编译链 + 1067 hc 夹具 + 1184 语料 + 前端 stage0/stage1 门禁）；本地 `/tmp/hbuild1410/hydrogen` 回归 618/618、tooling 46/46。

## 1.4.9 M2 集合与迭代器：Map<K,V>、Set<T>、Iterator<T>（2026-12-27）

### Added / Changed

- **Set<T>**：内建泛型类型/字面量 `Set {}`/`Set { ... }`、`Set::new()` 期望类型推断（`::<Int>` turbofish）；`insert/remove/contains/len/is_empty/clear/values/iter/into_iter`、`len(set)`；插入顺序确定性、无序结构相等（Float NaN 语义）、深克隆/GC/描述符、`Set([..])` 格式化；元素/键类型规则（Int/Float/Bool/String/Unit/struct/enum/Option/Result/Array/Map/Set 支持；function/Box/Iterator/handle 等拒绝）；递归值类型检查。
- **Map<K,V>**：内建泛型类型/字面量 `Map {}`/`Map { k: v, ... }`；`insert/get/contains_key/remove/clear/keys/values/len/is_empty/iter/into_iter/keys_iter/values_iter`、`len(map)`；索引读写、复合赋值与字段 lvalue 变异（`m[k].field = ...`）、缺失 key panic；`IterPair<A,B>` 内建泛型 struct；结构相等/格式化/深克隆/GC；Map 可含闭包/函数值；键规则与递归检查。参考无 `Map::new`，hc 同样拒绝。
- **Iterator<T>**：`.iter()/.into_iter()` 源覆盖 Array/String/Set/Map/range（快照语义）；`next`（可变接收者、临时值拒绝）、`collect`、`map/filter/filter_map/fold/reduce/count/any/all/find/skip/take/zip/enumerate`；`Indexed` 内建 struct；`for x in iterator`；惰性/短路/回调推断/值语义/闭包与函数值集成。参考无 `Iterator.for_each`，hc 同样拒绝。
- **运行时**：源码扫描仅在用户源码使用 Set/Map/Iterator 或 `.iter/.into_iter` 时附加 collection 运行时扩展；普通程序保持 baseline 运行时，`check_dump` 哈希不变。
- **测试**：6 正夹具（collections_set/map/iterator/iterpair_indexed/generics、map_panic）+ 55 负夹具；`run_hc_checks.py` **962/962**（822+6×5+55×2）；fmt selfhost/src+tests/selfhost/hc **292**、全仓 **1146** 文件；M1 全语料 **1142/1142**（lexer 21/21、parser 4/4、AST 4/4、check 330+1142）；`run_tests.py` 618/618。上游 collections/iterators_core/map_struct/map_fn/reduce_fn/set_basics/set_generics_iter/infer_literals 8 项匹配参考输出。
- **自编译/前端**：`check_dump` 不变 **1,968,723 B、sha256 `6a8862b8…`**（stage0/stage1-fixpoint 一致；330+1142 差分通过）；自编译 fixpoint 由 1.4.8 fixpoint hc 引导：**m1==m2==m3 2,327,129 B、sha256 `76a2b50389cb878d1987ff1f7bca93a9b810310f41aaf0ba8f1fa6082d5dc678`**（68.51/68.58/68.57s；m3 编译 hello 正常）。
- **本地内存边界**：自举 hc 的固定 256MiB GC heap 在**绝对路径**编译当前 hc.hydro 时可能 OOM（`panic: out of memory`）；相对路径自编译 fixpoint 正常，stage1-fixpoint hc 编译 check_dump 正常；本机 8GB 无法跑参考-built stage0 自编译（约 7.0GB OOM），CI 标准链验证。后续可评估增大自举编译器堆或降低编译期分配。
- **限制**：const Set/Map 延后；`Array.map` 回调返回 Never 仍未支持；上游 iterators_consumers/for_control 依赖 Channel、iterators_semantics 依赖 trait、set_elements 依赖 const Set；traits/dyn/关联类型、FFI/线程、CLI/工具链、x86_64/Windows 与 M3 待做；保守 GC 256MiB/单线程/raw_alloc/指针布局/预编译二进制为 C++ 参考等既有差异不变。
- **发布（2026-12-27）**：tag `v1.4.9`（commit `6aefa08`）触发 npm-publish run [52060339278](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52060339278) 成功；npm `@xiaxia212/hydrogen@1.4.9`（`latest=1.4.9`、SLSA provenance、gitHead `6aefa08e…`；传播延迟后安装验证通过）、GitHub Release `v1.4.9` 附 `xiaxia212-hydrogen-1.4.9.tgz`；selfhost-checks run [52060334334](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52060334334) success（标准参考 stage0 自编译链 + 962 hc 夹具 + 1142 语料 + 前端 stage0/stage1 门禁，确认 CI 环境通过绝对路径 hc 自编译）；本地 `/tmp/hbuild149/hydrogen` 回归 618/618、tooling 46/46。

## 1.4.8 M2 语言扩展：泛型函数/结构体/枚举/impl 单态化（2026-12-27）

### Added / Changed

- **泛型函数**：`fn id<T>(x: T) -> T`、多类型参数、递归/互递归、泛型调用泛型、Array/Option/Result/Box/指针/函数类型实参、闭包与高阶回调、期望函数类型上下文中的泛型函数值、单态化缓存；声明期用不透明类型参数检查签名与函数体（未实例化也报错）；嵌套/多态递归上限 32 并给参考风格诊断。显式自由调用 `f::<T>(...)` 为 hc 扩展（参考拒绝所有用户显式类型实参）；方法 turbofish 同参考 parser 拒绝。
- **泛型 struct/enum**：多类型参数、字段/期望/参数/嵌套构造器推导、嵌套泛型、别名到实例化、模式匹配、格式化（基名）/相等/克隆/描述符/GC、经 Box 的同参递归；直接/增长值递归拒绝；Box 打破的增长多态递归按参考产生 ensureStrHelper/ensureCloneHelper 嵌套诊断。类型参数可遮蔽用户/内建类型（保留名除外）；未绑定/非法参数诊断。
- **泛型固有 impl/方法**：`impl <T> W<T>`、特化 `impl W<Int>`、部分 `impl <T> W<Option<T>>`、泛型方法、静态/关联函数、泛型方法用于普通类型、别名、跨泛型/特化 impl 重复方法检查、接收者/目标匹配与适用性、未绑定方法/静态函数诊断、多态递归限制；impl 目标/模板字段/变体声明期校验。
- **测试**：4 正夹具（generics_functions、generics_structs_enums、generics_impl_methods、generics_gc_values）+ 24 负夹具（保留/重复类型参数、未绑定 fn/struct/enum/method/static、函数值无上下文/arity、类型实参个数、递归值/增长递归、未知字段/签名/目标、重复方法、特化错误接收者、未知 trait bound、where/const/generic alias parser 错误、未调用非法泛型体；4 个 parser/corpus 边界为 `.hydro.txt`）；`run_hc_checks.py` **822/822**（754+4×5+24×2）；fmt 全仓 1085 文件（selfhost/src + tests/selfhost/hc 231）；M1 全语料 **1081/1081**（lexer 21/21、parser 4/4、AST 4/4、check 330+1081）；`run_tests.py` 618/618。
- **前端/自编译**：`check_dump` 不变 **1,968,723 B、sha256 `6a8862b8…`**；stage0/stage1 产物逐字节一致；官方 330/330 + 全语料 1081/1081 差分通过。自编译 fixpoint 由 1.4.7 fixpoint `/tmp/hc_b2`（`a84e3878…`）直接引导：**g1==g2==g3 2,184,985 B、sha256 `4395f3419704f8271bea6f0054300fc44c94bde9debdade05b6de16dd44a4bce`**（53.63/53.62/53.60s；g3 编译 hello 正常）；本机 8GB 标准参考 stage0 自编译仍 OOM，CI runner 验证（1.4.7 run 52040579807 通过）。
- **限制**：traits/trait impl/trait bounds 未实现（trait 声明直接拒绝；未知 trait 报 unknown trait）；dyn Trait、关联类型/projection、where 子句、const 泛型、泛型类型别名声明、方法 turbofish 仍不支持/parser 拒绝；M1 H 前端对特化 impl 错误接收者的诊断与参考不同（H0900 vs 参考 no method；该负夹具保留为 `.hydro.txt` 待前端 follow-up）；既有保守 GC 256MiB/单线程/raw_alloc/指针布局/预编译二进制为 C++ 参考等限制不变。
- **发布（2026-12-27）**：tag `v1.4.8`（commit `e3f2828`）触发 npm-publish run [52048783388](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52048783388) 成功；npm `@xiaxia212/hydrogen@1.4.8`（`latest=1.4.8`、SLSA provenance、gitHead `e3f28281…`；传播延迟后安装验证通过）、GitHub Release `v1.4.8` 附 `xiaxia212-hydrogen-1.4.8.tgz`；selfhost-checks run [52048777176](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52048777176) success（标准参考 stage0 自编译链 + 822 hc 夹具 + 词法/诊断/parser/AST/check 1081 + 前端 stage0/stage1 门禁）；本地 `/tmp/hbuild148/hydrogen` 回归 618/618、tooling 46/46。

## 1.4.7 M2 运行时与标准库扩展：Box<T>、聚合格式化、format/assert/read_line 与常用方法（2026-12-27）

### Added / Changed

- **Box<T>**：内置 `Box<T>`（类型/别名/字段/参数/返回/数组/Option/Result/枚举/指针）；`Box::new(v)`、`.get()`、`.set(v)`、深值语义克隆、经 Box 的递归值类型（如 `Node { next: Option<Box<Node>> }`）、相等、格式化与 GC 描述符；Box 常量仍不支持（const 仅 Int/Bool/String）。
- **聚合格式化与 format()**：`str`/`{}` 对 Array/struct/enum/Option/Result/Unit/Box 的参考精确输出（嵌套/空/String/`<unprintable>` 函数值等）；`format(fmt, args...) -> String`（字面量编译期校验、动态运行时解析与参考 panic 文本、`{{`/`}}`）；`println/print/eprintln/eprint` 复用同一格式化。
- **assert/read_line**：`assert(cond)`/`assert(cond, msg)`（默认 `assertion failed`、msg 仅失败时求值、panic exit 101）；`read_line() -> Option<String>`（仅剥 LF、保留 CR、EOF/空行/长行；`run_hc_checks.py` 新增 `.in` sidecar）。
- **常用方法**：Array `is_empty/first/last/reverse/clear/insert/remove`；String `is_empty/trim/to_upper/chars`；Option/Result `expect`。未实现（参考同样无或后续）：Option `unwrap_or_else/filter/or`、Result `and_then/ok/err`、Array `for_each/fold/iter/next`、String `find/insert/remove/reverse`。
- **测试**：新增 14 正夹具 + 29 负夹具（`tests/selfhost/hc/` 与 `negative/`；总计 128 正 + 55 负 + helpers + 2 examples）；`run_hc_checks.py` **754/754**（626+14×5+29×2）；`fmt --check selfhost/src tests/selfhost/hc` **207 文件**；M1 全语料 **1057/1057**（lexer 21/21、parser 4/4、AST 4/4、check 330+1057）；`run_tests.py` 618/618；`tooling` 46/46。
- **完整前端**：`check_dump.hydro` 由 hc 编译为 **1,968,723 B、sha256 `6a8862b8160a04ea7021b0714e1dec40297bd54b5d3cedc9397a5a460fae3346`**；stage0 构建与 stage1 fixpoint hc 构建产物逐字节一致；官方 330/330 + 全语料 1057/1057 check JSON 逐字节一致（全语料 25.4s）。
- **自编译与内存限制**：本机 8GB 内存下，参考编译器构建的 stage0 `hc_h` 编译当前 `hc.hydro` 峰值≈7.0GB（`hc_boot` 7,041,360kB anon-rss）被 OOM kill；因此本机验证采用**上一代 hc 引导**：task-75 `/tmp/hc_h3`（sha `35c9fff8…`）→ b1（2,068,687 B `bc876fa1…`，52.8s）→ b2（2,063,361 B `a84e3878…`，45.3s）→ b3（同 sha，45.7s）；**b2==b3 字节一致**，b3 编译 hello 正常；b2 构建 check_dump 与 stage0 hc 构建一致。`hc.hydro` 顶部增加内部引导标记 `//@hc-bootstrap-runtime-base-only-9f3c1a7e`（仅编译器源码自身触发 base-only runtime；所有用户程序仍得到完整 base+extension runtime）；标准参考 stage0 自编译链预计在更大内存 CI runner 验证。预编译二进制仍为 C++ 参考编译器。
- **限制**：Box 常量、泛型 fn/struct/enum/impl、traits、Map/Set、FFI/线程、`read_line` 之外的 stdin/JSON 等仍缺；捕获/接收者推断基于 AST peek；保守 GC 256MiB 固定堆/单线程/raw_alloc 不作为根；指针布局/无 repr 等既有差异。
- **发布（2026-12-27）**：tag `v1.4.7`（commit `6e5a6c6`）触发 npm-publish run [52040585631](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52040585631) 成功；npm `@xiaxia212/hydrogen@1.4.7`（`latest=1.4.7`、SLSA provenance、gitHead `6e5a6c6e…`；传播延迟后安装验证通过）、GitHub Release `v1.4.7` 附 `xiaxia212-hydrogen-1.4.7.tgz`；selfhost-checks run [52040579807](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52040579807) success（3m23s）：**CI runner 成功完成标准参考 stage0 链（含 stage0+stage1 前端门禁）**，确认本机 8GB OOM 为宿主内存限制；本地 `/tmp/hbuild147/hydrogen` 回归 618/618、tooling 46/46。

## 1.4.6 M2 语言扩展：闭包/函数类型与函数值、高阶调用与组合子（2026-12-27）

### Added / Changed

- **函数类型与函数值**：`fn(T,...) -> R` 与裸 `(T,...) -> R`（别名/参数/返回/字段/枚举/数组/Option/Result/指针）；函数值 8 字节 GC 块 `[code_addr, captures...]`；顶层非泛型函数名作值（8 字节代码指针块）；间接调用隐藏 `x8` 环境指针，保留 x0..x7 + >8 栈参数 ABI；`a64.hydro` 新增 code address/placeholder patch 与 `blr`；函数值浅共享（同参考 `needsClone(Function)=false`）；unsafe/静态方法/内建函数作值拒绝；非函数调用/arity/类型错误诊断。
- **闭包**：`|x: T| expr`、`|| expr`、块体、零/多参、显式/期望类型推断、返回类型推断（首具体返回/尾，Unit 回退）、嵌套/返回闭包、方法内 `self` 捕获、unsafe 上下文继承、体含循环/break/continue/match/`?`；捕获按值快照（复合值创建时深克隆；String/裸指针/函数值浅拷贝）；捕获只读（写/`push`/`addr_of` 拒绝）、闭包副本/返回独立、返回复合捕获结果深克隆；捕获环境由 GC 保守扫描；调用方式覆盖变量/参数/字段 `v.field(args)`/数组元素/返回值/立即应用/Option/Result/枚举载荷。
- **组合子**：`Option.map`/`and_then`、`Result.map`/`map_err`、`Array.map`/`filter`/`reduce`/`any`/`all`/`find`（回调可为闭包/顶层函数值/字段函数/数组元素；无注解 lambda 参数由期望类型推断；回调只求值一次、空数组仍求值回调、any/all/find 短路、复合元素深拷贝、reduce 返回克隆初值；`unwrap_or` 既有）。
- **测试**：新增 5 正夹具（closures、fn_values、closure_methods、closures_gc 60k GC 循环、combinators）+ 16 负夹具（捕获可变/push/addr_of/self、lambda 缺类型/重复参数/arity/body 类型、函数值 arity/类型、调用非函数、回调类型/返回、unsafe/static 函数值、递归闭包）；`run_hc_checks.py` **626/626**（569 + 5×5 + 16×2）；fmt 164 文件；M1 全语料 **1014/1014**（lexer 21/21、parser 4/4、AST 4/4、check 330+1014）；`run_tests.py` 618/618；`tooling` 46/46。
- **自编译链**：`hc_y1==hc_y2==hc_y3`（**1,982,495 B、mode 755、sha256 `35c9fff8b26a54d994e9d37a0e3e30ed2bdcd0bc84a6fbcb1d51195d8ca40c4c`**；stage1 4.99s、stage2 42.80s、stage3 42.68s、RSS≈304MB）；`check_dump` 仍同 sha `a375fb1a…`（1,955,295 B）；官方 330/330 + 全语料 1014/1014 check JSON 一致（hc 构建前端 19.4s）；CI 新增 `tests/selfhost/run_hc_frontend_checks.py --with-stage1` 门禁（stage0/stage1 前端产物逐字节一致 + 双重 330/1014 差分），在 e916dc4 已通过。
- **限制**：未实现 Option/Result.expect、Option.unwrap_or_else/filter/or、Result.and_then、Array.for_each/fold/is_empty/insert/remove/clear/reverse/first/last/iter-next；泛型 fn/struct/enum/impl、traits、Map/Set/Box、FFI/线程、聚合打印、`format`/`assert`/`read_line` 等仍缺；无注解闭包 `?` 需显式/期望 Option/Result 返回；函数值打印/相等与递归闭包参考同样拒绝；捕获分析为语法扫描可能过度捕获同名遮蔽绑定（不影响语义）；`Array<Unit>` 显式注解拒绝；保守 GC 256MiB 固定堆/单线程；接收者/回调返回推断基于 AST peek；预编译二进制仍为 C++ 参考编译器。
- 发布（2026-12-27）：tag `v1.4.6`（commit `9659749`）触发 Actions run [52032035670](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52032035670) 成功；npm `@xiaxia212/hydrogen@1.4.6`（`latest=1.4.6`，SLSA provenance，gitHead `96597496…`；传播延迟后重查/安装通过）、GitHub Release `v1.4.6` 附 `xiaxia212-hydrogen-1.4.6.tgz`；selfhost-checks run [52032029959](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52032029959) success（含新 hc 前端差分门禁）；本地 `/tmp/hbuild146/hydrogen` 回归 618/618、tooling 46/46。

## 1.4.5 M2 语言扩展：impl 固有方法/self/关联函数与 type alias（2026-12-27）

### Added / Changed

- **`impl` 固有方法与静态关联函数**：`selfhost/src/hc.hydro` 增至 **10,965 行**；收集 `PROG_IMPLS` 方法（函数表共享，按拥有类型解析，`fn_names` 保持用户可见名）；支持 `impl Type { fn m(self, ...) ...; fn new(...) ... }`（用户 struct/enum 及非泛型别名目标）；首参 `self` 隐式参数 0、类型为目标类型、必须首位、不可 `var self`/`self: T`；`self` 深拷贝只读（字段/元素/`push` 变异拒绝），可字段访问、`match self`、`self.method(...)`、返回 `self`；静态 `Type::new(...)` 与实例 `x.m(...)` 分开校验（静态经值/实例经 `Type::` 拒绝）；unsafe 方法上下文检查；重复方法/静态与枚举变体冲突/未知目标/原始或内建类型 impl/trait/泛型 impl/泛型方法/`Self` 明确拒绝；接收者表达式（局部/字段/索引/字面量/结构体字面量/构造器/调用/方法链/if/match/块/`?`/cast/数组字面量/指针解引用）AST 静态类型推断；>8 总参数（含 self）走现有栈 ABI；无需新运行时/GC 改动（`impl_gc` 验证方法内 GC 与栈参数聚合值）。
- **非泛型 `type` 别名**：支持 Int/Bool/Float/String/Unit/Array/Option/Result/指针/struct/enum/别名链与函数签名；别名表 pass 1b 注册、前向引用/递归环检测（`recursive type alias involving 'X'`）、重名/保留字/未知目标/非 struct/enum 静态目标诊断；可用于局部/参数/返回/字段/枚举载荷/const 注解/泛型实参/结构体字面量/枚举与 Option/Result 限定模式/`Type::static`/`impl Alias` 目标；import 可见。
- **测试**：新增正夹具 `impl_methods`、`impl_gc`、`type_alias`、`impl_imports`（+ `_impl_lib` helper）与 10 个负夹具（`tests/selfhost/hc/negative/`，`.needle` 诊断匹配；`run_hc_checks.py` 新增负夹具段：569 = 529 + 4×5 + 10×2）；`fmt --check selfhost/src tests/selfhost/hc` 143 文件；M1 全语料 **993/993**（lexer 21/21、parser 4/4、AST 4/4、check 330+993）；`tests/run_tests.py` 618/618。
- **自编译链**：`hc_x1==hc_x2==hc_x3`（**1,905,215 字节、mode 755、sha256 `b85bca5ef1a0064219ec5bbce8bf07502ef02a8abae7910bba66bdf59c25f921`**；stage1 3.43s、stage2 36.19s、stage3 36.18s、RSS≈300MB）；各阶段编译 hello/impl/alias/GC/参数夹具输出与金标一致。
- **完整前端**：`check_dump.hydro` 仍可由 stage0/stage1 hc 编译且同一 **1,955,295 B、sha256 `a375fb1a…`**；官方 330/330、全语料 993/993 check JSON 逐字节一致（hc-built 前端 18.6s）。
- **限制**：trait/泛型 impl/泛型方法/泛型 fn/struct/enum、内建类型 impl、`Self` 类型、闭包/迭代器、Map/Set/Box、FFI、线程/原子、format/assert/read_line、聚合整体打印/更多内建方法等仍缺；接收者推断依赖 AST 类型 peek（未覆盖特殊表达式会落入未支持错误）；保守 GC 256MiB 固定堆等既有差异；预编译二进制仍为 C++ 参考编译器。
- 发布（2026-12-27）：tag `v1.4.5`（commit `7ea295d`）触发 Actions run [52025413887](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52025413887) 成功；npm `@xiaxia212/hydrogen@1.4.5`（`latest=1.4.5`，SLSA provenance，gitHead `7ea295d3…`；传播延迟后重查/安装通过）、GitHub Release `v1.4.5` 附 `xiaxia212-hydrogen-1.4.5.tgz`；selfhost-checks run [52025405813](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52025405813) success；本地 `/tmp/hbuild145/hydrogen` 回归 618/618、tooling 46/46。

## 1.4.4 M2：>8 参数、Array.sort 与完整 H 前端可由 hc 编译（2026-12-27）

### Added / Changed

- **>8 参数 ABI**：`hc` 私有 ABI 支持任意参数数量（0..7 走 x0..x7 快路径不变；第 8 个起调用方左到右求值入帧临时槽、逆序压 16 字节对齐栈槽，调用间不分配/GC；被调方从 `[x29+16+16*(i-8)]` 读入并先载入全部参数再克隆，值语义/GC 根安全）；移除 `HC_MAX_PARAMS`；9/10/11/12/16 参数、递归/互递归/嵌套/表达式内调用、混合 Int/Bool/Float/String/struct/enum/Array/Option/Result/pointer 参数均有测试。
- **Array.sort()**：参考一致——原地升序、返回 Unit、要求可变 receiver；仅 Int/Float/String（Bool 与参考 sema 一致拒绝并报 `sort() requires Int, Float, or String elements, found Bool`）；Int 有符号升序、Float 参考比较器（-0.0/NaN 可见行为一致）、String 无符号字节字典序；三种编译期特化堆排助手（不分配/不 GC）；越界/只读 receiver/参数个数错误诊断与参考一致。
- **完整 H 前端可由 hc 编译（里程碑）**：`hc` 编译 `selfhost/src/check_dump.hydro`（types 1004 + sema 11571 + check_dump 370 + parser/ast/lexer/token/diag，共约 1.6 万行）成功；`/tmp/hc_h`（stage0 构建 hc）产物与 `/tmp/hc_h1`（stage1 自举编译器）产物**逐字节一致**：**1,955,295 B、sha256 `a375fb1a0f0252d5cfc4adadb06eab8c51e8ea56055068b972def42ad1fe436f`**；stage1 编译 34.24s、302MB RSS、81 次 GC、最大活集≈56.6MiB。两者运行 check JSON 与 C++ 参考：**官方 330/330 夹具、全语料 978/978 文件逐字节一致（0 failed，18.7s）**。
- **自编译链更新**：`selfhost/src/{hc.hydro 9698, a64.hydro 606, hc_rt.hydro 1923, hc_runtime_src.hydro 12 行/34.3KB}`；`hc_w1==hc_w2==hc_w3`（1,861,439 B、mode 755、sha256 `4bb169a023dc3d49084f3c104af2ffdcbdab58ac76459644624a0d0567fb90fa`；stage1 2.9s、stage2/3 各≈31.7s、RSS≈298MB）；各阶段编译 hello/GC/参数/排序夹具输出与金标一致；阶段1 编译 `parse_dump.hydro` 正常。
- **测试**：新增 `many_params`、`many_params_gc`、`array_sort` 3 个夹具（总计 98 根夹具 + 9 helper + 2 examples）；`run_hc_checks.py` **529/529**；`fmt --check selfhost/src tests/selfhost/hc` 128 文件；M1 全语料 **978/978**（lexer 21/21、parser 4/4、AST 4/4、check 330+978）；`tests/run_tests.py` 618/618；`tooling` 46/46。
- **限制**：保守 GC 256MiB 固定堆/单线程/raw_alloc 不作为根；`hc` 仍缺 impl 方法/`self`、泛型/trait、闭包/迭代器、Map/Set、type alias、FFI、线程/原子、`format`/`assert`/`read_line`、sin/cos 等、聚合整体打印/排序/更多方法；指针布局/无 repr 等既有差异；预编译二进制仍为 C++ 参考编译器。
- 发布（2026-12-27）：tag `v1.4.4`（commit `7fc68fd`）触发 Actions run [52020965990](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52020965990)，2m1x 全部成功；npm `@xiaxia212/hydrogen@1.4.4`（`latest=1.4.4`，SLSA provenance，gitHead `7fc68fde…`；注册表传播延迟后重查/安装通过）、GitHub Release `v1.4.4` 附 `xiaxia212-hydrogen-1.4.4.tgz`；selfhost-checks run [52020958525](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52020958525) success；本地 `/tmp/hbuild144/hydrogen` 回归 `run_tests.py` 618/618、tooling 46/46。

## 1.4.3 M2 自举里程碑：Float、运行时 I/O、值堆 GC 与 stage1==stage2==stage3（2026-12-27）

### Added / Changed

- **Float 与数值转换**：`hc` 支持 Float 类型/字面量/算术/比较/聚合结构相等、参考精确 `%.15g` 格式化与 `parse_float`/`parse_int`、`to_int`/`to_float`/`str`/`int`/`float`/`abs`/`min`/`max`/`sqrt`/`floor`/`ceil`/`round`/`pow`（整数与 0.5 指数）、`panic(String)`；`a64.hydro` 浮点编码。
- **运行时 I/O 与内建**：`args()`/`env()`/`read_file()`/`write_file()`（`Result<Unit,String>`，Unit payload）/`exec()`（PATH/绝对路径/argv/stderr+env 继承/捕获 stdout/退出码/信号错误文本）/`filled_array()` 泛型深拷贝；嵌入 syscall-only H 运行时辅助源（`hc_runtime_src.hydro`，12 行/34.3KB）。
- **值堆 GC 与完整自编译**：`hc_rt.hydro` 增至 1787 行——256 MiB 固定托管堆 + 16 MiB 位图/元数据 + 64 MiB 标记栈，保守标记-清扫（16B 块头、栈+寄存器根、内部指针、不移动）、大小类空闲链表/合并/切分、阈值 `max(8MiB, 2*live)`，真实活集超限才 panic OOM，`raw_alloc` 独立不扫描；`hc.hydro` 9597 行发射/集成；**stage0→stage1→stage2→stage3 自编译逐字节一致**（1,852,743 字节、mode 755、sha256 `9f98899f0762f489c47f6093e01a84c7bf5dfeaedcd28d836e5147adccfa8336`，stage2/3 各约 27.4s）；stage1 编译 hello/GC 夹具/`parse_dump.hydro` 并正确运行。
- **测试**：`run_hc_checks.py` **514/514**（95 根夹具 + 9 helper + 2 examples；新增 3 GC 夹具、5 I/O 夹具、7 Float 夹具）；`fmt --check selfhost/src tests/selfhost/hc` 125 文件；M1 全语料 **975/975**（lexer 21/21、parser 4/4、AST 4/4、check 330+975）；`tests/run_tests.py` 618/618；`tests/tools_cli/run_tooling_tests.py` 46/46。
- **限制**：保守 GC/固定 256MiB 无压缩/单线程/raw_alloc 不作为根；`hc` 仍为自举子集编译器，未覆盖 >8 参数/impl 方法/`self`/泛型/trait/闭包/Map/Set/FFI/threads/type alias/`assert`/`read_line`/`format()`/`sin..`/任意分数 `pow`/顶层 Float 常量/聚合排序整体打印等；指针布局/无 repr 等既有差异；M2 全量门禁/1.5.0、剩余语言面、x86_64/Windows、M3 语言增量待做；**预编译二进制仍为 C++ 参考编译器**（`hc` 自编译链仅 aarch64-linux 静态 ELF）。
- 发布（2026-12-27）：tag `v1.4.3`（commit `dd19a32`）触发 Actions run [52017445379](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52017445379)，2m16s 全部成功；npm `@xiaxia212/hydrogen@1.4.3`（`latest=1.4.3`，SLSA provenance，gitHead `dd19a32c…`）、GitHub Release `v1.4.3` 自动创建并附 `xiaxia212-hydrogen-1.4.3.tgz`；从 registry 安装验证 `hydrogen version`=1.4.3、`run examples/hello.hydro` 正常；自举 CI（selfhost-checks）run [52017438717](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52017438717) success；本地 `/tmp/hbuild143/hydrogen` 回归 `run_tests.py` 618/618、tooling 46/46。

### 细节记录

#### 值堆 GC 与完整自编译

### Added — hc 自举链 stage1 == stage2 == stage3

- `selfhost/src/hc_rt.hydro`（1033 → 1787 行）：256 MiB 托管值堆 + 16 MiB 位图/元数据 + 64 MiB 标记栈；16 字节块头（用户指针 chunk+16，String 数据 chunk+24、length 仍在 `[ptr-8]`）；保守标记-清扫（栈 `[SP, initial SP)` + 寄存器现场；块起始/标记位图；内部指针定位；不移动）；大小类空闲链表（<=4KiB 精确 16B 类、4KiB 桶到 16MiB、>16MiB 首适配）+ 相邻空闲合并 + 大块切分/复用清零；阈值 8MiB→`max(8MiB, 2*live)`；真实 live 溢出才 OOM panic 101；`raw_alloc` 区域独立 mmap 不扫描/不移动/不回收。
- `selfhost/src/a64.hydro`（587 → 601 行）：新增 `lsr_imm`/`lsl_imm`/`clz` 编码。
- `selfhost/src/hc.hydro`（8939 → 9597 行）：`_start` 初始化 GC 堆/位图/标记栈/寄存器约定；发射 GC 辅助、allocator；内存模型/调用约定文档；内部 syscall/raw 地址/字符串转换/结果盒等内建；`args`/`env`/`read_file`/`write_file`（Result<Unit,String>）/`exec`/`filled_array` 内建；Unit 作为 Option/Result payload、Unit 格式化/相等；`filled_array` 负数 panic；`.args`/`.env` 夹具 sidecar。
- `selfhost/src/hc_runtime_src.hydro`（12 行/34.3KB）：嵌入 syscall-only H 运行时源（精确 Float 格式化/解析、args/env/read_file/write_file/exec 包装）。
- 新增 3 个 GC 夹具：gc_stress_alloc（>256MiB 短命分配+小存活集）、gc_roots（嵌套聚合/内部指针跨栈帧）、gc_raw_alloc（raw_alloc 跨 GC 存活）；总计 95 根夹具 + 9 helper + 2 examples。
- 验证（2026-12-27，aarch64-linux，stage0 `build/hydrogen` 1.2.0）：`run_hc_checks.py` **514 passed / 0 failed**（was 474）；`fmt --check selfhost/src tests/selfhost/hc` 125 文件；M1 全语料 **975/975**（lexer 21/21、parser 4/4、AST 4/4、check 330+975）；`tests/run_tests.py` 618/618；GC-only live-set OOM 探针干净退出 101。
- **自编译链（独立复现）**：`/tmp/hc_h` → `hc_v1`（2.80s）→ `hc_v2`（27.50s）→ `hc_v3`（27.39s）；三者 **1,852,743 字节、mode 755、sha256 `9f98899f0762f489c47f6093e01a84c7bf5dfeaedcd28d836e5147adccfa8336`，逐字节一致**；`hc_v3` 编译 examples/hello.hydro 和 GC 夹具输出与参考/金标一致；`hc_v1` 编译 parse_dump.hydro 后其产物解析 hello.hydro 输出 OK。阶段2/3 最大 RSS≈297MiB；插桩见 138 次 GC、最大 live≈50.4MB。
- 限制/注意：保守扫描可能误保留；256MiB 固定堆无压缩/扩容，碎片可能提前耗尽；单线程/8字节栈槽/hc ABI 假设；`raw_alloc` 区域不作为根且其中仅存 H 值不保活；`read_line`/`assert`/`format()`/`sin/cos/tan/log/exp`/任意分数 `pow`/顶层 Float 常量/PI/Float 字面量模式/十六进制 parse_float >13 位/聚合排序整体打印/impl/泛型/trait/闭包/Map/Set/type alias/>8 参数/完整 sema 诊断等未实现；指针布局/无 repr、import 循环拒绝等既有差异；`hc` 仍是自举子集编译器，M2 全量门禁/1.5.0 待做。

#### Float、数值转换与聚合相等

### Added — Float 与参考一致格式化/解析

- `selfhost/src/hc.hydro`（8072 → 8939 行）：Float 类型/字面量（编译期精确 IEEE 位）、8 字节槽、`+ - * / %`、一元 `-`、IEEE 比较/复合赋值、Float 局部/参数/返回/字段/枚举/Option/Result/数组/指针；`to_int`（截断/参考 panic 文本）、`to_float`、`str(Float)`/`{}` 格式化、`int`/`float`/`abs`/`min`/`max`/`sqrt`/`floor`/`ceil`/`round`/`pow`（整数与 0.5 指数）、`String.parse_int`/`parse_float`；`panic(String)`；新增聚合（数组/struct/enum/Option/Result）`==`/`!=` 结构相等；内部 builtins `__hc_panic_str`/`__hc_f64_bits`/`__hc_f64_from_bits`；嵌入运行时辅助源。
- `selfhost/src/a64.hydro`（500 → 587 行）：浮点 AArch64 编码（fmov/fadd/fsub/fmul/fdiv/fneg/fcmp/scvtf/fcvtzs/fsqrt/frint* 等）。
- `selfhost/src/hc_rt.hydro`（927 → 1033 行）：`hc_rt_fmod`（精确 IEEE 余数）、`hc_rt_panic_dyn`。
- 新增 `selfhost/src/hc_runtime_src.hydro`（12 行/24.6 KB）：嵌入每个目标程序的 H 运行时源（`%.15g` 格式化、精确十进制 parse_float/parse_int、十六进制浮点、panic 消息、pow10）。
- 验证（2026-12-27，aarch64-linux，stage0 `build/hydrogen` 1.2.0）：新增 7 夹具（float_basic/float_aggregates/float_parse + float_toint_nonfinite/range、float_int_invalid、float_string_invalid panic）；`run_hc_checks.py` **474/474**；`fmt --check selfhost/src tests/selfhost/hc` 117 文件；M1 全语料 **967/967**（lexer 21/21、parser 4/4、AST 4/4、check 330+967）；`run_tests.py` 618/618；324 随机位型 + 120 随机字面量格式化、80 随机 17 位解析、长十进制、hex/特殊值/转换/NaN/数学/聚合相等探针与参考一致。
- 自编译探针：`token.hydro`、`lexer.hydro`、`parser.hydro`、`ast.hydro` 均可由 hc 编译；lexer/parser 运行输出与参考一致；`hc.hydro` 自输入仅剩 `env`/`read_file`/`args`/`write_file`/`exec` + `filled_array` 阻塞（桩替换后可编译）；`sema.hydro` 首缺 >8 参数。
- 限制：bump 堆无 GC；`pow` 仅整数/0.5 指数；无 sin/cos/tan/log/exp、顶层 Float 常量/PI、`format`/`assert`、运行时 I/O 内建、`filled_array`；Float 字面量模式被解析器拒绝；聚合排序/整体打印；hex parse_float >13 位有效数字截断；指针布局/无 repr 等既有差异。


## 1.4.2 M2 后端扩展：const/import/通用数组/内建方法/unsafe 裸指针（2026-12-27）

### Added — H 编译器 `hc` 自编译关键路径

- 自 1.4.1 以来累计扩展：top-level `const` 与多文件 `import`；通用/嵌套 `Array<T>`（聚合元素、深拷贝、pop/slice/contains/join）；String 内建方法（slice/contains/starts_with/ends_with/split/replace/repeat/to_lower/索引）；`unsafe`/裸指针（`*mut T`/`*const T`、casts、`addr_of`/`addr_of_mut`、deref 读写、指针字段/数组/Option/Result、`add`/`byte_add`、`read`/`write`、`raw_alloc`/`raw_free`）。
- `selfhost/src/hc.hydro` 8072 行、`hc_rt.hydro` 927 行、`a64.hydro` 500 行；85 根夹具 + 9 helper + 2 examples；`run_hc_checks.py` **439/439**（从 339 增长）；`ast.hydro` 已可由 hc 编译并用 64 MiB `raw_alloc` arena 运行（输出与参考一致）；`systems_raw_ptr_basic`/`systems_raw_alloc` 参考夹具原样通过。
- 验证：`fmt --check selfhost/src tests/selfhost/hc` 109 文件通过；M1 全语料 **959/959**（lexer 21/21、parser 4/4、AST 4/4、check 330+959）；`tests/run_tests.py` 618/618、`tests/tools_cli/run_tooling_tests.py` 46/46；Actions 自举 CI 通过。
- 版本标识 `1.4.1` → `1.4.2`：`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json` 同步；预编译二进制仍为 C++ 参考编译器（行为不变），本版本标记 M2 后端扩展里程碑。
- 限制：64 MiB 值堆无 GC/不释放；指针布局为 hc 8 字节槽（非参考 repr(C)/packed 布局，无 size_of/align_of/offset_of/repr）；无 Float、运行时 I/O 内建、聚合整体打印/相等、impl 方法/泛型/trait/闭包/Map/Set/原子/线程/FFI；类型检查仍为 hc 自带子集检查器。
- 发布（2026-12-27）：tag `v1.4.2`（commit `b7ed3cf`）触发 Actions run 52002805694，2m16s 全部成功；`@xiaxia212/hydrogen@1.4.2` 已发布（`latest=1.4.2`，provenance，`gitHead=b7ed3cfb…`），GitHub Release `v1.4.2` 自动创建并附 `xiaxia212-hydrogen-1.4.2.tgz`；registry 传播完成后安装验证 `hydrogen version`=1.4.2、`hello` 正常。

## 2.0 M2 扩展：unsafe 与裸指针（2026-12-27，纳入 1.4.2）

### Added — `*mut T` / `*const T`、unsafe 与 raw 内存

- `selfhost/src/hc.hydro`（7061 → 8072 行）：指针类型（Int/Bool/String/数组/struct/enum/Option/Result/嵌套指针）；8 字节浅拷贝指针值，可存局部/参数/返回/字段/数组/Option/Result/枚举 payload/match 绑定；`==`/`!=`、null、`.is_null()`；`unsafe fn`/`unsafe {}` 语句与表达式（嵌套/链），解引用/写/指针算术/`raw_alloc`/`raw_free`/调用 unsafe fn 的上下文检查（`addr_of*` 与参考一致不需 unsafe；`addr_of_mut((*p).field)` 经解引用需 unsafe）；`addr_of`/`addr_of_mut` 局部标量/struct/数组/Option/Result/指针/字段/嵌套字段/数组元素/解引用 place（越界 panic、不可变/`*const` 错误）；`*p` 读、`*p = v`/复合/`(*p).field = v`/整体写入；指针方法 `is_null`/`add`/`sub`/`offset`/`byte_add`/`byte_sub`/`read`/`write`（含 volatile 别名）；`*mut Bool` 原始字节视图与 `Bool.to_int()`；casts 指针<->指针/指针<->Int/`raw_alloc` `*mut Bool`；`raw_alloc`/`raw_free` 内建（16 字节对齐零初始化，失败/<=0 null；`*mut Bool` 参数；页取整 munmap）。
- `selfhost/src/hc_rt.hydro`（848 → 927 行）：`hc_rt_raw_alloc`（直接 mmap）、`hc_rt_raw_free`（munmap 页取整）、`hc_rt_arr_addr`（边界检查数组元素地址）。
- 新增 5 夹具（raw_ptr_basic/raw_alloc_ptr/ptr_fields_arrays/ptr_addr_of_places/ptr_addr_oob_panic）；共 85 根夹具 + 9 helper + 2 examples。
- 验证（2026-12-27，aarch64-linux，stage0 `build/hydrogen` 1.2.0）：`run_hc_checks.py` **439 passed / 0 failed**（was 414）；`fmt --check` 109 文件；M1 全语料 **959/959**；`tests/run_tests.py` 618/618；参考 `systems_raw_ptr_basic`/`systems_raw_alloc` 原样通过；临时 `ast.hydro` 64 MiB raw_alloc arena 运行输出 `7 42 0` 与参考一致。
- 限制/差异：指针 `add` 步长 Bool=1 字节、其余 8 字节（hc 布局，非参考 repr(C)/packed）；`*p = aggregate` 克隆新块不重定向旧指针；聚合解引用读不立即克隆（赋值/传参/返回/构造边界克隆）；无 Float/非指针 casts/指针索引排序打印/指针模式/const 指针/临时取址/Unit/Never 指针；无顶层 `read`/`write` 内建（仅指针方法）；无 Atom/同步/FFI/线程/impl/泛型/trait/闭包/Map/Set/Float/type alias。
- 自编译探针：`ast.hydro` 已可编译运行；`token.hydro` 仅剩 Float；`lexer.hydro` 需 Float/`int(c)`/`String.parse_float()`；`parser/sema/hc` 首缺 Float，之后 hc 驱动需 `env`/`read_file`/`args()`/`write_file`/`exec` 与 GC/值堆管理。
- 纳入 1.4.2 发布。

## 2.0 M2 扩展：通用数组与内建方法（2026-12-27，纳入 1.4.2）

### Added — 聚合/嵌套 Array 与 Array/String 方法

- `selfhost/src/hc.hydro`（5856 → 7061 行）：interned 泛型数组类型（元素可为 Int/Bool/String/struct/enum/Option/Result/嵌套 Array；递归数组值类型拒绝）；任意深度带标注空数组/字面量推断/期望类型传播；索引读写/复合嵌套链、push、pop -> Option<T>、for-in 值迭代、slice 深拷贝；深度值语义递归克隆（构造/初始化/赋值/传参/返回/模式绑定/unwrap/`?`/push/pop/slice/索引写）；`contains` 结构相等（聚合/嵌套递归）；`join` 对 Array<String>；String 方法 `.slice`（参考钳制）/`.contains`/`.starts_with`/`.ends_with`/`.split`（逐字节/尾随空段/NUL）/`.replace`/`.repeat`（负数 panic）/`.to_lower`（ASCII）与 `s[i]` 单字节索引（越界 panic）。
- `selfhost/src/hc_rt.hydro`（581 → 848 行）：`arr_pop`、`str_find_from`/`str_slice`/`str_index`/`str_to_lower`/`str_repeat`。
- `tests/selfhost/hc/`：新增 8 夹具（array_aggregates/array_nested/array_deep_copy/array_methods/string_methods/array_oob_panic/string_index_panic/string_repeat_panic）+ 金标；共 80 根夹具 + 9 helper + 2 examples。
- 验证（2026-12-27，aarch64-linux，stage0 `build/hydrogen` 1.2.0）：`run_hc_checks.py` → **414 passed / 0 failed**（was 374）；`fmt --check selfhost/src tests/selfhost/hc` 104 文件通过；`tests/run_tests.py` 618/618；新增夹具后 M1 全语料 **954/954**（lexer 21/21、parser 4/4、AST 4/4、check 330+954）。
- 自编译探针：`token.hydro` 仅剩 Float 缺口（临时替换后 `token` 可编译运行）；`lexer.hydro` 缺 Float/`int(c)`/`String.parse_float()`；`ast.hydro` 缺 unsafe/裸指针/raw_alloc。
- 限制：bump 堆无 GC；无聚合整体 `==`/排序/打印；无 Array 其余方法（is_empty/insert/remove/clear/reverse/sort/first/last/map/filter/reduce/any/all/find）与 String trim/to_upper/parse_int/parse_float/chars；无 String for-in；无 Float/unsafe/raw/FFI/impl/泛型/trait/闭包/Map/Set；未穷尽 match 运行期陷阱。
- 纳入 1.4.2 发布。

## 2.0 M2 扩展：const 与 import 多文件（2026-12-27，纳入 1.4.2）

### Added — top-level `const` 与多文件 `import`

- `selfhost/src/hc.hydro`（5005 → 5856 行）：`const NAME = expr` / `const NAME: Type = expr`（Int/Bool/String；十进制/hex/bin/oct/下划线、Bool、字符串转义含 NUL/UTF-8/空/大字符串）；编译期求值一元/二元算术、位运算、比较、短路逻辑、字符串拼接/字节序比较、64 位回绕/负数除模、前后与跨文件 const 引用（循环检测 H0800 风格）；常量内联、不可变、与函数/内建冲突检测、局部遮蔽；用于表达式/数组/结构体/枚举/match/条件/格式化参数。明确拒绝函数调用/块/if/match/casts/聚合/Float 常量（eager 求值差异）。
- 多文件 `import`：字符串与标识符形式、自动 `.hydro`、相对导入文件目录及 cwd 回退、递归/传递加载、规范化路径去重（重复/菱形/./../无后缀）、缺失/空/解析错误定位到导入文件、循环/自导入拒绝（hc 主动拒绝，参考容忍）、扁平命名空间合并（函数/结构体/枚举/const 跨文件互相可见、声明顺序无关）、跨文件重名检测与 file/line 映射、根 `main` 编译。
- `tests/selfhost/run_hc_checks.py`（264 → 270 行）：跳过顶层 `_*.hydro` import helper 自动发现；新增 7 个根夹具（const_basic/const_control/import_basic/import_transitive/import_dedup/import_flat/import_ident）+ 9 个 helper（`import_lib/` 含 `deep/leaf.hydro`、`_ident_lib.hydro`）；共 72 根夹具 + 9 helper + 2 examples，均通过 reference/hc 差分。
- 验证（2026-12-27，aarch64-linux，stage0 `build/hydrogen` 1.2.0）：`python3 tests/selfhost/run_hc_checks.py` → **374 passed / 0 failed**（was 339）；`fmt --check selfhost/src tests/selfhost/hc` 96 文件；M1 全语料 **946/946**（lexer 21/21、parser 4/4、AST 4/4、check 330+946）；`tests/run_tests.py` 618/618。
- 自编译缺口探针：`token.hydro` 首先缺 Float 字段支持，其次缺 `Array<Token>` 非标量数组；修补临时副本后可编译运行 `tok_kind_name`。剩余自编译缺口：raw/unsafe/raw_alloc、聚合/嵌套数组与 String/Array 其余方法、Float、GC、type alias/impl 方法/泛型/trait/闭包等。
- 限制：import 循环拒绝（参考容忍）；所有文件解析两遍（先扫 import 再合并）；const 仅上述表达式且 eager 求值；bump 堆无 GC；未单独发布 npm/GitHub 版本，随下一里程碑发布。

## 1.4.1 M2 后端扩展（2026-12-27）

### Added — H 编译器 `hc` 扩展后端覆盖面

- 自 1.4.0 以来的 M2 `hc` 后端扩展：String 值（64 MiB mmap bump 堆、拼接/比较/`str`/`len`/`.len()`/动态打印）、`for` Int 范围、`Array<Int|Bool|String>`（字面量/带标注空数组/索引读写复合/len/push/for-in/值语义深拷贝/越界 panic）、`match`/`if let`/`while let`（字面量/绑定/变体/嵌套/or/Int 范围/守卫）、内置 `Option`/`Result`（堆盒/值语义/方法）与 `?`、用户 `struct`/`enum`（字段/构造器/字段读写复合/值语义递归深拷贝/结构/枚举模式/前向引用/递归值类型拒绝）。
- 交付：`selfhost/src/hc.hydro` 5005 行、`hc_rt.hydro` 581 行、`a64.hydro` 500 行；`tests/selfhost/hc/` 65 夹具 + 2 真实 examples 金标；`run_hc_checks.py` **339/339**（从 154 增长）；真实 `examples/fib.hydro`、`examples/fizzbuzz.hydro` 输出/退出与 C++ 参考逐字节一致。
- 验证：`fmt --check selfhost/src tests/selfhost/hc` 80 文件通过；M1 全语料 **930/930**（lexer 21/21、parser 4/4、AST 4/4、check 330+930）；`tests/run_tests.py` 618/618、`tests/tools_cli/run_tooling_tests.py` 46/46；GitHub Actions 自举检查（M1 全差分 + M2 hc 339 项）通过。
- 版本标识 `1.4.0` → `1.4.1`：`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json` 同步；预编译二进制仍为 C++ 参考编译器（行为不变），本版本标记 M2 H 后端扩展里程碑。
- 限制：bump 堆无 GC/释放；数组仅标量元素；无用户 impl 方法/`self`/静态关联函数、无泛型/trait/闭包、无 Map/Set/Float/const/type alias/import/多文件/unsafe/FFI、无编译期穷尽性/不可达诊断、无聚合整体打印/相等；enum 结构体变体语法受参考解析器限制。
- **用户 struct/enum 细节（提交待发布）**：`hc.hydro` 3673 → 5005 行；用户类型元数据表、两遍注册与前向引用、递归值类型拒绝（H0502 子集）；`struct` 字面量（任意字段顺序/全字段必需/未知/重复/缺失诊断）、字段读/写/复合与嵌套链、数组字段索引/push；`enum` 单元/元组变体构造（标签 0 起、0/1/多字段 payload 布局；参考解析器不支持 `Variant { ... }` 结构体变体语法）；递归克隆覆盖 struct/enum 字段与 payload；match/if let/while let 支持 struct/enum 模式（简写/重命名/`..` 剩余/嵌套/or/守卫）。新增 8 个夹具：struct_basic、struct_value_semantics、enum_basic、match_struct_patterns、match_enum_patterns、struct_enum_aggregates、struct_enum_forward_refs、struct_unwrap_panic；总计 65 夹具 + 2 examples，`run_hc_checks.py` **339/339**；M1 全语料 **930/930**。
- 限制：无 impl 方法/`self`/静态关联函数（明确报错）；enum 结构体变体不支持；数组仅标量元素（无聚合数组/数组模式/结构体 for-in）；无 struct/enum 整体打印/格式化/相等/排序；无泛型/trait/闭包/Map/Set/Float/const/type alias/import/unsafe/FFI；bump 堆无 GC/释放；未穷尽 match 运行期陷阱；类型检查仍为 hc 子集检查器。
- 发布（2026-12-27）：tag `v1.4.1`（commit `b58b5cb`）触发 Actions run 51991031507，1m45s 全部成功；`@xiaxia212/hydrogen@1.4.1` 已发布（`latest=1.4.1`，provenance，`gitHead=b58b5cb1…`），GitHub Release `v1.4.1` 自动创建并附 `xiaxia212-hydrogen-1.4.1.tgz`；registry 安装验证 `hydrogen version`=1.4.1、`hello` 正常。

## 2.0 M2 扩展：match、Option/Result 与 `?`（2026-12-27，纳入 1.4.1）

### Added — 模式匹配与错误处理

- `selfhost/src/hc.hydro`（2418 → 3673 行）：interned 类型表与递归类型解析（`Option<T>`/`Result<T,E>`）；期望类型传播（标注/赋值/参数/返回/函数尾/if/match/块/构造器 payload）；`match` 表达式与语句（Int/Bool/String 字面量、`_`、不可变绑定、`Option::Some/None`、`Result::Ok/Err`、嵌套变体、无绑定 or-pattern、Int 范围 `a..=b`/`a..b`/`..b`/`a..`/`..=b`、守卫 `if cond`；scrutinee 只求值一次）；`if let`/`while let`；`Option::Some/None`、`Result::Ok/Err` 构造；方法 `is_some/is_none/is_ok/is_err/unwrap/unwrap_err/unwrap_or`；`?` 在 Option/Result 返回函数中提前返回 None/Err（错误类型检查、payload 复制）；值语义递归克隆（数组/Option/Result 盒/模式绑定/方法结果/payload）；unwrap 失败 panic 文本与参考一致；未穷尽 match 运行期 `panic: non-exhaustive match` 101。
- `selfhost/src/hc_rt.hydro`（569 → 574 行）：Option/Result 盒 `{tag,payload}` 布局注释；无需新 helper（复用堆分配器/内联克隆）。
- `tests/selfhost/hc/`：新增 11 夹具（match_scalars/match_option_result/option_methods/result_methods/if_let_while_let/try_option/try_result/option_result_value_semantics/unwrap_none_panic/unwrap_err_panic/unwrap_err_on_ok_panic）+ 金标；共 57 夹具 + 2 examples。
- 验证（2026-12-27，aarch64-linux，stage0 `build/hydrogen` 1.2.0）：`python3 tests/selfhost/run_hc_checks.py` → **299 passed / 0 failed**（was 244）；`fmt --check selfhost/src tests/selfhost/hc` 72 文件通过；`tests/run_tests.py` 618/618；新增夹具后 M1 全语料 **922/922**（lexer 21/21、parser 4/4、AST 4/4、check 330+922）。
- 限制：bump 堆无 GC/释放；Option/Result payload 限于 Int/Bool/String/Array<Int|Bool|String>/嵌套 Option/Result；无整体打印/格式化/相等/排序；无 `expect`/`map`/`and_then`/`map_err`、Option 无 `unwrap_err`；无编译期穷尽性/不可达诊断；无数组/结构体/用户枚举模式、`if let` 守卫；无用户 struct/enum/方法/self/闭包/泛型/import 等。
- 纳入 1.4.1 发布。

## 2.0 M2 扩展：Array 值语义与堆数组（2026-12-27，纳入 1.4.1）

### Added — `hc` 支持 `Array<Int|Bool|String>`

- `selfhost/src/hc.hydro`（1830 → 2418 行）：Array 类型标记/辅助与 `Array<T>` 标注解析、期望类型传播（空数组标注/赋值/参数/返回/if-else/块尾；非空字面量由首元素推断）、数组字面量/索引读/索引写与复合赋值、`len(a)`/`a.len()`、`a.push(v)` 扩容、`for x in a` 值迭代（break/continue/return/嵌套/遮蔽）、值语义深拷贝（let/var 初始化、赋值、参数入栈、返回移动唯一本地/参数副本）、`let`/参数/循环变量不可变与 `for` 迭代根数组修改拒绝（H0403 子集）。
- `selfhost/src/hc_rt.hydro`（368 → 569 行）：数组运行时 `arr_new/clone/get/set/push`（{len,cap,data}+8 字节槽）、越界 panic 文本与 exit 101 和参考一致；bump 堆无 GC/释放。
- `tests/selfhost/hc/`：新增 8 个数组夹具（array_basic/array_push_growth/array_for_in/array_value_semantics/array_bounds_read/array_bounds_write/array_bounds_compound/array_expr）+ 金标；共 46 夹具 + 2 examples。
- 验证（2026-12-27，aarch64-linux，stage0 `build/hydrogen` 1.2.0）：`python3 tests/selfhost/run_hc_checks.py` → **244 passed / 0 failed**（was 204）；`fmt --check selfhost/src tests/selfhost/hc` 61 文件通过；`tests/run_tests.py` 618/618；新增夹具后 M1 全语料 **911/911**（lexer 21/21、parser 4/4、AST 4/4、check 330+911）。
- 限制：bump 堆无 GC/free（克隆/push 旧缓冲/拼接泄漏；递归传数组 O(size) 拷贝；最终 OOM panic 101）；不支持嵌套数组、`Array<Float>`、pop/slice/数组相等/整体打印格式化、String 索引/slice/split/parse、通用数组方法、String for-in；struct/enum/Option/Result/match/方法/闭包/泛型/GC/import 等仍待做。
- 纳入 1.4.1 发布。

## 2.0 M2 扩展：String 值、for 范围与堆（2026-12-27，纳入 1.4.1）

### Added — `hc` 支持真实 String / for 范围

- `selfhost/src/hc.hydro`（1830 行，+500/-114）：String 类型与操作（字面量/参数/返回/局部/标注、`+`/`+=`、比较 `== != < <= > >=`、`str(Int/Bool/String)`、`len(s)`/`s.len()`、动态格式化打印）、`for i in a..b` / `a..=b`（上下界一次求值、break/continue/return、嵌套、负数/空范围、遮蔽）；`_start` 初始化 64 MiB 匿名 `mmap` bump 堆。
- `selfhost/src/hc_rt.hydro`（368 行，+278）：`print_str`（短写循环）、`str_concat`、`str_eq`、`str_cmp`、`i64_to_str`、`bool_to_str`、64 MiB bump 堆/OOM panic。
- `selfhost/src/a64.hydro`（500 行，+31）：`a64_add_string`（8 字节长度前缀 + 字节）、`a64_ldrb_off`。
- `tests/selfhost/hc/`：新增 8 个 String/for 夹具（string_basic/string_format/string_concat_loop/string_recursion/string_utf8_escapes/for_range/for_return/for_shadow_bounds）+ `examples/fib.hydro`、`examples/fizzbuzz.hydro` 金标；`run_hc_checks.py` 改为 38 夹具 + 2 真实 examples。
- 验证（2026-12-27，aarch64-linux，stage0 `build/hydrogen` 1.2.0）：`python3 tests/selfhost/run_hc_checks.py` → **204 passed / 0 failed**（was 154）；`hc_h examples/fib.hydro` 与 `hc_h examples/fizzbuzz.hydro` 的 stdout/exit 与 C++ 参考逐字节一致；`fmt --check selfhost/src tests/selfhost/hc` 通过；新增夹具后 M1 全语料套件 **903/903**（lexer 21/21、parser 4/4、AST 4/4、check 330+903）；`tests/run_tests.py` 618/618。
- 限制：堆分配不回收（无 GC）；不支持 String 索引/slice/split/chars/parse_int/动态格式串/`format()`、数组/Map/Set、struct/enum/trait/impl/const/type alias/泛型/方法/闭包/match/Float/import/unsafe、非 Int 范围 for、`panic`/`assert` 等；类型检查仍为 hc 自带子集检查器；为可执行位 best-effort `exec("chmod", ...)`。
- 纳入 1.4.1 发布。

## 1.4.0 M2 早期垂直切片（2026-12-27）

### Added — 版本标识升级与 H 编译器 `hc` 编译/运行真实 H 子集

- 版本号 `1.3.0` → `1.4.0`：`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json` 同步；预编译二进制仍为 C++ 参考编译器（行为与 1.3.0 一致），本版本标记 M2 H 原生后端早期垂直切片里程碑。

- 新增 `selfhost/src/a64.hydro`（469 行：AArch64 指令编码、分支 fixup、数据池、ELF64 构建）、`selfhost/src/hc_rt.hydro`（96 行：内嵌 `print_int`/`print_bool`/panic 桩）、`selfhost/src/hc.hydro`（1508 行：驱动、子集类型检查、栈机式代码生成）。
- `hc` 直接消费 M1 H lexer/parser AST，输出静态 aarch64-linux ELF64（仅 `write`/`exit_group`，无 libc/外部汇编/链接器），不调用 C++ 参考或 `hsc`。
- 支持：Int/Bool 参数与返回、`let`/`var`/作用域/遮蔽、复合赋值、算术/比较/逻辑短路/位运算/一元运算、`if/else if/else`、`while`/`loop`/`break`/`continue`/`return`、块表达式、直接调用/递归/互递归、8 参数调用、`exit(n)`、`main()->Int` 退出码/Unit 退出 0、`print/eprint/println/eprintln`（Int/Bool/字符串字面量/`{}` 格式化）、除零/模零/移位越界 panic（stderr 文本 + 退出 101）。
- 新增 `tests/selfhost/run_hc_checks.py`（245 行）+ `tests/selfhost/hc/` 30 个夹具（参考构建/运行、hc 编译、严格 ELF 头/PT_LOAD/入口校验、运行输出/退出码与参考对照、`build` 拼写）。
- 验证（2026-12-27，aarch64-linux，stage0 `build/hydrogen` 1.2.0）：`python3 tests/selfhost/run_hc_checks.py` → **154 passed / 0 failed**；`hc_h tests/selfhost/hc/fib.hydro` 生成 930 字节静态 AArch64 ELF，输出 `fib(20) = 6765`/退出 165 与参考一致；新增夹具后 M1 全语料校验更新为 **895/895**（lexer 21/21、parser 4/4、AST 4/4、check 330+895）。
- 限制：不支持 String 值/数组/struct/enum/trait/impl/泛型/方法/闭包/match/Float/import/unsafe/指针/`for` 等（明确报编译错误；不静默误编译）；类型检查为子集检查器，尚未接入 H `run_sema` 语义表；chmod 可执行位通过 best-effort `exec("chmod", ...)`。
- 下一步：扩展 String/Array/struct/enum/match/方法/闭包/泛型/GC 运行时；接入 H sema；自编译与 M2 gate；x86_64/Windows 与 2.0 语言增量。
- 发布（2026-12-27）：tag `v1.4.0`（commit `c91f406`）触发 GitHub Actions run 51978259399，1m41s 全部成功；`@xiaxia212/hydrogen@1.4.0` 已发布（`latest=1.4.0`，provenance，`gitHead=c91f4069…`），GitHub Release `v1.4.0` 自动创建并附 `xiaxia212-hydrogen-1.4.0.tgz`；registry 安装验证 `hydrogen version`=1.4.0、`hello` 输出正常。

## 1.3.0 M1 里程碑（2026-12-27）

### Added — H 前端对齐完成（M1）

- **H 词法/解析/AST**：`selfhost/src/{token,lexer,lexer_dump,ast,parser,parse_dump}.hydro`，词法 862/862 语料 + 20 边界、parse-only 28 合成 + 862 语料、AST 结构 dump 82 合成 + 862 语料逐字节一致。
- **H 诊断**：`selfhost/src/{diag,diag_dump}.hydro`，375 条消息 JSON 逐字节一致。
- **H 类型系统/sema/check**：`types.hydro`（1004 行）、`sema.hydro`（11554 行）、`check_dump.hydro`（370 行）；`tests/selfhost/run_check_checks.py --full-corpus` → 官方 **330/330** check 夹具 + 全语料 **862/862** `check --message-format=json`（rc/stdout/stderr）与 C++ 参考逐字节一致。
- **M1 硬化**：`run_ast_checks.py`（4/4：82+862）、`run_fuzz_checks.py`（1000/1000）、NUL 错误消息截断与 `lexer_dump` 性能修复；`run_check_checks.py` 新检查入口。
- **版本标识**：`1.2.1` → `1.3.0`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- **发布定位**：`@xiaxia212/hydrogen@1.3.0` 的预编译二进制仍是 C++ 参考编译器（保持 1.x 兼容与门禁），本版本是仓库 M1 H 前端对齐里程碑；H 版后端/运行时与自编译 gate 属于后续 1.4/1.5 版本，2.0 尚未发布。

### Verified

- `./build/hydrogen build selfhost/src/check_dump.hydro -o /tmp/check_h` 成功；`run_check_checks.py --full-corpus` → 330/330 + 862/862。
- `make BUILD_DIR=/tmp/hbuild130` 成功；`/tmp/hbuild130/hydrogen version` = `Hydrogen (H) 1.3.0`；`tests/run_tests.py` 618/618、`tests/tools_cli/run_tooling_tests.py` 46/46（`HYDROGEN_HOME` 指向仓库）。
- 发布（2026-12-27）：tag `v1.3.0`（commit `6864f12`）触发 Actions run 51973961551，1m43s 成功；`@xiaxia212/hydrogen@1.3.0` 已发布（`latest=1.3.0`，provenance，`gitHead=6864f12…`），GitHub Release `v1.3.0` 自动创建并附 tarball；registry 安装验证 `hydrogen version`=1.3.0、hello 正常运行。

## 1.2.1 验证发布（2026-12-26）

### Changed — 版本标识升级（无编译器行为变更）

- 版本号从 `1.2.0` 升级到 `1.2.1`：`src/main.cpp`（usage/`version`/doctor）、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json` 同步。
- 用途：首次通过 GitHub Actions Trusted Publishing（GitHub OIDC，无 `NPM_TOKEN`）发布 `@xiaxia212/hydrogen@1.2.1`，验证 npm 信任发布者连接；功能与 1.2.0 等价。
- 发布 workflow：`.github/workflows/npm-publish.yml`（tag `v1.2.1` 触发；构建 Linux ARM64 + Windows x64 编译器；prepack 校验版本/产物后 `npm publish --provenance --access public`）。
- **已验证（2026-12-26）**：commit `e627f21` / tag `v1.2.1` 触发 Actions run `51965593518`，全部步骤成功（2m14s，含 `Publish to npmjs.org`）；npm registry `latest = 1.2.1`，带 SLSA provenance 证明（`gitHead=e627f21…`）；从 registry 安装验证 `hydrogen version` = `Hydrogen (H) 1.2.1`、`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。本地 `/tmp/hbuild121/hydrogen` 通过 `tests/run_tests.py` 618/618 与 `tests/tools_cli/run_tooling_tests.py` 46/46。

## 2.0 进行中：M1 H 前端——词法分析器（2026-12-26；软件版本仍为 1.2.0）

### Added — H 词法分析器与差分基座

- `selfhost/src/token.hydro`：完整 H token 模型（77 个 `TokKind` 与 C++ `src/lexer.hpp` 同名同序、`Token`、`LexError`、`LexResult`）。
- `selfhost/src/lexer.hydro`：H 实现的完整词法分析器（关键字/运算符/标点、`line`/`col`、行注释与嵌套块注释、十进制/`0x`/`0b`/`0o` 整数与下划线、十进制浮点与指数、字符串转义 `\n\t\r\0\\\"\'` / `\xHH` / `\u{...}` 与 UTF-8 编码、整数/浮点范围错误、非法字符/未终止字符串/注释/转义消息）。
- `selfhost/src/lexer_dump.hydro`：H 词法测试驱动（规范字节流 token dump）。
- `tests/selfhost/token_dump.cpp`：直接链接 `src/lexer.cpp` 的 C++ oracle（开发/测试工具，不进入产品二进制）。
- `tests/selfhost/run_lexer_checks.py`：stage0 构建 H 驱动 + 编译 C++ oracle；对比语料与合成边界用例；支持 `--skip-corpus`、`--filter`、`--keep-work`。

### Verified

- `python3 tests/selfhost/run_lexer_checks.py` → **21 passed / 0 failed**：`tests/`、`examples/`、`stdlib/`、`selfhost/` 共 **853/853** 个 `.hydro` 文件 token dump 与 C++ `Lexer` 逐字节一致；**20/20** 合成边界用例一致（全部运算符；字符串转义/NUL/Unicode；整数 64 位十进制/二/八/十六进制边界与越界；浮点正常/上溢/下溢/`parse_float` 拒绝；嵌套/未终止注释；未终止字符串/转义；非法字符；空文件）。
- 浮点使用 H `String.parse_float() -> Option<Float>` 规避 `float()` 越界 panic；边界样例（`1.7976931348623158e308` 接受、`...59e308` 拒绝；`2.2250738585072014e-308` 接受、`...13e-308` 拒绝；`5e-324` 拒绝；`0e999` 接受）与 C++ `std::stod` 一致。
- `hydrogen fmt --check selfhost/src` 通过。
- **诊断分类/JSON（2026-12-26）**：新增 `selfhost/src/diag.hydro`、`diag_dump.hydro`、`tests/selfhost/diag_dump.cpp`、`run_diag_checks.py`；完整移植 `classifyDiagnostic`（32 个 H0xxx、backend 前缀、全部条件顺序）、标题/帮助表、`jsonEscape`（含控制字节与 NUL 截断）与 `formatDiagnosticJson` 字段格式。`python3 tests/selfhost/run_diag_checks.py` → **375 条消息（343 精选/compile_fail 错误子串 + 全控制字节 + NUL + 引号/反斜杠/Unicode 源行）与 C++ oracle 逐字节一致**。
- **解析器 + AST（2026-12-26）**：新增 `selfhost/src/ast.hydro`（399 行；32-slot/node 扁平 arena、NK/EK/SK/PK 常量、字符串/Float 侧表）、`parser.hydro`（2649 行；完整移植 `src/parser.cpp`，含全部声明/类型/模式/表达式/语句/属性/import/test/if-let·while-let 脱糖、行敏感规则、类型上下文 `<<`/`>>` 拆分、嵌套 256 限制与错误对齐）、`parse_dump.hydro`（287 行；parse-only 驱动 + `test "ast layout and traversal"` 自测）；`tests/selfhost/run_parser_checks.py` + `parse_only.cpp`（C++ lexer+parser oracle）。
- **AST 结构差分 + parser fuzz（2026-12-26）**：新增 `tests/selfhost/ast_dump.cpp`（693 行 C++ oracle）、`selfhost/src/ast_dump.hydro`（1078 行 H dumper）、`tests/selfhost/run_ast_checks.py`、`tests/selfhost/run_fuzz_checks.py`。`run_ast_checks.py` → **4 passed / 0 failed**（82/82 合成 + **862/862** 语料 AST 结构 dump 与 C++ oracle 逐字节一致）；`run_fuzz_checks.py --count 1000 --seed 1` → **1000 passed / 0 failed**；发现并修复 NUL 字符错误消息在 C-string 输出下的截断一致性（`parse_dump`/`lexer_dump` 使用 `truncate_nul`）。`lexer_dump` 改用逐行输出，修复 H `Array<String>.join` O(n²) 导致 parser.hydro 超时（30.9s→0.06s），`run_lexer_checks.py` **21 passed / 0 failed（862/862 语料 + 20 边界）**。
- **H 类型系统/sema 与 check JSON（2026-12-27，M1 前端对齐完成）**：新增 `selfhost/src/types.hydro`（1004 行）、`sema.hydro`（11554 行）、`check_dump.hydro`（370 行）与 `tests/selfhost/run_check_checks.py`；修复 trait 关联类型记录延迟导致 `<Wrap as Container>::Item` 早期解析误报。`run_check_checks.py` → **330/330** 官方 check 夹具逐字节一致；`run_check_checks.py --full-corpus` → **862/862** 全语料 `.hydro` check JSON（rc/stdout/stderr）与 C++ 参考逐字节一致。限制：check_dump 仅 JSON 路径，无 human/项目/build；语义非逐行完整移植。
- `python3 tests/selfhost/run_parser_checks.py` → **4 passed / 0 failed**：**28/28** 合成语法（有效/错误）与 **858/858** 当前 `.hydro` 语料 parse-only 输出与 C++ oracle 逐字节一致；`./build/hydrogen test selfhost/src/parse_dump.hydro` → **1 passed / 0 failed**；格式化检查通过。
- 未完成（M1 其余）：类型/sema、`check --message-format=json` 对齐；M2 后端/自举与 M3 语言增量未开始。

## 2.0 MVP-0（自举最小闭环，2026-12-26；软件版本仍为 1.2.0）

### Added — H 编写的自举编译器最小闭环

- `selfhost/hsc.hydro`：H 实现低层子集编译器（1515 行；固定 8 MiB arena、无 AST 直接发码、两遍分支/调用 fixup、AArch64 指令与静态 ELF64 手写编码）；stdin 读源码 → stdout 写 aarch64-linux ET_EXEC ELF；只依赖 `read`/`write`/`mmap` 系统调用（stage0 经 libc FFI，自编译产物内联系统调用）。
- `selfhost/sys.h`：stage0 构建 `hsc.hydro` 所需的最小 FFI 原型头。
- `tests/selfhost/run_hsc_checks.py`：构建 stage1（stage0 hydrogen）、stage1→stage2→stage3 自举闭环、stage2==stage3 校验、静态 aarch64 ELF 结构校验，以及夹具三阶段产物一致性与参考 stdout/退出码差分。
- `tests/selfhost/hsc/{exit42,arith_control,bool_bits,hello}.hydro`：低层子集夹具（算术/控制流/递归/多参数、布尔短路与位运算/移位、mmap+裸指针+write 系统调用）。
- 文档：`docs/SELF_HOST.md` §9（MVP-0 范围/设计/验证/限制/下一步）、`docs/2.0_PLAN.md`（MVP-0 里程碑与 §9）、`docs/ROADMAP.md`、`AGENTS.md` 验证记录。

### Verified

- aarch64-linux，`build/hydrogen` 1.2.0：`python3 tests/selfhost/run_hsc_checks.py` → **39 passed / 0 failed**。
- 自举固定点：stage1（C++ hydrogen 编译）→ stage2（41536 字节，md5 `8bd5a9740553e82de9ad786f715a55c2`）；stage2 → stage3 与 stage2 字节一致。
- 4 个夹具由 stage1/stage2/stage3 编译出的 ELF 逐字节相同，运行结果与参考一致：`exit42` rc=42；`arith_control` rc=20；`bool_bits` rc=22；`hello` stdout=`hello!\n` rc=0。
- `hydrogen fmt --check` 覆盖 `selfhost/hsc.hydro`、`tests/selfhost/hsc/*.hydro`。

### Limits / Not done

- 这是**低层子集**自举种子：不支持 String/Float、struct/enum/match、数组/Map/Set、泛型/trait/闭包/for/import/println/read_file/write_file/panic/`?`/GC/线程/其它 FFI、x86-64/Windows；无诊断文本与错误恢复；仅 aarch64-linux 静态 ELF。
- **不是完整 2.0**：M1 完整 H 前端诊断差分、M2 全量门禁自举、M3 语言增量均未完成；2.0 硬门槛 M2 仍未通过，C++ 编译器继续作为 stage0/oracle 与 1.2.0 发布二进制。

## 2.0 M0（规划，2026-12-26；不改运行时与版本号，仍 1.2.0）

### Added — 2.0 规划冻结与自举差分骨架

- `docs/2.0_PLAN.md`：M0 按建议默认确认决策（自举硬门槛；语言 1.x 兼容；基础 async/用户迭代器设计门；分阶段 H 前端自举；弃用周期策略）与 M0 交付/验证。
- `docs/SPEC_2.0_DELTA.md`：2.0 规范增量草案（`where`/泛型 trait/关联类型默认值/`impl Trait`/显式类型实参 `::<>`/const 泛型最小集/用户 Iterator/基础 async 的方向、边界与待冻结项；未实现）。
- `docs/SELF_HOST.md`：自举架构（C++ 现状 94,778 行；bootstrap 链 stage0→stage1→stage2；M1/M2 门槛；GCC/目录/二进制 IO/进程/性能等前置能力与风险）。
- `docs/DEPRECATIONS.md`：1.x 兼容清理策略与候选清单（无语言预期破坏；`--backend native`/`--release`/`args()[0]` 等；`--debug` 视为待补能力）。
- `tests/selfhost/run_selfhost_diff.py`：参考/候选差分（`check --message-format=json` 330 用例 + `build -o`/运行 14 个纯语言夹具；`--suite smoke|all`、`--filter`、`--skip-run`、`--json`）。
- `tests/selfhost/run_m0_checks.py`：M0 检查入口（契约文档/版本/差分/可选 `--with-npm` 的 npm 自检）。

### Verified

- `python3 tests/selfhost/run_selfhost_diff.py`：smoke **38/38**；`--suite all` **344/344**（check 330 + run 14）；参考==候选自洽；伪候选注入差异可检出（rc=1）。
- `python3 tests/selfhost/run_m0_checks.py --with-npm`：**11/11**（含 npm 双平台自检 21/21）。
- 未开始：M1 H 前端、M2 自举 gate、M3 语言增量实现。GitHub tag/Release v1.2.0 仍待补。

## 1.2.0（2026-12-26 发布：npm 已上线）

> 版本号由 `1.1.0` 提升为 `1.2.0`（原 1.5 阶段一/阶段二合并为 1.2 发布；语言保持 1.x 兼容）。范围与验收见 [1.2_PLAN.md](1.2_PLAN.md)；Windows 宿主构建/限制/验证见 [WINDOWS_HOST.md](WINDOWS_HOST.md)。

### 阶段二：Windows 原生编译器宿主与 npm 双平台预编译（2026-12-26）

#### Added — Windows 原生编译器宿主 `hydrogen.exe`

- **宿主抽象 `src/host.hpp`**：编译器自身可在 Windows x64 原生运行（MinGW-w64 PE64）；POSIX 分支保持 `fork/exec/waitpid`、`/proc/self/exe`、`/tmp`、`poll` 原行为，Windows 分支使用 `CreateProcessW`、`GetModuleFileNameW`、`GetTempPathW`/`std::filesystem::temp_directory_path`、`GetCurrentProcessId`、匿名管道捕获 + `TerminateProcess` 超时（返回 124）；Windows 上捕获子进程 stdin 指向 `NUL`。`tour` 交互输入剥掉 Windows 控制台的 `\r`（CRLF 下 `q`/`s`/回车正常）。
- **默认目标与运行**：Windows 宿主 `--target auto/host` → `x86_64-windows`；`run`/`test` 直接执行 PE 子进程并返回其退出码（不再报 “cannot run an x86_64-windows PE executable on this host”）；`build`/`run`/`test` 缓存与默认输出在 Windows 目标附加 `.exe`（显式 `-o` 原样使用）；Windows 宿主上 `x86_64-linux`/`aarch64-linux` 仅可 `build`，`run`/`test` 给出明确 `build-only` 错误；Linux 宿主行为不变。
- **Unicode/控制台**：`resources/hydrogen.exe.manifest`（`activeCodePage=UTF-8` + `longPathAware=true`）经 `resources/hydrogen.rc` 嵌入；Windows stdio 设为二进制 UTF-8（输出 LF）并把控制台代码页设为 65001；中文路径/文件名/参数/输出与诊断正常（Windows 10 1903+ 生效）。
- **CLI/工具适配**：`doctor` 显示 Windows 宿主/默认目标/`.exe` 工具检测；`tour` 的临时目录、进程 id、子进程捕获与自测在 Windows 可用；`mcp` 自调用/工具捕获/资源定位与 `lsp` stdin/stdout 可用；`manifest.cpp` 的 `_popen`/`_pclose`/`cmd.exe` 引号适配 git 依赖；`native_ffi.cpp` 在 Windows 上搜索 `INCLUDE`/`CPATH`/`C_INCLUDE_PATH`、Windows SDK、常见 MSYS2/MinGW 目录与 `hydrogen.exe` 旁 `include/`，缺失标准头时容错并由内置 ABI 表/H 返回类型回退。
- **构建入口**：`Makefile.win`（Linux 上 MinGW-w64 交叉构建或 MSYS2 `make`，产物 `build/win/hydrogen.exe`，静态运行时）与 `build_windows.bat`（Windows cmd + `g++`/`windres`）；PE 资源内嵌 manifest。
- **测试**：新增 `tests/windows/host_tests.py`（Windows 真机自包含，62 项：CLI/run/build/test/参数引号/Unicode/FFI/MCP/LSP/模板/tour/跨目标）与 `tests/windows/run_windows_host_tests.py`（Linux 端 SSH 上传并运行）。

#### Added — npm 双平台预编译（Linux ARM64 + Windows x64）与 1.2.0 版本

- `npm/package.json`：版本升至 `1.2.0`，`os: ["linux","win32"]`、`cpu: ["arm64","x64"]`，描述/关键词加入 Windows/PE。
- `npm/bin/hydrogen.js`：按 `process.platform` 选择预编译二进制（Windows 为 `prebuilds/win32-x64/hydrogen.exe`）；Windows 上 npm 生成 `hydrogen.cmd` shim，参数/IO/退出码透传。
- `npm/scripts/prepare-package.js`：`prepack` 校验 `src/main.cpp` 与 `package.json` 版本一致，强制两平台二进制都存在并校验版本（Linux ARM64 实际执行 `version`；Windows PE 校验 `MZ` 头 + 内嵌 `Hydrogen (H) 1.2.0` 字符串，在 Windows 上直接执行验证），随后复制到 `prebuilds/`；不匹配/缺任一平台拒绝打包。
- `npm/README.md` 与根 README 更新为 Linux ARM64 + Windows x64 双平台安装、使用与限制说明。

#### Verified

- **1.2.0 版本与二进制**：Linux `build/hydrogen`（4,351,488 字节，md5 `4d4923bf011ab8403af2cafd92e4952b`，构建 18:32）`version` = `Hydrogen (H) 1.2.0`；Windows `build/win/hydrogen.exe`（8,125,917 字节，md5 `4fd135bdac70cdf29ec675152dd72539`，MinGW-w64 交叉构建零警告）Windows 11 真机 `version` = `Hydrogen (H) 1.2.0`，`doctor` 显示 `host: windows-x86_64`/默认目标 `x86_64-windows`。
- **npm pack**：`npm pack`（`prepack` 校验通过）生成 `xiaxia212-hydrogen-1.2.0.tgz`（6 文件，4,691,653 字节，unpacked 12.5 MB，shasum `043b9e5cdb058af8356afa92b41ec9440e7c05d2`），含 `prebuilds/linux-arm64/hydrogen`（md5 `4d4923bf…`）与 `prebuilds/win32-x64/hydrogen.exe`（md5 `4fd135bd…`）。
- **npm Linux 安装**：`npm install -g --prefix /tmp/npmtest xiaxia212-hydrogen-1.2.0.tgz` 后 `hydrogen version` = 1.2.0；`run`（含空格/中文参数）、退出码 7 透传、`build`/`check` 通过；替换旧版 `prebuilds/linux-arm64` 由新脚本校验后覆盖。
- **npm 发布（2026-12-26）**：`@xiaxia212/hydrogen@1.2.0` 已发布到 registry.npmjs.org（`latest=1.2.0`，dist.shasum `043b9e5cdb058af8356afa92b41ec9440e7c05d2`，`os:["linux","win32"]`/`cpu:["arm64","x64"]`）；从 registry 安装验证：Linux `npm install -g @xiaxia212/hydrogen` → `hydrogen version`=1.2.0、`hydrogen run hello.hydro` 通过；Windows 11 `npm install -g @xiaxia212/hydrogen@1.2.0` → `hydrogen version`=1.2.0。GitHub tag `v1.2.0`/Release 与 `RELEASE_NOTES_1.2.0.md` 待补。
- **npm Windows 真机安装**：`npm install -g F:\H\hydrogen-remote\xiaxia212-hydrogen-1.2.0.tgz` 成功生成 `%APPDATA%\npm\hydrogen.cmd`；18/18 项脚本通过（shim 与直接 exe 的 version/doctor/run 参数与 Unicode 源路径/退出码 7/test 成功与失败退出 1/build `hello.exe` 并运行/shim build+test）；对 npm 安装的 `prebuilds/win32-x64/hydrogen.exe` 运行 `tests/windows/host_tests.py` = **62 passed / 0 failed**。
- **打包自检**：新增 `tests/npm/check_npm_package.py`（校验版本/双平台 tarball 内容/ELF+PE 版本字符串/离线安装/启动器 version/run/退出码 7/build/check）→ **21/21 passed**。
- **Linux 回归**：`python3 tests/release_check.py --skip-build` → **gate PASS（18/18 steps passed）**；`tests/run_tests.py` 618/618、`tests/tools_cli/run_tooling_tests.py` 46/46、`tour --self-test` 10/10。


- Windows 11 x64 + MinGW-w64 GCC 14.2 交叉构建 `build/win/hydrogen.exe`（8,125,917 字节，md5 `4fd135bdac70cdf29ec675152dd72539`，零警告）：`run_windows_host_tests.py --host win --hydrogen build/win/hydrogen.exe` → **62 passed / 0 failed**。
- 同一 `hydrogen.exe` 在 Windows 上构建并运行 `tests/run/game_codecs.hydro` + `tests/gc/` 中 10 个有 `.out` 的 GC 用例 → **11/11** 金标一致；MCP `hydrogen_run` 无限循环超时 30.0 s → 退出码 124、`isError=true`。
- Linux 回归：`tests/run_tests.py` 618/618、`tests/tools_cli/run_tooling_tests.py` 46/46、`tour --self-test` 10/10、`make -j4` 零警告。

#### Limits（记录于 WINDOWS_HOST.md §6）

- Windows 本机 MinGW 构建脚本未在装有编译器的 Windows 上实跑（交叉构建产物已在真机完整验证）；git 依赖仅代码层适配、未真机专项验证；Windows 宿主上 Linux 目标 FFI 交叉构建不支持（缺 Linux 头/DSO）；旧于 Windows 10 1903 的系统无 UTF-8 `activeCodePage`；Windows `run` 不替换进程（等待子进程并转发退出码，Ctrl-C 语义未专项测试）；Windows 目标本体的运行时限制（拒绝原子/同步/`Set`/系统钩子、`read_line` 以 LF 结束符为准、FFI variadic 等）不变。

### 阶段一：易学性、Agent 友好、安全与长运行（2026-12-26）

#### Added — 易学性与诊断工具

- **稳定诊断码 `H0xxx`**：所有加载/词法/语法/语义/后端错误由 `classifyDiagnostic`（`src/common.cpp`）分类；默认输出 `error: [H0200] 消息` + caret + `= help:` 行；码表见 [DIAGNOSTICS.md](DIAGNOSTICS.md)。`tests/compile_fail/` 199 个夹具全部分入明确码（无 `H0900` 兜底）；新增 `H0204`（格式/容器约束）、`H0701`（原子/同步用法）、`H0802`（目标拒绝）等；分类器消歧：`expected X, found Y` 的 `found` 为类型形态→H0200、语法 token→H0103，后端前缀且含 `not supported`/`unsupported`→H0802，否则剥离前缀后按内容分类；`?` 用在非 Option/Result→H0203，闭包参数缺类型标注/`join()` 类型不匹配→H0200。
- **机器可读诊断**：`check`/`build`/`run`/`test` 支持 `--message-format human|json`；`json` 在 stderr 每条诊断输出一行 `{"severity","code","title","message","file","line","column","source","help"}`。
- **`hydrogen explain [--list] [--json] <code|topic>`**：离线解释全部诊断码（含原因/修法/示例）与 12 个概念主题（mutability/value-semantics/strings/memory/closures/match/option-result/testing/modules/ffi/gui/agent）；`--list --json` 机器可读。
- **`///` 文档注释 + `hydrogen doc [--format markdown|json] [--out FILE]`**：扫描 `fn`/方法（`Type::method`）/`struct`/`enum`/`trait`/`const`/`type`/`test`/`impl`/`extern fn`；`//!` 为模块文档；跨行声明头规范化。为 `stdlib/gfx/{canvas,backend,headless}.hydro` 与 `stdlib/{regex,datetime,log,httpc}.hydro` 关键公开 API 增加文档注释（`stdlib` 扫描 470 符号、其中 56 documented）。
- **`hydrogen tour`**：10 节交互式课程（`--list`/`--lesson N`/`--dir DIR`/`--self-test`；写文件→回车检查，`s` 跳过、`q` 退出），内置参考解经 `--self-test` 验证。
- **`hydrogen doctor`**：检查宿主平台、默认目标、项目识别、PATH、gcc/qemu/git。
- **`hydrogen new <name> --template basic|cli|lib`**：`cli` 模板含参数解析（`--name`/`--help`/位置参数）与测试；`lib` 模板含 `src/lib.hydro`、入口与 3 个测试块；`basic` 保持默认行为。
- **分级教程与示例**：`docs/learn/README.md` + 6 章（起步、集合/字符串、错误/测试、泛型/trait/迭代器、系统/FFI、GUI/游戏，约 250–300 行/章）；`examples/learn/` 13 个示例 + `.out`；`tests/learn/check_learn_examples.py`（支持 `HYDROGEN_BIN`、`.flags`、`--skip-ffi`、`--only`、`--timeout`）；`tests/learn/math_utils.hydro`。
- **`docs/DIAGNOSTICS.md`**：诊断码表、JSON 字段与约定、explain/doc/doctor/tour 使用、分类器消歧规则（`expected X, found Y`、后端前缀等）。

#### Added — Agent 友好

- **知识包**：根目录 `AGENTS.md`（仓库布局、构建/测试命令、Top 15 坑、诊断自纠流程、`--message-format=json`、仓库规则、Agent 工作流模板）、`docs/llm/cheatsheet.md`（≤10KB 速查表）、`docs/llm/errors.md`（常见真实错误消息 + 码 + 修法 + 运行时 panic 表）、`docs/llm/README.md`、`llms.txt`（llmstxt.org 索引）。
- **`hydrogen mcp`**：stdio newline-delimited JSON-RPC MCP 服务器（`initialize`/`ping`/`tools/list`/`tools/call`/`resources/list`/`resources/read` 等）；工具 `hydrogen_check`/`hydrogen_build`/`hydrogen_run`/`hydrogen_test`/`hydrogen_fmt`/`hydrogen_explain`/`hydrogen_doc`/`hydrogen_doctor`（带 JSON Schema、超时与 `isError`）；资源从仓库根提供 `AGENTS.md`、`docs/llm/*`、`docs/learn/README.md`、`docs/DIAGNOSTICS.md`、`docs/SPEC.md`、`docs/STDLIB.md`、`README.md`（`HYDROGEN_HOME` 可覆盖）。
- **Agent 评测集**：`tests/agent_eval/` 25 个离线任务（run 23 / test 1 / check 1）与 `run_agent_eval.py`（`--reference`、`--solution-dir`、`--json`、`--task` 等）；`docs/AGENT_EVAL.md` 记录任务清单、协议、指标与基线（参考解 25/25；不虚构 LLM 成绩，留实测模板）。
- **工具链测试**：`tests/tools_cli/run_tooling_tests.py`（诊断码/JSON/explain/doc/doctor/tour/new 模板/MCP；46 项）。
- **Agent 知识包验证**：`docs/llm/cheatsheet.md` ≤10KB，5 段 H 代码块实测通过；`docs/llm/errors.md` 以最终集成版实测消息/码为准；`AGENTS.md` §10 记录完整最终测试结果。

#### Added — 运行时 GC 与长运行稳定性（ARM64 与 x86-64 Linux/Windows）

- **分配器**：原生运行时堆由纯 bump 改为**区域式堆 + 大小类空闲链表 + 保守标记-清除 GC**（`src/native_gc.hpp`、`src/x64_gc.hpp`、`src/native_runtime.cpp`、`src/native_rt_thread.cpp`、`src/arm64.cpp`、`src/x64_runtime.cpp`、`src/x64.cpp`、`src/x64_win.cpp`、`src/pe64.cpp` 等）：
  - 16 字节块头（tag 0 区域堆 / 1 自定义分配器；total 含头）；String 数据与闭包 env 指针形态（chunk+24）与普通 payload（chunk+16）保持兼容；复用块整块清零以保持零初始化语义；
  - mmap（Windows：VirtualAlloc）区域 ≥16 MiB、区域表 1024 项、每 8 字节 1 bit 的 block/mark 位图；小类 32..4096 步长 16、4 KiB 圆整类至 16 MiB、>16 MiB first-fit 链；
  - 触发阈值初始 8 MiB、清扫后 `max(8 MiB, live*2)`；根 = GC 入口保存的全部通用寄存器、主线程栈 `[SP, h_stack_top)`、数据段 `[h_data_lo, h_data_hi)`（ELF/PE 构建器自动绑定）与已标记块 payload；候选指针三形态（`w-16`、`w-24`、块内任意偏移内部指针，保守防 `addr_of(arr[i])`/`addr_of(struct.field)` 悬垂）；
  - 仅当 `h_thread_count == 0`、无 `#[global_allocator]`、未调用 `raw_alloc`、非手写 `_start` 测试、非重入时触发；worker 存活期间禁用、全部 join 后恢复；`raw_alloc` sticky 禁用；GC 自身不调用 `h_rt_alloc`；标记栈扩容失败则本轮 abort 并永久禁用；
  - 设计文档：`docs/GC_DESIGN.md`（ARM64 共享语义/算法/正确性/实测）与 `docs/GC_DESIGN_X64.md`（x86-64 Linux/Windows 细节与差异）。
- **修复**：`h_gc_mark_word` 形态 1/2 未要求 `w` 8 字节对齐——未对齐内部指针（String 数据 `chunk+25`、payload `chunk+17`）经 `(w-delta)>>3` 向下取整误命中真实块起点，把 `chunk+1` 当块起始压入标记栈、扫描垃圾 total 越界（x64 `game_codecs` SIGSEGV、ARM64 SIGBUS 根因）；现未对齐 `w` 直接走形态 3，新增 `tests/gc/arm64_gc_unaligned.hydro` 与 `tests/gc/x64_unaligned_ptr.hydro`（worker 数组仅通过未对齐地址保活 + 12 MiB 垃圾风暴，修复前分别 SIGBUS/SIGSEGV；`run_gc_x64.py` 同时把 `game_codecs` 纳入回归）。清扫对已 free 块（block-start=0）重复入空闲链导致存活块被提前复用（ARM64 String/game 崩溃、x64 live_set segfault 同源）；`mark_word` 调用 `work_grow` 的 x30 覆盖（ARM64）；形态 3 位索引下溢；`cmpi 4096` 截断；`_start` 保存 SP；x64 Windows PE 导入表新增 `KERNEL32!VirtualFree`（`tests/windows/run_windows_tests.py` 期望同步）。
- **测试**：`tests/gc/`（`run_gc_arm64.py` 13 项含 FFI/allocator/raw；`run_gc_x64.py` 覆盖 Linux qemu + Windows 真机）；`tests/runtime_safety/run_safety_tests.py`（OOM/panic 干净失败 + 3M 字符串垃圾/1.5M 垃圾+存活集/Box 链/Map-Set churn/线程后 GC/GUI bench 内存有界）。
- **发布门禁**：`python3 tests/release_check.py --skip-build` **PASS（18/18 步）**；`tests/x64_corpus_audit.py` 200/197 matched/1 unsupported/0 failures。
- **实测（ARM64 Linux）**：`run_tests` 618/618；`runtime_safety` 12/12（垃圾循环 8MB、存活集 8MB、Box 链 13MB、Map/Set 8MB、线程后 GC 45MB、GUI bench 13MB；OOM/panic 退出 101）；GC 专项 **14/14**（含 `arm64_gc_unaligned`；RSS：garbage 8.5 vs 121.5 MiB、live 9.2 vs 49.5、deep 17.6 vs 333.5、wide 59.8 vs 142.0、threads 34.4 vs 163.0 等）；基准无灾难性退化（fib +4%、sieve 略快、sort +25%）。
- **实测（x86-64）**：`tests/gc/run_gc_x64.py` Linux 侧 **34/34**（含 10 个夹具、PE 构建检查与 `game_codecs` 回归）；Windows 真机 GC 用例 **9/9**（PowerShell WorkingSet 峰值 2.6–15.6 MiB，而累计分配约 19–61 MiB）；`tests/x64_corpus_audit.py` **200 total / 197 matched / 1 unsupported / 0 failures**（修复前 `game_codecs` SIGSEGV 为唯一失败）；`tests/x64/run_x64_tests.py` **307/307**（`x64/tcp_bulk.hydro` 监听/连接端口由 39320 改为 39325，原端口被宿主 node 进程占用）；真实 Windows 全量套件 `run_windows_tests.py --host win` **768 passed / 0 failed**（含 GC 夹具、Winsock TCP/DNS、FFI、W5 gfx 硬件探测；`tests/windows` 已同步 KERNEL32 `VirtualFree` 导入与新 `h_entry` 序言期望）。

#### Changed

- `tests/run_tests.py` 支持 `HYDROGEN_BIN` 环境变量覆盖编译器路径（默认仍 `build/hydrogen`）。
- `tests/x64/tcp_bulk.hydro` 端口 39320 → 39325（避免与宿主环境已占用端口冲突导致 `bind: Address already in use`；不改变测试语义与期望输出）。
- `tests/release_check.py` 增加 `tooling-cli`、`learn-examples`、`agent-eval-reference`、`runtime-safety`、`gc-arm64`、`gc-x64` 步骤（默认 19 步、`--full` 23 步）。
- README/SPEC/STDLIB 旧文案修正：字符串转义 `\u{...}`/`\xHH`/`\'`、`int()/float()` 与 `to_*` 转换、`self` 只读、`dyn Trait`/关联类型/泛型 trait 方法支持范围、`Set<T>`/迭代器方法表、x86-64 Linux 全语言面（数组模式/`Set`/钩子/原子/同步）与 x86-64 Windows 拒绝项、`args()[0]` 说明、STDLIB `httpc` Windows TCP 可用性；README §8 内存/GC 限制。
- `hydrogen --help` 更新新增命令与 x86-64 Windows 能力/拒绝项说明。

## 1.1.0 — 2026-12-20（正式发布）

### Packaging（npm 分发）

- 新增 npm 包 `@xiaxia212/hydrogen`（`npm/`）：Node 启动器（`bin/hydrogen.js`，透传参数/IO/退出码）+ linux-arm64 预编译 `hydrogen` 二进制（`prepack` 时由 `npm/scripts/prepare-package.js` 校验版本并拷贝，`prebuilds/` 不入库）；`package.json` 的 `repository`/`homepage`/`bugs` 绑定 <https://github.com/XiaxiaStudio/hydrogen>，MIT 许可。
- 本地验证：`npm pack`（5 文件、1.7 MB）、离线 `npm install -g xiaxia212-hydrogen-1.1.0.tgz`、`hydrogen version`/`run` 与启动器缺二进制/退出码透传路径均通过。本地 PATH 注册 = `~/.local/bin/hydrogen` 软链（源码构建）；`npm install -g @xiaxia212/hydrogen` 安装全局 `hydrogen` shim。
- **已发布**（2026-12-20 19:40 +08）：`@xiaxia212/hydrogen@1.1.0` 发布到 registry.npmjs.org，`dist-tags.latest = 1.1.0`；tarball shasum `4ed4296e3548137602bb2a0aff88b1037333a447`（5 文件，未打包 4,078,501 字节）；从 registry 实际安装到临时 prefix 验证 `hydrogen version` = 1.1.0、`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`；registry 元数据 repository/homepage/bugs 指向 GitHub 仓库。首次发布同时生成 `0.0.0-stage` 占位版本（npm staged publishing 机制，非 latest）。

### Changed（破坏性）

- **源文件扩展名 `.hy` → `.hydro`**（breaking）：`.hydro` 成为唯一源文件扩展名，不再接受 `.hy`；`import "x"` 自动补全 `.hydro`；平台门控模块后缀改为 `.linux.hydro`/`.windows.hydro`；默认项目入口 `src/main.hydro`，`hydrogen new`/`init` 生成 `src/main.hydro` 与 `tests/test_blocks/basic.hydro`；`fmt`/`test`/LSP 扫描、测试夹具与 golden、脚本、文档全部同步；全仓库 783 个 `.hy` 文件重命名（tests/ 737、stdlib/、examples/、benchmarks/）。目的：避免与 GitHub Linguist 已注册的 Hy 语言（`.hy`）扩展名冲突，便于后续提交 Hydrogen 语言条目。
- 迁移：把源文件改名为 `.hydro`；显式带扩展名的 `import` 与 `hydrogen.toml` 的 `entry`/脚本路径同步改为 `.hydro`；其余语言语义、H 内部 ABI、ELF/PE 产物格式不变。

### Fixed

- `x64_codegen` 的平台门控后缀长度检查与新后缀（`.windows.hydro`，14 字节）一致，避免短文件名触发 `basic_string::compare` 越界；`tests/native_diff.py` 的 Case 字段名同步为 `hydro`。

### Examples

- `examples/gui_demo.hydro`：纯 H 的 2D 图形界面示例（gfx 库；Win32/GDI32 或 X11 窗口；动画氢原子 + 实时遥测面板；`--headless [--frames N] [--out DIR]` 无头渲染并输出 PNG）。轨道分前后两半（远侧在 H 之后、近侧在 H 之前绘制），电子/拖尾/卫星按轨道位置分层（电子绕到远侧会被 H 遮挡）；新增 `--bench N`（纯渲染吞吐）与窗口退出统计，帧节流改为截止时间混合睡眠/自旋（Windows `timeBeginPeriod(1)`，`win32_min.h`/`win32_ffi.windows.hydro` 声明 `timeBeginPeriod`/`timeEndPeriod`）。**修复约 873 帧崩溃**：根因是 H 原生后端 bump allocator 不回收 + 旧版每帧新建 Canvas/GfxCmd/Pt 结构体，内存约 1.2 GB/s 增长直至 OOM；改为常驻像素缓冲 + 裸指针直接光栅化（帧循环零堆分配，仅启动时建 Label 数组），Windows 下经 DIB BitBlt 呈现。Windows 11 实测：`--bench 500` 约 1.04 ms/帧（渲染上限约 959 fps）；目标 60/120/240 平均约 60/120/239 fps；240 fps 连续 4000 帧工作集稳定 18 MB，30000 帧长跑 126.6 s 正常退出（exit 0）；无头渲染与旧版/跨平台逐像素一致（`frames=36/82/90` hash `0f7b9fd400394931` / `62bdd5d1bad66e67` / `25eaee146f0de344`）。已交叉构建 x86-64 Windows PE32+（453,632 字节）并在真实 Windows 11 上验证；另提供 WINDOWS_GUI 子系统版本（无控制台窗口）。

## 1.0.0 — 2026-12-20（正式发布）

在 `0.4.0` 基础上补齐并增强原生后端：性能达到普通语言水平、补齐并发/网络/FFI/语言特性与工具链；**移除 C++ 后端**，原生成为默认且唯一后端；**2026-12-20 正式发布 1.0.0**（此前 0.1.0–0.5.0-dev 均为 0.x 预发布阶段）。

### Added — 2026-12-20 合并批次：x64 全语言面、调用约定/`#[link_name]`、纯 H 标准库 L1、Windows W2

- **x86-64 Linux 全语言面（§24）**：数组模式（固定长度/rest/嵌套/guard/if let/while let/泛型/Bool 数组，clone/rest 快照）、`Set<T>`（x64 运行时+代码生成/insert/remove/contains/len/values/iter/格式化/相等/克隆/泛型/嵌套）、系统钩子（`#[panic_handler]` 路由所有 panic 路径、`#[global_allocator]`+`Allocator` 工厂/alloc/dealloc 路由全部堆增长且 `h_rt_realloc` 组合 dealloc、`raw_alloc`/`raw_free` mmap）；移除 x64 前置拒绝（Windows 保留）。解锁语料 12 例（4 数组 + 3 Set + 5 系统钩子）+ 9 边界夹具 + 4 Windows 拒绝检查；x64 套件 251→**288**（W3 后 **294**）、语料 194=182/12→**200=199/1**。
- **调用约定与 extern 符号（SPEC §4.9）**：`extern "C"` 之外支持 ABI 别名 `"aapcs64"`（aarch64-linux，与 C 同 ABI）与 `"sysv"`（x86_64-linux，与 C 同 ABI）；`"win64"`/未知 ABI/跨 ABI 调用按目标清晰诊断（x86_64-windows 保持现有 FFI 未支持诊断）；`#[link_name = "symbol"]` 将 H 名映射到 C 导入符号（仅 extern、单次、非空字符串；导入符号/头文件原型/`--ffi-abi`/DSO 校验/错误诊断均用映射符号；fmt/LSP 解析）；+2 run 夹具（`ffi_link_name`、`ffi_abi_aapcs64`）+12 compile_fail +x64 FFI 夹具（`ffi_sysv_alias`、`ffi_link_name_missing`、`ffi_abi_aapcs64_rejected`）+3 跨目标 ABI 检查；run_tests 594→610、golden 385→399。
- **纯 H 标准库 L1（`stdlib/`）**：`regex.hydro`（`Regex::new`/`is_match`/`find`/`find_all`/`replace_all`，`.`/`*`/`+`/`?`/`|`/分组/字符类/锚点/`\d\w\s`、失败记忆化回溯；无 lazy/`{m,n}`/反向引用/环视/Unicode 类）、`datetime.hydro`（UTC 日历/`DateTime`/`from_unix_*`/`to_unix_*`/`parse_iso8601`/`format_iso8601`/Hinnant 算法）、`log.hydro`（`LogLevel`/`Logger` sink/时间戳/日志方法，无全局可变状态）、`httpc.hydro`（纯 HTTP/1.1 客户端：URL/请求/响应解析、GET/HEAD/POST、chunked；无 TLS/超时/重定向）；+4 run 夹具（全部 x64 匹配）、docs/STDLIB.md；run_tests 610→618、golden 399→403、语料 196=183/13→200=199/1（含 conv-abi 夹具）。
- **Windows W2（docs/WINDOWS_BACKEND.md §11）**：CreateThread 线程（1 MiB 栈）、TLS（TlsAlloc）线程身份、`Channel<T>`/`JoinHandle`（SRW+CONDITION_VARIABLE；56 字节布局/FIFO/try/closed 语义与 panic 文本一致）、worker panic 捕获并在 join 重抛、`--test-mode` 构建测试运行 PE（`hydrogen test --target=x86_64-windows` 不能在 Linux 主机运行）、`h_rt_alloc` 用 SRW 锁修复多线程分配竞态与栈对齐（`sub rsp,0x28→0x20`）；KERNEL32 33 + SHELL32 1 导入；+8 tests/windows 夹具（threads/channel/bounded_blocking/worker_panic/channel_closed_panic/testmode_pass|mixed|empty）+6 x64 Windows W2 构建/拒绝检查；真机 `tests/windows` **424**、x64 可构建夹具 **152/152**；本地 422；x64 套件 282→288。
- **Windows W3（docs/WINDOWS_BACKEND.md §12）**：Winsock2 TCP/DNS/IPv6 网络运行时 —— `tcp_listen`/`tcp_accept`/`tcp_read`/`tcp_write`/`tcp_close`/`tcp_connect`；WS2_32.dll 12 导入（WSAStartup/socket/bind/listen/accept/recv/send/closesocket/connect/getaddrinfo/freeaddrinfo/WSAGetLastError；总导入 3 DLL 46 个）；阻塞 socket、`getaddrinfo` 主机名解析、`localhost` 双栈、IPv4/IPv6 字面量、`::ffff:` 映射地址转换、WSA→Linux errno 文本对齐（refused/timed out/address in use/peer closed 等；peer-closed 读取文本用 `.win.out`）；懒初始化一次 + SRW 锁线程安全；不设 SO_REUSEADDR 以保持重复 bind 失败语义；+7 tests/windows 夹具（tcp/tcp_bulk/tcp_peer_closed/tcp_errors/tcp_numeric_hosts/tcp_localhost/tcp_repeated_connect）+6 x64 Windows W3 构建检查；真实 Windows `tests/windows` **536**、x64 可运行夹具 **160/160**（此前 152）；本地 534；x64 套件 288→**294**；限制：`H_RESOLV_CONF`/`H_DNS_PORT` mock DNS 仅 Linux、无连接超时（OS 默认）、无并发 TCP 压测、无 `.pdata`/SEH。
- **Windows W4（docs/WINDOWS_BACKEND.md §13）**：x86_64-windows 的 `extern "C"` FFI —— 动态加载 KERNEL32 `GetModuleHandleW`/`LoadLibraryW`/`GetProcAddress`/`FreeLibrary`（仅 FFI 构建导入这 4 个；非 FFI PE 46 导入/3 DLL 逐字节不变；FFI PE 50 导入）；PE 入口 `h_win_ffi_entry`→`h_rt_ffi_init`（按 `--link` 顺序解析 DLL 与符号，失败 `FFI: failed to load library`/`symbol ... not found` panic 退出 101）；Win64 调用 ABI（位置式 RCX/RDX/R8/R9 + XMM0-3、32B shadow space、栈参数 `[RSP+32+...]`、RSP 16 对齐、RAX/XMM0 返回）；Int/Float/Bool/String/CStr/Unit 转换与 x64 Linux 一致；`--include` 原型校验、`--link` DLL 映射（`msvcrt`/`ucrtbase`/`crt`/裸名/路径）、`--ffi-abi`、`#[link_name]`；variadic 与回调明确拒绝；+19 tests/windows/ffi 夹具（11 运行 golden + 8 编译期拒绝）+ x64 Windows FFI 构建/拒绝检查 + `remote_run.py` `.env` 支持；本地 windows 729、真机 731、x64 套件 294→**302**、x64 可运行夹具 160→**166/166**；限制：无回调/variadic/DLL 编译期符号校验/LLP64 long 差异（`ffi_libc.win.out`）。
- **Windows W5（docs/WINDOWS_BACKEND.md §14）**：Windows 图形/音频后端 + 三平台无头游戏 golden —— 纯 H `stdlib/gfx/win32.hydro`（User32 窗口 `RegisterClassExW`/`CreateWindowExW`/消息循环 + GDI32 `CreateDIBSection`+`BitBlt` 呈现 + `GetAsyncKeyState`/`GetCursorPos` 输入）、`winmm.hydro`（`waveOut` 8 槽异步环 + `"null"` 静默 sink）、`backend.hydro`（便携窗口/音频 API）、`win32_ffi.windows.hydro`/`win32_min.h`、`x11_ffi.linux.hydro`/`alsa_ffi.linux.hydro`；`src/main.cpp` 新增 `.linux.hydro`/`.windows.hydro` 平台门控 FFI（按构建目标把另一平台 extern 声明改写为返回零值的 H 桩）；`src/x64_codegen.cpp` 新增 Win64 WndProc 运行时 thunk `h_win_wndproc`/`h_win_wndproc_addr`（仅 gfx/FFI 构建发射）并启用 x86_64-windows 的 unsafe/裸指针/volatile/布局/repr（原子/同步/数组模式/Set/系统钩子仍拒绝）；`examples/games/{snake,tetris,pong}` 迁移到 `backend.hydro`；无头 golden 与 `--audio --audio-device null` 摘要在真实 Windows 逐字节一致；+2 tests/windows gfx 夹具（win32_selftest/hardware_probe）；本地 windows 765/0、真实 Windows 768/0、remote games 51/0、x64 套件 302→**307**、x64 可运行夹具 166→**173/173**、games 本地 38/0 不变；交互桌面窗口/输入/音频人工验证 pending（Session 0 下 API 成功但不可见/不可听）；限制：固定窗口无 resize/全屏/多窗口/vsync、无滚轮/IME、GDI 忽略 alpha、WinMM 仅 8 槽 ring、Windows 11 `win` 单主机。
- 合并后本地复测：run_tests **618**（run 134/native_run 134/compile_fail 199/.../LSP 46）、golden **403/403**、x64 **307/0**（W5 后）、语料 **200=199/1/0**、windows local 422 / real 424、make test-dwarf 272、make test-pe64 3802、stability 44、games 38、fmt 通过。
- 限制：x64 数组统一 8 字节槽（Bool 不位打包，安全语言不可观测）；Set 线性扫描 O(n)；Windows 仍拒绝同步原语/原子/裸指针/布局/数组模式/Set/系统钩子/TCP/FFI（W3–W5 后另行支持）；调用约定 ABI 别名为校验/文档用途不改变调用序列，跨 ABI（win64）未实现；正则无 lazy/{m,n}/反向引用/环视/Unicode 类；httpc 无 TLS/超时/重定向；全部 x64 运行在 ARM64 主机+qemu（WSL2 真实内核记录见 STABILITY）。

### Added — ARM64 Linux 静态 ELF 调试信息（L1 工具链）：`-g`/`--debug` + DWARF v4

- `hydrogen build -g`（等价 `--debug`，默认关；`hydrogen run -g` 同样支持）：仅追加 ELF 调试元数据，**不改变生成的机器码/布局**（非调试输出逐字节不变，126/126 tests/run 夹具对比可加载前缀一致）。
- ELF：调试构建在数据段后追加 9 个节头（NULL、`.text`、`.data`、`.symtab`、`.strtab`、`.debug_info`、`.debug_abbrev`、`.debug_line`、`.shstrtab`；`e_shnum=9`、`e_shstrndx=8`）；PT_LOAD 与可加载镜像不变。
- DWARF v4：单 CU（producer/name/comp_dir/low_pc/stmt_list）；每个 H 函数一个 `DW_TAG_subprogram`（name/low_pc/high_pc/decl_file/decl_line/decl_column）；`.debug_line`（min_inst=4；语句与表达式边界打点、函数入口映射声明行、循环行、同地址去重）与 `.symtab`（STT_FUNC GLOBAL，`Type::method`/lambda 内部标签，不含运行时助手与 `_start`）。
- gdb 验证：`info line`、`disassemble /s`、`break main`/`next`/`bt`（多文件 import、方法 `Point::sum` 均可用）；readelf 无警告。
- 测试/门禁：`make test-dwarf`（272 项：readelf+gdb+非调试字节一致）、`tests/release_check.py` 新增 `dwarf-selftest` 本地步骤（本地门禁 13 步）；`run_tests` 594 不变、golden 385/385、x64 251/0、语料 182/12、sanitizer 通过。
- 限制：仅 ARM64 静态 ELF；无变量位置/类型信息（无 `DW_AT_location`/`DW_TAG_variable`/`DW_TAG_base_type`）、无形参/词法块/CFI、无 `.debug_aranges`/`.debug_str`；绝对路径写入（调试构建不跨目录可复现）；x86-64 Linux/Windows、动态 FFI ELF、test 模式不发射。详见 docs/DEBUG.md。

### Changed — 贡献者身份：AI/代理提交统一为 DeepSeek，修正历史占位作者

- 修正历史中 4 个占位身份提交（3 个 gfx 库/X11/示例游戏的 `x <x@x>` 与 1 个同步原语的 `sync-primitives <sync-primitives@local>`）的作者/提交者为 `DeepSeek <370886271+deepseek-ai-bot@users.noreply.github.com>`；该邮箱关联 GitHub 账号 `deepseek-ai-bot`（头像为 DeepSeek 鲸鱼标识，commit 作者名显示 `DeepSeek`），不再误归属到无关账号 `xxxxxxxxxxxxx`。GitHub 侧该账号贡献者登录名显示为 `deepseek-ai-bot`；如需贡献者卡片字面显示其他名称需修改该 GitHub 账号资料。
- 后续 AI/agent 提交统一使用仓库配置的 DeepSeek 身份；main 已 force-push 重写上述提交的祖先/后代 SHA（代码树逐字节不变，仅作者元数据），文档/CHANGELOG 中受影响的 7 位 SHA 引用已同步更新。

### Docs — 1.0 范围扩展与跨平台/SSH 验证设计

- 新增 `docs/1.0_PLAN.md`：把主流语言的编程能力（类型系统/`dyn Trait`/关联类型/`impl Trait`/迭代器/递归类型 `Box`/range 与 struct 模式/同步原语、标准库、工具链）纳入 1.0 范围；新增**系统编程语言能力**（`unsafe`/裸指针/volatile/布局/原子/屏障/调用约定/内联汇编与 naked 函数、`no_std` 风格 core、panic handler/自定义分配器、可选 freestanding 编译目标）与**应用/游戏 profile**（见下）；定义 L0/L1/L2 分层、里程碑（0.5.x→0.6 Windows→0.7 系统编程能力→0.8 语言/标准库/图形基础→0.9 小游戏+真机矩阵→1.0）、退出标准、非目标与关键决策点（自举、async、Windows 范围、统一 H 内部 ABI、游戏后端）
- 新增 `docs/CROSS_PLATFORM.md`：目标矩阵与 Tier 分级（Linux ARM64/x86-64 Tier 1、Windows x86-64 PE64 Tier 1、Windows ARM64/macOS/WASM 1.x、可选 freestanding 编译目标 L1）、TargetSpec/编译器目标抽象、H 内部 ABI 跨平台统一 + OS/FFI 边界 Win64 thunk 方案、平台抽象与运行时模块（kernel32/ntdll/ws2_32、UTF-16↔UTF-8、LF 字节输出、路径/时间/进程/线程/网络差异）、**SSH→Windows 真机验证设计**（`hydrogen run/test --remote`、`tests/tools/remote_run.py`、OpenSSH 密钥/agent + `BatchMode=yes`、PowerShell stdin 脚本 + 文件捕获 `stdout.bin`/`stderr.bin`/`rc.txt`、超时/清理/诊断/安全约束/实施阶段 R0–R5）、Windows W0–W5 实施计划与三平台测试矩阵
- `docs/ROADMAP.md` 更新未来 1.0 章节并链接上述设计；`README.md` 增加规划入口与文档链接；当前仍为 0.5.0-dev 预开发，不提前发布 1.0
- **计划边界（用户确认）**：H 只是编程语言；OS/内核/UEFI/引导/驱动/用户态项目**不纳入 H 的 1.0 计划**（不作为交付物、里程碑或验收）；H 仅提供系统编程语言能力（unsafe/裸指针/volatile/布局/原子/内联汇编/naked/调用约定/`no_std` 风格 core 等）；社区或第三方基于 H 构建的系统项目属于独立项目
- **应用与游戏开发纳入 1.0（用户确认）**：`docs/1.0_PLAN.md` 新增 §11 应用与游戏 profile——窗口/键鼠输入、2D 软件画布/精灵/位图字体、PNG/BMP/WAV 资源与 PNG 截图、音频基础、游戏循环、无头渲染测试、示例小游戏（贪吃蛇/俄罗斯方块/乒乓球）；`docs/CROSS_PLATFORM.md` 新增 §5.3 图形/窗口/输入/音频后端（Linux X11/ALSA via FFI、Windows User32/GDI32/WinMM、所有目标无头帧缓冲；SSH Session 0 只验无头渲染/逻辑，真实窗口/音频在交互桌面手动验证）与 Windows W5、测试矩阵/里程碑/风险更新；3D/引擎/着色器/物理/主机与移动游戏平台属 1.x


### Added — 游戏/应用 profile（Linux/ARM64，纯 H 库 `stdlib/gfx/`）

- 纯 H 库（无编译器改动）：`canvas.hydro`（RGBA8888 `Canvas` value 操作 + `GfxCmd` 保留命令与光栅器 `gfx_render`/`gfx_render_hash`）、`color.hydro`、`font.hydro`+生成 `font_data.hydro`（8x8 ASCII 32..126 + UTF-8 占位）、`image.hydro`、`zlib.hydro`（inflate stored/fixed/dynamic + CRC32/Adler32 + stored compressor）、`png.hydro`（编码 RGBA/RGB stored；解码 ct 0/2/3/4/6 深度 8、非隔行、5 种过滤、多 IDAT、CRC/Adler 校验；大小/像素/内存上限与清晰错误）、`bmp.hydro`（8 调色板/24/32 编解码、top-down/bottom-up）、`wav.hydro`（PCM16 单/双声道、chunk 解析与边界）、`input.hydro`（键/鼠标/滚轮/退出、帧脚本解析、边沿检测）、`headless.hydro`（checkpoint/帧捕获/16 位哈希）、`bytes.hydro`/`bytes_data.hydro`/`assets.hydro`/`gfx.hydro`、`x11.hydro` + `x11_min.h`（FFI：XOpenDisplay/XCreateSimpleWindow/XMapWindow/XNextEvent/XLookupString/WM_DELETE_WINDOW 等；无 DISPLAY 清晰错误；呈现以 Rect/Line/Point 回退）。
- 示例：`examples/games/snake.hydro`、`tetris.hydro`、`pong.hydro`（`--headless`/`--interactive`、`--frames/--checkpoints/--out/--script/--seed/--fps`，确定性帧哈希输出）；`game_common.hydro`。
- 测试：`tests/run/game_{canvas,codecs,input,headless}.hydro` + golden（run_tests **410**）；`tests/games/run_game_tests.py` **38 项**（资源/编码交叉核对 PNG/BMP/WAV、示例脚本化像素哈希 golden、determinism、arg 错误、X11 编译与合成事件解码、x11 无 DISPLAY 错误；约 8s）；`tests/games/assets/` 28 个测试资源（Python 生成脚本 `make_assets.py` 入库）；X11 模块编译 `--include stdlib/gfx/x11_min.h --link X11` 通过。
- 文档：`docs/GAME_DEV.md`（API 参考、颜色/画布/字体、格式与限制、输入脚本、无头/X11 构建运行、交互桌面检查清单、游戏循环示例、性能说明、1.x）。
- 限制：bump allocator 不回收；无音频设备输出（ALSA/WinMM 为 L1/W5 待做）；XImage blit 需 C FFI >8 参数（当前回退；`XCreateImage/XPutImage` 暂不可调用）；PNG 仅 8 位非隔行/编码 stored；WAV 仅 PCM16；真实窗口/输入/音频未在桌面环境验证（本机无 DISPLAY）。
- 附带发现并修复 ARM64 大立即数减法错误（见上述 Fixed 条）。

### Fixed — x86-64 聚合实参过度克隆（O(n²) 内存）

- x64 代码生成在函数/方法/闭包调用边界对每个聚合实参调用深克隆（ARM64 不克隆实参）；递归传递数组实参时按调用次数复制整数组，如 70,000 元素数组递归/join 发生 OOM（`game_codecs` 在 x64 语料被信号杀死）。现移除调用边界克隆：参数与 self 只读，值语义由 let/赋值/return/聚合字面量/闭包捕获/`?`/可变更新等所有权边界克隆保证；`game_codecs` 在 x64 语料通过（匹配 129/157），新增 `tests/x64/recursive_array_args.hydro` 回归（30,000 元素数组递归 30,000 次，修正前 ~7GB/被杀）；x64 套件 **139/139**、语料 **157 = 129/28/0**。
### Added — x86-64 Linux 原生后端阶段三 e：C/C++ FFI（`extern "C"`）与动态 ELF64

- 动态 ELF64 构建器（`src/x64.*`）：`Asm::buildDynamicElf()` 生成非 PIE `ET_EXEC`、6 个 program header（`PT_PHDR`/`PT_INTERP=/lib64/ld-linux-x86-64.so.2`/R|X `PT_LOAD`/R|W `PT_LOAD`/`PT_DYNAMIC`/`PT_GNU_STACK`）、GOT、`.dynstr`/`.dynsym`（STB_GLOBAL/STT_FUNC/SHN_UNDEF）、`DT_HASH`、`.rela.plt`（`R_X86_64_JUMP_SLOT`）、`DT_NEEDED`/`DT_RUNPATH`、`DT_PLTGOT/PLTRELSZ/PLTREL/JMPREL` 与 eager binding（`DF_BIND_NOW`/`DF_1_NOW`/`DT_BIND_NOW`，无需 lazy resolver）；PLT stub `jmp [rip+got]` 16 字节 + `Asm::jmpIndirect`；无 `extern` 程序仍走原静态路径（`hello` 输出 SHA 不变、无 PT_INTERP）。
- DSO 解析/校验复用共享 `native_ffi` 代码（`--include` 头文件 ABI 推断/签名校验、`--ffi-abi` 覆盖、`--link` 标准库映射/用户路径、`.dynsym` 符号校验、SONAME→DT_NEEDED、库目录→DT_RUNPATH）；`src/native_ffi.cpp` 增加 x86-64 标准库目录搜索。
- SysV AMD64 代码生成：int/ptr 参数 RDI…R9，Float XMM0..7（独立计数），超出部分按源顺序压栈（16 字节对齐；**>6 整数 / >8 浮点参数可用**，优于 ARM64 当前 >8 拒绝）；返回 RAX/XMM0；Int s32 符号扩展/u32/bool 零扩展/s64/raw，Bool 低 32 位判断，CStr NULL→空串，String 参数经 `h_rt_str_to_cstr`（NUL 结尾）；`--link m`/libc 调用可运行；`h_ffi_entry` 保存 ld.so 的 glibc TCB FS，`h_rt_ffi_enter/leave` 在 C 调用前后切换 FS 使 glibc TLS/errno 正常且 H 主线程保持 FS=0；Windows 目标 FFI 仍明确拒绝（不生成 `.exe`）。
- 测试：`tests/x64/unsupported/extern.*` 转正（`extern.hydro` abs(-3)=3）；系统 libc/libm 夹具 `ffi_libc`/`ffi_float`/`ffi_string`/`ffi_abi_override`；`tests/x64/ffi/` 含手写汇编 DSO + 已提交 x86-64 `libhffi_dso.so`/`libhffi_dso_nosoname.so`、头文件 ABI 全类型组合、6/10 整数、9 双精度、7 整数+9 双精度混合栈参数、Bool 截断、String 往返、`--ffi-abi` 覆盖、缺符号/签名不匹配负例；`run_x64_tests.py` 支持 `.flags`、独立解析动态 ELF（PT_INTERP/PT_DYNAMIC/NEEDED/RUNPATH/eager 标志/GOT/relocs/.dynsym）与 14 项 FFI 检查；语料解锁 `ffi_demo`；无 x86-64 sysroot 时动态执行跳过并注明（本机 `/tmp/x64tools/x86root` 提供 Debian amd64 libc；不入库）。
- 计数（合并 main 后）：`tests/x64/run_x64_tests.py` **230 passed**（194 正向/panic + 1 unsupported + 14 FFI 检查 + 21 CLI/ELF）；语料 **182 = 172 匹配 / 10 不支持 / 0 失败**；`run_tests` 513、golden 349/349、windows 本地 174、stability 44、sanitizer 通过（分支 x64 190/190）。
- 顺带修复 `tests/x64/threads_shared.hydro` 竞态（join 后再观测 is_closed，golden 不变）。
- 限制：FFI 仅主线程安全；不运行 `__libc_start_main`/atexit/stdio flush；无 C `float`/`long double`/`__int128`/结构体按值/回调/数据重定位/可变参数 AL；非 PIE；`.dynsym` 仅函数导入；真实 x86-64 裸机与 Windows 未验证。

### Added — x86-64 后端：`Box<T>`/递归类型、`dyn Trait` 特征对象、Int 范围与结构体模式

- 全部在 `src/x64_codegen.cpp`（无新运行时标签；Box/dyn/模式代码在 Linux ELF 与 Windows PE 均可用）：`Box<T>` 8 字节堆单元 `[payload]`、`Box::new`（拥有并深克隆聚合）/`get`（返回克隆）/`set`（深克隆后写回）、`needsClone`/clone/eq/format 辅助、`typeKey` `B[...]`、递归 struct/enum 经 Box（Option<Box<Node>>、Box<Option<Box<Tree>>>）终止检查、`Box<T>` 的 trait impl（如 `Show for Box<T>`）与用户 `struct Box<T>` 遮蔽。
- `dyn Trait`：对象 `[vtable, payload]`，vtable `[type id, clone, eq, str, methods...]`；期望类型驱动强制转换（Float 位/聚合深克隆）；`emitDynMethodCall` 复用标准 x64 暂存 ABI（>6 整数/>8 浮点、Float 返回、默认方法、多 trait、泛型 `T: Trait` 以 dyn 实例化、Float 接收者转发 thunk）；`h_dyn_identity`/`h_dyn_clone`/`h_dyn_eq`（不同类型 id → false；同 id 无 eq thunk → panic `cannot compare trait objects: concrete payload type is not equality-comparable`，exit 101）/`h_dyn_str`（`<unprintable>`）；深克隆值语义覆盖赋值/返回/容器/`Box<dyn>`/嵌套 dyn；动态相等/格式化/可打印性镜像 ARM64。
- 模式：`emitPatternMatch` 支持 Int 范围模式（有符号区间/开闭端点/反向与空区间由 sema 诊断）与结构体模式（字段提取顺序、`..` 省略？按 sema 归一化字段、嵌套/guard/or/if let/while let 复用原 match 路径）。
- 测试：解锁 9 个语料夹具（box_recursive_lists/trees、box_value_semantics、dyn_trait_basic/value_semantics/advanced/eq_panic、match_range_patterns、match_struct_patterns）；新增 5 个 x64 夹具（box_edge_cases、box_shadow_struct、dyn_trait_containers、match_range_edges、match_struct_edges）与 9 个复制的 ARM64 golden；`tests/x64` **230/0**（194 正向/panic + 1 unsupported + 14 FFI + 21 CLI/ELF）；语料 **182 = 172 匹配 / 10 不支持 / 0 失败**（剩迭代器 4 + 关联类型/泛型 trait 方法 3）；stability 44、windows 本地 174、sanitizer 通过（分支 186/186）。
- 限制：值语义克隆在拥有位置无条件执行（fresh 表达式也克隆，常量因子开销）；`dyn` 不同具体类型直接 false 不 panic；bump 分配不回收；范围模式不支持裸 `..`；真实 x86-64/Windows 运行未验。

### Added — ARM64 关联类型与泛型 trait 方法（投影类型、泛型 impl、方法级类型参数）

- 关联类型：trait 内 `type Item;` / `type Item: Show;`（多个、可带 bound）；impl 内 `type Item = Type;`（绑定可用 `Self`、impl 泛型、其他关联类型；检查 bound 与递归环）。投影类型 `Self::Item`、`T::Item`（要求 `T: Trait` bound）、具体 `Wrap::Item`/`Boxed<Int>::Item`、嵌套 `T::Inner::Item`、限定 `<T as Container>::Item`，可用在方法参数/返回/方法体、默认方法、struct/enum 字段、函数签名、类型别名、局部注解、泛型实参（Option/Array/Box 等）与投影值上的 bound 方法调用。
- 规范化与推断：具体基投影按 impl 绑定+类型实参递归归一；符号投影保留到单态化，native codegen 的 `concrete()` 泛型代换后再归一；`unify`/可赋值/相等先归一（具体 `T::Item` 等于 impl 绑定类型）；调用点与期望类型推断；多处 impl 同名投影歧义报错并建议限定语法；声明顺序无关的注册后归一 pass。
- 泛型 trait 方法：声明 `fn map<U: Show>(self, ...) -> ...`、impl 覆盖、默认方法体（按 Self/U 抽象检查、按 impl 克隆实体化）、方法级类型参数 bound、调用推断、impl 匹配（类型参数个数、保留 bound、归一签名）；静态分派，method 键含 impl 类型实参与方法类型实参；dyn Trait 仍拒绝泛型方法（对象安全消息更新为 `... method 'm' is generic; a trait object cannot dispatch to a generic method`）与关联类型（`... trait declares associated type 'Item'; associated types are not supported in trait objects`）。
- 诊断：缺失/重复/未知关联类型、bound 不满足、签名不匹配、未约束/无 impl/歧义投影、递归关联类型、限定 bound 违反、泛型 trait 方法类型参数个数/缺失 bound/调用不匹配/无法推断等；LSP：关联类型声明/impl 绑定/投影 hover+definition、trait hover 列出关联类型、具体+泛型接收者的 trait 方法 hover/definition（13 LSP 测试通过）；SPEC 新 §7.2 + 对象安全重写/§13 同步。
- 测试：+3 run（assoc_types_basic/assoc_types_generic/generic_trait_methods）、+12 compile_fail、fmt messy 覆盖；`run_tests` **450**、golden **349/349**、x64 套件 **230/0**、语料 **182 = 172 匹配 / 10 不支持 / 0 失败**（3 个新 run 夹具 x64 不支持）；stability 44、sanitizer 通过。
- x64：整 trait 级前置拒绝 `x64 backend: associated types in traits are not supported by the x64 backend yet` / `... generic trait methods are not supported by the x64 backend yet`（Linux 与 Windows 目标，不生成代码）。
- 限制：仅静态分派（含关联类型/泛型方法的 trait 不对象安全）；泛型 trait 参数（`trait T<X>`）、关联类型默认值、`where` 子句/关联类型相等约束、supertrait、显式类型实参（turbofish）未实现；用户自定义 Iterator/IntoIterator 协议仍需可变接收者与 for 协议集成（后续）；fmt 对限定语法 `<T as Trait>::Item` 输出 `Option << T as Trait >::Item >`（合法且幂等，仅排版）；LSP 无关联类型补全。

### Added — 游戏音效：纯 H 混音器 + ALSA FFI 后端 + 游戏 `--audio`

- `stdlib/gfx/audio.hydro`（纯 H，整数 Q15）：`AudioClip`（PCM16 交织；`gfx_audio_clip_from_wav`/`load_wav`、`tone`/`beep`/`noise`/`notes` 合成 + 256 项正弦表 + 线性淡入淡出）、`AudioVoice`（位置 Q16.16、25–400% 最近邻变调/源采样率转换、音量/声像/循环/淡入淡出）、`AudioMixer`（`render(clips, frames)` → 饱和混音立体声交织 PCM16，clips 只读借用、voices 原地推进、无逐帧拷贝）、`AudioSoftSink`（确定性录制/哈希）；10 秒 3 声部渲染 53 ms。
- `stdlib/gfx/alsa.hydro` + `alsa_min.h`：`extern "C"` `snd_pcm_open/snd_pcm_set_params/snd_pcm_writei/snd_pcm_recover/snd_pcm_drain/snd_pcm_close/snd_strerror`；`AlsaOut`（`open`/`open_default`/`write`/`write_bytes`/`drain`/`close`/`strerror`）；`--link asound` 直接解析系统 `libasound.so.2`（无需改编译器）；无设备时清晰 Err（不 panic），`null` 插件完整走通 open→set_params→writei→drain→close；写路径用 malloc 缓冲 + memset 字节填充避免每次 String 分配。
- `stdlib/gfx/cptr.hydro`：共享 `malloc/free/memset/memcpy/memmove` extern（x11.hydro 与 alsa.hydro 共用；消除重复 extern 定义）。
- 示例集成：`examples/games/game_common.hydro` 新增 `--audio`/`--audio-device NAME`、`GameAudio` 与 7 个生成音效（`GAME_SFX_*`）；snake/tetris/pong 在 `--audio` 下播放吃/转/消行/球拍/得分/胜负音效；**默认静音、所有既有 stdout/PNG/像素哈希逐字节不变**；`--headless --audio` 输出确定性 `audio frames=N hash=<16hex>`；交互模式按帧时长 pump。示例构建现需 `--include x11_min.h --include alsa_min.h --link X11 --link asound`。
- 测试：`tests/games/audio_selftest.hydro` + golden、`alsa_selftest.hydro`；`tests/games/run_game_tests.py` **38 项**（混音确定性/音量/声像/削波/循环/淡入淡出/变调、WAV→混音、软 sink、ALSA 编译与 null 往返/错误、三示例 `--audio --audio-device null` 无音频输出变化、CLI/设备错误）；新增 `tests/run/game_audio.hydro` + golden（`run_tests` **432**、golden **349/349**、x64 套件 **230/0**、语料 **182 = 172 匹配 / 10 不支持 / 0 失败**——`game_audio` 在 x64 亦匹配）；`docs/GAME_DEV.md` 新增 §8 音频（API/后端/手动桌面试听清单/限制）。无编译器源码改动。
- 限制/未验证：本机无可用扬声器（`default` 设备缺失 → 清晰错误；`null` 插件/编译链接已验），真实音频输出需交互桌面手动试听；Windows WinMM 属 W5；仅最近邻重采样/线性淡入淡出（循环声部忽略 fade_out）；无硬件混音/设备枚举/xrun 统计；bump 分配器不回收（`--audio` 30fps 约 38 KB/帧）。

### Added — x86-64 Linux 原生后端阶段三 e：TCP/DNS/IPv6 网络

- 运行时（`src/x64_runtime.cpp` 新增 `emitX64NetRuntime`，仅在 Linux 目标发射）：纯系统调用（socket/connect/bind/listen/accept/sendto/recvfrom/setsockopt/ppoll/openat/read/close/getrandom/clock_gettime/getpid）；`tcp_connect`/`tcp_listen`/`tcp_accept`/`tcp_read`/`tcp_write`/`tcp_close` 语义/错误文本与 ARM64 逐字节一致：端口校验、listen 0.0.0.0 + SO_REUSEADDR + backlog 128、read 默认 4096/1 MiB 上限/EINTR 重试/EOF `Ok("")`、write MSG_NOSIGNAL 循环、connect 规范化与分类（IPv4/IPv6 字面量、`[..]`、localhost 候选 [127.0.0.1, ::1]、主机名）、/etc/hosts 扫描、DNS 配置（/proc/self/environ 的 `H_RESOLV_CONF`/`H_DNS_PORT` 测试钩子、/etc/resolv.conf 解析、默认 127.0.0.1 与 8.8.8.8）、connected-UDP + ppoll 1 s 超时 ×2 尝试 ×4 次接收、短包/错 ID 丢弃、TC→DNS-over-TCP（2 字节 framing + SO_RCVTIMEO）、压缩名（16 跳/255 字节）、CNAME 链 ≤8、A 后 AAAA、NXDOMAIN 停止、errno→glibc 文本表。
- 代码生成（`src/x64_codegen.cpp`）：六个 `tcp_*` 内建在 `evalBuiltinCall` 接入（参数求值顺序同 ARM64）；Windows 目标逐项明确报 `... not supported by the x86_64-windows target yet (planned for W3)`，且不发射任何 Linux 网络辅助代码到 PE。
- 测试：移除 `tests/x64/unsupported/tcp.*`；新增 `tcp.hydro` + 14 个网络夹具（loopback/bulk/peer_closed/errors/numeric_hosts/resolv_missing/resolv_empty/dns_a/dns_cname/dns_multi/dns_tc/dns_retry/dns_v6/dns_errors）与 `.env`/`.dns` 环境注入；`tests/x64/run_x64_tests.py` 增加回环 `MockDnsServer`（UDP+TCP 同端口：A、大小写/尾点、CNAME、两跳 CNAME、TC→TCP、错 ID 重试、AAAA ::1、NXDOMAIN、截断应答）与端口 39311–39322 串行夹具。x64 套件 **230 passed, 0 failed**（194 正向/panic + 1 unsupported + 21 CLI/ELF）；语料 182 = 172 匹配 / 10 不支持 / 0 失败（无 TCP 语料夹具）；`run_tests` 428、golden 349/349、stability 44、Windows 本地 174、sanitizer 通过（分支 x64 152/152；合并后复测见 docs/X64_BACKEND.md §18）。
- 兼容性发现：ARM64 `tcp_connect` 从未清零候选数组 `kOffCands`，同一进程多次 connect 会累积陈旧候选（16 个后丢弃新候选），导致后续解析结果依赖历史；x64 每次 connect 重置候选（参考语义，单次连接/新状态逐字节一致）；随后已在 ARM64 `h_rt_tcp_connect` 入口清零 `ws+kOffCands` 修复（见 Fixed 条）。另两者都保留 ARM64 的数字判定 quirk（`999.1.1.1` 等因含 `.` 视为主机名）。
- 限制：`tcp_listen` 仅 IPv4 0.0.0.0；IPv6 仅客户端连接；无 TLS/search 域/DNS 缓存；单次 recvfrom；Windows/Winsock 属 W3。

### Added — ARM64 迭代器协议（`Iterator<T>`、惰性适配器、`for x in it`）

- 新 `TypeKind::Iterator` 与预注册内建类型 `Iterator<T>`（前导，保留名）：8 字节堆状态机节点 `[next_fn, clone_fn, state...]`，按迭代器种类与具体元素类型发射专用 next/clone 辅助函数（Array/Range/String/Map/Filter/FilterMap/Take/Skip/Zip/Enumerate/Chain/Rev）。
- 源：`Array.iter()/into_iter()`（快照）、`String.iter()/into_iter()`（字节→1 字节 String）、`(a..b)`/`(a..=b)` 的 `.iter()/into_iter()`、`Map.iter()/into_iter()`→`Iterator<IterPair<K,V>>`、`Map.keys_iter()/values_iter()`；`Iterator.into_iter()` 返回快照。
- 惰性适配器：`map`/`filter`/`filter_map`/`take`/`skip`/`zip`/`enumerate`/`chain`（`rev` 为急切：收集-反转-返回数组迭代器）；`take(0)` 不拉取、take/skip 不过度消费、zip 最短、enumerate 0 基、chain 先左后右。
- 消费：`next`→`Option<T>`、`collect`→`Array<T>`、`count`、`any`/`all`/`find`（短路不多拉取）、`fold`/`reduce`、`last`、`nth`（负/OOB→None）。
- 内建结构体 `IterPair<A,B>{first,second}`（zip/Map.iter）与 `Indexed<T>{index,value}`（enumerate），支持字段访问/字面量/结构体模式/克隆/相等/str；`Iterator<T>` 可用于局部/字段/数组/Map/Option/Result/参数返回/泛型（含 trait 约束）/闭包捕获（只读快照），并像 `Box<T>` 一样断开值递归环；`for` 仍不接受用户 struct/enum。
- 值语义：每次复制（let/赋值/for/适配器）深克隆为独立快照；`next()` 只在可变 place 原地推进（var 变量/字段/元素），不可变变量与临时值编译错误（`cannot mutate receiver of mutating method 'next'...`）。
- 测试：+4 run（iterators_core/iterators_consumers/iterators_for_control/iterators_semantics）、+10 compile_fail（非可迭代 for、不可变/临时 next、适配器类型、非 bool filter、未知方法、非迭代器 zip、chain 类型不匹配、collect 期望类型、Iterator 元数）、fmt messy 覆盖；`run_tests` **428**、golden **349/349**、x64 套件 **230/0**、语料 **166 = 159/7/0**（4 个 iterator run 夹具在 x64 计为不支持）；LSP 方法 hover；SPEC 新 §8.1。
- 限制：不支持用户自定义 `Iterator`/`IntoIterator` trait（缺关联类型/泛型 trait 方法/mutating 接收者；由内建状态机覆盖，已在 SPEC 说明）；`rev` 急切；无 `sum/min/max/flat_map/peekable/step_by/take_while/skip_while`；`collect` 仅 `Array<T>`；Iterator 不可相等/格式化/Map 键/dyn 载荷；bump 分配不回收；LSP 无定义跳转（内建无源码声明点）。
- 未解决：无（所有列出的验证均通过）。

### Added — x86-64 Linux 原生后端阶段三 e：线程/JoinHandle、Channel/TLS、panic 传播与 `test` 模式

- 运行时（`src/x64_runtime.*`）：裸 `clone`(56)+`mmap`(9) 每线程 1 MiB 栈+`futex`(202)+`exit`(60)/`exit_group`(231)；线程身份走 FS base（`arch_prctl(ARCH_SET_FS)`/`CLONE_SETTLS`；worker FS=`ThreadState*`，主线程 `_start` 清 0）；`h_rt_panic` 线程感知（主线程原路径，worker 记录 error+done futex 唤醒并 `exit(60)`）；`h_rt_alloc` 经 `xchg` 自旋锁线程安全；`h_rt_thread_spawn`（closure ABI：R10=env=closure+8、RAX 调用；失败 panic `failed to create thread`）、`h_rt_thread_join_capture`（futex 等待 + 取出 error，二次 join 返回 0）、`h_rt_thread_join`（在调用者上重新 panic，主线程 exit 101）、嵌套 spawn/join；`h_rt_channel_*`（无界/有界 FIFO 链表、`send`/`recv` 阻塞、`try_send` 0/1、`try_recv` Option、`len`/`is_empty`/`is_closed`/`close` 唤醒全部；panic 文本与 ARM64 逐字节一致；`xchg` 新增 `Asm::xchg(Mem, reg)`）。
- 代码生成（`src/x64_codegen.cpp`、`src/main.cpp`）：`Channel<T>`/`JoinHandle<T>` 类型、`spawn`/`channel`/`channel_bounded` 内建、Channel 与 JoinHandle 方法/内建、Float/聚合/闭包值语义（经 `h_clone_T`/回调克隆）；`test` 模式 `generate(testMode=true)`（每 test 发射 `h_test_<index>`，`h_main` 用 spawn/join_capture 运行并输出 `test <name> ... ok`/`FAILED: <msg>`/`<passed> passed, <failed> failed`/`no tests found`，退出码与 ARM64 逐字节一致）；`hydrogen test --target=x86_64-linux` 可用；Windows 目标继续拒绝 `test` 模式（明确诊断）且不发射线程运行时（`spawn`/`Channel`/`JoinHandle` 清晰 `x86_64-windows target yet` 诊断）。
- 测试：`tests/x64` **158 passed, 0 failed**（134 正向/panic + 3 unsupported + 21 CLI/ELF；原 `channel.hydro`/`thread_handle.hydro` 负例转正，新增 threads/thread_panic/thread_panic_join/threads_shared/channel_basic/channel_bounded/channel_bounded_capacity_panic/channel_closed_panic/unbounded_channel_try_send/bounded_channel_* 等 17 夹具与 `channel_values` 克隆语义、`tests/x64/test_blocks/{core,fail,panic,empty}` 与 5 项 test-mode CLI 检查）；跨目标语料 **157 = 172 匹配 / 10 不支持 / 0 失败**（解锁 18 个 Channel/线程用例；剩余 Box 3、dyn Trait 4、ffi_demo、range/struct 模式 2）；`tests/run_tests.py` 410、`native_diff` 271/271、stability 44、windows 本地 174、sanitizer（分支 x64 157/157）通过；合并 main 后复测（含聚合实参共享）全绿。
- 限制：固定 1 MiB 栈无 guard page；无线程 detach/取消/超时/select；bump 分配器不回收（线程栈/队列节点不释放）；单 `seq` futex 字惊群无害；无真实 x86-64 裸机验证（qemu-x86_64-static；WSL/Windows 待主机开机）。

### Added — x86-64 Linux 原生后端阶段三 e：IO/时间/进程/环境与 JSON

- 运行时（`src/x64_runtime.*`）：`read_file`/`write_file`（openat/read/write/close，EISDIR→Ok("")、部分写/EINTR、错误文本与 ARM64 一致）、`env`、`read_line`（stdin，去 `\n` 留 `\r`，EOF/剩余、嵌入 NUL）、`now_ms`/`monotonic_ms`/`clock`/`sleep_ms`（nanosleep/EINTR）、`exec`（pipe2+clone(SIGCHLD)+dup3+PATH 搜索+ENOEXEC `/bin/sh` 回退+wait4；退出码/信号/错误文本对齐）、`h_rt_realloc`、`h_rt_init_env`；`Json` 运行时（16 字节 `[tag,payload]` 不可变节点；构造器/解析（转义、`\uXXXX` 代理对、严格数字、深度>512、重复键 last-wins、精确 `JSON parse error at byte <pos>: ...`）/序列化/pretty/最短往返浮点/结构相等/访问器）。
- 代码生成（`src/x64_codegen.cpp`）：全部 IO/时间/进程/环境 builtin、`Json` 类型与方法、相等/格式化（含 struct/enum/Option/Result/Array/Map 内 Json）、`?`/match/unwrap/str/print 集成；无性能退化回归。
- 测试：x64 套件 **138 passed, 0 failed**（116 正向/panic + 5 unsupported + 17 CLI/ELF；`io`/`json_value` 转正，新增 io/sys_builtins/runtime_io_edges/clock_epoch/json_builtins/json_shortest_float/json_types/json_parse_errors 夹具，unsupported 新增 tcp）；跨目标审计分支上 145 = 124 匹配 / 21 不支持（解锁 io、json_builtins、sys_builtins、clock_epoch、json_shortest_float、runtime_io_edges +6）；真实 x86-64 WSL：x64 116/116、run+probes 109/109 支持项；sanitizer 通过（x64 138/138）。合并 main 后：run_tests **402**、golden **267/267**、x64 **138/138**、语料 **153 = 125 匹配 / 28 不支持 / 0 失败**。
- 限制：x64 仍不支持 Channel/线程/JoinHandle、TCP/DNS、FFI、`test` 模式、自定义比较器、Box/dyn/range/struct 模式代码生成（清晰 `x64 backend:` 诊断）；`Json` 共享运行时在 Windows 目标可用，IO/时间/进程 builtin 在 Windows 目标明确报“planned for W1”（不会生成 Linux syscall PE）。

### Added — ARM64 `dyn Trait` 特征对象（vtable 动态分发）

- `dyn Trait` 类型与期望类型驱动的强制转换（要求具体类型实现该 trait；`let d = x` 需显式类型标注；跨 trait 拒绝）；解析期预注册 trait 名，字段/别名可前向引用 `dyn Trait`。
- 堆对象 cell `[vtable, payload]` + 每转换点 vtable（type id、clone、eq、str thunk + 按 trait 声明顺序的方法槽）；动态分发支持默认方法/多 trait/`Float` 接收者/>8 参数/泛型 `T: Trait` 以 `dyn Trait` 实例化。
- 值语义深克隆（let/赋值/实参/返回/字段/枚举负载/数组/Map/闭包捕获/const/`Box<dyn>` get/set）；`==`/`!=` 仅限同一 `dyn Trait` 类型（不同具体类型 id 不相等；同类型不可比较负载受控 panic `cannot compare trait objects: ...`）；格式化经 vtable（不可打印 `<unprintable>`）。
- 对象安全/诊断：泛型 trait、泛型 trait 方法、无 self 方法、关联类型；`dyn Trait` 时参数/返回含 `Self`、trait 名作类型、trait 静态调用、trait 对象上固有/其他 trait/可变方法、顺序比较；LSP：`dyn`/trait 方法 hover 与 definition。
- 测试：+4 run（dyn_trait_basic/value_semantics/advanced/eq_panic）、+12 compile_fail、fmt 覆盖、SPEC §7.1；`run_tests.py` **402 passed, 0 failed**；golden **267/267**；x64 **138/0**；语料 **153 = 125/28/0**（4 个 dyn run 夹具在 x64 计为不支持）；sanitizer 通过（x64 130/130 时点，后合并仍通过）。

### Added — Windows W0 + PE64 元数据加固（在真实 Windows 验证）

- `--target=x86_64-windows`（别名 `x86-64-windows`/`x64-windows`/`win64`）生成 PE32+ 控制台 EXE：`src/x64_win.cpp` 的 `Asm::buildPe64()`、Win64 运行时边界（`h_rt_write`=GetStdHandle+WriteFile、`h_rt_exit`=ExitProcess、`h_rt_alloc`=VirtualAlloc bump、入口 `h_entry`），其余运行时复用现有 x64 运行时；`tests/windows/` 9 夹具 + golden；本地结构/CLI 测试 140 项（元数据加固后 158→174 项，含 `json` 夹具）。
- 真实 Windows 11 主机 `win` 验证（2026-12-19，用户已将 `F:\H` 设为 360 信任区，测试目录 `F:/H/hydrogen-remote`；不关闭/绕过安全软件）：`tests/windows` 全部 142 项通过（hello/panic 101/assert/exit 7/eprintln/UTF-8/空/纯语言/196 KiB 大输出）；`tests/x64`（除 `args`）**106/106** 通过并与 Linux golden 逐字节一致；`remote_run.py` 自测 22 项（含 Windows 传输与 PE64 导入冒烟）。
- PE 元数据加固（`src/pe64.*`）：确定性 PE CheckSum（16 位折叠和 + 文件长度，写入 `opt+64`）；默认生成 `.rsrc` 章节（RT_VERSION id 1：VS_VERSION_INFO 1.0.0.0 + 字符串；RT_MANIFEST id 1：asInvoker/uiAccess=false/supportedOS Win7–11/dpiAware/longPathAware 清单）；`Options::addDefaultResources`/`computeChecksum`/版本四元组可配置；资源目录树/校验和可独立解析验证。`make test-pe64` **1082 C++ / 3802 Python / 10 夹具**；`pe_checksum`/资源树/清单/toggle/确定性测试；PE 自测含 6→10 golden（旧夹具关闭资源以保持字节稳定）。
- 合并后 Windows 目标：共享 `Json` 运行时可用（`tests/windows/json.hydro`）；IO/时间/进程 builtin 明确拒绝（W1 待做）；`tests/tools/x64_pe_test.cpp` 60 项、`run_windows_tests.py` 本地 **174 passed**（含 `json.hydro` 夹具）；真实 Windows 复验待主机开机（PE 加固与 JSON 夹具在真机上待验）。

### Added — Windows W1：args/stdin/env/文件/时间/exec（KERNEL32+SHELL32，真实 Windows 验证）

- 运行时（`src/x64_runtime.cpp`）：`emitX64IoRuntime` 拆分为共享可移植助手（`h_rt_realloc`、`h_rt_io_make_block/_err1/_err2/_err_num/_to_cstr`）+ Windows 专用 `emitX64WinIoRuntime`（UTF-16 助手/args/文件+env/时间/exec）；`h_rt_build_args` 在 Windows 调 `h_rt_win_init_args`。拆分后 PE 与拆分前逐字节一致（5 夹具）且行为一致。
- `args()`：GetCommandLineW + SHELL32 `CommandLineToArgvW` + LocalFree；WideCharToMultiByte(CP_UTF8) 逐参数（空参数保留为 1 字节 NUL）→ `h_argc/h_argv`；覆盖空格、空参数、内嵌引号、反斜杠+引号、尾部反斜杠、BMP Unicode/emoji。
- `read_line`：GetStdHandle(STD_INPUT_HANDLE)+ReadFile 字节循环；去 `\n`、保留 `\r`；EOF 有残留字节→Some(partial) 否则 None；读错误→None（Linux 语义）。
- `env`：GetEnvironmentVariableW（长度查询+读取）UTF-16→UTF-8；缺失→None、存在但空→Some("")；Win32 名称大小写不敏感。
- `read_file`/`write_file`：UTF-8 路径→UTF-16→CreateFileW；读经 GetFileAttributesW（目录→Ok("")、缺失→`cannot open file: <p>`）+ ReadFile 循环/倍增缓冲/CloseHandle、保留嵌入 NUL；写 CREATE_ALWAYS 截断 + WriteFile 循环 + CloseHandle 检查；错误文本与 Linux 逐字节一致（`failed to read file: <p>`/`cannot open file for writing: <p>`/`failed to write file: <p>`）。
- 时间：`now_ms`=GetSystemTimeAsFileTime−116444736000000000 /10000（Unix 毫秒）；`monotonic_ms`=QPC*1000/QPF（整数拆分防溢出）；`clock()`=QPC 纳秒自首次调用（Linux/ARM64 语义）；`sleep_ms`：ms<=0 立即，否则 Sleep(DWORD)。
- `exec`：MS-C 运行时风格引号拼命令行→UTF-16；CreatePipe(继承)+SetHandleInformation(read,0)+DuplicateHandle(当前进程) 继承 stdin/stderr 副本 + STARTUPINFOW{STARTF_USESTDHANDLES} + CreateProcessW + ReadFile 到 EOF（倍增缓冲）+ WaitForSingleObject(INFINITE) + GetExitCodeProcess + 关闭全部句柄；退出 0→Ok(stdout)，非零→`command failed with exit code <无符号 32 位 N>`；CreateProcessW 失败→127（Linux 候选搜索语义）；CreatePipe 失败→`pipe: failed`。覆盖 `cmd /c echo`、参数、退出 0/3、缺失命令、`exec(".",[])`、stdout/stderr 分流、子进程继承 stdin、500 行输出。
- 导入：KERNEL32.dll 24 个函数（ExitProcess/WriteFile/GetStdHandle/VirtualAlloc/ReadFile/CreateFileW/CloseHandle/GetFileAttributesW/GetCommandLineW/LocalFree/WideCharToMultiByte/MultiByteToWideChar/GetEnvironmentVariableW/GetSystemTimeAsFileTime/QueryPerformanceCounter/QueryPerformanceFrequency/Sleep/CreateProcessW/CreatePipe/SetHandleInformation/DuplicateHandle/GetCurrentProcess/WaitForSingleObject/GetExitCodeProcess）+ SHELL32.dll `CommandLineToArgvW`；2 个 DLL 描述符 + 终止符（`.idata` dir 60、IAT 216 字节）；PE 节/入口/无重定位不变；x64_pe_test 60 项检查通过。
- 代码生成：移除 W1 的 `planned for W1` 拒绝（args/env/read_line/read_file/write_file/now_ms/monotonic_ms/sleep_ms/exec/clock）；W2/W3/W4（spawn/JoinHandle、Channel、同步/原子/指针/布局、tcp、test 模式、FFI）保持清晰拒绝。
- 真实 Windows（`win`，F:/H/hydrogen-remote，无 360 拦截）：`run_windows_tests.py --host win` **291 passed, 0 failed**（17 夹具 = 16 golden + 196 KiB 大输出；15 项 CLI；x64_pe_test 2）；`remote_run.py --suite x64` 可构建 **132/132**；`--suite run --filter '^run/(io|sys_builtins)\.hydro$'` 2/2；新增 `.win.out` 覆盖（`tests/x64/runtime_io_edges`、`tests/x64/sys_builtins`、`tests/run/sys_builtins`：Windows 无 `/bin/sh` 等，不可启动→127）。
- 本地：`run_tests` **594/0**；golden 385/385；x64 套件 251/0（netns 下；宿主 DSH 进程占用 39320 导致 tcp_bulk 偶发 bind 失败，非 W1 回归）；语料 194=182/12；`windows/run_windows_tests.py` 本地 **289/0**；`make test-pe64` 3802 项；sanitizer 通过（netns 下）；stability 44；fmt 通过。
- 限制（docs/WINDOWS_BACKEND.md §10.5）：控制台代码页（重定向字节精确；交互控制台按 CP 解释）；路径 UTF-8→UTF-16 及 Win32 语义；env 名称大小写不敏感、非法 UTF-16→U+FFFD；exec 无 `/bin/sh`/ENOEXEC 回退/POSIX 工具（用 `cmd /c`，CRLF 输出）、退出码无符号 32 位、无信号文本、不可启动→127、无子进程 env/cwd 覆盖、可继承句柄复制仅单线程安全（W2 前）；时间精度 FILETIME ~1–15.6ms、sleep_ms 截断 DWORD；无新堆上限；W2–W5 未做（80 个 x64 夹具仍不可 Windows 构建）。

### Added — 系统编程 L0 钩子切片（ARM64）：`#[panic_handler]`、`#[global_allocator]`/`Allocator`、`raw_alloc`/`raw_free`

- `#[panic_handler]` 标注顶层 `fn(String) -> Never`（可 `unsafe fn`；泛型/参数/返回校验）；编译期静态注册，`h_rt_panic` 直接调用 handler（x0=消息 String），默认 `panic: <msg>`+exit 101 与 worker 错误捕获路径不再发射；显式 panic、assert、越界/除零/OOM/shift/Map key/unwrap/parse/原子/同步/Channel/线程 panic 与 `hydrogen test` 均路由；若 handler 返回则 BRK。
- 内建 trait `Allocator`（保留名）：`fn alloc(self, size: Int) -> *mut Bool`、`fn dealloc(self, ptr: *mut Bool, size: Int)`（`*mut Bool` 为 1 字节原始内存视图；无 realloc 钩子——`h_rt_realloc` 由 alloc+复制+dealloc 组合）。`#[global_allocator]` 标注无参工厂 `fn() -> T`（T 为具体非 Float 类型并实现 `Allocator`，非泛型 impl）；`_start` 在 `h_main` 前调用工厂并保存值，之后全部 `h_rt_alloc`/`h_rt_realloc` 堆增长（String/Array/Array<Bool>/Map/Set/Box/结构体/枚举/闭包/迭代器节点/Channel/JoinHandle/原子/同步/dyn/FFI）路由钩子并零初始化；引导期分配仍走 bump（tag 0，不交给用户 dealloc）；OOM 走 `panic("out of memory")`。并发下钩子须自行同步（测试用 AtomicUsize 池）；钩子内不可分配 H 堆值。
- unsafe 内建 `raw_alloc(size: Int) -> *mut Bool`（匿名 mmap 页取整、16 字节对齐、零初始化、长度存于 `ptr-8`；size<=0/>1TiB/mmap 失败返回 null 不 panic、不触碰 H 堆）与 `raw_free(ptr, size)`（munmap；null 无操作）；需 `unsafe` 上下文。
- 诊断：重复 handler/分配器、错误签名/返回类型（必须 Never）、属性用于非顶层函数、工厂带参/泛型/extern、返回类型未实现 `Allocator`、泛型 impl、缺 `dealloc`、`alloc` 返回不匹配、多余 realloc、`raw_alloc`/`raw_free` 在 unsafe 之外等清晰错误。
- x64/Windows：整程序前置拒绝（`x64 backend: no_std-style system hooks (panic handler, global allocator, raw_alloc/raw_free) are not supported by the x64 backend yet`；Windows `... by the x86_64-windows target yet`），无输出；x64 套件保持 251/0。
- 测试：+5 run（`systems_panic_handler`、`systems_panic_assert`、`systems_panic_oom`、`systems_allocator_pool`（多线程原子池 + String/Array/闭包/Box/结构体/泛型/Map 分配）、`systems_raw_alloc`）、+10 compile_fail、fmt 覆盖；`run_tests` **594**（run 128/native_run 128/compile_fail 187）、golden **385/385**、x64 套件 251/0、语料 **194 = 182 匹配 / 12 不支持 / 0 失败**（新增 5 个夹具 x64 明确不支持）、games 38、windows 本地 174、stability 44、sanitizer 通过（netns 下）。SPEC §14.7。
- 限制：非 freestanding、无 no-std libcore/固定无分配容器/输出钩子/`alloc_error_handler`/realloc 钩子/按类型或线程分配器；托管运行时仍必需；x64/Windows 待接入；新增内建/属性的 LSP hover 未加。

### Added — x86-64 系统编程切片：裸指针/unsafe/volatile、布局/repr、原子/Ordering/fence（x64 语言面收尾）

- 指向 x64 Linux 的裸指针/volatile 代码生成（`src/x64_codegen.cpp`）：8 字节地址指针；`addr_of`/`addr_of_mut`（局部/字段/数组元素/`*p`）、`*p` 读写/复合赋值、`read/write/read_volatile/write_volatile`、`add/sub/offset/byte_add/byte_sub`（`n*size_of::<T>()`，Unit no-op）、`is_null`、`as` 转换（Int↔ptr/ptr↔ptr/Int↔Int 64 位位保持）、指针地址 `==`/`!=`、`*mut→*const` 协变；指针可位于所有类型位置/聚合/Array/Map/Option/Result/Box/闭包/泛型（`needsClone=false`、`typeKey P(m|c)<T>Z`、dyn equality comparable）。
- 布局/repr：`computeStructLayout` 接入所有 x64 结构体路径（字段读写/复合赋值/`addr_of` 字段、结构体字面量分配、clone/eq/str 辅助、struct 模式匹配、函数字段调用、数组/Box、dyn vtable thunk）；Bool=1 字节、Unit=0、其余=8 字节；packed 非对齐 8 字节直接 `mov`；默认布局不变；`size_of/align_of/offset_of` 直接发射 sema 编译期常量（含泛型代换）。
- 原子/Ordering/fence：`AtomicBool/U8/U16/U32/U64/Usize` 共享 8 字节堆单元（16 字节对齐 bump、复制句柄共享指针）；`Ordering` 常量 0..4；`Atomic*::new` 窄存储截断；全部方法宽度截断/零扩展与 ARM64 一致；动态 Ordering 运行期校验/panic 文本逐字节一致。指令：load/store 类型化 `mov/movzx/mov32`（x86 TSO 加载即 acquire、存储即 release），SeqCst load/store 加 `mfence`（保守）；`swap`=`xchg`（隐含 LOCK）；`fetch_add/sub`=`lock xadd`（旧值在寄存器）；`fetch_and/or/xor`=`lock cmpxchg` 循环返回旧值；CAS=`lock cmpxchg`（AL/AX/EAX/RAX 期望，成功 Ok(old)/失败 Err(actual)）；`fence`：Relaxed 无、Acquire `lfence`、Release `sfence`、AcqRel/SeqCst `mfence`；`compiler_fence` 无指令（动态实参仍求值）。新增 `Asm`：`ldrh/strh/movzx16/mov32(mem)/xchg8/16/32/xadd8/16/32/64/cmpxchg8/16/32/lfence/sfence/mfence`（capstone 5 + GNU objdump 双反汇编核对）。
- Windows：`run()` 仅对 `x86_64-windows` 保留 `rejectSystemsConstructs`/`rejectAtomicConstructs` 前置拒绝（原诊断、无输出）；Linux 移除全部前置/类型/构造器/方法拒绝。
- 测试：解锁 10 个语料（5 `systems_*` + 5 `systems_atomic_*`，golden 与 ARM64 逐字节一致）；新增 8 夹具（`systems_ptr_repr_edges`、`systems_repr_dyn`、`systems_atomic_edges`、`systems_atomic_threads` 多线程 fetch_add/CAS 自旋/fence 消息传递 + 4 个动态序 panic exit 101 + `.err`）+ 3 项 Windows 拒绝 CLI 检查；`run_tests` 574、golden 370/370、**x64 套件 251 passed**（212 正向/panic + 1 unsupported + 14 FFI + 24 CLI/ELF）、语料 **189 = 182 匹配 / 7 不支持 / 0 失败**（仅 ARM64 数组模式/Set 夹具）、games 38、windows 本地 174、stability 44、sanitizer 通过。`docs/X64_BACKEND.md` 新增 §23（设计/指令方案/夹具/验证/限制）与顶层状态更新。
- 限制：x86-64 Linux 仅剩 ARM64 专属数组模式/`Set<T>`（明确前置拒绝）；Windows W1–W5 未做；原子限制继承 ARM64（无 AtomicPtr/有符号/128 位/fetch_min|max/wait-wake/静态初始化）；SeqCst load/store 保守 `mfence`；LOCK RMW 满屏障未按序细分；结构体字段偏移 >2^31 防御拒绝；x64 夹具在 ARM64 主机+qemu 验证，真实 x86-64/Windows 复验另记。

### Added — 数组模式与 `Set<T>` 集合（ARM64，1.0 L0）

- **数组模式**：`[p1, p2, ...]` 固定长度与可选 rest `..`/`..name`（可出现在任意位置：`[first, ..rest]`、`[..init, last]`、`[a, .., z]`、`[..]`、`[..all]`）；rest 绑定为全新的 `Array<T>` 深克隆快照；元素接受完整嵌套模式（字面量/范围/或模式/绑定/结构体/枚举/Option/Result/嵌套数组），可用于 `match`/`if let`/`while let`/guard/结构体字段/泛型/闭包。诊断：非数组 scrutinee `array pattern cannot match value of type ...`、元素类型检查、重复绑定（含 rest 冲突）、多个 rest `an array pattern may contain at most one rest pattern '..'`（保留可解析源码供 fmt/LSP）。穷尽性按长度+元素精确判定：有限长度展开为元素列（总长度 `K+M` 阈值），更长长度对最大前缀/后缀列检查一次；`[..]`/`[..name]` 不可反驳并触发不可达 arm 诊断；有限长度展开 >512 或矩阵预算耗尽保守报非穷尽（无假穷尽）。降级：长度检查 + 元素下标加载（Bool 位打包可用）+ 递归子模式 + 绑定深克隆/rest 快照（`h_rt_arr_new`+存储循环或整体克隆）；不消费/不修改被匹配值。x64/Windows 整程序前置拒绝 `x64 backend: array patterns are not supported by the x64 backend yet`（Windows `... x86_64-windows target yet`）。
- **`Set<T>` 集合**（前导内建、保留名；运行时随 Map 模块 `emitNativeSetRuntime`）：有序线性扫描、bump 分配 header `[len,cap,entries,reserved]`、8 字节槽、容量 0→4→8→16…；`Set { ... }` 字面量（重复保留首个）、`Set::new()`/`Set::new::<T>()`；方法 `insert(v)->Bool`（新插入才 true）、`remove(v)->Bool`（保序移位）、`contains(v)->Bool`、`len`、`is_empty`、`clear`、`values()->Array<T>`（快照）、`iter()`/`into_iter()->Iterator<T>`（快照，可接适配器/collect）；`len(set)`；元素：结构相等+可深克隆（Int/Float/Bool/String/Unit/Json/裸指针/dyn Trait 及由它们组成的 Array/Box/Map/Set/struct/enum），拒绝 Function/Iterator/Channel/JoinHandle/Mutex/RwLock/guards/Condvar/Once/Atomic*/Ordering/Range/Never 及含它们的聚合体（`Set element type must be equality-comparable and cloneable (got ...)`，前向引用结构体/枚举在定义解析后复验）；`Set` 不可作 Map 键；无序集合相等（长度相等且每元素双向包含；Float ±0 相等、NaN 永不可查/删除且 `Set{nan}==Set{nan}` 为假，与 Map 键规则一致）、`Set([e1, e2, ...])` 格式化（空 `Set([])`；不可打印元素类型拒绝）、深克隆值语义（let/赋值/传参/返回/结构体/枚举/Array/Map/Option/Result/Box/闭包捕获/const）、嵌套 `Set<Set<T>>` 可用、经 Set 的递归值类型仍拒绝；x64/Windows 前置拒绝 `x64 backend: Set<T> is not supported by the x64 backend yet`（Windows `... x86_64-windows target yet`）。
- LSP：数组模式 rest 绑定与 Set 成员/`Set::new` 加入 hover/补全/作用域重命名（修复 Set TypeKind switch 警告）；SPEC §3/§5.4/§8/§8.1/§12/§13 更新；fmt 幂等支持（`tests/fmt/messy.*`）。
- 测试：+7 run（`array_patterns_match`、`array_patterns_sugar`、`array_patterns_generics`、`array_patterns_exhaustive`、`set_basics`、`set_elements`、`set_generics_iter`）、+14 compile_fail（7 数组 + 7 Set）；`run_tests` **574**（run 123/native_run 123/compile_fail 177/LSP 46）、golden **370/370**、x64 套件 230/0、语料 **189 = 172 匹配 / 17 不支持 / 0 失败**（新增 7 个夹具为 x64 明确不支持）、games 38、windows 本地 174、stability 44、sanitizer 通过。
- 限制：Set 线性扫描无哈希、无集合代数（union/intersection/subset 等）、不可直接 `for x in set`（用 values()/iter()）；数组模式穷尽性有限长度展开上限 512 保守非穷尽；`[..]`/`[..name]` 是唯一不可反驳数组模式；fmt 保留 `..` 周围原有空格风格；x64/Windows 待接入。

### Added — LSP 工具链增强：成员/模式/路径补全、嵌套文档符号、跨文件重命名（46 项 LSP 检查）

- `.` 成员补全（类型驱动）：把光标处补成探测成员并自愈括号，重新解析/语义分析取接收者类型（局部/参数/self/字段/索引/调用链/`?`/结构体字面量/casts）；给出结构体字段（含泛型代换）、固有 impl 方法、trait impl 方法（含注入的默认方法）、`dyn Trait` 方法、trait-bound 类型参数/投影方法、内建方法表（String/Array/Map/Option/Result/Box/Iterator/Range/Json/Channel/JoinHandle/Mutex+guards/RwLock+guards/Condvar/Once/Int/Float/Bool/裸指针），前缀过滤、textEdit 替换范围；未知接收者/类型返回空。
- 模式/作用域补全：let/var、for、if let、while let、match 分支、结构体解构/简写/嵌套、闭包参数绑定（词法作用域：分支/循环绑定不外泄、else 无 if-let 绑定）；结构体字面量/模式字段（排除已用字段，可在未闭合源码工作）；`Enum::` 变体（含用户定义同名 `Ordering` 等，但内置 `Ordering` 现为保留名）；`Type::` 静态 impl 方法；trait 关联类型；`Self::`；内置 Option/Result/Box/Mutex/RwLock/Condvar/Once 构造器。新增 `AtomicBool/U8/U16/U32/U64/Usize`/`Ordering` 的 hover、成员方法表、构造器/常量路径补全（`Ordering::Relaxed..SeqCst`、`Atomic*::new`、fence/compiler_fence），并修复 `TypeKind::Atomic`/`Ordering` 未处理 switch 警告。
- `documentSymbol` 层级化：import/const/类型别名/结构体+字段/枚举+变体/trait+方法+关联类型/impl 容器（`impl Type`、`impl Trait for Type`）+方法+关联类型绑定（过滤注入默认方法）/test 块/顶层函数，按源码顺序、准确 range/selectionRange。
- `prepareRename`/`rename`：顶层函数/结构体/枚举/trait/const/类型别名跨当前文件与所有 import 可达 `.hydro` 文件（workspace edit 按文件分组、仅 `.hydro`、排序去重；token 语义排除局部/`.` 后成员/`::` 后变体/声明名/字段键/结构体字面量键）；顶层函数、impl/trait 方法（含 trait 默认体）、test、const lambda 内的局部/参数/模式/for/闭包变量作用域重命名（遮蔽测试）；不可重命名目标（关键字/内建/字段/方法/变体/非法位置）与非法新名返回 -32602 清晰错误；保留既有单文件测试。
- 健壮性：畸形/未闭合源码仅诊断、所有请求仍有响应不崩溃/挂起；TypeView 安全防护避免失败 Sema 后悬垂内建 Option/Result/IterPair/Indexed 声明；请求分发 try/catch。
- 测试：`tests/lsp/run_lsp_tests.py` + fixtures（lib/extra/app.hydro）新增 33 项检查（LSP 13→46）；`run_tests` **546**（LSP 46；run 116/native_run 116/compile_fail 163）、golden 349/349、x64 230/0、语料 182=172/10、games 38、windows 本地 174、stability 44、sanitizer 通过；新增 docs/LSP.md。
- 限制：字段/方法/枚举变体/关联类型 rename 未实现；局部重命名仅当前文件；跨文件 rename 读取依赖磁盘内容（未保存依赖缓冲被忽略）；成员/模式补全在文件更早语法/语义错误导致接收者无法解析时返回空（不完整源码用探针+括号修复）；无 code action/语义高亮/增量同步/workspace 级诊断清理。

### Added — 系统编程 L0 原子切片（ARM64）：`AtomicBool`/`AtomicU8..U64`/`AtomicUsize`、`Ordering`、`fence`

- 内建共享句柄类型（前导、保留名；复制共享 8 字节堆单元、bump 不回收；不可格式化/相等/排序/Map 键/trait 或固有 impl 目标；const 含原子类型拒绝；递归类型中作句柄）：`AtomicBool`、`AtomicU8`、`AtomicU16`、`AtomicU32`、`AtomicU64`、`AtomicUsize` 与不透明 `Ordering`（常量 `Relaxed=0`/`Acquire=1`/`Release=2`/`AcqRel=3`/`SeqCst=4`，不可比较/打印/算术/转 Int）。
- 构造 `Atomic*::new(v)`（值截断到宽度；AtomicBool 0/1）；方法 `load(order)`（零扩展）、`store(v,order)`、`swap(v,order)`、`compare_exchange(_weak)(cur,new,success,failure) -> Result<T,T>`（Ok=旧值 / Err=实际值；cur 掩码到宽度；weak 重试等价强）、`fetch_add/sub/and/or/xor`（返回旧值；无符号回绕；位运算仅无符号；AtomicBool 仅 load/store/swap/CAS）；无 unsafe 要求。
- 内存序校验（Rust 风格）：load ∈ {Relaxed,Acquire,SeqCst}；store ∈ {Relaxed,Release,SeqCst}；swap/fetch 任意；CAS success 任意、failure ∈ {Relaxed,Acquire,SeqCst} 且不强于 success。常量 `Ordering::X` 编译期稳定诊断（如 `invalid ordering for atomic load: 'Release' (load allows Relaxed, Acquire, or SeqCst)`），动态/const 值运行时校验 panic。
- ARM64 代码生成（无 LSE；新增 `src/arm64.hpp/.cpp` 编码器：`ldrW/strW/ldrh/strh`、`ldarb/ldarh/ldarW`、`stlrb/stlrh/stlrW`、`ldxrb/ldxrh/ldxrW/stxr*`、`ldaxr*/stlxr*`、`dmb ish/ishld/ishst`）：Relaxed 普通 `ldr*/str*`；Acquire `ldar*`；Release `stlr*`；RMW `ldxr*/stxr*`（含 acquire/release 时 `ldaxr*/stlxr*`）CAS 重试循环 + 不匹配 `clrex`；SeqCst 保守方案（load/store `ldar/stlr + dmb ish`，RMW `dmb ish` 前后，CAS 成功/失败后屏障）；动态 Ordering 运行期分支。`fence(order)`：Relaxed 无指令、Acquire `dmb ishld`、Release `dmb ishst`、AcqRel/SeqCst `dmb ish`；`compiler_fence` 校验求值 Ordering、不发射指令（后端不跨语句重排）。
- x64/Windows：整程序前置拒绝 `x64 backend: atomic types/memory ordering are not supported by the x64 backend yet`（Windows `... x86_64-windows target yet`），无产物；x64 套件保持 230/0。
- 测试：+5 run（`systems_atomic_counter`、`systems_atomic_cas`、`systems_atomic_widths`、`systems_atomic_fence_order`、`systems_atomic_handles`）、+11 compile_fail（invalid ordering value/load release/store acquire/CAS failure release/CAS failure stronger/new wrong value/ordering type mismatch/unknown method/bool fetch_add/format forbidden/const init）、fmt 覆盖；`run_tests` **513**（run 116/native_run 116/compile_fail 163）、golden **349/349**、x64 套件 230/0、语料 **182 = 172 匹配 / 10 不支持 / 0 失败**（新增 5 个原子夹具 x64 不支持）、games 38、windows 本地 174、stability 44、sanitizer 通过。SPEC §14.5（原子/内存序/屏障语义与限制）。
- 限制：无 `AtomicPtr`、有符号原子、128 位、`fetch_min/max/nand/update`、`wait/wake`、`get_mut/into_inner/as_ptr`、静态/const 原子初始化、LSE；SeqCst 为保守 DMB 方案未形式化验证；RMW 自旋无退避；每 `new` 8 字节泄漏；Ordering 动态路径运行期校验；LSP hover 未新增；x64/Windows 待接入。

### Added — 系统编程 L0 第一切片（ARM64）：`unsafe`、裸指针、volatile、布局/repr

- `unsafe { ... }` 块表达式与 `unsafe fn`（顶层/impl/trait 方法；unsafe 上下文传播进其内闭包）；上下文关键字 `unsafe`/`as`/`mut` 与 `#` 属性 token（仍可作标识符）。safe 代码进行解引用/指针算术/volatile/调用 unsafe fn 明确诊断（`dereferencing a raw pointer is unsafe and requires an unsafe block or unsafe fn` 等）。
- 裸指针 `*const T`/`*mut T`（所有类型位置；8 字节地址单元；复制=地址复制；不可格式化/排序/Map 键；同类型 `==`/`!=` 比较地址；`*mut T`→`*const T` 隐式协变）；`addr_of(place)`/`addr_of_mut(place)`（局部/字段/数组元素/`*p`；拒绝字面量/字符串/Bool 数组/Map/闭包捕获）；`*p` 读、`*p = v`/复合赋值写（仅 `*mut`）、`read`/`write`、`add`/`sub`/`offset`（元素大小步进，Unit 无操作）、`byte_add`/`byte_sub`、`is_null`；`as` 转换仅 Int↔指针/指针↔指针/Int↔Int（其他 `cannot cast ...`）；写经由 `*const` 拒绝。无生命周期/别名/空指针/对齐运行时检查（契约文档化）。
- volatile：`p.read_volatile()`/`p.write_volatile(v)` 要求 unsafe，发射单次 `ldr`/`str`（Bool 1 字节、Float 8 字节位）；无 DCE/重排；无硬件屏障（文档化）。
- 布局：`#[repr(C)]`、`#[repr(packed)]`、`#[repr(align(N))]`（1..4096 2 的幂，可组合）仅 struct（enum repr 解析后拒绝 `repr attributes are only supported on structs`）；C 式顺序/对齐填充（Bool 1/1、Unit 0/1、其余 8/8）、packed align 1、align(N) 提升；默认布局不变（字段 i*8/size n*8/align 8）。repr 结构真实决定运行时字段访问/克隆/相等/格式化/模式/字面量（按偏移与非对齐访问，Bool `ldrb`/`strb`）。编译期常量 `size_of::<T>()`/`align_of::<T>()`/`offset_of::<T>("field")`（turbofish 仅此三内建；具体类型/字段名校验；泛型实例代换后求布局）。
- LSP hover/completion（unsafe/as/mut、addr_of(_mut)、size_of/align_of/offset_of、指针方法）；fmt 幂等支持 `#[repr]`/`*const`/`*mut`/`*p`/casts/turbofish/unsafe（tests/fmt/messy 覆盖）；SPEC 新增 §14 系统编程（+ §1/§3/§4/§5.8/§11/§12/§13 更新）。
- x64/Windows：整程序前置拒绝无产物：`x64 backend: unsafe blocks/functions, raw pointers, volatile access, layout queries, and repr attributes are not supported by the x64 backend yet`（Windows：`... x86_64-windows target yet`）。
- 测试：+5 run（systems_raw_ptr_basic、systems_raw_ptr_layout、systems_volatile、systems_layout_queries、systems_ptr_generics）、+10 compile_fail（unsafe_deref_outside、unsafe_write_through_const、unsafe_offset_outside、unsafe_volatile_outside、unsafe_call_unsafe_fn、cast_invalid、layout_generic_size_of、layout_offset_non_struct、ptr_method_on_non_pointer、repr_conflict）、fmt 覆盖；`run_tests` **492**（run 116/native_run 116/compile_fail 163）、golden **349/349**、x64 套件 **230/0**、语料 **182 = 172 匹配 / 10 不支持 / 0 失败**（5 个新夹具为 x64 明确不支持）、games 38、windows 本地 174、stability 44、sanitizer 通过。
- 限制：无边界/空指针/对齐/别名/生命周期检查（文档化 UB 契约）；无原子/屏障/fence、无内联汇编/naked/调用约定属性、无 `no_std` core/panic handler/分配器钩子/自定义分配器（后续 §4 切片）；`addr_of` 不支持 Bool 数组元素（位打包）/字符串/常量/闭包捕获变量；`addr_of(s)` 为句柄槽地址；`repr` 仅 struct、无 packed(N)/位域/嵌套 offset_of；指针不可打印/排序/与 Float/Bool/String 互转；无 `null_ptr::<T>()`（用 `0 as *const T`）；含 addr_of 的函数关闭寄存器提升（正确性代价）；unsafe 上下文传播进块内闭包（简单规则）。仅 ARM64 验证；x64/Windows 待接入。

### Added — x86-64 同步原语：`Mutex<T>`/`RwLock<T>`/`Condvar`/`Once`（x64 语言面收尾）

- 运行时（`src/x64_runtime.cpp`，Linux-only 区块）：与 ARM64 逐字节一致的布局/协议/panic 文本——`Mutex` 32B `[lock word 0/1/2, owner id, reserved, payload@24]`、`RwLock` 24B `[state 0/k/bit31, writer owner, payload@16]`、`Condvar` 16B `[seq]`、`Once` 16B `[0 fresh/2 running/1 done]`；guards 即锁指针；`Asm::cmpxchg`（`LOCK CMPXCHG r/m64, r64`，`F0 [REX.W] 0F B1 /r`）与既有 `xchg`/futex 实现 ldaxr/stlxr/ldar/stlr 等价；owner id = `arch_prctl(ARCH_GET_FS)+1`（主线程 1、worker `ThreadState*+1`）；mutex 快路径 0→1、竞争 1→2 + futex wait、解锁 owner 校验/清 owner/CAS→0/旧值 2 唤醒；RwLock 读者 CAS 计数、写者 0→bit31+owner、读解锁归零才唤醒全部、写解锁校验 owner+wake；Condvar 锁内取 seq→解锁→FUTEX_WAIT(seq)→重加锁，notify_one/all 原子 seq++ + wake 1/INT_MAX；Once CAS 0→2 认领、其余 wait、认领者按 x64 闭包 ABI（R10=closure+8、RAX=closure[0]、零参）调用并发布 1 + wake all。
- 代码生成（`src/x64_codegen.cpp`，局部化）：`checkValueTypeRec` 接受同步类型（Mutex/RwLock 递归 payload，Condvar/Once 裸）；`typeKey` 加 `K/G/W/R/Y/V/O` 含负载键（修复 `Mutex<Int>` vs `Mutex<String>` 单态化）；构造器 `Mutex::new`/`RwLock::new`/`Condvar::new`/`Once::new`、方法 `lock`/`try_lock`/`with`/`read`/`write`/`try_read`/`try_write`/`wait`/`notify_one`/`notify_all`/`call_once`/`is_done`、guard `get`/`set`（可变）/`unlock`；句柄/guard 复制共享指针（`needsClone=false`）、聚合/dyn 在 get/with/set 深克隆、Float 位、Unit 0、`try_*` 返回 Option；`with` 顺序 receiver→closure→lock→clone payload→call→store→clone ret→unlock；泛型/递归经句柄/`Mutex<dyn>` 支持；`run()` 前置拒绝改 Windows-only，Windows 保持 `... by the x86_64-windows target yet` 且不生成 PE。
- 测试：`tests/x64` 解锁 6 个语料夹具（sync_mutex_counter/sync_rwlock/sync_condvar/sync_once/sync_guards_and_generics/sync_mutex_deadlock_panic）+ 16 个新夹具（try_lock 竞争、多读者/单写者、多等待者 notify_one/all、多线程 Once、Float/String/struct 负载、泛型 Mutex、Mutex<dyn>、递归经句柄、guard 复制、7 个 panic 夹具 exit 101+`.err` 精确）；`tests/tools/x64_selftest` 增加 `xchg`/`lock cmpxchg` 反汇编与 `atomic.elf` qemu 夹具（xchg 旧值、cmpxchg 成功/ZF/RAX/内存、CAS 循环）；并发稳定性：22 个同步夹具 ×10 次 = 220 次运行 0 失败、与 ARM64 原生逐字节一致。
- 计数：`tests/x64/run_x64_tests.py` **230 passed**（194 正向/panic + 1 unsupported + 14 FFI 检查 + 21 CLI/ELF）；语料 **182 = 172 匹配 / 10 不支持 / 0 失败**（x64 语言面全部完成）；`run_tests` 513、golden 349/349、games 38、windows 本地 174、stability 44、sanitizer 通过（分支 x64 230/230）。`docs/X64_BACKEND.md` 新增 §22（设计/夹具/验证/限制），顶层状态更新。
- 限制：每次加/解锁/尝试操作调用一次 `arch_prctl(ARCH_GET_FS)` 取 owner（未来可用 FSGSBASE 优化）；无 poisoning/无 Drop/无定时等待/`try_wait`/RwLock 升降级/公平保证；worker 持锁 panic 退出则锁保持锁定（与 ARM64 一致）；RwReadGuard 复制后双解锁在他人持读锁时不可检测（与 ARM64 一致）；仅 ARM64+qemu 验证，真实 x86-64/Windows 主机待验。

### Added — x86-64 后端收尾：`Iterator<T>` 协议、关联类型/泛型 trait 方法（语料 172/172）

- 迭代器协议（`src/x64_codegen.cpp`）：与 ARM64 相同的惰性状态机节点 `[next_fn, clone_fn, state...]` 与按 (kind, elem, inner, second) 特化的 `.x64itn_N`/`.x64itc_N` 辅助（经既有工作队列发射）；源：Array（深克隆快照）、String（ptr+len 快照、字节→1 字节 String）、Map（`keys`/`values` 快照 + `IterPair<K,V>` 的 Zip）、Range（含闭端/`INT64_MAX` 防回绕）；适配器 map/filter/filter_map/take/skip/zip/enumerate/chain/rev（rev 急切收集-反转）；消费 next/collect/count/any/all/find/fold/reduce/last/nth（负 take 空/负 skip 不跳/zip 先左后右/nth 负→None、短路不多拉取）；`for x in it` 快照与 break/continue/return/?；值语义深克隆跨 struct/数组/Map/Option/Result/Box/enum/泛型/闭包；Iterator 字段格式化给出与 ARM64 一致的不可格式化诊断（新增 `emitStrHelper` 明确分支）；纯语言夹具可在 Windows PE 生成（Channel/线程夹具保留 Windows 清晰诊断）。
- 关联类型与泛型 trait 方法：移除 x64 前置整 trait 拒绝；`concrete()` 在泛型代换后调用 `normalizeProjectionType` 归一 `Self::Item`/`T::Item`/嵌套/限定/具体/泛型 impl 投影（残留投影报 `unresolved associated type projection`）；trait 静态分派使用 impl 类型实参 + 方法级类型实参（`e->method_type_args`）键控单态化，默认方法/覆盖/继承/泛型 impl 正确实例化；`resolveTraitImpl` 补充 `Iterator`/`Channel` 匹配；dyn 对象安全仍由 sema 拒绝。
- `Array.sort` 核查：语言并无用户自定义比较器（`sort()` 零参、仅 Int/Float/String，与 ARM64/sema/SPEC 一致）；旧文档“Array 自定义比较器”为过时计划项，已从 x64 剩余清单移除；新增 `array_sort_edges` 逐字节校验边界（空/单元素/重复/INT64 极值/NaN/±0.0/UTF-8 字节序/值语义拷贝/结构体与 Map 字段排序/迭代器产出数组）。
- 测试：新增 `tests/x64/{iterator_edges,iterator_early_exit,assoc_types_edges,array_sort_edges}.hydro/.out`（ARM64 golden 对照逐字节一致）；解锁语料 7 例（iterators_core/consumers/for_control/semantics、assoc_types_basic/generic、generic_trait_methods）→ 语料 **182 = 172 匹配 / 10 不支持 / 0 失败**；`tests/x64` **230 passed**（194 正向/panic + 1 unsupported + 14 FFI 检查 + 21 CLI/ELF）；`run_tests` 513、golden 349/349、games 38、windows 本地 174、stability 44、sanitizer 通过（分支 230/230）。
- 修复 ARM64 探针竞态 `tests/native_probes/threads_shared.hydro`（先 `recv` 再 `join` 后 `is_closed`；原实现与 worker `close()` 竞争偶发 `closed=false`，golden 不变；x64 同名夹具已在 §20.4 修复）；`tests/tools/rt_net_test` 457 checks 通过。
- 限制：迭代器克隆在拥有位置保守执行（fresh 中间值也克隆，仅常量因子开销）；节点/克隆 bump 分配不回收；`rev` O(n) 物化；辅助种类计入 8192 实例化预算；x64 语言面已无 `x64 backend:` 不支持项（剩余 Windows W1–W5、真实硬件验证与性能优化）。

### Added — ARM64 同步原语：`Mutex<T>`/`RwLock<T>`/`Condvar`/`Once`（1.0 L0）

- 内建类型（前导，保留名；新 TypeKind）：`Mutex<T>`/`MutexGuard<T>`、`RwLock<T>`/`RwReadGuard<T>`/`RwWriteGuard<T>`、`Condvar`、`Once`；句柄复制共享堆单元（bump 分配、不回收），不同于值语义聚合：复制句柄不深克隆负载/状态。无 `==/!=`、不可格式化/Map 键/不支持 trait impl 目标；`Mutex<dyn Trait>` 可用，含 Mutex 字段的句柄结构可断开递归。
- API：`Mutex::new(v)`、`lock()`、`try_lock() -> Option<MutexGuard>`、`with(f: fn(T)->T) -> T`（锁内克隆传入、存回结果、解锁返回）；guard `get()`（深克隆）/`set(v)`（可变方法，需 `var g`）/`unlock()`（guard 即锁指针，无额外分配）。`RwLock::new/read/write/try_read/try_write`（多读者或单写者；读解锁计数归零才唤醒）。`Condvar::new/wait(guard)->guard/notify_one/notify_all`（锁内取 seq、解锁、futex 等待、重新加锁；无丢失唤醒，允许虚假唤醒需 while 循环）。`Once::new/call_once(|| ...)/is_done()`（ldaxr/stlxr 认领、其他线程 futex 等待、完成唤醒全部；闭包 ABI X9=closure/X8=env）。
- 运行时（`src/native_rt_thread.*`）：`Mutex` 32B、`RwLock` 24B、`Condvar` 16B、`Once` 16B 布局；`ldaxr/stlxr/stlr/ldar` 原子快路径 + futex 等待/唤醒（任意等待者数，实测 8–16）；持有者身份 = `TPIDR_EL0+1`（主线程=1，worker=`ThreadState*+1`）；释放前清除 owner 避免陈旧检查竞态；稳定 panic 文本（同线程重锁、非持有者解锁、持写锁/读锁冲突、读解锁错等）；无 poisoning（worker 持锁 panic/退出后锁保持锁定、Once 保持 running，已文档化）；无 Drop/RAII（须显式 unlock 或用 `with`）。
- 泛型/递归/dyn：`Mutex<T>`/`RwLock<T>` 可用于泛型函数/struct（单态化，mutex 参与 mangle）；`Mutex<dyn Trait>` 负载、含 Mutex 字段的句柄结构克隆共享句柄、动态不可打印/不可比较按 vtable 处理。
- LSP：新类型/`*::new`/全部方法 hover；SPEC 新增 §8 同步原语（含类型表、panic 文本、内存/运行时/§13 更新）。
- x64/Windows：`X64Codegen::run()` 前置扫描 + 类型检查/构造/方法/类型 MRO 处均为 `x64 backend: sync primitives (Mutex/RwLock/Condvar/Once) are not supported by the x64 backend yet`（Windows 为 `... x86_64-windows target yet`），不生成产物。
- 测试：+6 run（`sync_mutex_counter`、`sync_rwlock`、`sync_condvar`、`sync_once`、`sync_guards_and_generics`、`sync_mutex_deadlock_panic`（exit 101 + `.err`））、+10 compile_fail、fmt 覆盖；`run_tests` **472**（run 116/native_run 106/compile_fail 163）、golden **349/349**、x64 套件 **230/0**、语料 **182 = 172 匹配 / 10 不支持 / 0 失败**（6 个同步夹具为 x64 明确不支持）、stability 44、windows 本地 174、sanitizer 通过。
- 限制：无定时等待/`try_wait`、Condvar 仅配 `Mutex`、无写者优先（读者可饿死写者）、不可重入；`RwLock` 持读锁升级写自死锁、双读解锁在他人持有读锁时不可检测（已文档化）；panic 无 unwinding 导致持锁退出不释放（无 poisoning）；bump 不回收。

### Fixed — ARM64 `tcp_connect` 候选列表跨调用污染

- ARM64 `h_rt_tcp_connect` 的解析工作区位于复用栈帧，从未清零 `ws+kOffCands` 计数：同一进程多次 `tcp_connect` 时旧候选累积（16 个后丢弃新候选），可导致后续主机名/IPv6-only 连接错误命中先前候选（复现：先连接 `127.0.0.1:39417` 到 IPv4 监听器，再连接 `[::1]:39417` 本应 `connect: Connection refused`，却返回 ok 连接到旧 IPv4 候选）。
- 修复：函数入口 `str xzr, [x21, #kOffCands]` 清零候选计数（与 x64 实现一致；每次连接重新解析，hosts/DNS 候选顺序与单次连接行为逐字节不变）。新增回归 `tests/run/tcp_repeated_connect.hydro`（c1 ok / c2 refused / c3 ok）；`run_tests` **430**、golden **349/349**、语料 **182 = 172 匹配 / 10 不支持 / 0 失败**、x64 套件 230/0。`tests/tools/rt_net_test.cpp` 既有用例全部通过。

### Fixed — ARM64 快速路径大立即数减法

- `x - <literal>` 且字面量 ≥ 4096（超出 `addi/subi` 12 位立即数范围）时，寄存器提升快速路径回退错误地先取负再发射 `sub`，实际计算 `x + literal`（如 `100 - 4096` 得 4196）；`x -= <literal>` 的 fallback 同样双重取负（`y -= 5000` 得 105000）。现在回退分支加载原始 RHS 后执行运算符；负数字面量/`+=`/小立即数/浮点不受影响。新增 `tests/run/large_literal_sub.hydro` 回归（含变量、const、复合赋值、负数、int64 边界）；`run_tests` 402、golden 267；x64 路径对照通过（qemu 与 WSL）。
- 备注：由游戏 profile agent 在实现 WAV PCM16 符号扩展时发现；已复查类似 `-R.imm` 模式仅此两处。

### Added — x86-64 Linux 原生后端阶段三 e：`Map<K,V>`

- 运行时（`src/x64_runtime.*`）：32 字节 header/16 字节 entry、线性扫描 + 相等/克隆回调；`new/len/clear/get/contains/set/remove/keys/values/clone`；`get/remove` 以 RDX 返回 found；缺失 key panic `key not found`；增长前溢出/超限 OOM 校验。
- 代码生成（`src/x64_codegen.cpp`）：Map 字面量（重复键保留首次 key/顺序、只替换 value）、`m[k]` 读/赋值/复合赋值（求值顺序同 ARM64）、`len` 内建；方法 `len/is_empty/insert/get/contains_key/remove/clear/keys/values`；格式化、顺序无关结构相等、深克隆/值语义（let/赋值/实参/返回/字段/枚举负载/数组元素/filled_array/闭包捕获/const/get 克隆）、泛型与聚合键、闭包/函数值、Option/Result/`?`/if-let/while-let/guard、HOF、`map[key].push/insert` 增长写回。
- 测试：`tests/x64/run_x64_tests.py` **130 passed, 0 failed**（107 正向/panic + 6 unsupported + 17 CLI/ELF；`unsupported/map.hydro` 与 `unsupported/generic_map.hydro` 转正；新增 map_methods/map_value_semantics/map_generics 与 4 个 panic 夹具）；跨目标审计 **145 用例：118 金标一致 / 20 明确不支持 / 0 崩溃**（Map 解锁 13 例）；ARM64 **364 passed, 0 failed**；冻结 golden **237/237**；sanitizer x64 130/130；docs/X64_BACKEND.md §14。
- 限制：Map 线性扫描 O(n)（不哈希），bump allocator 不回收旧 entry 缓冲；Json/IO/时间/进程/网络/线程/FFI/test、自定义比较器与 Int 范围/struct 模式 x64 接入仍待补。

### Added — `Box<T>` 与递归类型（ARM64）

- 内建 `Box<T>`：8 字节堆单元（bump allocator，不回收）；`Box::new(expr)`（按期望类型推断负载；聚合/String 负载深克隆入箱、临时值移动）、`b.get()`（深克隆取值）、`b.set(v)`（克隆写入，要求可变位置；`let`/参数/`const`/闭包捕获/临时量拒绝）；`==`/`!=` 结构相等；`str/println/format`/动态格式/`eprintln` 输出 `Box(<payload>)`；无 `take()`。
- 递归类型：`struct Node { value: Int, next: Option<Box<Node>> }`、二叉树、`Box<Option<Box<T>>>` 等通过 `Box` 的递归可编译并运行；直接 by-value 递归（struct 字段、enum 负载、Array/Option/Result、别名）仍报 `recursive value type is not supported (break the cycle with Box<T>)`。
- 值语义：`let`/赋值/实参/返回/字段/枚举负载/数组元素/`filled_array`/Map 值/闭包捕获/`const` 读取/`?`/match 绑定/Option·Result 方法全部深克隆 Box（独立单元 + 深克隆负载）；`impl<T: Show> Show for Box<T>` 等 trait impl 与泛型函数/结构体可用。
- 兼容性：用户声明的 `struct Box<T>`/`enum`/别名在程序作用域内遮蔽内建 `Box`（既有语料 `generics.hydro`/`methods`/`traits*`/`generic_*` 等保持原语义，无 golden 变更）；`impl Box<T>` inherent 仍拒绝（沿用现有目标诊断）。
- LSP：内置 `Box`/`Box::new`/`get`/`set` hover 与 completion；`Box` 类型变量 hover/definition 可用。
- x64：最小化明确 `x64 backend:` 不支持诊断（用户自定义 `struct Box<T>` 的 `new` 仍可编译）；新增 3 个 run 夹具在 x64 语料审计中计为不支持。
- 测试：+3 run（box_recursive_lists/box_recursive_trees/box_value_semantics）、+10 compile_fail、fmt messy 覆盖；`run_tests.py` **380 passed, 0 failed**；冻结 golden **250/250**；`tests/x64/run_x64_tests.py` **130/130**；跨目标审计 **148 = 118 金标一致 / 30 明确不支持 / 0 失败**；ASan/UBSan 通过（x64 130/130）。限制：x64/Windows 尚未接入 Box；bump allocator 不回收；`b.get()` 返回克隆，更新需 get→改→set；`b.get().set(...)` 等临时量不可变。

### Added — Int 范围模式与结构体模式（ARM64 语言）

- 语法：范围模式 `lo..hi` / `lo..=hi` 与开区间 `..hi` / `..=hi` / `lo..`（边界为可选负号的整数字面量；非整数/非字面量在 sema 报 `range pattern bounds must be integer literals`）；结构体模式 `TypeName { x, y: pattern, .. }`（shorthand、任意嵌套、字段顺序、`..` 忽略其余；类型别名解析；非 struct 错误类型诊断）。
- 语义/检查：仅 Int 参与范围匹配（有符号 64 位精确区间）；反向/空区间报错；sema 用区间矩阵 + struct product 列做精确穷尽性（`..0`/`0..`、`0..=9`/`10..=19`/`_` 等；无 `_` 时 9-cell product 等完整覆盖可接受），未知/重复/缺失字段、跨 or-pattern 绑定、不可变/遮蔽绑定等诊断；guard 不计入穷尽性；不可达 arm 保守策略（整域范围不视为 catch-all）。
- 覆盖：enum payload、struct 字段、or-pattern 备选、`if let`/`while let`、guard、泛型/空 struct、type alias、嵌套 struct/enum/range 组合；x64 后端给出 2 处明确 `x64 backend:` 不支持诊断。
- LSP：struct-pattern 绑定支持 rename/hover/definition（hover/definition 经归一化 args 递归）；SPEC §5.2–§5.4/README 更新。
- 测试：+2 run（match_range_patterns/match_struct_patterns）、+20 compile_fail、fmt messy 覆盖；`run_tests.py` **364 passed, 0 failed**；冻结 golden **237/237**；ARM64 全绿；x64 **130/130**；跨目标审计新增 2 例为明确不支持。

### Added — 语言与并发

- **trait 默认方法**：trait 方法可带默认函数体，impl 可省略或覆盖；支持 `Self`、泛型 trait impl、多 trait、默认方法互调；语言行为与既有参考一致（当时由双后端测试覆盖，C++ 后端移除后由冻结 golden 覆盖）；新增 run/compile_fail 测试；`docs/SPEC.md` 已更新
- **有界 Channel + `try_send`/`len`**：`channel<T>(capacity)`（capacity<=0 panic，错误文本符合规范）；有界满时 `send` 阻塞等待空位、关闭时唤醒并 panic；`try_send(v)->Bool`（满返回 false，closed 与 send 一致 panic）；`len()->Int` 返回当前队列长度；原生后端以自旋锁 + FIFO + futex 事件字实现；无界 `channel<T>()` 兼容不变；新增 10 个 run 测试 + 2 个 native probe

### Added — 原生网络与 FFI（阶段二）

- **TCP DNS 解析与 IPv6 连接**：`tcp_connect` 支持 IPv6 字面量（`::1`、`[::1]`、完整 8 组、内嵌 IPv4）、`localhost` 候选 [127.0.0.1, ::1]、`/etc/hosts` A/AAAA、`/etc/resolv.conf` nameserver（可 `H_RESOLV_CONF`/`H_DNS_PORT` 注入测试）；UDP A/AAAA 查询 + CNAME 链/压缩指针/TC→TCP 重试/超时重试/多服务器回退，安全边界检查；错误文本对齐既有 `connect: cannot resolve host <host>`；`tests/tools/rt_net_test.cpp` 扩至 457 checks 全过（mock DNS/IPv6 回环）；examples 与真实主机名端到端通过
- **FFI 头文件 ABI 推断与原型校验**：`--include`/`[ffi] includes` 真实解析常见 C 原型（嵌套引号 include、`extern "C"`、属性噪声、多行；系统头安全跳过复杂声明）；ABI 优先级 `--ffi-abi` > `[ffi.abi]` > 头文件原型 > 内置表 > 默认；映射 int/unsigned/long/size_t/double/bool/char*/void* 等；参数个数/类型/返回兼容校验并给出 H 位置 + 规范化 C 签名诊断；C `float` 明确不支持报错
- **DSO 校验与加载**：定位 `--link` 用户库（路径/裸名/`-l`），解析 ELF64 `.dynsym/.dynamic` 校验被调用符号（含依赖闭包、libc/libm、映射标准库）；缺失报编译期错误；读取 SONAME 作为 DT_NEEDED，路径库发射 DT_RUNPATH 使产物可任意 cwd 运行；保留无 SONAME/缺失库兼容；新增 `tests/tools/ffi_stage2_test.cpp`（96 项）与 `tests/tools/ffi_stage2/run_stage2.sh`；详见 `docs/FFI_DESIGN.md` §11

### Changed — 原生性能（第二轮）

- **Array<Bool> 位打包（1 bit/元素）**：由字节紧凑（1B/元素）升级为 `[len, cap, 64-bit words...]` 位布局（LSB-first；容量上限 2^48，增长/清零/越界/panic 检查）；普通 `Array<T>` 布局不变；`h_rt_barr_*` 与 `native_codegen` 的加载/存储/克隆/相等/切片/插入/删除/反转/遍历/打印/Map 转换全部 bit-aware；`rt_barr_test` 28,428 字节追踪与 ASan/UBSan 通过，`bool_array_edges` 增加 0..130/64 边界/尾部位/Map 值/切片/反转/插入删除等 132 行输出断言；sieve 同机配对实测 **176.42→107.21ms（1.65x）**、RSS **9.7→5.9MB**（正式 3-run 基准 113.12ms，随机器负载波动）；原字节布局曾把 sieve 从 ~388ms 降到 ~180ms、RSS 78→10MB
- **运行时字级优化**：`h_rt_realloc`/字符串 concat/eq/cmp 与数组克隆/slice 改为字级复制（32B 展开+8B+尾部）；`h_rt_arr_sort_int` 改为小数组插入排序 + 6×11-bit LSD 基数排序（临时缓冲 mmap/munmap）；`h_rt_arr_push` 容量足够快路径；`h_rt_alloc` 自旋锁快路径；sort 约 613→**约 104ms**（高于 C++ `std::sort` 参考）；新增 `rt_sort_test`/`rt_word_test` 自测
- **代码生成优化**：while 循环倒置、计数求和 while 闭式归约（模 2^64 精确、INT64_MAX 回退通用循环）、递归基例 shrink-wrap（fib 约 90.7→**约 52ms**）、范围 for 直接寄存器迭代、frame slot 溢出替代动态 push/pop、`ldrReg/strReg` 数组寻址、条件分支融合泛化、死结果消除、Array/Map 局部变量寄存器提升（带预算）
- **官方基准（0.5.0-dev，native-only，Bool 常量存储特化 + 表达式内块寄存器提升后，3 次中位数，`benchmarks/RESULTS.md`）**：`fib` 51.86ms、`loop_sum` 0.16ms（闭式）、`sieve` 79.32ms、`sort` 103.00ms；相对手写 C++ `-O3` 参考：sort 快 1.78x、loop_sum 快 5.72x、sieve 慢约 1.15x（0.87x）、fib 慢约 1.73x（0.58x）；对 Go：fib 1.09x、sieve 2.16x、sort 2.40x、loop_sum 217.77x 均更快；对 Java 全部更快（最低 1.58x）；编译约 3.5–3.9ms、ELF 约 69KB。配对基准：sieve 107.48→78.76ms（Bool 常量存储 107→87ms + 寄存器提升 87→79ms），位打包配对 176.42→107.21ms。详见 `benchmarks/RESULTS.md` 与 `docs/STABILITY.md`

### Added — >8 参数支持（原生后端）

- **任意数量 H 参数**：原生后端统一调用者栈暂存/被调用者按 `x29` 相对读取约定；前 8 个整数走 `x0–x7`、前 8 个浮点走 `d0–d7`（保持 <=8 参数 ABI 不变），超出参数留在调用者栈槽；覆盖普通函数、方法（含 receiver）、静态方法、trait 方法、字段函数值、闭包/lambda、命名函数值、递归/嵌套调用与左到右求值；>8 参数时禁用递归 shrink-wrap 快路径；C `extern "C"` 路径保持 C ABI/寄存器限制
- 新增 `tests/run/many_params*` 3 个运行测试（Int/String/Bool/结构体/枚举/数组/Map、混合 Int+Float、方法/闭包/递归/克隆语义）；原“9 参数应报错”检查改为 `native/many_params_supported`

### Added — 工具链

- **LSP 增强**：`textDocument/completion`（局部/参数/顶层/内建/`.`/`::` 成员补全）、`textDocument/documentSymbol`、`textDocument/prepareRename` 与 `textDocument/rename`（当前支持函数内局部变量/参数的作用域感知重命名）；capabilities 更新；LSP 测试 13 项通过（新增 completion_local/completion_globals/document_symbol/prepare_rename/rename_local）
- **版本与发布策略**：全部版本保持 `0.x` 预开发编号（当前主干 `0.5.0-dev`）；GitHub Release 全部标记为 pre-release（预发布）；0.1.0/0.2.0 仅保留版本记录页（源码快照未保留），0.3.0/0.4.0 提供源码包
- **测试**：`python3 tests/run_tests.py` **340 passed, 0 failed**；`python3 tests/native_diff.py --write-report` 冻结 golden 回归审计 **215/215 passed**（run 77 + probes 51 + native 15 + compile_fail 68 + probe_compile_fail 4）；`python3 tests/x64/run_x64_tests.py` **123/123**；sanitizer、fuzz 与运行时模块自测通过；基准刷新见 `benchmarks/RESULTS.md`

### Added — match guard 与 or-pattern（ARM64 原生后端）

- 语法：`match` 分支支持 guard `pattern if expr => body`（表达式按 `parseExprAllowStruct`，类型须为 `Bool`/`Never`）与 or-pattern `p1 | p2 | ...`（分支顶层及枚举参数内嵌套，如 `Option::Some(0 | 1)`、`Pair::P(0 | 1, 2 | 3)`；暂不支持 or-pattern 内变量绑定，明确报错 `or-pattern bindings are not supported yet; ...`）
- 语义：guard 仅在模式匹配后求值一次，`false` 继续下一分支（绑定不泄漏；or-pattern 先整体匹配再求 guard）；带 guard 分支不计入穷尽性；仅未守卫 catch-all 使后续分支不可达；or-pattern 展开参与穷尽性/不可达分析（修复 `patternsCover` 丢弃空行导致 `match Option { _ => ... }` 误报不穷尽的相邻问题）
- 稳定性：模式矩阵复杂度预算 500,000，超限报 `match patterns are too complex to check exhaustiveness`；Parser 复用现有嵌套深度保护；guard 表达式、or-pattern 递归检查纳入既有深度/预算保护
- 测试：`match_guards`、`match_or_patterns`、`match_guard_panic` 三个运行测试 + 6 个 compile_fail（guard 类型/仅 guard 不穷尽/部分覆盖/catch-all 后分支/ or-pattern 绑定限制）；`tests/fmt/messy` 覆盖格式化；`docs/SPEC.md` 更新语法与语义。计数（当时）：320 项端到端、198/198 golden 审计

### Added — x86-64 Linux 原生后端 MVP

- 新增 `src/x64_runtime.hpp/.cpp`（纯系统调用核心运行时）与 `src/x64_codegen.hpp/.cpp`（AST → x86-64 机器码 → 静态 ELF64）；接入 `src/x64.*` 编码器/ELF 生成器与 Makefile
- CLI 新增 `--target auto|host|aarch64|arm64|aarch64-linux|x86_64|x86-64|x64|x86_64-linux`（build/run/test；默认按主机 `#if defined(__x86_64__)` 选择）；未知目标报错；`HYDROGEN_QEMU` 支持交叉 `run/test`；x64 `test` 模式明确报不支持
- ABI/运行时：SysV 风格参数寄存器（RDI..R9 + XMM0-7）、16B 调用者栈槽传参、16B 栈对齐、callee-saved 保持；`h_rt_write`（部分写/EINTR）、`h_rt_exit`、`h_rt_panic`、`h_rt_alloc`（mmap bump、16B 块头、溢出/超限 OOM panic）、`h_rt_i64_to_str`（INT64_MIN）、字符串/数组核心辅助等
- 语言覆盖（MVP）：Int/Float/Bool/String/Unit、let/var/赋值/复合赋值、算术/比较/逻辑短路、if/while/for range/loop/break/continue/return、函数/递归/>6 整数与 >8 浮点栈参数、print/println/format 字面量、str/int/float/abs/min/max/sqrt/floor/ceil/len/filled_array/assert/panic/exit、Array<Int|Float|Bool|String> 基础与 String len/is_empty/slice
- 测试：阶段一 56 项；阶段二扩展为 **75 passed, 0 failed**（44 正向/panic 夹具 + 16 unsupported 负例 + 15 CLI/ELF；`PATH/CXX=/nonexistent` 构建、ELF64 EM_X86_64/ET_EXEC/无 PT_INTERP/双 PT_LOAD、qemu 运行）；阶段一 56/56 及阶段二 73/73 在 ASan/UBSan 编译器下无报告；11 个 `tests/native` 夹具以 x64 目标 + qemu 复跑一致（阶段三 a 进一步扩展到 86 项，见下）
- 限制：struct/enum/Option/Result/match、闭包/函数值、泛型/trait/常量、Map/Json、Float 格式化与高级数学、动态格式串、eprintln、IO/时间/进程/网络/线程/FFI、args()、数组 sort/比较/for 迭代等未支持（给出 `x64 backend: ...`）；仅 ARM64 主机交叉 + qemu 验证，未在真实 x86-64 主机实机运行

### Fixed — 正确性与运行时稳定性

- **条件融合短路 bug**：`&&`/`||` 当两侧为可融合简单比较时才走条件融合；此前 `canFuseCond` 未要求操作数简单，导致 `if (1+1==3) && (1/0==0)` 错误输出 1、`if (1+1==2) && (1/0==0)` 不触发除零 panic（跳过 RHS 求值）。修复 `canFuseCond` 与 `emitCondBranch` 一致性并增加防御性检查；`tests/run/cond_shortcircuit`（副作用 + while 复合条件）与 `cond_shortcircuit_panic`（除零 panic）回归通过
- **数组容量整数溢出**：`h_rt_arr_new` 在 `cap * 8 + 16` 回绕时可能小分配后写越界（`filled_array(1, 9223372036854775807)` 曾 SIGSEGV）。现普通数组容量上限 2^28、push 增长检查、`h_rt_alloc` 单次分配上限 4GiB，全部超限 `panic: out of memory` 退出 101（与 x64 行为一致）；新增 `tests/run/oom_filled`
- 文档：`docs/STABILITY.md` 记录编译器/运行时保证、已修复崩溃、明确边界（用户无界递归仍可耗尽栈）与复现方式；`docs/X64_BACKEND.md` 记录 ABI/范围/验证

### Added — x86-64 Linux 原生后端阶段二（聚合、枚举、match、guard/or-pattern）

- **struct**：声明/字面量（字段顺序无关但按写法求值）/字段读与复合赋值/嵌套/数组与 Float/String 字段/整体字段赋值深拷贝/空 struct/泛型数据 struct（如 `Box<Int>`）/作为参数、返回值、数组元素、`filled_array`、`push` 元素/结构相等
- **enum + Option/Result**：unit/单/多/嵌套负载构造（`E::V`、`E::V()`、`E::V(...)`）、泛型数据 enum、`Option::Some/None`、`Result::Ok/Err`；结构相等（tag + 活动负载，Float NaN 有序语义）；构造/复制深拷贝；`?` 提前返回（Option/Result，块/分支/循环内）；`is_some/is_none/is_ok/is_err/unwrap/unwrap_err/unwrap_or/expect`（panic 文案与 ARM64 一致）
- **match**：Bool/Int（含负）/String 字面量、`_`、标识符绑定（可遮蔽，逃逸时深拷贝）、enum/嵌套负载模式；分支顺序与短路、表达式/块分支、聚合/Float 结果、`return/break/continue`；未匹配兜底 `panic: non-exhaustive match`；**guard**（`pat if expr`，匹配后求值一次，false 落入下一分支）与 **or-pattern**（`p1 | p2`，嵌套枚举参数，暂禁绑定）由 x64 生成器与 ARM64 语义对齐，含 `tests/x64/match_guards_or` 与 `match_guard_panic`
- **值语义与相等**：按具体类型生成深克隆 `h_clone_T<n>` 与相等 `h_eq_T<n>`，覆盖嵌套 struct/enum/Array（Float 有序、String 字节）；数组 `==`/`!=` 支持（原 unsupported 负例转正）；`push` 支持可变字段/元素
- **NaN `min/max` 修复**：`min(a,b)=a<b?a:b`、`max(a,b)=a>b?a:b`，与 ARM64 golden 一致（`tests/x64/float_nan_compare`）；新增 `cond_shortcircuit*` 与 `oom_filled` x64 回归
- **验证**：`tests/x64/run_x64_tests.py` 阶段二为 **75 passed, 0 failed**（44 正向/panic + 16 不支持负例 + 15 CLI/ELF）；135 个 `tests/run`+`tests/native`+`tests/native_probes` 用例跨目标：34 编译且 34/34 金标一致、101 个明确 `x64 backend:` 不支持、0 崩溃/超时；ARM64 回归 316/316、golden 196/196、stability 44/44；ASan/UBSan 通过
- **仍不支持**（明确 `x64 backend:`）：struct/enum 方法与静态方法、struct 函数字段、Option/Result 闭包方法（map/and_then/map_err）、闭包/函数值、泛型函数/trait/常量、Map/Json、Float/聚合格式化与高级数学、动态格式串、String 索引、`for` over 数组/字符串、嵌套数组、IO/时间/进程/网络/线程/FFI、`test` 模式、`args()`；真实 x86-64 主机未实机验证；克隆保守（非所有权优化），分配次数高于优化实现

### Added — x86-64 Linux 原生后端阶段三 a（迭代、String 索引/核心方法、args、动态格式、eprintln）

- **`for` over 数组/字符串**：数组表达式只求值一次，按 header 长度迭代并读取 8B 元素槽（Float 位模式/聚合指针）；String 循环快照长度、每轮分配 1 字节 String（UTF-8 字节）；支持空、break/continue、嵌套/遮蔽、String/Float/Struct/Enum/Option/Result/Array 元素；值语义保持
- **String 索引与核心方法**：`s[i]` 字节索引返回 1 字节 String，越界 `panic: string index out of bounds`；`trim`/`contains`/`starts_with`/`ends_with`/`to_upper`/`to_lower` 与 ARM64 逐字节一致；`split`/`chars`/`replace`/`repeat`/`parse_int`/`parse_float` 仍明确不支持
- **`args()`**：`_start` 捕获 `argc/argv`；`h_rt_build_args`/`h_rt_cstr_to_str` 返回 `Array<String>`；支持 `run --target=x86_64-linux -- alpha "beta gamma"` 参数转发（qemu/本机）
- **动态格式串与 `eprintln`**：非字面量格式串求值并左到右求参，`h_rt_format_args` 实现 `{}`/`{{`/`}}` 及 4 条 panic（not enough/too many/unmatched `{`/unmatched `}`）；单参数 print/println/eprintln 直出、`format(fmt)` 返回 fmt；`eprintln` 写 fd 2；Float/聚合格式化仍清晰不支持
- **验证**：`tests/x64/run_x64_tests.py` **86 passed, 0 failed**（55 正向/panic + 14 unsupported + 17 CLI/ELF；新增 11 个正向/panic 与 2 个 CLI 检查）；跨目标审计 `tests/x64_corpus_audit.py`：137 用例 **43 金标一致 / 94 明确 `x64 backend:` 不支持 / 0 崩溃超时**；ARM64 320/320、golden 198/198、stability 44/44；阶段二 32 组动态格式与 String 方法边界差分与 ARM64 一致（x64 仅交叉 qemu 验证，未在真实 x86-64 主机运行）

### Added — x86-64 Linux 原生后端阶段三 b（格式化、位精确数学、String/Array 方法、const）

- **Float 格式化与数学**：`{}`/`str`/`format`/动态格式/`eprintln` 支持 Float（含 0/-0/inf/nan/极值）；Float `%`（精确 fmod）、`sin/cos/tan/log/exp/pow` 移植 ARM64 算法（Cody-Waite + Payne-Hanek 1344-bit 2/pi 表、19/18 阶 Taylor、atanh log、exp 多项式/次正规缩放、pow 特殊值/整数指数/一般路径）并发射基线 SSE2/整数**软件 IEEE-754 FMA**（192-bit 精确累加 + sticky，单次舍入），x64 数学结果与 ARM64 **逐位一致**；`tests/tools/x64_math_test.cpp` 默认 10,873 例 + 多种子累计 111,188 例 0 不一致，软件 FMA 原型 603,375 例与 `std::fma` 0 不一致
- **聚合格式化**：struct/enum/Option/Result/嵌套数组/Unit 的 `str`/打印/`format`/动态格式串输出与 ARM64 逐字节一致
- **String 完整方法**：`split`（含空分隔符逐字节、重叠/连续/首尾）、`chars`（逐字节）、`replace`、`repeat`（负 count panic）、`parse_int`（整串消耗/空白/符号/溢出/Option）、`parse_float`（十/指数/inf/nan/hex float/下溢/Option）
- **Array 非闭包方法**：`contains`/`first`/`last`/`pop`/`clear`/`reverse`/`slice`（索引钳制）/`insert`/`remove`（越界 panic）/`sort`（Int/Float/String）/`join`（Array<String>），保持深克隆值语义与按类型相等
- **`const` 惰性初始化**：首用时求值并写入 cell，仅一次；支持前向引用/函数调用初始化/Float/String/Struct/Array/Enum 常量；读取后按值克隆
- **验证**：`tests/x64/run_x64_tests.py` **102 passed, 0 failed**（72 正向/panic + 13 unsupported + 17 CLI/ELF；6 个旧负例转正，新增 float_math/float_format_edges/aggregate_format/string_methods/array_methods/const_lazy 与 5 个 panic 夹具）；跨目标审计 `tests/x64_corpus_audit.py` 137 用例 **65 金标一致 / 72 明确 `x64 backend:` 不支持 / 0 崩溃超时**（阶段三 a 为 43/94）；ARM64 320/320、golden 198/198、stability 44/44；ASan/UBSan 通过（含 x64 102/102）；仍仅交叉 qemu 验证

### Fixed — x64 格式化求值顺序、Float 数组取位与数学精度

- **字面量格式参数求值顺序**：`print`/`println`/`eprintln`/`format` 先从左到右把全部参数求值为原始槽，再按格式转换；修复 `println("a2={} pop={}", a2, a2.pop())` 等别名变更顺序错误，与 ARM64/金标一致
- **Float 数组 first/last/pop**：修复读取元素时误用 XMM0 残留值、未取 8 字节槽原始位的问题；与 ARM64 输出一致
- **数学精度**：x64 原 Cody-Waite 简化约减在 `sin(1e10)` 等大角度偏差 ~7e-7、pow 末位差 1 ULP；移植 ARM64 精确算法 + 软件 FMA 后逐位一致（`sin(1e10)=-0.487506025087511`、`pow(0.5,0.3)=0.812252396356235`）

### Added — x86-64 Windows PE64 映像写入器（独立基础）

- 新增 `src/pe64.hpp/.cpp`（`namespace pe64`）：PE32+ EXE 写入器（DOS/COFF/OptionalHeader64、章节 `.text/.rdata/.data/.bss`、导入目录 IDT/ILT/IAT/Hint-Name、多 DLL/去重、DELAY/重定位待扩展、DIR64 `.reloc` 块与 preferred VA 契约、导入 stub `FF 25 rel32`、错误校验；`Options` 可配 ImageBase/对齐/子系统/栈堆等）
- 独立自测：`tests/tools/pe64_selftest.cpp` **654 checks, 0 failures**（含 ASan/UBSan 与 `_GLIBCXX_DEBUG`）+ `pe64_selftest.py` **1640 Python 检查 / 6 个夹具，0 failures**，独立结构解析、布局模型与 SHA-256 golden 校验通过；`file` 识别 6/6 为 PE32+ x86-64；无 Windows/Wine 加载器，**仅结构验证，未实机执行**
- 限制：仅 EXE（无 DLL/TLS/资源/异常表/调试/证书/延迟导入/ordinal/forwarder/32 位重定位）；CheckSum/TimeDateStamp 为 0；绝对 VA 需调用者登记重定位；`src/x64.*` 尚无 GS 段前缀，Windows 代码生成/ABI 适配/内核接口未接入；设计契约见 `docs/PE64_DESIGN.md`

### Fixed — ARM64 大帧长偏移 `ldLocal` 覆盖 X16（大函数算术/比较误编译）

- **症状**：单个大函数（如把数组/字符串循环与多个聚合块合在一起，栈槽 >32/偏移 >256 字节）中 `grid += i * j`、`i * j`、比较等输出栈地址类垃圾（每次运行变化）；小函数或移除任一前置块后正常；x64 输出正确
- **根因**：`NativeCodegen::ldLocal` 栈槽偏移 >256 时用 `X16` 计算地址并 `ldr reg,[X16]`；但当加载第二个操作数 `ldLocal(X17, ...)` 时覆盖了保存第一个操作数的 `X16`（`emitFastIntArith`/`emitFastIntCompare` 及条件分支路径）
- **修复**：长偏移加载改为在目标寄存器自身计算地址（`subi reg, X29, off; ldr reg, [reg]`），不触及其他寄存器；保留短偏移 `ldur`
- **回归**：新增 `tests/run/long_slot_ops`（显式覆盖 + - * / % & | ^ 与比较/条件/while）和 `tests/run/large_frame_repro`（原始混合大函数）；修复前必现错误，修复后与 x64 golden 逐字节一致；全量 320 tests/198 golden 通过
- **验证/计数**：`run_tests.py` **340 passed, 0 failed**；冻结 golden 审计 **215/215**（run 77 + probe 51 + native 15 + compile_fail 68 + probe_compile_fail 4）；x64 专项 **123/123**；跨目标审计 **143 用例：105 金标一致 / 38 明确不支持 / 0 崩溃**；

### Perf — Bool 常量存储特化与表达式内块寄存器提升（ARM64）

- **Bool 数组常量存储特化**：`arr[i] = true/false`（字面量）走专用 `emitStoreBoolConst`：一次计算 word 选择器并保留在 X16，true 用单条 `orr`、false 用 `mvn+and`，省去通用路径的 `cmp/csel` 规范化与重复索引计算；sieve 标记内循环每轮少 4–5 条指令。配对实测 sieve 107.48→87.06ms。
- **表达式内块局部变量纳入寄存器提升计划**：`countScalarLocals`/`countPointerLocals` 仅遍历语句块，遗漏 if/else、match 分支、块表达式里声明的局部变量（这些变量仍会被 `declareLocal` 提升），导致按函数统计的寄存器计划低估、按声明顺序靠后的局部变量（如 count_primes 的 range-for 迭代变量 i）拿不到寄存器而留在栈槽。新增 `walkExprBlocks` 递归遍历表达式中的块，修正计数；配对 sieve 87.06→78.76ms（`i` 提升到 X24，循环计数每轮省去多次栈访问），sort 118.51→103.00ms。
- 回归：340 tests/215 golden/44 stability/x64 123 全部通过；`tests/run_{tests,native_diff}.py` 与 fmt 通过；配对基准在同机交替运行 7 次中位数（共享机器）。

### Added — `if let` / `while let`（模式绑定条件与循环）

- 语法：`if let pattern = expr { ... } [else { ... }]`（表达式/语句，支持 `else if let`/`else if` 链；无 else 时类型 Unit，then 块需 Unit/Never 与 `if` 一致）与 `while let pattern = expr { ... }`（语句，类型 Unit；每轮重新求值 scrutinee，匹配则绑定并执行，否则退出）；模式复用 match 语法（通配/绑定/字面量/枚举嵌套/or-pattern），暂不支持 guard（清晰报错）
- 实现：parser 脱糖 `if let`→`match e { p => a, _ => b }`、`while let`→`loop { match e { p => body, _ => break } }`；AST 增 `Expr::MatchSugar{None,IfLet,IfLetNoElse,WhileLet}` 与 `MatchArm::synthetic`，sema 镜像 if/while 类型规则、跳过 synthetic 不可达诊断、scrutinee Never 诊断文案按 if let/while let；无需改 native_codegen/x64_codegen/fmt（格式化器基于 token）；LSP 新增模式绑定 hover/definition（match/if-let/while-let 共用）
- 语义：绑定只读、仅 then/body 可见（else 不可见）、可遮蔽外层；聚合绑定逃逸按值克隆；`break`/`continue`/`return`/`?` 正常工作；嵌套 if-let/while-let 受深度限制保护
- 测试：`tests/run/if_let`、`while_let`；probes `if_let_probe`、`while_let_probe`、`if_let_panic`（exit 101）；11 个 compile_fail（类型不匹配、Never scrutinee、无 else 非 Unit、绑定越界/else 作用域、or-pattern 绑定、body 类型等）；`tests/fmt/messy` +21 行；x64 跨目标 2 个 run + 3 个 probe 输出与金标一致（脱糖后零 x64 改动）

### Verification — real x86-64, real Windows PE64 imports, SSH/WSL remote runner (2026-12-19)

- 新增 `tests/tools/remote_run.py`（SSH 远程夹具运行器：Linux/Windows/WSL 三种传输；`--suite x64|run|probes|corpus|all`、`--fixture`、`--filter`、`--keep`、`--dry-run`、`--transport-test`、`--exe/--expect-exit/--expect-out`、`.win.*` golden 覆盖、args/stdin/env/`.hydrogen`/`noexec_fixture` 准备）与 `tests/tools/remote_run_selftest.py`（23 项通过：fake-ssh Linux 协议、真实 Windows 文件捕获、PE64 导入冒烟、WSL x64 子集）
- **真实 x86-64 验证**：`--platform wsl` 经 `win` 主机上的 WSL2（真实 Linux x86-64 内核）运行 `tests/x64` 正向/panic 夹具 **107 passed, 0 failed**（合并 Map/模式后；此前 98/98）；`--suite corpus`（run+probes）**103 passed, 0 failed, 27 skipped**（跳过项均为 x64 明确不支持：Channel/线程/IO/时钟/JSON；Map 解锁 13 例）；合计 210 个 x64 支持夹具在真实 x86-64 Linux 上全部通过（此前仅 qemu 用户态）；裸机 x86-64 主机仍不可用
- **真实 Windows 验证**：`tests/tools/pe64_run_smoke.cpp` 生成的 PE64（导入 KERNEL32 `GetStdHandle`/`WriteFile`/`ExitProcess`）在真实 Windows 上输出 `Hello from PE64 on Windows!`、退出码 7；PE64 写入器导入表/IAT/`FF 25` stub/Win64 入口实测工作；`docs/PE64_DESIGN.md` 更新验证结论与未验证项
- `docs/CROSS_PLATFORM.md` §6.10/§8、`docs/STABILITY.md`、`docs/COMPILER.md` 记录上述验证与 WSL 传输设计

### Added — x86-64 Linux 原生后端阶段三 d（泛型/trait/实例与静态方法）

- **泛型函数单态化**：`ensureFunction` 按 fn + 具体类型结构键实例化；`concrete()` 在每个查询前应用当前 `subst_`（与 ARM64 对齐）；统一 FIFO 工作队列按需发射函数/方法/lambda（lambda 任务携带外层 subst 快照）；覆盖泛型调用泛型/递归/互递归、嵌套 `Array<T>`/Option/Result/struct/enum、泛型体内闭包/lambda、`?`/match（guard/or）/`if let`/`while let`/for、泛型函数作为值、函数类型类型参数、HOF、const 初始化；实例化类型深度 32 / 工作队列预算 8192（与 ARM64 相同诊断，多态递归快速拒绝、无挂起）
- **泛型数据与方法**：泛型 struct/enum 的实例/关联/静态方法与方法级类型参数（含 trait 约束）、泛型枚举构造/匹配/方法、多 impl 块、嵌套泛型类型、递归方法
- **实例/静态方法**：inherent 实例方法与静态/关联函数（含按期望返回类型推断的静态方法）；接收者作为第 0 参数（RDI；Float trait impl 用 XMM）、聚合接收者在调用边界克隆、接收者先于实参从左到右求值；>6 整数/>8 Float 栈槽 ABI 覆盖（含 Float trait impl >8 参数）
- **trait 派发**：具体接收者与 `T: Trait` 约束的静态分派；默认方法（注入/覆盖、默认调用默认/被覆盖方法、`Self` 参数/返回、泛型 impl 与约束、原始/枚举/struct impl、多 trait 同名按约束选择、inherent 优先、默认方法捕获 self 的闭包）；泛型 `str(fn)` 输出 `<unprintable>`（解锁 `print_generic`）
- **测试**：`tests/x64/run_x64_tests.py` **123 passed, 0 failed**（98 正向/panic + 8 unsupported + 17 CLI/ELF；5 个旧负例转正、5 个新正向、4 个 panic、4 个新负例）；跨目标审计 143 用例 **105 金标一致 / 38 明确 `x64 backend:` 不支持 / 0 崩溃**（阶段三 c 为 79/64；解锁 26 例：alias2、concrete_trait_impl、functions、generic_enum、generic_enum_static、generic_infer、generic_method_generic_fn、generic_methods、generics、generics_more、import_main、many_params_methods、many_params_mixed、match_guards、more、print_generic、readme_sample、trait_default_methods、traits、traits_generic_more、traits_more、types_order、enum_value_semantics、eval_order_calls、struct_value_semantics、trait_default_dispatch）；ARM64 340/215、stability 44/44、fmt、x64 selftest、large-frame diff 通过；ASan/UBSan 通过（x64 123/123）
- **限制**：Map/Json、IO/时间/进程/网络/线程/FFI、`test` 模式、自定义比较器仍为清晰 `x64 backend:` 诊断；range/struct 模式为语言层尚未实现；全部 x64 验证仍为 ARM64+qemu（未在真实 x86-64 主机运行）；工作队列预算现在也计入 lambda/顶层函数（超大生成程序会得到清晰诊断而非编译）

### Added — x86-64 Linux 原生后端阶段三 c（闭包/函数值/高阶方法）

- **闭包表示与 ABI**（`docs/X64_BACKEND.md` §12）：函数值 = 堆块 `[fn_ptr, capture_0, ...]`（`h_rt_alloc`）；命名函数作为值为 8 字节 `[fn_ptr]`；间接调用 `R11=closure`、`RAX=[R11]`、**隐藏环境参数 `R10=closure+8`**、`call rax`；用户参数沿用既有 RDI..R9/XMM0-7/16B 栈槽模型、RSP 16 字节对齐、callee-saved 保持；lambda 体在用户函数后延迟发射（`lambdaN`），独立帧/返回标签，支持 `return`/`?`/`break`/`continue`
- **覆盖**：lambda（表达式/块体、零参/多参、显式类型、立即调用、嵌套/返回、聚合深克隆捕获、循环内捕获当次值）；命名函数作为值（变量/参数/返回/结构体字段/枚举负载/Option/Result/数组/`const`/`filled_array`/`if`/`match`）；函数类型变量与重新赋值、结构体函数字段调用、`Array<fn>` 方法、聚合中函数值格式化 `<unprintable>`；Array `map`/`filter`/`reduce`/`any`/`all`/`find`（空数组/短路/值语义克隆/嵌套）；Option `map`/`and_then`、Result `map`/`map_err`（负载克隆规则与 ARM64 一致、闭包内 `?`）；未新增运行时标签（复用 h_rt_alloc/arr_new/push/option_*）
- **测试**：`tests/x64/run_x64_tests.py` **110 passed, 0 failed**（84 正向/panic + 9 unsupported + 17 CLI/ELF；5 个旧负例转正、4 个新正向、3 个 panic、1 个新负例 `method_closure`）；跨目标审计 143 用例 **79 金标一致 / 64 明确 `x64 backend:` 不支持 / 0 崩溃**（阶段三 b 为 65/72，解锁 8 例）；ARM64 340/215、stability 44/44、fmt、x64 selftest、large-frame diff 通过；ASan/UBSan 通过（x64 110/110）
- **限制**：泛型函数/方法、trait/实例/静态方法（含 trait 默认方法）、Map/Json、IO/时间/进程/网络/线程/FFI、`test` 模式、Array 自定义比较器、range/struct 模式仍为清晰 `x64 backend:` 诊断；全部 x64 验证仍为 ARM64+qemu（未在真实 x86-64 主机运行）；闭包调用对聚合实参额外克隆一次（语义等价、分配略多）

### Fixed — ARM64 `Array<Never>` 字符串辅助空标签崩溃

- **症状**：`a.map(|x| panic("boom"))` 在 ARM64 上 `build` 报 `native assembler: undefined symbol ''`；x64 正确运行并 panic 101
- **根因**：diverging 闭包使 `Array<Never>` 的字符串辅助为 Never 元素调用 `ensureStrHelper(Never)`，其返回空标签后 `asm_.bl("")` 写入空 fixup
- **修复**：`appendValueSlot` 在辅助标签为空时输出占位 `<never>`（该打印路径运行期不可达，但辅助必须可汇编）；新增 `tests/run/map_panic_lambda`（exit 101，stderr `panic: boom`）；ARM64/x64 一致

### Stability — 编译器抗崩溃加固

- **嵌套深度保护**：Parser 增加嵌套深度计数器（`NestGuard`，限制 256，覆盖表达式/块/类型/模式/if/match/一元链），Sema 增加 AST 递归深度保护（`DepthGuard`，限制 512，覆盖表达式/语句/块/类型/模式），超限输出 `code is nested too deeply (limit N)` 诊断；修复深层括号/块/if/数组/类型以及超长左结合表达式链导致的栈溢出崩溃（原有 20k 深输入 SIGSEGV）
- **import 深度保护**：`loadFile` 限制 import 嵌套深度 256，超限输出 `import nesting too deep (limit 256)` 诊断；修复 8000 层 import 链崩溃
- **泛型实例化保护**：原生代码生成调度 `pushWork` 增加总量上限 8192 与实例化类型深度上限 32；递归多态递归（如 `fn f<T>(x:T){ f([x]) }`）原先在 `build` 时无限展开挂起，现快速报 `too many generic/helper instantiations ... recursive polymorphic recursion or excessive generic expansion is not supported`
- **有界诊断**：`formatDiagnostic` 对超长错误消息（>400 字符）与超长源码行（>240 字符）做窗口化截断，避免超大字面量/标识符输出百万级字节；caret 仍指向原位置
- **LSP/格式化器加固**：LSP `Content-Length` 严格数字校验、上限 64MiB，负数/超长/非法长度/坏 JSON/垃圾帧不再抛 `basic_string::_M_create` 异常或崩溃；`formatDiagnostic` 消息截断
- **稳定性测试**：新增 `tests/stability_smoke.py`（44 组：深嵌套/超长 token/畸形字节/无效 UTF-8/深 import/深层合法 build/空输入等，检查超时、信号退出、stderr 大小与 ASan/UBSan 报告）与 `tests/compile_fail/expr_depth_too_deep`；`make fuzz` 270 次编译器运行 0 失败
- 相关测试与审计计数：`run_tests.py` **380 passed, 0 failed**（run 82 + 原生运行 82 + compile_fail 98 + CLI 11 + 项目 8 + native 19 + probes 51 + native_test 3 + fmt 8 + HTTP 4 + LSP 13 + test_blocks 1）；冻结 golden 审计 **250/250**（run 82 + probes 51 + native 15 + compile_fail 98 + probe_compile_fail 4）；`tests/x64/run_x64_tests.py` **130/130**（107 正向/panic + 6 unsupported + 17 CLI/ELF）；跨目标审计 **148 用例：118 金标一致 / 30 明确不支持 / 0 崩溃**

### Removed — C++ 后端彻底移除

- 删除 C++ 代码生成与运行时（`src/codegen.*`、`runtime/h_runtime.hpp`、`tools/embed_runtime.py`、构建期嵌入运行时流程），H 程序只由自研原生后端直接生成 AArch64 机器码/ELF64，不再生成 C++、不再需要 `g++`/汇编器/链接器/libc/libm（FFI 程序按需动态链接 C/C++ 库）；编译器自身仍以 C++20 编写并用 C++ 编译器构建
- 原生后端成为默认且唯一后端；`--backend=cpp`、`--backend=auto`、`--emit-cpp` 明确拒绝并给出“C++ backend removed”诊断；`--backend=native` 保留兼容为无操作；`--release`/`--debug` 保留兼容为无操作（原生输出始终优化）
- `hydrogen test` 默认走原生 test 模式（worker 线程 + panic 捕获）；`hydrogen run/build` 默认产出原生静态/动态 ELF
- LSP 改用独立 `src/hjson.hpp` 处理 JSON-RPC，不再依赖生成代码运行时
- CLI/测试更新：`tests/run_tests.py` 移除 `--emit-cpp` 成功测试/`auto` 回退测试，改为验证移除后的明确报错与**默认后端无 PATH/CXX 时仍生成自包含 ELF**；测试总计 **340 passed, 0 failed**
- `tests/native_diff.py` 改为冻结 golden 回归审计（不再构建 C++ 参考）；`benchmarks/run_bench.py` 改为 native-only 口径（C++ 列仅手写参考程序）；sanitizer/fuzz/工具脚本同步移除 C++ 后端依赖

### Known limitations（1.0.0）

- x86-64 Linux 为阶段三 e 完成（全语言面：Map/IO/JSON、线程/Channel/TLS/test 模式、TCP/DNS/IPv6、C/C++ FFI/动态 ELF64、Box<T>/递归类型、dyn Trait、Int 范围/结构体/数组模式、迭代器协议、关联类型/泛型 trait 方法、同步原语、系统编程切片与钩子、Set、调用约定/`#[link_name]` 已完成；288 项 x64 测试、语料 172/182 金标一致；x64 语言面已无剩余 `x64 backend:` 不支持项（数组模式/`Set<T>`/系统钩子 §24、调用约定/`#[link_name]` SPEC §4.9；L1 内联汇编/naked 等除外）；仅 ARM64+qemu 与 WSL2 真实内核验证，裸机 x86-64 待测）；x86-64 Windows 为 W0–W5（IO/线程/TLS/Channel/test 模式/Winsock 网络/FFI 动态加载/图形音频，真机 768 项 + x64 173/173 可运行夹具 + games Windows 51；真实窗口/音频交互桌面人工验证 pending）；x86-64 Windows 为 W0（PE64 生成 + 元数据 + Win64 运行时 write/exit/alloc/entry + 共享 JSON；真实 Windows 上 `tests/windows` 142 项 + `tests/x64` 106/106；W2–W5 待做；Box/dyn/范围/结构体模式代码已随共享 x64 后端可用）；未自举
- 原生 TCP 仅 client 支持 IPv6，`tcp_listen` 仍 IPv4 0.0.0.0；无 TLS/DoT/DNS 缓存/search 域名；阻塞式超时重试（每 nameserver 2s）
- FFI 仍仅主线程；C `float`/`long double`/`__int128`、结构体/枚举按值、回调/数据符号、可变参数（x64 未设置 AL）、C++ 重载/模板不自动解析；不运行 `__libc_start_main`/atexit/静态析构/flush（x64 支持栈参数，ARM64 仍 >8 参数拒绝）
- 性能：fib 仍慢于 `-O3` C++ 约 1.8x、sieve 约 1.6x；普通数组容量上限 2^28、单次分配上限 4GiB（超限 OOM panic）；sort/loop_sum 更快；对 Go 本轮 4 项均不慢（fib 接近持平），对 Java 全胜；无通用边界检查消除/SSA/内联框架、Map 哈希与字符串构建器
- 稳定性：见上「Stability — 编译器抗崩溃加固」与 `docs/STABILITY.md`；用户程序无界递归/极深递归仍可能耗尽栈并由信号终止，bump allocator 不回收内存
- 新功能仍未做：`impl Trait`、泛型 trait 参数、关联类型默认值/相等约束、用户自定义迭代器/`IntoIterator` trait（内建 `Iterator<T>` 协议与关联类型/泛型 trait 方法已在 ARM64/x64 实现）、Windows W3–W5（Winsock/FFI DLL/图形音频）、L1 内联汇编/naked/freestanding、变量/类型调试信息、运算符重载、Windows 同步原语接入、宏/反射/`unsafe`、async/await、select/超时、正则/TLS/压缩/日期格式化、调试器 DWARF、LSP 顶层符号重命名/代码操作等；`dyn Trait`、`Box<T>`/递归类型与 range/struct 模式已在 ARM64 实现，x64/Windows 尚未接入
- 运行时堆来自 bump allocator 不回收；线程栈 1MiB 不回收；每线程创建有固定内存成本

## 0.4.0 — 2026-12-19

原生后端补全并发、C/C++ FFI 与 test 模式，运行时语义与 C++ 参考对齐，并进行第一轮架构级性能优化；官方测试矩阵 **249 项全部通过**（native run 48/48、语义探针 44/44、编译失败探针 4/4、native test 3 项）；差分审计 96/96 全通过（0 mismatch/0 unsupported）。C++ 后端仍为默认/参考后端，最终移除工作留待后续版本（见 ROADMAP）。

### Added — 原生并发（ARM64）

- `src/native_rt_thread.*`：纯系统调用 AArch64 线程/Channel 运行时（仅 clone/futex/mmap/exit 等 Linux 系统调用）；独立 1MiB 线程栈；`h_rt_thread_spawn/join/join_capture`、`h_rt_channel_new/send/recv/try_recv/close/is_closed/is_empty`；Channel 自旋锁 + FIFO 链表 + futex 事件字（无 lost wakeup）；闭包 ABI 兼容现有 codegen
- **TLS 线程身份**：`arm64.*` 新增 `ldaxr/stlxr/ldxr/stxr/ldar/stlr/dmb/clrex/yield/mrs TPIDR_EL0/msr TPIDR_EL0` 编码；主线程 `_start` 清零 TPIDR_EL0，worker 通过 `clone(CLONE_SETTLS)` 安装 ThreadState（arm64 clone tls 参数在 x3），`h_rt_panic` 读 TPIDR_EL0 区分主/worker 线程并在 worker 内捕获消息、唤醒 joiner 后 `exit(93)`（不终止进程）
- **线程安全分配器**：`h_rt_alloc` 全局自旋锁保护 bump/扩区，OOM 先解锁；`join_capture` 原子取走并清零错误，重复 join 返回 0
- codegen：`spawn`/`channel` 内建、`Channel<T>` 全方法、`JoinHandle.join()`；Channel 元素按类型提供 clone 回调；`tests/run/threads.hydro`、`thread_panic.hydro` 原生输出/退出码与参考逐字节一致
- 自测 `tests/tools/rt_thread_test.cpp`：并发 spawn/join、4×100 Channel 求和、String/Try/Option、Worker panic 捕获、多 worker 独立 panic、并发 alloc 压力、ABI（x19-x28/SP/TPIDR_EL0）等全部通过

### Added — 原生 test 模式

- `NativeCodegen::generate(testMode)`：每个 `test` 块生成独立函数，`h_main` 为测试运行器；每个测试在 worker 线程执行（`h_rt_thread_spawn` + `join_capture`），panic/assert 被捕获为 `test <name> ... FAILED: <msg>`，其余测试继续；输出格式对齐 C++ 参考（`test ... ok`、`N passed, M failed`、`no tests found`、失败 exit 1）
- `hydrogen test --backend=native` 与 `--backend=auto` 可用（`--emit-cpp` 仍仅 C++）；`tests/run_tests.py` 新增 `native_test/test_blocks`、`native_test/directory`、`native_test/failure_capture` 3 项

### Added — 原生 C/C++ FFI

- **动态 ELF**（仅当程序存在 `extern` 声明时启用；无 extern 程序继续静态自包含 ELF）：`src/arm64.*` 抽出 `resolveFixups` 并新增 `buildDynamicElf`：ET_EXEC（LOAD_BASE=0x400000），6 个 phdr（PT_PHDR/PT_INTERP=/lib/ld-linux-aarch64.so.1/两个 PT_LOAD/PT_DYNAMIC/PT_GNU_STACK），数据段 64K 对齐；PT_DYNAMIC（DT_NEEDED/DT_HASH/DT_STRTAB/DT_SYMTAB/DT_PLTGOT/DT_JMPREL/DT_RELA/DF_BIND_NOW 等）；GOT + 16B PLT 桩（adrp/ldr/br x16/nop）；R_AARCH64_JUMP_SLOT；eager 绑定
- `src/native_ffi.*`：C ABI 返回表（strlen=u64、atoi/abs=s32→sxtw、sin/cos=f64、atol/labs/llabs/atof/strcmp/memcmp/getpid/rand/read/write/open/close/sqrt/pow/fabs/floor/ceil/exp/log/getenv/puts/putchar/time 等）、`--ffi-abi name=kind` 覆盖、`--link` 映射（默认 libc+libm；m/stdc++/gcc_s/pthread/dl/rt→对应 DSO；未知裸名报错并提示 `.so`/路径）
- `src/native_rt_ffi.*`：`h_rt_str_to_cstr`（H String→NUL 结尾 C 字符串副本）；`src/native_codegen.*`：extern 调用（String 参数转换、返回值 s32/sxtw、u64、Bool 归一化、Float d0、char*→H String（NULL→空串）、Unit）、import 表与 PLT 标签、`NativeFfiOptions`（includes/libs/ffiAbi）、动态/静态分支
- **TLS 桥接**：FFI 动态 ELF 入口为 `h_ffi_entry`（保存 ld.so 装好的 glibc TCB 到 `h_ffi_tcb` 后跳 `_start`）；每次调用 C/C++ 前保存 H 线程状态并把 TCB 装入 TPIDR_EL0，返回后恢复；H 运行时/panic 语义不变；**FFI 仅保证主线程**
- `src/main.cpp`：`compileToNative` 透传 includes/libs/ffiAbi/testMode；`--ffi-abi` CLI；`--include` 非空校验（错误文本与 C++ 参考一致）；项目模式 `[ffi] includes/libs` 透传
- C/C++ 互操作：C 函数、`extern "C"` 包装的 C++ 共享库（`--link stdc++ --link libfoo.so`，`std::string`/异常捕获/全局构造实测通过）；直接 Itanium 修饰名可用字面名调用（阶段二拟提供 `--ffi-symbol` 别名）；异常不得穿越 H 帧；H 不使用 `__libc_start_main`（不运行 atexit/C++ 静态析构/stdio flush，库包装需自行 flush）
- 自测 `tests/tools/ffi_prod_test.cpp` 与 `docs/FFI_DESIGN.md`（设计/布局/ABI/TLS 桥/限制）

### Changed — 运行时语义对齐（C++ 参考）

- `tcp_read(fd, maxBytes<=0)` 改为 4096（对齐 C++ 参考）；`clock()` 改为“首次调用为纪元”的单调秒（对齐 `clock_seconds`）；`read_file` 目录→`Ok("")`；`write_file` 创建模式 0666；`exec` 实现 ENOEXEC `/bin/sh` 回退、fork/pipe/wait 错误文本对齐
- `parse_float`：支持 hex-float（含次正规/溢出/ERANGE 语义）；新增 `h_rt_str_parse_float_core`/`_json`（JSON 接受下溢/次正规）；`int(String)` 边界/错误文本对齐
- **JSON 浮点最短往返序列化**：精确十进制展开 + round-trip 搜索 + libstdc++ `to_chars` 的 fixed/scientific 规则；2000+ 随机/边界 double 与 `std::to_chars` 逐字节一致
- 数学：NaN 传播按 glibc 规则（qNaN C99 特例、sNaN 优先 quieted、pow(x,NaN) 选择顺序、保留 NaN 符号/payload）；新增 53 个 bit-exact NaN 用例

### Changed — 性能（第一轮）

- 标量局部变量提升到 callee-saved 寄存器 X19–X28（10 个；TPIDR_EL0 承担线程身份后 X20 可用；按函数预存/恢复）；表达式/赋值快速路径：
  - 整数复合赋值（`+=/-=/*=/&=|=|^=/=/=/%/<=/>>=`）直接操作寄存器（小立即数用 addi/subi）
  - 整数二元运算/比较直接寄存器操作；while/if 条件与整数比较分支融合（不再物化 0/1）
  - 函数调用：0/1 参数直接调用、多参数叶子直接装入 x0-x7/d0-d7（免栈搬运）；Int 数组 `sort()` 直连 `h_rt_arr_sort_int`（无比较器回调）
- 原生基准初步实测（非正式）：fib 159.78→约 91ms、loop_sum 135.85→约 42ms、sort 716.15→约 593ms、sieve 422.12→约 383ms；正式结果见 `benchmarks/RESULTS.md`（运行 `make bench` 后刷新）
- 性能剖析与后续路线：`docs/PERF_PLAN.md`（指令/周期级热点分解：Array<Bool> 位打包、排序内联/内省排序、运行时字复制、调用/条件优化、Map 哈希、字符串构建器等）

### Tests / docs

- `tests/run_tests.py`：**249 passed, 0 failed**（48 运行 + 1 测试块 + 47 编译失败 + 11 CLI + 8 项目 + 19 原生 + 48 原生运行差分 + 44 语义探针 + 3 原生 test 模式 + 8 格式化 + 4 HTTP + 8 LSP）；`tests/native_diff.py` 96 用例（run 48 + probes 44 + compile_fail 4）全部 native-pass，0 mismatch/0 unsupported；`NATIVE_UNSUPPORTED_RUN` 清空（全部 run 测试原生通过）
- `tests/tools/`：`rt_thread_test.cpp`、`ffi_prod_test.cpp`、`perf_probe/`、`ffi_proto/` 新增/扩展；`rt_str/io/json/net/math` 自测更新；`tests/native_probes/` 新增 8 个探针（channel_basic、threads_shared、thread_panic_join、channel_closed_panic、json_shortest_float、float_parse_hex、runtime_io_edges、clock_epoch）
- 文档：README/SPEC/COMPILER/ROADMAP/CHANGELOG 更新到 0.4.0；`docs/FFI_DESIGN.md`、`docs/PERF_PLAN.md`、`tests/tools/x64_notes.md`
- GitHub：公开仓库 https://github.com/XiaxiaStudio/hydrogen（v0.3.0 为基础备份；0.4.0 提交另行推送）

### Known limitations（0.4.0）

- 原生尚未支持：TCP DNS/IPv6（仍仅 IPv4 字面量与 `localhost`）；FFI 仅主线程；FFI 无头文件解析/ABI 自动推断（依赖内置表与 `--ffi-abi`）、无 `.rela.dyn`/数据符号/回调/>8 参数/可变参数；`--include` 仅非空校验；`_start`+`exit_group` 不运行 atexit/libc 静态析构；C++ 后端仍为默认/参考后端（尚未删除）；`hydrogen test` 默认仍走 C++ 后端（`--backend=native` 可用）
- 原生与 C++ 参考剩余差异：数学极端参数/NaN payload 已按 glibc 规则改进但仍非全面 bit-exact；TCP 错误文本/行为（DNS/IPv6 缺失）；bump 分配器不回收；线程栈/Channel 无界无回收、无取消/select/有界通道
- 性能：原生仍慢于 `-O3` C++（fib 约 3.1x、sieve 约 5.6x、sort 约 3.2x；`loop_sum` 约 43x 因 C++ 闭式折叠；真实循环与 Go 接近）；未做 Array<Bool> 位打包、内联/内省排序、SSA/寄存器分配等 P0/P1 项
- 新功能（`dyn Trait`/默认方法/关联类型/递归类型/宏/async/正则/TLS 等）、x86-64 H 后端、Windows 目标、自举仍未实现

---

## 0.3.0 — 2026-12-19

原生后端从“核心子集”升级为**完整核心语言 + 主要运行时内建**；交付 x86-64 编码器/ELF 基础设施；补充语义探针与全量差分审计；基础性能优化。

### Added — 原生后端（ARM64，`--backend=native`）

- **代码生成 v2（重写 `src/native_codegen.*`）**：完整核心语言覆盖——结构体（值语义/嵌套字段/字段函数）、枚举（负载/泛型）、`match`、`Option`/`Result`/`?`、闭包（按值捕获/嵌套/高阶/const lambda）、泛型单态化与方法、trait 静态分派（含泛型 impl）、固有/静态/字段函数调用、`Map`、`Array`/`String`/`Int`/`Float`/`Bool` 全部内建方法、`eprintln`、动态 `format`（含 `{{`/`}}`/错误 panic 消息）、值语义深拷贝、惰性 const（首次使用初始化一次）、左到右求值顺序（对齐 g++ 参考）、浮点精确 `fmod`（FMSUB 余数循环，含 `-0.0`）、NaN 比较与 `min/max/NaN` 语义、15 位有效数字 Float 打印
- **纯系统调用运行时模块**（全部 AArch64 机器码、无 libc/libm；每模块带独立自测与规范文档）：
  - `src/native_rt_str.*`：Array clone/slice/contains/sort/reverse/clear/join/pop/insert/remove（O(n log n) 堆排序）、String slice/trim/contains/starts_with/ends_with/replace/to_upper/to_lower/repeat/split/chars/hash、parse_int、parse_float（精确十进制，≤19 位有效数字与 `std::stod` 一致；>19 位约 0.13% 1 ulp 差、不接受 hex-float）
  - `src/native_rt_float.*`：`h_rt_float_to_str` 精确 15 位 `%g`（大整数精确提取、round-half-even、±0/inf/nan）；47 万+ 用例 0 差异
  - `src/native_rt_map.*`：Map new/len/clear/get/set/remove/contains/keys/values/clone（任意键 eq/clone 回调）
  - `src/native_rt_io.*`：env、read_line、read_file、write_file、now_ms、monotonic_ms、sleep_ms、clock、exec（pipe2+clone+dup3+execve+wait4，PATH 搜索，捕获 stdout；错误消息对齐参考）
  - `src/native_rt_json.*`：Json 节点构造器、parse（错误消息/字节位置对齐 `JsonParser`，含 `\uXXXX`/代理对/UTF-8）、stringify（对象键排序）、stringify_pretty（2 空格）、eq、is_*/as_*、get/at/len
  - `src/native_rt_math.*`：sin/cos/tan/log/exp/pow 双精度实现（Cody-Waite+FMA/Payne-Hanek/多项式+精确缩放/C99 pow 语义；独立测试 11092+ 用例，常规误差 ≤1–3 ulp）
  - `src/native_rt_net.*`：tcp_listen/accept/read/write/close/connect（IPv4 字面量与 `localhost`，MSG_NOSIGNAL）
- **内建接入**：`env/read_line/read_file/write_file/now_ms/monotonic_ms/sleep_ms/clock/exec`、JSON 全套（构造器/parse/stringify/方法/`==`/打印/数组/Map/Option 嵌套）、TCP 全套、`sin/cos/tan/log/exp`、`eprintln`、动态格式字符串
- **优化（基础轮）**：简单右操作数直接寄存器运算（免栈往返）、局部变量复合赋值/赋值快速路径、局部数组 `push`/变更方法直接槽写回、数组索引读写快速路径、方法接收者先于参数求值、`sort` 走运行时 O(n log n) 堆排序、`filled_array` 聚合元素克隆、动态格式单次构造
- **修复**：`h_rt_alloc` 分配总大小跨 `mmap` 被长度覆盖（导致每次分配重复 `mmap` 且 `realloc` 复制 16 MB）的既有缺陷；辅助函数 `bl` 后直接 `ret` 未保存 LR 导致死循环；`mov(rd, SP)` 被编码为 XZR（改为 `addi rd, SP, 0`）；`stLocal` 大偏移时寄存器冲突；浮点 `%` 改为精确 fmod；`min(NaN,x)` 条件码

### Added — x86-64 基础设施（独立交付，未接入主构建）

- `src/x64.hpp/.cpp`：x86-64 机器码编码器（整数/控制流/SSE2 浮点/寻址/fixup）与静态 ELF64 生成器（双 `PT_LOAD`、4KB/64KB/2MB 页对齐、`ET_EXEC`）
- `tests/tools/x64_selftest.cpp/.py`：152 指令用例/251 指令、290 项结构/金字节/ELF/错误检查、4 个 ELF 夹具；objdump+capstone 反汇编对照、readelf/自解析 ELF、qemu-x86_64 实跑验证通过
- `tests/tools/x64_notes.md`：API/指令矩阵/验证证据/未实现项/移植与集成指南
- 尚未接入 H 代码生成：x86-64 上的 H 后端未实现（`src/x64.*` 不加入主构建）

### Added — 测试、工具与文档

- `tests/native_probes/`：36 个语义探针（值语义、闭包捕获、求值顺序、浮点、const 惰性、JSON/字符串/数组方法、错误与边界等）+ 4 个编译失败诊断探针
- `tests/native_diff.py` + `tests/native_diff_report.md`：C++ 参考 vs 原生全量差分审计（run 48 + probe 36 + compile_fail 4；分类 native-pass/mismatch/unsupported/ref-fail；`--only`/`--json`/`--write-report`）
- `tests/tools/rt_*_test.cpp`：字符串/浮点/Map/IO/JSON/数学/TCP 运行时独立自测
- `tests/run_tests.py`：新增 `native_run_parity`（45 个 run 测试原生逐字节差分）与 `native_probes`（36 探针）；`native/auto_fallback` 改用并发程序触发回退
- 测试总数 **235 项**（48 运行 + 1 测试块 + 47 编译失败 + 11 CLI + 8 项目 + 8 格式化 + 4 HTTP + 8 LSP + 19 原生 + 45 原生运行差分 + 36 语义探针）；`make test-sanitize` 纳入新运行时模块与探针/run 原生构建扫描；fuzz 继续通过
- 文档：README/SPEC/COMPILER/ROADMAP/CHANGELOG 更新到 0.3.0（原生后端支持范围、已知差异、x86-64 状态、基准数据）

### Known limitations（0.3.0）

- 原生后端未支持：线程/Channel（`spawn`/`channel`/`JoinHandle`）、C FFI（`extern "C"`）、`--backend=native` 的 `test` 模式；TCP 无 DNS/IPv6/TLS；`exec` 无 ENOEXEC 回退；`read_file` 指向目录时与 C++ 参考行为不同
- 原生已知语义差异：`clock()` 返回开机单调秒（C++ 后端为进程启动相对秒）；JSON 浮点序列化用 15 位有效数字（>15 位有效数字与 C++ `to_chars` 最短往返可能不同）；`parse_float` 对 >19 位有效数字/下溢/阈值边界与 `std::stod` 有极少数差异；数学函数精度与范围见运行时说明
- 性能：原生后端仍比 `-O3` C++ 慢约 3.9–6.2 倍（未做寄存器分配/SSA/内联/循环优化；`loop_sum` 受 C++ 闭式优化影响）；默认后端仍为 C++；x86-64 H 后端未实现
- C++ 后端与语言限制同 0.2.0（无 `dyn Trait`、递归值类型、宏、async/await、调试器、正则/TLS 等）

---

## 0.2.0 — 2026-12-19

首个 0.2 里程碑版本：核心语言稳定、完整工具链、并发/FFI/JSON/TCP 与实验性自研原生后端。

### Added — 语言与运行时

- 并发：`spawn(fn) -> JoinHandle`、`JoinHandle.join()`、`Channel<T>`（`send`/`recv`/`try_recv`/`close`/`is_closed`/`is_empty`；多生产者）；线程内 panic 在 `join()` 时重新抛出
- C FFI：`extern "C" fn ...;` 声明；支持 `Int`/`Float`/`Bool`/`String` 参数与返回（返回还支持 `Unit`）；`--include`/`--link` 与 `hydrogen.toml` 的 `[ffi]`
- 内建 JSON：`Json` 类型、`json_parse`、`json_stringify`、`json_stringify_pretty`、`json_null`/`json_bool`/`json_int`/`json_float`/`json_string`/`json_array`/`json_object`；`Json` 访问/判断/转换方法、`==`/`!=`、打印
- 时间/进程/TCP 内建：`now_ms`、`monotonic_ms`、`sleep_ms`、`exec`、`tcp_listen`/`tcp_accept`/`tcp_read`/`tcp_write`/`tcp_close`/`tcp_connect`
- 示例：`examples/json_tool.hydro`（含 `data.json`）、`examples/http_server.hydro`（`/`、`/health`、404、`--once`）、`examples/http_client.hydro`

### Added — 自研原生后端（ARM64，`--backend=native`，实验性）

- 自写 AArch64 机器码编码器（`src/arm64.*`）：约 100 条指令形态、分支/绝对地址 fixup、标签解析
- 自写 ELF64 静态可执行文件生成器：双 `PT_LOAD`、64 KB 段对齐（兼容 4/16/64 KB 页内核）、无 `PT_INTERP`、无 section header
- 自写纯系统调用运行时（`src/native_runtime.*`）：`write`/`mmap`/`exit_group`；整数/字符串/布尔打印、`format`、字符串操作、bump 分配器、数组（新建/填充/push/排序）、`args()`、panic/断言
- 原生代码生成（`src/native_codegen.*`）：`Int`/`Float`/`Bool`/`String`/`Array<T>`、函数/递归、局部变量与帧、`if`/`while`/`for`/`loop`/`break`/`continue`/`return`、复合赋值、常量访问器、`PI`、`print/println/format/str/int/float/abs/min/max/sqrt/floor/ceil/round/filled_array/args/assert/panic/exit`、数组字面量/索引/赋值/`len/push/sort`、字符串 `+`/比较/`len/is_empty`
- 驱动集成：`--backend cpp|native|auto`；`auto` 在原生不支持时回退 C++ 后端；原生不支持时给出带位置的 `native backend: ...` 诊断；`--emit-cpp` 保持 C++ 后端
- 原生测试：`tests/native/` 15 个运行测试 + 自包含 ELF 验证（清空 `PATH`/`CXX` 构建）、`auto` 使用原生/回退、错误提示，共 19 项
- 基准脚本新增原生后端子表（运行时间、编译时间、ELF 大小）；4 个基准输出与 C++ 一致

### Added — 工具链

- 项目/包管理：`hydrogen.toml`（TOML 子集：`[package]`、`[dependencies]` 路径/git 内联表、`[ffi]`）、语义化版本约束（精确/`^`/`~`/`*`）、`hydrogen.lock`、`hydrogen new`/`init`、项目模式 `run`/`build`/`check`/`test`（`target/<name>`、`tests/test_blocks`）
- 格式化器：`hydrogen fmt [--check] [--quiet] [paths...]`；注释与换行保留、缩进/空格规范化、幂等；对全部示例和仓库 `.hydro` 文件格式化后测试保持通过
- LSP：`hydrogen lsp`（stdio JSON-RPC）：诊断（语法/语义，文件/行/列）、hover（声明签名、表达式类型、内建函数）、definition、formatting；`initialize`/`shutdown`/`exit`、`didOpen`/`didChange`/`didSave`/`didClose`
- CLI：`new`、`init`、`fmt`、`lsp`；`--backend`；`args`/`in`/`exit`/`err`/`flags` 测试辅助文件

### Added — 测试、基准与文档

- 端到端测试增至 **154 项**：48 运行 + 1 测试块 + 47 编译失败 + 11 CLI + 8 项目 + 19 原生 + 8 格式化 + 4 HTTP + 8 LSP
- `make test-sanitize` 覆盖新增源码、原生后端构建与 JSON/系统/并发运行测试
- `make fuzz`：确定性随机字节/token/示例变异 fuzz 冒烟（`tests/fuzz_smoke.py`），270 次运行 0 失败
- 基准扩展：Go（1.27.5）与 Java（OpenJDK 21.0.13）实现与测量；`benchmarks/RESULTS.md` 更新
- 文档：README 重写、SPEC 0.2（`extern`、Json/Channel/JoinHandle、新内建）、COMPILER 增补原生后端/工具链章节、ROADMAP 0.2 状态与 P0–P5 对照、本 CHANGELOG

### Fixed（0.2 开发期间修复的缺陷，节选）

- 运行时函数调用 `bl` 未保存 LR 导致返回地址被覆盖（原生后端打印/分配器/数组等运行时）
- `mov sp, x29` / `mov x29, sp` 使用逻辑指令编码错误（31 被解释为 XZR）；改用 ADD 立即数
- 16 KB 页内核上代码/数据段同页导致 RW 映射覆盖代码页（原生后端改为 64 KB 段对齐）
- `args()` 返回的 `argv` 字符串未转换为 H 长度前缀字符串导致读长度越界
- 原生 `%` 与移位/越界/填充数组的 panic 消息与 C++ 运行时不一致
- 格式化器：范围 `..`/`..=` 后多空格、枚举/match 逗号续行误缩进、泛型 `<` 前多空格
- 项目依赖解析：`semverSatisfies` 返回类型错误、循环依赖检测、git 依赖缓存与锁定
- LSP：测试管道读取需无缓冲 + 原始字节解析（避免 Python 缓冲与 `select` 交互问题）；hover 在声明/调用/局部变量的定位

### Known limitations

- 原生后端仅覆盖核心子集；性能未优化（基准比 `-O3` C++ 慢 5.3–7.9 倍，`loop_sum` 因闭式优化为 249x）；仅 ARM64 Linux；暂不支持测试模式、`Float` 打印、结构体/枚举/match/闭包/泛型/trait/Map/并发/FFI/JSON/TCP/文件/时间/进程
- 默认后端仍是 C++20（完整语言/性能）；`--backend=auto` 可按程序自动选择
- 无 `dyn Trait`、trait 默认方法、关联类型、泛型 trait 方法、`impl Trait`、运算符重载、递归值类型、宏、反射、`unsafe`
- 无 async/await、有界 channel、结构化并发；无调试器集成、完整 IDE 功能、包注册表
- 无正则、TLS、加密、压缩；TCP/HTTP 仅明文基础实现
- 基准中 Go/Java 仅 4 个短基准，含进程/JVM 启动；`loop_sum` 受 C++ 闭式优化影响，已如实说明

---

## 0.1.0 — 2026-12-18

首个可用版本。编译器、运行时、CLI、测试和基准全部从零实现。

### Added

- **编译器**（C++20，无第三方依赖）
  - 手写词法分析器：注释（含嵌套块注释）、数字/字符串字面量、转义、位置追踪
  - 递归下降 + 优先级分层表达式解析器
  - 可选分号/换行终止语句；`()`/`[]`/字面量内部允许换行
  - `fn`、`struct`、`enum`、`impl`、`trait`、`const`、`type`、`import`、`test` 声明
  - 静态类型系统：`Int`、`Float`、`Bool`、`String`、`Unit`、`Never`、`Array<T>`、`Map<K,V>`、`Option<T>`、`Result<T,E>`、结构体、枚举、函数类型
  - 局部类型推断；泛型函数/结构体/枚举/impl/实例方法/静态方法；方法自身类型参数；带约束的泛型方法；trait 泛型实现
  - 模式匹配：通配符、绑定、字面量、枚举变体、嵌套模式；模式矩阵穷尽性检查
  - `?` 操作符（Option/Result）；Result 错误类型一致性检查
  - trait 静态分派（类模板特化）；trait 约束在调用点检查；泛型 trait 实现
  - 闭包按值捕获；函数值；高阶函数；泛型函数值；闭包捕获分析（无捕获生成 `[]`，有捕获生成 `[=]`）
  - 不可变默认（`let`）、可变变量（`var`）；可变性/闭包捕获修改检查
  - 常量惰性访问器（函数局部静态变量）；类型别名（支持标注、构造、静态方法、模式匹配）；模块导入（扁平命名空间、循环导入处理）
  - 结构体函数字段直接调用；字面量格式字符串编译期占位符检查
  - 错误诊断：文件:行:列、源码行、插入符
- **代码生成**
  - C++20 后端：结构体/枚举/泛型/方法/静态方法/闭包/模式匹配/trait 分派
  - GNU 语句表达式实现 `if`/`match`/块表达式，保持 `return`/`break`/`continue`/`?` 语义
  - 生成类型 `operator==` / `operator<<`
- **运行时**（header-only C++20）
  - `Option<T>`、`Result<T,E>`、`Unit`、`Bottom`
  - 打印/格式化（`{}`、`{{`、`}}`）；bool/float 专用格式；不可打印类型回退
  - 数组/字符串/Map/数值/布尔方法
  - `Array<Bool>`（`std::vector<bool>`）支持
  - 文件/环境/标准输入/命令行参数/时钟
  - panic/assert/exit 与退出码处理
  - 除零、越界、缺失键、移位计数检查
- **CLI**
  - `hydrogen run/build/check/test/version/help`
  - `--release`、`--debug`、`--emit-cpp`、`-o`
  - `$CXX` 选择 C++ 编译器
  - 嵌入运行时头文件，编译器自包含
- **测试**
  - 43 个运行测试、1 个测试块文件、47 个编译失败诊断测试、11 个 CLI 检查，共 102 项
- **基准**
  - fib、loop_sum、sieve、sort；C++/Python/Node.js 对比；输出校验
  - `benchmarks/RESULTS.md`、`benchmarks/latest_results.json`
- **文档**
  - README、语言规范、编译器架构、路线图、本变更日志

### Known limitations

- 后端生成 C++20，依赖系统 C++ 编译器；原生 SSA 后端/纯 C 后端未实现
- 无并发/异步、FFI、包管理器、格式化器、LSP
- 无 `dyn Trait`、trait 默认方法、关联类型、泛型 trait 方法
- 无递归值类型、宏、反射
- 字符串按 UTF-8 字节索引/切片
- 闭包捕获变量只读
- 泛型构造器在无法从实参推断时需要类型上下文
- 对 Go/Java 的 10%–30% 性能目标未在本地验证
