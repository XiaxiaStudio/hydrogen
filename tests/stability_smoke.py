#!/usr/bin/env python3
"""Deterministic compiler/runtime stability smoke tests for Hydrogen.

Focus: the compiler must never crash, hang, or emit unbounded diagnostics on
adversarial inputs. Every case is checked for a bounded timeout, a normal
process exit (0/1/2, never a signal), and bounded stderr.
"""
from __future__ import annotations

import os
import pathlib
import re
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
HYDROGEN = pathlib.Path(os.environ.get("HYDROGEN_BIN", str(ROOT / "build" / "hydrogen")))
WORK = ROOT / ".hydrogen" / "stability_smoke"
TIMEOUT = 15.0
MAX_ERR = 16 * 1024


def run(args, timeout=TIMEOUT, input_bytes=None):
    return subprocess.run(
        args, cwd=str(ROOT), input=input_bytes, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE, timeout=timeout,
    )


def check_case(name: str, source: bytes, command: str = "check") -> list[str]:
    path = WORK / f"{name}.hydro"
    path.write_bytes(source)
    args = [str(HYDROGEN), command, str(path)]
    if command == "build":
        args += ["--backend=native", "-o", str(WORK / f"{name}.bin")]
    try:
        p = run(args)
    except subprocess.TimeoutExpired:
        return [f"{name}: TIMEOUT after {TIMEOUT}s"]
    problems = []
    if p.returncode < 0:
        problems.append(f"{name}: killed by signal {-p.returncode}")
    if p.returncode not in (0, 1, 2):
        problems.append(f"{name}: unexpected exit {p.returncode}")
    if len(p.stderr) > MAX_ERR:
        problems.append(f"{name}: stderr too large ({len(p.stderr)} bytes)")
    if b"AddressSanitizer" in p.stderr or b"UndefinedBehaviorSanitizer" in p.stderr:
        problems.append(f"{name}: sanitizer report")
    return problems


