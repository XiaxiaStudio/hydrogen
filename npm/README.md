# @xiaxia212/hydrogen

[![npm version](https://img.shields.io/npm/v/@xiaxia212/hydrogen.svg)](https://www.npmjs.com/package/@xiaxia212/hydrogen)
[![GitHub](https://img.shields.io/badge/source-XiaxiaStudio%2Fhydrogen-181717?logo=github)](https://github.com/XiaxiaStudio/hydrogen)

**Hydrogen (H)** 是一门轻量级、静态类型、AOT 编译的编程语言：编译器用 C++20 从零实现，自带唯一原生后端（Linux ARM64 + x86-64 Linux + x86-64 Windows 目标），直接发射机器码与 ELF64/PE32+，构建和运行 H 程序不需要 g++、汇编器、链接器或 libc/libm。

本 npm 包是 **Hydrogen 1.6.1 编译器（Linux ARM64 + Windows x64 原生预编译）的官方分发**，提供 `hydrogen` 命令，并随包附带 **示例、标准库和文档**（`examples/`、`stdlib/`、`docs/`）。

- 源码 / 问题跟踪：<https://github.com/XiaxiaStudio/hydrogen>
- 发布与变更：<https://github.com/XiaxiaStudio/hydrogen/releases> · [CHANGELOG](https://github.com/XiaxiaStudio/hydrogen/blob/main/docs/CHANGELOG.md)
- 语言规范 / 文档：包内 `docs/`（`docs/SPEC.md`、`docs/DIAGNOSTICS.md`、`docs/learn/`）

## 安装

```bash
npm install -g @xiaxia212/hydrogen
hydrogen version      # Hydrogen (H) 1.6.1
hydrogen doctor
```

要求：

- **Linux ARM64**（aarch64，glibc）或 **Windows x64**（Windows 10 1903+；UTF-8 路径/中文依赖 manifest `activeCodePage=UTF-8`）；
- Node.js ≥ 16（仅用于启动器；编译器本身无 Node 依赖，也不需要外部工具链）；
- 其它宿主（macOS、Windows ARM64 等）请从源码构建，见仓库 README。

在 Windows 上，`npm install -g @xiaxia212/hydrogen` 会生成 `hydrogen.cmd` shim；启动器自动选择包内的 `prebuilds/win32-x64/hydrogen.exe`。编译器默认目标为 `x86_64-windows`，`hydrogen run`/`test` 直接执行生成的 PE 程序；`build` 默认输出 `<名字>.exe`。

## 快速开始

```bash
cat > hello.hydro <<'HYDRO'
fn main() {
    println("Hello, Hydrogen!")
}
HYDRO

hydrogen run hello.hydro
hydrogen build hello.hydro -o hello
```

（Windows PowerShell 可用 `Set-Content`/编辑器创建文件，命令相同。）

### 使用包内示例与标准库

`examples/`、`stdlib/`、`docs/` 位于 npm 安装目录内，可用 `npm root -g` 找到包根：

**Linux（bash）：**

```bash
PKG="$(npm root -g)/@xiaxia212/hydrogen"
hydrogen run "$PKG/examples/hello.hydro"
ls "$PKG/examples" "$PKG/stdlib" "$PKG/docs"
```

**Windows（PowerShell）：**

```powershell
$pkg = Join-Path (npm root -g) '@xiaxia212\hydrogen'
hydrogen run "$pkg\examples\hello.hydro"
Get-ChildItem "$pkg\examples", "$pkg\stdlib", "$pkg\docs"
```

> 入口文件始终是你传给 `hydrogen` 的那个路径；示例内部的 `import "../stdlib/..."` 相对于示例文件自身解析，不会用 npm 包里的文件替换你当前目录的同名文件。

### GUI 示例（`gui_demo.hydro`）

`gui_demo.hydro` 导入 `../stdlib/gfx/`，因此**即使 `--headless` 也要带 FFI 参数**，且程序参数放在 `--` 之后（或直接运行构建产物）。

Linux（X11/ALSA）：

```bash
PKG="$(npm root -g)/@xiaxia212/hydrogen"
hydrogen build "$PKG/examples/gui_demo.hydro" \
  --include "$PKG/stdlib/gfx/x11_min.h" --include "$PKG/stdlib/gfx/alsa_min.h" \
  --link X11 --link asound -o gui_demo
./gui_demo --headless --frames 2 --out /tmp
```

Windows（Win32/GDI32/WinMM，PowerShell）：

```powershell
$pkg = Join-Path (npm root -g) '@xiaxia212\hydrogen'
hydrogen build "$pkg\examples\gui_demo.hydro" --target=x86_64-windows `
  -o HydrogenGuiDemo.exe --include "$pkg\stdlib\gfx\win32_min.h" `
  --link kernel32 --link user32 --link gdi32 --link winmm
.\HydrogenGuiDemo.exe --headless --frames 2 --out .
```

无窗口时 `--headless --frames N --out DIR` 生成 `gui-demo-<帧号>.png`；窗口模式支持 SPACE 暂停/继续、R 重置、鼠标左键切主题、ESC 关闭。

## 常用命令

```bash
hydrogen run file.hydro -- args...       # 编译并运行（参数放在 -- 后）
hydrogen build file.hydro -o out         # 生成原生可执行文件
hydrogen check file.hydro                # 只做语法/语义检查
hydrogen check file.hydro --message-format=json
hydrogen test [dir/file...]              # 运行 @test 测试
hydrogen fmt [--check] [dir/file...]     # 格式化
hydrogen doc [--format markdown|json]    # 生成文档
hydrogen new myapp [--template basic|cli|lib]
hydrogen init
hydrogen tour                            # 10 节交互式教程
hydrogen explain H0200                   # 查诊断码/主题
hydrogen doctor
hydrogen config list                     # 有效设置 + 来源；set/get/unset 管理全局配置
hydrogen --lang zh-CN check file.hydro   # 中文诊断（也可 config set lang zh-CN / 项目 [compiler] / HYDROGEN_LANG）
hydrogen --color always check file.hydro # auto/always/never
hydrogen mcp                             # MCP stdio server
hydrogen lsp                             # 语言服务器
```

目标选择：`--target=auto|aarch64-linux|x86_64-linux|x86_64-windows`。Linux ARM64 宿主默认 `aarch64-linux`，Windows 宿主默认 `x86_64-windows`；在 ARM64 宿主上运行 `x86_64-linux` 产物需要 `HYDROGEN_QEMU` 指向 `qemu-x86_64`。跨平台示例与更多编译选项见包内 `docs/`。

## 1.6.1 内容与语言特性

- **1.6.0 编译器设置与中文诊断；1.6.1 中文帮助**：
  - 新增 `hydrogen config list|get KEY|set KEY VALUE|unset KEY|path`；支持用户全局配置、项目 `hydrogen.toml [compiler]`、环境变量（`HYDROGEN_LANG` 等）和命令行（`--lang`/`--color`/`--default-target`）覆盖。
  - 设置项：`lang`（`en`/`zh-CN`）、`color`（`auto`/`always`/`never`）、`default-target`、`message-format`（`human`/`json`）。
  - `lang = zh-CN` 时诊断标签、help 与常见错误消息为中文，未翻译消息回退英文；JSON 诊断相应本地化。
  - **1.6.1**：`hydrogen help` 与 `config`/`doctor`/`fmt`/`doc`/`tour`/`explain` 的 `--help` 随 `lang` 显示中文；`explain --list` 的标题/提示同步中文化；默认 `en` 输出不变。
  - 详见包内 `docs/SETTINGS.md`。
- **1.6.1 资源**：npm 包继续附带 `examples/`（42 文件）、`stdlib/`（34 文件）、`docs/`（75 文件，含 `SETTINGS.md` 与 `RELEASE_NOTES_1.6.1.md`）；无需克隆仓库即可运行示例与查看标准库。
- **1.5.0 语言增量**：泛型 trait 声明（`trait Convert<T>`）、const 泛型最小集（`const N: Int`，struct/自由函数/固有 impl）、显式类型实参（`Map::<K,V>::new()` 等）、基础 `async/await` 与最小结构化并发（`Task<T>`、`block_on`、`join_all`、`select`、`cancel`、`timeout`）。
- 1.x 保持向后兼容；`async`/`.await` 为上下文关键字，`.await` 在 async 函数外仍按字段访问处理。用户自定义 `Iterator`/`IntoIterator` 设计已冻结，1.6.1 尚未实现。
- **H 自举编译器不在本包内**：H 自举冻结为实验性后续目标，不随 1.6.x 发布。

## 包内容

- `bin/hydrogen.js` — Node 启动器（按 `process.platform-arch` 选择预编译二进制，透传参数/IO/退出码）
- `prebuilds/linux-arm64/hydrogen` — Hydrogen 1.6.1 编译器（Linux ARM64，静态运行时）
- `prebuilds/win32-x64/hydrogen.exe` — Hydrogen 1.6.1 编译器（Windows x64 PE32+，静态运行时）
- `examples/` — 官方示例（`hello.hydro`、`gui_demo.hydro`、`games/`、`learn/` 等）
- `stdlib/` — 标准库源码与图形/系统 FFI 头文件（含 `stdlib/gfx/`）
- `docs/` — 规范、诊断码、学习教程、编译器设置（`docs/SETTINGS.md`）、变更记录与历史发布说明
- `README.md`、`LICENSE`（MIT；Copyright (c) 2026 Hydrogen contributors）

## 链接

- 仓库：[XiaxiaStudio/hydrogen](https://github.com/XiaxiaStudio/hydrogen)
- 发布：[npm @xiaxia212/hydrogen](https://www.npmjs.com/package/@xiaxia212/hydrogen) · [Releases](https://github.com/XiaxiaStudio/hydrogen/releases)
- 文档：[README](https://github.com/XiaxiaStudio/hydrogen/blob/main/README.md)、[SPEC](https://github.com/XiaxiaStudio/hydrogen/blob/main/docs/SPEC.md)、[Windows 宿主](https://github.com/XiaxiaStudio/hydrogen/blob/main/docs/WINDOWS_HOST.md)

## 许可

MIT — 见 `LICENSE`。
