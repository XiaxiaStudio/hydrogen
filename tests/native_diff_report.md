# Hydrogen 原生后端差分测试与覆盖缺口审计报告

> 由 `python3 tests/native_diff.py --write-report`（或 `--md PATH`）自动生成；重建 `build/hydrogen` 后重跑即可刷新。报告严格区分 `native-pass` / `native-mismatch` / `native-unsupported` / `ref-fail`：`native-mismatch` 是已支持子集上的静默行为偏差，`native-unsupported` 仅表示该特性尚未接入。

## 1. 快照、判定规则与复现方式

| 项 | 值 |
|---|---|
| 生成时间 | 2026-12-19 09:53:11 +0800 |
| 调用命令 | `python3 tests/native_diff.py --write-report` |
| 编译器 | `Hydrogen (H) 0.4.0`；sha256 `90bfcc5c1a05fdf983986bd74b75ffdd11be426f1efed7220452903f65d57670`；mtime 2026-12-19 09:37:57  |
| 编译器路径 | `build/hydrogen` |
| 主机 | Linux / `aarch64`；Linux-6.18.65+rpt-rpi-2712-aarch64-with-glibc2.41 |
| 后端 | 参考 `--backend=cpp`；原生 `--backend=native`（显式，不回退） |
| 用例 | run 48 + probe 44 + compile_fail 4；`--only` 过滤：无 |
| 产物与 cwd | `.hydrogen/native_diff/{work,ref,native}`；构建/运行 cwd 为 `work/`（`io.hy` 的 `.hydrogen/io_test.txt` 在其内） |
| 超时/环境 | 编译 60s，运行 10s；`HYDROGEN_TEST_ENV=yes`；`argv[0]=hydrogen-test`；无 `.in` 时空 EOF stdin |
| 运行期间编译器变化 | 否 |
| 结果时效 | 本报告为截至生成时间与编译器 sha256 的 as-of 快照；若之后重建 `build/hydrogen`（例如后续模块集成/修复）请重跑刷新，以新快照与编译器哈希为准。 |
| 脚本规模 | `tests/native_diff.py`：2001 行 / 93.0 KB（单文件、仅标准库；早期内嵌的长篇报告文本已改为按本次结果动态生成） |

- **参考校验**：C++ 后端构建成功、正常退出（无信号）、退出码等于 `.exit`、stdout 等于 `.out`（若有）、stderr 满足 `.err` 子串规则（无 `.err` 时为空），否则为 `ref-fail` 且不运行原生后端。
- **原生判定**：构建失败且 stderr 含 `native backend:` → `native-unsupported`；否则构建成功即同 args/stdin/cwd 运行并比较 stdout（逐字节）、退出码（信号归一 128+signal）、stderr（逐字节，panic 信息须一致）；超时/崩溃/非 unsupported 构建失败均判 `native-mismatch`。
- **编译失败探针**：参考必须拒绝（非 0，且含 `.err` 子串）；原生须退出码相同且 stderr 逐字节一致，否则 mismatch。
- **副作用与顺序**：所有用例串行执行；脚本先清空 `.hydrogen/native_diff/` 再重建产物；`--only <name>` 复现单个用例（详细加 `-v`）；`--json -` 输出机器可读结果；`--list` 列出用例名。
- **限制**：探针 `.out` 为按语言规范/参考语义人工核对写入（可反向校验参考）；run 测试的“源码推断特性”为启发式正则；mismatch 的最小复现以探针源码给出（run 测试给路径与首次差异，未做自动语句级缩减）；若运行期间 `build/hydrogen` 被重建，末尾 sha256 检查会警告但本次结果可能混合版本。
- **覆盖边界**：差分范围为 `tests/run`（48）+ `tests/native_probes`（含 compile_fail）；不运行 `--backend=native` test 模式（由 `tests/run_tests.py` 的 native_test ×3 覆盖）、`examples/`、benchmarks、性能/内存；TCP 因 run 无 TCP 用例未纳入（由 examples 与 `tests/tools/rt_net_test.cpp` 另行验证）；FFI 未加专用探针（由 `run/ffi_demo` 与 `tests/tools/ffi_prod_test.cpp` 覆盖；探针运行器支持 `.flags`/`.args`/`.in`，按任务约定本轮未加 FFI 探针）。`probe/runtime_io_edges` 依赖脚本在 `.hydrogen/native_diff/work/noexec_fixture` 准备的 0755 无 shebang 文本（exec ENOEXEC shell 回退）。
- **脚本与维护**：`tests/native_diff.py` 为单文件（仅 Python 标准库），自动发现 `tests/run/*.hy`、`tests/native_probes/*.hy` 与 `compile_fail/*.hy`；报告中的汇总、分组、mismatch 差异/最小复现、优先级（P0/Pn）全部由本次结果计算，避免硬编码结果。新增探针只需放入 `.hy` 并配套同名 `.out/.exit/.err/.features`（compile_fail 用 `.err`）；`.features` 为逗号分隔标签。`--json` 输出包含 `summary`、`mismatches`、`primary_gap_run`、`source_feature_run`、`cases` 等字段，可接入 CI；完整命令见 6.4。

