# Agent 评测（AGENT_EVAL）

本文档说明 Hydrogen（H）1.5 第一阶段引入的**离线、可复现 Agent 评测集与运行器**：
用一组小型、确定性的 H 任务，衡量“编码 Agent 仅凭仓库文档（`AGENTS.md` + `docs/llm/cheatsheet.md`）与任务说明 `task.md`，能否稳定完成 H 任务”。

- 位置：`tests/agent_eval/`（运行器 + 25 个任务）、本文档。
- 依赖：`build/hydrogen`（1.2.0）与 Python 3 标准库；**不联网、不需要显示器、不需要 gcc、不调用任何 LLM**。
- 参考解基线：25/25 通过（2026-12-26 实测，见 §5）。
- ⚠️ **本文档不包含任何 LLM/Agent 的实测成绩，也不得编造**。目前尚未执行真实 Agent 评测；§7 提供了空白记录模板，只有真实跑过并留存 `--json` 结果与快照后才能填写。

---

## 1. 目的与原则

评测要回答的问题：

1. 只给 Agent 仓库文档（`AGENTS.md` + `docs/llm/cheatsheet.md`）和任务说明时，它能否写出**能编译、行为正确**的 H 程序？
2. 首轮提交的编译通过率如何？需要几轮迭代才能最终通过？
3. 每个任务的 token 与工具调用开销是多少？
4. 文档缺口在哪里（哪些任务普遍失败或首轮编译失败）？

设计原则：

- **确定性**：所有任务不依赖时间、随机数、网络、线程调度顺序、显示器或绝对路径；stdout 逐字节比对。
- **快速**：每个任务本地运行远小于 1 秒（参考解全部 25 个任务合计约 0.5–0.8 秒，含编译检查，随机器负载波动）；单任务超时 10 秒，`stress-loop` 15 秒。
- **隔离**：每个任务在 `tempfile.mkdtemp()` 创建的临时工作目录中运行，复制 `setup/` 与 `copy_from_repo` 文件；不写仓库、不污染工作树。
- **统一格式**：所有任务都用 `expected.out` 逐字节比对 stdout；退出码、stderr 子串、参数、stdin、环境变量、超时、外部依赖（`requires`）由 `task.json` 声明；不用 `check.py`。
- **可离线复现**：只依赖 `build/hydrogen` 与标准库；`--json` 记录编译器版本、仓库 commit、命令与耗时。
- **不虚构数据**：参考解基线可以实测（§5），LLM/Agent 成绩只能来自真实运行并附快照与 JSON（§7）。

---

## 2. 组成与目录

```text
tests/agent_eval/
├── run_agent_eval.py            # 运行器（仅标准库）
├── tasks/
│   ├── <task-id>/
│   │   ├── task.md              # 给 Agent 的中文任务说明（目标、约束、输出格式、自测方式；不含答案）
│   │   ├── task.json            # 元数据（见 §4.3）
│   │   ├── expected.out         # 参考解 stdout 的逐字节 golden
│   │   ├── solution/main.hydro  # 参考解
│   │   └── setup/               # 可选：复制到工作目录根的文件（如 data/words.txt、tests/verify.hydro、hydrogen.toml）
│   └── ...                      # 共 25 个任务
└── (运行器不会在仓库内生成其他文件)
```

`docs/AGENT_EVAL.md`（本文档）是唯一新增的文档文件；任务清单与基线以本文件为准。

特殊任务不使用独立的校验脚本：项目模式、测试块模式、无头 gfx、FFI 等均在 `task.json` 里通过 `command`、`flags`、`requires`、`copy_from_repo`、`compile_check` 等字段扩展（见 §4.3）。

---

## 3. 任务清单（25 个）

模式：`run` = `hydrogen run`；`test` = `hydrogen test`；`check` = `hydrogen check`。全部任务 stdout 逐字节比对 `expected.out`，退出码等于 `expect_exit`，`expect_stderr` 非空时检查 stderr 子串。

