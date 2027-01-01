# Hydrogen (H) 1.6.0 发布说明

**发布日期**：2027-01-02（北京时间）
**发布标签**：`v1.6.0`
**定位**：编译器设置体系 + 中文诊断（首个可配置语言/呈现的版本）

## 主要特性

### 1. 编译器设置体系（1.6.0）

- 新增命令：

```bash
hydrogen config list|get KEY|set KEY VALUE|unset KEY|path
```

- 设置层级（优先级从高到低，逐键合并）：

1. 命令行：`--lang`、`--color`、`--default-target`（可在子命令前后任意位置；`--` 后为程序参数）、`--message-format`（既有选项）
2. 环境变量：`HYDROGEN_LANG`、`HYDROGEN_COLOR`、`HYDROGEN_DEFAULT_TARGET`、`HYDROGEN_MESSAGE_FORMAT`
3. 项目 `hydrogen.toml` 的 `[compiler]` 表（当前目录向上最近的 manifest）
4. 用户全局配置（`hydrogen config set` 写入的 `config.toml`）
5. 默认值：`en` / `auto` / `auto` / `human`

- 首版设置项：

| 键 | 值 | 默认 | 说明 |
|---|---|---|---|
| `lang` | `en`、`zh-CN` | `en` | 诊断显示语言；英文/简体中文。 |
| `color` | `auto`、`always`、`never` | `auto` | 人类诊断 ANSI 颜色；`auto` 仅 POSIX 终端且 `NO_COLOR` 未设置非空时启用；Windows 控制台 `auto` 关闭，`always` 可强制；JSON 永不着色。 |
| `default-target` | `auto`、`aarch64-linux`、`x86_64-linux`、`x86_64-windows` | `auto` | 未显式传 `--target` 时的编译目标；显式 `--target` 优先。 |
| `message-format` | `human`、`json` | `human` | 默认诊断格式；显式 `--message-format` 优先。 |

- 全局配置路径：Linux `$XDG_CONFIG_HOME/hydrogen/config.toml`（缺省 `~/.config/hydrogen/config.toml`）、Windows `%APPDATA%\hydrogen\config.toml`；任何平台可用 `HYDROGEN_CONFIG=/path/config.toml` 覆盖。
- 项目配置示例：

```toml
[package]
name = "myapp"
version = "0.1.0"
entry = "src/main.hydro"

[compiler]
lang = "zh-CN"
color = "never"
default-target = "x86_64-windows"
message-format = "human"
```

- 值会大小写不敏感并规范化（`zh`/`cn`/`中文` → `zh-CN`，`win64` → `x86_64-windows`，`JSON` → `json` 等）；非法值在 CLI（退出码 2）、环境变量（退出码 2）、全局配置（退出码 1，带路径/行号）或项目 `[compiler]`（诊断 H0001，带 `hydrogen.toml [compiler]` 消息）报错。
- `hydrogen config list` 输出有效值、来源（`cli`/`env`/`project`/`global`/`default`）、全局配置路径与项目 manifest 路径；`hydrogen doctor` 同步显示有效设置/来源/配置文件与配置后的默认目标。
- 回归保护：`hydrogen help` 增加 `config` 与设置说明；`hydrogen explain settings` 新增内置主题；`docs/SETTINGS.md` 完整说明；测试脚本默认通过 `HYDROGEN_CONFIG`/清除 `HYDROGEN_*` 隔离用户设置，避免本机配置影响测试结果。

### 2. 中文诊断（`lang = zh-CN`）

```bash
hydrogen config set lang zh-CN
hydrogen check src/main.hydro
```

```text
src/main.hydro:2:18: 错误: [H0200] 类型不匹配：期望 Int，实际为 String
      let x: Int = "hi"
                   ^
  = 帮助: 类型必须完全匹配；使用 to_float()/to_int()/str() 转换
```

- 人类可读标签：`错误:` / `帮助:`（英文模式仍为 `error:` / `help:`，默认输出与既有测试完全兼容）。
- 全部诊断码（H0001–H0901）的 **help** 有中文版本。
- **常见诊断消息**中文化：类型不匹配、未知标识符/类型/trait/函数、重复定义、不可变绑定、语法错误（意外 token/字符、期望 token、未闭合字面量/注释、整数字面量超范围）、import/文件错误、match 穷尽/模式、for/范围、格式字符串/参数数量、泛型与 trait 常见错误、const 泛型/async 常见错误、原子/FFI 常见错误、Map::new/impl Trait 等。
- **未翻译的消息回退英文**（标签与 help 仍为中文）；诊断分类始终按稳定英文消息计算，码/Golden/分类规则不受语言影响。
- `--message-format=json` 在中文模式下仍输出同样的字段结构：`code`/`severity`/`file`/`line`/`column`/`source` 不变，`message` 与 `help` 本地化，`title` 沿用既有中文标题。
- 未覆盖范围（1.6.0 当时）：`hydrogen help`/用法文本与少量 CLI 参数错误仍为英文；**1.6.1 已补全中文 help/子命令 `--help`/`explain --list`**。`hydrogen explain` 数据本身为中文；运行期程序输出/`panic:` 不受编译器语言设置影响。

### 3. 兼容性