## 2. 汇总

| 类别 | 总数 | native-pass | native-mismatch | native-unsupported | ref-fail |
|---|---|---|---|---|---|
| `tests/run` 运行测试 | 48 | 48 | 0 | 0 | 0 |
| 语义探针 `tests/native_probes/*.hy` | 44 | 44 | 0 | 0 | 0 |
| 编译失败探针 `tests/native_probes/compile_fail/*.hy` | 4 | 4 | 0 | 0 | 0 |
| **合计** | **96** | **96** | **0** | **0** | **0** |

**判定：PASS** — 退出码 `0`（`native-unsupported` 不计为失败；存在 mismatch 或 ref-fail 时为 1）。

要点：

- `tests/run`：`native-pass` 48/48、`native-mismatch` 0、`native-unsupported` 0、`ref-fail` 0。
  - 通过项：`run/alias`、`run/alias2`、`run/alias3`、`run/basic`、`run/bool_array`、`run/closures_loops`、`run/collections`、`run/concrete_trait_impl`、`run/const_lambda`、`run/control`、`run/errors`、`run/exit`、`run/ffi_demo`、`run/filled`、`run/flow`、`run/functions`、`run/generic_enum`、`run/generic_enum_static`、`run/generic_infer`、`run/generic_method_generic_fn`、`run/generic_methods`、`run/generics`、`run/generics_more`、`run/higher_order_values`、`run/import_main`、`run/infer_literals`、`run/int_limits`、`run/io`、`run/json_builtins`、`run/main_int`、`run/map_fn`、`run/map_struct`、`run/match_neg`、`run/misc`、`run/more`、`run/panic`、`run/print_generic`、`run/readme_sample`、`run/readme_sample2`、`run/reduce_fn`、`run/slices`、`run/sys_builtins`、`run/thread_panic`、`run/threads`、`run/traits`、`run/traits_generic_more`、`run/traits_more`、`run/types_order`。
- 语义探针：`native-pass` 44/44、`native-mismatch` 0、`native-unsupported` 0、`ref-fail` 0。
- 编译失败探针：`native-pass` 4/4（`native-pass` = 两个后端给出相同前端诊断）。
- 本次未发现 `native-mismatch`。

**关键模块集成状态（由本次用例结果动态推断，截至生成本报告时）：**

| 模块/特性 | 本次状态 | 对应用例 |
|---|---|---|
| rt-io（文件/环境/时间/进程内建） | native-pass（已集成） | `run/io`、`run/sys_builtins` |
| rt-json（JSON 解析/序列化/构造器） | native-pass（已集成） | `run/json_builtins` |
| rt-math（sin/cos/tan/log/exp/pow） | native-pass（已集成） | `probe/math_functions` |
| rt-net / TCP | 差分未覆盖（`tests/run` 无 TCP 用例；rt-net 已集成，由 examples/tests/tools 另行验证） | `examples/http_server.hy`/`http_client.hy`、`tests/tools/rt_net_test.cpp` |
| 线程/Channel（rt-thread） | native-pass（已集成） | `run/threads`、`run/thread_panic` |
| FFI（rt-ffi，动态 ELF） | native-pass（已集成） | `run/ffi_demo` |
| native test 模式 | 差分未覆盖（本脚本不运行 test 模式；由 run_tests.py 覆盖） | `tests/run_tests.py` native_test ×3 |

**模块结论（as-of）**：rt-io 已集成，`run/io` 与 `run/sys_builtins` native-pass；rt-json 已集成，`run/json_builtins` native-pass；rt-math 已集成，`probe/math_functions` native-pass；线程/Channel 已集成，`run/threads` 与 `run/thread_panic` native-pass；FFI 已集成，`run/ffi_demo` native-pass；本次无 unsupported run 测试；rt-net/TCP 与 native test 模式不在本差分脚本覆盖范围（见 6.4）。

## 3. native-mismatch 详情（最高优先级）

本次运行未发现 `native-mismatch`。

## 4. 语义探针结果

探针位于 `tests/native_probes/`：`.out`/`.exit`/`.err` 声明参考期望，`.features` 标注覆盖特性；脚本用 C++ 参考后端校验期望后再与原生差分。`compile_fail/*.hy` 为前端诊断探针（for 迭代约束、match 穷尽性、常量循环依赖）。0.4.0 新增 8 个并发/运行时对齐探针；FFI 专用探针未添加（由 `run/ffi_demo` 与 `tests/tools/ffi_prod_test.cpp` 覆盖）；`native test` 模式与 TCP 不在本差分脚本覆盖范围（见 6.4）。

