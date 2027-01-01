#!/usr/bin/env python3
"""One-command verification gate for Hydrogen releases (0.x / 1.0).

Runs the local verification suite in a fixed order, prints a compact table,
writes tests/release_check_report.md, and exits non-zero if any required step
fails.  Intended as the repeatable "is this tree releasable?" command:

    python3 tests/release_check.py                 # local gate (~3-5 min)
    python3 tests/release_check.py --full          # + sanitizers, fuzz, math, pe64
    python3 tests/release_check.py --remote-host win   # + real Windows / WSL runs

Remote checks need the SSH host configured (see docs/CROSS_PLATFORM.md §6)
and are recorded as PASS/FAIL/SKIP in the report; a remote step is required
only when --require-remote is given.
"""
from __future__ import annotations

import argparse
import datetime as _dt
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
BIN = ROOT / "build" / "hydrogen"
REPORT = ROOT / "tests" / "release_check_report.md"


def run(name: str, cmd: list[str], *, timeout: int = 1800, env: dict | None = None,
        cwd: pathlib.Path = ROOT) -> tuple[str, float, str]:
    t0 = time.time()
    e = os.environ.copy()
    if env:
        e.update(env)
    try:
        p = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout, env=e)
        rc, out, err = p.returncode, p.stdout, p.stderr
    except subprocess.TimeoutExpired as ex:
        rc, out, err = 124, (ex.stdout or b"").decode("utf-8", "replace") if isinstance(ex.stdout, bytes) else (ex.stdout or ""), "timeout"
    elapsed = time.time() - t0
    text = (out or "") + (("\n" + err) if err else "")
    tail = "\n".join(text.strip().splitlines()[-3:])
    return ("PASS" if rc == 0 else "FAIL"), elapsed, tail


def summary_line(step: str, output: str) -> str:
    """Pick the most informative line for the report table."""
    for pat in (r"\d+ passed, \d+ failed[^\n]*", r"TOTAL: [^\n]*", r"ALL CHECKS PASSED",
                r"passed, \d+ failed[^\n]*", r"cases=\d+[^\n]*failures=\d+",
                r"total=\d+[^\n]*", r"\[OK\][^\n]*"):
        m = re.search(pat, output)
        if m:
            return m.group(0).strip()
    return output.strip().splitlines()[-1][:160] if output.strip() else ""


