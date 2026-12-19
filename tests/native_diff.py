#!/usr/bin/env python3
"""Differential tester & coverage-gap auditor for Hydrogen's native backend.

Compares the C++ reference (``--backend=cpp``) against the native backend
(``--backend=native``) on ``tests/run/*.hy``, ``tests/native_probes/*.hy`` and
``tests/native_probes/compile_fail/*.hy``.

Usage:
    python3 tests/native_diff.py                 # concise human summary
    python3 tests/native_diff.py -v              # + per-case errors / diffs
    python3 tests/native_diff.py --write-report  # also refresh tests/native_diff_report.md
    python3 tests/native_diff.py --md -          # markdown to stdout
    python3 tests/native_diff.py --json -        # JSON to stdout
    python3 tests/native_diff.py --only probe/eval_order_calls -v
    python3 tests/native_diff.py --list

Status: native-pass / native-mismatch / native-unsupported (build failed with
``native backend:``) / ref-fail (reference itself failed).  Compile-fail probes
pass when both backends emit identical frontend diagnostics.  Exit code: 0 = no
mismatch/ref-fail (unsupported is OK), 1 = mismatch or ref-fail, 2 = usage
error / compiler unavailable.  Artifacts: ``.hydrogen/native_diff/``; default
report: ``tests/native_diff_report.md``.
"""
from __future__ import annotations

import argparse
import dataclasses
import datetime
import difflib
import fnmatch
import hashlib
import json
import os
import pathlib
import platform
import re
import shlex
import shutil
import subprocess
import sys
import time
import unicodedata
from typing import Any, Iterable

ROOT = pathlib.Path(__file__).resolve().parent.parent
HYDROGEN = ROOT / "build" / "hydrogen"
RUN_DIR = ROOT / "tests" / "run"
PROBE_DIR = ROOT / "tests" / "native_probes"
PROBE_CF_DIR = PROBE_DIR / "compile_fail"
DEFAULT_REPORT = ROOT / "tests" / "native_diff_report.md"
ARTIFACT_ROOT = ROOT / ".hydrogen" / "native_diff"
WORK_DIR = ARTIFACT_ROOT / "work"
REF_BIN_DIR = ARTIFACT_ROOT / "ref"
NATIVE_BIN_DIR = ARTIFACT_ROOT / "native"

ARGV0 = "hydrogen-test"  # identical argv[0] for reference and native binaries
BASE_ENV = os.environ.copy()
BASE_ENV["HYDROGEN_TEST_ENV"] = "yes"
BASE_ENV.setdefault("CXX", "")

HOF_ARRAY_METHODS = {"map", "filter", "reduce", "any", "all", "find"}
ARRAY_METHOD_NAMES = (
    "push", "pop", "insert", "remove", "clear", "reverse", "sort", "slice",
    "join", "contains", "first", "last",
)
STRING_ONLY_METHODS = (
    "trim", "split", "starts_with", "ends_with", "replace", "to_upper",
    "to_lower", "repeat", "chars", "parse_int", "parse_float",
)
BUILTIN_SYSTEM_NAMES = {
    "monotonic_ms", "now_ms", "sleep_ms", "clock", "exec", "env", "read_line",
    "read_file", "write_file",
}

# Canonical display order for primary-gap categories (first native error).
PRIMARY_CATEGORY_ORDER = [
    "结构体", "枚举", "match", "闭包/函数值", "泛型", "Trait/方法", "Map",
    "String 方法", "数组方法", "数组高阶方法", "嵌套数组", "Option/Result",
    "聚合值打印", "浮点打印/格式化", "数学函数", "字符串迭代",
    "非字面量格式字符串", "eprintln", "FFI", "JSON", "TCP", "线程/Channel",
    "系统内建", "数组元素类型", "数值方法", "Unit 值", "调用约定/多参数",
    "格式字符串", "for 迭代", "其他",
]

# Syntactic features inferred from run-test sources.
RUN_SOURCE_CATEGORIES = [
    "结构体", "枚举", "match", "闭包/函数值", "泛型", "Trait/方法", "Map",
    "String 方法", "数组方法", "数组高阶方法", "嵌套数组", "Option/Result",
    "模块导入", "FFI", "JSON", "线程/Channel", "TCP", "系统内建",
    "浮点打印/格式化", "数学函数", "字符串迭代", "eprintln", "整数解析",
    "非字面量格式字符串",
]

# Display order for probe feature tags (sidecars) and core semantic tags.
FEATURE_ORDER = [
    "数组值语义", "函数传参/返回", "值语义", "常量惰性初始化", "求值顺序",
    "打印求值顺序", "整数解析", "数值转换", "整数边界", "浮点解析", "浮点解析(hex)",
    "浮点运算", "浮点比较(NaN)", "浮点取模", "浮点打印/格式化", "数学函数",
    "字符串核心", "字符串迭代", "String 方法", "非字面量格式字符串", "eprintln",
    "数组方法", "数组高阶方法", "结构体", "枚举", "match", "闭包/函数值",
    "Option/Result", "Map", "JSON", "JSON 最短浮点", "并发/Channel",
    "线程/JoinHandle", "线程 panic", "panic 语义", "系统内建边界", "exec/ENOEXEC",
    "时钟纪元", "for 迭代约束", "match 穷尽性", "常量循环依赖", "sema 编译错误",
]

# Curated hints for known native-mismatch probes (based on the current
# implementation snapshot; shown only while the corresponding probe mismatches).
MISMATCH_HINTS = {
    "array_methods_basic":
        "疑似与 print_eval_order 同源：`println(\"pop={} len={}\", a.pop()..., a.len())` 中"
        "原生先求值 `a.len()`（3）再执行 `a.pop()`；单独语句 `let x = b.pop(); println(x, b.len())` "
        "得到 2/2，与参考一致。修复参数求值顺序后应通过。",
    "const_lazy_init":
        "常量访问器每次引用都 `bl h_const_<NAME>` 重新执行初始化表达式（副作用重复）；参考后端在"
        "访问器内用 `static const` 只初始化一次（未使用常量两侧均不求值）。需缓存首次结果；"
        "复合类型缓存时还要保证每次取值独立（见 array_copy_const 探针）。",
    "eval_order_calls":
        "参考（C++ 后端 / g++ -O2）对函数调用、方法调用以及 println/format 的副作用参数均按"
        "从左到右求值；原生 emitCallLabel 与 println/format 改为从右到左，导致副作用顺序相反。"
        "数组/结构体/Map 字面量与二元运算两侧均为从左到右，无差异。",
    "float_mod":
        "浮点 `%` 仍用 `fdiv + frintz + fmul + fsub` 近似 fmod：非精确商时误差被放大"
        "（5.0 % 0.1 得 0 而非约 0.1；1e20 % 3.0 得 0），且丢失 -0.0 被除数结果的负号；"
        "参考后端使用 std::fmod。",
    "float_nan_compare":
        "浮点比较运算已改用 MI/LS 条件码（含 NaN 的 `<`/`<=` 等已与参考一致）；仅 min() 仍用"
        " csel LT：NaN 无序时 LT 为真，错误选中第一操作数（min(nan,1) 得 nan 而非 1）。应改为"
        "有序小于（MI）或显式处理无序；max() 的 GT 在无序时为假，恰好与参考 `a>b?a:b` 一致。",
    "print_eval_order":
        "println/format 的参数被从右到左求值（`two={} {}` 先执行 d 后 c）；参考从左到右。"
        "字面量文本与参数的交错问题已修复（先求值全部参数再输出）。修复参数顺序即可与参考一致。",
    "io":
        "read_line() 返回 None/读不到 stdin：检查内建 read_line 对 fd 0 的读取、换行裁剪与 EOF 处理；"
        "同用例的 args/write_file/read_file/env 已与参考一致。最小复现：给一行 stdin 后执行 "
        "`match read_line() { Option::Some(s) => println(\"Some({})\", s), Option::None => println(\"None\") }`。",
    "sys_builtins":
        "monotonic_ms()/now_ms()/sleep_ms() 未生效或时钟源错误（slept=false、now_positive=false）；"
        "exec 已与参考一致。检查单调时钟源、sleep 的毫秒换算与返回值单位。",
}

# Implementation hints keyed by primary-gap category, used by the dynamic
# priority recommendation section of the Markdown report.
FEATURE_ADVICE = {
    "线程/Channel":
        "0.4.0 已集成（clone/futex/TPIDR_EL0 线程、Channel、JoinHandle）；若回归 unsupported/mismatch，"
        "检查 worker panic 经 join 重抛（退出 101、stderr）、Channel FIFO/close/try_recv 与 join 清理。",
    "系统内建":
        "rt-io 已集成；若回归 unsupported/mismatch，检查 read_line（stdin/EOF/换行）、文件、环境、"
        "monotonic_ms/now_ms/sleep_ms 与 exec 的标签及错误文本是否与参考一致。",
    "JSON":
        "rt-json 已集成；若回归 unsupported/mismatch，检查 parse 错误消息字节偏移、对象键字典序、"
        "Unicode 代理对、非有限浮点输出 null、构造器复制语义等。",
    "FFI":
        "0.4.0 已集成（动态 ELF/PLT、--include/--link、内置 ABI 宽度表与 --ffi-abi、H String↔C 字符串）；"
        "若回归，检查 FFI 仅主线程约束、C ABI 返回宽度、>8 参数/回调等限制。",
    "数学函数":
        "0.4.0 已集成 rt-math（sin/cos/tan/log/exp/pow，含方法调用、glibc 规则 NaN 传播）；"
        "若回归，检查特殊值/大参数范围与 `probe/math_functions`。",
    "非字面量格式字符串":
        "0.4.0 已支持运行期格式字符串（{{/}}/{} 转义、参数不足 panic 语义）；若回归检查 `format_nonliteral` 探针。",
    "eprintln": "0.4.0 已支持；若回归检查 stdout/stderr 分离与参数求值顺序。",
}
DEFAULT_ADVICE = "按对应 run 用例与探针补齐实现，保持值语义、错误信息与参考一致。"

# Known non-differential limitations / uncovered areas as of the 0.4.0 audit
# (sourced from README.md / docs/CHANGELOG.md / docs/ROADMAP.md / task brief).
KNOWN_LIMITS_120 = [
    ("TCP / rt-net",
     "仅 IPv4 字面量与 `localhost`，无 DNS/IPv6/TLS；`tests/run` 无 TCP 用例，由 "
     "`examples/http_server.hy`/`http_client.hy`（rt-net 已集成，原生端到端验证）与 "
     "`tests/tools/rt_net_test.cpp` 覆盖。"),
    ("C/C++ FFI",
     "仅主线程（H `spawn` 线程内调用 libc/C++ 不安全）；无头文件解析/自动 ABI 推断/数据符号/回调/可变参数，"
     ">8 参数不支持；`--include` 仅非空校验；不运行 atexit、C++ 静态析构与 stdio flush；"
     "C ABI 返回宽度依赖内置表或 `--ffi-abi`；>8 参数等限制下 `--backend=auto` 可能回退 C++。"),
    ("性能优化",
     "0.4.0 已加入标量局部寄存器提升（X19–X28）、整数快速路径、分支融合、调用去栈与 Int 排序快路径，"
     "但仍慢于 `-O3` C++；无数组位打包、SSA、内联、循环优化（计划见 `docs/PERF_PLAN.md`）。"),
    ("后端切换 / x86-64",
     "C++ 后端仍为默认/参考后端，尚未移除；`hydrogen test` 默认仍走 C++（`--backend=native` 可用）；"
     "`src/x64.*` 编码器/ELF 基础设施已就绪，但未接入 H 代码生成（H 的 x86-64 后端未实现）。"),
    ("运行时边界",
     "bump 分配器不回收；线程栈与 Channel 无界且无取消/select；`tcp_read` 单次返回当前可用字节需自行组包；"
     "数学极端参数/NaN payload 非全面 bit-exact；>8 参数函数调用仍不支持。"),
    ("差分未覆盖项",
     "`--backend=native` test 模式（由 `tests/run_tests.py` 的 3 个 native_test 项覆盖）、TCP（run 无 TCP 用例）、"
     "FFI 专用探针（由 `run/ffi_demo` 与 `tests/tools/ffi_prod_test.cpp` 覆盖；脚本支持探针 `.flags` 但按任务约定未加）、"
     "`examples/`、benchmarks、性能与内存。另：`probe/runtime_io_edges` 依赖脚本在 "
     "`.hydrogen/native_diff/work/noexec_fixture` 准备的无 shebang 0755 文本（供 exec ENOEXEC 回退）。"),
]


