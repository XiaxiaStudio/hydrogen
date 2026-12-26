#!/usr/bin/env python3
"""Differential checks for the H diagnostics module (M1 fe-diag).

Builds selfhost/src/diag_dump.hydro and the C++ oracle tests/selfhost/diag_dump.cpp
(+src/common.cpp), then compares JSON diagnostic output byte-for-byte for a large
message corpus: curated messages covering every classifyDiagnostic branch plus
all non-empty lines from tests/compile_fail/*.err, with special JSON escaping
characters in messages and the source line.

Usage:
  python3 tests/selfhost/run_diag_checks.py
  python3 tests/selfhost/run_diag_checks.py --keep-work
"""
from __future__ import annotations

import argparse
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
DIAG_MAIN = ROOT / "selfhost" / "src" / "diag_dump.hydro"
ORACLE_CPP = ROOT / "tests" / "selfhost" / "diag_dump.cpp"

CURATED_MESSAGES = [
    "cannot open file: foo.hydro",
    "file not found: x",
    "cannot resolve import 'x'",
    "empty import path",
    "failed to read code",
    "failed to write output",
    "unknown command 'foo'",
    "unknown option --x",
    "unknown build option --y",
    "unknown target 'mips'",
    "unknown backend 'cpp'",
    "unexpected argument 'foo'",
    "takes no arguments",
    "requires a value after --message-format",
    "requires at least one header filename",
    "requires 1 arguments, got 2",
    "takes exactly 2 arguments",
    "format string expects 2 arguments",
    "wrong number of arguments to foo",
    "argument(s) mismatch",
    "no input file",
    "cannot execute program",
    "cannot run target on host",
    "fork failed",
    "failed to spawn child",
    "waitpid failed",
    "internal error: boom",
    "x64 backend: Set<T> is not supported by the x86_64-windows target yet",
    "native backend: unsupported foo",
    "weird unsupported thing",
    "extern function 'f' requires at least one header",
    "ABI mismatch",
    "link_name attribute misuse",
    "variadic FFI unsupported",
    "FFI error",
    "calling convention mismatch",
    "C signature mismatch",
    "linker failed",
    "attribute '#[repr]' is invalid",
    "#[link_name] must be a string",
    "global allocator is missing",
    "panic handler bad",
    "misplaced repr attribute",
    "unsafe operation requires an unsafe block",
    "raw pointer access",
    "raw_alloc called badly",
    "raw_free called badly",
    "volatile write invalid",
    "pointer arithmetic overflow",
    "offset_of misuse",
    "dereference null pointer",
    "non-exhaustive match",
    "unreachable match arm",
    "or-pattern binds nothing",
    "pattern type mismatch",
    "cannot match value of type Foo",
    "does not match struct pattern",
    "for loop over invalid type",
    "range expressions are only allowed in for",
    "trait is not object safe",
    "object safety violation",
    "object safe concern",
    "recursive value type is not supported",
    "generic trait parameters unsupported",
    "generic type alias unsupported",
    "generic type parameter error",
    "generic method issue",
    "type parameter mismatch",
    "type argument count mismatch",
    "type arguments wrong",
    "Foo does not implement trait Show",
    "trait signature mismatch",
    "trait impl missing item",
    "trait method error",
    "struct is missing method 'x'",
    "struct is missing associated type",
    "must take self as first parameter",
    "impl for type invalid",
    "already implemented for Foo",
    "trait 'Show' error",
    "missing method 'x'",
    "missing associated type Item",
    "unknown identifier 'x'",
    "unknown type 'Foo'",
    "unknown trait 'T'",
    "unknown enum 'E'",
    "unknown struct 'S'",
    "unknown field 'f'",
    "unknown function 'f'",
    "unknown symbol 'z'",
    "no method 'x' on type Foo",
    "Foo has no method 'bar'",
    "no field 'x' on type Foo",
    "Foo has no field 'bar'",
    "missing field 'y' in struct literal",
    "no associated type 'Item'",
    "has no associated item",
    "duplicate definition 'x'",
    "already defined: x",
    "already implemented",
    "redefinition of x",
    "conflicts with previous definition",
    "cannot mutate assignment target: 'x' is immutable",
    "immutable binding",
    "cannot assign to x",
    "cannot mutate receiver of mutating method",
    "x is being iterated over by an active for loop",
    "cannot modify value",
    "value cannot be modified",
    "value is read-only",
    "name 'x' is reserved",
    "return is only allowed inside functions",
    "only allowed inside loop",
    "type cannot be used as a type here",
    "method is static; call it as Foo::bar()",
    "cannot be formatted",
    "value is not equality-comparable",
    "map key type must be hashable",
    "ordering must be valid",
    "atomic fetch_add invalid",
    "Condvar misuse",
    "Mutex lock error",
    "RwLock deadlock",
    "if let scrutinee cannot have type Never",
    "value must be known at compile time",
    "expected constant expression",
    "error type mismatch in ?",
    "`?` used in function returning Unit",
    "operator requires an Option or Result",
    "type needs a type annotation",
    "cannot infer type of empty array",
    "type annotation required",
    "type mismatch: expected Int, found String",
    "type mismatch: expects Bool, found Int",
    "expected Int, found String",
    "foo, found Bar",
    "foo, found fn(Int)",
    "foo, found dyn Show",
    "foo, found _",
    "foo, found 3",
    "field access on invalid type, found Int",
    "operator + not defined for these operands",
    "operator mismatch",
    "operands have wrong types",
    "nesting depth exceeded",
    "recursion depth limit exceeded",
    "too many type arguments",
    "too deep expression",
    "exceeds maximum",
    "compiler limit exceeded",
    "value must be constant",
    "const evaluation failed",
    "unterminated string literal",
    "unclosed block comment",
    "unexpected character '@'",
    "unexpected end of file",
    "unexpected token '}'",
    "invalid integer literal",
    "invalid float literal",
    "invalid exponent in float literal",
    "invalid \\u escape in string",
    "invalid \\x escape in string",
    "invalid escape sequence",
    "invalid character literal",
    "expected '}', found end of file",
    "expected expression, found '}'",
    "expected a type, found ')'",
    "expected an identifier",
    "missing ';' before token",
    "unmatched delimiter",
    "syntax error near token",
    "parse error in declaration",
    'quote " backslash \\ tab \t cr \r ctl \x01 unicode ✓',
    "",
]


