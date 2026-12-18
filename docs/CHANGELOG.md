# Changelog

## 0.3.0 — 2026-12-19

原生后端从“核心子集”升级为**完整核心语言 + 主要运行时内建**；交付 x86-64 编码器/ELF 基础设施；补充语义探针与全量差分审计；基础性能优化。

### Added — 原生后端（ARM64，`--backend=native`）

- **代码生成 v2（重写 `src/native_codegen.*`）**：完整核心语言覆盖——结构体（值语义/嵌套字段/字段函数）、枚举（负载/泛型）、`match`、`Option`/`Result`/`?`、闭包（按值捕获/嵌套/高阶/const lambda）、泛型单态化与方法、trait 静态分派（含泛型 impl）、固有/静态/字段函数调用、`Map`、`Array`/`String`/`Int`/`Float`/`Bool` 全部内建方法、`eprintln`、动态 `format`（含 `{{`/`}}`/错误 panic 消息）、值语义深拷贝、惰性 const（首次使用初始化一次）、左到右求值顺序（对齐 g++ 参考）、浮点精确 `fmod`（FMSUB 余数循环，含 `-0.0`）、NaN 比较与 `min/max/NaN` 语义、15 位有效数字 Float 打印
- **纯系统调用运行时模块**（全部 AArch64 机器码、无 libc/libm；每模块带独立自测与规范文档）：
  - `src/native_rt_str.*`：Array clone/slice/contains/sort/reverse/clear/join/pop/insert/remove（O(n log n) 堆排序）、String slice/trim/contains/starts_with/ends_with/replace/to_upper/to_lower/repeat/split/chars/hash、parse_int、parse_float（精确十进制，≤19 位有效数字与 `std::stod` 一致；>19 位约 0.13% 1 ulp 差、不接受 hex-float）
  - `src/native_rt_float.*`：`h_rt_float_to_str` 精确 15 位 `%g`（大整数精确提取、round-half-even、±0/inf/nan）；47 万+ 用例 0 差异
  - `src/native_rt_map.*`：Map new/len/clear/get/set/remove/contains/keys/values/clone（任意键 eq/clone 回调）
  - `src/native_rt_io.*`：env、read_line、read_file、write_file、now_ms、monotonic_ms、sleep_ms、clock、exec（pipe2+clone+dup3+execve+wait4，PATH 搜索，捕获 stdout；错误消息对齐参考）
  - `src/native_rt_json.*`：Json 节点构造器、parse（错误消息/字节位置对齐 `JsonParser`，含 `\uXXXX`/代理对/UTF-8）、stringify（对象键排序）、stringify_pretty（2 空格）、eq、is_*/as_*、get/at/len
  - `src/native_rt_math.*`：sin/cos/tan/log/exp/pow 双精度实现（Cody-Waite+FMA/Payne-Hanek/多项式+精确缩放/C99 pow 语义；独立测试 11092+ 用例，常规误差 ≤1–3 ulp）
  - `src/native_rt_net.*`：tcp_listen/accept/read/write/close/connect（IPv4 字面量与 `localhost`，MSG_NOSIGNAL）
- **内建接入**：`env/read_line/read_file/write_file/now_ms/monotonic_ms/sleep_ms/clock/exec`、JSON 全套（构造器/parse/stringify/方法/`==`/打印/数组/Map/Option 嵌套）、TCP 全套、`sin/cos/tan/log/exp`、`eprintln`、动态格式字符串
- **优化（基础轮）**：简单右操作数直接寄存器运算（免栈往返）、局部变量复合赋值/赋值快速路径、局部数组 `push`/变更方法直接槽写回、数组索引读写快速路径、方法接收者先于参数求值、`sort` 走运行时 O(n log n) 堆排序、`filled_array` 聚合元素克隆、动态格式单次构造
- **修复**：`h_rt_alloc` 分配总大小跨 `mmap` 被长度覆盖（导致每次分配重复 `mmap` 且 `realloc` 复制 16 MB）的既有缺陷；辅助函数 `bl` 后直接 `ret` 未保存 LR 导致死循环；`mov(rd, SP)` 被编码为 XZR（改为 `addi rd, SP, 0`）；`stLocal` 大偏移时寄存器冲突；浮点 `%` 改为精确 fmod；`min(NaN,x)` 条件码

### Added — x86-64 基础设施（独立交付，未接入主构建）

- `src/x64.hpp/.cpp`：x86-64 机器码编码器（整数/控制流/SSE2 浮点/寻址/fixup）与静态 ELF64 生成器（双 `PT_LOAD`、4KB/64KB/2MB 页对齐、`ET_EXEC`）
- `tests/tools/x64_selftest.cpp/.py`：152 指令用例/251 指令、290 项结构/金字节/ELF/错误检查、4 个 ELF 夹具；objdump+capstone 反汇编对照、readelf/自解析 ELF、qemu-x86_64 实跑验证通过
- `tests/tools/x64_notes.md`：API/指令矩阵/验证证据/未实现项/移植与集成指南
- 尚未接入 H 代码生成：x86-64 上的 H 后端未实现（`src/x64.*` 不加入主构建）

### Added — 测试、工具与文档

