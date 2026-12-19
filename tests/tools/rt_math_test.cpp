// Standalone test for the native double-precision math runtime
// (`emitNativeMathRuntime`: h_rt_sin / h_rt_cos / h_rt_tan / h_rt_log /
// h_rt_exp / h_rt_pow, all pure AArch64 machine code, no libc/libm).
//
// The test does NOT use the main Hydrogen build.  It assembles small AArch64
// ELF programs on the fly with a64::Asm + emitNativeMathRuntime (+ the base
// native runtime for syscall helpers in the main suite) and runs them.  The
// generated programs write raw IEEE-754 result bit patterns to stdout; the
// host C++ test program compares them against the host's std::sin/cos/tan/
// log/exp/pow and reports max ulp / absolute / relative error, worst cases and
// special-value behaviour.  The generated ELFs never link libm/libc.
//
// Build (from the repository root):
//   g++ -std=gnu++20 -O1 -Isrc tests/tools/rt_math_test.cpp
//       src/native_rt_math.cpp src/native_runtime.cpp src/arm64.cpp
//       -o /tmp/rt_math_test -lm
//
// Usage:
//   /tmp/rt_math_test                       # full suite + ABI + self-contained check
//   /tmp/rt_math_test --seed 123 --verbose  # different random cases, verbose report
//   /tmp/rt_math_test --bench               # also measure rough ns/call
//   /tmp/rt_math_test --help
//
// Exit status: 0 all tests pass; 1 comparison failures; 2 harness/build error.
//
// Pass criteria (finite non-zero expected values): ulp <= per-op limit OR
// absolute error <= absTol OR relative error <= relTol.  NaN / ±Inf /
// signed-zero expected values are compared strictly (NaN must be NaN,
// infinities must match in sign, signed zeros must match in sign).
//   sin/cos: 2 ulp, abs/rel 1e-14
//   tan:     4 ulp, abs/rel 1e-12 (for |x| < 2^52 the measured relative error
//            is ~3e-16; for huge |x| >= 2^52 the Payne-Hanek reduced argument
//            has ~1e-16 absolute error, so tan's relative error is ~1e-16 /
//            |cos x|, e.g. ~1e-13 when |cos x| ~ 1e-3)
//   log:     3 ulp, abs/rel 1e-14
//   exp:     2 ulp, abs/rel 1e-14
//   pow:     small integer |y| < 2^53 -> 16 ulp; non-integer / huge y ->
//            relative 1e-12 (exp(y*ln x) amplification of the ~ulp-level log
//            error), abs 1e-14

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "arm64.hpp"
#include "native_rt_math.hpp"
#include "native_runtime.hpp"