| 探针 | 状态 | 覆盖特性 | 首个阻断特性 | 差异/错误摘要 | 描述 |
|---|---|---|---|---|---|
| `probe/array_copy_call` | pass | `数组值语义、函数传参/返回` | — | `与参考一致` | 探针：函数传参与返回的数组复制语义 |
| `probe/array_copy_const` | pass | `数组值语义、常量惰性初始化` | — | `与参考一致` | 探针：常量数组每次取值应为独立副本（后续常量缓存实现不得共享可变数组） |
| `probe/array_copy_index` | pass | `数组值语义` | — | `与参考一致` | 探针：数组赋值后的值语义独立性（索引写入不得影响原数组） |
| `probe/array_copy_push` | pass | `数组值语义` | — | `与参考一致` | 探针：数组复制后 push 的值语义独立性（含容量增长后的原地追加） |
| `probe/array_methods_basic` | pass | `数组方法` | — | `与参考一致` | 探针：Array 常用方法（pop/insert/remove/reverse/contains/first/last/slice/join/sort） |
| `probe/array_methods_hof` | pass | `数组方法、数组高阶方法、闭包/函数值` | — | `与参考一致` | 探针：数组高阶方法（map/filter/reduce/any/all/find） |
| `probe/array_sort_int` | pass | `数组方法` | — | `与参考一致` | 探针：Array<Int> sort 边界（空/单元素/重复/INT64 边界） |
| `probe/channel_basic` | pass | `并发/Channel` | — | `与参考一致` | 探针：Channel 基本语义（FIFO/try_recv Option/close/排空/多类型，单线程确定性） |
| `probe/channel_closed_panic` | pass | `并发/Channel、panic 语义` | — | `与参考一致` | 探针：向已关闭 Channel 发送应 panic（错误信息与退出码 101 对齐参考） |
| `probe/clock_epoch` | pass | `时钟纪元、系统内建边界` | — | `与参考一致` | 探针：clock() 首调用纪元与单调性、monotonic_ms/now_ms 基本断言（避免依赖绝对时间/不稳定断言） |
| `probe/closure_capture_value` | pass | `闭包/函数值、值语义` | — | `与参考一致` | 探针：闭包按值捕获（外部变量之后修改不影响闭包；数组/结构体捕获独立；每次调用局部状态独立） |
| `probe/const_lazy_init` | pass | `常量惰性初始化` | — | `与参考一致` | 探针：常量惰性初始化：未使用不求值，首次使用后才初始化且只求值一次 |
| `probe/enum_value_semantics` | pass | `枚举、match、值语义` | — | `与参考一致` | 探针：枚举值语义（带负载枚举赋值独立、方法 self、match 解构、枚举数组） |
| `probe/eprintln_basic` | pass | `eprintln` | — | `与参考一致` | 探针：eprintln 输出到 stderr，不应混入 stdout |
| `probe/eval_order_calls` | pass | `求值顺序、打印求值顺序` | — | `与参考一致` | 探针：求值顺序（函数调用/方法调用/println/format 的副作用参数，以及数组字面量） |
| `probe/float_mod` | pass | `浮点取模、浮点运算` | — | `与参考一致` | 探针：浮点取模的符号与精度（-0.0 % 1.0 的符号；5.0 % 0.1 应与 fmod 一致而非 0） |
| `probe/float_nan_compare` | pass | `浮点比较(NaN)、浮点运算` | — | `与参考一致` | 探针：NaN 参与浮点比较与 min/max 时的 IEEE 语义（对照 C++ 参考） |
| `probe/float_ops` | pass | `浮点运算` | — | `与参考一致` | 探针：浮点常规语义（算术/比较/取模/无穷/舍入/sqrt/转换/复合赋值，不依赖浮点打印） |
| `probe/float_parse` | pass | `浮点解析、数值转换` | — | `与参考一致` | 探针：float(String)/parse_float 的小数、指数、特殊值与非法输入（对照 C++ stod） |
| `probe/float_parse_hex` | pass | `浮点解析(hex)、数值转换` | — | `与参考一致` | 探针：parse_float/float(String) 的 hex-float、次正规 ERANGE 与普通十进制语义（对照 std::stod） |
| `probe/float_print` | pass | `浮点打印/格式化` | — | `与参考一致` | 探针：Float 打印/格式化/str 应与 C++ 参考（setprecision(15)）一致 |
| `probe/format_nonliteral` | pass | `非字面量格式字符串` | — | `与参考一致` | 探针：运行期变量格式字符串（println/format 的 fmt 不是字面量） |
| `probe/int_bounds` | pass | `整数边界` | — | `与参考一致` | 探针：整数边界（回绕、INT64_MIN 的 abs/neg/div/mod、str/int 往返、移位、min/max） |
| `probe/int_float_convert_nan` | pass | `数值转换` | — | `与参考一致` | 探针：int(Float) 非有限值应 panic（参考：cannot convert non-finite Float to Int） |
| `probe/int_float_convert_range` | pass | `数值转换` | — | `与参考一致` | 探针：int(Float) 越界应 panic（参考：Float value is out of Int range），原生不得饱和 |
| `probe/int_float_convert_valid` | pass | `数值转换` | — | `与参考一致` | 探针：int()/float() 合法范围内转换（含 Bool/Int/Float 互转） |
| `probe/int_parse_invalid_msg` | pass | `整数解析、打印求值顺序` | — | `与参考一致` | 探针：int(String) 非法输入的 panic 信息与输出时机 |
| `probe/int_parse_overflow` | pass | `整数解析` | — | `与参考一致` | 探针：int(String) 越界应 panic（参考：invalid Int string），原生不得回绕 |
| `probe/int_parse_valid` | pass | `整数解析、数值转换` | — | `与参考一致` | 探针：int(String) 合法输入（符号/前导空格/前导零/INT64 边界） |
| `probe/int_parse_whitespace` | pass | `整数解析` | — | `与参考一致` | 探针：int(String) 对 C++ stoll 前导空白（\t/\n/\r）的处理 |
| `probe/json_shortest_float` | pass | `JSON 最短浮点、JSON` | — | `与参考一致` | 探针：JSON 最短往返浮点（to_chars 风格）、-0.0、整数值 .0、非有限→null、解析/相等 |
| `probe/map_value_semantics` | pass | `Map、值语义` | — | `与参考一致` | 探针：Map 访问/复制独立性/insert/remove/keys/values/clear/非字符串键 |
| `probe/match_exhaustive` | pass | `match、枚举、Option/Result` | — | `与参考一致` | 探针：match 穷尽/嵌套/枚举/字符串/布尔/Option 模式与表达式值 |
| `probe/math_functions` | pass | `数学函数` | — | `与参考一致` | 探针：sin/cos/tan/log/exp/pow 等浮点数学函数 |
| `probe/nested_value_semantics` | pass | `值语义、数组值语义、结构体、Map、枚举` | — | `与参考一致` | 探针：复合值语义（结构体含数组/嵌套结构体、结构体数组、Map 值、枚举载荷、方法 self、参数/返回复制） |
| `probe/option_result_flow` | pass | `Option/Result、match` | — | `与参考一致` | 探针：Option/Result、unwrap_or、match 处理、? 传播、is_some/is_ok |
| `probe/print_eval_order` | pass | `打印求值顺序` | — | `与参考一致` | 探针：println/print 的格式字面量与参数副作用求值顺序 |
| `probe/runtime_io_edges` | pass | `系统内建边界、exec/ENOEXEC` | — | `与参考一致` | 探针：系统内建边界（read_file 目录、write_file 目录错误、exec 缺失/目录/失败/ENOEXEC shell 回退；依赖 native_diff.py 在 work cwd 准备的 noexec_fixture） |
| `probe/string_core` | pass | `字符串核心` | — | `与参考一致` | 探针：字符串核心语义（拼接/比较/转义/Unicode 字节/format/str/合法 int 解析） |
| `probe/string_iteration` | pass | `字符串迭代` | — | `与参考一致` | 探针：for 迭代字符串（按 UTF-8 字节给出单字节 String） |
| `probe/string_methods` | pass | `String 方法、字符串核心` | — | `与参考一致` | 探针：String 内建方法（trim/split/contains/starts_with/ends_with/replace/大小写/chars/repeat/slice/parse） |
| `probe/struct_value_semantics` | pass | `结构体、值语义` | — | `与参考一致` | 探针：结构体值语义（赋值/嵌套复制/方法 self 值语义/参数返回复制） |
| `probe/thread_panic_join` | pass | `线程/JoinHandle、线程 panic` | — | `与参考一致` | 探针：worker panic 在 join() 时于主线程重抛（先收到 worker 发送值，再 join；退出 101） |
| `probe/threads_shared` | pass | `并发/Channel、线程/JoinHandle、闭包/函数值` | — | `与参考一致` | 探针：spawn/JoinHandle 共享 Channel（多 worker 聚合排序、闭包按值捕获、worker 关闭 channel） |

