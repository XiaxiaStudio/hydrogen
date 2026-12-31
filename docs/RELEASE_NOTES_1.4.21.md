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
- **MCP/LSP**（task-89）与 `--target=x86_64-linux` build 未实现；Windows 真机测试暂停。

## 发布结果（待验证）

- 推送 `v1.4.21` tag 后补充 GitHub Actions run、npm provenance/latest、GitHub Release（含 `hc-aarch64-linux` 资产）与 registry 安装验证结果。