namespace {

// ---------------------------------------------------------------------------
// Basic helpers
// ---------------------------------------------------------------------------
uint64_t splitmix64(uint64_t& state) {
    uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

uint64_t bitsOf(double d) {
    uint64_t b = 0;
    std::memcpy(&b, &d, sizeof b);
    return b;
}

double doubleOf(uint64_t b) {
    double d = 0;
    std::memcpy(&d, &b, sizeof d);
    return d;
}

// Total order on IEEE doubles: adjacent representable values have keys
// differing by 1, and both signed zeros map to 0.
int64_t orderedKey(uint64_t b) {
    if (b >> 63) return -static_cast<int64_t>(b & 0x7FFFFFFFFFFFFFFFULL);
    return static_cast<int64_t>(b);
}

uint64_t ulpDist(uint64_t a, uint64_t b) {
    int64_t ka = orderedKey(a);
    int64_t kb = orderedKey(b);
    return ka >= kb ? static_cast<uint64_t>(ka - kb) : static_cast<uint64_t>(kb - ka);
}

uint64_t absBits(uint64_t b) { return b & 0x7FFFFFFFFFFFFFFFULL; }
bool isNaNbits(uint64_t b) {
    return (b & 0x7FF0000000000000ULL) == 0x7FF0000000000000ULL &&
           (b & 0x000FFFFFFFFFFFFFULL) != 0;
}
bool isInfBits(uint64_t b) { return (b & 0x7FFFFFFFFFFFFFFFULL) == 0x7FF0000000000000ULL; }

constexpr uint64_t kPosInfBits = 0x7FF0000000000000ULL;
constexpr uint64_t kNegInfBits = 0xFFF0000000000000ULL;
constexpr uint64_t kQNaNBits = 0x7FF8000000000000ULL;
constexpr uint64_t kSNaNBits = 0x7FF0000000000001ULL;
constexpr uint64_t kNegQNaNBits = 0xFFF8000000000000ULL;
constexpr uint64_t kOneBits = 0x3FF0000000000000ULL;
constexpr uint64_t kTwoBits = 0x4000000000000000ULL;
constexpr uint64_t kTenBits = 0x4024000000000000ULL;

// ---------------------------------------------------------------------------
// Operation / case representation
// ---------------------------------------------------------------------------
enum Op : uint8_t {
    OP_SIN = 0,
    OP_COS = 1,
    OP_TAN = 2,
    OP_LOG = 3,
    OP_EXP = 4,
    OP_POW = 5,
    OP_COUNT = 6
};

const char* opName(int op) {
    switch (op) {
        case OP_SIN: return "sin";
        case OP_COS: return "cos";
        case OP_TAN: return "tan";
        case OP_LOG: return "log";
        case OP_EXP: return "exp";
        case OP_POW: return "pow";
        default: return "?";
    }
}

struct TestCase {
    uint8_t op = 0;
    uint64_t a = 0;  // x bits (or base bits for pow)
    uint64_t b = 0;  // exponent bits for pow
};

enum Category : int { CAT_NORMAL = 0, CAT_EXTREME = 1, CAT_SPECIAL = 2, CAT_COUNT = 3 };

const char* categoryName(int op, int cat) {
    switch (op) {
        case OP_SIN: case OP_COS: case OP_TAN:
            if (cat == CAT_NORMAL) return "|x|<2^52";
            if (cat == CAT_EXTREME) return "|x|>=2^52 (Payne-Hanek)";
            return "zero/inf/NaN input";
        case OP_LOG:
            if (cat == CAT_NORMAL) return "normal positive";
            if (cat == CAT_EXTREME) return "subnormal positive";
            return "special/negative/0/inf/NaN";
        case OP_EXP:
            if (cat == CAT_NORMAL) return "x in (-708, 709]";
            if (cat == CAT_EXTREME) return "subnormal/overflow edge";
            return "zero/inf/NaN input";
        case OP_POW:
            if (cat == CAT_NORMAL) return "positive base, finite y";
            if (cat == CAT_EXTREME) return "negative base, finite y";
            return "zero/inf/NaN operand";
        default: return "?";
    }
}

// Categorize a case purely from its inputs (used for range-bucketed stats).
int categoryFor(const TestCase& c) {
    if (c.op <= OP_TAN) {
        uint64_t a = absBits(c.a);
        if (a == 0 || a >= kPosInfBits) return CAT_SPECIAL;
        if ((a >> 52) >= 1075) return CAT_EXTREME;  // |x| >= 2^52
        return CAT_NORMAL;
    }
    if (c.op == OP_LOG) {
        uint64_t a = absBits(c.a);
        if (a == 0 || a >= kPosInfBits || (c.a >> 63)) return CAT_SPECIAL;
        if ((a >> 52) == 0) return CAT_EXTREME;  // subnormal
        return CAT_NORMAL;
    }
    if (c.op == OP_EXP) {
        uint64_t a = absBits(c.a);
        if (a >= kPosInfBits) return CAT_SPECIAL;
        double x = doubleOf(c.a);
        if (x < -708.0 || x > 709.0) return CAT_EXTREME;
        return CAT_NORMAL;
    }
    if (c.op == OP_POW) {
        uint64_t a = absBits(c.a);
        uint64_t b = absBits(c.b);
        if (a == 0 || a >= kPosInfBits || b >= kPosInfBits || b == 0) return CAT_SPECIAL;
        double x = doubleOf(c.a), y = doubleOf(c.b);
        if (std::isnan(x) || std::isnan(y) || std::isinf(x) || std::isinf(y) || y == 0.0)
            return CAT_SPECIAL;
        if (x < 0) return CAT_EXTREME;
        return CAT_NORMAL;
    }
    return CAT_NORMAL;
}

double referenceValue(const TestCase& c) {
    double x = doubleOf(c.a);
    double y = doubleOf(c.b);
    switch (c.op) {
        case OP_SIN: return std::sin(x);
        case OP_COS: return std::cos(x);
        case OP_TAN: return std::tan(x);
        case OP_LOG: return std::log(x);
        case OP_EXP: return std::exp(x);
        case OP_POW: return std::pow(x, y);
        default: return std::numeric_limits<double>::quiet_NaN();
    }
}

constexpr uint64_t kPiBits = 0x400921FB54442D18ULL;
constexpr uint64_t kPiOver2Bits = 0x3FF921FB54442D18ULL;

// ---------------------------------------------------------------------------
// Assembling and running test ELFs
// ---------------------------------------------------------------------------
bool writeAndRun(const a64::Asm::Image& img, std::vector<uint8_t>& out, std::string& err) {
    char path[] = "/tmp/rt_math_test_XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) {
        err = "mkstemp failed";
        return false;
    }
    size_t off = 0;
    while (off < img.bytes.size()) {
        ssize_t n = write(fd, img.bytes.data() + off, img.bytes.size() - off);
        if (n <= 0) {
            close(fd);
            unlink(path);
            err = "write to temp ELF failed";
            return false;
        }
        off += static_cast<size_t>(n);
    }
    close(fd);
    if (chmod(path, 0755) != 0) {
        unlink(path);
        err = "chmod temp ELF failed";
        return false;
    }
    FILE* p = popen(path, "r");
    if (!p) {
        unlink(path);
        err = "popen failed";
        return false;
    }
    uint8_t buf[8192];
    size_t n = 0;
    while ((n = fread(buf, 1, sizeof buf, p)) > 0) out.insert(out.end(), buf, buf + n);
    int st = pclose(p);
    unlink(path);
    if (st == -1 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        err = "native program exited abnormally (status " + std::to_string(st) + ")";
        return false;
    }
    return true;
}

// Main suite ELF: embeds a table of 24-byte case records, loops over them,
// dispatches to the requested h_rt_* function and writes every 64-bit result
// to an output buffer, then emits the whole buffer on stdout as raw bytes.
a64::Asm::Image buildTestImage(const std::vector<TestCase>& cases) {
    a64::Asm a;
    emitNativeRuntime(a);
    emitNativeMathRuntime(a);

    // 24-byte case records: [op u64, a u64, b u64], little-endian.
    std::string tableBytes;
    tableBytes.resize(cases.size() * 24);
    for (size_t i = 0; i < cases.size(); ++i) {
        uint64_t rec[3] = {static_cast<uint64_t>(cases[i].op), cases[i].a, cases[i].b};
        for (int k = 0; k < 3; ++k)
            for (int j = 0; j < 8; ++j)
                tableBytes[i * 24 + static_cast<size_t>(k * 8 + j)] =
                    static_cast<char>((rec[k] >> (8 * j)) & 0xFF);
    }
    std::string tableLabel = a.addBytes(tableBytes);
    // Output buffer lives in the writable data segment.
    std::string outLabel = a.addBytes(std::string(cases.size() * 8, '\0'));

    using namespace a64;
    const std::string loop = a.newLabel("t_loop");
    const std::string done = a.newLabel("t_done");
    const std::string l_sin = a.newLabel("t_sin");
    const std::string l_cos = a.newLabel("t_cos");
    const std::string l_tan = a.newLabel("t_tan");
    const std::string l_log = a.newLabel("t_log");
    const std::string l_exp = a.newLabel("t_exp");
    const std::string l_pow = a.newLabel("t_pow");
    const std::string l_store = a.newLabel("t_store");

    a.bind("_start");
    // X21 = case table cursor, X22 = output cursor, X19 = index, X20 = count.
    a.movAbs(X21, tableLabel);
    a.movAbs(X22, outLabel);
    a.movImm(X20, static_cast<uint64_t>(cases.size()));
    a.movz(X19, 0);
    a.cbz(X20, done);
    a.bind(loop);
    a.ldr(X3, X21, 0);   // op
    a.ldr(X1, X21, 8);   // a
    a.ldr(X2, X21, 16);  // b
    a.cmpi(X3, OP_SIN);
    a.bcond(EQ, l_sin);
    a.cmpi(X3, OP_COS);
    a.bcond(EQ, l_cos);
    a.cmpi(X3, OP_TAN);
    a.bcond(EQ, l_tan);
    a.cmpi(X3, OP_LOG);
    a.bcond(EQ, l_log);
    a.cmpi(X3, OP_EXP);
    a.bcond(EQ, l_exp);
    a.b(l_pow);
    a.bind(l_sin);
    a.mov(X0, X1);
    a.bl("h_rt_sin");
    a.b(l_store);
    a.bind(l_cos);
    a.mov(X0, X1);
    a.bl("h_rt_cos");
    a.b(l_store);
    a.bind(l_tan);
    a.mov(X0, X1);
    a.bl("h_rt_tan");
    a.b(l_store);
    a.bind(l_log);
    a.mov(X0, X1);
    a.bl("h_rt_log");
    a.b(l_store);
    a.bind(l_exp);
    a.mov(X0, X1);
    a.bl("h_rt_exp");
    a.b(l_store);
    a.bind(l_pow);
    a.mov(X0, X1);
    a.mov(X1, X2);
    a.bl("h_rt_pow");
    a.bind(l_store);
    a.str(X0, X22, 0);
    a.addi(X21, X21, 24);
    a.addi(X22, X22, 8);
    a.addi(X19, X19, 1);
    a.cmp(X19, X20);
    a.bcond(LT, loop);
    a.bind(done);
    // Write the whole result buffer (h_rt_write loops on partial writes).
    a.movz(X0, 1);
    a.movAbs(X1, outLabel);
    a.movImm(X2, static_cast<uint64_t>(cases.size() * 8));
    a.bl("h_rt_write");
    a.movz(X0, 0);
    a.bl("h_rt_exit");
    return a.buildElf("_start");
}

// ABI-preservation image: calls every public function with sentinels in
// x19-x28, x29 and a recorded SP, then verifies that x19-x28, x29, x30 and SP
// are unchanged after the call.  Prints "ABI_OK\n" on success.
a64::Asm::Image buildAbiImage() {
    a64::Asm a;
    emitNativeRuntime(a);
    emitNativeMathRuntime(a);
    std::string okMsg = a.addString("ABI_OK\n");
    std::string failMsg = a.addString("ABI_FAIL\n");
    a.addGlobal("abi_sp_before", 0);

    using namespace a64;
    const std::string l_fail = a.newLabel("abi_fail");
    constexpr uint64_t kSentinelBase = 0x1900000000000000ULL;
    constexpr uint64_t kSentinelStep = 0x0102030405060708ULL;
    constexpr uint64_t kX29Sentinel = 0x2900290029002900ULL;
    auto sentinel = [&](int i) -> uint64_t {
        return kSentinelBase + static_cast<uint64_t>(i) * kSentinelStep;
    };

    a.bind("_start");
    auto emitCallCheck = [&](const char* fn, uint64_t aBits, uint64_t bBits, bool twoArgs) {
        for (int i = 0; i < 10; ++i) a.movImm(X19 + i, sentinel(i));
        a.movImm(X29, kX29Sentinel);
        a.addi(X9, SP, 0);
        a.movAbs(X10, "abi_sp_before");
        a.str(X9, X10, 0);
        a.movImm(X0, aBits);
        if (twoArgs) a.movImm(X1, bBits);
        a.bl(fn);
        std::string after = a.newLabel("abi_after");
        a.bind(after);
        // x30 must equal the instruction right after the call.
        a.movAbs(X9, after);
        a.cmp(X30, X9);
        a.bcond(NE, l_fail);
        for (int i = 0; i < 10; ++i) {
            a.movImm(X9, sentinel(i));
            a.cmp(X19 + i, X9);
            a.bcond(NE, l_fail);
        }
        a.movImm(X9, kX29Sentinel);
        a.cmp(X29, X9);
        a.bcond(NE, l_fail);
        a.addi(X9, SP, 0);
        a.movAbs(X10, "abi_sp_before");
        a.ldr(X10, X10, 0);
        a.cmp(X9, X10);
        a.bcond(NE, l_fail);
    };

    emitCallCheck("h_rt_sin", kPiOver2Bits, 0, false);
    emitCallCheck("h_rt_cos", 0x0000000000000000ULL, 0, false);
    emitCallCheck("h_rt_tan", kOneBits, 0, false);
    emitCallCheck("h_rt_log", kTwoBits, 0, false);
    emitCallCheck("h_rt_exp", kOneBits, 0, false);
    emitCallCheck("h_rt_pow", kTwoBits, kTenBits, true);

    a.movz(X0, 1);
    a.movAbs(X1, okMsg);
    a.addi(X1, X1, 8);
    a.movz(X2, 7);
    a.bl("h_rt_write");
    a.movz(X0, 0);
    a.bl("h_rt_exit");
    a.bind(l_fail);
    a.movz(X0, 2);
    a.movAbs(X1, failMsg);
    a.addi(X1, X1, 8);
    a.movz(X2, 9);
    a.bl("h_rt_write");
    a.movz(X0, 1);
    a.bl("h_rt_exit");
    return a.buildElf("_start");
}

// ---------------------------------------------------------------------------
// NaN propagation (bit-exact) check
// ---------------------------------------------------------------------------
// glibc/libm propagates NaN inputs by quieting them (sign and payload bits
// preserved); domain errors and +/-inf arguments produce a canonical positive
// quiet NaN.  The module now matches this, so compare result bits exactly.
struct NanCall {
    int op;
    uint64_t a;
    uint64_t b;
};

static const NanCall kNanCalls[] = {
    // trig: NaN inputs propagated (qNaN, negative qNaN, payloads, sNaN)
    {OP_SIN, 0x7FF8000000000000ULL, 0}, {OP_SIN, 0xFFF8000000000000ULL, 0},
    {OP_SIN, 0x7FF123456789ABCDULL, 0}, {OP_SIN, 0xFFF123456789ABCDULL, 0},
    {OP_SIN, 0x7FF0000000000001ULL, 0},
    {OP_SIN, 0x7FF8000000000001ULL, 0}, {OP_SIN, 0xFFF8000000000002ULL, 0},
    {OP_COS, 0x7FF123456789ABCDULL, 0}, {OP_COS, 0xFFF123456789ABCDULL, 0},
    {OP_COS, 0x7FF8000000000001ULL, 0}, {OP_COS, 0xFFF8000000000002ULL, 0},
    {OP_TAN, 0x7FF123456789ABCDULL, 0}, {OP_TAN, 0xFFF123456789ABCDULL, 0},
    // trig: +/-inf -> canonical qNaN
    {OP_SIN, kPosInfBits, 0}, {OP_COS, kPosInfBits, 0}, {OP_TAN, kPosInfBits, 0},
    {OP_SIN, kNegInfBits, 0}, {OP_COS, kNegInfBits, 0}, {OP_TAN, kNegInfBits, 0},
    // log: NaN input propagated; negative finite / -inf -> canonical qNaN
    {OP_LOG, 0x7FF123456789ABCDULL, 0}, {OP_LOG, 0xFFF123456789ABCDULL, 0},
    {OP_LOG, 0xFFF8000000000000ULL, 0}, {OP_LOG, 0x7FF0000000000001ULL, 0},
    {OP_LOG, bitsOf(-1.0), 0}, {OP_LOG, bitsOf(-2.5), 0}, {OP_LOG, kNegInfBits, 0},
    // exp: NaN input propagated
    {OP_EXP, 0x7FF123456789ABCDULL, 0}, {OP_EXP, 0xFFF123456789ABCDULL, 0},
    {OP_EXP, 0xFFF8000000000000ULL, 0}, {OP_EXP, 0x7FF0000000000001ULL, 0},
    // pow: quiet NaN operands follow C99 special cases (y == 0 / x == 1 -> 1),
    // otherwise x's NaN wins over y's (glibc returns the base NaN).
    {OP_POW, 0x7FF8000000000001ULL, bitsOf(0.0)},
    {OP_POW, 0x7FF8000000000001ULL, bitsOf(-0.0)},
    {OP_POW, bitsOf(1.0), 0x7FF8000000000001ULL},
    {OP_POW, 0x7FF8000000000001ULL, bitsOf(2.0)},
    {OP_POW, bitsOf(2.0), 0x7FF8000000000001ULL},
    {OP_POW, 0x7FF8000000000001ULL, 0xFFF8000000000002ULL},
    {OP_POW, 0xFFF8000000000002ULL, 0x7FF8000000000001ULL},
    {OP_POW, bitsOf(-1.0), 0x7FF8000000000001ULL},
    {OP_POW, 0x7FF8000000000001ULL, kPosInfBits},
    {OP_POW, kPosInfBits, 0x7FF8000000000001ULL},
    {OP_POW, 0x7FF8000000000001ULL, kNegInfBits},
    // pow: signaling NaN operands are quieted and returned before any special
    // case (y == 0 / x == 1 do not apply); first sNaN (x before y) wins.
    {OP_POW, 0x7FF0000000000001ULL, bitsOf(0.0)},
    {OP_POW, 0x7FF0000000000001ULL, bitsOf(-0.0)},
    {OP_POW, bitsOf(1.0), 0x7FF0000000000001ULL},
    {OP_POW, 0x7FF123456789ABCDULL, bitsOf(2.0)},
    {OP_POW, bitsOf(2.0), 0x7FF123456789ABCDULL},
    {OP_POW, 0x7FF0000000000001ULL, 0xFFF0000000000002ULL},
    {OP_POW, 0xFFF0000000000002ULL, 0x7FF0000000000001ULL},
    {OP_POW, 0x7FF0000000000001ULL, 0xFFF8000000000002ULL},
    {OP_POW, 0x7FF8000000000001ULL, 0xFFF0000000000002ULL},
    // pow: negative base with non-integer exponent -> canonical qNaN
    {OP_POW, bitsOf(-2.0), bitsOf(0.5)},
    {OP_POW, bitsOf(-2.0), 0x7FF0AAAAAAAAAAAAULL},
    {OP_POW, bitsOf(-8.0), bitsOf(1.0 / 3.0)},
};

a64::Asm::Image buildNanImage() {
    a64::Asm a;
    emitNativeRuntime(a);
    emitNativeMathRuntime(a);
    using namespace a64;
    const size_t n = sizeof(kNanCalls) / sizeof(kNanCalls[0]);
    const uint32_t frame = static_cast<uint32_t>(((n * 8 + 15) / 16) * 16);
    a.bind("_start");
    a.subi(SP, SP, frame);
    for (size_t i = 0; i < n; ++i) {
        const NanCall& c = kNanCalls[i];
        a.movImm(X0, c.a);
        if (c.op == OP_POW) a.movImm(X1, c.b);
        const char* fn = "h_rt_sin";
        switch (c.op) {
            case OP_SIN: fn = "h_rt_sin"; break;
            case OP_COS: fn = "h_rt_cos"; break;
            case OP_TAN: fn = "h_rt_tan"; break;
            case OP_LOG: fn = "h_rt_log"; break;
            case OP_EXP: fn = "h_rt_exp"; break;
            case OP_POW: fn = "h_rt_pow"; break;
            default: break;
        }
        a.bl(fn);
        a.str(X0, SP, static_cast<uint32_t>(i * 8));
    }
    a.movz(X0, 1);
    a.addi(X1, SP, 0);
    a.movImm(X2, n * 8);
    a.bl("h_rt_write");
    a.movz(X0, 0);
    a.bl("h_rt_exit");
    return a.buildElf("_start");
}

uint64_t nanExpected(const NanCall& c) {
    double x = 0.0, y = 0.0;
    std::memcpy(&x, &c.a, sizeof x);
    std::memcpy(&y, &c.b, sizeof y);
    // volatile function pointers prevent constant folding / builtin rewrites
    static double (*volatile fsin)(double) = std::sin;
    static double (*volatile fcos)(double) = std::cos;
    static double (*volatile ftan)(double) = std::tan;
    static double (*volatile flog)(double) = std::log;
    static double (*volatile fexp)(double) = std::exp;
    static double (*volatile fpow)(double, double) = std::pow;
    double r = 0.0;
    switch (c.op) {
        case OP_SIN: r = fsin(x); break;
        case OP_COS: r = fcos(x); break;
        case OP_TAN: r = ftan(x); break;
        case OP_LOG: r = flog(x); break;
        case OP_EXP: r = fexp(x); break;
        case OP_POW: r = fpow(x, y); break;
        default: break;
    }
    uint64_t b = 0;
    std::memcpy(&b, &r, sizeof b);
    return b;
}

bool runNanPropagationCheck() {
    a64::Asm::Image img;
    try {
        img = buildNanImage();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "NaN propagation check error: %s\n", e.what());
        return false;
    }
    std::vector<uint8_t> out;
    std::string err;
    if (!writeAndRun(img, out, err)) {
        std::fprintf(stderr, "NaN propagation check error: %s\n", err.c_str());
        return false;
    }
    const size_t n = sizeof(kNanCalls) / sizeof(kNanCalls[0]);
    if (out.size() != n * 8) {
        std::fprintf(stderr, "NaN propagation check FAILED: got %zu bytes, expected %zu\n",
                     out.size(), n * 8);
        return false;
    }
    bool ok = true;
    for (size_t i = 0; i < n; ++i) {
        uint64_t got = 0;
        for (int j = 0; j < 8; ++j)
            got |= static_cast<uint64_t>(out[i * 8 + j]) << (8 * j);
        uint64_t exp = nanExpected(kNanCalls[i]);
        if (got != exp) {
            ok = false;
            std::fprintf(stderr,
                         "NaN propagation FAILED [%zu] %s a=0x%016llx b=0x%016llx: got 0x%016llx "
                         "expected 0x%016llx\n",
                         i, opName(kNanCalls[i].op),
                         static_cast<unsigned long long>(kNanCalls[i].a),
                         static_cast<unsigned long long>(kNanCalls[i].b),
                         static_cast<unsigned long long>(got),
                         static_cast<unsigned long long>(exp));
        }
    }
    if (ok) {
        std::printf("[NaN propagation] OK: %zu bit-exact NaN input/domain/inf cases match glibc\n", n);
    }
    return ok;
}