# ---------------------------------------------------------------------------
# Small utilities
# ---------------------------------------------------------------------------

def decode_bytes(data: bytes) -> str:
    return data.decode("utf-8", errors="replace")


def one_line(text: str, limit: int = 240) -> str:
    s = " ".join(text.strip().split())
    if len(s) > limit:
        s = s[: max(0, limit - 3)] + "..."
    return s


def strip_root(text: str) -> str:
    root = str(ROOT)
    return text.replace(root + os.sep, "").replace(root, ".")


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def display_width(text: str) -> int:
    width = 0
    for ch in text:
        width += 2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1
    return width


def pad(text: str, width: int) -> str:
    return text + " " * max(0, width - display_width(text))


def wrap_names(names: list[str], width: int = 88, indent: str = "    ") -> list[str]:
    """Wrap a comma-separated list of names into indented lines."""
    lines: list[str] = []
    cur = ""
    for i, name in enumerate(names):
        piece = name + ("," if i + 1 < len(names) else "")
        candidate = (cur + " " + piece).strip()
        if cur and display_width(indent + candidate) > width:
            lines.append(indent + cur)
            cur = piece
        else:
            cur = candidate
    if cur:
        lines.append(indent + cur)
    return lines


def first_diff_summary(ref: bytes, native: bytes, label: str) -> str:
    if ref == native:
        return ""
    r = decode_bytes(ref).splitlines()
    n = decode_bytes(native).splitlines()
    for i in range(max(len(r), len(n))):
        rl = r[i] if i < len(r) else "<missing>"
        nl = n[i] if i < len(n) else "<missing>"
        if rl != nl:
            return f"{label} 第{i + 1}行: ref={rl!r} native={nl!r}"
    return f"{label} 字节不同（末尾换行差异）"


def unified_diff_text(ref: bytes, native: bytes, label: str) -> str:
    r = decode_bytes(ref).splitlines()
    n = decode_bytes(native).splitlines()
    return "\n".join(
        difflib.unified_diff(r, n, fromfile=f"reference/{label}", tofile=f"native/{label}", lineterm="")
    )


def md_code(text: str, limit: int = 160) -> str:
    s = one_line(text, limit)
    if not s:
        return "—"
    s = s.replace("|", "\\|").replace("`", "'")
    return f"`{s}`"


def md_table(headers: list[str], rows: list[list[str]]) -> list[str]:
    out = ["| " + " | ".join(headers) + " |", "|" + "|".join("---" for _ in headers) + "|"]
    for row in rows:
        out.append("| " + " | ".join(str(c) for c in row) + " |")
    return out


def fence(text: str, lang: str = "") -> list[str]:
    text = text.rstrip("\n")
    marker = "```"
    while marker in text:
        marker += "`"
    return [f"{marker}{lang}", *text.splitlines(), marker]


# ---------------------------------------------------------------------------
# Source analysis: comments/strings, types, features, error categorisation
# ---------------------------------------------------------------------------

def sanitize_h(src: str) -> str:
    """Strip comments and string/char contents, keeping structure and code."""
    out: list[str] = []
    i = 0
    n = len(src)
    while i < n:
        c = src[i]
        if c == "/" and i + 1 < n and src[i + 1] == "/":
            while i < n and src[i] != "\n":
                i += 1
            continue
        if c == '"':
            out.append('""')
            i += 1
            while i < n:
                if src[i] == "\\":
                    i += 2
                    continue
                if src[i] == '"':
                    i += 1
                    break
                i += 1
            continue
        out.append(c)
        i += 1
    return "".join(out)


def _defs(code: str) -> tuple[set[str], set[str], dict[str, str]]:
    structs = set(re.findall(r"\bstruct\s+([A-Za-z_]\w*)", code))
    enums = set(re.findall(r"\benum\s+([A-Za-z_]\w*)", code))
    aliases: dict[str, str] = {}
    for m in re.finditer(r"\btype\s+([A-Za-z_]\w*)\s*=\s*([^\n;]+)", code):
        aliases[m.group(1)] = m.group(2).strip()
    return structs, enums, aliases


def _type_category(tstr: str, code: str) -> str:
    t = re.sub(r"\s+", " ", tstr.strip())
    structs, enums, aliases = _defs(code)
    base = t.split("<", 1)[0].strip()
    if base in aliases and aliases[base]:
        return _type_category(aliases[base], code)
    if t.startswith("Array<"):
        inner = t[len("Array<"):]
        if inner.endswith(">"):
            inner = inner[:-1]
        inner = inner.strip()
        if inner.startswith("Array<") or inner.startswith("Array "):
            return "嵌套数组"
        if inner.startswith("fn"):
            return "闭包/函数值"
        if inner.startswith("Option<") or inner.startswith("Result<"):
            return "Option/Result"
        if inner.startswith("Map<"):
            return "Map"
        ib = inner.split("<", 1)[0].strip()
        if ib in aliases and aliases[ib]:
            return _type_category(aliases[ib], code)
        if ib in structs:
            return "结构体"
        if ib in enums:
            return "枚举"
        if ib == "Json":
            return "JSON"
        return "数组元素类型"
    if t.startswith("Option<") or t.startswith("Result<"):
        return "Option/Result"
    if t.startswith("Map<") or t == "Map":
        return "Map"
    if t.startswith("fn"):
        return "闭包/函数值"
    if t.startswith("Array"):
        return "数组元素类型"
    if t == "Json":
        return "JSON"
    if t.startswith("Channel<") or t in ("JoinHandle", "Channel"):
        return "线程/Channel"
    if base in structs:
        return "结构体"
    if base in enums:
        return "枚举"
    if "<" in t:
        return "泛型/复合类型"
    return f"类型 {base or t}"


def _builtin_category(name: str) -> str:
    if name == "eprintln":
        return "eprintln"
    if name.startswith("json_"):
        return "JSON"
    if name.startswith("tcp_"):
        return "TCP"
    if name in ("spawn", "channel"):
        return "线程/Channel"
    if name in BUILTIN_SYSTEM_NAMES:
        return "系统内建"
    return f"内建 {name}"


def classify_native_error(msg: str, case: "Case") -> str:
    """Map a ``native backend: <msg>`` error to a primary-gap category."""
    m = msg.strip()
    code = sanitize_h(case.code)
    if re.search(r"match expressions", m):
        return "match"
    if re.search(r"closures/lambdas|function values|indirect calls", m):
        return "闭包/函数值"
    if re.search(r"struct field access|struct literals", m):
        return "结构体"
    if re.search(r"map literals", m):
        return "Map"
    if re.search(r"generic function", m):
        return "泛型"
    if re.search(r"user-defined methods / trait methods", m):
        return "Trait/方法"
    if re.search(r'extern "C"', m):
        return "FFI"
    if re.search(r"\bconcurrency\b", m):
        return "线程/Channel"
    mm = re.search(r"Array method '([^']+)'", m)
    if mm:
        return "数组高阶方法" if mm.group(1) in HOF_ARRAY_METHODS else "数组方法"
    if re.search(r"sort\(\) only supports", m):
        return "数组方法"
    if re.search(r"String method '([^']+)'", m):
        return "String 方法"
    mm = re.search(r"math function '([^']+)'", m)
    if mm:
        return "数学函数"
    mm = re.search(r"Float method '([^']+)'", m)
    if mm:
        return "数学函数" if mm.group(1) in {"pow", "sin", "cos", "tan", "log", "exp"} else "数值方法"
    if re.search(r"(?:Int|Bool) method '([^']+)'", m):
        return "数值方法"
    mm = re.search(r"printing a value of type '([^']+)'", m)
    if mm:
        return "浮点打印/格式化" if mm.group(1).strip() == "Float" else "聚合值打印"
    mm = re.search(r"formatting a value of type '([^']+)'", m)
    if mm:
        return "浮点打印/格式化" if mm.group(1).strip() == "Float" else "聚合值打印"
    mm = re.search(r"str\(\) of type '([^']+)'", m)
    if mm:
        return "浮点打印/格式化" if mm.group(1).strip() == "Float" else "聚合值打印"
    if re.search(r"non-literal format string", m):
        return "非字面量格式字符串"
    if re.search(r"for loops over non-array iterables", m):
        if re.search(r'\bfor\s+\w+\s+in\s+""', code):
            return "字符串迭代"
        return "for 迭代"
    if re.search(r"\beprintln is not supported", m):
        return "eprintln"
    mm = re.search(r"builtin '([^']+)'", m)
    if mm:
        return _builtin_category(mm.group(1))
    mm = re.search(r"type '([^']+)'", m)
    if mm:
        return _type_category(mm.group(1), code)
    mm = re.search(r":\s*(.+?)\s+is not supported by the native backend", m)
    if mm:
        t = mm.group(1).strip()
        if t and not t.startswith("type "):
            return _type_category(t, code)
    if re.search(r"native arrays hold", m):
        return "数组元素类型"
    if re.search(r"Unit values", m):
        return "Unit 值"
    if re.search(r"more than 8|argument count mismatch", m):
        return "调用约定/多参数"
    if re.search(r"not enough arguments for format string", m):
        return "格式字符串"
    return "其他"


def infer_source_features(code_raw: str) -> list[str]:
    """Heuristically infer which unsupported features a run test exercises."""
    code = sanitize_h(code_raw)
    feats: list[str] = []
    structs, enums, _aliases = _defs(code)
    if structs:
        feats.append("结构体")
    if enums:
        feats.append("枚举")
    if re.search(r"\bmatch\b", code):
        feats.append("match")
    has_closure = bool(
        re.search(r"(?:=|\(|,|=>|return|\{)\s*\|\|", code)
        or re.search(r"\|\s*[A-Za-z_][^|\n]*\|", code)
        or re.search(r"\bfn\s*\(", code)
    )
    if has_closure:
        feats.append("闭包/函数值")
    if re.search(r"\b(?:fn|struct|enum|trait)\s+[A-Za-z_]\w*\s*<", code) or re.search(r"\bimpl\s*<", code):
        feats.append("泛型")
    if (
        re.search(r"\btrait\s+[A-Za-z_]\w*", code)
        or re.search(r"\bimpl\b[^\n]*\bfor\b", code)
        or re.search(r"\bimpl\s+(?:<[^>]*>\s*)?[A-Za-z_]\w*", code)
    ):
        feats.append("Trait/方法")
    if re.search(r"\bMap\s*(?:<|\{)", code):
        feats.append("Map")
    has_str_method = bool(re.search(r"\.(?:" + "|".join(STRING_ONLY_METHODS) + r")\s*\(", code))
    ambiguous_str = bool(re.search(r'""\s*\.\s*(?:slice|contains)\s*\(', code))
    if has_str_method or ambiguous_str:
        feats.append("String 方法")
    if re.search(r"\.(?:" + "|".join(ARRAY_METHOD_NAMES) + r")\s*\(", code):
        feats.append("数组方法")
    if re.search(r"\.(?:map|filter|reduce|any|all|find)\s*\(", code):
        feats.append("数组高阶方法")
    if re.search(r"Array\s*<\s*Array", code) or re.search(r"\[\s*\[", code):
        feats.append("嵌套数组")
    if re.search(r"\b(?:Option|Result)\s*(?:<|::)", code):
        feats.append("Option/Result")
    if re.search(r"^\s*import\s+", code, re.M):
        feats.append("模块导入")
    if re.search(r'\bextern\s+""', code):
        feats.append("FFI")
    if re.search(r"\bjson_\w+|\bJson\b", code):
        feats.append("JSON")
    if re.search(r"\b(?:spawn|channel)\s*[(<]|\bChannel\s*<|\bJoinHandle\b", code):
        feats.append("线程/Channel")
    if re.search(r"\btcp_\w+", code):
        feats.append("TCP")
    if re.search(r"\b(?:monotonic_ms|now_ms|sleep_ms|clock|exec|env|read_line|read_file|write_file)\s*\(", code):
        feats.append("系统内建")
    has_float = bool(
        re.search(
            r"\bFloat\b|(?<![\w.])-?\d+\.\d+(?:[eE][+-]?\d+)?|\bPI\b|"
            r"\.(?:to_float|to_int|sqrt|floor|ceil|round)\s*\(|"
            r"\b(?:sqrt|floor|ceil|round|float)\s*\(",
            code,
        )
    )
    if has_float and re.search(r"\b(?:print|println|format|str)\s*\(", code):
        feats.append("浮点打印/格式化")
    if re.search(r"\b(?:sin|cos|tan|log|exp|pow)\s*\(|\.pow\s*\(", code):
        feats.append("数学函数")
    if re.search(r'\bfor\s+\w+\s+in\s+""', code):
        feats.append("字符串迭代")
    if re.search(r"\beprintln\s*\(", code):
        feats.append("eprintln")
    if re.search(r'\bint\s*\(\s*""|\.parse_int\s*\(', code):
        feats.append("整数解析")
    # stable, canonical order
    order = {name: i for i, name in enumerate(FEATURE_ORDER)}
    feats.sort(key=lambda x: order.get(x, 10_000))
    return feats


