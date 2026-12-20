#!/usr/bin/env python3
"""Deterministic smoke fuzzer for the Hydrogen compiler front end and native backend.

Generates random bytes, random token streams, and mutations of example programs,
then runs `hydrogen check` (and occasionally a native-backend build) on each.
Any crash (signal), internal error, or sanitizer report is a failure.
"""
from __future__ import annotations

import os
import pathlib
import random
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
HYDROGEN = ROOT / "build" / "hydrogen"
EXAMPLES = ROOT / "examples"

TOKENS = [
    "fn", "let", "var", "if", "else", "while", "for", "in", "loop", "break",
    "continue", "return", "match", "struct", "enum", "impl", "trait", "import",
    "const", "type", "true", "false", "test", "extern", "Int", "Float", "Bool",
    "String", "Unit", "Never", "Array", "Map", "Option", "Result", "Json",
    "x", "y", "foo", "bar", "main", "0", "1", "42", "1.5", '"s"', "{}", "()",
    "[", "]", "{", "}", "(", ")", ",", ";", ":", "::", ".", "..", "..=", "=>",
    "->", "=", "+", "-", "*", "/", "%", "==", "!=", "<", "<=", ">", ">=",
    "&&", "||", "!", "&", "|", "^", "~", "<<", ">>", "?", "|x|", "_", "Some",
    "None", "Ok", "Err", "PI", "println", "format", "json_parse",
]


def run_check(path: pathlib.Path, timeout: int = 10) -> tuple[int, str]:
    p = subprocess.run(
        [str(HYDROGEN), "check", str(path)],
        cwd=str(ROOT), capture_output=True, text=True, encoding="utf-8", errors="replace",
        timeout=timeout, env={**os.environ, "HYDROGEN_TEST_ENV": "yes"},
    )
    return p.returncode, (p.stdout + p.stderr)


def run_native_build(path: pathlib.Path, out: pathlib.Path, timeout: int = 15) -> tuple[int, str]:
    p = subprocess.run(
        [str(HYDROGEN), "build", str(path), "--backend=native", "-o", str(out)],
        cwd=str(ROOT), capture_output=True, text=True, encoding="utf-8", errors="replace",
        timeout=timeout, env={**os.environ, "HYDROGEN_TEST_ENV": "yes"},
    )
    return p.returncode, (p.stdout + p.stderr)


def main() -> int:
    if not HYDROGEN.exists():
        print("compiler not found; run `make` first", file=sys.stderr)
        return 2
    iterations = int(os.environ.get("FUZZ_ITERS", "60"))
    seed = int(os.environ.get("FUZZ_SEED", "20261219"))
    rng = random.Random(seed)
    work = ROOT / ".hydrogen" / "fuzz"
    work.mkdir(parents=True, exist_ok=True)
    fail = 0
    checked = 0

    def inspect(name: str, rc: int, output: str, allow_codes: set[int]) -> None:
        nonlocal fail
        bad = False
        if rc < 0:
            bad = True
        elif rc not in allow_codes:
            bad = True
        if "AddressSanitizer" in output or "runtime error:" in output or "UndefinedBehaviorSanitizer" in output:
            bad = True
        if "Segmentation fault" in output or "internal error" in output:
            bad = True
        if bad:
            fail += 1
            print(f"FUZZ FAIL [{name}] rc={rc}:\n{output[:600]}")

    # 1. Random bytes (including invalid UTF-8 and NULs).
    for i in range(iterations):
        n = rng.randint(0, 200)
        data = bytes(rng.randrange(256) for _ in range(n))
        path = work / f"bytes_{i}.hydro"
        path.write_bytes(data)
        try:
            rc, out = run_check(path)
            checked += 1
            inspect(path.name, rc, out, {0, 1})
        except subprocess.TimeoutExpired:
            fail += 1
            print(f"FUZZ FAIL [{path.name}] timeout")

    # 2. Random token streams.
    for i in range(iterations):
        count = rng.randint(0, 80)
        text = " ".join(rng.choice(TOKENS) for _ in range(count))
        if rng.random() < 0.5:
            text = text.replace(" ", "\n")
        path = work / f"tokens_{i}.hydro"
        path.write_text(text)
        try:
            rc, out = run_check(path)
            checked += 1
            inspect(path.name, rc, out, {0, 1})
        except subprocess.TimeoutExpired:
            fail += 1
            print(f"FUZZ FAIL [{path.name}] timeout")

    # 3. Mutations of example programs, plus native builds for some.
    example_files = sorted(EXAMPLES.glob("*.hydro"))
    for i in range(iterations * 2):
        src = rng.choice(example_files).read_text()
        mutated = list(src)
        for _ in range(rng.randint(1, 6)):
            op = rng.random()
            if not mutated:
                break
            pos = rng.randrange(len(mutated))
            if op < 0.4:
                mutated[pos] = rng.choice("{}()[];,.<>=+-*/%!&|^~?:'\"\n\t ")
            elif op < 0.7:
                del mutated[pos]
            else:
                mutated.insert(pos, rng.choice("{}()[];,.<>=+-*/%!&|^~?:'\"\n\t "))
        path = work / f"mut_{i}.hydro"
        path.write_text("".join(mutated))
        try:
            rc, out = run_check(path)
            checked += 1
            inspect(path.name, rc, out, {0, 1})
            if i % 4 == 0:
                rc2, out2 = run_native_build(path, work / "native_bin")
                checked += 1
                inspect(path.name + " (native)", rc2, out2, {0, 1})
        except subprocess.TimeoutExpired:
            fail += 1
            print(f"FUZZ FAIL [{path.name}] timeout")

    print(f"fuzz smoke: {checked} compiler runs, seed={seed}, failures={fail}")
    return 1 if fail else 0


if __name__ == "__main__":
    raise SystemExit(main())
