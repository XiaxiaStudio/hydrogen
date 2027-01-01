#!/usr/bin/env python3
"""Differential AST structural checks for the H parser port (M1, fe-hardening).

Builds selfhost/src/ast_dump.hydro with the C++ hydrogen (stage0) and a C++
AST dump oracle (tests/selfhost/ast_dump.cpp + src/lexer.cpp + src/parser.cpp),
then compares their canonical structural dumps byte-for-byte on the whole
.hydro corpus (tests/examples/stdlib/selfhost) plus synthetic syntax snippets.

The dump covers every syntax-derived AST field: Program declaration
categories; Fn/Struct/Enum/Trait/Impl/Const/TypeAlias/Test/Import; types
(including ImplTrait trait_names), patterns, expressions, statements, blocks;
attributes/hooks/#[link_name]; trait supertraits and associated type defaults;
literal values (including IEEE-754 float bits), operators and strings; source
locations for every node. Semantic-analysis fields that the parser leaves
unfilled (resolved types, ref kinds, owner ids, Program.files, ...) are not
dumped. Unset optional attribute/link locations canonicalise to 0:0 on both
sides (C++ SourceLoc defaults to 1:1, the H arena to 0:0; these fields are not
syntax-derived). Error messages are compared through the C-string truncation
semantics of CompileError::what() (first NUL byte); success dumps escape NUL.

Both drivers print:
  success : canonical dump, first line "PROGRAM"
  error   : ERR<TAB>line<TAB>col<TAB>message<LF>   (lex or parse error)
  read    : READERR<TAB>cannot open file<LF>       (exit code 2)

Usage:
  python3 tests/selfhost/run_ast_checks.py
  python3 tests/selfhost/run_ast_checks.py --skip-corpus
  python3 tests/selfhost/run_ast_checks.py --filter parser
  python3 tests/selfhost/run_ast_checks.py --keep-work
"""
from __future__ import annotations

import argparse
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
AST_MAIN = ROOT / "selfhost" / "src" / "ast_dump.hydro"
ORACLE_CPP = ROOT / "tests" / "selfhost" / "ast_dump.cpp"

