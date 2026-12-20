#!/usr/bin/env python3
"""Frozen-golden regression audit for Hydrogen's native backend.

The C++ backend was removed in 0.5.0-dev; the native ARM64 backend is the only
backend.  This script no longer builds a C++ reference implementation.  Its
oracle is the set of golden files committed alongside the tests (.out/.exit/
.err produced when the reference existed, plus compile-error .err substrings).

It runs every selected case with the current native-only compiler and checks
stdout, exit code and stderr byte-for-byte/substring against those frozen
goldens, and can emit a Markdown report and JSON payload.

Exit status: 0 = all selected cases pass; 1 = mismatch/failure; 2 = usage or
compiler-unavailable error.
"""
from __future__ import annotations

import argparse
import datetime
import fnmatch
import hashlib
import json
import os
import pathlib
import shlex
import shutil
import subprocess
import sys
from dataclasses import dataclass, field
from typing import Any, Iterable

ROOT = pathlib.Path(__file__).resolve().parent.parent
HYDROGEN = ROOT / "build" / "hydrogen"
RUN_DIR = ROOT / "tests" / "run"
PROBE_DIR = ROOT / "tests" / "native_probes"
PROBE_CF_DIR = PROBE_DIR / "compile_fail"
NATIVE_DIR = ROOT / "tests" / "native"
COMPILE_FAIL_DIR = ROOT / "tests" / "compile_fail"
DEFAULT_REPORT = ROOT / "tests" / "native_diff_report.md"
WORK_DIR = ROOT / ".hydrogen" / "native_diff"
BIN_DIR = WORK_DIR / "bin"
IO_CWD = ROOT / ".hydrogen" / "native_probe_io"

KIND_ORDER = ["run", "probe", "native", "compile_fail", "probe_compile_fail"]
KIND_LABELS = {
    "run": "tests/run (run golden)",
    "probe": "tests/native_probes (semantic probes)",
    "native": "tests/native (native backend tests)",
    "compile_fail": "tests/compile_fail (diagnostics)",
    "probe_compile_fail": "tests/native_probes/compile_fail (diagnostics)",
}


@dataclass
class Case:
    kind: str
    stem: str
    hydro: pathlib.Path
    dir: pathlib.Path

    @property
    def name(self) -> str:
        return f"{self.kind}/{self.stem}"

    @property
    def out_path(self) -> pathlib.Path:
        return self.hydro.with_suffix(".out")

    @property
    def err_path(self) -> pathlib.Path:
        return self.hydro.with_suffix(".err")

    @property
    def exit_path(self) -> pathlib.Path:
        return self.hydro.with_suffix(".exit")

    @property
    def args_path(self) -> pathlib.Path:
        return self.hydro.with_suffix(".args")

    @property
    def in_path(self) -> pathlib.Path:
        return self.hydro.with_suffix(".in")

    @property
    def flags_path(self) -> pathlib.Path:
        return self.hydro.with_suffix(".flags")


@dataclass
class CaseResult:
    case: Case
    status: str  # pass | fail
    detail: str = ""
    elapsed_ms: float = 0.0

    def to_dict(self) -> dict[str, Any]:
        return {
            "name": self.case.name,
            "kind": self.case.kind,
            "status": self.status,
            "detail": self.detail,
            "elapsed_ms": round(self.elapsed_ms, 2),
            "source": str(self.case.hydro.relative_to(ROOT)),
        }


def decode(data: bytes) -> str:
    return data.decode("utf-8", errors="replace")


def test_env() -> dict[str, str]:
    env = os.environ.copy()
    env["HYDROGEN_TEST_ENV"] = "yes"
    return env


def run_cmd(args: list[str], *, cwd: pathlib.Path | None = None, input_bytes: bytes | None = None,
            timeout: float = 60.0) -> subprocess.CompletedProcess:
    return subprocess.run(
        args, cwd=str(cwd or ROOT), input=input_bytes, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE, timeout=timeout, env=test_env(),
    )


