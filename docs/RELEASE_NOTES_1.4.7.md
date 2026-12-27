# Hydrogen (H) 1.4.7 发布说明

**发布日期**：2026-12-27 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF
**里程碑**：M2 运行时/库扩展——Box<T>、聚合格式化、format/assert/read_line 与常用 Array/String/Option/Result 方法。

## 亮点

1. **Box<T>**：`Box::new(v)`/`.get()`/`.set(v)`、深值语义、经 Box 的递归类型、相等/格式化/GC 描述符；Box 常量仍不支持。
2. **聚合格式化与 format()**：Array/struct/enum/Option/Result/Unit/Box 的 `str`/`{}` 输出与参考逐字节一致（嵌套/空/引用字符串/`<unprintable>`）；`format(fmt,args...)` 支持字面量编译期校验、动态运行时解析与参考 panic；print/println/eprintln/eprint 共用。
3. **assert/read_line**：`assert(cond[,msg])`（默认 `assertion failed`、exit 101、msg 仅失败求值）；`read_line() -> Option<String>`（仅剥 LF、保留 CR、EOF/空行/长行；.in 夹具支持）。
4. **常用方法**：Array `is_empty/first/last/reverse/clear/insert/remove`；String `is_empty/trim/to_upper/chars`；Option/Result `expect`。
5. **验证**：`run_hc_checks.py` **754/754**（14 新正 + 29 新负夹具）；`fmt --check` **207 文件**；M1 全语料 **1057/1057**（lexer 21/21、parser 4/4、AST 4/4、check 330+1057）；`run_tests.py` 618/618、`tooling` 46/46。
   - `check_dump`：1,968,723 B、sha256 `6a8862b8160a04ea7021b0714e1dec40297bd54b5d3cedc9397a5a460fae3346`；stage0 与 stage1 fixpoint 产物逐字节一致；官方 330/330 + 全语料 1057/1057 逐字节一致。
   - 自编译 fixpoint（前代引导）：task-75 `hc_h3`（`35c9fff8…`）→ b1（2,068,687 B `bc876fa1…`）→ **b2==b3（2,063,361 B，sha256 `a84e38784bbc876645e3c56528f86c5db1bbc35a9904d8c499d5f16dd5f8a2c1`，45.3s/45.7s）**。

## 已知限制

- 本机 8GB 内存下参考 stage0 hc 编译当前 hc.hydro 峰值≈7.0GB 被 OOM kill；标准 stage0 自编译链需更大内存（CI runner）；本机采用上一代 hc 引导验证 fixpoint。`hc.hydro` 顶部内部标记 `//@hc-bootstrap-runtime-base-only-9f3c1a7e` 仅用于编译器自身 base-only runtime 引导，用户程序始终获得完整 runtime。
- 仍缺：Box 常量、泛型 fn/struct/enum/impl、traits、Map/Set、FFI/线程、Option unwrap_or_else/filter/or、Result and_then/ok/err、Array for_each/fold/iter/next、String find/insert/remove/reverse 等；接收者/回调推断基于 AST peek；保守 GC 256MiB 固定堆/单线程/raw_alloc 不作为根；指针布局/无 repr 等既有差异；预编译二进制仍为 C++ 参考编译器。

## 发布结果（已验证）

- **发布提交/tag**：commit `6e5a6c6` / tag `v1.4.7`。
- **GitHub Actions**：npm-publish run [52040585631](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52040585631) 成功；selfhost-checks run [52040579807](https://github.com/XiaxiaStudio/hydrogen/actions/runs/52040579807) success（3m23s；含 754 hc 夹具、词法/诊断/parser/AST/check 全语料与 `run_hc_frontend_checks.py --with-stage1`）——**CI runner 成功跑通标准参考 stage0 自编译链（stage0 构建 hc → hc stage1 → 逐字节一致前端 + 330/1057 差分）**，证实本机 8GB 的 stage0 OOM 是宿主内存限制。
- **npm**：`@xiaxia212/hydrogen@1.4.7`，`dist-tags.latest = 1.4.7`，SLSA provenance，gitHead `6e5a6c6ea0380c84b1198be6b1783ac858ad3b30`（传播延迟后重查可见）。
- **GitHub Release**：`v1.4.7`（https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.4.7），资产 `xiaxia212-hydrogen-1.4.7.tgz`。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm147 @xiaxia212/hydrogen@1.4.7` → `hydrogen version`=1.4.7、`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地构建回归**：`/tmp/hbuild147/hydrogen`：`run_tests.py` 618/618、tooling 46/46。
