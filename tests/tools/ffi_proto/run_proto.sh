#!/usr/bin/env bash
# Build and run the independent FFI dynamic-ELF prototype.
#
#   tests/tools/ffi_proto/run_proto.sh [--no-throw-probe]
#
# The compiler-side generator is built with g++ (the prototype tool itself),
# but every target ELF it emits is produced entirely by our own code in
# ffi_demo_dynamic.cpp; only the system ld.so/libc/libm/libstdc++ (and the
# user C++ test library built here) are used at run time.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
build="$here/build"
mkdir -p "$build"

CXX=${CXX:-g++}
echo "== [1/7] build prototype generator =="
"$CXX" -std=gnu++20 -O2 -Wall -Wextra -I"$root/src" \
    "$here/ffi_demo_dynamic.cpp" "$root/src/arm64.cpp" \
    -o "$build/ffi_demo_dynamic"

echo "== [2/7] build C++ test shared library (user FFI target) =="
"$CXX" -std=gnu++20 -O2 -fPIC -shared -Wl,-soname,libffi_proto_cpp.so \
    "$here/proto_cpp_lib.cpp" -o "$build/libffi_proto_cpp.so"

echo "== [3/7] generate dynamic ELF for ffi_demo (libc/libm) =="
"$build/ffi_demo_dynamic" ffi "$build/ffi_demo_dynamic.elf"

echo "== [4/7] run ffi_demo equivalent =="
out=$("$build/ffi_demo_dynamic.elf")
printf '%s\n' "$out"
expected=$(cat "$root/tests/run/ffi_demo.out")
if [ "$out" != "$expected" ]; then
    echo "MISMATCH: expected:" >&2
    printf '%s\n' "$expected" >&2
    exit 1
fi
echo "ffi_demo output matches tests/run/ffi_demo.out"

echo "== [5/7] generate and run C++ shared-library program =="
"$build/ffi_demo_dynamic" cpp "$build/ffi_cpp_dynamic.elf"
LD_LIBRARY_PATH="$build${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "$build/ffi_cpp_dynamic.elf" \
    | tee "$build/ffi_cpp_dynamic.out"
cat > "$build/ffi_cpp_dynamic.expected" <<'EOF'
cpp_add=42
cpp_add_neg=-17
cpp_str_len=8
cpp_scale=21
cpp_catch=-1
cpp_init=1
EOF
if ! diff -u "$build/ffi_cpp_dynamic.expected" "$build/ffi_cpp_dynamic.out"; then
    echo "MISMATCH in C++ FFI output" >&2
    exit 1
fi
echo "C++ shared-library output matches expected"

echo "== [6/7] negative control: cpp-noext (no sxtw on C int returns) =="
"$build/ffi_demo_dynamic" cpp-noext "$build/ffi_cpp_noext.elf" >/dev/null
echo "expected cpp_add_neg=-17 cpp_catch=-1, but without the C ABI extension the"
echo "callee's zero-extended w0 is read as a 64-bit Int:"
LD_LIBRARY_PATH="$build${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "$build/ffi_cpp_noext.elf" || true

if [ "${1:-}" != "--no-throw-probe" ]; then
    echo "== [7/7] exception-crossing probe (expected: std::terminate, no unwinding through H) =="
    "$build/ffi_demo_dynamic" throw "$build/ffi_throw_probe.elf" >/dev/null
    # Run via python3 so the shell does not print its own "Aborted" job notice.
    python3 - "$build/ffi_throw_probe.elf" "$build" <<'PY'
import os, subprocess, sys
binary, build = sys.argv[1], sys.argv[2]
env = os.environ.copy()
env["LD_LIBRARY_PATH"] = build + (":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
p = subprocess.run([binary], capture_output=True, text=True, env=env)
print(f"throw probe exit code: {p.returncode} (-6 = SIGABRT)")
print("throw probe stderr:")
for line in p.stderr.splitlines():
    print("  " + line)
print("the C++ exception cannot unwind through the H/_start frame (no .eh_frame)")
PY
fi

echo "== prototype OK =="
