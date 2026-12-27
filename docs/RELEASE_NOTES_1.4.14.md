# Hydrogen (H) 1.4.14 发布说明

**发布日期**：2026-12-27 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF
**里程碑**：M2 并发续篇——atomics/Ordering/fence、Mutex/RwLock 与守卫、Condvar、Once、时间内建；上游原子/同步夹具 11/11、compile_fail 21/21。

## 亮点

1. **Atomics**：AtomicBool/U8/U16/U32/U64/Usize；new/load/store/swap/compare_exchange(-weak)/fetch_add/sub/and/or/xor；宽度截断/零扩展/回绕；共享 handles 入聚合/泛型/递归/dyn；CAS-loop/spinlock 线程压力；LDR/LDAR/STLR + LDXR/STXR + DMB ISH/ISHLD/ISHST；const 含 atomics 拒绝。
2. **Ordering/fence**：Ordering 类型/五常量/const/动态参数与错误诊断；`fence`/`compiler_fence` 全部 ordering。
3. **同步原语**：Mutex<T>/MutexGuard<T>（new/lock/try_lock/with/get/set/unlock、自死锁与解锁 panic）、RwLock<T> 与读写 guards（try_read/try_write、读写并发/写排他）、Condvar（wait/notify_one/notify_all、futex 序列协议、predicate 循环）、Once（call_once/is_done、并发初始化/panic 状态）。
4. **时间内建**：now_ms/monotonic_ms/clock + sleep_ms；仅时间源码选入并发运行时。
5. **测试**：`run_hc_checks.py` **1437/1437**（18 新正 + 42 新负夹具）；fmt selfhost/src+tests/selfhost/hc **462**（全仓 1316）；M1 语料 **1312/1312**（lexer 21/21、parser 4/4、AST 4/4、check 330+1312）；run_tests 618/618；tooling 46/46；diag 375；fuzz 300；上游原子/同步 11/11、累计目标运行夹具 29/29、compile_fail 21/21。
6. **自编译**：v1.4.13 bootstrap → fix1==fix2 **2,648,745 B、sha256 `70b45a2b3cfb15271fddc41cf00cc8a9eeeae1f914556611ed5acf9b31d3e282`**（87.31s/87.23s）；v1.4.12 固定种子同 sha（88.25s）；官方 `--with-stage1` 门禁全通过；check_dump 仍 **1,968,987 B、sha256 `9fb9d5359e276e4fe84eba15bec0a0cecd8e37e6b323de295e78a2e0daebc570`**（330+1312 两阶段一致）。

## 已知限制

- `#[panic_handler]`/`#[global_allocator]`/内建 `Allocator` hooks 延后；锁 poisoning、timed Condvar wait、AtomicI*/AtomicPtr、wait/wake/fetch_min/max 不在参考面/范围外；`const Channel<T>`/`const JoinHandle` 不支持；无类型 `Mutex::new(Option::None)` 诊断文案差异；混合多 handles 结构格式化字段选择差异。
- FFI、H 实现 CLI/工具链、x86_64/Windows、M3 2.0 增量与既有保守 GC/指针布局/预编译二进制为 C++ 参考等限制不变。

## 发布结果（已验证）

- **发布提交/tag**：commit `5e74556` / tag `v1.4.14`。
- **GitHub Actions**：npm-publish run 52105086608 成功；selfhost-checks run 52105078502 **success（4m51s）**（参考 stage0 构建 + M1/M2 hc 夹具 1437 + v1.4.12 H bootstrap → stage1 门禁，330+1312 两阶段一致）。
- **npm**：`@xiaxia212/hydrogen@1.4.14`，`dist-tags.latest = 1.4.14`，SLSA provenance，gitHead `5e745561e121294016de62cee265d48060bed220`。
- **GitHub Release**：`v1.4.14`（https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.4.14），资产 `xiaxia212-hydrogen-1.4.14.tgz` 与 `hc-aarch64-linux`（2,648,745 B，sha256 `70b45a2b3cfb15271fddc41cf00cc8a9eeeae1f914556611ed5acf9b31d3e282`；下载核验通过）。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm1414 @xiaxia212/hydrogen@1.4.14` → `hydrogen version`=1.4.14、`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地构建回归**：`/tmp/hbuild1414/hydrogen`：`run_tests.py` 618/618、tooling 46/46。
