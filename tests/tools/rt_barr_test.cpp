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
// and compares its stdout with an expected trace built here. Also verifies
// that h_rt_barr_filled's negative-count panic and h_rt_panic_oob produce the
// same messages / exit status 101 as the language backend.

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

// h_main driver helpers: X19 holds the current array pointer, X20 is scratch.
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
    void dump(const std::string& tag, const std::vector<int>& bytes, int expectCap = -1) {
        lit(tag);
        // len
        a.ldr(X0, X19, 0);
        a.bl("h_rt_print_int");
        expected += std::to_string(bytes.size());
        lit(" cap=");
        a.ldr(X0, X19, 8);
        a.bl("h_rt_print_int");
        expected += std::to_string(expectCap >= 0 ? expectCap : (int)bytes.size());
        lit(" [");
        for (size_t i = 0; i < bytes.size(); ++i) {
            a.addi(X9, X19, static_cast<uint32_t>(16 + i));
            a.ldrb(X0, X9, 0);
            a.bl("h_rt_print_int");
            expected += std::to_string(bytes[i]);
            if (i + 1 < bytes.size()) lit(",");
        }
        lit("]\n");
    }
    void newArr(int cap) {
        a.movImm(X0, static_cast<uint64_t>(cap));
        a.bl("h_rt_barr_new");
        a.mov(X19, X0);
    }
    void push(int v) {
        a.mov(X0, X19);
        a.movImm(X1, static_cast<uint64_t>(v));
        a.bl("h_rt_barr_push");
        a.mov(X19, X0);
    }
    void filled(int v, int n) {
        a.movImm(X0, static_cast<uint64_t>(v));
        a.movImm(X1, static_cast<uint64_t>(n));
        a.bl("h_rt_barr_filled");
        a.mov(X19, X0);
    }
    void sort() {
        a.mov(X0, X19);
        a.bl("h_rt_barr_sort");
    }
};

// Emits a tiny ELF whose h_main performs one action and returns.
enum class PanicCase { FilledNegative, Oob };

std::string buildPanicElf(PanicCase which, const std::string& path, int& status) {
    Asm a;
    emitNativeRuntime(a);
    emitNativeStart(a);
    a.bind("h_main");
    a.stpPre(X29, X30, SP, -16);
    a.addi(X29, SP, 0);
    if (which == PanicCase::FilledNegative) {
        a.movImm(X0, 1);
        a.movImm(X1, static_cast<uint64_t>(-1));
        a.bl("h_rt_barr_filled");
    } else {
        a.bl("h_rt_panic_oob");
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

    // 1. h_rt_barr_new + h_rt_barr_push growth (0 -> 4 -> 8 -> 16).
    d.newArr(0);
    d.dump("new0:", {}, 0);
    {
        int vals[] = {1, 0, 1, 1, 0, 0, 0, 1, 0, 1};
        std::vector<int> exp;
        for (int v : vals) {
            d.push(v);
            exp.push_back(v);
        }
        d.dump("push10:", exp, 16);
    }

    // 2. h_rt_barr_filled across word/tail boundary sizes and both values.
    {
        struct Case { int v; int n; };
        Case cases[] = {{1, 0}, {1, 1}, {1, 7}, {1, 8}, {1, 9}, {1, 17},
                        {0, 10}, {1, 16}, {0, 0}};
        for (auto& c : cases) {
            d.filled(c.v, c.n);
            d.dump("filled(" + std::to_string(c.v) + "," + std::to_string(c.n) + "):",
                   std::vector<int>(static_cast<size_t>(c.n), c.v), c.n);
        }
    }

    // 3. h_rt_barr_from_slots: ordinary 8-byte-slot array -> compact bytes.
    {
        a.movImm(X0, 5);
        a.bl("h_rt_arr_new");
        a.mov(X20, X0);
        a.movImm(X1, 5);
        a.str(X1, X20, 0);
        int sl[] = {0, 1, 1, 0, 1};
        for (int i = 0; i < 5; ++i) {
            a.movImm(X2, static_cast<uint64_t>(sl[i]));
            a.str(X2, X20, static_cast<uint32_t>(16 + i * 8));
        }
        a.mov(X0, X20);
        a.bl("h_rt_barr_from_slots");
        a.mov(X19, X0);
        d.dump("from_slots:", {0, 1, 1, 0, 1}, 5);
    }

    // 4. h_rt_barr_sort: false < true, in place, normalises non-zero bytes.
    {
        int vals[] = {1, 0, 1, 0, 0, 1, 0};
        d.newArr(0);
        for (int v : vals) d.push(v);
        d.dump("pre_sort:", {1, 0, 1, 0, 0, 1, 0}, 8);
        d.sort();
        d.dump("post_sort:", {0, 0, 0, 0, 1, 1, 1}, 8);
        d.newArr(0);
        d.sort();
        d.dump("sort_empty:", {}, 0);
        d.filled(1, 1);
        d.sort();
        d.dump("sort_one:", {1}, 1);
        d.filled(0, 4);
        d.sort();
        d.dump("sort_zeros:", {0, 0, 0, 0}, 4);
        d.filled(1, 4);
        d.sort();
        d.dump("sort_ones:", {1, 1, 1, 1}, 4);
        // Non-canonical bytes: any non-zero byte is a true value and is
        // normalised to 1 by sort.
        d.newArr(4);
        a.movImm(X0, 4);
        a.str(X0, X19, 0);
        a.movImm(X0, 2);
        a.addi(X9, X19, 16);
        a.strb(X0, X9, 0);
        a.movImm(X0, 0);
        a.strb(X0, X9, 1);
        a.movImm(X0, 7);
        a.strb(X0, X9, 2);
        a.movImm(X0, 0);
        a.strb(X0, X9, 3);
        d.dump("pre_sort_raw:", {2, 0, 7, 0}, 4);
        d.sort();
        d.dump("post_sort_raw:", {0, 0, 1, 1}, 4);
    }

    // 5. Callee-saved sentinels X22..X28.
    d.lit("regs:");
    for (int r = X22; r <= X28; ++r) {
        a.mov(X0, r);
        a.bl("h_rt_print_int");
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
        std::fprintf(stderr, "output mismatch\n--- expected ---\n%s\n--- actual ---\n%s\n",
                     d.expected.c_str(), rr.out.c_str());
    } else {
        std::printf("PASS  barr runtime output (%zu bytes)\n", rr.out.size());
    }

    // 6. Panic cases: exit 101 + exact message on stderr.
    {
        struct Case {
            PanicCase which;
            const char* expectedErr;
            const char* name;
        };
        Case cases[] = {
            {PanicCase::FilledNegative, "panic: filled_array count must be non-negative\n",
             "filled_negative_panic"},
            {PanicCase::Oob, "panic: array index out of bounds\n", "oob_panic"},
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
