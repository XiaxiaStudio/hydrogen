// Self-test for h_rt_arr_sort_int (native AArch64 runtime) and the word-copy
// based array helpers in src/native_runtime.cpp.
//
// Build and run from the project root:
//   g++ -std=gnu++20 -O1 -Isrc tests/tools/rt_sort_test.cpp
//       src/native_runtime.cpp src/arm64.cpp -o /tmp/rt_sort_test
//   /tmp/rt_sort_test
//
// The test assembles a native ELF containing emitNativeRuntime() plus a
// generated driver, runs it on the host (AArch64 Linux) and compares its
// stdout byte-for-byte against expected values computed from std::sort /
// the same pseudo-random generators.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "arm64.hpp"
#include "native_runtime.hpp"

namespace {

using namespace a64;

// ---------------------------------------------------------------------------
// Generated test helper routines
// ---------------------------------------------------------------------------

void emitHelpers(Asm& a) {
    // t_emit_u64(x0=value): write 8 raw little-endian bytes to stdout.
    a.bind("t_emit_u64");
    a.stpPre(X29, X30, SP, -16);
    a.subi(SP, SP, 16);
    a.str(X0, SP, 0);
    a.movz(X0, 1);
    a.addi(X1, SP, 0);
    a.movz(X2, 8);
    a.bl("h_rt_write");
    a.addi(SP, SP, 16);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();

    // t_emit_arr(x0=Array<Int>): u64 len followed by each element as u64.
    a.bind("t_emit_arr");
    a.stpPre(X29, X30, SP, -16);
    a.subi(SP, SP, 32);
    a.str(X19, SP, 0);
    a.str(X20, SP, 8);
    a.str(X21, SP, 16);
    a.mov(X19, X0);
    a.ldr(X20, X19, 0);
    a.mov(X0, X20);
    a.bl("t_emit_u64");
    a.movz(X21, 0);
    std::string loop = a.newLabel("tea_loop");
    std::string done = a.newLabel("tea_done");
    a.bind(loop);
    a.cmp(X21, X20);
    a.bcond(GE, done);
    a.addi(X9, X19, 16);
    a.ldrReg(X0, X9, X21);
    a.bl("t_emit_u64");
    a.addi(X21, X21, 1);
    a.b(loop);
    a.bind(done);
    a.ldr(X19, SP, 0);
    a.ldr(X20, SP, 8);
    a.ldr(X21, SP, 16);
    a.addi(SP, SP, 32);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();

    // t_make_arr(x0=raw u64 data, x1=count) -> x0=Array<Int>
    a.bind("t_make_arr");
    a.stpPre(X29, X30, SP, -16);
    a.subi(SP, SP, 32);
    a.str(X19, SP, 0);
    a.str(X20, SP, 8);
    a.str(X21, SP, 16);
    a.str(X22, SP, 24);
    a.mov(X19, X0);
    a.mov(X20, X1);
    a.mov(X0, X20);
    a.bl("h_rt_arr_new");
    a.mov(X21, X0);
    a.str(X20, X21, 0);
    a.movz(X22, 0);
    std::string l = a.newLabel("tma_loop");
    std::string d = a.newLabel("tma_done");
    a.bind(l);
    a.cmp(X22, X20);
    a.bcond(GE, d);
    a.ldrReg(X9, X19, X22);
    a.addi(X10, X21, 16);
    a.strReg(X9, X10, X22);
    a.addi(X22, X22, 1);
    a.b(l);
    a.bind(d);
    a.mov(X0, X21);
    a.ldr(X19, SP, 0);
    a.ldr(X20, SP, 8);
    a.ldr(X21, SP, 16);
    a.ldr(X22, SP, 24);
    a.addi(SP, SP, 32);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();

    // t_hash_arr(x0=Array<Int>) -> x0 = 64-bit hash (must match host arrHash)
    a.bind("t_hash_arr");
    a.ldr(X2, X0, 0);
    a.addi(X3, X0, 16);
    a.movImm(X4, 0xcbf29ce484222325ULL);
    a.movImm(X5, 0x00000100000001b3ULL);
    a.movImm(X6, 0x9e3779b97f4a7c15ULL);
    a.movz(X7, 0);
    std::string hl = a.newLabel("tha_loop");
    std::string hd = a.newLabel("tha_done");
    a.bind(hl);
    a.cmp(X7, X2);
    a.bcond(GE, hd);
    a.ldrReg(X8, X3, X7);
    a.eor(X4, X4, X8);
    a.mul(X4, X4, X5);
    a.eor(X6, X6, X8);
    a.mul(X6, X6, X5);
    a.addi(X7, X7, 1);
    a.b(hl);
    a.bind(hd);
    a.eor(X0, X4, X6);
    a.ret();

    // t_fill_lcg(x0=Array<Int> with cap>=n, x1=n, x2=seed): x=(x*48271)%2147483647
    a.bind("t_fill_lcg");
    a.stpPre(X29, X30, SP, -16);
    a.subi(SP, SP, 48);
    a.str(X19, SP, 0);
    a.str(X20, SP, 8);
    a.str(X21, SP, 16);
    a.str(X22, SP, 24);
    a.str(X23, SP, 32);
    a.str(X24, SP, 40);
    a.mov(X19, X0);
    a.mov(X20, X1);
    a.mov(X21, X2);
    a.str(X20, X19, 0);
    a.addi(X22, X19, 16);
    a.movz(X23, 0);
    a.movImm(X24, 48271ULL);
    std::string fl = a.newLabel("tlcg_loop");
    std::string fd = a.newLabel("tlcg_done");
    a.bind(fl);
    a.cmp(X23, X20);
    a.bcond(GE, fd);
    a.mul(X21, X21, X24);
    a.movImm(X9, 2147483647ULL);
    a.udiv(X10, X21, X9);
    a.msub(X21, X10, X9, X21);
    a.strReg(X21, X22, X23);
    a.addi(X23, X23, 1);
    a.b(fl);
    a.bind(fd);
    a.ldr(X19, SP, 0);
    a.ldr(X20, SP, 8);
    a.ldr(X21, SP, 16);
    a.ldr(X22, SP, 24);
    a.ldr(X23, SP, 32);
    a.ldr(X24, SP, 40);
    a.addi(SP, SP, 48);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();

    // t_fill_smallrange(x0=arr, x1=n, x2=seed): (x*48271 % 16) - 8
    a.bind("t_fill_smallrange");
    a.stpPre(X29, X30, SP, -16);
    a.subi(SP, SP, 48);
    a.str(X19, SP, 0);
    a.str(X20, SP, 8);
    a.str(X21, SP, 16);
    a.str(X22, SP, 24);
    a.str(X23, SP, 32);
    a.str(X24, SP, 40);
    a.mov(X19, X0);
    a.mov(X20, X1);
    a.mov(X21, X2);
    a.str(X20, X19, 0);
    a.addi(X22, X19, 16);
    a.movz(X23, 0);
    a.movImm(X24, 48271ULL);
    a.movz(X11, 15);
    std::string fls = a.newLabel("tsr_loop");
    std::string fds = a.newLabel("tsr_done");
    a.bind(fls);
    a.cmp(X23, X20);
    a.bcond(GE, fds);
    a.mul(X21, X21, X24);
    a.movImm(X9, 2147483647ULL);
    a.udiv(X10, X21, X9);
    a.msub(X21, X10, X9, X21);
    a.and_(X12, X21, X11);
    a.subi(X12, X12, 8);
    a.strReg(X12, X22, X23);
    a.addi(X23, X23, 1);
    a.b(fls);
    a.bind(fds);
    a.ldr(X19, SP, 0);
    a.ldr(X20, SP, 8);
    a.ldr(X21, SP, 16);
    a.ldr(X22, SP, 24);
    a.ldr(X23, SP, 32);
    a.ldr(X24, SP, 40);
    a.addi(SP, SP, 48);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();

    // t_fill_cycle(x0=arr, x1=n, x2=table of 8 int64 values): value = table[i & 7]
    a.bind("t_fill_cycle");
    a.stpPre(X29, X30, SP, -16);
    a.subi(SP, SP, 32);
    a.str(X19, SP, 0);
    a.str(X20, SP, 8);
    a.str(X21, SP, 16);
    a.str(X22, SP, 24);
    a.mov(X19, X0);
    a.mov(X20, X1);
    a.mov(X21, X2);
    a.str(X20, X19, 0);
    a.addi(X22, X19, 16);
    a.movz(X23, 0);
    a.movz(X24, 7);
    std::string flc = a.newLabel("tcy_loop");
    std::string fdc = a.newLabel("tcy_done");
    a.bind(flc);
    a.cmp(X23, X20);
    a.bcond(GE, fdc);
    a.and_(X9, X23, X24);
    a.ldrReg(X10, X21, X9);
    a.strReg(X10, X22, X23);
    a.addi(X23, X23, 1);
    a.b(flc);
    a.bind(fdc);
    a.ldr(X19, SP, 0);
    a.ldr(X20, SP, 8);
    a.ldr(X21, SP, 16);
    a.ldr(X22, SP, 24);
    a.addi(SP, SP, 32);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();

    // t_check_abi(x0=arr) -> x0=1 if x19-x28 are preserved across
    // h_rt_arr_sort_int (else 0).  Also performs the sort.
    a.bind("t_check_abi");
    a.stpPre(X29, X30, SP, -16);
    a.subi(SP, SP, 96);
    for (int i = 0; i < 10; ++i) a.str(X19 + i, SP, static_cast<uint32_t>(i * 8));
    static const uint64_t sent[10] = {
        0x1111111111111111ULL, 0x2222222222222222ULL, 0x3333333333333333ULL,
        0x4444444444444444ULL, 0x5555555555555555ULL, 0x6666666666666666ULL,
        0x7777777777777777ULL, 0x8888888888888888ULL, 0x9999999999999999ULL,
        0xaaaaaaaaaaaaaaaaULL};
    for (int i = 0; i < 10; ++i) a.movImm(X19 + i, sent[i]);
    a.bl("h_rt_arr_sort_int");
    a.movz(X0, 1);
    for (int i = 0; i < 10; ++i) {
        a.movImm(X9, sent[i]);
        a.cmp(X19 + i, X9);
        std::string ok = a.newLabel("tabi_ok");
        a.bcond(EQ, ok);
        a.movz(X0, 0);
        a.bind(ok);
    }
    a.str(X0, SP, 80);
    for (int i = 0; i < 10; ++i) a.ldr(X19 + i, SP, static_cast<uint32_t>(i * 8));
    a.ldr(X0, SP, 80);
    a.addi(SP, SP, 96);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();
}

// ---------------------------------------------------------------------------
// Host-side helpers
// ---------------------------------------------------------------------------

uint64_t arrHash(const std::vector<int64_t>& v) {
    uint64_t h1 = 0xcbf29ce484222325ULL;
    uint64_t h2 = 0x9e3779b97f4a7c15ULL;
    const uint64_t prime = 0x00000100000001b3ULL;
    for (int64_t x : v) {
        uint64_t u = static_cast<uint64_t>(x);
        h1 = (h1 ^ u) * prime;
        h2 = (h2 ^ u) * prime;
    }
    return h1 ^ h2;
}

void appendU64(std::string& out, uint64_t v) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}

