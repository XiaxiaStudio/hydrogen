#!/usr/bin/env python3
"""Independent differential test for the Hydrogen native Float formatter.

Builds the standalone test harness `tests/tools/rt_float_test.cpp` (which emits
an AArch64 ELF containing emitNativeRuntime + emitNativeFloatRuntime and runs
it), generates a large case file of IEEE-754 double bit patterns, and compares
the native output byte-for-byte against two C++ / glibc references compiled on
the host:

  * a tiny C++ program printing each value with
      std::cout << std::setprecision(15) << v
    (exactly what the Hydrogen C++ backend does), and
  * the same program using snprintf("%.15g") (glibc's printf rules).

Everything is compared as raw bytes, one formatted value per line.  The script
also prints a table of the required benchmark values (PI, sqrt(2), 2*PI, 4*PI,
1/3, 1e6, 1e15, 1e-5, 1e-4, 1.23456789012345, nan/inf/-0, ...).

Usage (from the repository root):
  python3 tests/tools/rt_float_compare.py
  python3 tests/tools/rt_float_compare.py --count 10000 --seed 7
  python3 tests/tools/rt_float_compare.py --bin /tmp/rt_float_test --count 2000

Exit status: 0 if native output matches both references on every case,
1 otherwise, 2 on setup errors.
"""

import argparse
import math
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "src"
TEST_CPP = ROOT / "tests" / "tools" / "rt_float_test.cpp"
DEFAULT_BIN = Path("/tmp/rt_float_test")

REF_CPP = r"""
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <string>

// Reads one 64-bit hex bit pattern per line from argv[1] and prints one value
// per line: std::cout << std::setprecision(15) << v, or with --printf,
// snprintf("%.15g").  Both must agree for the C++ backend reference.
int main(int argc, char** argv) {
    if (argc < 2) return 2;
    bool usePrintf = (argc >= 3 && std::string(argv[2]) == "--printf");
    FILE* in = std::fopen(argv[1], "r");
    if (!in) return 2;
    char line[256];
    while (std::fgets(line, sizeof line, in)) {
        std::string s(line);
        // Skip blank / comment lines.
        size_t b = s.find_first_not_of(" \t\r\n");
        if (b == std::string::npos || s[b] == '#') continue;
        uint64_t bits = std::strtoull(s.c_str() + b, nullptr, 16);
        double v;
        std::memcpy(&v, &bits, sizeof v);
        if (usePrintf) {
            std::printf("%.15g\n", v);
        } else {
            std::cout << std::setprecision(15) << v << '\n';
        }
    }
    std::fclose(in);
    return 0;
}
"""


def run(cmd, **kw):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, **kw)


def build_test_binary(bin_path: Path, rebuild: bool) -> None:
    if bin_path.exists() and not rebuild:
        return
    bin_path.parent.mkdir(parents=True, exist_ok=True)
    cmd = [
        "g++", "-std=gnu++20", "-O1", f"-I{SRC}",
        str(TEST_CPP),
        str(SRC / "native_rt_float.cpp"),
        str(SRC / "native_runtime.cpp"),
        str(SRC / "arm64.cpp"),
        "-o", str(bin_path),
    ]
    print("[build] " + " ".join(cmd))
    p = run(cmd)
    if p.returncode != 0:
        sys.stderr.write(p.stderr.decode("utf-8", "replace"))
        raise SystemExit(2)


def compile_ref(tmpdir: Path) -> Path:
    ref_cpp = tmpdir / "rt_float_ref.cpp"
    ref_bin = tmpdir / "rt_float_ref"
    ref_cpp.write_text(REF_CPP)
    p = run(["g++", "-std=gnu++20", "-O2", str(ref_cpp), "-o", str(ref_bin)])
    if p.returncode != 0:
        sys.stderr.write(p.stderr.decode("utf-8", "replace"))
        raise SystemExit(2)
    return ref_bin


# ---------------------------------------------------------------------------
# Case generation (independent of the C++ test harness implementation).
# ---------------------------------------------------------------------------
def bits_of_double(d: float) -> int:
    return struct.unpack("<Q", struct.pack("<d", d))[0]


