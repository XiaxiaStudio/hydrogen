# Hydrogen (H) 1.4.21 发布说明

**发布日期**：2027-01-01 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF（本版未做 Windows 真机验证）
**里程碑**：M2 CLI 阶段 2c——完整 fmt 移植、项目显式依赖/缓存/semver、test-mode 缓存 hash/import test blocks、doc 全量对齐；CLI 差分 37/42。

## 亮点

1. **fmt 完整移植**：token 布局/注释/空白行/续行/缩进；`tests/fmt/messy` diff 0、`fmt --check tests/fmt tests/run`（143）+ examples（28）干净、`run_tests` fmt/* 通过。
2. **项目与缓存**：`[ffi] includes` 项目模式生效、显式文件调用加载 deps/search paths、git 缓存目录参考 FNV 命名、semver 对齐；实现 libstdc++ `std::hash<string>`（MurmurHash2），`run`/`test` 缓存路径 `<cwd>/.hydrogen/<run|test>/<stem>_<hash>/<stem>` 与参考逐字节一致；`--test-mode` 递归收集 import test blocks；test 编译失败输出对齐。
3. **doc 全量**：const/extern fn/type/trait/unsafe fn/impl 标签/多行声明/相对路径；`doc --format=json stdlib` **470 symbols、0 diffs**。
4. **测试**：`run_cli_checks.py` **37/42**（42 场景，新增 fmt_full/test_imported_blocks/project_explicit_dependency）；reference run_tests **634**、tooling **46**、x64 **307**、fmt 1418；H `run_hc_checks` **1725/1725**、survey **142/142**、M1 **338+1414**；无新 `.hydro` 夹具。
5. **自举**：boot-1420 → fix1==fix2==fix3 **3,433,009 B、sha256 `db5cd310d8c7998a5d1da171a600813e7dec1ad8901a47f4e915281213c3b25a`**（123/131/130s）；check_dump 不变 **1,976,219 B `0fb5dbe0…`**；seed/boot gate 1.4.20 验证通过（1.4.21 由 CI 复验）。

## 已知限制（登记 task-93，task-89 依赖之）

- **FFI**：`[ffi] libs`/`[ffi.abi]` 尚未应用到 H 编译；H 后端缺 `--link`/`--ffi-abi` 动态库名映射与 ABI 覆盖。
- **test 导入收集**：无全局 seen 集合（diamond 重复 import 可能重复 test blocks）；深度上限 32。
- **git**：旧 lock commit 精确 checkout 仍简化（按配置 rev）；缓存目录命名已对齐。
- **MCP/LSP**（task-89）与 `--target=x86_64-linux` build 未实现；Windows 测试改为仅在云端 `winsrv` 进行（1.4.21 host_tests 62/62）。

## 发布结果（已验证）

- **发布提交/tag**：commit `6d28168` / tag `v1.4.21`。
- **GitHub Actions**：npm-publish run 53046744006 成功；selfhost-checks run 53046736992 success（v1.4.12 H bootstrap → stage1 门禁，338+1414 两阶段一致，check_dump `0fb5dbe0…`）。
- **npm**：`@xiaxia212/hydrogen@1.4.21`，`dist-tags.latest = 1.4.21`，SLSA provenance，gitHead `6d2816819b22fc79e4ff053c6fa7f3f14beb752e`。
- **GitHub Release**：`v1.4.21`（https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.4.21），资产 `xiaxia212-hydrogen-1.4.21.tgz` 与 `hc-aarch64-linux`（3,433,129 B，sha256 `ae9fd312724efea16ca79001f389d540f118461f81d03635e0fde66670efe95c`；下载核验通过）。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm1421 @xiaxia212/hydrogen@1.4.21` → `hydrogen version`=1.4.21、`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地验证**：`/tmp/hbuild1421rel/hydrogen`（1.4.21）：run_tests 634/634、tooling 46/46、x64 307/307（qemu）、fmt 全仓 1418；`run_cli_checks.py` 37/42；`run_hc_checks.py` 1725/1725、tests/run survey 142/142、M1 338+1414（task-92 于 1.4.20 参考）；独立 fixpoint boot-1420→fix1==fix2==fix3 3,433,009 B `db5cd310…`（123/131/130s）；check_dump 1,976,219 B `0fb5dbe0…` 不变。
- **Windows 云服务器验证**：Windows 测试迁移到云端 `winsrv`（101.34.245.83，Windows Server 2022 10.0.20348），后续不再使用局域网 `win`；便携 Python 3.12.10 部署于 `C:/H/python`；MinGW-w64 GCC 14-posix 交叉构建 1.4.21 `hydrogen.exe`（8,301,379 B）；`run_windows_host_tests.py --host winsrv` **62/62 通过**（MCP/LSP、FFI、project/test/fmt 等）；修复 harness 对 OpenSSH 默认 PowerShell 的目录创建/调用兼容性（`cmd /c` + 显式 PowerShell 调用）。完整 Windows PE 远程套件（`run_windows_tests.py --host winsrv --remote-dir C:/H/hydrogen-winpe`）**768 passed, 0 failed**（Windows 夹具远程执行、large-196kib、gfx hardware probe；Session 0 window ok / null audio ok / waveout num_devs=0）。后续 Windows 测试仅在云端 `winsrv` 进行。
