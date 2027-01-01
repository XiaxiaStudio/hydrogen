# 编译器设置（1.6.0）

Hydrogen 1.6.0 起支持**编译器设置**：可以切换诊断显示语言（英文/简体中文）、诊断颜色、默认目标与默认诊断输出格式。设置分四层，优先级从高到低：

1. **命令行参数**：`--lang`、`--color`、`--default-target`（`--message-format` 沿用既有参数）
2. **环境变量**：`HYDROGEN_LANG`、`HYDROGEN_COLOR`、`HYDROGEN_DEFAULT_TARGET`、`HYDROGEN_MESSAGE_FORMAT`
3. **项目配置**：当前目录向上最近的 `hydrogen.toml` 的 `[compiler]` 表
4. **用户全局配置**：`hydrogen config set ...` 写入的 `config.toml`
5. **默认值**：`lang=en`、`color=auto`、`default-target=auto`、`message-format=human`

命令行参数可以写在子命令前或后（`hydrogen --lang zh-CN check a.hydro` 与 `hydrogen check a.hydro --lang zh-CN` 等价）；`run` 的 `--` 之后是程序参数，不再被解析为编译器参数。

## 支持的设置

| 键 | 允许值（大小写不敏感） | 默认 | 说明 |
|---|---|---|---|
| `lang` | `en`、`zh-CN`（也接受 `zh`、`cn`、`zh-hans`、`中文` 等别名） | `en` | 诊断显示语言。 |
| `color` | `auto`、`always`、`never` | `auto` | 人类可读诊断的 ANSI 颜色。`auto` 仅在 stderr 为终端且未设置非空 `NO_COLOR` 时启用；Windows 控制台 `auto` 默认关闭，可用 `always` 强制。JSON 输出永不着色。 |
| `default-target` | `auto`、`aarch64-linux`、`x86_64-linux`、`x86_64-windows`（别名 `host`、`arm64`、`x64`、`win64` 等） | `auto` | 未显式传 `--target` 时的编译目标；`auto/host` 选择宿主默认目标。显式 `--target` 总是优先。 |
| `message-format` | `human`、`json` | `human` | 诊断默认输出格式；显式 `--message-format` 优先。 |

## `hydrogen config` 命令

```bash
hydrogen config list                    # 显示有效值 + 来源（cli/env/project/global/default）+ 配置文件路径
hydrogen config get lang                # 只输出有效值，适合脚本
hydrogen config set lang zh-CN          # 写入用户全局配置
hydrogen config set color never
hydrogen config set default-target x86_64-windows
hydrogen config set message-format human
hydrogen config unset lang              # 从全局配置删除（回退到项目/环境/默认）
hydrogen config path                    # 打印全局配置文件路径
hydrogen config --help
```

- `set` 只修改**用户全局配置**；`unset` 删除全局配置中的键。项目级设置写在项目的 `hydrogen.toml` 中。
- `config get <key>` 与 `config list` 显示的是合并后的**有效值**（项目/环境/命令行覆盖生效时以覆盖值为准，来源在 `list` 的 `# ...` 列标出）。
- 值会在写入前规范化（如 `zh`→`zh-CN`、`win64`→`x86_64-windows`、`JSON`→`json`、`auto`/`host`→`auto`）。
- 全局配置文件位置：
  - Linux：`$XDG_CONFIG_HOME/hydrogen/config.toml`，未设置时 `$HOME/.config/hydrogen/config.toml`
  - Windows：`%APPDATA%\hydrogen\config.toml`
  - 任意平台可用环境变量 `HYDROGEN_CONFIG=/path/to/config.toml` 覆盖路径（测试/便携场景）。
- 文件格式为简单 TOML 子集（`key = "value"`；也接受 `[compiler]` 表）。未知键/未知段/非法值会报错并指向行号。

示例全局配置：

```toml
# Hydrogen compiler settings (written by `hydrogen config`).
lang = "zh-CN"
color = "auto"
default-target = "auto"
message-format = "human"
```

## 项目级设置：`hydrogen.toml [compiler]`

```toml
[package]
name = "myapp"
version = "0.1.0"
entry = "src/main.hydro"

[compiler]
lang = "zh-CN"
color = "never"
default-target = "aarch64-linux"
message-format = "human"
```

- 项目设置按**当前工作目录**向上最近的 `hydrogen.toml` 加载，与既有 `findProjectFromCwd` 行为一致。
- 项目 `[compiler]` 中未知键或非法值报 `H0001`（`hydrogen.toml [compiler] ...`）；普通构建命令会定位到该 manifest 并退出 1。
- 项目设置会覆盖用户全局配置，但不会覆盖环境变量和命令行参数。

## 环境变量

