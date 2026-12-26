# @xiaxia212/hydrogen

[![npm version](https://img.shields.io/npm/v/@xiaxia212/hydrogen.svg)](https://www.npmjs.com/package/@xiaxia212/hydrogen)
[![GitHub](https://img.shields.io/badge/source-XiaxiaStudio%2Fhydrogen-181717?logo=github)](https://github.com/XiaxiaStudio/hydrogen)

**Hydrogen (H)** 是一门轻量级、静态类型、AOT 编译的编程语言：编译器用 C++20 从零实现，自带唯一原生后端（Linux ARM64 + x86-64 Linux + x86-64 Windows 目标），直接发射机器码与 ELF64/PE32+，构建和运行 H 程序不需要 g++、汇编器、链接器或 libc/libm。

本 npm 包是 **Hydrogen 1.2.0 编译器（Linux ARM64 + Windows x64 原生预编译）的官方分发**，提供 `hydrogen` 命令。

- 源码 / 问题跟踪：<https://github.com/XiaxiaStudio/hydrogen>
- 发布与变更：<https://github.com/XiaxiaStudio/hydrogen/releases> · [CHANGELOG](https://github.com/XiaxiaStudio/hydrogen/blob/main/docs/CHANGELOG.md)
- 语言规范 / 文档：<https://github.com/XiaxiaStudio/hydrogen/tree/main/docs>

## 安装

```bash
npm install -g @xiaxia212/hydrogen
hydrogen version      # Hydrogen (H) 1.2.0
```

要求：

- **Linux ARM64**（aarch64，glibc）或 **Windows x64**（Windows 10 1903+；UTF-8 路径/中文依赖 manifest `activeCodePage=UTF-8`）；
- Node.js ≥ 16（仅用于启动器；编译器本身无 Node 依赖，也不需要外部工具链）；
- 其它宿主（Linux x86-64、macOS、Windows ARM64）请从源码构建，见仓库 README。

在 Windows 上，`npm install -g @xiaxia212/hydrogen` 会生成 `hydrogen.cmd` shim；启动器自动选择包内的 `prebuilds/win32-x64/hydrogen.exe`。编译器默认目标为 `x86_64-windows`，`hydrogen run`/`test` 直接执行生成的 PE 程序；`build` 默认输出 `<名字>.exe`。

## 使用

```bash
hydrogen run hello.hydro -- arg1 "hello world"
hydrogen build hello.hydro              # Linux: hello；Windows 目标: hello.exe
hydrogen check hello.hydro
hydrogen test                           # 在项目目录（hydrogen.toml）中
hydrogen new myapp
hydrogen tour --self-test
hydrogen mcp
hydrogen lsp
hydrogen fmt --check
```

示例：

```hydro
fn main() {
    println("Hello, Hydrogen!")
}
```

生成的目标：`hydrogen build hello.hydro --target=x86_64-linux -o hello_x64`（静态 ELF）、`--target=x86_64-windows -o hello.exe`（PE32+）；默认 `--target=auto` 在 Linux ARM64 上为 `aarch64-linux`，x86-64 Linux 上为 `x86_64-linux`，Windows 宿主上为 `x86_64-windows`。

1.2.0 包含 1.2 阶段一（教程/`tour`/诊断码与 `explain`/`doc`/`doctor`/`new --template`/MCP/Agent 知识包/运行时 GC 与长运行稳定）与阶段二（**Windows 原生编译器宿主 `hydrogen.exe`**、Windows 上 `run`/`test` 原生执行 PE、Unicode manifest、Windows FFI 头搜索与 npm 双平台预编译）；语言保持 1.x 向后兼容，源文件扩展名仍为 `.hydro`（1.1.0 起）。

## 包内容

- `bin/hydrogen.js` — Node 启动器（按 `process.platform-arch` 选择预编译二进制，透传参数/IO/退出码）
- `prebuilds/linux-arm64/hydrogen` — Hydrogen 1.2.0 编译器二进制（Linux ARM64，静态运行时，约 4 MB）
- `prebuilds/win32-x64/hydrogen.exe` — Hydrogen 1.2.0 编译器二进制（Windows x64 PE32+，静态运行时，约 8.1 MB）
- `README.md`、`LICENSE`（MIT；Copyright (c) 2026 Hydrogen contributors）

## 链接

- 仓库：[XiaxiaStudio/hydrogen](https://github.com/XiaxiaStudio/hydrogen)
- 发布：[npm @xiaxia212/hydrogen](https://www.npmjs.com/package/@xiaxia212/hydrogen) · [Releases](https://github.com/XiaxiaStudio/hydrogen/releases)（1.1.0 发布说明：`docs/RELEASE_NOTES_1.1.0.md`；1.2.0 已于 2026-12-26 发布到 npm，GitHub Release 待补）
- 文档：[README](https://github.com/XiaxiaStudio/hydrogen/blob/main/README.md)、[SPEC](https://github.com/XiaxiaStudio/hydrogen/blob/main/docs/SPEC.md)、[Windows 宿主](https://github.com/XiaxiaStudio/hydrogen/blob/main/docs/WINDOWS_HOST.md)

## 许可

MIT — 见 `LICENSE`。