### 4.1 编译失败探针

| 探针 | 覆盖特性 | 状态 | 说明 |
|---|---|---|---|
| `compile_fail/const_cycle` | `常量循环依赖、sema 编译错误` | pass | `两个后端给出相同编译错误诊断` |
| `compile_fail/for_iter_modify_root` | `for 迭代约束、sema 编译错误` | pass | `两个后端给出相同编译错误诊断` |
| `compile_fail/match_non_exhaustive_enum` | `match 穷尽性、sema 编译错误` | pass | `两个后端给出相同编译错误诊断` |
| `compile_fail/match_non_exhaustive_int` | `match 穷尽性、sema 编译错误` | pass | `两个后端给出相同编译错误诊断` |

`native-pass` 表示两个后端都以相同退出码拒绝程序且 stderr 诊断逐字节一致；若原生接受非法程序或给出 `native backend:` 报错而非前端诊断，则判 mismatch。

### 4.2 语义探针覆盖点（对照任务要求）

| 覆盖语义 | 探针 |
|---|---|
| 数组值语义/复制（索引写入、容量增长后 push、常量数组、嵌套复合值） | probe/array_copy_index、probe/array_copy_push、probe/array_copy_const、probe/nested_value_semantics |
| `let a=[1]; let b=a; var c=b; c.push(2)` 场景 | probe/array_copy_push（第一段） |
| 函数传参/返回的复制语义 | probe/array_copy_call、probe/nested_value_semantics |
| 结构体/枚举/数组/Map 值语义、嵌套复制、方法 self、参数/返回复制 | probe/nested_value_semantics、probe/struct_value_semantics、probe/enum_value_semantics、probe/map_value_semantics |
| 闭包按值捕获（外部修改不影响闭包；数组/结构体捕获独立；工厂闭包；每次调用局部状态） | probe/closure_capture_value |
| `for` 迭代期间禁止修改根变量（sema 编译错误） | compile_fail/for_iter_modify_root |
| 常量惰性初始化（未使用不求值、首次使用后只一次、常量依赖） | probe/const_lazy_init、probe/array_copy_const |
| 整数边界、`int(String)` 解析/空白/越界/非法信息、`int(Float)` 转换与 panic | probe/int_bounds、probe/int_parse_valid、probe/int_parse_whitespace、probe/int_parse_overflow、probe/int_parse_invalid_msg、probe/int_float_convert_valid、probe/int_float_convert_range、probe/int_float_convert_nan |
| 浮点打印/格式、解析、运算、取模、NaN 比较与 min/max、数学函数 | probe/float_print、probe/float_parse、probe/float_ops、probe/float_mod、probe/float_nan_compare、probe/math_functions |
| 字符串核心/迭代/String 方法，数组方法/高阶方法/排序 | probe/string_core、probe/string_iteration、probe/string_methods、probe/array_methods_basic、probe/array_methods_hof、probe/array_sort_int |
| 求值顺序（println/format、函数/方法调用副作用参数、数组字面量） | probe/print_eval_order、probe/eval_order_calls |
| match 穷尽性（运行时 + 编译期）、Option/Result 与 `?` | probe/match_exhaustive、probe/option_result_flow、compile_fail/match_non_exhaustive_int、compile_fail/match_non_exhaustive_enum |
| 常量直接循环依赖（前端诊断） | compile_fail/const_cycle |
| eprintln、非字面量格式字符串 | probe/eprintln_basic、probe/format_nonliteral |
| 并发：Channel FIFO/try_recv/close/排空；多 worker 共享 Channel + 闭包捕获 + JoinHandle join；线程 panic 经 join 传播；向已关闭 Channel 发送 panic | probe/channel_basic、probe/threads_shared、probe/thread_panic_join、probe/channel_closed_panic |
| 运行时对齐：JSON 最短往返浮点/-0.0/整数值 .0/非有限→null/解析相等；parse_float hex/次正规 ERANGE/溢出/非法；read_file 目录、write_file 目录错误、exec 缺失/目录/ENOEXEC shell 回退；clock 首调用纪元与单调性 | probe/json_shortest_float、probe/float_parse_hex、probe/runtime_io_edges、probe/clock_epoch |
| FFI（未新增专用探针；由 run/ffi_demo 与 tests/tools 覆盖） | run/ffi_demo、tests/tools/ffi_prod_test.cpp |
| native test 模式（差分脚本不运行 test 模式；由 run_tests.py 覆盖） | tests/run_tests.py native_test ×3 |
| TCP（run 无 TCP 用例；由 examples 与 tests/tools 另行验证） | examples/http_server.hy、examples/http_client.hy、tests/tools/rt_net_test.cpp |

