#!/usr/bin/env python3
"""Build the H check driver and run check JSON differentials (M1 gate).

Builds selfhost/src/check_dump.hydro with the stage0 compiler, then:
  1. runs tests/selfhost/run_selfhost_diff.py --skip-run --suite all
     (199 compile_fail + 131 tests/run check fixtures = 330), and
  2. with --full-corpus, compares the H and C++ `check --message-format=json`
     output (exit/stdout/stderr) on every .hydro under tests/examples/stdlib/
     selfhost (excluding the 330 harness duplicates is unnecessary but the
     full-corpus pass covers them too).

Usage:
  python3 tests/selfhost/run_check_checks.py [--full-corpus] [--compiler PATH] [--filter TEXT] [--keep-work]
"""
from __future__ import annotations

import argparse
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
CHECK_MAIN = ROOT / "selfhost" / "src" / "check_dump.hydro"
DIFF = ROOT / "tests" / "selfhost" / "run_selfhost_diff.py"


def first_diff(a: bytes, b: bytes) -> str:
    sa = a.decode("utf-8", "replace")
    sb = b.decode("utf-8", "replace")
    for i, (la, lb) in enumerate(zip(sa.splitlines(), sb.splitlines())):
        if la != lb:
            return f"line {i + 1}:\n  ref: {la[:220]}\n  H  : {lb[:220]}"
    return f"ref len {len(a)}, H len {len(b)}"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", "--hydrogen", dest="compiler", default=str(ROOT / "build" / "hydrogen"))
    ap.add_argument("--full-corpus", action="store_true", help="also diff every .hydro corpus file")
    ap.add_argument("--filter", default="")
    ap.add_argument("--keep-work", action="store_true")
    args = ap.parse_args()
    compiler = pathlib.Path(args.compiler).resolve()
    if not compiler.is_file():
        print(f"FAIL  compiler missing: {compiler}")
        return 1
    if not CHECK_MAIN.is_file():
        print(f"FAIL  missing H check driver: {CHECK_MAIN}")
        return 1
    work = pathlib.Path(tempfile.mkdtemp(prefix="hydrogen_check_"))
    try:
        check_bin = work / "check_h"
        r = subprocess.run([str(compiler), "build", str(CHECK_MAIN), "-o", str(check_bin)],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=180)
        if r.returncode != 0 or not check_bin.is_file():
            print("FAIL  stage0 hydrogen builds H check driver")
            print(r.stdout.decode("utf-8", "replace")[-1500:])
            print(r.stderr.decode("utf-8", "replace")[-1500:])
            return 1
        print(f"PASS  stage0 builds H check driver ({check_bin.stat().st_size} bytes)")

        cmd = [sys.executable, str(DIFF), "--reference", str(compiler),
               "--candidate", str(check_bin), "--skip-run", "--suite", "all"]
        if args.filter:
            cmd += ["--filter", args.filter]
        r = subprocess.run(cmd, cwd=str(ROOT), timeout=300)
        if r.returncode != 0:
            print("FAIL  check fixture differential")
            return 1

        if args.full_corpus:
            env = os.environ.copy()
            env["HYDROGEN_TEST_ENV"] = "yes"
            files = []
            for base in ("tests", "examples", "stdlib", "selfhost"):
                files.extend(sorted((ROOT / base).rglob("*.hydro")))
            if args.filter:
                files = [f for f in files if args.filter in str(f)]
            ok = failed = timedout = 0
            failures = []
            for f in files:
                rel = str(f.relative_to(ROOT))
                try:
                    ref = subprocess.run([str(compiler), "check", "--message-format=json", rel], cwd=str(ROOT),
                                         env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=30)
                    cand = subprocess.run([str(check_bin), "check", "--message-format=json", rel], cwd=str(ROOT),
                                          env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=30)
                except subprocess.TimeoutExpired:
                    timedout += 1
                    failures.append((rel, "timeout"))
                    continue
                if ref.returncode == cand.returncode and ref.stdout == cand.stdout and ref.stderr == cand.stderr:
                    ok += 1
                else:
                    failed += 1
                    failures.append((rel, f"rc {ref.returncode}/{cand.returncode}\n"
                                          f"  stdout {first_diff(ref.stdout, cand.stdout)}\n"
                                          f"  stderr {first_diff(ref.stderr, cand.stderr)}"))
            for rel, detail in failures[:12]:
                print(f"FAIL  full-corpus {rel}: {detail}")
            print(f"FULL CORPUS: {ok} passed, {failed} failed, {timedout} timeouts, {len(files)} total")
            if failures:
                return 1
        if args.keep_work:
            print(f"work dir kept: {work}")
        return 0
    finally:
        if not args.keep_work:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
