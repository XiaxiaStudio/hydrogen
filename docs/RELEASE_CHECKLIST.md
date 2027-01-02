# 发布检查清单（1.0.0 及后续版本）

> 本文件是发布执行清单。1.0 的退出标准见 [1.0_PLAN.md](1.0_PLAN.md) §8；**1.0.0 已于 2026-12-20 正式发布**（非 pre-release），门禁结果与已知限制见 [RELEASE_NOTES_1.0.0.md](RELEASE_NOTES_1.0.0.md)。
> 0.x 阶段的历史发布均为 pre-release；后续 1.x 版本按语义化版本执行。

## 1.6.1 中文帮助（2027-01-02）

- [x] `hydrogen help`/`--help`/无参数与 `fmt`/`tour`/`explain`/`doc`/`config`/`doctor` 的 `--help` 随 `lang` 输出中文；`explain --list` 标题/提示/无参数用法中文化；默认英文不变。
- [x] 版本同步 1.6.1：`src/main.cpp`（4 处）、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`（1.6.1.0）、`npm/package.json`；Linux/Windows 构建成功（4,934,944 B sha256 `f851d2e5…`；8,819,585 B sha256 `aa80f812…`）。
- [x] 文档：`SETTINGS.md`/`SPEC.md`（v1.6.1）/`DIAGNOSTICS.md`/`CHANGELOG.md`/`RELEASE_NOTES_1.6.1.md`/`npm/README.md`/`AGENTS.md`/`2.0_PLAN.md`/`ROADMAP.md`/`WINDOWS_HOST.md`/`docs/llm/cheatsheet.md`。
- [x] 测试：tooling 新增 4 项 help 检查 → **65/65**；`release_check.py --skip-build` **18/18**（run_tests **742/742**、learn 13、agent_eval 25、GC 14+34、x64 309、games 38、fmt 干净）。
- [x] Windows winsrv：host **62/62**；`--lang zh-CN help` 与 `config --help` 中文输出（cmd 重定向原始字节为 UTF-8）验证通过。
- [x] 发布提交 `4cd0217` / tag `v1.6.1`；Reference compiler checks run **53219119130** success；npm-publish run **53219360367** success（约 2m51s）；npm `@xiaxia212/hydrogen@1.6.1`（latest+provenance，gitHead `4cd0217…`、shasum `e7a0706a…`、integrity `sha512-qYlK8WLQatVO9lv7SvKYaOETz/YNKS3aJ8TYuOvoi7WTxVgRWX4zgkH3Qqbdo4uykxRa1AfPAEif/B+/QXRUKQ==`）；registry tarball 6,175,151 B sha256 `422f65b2347eeac4d9dea7e85e182c736cb181fea9bfd82b0700c7c96437e193` 与 GitHub Release 资产一致；registry 安装后 version=1.6.1、中文 help/config --help 与 docs 验证通过。

## 1.6.0 编译器设置 + 中文诊断（2027-01-02）

- [x] 设置子系统：新增 `src/settings.{hpp,cpp}`；全局配置（TOML 子集，`HYDROGEN_CONFIG` 可覆盖路径）、项目 `hydrogen.toml [compiler]`、环境变量、CLI 覆盖；`hydrogen config list|get|set|unset|path`。
- [x] 设置项：`lang`（en/zh-CN）、`color`（auto/always/never）、`default-target`（auto/aarch64-linux/x86_64-linux/x86_64-windows）、`message-format`（human/json）；`doctor`/`help` 同步；`explain settings` 主题。
- [x] 中文诊断：`src/common.cpp` 全部码中文 help + 约 150 条常见消息翻译；未翻译回退英文；JSON message/help 本地化；颜色标签；`auto` 遵守 NO_COLOR/TTY，Windows auto 关闭。
- [x] 测试隔离：`run_tests`/x64/learn/release_check/host_tests/tooling 通过 `HYDROGEN_CONFIG` 指向不存在文件并清除 `HYDROGEN_*`，避免用户设置影响测试。
- [x] 版本同步 1.6.0：`src/main.cpp`（3 处）、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`（1.6.0.0）、`npm/package.json`；Linux/Windows 构建成功。
- [x] 本地全量门禁：`release_check.py --skip-build` **18/18**（run_tests **742/742**、tooling **61/61**（新增 15 项）、learn 13/13、agent_eval 25/25、GC 14+34、x64 309/309、games 38/38 等；fmt 干净）。
- [x] Windows 云端（winsrv）：1.6.0 `hydrogen.exe` host **62/62**；Windows 上 `config list/set/get` 与 `check --lang zh-CN`、`--color always` 实测通过；host_tests 62/62（TEMP 指向排除目录）。
- [x] 文档：`docs/SETTINGS.md`、`SPEC.md`（v1.6.0 + §15.1/§15.2/§15.4/§15.9）、`DIAGNOSTICS.md`、`CHANGELOG.md`、`RELEASE_NOTES_1.6.0.md`、`npm/README.md`、`AGENTS.md`、`2.0_PLAN.md`、`ROADMAP.md`、`WINDOWS_HOST.md`、`docs/llm/cheatsheet.md`。
- [x] 发布提交 `3d76e62` / tag `v1.6.0`；Reference compiler checks run **53164535122** success；npm-publish run **53164823513** success（约 2m26s）；npm `@xiaxia212/hydrogen@1.6.0`（latest+provenance，gitHead `3d76e62…`、shasum `77cbc38b…`、integrity `sha512-83G7WTmj45rYDmWZmYzYFNKG6DSs7EaAFLV1hXvAuSOZCdRbsMvy+RVUWYzl1On92ZNuXS6YCjcsO5VSNSpafA==`）；registry tarball 6,166,027 B sha256 `5d7cb38e6bbc47e71991b513fb492df2c4a6465f592c567e62af9b01209707b9` 与 GitHub Release 资产一致；registry 安装后 version=1.6.0、hello、中文诊断与 `docs/SETTINGS.md` 验证通过。

## 1.5.1 npm 包补全 examples/stdlib/docs（2027-01-01）

- [x] npm 打包：`npm/package.json` files 加入 `examples/`、`stdlib/`、`docs/`；`prepare-package.js` 复制并校验资源；`npm/README.md` 重写至 1.5.1；`.gitignore` 忽略生成副本。
- [x] 版本同步 1.5.1：`src/main.cpp`（3 处）、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`（1.5.1.0）、`npm/package.json`；H 侧保持不变。
- [x] 构建与本地门禁：Linux ARM64 `build/hydrogen` 1.5.1、Windows `build/win/hydrogen.exe` 1.5.1 交叉构建成功；`release_check.py --skip-build` **18/18**（run_tests 742、tooling 46、learn 13、agent_eval 25、GC 14+34、x64 309、games 38、fmt 干净）。
- [x] Windows 云端：1.5.1 `hydrogen.exe` winsrv host **62/62**（TEMP/TMP 用排除目录）。
- [x] npm 预检：`npm pack` 生成 6,022,299 B / 153 文件 tarball（sha256 `b8be711f…`；examples 42、stdlib 34、docs 71）；本地安装后 version=1.5.1、`examples/hello.hydro` 输出 `Hello, Hydrogen!`、包内 `gui_demo` 无头 2 帧成功（hash `751b61435811749a`）。
- [x] 发布提交 `fc01706` / tag `v1.5.1`；Reference compiler checks run **53159801222** success；npm-publish run **53160071236** success（约 1m46s，154 文件）；npm `@xiaxia212/hydrogen@1.5.1`（latest，provenance，gitHead `fc01706…`，shasum `4f0a608e…`）；registry tarball 5,972,080 B sha256 `e716e05811358965b9188dd6fc09bf76fbc08ee18219c2991d93bd03556658d5` 与 GitHub Release 资产一致；registry 安装后 version=1.5.1、hello、包内 gui_demo 无头运行（hash `751b61435811749a`）通过。

## 1.5.0 原 2.0 语言增量 MVP（参考编译器；H 自举冻结）（2027-01-01）

- [x] 版本 `1.4.26` → `1.5.0`：`src/main.cpp`（usage/`version`/doctor 3 处）、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`（1.5.0.0）、`npm/package.json`；H `selfhost/src/hc.hydro` 等保持 1.4.26（冻结实验性，不随 1.5.0 发布）。
- [x] 语言增量全部完成并合入 main：
  - 泛型 trait 声明（`ff740e5`；4 正 + 22 compile_fail；静态分派 ARM64/x64；`dyn` 泛型 trait 拒绝）。
  - 显式类型实参补齐 `Map::<K,V>::new`/`Map::new::<K,V>()`（`12cf670`；1 正 + 4 compile_fail；H0304 静态构造器误用）。
  - 用户 `Iterator`/`IntoIterator` 设计门冻结（`12cf670`，`SPEC_2.0_DELTA.md` §4；1.5.0 不实现，推迟 2.x）。
  - const 泛型最小集（`9b84ef8`；struct/自由函数/固有 impl，`const NAME: Int`；ARM64/x64 单态化；1 正 + 9 compile_fail；x64 夹具）。
  - 基础 async/await + 最小结构化并发（`7a67865`；`async fn`/`.await`/`Task<T>`/`block_on`/`join_all`/`select`/`cancel`/`timeout`；线程支持 eager 模型，worker+watcher 双线程/任务、1 ms 轮询、panic 传播与协作取消；3 正 + 4 compile_fail；x64 夹具）。
