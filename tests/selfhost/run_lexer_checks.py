#!/usr/bin/env python3
"""Differential checks for the H lexer (M1 frontend, first module).

Builds the H lexer driver (selfhost/src/lexer_dump.hydro) with the C++
hydrogen (stage0) and a tiny C++ oracle linked against src/lexer.cpp, then
compares their canonical token dumps byte-for-byte on:

  * every .hydro file under tests/, examples/, stdlib/ and selfhost/;
  * generated edge cases: all operators, string escapes/unicode, numeric
    bases/underscores/range limits, nested block comments, and lexer errors.

The canonical dump format is:
  kind_name<TAB>line<TAB>col<TAB>len<TAB>text<TAB>int_value<LF>
or, on the first lexer error:
  ERR<TAB>line<TAB>col<TAB>message<LF>

Usage:
  python3 tests/selfhost/run_lexer_checks.py
  python3 tests/selfhost/run_lexer_checks.py --skip-corpus
  python3 tests/selfhost/run_lexer_checks.py --compiler ./build/hydrogen --keep-work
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
LEXER_MAIN = ROOT / "selfhost" / "src" / "lexer_dump.hydro"
ORACLE_CPP = ROOT / "tests" / "selfhost" / "token_dump.cpp"
ORACLE_SRC = ROOT / "src" / "lexer.cpp"

SYNTHETIC_CASES = {
    "ops": "(){}[],.;: :: . .. ..= => -> = + - * / % == != < <= > >= && || ! & | ^ ~ << >> += -= *= /= %= &= |= ^= <<= >>= ? #",
    "escapes": r'''"a\nb\tc\rd\0e\\f\"g\'h\x41\xff\u{1F600}\u{0}\u{7f}\u{80}\u{7ff}\u{800}\u{ffff}"''',
    "numbers": "0 1 1_000 0x1f 0XFF_FF 0b1010_0101 0o7_7 1.5 1_0.2_5 1e3 1E+3 2.5e-3 1.e3 .5 0x 0b2 1e 1e_ 1_ 1__2 0x_1 0b_1 0o_7",
    "int_bounds": "9223372036854775807 9223372036854775808 18446744073709551615 0xFFFFFFFFFFFFFFFF 0x10000000000000000 0b1111111111111111111111111111111111111111111111111111111111111111 0b11111111111111111111111111111111111111111111111111111111111111111",
    "float_bounds": "1e308 1.7976931348623157e308 1.7976931348623158e308 1.7976931348623159e308 1.8e308 2.2250738585072014e-308 2.2250738585072013e-308 1e-308 5e-324 1e-400 0e999 0e-999",
    "comments": "// line\n/* a /* nested */ still */ 1\r\n// eof comment",
    "unterminated_comment": "/* unclosed\nabc",
    "nested_unterminated_comment": "/* /* */",
    "unterminated_string": '"abc',
    "newline_in_string": '"ab\ncd"',
    "eof_after_escape": '"abc\\',
    "bad_escape": r'"a\q"',
    "bad_hex_escape": r'"\x4"',
    "bad_unicode_escape": r'"\u{}"',
    "long_unicode_escape": r'"\u{1234567}"',
    "unexpected_chars": "@ $ ` \u00e9",
    "empty": "",
    "only_whitespace": "   \n\t\r\n  ",
}


def sig(data: bytes, limit: int = 200) -> str:
    return repr(data[:limit])


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", "--hydrogen", dest="compiler", default=str(ROOT / "build" / "hydrogen"))
    ap.add_argument("--skip-corpus", action="store_true", help="only run generated synthetic cases")
    ap.add_argument("--filter", default="", help="substring filter for corpus paths")
    ap.add_argument("--keep-work", action="store_true")
    args = ap.parse_args()

    compiler = pathlib.Path(args.compiler).resolve()
    if not compiler.is_file():
        print(f"FAIL  compiler missing: {compiler}")
        return 1
    if shutil.which("g++") is None:
        print("FAIL  g++ is required to build the C++ lexer oracle")
        return 1

    work = pathlib.Path(tempfile.mkdtemp(prefix="hydrogen_lexer_"))
    passed = failed = 0

    def check(name: str, ok: bool, detail: str = "") -> None:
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

    try:
        lexer_bin = work / "lexer_h"
        r = subprocess.run([str(compiler), "build", str(LEXER_MAIN), "-o", str(lexer_bin)],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=120)
        check("stage0 hydrogen builds H lexer driver", r.returncode == 0 and lexer_bin.is_file(),
              f"exit={r.returncode}\n{r.stdout.decode('utf-8', 'replace')}\n{r.stderr.decode('utf-8', 'replace')}")
        if not lexer_bin.is_file():
            return 1

        oracle_bin = work / "token_dump_cpp"
        r = subprocess.run(["g++", "-std=c++20", "-O2", f"-I{ROOT / 'src'}", str(ORACLE_CPP), str(ORACLE_SRC),
                            "-o", str(oracle_bin)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=120)
        check("build C++ lexer token oracle", r.returncode == 0 and oracle_bin.is_file(),
              f"exit={r.returncode}\n{r.stderr.decode('utf-8', 'replace')}")
        if not oracle_bin.is_file():
            return 1

        def compare(label: str, path: pathlib.Path) -> None:
            a = subprocess.run([str(oracle_bin), str(path)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            b = subprocess.run([str(lexer_bin), str(path)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=20)
            ok = a.returncode == 0 and b.returncode == 0 and a.stdout == b.stdout
            if not ok:
                j = next((k for k in range(min(len(a.stdout), len(b.stdout))) if a.stdout[k] != b.stdout[k]),
                         min(len(a.stdout), len(b.stdout)))
                detail = (f"oracle rc={a.returncode} len={len(a.stdout)}; H rc={b.returncode} len={len(b.stdout)}\n"
                          f"first diff at byte {j}:\n  cpp={sig(a.stdout[max(0, j - 80):j + 120])}\n"
                          f"  h  ={sig(b.stdout[max(0, j - 80):j + 120])}\n"
                          f"H stderr={b.stderr.decode('utf-8', 'replace')[:300]}")
                check(label, False, detail)
            else:
                check(label, True)

        # Synthetic edge cases.
        synth_dir = work / "synthetic"
        synth_dir.mkdir()
        for name, src in SYNTHETIC_CASES.items():
            p = synth_dir / f"{name}.hydro"
            p.write_bytes(src.encode("utf-8", "surrogateescape"))
            compare(f"synthetic {name}", p)

        # Repository corpus.
        if not args.skip_corpus:
            files: list[pathlib.Path] = []
            for base in ("tests", "examples", "stdlib", "selfhost"):
                files.extend(sorted((ROOT / base).rglob("*.hydro")))
            if args.filter:
                files = [f for f in files if args.filter in str(f)]
            corpus_ok = 0
            for f in files:
                a = subprocess.run([str(oracle_bin), str(f)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                b = subprocess.run([str(lexer_bin), str(f)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=20)
                if a.returncode == 0 and b.returncode == 0 and a.stdout == b.stdout:
                    corpus_ok += 1
                else:
                    check(f"corpus {f.relative_to(ROOT)}", False,
                          f"oracle rc={a.returncode} len={len(a.stdout)}; H rc={b.returncode} len={len(b.stdout)}; "
                          f"stderr={b.stderr.decode('utf-8', 'replace')[:300]}")
            check(f"corpus: {corpus_ok}/{len(files)} .hydro files produce identical token dumps",
                  corpus_ok == len(files))

        print(f"\nLEXER SUMMARY: {passed} passed, {failed} failed, {passed + failed} total"
              + ("" if args.skip_corpus else f" (corpus files included: {len(files)})"))
        if args.keep_work:
            print(f"work dir kept: {work}")
        return 1 if failed else 0
    finally:
        if not args.keep_work:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
