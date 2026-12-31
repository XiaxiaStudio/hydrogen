# Hydrogen (H) 1.4.15 发布说明

**发布日期**：2026-12-31 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF
**里程碑**：M2 语言完备性（通用 lazy const、数组模式、Never、if-let-else、求值顺序、OOM、types_order、Array<String> 共享优化）与并发 lost-wakeup 修复（Mutex/RwLock/Condvar）；tests/run 调查 122/134 通过、0 mismatch。

## 亮点

1. **通用 lazy const**：Float/PI、Array/Map/Set/Box/struct/enum/Option/Result、函数值/闭包、泛型 ctor/fn、Channel/JoinHandle、未标注推断、依赖顺序、GC roots；Int/Bool/String/Ordering 内联快路径保留。
2. **数组模式 / Never / if-let-else**：定长/rest/嵌套/泛型/穷尽性；Never 返回类型与回调；if-let else 链；types_order 修复。
3. **语义修复**：复合参数延迟格式化修复 `basic` 求值顺序；filled_array 超大 OOM 精确 panic exit 101；Array<String> 只读参数共享（game_codecs 33.8s→0.043s）。
4. **并发 lost-wakeup 修复**：Mutex slow path 不再在未设置 waiter bit 时以 expected=1 睡眠；RwLock 最后读者正确唤醒 writer；Condvar 持锁 acquire 快照；新增 `.stress` 侧车与 sync_contention 回归（旧 hc 7/20 挂起→新 hc 100/100）。
5. **测试**：`run_hc_checks.py` **1538/1538**；fmt selfhost/src+tests/selfhost/hc 494（全仓 1348）；M1 语料 **1344/1344**；run_tests 618/618；tooling 46/46；diag 375；fuzz 300；完整 tests/run 调查 **122 OK / 12 compile-fail / 0 mismatch**。
6. **自编译**：fix2==fix3 **2,686,625 B、sha256 `fb7b80057b5763c8ef9bc3273f42aa48f908fca8e4e391f76f7235bceb58de4a`**；v1.4.14 bootstrap → fix1 2,686,641 B `ff0b7f19…`（102s）→ fix2 95s → fix3 97s；v1.4.12 固定种子同 fix1；官方门禁通过；check_dump 仍 **1,968,987 B、sha256 `9fb9d5359e276e4fe84eba15bec0a0cecd8e37e6b323de295e78a2e0daebc570`**。

## 已知限制

- 仍有 12 个 reference tests/run 夹具未通过（编译失败）：ffi_abi_aapcs64、ffi_demo、ffi_link_name、json_builtins、stdlib_httpc、tcp_repeated_connect、systems_allocator_pool、systems_layout_queries、systems_panic_assert、systems_panic_handler、systems_panic_oom、systems_raw_ptr_layout（FFI/json/tcp 内建/panic_handler/global_allocator/Allocator/#[repr]/layout，下一任务）。
- const dyn、supertraits/泛型 trait/关联类型默认值、lock poisoning、AtomicI*/AtomicPtr、timed Condvar 等未支持/范围外；数组穷尽性对奇异跨 min/open group 保守。
- FFI、H 实现 CLI/工具链、x86_64/Windows、M3 2.0 增量与既有保守 GC/指针布局/预编译二进制为 C++ 参考等限制不变。

## 发布结果（已验证）

- **发布提交/tag**：commit `15c5b82` / tag `v1.4.15`。
- **GitHub Actions**：npm-publish run 52981002766 成功；selfhost-checks run 52980993350 首次因 `const_channel` 夹具调度竞态失败（1537/1538：worker 打印 `worker end` 与 main `recv=42` 顺序非确定）；夹具改为先 `join` 再 `recv`（commit `2460482`），复跑 run 52981525029 **success**（v1.4.12 H bootstrap → stage1 门禁，330+1344 两阶段一致）。
- **npm**：`@xiaxia212/hydrogen@1.4.15`，`dist-tags.latest = 1.4.15`，SLSA provenance，gitHead `15c5b8294c92d5e90506ee33e0058f2a425b11c7`。
- **GitHub Release**：`v1.4.15`（https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.4.15），资产 `xiaxia212-hydrogen-1.4.15.tgz` 与 `hc-aarch64-linux`（2,686,641 B，sha256 `ff0b7f190dd554f94af3a1ab6b8ddaba98d757a7cfbcec4ed5273459418371fb`；下载核验通过）。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm1415 @xiaxia212/hydrogen@1.4.15` → `hydrogen version`=1.4.15、`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地构建回归**：`/tmp/hbuild1416/hydrogen`：`run_tests.py` 618/618、tooling 46/46。
