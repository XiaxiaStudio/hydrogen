#!/bin/bash
# Build an ASan/UBSan-instrumented compiler, run frontend checks and native
# backend builds under it, then run representative programs through the
# sanitized compiler pipeline.  (There is no generated C++ runtime anymore.)
set -euo pipefail
cd "$(dirname "$0")/.."

mkdir -p build
echo "[1/3] building sanitized compiler ..."
g++ -std=gnu++20 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fwrapv -Isrc \
    src/lexer.cpp src/parser.cpp src/types.cpp src/sema.cpp src/common.cpp \
    src/manifest.cpp src/settings.cpp src/arm64.cpp src/native_runtime.cpp src/native_rt_str.cpp \
    src/native_rt_float.cpp src/native_rt_map.cpp src/native_rt_io.cpp \
    src/native_rt_json.cpp src/native_rt_math.cpp src/native_rt_net.cpp \
    src/native_rt_thread.cpp src/native_ffi.cpp src/native_rt_ffi.cpp \
    src/native_codegen.cpp src/x64.cpp src/x64_win.cpp src/x64_runtime.cpp \
    src/x64_codegen.cpp src/pe64.cpp \
    src/fmt.cpp src/lsp.cpp src/main.cpp \
    -o build/hydrogen_asan

echo "[2/3] frontend scan ..."
sanitizer_hit=0
while IFS= read -r f; do
    err="$(mktemp)"
    ASAN_OPTIONS=detect_leaks=0 ./build/hydrogen_asan check "$f" >/dev/null 2>"$err" || true
    if grep -qE 'AddressSanitizer|runtime error:|UndefinedBehaviorSanitizer' "$err"; then
        echo "SANITIZER ERROR while checking $f"
        head -n 30 "$err"
        sanitizer_hit=1
    fi
    rm -f "$err"
done < <(find tests/run tests/compile_fail tests/test_blocks tests/native tests/fmt examples -name '*.hydro' | sort)
if [ "$sanitizer_hit" -ne 0 ]; then
    echo "frontend sanitizer scan failed"
    exit 1
fi

echo "[2b/3] native backend build scan (sanitized compiler) ..."
mkdir -p .hydrogen/sanitize_native
for f in tests/native/*.hydro tests/native_probes/*.hydro tests/run/*.hydro; do
    err="$(mktemp)"
    ASAN_OPTIONS=detect_leaks=0 ./build/hydrogen_asan build "$f" --backend=native \
        -o .hydrogen/sanitize_native/bin >/dev/null 2>"$err" || true
    if grep -qE 'AddressSanitizer|runtime error:|UndefinedBehaviorSanitizer' "$err"; then
        echo "SANITIZER ERROR while compiling native $f"
        head -n 30 "$err"
        sanitizer_hit=1
    fi
    rm -f "$err"
done
if [ "$sanitizer_hit" -ne 0 ]; then
    echo "native backend sanitizer scan failed"
    exit 1
fi

echo "[3/3] native program pipeline scan (sanitized compiler) ..."
runtime_tests=(
    basic collections errors generics traits generic_methods generic_method_generic_fn
    more closures_loops higher_order_values map_fn flow control misc types_order
    functions generic_enum generics_more traits_more traits_generic_more alias3
    int_limits slices infer_literals reduce_fn match_neg bool_array filled
    concrete_trait_impl generic_enum_static readme_sample readme_sample2 threads
    json_builtins sys_builtins
)
for t in "${runtime_tests[@]}"; do
    f="tests/run/$t.hydro"
    if ! ASAN_OPTIONS=detect_leaks=0 \
        ./build/hydrogen_asan run "$f" --backend=native >/dev/null 2>/tmp/hydrogen_sanitize_err.txt; then
        echo "SANITIZER PIPELINE FAILURE: $f"
        head -n 30 /tmp/hydrogen_sanitize_err.txt
        exit 1
    fi
done

echo "[3b/3] x86-64 MVP via sanitized compiler + qemu ..."
if [ -f tests/x64/run_x64_tests.py ]; then
    if ! HYDROGEN_BIN="$PWD/build/hydrogen_asan" ASAN_OPTIONS=detect_leaks=0 \
        python3 tests/x64/run_x64_tests.py >/tmp/hydrogen_x64_sanitize.log 2>&1; then
        echo "X64 SANITIZER TEST FAILURE"
        tail -n 40 /tmp/hydrogen_x64_sanitize.log
        exit 1
    fi
    tail -n 2 /tmp/hydrogen_x64_sanitize.log
fi

echo "sanitizer checks passed"
