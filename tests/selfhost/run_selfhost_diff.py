#!/usr/bin/env python3
"""Differential test harness for the 2.0 self-hosting effort.

Compares a *candidate* Hydrogen compiler (the future H implementation, or a
stub wrapper) against the C++ *reference* compiler (default: build/hydrogen):

  * check diff: runs `check --message-format=json` on compile_fail fixtures
    and run fixtures, comparing exit code, stdout and stderr byte-for-byte.
  * run diff: builds selected pure-language fixtures with `build -o` to
    separate temporary binaries with both compilers, executes them, and
    compares exit code/stdout/stderr.

M0 runs the reference as its own candidate as a sanity check; the same script
will gate M1+ once `selfhost/` exists. `--suite smoke` (default) is a small
deterministic subset; `--suite all` uses every front-end-checkable fixture
(`tests/compile_fail/**.hydro` + `tests/run/**.hydro` without `.flags`) and
the curated run set.

Usage:
  python3 tests/selfhost/run_selfhost_diff.py
  python3 tests/selfhost/run_selfhost_diff.py --candidate /path/to/hydrogen --suite all
  python3 tests/selfhost/run_selfhost_diff.py --filter map --json /tmp/diff.json
"""
from __future__ import annotations

import argparse
import difflib
import json
import os
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
COMPILE_FAIL_DIR = ROOT / "tests" / "compile_fail"
RUN_DIR = ROOT / "tests" / "run"

# Curated pure-language run fixtures: deterministic stdout, no flags/args/stdin,
# no networking/threads/file side effects. M1/M2 will extend this corpus.
RUN_FIXTURES = [
    "alias.hydro",
    "basic.hydro",
    "control.hydro",
    "flow.hydro",
    "functions.hydro",
    "generics.hydro",
    "generics_more.hydro",
    "map_fn.hydro",
    "iterators_core.hydro",
    "json_builtins.hydro",
    "box_value_semantics.hydro",
    "dyn_trait_basic.hydro",
    "array_patterns_match.hydro",
    "if_let.hydro",
]

SMOKE_CHECK_COUNT = 12


def base_env() -> dict[str, str]:
    env = os.environ.copy()
    env["HYDROGEN_TEST_ENV"] = "yes"
    return env


def even_sample(items: list[pathlib.Path], count: int) -> list[pathlib.Path]:
    if len(items) <= count:
        return list(items)
    step = len(items) / count
    out = []
    for i in range(count):
        idx = min(len(items) - 1, int(i * step))
        if items[idx] not in out:
            out.append(items[idx])
    return out


def check_cases(suite: str) -> list[pathlib.Path]:
    compile_fail = sorted(COMPILE_FAIL_DIR.glob("*.hydro"))
    run_front = sorted(p for p in RUN_DIR.glob("*.hydro") if not p.with_suffix(".flags").exists())
    if suite == "smoke":
        return even_sample(compile_fail, SMOKE_CHECK_COUNT) + even_sample(run_front, SMOKE_CHECK_COUNT)
    return compile_fail + run_front


def run_cases(suite: str) -> list[pathlib.Path]:
    # Both suites use the curated pure-language list in M0; --suite all exists so
    # the check corpus can be widened without changing the run contract.
    del suite
    out = []
    for name in RUN_FIXTURES:
        p = RUN_DIR / name
        if not p.exists():
            raise SystemExit(f"error: curated run fixture missing: {p}")
        out.append(p)
    return out


def run_proc(cmd: list[str], cwd: pathlib.Path, timeout: int, input_bytes: bytes | None = None):
    return subprocess.run(cmd, cwd=str(cwd), env=base_env(), input=input_bytes, capture_output=True, timeout=timeout)


def text(b: bytes) -> str:
    return b.decode("utf-8", "replace")


def first_diff(expected: str, actual: str, limit: int = 8) -> str:
    lines = list(difflib.unified_diff(expected.splitlines(), actual.splitlines(), "reference", "candidate", lineterm="", n=1))
    return "\n".join(lines[:limit])