def main(argv: list[str]) -> int:
    # Keep release gates hermetic from user compiler settings (1.6.0 settings).
    os.environ["HYDROGEN_CONFIG"] = os.path.join(
        tempfile.gettempdir(), f"hydrogen-release-gate-noconfig-{os.getpid()}.toml")
    for _settings_env in ("HYDROGEN_LANG", "HYDROGEN_COLOR", "HYDROGEN_DEFAULT_TARGET",
                          "HYDROGEN_MESSAGE_FORMAT", "NO_COLOR"):
        os.environ.pop(_settings_env, None)
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--full", action="store_true",
                    help="also run sanitizers, fuzz smoke, x64 math and pe64 selftests")
    ap.add_argument("--remote-host", default=os.environ.get("HYDROGEN_SSH_HOST", ""),
                    help="SSH host for remote WSL/Windows checks (e.g. win)")
    ap.add_argument("--require-remote", action="store_true",
                    help="treat remote check failures as gate failures")
    ap.add_argument("--skip-build", action="store_true", help="do not run make first")
    ap.add_argument("--report", default=str(REPORT))
    ap.add_argument("--list", action="store_true", help="list the steps and exit")
    args = ap.parse_args(argv)

    py = sys.executable
    steps: list[tuple[str, list[str], dict]] = []
    if not args.skip_build:
        steps.append(("build", ["make", "-j4"], {"timeout": 900}))
    steps += [
        ("fmt-check", [str(BIN), "fmt", "--check", "--quiet"], {"timeout": 300}),
        ("run-tests", [py, "tests/run_tests.py"], {"timeout": 1200}),
        ("tooling-cli", [py, "tests/tools_cli/run_tooling_tests.py"], {"timeout": 900}),
        ("learn-examples", [py, "tests/learn/check_learn_examples.py"], {"timeout": 600}),
        ("agent-eval-reference", [py, "tests/agent_eval/run_agent_eval.py", "--reference"],
         {"timeout": 900}),
        ("runtime-safety", [py, "tests/runtime_safety/run_safety_tests.py"], {"timeout": 1800}),
        ("gc-arm64", [py, "tests/gc/run_gc_arm64.py"], {"timeout": 1800}),
        ("gc-x64", [py, "tests/gc/run_gc_x64.py"], {"timeout": 2400}),
        ("golden-audit", [py, "tests/native_diff.py"], {"timeout": 900}),
        ("dwarf-selftest", [py, "tests/tools/dwarf_selftest.py"], {"timeout": 600}),
        ("x64-suite", [py, "tests/x64/run_x64_tests.py"], {"timeout": 900}),
        ("x64-corpus", [py, "tests/x64_corpus_audit.py"], {"timeout": 900}),
        ("stability", [py, "tests/stability_smoke.py"], {"timeout": 600}),
        ("large-frame", [py, "tests/x64_large_frame_diff.py"], {"timeout": 600}),
        ("games", [py, "tests/games/run_game_tests.py"], {"timeout": 900}),
        ("win-structural", [py, "tests/windows/run_windows_tests.py"], {"timeout": 900}),
        ("remote-selftest", [py, "tests/tools/remote_run_selftest.py"], {"timeout": 900}),
    ]
    x64tools = pathlib.Path("/tmp/x64tools")
    qemu = x64tools / "qstatic" / "usr" / "bin" / "qemu-x86_64-static"
    if qemu.exists():
        steps.append(("x64-selftest", [py, "tests/tools/x64_selftest.py"],
                      {"timeout": 900, "env": {"X64_TOOLS_DIR": str(x64tools)}}))
    else:
        steps.append(("x64-selftest", [py, "-c",
                      "import sys; print('SKIP: qemu-x86_64-static not found under /tmp/x64tools'); sys.exit(0)"],
                      {"timeout": 60}))
    if args.full:
        steps += [
            ("sanitizers", ["bash", "tests/run_sanitizers.sh"], {"timeout": 3600}),
            ("fuzz-smoke", [py, "tests/fuzz_smoke.py"], {"timeout": 1200}),
            ("x64-math", ["make", "test-x64-math"], {"timeout": 1800}),
            ("pe64-selftest", ["make", "test-pe64"], {"timeout": 900}),
        ]
    remote_steps = []
    if args.remote_host:
        remote_steps = [
            ("remote-wsl-x64",
             [py, "tests/tools/remote_run.py", "--host", args.remote_host,
              "--target", "x86_64-linux", "--platform", "wsl",
              "--remote-dir", "/tmp/hydrogen-remote-selftest", "--suite", "x64"],
             {"timeout": 1800}),
            ("remote-wsl-corpus",
             [py, "tests/tools/remote_run.py", "--host", args.remote_host,
              "--target", "x86_64-linux", "--platform", "wsl",
              "--remote-dir", "/tmp/hydrogen-remote-selftest", "--suite", "corpus"],
             {"timeout": 2400}),
            ("remote-selftest",
             [py, "tests/tools/remote_run_selftest.py", "--windows-host", args.remote_host,
              "--wsl-host", args.remote_host],
             {"timeout": 1200}),
        ]

    if args.list:
        for name, cmd, _ in steps + remote_steps:
            print(f"{name:16s} {' '.join(cmd)}")
        return 0

    results: list[tuple[str, str, float, str]] = []
    for name, cmd, kw in steps:
        status, elapsed, tail = run(name, cmd, **kw)
        line = summary_line(name, tail)
        results.append((name, status, elapsed, line))
        print(f"{status}  {name:16s} {elapsed:7.1f}s  {line}", flush=True)

    remote_failed = False
    if args.remote_host:
        for name, cmd, kw in remote_steps:
            status, elapsed, tail = run(name, cmd, **kw)
            line = summary_line(name, tail)
            if status != "PASS":
                remote_failed = True
            results.append((name, status, elapsed, line))
            print(f"{status}  {name:16s} {elapsed:7.1f}s  {line}", flush=True)

    failed = [r for r in results if r[1] == "FAIL"]
    gate_ok = not failed and not (args.require_remote and remote_failed)

    stamp = _dt.datetime.now().astimezone().isoformat(timespec="seconds")
    revision = "error"
    try:
        p = subprocess.run(["git", "rev-parse", "--short", "HEAD"], cwd=ROOT,
                           capture_output=True, text=True, timeout=30)
        if p.returncode == 0:
            revision = p.stdout.strip()
    except Exception:  # pragma: no cover - best effort
        pass
    report = [f"# Hydrogen release check report", "",
              f"- Generated: {stamp}",
              f"- Tree: `{revision}` ({'full' if args.full else 'standard'} gate"
              + (f", remote host `{args.remote_host}`" if args.remote_host else "") + ")",
              f"- Result: **{'PASS' if gate_ok else 'FAIL'}**", "",
              "| Step | Result | Time (s) | Summary |", "|---|---|---|---|"]
    for name, status, elapsed, line in results:
        safe = line.replace("|", "\\|")[:200]
        report.append(f"| {name} | {status} | {elapsed:.1f} | {safe} |")
    report += ["", "Reproduce with `python3 tests/release_check.py"
               + (" --full" if args.full else "")
               + (f" --remote-host {args.remote_host}" if args.remote_host else "")
               + "`.", ""]
    pathlib.Path(args.report).write_text("\n".join(report), encoding="utf-8")

    print()
    print(f"gate: {'PASS' if gate_ok else 'FAIL'}  ({len(results) - len(failed)}/{len(results)} steps passed; remote "
          f"{'ok' if not remote_failed else 'failed'})")
    print(f"report: {args.report}")
    return 0 if gate_ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
