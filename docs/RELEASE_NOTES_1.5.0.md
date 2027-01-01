# Hydrogen (H) 1.5.0 发布说明

**发布日期**：2027-01-01
**发布标签**：`v1.5.0`
**定位**：原 2.0 规划中的语言增量 MVP（2027-01-01 用户决定，方案 2）：**在 C++ 参考编译器上完成原 2.0 语言增量并正式发布**。H 自举编译器（`hc`、H 侧语言移植、H Windows/x64 后端、bootstrap seed）冻结为实验性/后续目标，**不是 1.5.0 的门槛，也不随 1.5.0 发布**。

> 版本约定：1.5.0 不提前使用；本次为最终 MVP 版本。H 源码仍在仓库中（实验性，版本字符串保持 1.4.26，未随 1.5.0 功能更新）。npm 包与 GitHub Release 仍提供 Linux ARM64 与 Windows x64 的 C++ 参考编译器预编译产物。

## 主要特性

### 1. 泛型 trait 声明

- 支持 `trait Convert<T> { fn convert(self) -> T; }` 及带约束的参数（`trait Convert<T: Show>`）、supertrait、关联类型、默认方法。
- `impl Convert<Int> for Foo`、`impl<T> Convert<T> for Wrap<T>`、`T: Convert<Int>` 约束；ARM64 与 x86-64 静态分派/单态化；泛型 trait 不能被用作 `dyn Trait`（对象安全诊断明确提示）。
- 新增 4 个运行夹具与 22 个 compile_fail；合并于 `ff740e5`（后续 `9b84ef8` 同步已冻结的 H 侧文档）。

### 2. 显式类型实参补齐

- 新增 `Map::<K,V>::new()`、`Map::new::<K,V>()` 与期望类型推断（`let m: Map<String, Int> = Map::new()`）；静态构造器误用归类 `H0304`。
- 之前已支持函数/枚举构造器/泛型静态方法/`Box::<T>::new`/`Set::<T>::new`；本次补齐 Map 路径；LSP 同步补全与 hover。

### 3. const 泛型最小集（仅 `Int`）

- 支持 `struct Buf<T, const N: Int>`、`fn fill<const N: Int>(...)`、`impl<T, const N: Int> Buf<T, N>`（类型参数之后声明）。
- 实参：非负整数字面量、可见的顶层 `const NAME: Int`、外层 const 参数；必须显式写全；`N` 在函数/方法体内是编译期 `Int` 值（可用于循环边界/算术，不是运行期参数）。
- `Buf<Int, 8>` 与 `Buf<Int, 16>` 为不同具体类型，分别单态化（ARM64/x64，符号与辅助函数标签包含 const 值）；不引入内置 `Array<T, N>`、不改变 `Array<T>`。
- 限制：方法级 const 参数、trait/trait impl/enum/类型别名的 const 参数不支持；无 const 默认值；不接受任意常量表达式；负数字面量等非类型 token 在实参位置由 parser 报语法错误。

### 4. 用户 `Iterator` / `IntoIterator` 设计门（冻结，1.5.0 不实现）

- 保留内建 `Iterator<T>` 与全部适配器；冻结未来协议：`Iter<T>` 与 `IntoIterator<T>`、`mut self` 前置条件、`for` 脱糖、值语义/GC/`dyn`/适配器边界。
- 实现推迟到 2.x；1.5.0 不新增用户自定义迭代器语法或运行时。

### 5. 基础 `async/await` 与最小结构化并发

- 语法：`async fn f(...) -> R`（仅自由函数；`unsafe async fn` 接受）调用返回 `Task<R>` 并立即启动；async 函数体内 `.await` 等待 `Task<T>` 并得到 `T`（失败/取消时 panic）。`async` 仅在 `fn` 前识别，`.await` 仅在 async 函数体内识别；其他上下文的 `.await`/`await` 字段保持 1.x 字段访问兼容（对 `Task` 写 `.await` 给出专门诊断）。
- API：`block_on(task)`、`join_all(tasks) -> Array<Result<T,String>>`、`select(tasks) -> Option<TaskResult<T>>`（`TaskResult { index, result }`）、`task.cancel()`、`task.timeout(ms) -> Option<T>`；任务结果通道为单消费者；每个任务结果只应被 await/block_on/timeout/join_all/select 消费一次。
- 实现：`async fn` 在 sema 降糖为返回 `Task<R>` 的普通函数 + 内嵌 prelude（`Task<T>`、`TaskResult<T>`、内部 `__task_spawn`/`__wait_result`/`__await_check` 与 `__join_capture` 内建）；每个任务使用 worker + watcher 两个 OS 线程（watcher 通过 `h_rt_thread_join_capture` 捕获 worker panic），等待/超时/select 以 1 ms 轮询；取消为协作式（入口与 `.await` 检查点；等待子任务时级联取消子任务）。
- 限制：async 方法/trait 方法、async 块/闭包不支持；无异步 IO/TCP adapter（任务中的阻塞调用仍阻塞 worker 线程）；无无栈状态机/高性能 executor/任务结果多消费者；取消不能强制终止 CPU 长循环；未使用 async 的程序不发射 prelude 泛型函数（无二进制膨胀）。
- 真实 Windows Server 2022 上运行 `tests/run/async_basic.hydro` 的 Windows 产物，输出与 ARM64 金标逐字节一致。

