# Hydrogen (H) 1.4.24 发布说明

**发布日期**：2027-01-01 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链 aarch64-linux 静态 ELF
**里程碑**：M2 CLI 阶段 3b（部分）——H `hydrogen lsp` 框架与诊断落地，CLI 差分 45/46；LSP 语义查询仍为后续工作（task-94 继续）。

## 亮点

1. **H LSP 框架/诊断**：`hc_lsp.hydro` 嵌入 helper 源（规避 AArch64 条件分支范围限制，运行 `hydrogen` 时编译到 `/tmp/hydrogen-lsp-<hash>` 并继承 stdio）；Content-Length 帧、initialize/capabilities、shutdown/exit、didOpen/Change/Save/Close、publishDiagnostics（调用自身 check JSON 映射 range/severity/source）；MCP/LSP serverInfo 与 CLI 版本同步至 1.4.24。
2. **CLI 差分**：**45/46**（`lsp_session`、`lsp_diagnostics` 通过；仅剩 `check_and_build_targets` x86_64 build）；新增 M1 语料 `selfhost/src/hc_lsp.hydro`（1418）。
3. **测试**：reference run_tests **634**、tooling **46**、x64 **307**、fmt **1422**；H `run_hc_checks` **1734/1734**、M1 **338+1418**、survey **142/142**。
4. **自举**：bootstrap `hc-boot-1423` → fix1==fix2==fix3 **3,510,913 B、sha256 `a9061d8b…`**（117/127/183s）；gate `--with-stage1` 全过（338+1418 双阶段，stage1 hc_h1 3,510,913 B `a9061d8b…`，check_dump 1,976,219 B `0cf2b612…` 不变）。
5. **Windows 云端**：1.4.24 `hydrogen.exe` host **62/62**（PE 1.4.22 768/768，未重跑）。

## 已知限制（task-94 继续）

- LSP 语义查询 `completion`/`hover`/`definition`/`documentSymbol`/`prepareRename`/`rename`/`formatting` 仍返回 `[]`/`null`；`tests/lsp/run_lsp_tests.py` 对 H 候选 **2/27**；跨文件 import 图/类型推断/occurrence 重命名尚未移植，M2 全量 gate 未完全绿。
- LSP helper 依赖 Linux `/proc`、`/bin/sh`、`/usr/bin/head`、`/tmp`，Windows H LSP 未覆盖。
- x86_64-linux build 场景未实现；H tooling 仍有 3 个非 MCP 既有失败（diag×2、doctor bad-option）。

## 发布结果（待验证）

- 推送 `v1.4.24` tag 后补充 Actions run、npm provenance/latest、GitHub Release `hc-aarch64-linux` 资产与 registry 安装验证。