- 默认设置与 1.5.x 输出一致：英文诊断、`auto` 颜色在管道/测试捕获下无色、宿主默认目标、human 格式。
- 1.x 语言、CLI、诊断码、JSON 字段与 goldens 保持兼容。
- `run` 的 `--` 后程序参数不再被误当作全局设置参数（例如 `hydrogen run a.hydro -- --lang en` 会把 `--lang en` 传给程序）。
- 版本号同步：`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`（1.6.0.0）、`npm/package.json`；H 自举源码保持冻结（1.4.26），不随 1.6.0 发布。
- npm 1.6.0 继续附带 `examples/`、`stdlib/`、`docs/`（新增 `docs/SETTINGS.md`），安装即用。

## 验证（2027-01-02 北京时间）

- **本地全量门禁**（`python3 tests/release_check.py --skip-build`，QEMU/X64_TOOLS 已配置）：**18/18 步通过**——`run_tests` **742/742**、`tooling-cli` **61/61**（新增 15 项设置/本地化/颜色/默认目标测试）、learn **13/13**、agent_eval **25/25**、runtime-safety **12/12**、GC ARM64 **14/14** + x64 **34/34**、golden-audit **496/496**、DWARF **272/272**、x64 suite **309/309**、x64-corpus **231（0 failures）**、stability 44、large-frame 20、games **38/38**、win-structural **765/765**、remote-selftest 20、x64-selftest ALL CHECKS PASSED；`fmt --check --quiet` 干净。
- **构建**：Linux ARM64 `build/hydrogen` 1.6.0（**4,935,040 B**，sha256 `c92284e08ea93ba4b8f900d69c1cb434deb97a5986deb22dcea6e7edde4e8739`）；MinGW-w64 GCC 14-posix 交叉构建 `build/win/hydrogen.exe` 1.6.0（**8,811,905 B**，sha256 `16b06a47d9a0277c47baf8e119789834edb328a4780927129f810b699037cbee`）。
- **Windows 云端（winsrv）**：1.6.0 `hydrogen.exe` host 测试 **62/62 通过**（TEMP/TMP 指向已排除的 `C:\H\hydrogen-remote\tmp`）；Windows 上实测 `config list`/`config set lang zh-CN`/`config get` 与 `check --lang zh-CN`：中文标签/消息/help 正常，`--color always` 输出 ANSI；`config` 默认路径为 `%APPDATA%\hydrogen\config.toml` 风格（测试通过 `HYDROGEN_CONFIG` 隔离）。
- **npm 本地预检**：`npm pack` 生成 `xiaxia212-hydrogen-1.6.0.tgz`（**6,217,272 B**，156 文件，sha256 `21449a63be87347fc982bba211755928575e86b4075ff97e229b1e16a19048b4`，shasum `7f9995cd7d5c87f8d16e6bebf1e6d0a414bf3366`）；包内 `examples/` 42 文件、`stdlib/` 34 文件、`docs/` 74 文件（含 `SETTINGS.md`）。本地安装到 `/tmp/npmtest160` 后 `version`=1.6.0，`check --lang zh-CN` 输出中文诊断正常。
- **CI**：Reference compiler checks run **53164535122**（main，commit `3d76e62`）success（16:16:11Z→16:17:30Z）。
- **npm-publish**：run **53164823513**（tag `v1.6.0` 触发，16:18:35Z→16:21:01Z，约 2m26s）success；Linux ARM64 + Windows x64 构建、npm 打包、Trusted Publishing + provenance 与 GitHub Release 创建完成。
- **npm 发布**：`@xiaxia212/hydrogen@1.6.0`（`latest=1.6.0`，provenance）；gitHead `3d76e62babc3735237898ffdac9f46535a099c88`，shasum `77cbc38b9c59725d79dde601b8ce57eac55b7adf`，integrity `sha512-83G7WTmj45rYDmWZmYzYFNKG6DSs7EaAFLV1hXvAuSOZCdRbsMvy+RVUWYzl1On92ZNuXS6YCjcsO5VSNSpafA==`；registry tarball **6,166,027 B**，sha256 `5d7cb38e6bbc47e71991b513fb492df2c4a6465f592c567e62af9b01209707b9`。
- **GitHub Release**：`v1.6.0` 已创建（非草稿/非预发布，`https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.6.0`），资产 `xiaxia212-hydrogen-1.6.0.tgz`（6,166,027 B，sha256 `5d7cb38e…`，与 npm registry tarball 一致；含 `examples/`、`stdlib/`、`docs/`，无 H 资产）。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm160 @xiaxia212/hydrogen@1.6.0` 成功；`hydrogen version` = `Hydrogen (H) 1.6.0`；`examples/hello.hydro` 输出 `Hello, Hydrogen!`；`hydrogen --lang zh-CN check` 输出中文诊断（`错误: [H0200] 类型不匹配：期望 Int，实际为 String`）；包内含 `docs/SETTINGS.md`。
- 发布后文档回填提交不移动 `v1.6.0` 标签；GitHub Release notes 同步更新为最终版。

## 已知限制

- 仅支持 `en`/`zh-CN` 两种显示语言；未翻译的专用/长消息回退英文。
- 设置为文本配置，无 GUI/TUI 配置界面；全局配置为简单 TOML 子集（不支持多行数组/复杂表，不需要）。
- `project [compiler]` 从当前工作目录向上查找；显式传入位于其他项目目录的文件且 cwd 无 manifest 时不读取该文件旁的项目设置（与既有 `findProjectFromCwd` 规则一致）。
- `color=auto` 在 Windows 控制台关闭（可用 `always`）；用户需终端支持 ANSI。
- 语言设置只影响编译器诊断输出，不改变 `hydrogen explain` 内容、`hydrogen help` 文本或运行期程序输出。
- H 自举编译器与 H 侧工具链不包含这些设置，继续冻结。
