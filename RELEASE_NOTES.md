# Hydrogen (H) 0.2.0 — 预开发历史版本记录（源码快照未保留）

> **重要说明**：0.2.0 的源码快照未保留。当前仓库历史从 0.3.0 开始；本页面**仅作为版本记录**，不提供 0.2.0 的历史源码。
> GitHub 为本 tag 自动生成的源码归档只包含本说明文件，不是当年源码；请勿当作 0.2.0 源码使用。
> 版本策略：项目完全成型前保持 0.x 预开发版本，不发布 1.0；所有 Release 均标记为 pre-release。

---

## 0.2.0 — 2026-12-19

首个 0.2 里程碑版本：核心语言稳定、完整工具链、并发/FFI/JSON/TCP 与实验性自研原生后端。

### Added — 语言与运行时

- 并发：`spawn(fn) -> JoinHandle`、`JoinHandle.join()`、`Channel<T>`（`send`/`recv`/`try_recv`/`close`/`is_closed`/`is_empty`；多生产者）；线程内 panic 在 `join()` 时重新抛出
- C FFI：`extern "C" fn ...;` 声明；支持 `Int`/`Float`/`Bool`/`String` 参数与返回（返回还支持 `Unit`）；`--include`/`--link` 与 `hydrogen.toml` 的 `[ffi]`
- 内建 JSON：`Json` 类型、`json_parse`、`json_stringify`、`json_stringify_pretty`、`json_null`/`json_bool`/`json_int`/`json_float`/`json_string`/`json_array`/`json_object`；`Json` 访问/判断/转换方法、`==`/`!=`、打印
- 时间/进程/TCP 内建：`now_ms`、`monotonic_ms`、`sleep_ms`、`exec`、`tcp_listen`/`tcp_accept`/`tcp_read`/`tcp_write`/`tcp_close`/`tcp_connect`
- 示例：`examples/json_tool.hy`（含 `data.json`）、`examples/http_server.hy`（`/`、`/health`、404、`--once`）、`examples/http_client.hy`

### Added — 自研原生后端（ARM64，`--backend=native`，实验性）

- 自写 AArch64 机器码编码器（`src/arm64.*`）：约 100 条指令形态、分支/绝对地址 fixup、标签解析
- 自写 ELF64 静态可执行文件生成器：双 `PT_LOAD`、64 KB 段对齐（兼容 4/16/64 KB 页内核）、无 `PT_INTERP`、无 section header
- 自写纯系统调用运行时（`src/native_runtime.*`）：`write`/`mmap`/`exit_group`；整数/字符串/布尔打印、`format`、字符串操作、bump 分配器、数组（新建/填充/push/排序）、`args()`、panic/断言
- 原生代码生成（`src/native_codegen.*`）：`Int`/`Float`/`Bool`/`String`/`Array<T>`、函数/递归、局部变量与帧、`if`/`while`/`for`/`loop`/`break`/`continue`/`return`、复合赋值、常量访问器、`PI`、`print/println/format/str/int/float/abs/min/max/sqrt/floor/ceil/round/filled_array/args/assert/panic/exit`、数组字面量/索引/赋值/`len/push/sort`、字符串 `+`/比较/`len/is_empty`
- 驱动集成：`--backend cpp|native|auto`；`auto` 在原生不支持时回退 C++ 后端；原生不支持时给出带位置的 `native backend: ...` 诊断；`--emit-cpp` 保持 C++ 后端
- 原生测试：`tests/native/` 15 个运行测试 + 自包含 ELF 验证（清空 `PATH`/`CXX` 构建）、`auto` 使用原生/回退、错误提示，共 19 项
- 基准脚本新增原生后端子表（运行时间、编译时间、ELF 大小）；4 个基准输出与 C++ 一致

### Added — 工具链

