// Standalone test for the native Float formatting runtime
// (`emitNativeFloatRuntime` / `h_rt_float_to_str`).
//
// This test does NOT use the main Hydrogen build. It assembles a small
// AArch64 ELF program on the fly with a64::Asm + emitNativeRuntime +
// emitNativeFloatRuntime and a custom `_start` that formats every double bit
// pattern in an embedded table and writes one result per line to stdout. It
// then runs that ELF and compares the output byte-for-byte with the C++
// reference formatting (`std::ostream << std::setprecision(15) << v`).
//
// Build (from the repository root):
//   g++ -std=gnu++20 -O1 -Isrc tests/tools/rt_float_test.cpp
//       src/native_rt_float.cpp src/native_runtime.cpp src/arm64.cpp
//       -o /tmp/rt_float_test
//
// Usage:
//   /tmp/rt_float_test                 # built-in suite + 2048 random doubles
//   /tmp/rt_float_test --count 10000 --seed 42
//   /tmp/rt_float_test --cases FILE    # compare cases from hex file only
//   /tmp/rt_float_test --cases FILE --emit   # print native outputs only
//   /tmp/rt_float_test --help
//
// Hex file format: one 64-bit IEEE-754 bit pattern per line, hex with optional
// "0x" prefix; blank lines and lines starting with '#' are ignored.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "arm64.hpp"
#include "native_rt_float.hpp"
#include "native_runtime.hpp"

