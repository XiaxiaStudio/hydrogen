#!/usr/bin/env python3
"""M0 contract checks for the Hydrogen 2.0 self-hosting kickoff.

This is the local/CI entry point for M0 deliverables:
  * required M0 planning documents exist and are non-empty;
  * reference/candidate compilers exist and report the version declared in
    src/main.cpp (M0 sanity: reference == candidate);
  * the reference/candidate differential harness passes on the full
    front-end `check` corpus + curated pure-language run fixtures
    (tests/selfhost/run_selfhost_diff.py --suite all);
  * optionally (`--with-npm`) the dual-platform npm pack/install check passes.

Usage:
  python3 tests/selfhost/run_m0_checks.py
  python3 tests/selfhost/run_m0_checks.py --with-npm
  python3 tests/selfhost/run_m0_checks.py --candidate /path/to/H/hydrogen --diff-suite smoke

No network is needed. `--with-npm` requires node/npm and both built compilers
(build/hydrogen and build/win/hydrogen.exe).
"""
from __future__ import annotations

import argparse
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
REQUIRED_DOCS = [
    "docs/2.0_PLAN.md",
    "docs/SPEC_2.0_DELTA.md",
    "docs/SELF_HOST.md",
    "docs/DEPRECATIONS.md",
]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", default=str(ROOT / "build" / "hydrogen"), help="reference compiler")
    ap.add_argument("--candidate", default="", help="candidate compiler (default: same as --compiler)")
    ap.add_argument("--diff-suite", choices=["smoke", "all"], default="all")
    ap.add_argument("--skip-diff", action="store_true")
    ap.add_argument("--with-npm", action="store_true", help="also run tests/npm/check_npm_package.py")
    args = ap.parse_args()

    reference = pathlib.Path(args.compiler).resolve()
    candidate = pathlib.Path(args.candidate).resolve() if args.candidate else reference
    passed = failed = 0

    def check(name: str, ok: bool, detail: str = ""):
        nonlocal passed, failed
        if ok:
            passed += 1
            print(f"PASS  {name}")
        else:
            failed += 1
            print(f"FAIL  {name}")
            if detail:
                for line in detail.rstrip().splitlines()[:12]:
                    print("      " + line)

    # M0 document contract.
    for rel in REQUIRED_DOCS:
        p = ROOT / rel
        ok = p.is_file() and p.stat().st_size > 500
        check(f"m0 doc {rel}", ok, f"missing or too small: {p}")

    src = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8")
    m = re.search(r"Hydrogen \(H\) (\d+\.\d+\.\d+)", src)
    expected = f"Hydrogen (H) {m.group(1)}" if m else ""
    check("src/main.cpp declares a version", bool(expected), "version literal not found")

    versions = {}
    for label, path in (("reference", reference), ("candidate", candidate)):
        ok = path.is_file()
        check(f"{label} compiler exists ({path})", ok, str(path))
        if not ok:
            continue
        try:
            r = subprocess.run([str(path), "version"], capture_output=True, text=True, timeout=30)
            out = r.stdout.strip()
            versions[label] = out
            check(f"{label} version == {expected}", r.returncode == 0 and out == expected,
                  f"exit={r.returncode} stdout={out!r} stderr={r.stderr!r}")
        except Exception as exc:  # noqa: BLE001
            check(f"{label} version == {expected}", False, str(exc))

    if not args.skip_diff and reference.is_file() and candidate.is_file():
        cmd = [sys.executable, str(ROOT / "tests" / "selfhost" / "run_selfhost_diff.py"),
               "--reference", str(reference), "--candidate", str(candidate), "--suite", args.diff_suite]
        print("+ " + " ".join(cmd))
        r = subprocess.run(cmd, cwd=str(ROOT), text=True)
        check(f"selfhost diff ({args.diff_suite})", r.returncode == 0, f"diff exit={r.returncode}")

    if args.with_npm:
        npm_check = ROOT / "tests" / "npm" / "check_npm_package.py"
        print(f"+ {sys.executable} {npm_check}")
        r = subprocess.run([sys.executable, str(npm_check)], cwd=str(ROOT), text=True)
        check("npm dual-platform package check", r.returncode == 0, f"npm check exit={r.returncode}")

    print(f"\nM0 SUMMARY: {passed} passed, {failed} failed, {passed + failed} total")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