# Synthetic syntax cases: valid programs, permissive-but-odd attribute forms,
# and lex/parse error snippets. The harness compares whatever each side
# produces (dump or ERR line), so cases need not be semantically valid.
SYNTHETIC_CASES = {
    "empty": "",
    "comments_doc": "/// doc comment\n//! module doc\n// line\n/* nested /* block */ ok */\nfn f() {}\n",
    "hello": 'fn main() { println("hi") }\n',
    "decls": "const N = 3\ntype Alias = Int\nfn f(a: Int, b: String) -> Int { a }\nstruct P<T> { x: T, y: Array<T> }\nenum E { A, B(Int, String), }\ntrait T { type Item; fn get(self) -> Int }\nimpl T for P<Int> { type Item = Int; fn get(self) -> Int { self.x } }\n",
    "pub_items": "pub fn f() {}\npub struct S { x: Int }\npub enum E { A }\npub trait T { fn m(self); }\npub impl S { fn m(self) { } }\npub const C = 1\npub type A = Int\npub import \"x.hydro\"\npub test \"t\" { assert(true) }\n",
    "types_fn_ptr": "fn f(a: fn(Int, String) -> Bool, b: (Int) -> Int, c: fn() -> Unit) -> fn(Int) -> Int { panic(\"x\") }\n",
    "types_ptr": "fn f(a: *const Int, b: *mut Array<Option<Box<Int>>>) {}\n",
    "types_generics": "fn f<T: Show + Clone, U>(a: Option<Box<Int>>, b: Map<Map<Int, String>, Array<T>>, c: Option<<T as Tr>::Item>, d: <T as Tr>::A::B, e: T::Item::Sub) {}\n",
    "types_dyn": "fn f(a: dyn Show, b: dyn, c: Array<dyn Show>, d: dyn Clone) {}\n",
    "types_shift_split": "fn f(x: Option<<T as Trait>::Item>, y: Map<Map<Int, String>, Int>, z: Box<Box<Box<Int>>>) {}\n",
    "patterns_basic": "fn f(x: Int) -> Int {\n  match x {\n    -5 => 0,\n    -1..=-1 => 1,\n    1 => 2,\n    2 | 3 | 4 => 3,\n    y => y,\n    _ => 4,\n  }\n}\nfn g(s: String) -> Int { match s { \"a\" => 1, \"b\" => 2, _ => 0 } }\nfn h(b: Bool) -> Int { match b { true => 1, false => 0 } }\n",
    "patterns_ranges": "fn f(x: Int) -> Int {\n  match x {\n    1..=9 => 1,\n    10.. => 2,\n    ..5 => 3,\n    ..=0 => 4,\n    -5..=-1 => 5,\n    1..name => 1,\n    \"a\"..\"b\" => 6,\n    true..=false => 7,\n    x..y => 8,\n    _ => 9,\n  }\n}\n",
    "patterns_struct": "struct P { x: Int, y: Int }\nfn f(p: P) -> Int {\n  match p {\n    P { x, y: z, .. } => x + z,\n    P { .. } => 0,\n    P { x: _, y: 1 } => 1,\n  }\n}\n",
    "patterns_array": "fn f(a: Array<Int>) -> Int {\n  match a {\n    [x, y, ..rest] => x,\n    [..all] => all.len(),\n    [.., ..] => 0,\n    [x, ..] => x,\n    [..] => 1,\n    [] => 0,\n  }\n}\n",
    "patterns_or_enum": "enum E { A, B(Int), C(Int, String) }\nfn f(x: Option<Int>, e: E) -> Int {\n  match x {\n    Option::Some(v) | Option::None => 0,\n    Some(v) => v,\n  }\n  match e {\n    E::A => 0,\n    E::B(v) => v,\n    E::C(a, b) => a,\n    E::A() => 1,\n  }\n}\n",
    "expr_precedence": "fn f(a: Int, b: Int) -> Int { -a as Int + b * 2 << 1 & 3 | 4 ^ 5 == 6 && true || false }\n",
    "expr_postfix": "struct P { x: Int }\nfn f(p: P, a: Array<Int>) -> Int {\n  if p.x > 0 { return a[0] + (1).to_float().to_int() } else { return 0 }\n}\nfn g() { let x = a.b.c(1)[2](3)?.d }\n",
    "expr_literals": "fn f() { let a = 1; let b = 1.5; let c = \"x\"; let d = true; let e = false; let g = 0x1F; let h = 0b1010; let i = 0o77; let j = 1_000_000 }\n",
    "float_values": "fn f() { let a = 1.5; let b = 0.0; let c = 1e300; let d = 1e-300; let e = -2.5; let g = 0.1; let h = 1.0e10 }\n",
    "int_bases": "fn f() { let a = 0xFF_FF; let b = 0b1010_1010; let c = 0o755; let d = 9223372036854775807; let e = 0x7FFF_FFFF_FFFF_FFFF }\n",
    "string_escapes": "fn f() { let a = \"line\\n\\ttab\\\"quote\\\\back\\0nul\\x41\\u{1F600}\"; let b = \"\"; let c = \"héllo\" }\n",
    "expr_collections": "fn f() { let a = [1, 2, 3,]; let b = []; let c = Map { 1: 2, 3: 4, }; let d = Map {}; let e = Set { 1, 2, }; let g = Set {} }\n",
    "expr_struct_lit": "struct P { x: Int, y: Int }\nstruct Q { p: P, z: Int }\nfn f() { let a = P { x: 1, y: 2 }; let b = P {}; let c = P { x: 1, }; let d = Q { p: P { x: 1, y: 2 }, z: 3 } }\n",
    "expr_blocks": "fn f() -> Int { let a = { let x = 1; x + 2 }; let b = unsafe { 1 }; let c = { }; if true { 1 } else { 2 } }\n",
    "expr_if_else": "fn f(cond: Bool, other: Bool) -> Int { let x = if cond { 1 } else if other { 2 } else { 3 }; if cond { return 1 } 2 }\n",
    "expr_match": "fn f(x: Int) -> Int {\n  match x {\n    n if n > 10 => n,\n    n => { let y = n * 2; y },\n  }\n}\nfn g(x: Int) -> Int { match x { 1 => 2 3 => 4, _ => 5 } }\n",
    "expr_lambda": "fn f() { let a = || 1; let b = |x| x; let c = |x: Int, y: Int| -> Int { x + y }; let d = || { println(\"x\") }; let e = |x: Int| x; let g = |x| |y| x + y }\n",
    "expr_range_cast_assign": "fn f() { let a = 0..10; let b = 0..=10; let c = a..b; let d = x as Int as *mut Int; var e = 1; e += 2; e -= 3; e *= 4; e /= 5; e %= 6; e &= 7; e |= 8; e ^= 9; e <<= 1; e >>= 2; e = a = 3 }\n",
    "expr_unsafe": "fn f(x: Int) -> Int { unsafe { let p = addr_of_mut(x); *p = 4; *p } }\n",
    "expr_turbofish": "fn f() { let a = size_of::<Int>(); let b = align_of::<Map<Int, String>>(); let c = Foo::bar::<Option<Int>>(1) }\n",
    "expr_try": "fn f() { let a = g()?.h()?; let b = g()?; }\n",
    "stmts_control": "fn f(cond: Bool) -> Int {\n  let x: Int = 1;\n  var y = 2;\n  y = 3;\n  while cond { y += 1; if y > 9 { break } }\n  loop { break }\n  for i in 0..10 { if i == 2 { continue } }\n  for x in [1, 2, 3].iter() { break }\n  if cond { return 1 } else { return 2 }\n}\n",
    "line_sensitivity": "fn main() {\n  let x = 1\n    + 2\n  let y = 3\n  - 4\n  let z = 5\n  * 6\n}\n",
    "multiline_call_dot_index": "fn f(a: Int, b: Int) -> Int { a + b }\nfn main() {\n  let x = f(\n    1,\n    2,\n  )\n  let y = a\n    .b()\n    .c\n  let z = arr\n    [0]\n}\n",
    "if_let_else_chain": "fn f(o: Option<Int>, r: Result<Int, String>) -> Int {\n  if let Option::Some(v) = o { return v } else if let Result::Ok(w) = r { return w } else { return 0 }\n}\n",
    "while_let": "fn f(o: Option<Int>) -> Int {\n  var x = 0\n  while let Option::Some(v) = Option::Some(3) { x = x + v }\n  if let Option::Some(v) = o { x = x + v }\n  x\n}\n",
    "attrs_repr": "#[repr(C)]\nstruct A { a: Int }\n#[repr(packed)]\nstruct B { a: Int }\n#[repr(align(16))]\nstruct C { a: Int }\n#[repr(C, packed, align(8))]\nstruct D { a: Int }\n#[repr(C)]\nenum E { A }\n",
    "attrs_hooks": "#[panic_handler]\nfn ph(msg: String) -> Never { loop {} }\n#[global_allocator]\nfn alloc() -> Int { 0 }\n#[panic_handler]\n#[global_allocator]\nstruct S { x: Int }\n#[link_name = \"s\"]\n#[panic_handler]\nfn both() {}\n",
    "attrs_link_names": "#[link_name = \"sym\"]\nextern \"C\" fn a(x: Int) -> Int;\n#[link_name = \"a\" + \"b\"]\nextern \"C\" fn b();\n#[link_name = 3]\nextern \"C\" fn c();\n#[link_name(\"x\")]\nextern \"C\" fn d();\n#[link_name]\nextern \"C\" fn e();\n#[link_name = \"x\"]\n#[link_name = \"y\"]\nextern \"C\" fn f();\n#[link_name = \"\"]\nextern \"C\" fn g();\n",
    "attrs_link_on_items": "#[link_name = \"s\"]\nstruct S { x: Int }\n#[link_name = \"e\"]\nenum E { A }\n#[link_name = \"t\"]\ntrait T { fn m(self); }\n#[link_name = \"i\"]\nimpl S { fn m(self) { } }\n#[link_name = \"c\"]\nconst C = 1\n#[link_name = \"a\"]\ntype A = Int\n#[link_name = \"m\"]\nimport \"x.hydro\"\n#[link_name = \"ts\"]\ntest \"t\" { }\n#[link_name = \"f\"]\nfn f() {}\n",
    "attrs_hooks_all_items": "#[panic_handler]\nstruct S { x: Int }\n#[global_allocator]\nenum E { A }\n#[panic_handler]\ntrait T { fn m(self); }\n#[global_allocator]\nimpl S { fn m(self) { } }\n#[panic_handler]\nconst C = 1\n#[global_allocator]\ntype A = Int\n#[panic_handler]\nimport \"x.hydro\"\n#[global_allocator]\ntest \"t\" { }\n#[link_name = \"x\"]\n#[global_allocator]\n#[panic_handler]\nfn both() {}\n",
    "pub_with_attrs": "pub #[repr(C, align(8))]\nstruct S { x: Int }\n#[panic_handler]\npub fn f() {}\n",
    "top_level_unsafe": "unsafe fn f() -> Int { unsafe { 1 } }\npub unsafe fn g() {}\n",
    "empty_items": "struct S {}\nenum E {}\ntrait T {}\nimpl S {}\ntest \"e\" { }\n",
    "externs": "extern \"C\" fn f(a: Int) -> Int;\nextern \"C\" fn g() { }\nextern \"aapcs64\" fn h<T>(x: T) -> T;\n#[link_name = \"csym\"]\nextern \"C\" fn i() -> Unit;\n",
    "trait_impl": "trait Tr {\n  type Item: Show + Clone;\n  type Other;\n  fn get(self) -> Int;\n  fn def(self) -> Int { 1 }\n  unsafe fn u(self);\n}\nimpl Tr for P<Int> {\n  type Item = Int;\n  type Other = String;\n  fn get(self) -> Int { self.x }\n  unsafe fn u(self) { }\n}\nimpl<T> P<T> {\n  fn m(self) -> T { self.x }\n  unsafe fn um(self) { }\n}\nimpl<T: Show> Tr for T { type Item = T; type Other = T; fn get(self) -> Int { 0 } }\n",
    "const_alias_import_test": "const A = 1\nconst B: Int = 2\ntype C = Option<Int>\ntype D = fn(Int) -> Bool\nimport \"lib.hydro\"\nimport \"../x.hydro\";\nimport ident\nimport ident;\ntest \"name\" { assert(1 + 1 == 2) }\ntest \"empty\" { }\n",
    "nested_blocks": "fn f(x: Int) -> Int {\n  if x > 0 {\n    if x > 10 {\n      let a = { let b = 1; { let c = 2; b + c } }\n      return a\n    }\n  } else {\n    while x < 0 { x += 1 }\n  }\n  x\n}\n",
    "deep_nesting_ok": "fn f() -> Int { " + "if true { " * 20 + "1" + " }" * 20 + " }\n",
    "generic_methods": "impl<T> P<T> { fn get<U: Show>(self, u: U) -> T { self.x } }\nfn f<T: Show + Clone + Debug>(x: T) where_placeholder() {}\n",
    "error_missing_expr": "fn main() { let x = }\n",
    "error_bad_param": "fn main( {\n",
    "error_unclosed_brace": "fn main() {\n  let x = 1\n",
    "error_extra_token": "fn main() {}\n}\n",
    "error_bad_pattern": "fn f(x: Int) { match x { => 1 } }\n",
    "error_missing_fn_name": "fn (a: Int) {}\n",
    "error_param_no_type": "fn f(a) {}\n",
    "error_struct_lit_in_if": "fn f() { let x = if cond { 1 } else { 2 } }\n",
    "error_guard_if_let": "fn f() { if let Some(v) if v { } }\n",
    "error_guard_while_let": "fn f() { while let Some(v) = x if v { } }\n",
    "error_attr_unknown": "#[foo]\nfn f() {}\n",
    "error_attr_dup": "#[repr(C, C)]\nstruct S {}\n",
    "error_attr_panic_args": "#[panic_handler(1)]\nfn f() {}\n",
    "error_attr_dup_hook": "#[panic_handler]\n#[panic_handler]\nfn f() {}\n",
    "error_repr_on_fn": "#[repr(C)]\nfn f() {}\n",
    "error_attr_unattached": "#[repr(C)]\n;\n",
    "error_repr_empty": "#[repr()]\nstruct S {}\n",
    "error_repr_align": "#[repr(align(3))]\nstruct S {}\n",
    "error_link_unclosed": "#[link_name = \"a\"\n",
    "error_generic_trait": "trait T<X> {}\n",
    "error_generic_alias": "type T<X> = Int\n",
    "error_impl_trait_for": "impl Foo<Int> for Bar {}\n",
    "error_range_missing_hi": "fn f(x: Int) { match x { 1..= => 1 } }\n",
    "error_bare_dots_pattern": "fn f(x: Int) { match x { .. => 1 } }\n",
    "error_struct_rest_not_last": "struct P { x: Int }\nfn f(p: P) { match p { P { .., x } => 1 } }\n",
    "error_lex_string": "fn main() { let s = \"abc\n}\n",
    "error_lex_escape": "fn main() { let s = \"a\\q\" }\n",
    "error_lex_number": "fn main() { let x = 0xzz }\n",
    "error_lex_stray": "fn main() { let x = @ }\n",
    "error_lex_comment": "fn main() { /* oops\n}\n",
    "error_toplevel_stmt": "let x = 1\n",
    "error_deep_nesting": "fn f() { let x = " + "(" * 300 + "1" + ")" * 300 + " }\n",
    # 2.0 M3 syntax: impl Trait, where clauses, supertraits, associated type
    # defaults, type-prefixed turbofish paths.
    "impl_trait_where": "trait Base { type Item; }\ntrait Sub: Base + Other {\n  type Item = Int;\n  type Other: Show + Clone = String;\n  fn m(self);\n}\nfn f(x: impl Show) -> impl Clone { x }\nfn g<__impl0, T>(a: impl Show + Clone, b: T) -> T where T: Tr + Base, T: Tr { b }\nfn h<T>(x: T) where T: Show, { x }\nstruct S<T> where T: Show { x: T }\nenum E<T> where T: Clone { A(T) }\nimpl<T> S<T> where T: Show { fn m(self) {} }\nextern \"C\" fn ext<T>(x: T) where T: Show;\ntrait Tr { fn m<U>(x: U) where U: Show; }\n",
    "impl_trait_types": "struct S { x: impl Show }\nfn f() { let a: impl Show = 1; let b: Array<impl Show> = []; let c: Map<Int, impl Show> = Map {} }\n",
    "where_bounds_merge": "fn f<T: A, U: B + A>(x: T, y: U) where T: B, T: A, U: C { }\n",
    "turbofish_paths": "fn f() { let a = Foo::bar::<Int>(1); let b = Enum::<Int>::Variant; let c = Set::<Int>::new(); let d = Foo::<Int>::bar; let e = Map::<Int, String>::new() }\n",
    "error_turbofish_no_paren": "fn f() { let a = size_of::<Int> }\n",
    "error_impl_trait_no_name": "fn f(x: impl) {}\n",
    "error_where_no_name": "fn f<T>() where {}\n",
    "error_where_unknown_param": "fn f<T>() where U: Show {}\n",
    "error_where_no_colon": "fn f<T>() where T Show {}\n",
    "error_where_generic_bound": "fn f<T>() where T: Tr<X> {}\n",
    "error_trait_empty_supertraits": "trait T: {}\n",
    # NUL bytes: lexer errors must truncate the message at the first NUL like
    # C++ CompileError::what(); success strings keep and escape the NUL.
    "error_lex_nul_stray": "fn main() {\x00}\n",
    "error_lex_nul_escape": 'fn main() { let s = "\\\x00" }\n',
    "nul_in_string": 'fn main() { let s = "a\x00b" }\n',
    "nul_in_comment": "// \x00\nfn main() {}\n",
    "nul_in_metadata": "import \"x\x00y.hydro\"\n#[link_name = \"s\x00t\"]\nextern \"C\" fn f();\ntest \"a\x00b\" { }\nfn main() { let s = \"q\x00r\" }\n",
}