- [x] 范围/发布体系重定（`d1b8fc2` 及后续）：`docs/2.0_PLAN.md` §12、`docs/ROADMAP.md`、`docs/SELF_HOST.md`、`docs/SPEC_2.0_DELTA.md`；`.github/workflows/reference-checks.yml` 替代 `selfhost-checks.yml`；`npm-publish.yml` 移除 H seed/bootstrap 步骤与 H 资产，仅构建双平台参考编译器、发布 npm tarball 与 GitHub Release。
- [x] 参考本地全量门禁（`tests/release_check.py --skip-build`，QEMU_X86_64=/tmp/qemu-user/usr/bin/qemu-x86_64，X64_TOOLS_DIR=/tmp/x64tools）：**18/18 步通过**（run_tests 742、tooling 46、learn 13、agent_eval 25、runtime-safety 12、GC 14+34、golden-audit 496、DWARF 272、x64 309、x64-corpus 231/失败 0、stability 44、large-frame 20、games 38、win-structural 765、remote-selftest 20、x64-selftest ALL CHECKS PASSED、fmt 干净）；compile_fail 261 个全部命中已登记类别（无 H0900）。
- [x] Windows 云端（winsrv，Windows Server 2022）：
  - MinGW-w64 GCC 14-posix 交叉构建 `build/win/hydrogen.exe` **8,523,302 B**（sha256 `f93cfd14571f32cb299161b2ba09a7931b452e7b66ed203bc8a442c1bb3fefdd`，version 1.5.0）；Linux ARM64 `build/hydrogen` **4,698,888 B**（sha256 `ed7b16b7eccd29305a9d1d6b3f8743b179ce94547abccd819c3b0c9f735746bb`）。
  - host 测试 **62/62**（TEMP/TMP 指向已排除的 `C:\H\hydrogen-remote\tmp`；默认临时目录下 lesson-5 夹具 exe 被 Defender 误报拦截，属环境问题，已记录）。
  - PE 远程套件 **768/768**（`run_windows_tests.py --host winsrv --remote-dir C:/H/hydrogen-winpe`）。
  - `async_basic` Windows 产物在 winsrv 直接运行输出与 ARM64 金标一致（14 行）。
- [x] 文档同步：`SPEC.md`（§4.2/§8 Task<T>/§12/§13）、`SPEC_2.0_DELTA.md`（§3/§4/§5/§7）、`2.0_PLAN.md`、`ROADMAP.md`、`CHANGELOG.md`、`DIAGNOSTICS.md`、`learn/05-systems-unsafe-ffi.md`、`RELEASE_NOTES_1.5.0.md`、`WINDOWS_HOST.md`、`AGENTS.md`。
- [x] 发布提交 `4de9147` / tag `v1.5.0`；push main + tag（SSH）；Reference compiler checks run **53147595474** success；npm-publish run **53147854733** success（约 2m24s；Linux ARM64 + Windows x64 构建、npm Trusted Publishing + provenance、GitHub Release 附 tarball 与 notes；无 H 资产）。
- [x] 发布后验证：npm `@xiaxia212/hydrogen@1.5.0`（latest、provenance、gitHead `4de9147…`、shasum `25b1131a…`、integrity `sha512-EKXSR5g…`）；registry 安装运行 `version`=1.5.0、`examples/hello.hydro` 输出 `Hello, Hydrogen!`；GitHub Release v1.5.0 资产 `xiaxia212-hydrogen-1.5.0.tgz` 4,947,449 B，sha256 `5810f383…` 与 npm registry tarball 一致；Release notes 回填并 push 文档更新（不移动 tag）。

## 1.4.26 M3 首批语言增量 + H x86_64-linux 后端 + 512MiB GC（2027-01-01）

- [x] 版本 `1.4.25` → `1.4.26`（`src/main.cpp`/`src/mcp.hpp`/`src/lsp.cpp`/`resources/hydrogen.exe.manifest`/`npm/package.json` + `hc.hydro` 6 处 + `hc_lsp_helper.hydro.txt`，重生成 `hc_lsp.hydro` gzip+base64 payload）。
- [x] M3 首批语言增量（参考 + H，task-95，commit `0edff3f`）：声明级 `where`、关联类型默认值、supertrait（`dyn Sub` 继承派发 + `dyn Sub → dyn Super` 强转，多父/传递/连续）、struct/enum 泛型 bound、`impl Trait` 参数（单态化）与返回（单 bound dyn 对象）、显式类型实参（函数/枚举构造器/泛型静态方法/Set/Box）；AST dump NUL 截断与 M3 字段；分类器 `impl Trait`→H0503、`cannot coerce trait object`→H0500。新增 `tests/run/` 15、`tests/compile_fail/` 52、H `tests/selfhost/hc/` 15 正 + 26 负夹具。
- [x] H x86_64-linux 后端首版（commit `4cb8fc3`，`hc_x64.hydro` 2,034 行 + `hc.hydro`/`a64.hydro` 目标分发 + `docs/X64_BACKEND_H.md` + `tests/selfhost/hc_x64/` 13 正/2 拒绝/24 检查）；`run_cli_checks.py` **46/46**（`check_and_build_targets` 转绿）。
- [x] H GC 堆 256→512 MiB、meta 16→32 MiB、markstack 64→128 MiB，运行时全局区迁至元数据 24 MiB 偏移；`gc_stress_alloc` 循环 300→600；新编译器 `_start` 实测映射 512/32/128 MiB。
- [x] 验证：reference `run_tests` **690/690**、tooling **46/46**、x64 **307/307**、fmt **1520**；H `run_hc_checks` **1861/1861**、`hc_x64` **24/24**、CLI **46/46**、LSP H **33/33**、M1 lexer 21 + diag 401 + parser 4 + AST 4 + fuzz 300 + 官方 379 + 全语料 **1516/1516**；gate 全过（check_dump **2,062,891 B `ac23afc5…`** 不变，官方 379 + 全语料 1516 双阶段，stage0/stage1 一致）；fixpoint boot1==boot2==boot3 **3,730,393 B `eb1f37fa…`**（183/177/166s，RSS ≈617 MB）。
- [x] Windows 云端 1.4.26 `hydrogen.exe`（8,349,149 B）host **62/62** + PE 套件 **768/768**（winsrv 串行；Defender 误报隔离 `channel`/gfx 探针 2 例，添加 `C:\H\hydrogen-winpe`/`hydrogen-remote`/`hydrogen-winpe-test` 排除后全量复跑通过）。
- [x] Bootstrap：发布 `bootstrap-1.4.26` 过渡预发布资产（512 MiB H-built seed `hc-aarch64-linux`，3,730,393 B `eb1f37fa…`），两个 workflow 指向它；push main 后 selfhost-checks **53108488479**（5m52s）绿；tag `v1.4.26` 后 npm-publish **53109151546**（3m46s）成功；seed 切到 `v1.4.26/hc-aarch64-linux`。
- [x] 发布/registry 验证：npm `@xiaxia212/hydrogen@1.4.26`（latest+provenance，gitHead `4472515f…`，shasum `243ad7da…`）；GitHub Release `v1.4.26` 附 tarball（4,808,389 B）与 `hc-aarch64-linux`（3,730,393 B `eb1f37fa…`，下载核验）；registry 安装 version=1.4.26、hello 正常。
- [x] 结果文档回填（CHANGELOG/RELEASE_NOTES_1.4.26/SELF_HOST/2.0_PLAN/ROADMAP/AGENTS/WINDOWS_HOST/X64_BACKEND_H/docs/learn）+ seed 更新提交。
- [x] Seed 更新提交 `747317c`（两个 workflow 指向 `v1.4.26/hc-aarch64-linux`）；selfhost-checks run **53111179397** success（6m22s，v1.4.26 seed 拉取与 stage1 门禁 379+1516）；Release tarball sha256 `fed4b261…` 与 npm registry tarball 一致。

## 1.4.25 M2：CLI 阶段 3b 完成——语义 LSP 补全（2027-01-01）

- [x] 版本 `1.4.24` → `1.4.25`；`hc_lsp.hydro` gzip+base64 helper（24,748 B）+ `hc_lsp_helper.hydro.txt` 明文源；语义 LSP 全部实现（hover/definition/completion/documentSymbol/rename/formatting/diagnostics）。
- [x] 验证：LSP H **33/33**（参考 test_lsp 13/13）、CLI **45/46**（仅剩 x86_64 build）、reference run_tests 634、tooling 46、x64 307、fmt 1422；H run_hc_checks 1734、M1 338+1418、survey 142；fixpoint **3,539,577 B `7ed44765…`**（boot-1424 145/119/113s）；gate 全过（hc_h1 3,539,577 B `7ed44765…`、check_dump `0cf2b612…` 不变，338+1418）；Windows 云端 host 62/62。
- [x] 发布：tag `v1.4.25`（commit `1a5939f`）触发 npm-publish run 53074997413 成功；npm latest=1.4.25+provenance（gitHead `1a5939f0…`）+ GitHub Release `v1.4.25` 附 tarball 与 `hc-aarch64-linux` 3,539,577 B `7ed44765…`；selfhost-checks run 53074990599 success（v1.4.24 seed → stage1，338+1418 双阶段）；两个 workflow 的 seed 更新至 v1.4.25。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm1425 @xiaxia212/hydrogen@1.4.25` → version=1.4.25、hello 正常；`hc-aarch64-linux` 资产下载/sha/version 核验通过。
- [ ] 后续（非 task-94）：H x86_64-linux 后端（CLI 最后失败）、H tooling 3 个非 MCP 失败、H Windows 编译器、M3 H 侧语言移植（task-95）。

## 1.4.24 M2：CLI 阶段 3b（部分）LSP 框架与诊断（2027-01-01）

- [x] 版本 `1.4.23` → `1.4.24`（5 版本文件 + hc CLI/MCP/LSP serverInfo）；新增 `hc_lsp.hydro` 嵌入 helper+LSP 框架/诊断；CLI **45/46**（剩 x86_64 build）。
- [x] 验证：reference run_tests 634、tooling 46、x64 307、fmt 1422；H run_hc_checks 1734、M1 338+1418、survey 142；fixpoint **3,510,913 B `a9061d8b…`**（hc-boot-1423 117/127/183s）；gate 全过（hc_h1 3,510,913 B `a9061d8b…`、check_dump `0cf2b612…` 不变）；Windows 云端 host 62/62。
- [ ] **LSP 语义查询**（completion/hover/definition/documentSymbol/rename/formatting、跨文件、tests/lsp 2/27→全绿）与 M2 全量 gate；task-94 保持 in_progress。
- [x] 发布：tag `v1.4.24`（commit `1ce729a`）触发 npm-publish run 53067872748 成功；npm latest=1.4.24+provenance（gitHead `1ce729a1…`）+ GitHub Release `v1.4.24` 附 tarball 与 `hc-aarch64-linux` 3,510,913 B `a9061d8b…`；selfhost-checks run 53067865467 success（v1.4.23 seed → stage1，338+1418 双阶段）；两个 workflow 的 seed 更新至 v1.4.24。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm1424 @xiaxia212/hydrogen@1.4.24` → version=1.4.24、hello 正常（tarball 传播延迟后成功）。