- `tests/native_probes/`：36 个语义探针（值语义、闭包捕获、求值顺序、浮点、const 惰性、JSON/字符串/数组方法、错误与边界等）+ 4 个编译失败诊断探针
- `tests/native_diff.py` + `tests/native_diff_report.md`：C++ 参考 vs 原生全量差分审计（run 48 + probe 36 + compile_fail 4；分类 native-pass/mismatch/unsupported/ref-fail；`--only`/`--json`/`--write-report`）
- `tests/tools/rt_*_test.cpp`：字符串/浮点/Map/IO/JSON/数学/TCP 运行时独立自测
- `tests/run_tests.py`：新增 `native_run_parity`（45 个 run 测试原生逐字节差分）与 `native_probes`（36 探针）；`native/auto_fallback` 改用并发程序触发回退
- 测试总数 **235 项**（48 运行 + 1 测试块 + 47 编译失败 + 11 CLI + 8 项目 + 8 格式化 + 4 HTTP + 8 LSP + 19 原生 + 45 原生运行差分 + 36 语义探针）；`make test-sanitize` 纳入新运行时模块与探针/run 原生构建扫描；fuzz 继续通过
- 文档：README/SPEC/COMPILER/ROADMAP/CHANGELOG 更新到 0.3.0（原生后端支持范围、已知差异、x86-64 状态、基准数据）

### Known limitations（0.3.0）

- 原生后端未支持：线程/Channel（`spawn`/`channel`/`JoinHandle`）、C FFI（`extern "C"`）、`--backend=native` 的 `test` 模式；TCP 无 DNS/IPv6/TLS；`exec` 无 ENOEXEC 回退；`read_file` 指向目录时与 C++ 参考行为不同
- 原生已知语义差异：`clock()` 返回开机单调秒（C++ 后端为进程启动相对秒）；JSON 浮点序列化用 15 位有效数字（>15 位有效数字与 C++ `to_chars` 最短往返可能不同）；`parse_float` 对 >19 位有效数字/下溢/阈值边界与 `std::stod` 有极少数差异；数学函数精度与范围见运行时说明
- 性能：原生后端仍比 `-O3` C++ 慢约 3.9–6.2 倍（未做寄存器分配/SSA/内联/循环优化；`loop_sum` 受 C++ 闭式优化影响）；默认后端仍为 C++；x86-64 H 后端未实现
- C++ 后端与语言限制同 0.2.0（无 `dyn Trait`、递归值类型、宏、async/await、调试器、正则/TLS 等）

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

## 0.1.0 — 2026-12-18

首个可用版本。编译器、运行时、CLI、测试和基准全部从零实现。

### Added

- **编译器**（C++20，无第三方依赖）
  - 手写词法分析器：注释（含嵌套块注释）、数字/字符串字面量、转义、位置追踪
  - 递归下降 + 优先级分层表达式解析器
  - 可选分号/换行终止语句；`()`/`[]`/字面量内部允许换行
  - `fn`、`struct`、`enum`、`impl`、`trait`、`const`、`type`、`import`、`test` 声明
  - 静态类型系统：`Int`、`Float`、`Bool`、`String`、`Unit`、`Never`、`Array<T>`、`Map<K,V>`、`Option<T>`、`Result<T,E>`、结构体、枚举、函数类型
  - 局部类型推断；泛型函数/结构体/枚举/impl/实例方法/静态方法；方法自身类型参数；带约束的泛型方法；trait 泛型实现
  - 模式匹配：通配符、绑定、字面量、枚举变体、嵌套模式；模式矩阵穷尽性检查
  - `?` 操作符（Option/Result）；Result 错误类型一致性检查
  - trait 静态分派（类模板特化）；trait 约束在调用点检查；泛型 trait 实现
  - 闭包按值捕获；函数值；高阶函数；泛型函数值；闭包捕获分析（无捕获生成 `[]`，有捕获生成 `[=]`）
  - 不可变默认（`let`）、可变变量（`var`）；可变性/闭包捕获修改检查
  - 常量惰性访问器（函数局部静态变量）；类型别名（支持标注、构造、静态方法、模式匹配）；模块导入（扁平命名空间、循环导入处理）
  - 结构体函数字段直接调用；字面量格式字符串编译期占位符检查
  - 错误诊断：文件:行:列、源码行、插入符
- **代码生成**
  - C++20 后端：结构体/枚举/泛型/方法/静态方法/闭包/模式匹配/trait 分派
  - GNU 语句表达式实现 `if`/`match`/块表达式，保持 `return`/`break`/`continue`/`?` 语义
  - 生成类型 `operator==` / `operator<<`
- **运行时**（header-only C++20）
  - `Option<T>`、`Result<T,E>`、`Unit`、`Bottom`
  - 打印/格式化（`{}`、`{{`、`}}`）；bool/float 专用格式；不可打印类型回退
  - 数组/字符串/Map/数值/布尔方法
  - `Array<Bool>`（`std::vector<bool>`）支持
  - 文件/环境/标准输入/命令行参数/时钟
  - panic/assert/exit 与退出码处理
  - 除零、越界、缺失键、移位计数检查
- **CLI**
  - `hydrogen run/build/check/test/version/help`
  - `--release`、`--debug`、`--emit-cpp`、`-o`
  - `$CXX` 选择 C++ 编译器
  - 嵌入运行时头文件，编译器自包含
- **测试**
  - 43 个运行测试、1 个测试块文件、47 个编译失败诊断测试、11 个 CLI 检查，共 102 项
- **基准**
  - fib、loop_sum、sieve、sort；C++/Python/Node.js 对比；输出校验
  - `benchmarks/RESULTS.md`、`benchmarks/latest_results.json`
- **文档**
  - README、语言规范、编译器架构、路线图、本变更日志

### Known limitations

- 后端生成 C++20，依赖系统 C++ 编译器；原生 SSA 后端/纯 C 后端未实现
- 无并发/异步、FFI、包管理器、格式化器、LSP
- 无 `dyn Trait`、trait 默认方法、关联类型、泛型 trait 方法
- 无递归值类型、宏、反射
- 字符串按 UTF-8 字节索引/切片
- 闭包捕获变量只读
- 泛型构造器在无法从实参推断时需要类型上下文
- 对 Go/Java 的 10%–30% 性能目标未在本地验证
