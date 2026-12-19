// rt_barr_test.cpp -- standalone self-test for the native Array<Bool> runtime
// helpers (h_rt_barr_* in src/native_runtime.cpp).
//
// Build & run (from the repository root):
//   g++ -std=gnu++20 -O1 -Isrc tests/tools/rt_barr_test.cpp \
//       src/native_runtime.cpp src/arm64.cpp -o /tmp/rt_barr_test
//   /tmp/rt_barr_test
//
// Assembles a native AArch64 ELF containing emitNativeRuntime() plus a small
// driver for h_rt_barr_new/push/filled/from_slots/sort, runs it on the host,
// and compares its stdout with an expected trace built here. The trace prints
// the header (len/cap), every semantic bit [0,len), and the raw 64-bit payload
// words so the bit-packed layout, word-boundary handling and clean tail words
// are all verified. Also verifies the pinned panic messages / exit status 101
// for negative filled counts, negative or oversized capacities, growth-past-
// limit overflow, and h_rt_panic_oob.

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "arm64.hpp"
#include "native_runtime.hpp"

using namespace a64;

namespace {

// Must match the limit documented/implemented in native_runtime.cpp.
constexpr uint64_t kMaxBarrCap = 1ULL << 48;

struct RunResult {
    bool ok = false;
    int exitCode = -1;
    std::string out;
    std::string err;
};

RunResult runElf(const std::string& path) {
    RunResult r;
    int outPipe[2] = {-1, -1};
    int errPipe[2] = {-1, -1};
    if (pipe(outPipe) != 0 || pipe(errPipe) != 0) return r;
    pid_t pid = fork();
    if (pid < 0) return r;
    if (pid == 0) {
        dup2(outPipe[1], STDOUT_FILENO);
        dup2(errPipe[1], STDERR_FILENO);
        close(outPipe[0]);
        close(outPipe[1]);
        close(errPipe[0]);
        close(errPipe[1]);
        char* argv[] = {const_cast<char*>(path.c_str()), nullptr};
        execv(path.c_str(), argv);
        _exit(127);
    }
    close(outPipe[1]);
    close(errPipe[1]);
    char buf[4096];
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
    close(outPipe[0]);
    close(errPipe[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return r;
    }
    r.ok = true;
    r.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return r;
}

bool writeElf(const std::string& path, const a64::Asm::Image& img) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(img.bytes.data()),
              static_cast<std::streamsize>(img.bytes.size()));
    if (!out) return false;
    chmod(path.c_str(), 0755);
    return true;
}

// h_main driver helpers: X19 holds the current bit-packed Bool array pointer;
// X20 is scratch for the ordinary slot-array source used by from_slots.
// X22..X28 are initialised to sentinel values and printed at the end to check
// that the runtime helpers preserve callee-saved registers.
struct Driver {
    Asm& a;
    std::string expected;