| # | id | 标题 | 考察点 | 模式 / 备注 |
|---|----|------|--------|-------------|
| 1 | `print-format` | 打印与格式化基础 | `print`/`println`/`format`、`{}` 占位、`{{`/`}}` 转义、`print` 不换行、`println()` 空行、`str`/`int`/`float` 转换 | run |
| 2 | `literals-operators` | 字面量、运算符与优先级 | Int 字面量 `0x`/`0b`/`0o`/下划线、Float 科学计数法、字符串转义与 UTF-8 字符、算术/整除取模、位运算/移位、比较/逻辑非、`&&`/`||` 短路求值、Float 默认打印 | run |
| 3 | `control-flow` | if/while/for/loop 控制流 | `if` 表达式、`while`、`for i in a..b`/`a..=b`、`loop`+`break`、`continue`、嵌套循环、Collatz、数位和 | run |
| 4 | `recursion-functions` | 函数、递归与相互递归 | 递归基例/递归步、多参数、提前 `return`、相互递归（`is_even`/`is_odd`）、Hanoi 计数 | run |
| 5 | `arrays-strings` | 数组操作与字符串字节语义 | `Array` `sort`/`slice`/`insert`/`remove`/`reverse`/`map`/`filter`/`reduce`/`any`/`all`/`find`；`String` 方法；`len`/`slice`/索引/`chars()` 的 UTF-8 **字节**语义 | run |
| 6 | `struct-enum-match` | 结构体、枚举与模式匹配 | 方法与静态方法、带负载枚举、guard、or-pattern、Int 范围模式、结构体模式、`if let`、`while let` | run |
| 7 | `option-result-try` | Option/Result 与 `?` 错误传播 | `?` 在 `Result`/`Option` 函数中传播、错误类型一致、`map`/`map_err`/`and_then`/`unwrap`/`unwrap_err`/`unwrap_or`/`is_ok`/`is_err`/`if let` | run |
| 8 | `panic-errors` | 错误处理：panic 与失败退出码 | `panic(msg)` 的 stderr `panic: ...`、退出码 101、panic 前 stdout 保留、`Option` + `match` 错误路径 | run；`expect_exit=101`，`expect_stderr` 子串 |
| 9 | `generics-traits` | 泛型、Trait 与默认方法 | trait 必需/默认/覆盖方法、泛型 struct `Box<T>`/`Pair<A,B>`、带约束泛型 impl、带约束泛型函数、`Int`/`String`/`Item` 实现 | run |
| 10 | `closures-higher-order` | 闭包与高阶函数 | 返回闭包、函数值作参数/返回值、按值捕获、循环每轮捕获、柯里化、`map`/`filter`/`reduce`/`any`/`all`/`find`、命名函数作函数值 | run |
| 11 | `iterator-pipeline` | 迭代器协议：惰性适配与消费 | 数组/字符串/范围/Map 的 `.iter()`、`map`/`filter`/`skip`/`take`/`rev`/`chain`/`zip`/`enumerate`、`next`/`collect`/`fold`/`reduce`/`count`/`any`/`all`/`find`/`last`/`nth`、`keys_iter`/`iter` | run |
| 12 | `map-set` | Map 与 Set | Map 词频（`get`/索引/`insert`/`remove`/`keys` 排序）、嵌套 Map、Set 字面量/`insert`/`remove` 返回 `Bool`/`values`/`contains`/相等、Map 顺序未指定需排序 | run |
| 13 | `json-transform` | JSON 解析、遍历与序列化 | `json_parse`、`get`/`at`/`as_*`/`is_*`/`len`、`json_object`/`json_array`/`json_int`/`json_float`/`json_string`/`json_bool`/`json_null`、`json_stringify`（键字典序）、`to_pretty`、`\uXXXX` 转义解析 | run |
| 14 | `regex-logscan` | stdlib/regex：日志扫描与替换 | `Regex::new`（`Result`）、`is_match`/`find_all`/`replace_all`（`$1`/`$2`）、`group_count`、`Match` 字节偏移 + `slice`、`.`/`^`/`$`/字符类/`\w`/`\d`/`\s`、字节而非 Unicode 语义、非法模式 `Err` | run；`copy_from_repo: ["stdlib/regex.hydro"]` |
| 15 | `datetime-calendar` | stdlib/datetime：ISO-8601 与日历计算 | `parse_iso8601`/`format_iso8601`（仅 UTC `Z`，毫秒 0 省略小数）、`DateTime` 字段/`weekday`、`from_unix_ms`/`to_unix_ms`/`to_unix_s`、`days_from_civil`/`civil_from_days`/`weekday_from_days`、`is_leap_year`/`days_in_month`、非法输入 `Err` | run；`copy_from_repo: ["stdlib/datetime.hydro"]` |
| 16 | `file-io` | 文件读写与错误处理 | `read_file`/`write_file` 的 `Result`、`data/words.txt` 统计（非空行/非空单词/字节数）、写 `summary.txt` 并回读、缺失文件错误路径、UTF-8 字节计数 | run；`setup/data/words.txt` |
| 17 | `args-env-stdin` | 命令行参数、环境变量与标准输入 | `args()`（含程序路径）、`env()`、`read_line()` 到 EOF、`parse_int`/`unwrap_or`、`while let`、`slice`/`join` | run；`args=["alpha","3","5"]`，`stdin="10\n20\n30\n"`，`env={"AGENT_EVAL_MODE":"release"}` |
| 18 | `unsafe-pointers` | unsafe、裸指针与 raw_alloc | `unsafe` 块/函数、`addr_of`/`addr_of_mut`、`*p` 读写、`*mut`/`*const` 转换、指针比较/`is_null`、`byte_add`、`raw_alloc` 零初始化/16 字节对齐/`raw_free`、`*mut Bool` 1 字节视图、`raw_alloc(0)` 返回空指针 | run |
| 19 | `project-mode` | 项目模式：hydrogen.toml、src/ 导入与入口 | 无文件参数 `hydrogen run` 读取最近 `hydrogen.toml`、`entry = "main.hydro"`、`src/` 导入搜索路径、多文件扁平命名空间、`impl`/静态方法/字符串格式化 | run；`command: ["run"]`，`setup/hydrogen.toml` + `setup/src/*.hydro` |
| 20 | `gfx-headless` | 无头 gfx：渲染命令、哈希、检查点与捕获行 | `stdlib/gfx/gfx.hydro`：`gfx_image_new`/`gfx_image_with_pixel`、`GfxCmd` 构建器（clear/fill_rect/draw_rect/blit/text）、`gfx_render`/`gfx_render_hash`/`Canvas.hash`、`gfx_hex64`、`gfx_parse_checkpoints`/`gfx_in_checkpoints`、`gfx_capture_frame`/`gfx_capture_line` | run；`copy_from_repo: ["stdlib/gfx"]` |
| 21 | `stress-loop` | 长循环与字符串拼接压力（200k 次） | 200,000 次循环内多次 `str(...)` + `+` 拼接、`s.len()`、取模校验和与总长度累加、不保留循环内字符串（bump allocator 不回收）、超时 15s | run；`timeout=15` |
| 22 | `test-blocks` | 测试块：让提供的测试通过 | `test "name" { assert(...) }`、`assert`、test 模式输出格式（`== tests/verify.hydro ==`/`N passed, 0 failed`/`all test files passed`）、按导入的 `tests/verify.hydro` 实现 6 个函数 | test；`command: ["test", "tests"]`，`setup/tests/verify.hydro`，`compile_check: "tests/verify.hydro"` |
| 23 | `check-contract` | 类型契约：泛型栈、枚举状态机与 trait（仅前端检查） | `hydrogen check` 只做前端校验：泛型 `Stack<T>` 方法与 `new()` 推断、`impl<T>`、`impl Describe for Stack<Int>` 具体实例、枚举穷尽 `match`、`?` 错误类型、`if let`、默认方法、链式调用 | check；只比对 `ok: main.hydro` |
| 24 | `ffi-libc` | FFI：调用 libc/libm 的 `extern "C"` 函数 | `extern "C" fn strlen/cos/atoi`、`--include` 头文件必需、`String`→C 字符串（UTF-8 字节数）、`Float`↔`double`、C `int` 符号扩展、动态链接 ELF | run；`flags: ["--include","string.h","--include","math.h","--include","stdlib.h"]`；`requires: ["c_headers"]` |
| 25 | `threads-channel` | 线程与 Channel：spawn/join 与阻塞收发 | `channel<T>(capacity)` 有界背压、`channel<T>()` 无界、`spawn` 闭包按值捕获句柄、`send`/`recv` 阻塞、`join`、`Channel.len`、确定性输出 | run |

### 3.1 覆盖矩阵（对照第一阶段要求）

| 要求领域 | 任务 |
|---|---|
| print/format | `print-format` |
| 字面量与运算符 | `literals-operators` |
| if/while/for/loop | `control-flow` |
| 函数与递归 | `recursion-functions` |
| 数组/字符串（含字节语义） | `arrays-strings` |
| struct/enum/match/模式 | `struct-enum-match` |
| Option/Result/`?` | `option-result-try` |
| 错误处理与 panic（非零退出+stderr） | `panic-errors` |
| 泛型/trait/闭包/迭代器 | `generics-traits`、`closures-higher-order`、`iterator-pipeline` |
| Map/Set | `map-set` |
| JSON 解析/序列化 | `json-transform` |
| regex/datetime 等 stdlib | `regex-logscan`、`datetime-calendar` |
| 文件 IO | `file-io` |
| 命令行参数/环境变量/stdin | `args-env-stdin` |
| unsafe/裸指针/raw_alloc | `unsafe-pointers` |
| 项目模式 hydrogen.toml + import | `project-mode` |
| 无头 gfx 或长循环内存压力 | `gfx-headless`、`stress-loop`（两者都有） |
| 测试块 / check 模式 / FFI / 线程 | `test-blocks`、`check-contract`、`ffi-libc`、`threads-channel` |

