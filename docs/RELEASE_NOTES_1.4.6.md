# Hydrogen (H) 1.4.6 发布说明

**发布日期**：2026-12-27 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF
**里程碑**：M2 闭包/函数类型与函数值/高阶调用 + Option/Result/Array 组合子；CI 新增 hc 构建完整前端差分门禁。

## 亮点

1. **函数类型与函数值**：`fn(T,...) -> R`/裸 `(T,...) -> R`；函数值 8 字节 GC 块 `[code_addr, captures...]`；顶层函数名作值；间接调用隐藏 `x8` 环境指针，保持 >8 参数栈 ABI。
2. **闭包**：表达式/块体、零/多参、显式/期望类型推断、返回推断、嵌套/返回闭包、方法内 `self` 捕获、unsafe 继承、循环/`?`/match；按值捕获只读、复合快照深克隆、返回结果深克隆、环境 GC 扫描；调用支持变量/参数/字段/数组元素/返回/立即应用/Option/Result/枚举载荷。
3. **组合子**：`Option.map/and_then`、`Result.map/map_err`、`Array.map/filter/reduce/any/all/find`（回调可为闭包/顶层函数/字段函数/数组元素；无注解回调参数推断；求值顺序、空数组、短路、复合值语义与参考一致）。
4. **验证**：`run_hc_checks.py` **626/626**（5 新正夹具 + 16 新负夹具）；`fmt --check` 164 文件；M1 全语料 **1014/1014**（lexer 21/21、parser 4/4、AST 4/4、check 330+1014）；`run_tests.py` 618/618；`tooling` 46/46。
   - 自编译：`hc_y1==hc_y2==hc_y3`，**1,982,495 B，sha256 `35c9fff8b26a54d994e9d37a0e3e30ed2bdcd0bc84a6fbcb1d51195d8ca40c4c`**（4.99s / 42.80s / 42.68s）。
   - `check_dump` 仍同 sha `a375fb1a…`；hc 构建前端官方 330/330 + 全语料 1014/1014 逐字节一致；stage0/stage1 前端产物逐字节一致。
   - CI 门禁 `tests/selfhost/run_hc_frontend_checks.py --with-stage1` 已加入 selfhost-checks 并通过（e916dc4）。

## 已知限制

- 未实现 `expect`/`unwrap_or_else`/`filter`/`or`/`and_then`/`for_each`/`fold`/`iter` 等部分组合子；泛型 fn/struct/enum/impl、traits、Map/Set/Box、FFI/线程、聚合打印、`format`/`assert`/`read_line` 等仍缺。
- 无注解闭包 `?` 需显式/期望 Option/Result 返回；函数值打印/相等与递归闭包参考同样拒绝；捕获分析为语法扫描可能过度捕获同名遮蔽绑定（不影响语义）；显式 `Array<Unit>` 注解拒绝；保守 GC 256MiB 固定堆/单线程。
- 类型/回调/接收者推断基于 AST 静态 peek，特殊链式表达式可能回落未支持错误；预编译二进制仍为 C++ 参考编译器；M2 全量门禁/1.5.0、x86_64/Windows 与 M3 语言增量待做。

## 发布结果（已验证）

- **发布提交/tag**：commit `9659749` / tag `v1.4.6`。
- **GitHub Actions**：npm-publish run [52032035670](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52032035670) 成功；selfhost-checks run [52032029959](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52032029959) success（含 stage0+stage1 hc 前端 330+1014 差分门禁）。
- **npm**：`@xiaxia212/hydrogen@1.4.6`，`dist-tags.latest = 1.4.6`，SLSA provenance，gitHead `9659749650601d0db92aeb5a13dd79253f813d7f`（传播延迟后重查可见）。
- **GitHub Release**：`v1.4.6`（https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.4.6），资产 `xiaxia212-hydrogen-1.4.6.tgz`。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm146 @xiaxia212/hydrogen@1.4.6` → `hydrogen version`=1.4.6，`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地构建回归**：`/tmp/hbuild146/hydrogen`：`run_tests.py` 618/618、tooling 46/46。
