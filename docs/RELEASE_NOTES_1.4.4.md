# Hydrogen (H) 1.4.4 发布说明

**发布日期**：2026-12-27 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举/前端链为 aarch64-linux 静态 ELF
**里程碑**：2.0 M2 语言/编译器扩展——`hc` 支持 >8 参数与 `Array.sort()`，并**完整编译 H 前端 `check_dump.hydro`**；阶段0/阶段1 编译器构建的前端产物逐字节一致，check JSON 与 C++ 参考在官方 330 夹具与全语料 978 文件上逐字节一致。

## 亮点

1. **完整 H 前端由 H 编译器编译**
   - `/tmp/hc_h selfhost/src/check_dump.hydro -o /tmp/check_h_hc`（stage0 C++ 构建的 hc）：rc=0、2.80s、1,955,295 B、sha256 `a375fb1a0f0252d5cfc4adadb06eab8c51e8ea56055068b972def42ad1fe436f`。
   - `/tmp/hc_h1 selfhost/src/check_dump.hydro -o /tmp/check_h_hc1`（stage1 自举 hc 构建，带 GC）：34.24s、302MB RSS、81 次 GC、最大活集≈56.6MiB，产物与 hc_h 构建**同一 sha256**。
   - check JSON 差分：官方 330/330、全语料 978/978 文件（rc/stdout/stderr 逐字节）通过。
2. **>8 参数 ABI**
   - 参数 0..7 不变 x0..x7；第 8 个起调用方求值入帧临时槽，逆序压 16 字节对齐栈槽（`[sp]=arg8`…），调用间不分配/GC；被调方从 `[x29+16+16*(i-8)]` 读入全部参数后再做值语义克隆；无 `HC_MAX_PARAMS`。
   - 测试覆盖 9/10/11/12/16 参数、递归/互递归/嵌套/表达式内调用、混合 Int/Bool/Float/String/struct/enum/Array/Option/Result/pointer 与深拷贝隔离、>8 参数 GC 压测。
3. **Array.sort()**
   - 参考语义：原地升序、返回 Unit、要求可变 receiver；仅 Int/Float/String（Bool 以参考消息拒绝）；Int 有符号升序、Float 参考比较器（-0.0/NaN 行为一致）、String 无符号字节字典序；3 个特化堆排助手无分配/无 GC。
4. **自编译链与测试**
   - `hc_w1 == hc_w2 == hc_w3`：1,861,439 B、mode 755、sha256 `4bb169a023dc3d49084f3c104af2ffdcbdab58ac76459644624a0d0567fb90fa`；stage1 2.90s、stage2 31.70s、stage3 31.67s。
   - `run_hc_checks.py` **529/529**（98 根夹具 + 9 helper + 2 examples）；`fmt --check selfhost/src tests/selfhost/hc` 128 文件；M1 全语料 **978/978**（lexer 21/21、parser 4/4、AST 4/4、check 330+978）；`tests/run_tests.py` 618/618；`tooling` 46/46。

## 已知限制

- 保守 GC 256MiB 固定堆、无压缩/扩容、单线程/8 字节栈槽假设；`raw_alloc` 区域不作为根。
- `hc` 仍缺 impl 方法/`self`、泛型/trait、闭包/迭代器、Map/Set、type alias、FFI、线程/原子、`format`/`assert`/`read_line`、sin/cos/tan/log/exp、任意分数 pow、Float 常量/PI、聚合整体打印/排序与更多内建方法；类型检查为子集检查器，不覆盖全部参考 sema 诊断；指针布局非 repr(C)/packed；import 循环拒绝（参考容忍）。
- M2 全量门禁/1.5.0（完整 H 语言面、H 实现 CLI/工具链）、x86_64/Windows 移植、M3 2.0 语言增量待做；预编译二进制仍为 C++ 参考编译器。

## 发布结果（已验证）

- **发布提交/tag**：commit `7fc68fd` / tag `v1.4.4`。
- **GitHub Actions**：npm-publish run [52020965990](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52020965990) 成功（双平台编译、prepack、npm publish、GitHub Release）；selfhost-checks run [52020958525](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52020958525) success。
- **npm**：`@xiaxia212/hydrogen@1.4.4`，`dist-tags.latest = 1.4.4`，SLSA provenance，gitHead `7fc68fde6b3d80083acf87d7ec1c4417e7f6665d`（传播延迟后重查可见）。
- **GitHub Release**：`v1.4.4`（https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.4.4），资产 `xiaxia212-hydrogen-1.4.4.tgz`。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm144 @xiaxia212/hydrogen@1.4.4` → `hydrogen version`=1.4.4，`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地构建回归**：`/tmp/hbuild144/hydrogen`：`run_tests.py` 618/618、tooling 46/46。