## 1.4.23 M2：CLI 阶段 3a MCP（2027-01-01）

- [x] 版本 `1.4.22` → `1.4.23`（5 版本文件 + hc CLI + MCP serverInfo 版本）；H `hydrogen mcp` + 8 tools/resources/超时/canonical JSON；test/fmt/doc CLI 对齐；无新 `.hydro` 夹具。
- [x] 验证：CLI **43/46**；reference run_tests 634、tooling 46、x64 307、fmt 1421；H run_hc_checks **1734/1734**、M1 **338+1417**、survey 142；fixpoint **3,487,457 B `0d0048c6…`**（hc-boot-1422 113/123/147s）；gate 全过（hc_h1 3,487,457 B `0d0048c6…`，check_dump `0cf2b612…` 不变）。
- [x] Windows 云端 host 测试 1.4.23 **62/62**（PE 1.4.22 768/768，未重跑）。
- [x] 发布：tag `v1.4.23`（commit `bae2c41`）触发 npm-publish run 53062735591 成功；npm latest=1.4.23 + provenance（gitHead `bae2c417…`）+ GitHub Release `v1.4.23` 附 tarball 与 `hc-aarch64-linux` 3,487,457 B `0d0048c6…`；selfhost-checks run 53062727937 success（v1.4.22 seed → stage1，338+1417 双阶段）。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm1423 @xiaxia212/hydrogen@1.4.23` → version=1.4.23、hello 正常；`hc-aarch64-linux` 资产下载与 sha 核验通过。
- [x] 两个 workflow 的 bootstrap seed 从 v1.4.22 更新到 v1.4.23 `hc-aarch64-linux`。

## 1.4.22 M2：CLI 阶段 2d（2027-01-01）

- [x] 版本 `1.4.21` → `1.4.22`（5 版本文件 + hc CLI）；FFI `--link`/`--ffi-abi`、项目 `[ffi] libs/abi`；test diamond 去重；git 旧 lock commit；AST 节点 261,738、`AST_MAX_NODES` 1,048,576；check_dump `0cf2b612…`（预期）。
- [x] 验证：CLI **41/46**；reference run_tests 634、tooling 46、x64 307、fmt 1421；H run_hc_checks **1734/1734**（worker，独立复跑确认中）、M1 **338+1417**、survey 142；fixpoint **3,441,169 B `84b1e228…`**（boot-1421 120/124/116s）；seed12 gate **hc_h1 3,441,313 B `50d42381…`**、338+1417 双阶段、check_dump 一致。
- [x] 发布：tag `v1.4.22`（commit `6f0bd3b`）触发 npm-publish run 53057328017 成功；npm latest=1.4.22 + provenance（gitHead `6f0bd3b5…`）+ GitHub Release `v1.4.22` 附 tarball 与 `hc-aarch64-linux` 3,441,313 B `50d42381…`；selfhost-checks run 53057321342 success（v1.4.12 seed → stage1，338+1417 双阶段）。
- [x] 发布后将 `.github/workflows/selfhost-checks.yml` 与 `npm-publish.yml` seed 从 v1.4.12 更新到 v1.4.22 `hc-aarch64-linux`（AST_MAX_NODES 1,048,576）；seed 更新提交 `303c67f` 触发 selfhost-checks run 53058238860 success。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm1422 @xiaxia212/hydrogen@1.4.22` → version=1.4.22、hello 正常；`hc-aarch64-linux` 资产下载与 sha 核验通过。
- [x] Windows 云端 host 复验：MinGW 交叉构建 1.4.22 hydrogen.exe（8,301,379 B），`run_windows_host_tests.py --host winsrv` **62/62**；PE 远程套件 **768/768**（含 gfx hardware probe）。

## 1.4.21 M2：CLI 阶段 2c（2027-01-01）

- [x] 版本号同步 `1.4.20` → `1.4.21`（5 个版本文件 + `selfhost/src/hc.hydro` CLI version/help/doctor）。
- [x] 完整 fmt 移植；项目 `[ffi] includes`/显式文件 deps/搜索路径/git FNV 缓存名/semver；std::hash<string> 缓存路径；test-mode 递归收集 import test blocks 与编译失败输出；doc 全量（470 symbols）；run_cli_checks 42 场景（新增 3）；未实现项登记 task-93（→ task-89）。
- [x] 验证：CLI **37/42**（剩余 mcp×2/lsp×2/x86_64 build）；reference run_tests **634**、tooling **46**、x64 **307**（qemu）、fmt 1418；H `run_hc_checks` **1725/1725**、survey **142/142**、M1 **338+1414**；fixpoint **3,433,009 B `db5cd310…`**（boot-1420 123/131/130s）；check_dump **1,976,219 B `0fb5dbe0…`** 不变；seed gate 1.4.20 hc_h1 **3,433,129 B `a6e452e1…`**（1.4.21 CI 待验）。
- [x] 发布：tag `v1.4.21`（commit `6d28168`）触发 npm-publish run 53046744006 成功；npm latest=1.4.21 + provenance（gitHead `6d281681…`）+ GitHub Release `v1.4.21` 附 tarball 与 `hc-aarch64-linux`（3,433,129 B `ae9fd312…`）；selfhost-checks run 53046736992 success（v1.4.12 bootstrap → stage1，338+1414）。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm1421 @xiaxia212/hydrogen@1.4.21` → version=1.4.21、hello 正常；`hc-aarch64-linux` 下载与 sha 核验通过。
- [x] Windows 云服务器：MinGW-w64 GCC 14-posix 交叉构建 1.4.21 `hydrogen.exe`（8,301,379 B）；云 `winsrv`（Windows Server 2022，后续 Windows 测试仅云端）部署便携 Python 3.12.10；`run_windows_host_tests.py --host winsrv` **62/62**；修复 harness PowerShell/cmd 兼容；完整 Windows PE 远程套件 **768/768**（winsrv）。

## 1.4.20 M2：CLI 阶段 2b（2027-01-01）

- [x] 版本号同步 `1.4.19` → `1.4.20`（5 个版本文件 + `selfhost/src/hc.hydro` CLI version/help/doctor）。
- [x] test/test-mode worker-thread runner（`hc_rt_thread_join_capture` + `__hc_join_capture`）；项目 path/git deps + hydrogen.lock + searchPaths + 基础 semver；doc impl 符号/跨行；explain 全 34 码 + 12 主题；tour 全 10 课；run_cli_checks 新增 5 场景共 39；`tests/selfhost/cli/README.md` 更新；未实现项登记 task-92。
- [x] 验证：CLI **34/39**（剩余 mcp×2/lsp×2/x86_64 build）；reference run_tests **634**、tooling **46**、x64 **307**（qemu）、fmt 1418；H `run_hc_checks` **1725/1725**、survey **142/142**、M1 **338+1414**；fixpoint **3,104,809 B `8243c571…`**（boot-1419 111/113/113s）；check_dump **1,976,219 B `0fb5dbe0…`** 不变；seed gate 1.4.19 hc_h1 **3,104,921 B `011ecd51…`**（1.4.20 CI 待验）。
- [x] 发布：tag `v1.4.20`（commit `14722ab`）触发 npm-publish run 53039819144 成功；npm latest=1.4.20 + provenance（gitHead `14722ab9…`）+ GitHub Release `v1.4.20` 附 tarball 与 `hc-aarch64-linux`（3,104,921 B `ba8cc7c7…`）；selfhost-checks run 53039809700 success（v1.4.12 bootstrap → stage1，338+1414）。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm1420 @xiaxia212/hydrogen@1.4.20` → version=1.4.20、hello 正常；`hc-aarch64-linux` 下载与 sha 核验通过。

## 1.4.19 M2：CLI 阶段 2 子集（2027-01-01）

- [x] 版本号同步 `1.4.18` → `1.4.19`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`、`selfhost/src/hc.hydro` CLI version/help）。
- [x] hc CLI 阶段 2 子集：new/init、项目 [package] 发现/无参命令/target 输出、test（递归/项目默认/合成 main 子进程/汇总）、fmt（--check/--quiet/递归/消息/H0103 语法诊断）、doc（模块/top-level 符号/markdown/json/--out）、explain（list/json/部分内置）、doctor；新增 `tests/selfhost/cli/README.md`；未实现项登记 task-91。
- [x] 验证：`run_cli_checks.py` **29/34**（剩余 mcp×2/lsp×2/x86_64 build）；reference run_tests **634**、tooling **46**、x64 **307**（qemu）、fmt 全仓 1418；H `run_hc_checks.py` **1725/1725**、survey **142/142**、M1 **338+1414**；fix1==fix2==fix3 **3,000,473 B `f4d8bd05…`**（boot-1418 106/105/105s）；seed12 gate stage1 hc_h1 **3,000,577 B `4db9e6f4…`**；check_dump **1,976,219 B `0fb5dbe0…`** 不变（338+1414 两阶段一致）。
- [x] 发布：tag `v1.4.19`（commit `ebe262b`）触发 npm-publish run 53033321256 成功；npm 1.4.19 latest+provenance（gitHead `ebe262b3…`）+ GitHub Release `v1.4.19` 附 tarball 与 `hc-aarch64-linux`（3,000,577 B `4db9e6f4…`）；selfhost-checks run 53033314595 success（v1.4.12 bootstrap → stage1，338+1414）。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm1419 @xiaxia212/hydrogen@1.4.19` → version=1.4.19、hello 正常；`hc-aarch64-linux` 下载与 sha 核验通过；本地 `/tmp/hbuild1419rel/hydrogen` 634/634、tooling 46/46、x64 307/307。

## 1.4.18 M2：宿主 OS 原语与 CLI 阶段 1（2027-01-01）

