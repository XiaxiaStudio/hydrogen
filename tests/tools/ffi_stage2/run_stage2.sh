#!/usr/bin/env bash
# FFI stage-2 integration test (header ABI inference + DSO validation/RUNPATH).
#
#   tests/tools/ffi_stage2/run_stage2.sh
#
# Builds the fixture C and C++ shared libraries with the system compiler (the
# only external tools used by this test; the target H programs themselves are
# emitted by Hydrogen's native backend without a C compiler/linker), then runs
# the H demos and negative diagnostics. Also builds/runs the standalone unit
# tests (ffi_stage2_test.cpp, ffi_prod_test.cpp) and the independent dynamic
# ELF prototype regression (ffi_proto/run_proto.sh) unless SKIP_PROTO=1.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
hy="$root/build/hydrogen"
cc=${CC:-gcc}
cxx=${CXX:-g++}
build="$here/build"

fail() {
    echo "FAIL: $*" >&2
    exit 1
}

if [ ! -x "$hy" ]; then
    echo "== building hydrogen compiler =="
    make -C "$root" -j4 >/dev/null
fi

rm -rf "$build" "$here/.hydrogen"
mkdir -p "$build"

echo "== [1] unit tests: header parser / ABI checks / ELF reader / RUNPATH =="
"$cxx" -std=gnu++20 -O2 -I"$root/src" \
    "$root/tests/tools/ffi_stage2_test.cpp" "$root/src/native_ffi.cpp" "$root/src/arm64.cpp" \
    -o "$build/ffi_stage2_test"
"$build/ffi_stage2_test" | tail -1

echo "== [2] build fixture shared libraries =="
"$cc" -std=c11 -O2 -fno-builtin -fPIC -shared -Wl,-soname,libstage2_c.so \
    -o "$build/libstage2_c.so" "$here/stage2_c_lib.c"
"$cxx" -std=gnu++20 -O2 -fPIC -shared -Wl,-soname,libstage2_cpp.so \
    -o "$build/libstage2_cpp.so" "$here/stage2_cpp_lib.cpp"
"$cc" -std=c11 -O2 -fno-builtin -fPIC -shared \
    -o "$build/libstage2_nosoname.so" "$here/stage2_c_lib.c"
echo "built libstage2_c.so (SONAME), libstage2_cpp.so (SONAME), libstage2_nosoname.so"

echo "== [3] C library: header-inferred ABI, no --ffi-abi =="
out=$(cd "$here" && "$hy" run demo_c.hydro --backend=native --include stage2_c.h \
    --link build/libstage2_c.so)
printf '%s\n' "$out" | diff -u "$here/demo_c.expected" -
echo "demo_c output matches (int->s32 negative values, unsigned, size_t, long long, double, bool, char*, void, 6 params, opaque handle, macro-skipped fallback)"

echo "== [4] header/library search + SONAME + DT_RUNPATH from another cwd =="
(cd "$root" && "$hy" build tests/tools/ffi_stage2/demo_c.hydro --backend=native \
    --include stage2_c.h --link tests/tools/ffi_stage2/build/libstage2_c.so \
    -o "$build/demo_c.bin") >/dev/null
readelf -d "$build/demo_c.bin" > "$build/demo_c.dyn"
grep -q 'Shared library: \[libstage2_c.so\]' "$build/demo_c.dyn" || fail "DT_NEEDED does not use SONAME"
grep -q 'Shared library: \[libc.so.6\]' "$build/demo_c.dyn" || fail "DT_NEEDED libc.so.6 missing"
grep -q 'Shared library: \[libm.so.6\]' "$build/demo_c.dyn" || fail "DT_NEEDED libm.so.6 missing"
grep -q "RUNPATH.*\[$build\]" "$build/demo_c.dyn" || { cat "$build/demo_c.dyn"; fail "DT_RUNPATH missing"; }
out=$(cd /tmp && "$build/demo_c.bin")
printf '%s\n' "$out" | diff -u "$here/demo_c.expected" -
echo "binary runs from /tmp with DT_NEEDED=SONAME and DT_RUNPATH=<library dir>"

echo "== [5] no-SONAME library falls back to basename + DT_RUNPATH =="
(cd "$here" && "$hy" build demo_c.hydro --backend=native --include stage2_c.h \
    --link build/libstage2_nosoname.so -o "$build/demo_nosoname.bin") >/dev/null
readelf -d "$build/demo_nosoname.bin" | grep -q 'Shared library: \[libstage2_nosoname.so\]' \
    || fail "no-SONAME library DT_NEEDED should be its basename"
readelf -d "$build/demo_nosoname.bin" | grep -q "RUNPATH.*\[$build\]" \
    || fail "no-SONAME library RUNPATH missing"
out=$(cd /tmp && "$build/demo_nosoname.bin")
printf '%s\n' "$out" | diff -u "$here/demo_c.expected" -
echo "no-SONAME library works from /tmp via DT_RUNPATH"