def double_of_bits(b: int) -> float:
    return struct.unpack("<d", struct.pack("<Q", b & 0xFFFFFFFFFFFFFFFF))[0]


def benchmark_cases():
    """(label, double) mandatory benchmark values."""
    pi = math.pi
    sqrt2 = math.sqrt(2.0)
    return [
        ("0", 0.0),
        ("-0", -0.0),
        ("1", 1.0),
        ("2", 2.0),
        ("2.5", 2.5),
        ("1000000", 1e6),
        ("1e14", 1e14),
        ("1e15", 1e15),
        ("1e16", 1e16),
        ("1e-4", 1e-4),
        ("1e-5", 1e-5),
        ("1e-6", 1e-6),
        ("1/3", 1.0 / 3.0),
        ("2/3", 2.0 / 3.0),
        ("PI", pi),
        ("-PI", -pi),
        ("sqrt(2)", sqrt2),
        ("2*PI", 2.0 * pi),
        ("4*PI", 4.0 * pi),
        ("1.23456789012345", 1.23456789012345),
        ("123456789012345.5", 123456789012345.5),
        ("inf", float("inf")),
        ("-inf", float("-inf")),
        ("nan", float("nan")),
        ("-nan", -float("nan")),
        ("min subnormal 2^-1074", 5e-324),
        ("max double", 1.7976931348623157e308),
        ("min normal 2^-1022", 2.2250738585072014e-308),
    ]