## 5. `tests/run` 覆盖现状

### 5.1 逐测试分类与特性推断

`首个阻断特性` 来自原生实际返回的第一条 `native backend:` 错误；`源码推断特性` 为启发式静态推断，用于看修复当前阻断后可能遇到的下一个缺口，不代表编译器实际执行路径。

| 测试 | 状态 | 首个阻断特性 | 源码推断特性 | 说明（错误摘要/差异） |
|---|---|---|---|---|
| `run/alias` | pass | `—` | `结构体、Option/Result、泛型、Trait/方法` | `一致` |
| `run/alias2` | pass | `—` | `结构体、泛型、Trait/方法` | `一致` |
| `run/alias3` | pass | `—` | `结构体、枚举、match、Option/Result、泛型` | `一致` |
| `run/basic` | pass | `—` | `浮点打印/格式化、数组方法、结构体、Map` | `一致` |
| `run/bool_array` | pass | `—` | `数组方法、数组高阶方法、闭包/函数值、Option/Result` | `一致` |
| `run/closures_loops` | pass | `—` | `数组方法、闭包/函数值、Map` | `一致` |
| `run/collections` | pass | `—` | `浮点打印/格式化、数组方法、结构体、闭包/函数值、Map、嵌套数组` | `一致` |
| `run/concrete_trait_impl` | pass | `—` | `结构体、泛型、Trait/方法` | `一致` |
| `run/const_lambda` | pass | `—` | `match、闭包/函数值` | `一致` |
| `run/control` | pass | `—` | `整数解析、浮点打印/格式化、数学函数、字符串迭代、String 方法、数组方法、match、Map` | `一致` |
| `run/errors` | pass | `—` | `整数解析、String 方法、数组方法、数组高阶方法、match、闭包/函数值、Option/Result` | `一致` |
| `run/exit` | pass | `—` | `—` | `一致` |
| `run/ffi_demo` | pass | `—` | `浮点打印/格式化、数学函数、FFI` | `一致` |
| `run/filled` | pass | `—` | `数组方法` | `一致` |
| `run/flow` | pass | `—` | `match、Option/Result` | `一致` |
| `run/functions` | pass | `—` | `数组高阶方法、闭包/函数值、泛型` | `一致` |
| `run/generic_enum` | pass | `—` | `结构体、枚举、match、Option/Result、泛型` | `一致` |
| `run/generic_enum_static` | pass | `—` | `枚举、match、泛型、Trait/方法` | `一致` |
| `run/generic_infer` | pass | `—` | `结构体、Option/Result、泛型、Trait/方法` | `一致` |
| `run/generic_method_generic_fn` | pass | `—` | `数组高阶方法、结构体、闭包/函数值、泛型、Trait/方法` | `一致` |
| `run/generic_methods` | pass | `—` | `数组高阶方法、结构体、闭包/函数值、泛型、Trait/方法` | `一致` |
| `run/generics` | pass | `—` | `浮点打印/格式化、数组方法、数组高阶方法、结构体、枚举、match、闭包/函数值、Option/Result、泛型、Trait/方法` | `一致` |
| `run/generics_more` | pass | `—` | `结构体、闭包/函数值、泛型、Trait/方法` | `一致` |
| `run/higher_order_values` | pass | `—` | `数组高阶方法、闭包/函数值、Option/Result` | `一致` |
| `run/import_main` | pass | `—` | `模块导入` | `一致` |
| `run/infer_literals` | pass | `—` | `Option/Result、Map` | `一致` |
| `run/int_limits` | pass | `—` | `match` | `一致` |
| `run/io` | pass | `—` | `String 方法、match、Option/Result、系统内建` | `一致` |
| `run/json_builtins` | pass | `—` | `浮点打印/格式化、match、Option/Result、Map、JSON` | `一致` |
| `run/main_int` | pass | `—` | `—` | `一致` |
| `run/map_fn` | pass | `—` | `数组方法、闭包/函数值、Map` | `一致` |
| `run/map_struct` | pass | `—` | `浮点打印/格式化、结构体、Map` | `一致` |
| `run/match_neg` | pass | `—` | `数组高阶方法、match、闭包/函数值` | `一致` |
| `run/misc` | pass | `—` | `浮点打印/格式化、结构体、枚举、match、Option/Result、Map、Trait/方法` | `一致` |
| `run/more` | pass | `—` | `结构体、枚举、match、闭包/函数值、Option/Result、泛型、Trait/方法` | `一致` |
| `run/panic` | pass | `—` | `—` | `一致` |
| `run/print_generic` | pass | `—` | `闭包/函数值、泛型` | `一致` |
| `run/readme_sample` | pass | `—` | `浮点打印/格式化、数组高阶方法、结构体、match、闭包/函数值、Option/Result、泛型、Trait/方法` | `一致` |
| `run/readme_sample2` | pass | `—` | `整数解析、浮点打印/格式化、String 方法、结构体、枚举、match、Option/Result` | `一致` |
| `run/reduce_fn` | pass | `—` | `数组高阶方法、闭包/函数值` | `一致` |
| `run/slices` | pass | `—` | `String 方法、数组方法` | `一致` |
| `run/sys_builtins` | pass | `—` | `String 方法、match、Option/Result、系统内建` | `一致` |
| `run/thread_panic` | pass | `—` | `数组方法、闭包/函数值、线程/Channel` | `一致` |
| `run/threads` | pass | `—` | `数组方法、闭包/函数值、线程/Channel` | `一致` |
| `run/traits` | pass | `—` | `结构体、泛型、Trait/方法` | `一致` |
| `run/traits_generic_more` | pass | `—` | `结构体、泛型、Trait/方法` | `一致` |
| `run/traits_more` | pass | `—` | `结构体、泛型、Trait/方法` | `一致` |
| `run/types_order` | pass | `—` | `结构体、Option/Result、泛型、Trait/方法` | `一致` |