// Self-contained image: emits ONLY emitNativeMathRuntime (no base runtime,
// no other modules) and uses raw Linux syscalls for write/exit.  Calls four
// routines and writes their raw result bits; proves the math module has no
// external label dependencies.  Expected results: sin(pi/2)=1, exp(0)=1,
// pow(2,10)=1024, log(1)=+0.
a64::Asm::Image buildSelfContainedImage() {
    a64::Asm a;
    emitNativeMathRuntime(a);
    using namespace a64;
    a.bind("_start");
    a.subi(SP, SP, 32);
    a.movImm(X0, kPiOver2Bits);
    a.bl("h_rt_sin");
    a.str(X0, SP, 0);
    a.movImm(X0, 0x0000000000000000ULL);
    a.bl("h_rt_exp");
    a.str(X0, SP, 8);
    a.movImm(X0, kTwoBits);  // 2.0
    a.movImm(X1, kTenBits);  // 10.0
    a.bl("h_rt_pow");
    a.str(X0, SP, 16);
    a.movImm(X0, kOneBits);  // 1.0
    a.bl("h_rt_log");
    a.str(X0, SP, 24);
    // write(1, SP, 32) via raw syscall (x8 = 64)
    a.movz(X0, 1);
    a.addi(X1, SP, 0);
    a.movz(X2, 32);
    a.movz(X8, 64);
    a.svc(0);
    // exit_group(0) via raw syscall (x8 = 94)
    a.movz(X0, 0);
    a.movz(X8, 94);
    a.svc(0);
    return a.buildElf("_start");
}