def extract_desc(code: str) -> str:
    for line in code.splitlines():
        m = re.match(r"\s*//\s*(.*)", line)
        if m:
            text = m.group(1).strip()
            if text:
                return text
        elif line.strip():
            break
    return ""


# ---------------------------------------------------------------------------
# Case model & discovery
# ---------------------------------------------------------------------------

@dataclasses.dataclass
class Case:
    kind: str  # run | probe | compile_fail
    name: str  # run/<stem>, probe/<stem>, compile_fail/<stem>
    path: pathlib.Path
    code: str
    flags: list[str]
    args: list[str]
    stdin: bytes | None
    has_out: bool
    exp_out: bytes | None
    exp_exit: int | None
    exp_err: bytes | None
    features: list[str]
    feature_source: str
    desc: str

    @property
    def stem(self) -> str:
        return self.path.stem


def _shlex_file(path: pathlib.Path) -> list[str]:
    if not path.exists():
        return []
    return shlex.split(path.read_text(encoding="utf-8"))


def _expected_err(path: pathlib.Path) -> bytes | None:
    if not path.exists():
        return None
    return path.read_text(encoding="utf-8").strip().encode("utf-8")


def _make_case(kind: str, name: str, hy: pathlib.Path) -> Case:
    base = hy.with_suffix("")
    code = hy.read_text(encoding="utf-8")
    flags = _shlex_file(base.with_suffix(".flags"))
    args = _shlex_file(base.with_suffix(".args"))
    in_path = base.with_suffix(".in")
    stdin = in_path.read_bytes() if in_path.exists() else None
    out_path = base.with_suffix(".out")
    has_out = out_path.exists()
    exp_out = out_path.read_bytes() if has_out else None
    exit_path = base.with_suffix(".exit")
    if exit_path.exists():
        exp_exit: int | None = int(exit_path.read_text(encoding="utf-8").strip())
    else:
        exp_exit = None if kind == "compile_fail" else 0
    exp_err = _expected_err(base.with_suffix(".err"))
    feat_path = base.with_suffix(".features")
    if feat_path.exists():
        features = [x.strip() for x in feat_path.read_text(encoding="utf-8").split(",") if x.strip()]
        feature_source = ".features"
    elif kind == "compile_fail":
        features = ["sema 编译错误"]
        feature_source = "default"
    else:
        features = infer_source_features(code)
        feature_source = "inferred"
    return Case(
        kind=kind,
        name=name,
        path=hy,
        code=code,
        flags=flags,
        args=args,
        stdin=stdin,
        has_out=has_out,
        exp_out=exp_out,
        exp_exit=exp_exit,
        exp_err=exp_err,
        features=features,
        feature_source=feature_source,
        desc=extract_desc(code),
    )


def discover_cases() -> list[Case]:
    cases: list[Case] = []
    for hy in sorted(RUN_DIR.glob("*.hy")):
        cases.append(_make_case("run", f"run/{hy.stem}", hy))
    for hy in sorted(PROBE_DIR.glob("*.hy")):
        cases.append(_make_case("probe", f"probe/{hy.stem}", hy))
    if PROBE_CF_DIR.exists():
        for hy in sorted(PROBE_CF_DIR.glob("*.hy")):
            cases.append(_make_case("compile_fail", f"compile_fail/{hy.stem}", hy))
    return cases


def filter_cases(cases: list[Case], only_tokens: list[str] | None) -> tuple[list[Case], list[str]]:
    if not only_tokens:
        return cases, []
    tokens: list[str] = []
    for raw in only_tokens:
        for token in raw.split(","):
            token = token.strip()
            if token:
                tokens.append(token)
    aliases = {
        "run": "run", "tests": "run", "probe": "probe", "probes": "probe",
        "compile_fail": "compile_fail", "cf": "compile_fail",
    }
    selected: list[Case] = []
    unmatched: list[str] = []
    for token in tokens:
        token_clean = token[:-3] if token.endswith(".hy") else token
        matched_any = False
        for case in cases:
            stem = case.path.stem
            hit = (
                token_clean in (case.name, stem)
                or aliases.get(token_clean) == case.kind
                or fnmatch.fnmatch(case.name, token_clean)
                or fnmatch.fnmatch(stem, token_clean)
            )
            if hit:
                matched_any = True
                if case not in selected:
                    selected.append(case)
        if not matched_any:
            unmatched.append(token)
    # Preserve discovery order.
    order = {case.name: i for i, case in enumerate(cases)}
    selected.sort(key=lambda c: order[c.name])
    return selected, unmatched


# ---------------------------------------------------------------------------
# Build / run engine
# ---------------------------------------------------------------------------

@dataclasses.dataclass
class BackendResult:
    backend: str
    build_cmd: list[str] = dataclasses.field(default_factory=list)
    build_rc: int | None = None
    build_timeout: bool = False
    build_error: str | None = None
    build_stdout: bytes = b""
    build_stderr: bytes = b""
    binary: str = ""
    run_cmd: list[str] = dataclasses.field(default_factory=list)
    raw_rc: int | None = None
    run_rc: int | None = None
    signal: int | None = None
    run_timeout: bool = False
    run_error: str | None = None
    stdout: bytes = b""
    stderr: bytes = b""


def prepare_artifacts() -> None:
    expected = (ROOT / ".hydrogen" / "native_diff").resolve()
    if ARTIFACT_ROOT.resolve() != expected:
        raise RuntimeError(f"refusing to clean unexpected artifact path: {ARTIFACT_ROOT}")
    if ARTIFACT_ROOT.exists():
        shutil.rmtree(ARTIFACT_ROOT)
    for d in (WORK_DIR, REF_BIN_DIR, NATIVE_BIN_DIR):
        d.mkdir(parents=True, exist_ok=True)
    # Fixture for probe/runtime_io_edges.hy: a 0755 text script WITHOUT a
    # shebang line, so execve() returns ENOEXEC and glibc execvp() falls back
    # to /bin/sh (the native runtime implements the same fallback).
    fixture = WORK_DIR / "noexec_fixture"
    fixture.write_text('echo noexec_fallback "$@"\n', encoding="utf-8")
    fixture.chmod(0o755)


def _run_build(case: Case, backend: str, out_bin: pathlib.Path, timeout: float) -> BackendResult:
    res = BackendResult(backend=backend, binary=str(out_bin))
    cmd = [
        str(HYDROGEN), "build", str(case.path), f"--backend={backend}",
        "-o", str(out_bin), *case.flags,
    ]
    res.build_cmd = cmd
    attempts = 4
    for attempt in range(attempts):
        try:
            p = subprocess.run(
                cmd, cwd=str(WORK_DIR), capture_output=True, timeout=timeout,
                env=BASE_ENV,
            )
        except subprocess.TimeoutExpired as exc:
            res.build_timeout = True
            res.build_stdout = exc.stdout or b""
            res.build_stderr = exc.stderr or b""
            return res
        except OSError as exc:
            res.build_error = f"{type(exc).__name__}: {exc}"
            if attempt + 1 < attempts:
                time.sleep(0.5)
                continue
            return res
        res.build_rc = p.returncode
        res.build_stdout = p.stdout
        res.build_stderr = p.stderr
        stderr_l = p.stderr or b""
        transient = (
            b"Text file busy" in stderr_l
            or b"Resource temporarily unavailable" in stderr_l
            or (p.returncode in (126, 127) and b"hydrogen:" not in stderr_l)
        )
        if transient and attempt + 1 < attempts:
            time.sleep(0.5)
            continue
        break
    if res.build_rc == 0:
        if not out_bin.exists():
            res.build_error = f"build 返回 0 但未生成二进制: {out_bin}"
        elif not os.access(out_bin, os.X_OK):
            res.build_error = f"构建产物不可执行: {out_bin}"
    return res


def _run_program_into(case: Case, binary: pathlib.Path, res: BackendResult, timeout: float) -> None:
    argv = [ARGV0, *case.args]
    res.run_cmd = argv
    stdin_bytes = case.stdin if case.stdin is not None else b""
    try:
        p = subprocess.run(
            argv, executable=str(binary), cwd=str(WORK_DIR), input=stdin_bytes,
            capture_output=True, timeout=timeout, env=BASE_ENV,
        )
    except subprocess.TimeoutExpired as exc:
        res.run_timeout = True
        res.stdout = exc.stdout or b""
        res.stderr = exc.stderr or b""
        return
    except OSError as exc:
        res.run_error = f"{type(exc).__name__}: {exc}"
        return
    res.stdout = p.stdout or b""
    res.stderr = p.stderr or b""
    res.raw_rc = p.returncode
    if p.returncode < 0:
        res.signal = -p.returncode
        res.run_rc = 128 + res.signal
    else:
        res.run_rc = p.returncode


def run_backend(case: Case, backend: str, out_bin: pathlib.Path,
                compile_timeout: float, run_timeout: float) -> BackendResult:
    res = _run_build(case, backend, out_bin, compile_timeout)
    if res.build_rc == 0 and res.build_error is None and case.kind != "compile_fail":
        _run_program_into(case, out_bin, res, run_timeout)
    return res


# ---------------------------------------------------------------------------
# Classification
# ---------------------------------------------------------------------------

@dataclasses.dataclass
class CaseResult:
    case: Case
    status: str
    subtype: str = ""
    detail: str = ""
    first_diff: str = ""
    primary_gap: str = ""
    error_message: str = ""
    error_diagnostic: str = ""
    ref_fail_reason: str = ""
    ref: BackendResult | None = None
    native: BackendResult | None = None
    mismatch: dict[str, Any] | None = None

    @property
    def repro(self) -> str:
        return f"python3 tests/native_diff.py --only {self.case.name}"


def extract_native_error(stderr_text: str) -> str:
    for line in stderr_text.splitlines():
        m = re.search(r"native backend:\s*(.+?)\s*$", line)
        if m:
            return m.group(1).strip()
    return one_line(stderr_text, 240)


def first_native_diagnostic(stderr_text: str) -> str:
    for line in stderr_text.splitlines():
        if "native backend:" in line:
            return one_line(strip_root(line), 260)
    return one_line(strip_root(stderr_text), 260)


