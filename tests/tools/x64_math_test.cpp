// Differential test for the x86-64 runtime math helpers.
//
// Compares the x86-64 machine-code math routines (emitX64Runtime: h_rt_sin,
// h_rt_cos, h_rt_tan, h_rt_log, h_rt_exp, h_rt_pow and the internal software
// FMA x64_fma) against:
//   * the AArch64 native math runtime (emitNativeMathRuntime) executed on the
//     host (or under qemu-aarch64 on an x86-64 host) for sin/cos/tan/log/exp/
//     pow -- results must match bit-for-bit;
//   * the host C library std::fma for x64_fma.
//
// Both runtimes are assembled into small ELF programs on the fly with an
// embedded table of test records [op, a, b, c]; the programs write raw
// little-endian result bit patterns to stdout.  No external toolchain is
// used.  The x86-64 program is executed directly on x86-64 hosts or with
// qemu-x86_64 (discovered via $QEMU_X86_64, /tmp/x64tools/qstatic/... or
// PATH).
//
// Build (from the repository root, one command):
//   g++ -std=gnu++20 -O1 -Isrc tests/tools/x64_math_test.cpp src/x64_runtime.cpp
//       src/x64.cpp src/native_rt_math.cpp src/native_runtime.cpp src/arm64.cpp
//       -o /tmp/x64_math_test -lm
//
// Usage:
//   /tmp/x64_math_test                # fixed edge cases + fuzz
//   /tmp/x64_math_test --count 2000   # more random cases per op
//   /tmp/x64_math_test --seed 42 --verbose
//
// Exit status: 0 all match; 1 mismatches; 2 harness/build error.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "arm64.hpp"
#include "native_rt_math.hpp"
#include "native_runtime.hpp"
#include "x64.hpp"
#include "x64_runtime.hpp"