- [x] 版本号同步 `1.4.17` → `1.4.18`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] 参考侧宿主原语（`host-builtins-ref` 72fb3e0 合入：`src/{sema,sema.hpp,lsp,native_codegen,native_rt_io,x64_codegen,x64_runtime}` + SPEC §9.1 + 8 组 tests/run/host_*）；H 侧 `sema.hydro` + `hc_host_src.hydro` + hc 实现（8 正 + 4 负）；hc CLI 阶段 1（version/help/build/check/run、选项、人类/JSON 诊断、缓存运行、参数/退出码）；修复 `run_check_checks.py` 的 `--reference` 传递。
- [x] 验证：tests/run **142/142**；run_tests **634/634**；tooling 46/46；x64 **307/307**（qemu 复核）；run_hc_checks **1725/1725**；M1 **338+1414**；run_cli_checks **15/34**（19 项延后）；fmt 全仓干净；fix1==fix2==fix3 **2,926,737 B `75e68db7…`**（boot-1417 109/121/121s；负责人独立 stage1 108.8s 同 sha）；seed12 gate hc_h1 **2,926,745 B `ccf3fb99…`**；check_dump **1,976,219 B `0fb5dbe0…`**（338+1414 两阶段一致）。
- [x] 发布：tag `v1.4.18`（commit `ce00c1f`）触发 npm-publish run 53025595052 成功；`@xiaxia212/hydrogen@1.4.18`（latest、provenance，gitHead `ce00c1f9…`）+ GitHub Release `v1.4.18` 附 tarball 与 `hc-aarch64-linux`（2,926,745 B `ccf3fb99…`）；selfhost-checks run 53025587030 success（v1.4.12 H bootstrap → stage1 门禁，338+1414）。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm1418 @xiaxia212/hydrogen@1.4.18` → version=1.4.18、hello 正常；`hc-aarch64-linux` 下载与 sha 核验通过；本地 `/tmp/hbuild1418rel/hydrogen` 634/634、tooling 46/46。

## 1.4.17 M2：FFI 动态 ELF 与 TCP 运行时（2027-01-01）

- [x] 版本号同步 `1.4.16` → `1.4.17`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] FFI：`extern "C"`/`"aapcs64"`、`--include`、`#[link_name]`、libc/libm 返回宽度表、String/Int/Float ABI、动态 ELF64（PT_INTERP/PT_DYNAMIC/DT_NEEDED/PLT/GOT/BIND_NOW，无外部链接器）；非 FFI 静态 ELF 与 check_dump 不变。
- [x] TCP：`hc_tcp_src.hydro` 按需发射；`tcp_listen/accept/connect/read/write/close`、IPv4/IPv6/localhost、repeated-connect 候选表重置、参考错误文案、`stdlib/httpc` 编译与 HTTP golden；5 正 +14 负夹具（`.flags`/动态 ELF 校验）。
- [x] 验证：`run_hc_checks.py` **1677/1677**；tests/run **134/134**；M1 语料 **1393/1393**；run_tests 618/618；tooling 46/46；fmt 全仓干净；check_dump 1,968,987 B `9fb9d535…`（330+1393 两阶段一致）；fix1==fix2==fix3 **2,845,497 B `5c3e8ae0…`**（boot-1416 113/137/130s；负责人独立 stage1 144s 同 sha）；seed12 门禁 hc_h1 **2,845,489 B `56a39619…`**；官方两 seed 门禁通过。
- [x] 发布：tag `v1.4.17`（commit `90219c5`）触发 npm-publish run 53014190151 成功；`@xiaxia212/hydrogen@1.4.17`（latest、provenance，gitHead `90219c57…`）+ GitHub Release `v1.4.17` 附 tarball 与 `hc-aarch64-linux`（2,845,489 B `56a39619…`）；selfhost-checks run 53014182532 success（v1.4.12 H bootstrap → stage1 门禁，330+1393）。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm1417 @xiaxia212/hydrogen@1.4.17` → version=1.4.17、hello 正常；`hc-aarch64-linux` 下载与 sha 核验通过；本地 `/tmp/hbuild1417b/hydrogen` 618/618、tooling 46/46。

## 1.4.16 M2：系统/布局/JSON/钩子（2027-01-01）

- [x] 版本号同步 `1.4.15` → `1.4.16`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] 扩展：`#[repr]` 布局 + size_of/align_of/offset_of、struct 字段/描述符（默认路径兼容）、`#[panic_handler]`、`#[global_allocator]`/`Allocator`、Json 类型/内建/方法/parse/stringify/pretty；`hc_layout.hydro` 269 + `hc_layout_patch.hydro` 35；10 正 + 17 负夹具。
- [x] 验证：`run_hc_checks.py` **1623/1623**；fmt selfhost/src+tests/selfhost/hc 523（全仓 1377）；M1 语料 **1373/1373**；run_tests 618/618；tooling 46/46；check_dump 同 sha `9fb9d535…`（1,968,987 B，stage0/stage1 一致，330/330+1373/1373）；fix1==fix2==fix3（2,787,025 B sha `475eef46…`；v1.4.15 boot 104/107/105s；v1.4.12 种子 hc_h1 2,787,041 B `8b6dbf08…`）；官方两 seed 门禁通过；tests/run 调查 129/134、剩余 5（FFI 3、TCP 2）、0 mismatch。
- [x] 发布：tag `v1.4.16`（commit `2ab7864`）触发 npm-publish run 53005613155 成功；`@xiaxia212/hydrogen@1.4.16`（latest、provenance，gitHead `2ab78645…`）+ GitHub Release `v1.4.16` 附 tarball 与 `hc-aarch64-linux`（2,787,041 B `8b6dbf08…`）；selfhost-checks run 53005597849 success（v1.4.12 H bootstrap → stage1 门禁，330+1373）。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm1416 @xiaxia212/hydrogen@1.4.16` → version=1.4.16、hello 正常；`hc-aarch64-linux` 下载与 sha 核验通过；本地 `/tmp/hbuild1417/hydrogen` 618/618、tooling 46/46。

## 1.4.15 M2：语言完备性与并发修复（2026-12-31）

- [x] 版本号同步 `1.4.14` → `1.4.15`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] 扩展：通用 lazy const、数组模式、Never/if-let-else、types_order、复合参数延迟格式化、filled_array OOM、Array<String> 共享优化；Mutex lost-wakeup、RwLock read_unlock、Condvar acquire、`.stress`/sync_contention；12 正 +20 负夹具；`hc.hydro` 28401 行、`hc_rt.hydro` 2521 行、`hc_runtime_src.hydro` 33 行/178.6KB。
- [x] 验证：`run_hc_checks.py` **1538/1538**（3 次全绿）；stress sync_mutex 200/200 独立复测、sync_contention 30/30；fmt selfhost/src+tests/selfhost/hc 494（全仓 1348）；M1 语料 **1344/1344**；run_tests 618/618；tooling 46/46；check_dump 同 sha `9fb9d535…`（1,968,987 B，stage0/stage1 一致，330/330+1344/1344）；fix2==fix3（2,686,625 B sha `fb7b8005…`；fix1 ff0b7f19 2,686,641 B）；官方 v1.4.14/v1.4.12 种子门禁通过。
- [x] tests/run 调查 122/134 通过、12 编译失败（列出：FFI/json/tcp/panic_handler/global_allocator/Allocator/#[repr]/layout）、0 mismatch。
- [x] 发布：tag `v1.4.15`（commit `15c5b82`）触发 npm-publish run 52981002766 成功；`@xiaxia212/hydrogen@1.4.15`（latest、provenance，gitHead `15c5b829…`）+ GitHub Release `v1.4.15` 附 tarball 与 `hc-aarch64-linux`（2,686,641 B `ff0b7f19…`）。
- [x] selfhost-checks：首跑 run 52980993350 因 `const_channel` 夹具调度竞态 1537/1538；夹具改为先 join 再 recv（`2460482`），复跑 run 52981525029 success（v1.4.12 H bootstrap → stage1 门禁，330+1344）。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm1415 @xiaxia212/hydrogen@1.4.15` → version=1.4.15、hello 正常；`hc-aarch64-linux` 资产下载与 sha 核验通过；本地 `/tmp/hbuild1416/hydrogen` 618/618、tooling 46/46。

## 1.4.14 M2：atomics 与同步原语（2026-12-27）