// Benchmark image: call one function `iters` times in a native loop.
a64::Asm::Image buildBenchImage(int op, uint64_t iters, uint64_t aBits, uint64_t bBits) {
    a64::Asm a;
    emitNativeRuntime(a);
    emitNativeMathRuntime(a);
    using namespace a64;
    a.bind("_start");
    a.movImm(X19, iters);
    a.movImm(X20, aBits);
    a.movImm(X21, bBits);
    const std::string loop = a.newLabel("bench_loop");
    a.bind(loop);
    a.mov(X0, X20);
    if (op == OP_POW) a.mov(X1, X21);
    const char* fn = "h_rt_sin";
    switch (op) {
        case OP_SIN: fn = "h_rt_sin"; break;
        case OP_COS: fn = "h_rt_cos"; break;
        case OP_TAN: fn = "h_rt_tan"; break;
        case OP_LOG: fn = "h_rt_log"; break;
        case OP_EXP: fn = "h_rt_exp"; break;
        case OP_POW: fn = "h_rt_pow"; break;
        default: break;
    }
    a.bl(fn);
    a.subi(X19, X19, 1);
    a.cbnz(X19, loop);
    a.movz(X0, 0);
    a.bl("h_rt_exit");
    return a.buildElf("_start");
}

// ---------------------------------------------------------------------------
// Case generation
// ---------------------------------------------------------------------------
void addUnary(std::vector<TestCase>& v, Op op, uint64_t bits) {
    v.push_back(TestCase{static_cast<uint8_t>(op), bits, 0});
}
void addBinary(std::vector<TestCase>& v, Op op, double a, double b) {
    v.push_back(TestCase{static_cast<uint8_t>(op), bitsOf(a), bitsOf(b)});
}

// ---- trig inputs ----------------------------------------------------------
std::vector<uint64_t> buildTrigInputs(uint64_t seed) {
    std::vector<uint64_t> v;
    auto addD = [&](double d) { v.push_back(bitsOf(d)); };
    auto addB = [&](uint64_t b) { v.push_back(b); };

    // Special values.
    addB(0x0000000000000000ULL);  // +0
    addB(0x8000000000000000ULL);  // -0
    addB(kPosInfBits);
    addB(kNegInfBits);
    addB(kQNaNBits);
    addB(kNegQNaNBits);
    addB(kSNaNBits);
    addB(0x7FF123456789ABCDULL);  // NaN payload
    // Subnormals and tiny values.
    addB(0x0000000000000001ULL);  // smallest subnormal
    addB(0x000FFFFFFFFFFFFFULL);  // largest subnormal
    for (double d : {1e-300, 1e-100, 1e-20, 1e-10, 1e-8, 1e-4, 0.1, 0.5, 1.0, 2.0, 3.0, 10.0}) {
        addD(d);
        addD(-d);
    }

    // Multiples of pi/2 and pi, with neighbours and offsets.
    const long double kPiL = 3.14159265358979323846264338327950288419716939937510L;
    double pi = static_cast<double>(kPiL);
    addD(pi);
    addD(-pi);
    for (double base : {pi / 4, pi / 2, 3 * pi / 4, pi, 3 * pi / 2, 2 * pi, 4 * pi, 10 * pi, -pi / 2, -pi}) {
        addD(base);
        double up = base, dn = base;
        for (int i = 1; i <= 3; ++i) {
            up = std::nextafter(up, std::numeric_limits<double>::infinity());
            dn = std::nextafter(dn, -std::numeric_limits<double>::infinity());
            addD(up);
            addD(dn);
        }
    }
    // Inputs near k*pi/2 for growing k (center computed in long double, then
    // rounded to double; offsets small enough to probe the reduction).
    const long double offsets[] = {0.0L,   1e-16L, -1e-16L, 1e-12L, -1e-12L, 1e-8L, -1e-8L,
                                   1e-4L,  -1e-4L, 0.1L,   -0.1L,   1.0L,  -1.0L};
    for (long long k : {1LL, 2LL, 3LL, 4LL, 5LL, 10LL, 100LL, 1000LL, 10000LL, 100000LL,
                        1000000LL, 10000000LL, 100000000LL, 600000000LL}) {
        long double center = static_cast<long double>(k) * kPiL / 2.0L;
        for (long double off : offsets) {
            double x = static_cast<double>(center + off);
            addD(x);
            if (k <= 1000000LL) addD(-x);
        }
        double base = static_cast<double>(center);
        double up = base, dn = base;
        for (int i = 0; i < 2; ++i) {
            up = std::nextafter(up, std::numeric_limits<double>::infinity());
            dn = std::nextafter(dn, -std::numeric_limits<double>::infinity());
            addD(up);
            addD(dn);
        }
    }
    // Powers of two, including around the 2^52 Cody-Waite / Payne-Hanek switch.
    for (int e : {-1074, -1022, -100, -10, -1, 0, 1, 2, 10, 20, 30, 40, 50, 51, 52, 53, 54, 60, 100, 200, 500, 900, 1023}) {
        double d = std::ldexp(1.0, e);
        if (std::isfinite(d)) {
            addD(d);
            addD(-d);
        }
    }
    // Large magnitudes and boundary values, including both sides of the 2^52
    // Cody-Waite / Payne-Hanek switch.
    const double two52 = std::ldexp(1.0, 52);
    for (double d : {1e3, 1e6, 1e9, 1e12, 1e15, 4.5e15, 9.0e15, 1e16, 1e20, 1e50, 1e100, 1e200, 1e300,
                     std::nextafter(two52, 0.0), two52, std::nextafter(two52, 1e300),
                     std::numeric_limits<double>::max(), std::numeric_limits<double>::min()}) {
        addD(d);
        addD(-d);
    }

    // Random inputs over several ranges.
    uint64_t st = seed ^ 0xA5A5A5A5A5A5A5A5ULL;
    auto unit = [&]() { return static_cast<double>(splitmix64(st) >> 11) * (1.0 / 9007199254740992.0); };
    auto uni = [&](double lo, double hi) { return lo + (hi - lo) * unit(); };
    for (int i = 0; i < 400; ++i) addD(uni(-10.0, 10.0));
    for (int i = 0; i < 400; ++i) addD(uni(-1e6, 1e6));
    for (int i = 0; i < 400; ++i) addD(uni(-1e9, 1e9));
    for (int i = 0; i < 200; ++i) {
        double mag = std::pow(10.0, uni(-8.0, 15.0));
        addD((splitmix64(st) & 1) ? mag : -mag);
    }
    // Random huge finite values: exponents 52..1023 (Payne-Hanek path).
    for (int i = 0; i < 400; ++i) {
        uint64_t e = 1075 + (splitmix64(st) % (2046 - 1075 + 1));
        uint64_t m = splitmix64(st) & 0x000FFFFFFFFFFFFFULL;
        uint64_t b = (e << 52) | m;
        if (splitmix64(st) & 1) b |= 0x8000000000000000ULL;
        addB(b);
    }
    // Random finite raw bit patterns (any exponent 0..2046, incl. subnormals).
    for (int i = 0; i < 100; ++i) {
        uint64_t e = splitmix64(st) % 2047;
        uint64_t m = splitmix64(st) & 0x000FFFFFFFFFFFFFULL;
        uint64_t b = (e << 52) | m;
        if (splitmix64(st) & 1) b |= 0x8000000000000000ULL;
        addB(b);
    }
    // Deduplicate while preserving order (many cases hit the same specials).
    std::vector<uint64_t> out;
    for (uint64_t b : v) {
        if (std::find(out.begin(), out.end(), b) == out.end()) out.push_back(b);
    }
    return out;
}