    void lit(const std::string& s) {
        std::string lbl = a.addString(s);
        a.movAbs(X0, lbl);
        a.addi(X0, X0, 8);
        a.bl("h_rt_print_str");
        expected += s;
    }
    void printX(int reg) {
        if (reg != X0) a.mov(X0, reg);
        a.bl("h_rt_print_int");
    }
    // Dumps header len/cap, bits [0,len) (extracted independently from the
    // raw payload words) and every raw payload word for the current cap.
    void dump(const std::string& tag, const std::vector<int>& bits, uint64_t cap) {
        lit(tag);
        lit(" len=");
        a.ldr(X0, X19, 0);
        a.bl("h_rt_print_int");
        expected += std::to_string(bits.size());
        lit(" cap=");
        a.ldr(X0, X19, 8);
        a.bl("h_rt_print_int");
        expected += std::to_string(cap);
        lit(" bits=");
        for (size_t i = 0; i < bits.size(); ++i) {
            a.ldr(X0, X19, static_cast<uint32_t>(16 + (i / 64) * 8));
            a.movImm(X9, static_cast<uint64_t>(i % 64));
            a.lsrv(X0, X0, X9);
            a.movImm(X9, 1);
            a.and_(X0, X0, X9);
            a.bl("h_rt_print_int");
            expected += static_cast<char>('0' + bits[i]);
        }
        lit(" words=");
        size_t nwords = static_cast<size_t>((cap + 63) / 64);
        for (size_t w = 0; w < nwords; ++w) {
            if (w != 0) lit(",");
            a.ldr(X0, X19, static_cast<uint32_t>(16 + w * 8));
            a.bl("h_rt_print_int");
            uint64_t word = 0;
            for (size_t i = w * 64; i < bits.size() && i < (w + 1) * 64; ++i) {
                if (bits[i]) word |= 1ULL << (i % 64);
            }
            expected += std::to_string(static_cast<int64_t>(word));
        }
        lit("\n");
    }
    void newArr(uint64_t cap) {
        a.movImm(X0, cap);
        a.bl("h_rt_barr_new");
        a.mov(X19, X0);
    }
    void push(uint64_t v) {
        a.mov(X0, X19);
        a.movImm(X1, v);
        a.bl("h_rt_barr_push");
        a.mov(X19, X0);
    }
    void filled(uint64_t v, uint64_t n) {
        a.movImm(X0, v);
        a.movImm(X1, n);
        a.bl("h_rt_barr_filled");
        a.mov(X19, X0);
    }
    void sort() {
        a.mov(X0, X19);
        a.bl("h_rt_barr_sort");
    }
    // Builds an ordinary 8-byte-slot array with the given values, converts it
    // through h_rt_barr_from_slots, and dumps the resulting Bool array.
    void fromSlots(const std::string& tag, const std::vector<int>& slots) {
        a.movImm(X0, static_cast<uint64_t>(slots.size()));
        a.bl("h_rt_arr_new");
        a.mov(X20, X0);
        a.movImm(X1, static_cast<uint64_t>(slots.size()));
        a.str(X1, X20, 0);
        for (size_t i = 0; i < slots.size(); ++i) {
            a.movImm(X2, static_cast<uint64_t>(static_cast<int64_t>(slots[i])));
            a.str(X2, X20, static_cast<uint32_t>(16 + i * 8));
        }
        a.mov(X0, X20);
        a.bl("h_rt_barr_from_slots");
        a.mov(X19, X0);
        std::vector<int> exp;
        exp.reserve(slots.size());
        for (int v : slots) exp.push_back(v != 0 ? 1 : 0);
        dump(tag, exp, slots.size());
    }
};

enum class PanicCase {
    FilledNegative1,
    FilledNegative2,
    Oob,
    NewNegative,
    NewOverLimit,
    FilledOverLimit,
    PushGrowthOverflow,
};

std::string buildPanicElf(PanicCase which, const std::string& path, int& status) {
    Asm a;
    emitNativeRuntime(a);
    emitNativeStart(a);
    a.bind("h_main");
    a.stpPre(X29, X30, SP, -16);
    a.addi(X29, SP, 0);
    switch (which) {
        case PanicCase::FilledNegative1:
            a.movImm(X0, 1);
            a.movImm(X1, static_cast<uint64_t>(-1));
            a.bl("h_rt_barr_filled");
            break;
        case PanicCase::FilledNegative2:
            a.movImm(X0, 0);
            a.movImm(X1, static_cast<uint64_t>(-2));
            a.bl("h_rt_barr_filled");
            break;
        case PanicCase::Oob:
            a.bl("h_rt_panic_oob");
            break;
        case PanicCase::NewNegative:
            a.movImm(X0, static_cast<uint64_t>(-1));
            a.bl("h_rt_barr_new");
            break;
        case PanicCase::NewOverLimit:
            a.movImm(X0, kMaxBarrCap + 1);
            a.bl("h_rt_barr_new");
            break;
        case PanicCase::FilledOverLimit:
            a.movImm(X0, 1);
            a.movImm(X1, kMaxBarrCap + 1);
            a.bl("h_rt_barr_filled");
            break;
        case PanicCase::PushGrowthOverflow: {
            // Fabricate a header whose len == cap is above kMaxBarrCap/2 but
            // still <= kMaxBarrCap: growth must panic before any realloc or
            // payload access. Only the 16-byte header is allocated.
            a.movz(X0, 16);
            a.bl("h_rt_alloc");
            a.movImm(X9, (kMaxBarrCap / 2) + 1);
            a.str(X9, X0, 0);  // len
            a.str(X9, X0, 8);  // cap
            a.movImm(X1, 1);
            a.bl("h_rt_barr_push");
            break;
        }
    }
    a.movz(X0, 0);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();
    a64::Asm::Image img;
    try {
        img = a.buildElf("_start");
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "ELF build failed: %s\n", ex.what());
        status = 2;
        return path;
    }
    if (!writeElf(path, img)) {
        status = 2;
        return path;
    }
    status = 0;
    return path;
}

}  // namespace

