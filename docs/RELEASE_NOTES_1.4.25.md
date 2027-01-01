# Hydrogen (H) 1.4.25 发布说明

**发布日期**：2027-01-01 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链 aarch64-linux 静态 ELF
**里程碑**：M2 CLI 阶段 3b 完成——H `hydrogen lsp` 语义查询补全（33/33 LSP 测试），CLI 差分维持 45/46；task-94 完成。

## 亮点

1. **语义 LSP 补全**：hover、definition、completion（成员/前缀/struct 字段/enum 与 `Type::` 路径/局部与模式）、documentSymbol 层级、prepareRename/rename（跨文件 import 图整词、局部/参数/模式/for 带 shadowing）、formatting、diagnostics（自身 check JSON，附参考一致 aarch64 ABI 错误过滤）。
2. **helper 压缩内嵌**：明文 helper（`selfhost/src/hc_lsp_helper.hydro.txt`，3,434 行/114,906 B）以 gzip+base64（24,748 B）内嵌于 `hc_lsp.hydro`，首次使用解压/编译到 `/tmp/hydrogen-lsp-<version+hash>`；将 H 前端 check hc.hydro 从 38s 压回 20s（通过 30s 语料超时约束）。
3. **测试**：`tests/lsp/run_lsp_tests.py` H 候选 **33/33**（此前 2/27）；参考 `run_tests.py::test_lsp` 13/13；CLI **45/46**（仅剩 x86_64 build）；reference run_tests **634**、tooling **46**、x64 **307**、fmt **1422**；H `run_hc_checks` **1734/1734**、M1 **338+1418**、survey **142/142**。
4. **自举**：bootstrap `hc-boot-1424` → fix1==fix2==fix3 **3,539,577 B、sha256 `7ed44765…`**（145/119/113s）；gate `--with-stage1` 全过（338+1418 双阶段，stage1 hc_h1 3,539,577 B `7ed44765…`，check_dump 1,976,219 B `0cf2b612…` 不变）。
5. **Windows 云端**：1.4.25 `hydrogen.exe` host **62/62**；PE 远程套件 **768/768**（2027-01-01 复核）。

## 已知限制

- H 编译器 `--target=x86_64-linux` 仍报 only aarch64-linux（x64 后端待实现）。
- LSP helper 依赖 Linux `/proc`、`/bin/sh`、`/usr/bin/head`、base64/gzip、`/tmp` 缓存；Windows H LSP 未覆盖；`didChange` 为全量文档；语义分析器自包含（覆盖当前 tests/lsp，不声称任意边界语法）。
- H tooling 仍有 3 个非 MCP 既有失败（diag×2、doctor bad-option）；PE 套件未在本版重跑。

## 发布结果（已验证）

- **发布提交/tag**：commit `1a5939f` / tag `v1.4.25`。
- **GitHub Actions**：npm-publish run 53074997413 成功（3m26s）；selfhost-checks run 53074990599 success（5m43s，v1.4.24 seed → stage1，338+1418 双阶段）。
- **npm**：`@xiaxia212/hydrogen@1.4.25`，`latest=1.4.25`，SLSA provenance，gitHead `1a5939f0a3cf5e581cacdec95a0f0e02811df369`；registry 安装验证 version=1.4.25、`run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **GitHub Release**：`v1.4.25`，资产 `xiaxia212-hydrogen-1.4.25.tgz` 与 `hc-aarch64-linux`（3,539,577 B，sha256 `7ed447657fbac5ed8e0b7bd83a44fce0d1c6022fefd5e13af184fac072cadae0`；下载核验 + `version` 输出 1.4.25）。
- **Bootstrap seed**：两个 workflow 的 seed 已从 v1.4.24 更新到 v1.4.25 `hc-aarch64-linux`。
- **Windows 云端验证（1.4.25）**：MinGW-w64 GCC 14-posix 交叉构建 `hydrogen.exe`（8,301,379 B）；`run_windows_host_tests.py --host winsrv` **62/62 通过**；PE 远程套件 **768/768**（2027-01-01 在 winsrv 复核，约 10 分钟）。