// ---- log inputs -----------------------------------------------------------
std::vector<uint64_t> buildLogInputs(uint64_t seed) {
    std::vector<uint64_t> v;
    auto addD = [&](double d) { v.push_back(bitsOf(d)); };
    auto addB = [&](uint64_t b) { v.push_back(b); };

    // Specials and negatives.
    addB(0x0000000000000000ULL);  // +0 -> -inf
    addB(0x8000000000000000ULL);  // -0 -> -inf
    addB(kPosInfBits);
    addB(kNegInfBits);
    addB(kQNaNBits);
    addB(kNegQNaNBits);
    addB(kSNaNBits);
    for (double d : {-1.0, -2.0, -0.5, -1e-300, -1e300, -std::numeric_limits<double>::infinity(),
                     -std::numeric_limits<double>::max(), -std::numeric_limits<double>::denorm_min()})
        addD(d);

    // Values around 1 and common constants.
    addD(1.0);
    double up = 1.0, dn = 1.0;
    for (int i = 0; i < 5; ++i) {
        up = std::nextafter(up, std::numeric_limits<double>::infinity());
        dn = std::nextafter(dn, -std::numeric_limits<double>::infinity());
        addD(up);
        addD(dn);
    }
    for (int k = 1; k <= 52; ++k) {
        double eps = std::ldexp(1.0, -k);
        addD(1.0 + eps);
        if (k >= 2) addD(1.0 - eps);
    }
    for (double d : {0.5, 2.0, 0.25, 0.75, 1.5, 1.9, 2.5, 3.8, 4.0, 8.0, 16.0, 100.0, 1e6, 1e-6,
                     std::exp(1.0), 3.14159265358979323846, 0.1, 0.2, 0.3, 1.0 / 3.0,
                     std::sqrt(2.0), 0.7071067811865476}) {
        addD(d);
        addD(1.0 / d);
    }
    // Powers of two across the full normal/subnormal range.
    for (int e : {-1074, -1073, -1072, -1050, -1023, -1022, -1021, -1020, -1000, -500, -100, -10, -1, 0,
                  1, 10, 100, 500, 1000, 1022, 1023}) {
        double d = std::ldexp(1.0, e);
        if (d != 0.0) {
            addD(d);
            addD(std::nextafter(d, std::numeric_limits<double>::infinity()));
            addD(std::nextafter(d, 0.0));
        }
    }
    // Subnormals and boundary values.
    for (uint64_t b : {0x0000000000000001ULL, 0x0000000000000002ULL, 0x0000000000000003ULL,
                       0x0008000000000000ULL, 0x000FFFFFFFFFFFFFULL, 0x0010000000000000ULL,
                       0x7FEFFFFFFFFFFFFFULL, 0x0010000000000001ULL}) {
        addB(b);
    }

    // Random positive values: full exponent range, subnormals, near 1, etc.
    uint64_t st = seed ^ 0x5A5A5A5A5A5A5A5AULL;
    auto unit = [&]() { return static_cast<double>(splitmix64(st) >> 11) * (1.0 / 9007199254740992.0); };
    auto uni = [&](double lo, double hi) { return lo + (hi - lo) * unit(); };
    for (int i = 0; i < 250; ++i) {
        uint64_t e = 1 + (splitmix64(st) % 2046);  // normal exponents 1..2046
        uint64_t m = splitmix64(st) & 0x000FFFFFFFFFFFFFULL;
        addB((e << 52) | m);
    }
    for (int i = 0; i < 120; ++i) {
        uint64_t m = splitmix64(st) & 0x000FFFFFFFFFFFFFULL;
        if (m == 0) m = 1;
        addB(m);  // subnormal
    }
    for (int i = 0; i < 150; ++i) addD(uni(0.5, 2.0));
    for (int i = 0; i < 80; ++i) addD(1.0 + uni(-1e-12, 1e-12));
    for (int i = 0; i < 80; ++i) addD(1.0 + uni(-1e-5, 1e-5));
    for (int i = 0; i < 80; ++i) addD(uni(1e-300, 1e300));
    for (int i = 0; i < 60; ++i) addD(-uni(1e-300, 1e300));

    std::vector<uint64_t> out;
    for (uint64_t b : v) {
        if (std::find(out.begin(), out.end(), b) == out.end()) out.push_back(b);
    }
    return out;
}

// ---- exp inputs -----------------------------------------------------------
std::vector<uint64_t> buildExpInputs(uint64_t seed) {
    std::vector<uint64_t> v;
    auto addD = [&](double d) { v.push_back(bitsOf(d)); };
    auto addB = [&](uint64_t b) { v.push_back(b); };

    addB(0x0000000000000000ULL);
    addB(0x8000000000000000ULL);
    addB(kPosInfBits);
    addB(kNegInfBits);
    addB(kQNaNBits);
    addB(kNegQNaNBits);
    addB(kSNaNBits);
    for (double d : {1.0, -1.0, 0.5, -0.5, 2.0, -2.0, 10.0, -10.0, 100.0, -100.0, 700.0, -700.0,
                     708.0, -708.0, 709.0, -709.0, 709.78, -709.78, 710.0, -710.0, 744.0, -744.0,
                     745.0, -744.4400719213812, -745.0, -745.1, -745.1332191019412, -745.2, 746.0,
                     -746.0, 1000.0, -1000.0, 1e300, -1e300, 1e-20, -1e-20, 1e-300, -1e-300,
                     std::numeric_limits<double>::denorm_min(), -std::numeric_limits<double>::denorm_min()}) {
        addD(d);
    }
    // Overflow boundary: ln(DBL_MAX) = 709.782712893384...
    const double lnMax = 709.782712893384;
    addD(lnMax);
    addD(std::nextafter(lnMax, 0.0));
    addD(std::nextafter(lnMax, 1000.0));
    double up = lnMax, dn = lnMax;
    for (int i = 0; i < 4; ++i) {
        up = std::nextafter(up, 1000.0);
        dn = std::nextafter(dn, 0.0);
        addD(up);
        addD(dn);
    }
    for (double off : {-1e-10, 1e-10, -1e-8, 1e-8, -1e-6, 1e-6, -1e-4, 1e-4, -0.01, 0.01, -0.1, 0.1}) addD(lnMax + off);
    // Underflow boundaries: ln(min normal) = -708.3964185322641,
    // ln(min subnormal) = -744.4400719213812, half-min-subnormal tie ~ -745.1332191019412.
    for (double base : {-708.3964185322641, -744.4400719213812, -745.1332191019412, -700.0, -745.0}) {
        addD(base);
        addD(std::nextafter(base, 0.0));
        addD(std::nextafter(base, -1000.0));
        for (double off : {-1e-9, 1e-9, -1e-6, 1e-6, -1e-4, 1e-4, -0.01, 0.01, -0.5, 0.5}) addD(base + off);
    }
    for (int i = -20; i <= 20; ++i) addD(static_cast<double>(i));

    uint64_t st = seed ^ 0x3C3C3C3C3C3C3C3CULL;
    auto unit = [&]() { return static_cast<double>(splitmix64(st) >> 11) * (1.0 / 9007199254740992.0); };
    auto uni = [&](double lo, double hi) { return lo + (hi - lo) * unit(); };
    for (int i = 0; i < 400; ++i) addD(uni(-10.0, 10.0));
    for (int i = 0; i < 500; ++i) addD(uni(-700.0, 700.0));
    for (int i = 0; i < 500; ++i) addD(uni(-746.0, 710.0));
    for (int i = 0; i < 150; ++i) addD(uni(-745.2, 0.0));
    for (int i = 0; i < 150; ++i) addD(uni(0.0, 710.0));

    std::vector<uint64_t> out;
    for (uint64_t b : v) {
        if (std::find(out.begin(), out.end(), b) == out.end()) out.push_back(b);
    }
    return out;
}