int main() {
    Asm a;
    emitNativeRuntime(a);
    emitNativeStart(a);
    a.bind("h_main");
    a.stpPre(X29, X30, SP, -16);
    a.addi(X29, SP, 0);

    // Sentinels in X22..X28 must survive every runtime helper call.
    for (int r = X22; r <= X28; ++r) a.movImm(r, static_cast<uint64_t>(r));

    Driver d{a, ""};

    // 1. Growth from empty via h_rt_barr_push at every length 0..130.
    //    Exercises 0->4->8->...->256 capacity doubling and bit positions on
    //    both sides of every 64-bit word boundary.
    {
        d.newArr(0);
        std::vector<int> bits;
        uint64_t cap = 0;
        d.dump("grow0:", bits, cap);
        for (int n = 1; n <= 130; ++n) {
            int bit = ((n * 37 + 11) % 7) < 3 ? 1 : 0;
            if (static_cast<uint64_t>(n - 1) >= cap) cap = cap == 0 ? 4 : cap * 2;
            d.push(static_cast<uint64_t>(bit));
            bits.push_back(bit);
            d.dump("grow" + std::to_string(n) + ":", bits, cap);
        }
    }

    // 2. Explicit non-power-of-two capacities with len == cap (no growth),
    //    then one more push to trigger the growth path from each shape.
    {
        const uint64_t caps[] = {0, 1, 2, 63, 64, 65, 70, 127, 128, 129, 130};
        for (uint64_t cap : caps) {
            d.newArr(cap);
            std::vector<int> bits;
            for (uint64_t i = 0; i < cap; ++i) {
                int bit = ((i * 13 + 5) % 5) < 2 ? 1 : 0;
                d.push(static_cast<uint64_t>(bit));
                bits.push_back(bit);
            }
            d.dump("cap" + std::to_string(cap) + ":", bits, cap);
        }
        d.newArr(64);
        std::vector<int> bits;
        for (int i = 0; i < 65; ++i) {
            int bit = ((i * 13 + 5) % 5) < 2 ? 1 : 0;
            if (i == 64) {
                // push into a full cap=64 array -> cap doubles to 128
                d.push(static_cast<uint64_t>(bit));
                bits.push_back(bit);
                d.dump("cap64grow:", bits, 128);
            } else {
                d.push(static_cast<uint64_t>(bit));
                bits.push_back(bit);
            }
        }
        d.newArr(70);
        bits.clear();
        for (int i = 0; i < 71; ++i) {
            int bit = ((i * 17 + 3) % 9) < 4 ? 1 : 0;
            d.push(static_cast<uint64_t>(bit));
            bits.push_back(bit);
        }
        d.dump("cap70grow:", bits, 140);
    }

    // 3. h_rt_barr_filled across word/tail boundary sizes and values,
    //    including non-canonical true values (any non-zero => true).
    {
        const uint64_t vals[] = {0, 1, 2, static_cast<uint64_t>(-1)};
        const int ns[] = {0, 1, 2, 7, 8, 9, 31, 32, 33, 63, 64, 65, 66,
                          127, 128, 129, 130};
        for (uint64_t v : vals) {
            for (int n : ns) {
                d.filled(v, static_cast<uint64_t>(n));
                std::vector<int> bits(static_cast<size_t>(n), v != 0 ? 1 : 0);
                d.dump("filled(" + std::to_string(static_cast<int64_t>(v)) + "," +
                           std::to_string(n) + "):",
                       bits, static_cast<uint64_t>(n));
            }
        }
    }

    // 4. h_rt_barr_from_slots: ordinary 8-byte-slot array -> bit array.
    //    Non-zero slots of any width become true; tail bits start clean.
    {
        const int ns[] = {0, 1, 2, 5, 7, 8, 63, 64, 65, 66, 127, 128, 129, 130};
        for (int n : ns) {
            std::vector<int> slots(static_cast<size_t>(n));
            for (int i = 0; i < n; ++i) {
                if (n == 5) {
                    const int special[] = {0, 1, 2, -1, 256};
                    slots[static_cast<size_t>(i)] = special[i];
                } else {
                    switch (i % 5) {
                        case 0: slots[static_cast<size_t>(i)] = 0; break;
                        case 1: slots[static_cast<size_t>(i)] = 1; break;
                        case 2: slots[static_cast<size_t>(i)] = 2; break;
                        case 3: slots[static_cast<size_t>(i)] = -1; break;
                        default: slots[static_cast<size_t>(i)] = 0; break;
                    }
                }
            }
            d.fromSlots("slots" + std::to_string(n) + ":", slots);
        }
    }

    // 5. h_rt_barr_sort: false < true, in place, across word boundaries.
    {
        const int ns[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 63, 64, 65, 66,
                          127, 128, 129, 130};
        for (int n : ns) {
            d.newArr(static_cast<uint64_t>(n));
            std::vector<int> bits;
            int ones = 0;
            for (int i = 0; i < n; ++i) {
                int bit = ((i * 37 + 11) % 7) < 3 ? 1 : 0;
                d.push(static_cast<uint64_t>(bit));
                bits.push_back(bit);
                ones += bit;
            }
            bool showPre = (n <= 2 || n == 63 || n == 64 || n == 65 || n == 130);
            if (showPre) d.dump("sortpre" + std::to_string(n) + ":", bits, static_cast<uint64_t>(n));
            d.sort();
            std::vector<int> sorted(static_cast<size_t>(n), 0);
            for (int i = n - ones; i < n; ++i) sorted[static_cast<size_t>(i)] = 1;
            d.dump("sortpost" + std::to_string(n) + ":", sorted, static_cast<uint64_t>(n));
        }
        d.filled(1, 130);
        d.sort();
        d.dump("sort_filled_true:", std::vector<int>(130, 1), 130);
        d.filled(0, 130);
        d.sort();
        d.dump("sort_filled_false:", std::vector<int>(130, 0), 130);
    }

    // 6. Callee-saved sentinels X22..X28.
    d.lit("regs:");
    for (int r = X22; r <= X28; ++r) {
        d.printX(r);
        d.expected += std::to_string(r);
        if (r < X28) d.lit(",");
    }
    d.lit("\n");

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
    std::string elfPath = "/tmp/rt_barr_test_" + std::to_string(getpid()) + ".elf";
    if (!writeElf(elfPath, img)) {
        std::fprintf(stderr, "cannot write %s\n", elfPath.c_str());
        return 2;
    }
    int failures = 0;
    RunResult rr = runElf(elfPath);
    unlink(elfPath.c_str());
    if (!rr.ok || rr.exitCode != 0 || !rr.err.empty()) {
        std::fprintf(stderr, "test ELF failed: ok=%d exit=%d stderr=%s\n", rr.ok, rr.exitCode,
                     rr.err.c_str());
        return 2;
    }
    if (rr.out != d.expected) {
        ++failures;
        std::fprintf(stderr, "output mismatch (expected %zu bytes, got %zu)\n",
                     d.expected.size(), rr.out.size());
        size_t pos = 0;
        while (pos < d.expected.size() && pos < rr.out.size() &&
               d.expected[pos] == rr.out[pos]) {
            ++pos;
        }
        size_t from = pos > 80 ? pos - 80 : 0;
        std::fprintf(stderr, "first difference at byte %zu\n--- expected ---\n%s\n--- actual ---\n%s\n",
                     pos, d.expected.substr(from, 400).c_str(), rr.out.substr(from, 400).c_str());
    } else {
        std::printf("PASS  barr runtime output (%zu bytes)\n", rr.out.size());
    }

    // 7. Panic cases: exit 101 + exact message on stderr.
    {
        struct Case {
            PanicCase which;
            const char* expectedErr;
            const char* name;
        };
        Case cases[] = {
            {PanicCase::FilledNegative1,
             "panic: filled_array count must be non-negative\n", "filled_negative_panic"},
            {PanicCase::FilledNegative2,
             "panic: filled_array count must be non-negative\n", "filled_negative2_panic"},
            {PanicCase::Oob, "panic: array index out of bounds\n", "oob_panic"},
            {PanicCase::NewNegative, "panic: out of memory\n", "new_negative_oom"},
            {PanicCase::NewOverLimit, "panic: out of memory\n", "new_over_limit_oom"},
            {PanicCase::FilledOverLimit, "panic: out of memory\n", "filled_over_limit_oom"},
            {PanicCase::PushGrowthOverflow, "panic: out of memory\n",
             "push_growth_overflow_oom"},
        };
        for (auto& c : cases) {
            int st = 0;
            std::string path = "/tmp/rt_barr_panic_" + std::to_string(getpid()) + ".elf";
            buildPanicElf(c.which, path, st);
            if (st != 0) return 2;
            RunResult pr = runElf(path);
            unlink(path.c_str());
            if (!pr.ok || pr.exitCode != 101 || pr.err != c.expectedErr || !pr.out.empty()) {
                ++failures;
                std::fprintf(stderr, "FAIL  %s: exit=%d out=%s err=%s\n", c.name, pr.exitCode,
                             pr.out.c_str(), pr.err.c_str());
            } else {
                std::printf("PASS  %s\n", c.name);
            }
        }
    }

    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("all rt_barr tests passed\n");
    return 0;
}
