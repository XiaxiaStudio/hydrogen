#!/usr/bin/env python3
"""Differential parse-only checks for the H parser port (M1, fe-parser).

Builds selfhost/src/parse_dump.hydro with the C++ hydrogen (stage0) and a
C++ parse-only oracle (tests/selfhost/parse_only.cpp + src/lexer.cpp +
src/parser.cpp), then compares their outputs byte-for-byte on the whole
.hydro corpus plus generated valid/invalid syntax snippets:

  OK<LF>                        parse succeeded
  ERR<TAB>line<TAB>col<TAB>msg  lex/parse error (first error, same as C++)

Usage:
  python3 tests/selfhost/run_parser_checks.py
  python3 tests/selfhost/run_parser_checks.py --skip-corpus
  python3 tests/selfhost/run_parser_checks.py --filter parser
"""
from __future__ import annotations

import argparse
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
PARSE_MAIN = ROOT / "selfhost" / "src" / "parse_dump.hydro"
ORACLE_CPP = ROOT / "tests" / "selfhost" / "parse_only.cpp"

SYNTHETIC_CASES = {
    "empty": "",
    "only_comment": "// hello\n/* nested /* block */ ok */\n",
    "hello": "fn main() { println(\"hi\") }\n",
    "decls": "const N = 3\ntype Alias = Int\nfn f(a: Int, b: String) -> Int { a }\nstruct P<T> { x: T, y: Array<T> }\nenum E { A, B(Int, String), }\ntrait T { type Item; fn get(self) -> Int }\nimpl T for P<Int> { type Item = Int; fn get(self) -> Int { self.x } }\n",
    "types_fn_ptr_assoc": "fn f(x: fn(Int, String) -> Bool, y: *const Array<Int>, z: *mut Int) -> Option<Box<Int>> { Option::None }\nfn g<A, B: Show + Clone>(x: A) -> B::Item { panic(\"x\") }\n",
    "patterns": "fn f(x: Option<Int>) -> Int {\n  match x {\n    Option::Some(v) => v,\n    Option::None => 0,\n  }\n}\nfn g(x: Int) -> Int {\n  match x {\n    1..=9 => 1,\n    10 | 11 => 2,\n    _ => 3,\n  }\n}\n",
    "struct_array_patterns": "struct P { x: Int, y: Int }\nfn f(p: P, a: Array<Int>) -> Int {\n  match p {\n    P { x, y: yy } => x + yy,\n  }\n  match a {\n    [a, b, ..rest] => a + b,\n    [] => 0,\n  }\n}\n",
    "expr_precedence": "fn f(a: Int, b: Int) -> Int { -a as Int + b * 2 << 1 & 3 | 4 ^ 5 == 6 && true || false }\n",
    "expr_postfix": "struct P { x: Int }\nfn f(p: P, a: Array<Int>) -> Int {\n  if p.x > 0 { return a[0] + (1).to_float().to_int() } else { return 0 }\n}\n",
    "if_let_while_let": "fn f(o: Option<Int>) -> Int {\n  if let Option::Some(v) = o { return v }\n  var x = 0\n  while let Option::Some(v) = Option::Some(3) { x = x + v }\n  x\n}\n",
    "for_loops": "fn f() {\n  for i in 0..10 { if i == 2 { continue } }\n  for x in [1, 2, 3].iter() { break }\n  loop { break }\n}\n",
    "match_guard": "fn f(x: Int) -> Int {\n  match x {\n    n if n > 10 => n,\n    n => n * 2,\n  }\n}\n",
    "lambda": "fn main() {\n  let f = |x: Int| x + 1\n  let g = |x, y| x + y\n  let h = || { println(\"x\") }\n}\n",
    "struct_literals": "struct P<T> { x: T, y: T }\nfn f() { let p = P { x: 1, y: 2 } }\nfn g() { let p = P::<Int> { x: 1, y: 2 } }\n",
    "generic_methods": "impl<T> P<T> { fn get(self) -> T { self.x } }\nfn f<T: Show>(x: T) { println(\"{}\", x) }\n",
    "attrs": "#[repr(C, align(8))]\nstruct S { a: Int }\n#[panic_handler] fn ph(msg: String) -> Never { loop {} }\n#[link_name = \"c_sym\"] extern \"C\" fn ext(a: Int) -> Int;\n",
    "test_block": "test \"name\" { assert(1 + 1 == 2) }\n",
    "imports": "import \"lib.hydro\"\nimport \"../x.hydro\"\nfn main() {}\n",
    "unsafe_and_ptr": "fn f(a: Int) -> Int {\n  unsafe {\n    let p = a as *mut Int\n    *p = 4\n    return *p\n  }\n  0\n}\n",
    "line_sensitivity": "fn main() {\n  let x = 1\n    + 2\n  let y = 3\n  - 4\n}\n",
    "multiline_call": "fn f(a: Int, b: Int) -> Int { a + b }\nfn main() {\n  let x = f(\n    1,\n    2,\n  )\n}\n",
    "error_missing_expr": "fn main() { let x = }\n",
    "error_bad_param": "fn main( {\n",
    "error_unclosed_brace": "fn main() {\n  let x = 1\n",
    "error_extra_token": "fn main() {}\n}\n",
    "error_bad_pattern": "fn f(x: Int) { match x { => 1 } }\n",
    "error_missing_fn_name": "fn (a: Int) {}\n",
    "error_struct_lit_in_if": "fn f() { let x = if cond { 1 } else { 2 } }\n",
}


