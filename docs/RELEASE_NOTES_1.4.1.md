# Hydrogen (H) 1.4.1 发布说明（M2 H 原生后端扩展）

**发布日期**：2026-12-27（UTC）
**定位**：M2 H 原生编译器里程碑扩展；预编译 npm 二进制仍为 C++ 参考编译器（行为不变，版本标识升级至 1.4.1）；H 完整后端/运行时与自举 gate 继续推进。

## 新增（自 1.4.0 以来）

- **H 编译器 `hc`**（`selfhost/src/hc.hydro` 5005 行、`hc_rt.hydro` 581 行、`a64.hydro` 500 行）：仍直接消费 H lexer/parser AST、手写 AArch64 指令与静态 ELF64（仅 `write`/`exit_group`/`mmap`，无 libc/外部工具）。
- **String 值**：字面量/参数/返回/局部/标注；`+`/`+=` 拼接；`== != < <= > >=` 字节字典序；`str(Int/Bool/String)`、`len(s)`、`s.len()`；动态 `{}` 格式化；64 MiB mmap bump 堆（无 GC）。
- **`for` Int 范围**：`for i in a..b` / `a..=b`，上下界一次求值、break/continue/return、嵌套/负数/空范围/遮蔽。
- **`Array<Int|Bool|String>`**：字面量/带标注空数组/类型推断、索引读写与复合赋值、`len`/`.len()`、`push` 扩容、`for x in a`、值语义深拷贝、越界 panic 与参考一致。
- **模式匹配与错误处理**：`match`/`if let`/`while let`（字面量/绑定/`Option::Some/None`/`Result::Ok/Err`/嵌套/or/Int 范围/守卫）；内置 `Option`/`Result`（堆盒、值语义、`is_some/is_none/is_ok/is_err/unwrap/unwrap_err/unwrap_or`）与 `?` 提前传播。
- **用户 struct/enum**：字段读写/复合（嵌套链、数组字段）、任意字段顺序字面量、单元/元组变体构造、递归值类型拒绝、前向引用、结构/枚举模式（简写/重命名/`..`/嵌套/or/守卫）、值语义递归深拷贝。
- **真实示例**：`examples/fib.hydro`、`examples/fizzbuzz.hydro` 由 `hc` 编译运行，stdout/stderr/退出码与 C++ 参考逐字节一致。

## 验证

- `python3 tests/selfhost/run_hc_checks.py` → **339 passed / 0 failed**（65 个夹具 + 2 真实 examples × 参考构建/运行/hc 编译/严格 ELF 校验/输出退出码/`build` 拼写）。
- `./build/hydrogen fmt --check selfhost/src tests/selfhost/hc` → 80 文件通过。
- M1 全语料：`check` 330 夹具 + **930/930** 全语料；lexer 21/21、parser 4/4、AST 4/4（均 930 语料）。
- `tests/run_tests.py` **618/618**；`tests/tools_cli/run_tooling_tests.py` **46/46**；GitHub Actions 自举检查（M1 全差分 + M2 hc）通过。

## 限制

- 堆为 64 MiB bump 分配，**无 GC/释放**；数组仅标量元素；无聚合整体打印/相等；无编译期穷尽性/不可达诊断（未穷尽 match 运行期陷阱）。
- 尚无 impl 方法/`self`/静态关联函数、泛型/trait/闭包、Map/Set/Float/const/type alias/import 多文件/unsafe/FFI/>8 参数/panic/assert/format；enum 结构体变体语法受参考解析器限制。
- 类型检查仍为 `hc` 自带子集检查器（未接入 H `run_sema` 语义表）；预编译 npm 二进制为 C++ 参考编译器。

## 发布

- 版本标识 1.4.0 → 1.4.1（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- 推送 `v1.4.1` tag 触发 `.github/workflows/npm-publish.yml`：构建 Linux ARM64 + Windows x64、`npm publish --provenance --access public --tag latest`、自动创建 GitHub Release（附 tarball）。

## 发布结果（已验证）

- GitHub Actions run [51991031507](https://github.com/XiaxiaStudio/hydrogen/actions/runs/51991031507)：tag `v1.4.1`（commit `b58b5cb`）触发，**1m45s 全部成功**（双平台构建、prepack 校验、npm publish、GitHub Release 创建）。
- npm：`@xiaxia212/hydrogen@1.4.1`，`dist-tags.latest = 1.4.1`，带 SLSA provenance（`gitHead = b58b5cb13073414c74ce904a70eec4c18085f7fb`）。
- GitHub Release `v1.4.1` 自动创建，资产 `xiaxia212-hydrogen-1.4.1.tgz`。
- 从 registry 安装验证：`npm install -g --prefix /tmp/npm141 @xiaxia212/hydrogen@1.4.1` → `hydrogen version` = `Hydrogen (H) 1.4.1`，`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- 本地 1.4.1 构建 `/tmp/hbuild141/hydrogen` 回归：`tests/run_tests.py` **618/618**、`tests/tools_cli/run_tooling_tests.py` **46/46**。