def first_diff(golden: bytes, actual: bytes) -> str:
    for i, (a, b) in enumerate(zip(golden, actual)):
        if a != b:
            return (f"first difference at byte {i}: golden={golden[max(0, i-24):i+48]!r} "
                    f"actual={actual[max(0, i-24):i+48]!r}")
    if len(golden) != len(actual):
        return f"length differs: golden={len(golden)} actual={len(actual)}"
    return ""


def discover_cases() -> list[Case]:
    cases: list[Case] = []
    for path in sorted(RUN_DIR.glob("*.hydro")):
        if path.with_suffix(".out").exists():
            cases.append(Case("run", path.stem, path, RUN_DIR))
    for path in sorted(PROBE_DIR.glob("*.hydro")):
        if path.with_suffix(".out").exists():
            cases.append(Case("probe", path.stem, path, PROBE_DIR))
    for path in sorted(NATIVE_DIR.glob("*.hydro")):
        if path.with_suffix(".out").exists():
            cases.append(Case("native", path.stem, path, NATIVE_DIR))
    for path in sorted(COMPILE_FAIL_DIR.glob("*.hydro")):
        if path.with_suffix(".err").exists():
            cases.append(Case("compile_fail", path.stem, path, COMPILE_FAIL_DIR))
    if PROBE_CF_DIR.is_dir():
        for path in sorted(PROBE_CF_DIR.glob("*.hydro")):
            if path.with_suffix(".err").exists():
                cases.append(Case("probe_compile_fail", path.stem, path, PROBE_CF_DIR))
    return cases


def matches(case: Case, tokens: list[str]) -> bool:
    names = [case.name, case.stem, case.kind]
    for tok in tokens:
        tok = tok.strip()
        if not tok:
            continue
        for nm in names:
            if nm == tok or fnmatch.fnmatch(nm, tok):
                return True
    return False


def parse_args(argv: Iterable[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        prog="native_diff.py",
        description="Frozen-golden regression auditor for Hydrogen's native-only backend.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "Exit status: 0 = all selected cases match their frozen golden files; "
            "1 = mismatch/failure; 2 = usage error or compiler unavailable.\n"
            "Artifacts: .hydrogen/native_diff/ (compiled binaries in bin/).\n"
            "Default report path: tests/native_diff_report.md (--write-report or --md PATH)."
        ),
    )
    parser.add_argument("--only", action="append", metavar="NAME[,NAME...]",
                        help="Run only matching cases: full name (run/io, probe/foo), stem, "
                             "group (run, probe, native, compile_fail), or glob; repeatable/comma-separated.")
    parser.add_argument("--json", nargs="?", const="-", default=None, metavar="PATH",
                        help="Emit JSON; no PATH or '-' prints to stdout, PATH writes a file.")
    parser.add_argument("--md", nargs="?", const="-", default=None, metavar="PATH",
                        help="Emit Markdown report; no PATH or '-' prints to stdout, PATH writes a file.")
    parser.add_argument("--write-report", action="store_true",
                        help=f"Also write the Markdown report to {DEFAULT_REPORT.relative_to(ROOT)}.")
    parser.add_argument("--verbose", "-v", action="store_true",
                        help="Show per-case failures and diff summaries in human output.")
    parser.add_argument("--list", action="store_true",
                        help="List selected case names and exit without running the compiler.")
    parser.add_argument("--no-probes", action="store_true", help="Skip probes (run tests only).")
    parser.add_argument("--probes-only", action="store_true", help="Only run probes.")
    parser.add_argument("--timeout", type=float, default=10.0,
                        help="Program run timeout in seconds (default: 10).")
    parser.add_argument("--compile-timeout", type=float, default=60.0,
                        help="Build/check timeout in seconds (default: 60).")
    return parser.parse_args(list(argv))


def prepare_env() -> None:
    BIN_DIR.mkdir(parents=True, exist_ok=True)
    IO_CWD.mkdir(parents=True, exist_ok=True)
    # runtime_io_edges expects an executable text script without a shebang so
    # execve() fails with ENOEXEC and the /bin/sh fallback is exercised.
    noexec = IO_CWD / "noexec_fixture"
    noexec.write_text('echo noexec_fallback "$@"\n')
    noexec.chmod(0o755)