## 兼容性与迁移

- 1.x 程序无需修改：`async` 仅在 `async fn` / `unsafe async fn` 前缀作为关键字；`.await` 仅在 async 函数体内识别；`await` 字段名在普通结构体上保持字段访问；`where` 等既有增量保持兼容。
- 预留名称：`Task`、`TaskResult`（prelude 类型）与 `__` 开头的内部函数名；用户定义同名会在名字检查阶段冲突。
- 已移除 `selfhost-checks` 工作流与 npm 发布对 H bootstrap seed 的依赖；CI 现仅运行 `reference-checks`（构建参考编译器 + run_tests/tooling/learn/agent_eval/games），npm-publish 构建 Linux ARM64 + Windows x64 两个预编译编译器并发布 npm 包与 GitHub Release。
- 版本文件同步：`src/main.cpp`、`src/mcp.hpp`、`src/lsp.cpp`、`resources/hydrogen.exe.manifest`、`npm/package.json` → **1.5.0**（H 源码/文档中的 1.4.26 属于冻结的实验性 H 编译器）。

## 验证（2027-01-01）

- **本地参考全量门禁**（`python3 tests/release_check.py --skip-build`，`QEMU_X86_64=/tmp/qemu-user/usr/bin/qemu-x86_64`，`X64_TOOLS_DIR=/tmp/x64tools`）：**18/18 步全部通过**：
  - `run_tests` **742/742**、tooling **46/46**、learn **13/13**、agent_eval reference **25/25**、runtime-safety **12/12**、GC ARM64 **14/14** + x64 **34/34**、golden-audit **496/496**、DWARF selftest **272/272**、x64 suite **309/309**、x64 corpus **231 (228 matched / 1 unsupported / 0 failures / 2 dynamic skipped)**、stability **44 cases 0 failures**、large-frame **20 cases 0 failures**、games **38/38**、win-structural **765/765**、remote-selftest **20/20**、x64-selftest **ALL CHECKS PASSED**；`fmt --check --quiet` 干净。
  - 编译失败语料 261 个全部命中已登记诊断类别（无 H0900）。
- **Windows 真机云端（winsrv，Windows Server 2022）**：
  - MinGW-w64 GCC 14-posix 交叉构建 `build/win/hydrogen.exe`（**8,523,302 B**，sha256 `f93cfd14571f32cb299161b2ba09a7931b452e7b66ed203bc8a442c1bb3fefdd`，版本 1.5.0）；Linux ARM64 `build/hydrogen`（**4,698,888 B**，sha256 `ed7b16b7eccd29305a9d1d6b3f8743b179ce94547abccd819c3b0c9f735746bb`）。
  - `run_windows_host_tests.py --host winsrv --remote-dir C:/H/hydrogen-remote --python C:/H/python/python.exe`：**62/62 通过**。注：Windows Defender 会把默认临时目录中的编译产物误判/拦截（lesson-5 exe 报“文件包含病毒或潜在的垃圾软件”）；将测试进程的 `TEMP`/`TMP` 指向已排除的 `C:\H\hydrogen-remote\tmp` 后 62/62 全过（环境误报，非编译/运行回归）。
  - PE 远程套件 `tests/windows/run_windows_tests.py --host winsrv --remote-dir C:/H/hydrogen-winpe`：**768/768 通过**。
  - 1.5.0 参考编译器生成的 `async_basic` Windows 可执行文件在 winsrv 上直接运行，14 行输出与 ARM64 金标一致。
- **CI**：参考检查工作流在 `7a67865`（async/await）成功；v1.5.0 标签触发的 npm-publish 结果见下方发布记录。

## 工程与文档