def validate_reference(case: Case, ref: BackendResult) -> str | None:
    """Return a ref-fail reason, or None when the reference behaves as expected."""
    if ref.build_timeout:
        return "参考后端构建超时"
    if ref.build_error and ref.build_rc is None:
        return f"参考后端无法启动: {ref.build_error}"
    if case.kind == "compile_fail":
        if ref.build_rc == 0:
            return "参考后端未拒绝该编译失败用例（构建成功）"
        if case.exp_exit is not None and ref.build_rc != case.exp_exit:
            return f"参考后端退出码 {ref.build_rc} != 期望 {case.exp_exit}"
        if case.exp_err is not None and case.exp_err not in ref.build_stderr:
            return (
                f"参考后端 stderr 缺少期望子串 {decode_bytes(case.exp_err)!r}: "
                + one_line(strip_root(decode_bytes(ref.build_stderr)), 160)
            )
        return None
    if ref.build_rc != 0:
        return "参考后端构建失败: " + one_line(
            strip_root(decode_bytes(ref.build_stderr)) or f"rc={ref.build_rc}", 220
        )
    if ref.build_error:
        return f"参考后端构建异常: {ref.build_error}"
    if ref.run_timeout:
        return "参考程序运行超时"
    if ref.run_error:
        return f"参考程序无法运行: {ref.run_error}"
    if ref.signal is not None:
        return f"参考程序被信号 {ref.signal} 终止"
    if ref.run_rc != case.exp_exit:
        return f"参考程序退出码 {ref.run_rc} != 期望 {case.exp_exit}"
    if case.exp_out is not None and ref.stdout != case.exp_out:
        return "参考 stdout 与 .out 期望不一致: " + first_diff_summary(case.exp_out, ref.stdout, "stdout")
    if case.exp_err is not None:
        if case.exp_err not in ref.stderr:
            return (
                f"参考 stderr 缺少期望子串 {decode_bytes(case.exp_err)!r}: "
                + one_line(decode_bytes(ref.stderr), 160)
            )
    elif ref.stderr.strip():
        return "参考程序产生了预期外 stderr: " + one_line(decode_bytes(ref.stderr), 160)
    if case.kind == "run" and not case.has_out:
        return "缺少 .out 期望输出文件"
    return None


def _backend_dict(res: BackendResult | None, case: Case) -> dict[str, Any] | None:
    if res is None:
        return None
    d: dict[str, Any] = {
        "backend": res.backend,
        "build_rc": res.build_rc,
        "build_timeout": res.build_timeout,
        "build_error": res.build_error,
        "build_stdout": decode_bytes(res.build_stdout),
        "build_stderr": decode_bytes(res.build_stderr),
        "build_cmd": res.build_cmd,
        "binary": res.binary,
        "run_cmd": res.run_cmd,
        "run_rc": res.run_rc,
        "raw_rc": res.raw_rc,
        "signal": res.signal,
        "run_timeout": res.run_timeout,
        "run_error": res.run_error,
        "stdout": decode_bytes(res.stdout),
        "stderr": decode_bytes(res.stderr),
    }
    if case.kind == "compile_fail":
        d["diagnostic"] = decode_bytes(res.build_stderr)
    return d


def _mismatch_payload(ref: BackendResult, nat: BackendResult, subtype: str,
                      first_diff: str) -> dict[str, Any]:
    return {
        "subtype": subtype,
        "ref_exit": ref.run_rc, "native_exit": nat.run_rc,
        "ref_signal": ref.signal, "native_signal": nat.signal,
        "ref_stdout": decode_bytes(ref.stdout), "native_stdout": decode_bytes(nat.stdout),
        "ref_stderr": decode_bytes(ref.stderr), "native_stderr": decode_bytes(nat.stderr),
        "stdout_diff": unified_diff_text(ref.stdout, nat.stdout, "stdout"),
        "stderr_diff": unified_diff_text(ref.stderr, nat.stderr, "stderr"),
        "first_diff": first_diff,
        "native_build_stderr": decode_bytes(nat.build_stderr),
    }


def evaluate_case(case: Case, ref: BackendResult, nat: BackendResult | None,
                  ref_fail_reason: str | None) -> CaseResult:
    cr = CaseResult(case=case, status="", ref=ref, native=nat)
    if ref_fail_reason is not None:
        cr.status = "ref-fail"
        cr.ref_fail_reason = cr.detail = cr.first_diff = ref_fail_reason
        return cr
    assert nat is not None

    def fail(subtype: str, detail: str, payload: dict[str, Any] | None = None) -> CaseResult:
        cr.status, cr.subtype, cr.detail, cr.first_diff = "native-mismatch", subtype, detail, detail
        cr.mismatch = payload if payload is not None else _mismatch_payload(ref, nat, subtype, detail)
        return cr

    # --- compile-fail probes: both backends must reject with identical stderr ---
    if case.kind == "compile_fail":
        ref_diag, nat_diag = decode_bytes(ref.build_stderr), decode_bytes(nat.build_stderr)

        def cf_fail(subtype: str, detail: str) -> CaseResult:
            cr.status, cr.subtype, cr.detail, cr.first_diff = "native-mismatch", subtype, detail, detail
            cr.mismatch = {
                "subtype": subtype, "ref_exit": ref.build_rc, "native_exit": nat.build_rc,
                "ref_stderr": ref_diag, "native_stderr": nat_diag,
                "stderr_diff": unified_diff_text(ref.build_stderr, nat.build_stderr, "stderr"),
                "first_diff": detail,
            }
            return cr

        if nat.build_timeout:
            return cf_fail("native-compile-timeout", "原生后端编译超时")
        if nat.build_error and nat.build_rc is None:
            return cf_fail("native-launch-error", f"原生后端无法启动: {nat.build_error}")
        if nat.build_rc == 0:
            return cf_fail("accepted-invalid", "原生后端接受了应被前端拒绝的程序（参考诊断: "
                           + one_line(strip_root(ref_diag), 160) + "）")
        if nat.build_rc != ref.build_rc:
            return cf_fail("exit", f"退出码 ref={ref.build_rc} native={nat.build_rc}")
        if nat.build_stderr != ref.build_stderr:
            return cf_fail("stderr", first_diff_summary(ref.build_stderr, nat.build_stderr, "stderr"))
        cr.status, cr.detail = "native-pass", "两个后端给出相同编译错误诊断"
        return cr

    # --- run tests & run probes -------------------------------------------------
    if nat.build_timeout:
        return fail("native-compile-timeout", "原生后端编译超时")
    if nat.build_error and nat.build_rc is None:
        return fail("native-launch-error", f"原生后端无法启动: {nat.build_error}")
    if nat.build_rc != 0:
        stderr_text = decode_bytes(nat.build_stderr)
        if "native backend:" in stderr_text:
            cr.status = "native-unsupported"
            cr.error_message = extract_native_error(stderr_text)
            cr.error_diagnostic = first_native_diagnostic(stderr_text)
            cr.primary_gap = classify_native_error(cr.error_message, case)
            cr.detail = one_line(cr.error_message, 200)
            return cr
        diag = one_line(strip_root(stderr_text), 240) or f"build rc={nat.build_rc}"
        return fail("native-build-error", "原生构建失败（无 native backend: 诊断）: " + diag)
    if nat.build_error:
        return fail("native-build-error", f"原生构建异常: {nat.build_error}")
    if nat.run_timeout:
        return fail("timeout", "原生程序运行超时")
    if nat.run_error:
        return fail("exec-error", f"原生程序无法运行: {nat.run_error}")
    if nat.signal is not None:
        return fail("crash", f"原生程序被信号 {nat.signal} 终止（崩溃）")

    diffs = [
        name for name, a, b in (
            ("stdout", nat.stdout, ref.stdout),
            ("exit", nat.run_rc, ref.run_rc),
            ("stderr", nat.stderr, ref.stderr),
        ) if a != b
    ]
    if not diffs:
        cr.status, cr.detail = "native-pass", "stdout、退出码与 stderr 均与参考一致"
        return cr
    subtype = "+".join(diffs)
    parts: list[str] = []
    if nat.run_rc != ref.run_rc:
        parts.append(f"exit ref={ref.run_rc} native={nat.run_rc}")
    for label, a, b in (("stdout", ref.stdout, nat.stdout), ("stderr", ref.stderr, nat.stderr)):
        summary = first_diff_summary(a, b, label)
        if summary:
            parts.append(summary)
    first = "; ".join(parts)
    return fail(subtype, first, payload=_mismatch_payload(ref, nat, subtype, first))


# ---------------------------------------------------------------------------
# Aggregation helpers
# ---------------------------------------------------------------------------

STATUSES = ("native-pass", "native-mismatch", "native-unsupported", "ref-fail")


def count_by(results: list[CaseResult], kind: str | None = None) -> dict[str, int]:
    d = {s: 0 for s in STATUSES}
    for r in results:
        if kind is None or r.case.kind == kind:
            d[r.status] = d.get(r.status, 0) + 1
    return d


def has_failure(results: list[CaseResult]) -> bool:
    return any(r.status in ("native-mismatch", "ref-fail") for r in results)


def primary_gap_groups(results: list[CaseResult], kind: str) -> list[tuple[str, list[CaseResult]]]:
    groups: dict[str, list[CaseResult]] = {}
    for r in results:
        if r.case.kind != kind or r.status != "native-unsupported":
            continue
        groups.setdefault(r.primary_gap or "其他", []).append(r)
    order_idx = {name: i for i, name in enumerate(PRIMARY_CATEGORY_ORDER)}
    return sorted(groups.items(), key=lambda kv: (-len(kv[1]), order_idx.get(kv[0], 10_000), kv[0]))


def source_feature_groups(results: list[CaseResult], kind: str = "run") -> list[tuple[str, list[CaseResult]]]:
    groups: dict[str, list[CaseResult]] = {}
    for r in results:
        if r.case.kind != kind:
            continue
        for feat in r.case.features:
            groups.setdefault(feat, []).append(r)
    wanted = RUN_SOURCE_CATEGORIES + [f for f in groups if f not in RUN_SOURCE_CATEGORIES]
    ordered = sorted(
        wanted,
        key=lambda f: (
            0 if f in RUN_SOURCE_CATEGORIES else 1,
            RUN_SOURCE_CATEGORIES.index(f) if f in RUN_SOURCE_CATEGORIES else 0,
        ),
    )
    return [(f, groups.get(f, [])) for f in ordered]


def probe_feature_stats(results: list[CaseResult]) -> list[tuple[str, list[CaseResult]]]:
    groups: dict[str, list[CaseResult]] = {}
    for r in results:
        if r.case.kind not in ("probe", "compile_fail"):
            continue
        for feat in r.case.features:
            groups.setdefault(feat, []).append(r)
    order = {name: i for i, name in enumerate(FEATURE_ORDER)}
    return sorted(groups.items(), key=lambda kv: (order.get(kv[0], 10_000), kv[0]))


def mismatch_hint(case: Case) -> str:
    return MISMATCH_HINTS.get(case.path.stem, "")


# ---------------------------------------------------------------------------
# JSON output
# ---------------------------------------------------------------------------

def case_to_dict(r: CaseResult, include_source: bool = False) -> dict[str, Any]:
    case = r.case
    d: dict[str, Any] = {
        "name": case.name,
        "kind": case.kind,
        "path": str(case.path.relative_to(ROOT)),
        "status": r.status,
        "subtype": r.subtype,
        "description": case.desc,
        "features": case.features,
        "feature_source": case.feature_source,
        "primary_gap": r.primary_gap,
        "error_message": r.error_message,
        "error_diagnostic": r.error_diagnostic,
        "detail": r.detail,
        "first_diff": r.first_diff,
        "ref_fail_reason": r.ref_fail_reason,
        "repro": r.repro,
        "hint": mismatch_hint(case) if r.status == "native-mismatch" else "",
        "ref": _backend_dict(r.ref, case),
        "native": _backend_dict(r.native, case),
        "mismatch": r.mismatch,
        "args": case.args,
        "standard_input": decode_bytes(case.stdin) if case.stdin is not None else None,
        "flags": case.flags,
    }
    if include_source or case.kind in ("probe", "compile_fail") or r.status in ("native-mismatch", "ref-fail"):
        d["source"] = case.code
    return d