echo "== [6] LD_LIBRARY_PATH lookup + -l<name> resolution =="
(cd "$here" && LD_LIBRARY_PATH="$build" "$hy" build demo_c.hydro --backend=native \
    --include stage2_c.h --link libstage2_c.so -o "$build/demo_ldpath.bin") >/dev/null
(cd "$here" && LD_LIBRARY_PATH="$build" "$hy" build demo_c.hydro --backend=native \
    --include stage2_c.h --link -lstage2_c -o "$build/demo_l.bin") >/dev/null
readelf -d "$build/demo_l.bin" | grep -q 'Shared library: \[libstage2_c.so\]' \
    || fail "-lstage2_c should resolve DT_SONAME"
for b in "$build/demo_ldpath.bin" "$build/demo_l.bin"; do
    out=$(cd /tmp && "$b")
    printf '%s\n' "$out" | diff -u "$here/demo_c.expected" - || fail "$b output mismatch"
done
echo "bare name and -l<name> found through LD_LIBRARY_PATH; RUNPATH makes binaries location-independent"

echo "== [7] --ffi-abi explicit override beats header prototype =="
neg=$(cd "$here" && "$hy" run demo_c.hydro --backend=native --include stage2_c.h \
    --link build/libstage2_c.so --ffi-abi sc_neg=u32 | grep '^neg=')
[ "$neg" = "neg=4294967289" ] || fail "sc_neg=u32 override not applied (got '$neg')"
echo "neg=4294967289 (header says int/s32, explicit --ffi-abi u32 wins)"

echo "== [8] header prototype beats built-in ABI table =="
out=$(cd "$here" && "$hy" run demo_override.hydro --backend=native \
    --include stage2_override.h --link build/libstage2_c.so)
[ "$out" = "abs=5000000000" ] || fail "header long abs(long) should override builtin abs=s32 (got '$out')"
echo "abs=5000000000 (header long -> s64 overrides built-in abs -> s32)"

echo "== [9] C++ shared library (extern \"C\" wrappers, --link stdc++, exception caught) =="
out=$(cd "$here" && "$hy" run demo_cpp.hydro --backend=native --include stage2_cpp.h \
    --link build/libstage2_cpp.so --link stdc++)
printf '%s\n' "$out" | diff -u "$here/demo_cpp.expected" -
(cd "$here" && "$hy" build demo_cpp.hydro --backend=native --include stage2_cpp.h \
    --link build/libstage2_cpp.so --link stdc++ -o "$build/demo_cpp.bin") >/dev/null
readelf -d "$build/demo_cpp.bin" | grep -q 'Shared library: \[libstdc++.so.6\]' || fail "stdc++ mapping missing"
out=$(cd /tmp && "$build/demo_cpp.bin")
printf '%s\n' "$out" | diff -u "$here/demo_cpp.expected" -
echo "C++ library output matches from fixture dir and /tmp"

echo "== [10] negative diagnostics: prototype mismatches, float, missing symbols =="
check_fail() {
    local desc="$1" pattern="$2"
    shift 2
    if "$@" >"$build/diag.out" 2>"$build/diag.err"; then
        fail "$desc: unexpected success"
    fi
    if ! grep -q -- "$pattern" "$build/diag.err"; then
        cat "$build/diag.err" >&2
        fail "$desc: missing diagnostic pattern: $pattern"
    fi
    echo "  ok: $desc"
}
cd "$here"
check_fail "parameter type mismatch" "parameter 1 has Hydrogen type 'Float'" \
    "$hy" build bad_param.hydro --backend=native --include stage2_c.h --link build/libstage2_c.so -o "$build/x"
grep -q "int sc_add(int, int)" "$build/diag.err" || fail "diagnostic lacks C signature"
grep -q "stage2_c.h:" "$build/diag.err" || fail "diagnostic lacks header location"
check_fail "return type mismatch" "return type Hydrogen 'Int'" \
    "$hy" build bad_ret.hydro --backend=native --include stage2_c.h --link build/libstage2_c.so -o "$build/x"
check_fail "parameter count mismatch" "parameter count mismatch" \
    "$hy" build bad_count.hydro --backend=native --include stage2_c.h --link build/libstage2_c.so -o "$build/x"
check_fail "C float parameter rejected" "C 'float' is not supported" \
    "$hy" build bad_float.hydro --backend=native --include stage2_c.h --link build/libstage2_c.so -o "$build/x"
check_fail "C float return rejected" "return type Hydrogen 'Float'" \
    "$hy" build bad_float_ret.hydro --backend=native --include stage2_c.h --link build/libstage2_c.so -o "$build/x"
grep -q "C 'float' is not supported" "$build/diag.err" || fail "float-return diagnostic lacks note"
check_fail "Unit return requires void" "Unit requires a C function returning 'void'" \
    "$hy" build bad_unit.hydro --backend=native --include stage2_c.h --link build/libstage2_c.so -o "$build/x"
check_fail "missing symbol (not in any header)" "not defined by the linked libraries" \
    "$hy" build missing_symbol.hydro --backend=native --include stage2_c.h --link build/libstage2_c.so -o "$build/x"