namespace {

// ---------------------------------------------------------------------------
// Small deterministic PRNG (splitmix64) so test suites are reproducible.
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

// C++ reference formatting used by the Hydrogen C++ backend.
std::string expectedFormat(uint64_t bits) {
    double v = doubleOf(bits);
    std::ostringstream os;
    os << std::setprecision(15) << v;
    return os.str();
}

// ---------------------------------------------------------------------------
// Assemble the test ELF: runtime + float runtime + embedded case table + _start
// that formats every case (one line each).
// ---------------------------------------------------------------------------
a64::Asm::Image buildTestImage(const std::vector<uint64_t>& cases) {
    a64::Asm a;
    emitNativeRuntime(a);
    emitNativeFloatRuntime(a);

    // Raw little-endian table of double bit patterns.
    std::string tableBytes;
    tableBytes.resize(cases.size() * 8);
    for (size_t i = 0; i < cases.size(); ++i) {
        uint64_t b = cases[i];
        for (int j = 0; j < 8; ++j)
            tableBytes[i * 8 + static_cast<size_t>(j)] = static_cast<char>((b >> (8 * j)) & 0xFF);
    }
    std::string tableLabel = a.addBytes(tableBytes);
    std::string nlLabel = a.addString("\n");

    using namespace a64;
    const std::string loop = a.newLabel("t_loop");
    const std::string done = a.newLabel("t_done");
    a.bind("_start");
    // x21 = table base, x20 = count, x19 = index (all preserved by the runtime
    // helpers we call: h_rt_float_to_str saves x19-x28, h_rt_write and
    // h_rt_print_str only touch x0-x11).
    a.movAbs(X21, tableLabel);
    a.movImm(X20, static_cast<uint64_t>(cases.size()));
    a.movz(X19, 0);
    a.cbz(X20, done);
    a.bind(loop);
    a.ldrReg(X0, X21, X19);       // x0 = bits(case[i])
    a.bl("h_rt_float_to_str");    // x0 = String ptr
    a.bl("h_rt_print_str");       // write the formatted string
    a.movz(X0, 1);                // write "\n"
    a.movAbs(X1, nlLabel);
    a.addi(X1, X1, 8);
    a.movz(X2, 1);
    a.bl("h_rt_write");
    a.addi(X19, X19, 1);
    a.cmp(X19, X20);
    a.bcond(LT, loop);
    a.bind(done);
    a.movz(X0, 0);
    a.bl("h_rt_exit");
    return a.buildElf("_start");
}

// ---------------------------------------------------------------------------
// ABI-preservation check: call h_rt_float_to_str with sentinel values in
// x19-x28, x29 and SP, then verify every one of them (plus x30 == return
// address) is unchanged and that pi formats correctly.
// Expected stdout: "3.14159265358979ABI_OK\n" (h_rt_print_str adds no newline).
// ---------------------------------------------------------------------------
a64::Asm::Image buildAbiImage() {
    a64::Asm a;
    emitNativeRuntime(a);
    emitNativeFloatRuntime(a);
    std::string okMsg = a.addString("ABI_OK\n");
    std::string failMsg = a.addString("ABI_FAIL\n");
    a.addGlobal("abi_sp_before", 0);

    using namespace a64;
    const std::string l_fail = a.newLabel("abi_fail");
    const std::string l_after = a.newLabel("abi_after");
    constexpr uint64_t kSentinelBase = 0x1900000000000000ULL;
    constexpr uint64_t kSentinelStep = 0x0102030405060708ULL;
    constexpr uint64_t kX29Sentinel = 0x2900290029002900ULL;
    auto sentinel = [&](int i) -> uint64_t { return kSentinelBase + static_cast<uint64_t>(i) * kSentinelStep; };

    a.bind("_start");
    for (int i = 0; i < 10; ++i) a.movImm(X19 + i, sentinel(i));
    a.movImm(X29, kX29Sentinel);
    // Record SP before the call.
    a.addi(X9, SP, 0);
    a.movAbs(X10, "abi_sp_before");
    a.str(X9, X10, 0);
    // Format pi: bits = 0x400921FB54442D18.
    a.movImm(X0, 0x400921FB54442D18ULL);
    a.bl("h_rt_float_to_str");
    a.bind(l_after);
    a.mov(X18, X0);  // keep returned String pointer (x18 is caller-saved; we are the caller)
    // x30 must equal the instruction after the call.
    a.movAbs(X9, l_after);
    a.cmp(X30, X9);
    a.bcond(NE, l_fail);
    // x19-x28 sentinels intact.
    for (int i = 0; i < 10; ++i) {
        a.movImm(X9, sentinel(i));
        a.cmp(X19 + i, X9);
        a.bcond(NE, l_fail);
    }
    // x29 sentinel intact.
    a.movImm(X9, kX29Sentinel);
    a.cmp(X29, X9);
    a.bcond(NE, l_fail);
    // SP restored.
    a.addi(X9, SP, 0);
    a.movAbs(X10, "abi_sp_before");
    a.ldr(X10, X10, 0);
    a.cmp(X9, X10);
    a.bcond(NE, l_fail);
    // Print formatted pi and success marker.
    a.mov(X0, X18);
    a.bl("h_rt_print_str");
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

// Write the ELF to a temporary file, execute it, capture stdout.
bool runImage(const a64::Asm::Image& img, std::string& out, std::string& err) {
    char path[] = "/tmp/rt_float_test_XXXXXX";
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
    char buf[8192];
    size_t n = 0;
    while ((n = fread(buf, 1, sizeof buf, p)) > 0) out.append(buf, n);
    int st = pclose(p);
    unlink(path);
    if (st != 0) {
        err = "native program exited abnormally (status " + std::to_string(st) + ")";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Case generation.
// ---------------------------------------------------------------------------
std::vector<uint64_t> buildCases(uint64_t seed, size_t randomCount, bool builtin) {
    std::vector<uint64_t> cases;
    auto addBits = [&](uint64_t b) { cases.push_back(b); };
    auto addDouble = [&](double d) { cases.push_back(bitsOf(d)); };
    auto addDecimal = [&](const char* s) {
        double d = std::strtod(s, nullptr);
        uint64_t b = bitsOf(d);
        cases.push_back(b);
        // Also exercise the neighbouring bit patterns (rounding boundaries).
        cases.push_back(b - 2);
        cases.push_back(b - 1);
        cases.push_back(b + 1);
        cases.push_back(b + 2);
    };
    if (!builtin) return cases;

    uint64_t st = seed;

    // --- special values -----------------------------------------------------
    const uint64_t specialBits[] = {
        0x0000000000000000ULL,  // +0
        0x8000000000000000ULL,  // -0
        0x7FF0000000000000ULL,  // +inf
        0xFFF0000000000000ULL,  // -inf
        0x7FF8000000000000ULL,  // quiet NaN
        0xFFF8000000000000ULL,  // -quiet NaN
        0x7FF0000000000001ULL,  // signalling NaN
        0xFFF0000000000001ULL,  // -signalling NaN
        0x7FF123456789ABCDULL,  // NaN payload
        0xFFF123456789ABCDULL,  // -NaN payload
        0x0000000000000001ULL,  // smallest subnormal
        0x8000000000000001ULL,
        0x0000000000000002ULL,
        0x000FFFFFFFFFFFFFULL,  // largest subnormal
        0x800FFFFFFFFFFFFFULL,
        0x0010000000000000ULL,  // smallest normal
        0x8010000000000000ULL,
        0x7FEFFFFFFFFFFFFFULL,  // largest finite
        0xFFEFFFFFFFFFFFFFULL,
        0x3FF0000000000000ULL,  // 1
        0x4000000000000000ULL,  // 2
        0x4004000000000000ULL,  // 2.5
        0x400921FB54442D18ULL,  // pi
        0xC00921FB54442D18ULL,  // -pi
        0x3FF6A09E667F3BCDULL,  // sqrt(2)
        0x401921FB54442D18ULL,  // 2*pi
        0x402921FB54442D18ULL,  // 4*pi
        0x3FD5555555555555ULL,  // 1/3
        0x3FE5555555555555ULL,  // 2/3
        0x3F1A36E2EB1C432DULL,  // 1e-4
        0x3EE4F8B588E368F1ULL,  // 1e-5
        0x412E848000000000ULL,  // 1e6
        0x430C6BF526340000ULL,  // 1e15
        0x4341C37937E08000ULL,  // 1e16
        0x42D6BCC41E900000ULL,  // 1e14
        0x3FF3C0CA428C59FBULL,  // 1.23456789012345 (approx)
        0x4330000000000000ULL,  // 2^52
        0x4340000000000000ULL,  // 2^53
        0x4340000000000001ULL,  // 2^53 + 2
        0x43E0000000000000ULL,  // 2^63
        0x43F0000000000000ULL,  // 2^64
        0x7FE0000000000000ULL,  // ~8.988e307
    };
    for (uint64_t b : specialBits) addBits(b);

    // --- benchmark values required by the task -------------------------------
    addDouble(3.14159265358979323846);
    addDouble(-3.14159265358979323846);
    addDouble(1.41421356237309504880);   // sqrt(2)
    addDouble(6.28318530717958647692);   // 2*pi
    addDouble(12.5663706143591729538);   // 4*pi
    addDouble(1.57079632679489661923);   // pi/2
    addDouble(0.785398163397448309616);  // pi/4
    addDouble(std::sqrt(2.0));
    addDouble(std::sqrt(3.0));
    addDouble(std::sqrt(5.0));
    addDouble(std::sqrt(10.0));
    addDouble(std::exp(1.0));
    addDouble(std::log(2.0));
    addDouble(std::log(10.0));
    addDouble(std::log10(2.0));
    addDouble(std::sin(1.0));
    addDouble(std::cos(1.0));
    addDouble(std::tan(1.0));
    addDouble(std::atan2(1.0, 3.0));
    addDouble(1.0 / 3.0);
    addDouble(2.0 / 3.0);
    addDouble(1.0 / 6.0);
    addDouble(1.0 / 7.0);
    addDouble(1.0 / 9.0);
    addDouble(1.0 / 11.0);
    addDouble(0.1);
    addDouble(0.2);
    addDouble(0.3);
    addDouble(0.1 + 0.2);
    addDouble(0.5);
    addDouble(2.5);
    addDouble(-2.5);
    addDouble(0.25);
    addDouble(0.125);
    addDouble(1.0);
    addDouble(2.0);
    addDouble(10.0);
    addDouble(100.0);
    addDouble(1000.0);
    addDouble(10000.0);
    addDouble(100000.0);
    addDouble(1000000.0);
    addDouble(123456789.0);
    addDouble(123456789012345.0);
    addDouble(123456789012345.5);
    addDouble(1.23456789012345);
    addDouble(-1.23456789012345);
    addDouble(1e-1);
    addDouble(1e-2);
    addDouble(1e-3);
    addDouble(1e-4);
    addDouble(1e-5);
    addDouble(1e-6);
    addDouble(1e-7);
    addDouble(1e6);
    addDouble(1e7);
    addDouble(1e13);
    addDouble(1e14);
    addDouble(1e15);
    addDouble(1e16);
    addDouble(1e17);
    addDouble(1e100);
    addDouble(1e-100);
    addDouble(1e300);
    addDouble(1e-300);
    addDouble(5e-324);
    addDouble(1.7976931348623157e+308);
    addDouble(2.2250738585072014e-308);
    addDouble(-1.7976931348623157e+308);
    addDouble(std::numeric_limits<double>::denorm_min());
    addDouble(std::numeric_limits<double>::min());
    addDouble(std::numeric_limits<double>::max());
    addDouble(std::numeric_limits<double>::epsilon());
    addDouble(-std::numeric_limits<double>::epsilon());

    // --- integer values ------------------------------------------------------
    for (int i = -30; i <= 30; ++i) addDouble(static_cast<double>(i));
    const double ints[] = {31, 32, 63, 64, 99, 100, 101, 127, 128, 255, 256, 999, 1000,
                           1001, 9999, 10000, 99999, 100000, 999999, 1000000, 1000001,
                           12345678, 123456789, 1234567890, 1e9, 1e10, 1e11, 1e12,
                           9007199254740991.0, 9007199254740992.0, 9007199254740994.0,
                           4294967296.0, 2147483648.0, 2147483647.0, -2147483648.0,
                           9223372036854775808.0, 1.8446744073709552e19};
    for (double d : ints) {
        addDouble(d);
        addDouble(-d);
    }

    // --- exact rounding-tie cases -------------------------------------------
    // (a) 16-digit integers ending in 5, exactly representable (< 2^53):
    //     D = 16, digits[15] = 5 and nothing after -> half-to-even tie.
    for (int t = 4; t < 12; ++t) {
        uint64_t n = 100000000000000ULL + (splitmix64(st) % 800000000000000ULL);
        uint64_t m = n * 10 + 5;
        if (m < (1ULL << 53)) {
            cases.push_back(bitsOf(static_cast<double>(m)));
            cases.push_back(bitsOf(-static_cast<double>(m)));
        }
    }
    // (b) m * 2^-p where M = m * 5^p is a 16-digit number ending in 5: an exact
    //     tie with decimal exponent k = 15 - p (covers both parities/carries).
    {
        unsigned __int128 pow5 = 1;
        for (int p = 1; p <= 22; ++p) {
            pow5 *= 5;
            uint64_t lo = static_cast<uint64_t>((1000000000000000ULL + pow5 - 1) / pow5);
            uint64_t hi = static_cast<uint64_t>(9999999999999999ULL / pow5);
            if (lo > hi) continue;
            for (int t = 0; t < 6; ++t) {
                uint64_t m = lo + (splitmix64(st) % (hi - lo + 1));
                unsigned __int128 M = static_cast<unsigned __int128>(m) * pow5;
                if (M < 1000000000000000ULL || M > 9999999999999999ULL) continue;
                if (static_cast<uint64_t>(M) % 10 != 5) continue;
                if (m >= (1ULL << 53)) continue;
                double d = std::ldexp(static_cast<double>(m), -p);
                addDouble(d);
                addDouble(-d);
            }
        }
    }
    // Explicit carry-over cases: 999999999999999.5 rounds to 1e+15.
    addDouble(999999999999999.5);
    addDouble(-999999999999999.5);
    addDouble(99999999999999.95);
    addDouble(0.00009999999999999999);

    // --- decimal strings with many digits + neighbour bit patterns ----------
    const char* decimalStrings[] = {
        "0.1", "0.2", "0.3", "0.4", "0.5", "0.6", "0.7", "0.8", "0.9",
        "1.23456789012345", "1.234567890123456", "1.2345678901234567",
        "9.999999999999999e-5", "9.999999999999999e-4",
        "9.999999999999999e14", "9.999999999999999e15",
        "0.00009999999999999999", "0.0009999999999999999",
        "1.0000000000000005", "1.0000000000000004",
        "123456789012345.5", "123456789012345.4", "123456789012345.6",
        "999999999999999.5", "999999999999999.4", "999999999999999.6",
        "9999999999999999", "1000000000000000.5", "1000000000000000",
        "3.141592653589793", "2.718281828459045", "1.4142135623730951",
        "6.02214076e23", "1.602176634e-19", "6.62607015e-34",
        "12345678901234567890", "0.000000000000000123456789012345",
        "123456789012345678901234567890e-15",
        "4.9406564584124654e-324", "2.2250738585072014e-308",
        "1.7976931348623157e308", "-0.0", "1e-320", "1e-310", "1e-308",
        "1e308", "1e309", "-1e309", "nan", "inf", "-inf",
    };
    for (const char* s : decimalStrings) addDecimal(s);

    // --- exhaustive exponent sweep (one mantissa per exponent field) --------
    for (uint64_t ef = 1; ef <= 2046; ++ef) {
        uint64_t frac = splitmix64(st) & ((1ULL << 52) - 1);
        if (ef % 97 == 0) frac = 0;
        if (ef % 89 == 0) frac = (1ULL << 52) - 1;
        uint64_t sign = (ef & 1) ? (1ULL << 63) : 0;
        addBits(sign | (ef << 52) | frac);
    }

    // --- subnormal sweep -----------------------------------------------------
    for (int i = 0; i < 160; ++i) {
        uint64_t frac;
        switch (i) {
            case 0: frac = 1; break;
            case 1: frac = 2; break;
            case 2: frac = 3; break;
            case 3: frac = 5; break;
            case 4: frac = (1ULL << 52) - 1; break;
            case 5: frac = (1ULL << 52) - 2; break;
            case 6: frac = (1ULL << 51); break;
            case 7: frac = (1ULL << 51) - 1; break;
            default: frac = splitmix64(st) & ((1ULL << 52) - 1); break;
        }
        if (frac == 0) frac = 1;
        addBits(((i & 1) ? (1ULL << 63) : 0) | frac);
    }

    // --- hard rounding cases: 16/17 significant decimal digits near boundaries
    const size_t hardCount = randomCount / 8 + 32;
    for (size_t i = 0; i < hardCount; ++i) {
        uint64_t digits = splitmix64(st);
        int exp10 = static_cast<int>(splitmix64(st) % 620) - 320;  // [-320, 299]
        char buf[64];
        std::snprintf(buf, sizeof buf, "%llu.%015llue%d",
                      static_cast<unsigned long long>((digits % 9) + 1),
                      static_cast<unsigned long long>(digits % 1000000000000000ULL),
                      exp10);
        double d = std::strtod(buf, nullptr);
        uint64_t b = bitsOf(d);
        cases.push_back(b - 1);
        cases.push_back(b);
        cases.push_back(b + 1);
    }

    // --- random finite bit patterns -----------------------------------------
    size_t added = 0;
    while (added < randomCount) {
        uint64_t b = splitmix64(st);
        if (((b >> 52) & 0x7FF) == 0x7FF) continue;  // skip inf/nan
        cases.push_back(b);
        ++added;
    }

    return cases;
}

std::vector<uint64_t> loadCasesFile(const std::string& path, std::string& err) {
    std::vector<uint64_t> cases;
    std::ifstream in(path);
    if (!in) {
        err = "cannot open cases file: " + path;
        return cases;
    }
    std::string line;
    size_t lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        size_t begin = line.find_first_not_of(" \t\r\n");
        if (begin == std::string::npos) continue;
        if (line[begin] == '#') continue;
        std::string tok = line.substr(begin);
        size_t end = tok.find_first_of(" \t\r\n#");
        if (end != std::string::npos) tok = tok.substr(0, end);
        if (tok.rfind("0x", 0) == 0 || tok.rfind("0X", 0) == 0) tok = tok.substr(2);
        try {
            size_t used = 0;
            uint64_t b = std::stoull(tok, &used, 16);
            if (used != tok.size()) throw std::invalid_argument("trailing");
            cases.push_back(b);
        } catch (...) {
            err = "invalid hex bit pattern on line " + std::to_string(lineNo) + ": '" + tok + "'";
            return {};
        }
    }
    return cases;
}

std::vector<std::string> splitLines(const std::string& s, bool& trailingNewline) {
    std::vector<std::string> lines;
    trailingNewline = !s.empty() && s.back() == '\n';
    size_t start = 0;
    while (start < s.size()) {
        size_t nl = s.find('\n', start);
        if (nl == std::string::npos) {
            lines.push_back(s.substr(start));
            break;
        }
        lines.push_back(s.substr(start, nl - start));
        start = nl + 1;
    }
    return lines;
}

void printUsage(const char* argv0) {
    std::fprintf(stderr,
                 "Usage: %s [options]\n"
                 "  --count N      number of random finite doubles in the built-in suite (default 2048)\n"
                 "  --seed S       PRNG seed for case generation (default 20240601)\n"
                 "  --cases FILE   use only the hex bit patterns in FILE instead of the built-in suite\n"
                 "  --emit         print native formatted outputs only (one per line; no comparison)\n"
                 "  --verbose      print every case and its output\n"
                 "  --help         show this message\n",
                 argv0);
}

}  // namespace

int main(int argc, char** argv) {
    uint64_t seed = 20240601ULL;
    size_t randomCount = 2048;
    std::string casesFile;
    bool casesFromFile = false;
    bool emitOnly = false;
    bool verbose = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto needValue = [&](const char* what) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "error: %s requires a value\n", what);
                std::exit(2);
            }
            return argv[++i];
        };
        if (arg == "--count") {
            randomCount = static_cast<size_t>(std::strtoull(needValue("--count"), nullptr, 10));
        } else if (arg == "--seed") {
            seed = std::strtoull(needValue("--seed"), nullptr, 10);
        } else if (arg == "--cases") {
            casesFile = needValue("--cases");
            casesFromFile = true;
        } else if (arg == "--emit") {
            emitOnly = true;
        } else if (arg == "--verbose") {
            verbose = true;
        } else if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            return 0;
        } else {
            std::fprintf(stderr, "error: unknown argument '%s'\n", arg.c_str());
            printUsage(argv[0]);
            return 2;
        }
    }

    // ABI preservation check (skipped in --emit mode, which must only print
    // formatted values).
    if (!emitOnly) {
        std::string abiOut, abiErr;
        bool ok = false;
        try {
            ok = runImage(buildAbiImage(), abiOut, abiErr);
        } catch (const std::exception& e) {
            abiErr = e.what();
        }
        const std::string abiExpected = "3.14159265358979ABI_OK\n";
        if (!ok || abiOut != abiExpected) {
            if (!abiErr.empty()) std::fprintf(stderr, "ABI check error: %s\n", abiErr.c_str());
            std::fprintf(stderr, "ABI check FAILED: got [%s] expected [%s]\n", abiOut.c_str(),
                         abiExpected.c_str());
            return 1;
        }
        std::printf("ABI check: ok (x19-x28, x29, x30 and SP preserved; pi = 3.14159265358979)\n");
    }

    std::vector<uint64_t> cases;
    if (casesFromFile) {
        std::string err;
        cases = loadCasesFile(casesFile, err);
        if (!err.empty()) {
            std::fprintf(stderr, "error: %s\n", err.c_str());
            return 2;
        }
    } else {
        cases = buildCases(seed, randomCount, true);
    }

    a64::Asm::Image img;
    try {
        img = buildTestImage(cases);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: failed to assemble test ELF: %s\n", e.what());
        return 2;
    }

    std::string out, runErr;
    if (!runImage(img, out, runErr)) {
        std::fprintf(stderr, "error: %s\n", runErr.c_str());
        return 2;
    }

    bool trailingNl = false;
    std::vector<std::string> lines = splitLines(out, trailingNl);

    if (emitOnly) {
        if (lines.size() != cases.size() || !trailingNl) {
            std::fprintf(stderr,
                         "error: native output has %zu line(s) (trailing newline=%d), expected %zu\n",
                         lines.size(), trailingNl ? 1 : 0, cases.size());
            return 2;
        }
        for (const std::string& line : lines) {
            std::fwrite(line.data(), 1, line.size(), stdout);
            std::fputc('\n', stdout);
        }
        return 0;
    }

    if (lines.size() != cases.size() || (cases.size() > 0 && !trailingNl)) {
        std::fprintf(stderr,
                     "error: native output has %zu line(s) (trailing newline=%d), expected %zu\n",
                     lines.size(), trailingNl ? 1 : 0, cases.size());
        return 2;
    }

    size_t mismatches = 0;
    size_t shown = 0;
    for (size_t i = 0; i < cases.size(); ++i) {
        std::string expected = expectedFormat(cases[i]);
        if (lines[i] != expected) {
            ++mismatches;
            if (shown < 20) {
                ++shown;
                std::fprintf(stderr, "MISMATCH case %zu bits=0x%016llx expected=[%s] native=[%s]\n",
                             i, static_cast<unsigned long long>(cases[i]), expected.c_str(),
                             lines[i].c_str());
            }
        } else if (verbose) {
            std::printf("case %zu bits=0x%016llx -> [%s]\n", i,
                        static_cast<unsigned long long>(cases[i]), lines[i].c_str());
        }
    }
    size_t matched = cases.size() - mismatches;
    double pct = cases.empty() ? 100.0 : 100.0 * static_cast<double>(matched) / static_cast<double>(cases.size());
    std::printf("cases=%zu matched=%zu mismatched=%zu match_rate=%.4f%%\n", cases.size(), matched,
                mismatches, pct);
    return mismatches == 0 ? 0 : 1;
}