- 项目/包管理：`hydrogen.toml`（TOML 子集：`[package]`、`[dependencies]` 路径/git 内联表、`[ffi]`）、语义化版本约束（精确/`^`/`~`/`*`）、`hydrogen.lock`、`hydrogen new`/`init`、项目模式 `run`/`build`/`check`/`test`（`target/<name>`、`tests/test_blocks`）
- 格式化器：`hydrogen fmt [--check] [--quiet] [paths...]`；注释与换行保留、缩进/空格规范化、幂等；对全部示例和仓库 `.hy` 文件格式化后测试保持通过
- LSP：`hydrogen lsp`（stdio JSON-RPC）：诊断（语法/语义，文件/行/列）、hover（声明签名、表达式类型、内建函数）、definition、formatting；`initialize`/`shutdown`/`exit`、`didOpen`/`didChange`/`didSave`/`didClose`
- CLI：`new`、`init`、`fmt`、`lsp`；`--backend`；`args`/`in`/`exit`/`err`/`flags` 测试辅助文件

### Added — 测试、基准与文档

- 端到端测试增至 **154 项**：48 运行 + 1 测试块 + 47 编译失败 + 11 CLI + 8 项目 + 19 原生 + 8 格式化 + 4 HTTP + 8 LSP
- `make test-sanitize` 覆盖新增源码、原生后端构建与 JSON/系统/并发运行测试
- `make fuzz`：确定性随机字节/token/示例变异 fuzz 冒烟（`tests/fuzz_smoke.py`），270 次运行 0 失败
- 基准扩展：Go（1.27.5）与 Java（OpenJDK 21.0.13）实现与测量；`benchmarks/RESULTS.md` 更新
- 文档：README 重写、SPEC 0.2（`extern`、Json/Channel/JoinHandle、新内建）、COMPILER 增补原生后端/工具链章节、ROADMAP 0.2 状态与 P0–P5 对照、本 CHANGELOG

### Fixed（0.2 开发期间修复的缺陷，节选）

- 运行时函数调用 `bl` 未保存 LR 导致返回地址被覆盖（原生后端打印/分配器/数组等运行时）
- `mov sp, x29` / `mov x29, sp` 使用逻辑指令编码错误（31 被解释为 XZR）；改用 ADD 立即数
- 16 KB 页内核上代码/数据段同页导致 RW 映射覆盖代码页（原生后端改为 64 KB 段对齐）
- `args()` 返回的 `argv` 字符串未转换为 H 长度前缀字符串导致读长度越界
- 原生 `%` 与移位/越界/填充数组的 panic 消息与 C++ 运行时不一致
- 格式化器：范围 `..`/`..=` 后多空格、枚举/match 逗号续行误缩进、泛型 `<` 前多空格
- 项目依赖解析：`semverSatisfies` 返回类型错误、循环依赖检测、git 依赖缓存与锁定
- LSP：测试管道读取需无缓冲 + 原始字节解析（避免 Python 缓冲与 `select` 交互问题）；hover 在声明/调用/局部变量的定位

### Known limitations

- 原生后端仅覆盖核心子集；性能未优化（基准比 `-O3` C++ 慢 5.3–7.9 倍，`loop_sum` 因闭式优化为 249x）；仅 ARM64 Linux；暂不支持测试模式、`Float` 打印、结构体/枚举/match/闭包/泛型/trait/Map/并发/FFI/JSON/TCP/文件/时间/进程
- 默认后端仍是 C++20（完整语言/性能）；`--backend=auto` 可按程序自动选择
- 无 `dyn Trait`、trait 默认方法、关联类型、泛型 trait 方法、`impl Trait`、运算符重载、递归值类型、宏、反射、`unsafe`
- 无 async/await、有界 channel、结构化并发；无调试器集成、完整 IDE 功能、包注册表
- 无正则、TLS、加密、压缩；TCP/HTTP 仅明文基础实现
- 基准中 Go/Java 仅 4 个短基准，含进程/JVM 启动；`loop_sum` 受 C++ 闭式优化影响，已如实说明

---