def main() -> int:
    if not HYDROGEN.exists():
        print(f"missing compiler: {HYDROGEN}", file=sys.stderr)
        return 2
    WORK.mkdir(parents=True, exist_ok=True)
    failures: list[str] = []
    count = 0

    # --- parse/nesting limits: must diagnose, not crash ---
    frontier = [
        ("nested_parens_20k", "fn main() { let x = " + "(" * 20000 + "1" + ")" * 20000 + " }\n"),
        ("nested_blocks_10k", "fn main() { " + "{" * 10000 + " " + "}" * 10000 + " }\n"),
        ("nested_ifs_5k", "fn main() { " + "if true { " * 5000 + "}" * 5000 + " }\n"),
        ("nested_arrays_20k", "fn main() { let x = " + "[" * 20000 + "]" * 20000 + " }\n"),
        ("nested_unary_20k", "fn main() { let x = " + "-" * 20000 + "1 }\n"),
        ("nested_types_2k", "fn main() { let x: " + "Option<" * 2000 + "Int" + ">" * 2000 + " = None }\n"),
        ("elseif_chain_500", "fn f(x: Int) -> Int { if x == 0 { 0 } else " + "".join(
            f"if x == {i+1} {{ {i+1} }} else " for i in range(500)) + "0 }\nfn main() { f(1) }\n"),
        ("add_chain_20k", "fn main() { let x = " + "+".join(["1"] * 20000) + "\n println(\"{}\", x) }\n"),
        ("match_nested_2k", "fn main() {\n    let x = 1\n    match x {\n        " + "1 => match 1 { " * 1000 + "_ => 1" + " }" * 1000 + "\n        _ => 0\n    }\n}\n"),
    ]
    for name, src in frontier:
        count += 1
        failures += check_case(name, src.encode())

    # --- malformed / adversarial source bytes ---
    malformed = {
        "empty": b"",
        "only_comments": b"// hello\n/* nested /* block */ */\n",
        "unterminated_string": b'fn main() { let s = "abc\n }\n',
        "unterminated_comment": b"/* " + b"*" * 10000 + b"\nfn main() {}\n",
        "nul_bytes": b'fn main() {\x00 println("x") }\n',
        "invalid_utf8": b'fn main() { let s = "\xff\xfe\x80" }\n',
        "huge_int": ("fn main() { let x = " + "9" * 100000 + " }\n").encode(),
        "huge_float": ("fn main() { let x = 1." + "0" * 100000 + " }\n").encode(),
        "long_ident": ("fn main() { let " + "a" * 200000 + " = 1 }\n").encode(),
        "many_imports_cycle": b'import "self.hydro"\nfn main() {}\n',
        "bad_braces": b"fn main() { } } } } }\n",
        "deep_deref_garbage": b"fn main() { let x = " + b"[" * 5000 + b"]" * 5000 + b" }\n",
        "weird_prefix_ops": b"fn main() { let x = " + b"~!-" * 5000 + b"1 }\n",
        "many_commas": b"fn main() { let x = [" + b"," * 50000 + b"] }\n",
    }
    for name, src in malformed.items():
        count += 1
        failures += check_case(name, src)

    # --- large but valid inputs: must succeed in bounded time ---
    large_valid = {
        "many_locals_5000": "fn main() {\n" + "".join(f"    let v{i} = {i}\n" for i in range(5000)) + "}\n",
        "many_functions_3000": "".join(f"fn f{i}(x: Int) -> Int {{ x + {i} }}\n" for i in range(3000)) + "fn main() { println(\"{}\", f0(1)) }\n",
        "long_string_200k": 'fn main() { let s = "' + "a" * 200000 + '"\n println("{}", s.len()) }\n',
    }
    for name, src in large_valid.items():
        count += 1
        p = WORK / f"{name}.hydro"
        p.write_text(src)
        try:
            r = run([str(HYDROGEN), "check", str(p)])
        except subprocess.TimeoutExpired:
            failures.append(f"{name}: TIMEOUT"); continue
        if r.returncode != 0:
            failures.append(f"{name}: check failed rc={r.returncode}: {r.stderr[:200]!r}")

    # --- deep-but-valid builds: codegen must not crash ---
    deep_valid = {
        "nested_parens_80": "fn main() { let x = " + "(" * 80 + "1" + ")" * 80 + "\n println(\"{}\", x) }\n",
        "add_chain_300": "fn main() { let x = " + "+".join(["1"] * 300) + "\n println(\"{}\", x) }\n",
        "nested_ifs_40": "fn main() { var x = 0\n " + "if true { " * 40 + "x = 7" + " }" * 40 + "\n println(\"{}\", x) }\n",
    }
    for name, src in deep_valid.items():
        count += 1
        p = WORK / f"{name}.hydro"
        p.write_text(src)
        try:
            r = run([str(HYDROGEN), "build", str(p), "--backend=native", "-o", str(WORK / f"{name}.bin")])
        except subprocess.TimeoutExpired:
            failures.append(f"{name}: TIMEOUT"); continue
        if r.returncode != 0:
            failures.append(f"{name}: build failed rc={r.returncode}: {r.stderr[:200]!r}")

    # --- deep import chain: bounded depth with a clear diagnostic ---
    imp_dir = WORK / "import_chain"
    imp_dir.mkdir(parents=True, exist_ok=True)
    chain_n = 300
    for i in range(chain_n):
        src = (f'import "f{i+1}.hydro"\n' if i + 1 < chain_n else "") + (
            'fn main() { println("ok") }\n' if i == 0 else f"fn v{i}() -> Int {{ {i} }}\n")
        (imp_dir / f"f{i}.hydro").write_text(src)
    count += 1
    try:
        r = run([str(HYDROGEN), "check", str(imp_dir / "f0.hydro")])
        if r.returncode != 1 or b"import nesting too deep" not in r.stderr:
            failures.append(f"import_chain_300: expected bounded import-depth diagnostic, rc={r.returncode}, err={r.stderr[:200]!r}")
    except subprocess.TimeoutExpired:
        failures.append("import_chain_300: TIMEOUT")

    # --- compiler diagnostic boundedness on huge single tokens ---
    for tok_name, src in [
        ("huge_int_diag", "fn main() { let x = " + "9" * 100000 + " }\n"),
        ("huge_ident_diag", "fn main() { " + "a" * 100000 + " }\n"),
    ]:
        count += 1
        p = WORK / f"{tok_name}.hydro"
        p.write_text(src)
        try:
            r = run([str(HYDROGEN), "check", str(p)])
            if len(r.stderr) > 4096:
                failures.append(f"{tok_name}: diagnostic not bounded ({len(r.stderr)} bytes)")
            if r.returncode < 0:
                failures.append(f"{tok_name}: killed by signal {-r.returncode}")
        except subprocess.TimeoutExpired:
            failures.append(f"{tok_name}: TIMEOUT")

    # --- runtime robustness: concurrency, parser depth, panics, recursion ---
    runtime_cases = [
        ("rt_bounded_stress", """fn main() {
    let ch: Channel<Int> = channel(3)
    let hs = [
        spawn(|| { for i in 0..1000 { ch.send(i) } }),
        spawn(|| { for i in 0..1000 { ch.send(i+1) } }),
        spawn(|| { for i in 0..1000 { ch.send(i+2) } }),
        spawn(|| { for i in 0..1000 { ch.send(i+3) } }),
    ]
    var sum = 0
    for _ in 0..4000 { sum += ch.recv() }
    for h in hs { h.join() }
    println("sum={} len={}", sum, ch.len())
}
""", 0, "sum=2004000 len=0", ""),
        ("rt_json_deep_reject", """fn main() {
    var s = ""
    for _ in 0..2000 { s = s + "[" }
    for _ in 0..2000 { s = s + "]" }
    let r = json_parse(s)
    println("is_err={}", r.is_err())
}
""", 0, "is_err=true", ""),
        ("rt_oob_panic", """fn main() {
    let a = [1, 2, 3]
    let i = 9223372036854775807
    println("{}", a[i])
}
""", 101, "", "panic: array index out of bounds"),
        ("rt_div_zero_panic", """fn main() { let x = 1; let y = 0; println("{}", x / y) }
""", 101, "", "panic: division by zero"),
        ("rt_deep_recursion_ok", """fn f(n: Int) -> Int { if n <= 0 { 0 } else { 1 + f(n - 1) } }
fn main() { println("{}", f(20000)) }
""", 0, "20000", ""),
    ]
    for name, src, want_exit, want_out, want_err in runtime_cases:
        count += 1
        p = WORK / f"{name}.hydro"
        p.write_text(src)
        binary = WORK / f"{name}.bin"
        try:
            b = run([str(HYDROGEN), "build", str(p), "--backend=native", "-o", str(binary)], timeout=30)
            if b.returncode != 0:
                failures.append(f"{name}: build failed rc={b.returncode}: {b.stderr[:200]!r}")
                continue
            r = run([str(binary)], timeout=15)
        except subprocess.TimeoutExpired:
            failures.append(f"{name}: TIMEOUT")
            continue
        if r.returncode < 0:
            failures.append(f"{name}: killed by signal {-r.returncode}")
        elif r.returncode != want_exit:
            failures.append(f"{name}: exit {r.returncode} != {want_exit} (stderr={r.stderr[:120]!r})")
        if r.stdout.decode(errors="replace").strip() != want_out:
            failures.append(f"{name}: stdout {r.stdout[:120]!r} != {want_out!r}")
        if want_err and want_err.encode() not in r.stderr:
            failures.append(f"{name}: stderr missing {want_err!r}: {r.stderr[:160]!r}")

    # --- unbounded generic instantiation must fail fast with a diagnostic ---
    count += 1
    poly = WORK / "polymorphic_recursion.hydro"
    poly.write_text("fn f<T>(x: T) -> Int { f([x]) }\nfn main() { println(\"{}\", f(1)) }\n")
    try:
        r = run([str(HYDROGEN), "build", str(poly), "--backend=native", "-o", str(WORK / "poly.bin")], timeout=15)
        if r.returncode < 0:
            failures.append(f"generic_polymorphic_recursion: killed by signal {-r.returncode}")
        elif r.returncode == 0:
            failures.append("generic_polymorphic_recursion: unexpectedly succeeded")
        elif b"generic/helper instantiations" not in r.stderr and b"nested too deeply" not in r.stderr:
            failures.append(f"generic_polymorphic_recursion: unclear diagnostic {r.stderr[:200]!r}")
    except subprocess.TimeoutExpired:
        failures.append("generic_polymorphic_recursion: TIMEOUT")

    # --- LSP framing robustness (malformed Content-Length / JSON) ---
    for name, payload in [
        ("lsp_neg_length", b"Content-Length: -5\r\n\r\n{}"),
        ("lsp_huge_length", b"Content-Length: 999999999999999999999999\r\n\r\n{}"),
        ("lsp_bad_length", b"Content-Length: 12x\r\n\r\n{}"),
        ("lsp_bad_json", b"Content-Length: 5\r\n\r\n{bad}"),
        ("lsp_garbage", b"garbage\r\n\r\n"),
    ]:
        count += 1
        try:
            r = run([str(HYDROGEN), "lsp"], input_bytes=payload, timeout=5)
            if r.returncode not in (0, 1) or len(r.stderr) > 1024:
                failures.append(f"{name}: rc={r.returncode}, stderr={r.stderr[:120]!r}")
        except subprocess.TimeoutExpired:
            failures.append(f"{name}: TIMEOUT")

    # --- formatter must stay fast/bounded on huge single-line input ---
    count += 1
    fmt_big = WORK / "fmt_long_line.hydro"
    fmt_big.write_text("fn main() { let x = " + " + ".join(["1"] * 50000) + " }\n")
    try:
        r = run([str(HYDROGEN), "fmt", "--check", str(fmt_big)], timeout=10)
        if r.returncode not in (0, 1) or len(r.stderr) > 4096:
            failures.append(f"fmt_long_line: rc={r.returncode}, errlen={len(r.stderr)}")
    except subprocess.TimeoutExpired:
        failures.append("fmt_long_line: TIMEOUT")

    print(f"stability smoke: {count} cases, {len(failures)} failures")
    for f in failures:
        print("FAIL:", f)
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