grep -q "sc_missing" "$build/diag.err" || fail "missing-symbol diagnostic lacks symbol name"
grep -q "libstage2_c.so" "$build/diag.err" || fail "missing-symbol diagnostic lacks searched libs"
check_fail "missing symbol (declared in header but absent from library)" "not defined by the linked libraries" \
    "$hy" build missing_declared.hydro --backend=native --include stage2_c.h --link build/libstage2_c.so -o "$build/x"
grep -q "sc_declared_only" "$build/diag.err" || fail "missing-declared diagnostic lacks symbol name"
check_fail "static archive rejected" "static library" \
    "$hy" build demo_c.hydro --backend=native --include stage2_c.h --link build/foo.a -o "$build/x"
check_fail "unresolvable -l<name> rejected" "cannot find library" \
    "$hy" build demo_c.hydro --backend=native --include stage2_c.h --link -lnope_stage2 -o "$build/x"
cat > "$build/missing_cpp.hydro" <<'HY'
extern "C" fn scpp_missing(x: Int) -> Int;

fn main() {
    println("{}", scpp_missing(1))
}
HY
check_fail "missing symbol with C++/libstdc++ dependency closure" "not defined by the linked libraries" \
    "$hy" build "$build/missing_cpp.hydro" --backend=native --include stage2_cpp.h \
    --link build/libstage2_cpp.so --link stdc++ -o "$build/x"
grep -q "libstdc++.so.6" "$build/diag.err" || fail "missing-symbol diagnostic should list libstdc++"

echo "== [11] missing header is tolerated (built-in ABI table still applies) =="
out=$(cd "$here" && "$hy" run demo_missing_header.hydro --backend=native --include definitely_missing_header.h)
[ "$out" = "strlen=8" ] || fail "missing header fallback (got '$out')"
echo "strlen=8 with nonexistent header (builtin strlen -> u64 fallback)"

echo "== [12] existing FFI behavior: ffi_demo with system headers (native + auto) =="
flags=$(cat "$root/tests/run/ffi_demo.flags")
out=$(cd "$root" && "$hy" run tests/run/ffi_demo.hydro --backend=native $flags)
printf '%s\n' "$out" | diff -u "$root/tests/run/ffi_demo.out" -
out=$(cd "$root" && "$hy" run tests/run/ffi_demo.hydro --backend=auto $flags)
printf '%s\n' "$out" | diff -u "$root/tests/run/ffi_demo.out" -
echo "ffi_demo native + auto outputs match (system headers parsed, builtin fallback for macro-declared sin/cos)"

echo "== [13] manifest [ffi] includes/libs + [ffi.abi] =="
proj="$build/proj"
mkdir -p "$proj/src"
cp "$here/stage2_c.h" "$proj/stage2_c.h"
cp "$build/libstage2_c.so" "$proj/libstage2_c.so"
cat > "$proj/hydrogen.toml" <<'TOML'
[package]
name = "stage2proj"
version = "0.1.0"
entry = "src/main.hydro"

[dependencies]

[ffi]
includes = ["stage2_c.h"]
libs = ["libstage2_c.so"]

[ffi.abi]
sc_neg = "u32"
TOML
cat > "$proj/src/main.hydro" <<'HY'
extern "C" fn sc_neg(x: Int) -> Int;
extern "C" fn sc_add(a: Int, b: Int) -> Int;

fn main() {
    println("add={}", sc_add(-20, 3))
    println("neg={}", sc_neg(7))
}
HY
out=$(cd "$proj" && "$hy" run --backend=native)
expected=$(printf 'add=-17\nneg=4294967289')
[ "$out" = "$expected" ] || fail "manifest ffi/abi run: got '$out'"
out=$(cd "$proj" && "$hy" run --backend=native --ffi-abi sc_neg=s32)
expected=$(printf 'add=-17\nneg=-7')
[ "$out" = "$expected" ] || fail "CLI --ffi-abi should win over manifest [ffi.abi]: got '$out'"
echo "manifest includes/libs/abi work; CLI --ffi-abi overrides manifest [ffi.abi]"

echo "== [14] existing FFI production self-test (ffi_prod_test.cpp) =="
"$cxx" -std=gnu++20 -O2 -I"$root/src" "$root/tests/tools/ffi_prod_test.cpp" \
    "$root/src/native_ffi.cpp" "$root/src/arm64.cpp" -o "$build/ffi_prod_test"
"$build/ffi_prod_test" | tail -1

if [ "${SKIP_PROTO:-0}" != "1" ]; then
    echo "== [15] existing dynamic-ELF prototype regression (ffi_proto) =="
    (cd "$root" && bash tests/tools/ffi_proto/run_proto.sh --no-throw-probe >"$build/proto.log" 2>&1) \
        || { tail -30 "$build/proto.log" >&2; fail "ffi_proto regression failed"; }
    grep -q 'prototype OK' "$build/proto.log" || { tail -20 "$build/proto.log" >&2; fail "ffi_proto did not finish"; }
    echo "ffi_proto OK"
fi

rm -rf "$here/.hydrogen"
echo
echo "all FFI stage-2 integration tests passed"