std::string rawBytes(const std::vector<int64_t>& v) {
    std::string s;
    s.reserve(v.size() * 8);
    for (int64_t x : v) appendU64(s, static_cast<uint64_t>(x));
    return s;
}

std::vector<int64_t> lcgVec(size_t n, uint64_t seed) {
    std::vector<int64_t> v;
    v.reserve(n);
    uint64_t x = seed;
    for (size_t i = 0; i < n; ++i) {
        x = (x * 48271ULL) % 2147483647ULL;
        v.push_back(static_cast<int64_t>(x));
    }
    return v;
}

std::vector<int64_t> smallRangeVec(size_t n, uint64_t seed) {
    std::vector<int64_t> v;
    v.reserve(n);
    uint64_t x = seed;
    for (size_t i = 0; i < n; ++i) {
        x = (x * 48271ULL) % 2147483647ULL;
        v.push_back(static_cast<int64_t>(x % 16ULL) - 8);
    }
    return v;
}

std::vector<int64_t> extremeTable() {
    return {std::numeric_limits<int64_t>::min(), std::numeric_limits<int64_t>::max(),
            -1, 0, 1, std::numeric_limits<int64_t>::min() + 1,
            std::numeric_limits<int64_t>::max() - 1, 42};
}

std::vector<int64_t> cycleVec(size_t n, const std::vector<int64_t>& tab) {
    std::vector<int64_t> v;
    v.reserve(n);
    for (size_t i = 0; i < n; ++i) v.push_back(tab[i & 7]);
    return v;
}