def describe_failure(kind: str, rel: str, ref, cand) -> str:
    parts = [f"{kind} diff: {rel}"]
    if ref.returncode != cand.returncode:
        parts.append(f"  exit: reference={ref.returncode}, candidate={cand.returncode}")
    for stream in ("stdout", "stderr"):
        a = getattr(ref, stream)
        b = getattr(cand, stream)
        if a != b:
            parts.append(f"  {stream} differs (reference {len(a)}B, candidate {len(b)}B):")
            parts.append(first_diff(text(a), text(b)))
    return "\n".join(parts)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--reference", default=os.environ.get("HYDROGEN_REFERENCE", str(ROOT / "build" / "hydrogen")))
    ap.add_argument("--candidate", default=os.environ.get("HYDROGEN_CANDIDATE", ""),
                    help="candidate compiler (default: same as --reference, M0 identity sanity check)")
    ap.add_argument("--suite", choices=["smoke", "all"], default="smoke")
    ap.add_argument("--filter", default="", help="only cases whose path contains this substring")
    ap.add_argument("--timeout", type=int, default=60)
    ap.add_argument("--max-report", type=int, default=20, help="max failing cases whose details are printed")
    ap.add_argument("--json", default="", help="write machine-readable report JSON")
    ap.add_argument("--skip-run", action="store_true", help="skip build+run differential cases")
    args = ap.parse_args()

    reference = pathlib.Path(args.reference).resolve()
    candidate = pathlib.Path(args.candidate).resolve() if args.candidate else reference
    for label, path in (("reference", reference), ("candidate", candidate)):
        if not path.is_file() or not os.access(path, os.X_OK):
            print(f"error: {label} compiler not executable: {path}", file=sys.stderr)
            return 2

    ref_abs = str(reference)
    cand_abs = str(candidate)
    passed = failed = 0
    failures: list[dict] = []
    reports: list[str] = []
    checks = [p for p in check_cases(args.suite) if not args.filter or args.filter in str(p.relative_to(ROOT))]
    runs = [] if args.skip_run else [p for p in run_cases(args.suite) if not args.filter or args.filter in str(p.relative_to(ROOT))]

    def record(kind: str, rel: str, ok: bool, detail: str = ""):
        nonlocal passed, failed
        if ok:
            passed += 1
            print(f"PASS  {kind} {rel}")
            return
        failed += 1
        failures.append({"kind": kind, "case": rel, "detail": detail})
        if len(failures) <= args.max_report:
            print(f"FAIL  {kind} {rel}")
            if detail:
                for line in detail.splitlines():
                    print("      " + line)
        else:
            print(f"FAIL  {kind} {rel}")

    # 1. Front-end `check --message-format=json` differential.
    for p in checks:
        rel = str(p.relative_to(ROOT))
        try:
            ref = run_proc([ref_abs, "check", "--message-format=json", rel], ROOT, args.timeout)
            cand = run_proc([cand_abs, "check", "--message-format=json", rel], ROOT, args.timeout)
        except subprocess.TimeoutExpired:
            record("check", rel, False, "timed out")
            continue
        ok = ref.returncode == cand.returncode and ref.stdout == cand.stdout and ref.stderr == cand.stderr
        record("check", rel, ok, "" if ok else describe_failure("check", rel, ref, cand))

    # 2. Build + run differential on curated fixtures.
    with tempfile.TemporaryDirectory(prefix="hydrogen-selfhost-diff-") as tmp:
        tmpdir = pathlib.Path(tmp)
        for p in runs:
            rel = str(p.relative_to(ROOT))
            bin_ref = tmpdir / (p.stem + "_ref")
            bin_cand = tmpdir / (p.stem + "_cand")
            for b in (bin_ref, bin_cand):
                b.unlink(missing_ok=True)
            try:
                bref = run_proc([ref_abs, "build", rel, "-o", str(bin_ref)], ROOT, args.timeout)
                bcand = run_proc([cand_abs, "build", rel, "-o", str(bin_cand)], ROOT, args.timeout)
            except subprocess.TimeoutExpired:
                record("run", rel, False, "build timed out")
                continue
            if bref.returncode != 0 or bcand.returncode != 0:
                # The stdout "built <path>" differs by design (different temp paths);
                # compare exit code and stderr only on build failures.
                ok = bref.returncode == bcand.returncode and bref.stderr == bcand.stderr
                detail = ""
                if not ok:
                    detail = (f"build exit: reference={bref.returncode}, candidate={bcand.returncode}\n"
                              f"reference stderr:\n{text(bref.stderr)}\ncandidate stderr:\n{text(bcand.stderr)}")
                elif bref.returncode != 0:
                    detail = f"reference build failed unexpectedly: {text(bref.stderr)}"
                record("run", rel, ok and bref.returncode == 0, detail)
                continue
            if not bin_ref.is_file() or not bin_cand.is_file():
                record("run", rel, False, "build succeeded but output binary missing")
                continue
            try:
                rr = run_proc([str(bin_ref)], ROOT, args.timeout, input_bytes=b"")
                rc = run_proc([str(bin_cand)], ROOT, args.timeout, input_bytes=b"")
            except subprocess.TimeoutExpired:
                record("run", rel, False, "program timed out")
                continue
            ok = rr.returncode == rc.returncode and rr.stdout == rc.stdout and rr.stderr == rc.stderr
            record("run", rel, ok, "" if ok else describe_failure("run", rel, rr, rc))

    total = passed + failed
    print(f"\nSUMMARY: {passed} passed, {failed} failed, {total} total "
          f"(suite={args.suite}, checks={len(checks)}, runs={len(runs)})")
    print(f"reference: {reference}")
    print(f"candidate: {candidate}")
    if args.json:
        pathlib.Path(args.json).write_text(json.dumps({
            "suite": args.suite, "reference": str(reference), "candidate": str(candidate),
            "passed": passed, "failed": failed, "total": total, "failures": failures,
        }, ensure_ascii=False, indent=2), encoding="utf-8")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
