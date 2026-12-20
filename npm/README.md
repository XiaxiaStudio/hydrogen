# @xiaxia212/hydrogen

[![npm version](https://img.shields.io/npm/v/@xiaxia212/hydrogen.svg)](https://www.npmjs.com/package/@xiaxia212/hydrogen)
[![GitHub](https://img.shields.io/badge/source-XiaxiaStudio%2Fhydrogen-181717?logo=github)](https://github.com/XiaxiaStudio/hydrogen)

**Hydrogen (H)** 是一门轻量级、静态类型、AOT 编译的编程语言：编译器用 C++20 从零实现，自带唯一原生后端（ARM64 Linux + x86-64 Linux + x86-64 Windows 目标），直接发射机器码与 ELF64/PE32+，构建和运行 H 程序不需要 g++、汇编器、链接器或 libc/libm。

本 npm 包是 **Hydrogen 1.1.0 编译器（linux-arm64 预编译）的官方分发**，提供 `hydrogen` 命令。

- 源码 / 问题跟踪：<https://github.com/XiaxiaStudio/hydrogen>
- 发布与变更：<https://github.com/XiaxiaStudio/hydrogen/releases> · [CHANGELOG](https://github.com/XiaxiaStudio/hydrogen/blob/main/docs/CHANGELOG.md)
- 语言规范 / 文档：<https://github.com/XiaxiaStudio/hydrogen/tree/main/docs>

## 安装

```bash
npm install -g @xiaxia212/hydrogen
hydrogen version      # Hydrogen (H) 1.1.0
```

要求：Linux ARM64（aarch64，glibc）主机 + Node.js ≥ 16（仅用于启动器；编译器本身无 Node 依赖，也不需要外部工具链）。其它宿主（x86-64/macOS/Windows）请从源码构建：见仓库 README。

## 使用

```bash
hydrogen run hello.hydro
hydrogen build hello.hydro -o hello --release
hydrogen check hello.hydro
hydrogen test            # 在项目目录（hydrogen.toml）中
hydrogen new myapp
hydrogen lsp
hydrogen fmt --check
```

1.1.0 起源文件扩展名为 **`.hydro`**（1.0.0 的 `.hy` 不再接受）；`import "x"` 自动补全为 `x.hydro`，默认入口为 `src/main.hydro`。示例：

```hydro
fn main() {
    println("Hello, Hydrogen!")
}
```

生成的目标：`hydrogen build hello.hydro --target=x86_64-linux -o hello_x64`（静态 ELF）、`--target=x86_64-windows -o hello.exe`（PE32+）；默认 `--target=auto` 在所有 ARM64 平台上发射 `aarch64-linux`。

## 包内容

- `bin/hydrogen.js` — Node 启动器（解析并执行随包二进制，透传参数/IO/退出码）
- `prebuilds/linux-arm64/hydrogen` — Hydrogen 1.1.0 编译器二进制（C++20，约 4 MB）
- `README.md`、`LICENSE`（MIT；Copyright (c) 2026 Hydrogen contributors）

## 链接

- 仓库：[XiaxiaStudio/hydrogen](https://github.com/XiaxiaStudio/hydrogen)
- 发布：[v1.1.0](https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.1.0)（1.1.0 发布说明：`docs/RELEASE_NOTES_1.1.0.md`）
- 文档：[README](https://github.com/XiaxiaStudio/hydrogen/blob/main/README.md)、[SPEC](https://github.com/XiaxiaStudio/hydrogen/blob/main/docs/SPEC.md)

## 许可

MIT — 见 `LICENSE`。