def collect_messages() -> list[str]:
    msgs = list(CURATED_MESSAGES)
    # Exercise every control byte except LF (messages are newline separated).
    msgs.append("".join(chr(i) for i in range(1, 32) if i != 10) + '"\\✓')
    msgs.append("nul\x00hidden")
    for p in sorted((ROOT / "tests" / "compile_fail").glob("*.err")):
        try:
            for line in p.read_text(encoding="utf-8", errors="replace").splitlines():
                if line.strip():
                    msgs.append(line.strip())
        except OSError:
            pass
    # Also take lines from tests/run/*.err if present (runtime/compile errors); keep it simple.
    return msgs


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", "--hydrogen", dest="compiler", default=str(ROOT / "build" / "hydrogen"))
    ap.add_argument("--keep-work", action="store_true")
    args = ap.parse_args()
    compiler = pathlib.Path(args.compiler).resolve()
    if not compiler.is_file():
        print(f"FAIL  compiler missing: {compiler}")
        return 1
    if shutil.which("g++") is None:
        print("FAIL  g++ is required to build the C++ diagnostics oracle")
        return 1
    work = pathlib.Path(tempfile.mkdtemp(prefix="hydrogen_diag_"))
    try:
        diag_bin = work / "diag_h"
        r = subprocess.run([str(compiler), "build", str(DIAG_MAIN), "-o", str(diag_bin)],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=180)
        if r.returncode != 0 or not diag_bin.is_file():
            print("FAIL  stage0 hydrogen builds H diagnostics driver")
            print(r.stdout.decode("utf-8", "replace"))
            print(r.stderr.decode("utf-8", "replace"))
            return 1
        oracle_bin = work / "diag_dump_cpp"
        r = subprocess.run(["g++", "-std=c++20", "-O2", f"-I{ROOT / 'src'}", str(ORACLE_CPP),
                            str(ROOT / "src" / "common.cpp"), "-o", str(oracle_bin)],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=180)
        if r.returncode != 0 or not oracle_bin.is_file():
            print("FAIL  build C++ diagnostics oracle")
            print(r.stderr.decode("utf-8", "replace"))
            return 1
        src_file = work / "source.hydro"
        src_file.write_bytes(b'let s = "a\\b\t\x01\r" \nlet y = 2\n')
        msgs = collect_messages()
        msg_file = work / "messages.txt"
        msg_file.write_bytes("\n".join(msgs).encode("utf-8", "surrogateescape"))
        a = subprocess.run([str(oracle_bin), str(src_file), str(msg_file)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60)
        b = subprocess.run([str(diag_bin), str(src_file), str(msg_file)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60)
        ok = a.returncode == 0 and b.returncode == 0 and a.stdout == b.stdout
        if ok:
            print(f"PASS  diagnostics JSON: {len(msgs)} messages identical (oracle==H)")
        else:
            j = next((k for k in range(min(len(a.stdout), len(b.stdout))) if a.stdout[k] != b.stdout[k]),
                     min(len(a.stdout), len(b.stdout)))
            print("FAIL  diagnostics JSON mismatch")
            print(f"oracle rc={a.returncode} len={len(a.stdout)}; H rc={b.returncode} len={len(b.stdout)}")
            print(f"first diff at byte {j}")
            print("  cpp:", repr(a.stdout[max(0, j - 100):j + 200]))
            print("  h  :", repr(b.stdout[max(0, j - 100):j + 200]))
            print("  H stderr:", b.stderr.decode("utf-8", "replace")[:300])
        if args.keep_work:
            print(f"work dir kept: {work}")
        print(f"\nDIAG SUMMARY: {'1 passed, 0 failed' if ok else '0 passed, 1 failed'}, {len(msgs)} messages")
        return 0 if ok else 1
    finally:
        if not args.keep_work:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