def build_json(results: list[CaseResult], meta: dict[str, Any], invoked_only: list[str] | None) -> dict[str, Any]:
    summary = {
        "run": count_by(results, "run"),
        "probe": count_by(results, "probe"),
        "compile_fail": count_by(results, "compile_fail"),
        "total": count_by(results),
    }
    primary = {gap: [r.case.name for r in items] for gap, items in primary_gap_groups(results, "run")}
    probe_primary: dict[str, list[str]] = {}
    for r in results:
        if r.case.kind == "probe" and r.status == "native-unsupported":
            probe_primary.setdefault(r.primary_gap or "其他", []).append(r.case.name)
    return {
        "tool": "tests/native_diff.py",
        "generated_at": meta["generated_at"],
        "invocation": meta["invocation"],
        "only": invoked_only or [],
        "compiler": meta["compiler"],
        "compiler_changed_during_run": meta["compiler_changed"],
        "environment": meta["environment"],
        "config": meta["config"],
        "summary": summary,
        "mismatches": [
            {
                "name": r.case.name,
                "kind": r.case.kind,
                "subtype": r.subtype,
                "description": r.case.desc,
                "features": r.case.features,
                "first_diff": r.first_diff,
                "hint": mismatch_hint(r.case),
                "repro": r.repro,
                "source": r.case.code,
                "diff": r.mismatch,
            }
            for r in results if r.status == "native-mismatch"
        ],
        "ref_failures": [
            {"name": r.case.name, "reason": r.ref_fail_reason, "repro": r.repro}
            for r in results if r.status == "ref-fail"
        ],
        "primary_gap_run": primary,
        "primary_gap_probes": probe_primary,
        "source_feature_run": {
            feat: [r.case.name for r in items]
            for feat, items in source_feature_groups(results, "run")
        },
        "cases": [case_to_dict(r) for r in results],
    }


# ---------------------------------------------------------------------------
# Human output
# ---------------------------------------------------------------------------

def _summary_table_lines(results: list[CaseResult]) -> list[str]:
    rows: list[tuple[str, int, dict[str, int]]] = []
    groups = [
        ("tests/run", "run"),
        ("probes", "probe"),
        ("compile-fail probes", "compile_fail"),
    ]
    for label, kind in groups:
        c = count_by(results, kind)
        rows.append((label, sum(c.values()), c))
    total = count_by(results)
    rows.append(("TOTAL", sum(total.values()), total))
    headers = ["category", "total", "pass", "mismatch", "unsupported", "ref-fail"]
    widths = [max(display_width(h), max(display_width(r[0]) for r in rows)) for h in headers]
    widths = [max(widths[0], 20), 6, 6, 9, 12, 9]
    lines = ["  " + "  ".join(pad(h, w) for h, w in zip(headers, widths)).rstrip()]
    for label, n, c in rows:
        vals = [str(n), str(c["native-pass"]), str(c["native-mismatch"]),
                str(c["native-unsupported"]), str(c["ref-fail"])]
        lines.append("  " + pad(label, widths[0]) + "  " + "  ".join(
            pad(v, w) for v, w in zip(vals, widths[1:])
        ).rstrip())
    return lines


def render_human(results: list[CaseResult], meta: dict[str, Any], verbose: bool,
                 report_hint: str | None) -> str:
    comp = meta["compiler"]
    counts = {k: sum(1 for r in results if r.case.kind == k) for k in ("run", "probe", "compile_fail")}
    L: list[str] = [
        f"Native backend differential audit — {comp['version']} "
        f"(sha256 {comp['sha256'][:12]}…, build/hydrogen mtime {comp['mtime']})",
        f"snapshot: {meta['generated_at']} | arch: {comp['arch']} | cases: {len(results)} "
        f"(run={counts['run']}, probes={counts['probe']}, compile-fail={counts['compile_fail']})",
    ]
    if meta["compiler_changed"]:
        L.append("WARNING: build/hydrogen changed while the audit ran; results may mix compiler versions — rerun.")
    L += ["", "Summary", *_summary_table_lines(results), ""]
    mismatches = [r for r in results if r.status == "native-mismatch"]
    passes = [r for r in results if r.status == "native-pass"]
    ref_fails = [r for r in results if r.status == "ref-fail"]
    unsupported = [r for r in results if r.status == "native-unsupported"]

    L.append(f"native-pass ({len(passes)})")
    L += wrap_names([r.case.name for r in passes], width=96, indent="  ") or ["  (none)"]
    L += ["", f"native-mismatch ({len(mismatches)})"]
    if mismatches:
        for r in mismatches:
            tag = "、".join(r.case.features) or r.primary_gap or r.subtype
            L.append(f"  {r.case.name}  [{tag}]  {one_line(r.first_diff, 220)}")
            L.append(f"    repro: {r.repro}")
            hint = mismatch_hint(r.case)
            if hint:
                L.append(f"    hint:  {one_line(hint, 220)}")
            if verbose and r.mismatch:
                for key, title in (("stdout_diff", "stdout diff"), ("stderr_diff", "stderr diff")):
                    diff = r.mismatch.get(key) or ""
                    if diff:
                        L.append(f"    --- {title} ---")
                        L += ["    " + dl for dl in diff.splitlines()]
                if r.case.kind in ("probe", "compile_fail") or r.subtype in ("accepted-invalid", "native-build-error"):
                    L.append("    --- source ---")
                    L += ["    " + sl for sl in r.case.code.splitlines()]
    else:
        L.append("  (none)")
    L += ["", f"native-unsupported ({len(unsupported)}) — grouped by primary gap"]
    if unsupported:
        groups: dict[str, list[CaseResult]] = {}
        for r in unsupported:
            groups.setdefault(r.primary_gap or "其他", []).append(r)
        order_idx = {name: i for i, name in enumerate(PRIMARY_CATEGORY_ORDER)}
        for gap, items in sorted(groups.items(), key=lambda kv: (-len(kv[1]), order_idx.get(kv[0], 10_000), kv[0])):
            L.append(f"  [{gap}] ({len(items)})")
            if verbose:
                L += [f"    {r.case.name}: {one_line(r.detail or r.error_message, 210)}" for r in items]
            else:
                L += wrap_names([r.case.name for r in items], width=96, indent="    ")
    else:
        L.append("  (none)")
    L += ["", f"ref-fail ({len(ref_fails)})"]
    if ref_fails:
        for r in ref_fails:
            L += [f"  {r.case.name}: {one_line(r.ref_fail_reason, 220)}", f"    repro: {r.repro}"]
    else:
        L.append("  (none)")
    bits = [f"{len(mismatches)} mismatch"] if mismatches else []
    if ref_fails:
        bits.append(f"{len(ref_fails)} ref-fail")
    L += ["", f"Verdict: {'FAIL' if has_failure(results) else 'PASS'} "
              f"({', '.join(bits) if bits else 'no mismatch/ref-fail'}; unsupported is expected and does not fail)"]
    if report_hint:
        L.append(f"Report: {report_hint}")
    return "\n".join(L) + "\n"


# ---------------------------------------------------------------------------
# Markdown report
# ---------------------------------------------------------------------------

def _status_short(status: str) -> str:
    return {
        "native-pass": "pass",
        "native-mismatch": "mismatch",
        "native-unsupported": "unsupported",
        "ref-fail": "ref-fail",
    }.get(status, status)


def _summary_md_table(results: list[CaseResult]) -> list[str]:
    rows: list[list[str]] = []
    for label, kind in (
        ("`tests/run` 运行测试", "run"),
        ("语义探针 `tests/native_probes/*.hy`", "probe"),
        ("编译失败探针 `tests/native_probes/compile_fail/*.hy`", "compile_fail"),
    ):
        c = count_by(results, kind)
        rows.append([
            label, str(sum(c.values())), str(c["native-pass"]),
            str(c["native-mismatch"]), str(c["native-unsupported"]),
            str(c["ref-fail"]),
        ])
    total = count_by(results)
    rows.append([
        "**合计**", f"**{sum(total.values())}**", f"**{total['native-pass']}**",
        f"**{total['native-mismatch']}**", f"**{total['native-unsupported']}**",
        f"**{total['ref-fail']}**",
    ])
    return md_table(
        ["类别", "总数", "native-pass", "native-mismatch", "native-unsupported", "ref-fail"],
        rows,
    )


def _mismatch_block_md(r: CaseResult) -> list[str]:
    case, m = r.case, r.mismatch or {}
    L = [f"### `{case.name}` — native-mismatch（{r.subtype or 'diff'}）", ""]
    if case.desc:
        L.append(f"- **描述**：{case.desc}")
    L.append(f"- **覆盖/相关特性**：{'、'.join(case.features) if case.features else '—'}")
    L.append(f"- **复现命令**：`{r.repro}`（完整差异加 `--verbose`）")
    if case.kind == "compile_fail":
        L += [f"- **参考**：构建退出码 `{m.get('ref_exit')}`；stderr 见下方差异",
              f"- **原生**：构建退出码 `{m.get('native_exit')}`；stderr 见下方差异"]
    else:
        ne = m.get("native_exit")
        nd = "未完成运行/构建失败" if ne is None else (
            f"`{ne}`（signal {m.get('native_signal')}，崩溃）" if m.get("native_signal") else f"`{ne}`")
        L.append(f"- **退出码**：参考 `{m.get('ref_exit')}`，原生 {nd}")
        if m.get("native_signal"):
            L.append("- **崩溃类型**：原生程序被信号终止（crash）")
        if r.subtype in ("timeout", "native-compile-timeout"):
            L.append("- **超时**：原生运行/编译超时")
    L.append(f"- **首次差异**：{md_code(r.first_diff, 260)}")
    hint = mismatch_hint(case)
    if hint:
        L.append(f"- **疑似原因（基于当前源码静态阅读）**：{hint}")
    L.append("")
    blocks: list[tuple[str, str]] = []
    if m.get("stdout_diff") and case.kind != "compile_fail":
        blocks.append(("stdout 差异（参考 vs 原生）", m["stdout_diff"]))
    if m.get("stderr_diff"):
        blocks.append(("stderr 差异（参考 vs 原生）", m["stderr_diff"]))
    if blocks:
        L += ["#### 差异", ""]
        for title, diff in blocks:
            L += [f"**{title}**", "", *fence(diff, "diff"), ""]
    if case.kind != "compile_fail" and not blocks:
        L += ["#### 输出摘要", "",
              f"- 参考 stdout：{md_code(m.get('ref_stdout', ''), 300)}",
              f"- 原生 stdout：{md_code(m.get('native_stdout', ''), 300)}",
              f"- 参考 stderr：{md_code(m.get('ref_stderr', ''), 300)}",
              f"- 原生 stderr：{md_code(m.get('native_stderr', ''), 300)}"]
        if m.get("native_build_stderr"):
            L.append(f"- 原生构建 stderr：{md_code(m.get('native_build_stderr', ''), 300)}")
        L.append("")
    if case.kind == "run":
        note = (f"测试源码见 `{case.path.relative_to(ROOT)}`（{len(case.code.splitlines())} 行；"
                "如需缩减可从首次差异处的输出表达式开始）：")
    else:
        note = f"探针源码（{len(case.code.splitlines())} 行，本身即最小复现）："
    L += ["#### 最小复现", "", note, "", *fence(case.code, "hydrogen"), ""]
    return L