---

## 4. 运行器用法

`tests/agent_eval/run_agent_eval.py` 仅使用 Python 3 标准库。

### 4.1 命令

```bash
# 列出任务（含 mode / requires / args / flags）
python3 tests/agent_eval/run_agent_eval.py --list

# 机器可读的任务清单
python3 tests/agent_eval/run_agent_eval.py --list --json

# 校验全部参考解（本仓库的离线基线）
python3 tests/agent_eval/run_agent_eval.py --reference

# 只校验某几个任务
python3 tests/agent_eval/run_agent_eval.py --reference --task print-format,panic-errors

# 评测候选解答（目录布局见 §4.2）
python3 tests/agent_eval/run_agent_eval.py --solution-dir DIR
python3 tests/agent_eval/run_agent_eval.py --solution-dir DIR --task panic-errors --json > result.json

# 指定编译器 / 超时覆盖 / 保留临时工作目录（调试）
python3 tests/agent_eval/run_agent_eval.py --reference --compiler /tmp/hydrogen-eval
python3 tests/agent_eval/run_agent_eval.py --reference --task stress-loop --timeout 30
python3 tests/agent_eval/run_agent_eval.py --task print-format --solution-dir DIR --keep-work
```

### 4.2 参数与候选解答查找

| 参数 | 说明 |
|---|---|
| `--compiler PATH` | 编译器二进制。优先级：`--compiler` > 环境变量 `HYDROGEN_BIN` > `<repo>/build/hydrogen`。必须是可执行文件。 |
| `--reference` | 用每个任务自己的 `solution/main.hydro` 作为候选校验。 |
| `--solution-dir DIR` | 评测 Agent 作答。按任务查找候选（第一个存在的文件生效）：`DIR/<task_id>/main.hydro` → `DIR/<task_id>.hydro` → 仅当只选中一个任务时 `DIR/main.hydro`。候选会被复制到临时工作区的入口路径（本评测集全部为 `main.hydro`）。 |
| `--task ID` | 只运行指定任务；可重复或逗号分隔（`--task a,b`）。与 `--list` 同用时无意义。 |
| `--list` | 列出任务并退出；可与 `--json` 组合输出 JSON 数组。 |
| `--json` | 结果以单个 JSON 文档输出到 stdout（不打印人类可读报告）。适合存档与统计。 |
| `--timeout N` | 覆盖所有选中任务的单任务超时（秒，必须 > 0）。默认使用各任务 `task.json` 的 `timeout`。编译检查（`compile_ok`）使用独立上限（10–30 秒）。 |
| `--keep-work` | 保留临时工作目录，在结果与失败信息中给出路径（默认删除）。 |
| `--update-expected` | **仅任务作者使用**：与 `--reference` 同用，在退出码和 stderr 检查已通过时把参考解 stdout 写入 `expected.out`。生成后必须人工对照 `task.md` 逐行审查，再不带该参数重跑 `--reference`。禁止在评测/CI 门禁中使用。 |

`--reference` 与 `--solution-dir` 必须二选一；非 `--list` 时缺少二者、未知任务 id、编译器不存在/不可执行、`--solution-dir` 不是目录、`--timeout <= 0`、`--update-expected` 未配 `--reference` 等，均以退出码 **2** 报错。

退出码：

- `0`：选中的任务全部通过（允许 `requires` 不满足的 `skip`，但至少有一个任务实际通过且 0 失败）。
- `1`：至少一个任务 `fail`；或选中的任务全部被跳过（没有任何任务被验证）。
- `2`：用法/配置错误（参数、`task.json` 非法、编译器缺失等）。

### 4.3 `task.json` 字段

基础字段（交付要求）：

```json
{
  "id": "print-format",
  "title": "打印与格式化基础",
  "mode": "run",
  "args": [],
  "stdin": null,
  "expect_exit": 0,
  "expect_stderr": null,
  "timeout": 10
}
```

| 字段 | 默认 | 说明 |
|---|---|---|
| `id` | 必填 | 必须等于任务目录名。 |
| `title` | 必填 | 中文标题（`--list` 与报告中显示）。 |
| `mode` | 必填 | `"run"`（`hydrogen run`）、`"test"`（`hydrogen test`）或 `"check"`（`hydrogen check`）。 |
| `timeout` | `10` | 单任务超时秒数（正数）。参考解全部任务远低于 1 秒。 |
| `args` | `[]` | 程序参数。非空时放在 `--` 之后（除非 `command` 使用了 `{args}` 占位符）。`mode=run` 任务使用。 |
| `stdin` | `null` | 直接作为 stdin 的字符串（UTF-8），`null` 表示空输入（`/dev/null`）。 |
| `stdin_file` | `null` | 相对任务目录的输入文件，字节原样送入 stdin；优先于 `stdin`。 |
| `env` | `{}` | 追加给子进程的环境变量（与当前环境合并）。 |
| `expect_exit` | `0` | 期望退出码（panic 任务为 101）。 |
| `expect_stderr` | `null` | `null` 不检查；字符串则要求 stderr 包含该子串；数组则要求全部子串都出现。**不要求 stderr 为空**（编译信息可能出现在 stderr）。 |
| `expected.out` | 必填 | 同目录下的 golden 文件，与进程 stdout 逐字节比较。正常 `--reference` / `--solution-dir` 评测必定严格比较；仅作者流程 `--update-expected` 在退出码与 stderr 已通过时会改写该文件而不是报告 stdout 失败。 |

扩展字段（特殊任务使用，全部可选）：