### 5.2 未支持 run 测试（按首个阻断特性分组）

当前所有 `tests/run` 测试均非 unsupported。

> **rt-io 状态**：`run/io` 与 `run/sys_builtins` 当前均 native-pass（args/read_line/write_file/read_file/env 与 monotonic_ms/now_ms/sleep_ms/exec 均与参考一致）。

### 5.3 按源码推断特性统计（一个测试可命中多个特性）

| 源码推断特性 | 测试数 | 测试列表 |
|---|---|---|
| `结构体` | 21 | `run/alias`、`run/alias2`、`run/alias3`、`run/basic`、`run/collections`、`run/concrete_trait_impl`、`run/generic_enum`、`run/generic_infer`、`run/generic_method_generic_fn`、`run/generic_methods`、`run/generics`、`run/generics_more`、`run/map_struct`、`run/misc`、`run/more`、`run/readme_sample`、`run/readme_sample2`、`run/traits`、`run/traits_generic_more`、`run/traits_more`、`run/types_order` |
| `枚举` | 7 | `run/alias3`、`run/generic_enum`、`run/generic_enum_static`、`run/generics`、`run/misc`、`run/more`、`run/readme_sample2` |
| `match` | 17 | `run/alias3`、`run/const_lambda`、`run/control`、`run/errors`、`run/flow`、`run/generic_enum`、`run/generic_enum_static`、`run/generics`、`run/int_limits`、`run/io`、`run/json_builtins`、`run/match_neg`、`run/misc`、`run/more`、`run/readme_sample`、`run/readme_sample2`、`run/sys_builtins` |
| `闭包/函数值` | 19 | `run/bool_array`、`run/closures_loops`、`run/collections`、`run/const_lambda`、`run/errors`、`run/functions`、`run/generic_method_generic_fn`、`run/generic_methods`、`run/generics`、`run/generics_more`、`run/higher_order_values`、`run/map_fn`、`run/match_neg`、`run/more`、`run/print_generic`、`run/readme_sample`、`run/reduce_fn`、`run/thread_panic`、`run/threads` |
| `泛型` | 19 | `run/alias`、`run/alias2`、`run/alias3`、`run/concrete_trait_impl`、`run/functions`、`run/generic_enum`、`run/generic_enum_static`、`run/generic_infer`、`run/generic_method_generic_fn`、`run/generic_methods`、`run/generics`、`run/generics_more`、`run/more`、`run/print_generic`、`run/readme_sample`、`run/traits`、`run/traits_generic_more`、`run/traits_more`、`run/types_order` |
| `Trait/方法` | 16 | `run/alias`、`run/alias2`、`run/concrete_trait_impl`、`run/generic_enum_static`、`run/generic_infer`、`run/generic_method_generic_fn`、`run/generic_methods`、`run/generics`、`run/generics_more`、`run/misc`、`run/more`、`run/readme_sample`、`run/traits`、`run/traits_generic_more`、`run/traits_more`、`run/types_order` |
| `Map` | 9 | `run/basic`、`run/closures_loops`、`run/collections`、`run/control`、`run/infer_literals`、`run/json_builtins`、`run/map_fn`、`run/map_struct`、`run/misc` |
| `String 方法` | 6 | `run/control`、`run/errors`、`run/io`、`run/readme_sample2`、`run/slices`、`run/sys_builtins` |
| `数组方法` | 12 | `run/basic`、`run/bool_array`、`run/closures_loops`、`run/collections`、`run/control`、`run/errors`、`run/filled`、`run/generics`、`run/map_fn`、`run/slices`、`run/thread_panic`、`run/threads` |
| `数组高阶方法` | 10 | `run/bool_array`、`run/errors`、`run/functions`、`run/generic_method_generic_fn`、`run/generic_methods`、`run/generics`、`run/higher_order_values`、`run/match_neg`、`run/readme_sample`、`run/reduce_fn` |
| `嵌套数组` | 1 | `run/collections` |
| `Option/Result` | 18 | `run/alias`、`run/alias3`、`run/bool_array`、`run/errors`、`run/flow`、`run/generic_enum`、`run/generic_infer`、`run/generics`、`run/higher_order_values`、`run/infer_literals`、`run/io`、`run/json_builtins`、`run/misc`、`run/more`、`run/readme_sample`、`run/readme_sample2`、`run/sys_builtins`、`run/types_order` |
| `模块导入` | 1 | `run/import_main` |
| `FFI` | 1 | `run/ffi_demo` |
| `JSON` | 1 | `run/json_builtins` |
| `线程/Channel` | 2 | `run/thread_panic`、`run/threads` |
| `TCP` | 0 | — |
| `系统内建` | 2 | `run/io`、`run/sys_builtins` |
| `浮点打印/格式化` | 10 | `run/basic`、`run/collections`、`run/control`、`run/ffi_demo`、`run/generics`、`run/json_builtins`、`run/map_struct`、`run/misc`、`run/readme_sample`、`run/readme_sample2` |
| `数学函数` | 2 | `run/control`、`run/ffi_demo` |
| `字符串迭代` | 1 | `run/control` |
| `eprintln` | 0 | — |
| `整数解析` | 3 | `run/control`、`run/errors`、`run/readme_sample2` |
| `非字面量格式字符串` | 0 | — |