// ---- pow cases ------------------------------------------------------------
void addPowCases(std::vector<TestCase>& cases, uint64_t seed) {
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    struct P { double a, b; };
    const P specific[] = {
        {2.0, 10.0}, {4.0, 0.5}, {0.0, 0.0}, {-0.0, 0.0}, {0.0, 1.0}, {0.0, -1.0}, {-0.0, 1.0},
        {-0.0, -1.0}, {-0.0, 3.0}, {-0.0, -3.0}, {-0.0, 2.0}, {-0.0, -2.0}, {-0.0, 0.5}, {-0.0, -0.5},
        {1.0, inf}, {1.0, -inf}, {1.0, nan}, {1.0, 0.0}, {-1.0, inf}, {-1.0, -inf}, {-1.0, nan},
        {-1.0, 2.0}, {-1.0, 3.0}, {-1.0, 0.5}, {-1.0, -2.0}, {-1.0, -3.0}, {2.0, -10.0}, {10.0, 3.0},
        {10.0, -3.0}, {2.0, 0.5}, {9.0, 0.5}, {16.0, 0.25}, {2.0, 1023.0}, {2.0, 1024.0}, {2.0, -1022.0},
        {2.0, -1024.0}, {2.0, -1074.0}, {2.0, -1075.0}, {1.5, 2.5}, {0.5, 0.5}, {-2.0, 3.0}, {-2.0, 2.0},
        {-2.0, 0.5}, {-2.0, -3.0}, {-8.0, 1.0 / 3.0}, {inf, 2.0}, {inf, -2.0}, {inf, inf}, {inf, -inf},
        {inf, 0.0}, {-inf, 3.0}, {-inf, 2.0}, {-inf, -3.0}, {-inf, inf}, {-inf, -inf}, {-inf, 0.5},
        {-inf, -0.5}, {nan, 0.0}, {nan, 2.0}, {0.0, nan}, {1.0, nan}, {2.5, nan}, {0.0, inf}, {0.0, -inf},
        {2.0, 1e300}, {2.0, -1e300}, {1.0 + std::numeric_limits<double>::epsilon(), 1e16},
        {1.0 - std::numeric_limits<double>::epsilon() * 0.5, 1e16}, {3.0, 200.0}, {3.0, -200.0},
        {10.0, 300.0}, {10.0, -300.0}, {10.0, 308.0}, {10.0, -308.0}, {10.0, 309.0}, {10.0, -309.0},
        {2.0, 53.0}, {2.0, 54.0}, {2.0, -53.0}, {2.0, -54.0}, {0.5, 1074.0}, {0.5, -1074.0},
    };
    for (const P& p : specific) addBinary(cases, OP_POW, p.a, p.b);

    uint64_t st = seed ^ 0x7E7E7E7E7E7E7E7EULL;
    auto unit = [&]() { return static_cast<double>(splitmix64(st) >> 11) * (1.0 / 9007199254740992.0); };
    auto uni = [&](double lo, double hi) { return lo + (hi - lo) * unit(); };
    // Positive base, fractional / moderate exponent.
    for (int i = 0; i < 300; ++i) {
        double a = std::pow(10.0, uni(-5.0, 5.0));
        double b = uni(-10.0, 10.0);
        addBinary(cases, OP_POW, a, b);
    }
    for (int i = 0; i < 200; ++i) {
        double a = uni(0.5, 2.0);
        double b = uni(-100.0, 100.0);
        addBinary(cases, OP_POW, a, b);
    }
    // Positive base, small integer exponent.
    for (int i = 0; i < 150; ++i) {
        double a = std::pow(10.0, uni(-2.0, 2.0));
        double b = static_cast<double>(static_cast<int>(splitmix64(st) % 41) - 20);
        addBinary(cases, OP_POW, a, b);
    }
    // Negative base, integer exponent.
    for (int i = 0; i < 100; ++i) {
        double a = -std::pow(10.0, uni(-2.0, 2.0));
        double b = static_cast<double>(static_cast<int>(splitmix64(st) % 21) - 10);
        addBinary(cases, OP_POW, a, b);
    }
    // Negative base, fractional exponent -> NaN.
    for (int i = 0; i < 80; ++i) {
        double a = -std::pow(10.0, uni(-2.0, 2.0));
        double b = uni(-5.0, 5.0);
        addBinary(cases, OP_POW, a, b);
    }
    // Special operand combinations.
    const double specialVals[] = {0.0, -0.0, 1.0, -1.0, 2.0, -2.0, 0.5, -0.5, inf, -inf, nan, 1e300, -1e300, 1e-300};
    for (double a : specialVals)
        for (double b : specialVals) addBinary(cases, OP_POW, a, b);
}

// Build the complete case list.
std::vector<TestCase> buildCases(uint64_t seed) {
    std::vector<TestCase> cases;

    std::vector<uint64_t> trig = buildTrigInputs(seed);
    for (uint64_t b : trig) {
        addUnary(cases, OP_SIN, b);
        addUnary(cases, OP_COS, b);
        addUnary(cases, OP_TAN, b);
    }
    for (uint64_t b : buildLogInputs(seed)) addUnary(cases, OP_LOG, b);
    for (uint64_t b : buildExpInputs(seed)) addUnary(cases, OP_EXP, b);
    addPowCases(cases, seed);
    return cases;
}

// ---------------------------------------------------------------------------
// Comparison / reporting
// ---------------------------------------------------------------------------
struct PassRule {
    uint64_t ulp;
    double absTol;
    double relTol;
};

PassRule ruleFor(int op, bool integerExponent) {
    switch (op) {
        case OP_SIN: return {2, 1e-14, 1e-14};
        case OP_COS: return {2, 1e-14, 1e-14};
        case OP_TAN: return {4, 1e-12, 1e-12};
        case OP_LOG: return {3, 1e-14, 1e-14};
        case OP_EXP: return {2, 1e-14, 1e-14};
        case OP_POW: return integerExponent ? PassRule{16, 1e-14, 1e-14} : PassRule{1000000, 1e-14, 1e-12};
        default: return {4, 1e-14, 1e-14};
    }
}

bool isIntegerExponentBits(uint64_t b) {
    uint64_t ab = absBits(b);
    if (ab >= 0x4340000000000000ULL) return true;  // all doubles >= 2^53 are integers (even)
    double y = doubleOf(b);
    if (std::isnan(y) || std::isinf(y)) return false;
    return y == std::trunc(y);
}

struct Result {
    TestCase c;
    uint64_t expBits = 0;
    uint64_t actBits = 0;
    uint64_t ulp = 0;
    double absErr = 0.0;
    double relErr = 0.0;
    bool finiteCompare = false;
    bool passed = false;
    std::string reason;
};

Result evaluate(const TestCase& c, uint64_t actBits) {
    Result r;
    r.c = c;
    r.actBits = actBits;
    double e = referenceValue(c);
    r.expBits = bitsOf(e);
    bool intExp = isIntegerExponentBits(c.b);
    PassRule rule = ruleFor(c.op, intExp);

    if (std::isnan(e)) {
        r.passed = isNaNbits(actBits);
        if (!r.passed) r.reason = "expected NaN, got " + std::to_string(doubleOf(actBits));
        return r;
    }
    if (std::isinf(e)) {
        r.passed = (actBits == r.expBits);
        if (!r.passed) r.reason = "expected " + std::string(e > 0 ? "+inf" : "-inf");
        return r;
    }
    if (e == 0.0) {
        // Signed zero must match exactly; for pow near the half-min-subnormal
        // tie a 1-ulp underflow difference is tolerated (documented limitation).
        r.passed = (actBits == r.expBits);
        if (!r.passed) {
            uint64_t ud = ulpDist(actBits, r.expBits);
            bool sameSign = ((actBits >> 63) == (r.expBits >> 63));
            if (c.op == OP_POW && ud <= 1 && sameSign) r.passed = true;
        }
        if (!r.passed) r.reason = "expected signed zero";
        return r;
    }
    // Finite non-zero expected.
    double a = doubleOf(actBits);
    if (isNaNbits(actBits) || isInfBits(actBits)) {
        r.passed = false;
        r.reason = "expected finite, got NaN/Inf";
        return r;
    }
    r.finiteCompare = true;
    r.ulp = ulpDist(actBits, r.expBits);
    r.absErr = std::fabs(a - e);
    r.relErr = r.absErr / std::fabs(e);
    bool ok = (r.ulp <= rule.ulp) || (r.absErr <= rule.absTol) || (r.relErr <= rule.relTol);
    r.passed = ok;
    if (!ok) {
        char buf[160];
        std::snprintf(buf, sizeof buf, "ulp=%llu abs=%.3g rel=%.3g (tol ulp=%llu abs=%.0e rel=%.0e)",
                      static_cast<unsigned long long>(r.ulp), r.absErr, r.relErr,
                      static_cast<unsigned long long>(rule.ulp), rule.absTol, rule.relTol);
        r.reason = buf;
    }
    return r;
}

void printCase(const char* prefix, const TestCase& c, const Result* r) {
    double x = doubleOf(c.a);
    double y = doubleOf(c.b);
    std::printf("%s%s x=%.17g (0x%016llX)", prefix, opName(c.op), x,
                static_cast<unsigned long long>(c.a));
    if (c.op == OP_POW)
        std::printf(" y=%.17g (0x%016llX)", y, static_cast<unsigned long long>(c.b));
    if (r) {
        std::printf(" exp=0x%016llX act=0x%016llX ulp=%llu abs=%.3g rel=%.3g",
                    static_cast<unsigned long long>(r->expBits),
                    static_cast<unsigned long long>(r->actBits),
                    static_cast<unsigned long long>(r->ulp), r->absErr, r->relErr);
        if (!r->passed) std::printf("  [FAIL: %s]", r->reason.c_str());
    }
    std::printf("\n");
}

struct Bucket {
    size_t n = 0;
    size_t fails = 0;
    uint64_t maxUlp = 0;
    double maxAbs = 0.0;
    double maxRel = 0.0;
    size_t worstUlp = static_cast<size_t>(-1);
    size_t worstRel = static_cast<size_t>(-1);
    size_t worstAbs = static_cast<size_t>(-1);
    void add(size_t idx, const Result& r) {
        ++n;
        if (!r.passed) ++fails;
        if (!r.finiteCompare) return;
        if (r.ulp > maxUlp || worstUlp == static_cast<size_t>(-1)) {
            if (r.ulp > maxUlp) maxUlp = r.ulp;
            worstUlp = idx;
        }
        if (r.absErr > maxAbs || worstAbs == static_cast<size_t>(-1)) {
            if (r.absErr > maxAbs) maxAbs = r.absErr;
            worstAbs = idx;
        }
        if (r.relErr > maxRel || worstRel == static_cast<size_t>(-1)) {
            if (r.relErr > maxRel) maxRel = r.relErr;
            worstRel = idx;
        }
    }
};

// Format a double bit pattern for human-readable spot-check output.
void formatVal(uint64_t bits, char* out, size_t n) {
    double v = doubleOf(bits);
    if (std::isnan(v)) {
        std::snprintf(out, n, "NaN");
    } else if (std::isinf(v)) {
        std::snprintf(out, n, "%s", v > 0 ? "+inf" : "-inf");
    } else if (v == 0.0) {
        std::snprintf(out, n, "%s", (bits >> 63) ? "-0" : "+0");
    } else {
        std::snprintf(out, n, "%.17g", v);
    }
}