namespace {

enum Op : uint8_t {
    OP_SIN = 0,
    OP_COS = 1,
    OP_TAN = 2,
    OP_LOG = 3,
    OP_EXP = 4,
    OP_POW = 5,
    OP_FMA = 6,
    OP_COUNT = 7,
};

const char* opName(int op) {
    switch (op) {
        case OP_SIN: return "sin";
        case OP_COS: return "cos";
        case OP_TAN: return "tan";
        case OP_LOG: return "log";
        case OP_EXP: return "exp";
        case OP_POW: return "pow";
        case OP_FMA: return "fma";
        default: return "?";
    }
}

struct Case {
    uint8_t op = 0;
    uint64_t a = 0, b = 0, c = 0;
};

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
bool isNaNbits(uint64_t b) {
    return (b & 0x7FF0000000000000ULL) == 0x7FF0000000000000ULL &&
           (b & 0x000FFFFFFFFFFFFFULL) != 0;
}
uint64_t splitmix64(uint64_t& state) {
    uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

bool writeAndRun(const std::vector<uint8_t>& bytes, const std::string& qemu,
                 std::vector<uint8_t>& out, std::string& err) {
    char path[] = "/tmp/x64_math_test_XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) {
        err = "mkstemp failed";
        return false;
    }
    size_t off = 0;
    while (off < bytes.size()) {
        ssize_t n = write(fd, bytes.data() + off, bytes.size() - off);
        if (n <= 0) {
            close(fd);
            unlink(path);
            err = "write temp ELF failed";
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
    std::string cmd = qemu.empty() ? std::string(path) : (qemu + " " + path);
    FILE* p = popen(cmd.c_str(), "r");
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
        err = "test program exited abnormally (status " + std::to_string(st) + ")";
        return false;
    }
    return true;
}

std::string findQemuX64() {
    const char* env = std::getenv("QEMU_X86_64");
    std::vector<std::string> cands;
    if (env && *env) cands.push_back(env);
    cands.push_back("/tmp/x64tools/qstatic/usr/bin/qemu-x86_64-static");
    cands.push_back("/tmp/x64tools/qemu/usr/bin/qemu-x86_64-static");
    cands.push_back("/usr/bin/qemu-x86_64-static");
    cands.push_back("/usr/bin/qemu-x86_64");
    for (const auto& c : cands) {
        if (access(c.c_str(), X_OK) == 0) return c;
    }
    return "";
}

bool hostIsX86() {
#if defined(__x86_64__)
    return true;
#else
    return false;
#endif
}

// ---------------------------------------------------------------- x64 image
std::vector<uint8_t> buildX64Image(const std::vector<Case>& cases) {
    using namespace x64;
    Asm a;
    X64RuntimeData data;
    emitX64Runtime(a, data);

    std::string table(cases.size() * 32, '\0');
    for (size_t i = 0; i < cases.size(); ++i) {
        uint64_t rec[4] = {cases[i].op, cases[i].a, cases[i].b, cases[i].c};
        for (int k = 0; k < 4; ++k)
            for (int j = 0; j < 8; ++j)
                table[i * 32 + static_cast<size_t>(k * 8 + j)] =
                    static_cast<char>((rec[k] >> (8 * j)) & 0xFF);
    }
    std::string tableLabel = a.addBytes(table);
    std::string outLabel = a.addBytes(std::string(cases.size() * 8, '\0'));

    std::string lLoop = a.newLabel("mh_loop"), lDone = a.newLabel("mh_done");
    std::string lSin = a.newLabel("mh_sin"), lCos = a.newLabel("mh_cos"), lTan = a.newLabel("mh_tan");
    std::string lLog = a.newLabel("mh_log"), lExp = a.newLabel("mh_exp"), lPow = a.newLabel("mh_pow");
    std::string lFma = a.newLabel("mh_fma"), lStore = a.newLabel("mh_store");

    a.bind("_start");
    // The compiler's _start is not used; RSP is 16-byte aligned at process
    // entry and every callee establishes its own aligned frame.
    a.movAbs(R12, tableLabel);
    a.movAbs(R13, outLabel);
    a.movImm(R14, static_cast<uint64_t>(cases.size()));
    a.xor_(R15, R15);
    a.bind(lLoop);
    a.cmp(R15, R14);
    a.jcc(AE, lDone);
    a.mov(RAX, Mem::at(R12, 0));
    a.cmpImm(RAX, OP_SIN); a.jcc(E, lSin);
    a.cmpImm(RAX, OP_COS); a.jcc(E, lCos);
    a.cmpImm(RAX, OP_TAN); a.jcc(E, lTan);
    a.cmpImm(RAX, OP_LOG); a.jcc(E, lLog);
    a.cmpImm(RAX, OP_EXP); a.jcc(E, lExp);
    a.cmpImm(RAX, OP_POW); a.jcc(E, lPow);
    a.jmp(lFma);
    a.bind(lSin);
    a.mov(RDI, Mem::at(R12, 8));
    a.call("h_rt_sin");
    a.jmp(lStore);
    a.bind(lCos);
    a.mov(RDI, Mem::at(R12, 8));
    a.call("h_rt_cos");
    a.jmp(lStore);
    a.bind(lTan);
    a.mov(RDI, Mem::at(R12, 8));
    a.call("h_rt_tan");
    a.jmp(lStore);
    a.bind(lLog);
    a.mov(RDI, Mem::at(R12, 8));
    a.call("h_rt_log");
    a.jmp(lStore);
    a.bind(lExp);
    a.mov(RDI, Mem::at(R12, 8));
    a.call("h_rt_exp");
    a.jmp(lStore);
    a.bind(lPow);
    a.mov(RDI, Mem::at(R12, 8));
    a.mov(RSI, Mem::at(R12, 16));
    a.call("h_rt_pow");
    a.jmp(lStore);
    a.bind(lFma);
    a.mov(RDI, Mem::at(R12, 8));
    a.mov(RSI, Mem::at(R12, 16));
    a.mov(RDX, Mem::at(R12, 24));
    a.call("x64_fma");
    a.bind(lStore);
    a.mov(Mem::at(R13, 0), RAX);
    a.addImm(R12, 32);
    a.addImm(R13, 8);
    a.inc(R15);
    a.jmp(lLoop);
    a.bind(lDone);
    a.movImm(RDI, 1);
    a.movAbs(RSI, outLabel);
    a.movImm(RDX, static_cast<uint64_t>(cases.size() * 8));
    a.call("h_rt_write");
    a.xor_(RDI, RDI);
    a.call("h_rt_exit");
    auto img = a.buildElf("_start");
    return img.bytes;
}

// -------------------------------------------------------------- ARM64 image
std::vector<uint8_t> buildArm64Image(const std::vector<Case>& cases) {
    using namespace a64;
    Asm a;
    emitNativeRuntime(a);
    emitNativeMathRuntime(a);

    std::string table(cases.size() * 32, '\0');
    for (size_t i = 0; i < cases.size(); ++i) {
        uint64_t rec[4] = {cases[i].op, cases[i].a, cases[i].b, cases[i].c};
        for (int k = 0; k < 4; ++k)
            for (int j = 0; j < 8; ++j)
                table[i * 32 + static_cast<size_t>(k * 8 + j)] =
                    static_cast<char>((rec[k] >> (8 * j)) & 0xFF);
    }
    std::string tableLabel = a.addBytes(table);
    std::string outLabel = a.addBytes(std::string(cases.size() * 8, '\0'));

    std::string lLoop = a.newLabel("mh_loop"), lDone = a.newLabel("mh_done");
    std::string lSin = a.newLabel("mh_sin"), lCos = a.newLabel("mh_cos"), lTan = a.newLabel("mh_tan");
    std::string lLog = a.newLabel("mh_log"), lExp = a.newLabel("mh_exp"), lPow = a.newLabel("mh_pow");
    std::string lStore = a.newLabel("mh_store");

    a.bind("_start");
    // X21 = cursor, X22 = out, X20 = count, X19 = index.
    a.movAbs(X21, tableLabel);
    a.movAbs(X22, outLabel);
    a.movImm(X20, static_cast<uint64_t>(cases.size()));
    a.movz(X19, 0);
    a.bind(lLoop);
    a.cmp(X19, X20);
    a.bcond(GE, lDone);
    a.ldr(X3, X21, 0);
    a.ldr(X1, X21, 8);
    a.ldr(X2, X21, 16);
    a.cmpi(X3, OP_SIN); a.bcond(EQ, lSin);
    a.cmpi(X3, OP_COS); a.bcond(EQ, lCos);
    a.cmpi(X3, OP_TAN); a.bcond(EQ, lTan);
    a.cmpi(X3, OP_LOG); a.bcond(EQ, lLog);
    a.cmpi(X3, OP_EXP); a.bcond(EQ, lExp);
    a.b(lPow);
    a.bind(lSin); a.mov(X0, X1); a.bl("h_rt_sin"); a.b(lStore);
    a.bind(lCos); a.mov(X0, X1); a.bl("h_rt_cos"); a.b(lStore);
    a.bind(lTan); a.mov(X0, X1); a.bl("h_rt_tan"); a.b(lStore);
    a.bind(lLog); a.mov(X0, X1); a.bl("h_rt_log"); a.b(lStore);
    a.bind(lExp); a.mov(X0, X1); a.bl("h_rt_exp"); a.b(lStore);
    a.bind(lPow); a.mov(X0, X1); a.mov(X1, X2); a.bl("h_rt_pow");
    a.bind(lStore);
    a.str(X0, X22, 0);
    a.addi(X21, X21, 32);
    a.addi(X22, X22, 8);
    a.addi(X19, X19, 1);
    a.b(lLoop);
    a.bind(lDone);
    a.movz(X0, 1);
    a.movAbs(X1, outLabel);
    a.movImm(X2, static_cast<uint64_t>(cases.size() * 8));
    a.bl("h_rt_write");
    a.movz(X0, 0);
    a.bl("h_rt_exit");
    return a.buildElf("_start").bytes;
}

void addEdgeCases(std::vector<Case>& cs) {
    auto add = [&](int op, uint64_t a, uint64_t b = 0, uint64_t c = 0) {
        cs.push_back(Case{static_cast<uint8_t>(op), a, b, c});
    };
    const uint64_t kZero = 0x0000000000000000ULL;
    const uint64_t kNegZero = 0x8000000000000000ULL;
    const uint64_t kOne = 0x3FF0000000000000ULL;
    const uint64_t kNegOne = 0xBFF0000000000000ULL;
    const uint64_t kHalf = 0x3FE0000000000000ULL;
    const uint64_t kTwo = 0x4000000000000000ULL;
    const uint64_t kPi = 0x400921FB54442D18ULL;
    const uint64_t kPi2 = 0x3FF921FB54442D18ULL;
    const uint64_t kPi4 = 0x3FE921FB54442D18ULL;
    const uint64_t kE = 0x4005BF0A8B145769ULL;
    const uint64_t kSqrt2 = 0x3FF6A09E667F3BCDULL;
    const uint64_t kMinSub = 0x0000000000000001ULL;
    const uint64_t kNegMinSub = 0x8000000000000001ULL;
    const uint64_t kMaxSub = 0x000FFFFFFFFFFFFFULL;
    const uint64_t kMinNorm = 0x0010000000000000ULL;
    const uint64_t kMax = 0x7FEFFFFFFFFFFFFFULL;
    const uint64_t kNegMax = 0xFFEFFFFFFFFFFFFFULL;
    const uint64_t kPosInf = 0x7FF0000000000000ULL;
    const uint64_t kNegInf = 0xFFF0000000000000ULL;
    const uint64_t kQNaN = 0x7FF8000000000000ULL;
    const uint64_t kSNaN = 0x7FF0000000000001ULL;
    const uint64_t kNegQNaN = 0xFFF8000000000000ULL;

    const uint64_t trigEdges[] = {
        kZero, kNegZero, kPosInf, kNegInf, kQNaN, kSNaN, kNegQNaN,
        kMinSub, kNegMinSub, kMaxSub, kMinNorm, 0x0000000000001000ULL,
        0x3000000000000000ULL, 0x3FE0000000000000ULL, kOne, kNegOne,
        0x3FF0000000000001ULL, kHalf, kPi4, kPi2, kPi, 0x401921FB54442D18ULL,
        0x4000000000000000ULL, kE, kSqrt2,
        0x4330000000000000ULL, 0x4330000000000001ULL,
        0x433FFFFFFFFFFFFFULL, 0x4340000000000000ULL, kMax, kNegMax,
        0x7FE0000000000000ULL, 0x0010000000000001ULL, 0x3FF0000000000002ULL,
    };
    for (int op = OP_SIN; op <= OP_TAN; ++op) {
        for (uint64_t v : trigEdges) add(op, v);
    }
    const double trigDoubles[] = {
        0.0, -0.0, 0.5, -0.5, 1.0, -1.0, 1.5, 2.0, 3.141592653589793,
        3.14159265358979323846, 6.283185307179586, 1.5707963267948966,
        4.71238898038469, 12345.6789, 1e10, -1e10, 1e15, 4.5e15,
        4.503599627370496e15, 4.503599627370497e15, 1e16, 1e20, 1e50,
        1e100, 1e200, 1e300, 1e-10, 1e-100, 1e-300, 2.2250738585072014e-308,
        5e-324, 1.7976931348623157e308,
    };
    for (int op = OP_SIN; op <= OP_TAN; ++op)
        for (double d : trigDoubles) add(op, bitsOf(d));

    const double logEdges[] = {
        0.0, -0.0, -1.0, 1.0, 2.0, 0.5, 3.141592653589793, 2.718281828459045,
        1.4142135623730951, 10.0, 100.0, 1e6, 1e-6, 1e100, 1e-100, 1e300,
        1e-300, 1.0 + 1e-15, 1.0 - 2.220446049250313e-16,
        2.2250738585072014e-308, 2.225073858507201e-308, 5e-324, 1e-320,
        1.7976931348623157e308, 1.5, 0.75, 0.9999999999999999,
    };
    for (double d : logEdges) add(OP_LOG, bitsOf(d));
    for (uint64_t b : {kPosInf, kNegInf, kQNaN, kSNaN, kNegQNaN, kNegMinSub})
        add(OP_LOG, b);

    const double expEdges[] = {
        0.0, -0.0, 1.0, -1.0, 0.5, -0.5, 0.6931471805599453, -0.6931471805599453,
        2.0, -2.0, 10.0, -10.0, 100.0, -100.0, 700.0, -700.0, 709.0, -709.0,
        709.782712893384, -708.3964185322641, 710.0, -710.0, 745.0, -745.0,
        745.1332191019411, -746.0, -746.1, 1000.0, -1000.0, 1e10, -1e10,
    };
    for (double d : expEdges) add(OP_EXP, bitsOf(d));
    for (uint64_t b : {kPosInf, kNegInf, kQNaN, kSNaN, kNegQNaN, kMinSub})
        add(OP_EXP, b);

    // pow edge combinations
    const uint64_t powBases[] = {kZero, kNegZero, kOne, kNegOne, kTwo, 0x4000000000000001ULL,
                                 kHalf, bitsOf(10.0), kPosInf, kNegInf, kQNaN, kSNaN,
                                 kMinSub, kMaxSub, kMinNorm, kMax, kNegMax, 0xC000000000000000ULL,
                                 0xBFF0000000000001ULL};
    const uint64_t powExps[] = {kZero, kNegZero, kOne, kNegOne, kTwo, bitsOf(3.0), bitsOf(-3.0),
                                bitsOf(0.5), bitsOf(-0.5), bitsOf(2.5), bitsOf(-2.5),
                                bitsOf(1e10), bitsOf(-1e10), kPosInf, kNegInf, kQNaN, kSNaN,
                                0x3CA0000000000000ULL, bitsOf(1024.0), bitsOf(-1024.0),
                                bitsOf(1074.0), bitsOf(-1074.0), 0x4340000000000000ULL,
                                0xC340000000000000ULL};
    for (uint64_t a : powBases) for (uint64_t b : powExps) add(OP_POW, a, b);
    const uint64_t powExtra[][2] = {
        {0x3FE0000000000000ULL, 0x3FD3333333333333ULL},  // 0.5 ^ 0.3
        {0x4000000000000000ULL, 0x4024000000000000ULL},  // 2 ^ 10
        {0x4010000000000000ULL, 0x3FE0000000000000ULL},  // 4 ^ 0.5
        {0x3FF0000000000000ULL, 0x3FE0000000000000ULL},  // 1.5 ^ 0.5
        {0x3FE0000000000000ULL, 0xBFF0000000000000ULL},  // 0.5 ^ -1
        {0x4024000000000000ULL, 0xC07A000000000000ULL},  // 10 ^ -400
        {0x4024000000000000ULL, 0x4073400000000000ULL},  // 10 ^ 308
        {0x4024000000000000ULL, 0xC073400000000000ULL},  // 10 ^ -309
    };
    for (auto& p : powExtra) add(OP_POW, p[0], p[1]);

    // fma edge grid
    const uint64_t fmaVals[] = {kZero, kNegZero, kOne, kNegOne, kHalf, 0x4000000000000000ULL,
                                0x3FF0000000000001ULL, kMinSub, kNegMinSub, kMaxSub, kMinNorm,
                                kMax, kNegMax, kPosInf, kNegInf, kQNaN, kSNaN, 0x4340000000000000ULL,
                                0x43E0000000000000ULL, 0xC3E0000000000000ULL};
    for (uint64_t a : fmaVals) for (uint64_t b : fmaVals) for (uint64_t c : fmaVals)
        add(OP_FMA, a, b, c);
}

void addRandomCases(std::vector<Case>& cs, int perOp, uint64_t seed, uint64_t& st) {
    auto add = [&](int op, uint64_t a, uint64_t b = 0) {
        cs.push_back(Case{static_cast<uint8_t>(op), a, b, 0});
    };
    auto rnd = [&]() { return splitmix64(st); };
    auto rndFinite = [&]() -> uint64_t {
        uint64_t x = rnd();
        uint64_t sign = x & (1ULL << 63);
        uint64_t body = x & 0x7FFFFFFFFFFFFFFFULL;
        int mode = static_cast<int>(rnd() % 12);
        if (mode == 0) {  // tiny/subnormal
            body = rnd() % 0x0020000000000000ULL;
            if (body == 0) body = 1;
        } else if (mode == 1) {  // near 1
            uint64_t ef = 1023 + static_cast<uint64_t>(static_cast<int>(rnd() % 5) - 2);
            body = (ef << 52) | (rnd() & 0xFFFFFFFFFFFFFULL);
        } else if (mode == 2) {  // huge
            uint64_t ef = 2040 + (rnd() % 7);
            body = (ef << 52) | (rnd() & 0xFFFFFFFFFFFFFULL);
        } else if (mode == 3) {  // moderate angles
            double d = (static_cast<double>(rnd() % 2000001) - 1000000.0) / 1000.0;
            return bitsOf(d);
        } else if (mode == 4) {  // near multiples of pi/2
            double k = static_cast<double>(static_cast<int64_t>(rnd() % 1000000) - 500000);
            double d = k * 1.5707963267948966 + ((rnd() & 1) ? 0.0 : doubleOf((rnd() & 0xFFFFFFFFFFFFFULL) | (1023ULL << 52)) * 1e-9);
            return bitsOf(d);
        } else if (mode == 5) {  // exact powers of two
            uint64_t ef = 1 + (rnd() % 2046);
            body = ef << 52;
        } else if (mode == 6) {  // exp-friendly range
            double d = (static_cast<double>(rnd() % 2000000001ULL) - 1000000000.0) / 1.0e6;
            return bitsOf(d);
        }
        return sign | body;
    };
    (void)seed;
    for (int op = OP_SIN; op <= OP_TAN; ++op) {
        for (int i = 0; i < perOp; ++i) add(op, rndFinite());
    }
    for (int i = 0; i < perOp; ++i) {
        uint64_t b = rndFinite() & 0x7FFFFFFFFFFFFFFFULL;
        if (b == 0) b = 1;
        add(OP_LOG, b);
        if (rnd() % 8 == 0) add(OP_LOG, rndFinite() | (1ULL << 63));
    }
    for (int i = 0; i < perOp; ++i) {
        double d;
        int mode = static_cast<int>(rnd() % 6);
        if (mode < 3) d = (static_cast<double>(rnd() % 2000000001ULL) - 1000000000.0) / 1.0e6;
        else if (mode == 3) d = (static_cast<double>(rnd() % 1500001ULL)) / 1000.0;
        else if (mode == 4) d = -(static_cast<double>(rnd() % 1500001ULL)) / 1000.0;
        else d = (static_cast<double>(rnd() % 3000000001ULL) - 1500000000.0) / 1000.0;
        add(OP_EXP, bitsOf(d));
    }
    for (int i = 0; i < perOp; ++i) {
        uint64_t a = rndFinite();
        if (rnd() % 3 == 0) a = bitsOf(std::fabs(doubleOf(a)));
        uint64_t b = 0;
        int mode = static_cast<int>(rnd() % 8);
        if (mode < 2) {  // small integer exponent
            int n = static_cast<int>(rnd() % 41) - 20;
            b = bitsOf(static_cast<double>(n));
        } else if (mode == 2) {  // half-integer exponent
            int n = static_cast<int>(rnd() % 21) - 10;
            b = bitsOf(static_cast<double>(n) + 0.5);
        } else if (mode == 3) {  // large integer exponent
            int n = static_cast<int>(rnd() % 4001) - 2000;
            b = bitsOf(static_cast<double>(n));
        } else {
            b = rndFinite();
        }
        add(OP_POW, a, b);
    }
    for (int i = 0; i < perOp; ++i) {
        // fma: random finite triples, including cancellation and subnormals.
        uint64_t a = rndFinite(), b = rndFinite();
        uint64_t c = rndFinite();
        if (rnd() % 4 == 0) {
            double p = doubleOf(a) * doubleOf(b);
            c = bitsOf(-p);
            if (rnd() & 1) c ^= (rnd() & 7);
        }
        cs.push_back(Case{static_cast<uint8_t>(OP_FMA), a, b, c});
    }
}

}  // namespace

int main(int argc, char** argv) {
    int perOp = 300;
    uint64_t seed = 20261219ULL;
    bool verbose = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--count" && i + 1 < argc) perOp = std::atoi(argv[++i]);
        else if (arg == "--seed" && i + 1 < argc) seed = std::strtoull(argv[++i], nullptr, 10);
        else if (arg == "--verbose") verbose = true;
        else if (arg == "--help") {
            std::printf("usage: %s [--count N] [--seed N] [--verbose]\n", argv[0]);
            return 0;
        }
    }
    std::uint64_t st = seed;
    std::vector<Case> cases;
    addEdgeCases(cases);
    addRandomCases(cases, perOp, seed, st);

