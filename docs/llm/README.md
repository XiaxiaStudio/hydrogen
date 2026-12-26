# Hydrogen（H）Agent 知识包

这组文件为**没有 H 经验、只能依赖仓库文档的编码 Agent** 提供最短上手路径：先能写出可编译的 H 程序，再能读懂诊断并自行修复。它不替代语言规范，而是把“必须知道、最容易踩”的部分压缩到可一次读完的体量。

## 1. 文件清单

| 文件 | 作用 | 何时读 |
|---|---|---|
| [`AGENTS.md`](../../AGENTS.md)（仓库根） | 仓库工作指南：布局、构建/测试命令、Top 15 坑、诊断流程、仓库规则、工作流模板、验证记录 | 每次开始任务前必读 |
| [`cheatsheet.md`](cheatsheet.md) | ≤10 KB 速查：程序骨架、类型/声明、控制流/模式、Option/Result/`?`、集合与迭代器方法表、模块/项目、unsafe/并发、标准库/JSON/FFI、CLI、关键限制。含 5 段可运行代码块 | 写代码时随手查 |
| [`errors.md`](errors.md) | 常见编译/运行时错误 Top 20+：真实消息、诊断码、原因、修法、最小正/误例；分类器现状与文档偏差 | `check`/`build`/`run` 失败时 |
| [`llms.txt`](../../llms.txt)（仓库根） | llmstxt.org 约定的索引：分节链接仓库核心文档 | 机器/工具发现文档入口 |
| 本文件 | 知识包说明、阅读顺序、维护与校验方法 | 首次使用或更新知识包时 |

## 2. 建议阅读顺序

1. **`AGENTS.md`**：先确认构建/测试命令、共享工作树规则、Top 15 坑与内存/GC 规则。
2. **`docs/llm/cheatsheet.md`**：把语法与方法表过一遍；写代码时按表查，不要凭“像 Rust/Python”猜测（H 没有宏、没有引用、没有隐式转换、字符串按字节）。
3. 按任务需要读 [`docs/learn/README.md`](../learn/README.md)（从零教程，含 13 个示例）或 [`README.md`](../../README.md) §4 语言速览。
4. 遇到错误读 **`docs/llm/errors.md`**，并运行 `hydrogen explain <code|topic>`；需要完整语义时查 [`docs/SPEC.md`](../SPEC.md) 对应章节。
5. 任务涉及评测/基准时可读 [`docs/AGENT_EVAL.md`](../AGENT_EVAL.md) 与 `tests/agent_eval/`；涉及游戏/图形读 [`docs/GAME_DEV.md`](../GAME_DEV.md)。

## 3. 与其他文档的关系

- **`docs/learn/`**：面向初学者/转语言者的六章教程 + `examples/learn/` 13 个金标示例；知识包与它互补（教程讲“为什么/循序渐进”，知识包讲“最短正确写法/坑”）。教程 README 末尾也记录了若干实测文档偏差。
- **`docs/DIAGNOSTICS.md`**：诊断码表、人类/JSON 格式、`explain`/`doc`/`doctor`/`tour` 的规范说明。本知识包的 `errors.md` 记录的是**实测消息与当前归类**；二者冲突时以编译器实际输出为准，并应回写 DIAGNOSTICS。
- **`docs/AGENT_EVAL.md` + `tests/agent_eval/`**：25 个离线、确定性任务与运行器，用于衡量“只给 Agent 这些文档能否完成任务”。本知识包是其默认文档输入（`AGENTS.md` + `docs/llm/cheatsheet.md`，可选加 `errors.md`）；修改知识包后应按该文档要求重跑并开启新 run id，**不得编造成绩**。
- **`README.md` / `docs/SPEC.md` / `docs/STDLIB.md` / `docs/GAME_DEV.md` / `docs/WINDOWS_HOST.md`**：权威来源（规范、标准库、图形/游戏、Windows 原生编译器宿主）。README 的语言速览有多处已知过时点（见 `AGENTS.md` §5 第 15 条与 `errors.md` §4），修复由 lead/维护者决定；知识包按实测写正确。
- **`llms.txt`**：只做索引，不重复内容；链接必须指向当前仓库真实存在的文件/目录。

## 4. 如何保持同步

**触发条件**（任一变化后更新知识包并在 `AGENTS.md` §10 追加验证记录）：

- 编译器 CLI/诊断码/消息/`help`、`explain`/`doc`/`doctor`/`tour`/`mcp`/`--message-format=json`/`new --template` 变化；
- 语言特性、内建方法、标准库模块、目标支持矩阵（ARM64/x64 Linux/Windows）、FFI/unsafe/GC 行为变化；
- `README.md`/`docs/SPEC.md`/`docs/DIAGNOSTICS.md`/`docs/AGENT_EVAL.md` 更新；
- `tests/agent_eval` 任务或参考解变化。

**更新步骤**