| 字段 | 默认 | 说明 |
|---|---|---|
| `flags` | `[]` | 追加在编译器参数末尾（`--` 之前）的额外参数，如 `["--include","string.h"]`。`compile_check` 也会带同样的 flags。 |
| `command` | `null` | 覆盖默认的编译器参数列表。默认：`run` → `["run","{file}"]`；`test` → `["test","{file}"]`；`check` → `["check","{file}"]`。占位符：`{file}` = 工作区入口路径（`solution_path`）；`{args}` = 展开为程序参数（列表中的每个参数）。示例：项目模式 `["run"]`（不带文件，读取 `hydrogen.toml`）；测试块 `["test","tests"]`。 |
| `solution_path` | `"main.hydro"` | 候选被放置到工作区的路径（相对路径，不能越出工作区）。用于项目模式等入口不在根目录的情况；本评测集全部使用 `main.hydro`。 |
| `copy_from_repo` | `[]` | 从**仓库根**复制的相对路径（文件或目录），在工作区中保持相同相对路径。例如 `["stdlib/regex.hydro"]`、`["stdlib/gfx"]`。路径必须存在且不能越出仓库。 |
| `compile_check` | `null` | 传给 `hydrogen check` 的工作区相对路径，用于填充结果里的 `compile_ok`。默认用入口文件本身；`test-blocks` 用 `"tests/verify.hydro"` 以便同时检查候选模块被测试导入时的类型正确性。`check` 模式忽略该字段（任务自身的 check 运行就是编译结果）。 |
| `requires` | `[]` | 环境要求。不满足时任务状态为 `skip`（不算失败）。已知值：`"gcc"`（PATH 中有 gcc）、`"c_headers"`（`/usr/include/string.h`、`/usr/include/math.h`、`/usr/include/stdlib.h` 存在）。未知值视为配置错误（退出码 2）。 |

调用构造规则：

```text
argv = [compiler] + expand(command) + flags
若 args 非空且 command 中未出现 {args}：argv += ["--"] + args
```

`{file}` 只替换完整 token（`"{file}"`）；`{args}` 作为完整 token 时展开为多个参数。

### 4.4 工作区与执行流程

1. 新建临时目录 `hydrogen-agent-eval-<task_id>-XXXXXX`。
2. 若存在 `tasks/<id>/setup/`，把其**内容**复制到工作区根（保留子目录）。
3. 把 `copy_from_repo` 列出的仓库文件/目录复制到工作区相同相对路径。
4. 把候选 `main.hydro` 复制到 `<workdir>/<solution_path>`（会覆盖 setup 中同路径文件；本评测集没有这种冲突）。
5. 以工作区为 cwd 运行主命令；stdin 按 `stdin`/`stdin_file` 提供，否则 `/dev/null`；子进程使用独立进程组，超时则 `SIGKILL` 整个进程组。
6. 非 `check` 任务再运行 `hydrogen check <compile_check 或入口>`（带同样的 `flags`）记录 `compile_ok`（用于首轮编译通过率统计；即使主命令超时也会尝试编译检查）。
7. 比较退出码、stdout（逐字节）、stderr 子串；清理临时目录（除非 `--keep-work`）。

不会写入仓库；`hydrogen run/test` 可能在工作区内生成 `.hydrogen/` 缓存或程序写出的文件（如 `file-io` 的 `summary.txt`），会随临时目录一起清理。项目模式生成 `hydrogen.lock`/`.hydrogen` 也只落在临时目录。

### 4.5 `--json` 结构

```json
{
  "tool": "run_agent_eval.py",
  "schema_version": 1,
  "generated_at": "2026-12-26T04:05:00+00:00",
  "mode": "reference",
  "compiler": {"path": "/home/.../build/hydrogen", "version": "Hydrogen (H) 1.1.0"},
  "solution_dir": null,
  "task_filter": null,
  "timeout_override_s": null,
  "repo": {"root": "/home/.../hydrogen", "git_commit": "97edc6b", "dirty": true},
  "summary": {
    "total": 25, "passed": 25, "failed": 0, "skipped": 0,
    "compile_checked": 25, "compile_passed": 25, "duration_s": 0.796
  },
  "tasks": [
    {
      "id": "print-format", "title": "打印与格式化基础", "mode": "run",
      "status": "pass", "reason": "", "duration_s": 0.016,
      "source": "/home/.../tasks/print-format/solution/main.hydro",
      "workdir": null,
      "command": ["/home/.../build/hydrogen", "run", "main.hydro"],
      "expected_exit": 0, "exit_code": 0, "timed_out": false,
      "exit_ok": true, "stdout_ok": true, "stderr_ok": true,
      "expected_stderr": null, "expected_updated": false,
      "details": null, "timeout_s": 10,
      "compile_ok": true, "compile_exit_code": 0,
      "compile_command": ["/home/.../build/hydrogen", "check", "main.hydro"]
    }
  ]
}
```

字段说明：

- `status`：`pass` / `fail` / `skip`。
- `summary.total = passed + failed + skipped`；`compile_passed / compile_checked` 来自 `hydrogen check`（`check` 模式直接取任务自身 check 结果；`skip` 与缺失候选不计入 `compile_checked`）。
- `mode`：`reference` 或 `solution`；`solution_dir`、`task_filter` 为调用参数记录。
- `tasks[].source`：实际使用的候选文件路径；缺失候选时 `status=fail`、`reason` 说明。
- `tasks[].details`：失败时给出 `stdout_diff`（首个不同字节/行及期望/实际行）、`stdout_excerpt`/`stderr_excerpt`（截断）。成功时为 `null`。
- `tasks[].expected_updated`：仅 `--update-expected` 且确实改写了 `expected.out` 时为 `true`；正常评测/门禁中必须全部为 `false`。
- `repo.dirty` 仅表示工作树是否有未提交/未跟踪改动（本仓库并行开发时通常为 `true`，不代表失败）；`generated_at`/`duration_s` 每次不同，其余字段可用于复现与比较。

---

## 5. 参考解基线（实测）

**实测日期**：2026-12-26（CST）
**环境**：aarch64 Linux 主机；编译器 `build/hydrogen`，`Hydrogen (H) 1.1.0`；仓库 HEAD `97edc6b`（工作树含并行开发改动，`dirty: true`）。
**命令**：

```bash
python3 tests/agent_eval/run_agent_eval.py --reference
```

**结果**（关键输出；每次耗时略有波动，约 0.5–0.8 秒）：

```text
Hydrogen Agent Eval — reference solutions (25 tasks)
compiler: /home/xiaxia212/hydrogen/build/hydrogen [Hydrogen (H) 1.1.0]

[PASS] args-env-stdin (run, 0.02s)
...（25 个任务全部 PASS）...
[PASS] print-format (run, 0.01s)
[PASS] project-mode (run, 0.01s)
...
[PASS] unsafe-pointers (run, 0.01s)

SUMMARY: 25 passed, 0 failed, 0 skipped, 25 total (0.69s; compile check: 25/25 passed)
reference baseline: all runnable tasks passed
```

