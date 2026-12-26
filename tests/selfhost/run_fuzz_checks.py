#!/usr/bin/env python3
"""Deterministic mutation fuzzing for the H parser vs the C++ parse-only oracle.

Mutates valid .hydro seeds (truncation, deletion, token/byte insertion and
replacement, line duplication/swapping) and requires byte-identical output from
the H parse driver and the C++ reference parse-only driver:

  OK\n or ERR<TAB>line<TAB>col<TAB>message\n

Usage:
  python3 tests/selfhost/run_fuzz_checks.py [--count 300] [--seed 1]
  python3 tests/selfhost/run_fuzz_checks.py --keep-work
"""
from __future__ import annotations

import argparse
import pathlib
import random
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
PARSE_MAIN = ROOT / "selfhost" / "src" / "parse_dump.hydro"
ORACLE_CPP = ROOT / "tests" / "selfhost" / "parse_only.cpp"
SEEDS = [
    ROOT / "examples" / "hello.hydro",
    ROOT / "tests" / "run" / "basic.hydro",
    ROOT / "tests" / "run" / "control.hydro",
    ROOT / "tests" / "run" / "generics.hydro",
    ROOT / "tests" / "run" / "match.hydro",
    ROOT / "tests" / "run" / "if_let.hydro",
]
TOKENS = [
    b"fn", b"let", b"var", b"if", b"else", b"while", b"for", b"match", b"loop",
    b"struct", b"enum", b"impl", b"trait", b"const", b"type", b"import", b"test",
    b"extern", b"unsafe", b"return", b"break", b"continue", b"as", b"in",
    b"(", b")", b"{", b"}", b"[", b"]", b",", b":", b";", b"->", b"=>", b"<-",
    b"::", b"..", b"..=", b"<<", b">>", b"<", b">", b"=", b"==", b"!=", b"&&", b"||",
    b"|", b"&", b"!", b"?", b"+", b"-", b"*", b"/", b"%", b"#", b"#[", b"///",
    b"\n", b"// comment\n", b"/* block */", b"/* nested /* x */ */", b'"', b"'",
    b'"str"', b'"\\n\\t\\x41\\u{1F600}"', b"0", b"1", b"1.5", b"0x10", b"0b101",
    b"1_000", b"9223372036854775808", b"1e309", b"_x", b"x", b"self", b"true",
    b"false", b"\x00", b"\xff", b"\xc3\xa9", b"\n  ",
]


def mutate(data: bytes, rng: random.Random) -> bytes:
    b = bytearray(data)
    ops = rng.randint(1, 4)
    for _ in range(ops):
        if not b:
            b.extend(rng.choice(TOKENS))
            continue
        kind = rng.randrange(7)
        if kind == 0:  # truncate
            b = b[: rng.randrange(len(b) + 1)]
        elif kind == 1:  # delete a range
            s = rng.randrange(len(b))
            e = min(len(b), s + rng.randint(1, 24))
            del b[s:e]
        elif kind == 2:  # insert token
            i = rng.randrange(len(b) + 1)
            b[i:i] = rng.choice(TOKENS)
        elif kind == 3:  # replace a byte
            b[rng.randrange(len(b))] = rng.randrange(256)
        elif kind == 4:  # duplicate a line
            lines = bytes(b).splitlines(keepends=True)
            if lines:
                i = rng.randrange(len(lines))
                lines.insert(rng.randrange(len(lines) + 1), lines[i])
                b = bytearray(b"".join(lines))
        elif kind == 5:  # swap two lines
            lines = bytes(b).splitlines(keepends=True)
            if len(lines) >= 2:
                i, j = rng.sample(range(len(lines)), 2)
                lines[i], lines[j] = lines[j], lines[i]
                b = bytearray(b"".join(lines))
        else:  # insert random raw bytes
            i = rng.randrange(len(b) + 1)
            raw = bytes(rng.randrange(256) for _ in range(rng.randint(1, 8)))
            b[i:i] = raw
    return bytes(b)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", "--hydrogen", dest="compiler", default=str(ROOT / "build" / "hydrogen"))
    ap.add_argument("--count", type=int, default=300)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--timeout", type=int, default=15)
    ap.add_argument("--keep-work", action="store_true")
    args = ap.parse_args()
    compiler = pathlib.Path(args.compiler).resolve()
    if not compiler.is_file():
        print(f"FAIL  compiler missing: {compiler}")
        return 1
    if not PARSE_MAIN.is_file():
        print(f"FAIL  missing H parse driver: {PARSE_MAIN}")
        return 1
    if shutil.which("g++") is None:
        print("FAIL  g++ is required to build the C++ parse-only oracle")
        return 1
    work = pathlib.Path(tempfile.mkdtemp(prefix="hydrogen_fuzz_"))
    passed = failed = 0
    try:
        parse_bin = work / "parse_h"
        r = subprocess.run([str(compiler), "build", str(PARSE_MAIN), "-o", str(parse_bin)],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=180)
        if r.returncode != 0:
            print("FAIL  build H parse driver")
            print(r.stderr.decode("utf-8", "replace")[:1000])
            return 1
        oracle_bin = work / "parse_only_cpp"
        r = subprocess.run(["g++", "-std=c++20", "-O2", f"-I{ROOT / 'src'}", str(ORACLE_CPP),
                            str(ROOT / "src" / "lexer.cpp"), str(ROOT / "src" / "parser.cpp"),
                            "-o", str(oracle_bin)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=180)
        if r.returncode != 0:
            print("FAIL  build C++ parse-only oracle")
            print(r.stderr.decode("utf-8", "replace")[:1000])
            return 1
        seeds = [(str(p.relative_to(ROOT)), p.read_bytes()) for p in SEEDS if p.is_file()]
        if not seeds:
            print("FAIL  no fuzz seeds found")
            return 1
        rng = random.Random(args.seed)
        case_dir = work / "cases"
        case_dir.mkdir()
        mismatch_dir = work / "mismatches"
        mismatch_dir.mkdir()
        for i in range(args.count):
            name, src = seeds[rng.randrange(len(seeds))]
            data = mutate(src, rng)
            p = case_dir / f"case_{i:05d}.hydro"
            p.write_bytes(data)
            try:
                a = subprocess.run([str(oracle_bin), str(p)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=args.timeout)
                b = subprocess.run([str(parse_bin), str(p)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=args.timeout)
            except subprocess.TimeoutExpired:
                failed += 1
                shutil.copyfile(p, mismatch_dir / p.name)
                print(f"FAIL  case {i} timeout (seed {name})")
                continue
            if a.returncode == 0 and b.returncode == 0 and a.stdout == b.stdout:
                passed += 1
            else:
                failed += 1
                shutil.copyfile(p, mismatch_dir / p.name)
                if failed <= 10:
                    print(f"FAIL  case {i} seed={name} rc={a.returncode}/{b.returncode}")
                    print(f"      oracle={a.stdout[:250]!r}")
                    print(f"      H     ={b.stdout[:250]!r}")
        print(f"FUZZ SUMMARY: {passed} passed, {failed} failed, {passed + failed} cases (seed={args.seed})")
        if failed:
            print(f"mismatch cases saved: {mismatch_dir}")
            args.keep_work = True
        if args.keep_work:
            print(f"work dir kept: {work}")
        return 1 if failed else 0
    finally:
        if not args.keep_work:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