struct SpotCheck {
    Op op;
    uint64_t a;
    uint64_t b;
    const char* label;
};

const SpotCheck kSpotChecks[] = {
    {OP_SIN, 0x0000000000000000ULL, 0, "sin(+0)"},
    {OP_SIN, 0x8000000000000000ULL, 0, "sin(-0)"},
    {OP_COS, 0x0000000000000000ULL, 0, "cos(+0)"},
    {OP_SIN, 0x3FF921FB54442D18ULL, 0, "sin(pi/2 nearest double)"},
    {OP_TAN, 0x3FF921FB54442D18ULL, 0, "tan(pi/2 nearest double)"},
    {OP_SIN, 0x400921FB54442D18ULL, 0, "sin(pi nearest double)"},
    {OP_SIN, 0x412E848000000000ULL, 0, "sin(1e6)"},
    {OP_SIN, 0x41CDCD6500000000ULL, 0, "sin(1e9)"},
    {OP_SIN, 0x7FEFFFFFFFFFFFFFULL, 0, "sin(DBL_MAX)"},
    {OP_SIN, kPosInfBits, 0, "sin(+inf)"},
    {OP_LOG, 0x0000000000000000ULL, 0, "log(+0)"},
    {OP_LOG, 0x8000000000000000ULL, 0, "log(-0)"},
    {OP_LOG, 0xBFF0000000000000ULL, 0, "log(-1)"},
    {OP_LOG, 0x3FF0000000000000ULL, 0, "log(1)"},
    {OP_LOG, kPosInfBits, 0, "log(+inf)"},
    {OP_LOG, 0x0000000000000001ULL, 0, "log(min subnormal)"},
    {OP_LOG, 0x7FEFFFFFFFFFFFFFULL, 0, "log(DBL_MAX)"},
    {OP_EXP, 0x0000000000000000ULL, 0, "exp(0)"},
    {OP_EXP, 0x3FF0000000000000ULL, 0, "exp(1)"},
    {OP_EXP, kNegInfBits, 0, "exp(-inf)"},
    {OP_EXP, kPosInfBits, 0, "exp(+inf)"},
    {OP_EXP, 0x4086300000000000ULL, 0, "exp(710)"},
    {OP_EXP, 0xC087500000000000ULL, 0, "exp(-746)"},
    {OP_POW, 0x4000000000000000ULL, 0x4024000000000000ULL, "pow(2,10)"},
    {OP_POW, 0x4010000000000000ULL, 0x3FE0000000000000ULL, "pow(4,0.5)"},
    {OP_POW, 0x0000000000000000ULL, 0x0000000000000000ULL, "pow(0,0)"},
    {OP_POW, 0xC000000000000000ULL, 0x4008000000000000ULL, "pow(-2,3)"},
    {OP_POW, 0xC000000000000000ULL, 0x3FE0000000000000ULL, "pow(-2,0.5)"},
    {OP_POW, 0x3FF0000000000000ULL, kQNaNBits, "pow(1,NaN)"},
    {OP_POW, kQNaNBits, 0x0000000000000000ULL, "pow(NaN,0)"},
    {OP_POW, 0x8000000000000000ULL, 0x4008000000000000ULL, "pow(-0,3)"},
    {OP_POW, 0xBFF0000000000000ULL, kPosInfBits, "pow(-1,+inf)"},
    {OP_POW, 0x4000000000000000ULL, 0xC024000000000000ULL, "pow(2,-10)"},
    {OP_POW, 0x4000000000000000ULL, 0x4090000000000000ULL, "pow(2,1024)"},
    {OP_POW, 0x4000000000000000ULL, 0xC090000000000000ULL, "pow(2,-1024)"},
    {OP_POW, 0x4000000000000000ULL, 0xC090C80000000000ULL, "pow(2,-1074)"},
    {OP_POW, 0x4000000000000000ULL, 0xC090CC0000000000ULL, "pow(2,-1075)"},
    {OP_POW, 0xC000000000000000ULL, 0xC008000000000000ULL, "pow(-2,-3)"},
};

void printSpotChecks(const std::vector<TestCase>& cases, const std::vector<Result>& results) {
    std::printf("\nSpot checks (expected vs actual from the generated native ELF, compared to host std::*):\n");
    for (const SpotCheck& s : kSpotChecks) {
        size_t idx = static_cast<size_t>(-1);
        for (size_t i = 0; i < cases.size(); ++i) {
            if (cases[i].op != s.op || cases[i].a != s.a) continue;
            if (s.op == OP_POW && cases[i].b != s.b) continue;
            idx = i;
            break;
        }
        if (idx == static_cast<size_t>(-1)) {
            std::printf("  %-30s (not present in this suite)\n", s.label);
            continue;
        }
        const Result& r = results[idx];
        char expBuf[64], actBuf[64];
        formatVal(r.expBits, expBuf, sizeof expBuf);
        formatVal(r.actBits, actBuf, sizeof actBuf);
        std::printf("  %-30s expected=%-24s actual=%-24s", s.label, expBuf, actBuf);
        if (r.finiteCompare) {
            std::printf(" ulp=%-4llu abs=%-9.3g rel=%-9.3g",
                        static_cast<unsigned long long>(r.ulp), r.absErr, r.relErr);
        }
        std::printf("  %s\n", r.passed ? "OK" : "FAIL");
    }
}

// Task-target ranges: |x| <= 1e6 for trig, all positive finite for log,
// x in [-700, 700] for exp, and pow split into integer/huge/non-integer y.
constexpr int kNumTargetRanges = 7;
const char* kTargetRangeLabels[kNumTargetRanges] = {
    "sin  |x| <= 1e6",        "cos  |x| <= 1e6",        "tan  |x| <= 1e6",
    "log  positive finite (all)", "exp  x in [-700, 700]", "pow  finite x, integer |y|<2^53",
    "pow  finite positive x, non-integer y",
};

int targetRangeOf(const TestCase& c) {
    double x = doubleOf(c.a);
    double y = doubleOf(c.b);
    bool xFinite = std::isfinite(x);
    if (c.op == OP_SIN || c.op == OP_COS || c.op == OP_TAN) {
        if (xFinite && std::fabs(x) <= 1e6) return c.op;  // 0,1,2
        return -1;
    }
    if (c.op == OP_LOG) return (xFinite && x > 0.0) ? 3 : -1;
    if (c.op == OP_EXP) return (xFinite && x >= -700.0 && x <= 700.0) ? 4 : -1;
    if (c.op == OP_POW) {
        if (!xFinite || !std::isfinite(y)) return -1;
        if (x > 0.0) {
            if (isIntegerExponentBits(c.b) && std::fabs(y) < 9007199254740992.0) return 5;
            if (!isIntegerExponentBits(c.b)) return 6;
        }
        return -1;
    }
    return -1;
}