- 退出码：`0`。
- 结果：**25/25 通过；0 failed；0 skipped；compile check 25/25**。
- 同时用 `--json` 验证过一次，`summary` 为 `{"total":25,"passed":25,"failed":0,"skipped":0,"compile_checked":25,"compile_passed":25,...}`；每个任务的 `expected.out` 与参考解 stdout 逐字节一致。
- `ffi-libc` 在本机（存在 `/usr/include/{string.h,math.h,stdlib.h}`）实际运行并通过；缺少这些头文件的机器上该任务会被跳过（`skipped`），其余 24 项仍应通过。
- 这是**参考解基线**，只证明任务、golden 与运行器自洽；它**不是** LLM/Agent 的成绩，不能当作 Agent 通过率引用。

复现方式：

```bash
cp build/hydrogen /tmp/hydrogen-eval   # 可选：冻结一份编译器副本
python3 tests/agent_eval/run_agent_eval.py --compiler /tmp/hydrogen-eval --reference
```

---

## 6. 如何用 Agent 评测（建议协议）

### 6.1 给 Agent 的上下文

一次标准运行（**模式 A：文档窗口**）给 Agent 的输入仅包括：

1. 仓库文档：`AGENTS.md` + `docs/llm/cheatsheet.md`（可选加 `docs/llm/errors.md`，是否提供必须在整次 run 中固定并记录）。
2. 当前任务的 `task.md` 原文。
3. 当前任务 `setup/` 中的文件（复制到 Agent 工作区，例如 `data/words.txt`、`tests/verify.hydro`、`hydrogen.toml` + `src/`、`stdlib/` 依赖）。
4. （`copy_from_repo` 的依赖由评测器在验证时放入；如果任务要求 Agent 能读 `stdlib/regex.hydro` 等源码，也应把对应文件放入 Agent 工作区，并在协议中说明——推荐放入，因为它们在仓库里本来就是公开文档/库。）

**不得**给 Agent 看：

- 任何 `tasks/*/expected.out`、`tasks/*/solution/`、`tasks/<id>/task.json`（含 `args`/`env` 等运行参数时也隐藏，只在 `task.md` 中写明程序可见的输入）；
- 其它任务的目录、本文件、评测运行器源码、以及已有的 Agent 评测记录。

可选变体（必须在记录中注明）：

- **模式 B：开放仓库**：允许 Agent 阅读除 `tests/agent_eval/tasks/*/solution/`、`tests/agent_eval/tasks/*/expected.out`、`tests/agent_eval/results/` 之外的整个仓库（包括 `tests/run/` 示例）。用于观察“全仓库上下文”下的表现。
- **反馈模式**：推荐默认只反馈编译错误 + 退出码 + 实际 stdout/stderr + PASS/FAIL，不向 Agent 展示期望行（`details.stdout_diff` 中的 expected 文本应裁剪）；也可选择“完整 runner 输出”作为变体。整次 run 中保持一致并记录。

### 6.2 工作区与迭代步骤

对每个任务 `id`：

1. 建立独立 Agent 工作区 `work/<id>/`：放入 `task.md` 与 `setup/` 内容（以及需要让 Agent 读到的 `stdlib` 依赖/文档）；不含 `solution/`、`expected.out`、`task.json`。
2. 向 Agent 提供系统/用户提示（示例）：
   - 你是 H 语言编码 Agent；可参考给定文档（`AGENTS.md`、`docs/llm/cheatsheet.md`）与任务说明；
   - 只允许修改/创建 `main.hydro`；完成后停止；
   - 每轮把 `main.hydro` 保存到 `results/<run>/snapshots/<id>/attempt-<n>/main.hydro`。
3. **第 1 轮**：Agent 写出首版 `main.hydro` 后立即快照；评测器运行：

   ```bash
   python3 tests/agent_eval/run_agent_eval.py \
       --task <id> \
       --solution-dir results/<run>/snapshots/<id>/attempt-1 \
       --json > results/<run>/attempts/<id>/attempt-1.json
   ```

   （单任务目录里放 `main.hydro` 即可，命中 `DIR/main.hydro` 规则；`task.json` 中的 `setup`/`copy_from_repo` 由运行器从任务目录重建。）
   记录该 JSON 的 `compile_ok`（首轮编译结果）、`status`、`reason`。**首轮编译通过**以 `compile_ok == true` 为准（对 `check` 任务即自身 check 退出码 0）。
4. **迭代**：若未通过且未达预算（建议最多 6 次提交或固定 token/工具调用预算），把**反馈**（编译错误；程序实际 stdout/stderr；PASS/FAIL；推荐不暴露 expected 行）发给 Agent，让它修改工作区 `main.hydro`；快照为 `attempt-2`、…，重复第 3 步。每轮记录：提交序号、`status`、`compile_ok`、`reason`、Agent 本轮 token 与工具调用数（来自 harness 日志）、耗时。
5. **终止**：一旦某轮 `status == "pass"` 记为该任务通过，迭代次数 = 提交轮数（含首轮）；否则达到预算记为未通过，迭代次数 = 实际提交轮数。
6. **汇总**：把最终快照整理为 `results/<run>/final/<id>/main.hydro`（每个任务取最后一次提交；通过的任务即首次通过的那次），运行整批评测并保存 JSON：

   ```bash
   python3 tests/agent_eval/run_agent_eval.py \
       --solution-dir results/<run>/final \
       --json > results/<run>/final.json
   ```

   同时保存每次尝试的 JSON；最终通过率以 `final.json` 的 `summary` 为准。

### 6.3 指标定义

| 指标 | 定义 | 来源 |
|---|---|---|
| 参与任务数 | 选中且未被 `skip` 的任务数 = `total - skipped` | `final.json.summary` |
| 首轮编译通过率 | 第 1 次提交 `compile_ok == true` 的参与任务数 / 参与任务数 | `attempt-1.json` 的 `tasks[].compile_ok`（或 `summary.compile_passed / compile_checked`） |
| 最终通过率 | `summary.passed / (summary.total - summary.skipped)` | `final.json.summary` |
| 首轮通过率（可选） | 第 1 次提交即 `status == pass` 的参与任务数 / 参与任务数 | `attempt-1.json` |
| 迭代次数 | 每个任务从首轮到首次 PASS 的提交轮数（含首轮）；未通过则记预算轮数；报告均值与分布 | 每轮 attempt JSON |
| token 用量 | Agent harness 统计的输入+输出 token；报告总 token、每任务平均 token（跨任务求和/参与任务数） | Agent harness 日志（评测器不能从 JSON 得到） |
| 工具调用数 | Agent harness 统计的工具调用次数；报告总数与每任务平均 | Agent harness 日志 |
| 跳过任务 | `status == skip` 的任务 id 与原因（如 `c_headers` 缺失） | `final.json.tasks[]` |

可选的分领域统计：按 §3 的覆盖矩阵把任务分组（基础语法/数据结构/模式与错误/泛型与闭包/JSON 与 stdlib/系统与项目/gfx 与压力/测试与 FFI），报告各组最终通过率，用于定位文档缺口。

