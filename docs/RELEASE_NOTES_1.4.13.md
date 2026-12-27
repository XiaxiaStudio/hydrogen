# Hydrogen (H) 1.4.13 发布说明

**发布日期**：2026-12-27 · **平台**：Linux aarch64 / Windows x64 预编译参考编译器；M2 自举链为 aarch64-linux 静态 ELF
**里程碑**：M2 并发运行时——真实线程 `spawn`/`JoinHandle`、`Channel<T>`（无界/有界/close/try_send）、线程 panic 传播、线程安全分配器与 GC worker 门控；发布 H bootstrap `hc-aarch64-linux` 资产并切换 CI selfhost gate 到 H bootstrap。

## 亮点

1. **spawn/JoinHandle**：闭包/命名函数值、按值捕获、嵌套 spawn/join、join 多次、handle 聚合存储、worker panic 向 join 线程重抛（未 join 静默）、main panic exit 101、worker 内 args/env/打印/文件 I/O、`sleep_ms`。
2. **Channel<T>**：`channel()`/`channel(cap)`；`send`/`try_send`/`recv`/`try_recv`/`close`/`is_closed`/`is_empty`/`len`；无界/有界阻塞、FIFO、close 唤醒、closed panic 文案匹配；共享句柄与元素深克隆；`Channel<Unit/fn/dyn/Channel/JoinHandle/聚合>`；完整诊断。
3. **aarch64-linux 线程运行时**：`clone(2)` + 1MiB mmap 栈 + `futex(2)` + `TPIDR_EL0` ThreadState；GC 管理的 ThreadState/channel 节点；spinlock 分配器与 GC worker 门控（worker 存活不收集、全部 join 后恢复）；线程栈不解除映射（与参考一致）。
4. **测试**：`run_hc_checks.py` **1263/1263**（16 新正 + 21 新负夹具）；fmt selfhost/src+tests/selfhost/hc **402**（全仓 1256）；M1 语料 **1252/1252**（lexer 21/21、parser 4/4、AST 4/4、check 330+1252）；`run_tests.py` 618/618；上游线程/Channel 12/12 与 `dyn_trait_*` 4/4 通过。
5. **自编译与 bootstrap**：v1.4.12 `hc-aarch64-linux`（2,512,649 B `df978b3a…`）→ fix1 **2,559,849 B、sha256 `7b9572aa59c0fed5c86ea1d5da1287ecb19b8bbb49c593b9c978626c194694bf`**（87.58s）；fix1→fix2 同 sha（85.41s）；官方 `--with-stage1` 门禁全通过；check_dump 仍 **1,968,987 B、sha256 `9fb9d5359e276e4fe84eba15bec0a0cecd8e37e6b323de295e78a2e0daebc570`**（stage0/stage1 一致，330/330+1252/1252）。
6. **CI 改进**：selfhost-checks 与 npm-publish 下载已发布 v1.4.12 `hc-aarch64-linux` 作为 H bootstrap（不再依赖参考构建 hc_h stage1 自编译的 8GB 内存边界）；发布时附带新 `hc-aarch64-linux` 资产。1.4.12 发布已补充该资产。

## 已知限制

- atomics/`Ordering`/`fence`/`Mutex`/`RwLock`/`Condvar`/`Once`/Allocator hooks 延后；`const Channel<T>`/`const JoinHandle` 不支持；`now_ms`/`monotonic_ms`/`clock` 未支持；递归 `Channel<Node>` 按当前参考拒绝；线程栈不复用。
- FFI、H 实现 CLI/工具链、x86_64/Windows、M3 2.0 增量与既有保守 GC/指针布局/预编译二进制为 C++ 参考等限制不变。

## 发布结果（已验证）

- **发布提交/tag**：commit `400ee8b` / tag `v1.4.13`。
- **GitHub Actions**：npm-publish run 52094465274 成功；selfhost-checks run 52094453890 **success（4m32s）**：标准参考 stage0 构建 + M1/M2 hc 夹具（1263）+ 下载 v1.4.12 `hc-aarch64-linux` 作为 H bootstrap 的 bootstrap+stage1 前端门禁（330+1252 两阶段一致）。
- **npm**：`@xiaxia212/hydrogen@1.4.13`，`dist-tags.latest = 1.4.13`，SLSA provenance，gitHead `400ee8bff6aa51e2e9b34a5f7408b67cf3d87fd3`。
- **GitHub Release**：`v1.4.13`（https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.4.13），资产 `xiaxia212-hydrogen-1.4.13.tgz` 与 `hc-aarch64-linux`（2,559,849 B，sha256 `7b9572aa59c0fed5c86ea1d5da1287ecb19b8bbb49c593b9c978626c194694bf`；下载核验通过）。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm1413 @xiaxia212/hydrogen@1.4.13` → `hydrogen version`=1.4.13、`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地构建回归**：`/tmp/hbuild1413/hydrogen`：`run_tests.py` 618/618、tooling 46/46。