// Run the full suite and report.  Returns true if all cases pass.
bool runSuite(const std::vector<TestCase>& cases, bool verbose) {
    a64::Asm::Image img;
    try {
        img = buildTestImage(cases);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: failed to assemble test ELF: %s\n", e.what());
        return false;
    }
    std::vector<uint8_t> out;
    std::string err;
    if (!writeAndRun(img, out, err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return false;
    }
    if (out.size() != cases.size() * 8) {
        std::fprintf(stderr, "error: native output has %zu bytes, expected %zu\n", out.size(),
                     cases.size() * 8);
        return false;
    }

    std::vector<Result> results;
    results.reserve(cases.size());
    for (size_t i = 0; i < cases.size(); ++i) {
        uint64_t ab = 0;
        for (int j = 0; j < 8; ++j)
            ab |= static_cast<uint64_t>(out[i * 8 + static_cast<size_t>(j)]) << (8 * j);
        results.push_back(evaluate(cases[i], ab));
    }

    Bucket over[OP_COUNT];
    Bucket cat[OP_COUNT][CAT_COUNT];
    std::vector<size_t> failIdx;
    for (size_t i = 0; i < results.size(); ++i) {
        const Result& r = results[i];
        over[r.c.op].add(i, r);
        int c = categoryFor(r.c);
        cat[r.c.op][c].add(i, r);
        if (!r.passed) failIdx.push_back(i);
    }

    std::printf("\nOverall summary:\n");
    std::printf("  %-5s %7s %6s %8s %8s\n", "op", "cases", "fails", "special", "finite");
    std::printf("  ---------------------------------------------\n");
    for (int op = 0; op < OP_COUNT; ++op) {
        const Bucket& b = over[op];
        size_t special = 0, finite = 0;
        for (size_t i = 0; i < results.size(); ++i) {
            if (results[i].c.op != op) continue;
            double e = doubleOf(results[i].expBits);
            if (std::isnan(e) || std::isinf(e) || e == 0.0) ++special;
            else ++finite;
        }
        std::printf("  %-5s %7zu %6zu %8zu %8zu\n", opName(op), b.n, b.fails, special, finite);
    }

    Bucket target[kNumTargetRanges];
    for (size_t i = 0; i < results.size(); ++i) {
        int tr = targetRangeOf(results[i].c);
        if (tr >= 0) target[tr].add(i, results[i]);
    }
    std::printf("\nTask-target ranges (error columns over finite non-zero expected results):\n");
    for (int t = 0; t < kNumTargetRanges; ++t) {
        const Bucket& b = target[t];
        if (b.n == 0) continue;
        std::printf("  %-36s n=%-5zu fails=%-3zu max_ulp=%-5llu max_abs=%-10.3g max_rel=%-10.3g\n",
                    kTargetRangeLabels[t], b.n, b.fails, static_cast<unsigned long long>(b.maxUlp),
                    b.maxAbs, b.maxRel);
        if (b.worstUlp != static_cast<size_t>(-1) && b.maxUlp > 1) {
            std::printf("      worst ulp: ");
            printCase("", results[b.worstUlp].c, &results[b.worstUlp]);
        }
    }

    printSpotChecks(cases, results);

    std::printf("\nPer-category breakdown:\n");
    for (int op = 0; op < OP_COUNT; ++op) {
        for (int c = 0; c < CAT_COUNT; ++c) {
            const Bucket& b = cat[op][c];
            if (b.n == 0) continue;
            std::printf("  %-3s %-28s n=%-5zu fails=%-3zu max_ulp=%-8llu max_abs=%-10.3g max_rel=%-10.3g\n",
                        opName(op), categoryName(op, c), b.n, b.fails,
                        static_cast<unsigned long long>(b.maxUlp), b.maxAbs, b.maxRel);
        }
    }

    std::printf("\nWorst cases by ulp / relative error (finite non-zero expected):\n");
    for (int op = 0; op < OP_COUNT; ++op) {
        const Bucket& b = over[op];
        if (b.worstUlp == static_cast<size_t>(-1)) continue;
        if (b.worstUlp != static_cast<size_t>(-1)) {
            const Result& r = results[b.worstUlp];
            std::printf("  [%s max ulp]", opName(op));
            printCase(" ", r.c, &r);
        }
        if (b.worstRel != static_cast<size_t>(-1)) {
            const Result& r = results[b.worstRel];
            std::printf("  [%s max rel]", opName(op));
            printCase(" ", r.c, &r);
        }
        if (b.worstAbs != static_cast<size_t>(-1)) {
            const Result& r = results[b.worstAbs];
            std::printf("  [%s max abs]", opName(op));
            printCase(" ", r.c, &r);
        }
    }

    if (verbose) {
        for (size_t i = 0; i < results.size(); ++i) {
            if (!results[i].finiteCompare && results[i].passed) continue;
            std::printf("case %zu: ", i);
            printCase("", results[i].c, &results[i]);
        }
    }

    if (failIdx.empty()) {
        std::printf("\nPASS: all %zu cases within tolerances (special values, signed zeros, and finite ulp/error rules).\n",
                    results.size());
        return true;
    }
    std::printf("\nFAIL: %zu of %zu cases outside tolerances. First failures:\n", failIdx.size(), results.size());
    size_t shown = 0;
    for (size_t idx : failIdx) {
        if (shown++ >= 40) break;
        std::printf("case %zu: ", idx);
        printCase("", results[idx].c, &results[idx]);
    }
    return false;
}

// Run ABI check image; expected stdout is "ABI_OK\n".
bool runAbiCheck() {
    a64::Asm::Image img;
    try {
        img = buildAbiImage();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ABI check error: %s\n", e.what());
        return false;
    }
    std::vector<uint8_t> out;
    std::string err;
    if (!writeAndRun(img, out, err)) {
        std::fprintf(stderr, "ABI check error: %s\n", err.c_str());
        return false;
    }
    std::string s(out.begin(), out.end());
    if (s != "ABI_OK\n") {
        std::fprintf(stderr, "ABI check FAILED: got [%s]\n", s.c_str());
        return false;
    }
    std::printf("[ABI] OK: x19-x28, x29, x30 and SP preserved for h_rt_sin/cos/tan/log/exp/pow\n");
    return true;
}

// Run self-contained image (only emitNativeMathRuntime; raw syscalls).
bool runSelfContainedCheck() {
    a64::Asm::Image img;
    try {
        img = buildSelfContainedImage();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "self-contained check error: %s\n", e.what());
        return false;
    }
    std::vector<uint8_t> out;
    std::string err;
    if (!writeAndRun(img, out, err)) {
        std::fprintf(stderr, "self-contained check error: %s\n", err.c_str());
        return false;
    }
    if (out.size() != 32) {
        std::fprintf(stderr, "self-contained check FAILED: got %zu bytes, expected 32\n", out.size());
        return false;
    }
    uint64_t got[4] = {0, 0, 0, 0};
    for (int k = 0; k < 4; ++k)
        for (int j = 0; j < 8; ++j)
            got[k] |= static_cast<uint64_t>(out[static_cast<size_t>(k * 8 + j)]) << (8 * j);
    const uint64_t exp[4] = {kOneBits, kOneBits, 0x4090000000000000ULL /* 1024.0 */, 0x0000000000000000ULL};
    const char* names[4] = {"sin(pi/2)", "exp(0)", "pow(2,10)", "log(1)"};
    bool ok = true;
    for (int k = 0; k < 4; ++k) {
        if (got[k] != exp[k]) {
            ok = false;
            std::fprintf(stderr, "self-contained check FAILED: %s = 0x%016llX, expected 0x%016llX\n",
                         names[k], static_cast<unsigned long long>(got[k]),
                         static_cast<unsigned long long>(exp[k]));
        }
    }
    if (ok) {
        std::printf("[self-contained] OK: math module works with emitNativeMathRuntime alone (no base runtime); "
                    "sin(pi/2)=1, exp(0)=1, pow(2,10)=1024, log(1)=0\n");
    }
    return ok;
}

// Rough benchmark: wall-clock ns per native call (includes process startup).
void runBench() {
    const uint64_t kIters = 2000000;
    struct BenchItem {
        Op op;
        uint64_t a;
        uint64_t b;
    };
    const BenchItem items[OP_COUNT] = {
        {OP_SIN, kPiOver2Bits + 12345, 0},
        {OP_COS, kPiOver2Bits + 12345, 0},
        {OP_TAN, kPiOver2Bits + 12345, 3072},
        {OP_LOG, 0x4005BF0A8B145769ULL /* e */, 0},
        {OP_EXP, 0x3FF0000000000000ULL /* 1.0 */, 0},
        {OP_POW, kTwoBits, 0x4024000000000000ULL /* 10.0 */},
    };
    std::printf("\nRough benchmark (%llu calls per function, includes process startup):\n",
                static_cast<unsigned long long>(kIters));
    for (const BenchItem& it : items) {
        a64::Asm::Image img;
        try {
            img = buildBenchImage(it.op, kIters, it.a, it.b);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "bench error (%s): %s\n", opName(it.op), e.what());
            continue;
        }
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        std::vector<uint8_t> out;
        std::string err;
        bool ok = writeAndRun(img, out, err);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        if (!ok) {
            std::fprintf(stderr, "bench error (%s): %s\n", opName(it.op), err.c_str());
            continue;
        }
        double sec = static_cast<double>(t1.tv_sec - t0.tv_sec) +
                     static_cast<double>(t1.tv_nsec - t0.tv_nsec) * 1e-9;
        std::printf("  %-3s %8.2f ns/call  (%.3f ms total)\n", opName(it.op), sec * 1e9 / kIters,
                    sec * 1e3);
    }
}

void printUsage(const char* argv0) {
    std::fprintf(stderr,
                 "Usage: %s [options]\n"
                 "  --seed S       PRNG seed for random cases (default 20240601)\n"
                 "  --verbose      print passing finite cases as well as failures\n"
                 "  --bench        measure rough ns/call for each function\n"
                 "  --skip-abi     skip the ABI preservation check\n"
                 "  --help         show this message\n",
                 argv0);
}

}  // namespace

int main(int argc, char** argv) {
    uint64_t seed = 20240601ULL;
    bool verbose = false;
    bool bench = false;
    bool skipAbi = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--seed") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "error: --seed requires a value\n");
                return 2;
            }
            seed = std::strtoull(argv[++i], nullptr, 10);
        } else if (arg == "--verbose") {
            verbose = true;
        } else if (arg == "--bench") {
            bench = true;
        } else if (arg == "--skip-abi") {
            skipAbi = true;
        } else if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        } else {
            std::fprintf(stderr, "error: unknown argument '%s'\n", arg.c_str());
            printUsage(argv[0]);
            return 2;
        }
    }

    std::printf("== Native math runtime test (seed=%llu) ==\n", static_cast<unsigned long long>(seed));
    if (!runSelfContainedCheck()) return 1;
    if (!skipAbi && !runAbiCheck()) return 1;
    if (!runNanPropagationCheck()) return 1;

    std::vector<TestCase> cases = buildCases(seed);
    size_t perOp[OP_COUNT] = {0};
    for (const TestCase& c : cases) ++perOp[c.op];
    std::printf("\nGenerated %zu cases:", cases.size());
    for (int op = 0; op < OP_COUNT; ++op) std::printf(" %s=%zu", opName(op), perOp[op]);
    std::printf("\n");

    bool ok = runSuite(cases, verbose);
    if (bench) runBench();
    return ok ? 0 : 1;
}