### 6.4 公平性与反作弊

- 不在 Agent 可见路径放 `expected.out`/`solution/`/`task.json`/其它任务的答案；评测器独立保存。
- Agent 每轮只能改 `main.hydro`（以及任务允许的工作区文件）；不允许改 `setup/` 文件（评测时运行器总会用任务原始 setup 覆盖）。测试块任务中 `tests/verify.hydro` 应在每次评测时由任务目录重建，而不是用 Agent 工作区里的副本。
- 评测过程中不要修改任务、`expected.out`、`task.md` 或运行器。发现任务缺陷时：记录问题 → 停止该次 run → 修复任务并重跑基线 → **重新开始**整次 Agent run（旧结果标记为作废，不能只替换个别任务刷分）。
- 每轮反馈给 Agent 的内容裁剪规则要在 run 开始前固定，且整次 run 一致。
- 记录模型名称/版本、Agent 框架与版本、系统提示、可用工具清单、温度/采样参数（若有）、上下文文档清单与 SHA-256、仓库 commit、编译器版本和运行超时。

---

## 7. 如何记录结果（真实数据模板）

### 7.1 推荐目录与命令

```text
tests/agent_eval/results/<YYYY-MM-DD>-<agent>-<model>/
├── metadata.json              # 模型/Agent/文档哈希/commit/参数/反馈模式
├── snapshots/<task_id>/attempt-<n>/main.hydro
├── final/<task_id>/main.hydro
├── attempts/<task_id>/attempt-<n>.json
└── final.json                 # run_agent_eval.py --solution-dir final --json
```

命令示例：

```bash
python3 tests/agent_eval/run_agent_eval.py \
    --solution-dir tests/agent_eval/results/<run>/final \
    --json > tests/agent_eval/results/<run>/final.json

# 汇总一行（JSON 的 summary）
python3 -c 'import json,sys; s=json.load(open(sys.argv[1]))["summary"]; \
n=s["total"]-s["skipped"]; print("passed=%d/%d failed=%d skipped=%d compile=%d/%d" % (s["passed"], n, s["failed"], s["skipped"], s["compile_passed"], s["compile_checked"]))' \
    tests/agent_eval/results/<run>/final.json
```

（`--json` 输出包含 §4.5 的全部字段；每次 attempt 的 JSON 同样由运行器产生，可与快照一一对应。`results/` 是否提交到仓库由团队决定；若不提交，请把 `final.json` 与关键元数据附在评测报告里。）

### 7.2 真实 Agent 评测记录（空白模板）

> **声明：截至本文档编写时（2026-12-26），尚未执行任何真实 LLM/Agent 评测。** 本小节不包含任何已填写的成绩；**禁止**用估算、演示或虚构数字填写下表。每次真实运行后按实际 `--json` 输出与 harness 日志填写，并保留快照与 JSON 作为证据。

| run id | 日期 | 模型 / Agent 版本 | 上下文（文档+哈希, 模式） | 参与/跳过 | 首轮编译通过率 | 最终通过率 | 平均迭代次数 | 总 token | 工具调用数 | 备注 |
|---|---|---|---|---|---|---|---|---|---|---|
| （待真实运行填写） | | | | | | | | | | |

分领域结果（待填）：

| 领域 | 参与任务数 | 首轮编译通过 | 最终通过 | 平均迭代 | 备注 |
|---|---|---|---|---|---|
| 基础语法与数据（print-format、literals-operators、control-flow、recursion-functions、arrays-strings） | | | | | |
| 结构体/枚举/模式/错误（struct-enum-match、option-result-try、panic-errors） | | | | | |
| 泛型/trait/闭包/迭代器（generics-traits、closures-higher-order、iterator-pipeline） | | | | | |
| 集合/JSON/stdlib（map-set、json-transform、regex-logscan、datetime-calendar） | | | | | |
| IO/参数/环境/项目/FFI/线程（file-io、args-env-stdin、project-mode、ffi-libc、threads-channel） | | | | | |
| 系统与 unsafe（unsafe-pointers） | | | | | |
| gfx 与长循环压力（gfx-headless、stress-loop） | | | | | |
| 测试块与类型契约（test-blocks、check-contract） | | | | | |

失败分析（待填，按任务列出真实失败原因与文档缺口）：

- （待填）

### 7.3 记录纪律

- 只有存在对应 `final.json` 与快照的运行才能写入上表；数字必须能从 JSON 重新计算。
- `skipped` 任务不计入通过率分母，但必须在“参与/跳过”与备注中列出 id 与原因。
- 修改了 `AGENTS.md`、`docs/llm/cheatsheet.md`、任务或编译器后必须开启新的 run id，不能把不同上下文的结果混在同一行。
- 如果只跑了部分任务（`--task` 过滤），不要与全量 run 直接比较；在备注中写明选中的任务集合。

---

## 8. 如何新增任务

1. 新建 `tests/agent_eval/tasks/<id>/`，`<id>` 用小写 kebab-case；创建 `solution/main.hydro`、`task.md`、`task.json`。
2. **写 `task.md`**（中文）：
   - 目标、约束（不得读 stdin/args/env/文件，除非任务就是考它）、把解答写到 `main.hydro`、入口/返回类型、评测命令；
   - 精确的输出规格：每个标签行用 `{}` 打印什么、空格/标点/大小写/换行、Bool/Option/Result/数组/Float 的默认格式；
   - 给出输入数据或 setup 文件内容；**不要泄露完整 `expected.out` 或解答代码**，用行为/公式/格式描述；
   - 自测方式（`hydrogen run main.hydro` 与 `--task <id> --solution-dir <dir>`）。
3. **写 `solution/main.hydro`**：完整、可读的参考解；必须是任务要求的最小实现，不依赖未声明文件。
4. **写 `task.json`**：填 `id`（=目录名）、`title`、`mode`、`timeout` 等；特殊需求用 §4.3 的扩展字段（`command`、`flags`、`args`、`stdin`/`stdin_file`、`env`、`copy_from_repo`、`compile_check`、`requires`）。
5. **生成 `expected.out`**（作者流程）：

   ```bash
   python3 tests/agent_eval/run_agent_eval.py --task <id> --reference \
       --update-expected --keep-work
   ```

   该命令只在退出码与 `expect_stderr` 已满足时写入期望 stdout。随后**人工逐行对照 `task.md` 检查生成的 `expected.out`**（包括空格、大小写、换行、Float 打印、Traceback/错误信息），确认不是“参考解的错误行为被写成了 golden”。