注：源码推断是正则启发式，仅用于估计依赖面；精确当前阻断以 5.1/5.2 为准。`TCP` 在 `tests/run` 中无直接用例（TCP/HTTP 示例在 `examples/`；rt-net 已集成，由 `examples/http_server.hy`/`http_client.hy` 与 `tests/tools/rt_net_test.cpp` 另行验证，本脚本默认不运行 examples）；`JSON` 仅 `json_builtins`；`FFI` 仅 `ffi_demo`；`线程/Channel` 为 `threads`/`thread_panic`；`native test` 模式由 `tests/run_tests.py` 的 native_test ×3 覆盖（本脚本不运行 test 模式）。

## 6. 缺口分析与优先级建议

### 6.1 当前 mismatch 根因速览

本次未发现 mismatch。

### 6.2 未支持特性总览（run 首个阻断 + 探针未通过）

当前无 unsupported 用例。

### 6.3 建议推进顺序（由本次结果自动生成）

- **P0 — 无（本次全部用例 native-pass）**：共 96 个用例全部 native-pass（run 48/48、probe 44/44、compile_fail 4/4）；mismatch/unsupported/ref-fail 均为 0。保持 `--write-report` 回归；0.4.0 已知非差分限制与未覆盖项见 6.4。

> 排序逻辑：先修复全部已支持子集上的 mismatch；再按 run 测试首个阻断数量/依赖补齐未支持特性；仅探针暴露的缺口排在 run 缺口之后。当前 0.4.0 快照无 mismatch / unsupported；若后续改动引入 mismatch，重跑后自动进入 P0；非差分限制与未覆盖项见 6.4。

