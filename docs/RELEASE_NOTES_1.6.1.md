# Hydrogen (H) 1.6.1 发布说明

**发布日期**：2027-01-02（北京时间）
**发布标签**：`v1.6.1`
**定位**：帮助文本国际化（`hydrogen help` 与子命令 `--help` 随 `lang` 显示中文）

## 变更内容

1.6.0 引入了 `lang`（`en`/`zh-CN`）设置，诊断标签/help/常见消息已中文化，但 `hydrogen help` 与各子命令 `--help` 仍是英文。1.6.1 补全这部分：

- **`hydrogen help` / `hydrogen --help` / 无参数**：`lang=zh-CN` 时输出完整中文帮助（用法列表、后端/目标说明、Windows 目标限制、FFI 说明、编译器设置说明与中文示例提示）；默认 `en` 输出保持 1.6.0 原文不变。
- **子命令帮助**：
  - `hydrogen config --help`（设置项、优先级、配置文件路径）
  - `hydrogen doctor --help`
  - `hydrogen fmt --help`
  - `hydrogen doc --help`
  - `hydrogen tour --help`
  - `hydrogen explain --help`
  均随 `lang` 切换中文/英文。
- **`hydrogen explain --list` 与无参数用法**：标题 `诊断码：`/`主题：`、提示 `使用 hydrogen explain <code|topic> 查看详情。` 与无参数示例同步中文化（默认英文不变）。
- **帮助语言来源**：与其它诊断一致，遵循 CLI `--lang` > `HYDROGEN_LANG` > 项目 `hydrogen.toml [compiler]` > 全局配置 > 默认 `en`；例如：

  ```bash
  hydrogen --lang zh-CN help
  hydrogen config set lang zh-CN && hydrogen help
  HYDROGEN_LANG=zh-CN hydrogen help
  ```

- **未改变**：`hydrogen explain` 的正文内容本身仍为中文；`hydrogen help` 中的命令名/选项名/target 值/文件名保持英文；未覆盖的 CLI 参数错误消息仍为英文；运行期程序输出不受影响。
- **版本**：`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`（1.6.1.0）、`npm/package.json` 同步 **1.6.1**；npm 包继续附带 `examples/`、`stdlib/`、`docs/`（含 `docs/SETTINGS.md` 与 `RELEASE_NOTES_1.6.1.md`）。H 自举继续冻结，未触碰。
- **新增测试**：tooling 新增 4 项（`help/zh-main`、`help/config-lang-precedence`、`help/command-zh`、`help/explain-list`）→ **65/65**。

## 验证（2027-01-02 北京时间）

- 本地全量门禁 `python3 tests/release_check.py --skip-build`：**18/18 步通过**——run_tests **742/742**、tooling **65/65**、learn 13/13、agent_eval 25/25、runtime-safety 12/12、GC ARM64 14/14 + x64 34/34、golden-audit 496/496、DWARF 272/272、x64 suite 309/309、x64-corpus 231（0 failures）、stability 44、large-frame 20、games 38/38、win-structural 765/765、remote-selftest 20、x64-selftest ALL CHECKS PASSED；fmt 干净。
- Linux ARM64 `build/hydrogen` 1.6.1：**4,934,944 B**，sha256 `f851d2e5b16f2d5045ca0e4cd8e006bc74a69a45d6b5ab1715f48f9d884ff222`；MinGW-w64 GCC 14-posix 交叉构建 `build/win/hydrogen.exe` 1.6.1：**8,819,585 B**，sha256 `aa80f812c3c12e91e758fc7b726775334309bdf8415568c3e078bc314c29a0b5`。
- **Windows 云端（winsrv）**：1.6.0/1.6.1 `hydrogen.exe` host 测试 **62/62**（TEMP 指向排除目录）；`--lang zh-CN help` 在 Windows 上输出完整中文（通过 cmd 重定向校验原始字节为 UTF-8：`Hydrogen (H) 1.6.1 — 轻量级编译型语言` / `用法：`）；`--lang zh-CN config --help` 中文设置项正常。
- **npm 本地预检**：`npm pack` 生成 `xiaxia212-hydrogen-1.6.1.tgz`（**6,226,105 B**，157 文件，sha256 `69f5ca53901493ba8da0aa539f61aad3493f06ca790115cab922e47e3f8a0668`，shasum `ef7b9dd25946fb5c4c4dc8d35cd1b660c040bc1b`）；包内 `examples/` 42 文件、`stdlib/` 34 文件、`docs/` 75 文件。本地安装后 `version`=1.6.1、`--lang zh-CN help` 输出中文。
- **CI**：Reference compiler checks run **53219119130**（main，commit `4cd0217`）success（23:53:16Z→23:54:37Z）。
- **npm-publish**：run **53219360367**（tag `v1.6.1` 触发，23:55:31Z→23:58:22Z，约 2m51s）success；Linux ARM64 + Windows x64 构建、npm 打包、Trusted Publishing + provenance 与 GitHub Release 创建完成。
- **npm 发布**：`@xiaxia212/hydrogen@1.6.1`（`latest=1.6.1`，provenance）；gitHead `4cd0217451f6167633b0a4ae9758545c443b23f6`，shasum `e7a0706a135bb2c3d834780a7975b81df4137ebe`，integrity `sha512-qYlK8WLQatVO9lv7SvKYaOETz/YNKS3aJ8TYuOvoi7WTxVgRWX4zgkH3Qqbdo4uykxRa1AfPAEif/B+/QXRUKQ==`；registry tarball **6,175,151 B**，sha256 `422f65b2347eeac4d9dea7e85e182c736cb181fea9bfd82b0700c7c96437e193`。
- **GitHub Release**：`v1.6.1` 已创建（非草稿/非预发布，`https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.6.1`），资产 `xiaxia212-hydrogen-1.6.1.tgz`（6,175,151 B，sha256 `422f65b2…`，与 npm registry tarball 一致；含 `examples/`、`stdlib/`、`docs/`，无 H 资产）。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm161 @xiaxia212/hydrogen@1.6.1`（fresh npm cache）成功；`hydrogen version` = `Hydrogen (H) 1.6.1`；`--lang zh-CN help` 输出中文（`Hydrogen (H) 1.6.1 — 轻量级编译型语言` / `用法：`）；`--lang zh-CN config --help` 输出中文设置项；包内包含 `docs/SETTINGS.md` 与 `docs/RELEASE_NOTES_1.6.1.md`。
- 发布后文档回填提交不移动 `v1.6.1` 标签；GitHub Release notes 同步更新为最终版。

## 已知限制

- 部分未翻译的诊断专用消息仍回退英文（1.6.0 已有说明）。
- 未覆盖的 CLI 参数错误（如 `unknown option`）仍为英文；`hydrogen explain` 正文始终为中文。
- Windows PowerShell 5.1 在把原生程序输出接入管道/`Select-Object` 时可能按本地代码页解码，导致中文显示为乱码（编译器实际输出为 UTF-8；直接运行 `hydrogen help` 或在 PowerShell 中设置 `[Console]::OutputEncoding = [Text.UTF8Encoding]::new()`，或通过 cmd 重定向可正确显示）。