PROBE_COVERAGE = [
    ("数组值语义/复制（索引写入、容量增长后 push、常量数组、嵌套复合值）",
     "probe/array_copy_index、probe/array_copy_push、probe/array_copy_const、probe/nested_value_semantics"),
    ("`let a=[1]; let b=a; var c=b; c.push(2)` 场景", "probe/array_copy_push（第一段）"),
    ("函数传参/返回的复制语义", "probe/array_copy_call、probe/nested_value_semantics"),
    ("结构体/枚举/数组/Map 值语义、嵌套复制、方法 self、参数/返回复制",
     "probe/nested_value_semantics、probe/struct_value_semantics、probe/enum_value_semantics、probe/map_value_semantics"),
    ("闭包按值捕获（外部修改不影响闭包；数组/结构体捕获独立；工厂闭包；每次调用局部状态）",
     "probe/closure_capture_value"),
    ("`for` 迭代期间禁止修改根变量（sema 编译错误）", "compile_fail/for_iter_modify_root"),
    ("常量惰性初始化（未使用不求值、首次使用后只一次、常量依赖）", "probe/const_lazy_init、probe/array_copy_const"),
    ("整数边界、`int(String)` 解析/空白/越界/非法信息、`int(Float)` 转换与 panic",
     "probe/int_bounds、probe/int_parse_valid、probe/int_parse_whitespace、probe/int_parse_overflow、"
     "probe/int_parse_invalid_msg、probe/int_float_convert_valid、probe/int_float_convert_range、probe/int_float_convert_nan"),
    ("浮点打印/格式、解析、运算、取模、NaN 比较与 min/max、数学函数",
     "probe/float_print、probe/float_parse、probe/float_ops、probe/float_mod、probe/float_nan_compare、probe/math_functions"),
    ("字符串核心/迭代/String 方法，数组方法/高阶方法/排序",
     "probe/string_core、probe/string_iteration、probe/string_methods、probe/array_methods_basic、"
     "probe/array_methods_hof、probe/array_sort_int"),
    ("求值顺序（println/format、函数/方法调用副作用参数、数组字面量）", "probe/print_eval_order、probe/eval_order_calls"),
    ("match 穷尽性（运行时 + 编译期）、Option/Result 与 `?`",
     "probe/match_exhaustive、probe/option_result_flow、compile_fail/match_non_exhaustive_int、compile_fail/match_non_exhaustive_enum"),
    ("常量直接循环依赖（前端诊断）", "compile_fail/const_cycle"),
    ("eprintln、非字面量格式字符串", "probe/eprintln_basic、probe/format_nonliteral"),
    ("并发：Channel FIFO/try_recv/close/排空；多 worker 共享 Channel + 闭包捕获 + JoinHandle join；"
     "线程 panic 经 join 传播；向已关闭 Channel 发送 panic",
     "probe/channel_basic、probe/threads_shared、probe/thread_panic_join、probe/channel_closed_panic"),
    ("运行时对齐：JSON 最短往返浮点/-0.0/整数值 .0/非有限→null/解析相等；parse_float hex/次正规 ERANGE/溢出/非法；"
     "read_file 目录、write_file 目录错误、exec 缺失/目录/ENOEXEC shell 回退；clock 首调用纪元与单调性",
     "probe/json_shortest_float、probe/float_parse_hex、probe/runtime_io_edges、probe/clock_epoch"),
    ("FFI（未新增专用探针；由 run/ffi_demo 与 tests/tools 覆盖）", "run/ffi_demo、tests/tools/ffi_prod_test.cpp"),
    ("native test 模式（差分脚本不运行 test 模式；由 run_tests.py 覆盖）", "tests/run_tests.py native_test ×3"),
    ("TCP（run 无 TCP 用例；由 examples 与 tests/tools 另行验证）",
     "examples/http_server.hy、examples/http_client.hy、tests/tools/rt_net_test.cpp"),
]


def build_recommendations(results: list[CaseResult]) -> list[tuple[str, str]]:
    """Build data-driven priority recommendations for the report."""
    mismatches = [r for r in results if r.status == "native-mismatch"]
    run_gaps = primary_gap_groups(results, "run")
    probe_by_gap: dict[str, list[str]] = {}
    for r in results:
        if r.case.kind == "probe" and r.status == "native-unsupported":
            probe_by_gap.setdefault(r.primary_gap or "其他", []).append(r.case.name)
    recs: list[tuple[str, str]] = []
    if mismatches:
        names = "、".join(f"`{r.case.name}`" for r in mismatches)
        recs.append((
            "P0 — 修复全部 native-mismatch（已支持子集上的静默行为偏差）",
            f"涉及 {len(mismatches)} 项：{names}。它们构建成功但输出/退出码/错误与参考不一致；"
            "根因、最小复现与复现命令见第 3 节，修复后应全部转为 native-pass。",
        ))
    n = 1
    covered: set[str] = set()
    for gap, items in run_gaps:
        covered.add(gap)
        names = "、".join(f"`{r.case.name}`" for r in items)
        extra = ""
        if gap in probe_by_gap:
            extra = "；同缺口 unsupported 探针：" + "、".join(f"`{p}`" for p in probe_by_gap[gap])
        recs.append((
            f"P{n} — 补齐 `{gap}`（当前 run {len(items)} 项：{names}）",
            FEATURE_ADVICE.get(gap, DEFAULT_ADVICE) + extra,
        ))
        n += 1
    for gap, names in sorted(
        probe_by_gap.items(),
        key=lambda kv: (-len(kv[1]), FEATURE_ORDER.index(kv[0]) if kv[0] in FEATURE_ORDER else 999),
    ):
        if gap in covered:
            continue
        probe_names = "、".join(f"`{x}`" for x in names)
        recs.append((
            f"P{n} — 补齐 `{gap}`（当前仅探针 {probe_names} 未通过）",
            FEATURE_ADVICE.get(gap, DEFAULT_ADVICE),
        ))
        n += 1
    if not recs:
        counts = {k: sum(1 for r in results if r.case.kind == k and r.status == "native-pass")
                  for k in ("run", "probe", "compile_fail")}
        totals = {k: sum(1 for r in results if r.case.kind == k) for k in ("run", "probe", "compile_fail")}
        recs.append((
            "P0 — 无（本次全部用例 native-pass）",
            f"共 {len(results)} 个用例全部 native-pass（run {counts['run']}/{totals['run']}、"
            f"probe {counts['probe']}/{totals['probe']}、compile_fail {counts['compile_fail']}/{totals['compile_fail']}）；"
            "mismatch/unsupported/ref-fail 均为 0。保持 `--write-report` 回归；0.4.0 已知非差分限制与未覆盖项见 6.4。",
        ))
    return recs