### 6.4 0.4.0 剩余限制与非差分覆盖项（as-of；非本次差分失败）

以下来自 0.4.0 的 README/CHANGELOG/ROADMAP 与本次审计范围核对，**不属于** `native-mismatch` 或 `native-unsupported`（本轮二者均为 0）；列出以避免把“差分全 pass”误解为“无已知限制”。

| 方面 | 0.4.0 现状 / 剩余限制 |
|---|---|
| **TCP / rt-net** | 仅 IPv4 字面量与 `localhost`，无 DNS/IPv6/TLS；`tests/run` 无 TCP 用例，由 `examples/http_server.hy`/`http_client.hy`（rt-net 已集成，原生端到端验证）与 `tests/tools/rt_net_test.cpp` 覆盖。 |
| **C/C++ FFI** | 仅主线程（H `spawn` 线程内调用 libc/C++ 不安全）；无头文件解析/自动 ABI 推断/数据符号/回调/可变参数，>8 参数不支持；`--include` 仅非空校验；不运行 atexit、C++ 静态析构与 stdio flush；C ABI 返回宽度依赖内置表或 `--ffi-abi`；>8 参数等限制下 `--backend=auto` 可能回退 C++。 |
| **性能优化** | 0.4.0 已加入标量局部寄存器提升（X19–X28）、整数快速路径、分支融合、调用去栈与 Int 排序快路径，但仍慢于 `-O3` C++；无数组位打包、SSA、内联、循环优化（计划见 `docs/PERF_PLAN.md`）。 |
| **后端切换 / x86-64** | C++ 后端仍为默认/参考后端，尚未移除；`hydrogen test` 默认仍走 C++（`--backend=native` 可用）；`src/x64.*` 编码器/ELF 基础设施已就绪，但未接入 H 代码生成（H 的 x86-64 后端未实现）。 |
| **运行时边界** | bump 分配器不回收；线程栈与 Channel 无界且无取消/select；`tcp_read` 单次返回当前可用字节需自行组包；数学极端参数/NaN payload 非全面 bit-exact；>8 参数函数调用仍不支持。 |
| **差分未覆盖项** | `--backend=native` test 模式（由 `tests/run_tests.py` 的 3 个 native_test 项覆盖）、TCP（run 无 TCP 用例）、FFI 专用探针（由 `run/ffi_demo` 与 `tests/tools/ffi_prod_test.cpp` 覆盖；脚本支持探针 `.flags` 但按任务约定未加）、`examples/`、benchmarks、性能与内存。另：`probe/runtime_io_edges` 依赖脚本在 `.hydrogen/native_diff/work/noexec_fixture` 准备的无 shebang 0755 文本（供 exec ENOEXEC 回退）。 |

### 6.5 后续验证命令

```bash
# 全量审计（仅 unsupported 时退出 0；存在 mismatch/ref-fail 时退出 1）
python3 tests/native_diff.py
# 刷新本报告
python3 tests/native_diff.py --write-report
# 单用例/单类复现
python3 tests/native_diff.py --only probe/eval_order_calls -v
python3 tests/native_diff.py --only probe --json -
python3 tests/native_diff.py --list
```

## 7. `ref-fail` 详情

本次运行没有 `ref-fail`；所有参考后端均成功构建并满足各自 `.out`/`.exit`/`.err` 期望。

---

*生成器：`tests/native_diff.py`；快照：2026-12-19 09:53:11 +0800；编译器：Hydrogen (H) 0.4.0（sha256 `90bfcc5c1a05fdf9…`）；用例：96。*