def compiler_info() -> dict[str, Any]:
    if not HYDROGEN.exists():
        raise RuntimeError(f"compiler not found: {HYDROGEN} (run `make` first)")
    p = run_cmd([str(HYDROGEN), "version"], timeout=10)
    if p.returncode != 0:
        raise RuntimeError(f"`hydrogen version` failed (exit {p.returncode}): {decode(p.stderr)}")
    return {
        "path": str(HYDROGEN.relative_to(ROOT)),
        "version": decode(p.stdout).strip(),
        "sha256": hashlib.sha256(HYDROGEN.read_bytes()).hexdigest(),
        "backend": "native (only backend)",
    }


def run_binary_case(case: Case, timeout: float, compile_timeout: float) -> CaseResult:
    import time
    start = time.perf_counter()
    binary = BIN_DIR / f"{case.kind}_{case.stem}"
    flags = shlex.split(case.flags_path.read_text()) if case.flags_path.exists() else []
    cmd = [str(HYDROGEN), "build", str(case.hydro), "--backend=native", *flags, "-o", str(binary)]
    try:
        p = run_cmd(cmd, timeout=compile_timeout)
    except subprocess.TimeoutExpired:
        return CaseResult(case, "fail", "build timed out")
    if p.returncode != 0:
        return CaseResult(case, "fail", f"build exit={p.returncode}\n{decode(p.stderr)}")
    run_args = [str(binary)]
    if case.args_path.exists():
        run_args += shlex.split(case.args_path.read_text())
    stdin = case.in_path.read_bytes() if case.in_path.exists() else None
    cwd = IO_CWD if case.kind == "probe" and case.stem == "runtime_io_edges" else ROOT
    try:
        q = run_cmd(run_args, cwd=cwd, input_bytes=stdin, timeout=timeout)
    except subprocess.TimeoutExpired:
        return CaseResult(case, "fail", f"run timed out after {timeout}s")
    expected_exit = int(case.exit_path.read_text().strip()) if case.exit_path.exists() else 0
    problems: list[str] = []
    if q.returncode != expected_exit:
        problems.append(f"exit expected {expected_exit}, got {q.returncode}")
    expected_out = case.out_path.read_bytes() if case.out_path.exists() else b""
    if q.stdout != expected_out:
        problems.append(f"stdout differs ({first_diff(expected_out, q.stdout)})")
    if case.err_path.exists():
        want = case.err_path.read_text().strip()
        if want not in decode(q.stderr):
            problems.append(f"stderr should contain {want!r}, got {decode(q.stderr)!r}")
    elif case.kind == "run" and q.stderr.strip():
        problems.append(f"unexpected stderr: {decode(q.stderr)!r}")
    elapsed = (time.perf_counter() - start) * 1000.0
    return CaseResult(case, "pass" if not problems else "fail", "\n".join(problems), elapsed)


def run_compile_fail_case(case: Case, compile_timeout: float) -> CaseResult:
    import time
    start = time.perf_counter()
    try:
        p = run_cmd([str(HYDROGEN), "check", str(case.hydro)], timeout=compile_timeout)
    except subprocess.TimeoutExpired:
        return CaseResult(case, "fail", "check timed out")
    want = case.err_path.read_text().strip()
    stderr = decode(p.stderr)
    problems: list[str] = []
    if p.returncode == 0:
        problems.append("expected nonzero exit, got 0")
    if want not in stderr:
        problems.append(f"stderr should contain {want!r}, got {stderr!r}")
    elapsed = (time.perf_counter() - start) * 1000.0
    return CaseResult(case, "pass" if not problems else "fail", "\n".join(problems), elapsed)


def evaluate(case: Case, timeout: float, compile_timeout: float) -> CaseResult:
    if case.kind in ("compile_fail", "probe_compile_fail"):
        return run_compile_fail_case(case, compile_timeout)
    return run_binary_case(case, timeout, compile_timeout)


def summarize(results: list[CaseResult]) -> dict[str, Any]:
    kinds: dict[str, dict[str, int]] = {}
    for kind in KIND_ORDER:
        rs = [r for r in results if r.case.kind == kind]
        if rs:
            kinds[kind] = {
                "total": len(rs),
                "pass": sum(r.status == "pass" for r in rs),
                "fail": sum(r.status == "fail" for r in rs),
            }
    return {
        "total": len(results),
        "pass": sum(r.status == "pass" for r in results),
        "fail": sum(r.status == "fail" for r in results),
        "by_kind": kinds,
    }