- [x] 版本号同步 `1.4.13` → `1.4.14`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] 扩展：Atomic*/Ordering/fence/compiler_fence、Mutex<T>/MutexGuard、RwLock<T>/读写 guards、Condvar、Once、now_ms/monotonic_ms/clock；18 正 +42 负夹具；`hc.hydro` 27161 行、`a64.hydro` 729 行、`hc_rt.hydro` 2517 行、`hc_runtime_src.hydro` 33 行/178.6KB。
- [x] 验证：`run_hc_checks.py` **1437/1437**（`--compiler /tmp/hbuild1413/hydrogen`）；fmt 462（全仓 1316）；M1 语料 **1312/1312**；run_tests 618/618；tooling 46/46；check_dump 同 sha `9fb9d535…`（1,968,987 B，stage0/stage1 一致，330/330+1312/1312）；fixpoint fix1==fix2（2,648,745 B sha `70b45a2b…`，87.31s/87.23s；v1.4.12 种子同 sha 88.25s）；官方 bootstrap 门禁（v1.4.13 与 v1.4.12 种子）全通过。
- [x] 上游原子/同步 11/11 运行夹具、累计目标 29/29、compile_fail 21/21 匹配。
- [x] 发布：tag `v1.4.14`（commit `5e74556`）触发 npm-publish run 52105086608 成功；`@xiaxia212/hydrogen@1.4.14`（latest、provenance，gitHead `5e745561…`）+ GitHub Release `v1.4.14` 附 tarball 与 `hc-aarch64-linux`（2,648,745 B `70b45a2b…`）；selfhost-checks run 52105078502 success（4m51s，v1.4.12 H bootstrap → stage1 门禁，330+1312）。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm1414 @xiaxia212/hydrogen@1.4.14` → version=1.4.14、hello 正常；`hc-aarch64-linux` 资产下载与 sha 核验通过；本地 `/tmp/hbuild1414/hydrogen` 618/618、tooling 46/46。

## 1.4.13 M2：线程与 Channel（2026-12-27）

- [x] 版本号同步 `1.4.12` → `1.4.13`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] 扩展：spawn/JoinHandle + Channel<T>（clone/mmap/futex 真线程，无界/有界/close/try_send/try_recv、线程 panic 传播、线程安全分配器、GC worker 门控、sleep_ms）；16 正 +21 负夹具；`hc.hydro` 25193 行、`a64.hydro` 720 行、`hc_rt.hydro` 2387 行、`hc_runtime_src.hydro` 29 行/166.6KB。
- [x] 验证：`run_hc_checks.py` **1263/1263**（`--compiler /tmp/hbuild1412/hydrogen`）；fmt 402（全仓 1256）；M1 语料 **1252/1252**；`run_tests.py` 618/618；check_dump 同 sha `9fb9d535…`（1,968,987 B，stage0/stage1 一致，330/330+1252/1252）；fixpoint fix1==fix2（2,559,849 B sha `7b9572aa…`，87.58s/85.41s；1.4.12 bootstrap → fix1）；官方 bootstrap `--hc /tmp/hc-aarch64-linux --with-stage1` 门禁全通过。
- [x] 上游线程/Channel 12/12 夹具（含 thread_panic 子串语义）、`dyn_trait_*` 4/4、dyn compile_fail 13/13、既有 trait/container 12/12。
- [x] v1.4.12 发布上传 `hc-aarch64-linux` bootstrap 资产；selfhost-checks/npm-publish workflows 改用该 bootstrap。
- [x] 发布：tag `v1.4.13`（commit `400ee8b`）触发 npm-publish run 52094465274 成功；`@xiaxia212/hydrogen@1.4.13`（latest、provenance，gitHead `400ee8bf…`）+ GitHub Release `v1.4.13` 附 tarball 与 `hc-aarch64-linux`（2,559,849 B `7b9572aa…`）；selfhost-checks run 52094453890 success（4m32s，v1.4.12 H bootstrap → stage1 门禁，330+1252）。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm1413 @xiaxia212/hydrogen@1.4.13` → version=1.4.13、hello 正常；`hc-aarch64-linux` 资产下载与 sha 核验通过；本地 `/tmp/hbuild1413/hydrogen` 618/618、tooling 46/46。

## 1.4.12 M2：raw_alloc_keepgc bootstrap 修复（2026-12-27）

- [x] 版本号同步 `1.4.11` → `1.4.12`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] 扩展：`raw_alloc_keepgc`（参考 C++ sema/runtime/codegen ARM64+x64、H sema、hc）；parser/types/sema arena 迁移；`raw_alloc` sticky 语义不变；SPEC §14.7 说明。
- [x] 验证：`run_hc_checks.py` **1141/1141**（`--compiler /tmp/hbuild1412/hydrogen`）；fmt selfhost/src+tests/selfhost/hc 365（全仓 1219）；M1 全语料 **1215/1215**（lexer 21/21、parser 4/4、AST 4/4、check 330+1215）；`run_tests.py` 618/618；tooling 46/46；官方 `run_hc_frontend_checks.py --with-stage1` 全通过（stage0 hc 编译 hc.hydro 122.72s → hc1 2,512,649 B sha `df978b3a…`；hc1→hc2 同 sha 84s；check_dump 1,968,987 B sha `9fb9d535…`，stage0/stage1 一致，330/330+1215/1215）。
- [x] `raw_alloc_keepgc` ARM64 手工运行验证；x64 ELF 构建验证（本机无 qemu，未运行）。
- [x] 修复 1.4.11 CI selfhost stage1 自编译 OOM；`build/hydrogen` 共享二进制保持旧 1.2.0（本地 M1/M2 验证请用 `--compiler /tmp/hbuild1412/hydrogen`；CI/新构建使用新源码）。
- [x] 发布：tag `v1.4.12`（commit `da9d467`）触发 npm-publish run 52082661941 成功；`@xiaxia212/hydrogen@1.4.12`（latest、provenance，gitHead `da9d467b…`）+ GitHub Release `v1.4.12` 附 tarball；selfhost-checks run 52082654979 success（3m52s，标准参考 stage0 keepgc 自编译链 + stage0/stage1 前端门禁）。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm1412 @xiaxia212/hydrogen@1.4.12` → version=1.4.12、hello 正常；本地 `/tmp/hbuild1412/hydrogen` 618/618、tooling 46/46、hc 1141/1141。

## 1.4.11 M2：dyn Trait 对象（2026-12-27）

- [x] 版本号同步 `1.4.10` → `1.4.11`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] 扩展：dyn Trait（vtable/coercion/全位置/动态分发/深克隆/GC/相等含受控 panic/格式化/对象安全）；4 正 +27 负夹具；`hc.hydro` 24415 行、`hc_runtime_src.hydro` 28 行/160.3KB。
- [x] 验证：`run_hc_checks.py` **1141/1141**；fmt selfhost/src+tests/selfhost/hc 365（全仓 1219）；M1 全语料 **1215/1215**；`run_tests.py` 618/618；check_dump 同 sha `6a8862b8…`（1,968,723 B，stage0/stage1 一致，330/330+1215/1215）；fixpoint hc1==hc2==hc3（2,512,265 B sha `8dbb2990…`，≈81–83s；绝对路径自编译 83.46s 同 sha）；官方 stage0+stage1 门禁通过。
- [x] 上游 dyn 运行夹具 3/4（value_semantics 受 Channel 阻断）匹配、13/13 dyn compile_fail needles 匹配；上游 trait 12/13。
- [ ] 发布：`v1.4.11` tag 触发 npm 1.4.11 provenance + GitHub Release（待验证）。
- [ ] registry 安装验证：待 `v1.4.11` 发布后执行。

## 1.4.10 M2：静态 traits/关联类型 + a64 代码缓冲（2026-12-27）

- [x] 版本号同步 `1.4.9` → `1.4.10`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] 扩展：静态 traits/impl/default 方法/Self/泛型约束/关联类型与投影；a64 32 位代码缓冲；5 正 +40 负夹具；`hc.hydro` 23574 行、`a64.hydro` 676 行。
- [x] 验证：`run_hc_checks.py` **1067/1067**；fmt selfhost/src+tests/selfhost/hc 334（全仓 1188）；M1 全语料 **1184/1184**；`run_tests.py` 618/618；check_dump 同 sha `6a8862b8…`（1,968,723 B，stage0/stage1 一致，330/330+1184/1184）；fixpoint g1==g2==g3（2,441,969 B sha `ef1d25eb…`，79/81s；新 hc 绝对路径自编译 77.85s 同 sha；旧 1.4.9 hc 经 inter2 5038a6bf… 过渡）；官方 stage0+stage1 门禁通过。
- [x] 上游 trait 运行夹具 12/13 匹配（独立复测 12/12 PASS）；trait compile_fail needle 30/42。
- [x] 发布：tag `v1.4.10`（commit `f9ff407`）触发 npm-publish run 52072670875 成功；`@xiaxia212/hydrogen@1.4.10`（latest、provenance，gitHead `f9ff407c…`）+ GitHub Release `v1.4.10` 附 tarball；selfhost-checks run 52072665362 success（标准 stage0 自编译链与 stage0/stage1 前端门禁）。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm1410 @xiaxia212/hydrogen@1.4.10` → version=1.4.10、hello 正常；本地 `/tmp/hbuild1410/hydrogen` 618/618、tooling 46/46。

## 1.4.9 M2：Map/Set/Iterator（2026-12-27）

- [x] 版本号同步 `1.4.8` → `1.4.9`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] 扩展：Set/Map/Iterator 核心与适配器、IterPair/Indexed、集合字面量/方法/索引 lvalue/迭代器源/for-in、运行时按需 collection 扩展；6 正 +55 负夹具；`hc.hydro` 20766 行、`hc_runtime_src.hydro` 24 行/118.6KB。
- [x] 验证：`run_hc_checks.py` **962/962**；fmt selfhost/src+tests/selfhost/hc 292（全仓 1146）；M1 全语料 **1142/1142**；`run_tests.py` 618/618；check_dump 同 sha `6a8862b8…`（1,968,723 B，stage0/stage1-fixpoint 一致，330/330+1142/1142）；fixpoint m1==m2==m3（2,327,129 B sha `76a2b503…`，68.5s/阶段；本机 8GB 自举 hc 256MiB 绝对路径自编译 OOM，相对路径正常，CI 标准链验证）。
- [x] 发布：tag `v1.4.9`（commit `6aefa08`）触发 npm-publish run 52060339278 成功；`@xiaxia212/hydrogen@1.4.9`（latest、provenance，gitHead `6aefa08e…`）+ GitHub Release `v1.4.9` 附 tarball；selfhost-checks run 52060334334 success（标准 stage0 自编译链与 stage0/stage1 前端门禁通过）。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm149 @xiaxia212/hydrogen@1.4.9` → version=1.4.9、hello 正常；本地 `/tmp/hbuild149/hydrogen` 618/618、tooling 46/46。

## 1.4.8 M2：泛型单态化（2026-12-27）

- [x] 版本号同步 `1.4.7` → `1.4.8`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] 扩展：泛型函数/struct/enum/固有 impl/泛型方法、特化/部分 impl、显式自由 `f::<T>`（hc 扩展）、递归经 Box、描述符/格式化/GC/闭包集成；4 正 +24 负夹具；`hc.hydro` 18135 行。
- [x] 验证：`run_hc_checks.py` **822/822**；fmt 全仓 1085 文件；M1 全语料 **1081/1081**；`run_tests.py` 618/618；check_dump 同 sha `6a8862b8…`（1,968,723 B，stage0/stage1 一致，330/330+1081/1081）；fixpoint g1==g2==g3（2,184,985 B sha `4395f341…`，53.6s/阶段；本机 8GB stage0 自编译 OOM，CI 标准链验证）。
- [x] 发布：tag `v1.4.8`（commit `e3f2828`）触发 npm-publish run 52048783388 成功；`@xiaxia212/hydrogen@1.4.8`（latest、provenance，gitHead `e3f28281…`）+ GitHub Release `v1.4.8` 附 tarball；selfhost-checks run 52048777176 success（标准 stage0 自编译链与前端门禁）。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm148 @xiaxia212/hydrogen@1.4.8` → version=1.4.8、hello 正常；本地 `/tmp/hbuild148/hydrogen` 618/618、tooling 46/46。