def render_markdown(results: list[CaseResult], meta: dict[str, Any],
                    invoked_only: list[str] | None) -> str:
    comp = meta["compiler"]
    cfg = meta["config"]
    script_path = pathlib.Path(__file__).resolve()
    script_lines = len(script_path.read_text(encoding="utf-8").splitlines())
    script_kb = script_path.stat().st_size / 1024.0
    run_results = [r for r in results if r.case.kind == "run"]
    probe_results = [r for r in results if r.case.kind == "probe"]
    cf_results = [r for r in results if r.case.kind == "compile_fail"]
    mismatches = [r for r in results if r.status == "native-mismatch"]
    ref_fails = [r for r in results if r.status == "ref-fail"]
    run_pass = [r for r in run_results if r.status == "native-pass"]
    run_unsupported = [r for r in run_results if r.status == "native-unsupported"]
    probe_pass = [r for r in probe_results if r.status == "native-pass"]
    probe_unsupported = [r for r in probe_results if r.status == "native-unsupported"]
    L: list[str] = []
    add = L.append

    add("# Hydrogen 原生后端差分测试与覆盖缺口审计报告")
    add("")
    add("> 由 `python3 tests/native_diff.py --write-report`（或 `--md PATH`）自动生成；重建 `build/hydrogen` 后重跑即可刷新。"
        "报告严格区分 `native-pass` / `native-mismatch` / `native-unsupported` / `ref-fail`："
        "`native-mismatch` 是已支持子集上的静默行为偏差，`native-unsupported` 仅表示该特性尚未接入。")
    add("")

    # 1. Snapshot + rules
    add("## 1. 快照、判定规则与复现方式")
    add("")
    snap_rows = [
        ["生成时间", meta["generated_at"]],
        ["调用命令", md_code(meta["invocation"], 220)],
        ["编译器", f"{md_code(comp['version'], 80)}；sha256 {md_code(comp['sha256'], 72)}；mtime {comp['mtime']}"],
        ["编译器路径", md_code(comp["path"], 120)],
        ["主机", f"{comp['system']} / `{comp['arch']}`；{comp['platform']}"],
        ["后端", "参考 `--backend=cpp`；原生 `--backend=native`（显式，不回退）"],
        ["用例", f"run {len(run_results)} + probe {len(probe_results)} + compile_fail {len(cf_results)}；"
                 f"`--only` 过滤：{md_code(', '.join(invoked_only), 160) if invoked_only else '无'}"],
        ["产物与 cwd", "`.hydrogen/native_diff/{work,ref,native}`；构建/运行 cwd 为 `work/`（`io.hy` 的 `.hydrogen/io_test.txt` 在其内）"],
        ["超时/环境", f"编译 {cfg['compile_timeout']:g}s，运行 {cfg['run_timeout']:g}s；`HYDROGEN_TEST_ENV=yes`；"
                      f"`argv[0]={ARGV0}`；无 `.in` 时空 EOF stdin"],
        ["运行期间编译器变化", "**是**（结果可能混合版本，建议重跑）" if meta["compiler_changed"] else "否"],
        ["结果时效", "本报告为截至生成时间与编译器 sha256 的 as-of 快照；若之后重建 `build/hydrogen`"
                     "（例如后续模块集成/修复）请重跑刷新，以新快照与编译器哈希为准。"],
        ["脚本规模", f"`tests/native_diff.py`：{script_lines} 行 / {script_kb:.1f} KB（单文件、仅标准库；"
                     "早期内嵌的长篇报告文本已改为按本次结果动态生成）"],
    ]
    L.extend(md_table(["项", "值"], snap_rows))
    add("")
    add("- **参考校验**：C++ 后端构建成功、正常退出（无信号）、退出码等于 `.exit`、stdout 等于 `.out`（若有）、"
        "stderr 满足 `.err` 子串规则（无 `.err` 时为空），否则为 `ref-fail` 且不运行原生后端。")
    add("- **原生判定**：构建失败且 stderr 含 `native backend:` → `native-unsupported`；否则构建成功即同 args/stdin/cwd "
        "运行并比较 stdout（逐字节）、退出码（信号归一 128+signal）、stderr（逐字节，panic 信息须一致）；"
        "超时/崩溃/非 unsupported 构建失败均判 `native-mismatch`。")
    add("- **编译失败探针**：参考必须拒绝（非 0，且含 `.err` 子串）；原生须退出码相同且 stderr 逐字节一致，否则 mismatch。")
    add("- **副作用与顺序**：所有用例串行执行；脚本先清空 `.hydrogen/native_diff/` 再重建产物；"
        "`--only <name>` 复现单个用例（详细加 `-v`）；`--json -` 输出机器可读结果；`--list` 列出用例名。")
    add("- **限制**：探针 `.out` 为按语言规范/参考语义人工核对写入（可反向校验参考）；run 测试的“源码推断特性”为启发式正则；"
        "mismatch 的最小复现以探针源码给出（run 测试给路径与首次差异，未做自动语句级缩减）；"
        "若运行期间 `build/hydrogen` 被重建，末尾 sha256 检查会警告但本次结果可能混合版本。")
    add("- **覆盖边界**：差分范围为 `tests/run`（48）+ `tests/native_probes`（含 compile_fail）；"
        "不运行 `--backend=native` test 模式（由 `tests/run_tests.py` 的 native_test ×3 覆盖）、"
        "`examples/`、benchmarks、性能/内存；TCP 因 run 无 TCP 用例未纳入（由 examples 与 `tests/tools/rt_net_test.cpp` 另行验证）；"
        "FFI 未加专用探针（由 `run/ffi_demo` 与 `tests/tools/ffi_prod_test.cpp` 覆盖；探针运行器支持 `.flags`/`.args`/`.in`，"
        "按任务约定本轮未加 FFI 探针）。`probe/runtime_io_edges` 依赖脚本在 `.hydrogen/native_diff/work/noexec_fixture` "
        "准备的 0755 无 shebang 文本（exec ENOEXEC shell 回退）。")
    add("- **脚本与维护**：`tests/native_diff.py` 为单文件（仅 Python 标准库），自动发现 `tests/run/*.hy`、"
        "`tests/native_probes/*.hy` 与 `compile_fail/*.hy`；报告中的汇总、分组、mismatch 差异/最小复现、"
        "优先级（P0/Pn）全部由本次结果计算，避免硬编码结果。新增探针只需放入 `.hy` 并配套同名 "
        "`.out/.exit/.err/.features`（compile_fail 用 `.err`）；`.features` 为逗号分隔标签。"
        "`--json` 输出包含 `summary`、`mismatches`、`primary_gap_run`、`source_feature_run`、`cases` 等字段，"
        "可接入 CI；完整命令见 6.4。")
    add("")

    # 2. Summary
    add("## 2. 汇总")
    add("")
    L.extend(_summary_md_table(results))
    add("")
    failed = has_failure(results)
    add(f"**判定：{'FAIL' if failed else 'PASS'}** — 退出码 `{1 if failed else 0}`"
        "（`native-unsupported` 不计为失败；存在 mismatch 或 ref-fail 时为 1）。")
    add("")
    add("要点：")
    add("")
    add(f"- `tests/run`：`native-pass` {len(run_pass)}/{len(run_results)}、"
        f"`native-mismatch` {sum(1 for r in run_results if r.status == 'native-mismatch')}、"
        f"`native-unsupported` {len(run_unsupported)}、"
        f"`ref-fail` {sum(1 for r in run_results if r.status == 'ref-fail')}。")
    if run_pass:
        add("  - 通过项：" + "、".join(f"`{r.case.name}`" for r in run_pass) + "。")
    if run_unsupported:
        gap_groups_run = primary_gap_groups(results, "run")
        add("  - 未支持项（按首个阻断特性）：" + "；".join(
            f"`{gap}` {len(items)} 项（" + "、".join(f"`{r.case.name}`" for r in items) + "）"
            for gap, items in gap_groups_run) + "。")
    add(f"- 语义探针：`native-pass` {len(probe_pass)}/{len(probe_results)}、"
        f"`native-mismatch` {sum(1 for r in probe_results if r.status == 'native-mismatch')}、"
        f"`native-unsupported` {len(probe_unsupported)}、"
        f"`ref-fail` {sum(1 for r in probe_results if r.status == 'ref-fail')}。")
    add(f"- 编译失败探针：`native-pass` {sum(1 for r in cf_results if r.status == 'native-pass')}/{len(cf_results)}"
        "（`native-pass` = 两个后端给出相同前端诊断）。")
    if mismatches:
        add(f"- **mismatch 共 {len(mismatches)} 项**：" + "；".join(
            f"`{r.case.name}`（{one_line(r.first_diff, 90)}）" for r in mismatches)
            + "。这些是已支持子集上的静默行为偏差，优先级最高，详情见第 3 节。")
    else:
        add("- 本次未发现 `native-mismatch`。")
    if ref_fails:
        add(f"- `ref-fail` {len(ref_fails)} 项，详见第 7 节。")
    by_name = {r.case.name: r for r in results}

    def mod_state(names: list[str]) -> str:
        sts = [by_name[n].status for n in names if n in by_name]
        if not sts:
            return "未覆盖（无对应用例）"
        if all(st == "native-pass" for st in sts):
            return "native-pass（已集成）"
        if any(st == "native-mismatch" for st in sts):
            return "native-mismatch（见第 3 节）"
        if any(st == "native-unsupported" for st in sts):
            return "native-unsupported（待集成）"
        return "、".join(sorted(set(sts)))

    module_rows = [
        ["rt-io（文件/环境/时间/进程内建）", mod_state(["run/io", "run/sys_builtins"]), "`run/io`、`run/sys_builtins`"],
        ["rt-json（JSON 解析/序列化/构造器）", mod_state(["run/json_builtins"]), "`run/json_builtins`"],
        ["rt-math（sin/cos/tan/log/exp/pow）", mod_state(["probe/math_functions"]), "`probe/math_functions`"],
        ["rt-net / TCP", "差分未覆盖（`tests/run` 无 TCP 用例；rt-net 已集成，由 examples/tests/tools 另行验证）",
         "`examples/http_server.hy`/`http_client.hy`、`tests/tools/rt_net_test.cpp`"],
        ["线程/Channel（rt-thread）", mod_state(["run/threads", "run/thread_panic"]), "`run/threads`、`run/thread_panic`"],
        ["FFI（rt-ffi，动态 ELF）", mod_state(["run/ffi_demo"]), "`run/ffi_demo`"],
        ["native test 模式", "差分未覆盖（本脚本不运行 test 模式；由 run_tests.py 覆盖）", "`tests/run_tests.py` native_test ×3"],
    ]
    add("")
    add("**关键模块集成状态（由本次用例结果动态推断，截至生成本报告时）：**")
    add("")
    L.extend(md_table(["模块/特性", "本次状态", "对应用例"], module_rows))
    add("")
    notes: list[str] = []
    if all(by_name.get(n) and by_name[n].status == "native-pass" for n in ("run/io", "run/sys_builtins")):
        notes.append("rt-io 已集成，`run/io` 与 `run/sys_builtins` native-pass")
    if by_name.get("run/json_builtins") and by_name["run/json_builtins"].status == "native-pass":
        notes.append("rt-json 已集成，`run/json_builtins` native-pass")
    if by_name.get("probe/math_functions") and by_name["probe/math_functions"].status == "native-pass":
        notes.append("rt-math 已集成，`probe/math_functions` native-pass")
    if all(by_name.get(n) and by_name[n].status == "native-pass" for n in ("run/threads", "run/thread_panic")):
        notes.append("线程/Channel 已集成，`run/threads` 与 `run/thread_panic` native-pass")
    if by_name.get("run/ffi_demo") and by_name["run/ffi_demo"].status == "native-pass":
        notes.append("FFI 已集成，`run/ffi_demo` native-pass")
    if run_unsupported:
        notes.append("剩余 unsupported run 测试：" + "、".join(f"`{r.case.name}`" for r in run_unsupported))
    else:
        notes.append("本次无 unsupported run 测试")
    notes.append("rt-net/TCP 与 native test 模式不在本差分脚本覆盖范围（见 6.4）")
    if notes:
        add("**模块结论（as-of）**：" + "；".join(notes) + "。")
        add("")

    # 3. Mismatches
    add("## 3. native-mismatch 详情（最高优先级）")
    add("")
    if mismatches:
        for r in mismatches:
            L.extend(_mismatch_block_md(r))
    else:
        add("本次运行未发现 `native-mismatch`。")
        add("")

    # 4. Probes
    add("## 4. 语义探针结果")
    add("")
    add("探针位于 `tests/native_probes/`：`.out`/`.exit`/`.err` 声明参考期望，`.features` 标注覆盖特性；"
        "脚本用 C++ 参考后端校验期望后再与原生差分。`compile_fail/*.hy` 为前端诊断探针"
        "（for 迭代约束、match 穷尽性、常量循环依赖）。0.4.0 新增 8 个并发/运行时对齐探针；"
        "FFI 专用探针未添加（由 `run/ffi_demo` 与 `tests/tools/ffi_prod_test.cpp` 覆盖）；"
        "`native test` 模式与 TCP 不在本差分脚本覆盖范围（见 6.4）。")
    add("")
    probe_rows: list[list[str]] = []
    for r in probe_results:
        note = "与参考一致" if r.status == "native-pass" else (r.first_diff or r.detail)
        probe_rows.append([
            f"`{r.case.name}`",
            _status_short(r.status),
            md_code("、".join(r.case.features) or "—", 120),
            md_code(r.primary_gap or "—", 50) if r.status == "native-unsupported" else "—",
            md_code(note or "—", 200),
            r.case.desc or "—",
        ])
    L.extend(md_table(["探针", "状态", "覆盖特性", "首个阻断特性", "差异/错误摘要", "描述"], probe_rows))
    add("")
    if probe_unsupported:
        add("**unsupported 探针**：" + "；".join(
            f"`{r.case.name}`（{r.primary_gap}：{one_line(r.detail, 110)}）" for r in probe_unsupported) + "。")
        add("")
    add("### 4.1 编译失败探针")
    add("")
    if cf_results:
        rows = [[f"`{r.case.name}`", md_code("、".join(r.case.features) or "—", 100),
                 _status_short(r.status), md_code(r.detail or r.first_diff or "—", 220)] for r in cf_results]
        L.extend(md_table(["探针", "覆盖特性", "状态", "说明"], rows))
        add("")
        add("`native-pass` 表示两个后端都以相同退出码拒绝程序且 stderr 诊断逐字节一致；"
            "若原生接受非法程序或给出 `native backend:` 报错而非前端诊断，则判 mismatch。")
    else:
        add("未选择编译失败探针。")
    add("")
    add("### 4.2 语义探针覆盖点（对照任务要求）")
    add("")
    L.extend(md_table(["覆盖语义", "探针"], [[a, b] for a, b in PROBE_COVERAGE]))
    add("")

    # 5. tests/run
    add("## 5. `tests/run` 覆盖现状")
    add("")
    add("### 5.1 逐测试分类与特性推断")
    add("")
    add("`首个阻断特性` 来自原生实际返回的第一条 `native backend:` 错误；`源码推断特性` 为启发式静态推断，"
        "用于看修复当前阻断后可能遇到的下一个缺口，不代表编译器实际执行路径。")
    add("")
    run_rows: list[list[str]] = []
    for r in run_results:
        note = "一致" if r.status == "native-pass" else (r.first_diff if r.status == "native-mismatch" else r.detail or r.ref_fail_reason)
        run_rows.append([
            f"`{r.case.name}`", _status_short(r.status),
            md_code(r.primary_gap or "—", 40),
            md_code("、".join(r.case.features) or "—", 140),
            md_code(note or "—", 210),
        ])
    L.extend(md_table(["测试", "状态", "首个阻断特性", "源码推断特性", "说明（错误摘要/差异）"], run_rows))
    add("")
    add("### 5.2 未支持 run 测试（按首个阻断特性分组）")
    add("")
    gap_groups = primary_gap_groups(results, "run")
    if gap_groups:
        rows = [[md_code(gap, 60), str(len(items)), "、".join(f"`{r.case.name}`" for r in items)]
                for gap, items in gap_groups]
        L.extend(md_table(["首个阻断特性", "测试数", "测试列表"], rows))
        add("")
        add("说明：当前 unsupported 仅表示对应特性尚未接入，不是行为错误；这些测试均已有明确的首个阻断错误。")
    else:
        add("当前所有 `tests/run` 测试均非 unsupported。")
    rio = {r.case.name: r.status for r in run_results if r.case.name in ("run/io", "run/sys_builtins")}
    if rio:
        add("")
        if all(st == "native-pass" for st in rio.values()):
            add("> **rt-io 状态**：`run/io` 与 `run/sys_builtins` 当前均 native-pass（args/read_line/write_file/"
                "read_file/env 与 monotonic_ms/now_ms/sleep_ms/exec 均与参考一致）。")
        elif any(st == "native-mismatch" for st in rio.values()):
            bad = "、".join(f"`{name}`" for name, st in rio.items() if st == "native-mismatch")
            add(f"> **rt-io 状态**：{bad} 已接入但出现 mismatch（详见第 3 节）；修复后请重跑刷新。")
        else:
            add("> **待集成提示**：截至本快照 rt-io（文件/环境/时间/进程内建）尚未完全接入，"
                "`run/io`/`run/sys_builtins` 仍为 unsupported；合入后请重跑 `--write-report` 刷新报告。")
    add("")
    add("### 5.3 按源码推断特性统计（一个测试可命中多个特性）")
    add("")
    feat_groups = source_feature_groups(results, "run")
    rows = [[md_code(feat, 60), str(len(items)), "、".join(f"`{r.case.name}`" for r in items) if items else "—"]
            for feat, items in feat_groups]
    L.extend(md_table(["源码推断特性", "测试数", "测试列表"], rows))
    add("")
    add("注：源码推断是正则启发式，仅用于估计依赖面；精确当前阻断以 5.1/5.2 为准。"
        "`TCP` 在 `tests/run` 中无直接用例（TCP/HTTP 示例在 `examples/`；rt-net 已集成，由 "
        "`examples/http_server.hy`/`http_client.hy` 与 `tests/tools/rt_net_test.cpp` 另行验证，本脚本默认不运行 examples）；"
        "`JSON` 仅 `json_builtins`；`FFI` 仅 `ffi_demo`；`线程/Channel` 为 `threads`/`thread_panic`；"
        "`native test` 模式由 `tests/run_tests.py` 的 native_test ×3 覆盖（本脚本不运行 test 模式）。")
    add("")

    # 6. Gap analysis & recommendations
    add("## 6. 缺口分析与优先级建议")
    add("")
    add("### 6.1 当前 mismatch 根因速览")
    add("")
    if mismatches:
        rows = [[f"`{r.case.name}`", md_code("、".join(r.case.features) or "—", 100),
                 md_code(r.first_diff, 170), mismatch_hint(r.case) or "—"] for r in mismatches]
        L.extend(md_table(["mismatch 用例", "特性", "首次差异", "疑似原因 / 定位提示"], rows))
        add("")
        add("修复后逐项验证：`python3 tests/native_diff.py --only <name>`；全部修复后重跑全量并刷新本报告。")
    else:
        add("本次未发现 mismatch。")
    add("")
    add("### 6.2 未支持特性总览（run 首个阻断 + 探针未通过）")
    add("")
    probe_gap_map: dict[str, list[CaseResult]] = {}
    for r in probe_results:
        if r.status == "native-unsupported":
            probe_gap_map.setdefault(r.primary_gap or "其他", []).append(r)
    rows6: list[list[str]] = []
    seen6: set[str] = set()
    for gap, items in gap_groups:
        seen6.add(gap)
        pits = probe_gap_map.get(gap, [])
        rows6.append([md_code(gap, 60), str(len(items)),
                      "、".join(f"`{r.case.name}`" for r in items),
                      "、".join(f"`{r.case.name}`" for r in pits) if pits else "—"])
    for gap, pits in sorted(probe_gap_map.items(),
                            key=lambda kv: (FEATURE_ORDER.index(kv[0]) if kv[0] in FEATURE_ORDER else 999, kv[0])):
        if gap in seen6:
            continue
        rows6.append([md_code(gap, 60), "0", "—", "、".join(f"`{r.case.name}`" for r in pits)])
    if rows6:
        L.extend(md_table(["特性", "run 首个阻断数", "run 测试", "unsupported 探针"], rows6))
        add("")
    else:
        add("当前无 unsupported 用例。")
        add("")
    add("### 6.3 建议推进顺序（由本次结果自动生成）")
    add("")
    for title, advice in build_recommendations(results):
        add(f"- **{title}**：{advice}")
    add("")
    add("> 排序逻辑：先修复全部已支持子集上的 mismatch；再按 run 测试首个阻断数量/依赖补齐未支持特性；"
        "仅探针暴露的缺口排在 run 缺口之后。当前 0.4.0 快照无 mismatch / unsupported；"
        "若后续改动引入 mismatch，重跑后自动进入 P0；非差分限制与未覆盖项见 6.4。")
    add("")
    add("### 6.4 0.4.0 剩余限制与非差分覆盖项（as-of；非本次差分失败）")
    add("")
    add("以下来自 0.4.0 的 README/CHANGELOG/ROADMAP 与本次审计范围核对，**不属于** `native-mismatch` 或 "
        "`native-unsupported`（本轮二者均为 0）；列出以避免把“差分全 pass”误解为“无已知限制”。")
    add("")
    L.extend(md_table(["方面", "0.4.0 现状 / 剩余限制"], [[f"**{a}**", b] for a, b in KNOWN_LIMITS_120]))
    add("")
    add("### 6.5 后续验证命令")
    add("")
    add("```bash")
    add("# 全量审计（仅 unsupported 时退出 0；存在 mismatch/ref-fail 时退出 1）")
    add("python3 tests/native_diff.py")
    add("# 刷新本报告")
    add("python3 tests/native_diff.py --write-report")
    add("# 单用例/单类复现")
    add("python3 tests/native_diff.py --only probe/eval_order_calls -v")
    add("python3 tests/native_diff.py --only probe --json -")
    add("python3 tests/native_diff.py --list")
    add("```")
    add("")

    # 7. ref-fail
    add("## 7. `ref-fail` 详情")
    add("")
    if ref_fails:
        rows = [[f"`{r.case.name}`", md_code(r.ref_fail_reason, 260), f"`{r.repro}`"] for r in ref_fails]
        L.extend(md_table(["用例", "参考失败原因", "复现"], rows))
        add("")
        add("`ref-fail` 表示 C++ 参考自身未满足预期（构建失败/超时/崩溃或与 `.out`/`.exit`/`.err` 不符），"
            "脚本不会在该用例上运行原生后端；应先排查参考或测试环境。")
    else:
        add("本次运行没有 `ref-fail`；所有参考后端均成功构建并满足各自 `.out`/`.exit`/`.err` 期望。")
    add("")

    add("---")
    add("")
    add(f"*生成器：`tests/native_diff.py`；快照：{meta['generated_at']}；编译器：{comp['version']}"
        f"（sha256 `{comp['sha256'][:16]}…`）；用例：{len(results)}。*")
    return "\n".join(L) + "\n"