def build_json(results: list[CaseResult], meta: dict[str, Any], invoked_only: list[str] | None) -> dict[str, Any]:
    return {
        "meta": {**meta, "invoked_only": invoked_only},
        "summary": summarize(results),
        "results": [r.to_dict() for r in results],
    }


def render_human(results: list[CaseResult], meta: dict[str, Any], verbose: bool) -> str:
    s = summarize(results)
    lines = [
        "Hydrogen frozen-golden native audit (native-only compiler)",
        f"compiler: {meta['compiler']['version']} ({meta['compiler']['backend']})",
        f"started:  {meta['started']}",
        "",
    ]
    for kind in KIND_ORDER:
        if kind in s["by_kind"]:
            k = s["by_kind"][kind]
            lines.append(f"  {kind:<20} {k['pass']:>3}/{k['total']:<3} pass  ({k['fail']} failed)")
    lines.append("")
    lines.append(f"TOTAL: {s['pass']}/{s['total']} passed, {s['fail']} failed")
    if s["fail"]:
        lines.append("")
        lines.append("Failures:")
        for r in results:
            if r.status == "fail":
                lines.append(f"  FAIL {r.case.name}: {r.detail.splitlines()[0] if r.detail else ''}")
                if verbose and r.detail:
                    lines.append("    " + r.detail.replace("\n", "\n    "))
    elif verbose:
        lines.append("")
        for r in results:
            lines.append(f"  PASS {r.case.name} ({r.elapsed_ms:.1f} ms)")
    return "\n".join(lines)


def render_markdown(results: list[CaseResult], meta: dict[str, Any]) -> str:
    s = summarize(results)
    lines = [
        "# Hydrogen native backend — frozen-golden regression audit",
        "",
        f"- Compiler: `{meta['compiler']['version']}` (backend: {meta['compiler']['backend']})",
        f"- Binary: `{meta['compiler']['path']}` (sha256 `{meta['compiler']['sha256'][:16]}…`)",
        f"- Started: {meta['started']}",
        f"- Harness: `python3 tests/native_diff.py --write-report`",
        "",
        "## 1. Semantics of this audit",
        "",
        "The C++ backend was removed in 0.5.0-dev; the native ARM64 backend is the **only**",
        "backend. This script therefore does **not** build or compare against a C++ reference",
        "implementation. Its oracle is the commit's frozen golden files:",
        "",
        "- `tests/run/<name>.hydro` vs `.out` / `.exit` / `.err` (golden outputs recorded before",
        "  the custom reference backend was removed);",
        "- `tests/native_probes/<name>.hydro` vs `.out` / `.exit` / `.err`;",
        "- `tests/native/<name>.hydro` vs `.out` / `.exit` / `.err`;",
        "- `tests/compile_fail/` and `tests/native_probes/compile_fail/` vs `.err` substrings.",
        "",
        "It is a frozen-golden regression audit, not a live differential comparison against a",
        "second implementation. A pass means the native-only compiler reproduces the frozen",
        "observable behavior for every selected case.",
        "",
        "## 2. Summary",
        "",
        f"**{s['pass']}/{s['total']} passed, {s['fail']} failed**",
        "",
        "| group | total | pass | fail |",
        "|---|---:|---:|---:|",
    ]
    for kind in KIND_ORDER:
        if kind in s["by_kind"]:
            k = s["by_kind"][kind]
            lines.append(f"| {KIND_LABELS[kind]} (`{kind}/`) | {k['total']} | {k['pass']} | {k['fail']} |")
    lines += [
        f"| **Total** | **{s['total']}** | **{s['pass']}** | **{s['fail']}** |",
        "",
        "## 3. Per-case results",
        "",
        "| case | status | elapsed (ms) |",
        "|---|---|---:|",
    ]
    for r in results:
        lines.append(f"| `{r.case.name}` | {r.status} | {r.elapsed_ms:.1f} |")
    if s["fail"]:
        lines += ["", "## 4. Failures", ""]
        for r in results:
            if r.status == "fail":
                lines += [f"### `{r.case.name}`", "", "```text", r.detail[:4000], "```", ""]
    lines += [
        "",
        "## 4. Known limitations at this revision (1.1.0)",
        "",
        "The audit covers everything with committed goldens; the following limitations are",
        "known and are **not** represented as failures here:",
        "",
        "- FFI is main-thread only; C `float`, structs/enums by value, callbacks, varargs,",
        "  C ABI >8 arguments and data symbols are not bridged; no `__libc_start_main`/atexit/",
        "  C++ static destructors/stdio flush.",
        "- No `dyn Trait`, recursive value types/Box, generic trait methods, async/await, select,",
        "  cancellation or timeouts; runtime bump allocator and 1 MiB thread stacks are not reclaimed.",
        "- TCP listen is IPv4-only; no TLS/DoT/DNS caching/search domains; blocked IO.",
        "- x86-64 Linux has only a standalone encoder/ELF generator (`src/x64.*`) not wired into",
        "  H code generation; x86-64 Windows PE64 is not implemented; the compiler is not self-hosted.",
        "- Array<Bool> is bit-packed (1 bit/element, capacity limit 2^48); general bounds-check",
        "  elimination and an SSA/inlining framework are still pending.",
        "",
    ]
    return "\n".join(lines)