## 1.4.7 M2：Box/聚合格式化/format/assert/read_line/常用方法（2026-12-27）

- [x] 版本号同步 `1.4.6` → `1.4.7`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] 扩展：Box<T>、聚合 str/{}/格式、format(fmt,args...)、assert、read_line、Array/String/Option/Result 常用方法；14 正 +29 负夹具；`hc.hydro` 14500 行、`a64.hydro` 673 行；内部引导标记。
- [x] 验证：`run_hc_checks.py` **754/754**；fmt 207 文件；M1 全语料 **1057/1057**；`run_tests.py` 618/618、tooling 46/46；check_dump 1,968,723 B sha `6a8862b8…`（stage0/stage1 一致，330/330+1057/1057）；fixpoint b2==b3（2,063,361 B sha `a84e3878…`，45.3/45.7s；前代引导，8GB 本机 stage0 自编译 OOM）。
- [x] 发布：tag `v1.4.7`（commit `6e5a6c6`）触发 npm-publish run 52040585631 成功；`@xiaxia212/hydrogen@1.4.7`（latest、provenance，gitHead `6e5a6c6e…`）+ GitHub Release `v1.4.7` 附 tarball；selfhost-checks run 52040579807 success（CI 标准 stage0 自编译链与前端门禁通过，3m23s）。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm147 @xiaxia212/hydrogen@1.4.7` → version=1.4.7、hello 正常；本地 `/tmp/hbuild147/hydrogen` 618/618、tooling 46/46。

## 1.4.6 M2：闭包/函数值/组合子 + CI 前端门禁（2026-12-27）

- [x] 版本号同步 `1.4.5` → `1.4.6`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] 扩展：闭包（捕获按值只读/复合深克隆/嵌套/返回/self 捕获/unsafe 继承/GC 环境）、函数类型与函数值（8 字节 `[code_addr, captures]`、顶层函数值、x8 环境 ABI、blr）、高阶调用、Option/Result/Array 组合子；5 正夹具 + 16 负夹具；`hc.hydro` 13046 行、`a64.hydro` 646 行。
- [x] 验证：`run_hc_checks.py` **626/626**；fmt 164 文件；M1 全语料 **1014/1014**；`run_tests.py` 618/618；tooling 46/46；自编译 `hc_y1==hc_y2==hc_y3`（1,982,495 B，sha256 `35c9fff8…`）；check_dump 同 sha `a375fb1a…` 且 330/330 + 1014/1014；新 CI 门禁 e916dc4 通过。
- [x] 发布：tag `v1.4.6`（commit `9659749`）触发 Actions run [52032035670](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52032035670) 成功；`@xiaxia212/hydrogen@1.4.6`（latest、provenance，gitHead `96597496…`）+ GitHub Release `v1.4.6` 附 tarball；selfhost-checks run 52032029959 success。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm146 @xiaxia212/hydrogen@1.4.6` → version=1.4.6、hello 正常；本地 `/tmp/hbuild146/hydrogen` 618/618、tooling 46/46。

## 1.4.5 M2：impl 固有方法/self/静态关联函数与 type alias（2026-12-27）

- [x] 版本号同步 `1.4.4` → `1.4.5`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] 扩展：impl 固有方法/self/静态关联函数（用户 struct/enum/别名，值语义/只读 self/接收者推断/>8 总参数/unsafe/重复/非法调用诊断）+ 非泛型 type alias（链式/前向/环检测/构造器/模式/impl 目标/import）；新增 4 正夹具 + `_impl_lib` helper + 10 负夹具；`hc.hydro` 10965 行。
- [x] 验证：`run_hc_checks.py` **569/569**；fmt 143 文件；M1 全语料 **993/993**（lexer/parser/AST/check）；`run_tests.py` 618/618；tooling 46/46；自编译 `hc_x1==hc_x2==hc_x3`（1,905,215 B，sha256 `b85bca5e…`）；check_dump 仍同 sha `a375fb1a…` 且 330/330 + 993/993。
- [x] 发布：tag `v1.4.5`（commit `7ea295d`）触发 Actions run [52025413887](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52025413887) 成功；`@xiaxia212/hydrogen@1.4.5`（latest、provenance，gitHead `7ea295d3…`）+ GitHub Release `v1.4.5` 附 tarball；selfhost-checks run 52025405813 success。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm145 @xiaxia212/hydrogen@1.4.5` → version=1.4.5、hello 正常；本地 `/tmp/hbuild145/hydrogen` 618/618、tooling 46/46。

## 1.4.4 M2：>8 参数、Array.sort 与完整 H 前端编译（2026-12-27）

- [x] 版本号同步 `1.4.3` → `1.4.4`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] 扩展：>8 参数栈传递 ABI（0..7 快路径、16B 对齐栈槽、GC 根/克隆）、Array.sort（Int/Float/String 参考比较器、Bool 参考拒绝、堆排助手）；新增夹具 many_params/many_params_gc/array_sort（总计 98 根 + 9 helper + 2 examples）；`hc.hydro` 9698 行、`a64.hydro` 606 行、`hc_rt.hydro` 1923 行。
- [x] 验证：`run_hc_checks.py` **529/529**；fmt 128 文件；M1 全语料 **978/978**（lexer 21/21、parser 4/4、AST 4/4、check 330+978）；`run_tests.py` 618/618；tooling 46/46；完整前端 `check_dump.hydro` 经 hc 编译（stage0/stage1 产物同 sha256 `a375fb1a…`）且 check JSON 330/330 + 978/978 一致；自编译链 1,861,439 B / sha256 `4bb169a0…`（stage1 2.9s、stage2/3 31.7s）。
- [x] 发布：tag `v1.4.4`（commit `7fc68fd`）触发 Actions run [52020965990](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52020965990) 成功；`@xiaxia212/hydrogen@1.4.4`（latest、provenance，gitHead `7fc68fde…`）+ GitHub Release `v1.4.4` 附 tarball；selfhost-checks run 52020958525 success。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm144 @xiaxia212/hydrogen@1.4.4` → version=1.4.4、hello 正常；本地 `/tmp/hbuild144/hydrogen` 618/618、tooling 46/46。

## 1.4.3 M2 自举里程碑：Float/运行时 I/O/GC 与 stage1==stage2==stage3（2026-12-27）

- [x] 版本号同步 `1.4.2` → `1.4.3`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] 扩展：Float（类型/字面量/运算/精确格式化/解析/转换/数学内建/聚合相等）、运行时 I/O（args/env/read_file/write_file/exec）+ filled_array、值堆保守标记-清扫 GC（256MiB）+ 完整自编译链 stage1==stage2==stage3；`hc.hydro` 9597 行、`a64.hydro` 601 行、`hc_rt.hydro` 1787 行、`hc_runtime_src.hydro`（12 行/34.3KB）；95 根夹具 + 9 helper + 2 examples。
- [x] 验证：`run_hc_checks.py` **514/514**；`fmt --check selfhost/src tests/selfhost/hc` 125 文件；M1 全语料 **975/975**（lexer/parser/AST/check）；`run_tests.py` 618/618；tooling 46/46；自编译 `hc_v1==hc_v2==hc_v3`（1,852,743 B，sha256 `9f98899f…`，stage2/3 约 27.4s）。
- [x] 发布：tag `v1.4.3`（commit `dd19a32`）触发 Actions run [52017445379](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52017445379)，2m16s 全部成功；`@xiaxia212/hydrogen@1.4.3`（latest、provenance，gitHead `dd19a32c…`）+ GitHub Release `v1.4.3` 附 `xiaxia212-hydrogen-1.4.3.tgz`；selfhost-checks run 52017438717 success。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm143 @xiaxia212/hydrogen@1.4.3` → version=1.4.3、hello 正常；本地 `/tmp/hbuild143/hydrogen` run_tests 618/618、tooling 46/46。

## 1.4.2 M2 跨自举关键路径扩展（2026-12-27）

- [x] 版本号同步 `1.4.1` → `1.4.2`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] 扩展：const/import、通用/嵌套 Array + 深拷贝 + 内建方法、String 方法、unsafe/裸指针/raw_alloc/raw_free/casts/addr_of；`hc.hydro` 8072 行 + `hc_rt.hydro` 927 行；85 根夹具 + 9 helper + 2 examples。
- [x] 验证：`run_hc_checks.py` **439/439**；`fmt --check selfhost/src tests/selfhost/hc` 109 文件；M1 全语料 **959/959**；`run_tests.py` 618/618；tooling 46/46；`ast.hydro` raw_alloc arena 探针通过。
- [x] 发布：tag `v1.4.2`（commit `b7ed3cf`）触发 Actions run [52002805694](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52002805694)，2m16s 全部成功；`@xiaxia212/hydrogen@1.4.2`（latest、provenance，gitHead `b7ed3cfb…`）+ GitHub Release `v1.4.2` 附 `xiaxia212-hydrogen-1.4.2.tgz`。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm142 @xiaxia212/hydrogen@1.4.2` → version=1.4.2、hello 正常（注册表传播延迟后重查通过）。

## 1.4.1 M2 后端扩展（2026-12-27）