def generate_cases(seed: int, count: int):
    """Return list of (label_or_None, bits)."""
    rng = random.Random(seed)
    out = []

    # Mandatory benchmark values first.
    for label, d in benchmark_cases():
        out.append((label, bits_of_double(d)))

    # Special bit patterns (all NaN/inf signs and payloads, zeros, extreme values).
    specials = [
        0x0000000000000000, 0x8000000000000000,
        0x7FF0000000000000, 0xFFF0000000000000,
        0x7FF8000000000000, 0xFFF8000000000000,
        0x7FF0000000000001, 0xFFF0000000000001,
        0x7FF123456789ABCD, 0xFFF123456789ABCD,
        0x0000000000000001, 0x8000000000000001,
        0x000FFFFFFFFFFFFF, 0x800FFFFFFFFFFFFF,
        0x0010000000000000, 0x8010000000000000,
        0x7FEFFFFFFFFFFFFF, 0xFFEFFFFFFFFFFFFF,
        0x4340000000000000, 0x433FFFFFFFFFFFFF,  # 2^53 and 2^53-1
        0x3FF0000000000000, 0x4000000000000000,
        0x4004000000000000, 0x400921FB54442D18,
        0x3FF6A09E667F3BCD, 0x401921FB54442D18,
        0x402921FB54442D18, 0x3FD5555555555555,
        0x3F1A36E2EB1C432D, 0x3EE4F8B588E368F1,
        0x412E848000000000, 0x430C6BF526340000,
        0x4341C37937E08000, 0x42D6BCC41E900000,
    ]
    for b in specials:
        out.append((None, b))

    # Integers, positive and negative.
    for i in list(range(-100, 101)) + [255, 256, 511, 512, 1023, 1024, 9999, 10000,
                                       99999, 100000, 999999, 1000000, 123456789,
                                       2147483647, 2147483648, 4294967295, 4294967296]:
        out.append((None, bits_of_double(float(i))))

    # Powers of ten around both format thresholds, and their neighbours.
    for k in range(-320, 309):
        try:
            v = float("1e%d" % k)
        except OverflowError:
            continue
        b = bits_of_double(v)
        for delta in (-2, -1, 0, 1, 2):
            out.append((None, (b + delta) & 0xFFFFFFFFFFFFFFFF))

    # Decimal strings with 15-17 significant digits, plus ulp neighbours.
    dec_strings = [
        "0.1", "0.2", "0.3", "0.1", "1.23456789012345", "1.234567890123456",
        "1.2345678901234567", "9.999999999999999e-5", "9.999999999999999e14",
        "9.999999999999999e15", "0.00009999999999999999", "1.0000000000000005",
        "123456789012345.5", "999999999999999.5", "9999999999999999",
        "1000000000000000.5", "3.141592653589793", "2.718281828459045",
        "1.4142135623730951", "6.02214076e23", "1.602176634e-19",
        "6.62607015e-34", "12345678901234567890",
        "0.000000000000000123456789012345", "4.9406564584124654e-324",
        "2.2250738585072014e-308", "1.7976931348623157e308", "1e-320", "1e-310",
        "1e308", "1e309", "-1e309", "nan", "inf", "-inf", "-0.0",
    ]
    for s in dec_strings:
        try:
            d = float(s)
        except ValueError:
            continue
        b = bits_of_double(d)
        for delta in (-2, -1, 0, 1, 2):
            out.append((None, (b + delta) & 0xFFFFFFFFFFFFFFFF))

    # Exact 16-digit rounding ties m * 2^-p (M = m*5^p has 16 digits, ends in 5).
    for p in range(1, 23):
        pow5 = 5 ** p
        lo = (10 ** 15 + pow5 - 1) // pow5
        hi = (10 ** 16 - 1) // pow5
        if lo > hi:
            continue
        for _ in range(8):
            m = rng.randint(lo, hi)
            M = m * pow5
            if not (10 ** 15 <= M <= 10 ** 16 - 1):
                continue
            if M % 10 != 5 or m >= (1 << 53):
                continue
            d = math.ldexp(float(m), -p)
            b = bits_of_double(d)
            out.append((None, b))
            out.append((None, b | (1 << 63)))
    # 16-digit integer ties (exactly representable, ends in 5).
    for _ in range(32):
        n = rng.randint(10 ** 14, 9 * 10 ** 14)
        m = n * 10 + 5
        if m < (1 << 53):
            out.append((None, bits_of_double(float(m))))

    # One random mantissa per exponent field (systematic exponent coverage).
    for ef in range(1, 2047):
        frac = rng.getrandbits(52)
        if ef % 97 == 0:
            frac = 0
        if ef % 89 == 0:
            frac = (1 << 52) - 1
        sign = (1 << 63) if (ef & 1) else 0
        out.append((None, sign | (ef << 52) | frac))

    # Subnormals.
    for i in range(200):
        if i == 0:
            frac = 1
        elif i == 1:
            frac = 2
        elif i == 2:
            frac = 3
        elif i == 3:
            frac = (1 << 52) - 1
        elif i == 4:
            frac = (1 << 52) - 2
        elif i == 5:
            frac = 1 << 51
        else:
            frac = rng.getrandbits(52)
        if frac == 0:
            frac = 1
        out.append((None, ((1 << 63) if (i & 1) else 0) | frac))

    # Hard rounding cases: 16/17 significant digits, plus neighbours.
    for _ in range(max(count // 4, 64)):
        digits = rng.getrandbits(64)
        exp10 = rng.randint(-320, 299)
        s = "%d.%015de%d" % ((digits % 9) + 1, digits % 10 ** 15, exp10)
        try:
            b = bits_of_double(float(s))
        except (ValueError, OverflowError):
            continue
        out.append((None, (b - 1) & 0xFFFFFFFFFFFFFFFF))
        out.append((None, b))
        out.append((None, (b + 1) & 0xFFFFFFFFFFFFFFFF))

    # Uniform random finite bit patterns.
    added = 0
    while added < count:
        b = rng.getrandbits(64)
        if ((b >> 52) & 0x7FF) == 0x7FF:
            continue
        out.append((None, b))
        added += 1
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--count", type=int, default=3000, help="number of uniform random finite doubles (default 3000)")
    ap.add_argument("--seed", type=int, default=20240601, help="case-generation seed (default 20240601)")
    ap.add_argument("--bin", type=str, default=str(DEFAULT_BIN), help="path to built rt_float_test binary")
    ap.add_argument("--rebuild", action="store_true", help="force rebuild of the test binary")
    ap.add_argument("--keep", action="store_true", help="keep temporary files")
    args = ap.parse_args()

    tmpdir = Path(tempfile.mkdtemp(prefix="rt_float_compare_"))
    try:
        bin_path = Path(args.bin)
        build_test_binary(bin_path, args.rebuild)
        ref_bin = compile_ref(tmpdir)

        cases = generate_cases(args.seed, args.count)
        cases_file = tmpdir / "cases.hex"
        with cases_file.open("w") as f:
            for _, b in cases:
                f.write("%016x\n" % b)

        def run_native():
            p = run([str(bin_path), "--cases", str(cases_file), "--emit"])
            if p.returncode != 0:
                sys.stderr.write(p.stderr.decode("utf-8", "replace"))
                raise SystemExit(2)
            return p.stdout

        def run_ref(mode):
            p = run([str(ref_bin), str(cases_file)] + ([mode] if mode else []))
            if p.returncode != 0:
                sys.stderr.write(p.stderr.decode("utf-8", "replace"))
                raise SystemExit(2)
            return p.stdout

        native = run_native()
        ref_ostream = run_ref(None)
        ref_printf = run_ref("--printf")

        native_lines = native.split(b"\n")
        if native_lines and native_lines[-1] == b"":
            native_lines.pop()
        ostream_lines = ref_ostream.split(b"\n")
        if ostream_lines and ostream_lines[-1] == b"":
            ostream_lines.pop()
        printf_lines = ref_printf.split(b"\n")
        if printf_lines and printf_lines[-1] == b"":
            printf_lines.pop()

        print("cases=%d" % len(cases))
        if not (len(native_lines) == len(ostream_lines) == len(printf_lines) == len(cases)):
            print("ERROR: line count mismatch: native=%d ostream=%d printf=%d expected=%d"
                  % (len(native_lines), len(ostream_lines), len(printf_lines), len(cases)))
            return 2

        # Cross-check the two references first: C++ ostream must equal printf %.15g.
        ref_mismatch = 0
        for i, (a, b) in enumerate(zip(ostream_lines, printf_lines)):
            if a != b:
                ref_mismatch += 1
                if ref_mismatch <= 5:
                    print("REF-CROSS-MISMATCH case %d bits=0x%016x ostream=[%s] printf=[%s]"
                          % (i, cases[i][1], a.decode("utf-8", "replace"), b.decode("utf-8", "replace")))
        print("reference cross-check (C++ ostream vs printf %% .15g): %d mismatches out of %d"
              % (ref_mismatch, len(cases)))

        # Main comparison: native vs C++ ostream, plus native vs printf.
        mm = 0
        shown = 0
        for i in range(len(cases)):
            exp = ostream_lines[i]
            got = native_lines[i]
            if got != exp:
                mm += 1
                if shown < 25:
                    shown += 1
                    label = cases[i][0]
                    tag = ("[%s] " % label) if label else ""
                    print("MISMATCH case %d %sbits=0x%016x expected=[%s] native=[%s]"
                          % (i, tag, cases[i][1], exp.decode("utf-8", "replace"),
                             got.decode("utf-8", "replace")))
        mmp = sum(1 for i in range(len(cases)) if native_lines[i] != printf_lines[i])
        matched = len(cases) - mm
        print("native vs C++ ostream: matched=%d/%d mismatched=%d match_rate=%.4f%%"
              % (matched, len(cases), mm, 100.0 * matched / len(cases)))
        print("native vs printf(%%.15g): mismatched=%d" % mmp)

        # Benchmark table (the required values).
        bench_rows = []
        label_to_idx = {}
        for i, (label, b) in enumerate(cases):
            if label is not None and label not in label_to_idx:
                label_to_idx[label] = i
        print("\nBenchmark values (C++ ostream reference, native output, status):")
        width = max(len(l) for l, _ in benchmark_cases())
        for label, _ in benchmark_cases():
            i = label_to_idx[label]
            exp = ostream_lines[i].decode("utf-8", "replace")
            got = native_lines[i].decode("utf-8", "replace")
            status = "OK" if exp == got else "MISMATCH"
            print("  %-*s  expected=%-24s native=%-24s %s" % (width, label, exp, got, status))

        ok = (mm == 0 and mmp == 0 and ref_mismatch == 0)
        print("\nRESULT: %s" % ("PASS (all cases byte-identical)" if ok else "FAIL"))
        return 0 if ok else 1
    finally:
        if args.keep:
            print("temporary files kept in %s" % tmpdir)
        else:
            shutil.rmtree(tmpdir, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