6. **重新校验**（不带 `--update-expected`）：

   ```bash
   python3 tests/agent_eval/run_agent_eval.py --task <id> --reference
   python3 tests/agent_eval/run_agent_eval.py --task <id> --reference   # 再跑一次，确认确定性
   ```

   必须 `PASS` 且两次 `expected.out` 不变。若涉及 `--json`，检查 `exit_ok/stdout_ok/stderr_ok/compile_ok` 全为 `true`、`expected_updated` 为 `false`。
7. **反例自测**：把 `solution/main.hydro` 改成错误输出或缺失函数，放到临时目录以 `--solution-dir` 运行，确认失败的 `reason`、`stdout_diff`、`compile_ok` 诊断符合预期，退出码为 1；缺文件时看 `candidate solution not found`。
8. **确定性/性能**：任务不得依赖网络、显示器、随机数、真实时间、线程调度顺序、cwd 绝对路径、`args()[0]`（随机临时二进制路径）；单任务参考解耗时 < 5s（建议 < 0.2s）。若使用 `copy_from_repo`，确认路径存在且不会把大目录整棵复制（`stdlib/gfx` 约 300KB 可接受）。
9. **更新文档**：把任务加进 §3 任务清单、覆盖矩阵（如有新领域）与 §3.1；若新增 `requires` 类型或 `task.json` 字段，更新 §4.3 与运行器 docstring；重跑全量 `--reference` 并把新基线写入 §5（任务数、日期、耗时）。
10. **不要**修改 `expected.out` 来让失败的 Agent 通过；如果 Agent 普遍失败是因为文档缺失，应改文档/任务说明并在评测记录中说明，不能事后放宽 golden。

### 8.1 特殊任务写法参考

- **项目模式**：`setup/hydrogen.toml`（`entry = "main.hydro"`）+ `setup/src/*.hydro`；`task.json` 设 `"command": ["run"]`（不带文件参数，强制读取 `hydrogen.toml`）；候选仍是根 `main.hydro`。
- **测试块**：`setup/tests/verify.hydro` 导入 `../main.hydro` 并包含 `test` 块；`task.json` 设 `"mode": "test"`、`"command": ["test","tests"]`、`"compile_check": "tests/verify.hydro"`。
- **check 任务**：`"mode": "check"`，不需要运行输出；`expected.out` 为 `ok: main.hydro\n`。在 `task.md` 中明确“只做前端检查，不运行”，并给出完整 API 契约。
- **FFI**：`"flags": ["--include","string.h", ...]`；若需要 C 头文件存在，加 `"requires": ["c_headers"]`；若任务需要编译 C 代码（当前没有），加 `"requires": ["gcc"]`。
- **stdlib 依赖**：用 `"copy_from_repo": ["stdlib/regex.hydro"]` 或 `["stdlib/gfx"]`，不要复制进 `setup/`，避免与仓库 stdlib 漂移。
- **参数/stdin/env**：`args` 放在 `task.json`（评测器注入），`task.md` 要告诉 Agent 程序会收到的参数/输入；不要依赖 `args()[0]` 的路径值。
- **panic/错误退出**：`expect_exit: 101` + `expect_stderr` 子串；`expected.out` 仍必须是 panic 前 stdout 的精确内容（可能为空）。

---

## 9. 接入未来发布门禁

### 9.1 现在就可以接入的离线门禁（参考解基线）

运行器完全离线且快速（< 1s），可以直接作为发布前检查的一步：

```bash
python3 tests/agent_eval/run_agent_eval.py --reference --json > agent_eval_report.json
```

门禁判定建议（由后续修改 `tests/release_check.py` 或 CI 的负责人接入；本阶段未改动那些文件）：

1. 退出码为 `0`。
2. `summary.failed == 0`，`summary.total >= 25`，`summary.passed == summary.total - summary.skipped`。
3. `summary.compile_checked == summary.total - summary.skipped` 且 `summary.compile_passed == summary.compile_checked`（所有参与任务的 `compile_ok` 为 true）。
4. `skipped` 仅允许来自 `requires` 未满足的已知任务（当前仅 `ffi-libc` 在缺少 C 头文件的平台上）；任何其它 skip 都视为失败。若 `passed == 0`（全部 skip），运行器已返回 1。
5. 所有任务的 `expected_updated == false`（禁止在门禁/CI 中使用 `--update-expected`）。
6. 建议保存 JSON 报告为构建产物；同类平台（同架构/同 OS）对比 `summary.total/passed` 与任务集合，任务数减少或基线下降应失败。
7. 稳定性抽查：连续运行两次 `--reference`，两次均应 0 失败且 stdout 相同（运行器不改写任何 golden；`expected_updated` 均为 false）。

注意：

- 本基线在本机（aarch64 Linux 主机、默认目标）实测通过；`map-set`、`unsafe-pointers`、`gfx-headless`、`ffi-libc`、`threads-channel` 等任务依赖当前默认后端对 `Set<T>`/unsafe/gfx/FFI/线程的支持。若在 x86-64 主机上用该目标的编译器二进制运行，请先确认对应特性支持状态（README §2/§4.20 与 docs/X64_BACKEND.md 在不同阶段的描述可能不同）；在其它平台跑基线时，把不满足 `requires` 或后端暂不支持的任务按平台跳过并记录，不要放宽判定。
- 修改 `stdlib/regex.hydro`、`stdlib/datetime.hydro`、`stdlib/gfx/**`、编译器或任务工作区行为可能改变任务输出；门禁会通过参考解失败提示更新 golden，更新后必须按 §8 人工审查并更新 §5 基线。

### 9.2 未来的 Agent 评测门禁（有真实数据之后）

- 本阶段只建立离线参考解门禁；**不**在发布流程里调用 LLM，也不以任何虚构/估算的 Agent 通过率作为门禁条件。
- 待收集到真实基线（按 §6 协议、固定上下文文档与模型/参数）后，可在独立任务（非每次提交阻塞）中用 §6.3 指标与历史真实结果比较，例如：最终通过率不得低于已记录基线、首轮编译通过率不得回退、平均迭代次数不得上升。
- 触发条件：受版本控制的 `AGENTS.md`、`docs/llm/**`、`README.md` 语言章节、编译器行为或 `stdlib/**` 发生变化时重跑 Agent 评测；每次结果必须带 `final.json`、快照、文档哈希与模型版本存档（§7）。
- 在真实数据落库前，任何文档/报告中不得给出 Agent 通过率、token、迭代次数等数字；可引用的只有 §5 的参考解基线。

---

## 10. 构建评测时发现的文档/实现坑

以下是在编写参考解与任务时实际观察到的点，供文档维护者参考（不修改本阶段范围外的文件）：