def sig(data: bytes, limit: int = 200) -> str:
    return repr(data[:limit])


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", "--hydrogen", dest="compiler", default=str(ROOT / "build" / "hydrogen"))
    ap.add_argument("--skip-corpus", action="store_true")
    ap.add_argument("--filter", default="")
    ap.add_argument("--keep-work", action="store_true")
    args = ap.parse_args()

    compiler = pathlib.Path(args.compiler).resolve()
    if not compiler.is_file():
        print(f"FAIL  compiler missing: {compiler}")
        return 1
    if not PARSE_MAIN.is_file():
        print(f"FAIL  missing H parser driver: {PARSE_MAIN}")
        return 1
    if shutil.which("g++") is None:
        print("FAIL  g++ is required to build the C++ parse-only oracle")
        return 1

    work = pathlib.Path(tempfile.mkdtemp(prefix="hydrogen_parser_"))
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
                for line in detail.rstrip().splitlines()[:14]:
                    print("      " + line)

    try:
        parse_bin = work / "parse_h"
        r = subprocess.run([str(compiler), "build", str(PARSE_MAIN), "-o", str(parse_bin)],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=180)
        check("stage0 hydrogen builds H parser driver", r.returncode == 0 and parse_bin.is_file(),
              f"exit={r.returncode}\n{r.stdout.decode('utf-8', 'replace')}\n{r.stderr.decode('utf-8', 'replace')}")
        if not parse_bin.is_file():
            return 1

        oracle_bin = work / "parse_only_cpp"
        r = subprocess.run(["g++", "-std=c++20", "-O2", f"-I{ROOT / 'src'}", str(ORACLE_CPP),
                            str(ROOT / "src" / "lexer.cpp"), str(ROOT / "src" / "parser.cpp"),
                            "-o", str(oracle_bin)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=180)
        check("build C++ parse-only oracle", r.returncode == 0 and oracle_bin.is_file(),
              f"exit={r.returncode}\n{r.stderr.decode('utf-8', 'replace')}")
        if not oracle_bin.is_file():
            return 1

        def compare(label: str, path: pathlib.Path) -> bool:
            a = subprocess.run([str(oracle_bin), str(path)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            b = subprocess.run([str(parse_bin), str(path)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=20)
            ok = a.returncode == 0 and b.returncode == 0 and a.stdout == b.stdout
            if not ok:
                check(label, False,
                      f"oracle rc={a.returncode} out={sig(a.stdout)} err={sig(a.stderr)}\n"
                      f"H      rc={b.returncode} out={sig(b.stdout)} err={sig(b.stderr)}")
            return ok

        synth_dir = work / "synthetic"
        synth_dir.mkdir()
        synth_ok = 0
        for name, src in SYNTHETIC_CASES.items():
            p = synth_dir / f"{name}.hydro"
            p.write_bytes(src.encode("utf-8"))
            if compare(f"synthetic {name}", p):
                synth_ok += 1
        check(f"synthetic syntax cases: {synth_ok}/{len(SYNTHETIC_CASES)} identical", synth_ok == len(SYNTHETIC_CASES))

        corpus_total = 0
        if not args.skip_corpus:
            files: list[pathlib.Path] = []
            for base in ("tests", "examples", "stdlib", "selfhost"):
                files.extend(sorted((ROOT / base).rglob("*.hydro")))
            if args.filter:
                files = [f for f in files if args.filter in str(f)]
            corpus_total = len(files)
            corpus_ok = 0
            failed_files = []
            for f in files:
                a = subprocess.run([str(oracle_bin), str(f)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                b = subprocess.run([str(parse_bin), str(f)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=30)
                if a.returncode == 0 and b.returncode == 0 and a.stdout == b.stdout:
                    corpus_ok += 1
                else:
                    failed_files.append(f)
                    if len(failed_files) <= 12:
                        check(f"corpus {f.relative_to(ROOT)}", False,
                              f"oracle rc={a.returncode} out={sig(a.stdout)} err={sig(a.stderr)}\n"
                              f"H      rc={b.returncode} out={sig(b.stdout)} err={sig(b.stderr)}")
            check(f"corpus: {corpus_ok}/{corpus_total} .hydro files parse identically", corpus_ok == corpus_total)
            if len(failed_files) > 12:
                print(f"      ... {len(failed_files) - 12} more corpus mismatches (first 12 shown)")

        print(f"\nPARSER SUMMARY: {passed} passed, {failed} failed, {passed + failed} total"
              + ("" if args.skip_corpus else f" (corpus files: {corpus_total})"))
        if args.keep_work:
            print(f"work dir kept: {work}")
        return 1 if failed else 0
    finally:
        if not args.keep_work:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