struct RunResult {
    bool ok = false;
    int exitCode = -1;
    std::string out;
    std::string err;
};

RunResult runElf(const std::string& path) {
    RunResult r;
    int outPipe[2], errPipe[2];
    if (pipe(outPipe) != 0 || pipe(errPipe) != 0) return r;
    pid_t pid = fork();
    if (pid < 0) return r;
    if (pid == 0) {
        dup2(outPipe[1], STDOUT_FILENO);
        dup2(errPipe[1], STDERR_FILENO);
        close(outPipe[0]); close(outPipe[1]);
        close(errPipe[0]); close(errPipe[1]);
        char* argv[] = {const_cast<char*>(path.c_str()), nullptr};
        execv(path.c_str(), argv);
        _exit(127);
    }
    close(outPipe[1]); close(errPipe[1]);
    char buf[8192];
    for (;;) {
        ssize_t n = read(outPipe[0], buf, sizeof buf);
        if (n > 0) r.out.append(buf, static_cast<size_t>(n));
        else if (n == 0) break;
        else if (errno != EINTR) break;
    }
    for (;;) {
        ssize_t n = read(errPipe[0], buf, sizeof buf);
        if (n > 0) r.err.append(buf, static_cast<size_t>(n));
        else if (n == 0) break;
        else if (errno != EINTR) break;
    }
    close(outPipe[0]); close(errPipe[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    r.ok = true;
    r.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return r;
}

}  // namespace

int main() {
    Asm a;
    emitNativeRuntime(a);
    emitNativeStart(a);
    emitHelpers(a);

    std::string expected;

    // Data labels/tables must be emitted before we reference them; Asm allows
    // forward references, so emit the driver while collecting expected output.
    struct Emitted {
        size_t start;
        std::string name;
    };
    std::vector<Emitted> emitted;

    a.bind("h_main");
    a.stpPre(X29, X30, SP, -16);
    // h_main uses X26 to hold the current array across helper calls; helpers
    // preserve x19-x28.

    // ---- embedded exact cases ----
    auto exactCase = [&](const std::string& name, const std::vector<int64_t>& v) {
        std::string lbl = a.addBytes(rawBytes(v));
        std::vector<int64_t> sorted = v;
        std::sort(sorted.begin(), sorted.end());
        size_t start = expected.size();
        // driver
        a.movAbs(X0, lbl);
        a.movImm(X1, v.size());
        a.bl("t_make_arr");
        a.mov(X26, X0);
        a.mov(X0, X26);
        a.bl("h_rt_arr_sort_int");
        a.mov(X0, X26);
        a.bl("t_emit_arr");
        // expected
        appendU64(expected, static_cast<uint64_t>(sorted.size()));
        for (int64_t x : sorted) appendU64(expected, static_cast<uint64_t>(x));
        emitted.push_back({start, name});
    };

    exactCase("empty", {});
    exactCase("single", {42});
    exactCase("two-desc", {2, 1});
    exactCase("two-asc", {1, 2});
    exactCase("five", {5, 1, 4, 2, 3});
    exactCase("dups-small", {3, 1, 3, 2, 1, 2, 2});
    exactCase("all-equal-200", std::vector<int64_t>(200, 7));
    {
        std::vector<int64_t> r(200);
        for (int i = 0; i < 200; ++i) r[i] = 200 - i;
        exactCase("reverse-200", r);
        std::vector<int64_t> s(200);
        for (int i = 0; i < 200; ++i) s[i] = i + 1;
        exactCase("sorted-200", s);
    }
    exactCase("extremes-small", {std::numeric_limits<int64_t>::min(),
                                 std::numeric_limits<int64_t>::max(), 0, -1, 1,
                                 std::numeric_limits<int64_t>::min() + 1,
                                 std::numeric_limits<int64_t>::max() - 1,
                                 std::numeric_limits<int64_t>::min(),
                                 std::numeric_limits<int64_t>::max()});
    {
        auto tab = extremeTable();
        exactCase("extremes-cycle-2000", cycleVec(2000, tab));
        exactCase("all-int64min-2000", std::vector<int64_t>(2000, std::numeric_limits<int64_t>::min()));
        exactCase("all-int64max-2000", std::vector<int64_t>(2000, std::numeric_limits<int64_t>::max()));
        std::vector<int64_t> alt(2000);
        for (int i = 0; i < 2000; ++i)
            alt[i] = (i & 1) ? std::numeric_limits<int64_t>::max()
                             : std::numeric_limits<int64_t>::min();
        exactCase("alternating-minmax-2000", alt);
    }
    {
        std::mt19937_64 rng(20261219);
        for (int n : {127, 128, 129, 1000, 4096}) {
            std::vector<int64_t> v(n);
            for (int i = 0; i < n; ++i) v[i] = static_cast<int64_t>(rng());
            exactCase("random64-" + std::to_string(n), v);
        }
        std::vector<int64_t> neg(300);
        for (int i = 0; i < 300; ++i) neg[i] = -static_cast<int64_t>(rng() & 0x7FFFFFFF);
        exactCase("negatives-300", neg);
        std::vector<int64_t> bounds = {
            std::numeric_limits<int64_t>::min(),
            std::numeric_limits<int64_t>::min() + 1,
            -static_cast<int64_t>(1) << 32,
            -static_cast<int64_t>(1) << 31,
            -1,
            0,
            1,
            static_cast<int64_t>(1) << 31,
            static_cast<int64_t>(1) << 32,
            std::numeric_limits<int64_t>::max() - 1,
            std::numeric_limits<int64_t>::max(),
            0x00000000FFFFFFFFLL,
            static_cast<int64_t>(0xFFFFFFFF00000000ULL),
            -(static_cast<int64_t>(1) << 40)};
        for (int r = 0; r < 20; ++r) bounds.insert(bounds.end(), bounds.begin(), bounds.begin() + 14);
        exactCase("word-boundaries", bounds);
    }
    exactCase("lcg-500", lcgVec(500, 123456789ULL));
    exactCase("lcg-200", lcgVec(200, 777ULL));

    // ---- ABI preservation + sort via t_check_abi (insertion and radix) ----
    auto abiCase = [&](const std::string& name, const std::vector<int64_t>& v) {
        std::string lbl = a.addBytes(rawBytes(v));
        std::vector<int64_t> sorted = v;
        std::sort(sorted.begin(), sorted.end());
        size_t start = expected.size();
        a.movAbs(X0, lbl);
        a.movImm(X1, v.size());
        a.bl("t_make_arr");
        a.mov(X26, X0);
        a.mov(X0, X26);
        a.bl("t_check_abi");
        a.bl("t_emit_u64");  // 1 = ABI preserved
        a.mov(X0, X26);
        a.bl("t_emit_arr");
        appendU64(expected, 1);
        appendU64(expected, static_cast<uint64_t>(sorted.size()));
        for (int64_t x : sorted) appendU64(expected, static_cast<uint64_t>(x));
        emitted.push_back({start, name});
    };
    {
        std::mt19937_64 rng(99);
        std::vector<int64_t> v50(50), v500(500);
        for (auto& x : v50) x = static_cast<int64_t>(rng());
        for (auto& x : v500) x = static_cast<int64_t>(rng());
        abiCase("abi-insertion-50", v50);
        abiCase("abi-radix-500", v500);
    }

    // ---- generated large cases (hash only) ----
    auto genHashCase = [&](const std::string& name, uint64_t n, uint64_t seed,
                           const std::string& fillFunc, const char* tableLabel) {
        std::vector<int64_t> v;
        if (fillFunc == "t_fill_lcg") v = lcgVec(n, seed);
        else if (fillFunc == "t_fill_smallrange") v = smallRangeVec(n, seed);
        else if (fillFunc == "t_fill_cycle") v = cycleVec(n, extremeTable());
        std::sort(v.begin(), v.end());
        uint64_t h = arrHash(v);
        size_t start = expected.size();
        // driver: make array then fill then sort then hash
        a.movImm(X0, n);
        a.bl("h_rt_arr_new");
        a.mov(X26, X0);
        a.mov(X0, X26);
        a.movImm(X1, n);
        a.movImm(X2, seed);
        if (tableLabel) a.movAbs(X2, tableLabel);
        a.bl(fillFunc.c_str());
        a.mov(X0, X26);
        a.bl("h_rt_arr_sort_int");
        a.mov(X0, X26);
        a.bl("t_hash_arr");
        a.bl("t_emit_u64");
        appendU64(expected, h);
        emitted.push_back({start, name});
    };
    std::string tabLbl = a.addBytes(rawBytes(extremeTable()));
    // Note: h_rt_arr_new zeroes len; fill funcs set len = n.
    genHashCase("lcg-200000", 200000, 123456789ULL, "t_fill_lcg", nullptr);
    genHashCase("lcg-2000000", 2000000, 123456789ULL, "t_fill_lcg", nullptr);
    genHashCase("smallrange-dups-200000", 200000, 42ULL, "t_fill_smallrange", nullptr);
    genHashCase("extremes-cycle-200000", 200000, 0, "t_fill_cycle", tabLbl.c_str());

    a.movz(X0, 0);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();

    a64::Asm::Image img;
    try {
        img = a.buildElf("_start");
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "ELF build failed: %s\n", ex.what());
        return 2;
    }
    std::string elfPath = "/tmp/rt_sort_test_" + std::to_string(getpid()) + ".elf";
    {
        std::ofstream out(elfPath, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(img.bytes.data()),
                  static_cast<std::streamsize>(img.bytes.size()));
        if (!out) {
            std::fprintf(stderr, "cannot write %s\n", elfPath.c_str());
            return 2;
        }
    }
    chmod(elfPath.c_str(), 0755);
    RunResult rr = runElf(elfPath);
    unlink(elfPath.c_str());
    if (!rr.ok) {
        std::fprintf(stderr, "failed to run test ELF\n");
        return 2;
    }
    if (rr.exitCode != 0 || !rr.err.empty()) {
        std::fprintf(stderr, "test ELF failed: exit=%d stderr=%s\n", rr.exitCode, rr.err.c_str());
        return 1;
    }
    int failures = 0;
    size_t pos = 0;
    for (size_t i = 0; i < emitted.size(); ++i) {
        size_t end = (i + 1 < emitted.size()) ? emitted[i + 1].start : expected.size();
        size_t len = end - emitted[i].start;
        bool ok = pos + len <= rr.out.size() &&
                  std::memcmp(rr.out.data() + pos, expected.data() + emitted[i].start, len) == 0;
        if (!ok) {
            ++failures;
            std::fprintf(stderr, "MISMATCH [%s] (expected %zu bytes at output offset %zu)\n",
                         emitted[i].name.c_str(), len, pos);
            if (len == 8 && pos + 8 <= rr.out.size()) {
                uint64_t ev, av;
                std::memcpy(&ev, expected.data() + emitted[i].start, 8);
                std::memcpy(&av, rr.out.data() + pos, 8);
                std::fprintf(stderr, "  expected hash=%016llx actual=%016llx\n",
                             (unsigned long long)ev, (unsigned long long)av);
            }
        }
        pos += len;
    }
    if (pos != rr.out.size()) {
        std::fprintf(stderr, "output length mismatch: expected %zu bytes, got %zu\n", pos,
                     rr.out.size());
        ++failures;
    }
    if (failures == 0) {
        std::printf("PASS: rt_sort_test: %zu cases, %zu bytes compared\n", emitted.size(),
                    expected.size());
        return 0;
    }
    std::printf("FAIL: rt_sort_test: %d failure(s)\n", failures);
    return 1;
}