- 更新：`docs/SPEC.md`（泛型、`Task<T>`/async、运行时说明）、`docs/SPEC_2.0_DELTA.md`（§3 const 泛型、§4 Iterator 设计门、§5 async 冻结实现）、`docs/2.0_PLAN.md` §12、`docs/ROADMAP.md`、`docs/DIAGNOSTICS.md`（const/async 诊断分类）、`docs/CHANGELOG.md`、`docs/RELEASE_CHECKLIST.md`、`docs/learn/05-systems-unsafe-ffi.md`。
- 工具链：LSP 的 async 签名/hover、补全过滤内部 prelude 符号；docgen 识别 `async fn`；fmt 处理 async/await 并保持幂等；完整测试夹具：新增 `tests/run/const_generics.hydro`、`async_basic.hydro`、`async_gc_stress.hydro`、`async_panic.hydro`、`tests/x64/const_generics.hydro`、`tests/x64/async_basic.hydro` 及 13 个新增 compile_fail（9 const + 4 async）。
- 新增释放流程说明见 [RELEASE_CHECKLIST.md](RELEASE_CHECKLIST.md)。

## 已知限制与后续方向

- H 自举冻结为实验性工作，不随本版本发布；恢复计划见 `docs/2.0_PLAN.md` §12.2。
- `Iterator`/`IntoIterator` 用户实现设计已冻结但推迟到 2.x（依赖可变接收者 `mut self`）。
- async 为线程支持的最小实现：每任务 2 个 OS 线程 + 1 ms 轮询；不支持 async 方法/trait 方法/async 块/闭包/异步 IO adapter；结果单消费者；无强制取消/无 Drop；性能与资源开销较大（基准见下）。
- const 泛型限制：方法级 const 参数、trait/trait impl/枚举/类型别名的 const 参数不支持；不支持默认值与任意 const 表达式。
- Windows 目标仍拒绝原子/同步原语/数组模式/`Set<T>`/系统钩子（既有平台限制）。

## 性能基线（首版参考，2027-01-01）

- ARM64 宿主（C++ 参考构建）：32 个空 async 任务 `join_all` 在任务内部 `monotonic_ms` 测得 elapsed ≈ **2 ms**；进程墙钟 ≈ **11 ms**（不包含编译）。每任务 worker+watcher 双线程、1 MiB mmap 栈（不回收）与 1 ms 轮询是主要成本；大规模异步任务需限流或等待后续 executor 实现。

## 发布记录（2027-01-01）

- **发布提交 / 标签**：`4de914781765f05e650ac394e92cc3c6948648a0`（`release: Hydrogen 1.5.0 reference-compiler language increment MVP`，版本 bump + release docs）；annotated tag `v1.5.0` 指向同一提交并已推送（SSH）。
- **CI**：`Reference compiler checks` run **53147595474**（main，commit `4de9147`）success（约 76 s）；此前语言增量提交 `7a67865`（async/await）run 53144694660 success。
- **npm-publish**：run **53147854733**（tag push 触发，13:53:13Z→13:55:37Z，约 2m24s）success；工作流完成 Linux ARM64 + Windows x64 预编译构建、npm 打包、Trusted Publishing 发布与 GitHub Release 创建；未构建或附加任何 H seed/二进制。
- **npm**：`@xiaxia212/hydrogen@1.5.0`（`latest=1.5.0`，SLSA provenance；gitHead `4de914781765f05e650ac394e92cc3c6948648a0`，shasum `25b1131a5f31550cbef8b48daef0d69562ac89ca`，integrity `sha512-EKXSR5gSnYZfIS8o9WKMQ1X/saYZbOtm0aJaPCUT23HwhqIZQm8Dn2SgTR32kOhDdtfLqCOoXGbshi/yDVn6XQ==`）；registry tarball 4,947,449 B，sha256 `5810f3837c67e4e95c44498202f531edd05489315e84866bc939c0d4df51617f`。
- **GitHub Release**：`v1.5.0` 已创建（非草稿/非预发布，`https://github.com/XiaxiaStudio/hydrogen/releases/tag/v1.5.0`），资产仅 `xiaxia212-hydrogen-1.5.0.tgz`（**4,947,449 B**，sha256 `5810f3837c67e4e95c44498202f531edd05489315e84866bc939c0d4df51617f`，与 npm registry tarball 逐字节一致；GitHub API digest 相同）。
- **registry 安装验证**：`npm install -g --prefix /tmp/npm150 @xiaxia212/hydrogen@1.5.0` 成功；`hydrogen version` 输出 `Hydrogen (H) 1.5.0`；`hydrogen run examples/hello.hydro` 输出 `Hello, Hydrogen!`。
- **本地预检 tarball**（构建环境相关，仅记录）：4,999,100 B，sha256 `162c7f1740f839e429adb31542574c8c6e47a74e6494d8b3ca2f27cebe3d9dae`、sha1 `8d652d5aedf53fe7dd11fe3835908fd9abe7d492`；CI 产物与 registry/Release 资产一致。
- 发布后对仓库文档的回填提交不移动 `v1.5.0` 标签；GitHub Release notes 同步更新为最终版。
