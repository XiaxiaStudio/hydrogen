# Hydrogen (H) 1.4.2 发布说明（M2 跨自举关键路径里程碑）

**发布日期**：2026-12-27（UTC）
**定位**：M2 H 原生编译器里程碑；预编译 npm 二进制仍为 C++ 参考编译器（行为不变，版本标识升级至 1.4.2）；H 完整后端/运行时与自举 gate 继续推进。

## 新增（自 1.4.1 以来）

- **H 编译器 `hc`**（`selfhost/src/hc.hydro` 8072 行、`hc_rt.hydro` 927 行、`a64.hydro` 500 行）：仍直接消费 H lexer/parser AST、手写 AArch64 指令与静态 ELF64（`write`/`exit_group`/`mmap`/`munmap` 系统调用，无 libc/外部工具）。
- **top-level `const` 与 `import` 多文件**：Int/Bool/String 常量与编译期表达式求值/循环检测/内联；相对路径递归 import/去重/扁平命名空间/跨文件重名检测/循环拒绝/错误定位。
- **通用/嵌套 `Array<T>`**：元素支持 Int/Bool/String/struct/enum/Option/Result/嵌套 Array/指针；任意深度带标注空数组、推断/期望传播、索引读写复合、push/pop/slice/for-in、`pop -> Option<T>`、结构 `contains`、`join`；深度值语义递归克隆。
- **Array/String 内建方法**：String `.slice`/`.contains`/`.starts_with`/`.ends_with`/`.split`/`.replace`/`.repeat`/`.to_lower`/`s[i]` 单字节索引；越界/负 repeat panic 与参考一致；NUL/UTF-8 字节语义。
- **unsafe/裸指针**：`*mut T`/`*const T`、`unsafe fn`/`unsafe {}` 与 unsafe 上下文检查、`addr_of`/`addr_of_mut`（局部/字段/数组元素/解引用 place）、`*p` 读写、`(*p).field`、指针 casts/相等/`is_null`/`add`/`byte_add`/`read`/`write`、`raw_alloc`/`raw_free`（直接 mmap/munmap，16 字节对齐零初始化，size<=0 null），指针可存于 struct/数组/Option/Result/枚举。
- **自编译进展**：`ast.hydro` 已可由 hc 编译并用 64 MiB `raw_alloc` arena 运行，输出 `7 42 0` 与参考一致；`token.hydro` 仅剩 Float 缺口；参考 `systems_raw_ptr_basic`/`systems_raw_alloc` 原样通过。

## 验证

- `python3 tests/selfhost/run_hc_checks.py` → **439 passed / 0 failed**（85 根夹具 + 9 helper + 2 真实 examples；参考构建/运行/hc 编译/严格 ELF/输出退出码/`build` 拼写）。
- `./build/hydrogen fmt --check selfhost/src tests/selfhost/hc` → 109 文件通过。
- M1 全语料：check 330 夹具 + **959/959** 全语料；lexer 21/21、parser 4/4、AST 4/4（均 959 语料）。
- `tests/run_tests.py` **618/618**；`tests/tools_cli/run_tooling_tests.py` **46/46**；GitHub Actions 自举 CI 通过。

## 限制

- 64 MiB 值堆为 bump 分配，**无 GC/释放**；raw_alloc 独立 mmap 可释放。
- 指针布局为 hc 8 字节槽（Bool 字节视图 1 字节），非参考 `repr(C)`/packed 布局；无 `repr`/`size_of`/`align_of`/`offset_of`；`*p = aggregate` 克隆到新块不重定向旧指针；聚合解引用读共享指针（赋值/传参/返回/构造边界克隆）。
- 无 Float/float casts、运行时 I/O 内建（args/env/read_file/write_file/exec）、聚合整体打印/相等、impl 方法/`self`/泛型/trait/闭包/Map/Set/原子/线程/FFI、type alias；无编译期穷尽性诊断；import 循环拒绝；类型检查仍为 hc 自带子集检查器。
- 预编译 npm 二进制仍为 C++ 参考编译器。

## 发布

- 版本标识 1.4.1 → 1.4.2 同步（`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json`）。
- 推送 `v1.4.2` tag 触发 `.github/workflows/npm-publish.yml`：双平台构建、npm publish provenance、自动创建 GitHub Release（附 tarball）。

## 发布结果（已验证）

- GitHub Actions run [52002805694](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52002805694)：tag `v1.4.2`（commit `b7ed3cf`）触发，**2m16s 全部成功**（双平台构建、prepack 校验、npm publish、GitHub Release 创建）。
- npm：`@xiaxia212/hydrogen@1.4.2`，`dist-tags.latest = 1.4.2`，带 SLSA provenance（`gitHead = b7ed3cfbadccc6fb478e15fb18d688b135ac2962`）；发布后 registry 版本/标签传播短暂延迟，重查后 `1.4.2` 与 latest 均可见。
- GitHub Release `v1.4.2` 自动创建，资产 `xiaxia212-hydrogen-1.4.2.tgz`。
- 从 registry 安装验证：`npm install -g --prefix /tmp/npm142 @xiaxia212/hydrogen@1.4.2` → `hydrogen version` = `Hydrogen (H) 1.4.2`，`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- 本地 1.4.2 构建 `/tmp/hbuild142/hydrogen` 回归：`tests/run_tests.py` **618/618**、`tests/tools_cli/run_tooling_tests.py` **46/46**。