1. **字符串 Unicode 转义写法不一致**：`README.md` §4.1 写 `\uXXXX`（含代理对），但词法器（`src/lexer.cpp`）要求 `\u{...}`（1–6 位十六进制），写 `"\u00e9"` 会报 `expected '{' after \u`；`docs/SPEC.md` §1 写的是 `\xHH \u{...}`。`\xNN` 与 `\'` 在词法器中支持但 README §4.1 未列出。Agent 若按 README 写 `\uXXXX` 会首轮编译失败。评测任务 `literals-operators` 用直接 UTF-8 字符避开该歧义，但文档应统一为 `\u{...}`。
2. **整数字面量形式只写在 SPEC/词法器**：`0x`/`0b`/`0o` 前缀、下划线分隔（Int 与 Float）、Float 指数写法在 README §4 语言速览没有说明（SPEC §1 有）。`literals-operators` 覆盖这些写法，AGENTS.md/cheatsheet 应列出。
3. **`Set<T>` 与迭代器协议不在 README §4 语言速览的 API 表里**：它们只在 README §2 的长条目/变更记录与 `docs/SPEC.md` §8/§8.1 中说明；§4.15 的方法清单只覆盖 Array/String/Map/Option/Result/Json/Channel/JoinHandle/数值/Bool。`map-set`、`iterator-pipeline` 需要 Agent 能找到这些 API（cheatsheet 建议给出 `iter()`/适配器/消费者与 `Set` 方法速查）。
4. **负整数除法/取模语义没有显式文档**：实测 `-7 / 2 == -3`、`-7 % 2 == -1`、`7 % -2 == 1`（向零截断），但 README §4.13 与 SPEC 未明确写；`literals-operators` 覆盖。
5. **`panic` 只接受 1 个参数**，不支持格式占位符：`panic("boom {}", 3)` 是编译错误；`println`/`format` 才支持 `{}`。README 表格写的是 `panic(msg)`，但 Agent 容易按 printf 习惯写错；cheatsheet 可提醒。
6. **`args()[0]` 是编译器运行缓存的生成二进制路径**（如 `/tmp/.../.hydrogen/run/...`），内容随机；打印它会破坏确定性。`args-env-stdin` 明确要求不打印它；其他任务不应依赖它。
7. **`Map.keys()`/`values()` 返回不可变数组**，要 `var ks = m.keys(); ks.sort()` 才能排序；Map 的迭代/打印顺序未指定（文档已说明）；Set 保留插入顺序（测试可见但 README §4.15 未写）。
8. **`*mut Bool` 字节视图的 `.to_int()` 返回原始字节值**（如 100），不是归一化 0/1；对 `*mut Bool` 读 100 得到打印为 `true` 的 Bool 但 `.to_int()==100`。文档未描述该细节；`unsafe-pointers` 的说明按实际语义改写，避免误导。
9. **FFI 必须至少一个 `--include` 头文件**：即使调用 `strlen`/`cos` 这类内建表里的 libc/libm 函数，`extern "C" fn strlen(...)` 不加 `--include` 会得到 `extern function 'strlen' requires at least one header`（实测 1.1.0）。`ffi-libc` 的 `flags` 自动带 `--include`，`task.md` 已写明。
10. **`hydrogen test` 输出路径**：传相对目录（`hydrogen test tests`）时输出 `== tests/verify.hydro ==`；项目模式不带参数运行 `hydrogen test` 时输出**绝对路径**且会扫描 `src/`（`no tests found`），故 `test-blocks` 用 `command: ["test","tests"]` 保证字节确定；`hydrogen check` 通过时 stdout 为 `ok: <传入路径>`。
11. **模板语法无 `{:?}`/格式说明符**：只支持 `{}` 占位与 `{{`/`}}`；`format("{:.2f}", x)` 报 `invalid format string`。Float 打印固定为默认 15 位有效数字、去尾零（`0.1+0.2` 打印 `0.3`，`1e20` 打印 `1e+20`，`1e-7` 打印 `1e-07`）。任务避免依赖 `{:?}`。
12. **`Map`/`Set` 字面量与空构造**：空 Map 需类型标注（如 `var m: Map<String, Int> = Map {}`），`Option::None` 等泛型构造器在 `let` 上也常需标注；`Stack::new()` 这类泛型静态方法需要上下文（`let s: Stack<Int> = Stack::new()`）。`check-contract` 把这些类型推断点作为考察内容。

上述坑不影响参考解基线（25/25）；若后续在真实 Agent 评测中发现某类失败集中出现，应优先补充 `AGENTS.md`/`docs/llm/cheatsheet.md` 而不是降低任务要求。

---

## 11. 局限与未完成项

- **尚无真实 LLM/Agent 评测数据**：§7.2 仅为空白模板；需要按 §6 协议实际运行并填写。本文档不包含、也不接受虚构数据。
- **输出型判定**：所有任务按 stdout/退出码/stderr 判定，理论上简单任务（如 `print-format`）的固定输出可被“硬编码”通过；多数任务需要按规格实际计算（尤其是参数/stdin/文件/项目模式/测试块任务），且任务说明不给出完整结果。`check-contract` 只验证前端类型检查，不验证运行时行为（已在任务说明中注明）；`test-blocks` 使用提供的 `tests/verify.hydro` 对候选实现做行为断言（测试文件本身由评测重建）。
- **单个候选文件**：`--solution-dir` 只收集/放置 `main.hydro`；任务的多文件内容由 `setup/` 与 `copy_from_repo` 提供，不适合作答多文件项目（多文件项目模式任务作答仍为单文件入口）。
- **平台**：参考解基线在 aarch64 Linux 主机、默认目标、`build/hydrogen` 1.1.0 上实测；未在 x86-64 主机或 Windows 目标上验证本评测集。`--target` 不由运行器转发（各任务使用编译器默认目标）；`ffi-libc` 依赖系统 C 头文件并在缺失时 skip。
- **stdlib 漂移**：`regex-logscan`、`datetime-calendar`、`gfx-headless` 通过 `copy_from_repo` 引用仓库当前 `stdlib/`；stdlib 行为变化会改变 golden，需要按 §8/§9 更新基线并审查。
- **并发/调度**：`threads-channel` 只输出确定性结果（不打印调度顺序/时间）；未评测竞态或性能。
- **性能**：`stress-loop` 只验证 200k 次循环在 15 秒超时内完成（参考解约 0.1 秒）；不是吞吐基准。
- **未修改**：`Makefile`、`tests/release_check.py`、`README.md`、`docs/SPEC.md`、`src/` 等均未改动（遵守第一阶段并行范围）；§9 的发布门禁接入留给对应负责人。`AGENTS.md`/`docs/llm/cheatsheet.md` 由并行任务编写，编写本文档时尚未出现在工作树中；本文档按约定路径引用它们。
