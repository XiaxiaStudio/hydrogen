# Hydrogen (H) 1.4.23 发布说明

**发布日期**：2027-01-01 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链 aarch64-linux 静态 ELF
**里程碑**：M2 CLI 阶段 3a——H 编译器 `hydrogen mcp` 完成（JSON-RPC/8 tools/resources/超时）；CLI 差分 43/46。

## 亮点

1. **MCP 服务器**：`hydrogen mcp` 实现 newline JSON-RPC 2.0：initialize/ping/tools/list/tools/call/resources/list/read/templates/prompts/notifications、解析/未知方法/未知工具/缺失资源错误；canonical 排序键 JSON 与参考逐字节一致；8 工具（check/build/run/test/fmt/explain/doc/doctor）与超时（run 30s、test 120s；30s 睡眠程序响应与参考一致）。
2. **资源与 CLI 对齐**：9 个仓库文档 resolve（HYDROGEN_HOME/self 路径，136 KB SPEC 一致）；test 支持 `--message-format`/`--target`/默认测试根、test-mode main 等长重命名保持诊断列号、fmt/doc 空路径 `no .hydro files found`。
3. **测试**：CLI **43/46**（mcp×2 转绿；剩 LSP×2、x86_64 build）；reference run_tests **634**、tooling **46**、x64 **307**、fmt 1421；H `run_hc_checks` **1734/1734**、M1 **338+1417**、survey **142/142**；无新增 `.hydro` 夹具。
4. **自举**：新 bootstrap `hc-boot-1422`（AST_MAX_NODES 1048576）→ fix1==fix2==fix3 **3,487,457 B、sha256 `0d0048c6…`**（113/123/147s）；gate `--with-stage1` 全过（338+1417 双阶段，stage1 hc_h1 3,487,457 B `0d0048c6…`，check_dump 1,976,219 B `0cf2b612…` 不变）。
5. **Windows 云端**：1.4.23 `hydrogen.exe` host 测试 **62/62**（PE 套件 1.4.22 为 768/768；1.4.23 仅参考 MCP 版本串变化未重跑）。

## 已知限制

- MCP 使用 Linux shell 辅助（/bin/sh、/usr/bin/timeout、/usr/bin/mktemp、/proc/$PPID/exe），H 编译器当前仅 aarch64-linux 可执行；Windows H MCP 未覆盖。
- 超时按退出码 124 判定；服务器返回版本/schema 内嵌文本需随发布同步。
- LSP 仍为 clean not implemented（task-94）；x86_64 build 未实现；H tooling 3 个非 MCP 既有失败（diag×2、doctor bad-option）。

## 发布结果（已验证）

- **发布提交/tag**：commit `bae2c41` / tag `v1.4.23`。
- **GitHub Actions**：npm-publish run 53062735591 成功；selfhost-checks run 53062727937 success（v1.4.22 seed → stage1，338+1417 双阶段，check_dump `0cf2b612…`）。
- **npm**：`@xiaxia212/hydrogen@1.4.23`，`latest=1.4.23`，SLSA provenance，gitHead `bae2c41799dd20efd85e49e3f4edc1c7730a55a3`。
- **GitHub Release**：`v1.4.23`，资产 `xiaxia212-hydrogen-1.4.23.tgz` 与 `hc-aarch64-linux`（3,487,457 B，sha256 `0d0048c688c26f4abe246a54d9dcf18a793ac32fd19baaeecde841b667bd77da`；下载核验通过）。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm1423 @xiaxia212/hydrogen@1.4.23` → version=1.4.23、`run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **Bootstrap seed**：两个 workflow 的 seed 已从 v1.4.22 更新到 v1.4.23 `hc-aarch64-linux`（AST_MAX_NODES 1,048,576）。
- **Windows 云端验证（1.4.23）**：MinGW-w64 GCC 14-posix 交叉构建 `hydrogen.exe`（8,301,379 B）；`run_windows_host_tests.py --host winsrv` **62/62 通过**；完整 PE 远程套件 1.4.22 为 768/768（1.4.23 仅参考侧版本串/MCP 版本变化，未重跑）。