1. 用**仓库构建的 `build/hydrogen`**（或任务指定的集成版二进制；共享工作树中若他人正在改 `src/` 则用隔离构建，不要覆盖其 `build/`）验证；记录版本与 md5/日期。
2. 重新收集错误：对最小样例运行 `hydrogen check bad.hydro --message-format=json`，把真实的 `code`/`message`/`help`/JSON 字段写进 `errors.md`；不要凭旧版本记忆改码。**重点注意**（当前集成版）：`?` 错误类型不匹配归 H0203；解析器 `expected X, found Y` 与顶层 `let` 归 H0103；`x64 backend: ... not supported` 归 H0802；FFI 缺 header 归 H0600；闭包缺标注/`?` 用于非 Option/Result/`join()` 类型不匹配归 H0900；CLI 用法错误不带 `[H0002]`。分类器在集成版之间变过，务必实测（见 `errors.md` §4）。
3. 更新 `cheatsheet.md`：保持 **≤10 KB**（`wc -c`，目标 <10000 字节）；每段 `hydrogen` 代码块都实际 `run`；FFI 块另加 `--include`。方法表/限制要与当前 `SPEC.md` 和实测一致。
4. 更新 `AGENTS.md`：命令/测试计数/环境要求/验证记录；只写实际跑过的结果；未运行的项目明确标“未运行”。Top 15 坑若新增，删旧留新，保持信息密度。
5. 更新 `llms.txt`：加入/修正链接；不要链接尚不存在的文件（`docs/GC_DESIGN.md`、`docs/GC_DESIGN_X64.md`、`docs/learn/` 现已存在）。
6. 校验脚本（见 §5）；若改了 `tests/agent_eval` 相关文档，运行评测基线并遵守 `docs/AGENT_EVAL.md` 的记录协议。

**不要做**：不要把 `/tmp` 集成版当成已发布版本；GC 已落地（生效条件与限制见 SPEC §11.1 与 `docs/GC_DESIGN*.md`，勿夸大为“全自动精确回收”）；不要为了全仓 `fmt --check` 通过而格式化其他会话的文件；不要提交 `build/`、`.hydrogen/`、`target/`、`npm/prebuilds/`、`npm/*.tgz`；不要编造测试/评测数据。

## 5. 校验配方（可直接运行）

```bash
# 工具链（诊断码/JSON/explain/doc/doctor/tour/new/mcp）
HYDROGEN_BIN=build/hydrogen python3 tests/tools_cli/run_tooling_tests.py
# Agent 评测参考解（25 题）
HYDROGEN_BIN=build/hydrogen python3 tests/agent_eval/run_agent_eval.py --reference
# 分级教程示例（13 个）
HYDROGEN_BIN=build/hydrogen python3 tests/learn/check_learn_examples.py
```

校验 `cheatsheet.md` 中每个 `hydrogen` 代码块（在仓库根运行）：

```bash
python3 - <<'PY'
import pathlib, re, subprocess, tempfile
H = "build/hydrogen"
doc = pathlib.Path("docs/llm/cheatsheet.md").read_text()
blocks = re.findall(r"```hydrogen\n(.*?)```", doc, re.S)
with tempfile.TemporaryDirectory() as d:
    for i, b in enumerate(blocks):
        f = pathlib.Path(d) / f"b{i}.hydro"; f.write_text(b)
        cmd = [H, "run", str(f)]
        if 'extern "C"' in b:
            cmd += ["--include", "string.h", "--include", "math.h", "--include", "stdlib.h"]
        r = subprocess.run(cmd, capture_output=True, text=True)
        assert r.returncode == 0, (i, r.stderr)
        print(f"block {i}: ok")
    f0 = pathlib.Path(d) / "b0.hydro"
    r = subprocess.run([H, "test", str(f0)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    print("block 0 test: ok")
print(f"{len(blocks)} blocks ok")
PY
```

完整验证还建议：`python3 tests/run_tests.py`、`python3 tests/windows/run_windows_tests.py`（本地结构，或 `--host win` 真机）、`python3 tests/games/run_game_tests.py`（固定用 `build/hydrogen`）、`python3 tests/runtime_safety/run_safety_tests.py`、`python3 tests/gc/run_gc_arm64.py` / `run_gc_x64.py`（x64 Linux 需 qemu；`--host win` 真机）。`release_check.py` 会写报告，在共享树中注意。

## 6. 当前状态（截至 2026-12-26，最终集成版）

- 验证二进制：仓库 `build/hydrogen`（`Hydrogen (H) 1.1.0`，1.5 阶段一最终集成版，含 `explain/doc/doctor/tour/mcp/--message-format=json/new --template` 与三平台 GC/空闲链表；`/tmp/lead-tree` 为开发期临时验证树，已过时）。
- 已通过：`run_tests` **618/0**、tooling **46/0**、agent_eval 参考解 **25/25**、learn **13/0**、games **38/0**、stability **44/0**、runtime_safety **12/0**、gc_arm64 **14/0**、gc_x64 **34/0**（Linux qemu+PE 构建+`game_codecs` 回归）、gc_x64 Windows 真机 **9/0**、x64 专项 **307/0**（`x64/tcp_bulk` 端口改 39325 避开宿主占用）、Windows 真机全量 **768/0**、全仓 `fmt --check` 干净。
- 文档已同步：README/SPEC/STDLIB/CHANGELOG 的转义、`Set`/迭代器、`self` 只读、x64 Linux 全语言面、Windows 限制、GC 语义（SPEC §11.1、`docs/GC_DESIGN.md`、`docs/GC_DESIGN_X64.md`）；本目录 `errors.md` 的指纹与分类器现状为最终实测；诊断分类器已补齐 `?`→H0203、缺标注/`join`→H0200。
- 本知识包与 `docs/learn/`、`docs/DIAGNOSTICS.md`、`docs/AGENT_EVAL.md`、`docs/1.5_PLAN.md` 同属 1.5 阶段一交付。