    // x64 image runs all ops including fma; ARM64 image ignores fma (harmless).
    std::vector<Case> armCases;
    for (const auto& c : cases) {
        if (c.op <= OP_POW) armCases.push_back(c);
    }
    std::vector<uint8_t> x64Out, armOut;
    std::string err;

    std::string qemu = hostIsX86() ? "" : findQemuX64();
    if (!hostIsX86() && qemu.empty()) {
        std::fprintf(stderr, "no qemu-x86_64 found (set QEMU_X86_64)\n");
        return 2;
    }
    if (!writeAndRun(buildX64Image(cases), qemu, x64Out, err)) {
        std::fprintf(stderr, "x64 image failed: %s\n", err.c_str());
        return 2;
    }
    if (x64Out.size() != cases.size() * 8) {
        std::fprintf(stderr, "x64 output size mismatch: %zu vs %zu\n", x64Out.size(), cases.size() * 8);
        return 2;
    }
    // ARM64 host runs natively; on x86-64 hosts qemu-aarch64 would be needed.
    std::string armQemu;
#if defined(__aarch64__)
#else
    if (const char* q = std::getenv("QEMU_AARCH64")) armQemu = q;
    else armQemu = "qemu-aarch64-static";
#endif
    if (!writeAndRun(buildArm64Image(armCases), armQemu, armOut, err)) {
        std::fprintf(stderr, "arm64 image failed: %s\n", err.c_str());
        return 2;
    }
    if (armOut.size() != armCases.size() * 8) {
        std::fprintf(stderr, "arm64 output size mismatch: %zu vs %zu\n", armOut.size(), armCases.size() * 8);
        return 2;
    }