def main(argv: Iterable[str] | None = None) -> int:
    raw_argv = list(sys.argv[1:] if argv is None else argv)
    args = parse_args(raw_argv)
    if args.json is not None and args.md is not None:
        print("usage error: --json and --md are mutually exclusive", file=sys.stderr)
        return 2
    if args.probes_only and args.no_probes:
        print("usage error: --probes-only and --no-probes are mutually exclusive", file=sys.stderr)
        return 2
    cases = discover_cases()
    if args.probes_only:
        cases = [c for c in cases if c.kind in ("probe", "probe_compile_fail")]
    if args.no_probes:
        cases = [c for c in cases if c.kind not in ("probe", "probe_compile_fail")]
    only_tokens: list[str] | None = None
    if args.only:
        only_tokens = [t.strip() for raw in args.only for t in raw.split(",") if t.strip()]
        selected = [c for c in cases if matches(c, only_tokens)]
        unmatched = [t for t in only_tokens if not any(matches(c, [t]) for c in cases)]
        if unmatched:
            print(f"error: --only matched no cases: {', '.join(unmatched)}", file=sys.stderr)
            return 2
        cases = selected
    if not cases:
        print("error: no cases selected", file=sys.stderr)
        return 2
    if args.list:
        for c in cases:
            print(c.name)
        return 0
    try:
        prepare_env()
        comp = compiler_info()
    except Exception as exc:  # noqa: BLE001
        print(f"error: {exc}", file=sys.stderr)
        return 2
    meta = {
        "compiler": comp,
        "started": datetime.datetime.now().astimezone().isoformat(timespec="seconds"),
        "python": sys.version.split()[0],
    }
    results: list[CaseResult] = []
    for c in cases:
        r = evaluate(c, args.timeout, args.compile_timeout)
        results.append(r)
        if args.json is None and args.md is None and not args.verbose:
            mark = "PASS" if r.status == "pass" else "FAIL"
            print(f"{mark}  {c.name}", flush=True)
    summary = summarize(results)
    payload = build_json(results, meta, only_tokens)
    report = render_markdown(results, meta)
    human = render_human(results, meta, args.verbose)
    if args.write_report:
        DEFAULT_REPORT.write_text(report)
    if args.md is not None:
        if args.md == "-":
            sys.stdout.write(report)
        else:
            pathlib.Path(args.md).write_text(report)
    if args.json is not None:
        if args.json == "-":
            print(json.dumps(payload, indent=2, ensure_ascii=False))
        else:
            pathlib.Path(args.json).write_text(json.dumps(payload, indent=2, ensure_ascii=False) + "\n")
    if args.json is None and args.md is None:
        print()
        print(human)
    elif args.write_report and not args.verbose:
        print(f"report written: {DEFAULT_REPORT.relative_to(ROOT)}")
    return 0 if summary["fail"] == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
