#!/usr/bin/env python3
"""M2 gate: build the full H frontend with the H compiler and diff check JSON.

The H compiler `selfhost/src/hc.hydro` (built by the stage0 compiler) compiles
`selfhost/src/check_dump.hydro` (the complete H lexer/parser/types/sema driver
plus all its imports) into a native binary. That H-built frontend must match the
stage0 C++ reference on:

  * the 330 official check fixtures (`run_selfhost_diff.py --suite all --skip-run`)
  * every .hydro corpus file under tests/examples/stdlib/selfhost (rc/stdout/stderr
    byte-for-byte for `check --message-format=json`)

With `--with-stage1` it additionally verifies that the stage1 self-hosted hc
(hc built by hc) produces a byte-identical check_dump binary and the same diffs.

Usage:
  python3 tests/selfhost/run_hc_frontend_checks.py [--compiler PATH] [--hc PATH]
      [--with-stage1] [--filter TEXT] [--keep-work]
"""
from __future__ import annotations

import argparse
import hashlib
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
HC_MAIN = ROOT / "selfhost" / "src" / "hc.hydro"
CHECK_MAIN = ROOT / "selfhost" / "src" / "check_dump.hydro"
DIFF = ROOT / "tests" / "selfhost" / "run_selfhost_diff.py"


def first_diff(a: bytes, b: bytes) -> str:
    sa = a.decode("utf-8", "replace")
    sb = b.decode("utf-8", "replace")
    for i, (la, lb) in enumerate(zip(sa.splitlines(), sb.splitlines())):
        if la != lb:
            return f"line {i + 1}:\n  ref: {la[:220]}\n  H  : {lb[:220]}"
    return f"ref len {len(a)}, H len {len(b)}"


def sha256(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run_checked(cmd: list[str], timeout: int, what: str) -> subprocess.CompletedProcess:
    t0 = time.monotonic()
    r = subprocess.run(cmd, cwd=str(ROOT), stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       timeout=timeout)
    if r.returncode != 0:
        print(f"FAIL  {what}")
        print(r.stdout.decode("utf-8", "replace")[-2000:])
        print(r.stderr.decode("utf-8", "replace")[-2000:])
    else:
        print(f"PASS  {what} ({time.monotonic() - t0:.2f}s)")
    return r


def build_frontend(hc_bin: pathlib.Path, out: pathlib.Path, what: str) -> bool:
    r = run_checked([str(hc_bin), str(CHECK_MAIN), "-o", str(out)], 300, what)
    if r.returncode != 0 or not out.is_file():
        return False
    print(f"      {out.name}: {out.stat().st_size} bytes sha256 {sha256(out)}")
    return True


def diff_official(compiler: pathlib.Path, front_bin: pathlib.Path, filter_text: str) -> bool:
    cmd = [sys.executable, str(DIFF), "--reference", str(compiler), "--candidate", str(front_bin),
           "--skip-run", "--suite", "all"]
    if filter_text:
        cmd += ["--filter", filter_text]
    r = subprocess.run(cmd, cwd=str(ROOT), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
    tail = r.stdout.decode("utf-8", "replace").splitlines()[-3:]
    for line in tail:
        print("      " + line)
    if r.returncode != 0:
        print("FAIL  H-built frontend official 330 check differential")
        return False
    print("PASS  H-built frontend official check differential")
    return True


def diff_full_corpus(compiler: pathlib.Path, front_bin: pathlib.Path, filter_text: str) -> bool:
    env = os.environ.copy()
    env["HYDROGEN_TEST_ENV"] = "yes"
    files: list[pathlib.Path] = []
    for base in ("tests", "examples", "stdlib", "selfhost"):
        files.extend(sorted((ROOT / base).rglob("*.hydro")))
    if filter_text:
        files = [f for f in files if filter_text in str(f)]
    ok = failed = timedout = 0
    failures: list[tuple[str, str]] = []
    t0 = time.monotonic()
    for f in files:
        rel = str(f.relative_to(ROOT))
        try:
            ref = subprocess.run([str(compiler), "check", "--message-format=json", rel], cwd=str(ROOT),
                                 env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=30)
            cand = subprocess.run([str(front_bin), "check", "--message-format=json", rel], cwd=str(ROOT),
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
        print(f"FAIL  hc-frontend corpus {rel}: {detail}")
    print(f"{'PASS' if not failures else 'FAIL'}  H-built frontend full corpus: "
          f"{ok} passed, {failed} failed, {timedout} timeouts, {len(files)} total ({time.monotonic() - t0:.2f}s)")
    return not failures


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", "--hydrogen", dest="compiler", default=str(ROOT / "build" / "hydrogen"),
                    help="stage0 C++ reference compiler (also builds hc)")
    ap.add_argument("--hc", default="", help="use an existing hc binary instead of building hc.hydro")
    ap.add_argument("--with-stage1", action="store_true",
                    help="also build hc stage1 with hc and verify its check_dump is identical")
    ap.add_argument("--filter", default="")
    ap.add_argument("--keep-work", action="store_true")
    args = ap.parse_args()
    compiler = pathlib.Path(args.compiler).resolve()
    if not compiler.is_file():
        print(f"FAIL  compiler missing: {compiler}")
        return 1
    for p in (HC_MAIN, CHECK_MAIN):
        if not p.is_file():
            print(f"FAIL  missing source: {p}")
            return 1
    work = pathlib.Path(tempfile.mkdtemp(prefix="hydrogen_hc_frontend_"))
    try:
        if args.hc:
            hc_bin = pathlib.Path(args.hc).resolve()
            if not hc_bin.is_file():
                print(f"FAIL  hc binary missing: {hc_bin}")
                return 1
            print(f"PASS  using existing hc: {hc_bin}")
        else:
            hc_bin = work / "hc_h"
            r = run_checked([str(compiler), "build", str(HC_MAIN), "-o", str(hc_bin)], 300,
                            "stage0 builds hc.hydro")
            if r.returncode != 0 or not hc_bin.is_file():
                return 1
            print(f"      hc_h: {hc_bin.stat().st_size} bytes sha256 {sha256(hc_bin)}")

        front0 = work / "check_h_hc_stage0"
        if not build_frontend(hc_bin, front0, "hc (stage0-built) compiles full frontend check_dump.hydro"):
            return 1
        if not diff_official(compiler, front0, args.filter):
            return 1
        if not diff_full_corpus(compiler, front0, args.filter):
            return 1

        if args.with_stage1:
            hc1 = work / "hc_h1"
            r = run_checked([str(hc_bin), str(HC_MAIN), "-o", str(hc1)], 300,
                            "hc stage1 self-compile (hc builds hc.hydro)")
            if r.returncode != 0 or not hc1.is_file():
                return 1
            print(f"      hc_h1: {hc1.stat().st_size} bytes sha256 {sha256(hc1)}")
            front1 = work / "check_h_hc_stage1"
            if not build_frontend(hc1, front1, "hc (stage1 self-hosted) compiles full frontend check_dump.hydro"):
                return 1
            if front1.read_bytes() != front0.read_bytes():
                print("FAIL  stage0-built and stage1-built check_dump binaries differ")
                return 1
            print("PASS  stage0-built and stage1-built check_dump binaries are byte-identical")
            if not diff_official(compiler, front1, args.filter):
                return 1
            if not diff_full_corpus(compiler, front1, args.filter):
                return 1
        if args.keep_work:
            print(f"work dir kept: {work}")
        else:
            shutil.rmtree(work, ignore_errors=True)
        print("HC FRONTEND CHECK SUMMARY: all passed")
        return 0
    finally:
        if not args.keep_work:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
