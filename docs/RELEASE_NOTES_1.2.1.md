# Hydrogen (H) 1.2.1 发布说明

**发布日期**：2026-12-26（UTC）
**定位**：Trusted Publishing 验证版本（无编译器行为/语言变更）；用于验证 GitHub Actions → npmjs.org 的 OIDC Trusted Publishing 与 provenance 发布链路。

## 变更

- 版本标识 `1.2.0` → `1.2.1`：`src/main.cpp`（usage / `version` / doctor）、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json` 同步。
- 无语言、类型系统、代码生成或运行时行为变更；1.x 兼容。
- 发布自动化：`.github/workflows/npm-publish.yml` 在 `v*` tag 上构建 Linux ARM64 + Windows x64 编译器，校验 prepack 版本/产物，`npm publish --provenance --access public --tag latest`，并创建 GitHub Release（附 npm tarball）。

## 产物与验证

- npm：`@xiaxia212/hydrogen@1.2.1`（`latest`；6 文件；4,648,189 字节；shasum `f57ab1a05111ad541dac756305974c3e7f1a114e`；integrity `sha512-i9pEbkn24Xdrzu3Knq33oGynnVpQRsY7/mfylTp9MQTLk3SdTINBhICcki6mUUsmp+l2f6JsYGx7sQSKTI6v1A==`）。
- Trusted Publishing：GitHub Actions run [51965593518](https://github.com/XiaxiaStudio/hydrogen/actions/runs/51965593518) 全部成功（2m14s）；npm provenance / SLSA 证明，`gitHead = e627f21bf52526c46fc51c59e73bd0681451b862`；零 `NPM_TOKEN`。
- 安装验证：从 registry 安装后 `hydrogen version` = `Hydrogen (H) 1.2.1`，`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- 本地回归：`make BUILD_DIR=/tmp/hbuild121` 成功；`tests/run_tests.py` **618 passed / 0 failed**；`tests/tools_cli/run_tooling_tests.py` **46 passed / 0 failed**。
- 预编译平台：`linux-arm64`（ELF）与 `win32-x64`（PE64）。

## 已知事项

- GitHub Actions 中 `actions/checkout@v4` / `actions/setup-node@v4` 会触发 Node.js 20 运行时弃用警告（GitHub 已强制在 Node 24 下运行）；不影响构建与发布。
- npm 侧首次 Trusted Publishing 发布后需等待 npm 处理，元数据/包在约数分钟内变为可查询/可安装。