    size_t ai = 0;
    size_t total[OP_COUNT] = {0};
    size_t mism[OP_COUNT] = {0};
    size_t printed = 0;
    const char* armQemuUnused = armQemu.c_str();
    (void)armQemuUnused;
    for (size_t i = 0; i < cases.size(); ++i) {
        const Case& c = cases[i];
        uint64_t got = 0, expect = 0;
        std::memcpy(&got, x64Out.data() + i * 8, 8);
        if (c.op == OP_FMA) {
            double ref = std::fma(doubleOf(c.a), doubleOf(c.b), doubleOf(c.c));
            expect = bitsOf(ref);
        } else {
            std::memcpy(&expect, armOut.data() + ai * 8, 8);
            ++ai;
        }
        ++total[c.op];
        bool ok = (got == expect) ||
                  (c.op == OP_FMA && isNaNbits(got) && isNaNbits(expect));
        if (c.op != OP_FMA) {
            // x64 vs ARM64 must agree bit-for-bit, including NaN bit patterns.
            ok = (got == expect);
        }
        if (!ok) {
            ++mism[c.op];
            if (printed < 30) {
                ++printed;
                std::printf("MISMATCH op=%s a=%016llx b=%016llx c=%016llx x64=%016llx ref=%016llx\n",
                            opName(c.op),
                            static_cast<unsigned long long>(c.a),
                            static_cast<unsigned long long>(c.b),
                            static_cast<unsigned long long>(c.c),
                            static_cast<unsigned long long>(got),
                            static_cast<unsigned long long>(expect));
            }
        }
    }
    size_t totalMism = 0, totalCases = 0;
    for (int op = 0; op < OP_COUNT; ++op) {
        totalMism += mism[op];
        totalCases += total[op];
        if (verbose || mism[op]) {
            std::printf("  %-4s %7zu cases, %zu mismatches\n", opName(op), total[op], mism[op]);
        }
    }
    std::printf("x64 math parity: %zu cases, %zu mismatches (sin/cos/tan/log/exp/pow vs ARM64; fma vs host std::fma)\n",
                totalCases, totalMism);
    return totalMism ? 1 : 0;
}