def sig(data: bytes, limit: int = 200) -> str:
    return repr(data[:limit])


def first_diff(a: bytes, b: bytes, context: int = 2, width: int = 240) -> list[str]:
    """Return human-readable lines around the first differing dump line."""
    al = a.decode("utf-8", "replace").splitlines()
    bl = b.decode("utf-8", "replace").splitlines()
    n = min(len(al), len(bl))
    idx = n
    for i in range(n):
        if al[i] != bl[i]:
            idx = i
            break
    if idx == n and len(al) == len(bl):
        return []
    total = max(len(al), len(bl))
    lo = max(0, idx - context)
    hi = min(total, idx + context + 1)
    out: list[str] = []
    for i in range(lo, hi):
        a_line = al[i] if i < len(al) else "<missing>"
        b_line = bl[i] if i < len(bl) else "<missing>"
        if a_line != b_line:
            out.append(f"line {i + 1}:")
            out.append(f"  oracle: {a_line[:width]}")
            out.append(f"  H     : {b_line[:width]}")
        else:
            out.append(f"line {i + 1}: {a_line[:width]}")
    return out


def source_hint(path: pathlib.Path, a: bytes, b: bytes) -> str:
    """Map the first differing dump line's @line:col / loc=line:col to source."""
    al = a.decode("utf-8", "replace").splitlines()
    bl = b.decode("utf-8", "replace").splitlines()
    n = min(len(al), len(bl))
    for i in range(n):
        if al[i] != bl[i]:
            for text in (al[i], bl[i]):
                m = re.search(r"@(\d+):(\d+)", text) or re.search(r"loc=(\d+):(\d+)", text)
                if m:
                    line_no = int(m.group(1))
                    col_no = int(m.group(2))
                    try:
                        src_lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
                    except OSError:
                        return ""
                    if 1 <= line_no <= len(src_lines):
                        return f"source {line_no}:{col_no}: {src_lines[line_no - 1].strip()[:180]}"
            break
    return ""


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", "--hydrogen", dest="compiler", default=str(ROOT / "build" / "hydrogen"))
    ap.add_argument("--skip-corpus", action="store_true")
    ap.add_argument("--filter", default="")
    ap.add_argument("--keep-work", action="store_true")
    ap.add_argument("--timeout", type=int, default=60)
    args = ap.parse_args()

    compiler = pathlib.Path(args.compiler).resolve()
    if not compiler.is_file():
        print(f"FAIL  compiler missing: {compiler}")
        return 1
    if not AST_MAIN.is_file():
        print(f"FAIL  missing H AST dumper: {AST_MAIN}")
        return 1
    if shutil.which("g++") is None:
        print("FAIL  g++ is required to build the C++ AST oracle")
        return 1

    work = pathlib.Path(tempfile.mkdtemp(prefix="hydrogen_ast_"))
    passed = failed = 0
    report_lines: list[str] = []
    keep_work = args.keep_work

    def check(name: str, ok: bool, detail: str = "") -> None:
        nonlocal passed, failed
        if ok:
            passed += 1
            print(f"PASS  {name}")
        else:
            failed += 1
            print(f"FAIL  {name}")
            if detail:
                for line in detail.rstrip().splitlines()[:40]:
                    print("      " + line)
            report_lines.append(f"FAIL {name}\n{detail}\n")

    try:
        ast_bin = work / "ast_dump_h"
        r = subprocess.run([str(compiler), "build", str(AST_MAIN), "-o", str(ast_bin)],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=300)
        check("stage0 hydrogen builds H AST dumper", r.returncode == 0 and ast_bin.is_file(),
              f"exit={r.returncode}\n{r.stdout.decode('utf-8', 'replace')}\n{r.stderr.decode('utf-8', 'replace')}")
        if not ast_bin.is_file():
            return 1

        oracle_bin = work / "ast_dump_cpp"
        r = subprocess.run(["g++", "-std=c++20", "-O2", f"-I{ROOT / 'src'}", str(ORACLE_CPP),
                            str(ROOT / "src" / "lexer.cpp"), str(ROOT / "src" / "parser.cpp"),
                            "-o", str(oracle_bin)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=300)
        check("build C++ AST dump oracle", r.returncode == 0 and oracle_bin.is_file(),
              f"exit={r.returncode}\n{r.stderr.decode('utf-8', 'replace')}")
        if not oracle_bin.is_file():
            return 1

        def compare(label: str, path: pathlib.Path) -> bool:
            try:
                a = subprocess.run([str(oracle_bin), str(path)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=args.timeout)
                b = subprocess.run([str(ast_bin), str(path)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=args.timeout)
            except subprocess.TimeoutExpired:
                check(label, False, "TIMEOUT")
                return False
            ok = a.returncode == 0 and b.returncode == 0 and a.stdout == b.stdout
            if not ok:
                detail = [
                    f"oracle rc={a.returncode} bytes={len(a.stdout)} err={sig(a.stderr)}",
                    f"H      rc={b.returncode} bytes={len(b.stdout)} err={sig(b.stderr)}",
                ]
                detail.extend(first_diff(a.stdout, b.stdout))
                hint = source_hint(path, a.stdout, b.stdout)
                if hint:
                    detail.append(hint)
                check(label, False, "\n".join(detail))
            return ok

        synth_dir = work / "synthetic"
        synth_dir.mkdir()
        synth_ok = 0
        for name, src in SYNTHETIC_CASES.items():
            p = synth_dir / f"{name}.hydro"
            p.write_bytes(src.encode("utf-8"))
            if compare(f"synthetic {name}", p):
                synth_ok += 1
        check(f"synthetic AST cases: {synth_ok}/{len(SYNTHETIC_CASES)} identical", synth_ok == len(SYNTHETIC_CASES))

        corpus_total = 0
        if not args.skip_corpus:
            files: list[pathlib.Path] = []
            for base in ("tests", "examples", "stdlib", "selfhost"):
                files.extend(sorted((ROOT / base).rglob("*.hydro")))
            if args.filter:
                files = [f for f in files if args.filter in str(f)]
            corpus_total = len(files)
            corpus_ok = 0
            failed_files: list[pathlib.Path] = []
            for f in files:
                try:
                    a = subprocess.run([str(oracle_bin), str(f)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=args.timeout)
                    b = subprocess.run([str(ast_bin), str(f)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=args.timeout)
                except subprocess.TimeoutExpired:
                    failed_files.append(f)
                    if len(failed_files) <= 12:
                        check(f"corpus {f.relative_to(ROOT)}", False, "TIMEOUT")
                    continue
                if a.returncode == 0 and b.returncode == 0 and a.stdout == b.stdout:
                    corpus_ok += 1
                else:
                    failed_files.append(f)
                    if len(failed_files) <= 12:
                        detail = [
                            f"oracle rc={a.returncode} bytes={len(a.stdout)} err={sig(a.stderr)}",
                            f"H      rc={b.returncode} bytes={len(b.stdout)} err={sig(b.stderr)}",
                        ]
                        detail.extend(first_diff(a.stdout, b.stdout))
                        hint = source_hint(f, a.stdout, b.stdout)
                        if hint:
                            detail.append(hint)
                        check(f"corpus {f.relative_to(ROOT)}", False, "\n".join(detail))
            check(f"corpus: {corpus_ok}/{corpus_total} .hydro files dump identically", corpus_ok == corpus_total)
            if len(failed_files) > 12:
                print(f"      ... {len(failed_files) - 12} more corpus mismatches (first 12 shown)")
            if failed_files:
                report_lines.append("corpus mismatches:\n" + "\n".join(str(x) for x in failed_files) + "\n")

        print(f"\nAST SUMMARY: {passed} passed, {failed} failed, {passed + failed} total"
              + ("" if args.skip_corpus else f" (corpus files: {corpus_total})"))
        if report_lines:
            # Keep the work dir on failures so the full dumps and mismatch
            # report remain available for minimisation/debugging.
            keep_work = True
            report_path = work / "mismatches.txt"
            report_path.write_text("\n".join(report_lines), encoding="utf-8")
            print(f"mismatch report: {report_path}")
        if keep_work:
            print(f"work dir kept: {work}")
        return 1 if failed else 0
    finally:
        if not keep_work:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