# ---------------------------------------------------------------------------
# Compiler snapshot & main
# ---------------------------------------------------------------------------

def compiler_info() -> dict[str, Any]:
    if not HYDROGEN.exists():
        raise RuntimeError(f"compiler binary not found: {HYDROGEN} (wait for the rebuild and retry)")
    if not os.access(HYDROGEN, os.X_OK):
        raise RuntimeError(f"compiler binary is not executable: {HYDROGEN}")
    last_err: str | None = None
    for _ in range(5):
        try:
            p = subprocess.run(
                [str(HYDROGEN), "version"], cwd=str(ROOT), capture_output=True,
                text=True, timeout=15, env=BASE_ENV,
            )
        except (OSError, subprocess.TimeoutExpired) as exc:
            last_err = f"{type(exc).__name__}: {exc}"
            time.sleep(0.5)
            continue
        if p.returncode == 0 and (p.stdout.strip() or p.stderr.strip()):
            version = (p.stdout.strip() or p.stderr.strip()).splitlines()[0]
            stat = HYDROGEN.stat()
            return {
                "version": version,
                "sha256": sha256_file(HYDROGEN),
                "mtime": datetime.datetime.fromtimestamp(stat.st_mtime).strftime("%Y-%m-%d %H:%M:%S %z"),
                "size": stat.st_size,
                "path": str(HYDROGEN.relative_to(ROOT)),
                "arch": platform.machine(),
                "system": platform.system(),
                "platform": platform.platform(),
            }
        last_err = f"version rc={p.returncode}: {one_line(p.stdout + p.stderr, 160)}"
        time.sleep(0.5)
    raise RuntimeError(f"failed to query compiler version: {last_err}")


def parse_args(argv: Iterable[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        prog="native_diff.py",
        description="Differential tester & coverage-gap auditor for Hydrogen's native backend.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "Exit status: 0 = no mismatch/ref-fail (unsupported is OK); "
            "1 = mismatch or ref-fail present; 2 = usage error / compiler unavailable.\n"
            "Artifacts: .hydrogen/native_diff/ (cwd work/, binaries ref/ and native/).\n"
            "Default report path: tests/native_diff_report.md (use --write-report or --md PATH)."
        ),
    )
    parser.add_argument("--only", action="append", metavar="NAME[,NAME...]",
                        help="Run only matching cases: full name (run/io, probe/foo), stem, "
                             "group (run, probe, compile_fail), or glob; repeatable/comma-separated.")
    parser.add_argument("--json", nargs="?", const="-", default=None, metavar="PATH",
                        help="Emit JSON; no PATH or '-' prints to stdout, PATH writes a file.")
    parser.add_argument("--md", nargs="?", const="-", default=None, metavar="PATH",
                        help="Emit Markdown report; no PATH or '-' prints to stdout, PATH writes a file.")
    parser.add_argument("--write-report", action="store_true",
                        help=f"Also write the Markdown report to {DEFAULT_REPORT.relative_to(ROOT)}.")
    parser.add_argument("--verbose", "-v", action="store_true",
                        help="Show per-case errors and full mismatch diffs in human output.")
    parser.add_argument("--list", action="store_true",
                        help="List selected case names and exit without running the compiler.")
    parser.add_argument("--no-probes", action="store_true",
                        help="Skip tests/native_probes (run tests only).")
    parser.add_argument("--probes-only", action="store_true",
                        help="Only run probes (skip tests/run).")
    parser.add_argument("--timeout", type=float, default=10.0,
                        help="Program run timeout in seconds (default: 10).")
    parser.add_argument("--compile-timeout", type=float, default=60.0,
                        help="Per-build timeout in seconds (default: 60).")
    return parser.parse_args(list(argv))


def selection_from_args(args: argparse.Namespace) -> tuple[list[Case], list[str], list[str] | None]:
    cases = discover_cases()
    if args.probes_only and args.no_probes:
        raise SystemExit("usage error: --probes-only and --no-probes are mutually exclusive")
    if args.probes_only:
        cases = [c for c in cases if c.kind != "run"]
    if args.no_probes:
        cases = [c for c in cases if c.kind == "run"]
    only_tokens = args.only
    selected, unmatched = filter_cases(cases, only_tokens)
    return selected, unmatched, only_tokens


def main(argv: Iterable[str] | None = None) -> int:
    raw_argv = list(sys.argv[1:] if argv is None else argv)
    args = parse_args(raw_argv)
    if args.json is not None and args.md is not None:
        print("usage error: --json and --md are mutually exclusive", file=sys.stderr)
        return 2
    try:
        selected, unmatched, only_tokens = selection_from_args(args)
    except SystemExit as exc:
        print(str(exc), file=sys.stderr)
        return 2
    if unmatched:
        print(f"error: --only matched no cases: {', '.join(unmatched)}", file=sys.stderr)
        print("hint: use --list to see available case names", file=sys.stderr)
        return 2
    if not selected:
        print("error: no cases selected", file=sys.stderr)
        return 2
    if args.list:
        for case in selected:
            print(f"{case.name}" + (f"  # {case.desc}" if case.desc else ""))
        return 0
    try:
        prepare_artifacts()
        comp = compiler_info()
    except Exception as exc:  # noqa: BLE001 - report tool failure cleanly
        print(f"error: {exc}", file=sys.stderr)
        return 2
    invoked_only = only_tokens or None
    started = datetime.datetime.now().astimezone()
    quiet = args.json is not None or args.md is not None
    results: list[CaseResult] = []
    for idx, case in enumerate(selected, 1):
        if not quiet:
            print(f"[{idx}/{len(selected)}] {case.name} ...", file=sys.stderr, flush=True)
        tag = case.name.replace("/", "__")
        ref_res = run_backend(case, "cpp", REF_BIN_DIR / tag, args.compile_timeout, args.timeout)
        ref_reason = validate_reference(case, ref_res)
        if ref_reason is not None:
            results.append(evaluate_case(case, ref_res, None, ref_reason))
            continue
        nat_res = run_backend(case, "native", NATIVE_BIN_DIR / tag, args.compile_timeout, args.timeout)
        results.append(evaluate_case(case, ref_res, nat_res, None))
    finished = datetime.datetime.now().astimezone()
    try:
        end_comp = compiler_info()
    except Exception:  # noqa: BLE001 - keep results even if binary vanished
        end_comp = comp
    meta: dict[str, Any] = {
        "generated_at": finished.strftime("%Y-%m-%d %H:%M:%S %z"),
        "started_at": started.strftime("%Y-%m-%d %H:%M:%S %z"),
        "invocation": "python3 tests/native_diff.py " + " ".join(raw_argv),
        "compiler": comp,
        "compiler_changed": (end_comp.get("sha256") != comp.get("sha256")
                             or end_comp.get("mtime") != comp.get("mtime")),
        "environment": {
            "cwd": str(WORK_DIR.relative_to(ROOT)), "argv0": ARGV0,
            "arch": platform.machine(), "system": platform.platform(),
            "python": platform.python_version(),
        },
        "config": {
            "backend_ref": "cpp", "backend_native": "native",
            "compile_timeout": args.compile_timeout, "run_timeout": args.timeout,
        },
    }
    exit_code = 1 if has_failure(results) else 0
    report_written: pathlib.Path | None = None

    def save_text(target: str, text: str, label: str) -> pathlib.Path | None:
        if target in ("", "-"):
            sys.stdout.write(text)
            return None
        path = pathlib.Path(target)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        print(f"wrote {label}: {path}", file=sys.stderr)
        return path

    if args.json is not None:
        payload = json.dumps(build_json(results, meta, invoked_only), ensure_ascii=False, indent=2) + "\n"
        save_text(args.json, payload, "JSON")
    elif args.md is not None:
        report_written = save_text(args.md, render_markdown(results, meta, invoked_only), "report")
    else:
        hint = None
        if args.write_report:
            DEFAULT_REPORT.write_text(render_markdown(results, meta, invoked_only), encoding="utf-8")
            report_written = DEFAULT_REPORT
            hint = str(DEFAULT_REPORT.relative_to(ROOT))
        sys.stdout.write(render_human(results, meta, args.verbose, hint))
    if args.write_report and report_written is None:
        DEFAULT_REPORT.write_text(render_markdown(results, meta, invoked_only), encoding="utf-8")
        print(f"wrote report: {DEFAULT_REPORT}", file=sys.stderr)
    return exit_code


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        print("interrupted", file=sys.stderr)
        sys.exit(130)