| 环境变量 | 等价设置 |
|---|---|
| `HYDROGEN_LANG` | `lang` |
| `HYDROGEN_COLOR` | `color` |
| `HYDROGEN_DEFAULT_TARGET` | `default-target` |
| `HYDROGEN_MESSAGE_FORMAT` | `message-format` |
| `NO_COLOR` | 仅在 `color=auto` 时生效；非空则禁用颜色 |
| `HYDROGEN_CONFIG` | 覆盖全局配置文件路径（不是设置项） |

非法环境变量值在命令开始前报错并以退出码 2 退出（如 `HYDROGEN_LANG=fr`）。

## 命令行参数

```bash
hydrogen check src/main.hydro --lang zh-CN
hydrogen --lang en build src/main.hydro
hydrogen check bad.hydro --color always
hydrogen build hello.hydro --default-target x86_64-windows
hydrogen check bad.hydro --message-format=json   # 既有参数
```

- `--lang`、`--color`、`--default-target` 对任何子命令生效；可写在命令前或后。
- 显式 `--target` 优先于 `default-target` 设置。
- `--message-format` 会覆盖 `message-format` 设置（由既有 `check/build/run/test` 参数解析处理）。

## 诊断语言（`lang`）

1.6.0 首版支持 `en`（默认）和 `zh-CN`。中文模式下：

- 人类可读诊断的标签变为 `错误:` / `帮助:`：

  ```text
  src/main.hydro:2:18: 错误: [H0200] 类型不匹配：期望 Int，实际为 String
        let x: Int = "hi"
                     ^
    = 帮助: 类型必须完全匹配；使用 to_float()/to_int()/str() 转换
  ```

- 所有诊断码的 **help 行** 都有中文版本（H0001–H0901）。
- **常见编译错误消息**有中文翻译，覆盖类型不匹配、未知标识符/类型/trait、重复定义、不可变绑定、语法错误（意外字符/token、期望 token、未闭合字面量/注释、整数字面量超范围）、import/文件错误、match 穷尽/模式、参数与格式占位符、泛型/trait 常用错误、async/const 泛型/原子/FFI 常见错误等。
- **未翻译的消息回退英文**（标签与 help 仍为中文），例如部分较新的专用诊断或较长的内部组合消息。可在后续版本继续补全，不影响程序行为。
- JSON 诊断的 `code`/`file`/`line`/`column`/`source`/`severity` 保持稳定；`message` 与 `help` 随 `lang` 本地化，`title` 使用既有中文诊断标题（`explain` 数据本身为中文）。
- 诊断分类（`Hxxxx`）始终基于稳定的英文诊断消息计算，与显示语言无关；JSON 字段结构不变。
- **帮助文本（1.6.1 起）**：`hydrogen help`（无参数/`--help` 也可）与 `fmt`、`tour`、`explain`、`doc`、`config`、`doctor` 的 `--help` 随 `lang` 显示中文；`explain --list` 的标题、提示与无参数用法也本地化；默认英文输出与 1.6.0 一致。
- `hydrogen explain` 的正文内容本身为中文；程序运行时的 `panic:` 文本由程序自身决定，不随编译器设置改变；未覆盖的 CLI 参数错误消息保持英文。

## 颜色（`color`）

- `auto`：stderr 是终端且 `NO_COLOR` 未设置为非空时启用；管道/CI 捕获默认无颜色（因此既有测试输出不变）。
- `always`：始终输出 ANSI 颜色（`错误`/`error` 红色加粗、`帮助`/`help` 青色；JSON 不加色）。
- `never`：从不输出颜色。
- Windows 控制台 `auto` 默认关闭，现代终端可用 `--color always` / `color = always`。

## 默认目标（`default-target`）与诊断格式（`message-format`）

- `default-target` 改变 `hydrogen build/run/check/test` 在未传 `--target` 时的目标选择；例如 `hydrogen config set default-target x86_64-windows` 后，Linux 上 `hydrogen build hello.hydro` 默认生成 `hello.exe`。`hydrogen doctor` 会显示配置后的默认目标（并在与宿主默认不同时额外显示宿主目标）。
- `message-format = "json"` 让未显式指定格式的编译命令默认输出 JSON 诊断（每行一个 JSON 对象）；`--message-format=human` 可临时覆盖。
- 若多个设置同时存在，按优先级逐项合并，每个键独立解析来源。

## 与其他功能的关系

- 语言语义、目标代码生成、运行时与 GC 行为不受这些设置影响（除 `default-target` 选择编译目标外）；设置只改变诊断呈现、帮助文本与默认编译目标/格式。
- 自动化/测试：测试脚本可通过 `HYDROGEN_CONFIG=/tmp/nonexistent.toml` 隔离用户全局配置，通过清除 `HYDROGEN_LANG` 等环境变量避免外部设置影响；`tests/run_tests.py`、`tests/tools_cli/run_tooling_tests.py`、`tests/x64/run_x64_tests.py`、`tests/learn/check_learn_examples.py`、`tests/release_check.py` 等已内置隔离。
- H 自举编译器不随 1.6.0 发布，也未实现这些设置；H 侧行为保持冻结。
