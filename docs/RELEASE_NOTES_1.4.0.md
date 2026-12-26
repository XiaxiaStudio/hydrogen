# Hydrogen (H) 1.4.0 发布说明（M2 早期垂直切片）

**发布日期**：2026-12-27（UTC）
**定位**：M2 早期原生后端垂直切片里程碑；预编译二进制仍为 C++ 参考编译器（行为与 1.3.0 一致，版本标识升级到 1.4.0）；H 完整后端/运行时与自举 gate 在后续版本继续。

## 新增：H 原生编译器 `hc`

- `selfhost/src/hc.hydro`（1508 行）：驱动、子集类型检查、栈机式代码生成，直接消费 M1 H lexer/parser AST。
- `selfhost/src/a64.hydro`（469 行）：手写 AArch64 指令编码、分支 fixup、数据池与 ELF64 构建。
- `selfhost/src/hc_rt.hydro`（96 行）：内嵌 `print_int`/`print_bool`/panic 桩。
- `hc_h <input.hydro> -o <output>` 生成静态 aarch64-linux ELF64（仅 `write`/`exit_group` 系统调用，无 libc、无外部汇编器/链接器、不调用 C++ 参考或 hsc）。
- 覆盖子集：Int/Bool 参数/返回、`let`/`var`、作用域/遮蔽/不可变性、复合赋值、算术/比较/逻辑短路/位运算/一元运算、`if/else if/else`、`while`/`loop`/`break`/`continue`/`return`、块表达式、直接调用/递归/互递归、8 参数调用、`exit(n)`、`main()->Int` 退出码、`print/eprint/println/eprintln`（Int/Bool/字符串字面量/`{}` 格式化）、除零/模零/移位越界 panic（stderr 文本 + 退出 101）。
- 验证：`python3 tests/selfhost/run_hc_checks.py` → **154 passed / 0 failed**（30 个夹具：参考构建/参考运行/`hc` 编译/严格 ELF 校验/运行 rc/stdout/stderr 一致/`build` 拼写）；`hc_h tests/selfhost/hc/fib.hydro` 生成 930 字节静态 AArch64 ELF，输出 `fib(20) = 6765`、退出 165。
- 新增夹具后 M1 全语料校验更新为 **895/895**（lexer/parser/AST/check JSON 全部逐字节一致）。

## 限制

- 不支持：import、struct/enum/trait/impl/const/type alias/泛型/方法/self/闭包/match/数组/Map/Set/Float/String 值、cast/裸指针/unsafe、`for`、`panic`/`assert`/`format` 等内建、>8 参数（明确编译错误，不静默误编译）。
- 类型检查为 `hc` 自带子集检查器（尚未接入 H `run_sema` 的语义表）；诊断文本不等同 C++。
- `hc` 为设置可执行位 best-effort 调用 `exec("chmod", ...)`（不参与编译，失败不致命；生成程序本身只用 `write`/`exit_group`）。
- 预编译 npm 包中的编译器仍是 C++ 参考版；H 版完整编译器仍需扩展后端/运行时并完成自编译与 M2 gate。

## 发布

- 版本标识 1.3.0 → 1.4.0 同步；推送 `v1.4.0` tag 自动构建 Linux ARM64 + Windows x64 二进制，`npm publish --provenance --access public --tag latest` 并自动创建 GitHub Release（附 npm tarball 与 release notes）。
- 本地验证：`make BUILD_DIR=/tmp/hbuild140`；`/tmp/hbuild140/hydrogen version` = `Hydrogen (H) 1.4.0`；`tests/run_tests.py` 618/618、`tests/tools_cli/run_tooling_tests.py` 46/46。

## 发布结果（已验证）

- GitHub Actions run [51978259399](https://github.com/XiaxiaStudio/hydrogen/actions/runs/51978259399)：tag `v1.4.0`（commit `c91f406`）触发，**1m41s 全部成功**（Linux ARM64 + Windows x64 构建、prepack 校验、npm publish、GitHub Release 创建）。
- npm：`@xiaxia212/hydrogen@1.4.0`，`dist-tags.latest = 1.4.0`，带 SLSA provenance（`gitHead = c91f4069a861d2d71a8e3b841a86a106d3b3ae97`）。
- GitHub Release `v1.4.0` 自动创建，资产 `xiaxia212-hydrogen-1.4.0.tgz`。
- 从 registry 安装验证：`npm install -g --prefix /tmp/npm140 @xiaxia212/hydrogen@1.4.0` → `hydrogen version` = `Hydrogen (H) 1.4.0`，`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- 新增夹具后 `tests/run_tests.py` 618/618（3 个 hc 夹具已 fmt）、`run_hc_checks.py` 154/154、M1 全语料校验 895/895。
