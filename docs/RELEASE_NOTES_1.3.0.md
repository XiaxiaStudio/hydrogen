# Hydrogen (H) 1.3.0 发布说明（M1 里程碑）

**发布日期**：2026-12-27（UTC）
**定位**：M1 H 前端对齐里程碑版本；npm 预编译二进制仍为 C++ 参考编译器（1.x 兼容，行为与 1.2.1 一致，版本标识升级为 1.3.0），H 后端/运行时与自编译 gate 在后续版本推进。

## M1 H 前端交付

- **词法**：`selfhost/src/token.hydro`、`lexer.hydro`、`lexer_dump.hydro`；当前 862/862 `.hydro` 语料 + 20 边界 token dump 与 C++ 参考逐字节一致（`run_lexer_checks.py` 21/21）。
- **解析器 + AST**：`ast.hydro`（399 行）、`parser.hydro`（2649 行）、`parse_dump.hydro`；parse-only 28/28 合成 + 862/862 语料一致（`run_parser_checks.py` 4/4）；AST 结构差分 82/82 合成 + 862/862 语料逐字节一致（`run_ast_checks.py` 4/4）。
- **诊断**：`diag.hydro`、`diag_dump.hydro`；375 条消息 JSON 与 C++ 参考逐字节一致（`run_diag_checks.py`）。
- **类型系统/sema/check**：`types.hydro`（1004 行）、`sema.hydro`（11554 行）、`check_dump.hydro`（370 行）；`python3 tests/selfhost/run_check_checks.py --full-corpus` → 官方 **330/330** check 夹具 + 全语料 **862/862** `check --message-format=json` 输出（rc/stdout/stderr）逐字节一致。
- **硬化**：`run_fuzz_checks.py --count 1000` → 1000/1000；修复 NUL 错误消息 C-string 截断一致性与 `lexer_dump` 的 O(n²) `join`（parser.hydro 30.9s→0.06s）。
- **文档/节奏**：`docs/SELF_HOST.md` §10、`docs/2.0_PLAN.md` §10/§11、`docs/CHANGELOG.md`、`docs/ROADMAP.md`、`AGENTS.md`。

## 发布与验证

- 版本标识 1.2.1 → 1.3.0 同步：`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`。
- 本地：`make BUILD_DIR=/tmp/hbuild130`；`/tmp/hbuild130/hydrogen version` = `Hydrogen (H) 1.3.0`；`tests/run_tests.py` 618/618、`tests/tools_cli/run_tooling_tests.py` 46/46。
- 发布（2026-12-27，UTC 16:16–16:18）：commit `6864f12` / tag `v1.3.0` 触发 GitHub Actions run [51973961551](https://github.com/XiaxiaStudio/hydrogen/actions/runs/51973961551)，**1m43s 全部成功**：Linux ARM64 + Windows x64 构建、prepack 校验、`npm publish --provenance --access public --tag latest`、**自动创建 GitHub Release**（含 `xiaxia212-hydrogen-1.3.0.tgz` 资产）。
- npm：`@xiaxia212/hydrogen@1.3.0` 已可查询/安装，`dist-tags.latest = 1.3.0`，带 SLSA provenance（`gitHead = 6864f121709c24bda424086dfbab4e5454fcc3e7`）。
- 从 registry 安装验证：`npm install -g --prefix /tmp/npm130 @xiaxia212/hydrogen@1.3.0` → `hydrogen version` = `Hydrogen (H) 1.3.0`；`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。

## 已知限制 / 下一步

- `check_dump.hydro` 当前只实现 `check` 的 JSON 诊断路径（无 human 格式、hydrogen.toml 项目搜索路径、symlink/目录输入、`build`/`run`）。
- H sema 不是 C++ `src/sema.cpp` 的逐行完整移植；全语料 + selfhost/examples 已验证，语料外极端内建/属性路径可能仍有差异。
- 预编译二进制尚未切换到 H 版编译器：H 原生后端/运行时、stage0→stage1→stage2 自编译与全量 M2 gate 是下一阶段（1.4 垂直切片、1.5 M2 gate；随后 x86_64/Windows、2.0 语言增量与 2.0.0 正式发布）。
