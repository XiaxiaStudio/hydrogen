#!/usr/bin/env python3
"""Run every examples/learn/*.hydro through the compiler and compare goldens.

Each example is compiled and executed with:

    hydrogen run examples/learn/<name>.hydro [flags from <name>.flags]

The process stdout must match examples/learn/<name>.out byte-for-byte and
the exit code must be 0.  Every current example runs without build flags; for
future examples that need them (e.g. FFI ``--include``/``--link`` flags), put
the flags in a sibling ``<name>.flags`` file (whitespace-separated, shell
quoting supported) and the script passes them to ``hydrogen run``.

Usage:
    python3 tests/learn/check_learn_examples.py
    HYDROGEN_BIN=/path/to/hydrogen python3 tests/learn/check_learn_examples.py
    python3 tests/learn/check_learn_examples.py --skip-ffi
    python3 tests/learn/check_learn_examples.py --only 03

Only the Python standard library is used.  Exit status is 0 when every
selected example passes and 1 when any example fails (2 for setup errors).
"""

import argparse
import difflib
import os
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_BIN = ROOT / "build" / "hydrogen"
EXAMPLES_DIR = ROOT / "examples" / "learn"
TIMEOUT_SECONDS = 120


def first_difference(expected: bytes, actual: bytes) -> str:
    """Return a short human-readable description of the first differing line."""
    exp_lines = expected.decode("utf-8", "replace").splitlines()
    act_lines = actual.decode("utf-8", "replace").splitlines()
    for i in range(max(len(exp_lines), len(act_lines))):
        exp = exp_lines[i] if i < len(exp_lines) else "<missing>"
        act = act_lines[i] if i < len(act_lines) else "<missing>"
        if exp != act:
            return f"first differing line {i + 1}: expected {exp!r}, got {act!r}"
    return "stdout bytes differ (line endings or trailing bytes)"


def load_flags(flags_path: Path) -> list:
    text = flags_path.read_text(encoding="utf-8")
    return shlex.split(text, comments=True)


# Keep test runs hermetic from user compiler settings (1.6.0 settings).
os.environ["HYDROGEN_CONFIG"] = os.path.join(
    tempfile.gettempdir(), f"hydrogen-test-noconfig-{os.getpid()}.toml")
for _settings_env in ("HYDROGEN_LANG", "HYDROGEN_COLOR", "HYDROGEN_DEFAULT_TARGET",
                      "HYDROGEN_MESSAGE_FORMAT", "NO_COLOR"):
    os.environ.pop(_settings_env, None)


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Run examples/learn/*.hydro and compare with *.out goldens.",
    )
    parser.add_argument(
        "--skip-ffi",
        action="store_true",
        help="skip examples that have a .flags file (e.g. FFI examples needing C headers or link flags)",
    )
    parser.add_argument(
        "--only",
        metavar="NAME",
        action="append",
        default=[],
        help="run only examples whose file stem or file name contains NAME (repeatable)",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=TIMEOUT_SECONDS,
        metavar="SECONDS",
        help=f"per-example timeout (default: {TIMEOUT_SECONDS})",
    )
    opts = parser.parse_args()

    compiler = os.environ.get("HYDROGEN_BIN") or str(DEFAULT_BIN)
    if not Path(compiler).is_file():
        print(f"check_learn_examples: compiler not found: {compiler}", file=sys.stderr)
        print(
            "  build it with `make`, or set HYDROGEN_BIN=/path/to/hydrogen",
            file=sys.stderr,
        )
        return 2
    if not EXAMPLES_DIR.is_dir():
        print(f"check_learn_examples: missing directory: {EXAMPLES_DIR}", file=sys.stderr)
        return 2

    examples = sorted(EXAMPLES_DIR.glob("*.hydro"))
    if opts.only:
        wanted = opts.only
        examples = [
            p
            for p in examples
            if any(w == p.stem or w == p.name or w in p.stem for w in wanted)
        ]
    if not examples:
        print("check_learn_examples: no examples selected", file=sys.stderr)
        return 2

    passed = 0
    failed = 0
    skipped = 0
    failures = []

    for hydro in examples:
        name = hydro.stem
        flags_path = hydro.with_suffix(".flags")
        expected_path = hydro.with_suffix(".out")
        flags = load_flags(flags_path) if flags_path.exists() else []

        if opts.skip_ffi and flags_path.exists():
            print(f"SKIP {name} (has build flags in {flags_path.name}; --skip-ffi)")
            skipped += 1
            continue

        if not expected_path.exists():
            print(f"FAIL {name}: missing golden {expected_path.relative_to(ROOT)}")
            failed += 1
            failures.append(name)
            continue

        cmd = [compiler, "run", str(hydro), *flags]
        try:
            proc = subprocess.run(
                cmd,
                cwd=str(ROOT),
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                timeout=opts.timeout,
            )
        except subprocess.TimeoutExpired:
            print(f"FAIL {name}: timed out after {opts.timeout:g}s")
            failed += 1
            failures.append(name)
            continue
        except OSError as exc:
            print(f"FAIL {name}: could not run compiler: {exc}")
            failed += 1
            failures.append(name)
            continue

        expected = expected_path.read_bytes()
        problems = []
        if proc.returncode != 0:
            problems.append(f"exit code {proc.returncode} (expected 0)")
        if proc.stdout != expected:
            problems.append(
                f"stdout mismatch vs {expected_path.name} "
                f"({len(expected)} expected bytes, {len(proc.stdout)} got): "
                + first_difference(expected, proc.stdout)
            )

        if problems:
            print(f"FAIL {name}")
            for problem in problems:
                print(f"  - {problem}")
            if proc.stderr:
                err = proc.stderr.decode("utf-8", "replace").rstrip()
                for line in err.splitlines()[:8]:
                    print(f"  | {line}")
            if proc.stdout != expected and proc.stdout:
                # Show a compact unified diff of the textual output (best effort).
                diff = difflib.unified_diff(
                    expected.decode("utf-8", "replace").splitlines(),
                    proc.stdout.decode("utf-8", "replace").splitlines(),
                    fromfile=expected_path.name,
                    tofile="actual stdout",
                    lineterm="",
                    n=1,
                )
                for line in list(diff)[:16]:
                    print(f"  {line}")
            failed += 1
            failures.append(name)
        else:
            print(f"PASS {name}")
            passed += 1

    total = passed + failed + skipped
    print()
    print(f"{passed} passed, {failed} failed, {skipped} skipped (of {total} selected)")
    if failures:
        print("failed: " + ", ".join(failures))
        return 1
    if skipped:
        print("note: skipped examples were not validated (remove --skip-ffi to run them)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