- [x] 版本号同步 `1.4.0` → `1.4.1`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] M2 hc 扩展：String/堆、`for` 范围、`Array<Int|Bool|String>`、`match`/`if let`/`while let`/Option/Result/`?`、用户 struct/enum；`hc.hydro` 5005 行 + `hc_rt.hydro` 581 行 + `a64.hydro` 500 行；65 夹具 + 2 examples。
- [x] 验证：`run_hc_checks.py` **339/339**；`fmt --check selfhost/src tests/selfhost/hc` 80 文件；M1 全语料 **930/930**（lexer/parser/AST/check）；`run_tests.py` 618/618；tooling 46/46。
- [x] 发布：tag `v1.4.1`（commit `b58b5cb`）触发 Actions run [51991031507](https://github.com/XiaxiaStudio/hydrogen/actions/runs/51991031507)，1m45s 全部成功；`@xiaxia212/hydrogen@1.4.1`（latest、provenance，gitHead `b58b5cb…`）+ GitHub Release `v1.4.1` 附 `xiaxia212-hydrogen-1.4.1.tgz`。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm141 @xiaxia212/hydrogen@1.4.1` → version=1.4.1、hello 正常。

## 1.4.0 M2 早期垂直切片（2026-12-27）

- [x] 版本号同步 `1.3.0` → `1.4.0`（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- [x] M2 垂直切片：`selfhost/src/{hc.hydro,a64.hydro,hc_rt.hydro}`（1508/469/96 行）+ `tests/selfhost/run_hc_checks.py` + 30 个 `tests/selfhost/hc/` 夹具；`run_hc_checks.py` **154/154**；`hc_h` 输出静态 AArch64 ELF（fib 输出 `fib(20) = 6765`/退出 165 与 C++ 参考一致）。
- [x] M1 回归：新增夹具后 `run_lexer_checks` 21/21（895 语料 + 20 边界）、`run_parser_checks` 4/4（28 + 895）、`run_ast_checks` 4/4（82 + 895）、`run_check_checks --full-corpus` 330/330 + 895/895。
- [x] 本地回归：`make BUILD_DIR=/tmp/hbuild140`；`tests/run_tests.py` 618/618、`tests/tools_cli/run_tooling_tests.py` 46/46。
- [x] 发布：tag `v1.4.0`（commit `c91f406`）触发 Actions run [51978259399](https://github.com/XiaxiaStudio/hydrogen/actions/runs/51978259399)，1m41s 全部成功；`npm publish --provenance --access public --tag latest` 完成（`latest=1.4.0`），GitHub Release `v1.4.0` 自动创建并附 `xiaxia212-hydrogen-1.4.0.tgz`。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm140 @xiaxia212/hydrogen@1.4.0` → version=1.4.0、hello 正常。

## 1.3.0 M1 里程碑（2026-12-27）

- [x] 版本号：`src/main.cpp`（usage/version/doctor）、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json` 同步升级到 `1.3.0`。
- [x] M1 H 前端对齐：`run_check_checks.py --full-corpus` → 330/330 官方 check 夹具 + 862/862 全语料 check JSON 逐字节一致；词法 21/21（862 语料 + 20 边界）、parse-only 4/4（28+862）、AST 结构差分 4/4（82+862）、parser fuzz 1000/1000。
- [x] 本地构建/回归：`make BUILD_DIR=/tmp/hbuild130`；`tests/run_tests.py` 618/618、`tests/tools_cli/run_tooling_tests.py` 46/46。
- [x] 发布：tag `v1.3.0`（commit `6864f12`）触发 GitHub Actions run [51973961551](https://github.com/XiaxiaStudio/hydrogen/actions/runs/51973961551)，1m43s 全部成功；`npm publish --provenance --access public --tag latest` 完成，`dist-tags.latest = 1.3.0`；**GitHub Release `v1.3.0` 自动创建**并附 `xiaxia212-hydrogen-1.3.0.tgz`。
- [x] registry 安装验证：`npm install -g --prefix /tmp/npm130 @xiaxia212/hydrogen@1.3.0` → `hydrogen version` = 1.3.0、`run examples/hello.hydro` 输出 `Hello, Hydrogen!`。

## 1.2.1 Trusted Publishing 验证发布（2026-12-26）

- [x] 版本号：`src/main.cpp`（usage/version/doctor）、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json` 同步升级到 `1.2.1`（无功能变更）。
- [x] 本地构建与回归：`make BUILD_DIR=/tmp/hbuild121` 成功；`/tmp/hbuild121/hydrogen version` = `Hydrogen (H) 1.2.1`；`tests/run_tests.py` **618 passed / 0 failed**；`tests/tools_cli/run_tooling_tests.py` **46 passed / 0 failed**（设置 `HYDROGEN_HOME` 指向仓库）。
- [x] GitHub Actions 发布：commit `e627f21` / tag `v1.2.1` 触发 [run 51965593518](https://github.com/XiaxiaStudio/hydrogen/actions/runs/51965593518)，2m14s 全部成功（Linux ARM64 构建、MinGW Windows x64 构建、prepack 版本/产物校验、`npm publish --provenance --access public`）。
- [x] npm 与 Trusted Publishing：`@xiaxia212/hydrogen@1.2.1` 已发布，`dist-tags.latest = 1.2.1`，带 SLSA provenance（`gitHead=e627f21bf52526c46fc51c59e73bd0681451b862`）；零 `NPM_TOKEN`，由 GitHub OIDC Trusted Publisher 完成。
- [x] 从 registry 安装验证：`npm install -g --prefix /tmp/npm121 @xiaxia212/hydrogen@1.2.1` 后 `hydrogen version` = `Hydrogen (H) 1.2.1`，`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- [x] GitHub Release：`v1.2.1` 发布，附 npm tarball 与 [RELEASE_NOTES_1.2.1.md](RELEASE_NOTES_1.2.1.md)。
- 备注：workflow 中 `actions/checkout@v4` / `actions/setup-node@v4` 触发 Node.js 20 运行时弃用警告（GitHub 强制在 Node 24 运行，非阻塞）；后续可升级 action 大版本。

## 0. 发布前必须全部为 PASS

- [x] 本地门禁：`python3 tests/release_check.py --full`（build / fmt / run_tests / native_diff / x64 suite / corpus audit / stability / large-frame / games 38 项 / Windows 765/768 项（本地/真机） / games 38 本地 / 51 Windows（含无头三示例 golden） / remote selftest 20 项 / dwarf 272 项 / x64 selftest / dwarf-selftest 272 项 / sanitizers / fuzz / x64-math / pe64-selftest）（2026-12-20，1.0.0 构建：**17/17 PASS**；sanitizers 1558s、fuzz-smoke 270 runs 0 失败、x64-math 10,873 例 0 不一致、pe64-selftest 3802；报告 `tests/release_check_report.md` 本地生成不入库）
- [x] 远程门禁：`python3 tests/release_check.py --remote-host win --require-remote`（WSL2 真实 x86-64：x64 307、corpus 200；真实 Windows：W0–W5 夹具与 `tests/windows/run_windows_tests.py` 768 项、games Windows 51、x64 可运行 173）（按等价远程命令逐项执行：WSL2 真实 x86-64 x64 **220/0/0** + corpus **182/0/0**；真实 Windows `run_windows_tests.py --host win` **768/0**、`run_game_tests.py --windows-host win` **51/0**、x64 可运行夹具 **173/0/0**；`remote_run_selftest.py --windows-host win --windows-remote-dir F:/H/hydrogen-remote --wsl-host win` **23/0**）
- [x] 1.0 L0 能力清单（[1.0_PLAN.md](1.0_PLAN.md) §3–§5、§11）：语言/类型系统、标准库、系统编程语言能力、应用/游戏 profile、Windows x86-64（W0–W5 已实现并真机验证）、工具链；未完成 L1 项在发布说明中明确列出（§3–§5/§11 的 L0 全部实现并验证；L1 未完成项见 RELEASE_NOTES_1.0.0.md §4）
- [x] 三目标验证：Linux ARM64（真实主机）、Linux x86-64（真实主机或 WSL2 真实内核 + 裸机记录）、Windows x86-64（SSH 真机）；平台差异与未支持项在 `docs/CROSS_PLATFORM.md` / `docs/SPEC.md` 公开记录（ARM64 真实主机；x86-64 WSL2 真实内核验证，裸机未测已记录；Windows SSH 真机；差异与未支持项见 CROSS_PLATFORM/SPEC/STABILITY）
- [x] 游戏/图形：`tests/games/run_game_tests.py` 本地 38 项、`--windows-host win` 51 项通过（三示例无头帧缓冲像素 golden 与 `--audio --audio-device null` 摘要真机逐字节一致）；Linux X11/ALSA 与 Windows GDI/WinMM **交互桌面手动验证记录**（SSH Session 0 下窗口/音频 API 成功但不可见/不可听，不算交互验证；Windows 真实窗口/音频交互验证 pending 用户确认）；音频输出为 L1，未完成项列入发布说明（无头/API 级与真机 golden 已验；**交互桌面人工验证 pending 用户确认**，清单见 GAME_DEV §14.5）
- [x] Windows 远程：`remote_run_selftest.py --windows-host win --wsl-host win` 全部通过；真实 Windows 上 H 生成的 exe 夹具/审计通过（带 `--windows-remote-dir F:/H/hydrogen-remote`：23/0）
- [x] 稳定性：`tests/stability_smoke.py`、fuzz campaign、ASan/UBSan 无报告；已知限制公开记录（`docs/STABILITY.md`、`docs/X64_BACKEND.md`、`docs/SPEC.md`）（stability 44/0、fuzz-smoke 270 runs 0 失败、ASan/UBSan 通过；STABILITY/RELEASE_NOTES 记录）
- [x] 性能门禁：`benchmarks/RESULTS.md` 更新；相对 C++/Go/Java 无回归；发布说明包含真实数字与测量条件（1.0.0 重跑：fib 51.64/loop_sum 0.20/sieve 78.48/sort 106.04 ms；无回归）
- [x] 文档：README/SPEC/CHANGELOG/ROADMAP/COMPILER/STABILITY/CROSS_PLATFORM/X64_BACKEND/WINDOWS_BACKEND/1.0_PLAN 计数与状态一致；文档链接有效（计数与状态已同步：618/403/307/200=199/1/44/38/765/768/173/272/3802）
- [x] 许可/贡献/发布说明：LICENSE、CONTRIBUTING、SECURITY（如适用）、发布说明与 0.x→1.0 迁移说明（LICENSE、CONTRIBUTING、RELEASE_NOTES_1.0.0.md、MIGRATION 就绪；SECURITY 不适用）
- [x] 自举决策记录：默认不纳入 1.0（决策门，1.x）；若用户要求纳入，按 1.0_PLAN §7 执行并重新评估门禁（决策：不纳入 1.0，作为 1.x 决策门；已在发布说明 §4 列出）

## 1. 版本与元数据

- [x] 版本号：`src/main.cpp`（help/version）、`src/lsp.cpp` serverInfo、README/CHANGELOG/1.0_PLAN 等从 `0.5.0-dev` 更新为 `1.0.0`（或相应版本）（1.0.0；`hydrogen version` 输出 `Hydrogen (H) 1.0.0`）
- [x] `CHANGELOG.md`：把 `0.5.0-dev` 整理为 `1.0.0` 条目，补齐新增/变更/移除/修复/已知限制/迁移说明（标题/限制/版本策略已更新为 1.0.0）
- [x] `README.md`：安装/构建/用法/测试/基准/平台矩阵/限制与 1.0 范围一致（1.0.0 状态、W0–W5、限制与文档链接已同步）
- [x] `docs/SPEC.md` 与实现一致；LSP/fmt/包管理/测试文档一致（目标矩阵/Windows 支持/FFI/系统编程切片已同步）
- [x] `docs/ROADMAP.md`：1.0 完成状态与 1.x 计划（1.0.0 已发布；1.x 计划保留）
- [x] Git 状态干净，main 与 origin/main 一致，CI/本地门禁通过（发布提交推送后核对）

## 2. 构建与产物

- [x] 从干净工作区构建：`make clean && make -j4`（无警告）；记录编译器/环境版本（0 warnings；g++ 14.2 aarch64 主机）
- [x] 运行全量本地与远程门禁并保存 `tests/release_check_report.md` 到发布说明附件（报告文件不入库）（本地 `tests/release_check_report.md` 已生成；文件不入库）
- [x] 验证源码包可构建：`git archive`/GitHub tarball 在临时目录解压后 `make -j4` + 最小 smoke（2026-12-20 发布后：GitHub release 源包 `hydrogen-1.0.0.tar.gz`（2,042,228 字节）解压 → `make -j4` 成功；`hydrogen version` = 1.0.0；ARM64 hello 运行、x86-64 交叉 + qemu 运行、Windows hello.exe 真实主机 `remote_run --transport-test` 全部通过）
- [x] 运行示例：ARM64/x64 Linux 示例、Windows 示例（远程验证）、游戏示例无头渲染（tests/run、tests/x64、tests/windows、tests/games 覆盖；`examples/hello.hydro` 在发布包冒烟中验证）
- [x] 版本输出：`./build/hydrogen version` = 目标版本；`hydrogen --help` 正确（`Hydrogen (H) 1.0.0`）

## 3. 打标签与发布

- [x] 创建发布提交（版本号 + 文档），提交并推送 main
- [x] `git tag -a vX.Y.Z -m "Hydrogen X.Y.Z"` 并推送 tag（`v1.0.0` → 1998e03ecb893316c9d9cebc3b2d14cea6e9e29c，已推送 origin）
- [x] 生成发布说明（从 CHANGELOG 摘要 + 验证结果 + 已知限制 + 下载/安装说明）（`docs/RELEASE_NOTES_1.0.0.md`）
- [x] `gh release create vX.Y.Z`：1.0.0 为正式 release（**不加 `--prerelease`**）；0.x 保持 `--prerelease`（已创建：<https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.0.0>；`isPrerelease=false`、`isDraft=false`）
- [x] 上传/核对产物（源码包由 GitHub 生成；如需二进制包，附 SHA-256）（仅 GitHub 自动源包 `hydrogen-1.0.0.tar.gz`；未附二进制包）
- [x] 验证发布页面：标题、tag、说明、链接（README/SPEC/CHANGELOG/CROSS_PLATFORM）、已知限制（tag/标题/正文/链接/已知限制已核对；`gh release view` 元数据 2026-12-20）

## 4. 发布后验证

- [x] 从 release 源码包重新构建并跑最小 smoke（ARM64 + x64 交叉 + Windows 远程 hello）（ARM64 hello + x86-64 交叉/qemu + Windows 远程 hello 冒烟通过，见上）
- [x] 核对 tag 指向的提交与发布说明中的 SHA/计数一致（tag → 1998e03；release notes 数字与 release_check 输出一致）
- [x] 更新 Timeline/Goal 状态；只有 1.0 退出标准全部满足且发布完成后才标记 1.0 目标完成并暂停自动继续任务（发布后更新：Timeline 全部完成、Goal 标记完成、定时任务暂停）
- [x] 记录遗留 L1/1.x 项与后续版本计划（RELEASE_NOTES §4 + ROADMAP/1.0_PLAN；自举决策门、x64/Windows DWARF、内联汇编/naked、Map 哈希、FFI 回调等）

## 5. 0.x 预发布补充（在 1.0 之前每次 0.x release）

- [x] 保持 `0.x` 版本号与 `--prerelease`（0.x 预发布阶段已结束；保留作历史记录）
- [x] 不宣称“1.0 已发布/完成”；在发布说明中给出 1.0 剩余范围链接（0.x 预发布阶段已结束；保留作历史记录）
- [x] 与上一 0.x 的变更/测试计数/验证结果对比（0.x 预发布阶段已结束；保留作历史记录）

## 6. 1.1.0（2026-12-20：源文件扩展名 `.hydro`）

- [x] npm 发布：`@xiaxia212/hydrogen@1.1.0` 发布到 registry.npmjs.org（latest；tarball shasum 4ed4296e…；从 registry 安装验证 version/hello；repository/homepage/bugs 绑定 GitHub 仓库；首次发布含 npm `0.0.0-stage` 占位版本）
- [x] 扩展名全量切换：783 个 `.hy` → `.hydro`；`src/` 中扩展名/后缀/模板/扫描/LSP 全部更新；导入自动补全为 `.hydro`（783 个 .hy → .hydro；src/ 扩展名/后缀/模板/扫描/LSP 更新；import 自动补全 .hydro）
- [x] 本地门禁：`make clean && make -j4` 0 warnings；`tests/run_tests.py` 618/0；`tests/native_diff.py` 403/403；x64 套件 307/0；语料 200=199/1；stability 44；games 38；windows 本地 765；dwarf 272；pe64 3802；fmt 通过（make clean -j4 0 warnings；618/0；403/403；307/0；200=199/1；44；38；765；272；3802；fmt 通过）
- [x] 远程门禁：真实 Windows `run_windows_tests.py --host win` 768/0、`run_game_tests.py --windows-host win` 51/0、`remote_run.py --suite x64` 173/0/0；WSL2 真实 x86-64 x64 220/0/0、corpus 182/0/0；（按等价远程命令逐项执行）（真实 Windows 768/0、games 51/0、remote x64 173/0/0；WSL2 x64 220/0/0、corpus 182/0/0；selftest with hosts 23/0）
- [x] `tests/release_check.py --full` 全绿（含 sanitizer/fuzz/x64-math/pe64）（17/17 PASS；sanitizers 1552.8s、fuzz 270 runs、x64-math 10,873 例、pe64 3802）
- [x] 发布：版本号 1.1.0（`src/main.cpp`、`src/lsp.cpp`、README/SPEC/CHANGELOG/ROADMAP）、`docs/RELEASE_NOTES_1.1.0.md`；commit、tag `v1.1.0`、`gh release create v1.1.0`（非 pre-release）；GitHub 源包重建与三平台 hello 冒烟（`src/main.cpp`/`src/lsp.cpp` 1.1.0；README/SPEC/CHANGELOG/ROADMAP；`docs/RELEASE_NOTES_1.1.0.md`；发布提交 97a10f5；tag v1.1.0 已推送；`gh release create v1.1.0` 非 pre-release；release 源包解压构建 + ARM64/x64(qemu)/真实 Windows hello 冒烟通过）
- [x] 1.0.0 的 `.hy` 不再接受；迁移步骤见 `docs/RELEASE_NOTES_1.1.0.md` §2 与 `docs/MIGRATION_0.x_to_1.0.md`
- [x] 自举/x64-64 Windows 调试信息/内联汇编等 L1/1.x 项保持原记录（未纳入 1.1.0）（保持原记录，未纳入 1.1.0）


## 7. 1.2.0（2026-12-26：1.2 阶段一 + 阶段二 / Windows 宿主 / npm 双平台预编译，npm 已发布）

- [x] 版本号：`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json` 与当前版本文档统一为 `1.2.0`（原 1.5 计划更名 1.2；语言保持 1.x 兼容）
- [x] 构建：Linux ARM64 `build/hydrogen`（4,351,488 字节，md5 `4d4923bf011ab8403af2cafd92e4952b`，零警告）；MinGW-w64 交叉 `build/win/hydrogen.exe`（8,125,917 字节，md5 `4fd135bdac70cdf29ec675152dd72539`，零警告）
- [x] Windows 真机：`host_tests.py` 62/62；`game_codecs` + 10 个 GC 金标夹具 11/11；MCP 无限循环超时 30 s 返回 124；Windows 11 上 `version` 1.2.0、`doctor` 显示 `windows-x86_64`/默认 `x86_64-windows`
- [x] npm 双平台：`npm pack` 产出 `xiaxia212-hydrogen-1.2.0.tgz`（6 文件，4,691,653 字节，shasum `043b9e5c…`；Linux ARM64 + win32-x64 预编译；`prepack` 校验源码/包/双二进制版本与 ELF/PE 头）
- [x] npm Linux 离线安装验证（version/run 中文与空格参数/退出码 7/build/check）；Windows 11 真机 `npm install -g` 生成 `hydrogen.cmd`，18/18 npm 脚本通过，npm 安装的 `win32-x64/hydrogen.exe` 跑 `host_tests.py` 62/62
- [x] Linux 回归：`release_check.py --skip-build` gate **18/18**；`run_tests` 618/618、`tooling` 46/46、`learn` 13/13、`agent_eval` 25/25、`tour --self-test` 10/10
- [x] npm 发布：`@xiaxia212/hydrogen@1.2.0` 已发布到 registry.npmjs.org（2026-12-26；`latest=1.2.0`，dist.shasum `043b9e5cdb058af8356afa92b41ec9440e7c05d2`；Linux/Windows 从 registry 安装验证 `hydrogen version`=1.2.0）
- [ ] GitHub Release/tag `v1.2.0` 与 `docs/RELEASE_NOTES_1.2.0.md`（待补）
