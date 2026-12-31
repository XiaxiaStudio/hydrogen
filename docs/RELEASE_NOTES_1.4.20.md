# Hydrogen (H) 1.4.20 发布说明

**发布日期**：2027-01-01 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF（本版未做 Windows 真机验证）
**里程碑**：M2 CLI 阶段 2b——worker-thread test-mode、项目 path/git 依赖与 hydrogen.lock、doc impl、explain 全量、tour；CLI 差分 34/39。

## 亮点

1. **test / test-mode**：worker-thread runner（`hc_rt_thread_join_capture` + `JoinHandle.__hc_join_capture()`）；`build/run --test-mode` 与 `hydrogen test` 编译 test-mode runner，捕获 panic/逐 test ok/FAILED/汇总/退出码，stdout 与 `--` 参数转发；支持核心/目录（含 import helper）、`--backend=native`、tour lesson 10 自测。
2. **项目依赖**：`[dependencies]` path/git + `rev` + 基础 semver（`^`/`~`/`>=`/`=`）、依赖 src 根与 searchPaths、`hydrogen.lock`（source/version/rev/commit）、版本不匹配 H0900；path/git 依赖运行与 lock 与参考逐字节一致，git 缓存重跑可用。
3. **doc/explain/tour**：doc 支持 impl 方法/符号与跨行 fn；explain 全 34 诊断码 + 12 主题（46 项）0 diff；tour 全 10 课、--list/--self-test/--lesson/--dir/交互。
4. **测试**：`run_cli_checks.py` **34/39**（新增 5 场景；剩余 MCP/LSP×2 与 x86_64 build）；reference `run_tests.py` **634**、tooling **46**、x64 **307**、fmt 1418；H `run_hc_checks.py` **1725/1725**、survey **142/142**、M1 **338+1414**；无新增 `.hydro` 夹具。
5. **自举**：boot-1419 → fix1==fix2==fix3 **3,104,809 B、sha256 `8243c571225ff43fd3bd17b460892337f2d069a370fb458ec11d63ba493606de`**（111/113/113s）；check_dump 不变 **1,976,219 B `0fb5dbe0…`**；seed12/boot gate 1.4.19 验证通过（1.4.20 由 CI 复验）。

## 已知限制（登记 task-92，task-89 依赖之）

- **fmt**：仍仅单行简单函数体规范化；完整 token/parser/注释/空白行/struct/match/多行格式化未移植。
- **项目模式**：`[ffi] includes/libs/abi` 未应用到 H 编译；项目内显式文件调用不加载项目 deps/search paths；git 缓存目录命名与参考不同；semver 仅基础子集。
- **test-mode/cache**：缓存路径仍 `<stem>`（参考 `<stem>_<hash>/<stem>`）；仅根文件 test blocks；test 编译失败输出可能不同；native_test 未差分。
- **doc**：stdlib 符号覆盖 369 vs 470；绝对目录输入的模块签名/路径与参考有差异。
- **MCP/LSP**（task-89）与 `--target=x86_64-linux` build 未实现；CLI check 仍复用编译管线+dummy main；run shell 包装/结束后回放；Windows 真机测试暂停。

## 发布结果（已验证）

- **发布提交/tag**：commit `14722ab` / tag `v1.4.20`。
- **GitHub Actions**：npm-publish run 53039819144 成功；selfhost-checks run 53039809700 success（v1.4.12 H bootstrap → stage1 门禁，338+1414 两阶段一致，check_dump `0fb5dbe0…`）。
- **npm**：`@xiaxia212/hydrogen@1.4.20`，`dist-tags.latest = 1.4.20`，SLSA provenance，gitHead `14722ab989bb3b797822d9a83252e3c29c3c14a5`。
- **GitHub Release**：`v1.4.20`（https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.4.20），资产 `xiaxia212-hydrogen-1.4.20.tgz` 与 `hc-aarch64-linux`（3,104,921 B，sha256 `ba8cc7c7f30bbf72c64a65aac6df615c4d92e0198f2851e7935576c850b4597b`；下载核验通过）。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm1420 @xiaxia212/hydrogen@1.4.20` → `hydrogen version`=1.4.20、`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地验证**：`/tmp/hbuild1420rel/hydrogen`（1.4.20）：run_tests 634/634、tooling 46/46、x64 307/307（qemu）、fmt 全仓 1418；`run_cli_checks.py` 34/39；`run_hc_checks.py` 1725/1725、tests/run survey 142/142、M1 338+1414（task-91 于 1.4.19 参考）；独立 fixpoint boot-1419→fix1==fix2==fix3 3,104,809 B `8243c571…`（111/113/113s）；check_dump 1,976,219 B `0fb5dbe0…` 不变。
