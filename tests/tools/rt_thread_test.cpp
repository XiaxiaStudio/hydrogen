// rt_thread_test.cpp -- standalone self-test for the native thread / Channel
// runtime (src/native_rt_thread.{hpp,cpp}) plus the thread-aware pieces of
// src/native_runtime.cpp (allocator spinlock, thread-aware h_rt_panic) and the
// new atomic instruction encodings in src/arm64.{hpp,cpp}.
//
// Each scenario assembles a native AArch64 ELF with a64::Asm(), writes it to
// /tmp, executes it natively and checks stdout, stderr and exit status. The
// generated test programs build closures at runtime (h_rt_alloc) exactly like
// codegen would: [0] = code address, [8..] = captured slots, invoked with
// X8 = closure+8, X9 = closure.
//
// Build & run (from the repository root):
//   g++ -std=gnu++20 -O1 -Wall -Wextra -Isrc tests/tools/rt_thread_test.cpp
//       src/native_rt_thread.cpp src/native_runtime.cpp src/arm64.cpp
//       -o /tmp/rt_thread_test && /tmp/rt_thread_test
//
// Coverage:
//   * A_basic (exit 0):
//       - spawn/join basic: closure captures invoked with X8=closure+8,
//         X9=closure (X8-X9 == 8), worker writes a captured value, join waits
//         and returns 0 (also with a spinning worker, i.e. blocking join).
//       - repeated join on a finished handle returns 0.
//       - thread identity lives in TPIDR_EL0: main thread == 0; a worker's
//         TPIDR_EL0 == its state pointer (equals the handle returned by
//         spawn) and survives runtime calls on both; X20 is no longer special.
//       - 4 threads x 100 Ints through one Channel, main receives 400 and sums
//         them -> 619800; joins all four; channel is_empty/is_closed checks.
//       - FIFO ordering, try_recv Some/None tags and payloads.
//       - Channel<String>: worker sends two strings and closes; main recvs
//         both, joins, checks is_closed/is_empty/try_recv None; send with a
//         non-zero clone_fn is invoked before enqueue and yields a fresh
//         (different-pointer) equal string; close keeps queued values
//         receivable and is idempotent.
//       - concurrent h_rt_alloc stress: 4 spawned threads x 800 blocks plus
//         400 blocks on the main thread, each block filled with a unique byte
//         pattern; after joining, every block's header (h_rt_alloc total),
//         first/last/interior bytes are verified (0 mismatches).
//       - ABI: x19..x28 (including X20) and SP preserved, and TPIDR_EL0
//         unchanged across every public thread/channel label, including
//         spawn/join/join_capture/recv/close/try_recv (checked on main with
//         TPIDR_EL0 == 0 and on a worker with TPIDR_EL0 == state).
//   * B_thread_panic_join (exit 101, stderr "panic: thread boom"):
//       worker panics; the handle's done/error fields are observed from main
//       (process stayed alive while the worker exited), then join re-panics on
//       the main thread with the identical message and exit code.
//   * B2_join_capture (exit 0):
//       h_rt_thread_join_capture returns the worker's message pointer, a
//       second and third call return 0, the process does not exit, main's
//       TPIDR_EL0 is still 0.
//   * C_send_closed_panic (exit 101, stderr "panic: send() on a closed channel")
//   * D_recv_closed_empty_panic (exit 101, stderr "panic: recv() on a closed
//       empty channel"): main blocks in recv on an empty channel, a worker
//       closes it later, recv is woken by close and panics.
//   * F_worker_send_closed_panic (exit 101, stderr "panic: send() on a closed
//       channel"): worker panics inside send-on-closed; main then successfully
//       uses the same channel (lock was released before the panic) and
//       allocates, proving the worker panic held no locks, before join
//       re-panics.
//   * G_legacy_clobbered_x20_main_panic (exit 101, stderr "panic: legacy main
//       panic"): main sets X20 to a garbage scratch value (as the older
//       str/json/etc. modules do inside their bodies) and calls h_rt_panic;
//       the panic is still recognised as a main-thread panic (TPIDR_EL0 is
//       authoritative), producing stderr + exit 101 instead of a crash.
//   * I_multi_worker_panics (exit 0): six workers run concurrently: A/B panic
//       via h_rt_panic with distinct messages, C panics inside the channel
//       send helper (closed channel), D finishes normally after writing a
//       result, E clobbers X20 as scratch before panicking, F clobbers X20 and
//       returns normally. join_capture returns each worker's own error pointer
//       (A/B/E), the helper's "send() on a closed channel" pointer (C), 0 for
//       D/F, and a second call always returns 0; the process stays alive.
//   * C++ checks: atomic/dmb/clrex/yield/TPIDR encodings match GNU as
//     constants and all public labels are emitted.

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include "arm64.hpp"
#include "native_rt_thread.hpp"
#include "native_runtime.hpp"

using namespace a64;

namespace {

// ---------------------------------------------------------------------------
// Stack frame helpers for generated test code (same convention as the
// runtime: preserve x19-x30 and SP, keep SP 16-byte aligned). Test code never
// writes TPIDR_EL0 (owned by the thread runtime); X20 is exercised only as an
// ordinary callee-saved / legacy-scratch register in the ABI and robustness
// scenarios.
// ---------------------------------------------------------------------------
void saveRegs(Asm& a, const std::vector<int>& regs) {
    a.stpPre(X29, X30, SP, -16);
    size_t bytes = regs.size() * 8;
    bytes = (bytes + 15) / 16 * 16;
    if (bytes > 0) {
        a.subi(SP, SP, static_cast<uint32_t>(bytes));
        for (size_t i = 0; i < regs.size(); ++i)
            a.str(regs[i], SP, static_cast<uint32_t>(i * 8));
    }
}

void restoreRegs(Asm& a, const std::vector<int>& regs) {
    size_t bytes = regs.size() * 8;
    bytes = (bytes + 15) / 16 * 16;
    if (bytes > 0) {
        for (size_t i = 0; i < regs.size(); ++i)
            a.ldr(regs[i], SP, static_cast<uint32_t>(i * 8));
        a.addi(SP, SP, static_cast<uint32_t>(bytes));
    }
    a.ldpPost(X29, X30, SP, 16);
}

constexpr int ALLOC_WORKER_COUNT = 800;  // blocks per spawned allocator thread
constexpr int ALLOC_MAIN_COUNT = 400;    // blocks allocated by the main thread
constexpr int ALLOC_STRIDE = 800;        // slot stride per thread id in g_ptrs

// ---------------------------------------------------------------------------
// Trace builder: emits calls/checks to the generated ELF and accumulates the
// expected stdout. All temporaries that must survive calls live in globals.
// ---------------------------------------------------------------------------
struct TB {
    Asm& a;
    std::string expected;
    std::string nl;

    explicit TB(Asm& as) : a(as), nl(as.addString("\n")) {}

    void storeReg(const std::string& g, int reg) {
        a.movAbs(X9, g);
        a.str(reg, X9, 0);
    }
    void loadReg(int reg, const std::string& g) {
        a.movAbs(X9, g);
        a.ldr(reg, X9, 0);
    }
    void storeImm(const std::string& g, uint64_t v) {
        a.movImm(X9, v);
        a.movAbs(X10, g);
        a.str(X9, X10, 0);
    }
    void setNonzero(const std::string& g, int reg) {
        a.cmpi(reg, 0);
        a.cset(X10, NE);
        a.movAbs(X9, g);
        a.str(X10, X9, 0);
    }
    void eqGlobals(const std::string& dst, const std::string& ga, const std::string& gb) {
        a.movAbs(X9, ga);
        a.ldr(X10, X9, 0);
        a.movAbs(X9, gb);
        a.ldr(X11, X9, 0);
        a.cmp(X10, X11);
        a.cset(X10, EQ);
        a.movAbs(X9, dst);
        a.str(X10, X9, 0);
    }
    // dst = (reg != label+8) when unequal, else (reg == label+8).
    void eqRegToDataPtr(const std::string& dst, int reg, const std::string& label, bool unequal) {
        a.movAbs(X9, label);
        a.addi(X9, X9, 8);
        a.cmp(reg, X9);
        a.cset(X10, unequal ? NE : EQ);
        a.movAbs(X9, dst);
        a.str(X10, X9, 0);
    }
    void dataPtr(int reg, const std::string& label) {
        a.movAbs(reg, label);
        a.addi(reg, reg, 8);
    }
    void printLit(const std::string& s) {
        std::string l = a.addString(s);
        a.movAbs(X0, l);
        a.addi(X0, X0, 8);
        a.bl("h_rt_print_str");
    }
    void printNl() {
        a.movAbs(X0, nl);
        a.addi(X0, X0, 8);
        a.bl("h_rt_print_str");
    }
    // Emit a print with no expected-trace entry (used on failure branches).
    void emitPrintOnly(const std::string& s) { printLit(s); }
    // Print a literal and append it to the expected stdout.
    void echo(const std::string& s) {
        printLit(s);
        expected += s;
    }
    void outInt(const std::string& key, const std::string& g, long long v) {
        printLit(key + "=");
        loadReg(X0, g);
        a.bl("h_rt_print_int");
        printNl();
        expected += key + "=" + std::to_string(v) + "\n";
    }
    void outBool(const std::string& key, const std::string& g, bool v) {
        printLit(key + "=");
        loadReg(X0, g);
        a.bl("h_rt_print_bool");
        printNl();
        expected += key + "=" + (v ? "true" : "false") + "\n";
    }
    void outStr(const std::string& key, const std::string& g, const std::string& v) {
        printLit(key + "=");
        loadReg(X0, g);
        a.bl("h_rt_print_str");
        printNl();
        expected += key + "=" + v + "\n";
    }
};

// ---------------------------------------------------------------------------
// Global variables shared with the generated ELF (all zero-initialised).
// ---------------------------------------------------------------------------
void addCommonGlobals(Asm& a) {
    const char* globals[] = {
        "g_tls_main", "g_tls_main2", "g_r0", "g_r1", "g_r2", "g_r3", "g_r4",
        "g_r5", "g_r6", "g_r7", "g_s0", "g_s1", "g_s2", "g_s3", "g_handle",
        "g_h0", "g_h1", "g_h2", "g_h3", "g_h4", "g_h5", "g_ch", "g_ch2",
        "g_ch3", "g_ch4", "g_ch5", "g_worker_result", "g_sum", "g_go",
        "g_joinflag", "g_ptrs", "g_bad", "g_clone_calls", "g_abi_tls",
        "g_abi_nz", "g_abi_mismatch", "g_abi_mismatch_worker", "g_abi_closure",
        "g_abi_ch", "g_abi_handle", "g_sp_before", "g_optr", "g_tmp", "g_err",
        "g_err_obs",
    };
    for (const char* g : globals) a.addGlobal(g, 0);
}

// ---------------------------------------------------------------------------
// Helper routines emitted into test ELFs.
// ---------------------------------------------------------------------------

// t_make_closure(x0=code, x1=cap0, x2=cap1, x3=cap2) -> x0 = 32-byte closure.
void emitMakeClosure(Asm& a) {
    a.bind("t_make_closure");
    saveRegs(a, {X19, X21, X22, X23});
    a.mov(X19, X0);
    a.mov(X21, X1);
    a.mov(X22, X2);
    a.mov(X23, X3);
    a.movz(X0, 32);
    a.bl("h_rt_alloc");
    a.str(X19, X0, 0);
    a.str(X21, X0, 8);
    a.str(X22, X0, 16);
    a.str(X23, X0, 24);
    restoreRegs(a, {X19, X21, X22, X23});
    a.ret();
}

// t_clone_str(x0 = H String) -> newly allocated, content-equal copy. Counts
// invocations in g_clone_calls. Used as channel_send's clone_fn.
void emitCloneStr(Asm& a) {
    a.bind("t_clone_str");
    saveRegs(a, {X19, X21, X22});
    a.mov(X19, X0);
    a.movAbs(X9, "g_clone_calls");
    a.ldr(X10, X9, 0);
    a.addi(X10, X10, 1);
    a.str(X10, X9, 0);
    a.ldur(X21, X19, -8);  // length header
    a.addi(X0, X21, 9);    // 8-byte header + bytes + NUL
    a.bl("h_rt_alloc");
    a.mov(X22, X0);
    a.str(X21, X22, 0);
    std::string loop = a.newLabel("tcs_loop");
    std::string done = a.newLabel("tcs_done");
    a.movz(X9, 0);
    a.bind(loop);
    a.cmp(X9, X21);
    a.bcond(GE, done);
    a.add(X10, X19, X9);
    a.ldrb(X11, X10, 0);
    a.add(X12, X22, X9);
    a.strb(X11, X12, 8);
    a.addi(X9, X9, 1);
    a.b(loop);
    a.bind(done);
    a.add(X12, X22, X21);
    a.movz(X11, 0);
    a.strb(X11, X12, 8);
    a.addi(X0, X22, 8);
    restoreRegs(a, {X19, X21, X22});
    a.ret();
}

// t_alloc_fill(x0 = id, x1 = slot array base, x2 = count): allocate `count`
// blocks of varying sizes, store each pointer in base[(id*STRIDE + i)], and
// fill each block with the byte pattern (id*7 + i*3 + j) & 0xff.
void emitAllocFill(Asm& a) {
    a.bind("t_alloc_fill");
    saveRegs(a, {X19, X21, X22, X23, X24, X25, X26, X27});
    a.mov(X19, X1);  // base
    a.mov(X21, X0);  // id
    a.mov(X23, X2);  // count
    a.movz(X22, 0);  // i
    std::string loop = a.newLabel("taf_loop");
    std::string fillLoop = a.newLabel("taf_fill");
    std::string fillDone = a.newLabel("taf_filled");
    std::string done = a.newLabel("taf_done");
    a.bind(loop);
    a.cmp(X22, X23);
    a.bcond(GE, done);
    // size = 16 + ((i * 37) & 0x7f)  (16..143 bytes)
    a.movz(X9, 37);
    a.mul(X10, X22, X9);
    a.movz(X9, 0x7f);
    a.and_(X10, X10, X9);
    a.addi(X24, X10, 16);
    a.mov(X0, X24);
    a.bl("h_rt_alloc");
    a.mov(X25, X0);  // ptr
    // base[(id*ALLOC_STRIDE + i)] = ptr
    a.movImm(X9, ALLOC_STRIDE);
    a.mul(X10, X21, X9);
    a.add(X10, X10, X22);
    a.movz(X9, 3);
    a.lslv(X10, X10, X9);
    a.add(X10, X19, X10);
    a.str(X25, X10, 0);
    // pattern base = id*7 + i*3
    a.movz(X9, 7);
    a.mul(X11, X21, X9);
    a.add(X11, X11, X22);
    a.add(X11, X11, X22);
    a.add(X11, X11, X22);
    a.movz(X26, 0xff);
    a.movz(X27, 0);  // j
    a.bind(fillLoop);
    a.cmp(X27, X24);
    a.bcond(GE, fillDone);
    a.add(X12, X11, X27);
    a.and_(X12, X12, X26);
    a.add(X13, X25, X27);
    a.strb(X12, X13, 0);
    a.addi(X27, X27, 1);
    a.b(fillLoop);
    a.bind(fillDone);
    a.addi(X22, X22, 1);
    a.b(loop);
    a.bind(done);
    restoreRegs(a, {X19, X21, X22, X23, X24, X25, X26, X27});
    a.ret();
}

// t_verify_fill(x0 = id, x1 = slot array base, x2 = count) -> x0 = number of
// mismatches (0 expected): checks every pointer is non-null, the h_rt_alloc
// size header at [ptr-8], and every byte of the pattern.
void emitAllocVerify(Asm& a) {
    a.bind("t_verify_fill");
    saveRegs(a, {X19, X21, X22, X23, X24, X25, X26, X27, X28});
    a.mov(X19, X1);  // base
    a.mov(X21, X0);  // id
    a.mov(X23, X2);  // count
    a.movz(X22, 0);  // i
    a.movz(X28, 0);  // mismatches
    std::string loop = a.newLabel("tvf_loop");
    std::string byteLoop = a.newLabel("tvf_bytes");
    std::string byteDone = a.newLabel("tvf_bytesdone");
    std::string done = a.newLabel("tvf_done");
    a.bind(loop);
    a.cmp(X22, X23);
    a.bcond(GE, done);
    // size
    a.movz(X9, 37);
    a.mul(X10, X22, X9);
    a.movz(X9, 0x7f);
    a.and_(X10, X10, X9);
    a.addi(X24, X10, 16);
    // ptr
    a.movImm(X9, ALLOC_STRIDE);
    a.mul(X10, X21, X9);
    a.add(X10, X10, X22);
    a.movz(X9, 3);
    a.lslv(X10, X10, X9);
    a.add(X10, X19, X10);
    a.ldr(X25, X10, 0);
    // null check
    a.cmpi(X25, 0);
    a.cset(X11, EQ);
    a.add(X28, X28, X11);
    // size header at [ptr-8] == align16(size + 16) == (size + 31) & ~15
    a.addi(X11, X24, 31);
    a.movImm(X12, 0xFFFFFFFFFFFFFFF0ULL);
    a.and_(X11, X11, X12);
    a.ldur(X13, X25, -8);
    a.cmp(X13, X11);
    a.cset(X11, NE);
    a.add(X28, X28, X11);
    // pattern base
    a.movz(X9, 7);
    a.mul(X26, X21, X9);
    a.add(X26, X26, X22);
    a.add(X26, X26, X22);
    a.add(X26, X26, X22);
    a.movz(X27, 0);  // j
    a.bind(byteLoop);
    a.cmp(X27, X24);
    a.bcond(GE, byteDone);
    a.add(X11, X26, X27);
    a.movz(X12, 0xff);
    a.and_(X11, X11, X12);
    a.add(X13, X25, X27);
    a.ldrb(X14, X13, 0);
    a.cmp(X14, X11);
    a.cset(X15, NE);
    a.add(X28, X28, X15);
    a.addi(X27, X27, 1);
    a.b(byteLoop);
    a.bind(byteDone);
    a.addi(X22, X22, 1);
    a.b(loop);
    a.bind(done);
    a.mov(X0, X28);
    restoreRegs(a, {X19, X21, X22, X23, X24, X25, X26, X27, X28});
    a.ret();
}

// Worker closures used by scenario A. Closure captures are at [X8+off].
void emitWorkersA(Asm& a) {
    // w_store_capture: cap0=value, cap1=dest; dest[0]=value, dest[8]=X8-X9.
    // The second store verifies the closure ABI: X8 = closure+8, X9 = closure.
    {
        a.bind("w_store_capture");
        a.ldr(X12, X8, 0);
        a.ldr(X13, X8, 8);
        a.str(X12, X13, 0);
        a.sub(X11, X8, X9);
        a.str(X11, X13, 8);
        a.ret();
    }
    // w_send100: cap0=Channel, cap1=id; sends id*1000+j for j in 0..100.
    {
        a.bind("w_send100");
        saveRegs(a, {X19, X21, X22});
        a.ldr(X19, X8, 0);
        a.ldr(X21, X8, 8);
        a.movz(X22, 0);
        std::string loop = a.newLabel("s100_loop");
        std::string done = a.newLabel("s100_done");
        a.bind(loop);
        a.cmpi(X22, 100);
        a.bcond(GE, done);
        a.movz(X9, 1000);
        a.mul(X0, X21, X9);
        a.add(X0, X0, X22);
        a.mov(X1, X0);
        a.mov(X0, X19);
        a.movz(X2, 0);
        a.bl("h_rt_channel_send");
        a.addi(X22, X22, 1);
        a.b(loop);
        a.bind(done);
        restoreRegs(a, {X19, X21, X22});
        a.ret();
    }
    // w_send_strings: cap0=ch, cap1=s1, cap2=s2; sends both, then closes.
    {
        a.bind("w_send_strings");
        saveRegs(a, {X19, X21, X22});
        a.ldr(X19, X8, 0);
        a.ldr(X21, X8, 8);
        a.ldr(X22, X8, 16);
        a.mov(X0, X19);
        a.mov(X1, X21);
        a.movz(X2, 0);
        a.bl("h_rt_channel_send");
        a.mov(X0, X19);
        a.mov(X1, X22);
        a.movz(X2, 0);
        a.bl("h_rt_channel_send");
        a.mov(X0, X19);
        a.bl("h_rt_channel_close");
        restoreRegs(a, {X19, X21, X22});
        a.ret();
    }
    // w_tls_send: cap0=ch; sends the current TPIDR_EL0 (this thread's state
    // pointer, installed by spawn's clone(CLONE_SETTLS)).
    {
        a.bind("w_tls_send");
        saveRegs(a, {});
        a.ldr(X0, X8, 0);
        a.mrsTpidrEl0(X1);
        a.movz(X2, 0);
        a.bl("h_rt_channel_send");
        restoreRegs(a, {});
        a.ret();
    }
    // w_join_flag: spins ~20M iterations, waits for g_go != 0, sets
    // g_joinflag = 1. Lets main block in join while the worker is still busy.
    {
        a.bind("w_join_flag");
        a.movImm(X9, 20000000);
        a.movz(X10, 1);
        std::string spin = a.newLabel("jf_spin");
        std::string wait = a.newLabel("jf_wait");
        a.bind(spin);
        a.sub(X9, X9, X10);
        a.cbnz(X9, spin);
        a.movAbs(X9, "g_go");
        a.bind(wait);
        a.ldr(X10, X9, 0);
        a.cbz(X10, wait);
        a.movAbs(X9, "g_joinflag");
        a.movz(X10, 1);
        a.str(X10, X9, 0);
        a.ret();
    }
    // w_alloc_worker: cap0=slot array base, cap1=id; fills ALLOC_WORKER_COUNT.
    {
        a.bind("w_alloc_worker");
        saveRegs(a, {});
        a.ldr(X0, X8, 8);  // id
        a.ldr(X1, X8, 0);  // base
        a.movImm(X2, ALLOC_WORKER_COUNT);
        a.bl("t_alloc_fill");
        restoreRegs(a, {});
        a.ret();
    }
}

// t_noop_closure + t_abi_check + w_abi_worker.
// t_abi_check loads sentinels into x19..x28, calls every public
// thread/channel label, then returns the number of clobbered callee-saved
// registers plus SP mismatches plus a TPIDR_EL0 mismatch (0 expected).
// TPIDR_EL0 is read-only here: it is recorded (g_abi_tls) and compared
// afterwards; g_abi_nz records whether it was non-zero (0 on main, 1 on a
// worker, where it is the worker's ThreadState*).
void emitAbiCheck(Asm& a) {
    a.bind("t_noop_closure");
    a.ret();

    // w_abi_worker: run t_abi_check on a worker thread and store its result.
    a.bind("w_abi_worker");
    saveRegs(a, {});
    a.bl("t_abi_check");
    a.movAbs(X9, "g_abi_mismatch_worker");
    a.str(X0, X9, 0);
    restoreRegs(a, {});
    a.ret();

    a.bind("t_abi_check");
    const std::vector<int> saved = {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28};
    const int sentRegs[10] = {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28};
    const uint64_t sentVals[10] = {0x5A01, 0x5A02, 0x5A03, 0x5A04, 0x5A05,
                                   0x5A06, 0x5A07, 0x5A08, 0x5A09, 0x5A0A};
    saveRegs(a, saved);
    // Record SP and TPIDR_EL0 (read-only) before any call.
    a.addi(X10, SP, 0);
    a.movAbs(X9, "g_sp_before");
    a.str(X10, X9, 0);
    a.mrsTpidrEl0(X10);
    a.movAbs(X9, "g_abi_tls");
    a.str(X10, X9, 0);
    a.cmpi(X10, 0);
    a.cset(X11, NE);
    a.movAbs(X9, "g_abi_nz");
    a.str(X11, X9, 0);
    // Build a trivial closure for the spawn test.
    a.movAbs(X0, "t_noop_closure");
    a.movz(X1, 0);
    a.movz(X2, 0);
    a.movz(X3, 0);
    a.bl("t_make_closure");
    a.movAbs(X9, "g_abi_closure");
    a.str(X0, X9, 0);
    // Sentinels in callee-saved registers (x19..x28, including x20).
    for (int i = 0; i < 10; ++i) a.movImm(sentRegs[i], sentVals[i]);

    auto loadCh = [&]() {
        a.movAbs(X0, "g_abi_ch");
        a.ldr(X0, X0, 0);
    };
    auto loadHandle = [&]() {
        a.movAbs(X0, "g_abi_handle");
        a.ldr(X0, X0, 0);
    };
    // Channel: new/is_closed/is_empty/try_recv/send/recv/close/is_closed/
    // is_empty/try_recv.
    a.bl("h_rt_channel_new");
    a.movAbs(X9, "g_abi_ch");
    a.str(X0, X9, 0);
    loadCh();
    a.bl("h_rt_channel_is_closed");
    loadCh();
    a.bl("h_rt_channel_is_empty");
    loadCh();
    a.bl("h_rt_channel_try_recv");
    loadCh();
    a.movz(X1, 5);
    a.movz(X2, 0);
    a.bl("h_rt_channel_send");
    loadCh();
    a.bl("h_rt_channel_recv");
    loadCh();
    a.bl("h_rt_channel_close");
    loadCh();
    a.bl("h_rt_channel_is_closed");
    loadCh();
    a.bl("h_rt_channel_is_empty");
    loadCh();
    a.bl("h_rt_channel_try_recv");
    // Thread: spawn/join/join again/join_capture.
    a.movAbs(X0, "g_abi_closure");
    a.ldr(X0, X0, 0);
    a.bl("h_rt_thread_spawn");
    a.movAbs(X9, "g_abi_handle");
    a.str(X0, X9, 0);
    loadHandle();
    a.bl("h_rt_thread_join");
    loadHandle();
    a.bl("h_rt_thread_join");
    loadHandle();
    a.bl("h_rt_thread_join_capture");
    // Base allocator (also exercised concurrently elsewhere).
    a.movz(X0, 16);
    a.bl("h_rt_alloc");

    // SP check.
    a.addi(X10, SP, 0);
    a.movAbs(X9, "g_sp_before");
    a.ldr(X11, X9, 0);
    a.cmp(X10, X11);
    a.cset(X12, NE);
    // TPIDR_EL0 preservation check (runtime calls must not touch it).
    a.mrsTpidrEl0(X10);
    a.movAbs(X9, "g_abi_tls");
    a.ldr(X11, X9, 0);
    a.cmp(X10, X11);
    a.cset(X13, NE);
    a.add(X12, X12, X13);
    // Sentinels x19..x28.
    for (int i = 0; i < 10; ++i) {
        a.movImm(X10, sentVals[i]);
        a.cmp(sentRegs[i], X10);
        a.cset(X13, NE);
        a.add(X12, X12, X13);
    }
    a.mov(X0, X12);
    restoreRegs(a, saved);
    a.ret();
}

// ---------------------------------------------------------------------------
// Scenario A: comprehensive functional / concurrency / ABI test (exit 0).
// ---------------------------------------------------------------------------
void emitMainA(Asm& a, TB& t) {
    std::string alpha = a.addString("alpha");
    std::string beta = a.addString("beta");
    std::string hello = a.addString("hello");

    a.bind("_start");
    // Main thread must start with TPIDR_EL0 == 0 (emitNativeStart executes
    // `msr TPIDR_EL0, XZR` in real programs; our hand-written test entry does
    // the same).
    a.msrTpidrEl0(XZR);
    a.mrsTpidrEl0(X10);
    t.storeReg("g_tls_main", X10);
    t.outInt("tls_main", "g_tls_main", 0);

    // Shared slot array for the allocator stress test.
    a.movImm(X0, 5ULL * ALLOC_STRIDE * 8);
    a.bl("h_rt_alloc");
    t.storeReg("g_ptrs", X0);

    // ---------------- 1. spawn/join basic + capture ABI -------------------
    {
        a.movz(X0, 16);  // 16-byte result block: [0]=value, [8]=X8-X9
        a.bl("h_rt_alloc");
        t.storeReg("g_tmp", X0);
        a.movAbs(X0, "w_store_capture");
        a.movImm(X1, 42);
        t.loadReg(X2, "g_tmp");
        a.movz(X3, 0);
        a.bl("t_make_closure");
        a.bl("h_rt_thread_spawn");
        t.storeReg("g_handle", X0);
        t.setNonzero("g_r1", X0);
        t.loadReg(X0, "g_handle");
        a.bl("h_rt_thread_join");
        t.storeReg("g_r0", X0);
        t.outInt("spawn.join_ret", "g_r0", 0);
        t.outBool("spawn.handle_nonzero", "g_r1", true);
        // Read the worker's results back (visible after join: done is release).
        t.loadReg(X9, "g_tmp");
        a.ldr(X10, X9, 0);
        a.ldr(X11, X9, 8);
        t.storeReg("g_worker_result", X10);
        t.storeReg("g_r2", X11);
        t.outInt("spawn.done", "g_worker_result", 42);
        t.outInt("spawn.x8_minus_x9", "g_r2", 8);
    }

    // ---------------- 2. repeated join returns 0 --------------------------
    t.loadReg(X0, "g_handle");
    a.bl("h_rt_thread_join");
    t.storeReg("g_r0", X0);
    t.outInt("join.repeat_ret", "g_r0", 0);

    // ---------------- 3. blocking join (worker still spinning) ------------
    t.storeImm("g_go", 0);
    t.storeImm("g_joinflag", 0);
    a.movAbs(X0, "w_join_flag");
    a.movz(X1, 0);
    a.movz(X2, 0);
    a.movz(X3, 0);
    a.bl("t_make_closure");
    a.bl("h_rt_thread_spawn");
    t.storeReg("g_h0", X0);
    t.storeImm("g_go", 1);
    t.loadReg(X0, "g_h0");
    a.bl("h_rt_thread_join");
    t.storeReg("g_r0", X0);
    t.outInt("join.block_ret", "g_r0", 0);
    t.outInt("join.worker_finished", "g_joinflag", 1);

    // ---------------- 4. worker TPIDR_EL0 == state (handle) ---------------
    a.bl("h_rt_channel_new");
    t.storeReg("g_ch", X0);
    a.movAbs(X0, "w_tls_send");
    t.loadReg(X1, "g_ch");
    a.movz(X2, 0);
    a.movz(X3, 0);
    a.bl("t_make_closure");
    a.bl("h_rt_thread_spawn");
    t.storeReg("g_h0", X0);
    t.loadReg(X0, "g_ch");
    a.bl("h_rt_channel_recv");
    t.storeReg("g_r0", X0);
    t.eqGlobals("g_r1", "g_r0", "g_h0");
    t.outBool("tls.worker_state_matches_handle", "g_r1", true);
    t.loadReg(X0, "g_h0");
    a.bl("h_rt_thread_join");
    t.storeReg("g_r0", X0);
    t.outInt("tls.join_ret", "g_r0", 0);
    a.mrsTpidrEl0(X10);
    t.storeReg("g_r2", X10);
    t.outInt("tls_main_after", "g_r2", 0);

    // ---------------- 5. 4 threads x 100 Ints -> 619800 -------------------
    a.bl("h_rt_channel_new");
    t.storeReg("g_ch", X0);
    for (int id = 0; id < 4; ++id) {
        a.movAbs(X0, "w_send100");
        t.loadReg(X1, "g_ch");
        a.movImm(X2, id);
        a.movz(X3, 0);
        a.bl("t_make_closure");
        a.bl("h_rt_thread_spawn");
        t.storeReg("g_h" + std::to_string(id), X0);
    }
    // Main receives 400 values; X19/X21/X22 must survive every recv call.
    a.movz(X19, 0);  // sum
    a.movz(X21, 0);  // i
    t.loadReg(X22, "g_ch");
    {
        std::string loop = a.newLabel("sum_loop");
        std::string done = a.newLabel("sum_done");
        a.bind(loop);
        a.cmpi(X21, 400);
        a.bcond(GE, done);
        a.mov(X0, X22);
        a.bl("h_rt_channel_recv");
        a.add(X19, X19, X0);
        a.addi(X21, X21, 1);
        a.b(loop);
        a.bind(done);
    }
    t.storeReg("g_sum", X19);
    a.movz(X23, 0);  // sum of join return values
    for (int id = 0; id < 4; ++id) {
        t.loadReg(X0, "g_h" + std::to_string(id));
        a.bl("h_rt_thread_join");
        a.add(X23, X23, X0);
    }
    t.storeReg("g_r1", X23);
    t.outInt("chan4.sum", "g_sum", 619800);
    t.outInt("chan4.join_sum", "g_r1", 0);
    t.loadReg(X0, "g_ch");
    a.bl("h_rt_channel_is_empty");
    t.storeReg("g_r0", X0);
    t.outBool("chan4.is_empty", "g_r0", true);
    t.loadReg(X0, "g_ch");
    a.bl("h_rt_channel_is_closed");
    t.storeReg("g_r0", X0);
    t.outBool("chan4.is_closed", "g_r0", false);

    // ---------------- 6. FIFO order ---------------------------------------
    a.bl("h_rt_channel_new");
    t.storeReg("g_ch3", X0);
    t.loadReg(X22, "g_ch3");
    {
        a.movz(X19, 1);
        std::string loop = a.newLabel("fifo_send");
        std::string done = a.newLabel("fifo_send_done");
        a.bind(loop);
        a.cmpi(X19, 9);
        a.bcond(GE, done);
        a.mov(X0, X22);
        a.mov(X1, X19);
        a.movz(X2, 0);
        a.bl("h_rt_channel_send");
        a.addi(X19, X19, 1);
        a.b(loop);
        a.bind(done);
    }
    {
        a.movz(X19, 0);  // mismatches
        a.movz(X21, 0);  // i
        std::string loop = a.newLabel("fifo_recv");
        std::string done = a.newLabel("fifo_recv_done");
        a.bind(loop);
        a.cmpi(X21, 8);
        a.bcond(GE, done);
        a.mov(X0, X22);
        a.bl("h_rt_channel_recv");
        a.sub(X10, X0, X21);  // received - i must be 1
        a.cmpi(X10, 1);
        a.cset(X11, NE);
        a.add(X19, X19, X11);
        a.addi(X21, X21, 1);
        a.b(loop);
        a.bind(done);
        t.storeReg("g_r0", X19);
    }
    t.outInt("fifo.mismatch", "g_r0", 0);
    t.loadReg(X0, "g_ch3");
    a.bl("h_rt_channel_is_empty");
    t.storeReg("g_r0", X0);
    t.outBool("fifo.is_empty", "g_r0", true);

    // ---------------- 7. try_recv Some / None -----------------------------
    t.loadReg(X0, "g_ch3");
    a.movImm(X1, 7);
    a.movz(X2, 0);
    a.bl("h_rt_channel_send");
    t.loadReg(X0, "g_ch3");
    a.bl("h_rt_channel_try_recv");
    a.mov(X9, X0);
    a.ldr(X10, X9, 0);
    a.ldr(X11, X9, 8);
    t.storeReg("g_r0", X10);
    t.storeReg("g_r1", X11);
    t.outInt("try.some_tag", "g_r0", 0);
    t.outInt("try.some_payload", "g_r1", 7);
    t.loadReg(X0, "g_ch3");
    a.bl("h_rt_channel_try_recv");
    a.mov(X9, X0);
    a.ldr(X10, X9, 0);
    a.ldr(X11, X9, 8);
    t.storeReg("g_r0", X10);
    t.storeReg("g_r1", X11);
    t.outInt("try.none_tag", "g_r0", 1);
    t.outInt("try.none_payload", "g_r1", 0);

    // ---------------- 8. Channel<String> send/recv/close -------------------
    a.bl("h_rt_channel_new");
    t.storeReg("g_ch2", X0);
    a.movAbs(X0, "w_send_strings");
    t.loadReg(X1, "g_ch2");
    t.dataPtr(X2, alpha);
    t.dataPtr(X3, beta);
    a.bl("t_make_closure");
    a.bl("h_rt_thread_spawn");
    t.storeReg("g_h0", X0);
    t.loadReg(X0, "g_ch2");
    a.bl("h_rt_channel_recv");
    t.storeReg("g_s0", X0);
    t.outStr("str.recv1", "g_s0", "alpha");
    t.loadReg(X0, "g_ch2");
    a.bl("h_rt_channel_recv");
    t.storeReg("g_s1", X0);
    t.outStr("str.recv2", "g_s1", "beta");
    t.loadReg(X0, "g_h0");
    a.bl("h_rt_thread_join");
    t.storeReg("g_r0", X0);
    t.outInt("str.join_ret", "g_r0", 0);
    t.loadReg(X0, "g_ch2");
    a.bl("h_rt_channel_is_closed");
    t.storeReg("g_r0", X0);
    t.outBool("str.is_closed", "g_r0", true);
    t.loadReg(X0, "g_ch2");
    a.bl("h_rt_channel_is_empty");
    t.storeReg("g_r0", X0);
    t.outBool("str.is_empty", "g_r0", true);
    t.loadReg(X0, "g_ch2");
    a.bl("h_rt_channel_try_recv");
    a.mov(X9, X0);
    a.ldr(X10, X9, 0);
    a.ldr(X11, X9, 8);
    t.storeReg("g_r0", X10);
    t.storeReg("g_r1", X11);
    t.outInt("str.try_tag", "g_r0", 1);
    t.outInt("str.try_payload", "g_r1", 0);

    // ---------------- 9. send with clone_fn -------------------------------
    t.storeImm("g_clone_calls", 0);
    a.bl("h_rt_channel_new");
    t.storeReg("g_ch4", X0);
    t.loadReg(X0, "g_ch4");
    t.dataPtr(X1, hello);
    a.movAbs(X2, "t_clone_str");
    a.bl("h_rt_channel_send");
    t.outInt("clone.calls", "g_clone_calls", 1);
    t.loadReg(X0, "g_ch4");
    a.bl("h_rt_channel_recv");
    t.storeReg("g_s2", X0);
    t.outStr("clone.recv", "g_s2", "hello");
    t.loadReg(X0, "g_s2");
    t.eqRegToDataPtr("g_r0", X0, hello, true);  // cloned copy has a new address
    t.outBool("clone.fresh_copy", "g_r0", true);

    // ---------------- 10. close keeps queued values; idempotent -----------
    a.bl("h_rt_channel_new");
    t.storeReg("g_ch5", X0);
    t.loadReg(X0, "g_ch5");
    a.movImm(X1, 5);
    a.movz(X2, 0);
    a.bl("h_rt_channel_send");
    t.loadReg(X0, "g_ch5");
    a.bl("h_rt_channel_close");
    t.loadReg(X0, "g_ch5");
    a.bl("h_rt_channel_is_closed");
    t.storeReg("g_r0", X0);
    t.outBool("close.is_closed", "g_r0", true);
    t.loadReg(X0, "g_ch5");
    a.bl("h_rt_channel_is_empty");
    t.storeReg("g_r0", X0);
    t.outBool("close.is_empty_keeps_value", "g_r0", false);
    t.loadReg(X0, "g_ch5");
    a.bl("h_rt_channel_try_recv");
    a.mov(X9, X0);
    a.ldr(X10, X9, 0);
    a.ldr(X11, X9, 8);
    t.storeReg("g_r0", X10);
    t.storeReg("g_r1", X11);
    t.outInt("close.try_tag", "g_r0", 0);
    t.outInt("close.try_payload", "g_r1", 5);
    t.loadReg(X0, "g_ch5");
    a.bl("h_rt_channel_try_recv");
    a.mov(X9, X0);
    a.ldr(X10, X9, 0);
    a.ldr(X11, X9, 8);
    t.storeReg("g_r0", X10);
    t.storeReg("g_r1", X11);
    t.outInt("close.try_none_tag", "g_r0", 1);
    t.outInt("close.try_none_payload", "g_r1", 0);
    t.loadReg(X0, "g_ch5");
    a.bl("h_rt_channel_close");  // idempotent
    t.loadReg(X0, "g_ch5");
    a.bl("h_rt_channel_is_empty");
    t.storeReg("g_r0", X0);
    t.outBool("close.is_empty", "g_r0", true);

    // ---------------- 11. concurrent h_rt_alloc stress --------------------
    for (int id = 0; id < 4; ++id) {
        a.movAbs(X0, "w_alloc_worker");
        t.loadReg(X1, "g_ptrs");
        a.movImm(X2, id);
        a.movz(X3, 0);
        a.bl("t_make_closure");
        a.bl("h_rt_thread_spawn");
        t.storeReg("g_h" + std::to_string(id), X0);
    }
    // Main allocates concurrently (id 4, 400 blocks of the same family).
    a.movImm(X0, 4);
    t.loadReg(X1, "g_ptrs");
    a.movImm(X2, ALLOC_MAIN_COUNT);
    a.bl("t_alloc_fill");
    a.movz(X23, 0);
    for (int id = 0; id < 4; ++id) {
        t.loadReg(X0, "g_h" + std::to_string(id));
        a.bl("h_rt_thread_join");
        a.add(X23, X23, X0);
    }
    t.storeReg("g_r1", X23);
    t.outInt("alloc.join_sum", "g_r1", 0);
    a.movz(X19, 0);  // total mismatches
    for (int id = 0; id < 4; ++id) {
        a.movImm(X0, id);
        t.loadReg(X1, "g_ptrs");
        a.movImm(X2, ALLOC_WORKER_COUNT);
        a.bl("t_verify_fill");
        a.add(X19, X19, X0);
    }
    a.movImm(X0, 4);
    t.loadReg(X1, "g_ptrs");
    a.movImm(X2, ALLOC_MAIN_COUNT);
    a.bl("t_verify_fill");
    a.add(X19, X19, X0);
    t.storeReg("g_bad", X19);
    t.outInt("alloc.verify_mismatch", "g_bad", 0);

    // ---------------- 12. ABI checks (main and worker) --------------------
    a.bl("t_abi_check");
    t.storeReg("g_abi_mismatch", X0);
    t.outInt("abi.main_mismatch", "g_abi_mismatch", 0);
    t.outInt("abi.main_tls_nonzero", "g_abi_nz", 0);
    a.movAbs(X0, "w_abi_worker");
    a.movz(X1, 0);
    a.movz(X2, 0);
    a.movz(X3, 0);
    a.bl("t_make_closure");
    a.bl("h_rt_thread_spawn");
    t.storeReg("g_h0", X0);
    t.loadReg(X0, "g_h0");
    a.bl("h_rt_thread_join");
    t.storeReg("g_r0", X0);
    t.outInt("abi.worker_join_ret", "g_r0", 0);
    t.outInt("abi.worker_mismatch", "g_abi_mismatch_worker", 0);
    t.outInt("abi.worker_tls_nonzero", "g_abi_nz", 1);
    a.mrsTpidrEl0(X10);
    t.storeReg("g_tls_main2", X10);
    t.outInt("tls_main_end", "g_tls_main2", 0);

    a.movz(X0, 0);
    a.bl("h_rt_exit");
    a.ret();
}

std::string buildScenarioA(Asm& a) {
    emitNativeRuntime(a);
    emitNativeThreadRuntime(a);
    addCommonGlobals(a);
    TB t(a);
    emitMakeClosure(a);
    emitCloneStr(a);
    emitAllocFill(a);
    emitAllocVerify(a);
    emitWorkersA(a);
    emitAbiCheck(a);
    emitMainA(a, t);
    return t.expected;
}

// ---------------------------------------------------------------------------
// Scenario B: worker panics, main observes done/error, then join re-panics.
// ---------------------------------------------------------------------------
std::string buildScenarioB(Asm& a) {
    emitNativeRuntime(a);
    emitNativeThreadRuntime(a);
    addCommonGlobals(a);
    TB t(a);
    emitMakeClosure(a);
    std::string boom = a.addString("thread boom");

    // Worker closure: h_rt_panic("thread boom").
    a.bind("wb_panic_boom");
    a.movAbs(X0, boom);
    a.addi(X0, X0, 8);
    a.bl("h_rt_panic");
    a.ret();

    a.bind("_start");
    a.msrTpidrEl0(XZR);
    a.movAbs(X0, "wb_panic_boom");
    a.movz(X1, 0);
    a.movz(X2, 0);
    a.movz(X3, 0);
    a.bl("t_make_closure");
    a.bl("h_rt_thread_spawn");
    t.storeReg("g_h0", X0);

    // Bounded poll of the handle's done word (acquire) so we can prove the
    // process stayed alive after the worker panicked. Timeout -> exit 3.
    t.loadReg(X9, "g_h0");
    a.addi(X13, X9, H_TS_DONE);
    a.movImm(X10, 200000000);
    a.movz(X11, 1);
    {
        std::string poll = a.newLabel("b_poll");
        std::string got = a.newLabel("b_got");
        a.bind(poll);
        a.ldar(X12, X13);
        a.cbnz(X12, got);
        a.sub(X10, X10, X11);
        a.cbnz(X10, poll);
        t.emitPrintOnly("b.poll_timeout=1\n");
        a.movz(X0, 3);
        a.bl("h_rt_exit");
        a.bind(got);
    }
    // state->error must point at our message string.
    t.loadReg(X9, "g_h0");
    a.ldr(X10, X9, H_TS_ERROR);
    t.storeReg("g_err_obs", X10);
    t.loadReg(X0, "g_err_obs");
    t.eqRegToDataPtr("g_r0", X0, boom, false);
    t.outBool("b.worker_error_ptr_match", "g_r0", true);
    t.echo("before-join\n");
    // join re-panics on the main thread: "panic: thread boom", exit 101.
    t.loadReg(X0, "g_h0");
    a.bl("h_rt_thread_join");
    a.movz(X0, 0);
    a.bl("h_rt_exit");
    a.ret();
    return t.expected;
}

// ---------------------------------------------------------------------------
// Scenario B2: join_capture returns the error pointer, clears it, nobody dies.
// ---------------------------------------------------------------------------
std::string buildScenarioB2(Asm& a) {
    emitNativeRuntime(a);
    emitNativeThreadRuntime(a);
    addCommonGlobals(a);
    TB t(a);
    emitMakeClosure(a);
    std::string boom = a.addString("thread boom");

    a.bind("wb_panic_boom");
    a.movAbs(X0, boom);
    a.addi(X0, X0, 8);
    a.bl("h_rt_panic");
    a.ret();

    a.bind("_start");
    a.msrTpidrEl0(XZR);
    a.movAbs(X0, "wb_panic_boom");
    a.movz(X1, 0);
    a.movz(X2, 0);
    a.movz(X3, 0);
    a.bl("t_make_closure");
    a.bl("h_rt_thread_spawn");
    t.storeReg("g_h0", X0);

    // First join_capture: blocks, returns the message pointer, clears error.
    t.loadReg(X0, "g_h0");
    a.bl("h_rt_thread_join_capture");
    t.storeReg("g_err", X0);
    t.loadReg(X0, "g_err");
    t.setNonzero("g_r0", X0);
    t.outBool("b2.err_nonzero", "g_r0", true);
    t.loadReg(X0, "g_err");
    t.eqRegToDataPtr("g_r1", X0, boom, false);
    t.outBool("b2.err_matches_message", "g_r1", true);
    // Second and third calls return 0 (the first call claimed and cleared it).
    t.loadReg(X0, "g_h0");
    a.bl("h_rt_thread_join_capture");
    t.storeReg("g_r2", X0);
    t.outInt("b2.second_join_capture", "g_r2", 0);
    t.loadReg(X0, "g_h0");
    a.bl("h_rt_thread_join_capture");
    t.storeReg("g_r2", X0);
    t.outInt("b2.third_join_capture", "g_r2", 0);
    // The process is still alive and main's TPIDR_EL0 is still 0.
    t.echo("b2.main_alive=1\n");
    a.mrsTpidrEl0(X10);
    t.storeReg("g_r3", X10);
    t.outInt("b2.tls_main", "g_r3", 0);
    a.movz(X0, 0);
    a.bl("h_rt_exit");
    a.ret();
    return t.expected;
}

// ---------------------------------------------------------------------------
// Scenario C: send() on a closed channel panics on the main thread.
// ---------------------------------------------------------------------------
std::string buildScenarioC(Asm& a) {
    emitNativeRuntime(a);
    emitNativeThreadRuntime(a);
    addCommonGlobals(a);
    TB t(a);
    a.bind("_start");
    a.msrTpidrEl0(XZR);
    a.bl("h_rt_channel_new");
    t.storeReg("g_ch", X0);
    t.loadReg(X0, "g_ch");
    a.bl("h_rt_channel_close");
    t.loadReg(X0, "g_ch");
    a.movImm(X1, 1);
    a.movz(X2, 0);
    a.bl("h_rt_channel_send");  // panics: send() on a closed channel
    a.movz(X0, 0);
    a.bl("h_rt_exit");
    a.ret();
    return t.expected;  // empty stdout
}

// ---------------------------------------------------------------------------
// Scenario D: main blocks in recv on an empty channel; a worker closes it
// later. recv is woken by close and panics on the main thread with
// "recv() on a closed empty channel" (also exercises close-wakes-recv).
// ---------------------------------------------------------------------------
std::string buildScenarioD(Asm& a) {
    emitNativeRuntime(a);
    emitNativeThreadRuntime(a);
    addCommonGlobals(a);
    TB t(a);
    emitMakeClosure(a);

    // Worker closure: cap0=ch; spins a little, then closes the channel.
    a.bind("wb_close_later");
    saveRegs(a, {X19});
    a.ldr(X19, X8, 0);
    a.movImm(X9, 10000000);
    a.movz(X10, 1);
    {
        std::string spin = a.newLabel("d_spin");
        a.bind(spin);
        a.sub(X9, X9, X10);
        a.cbnz(X9, spin);
    }
    a.mov(X0, X19);
    a.bl("h_rt_channel_close");
    restoreRegs(a, {X19});
    a.ret();

    a.bind("_start");
    a.msrTpidrEl0(XZR);
    a.bl("h_rt_channel_new");
    t.storeReg("g_ch", X0);
    a.movAbs(X0, "wb_close_later");
    t.loadReg(X1, "g_ch");
    a.movz(X2, 0);
    a.movz(X3, 0);
    a.bl("t_make_closure");
    a.bl("h_rt_thread_spawn");
    t.storeReg("g_h0", X0);
    // Blocking recv: the worker closes the empty channel, recv wakes and panics.
    t.loadReg(X0, "g_ch");
    a.bl("h_rt_channel_recv");
    a.movz(X0, 0);
    a.bl("h_rt_exit");
    a.ret();
    return t.expected;  // empty stdout
}

// ---------------------------------------------------------------------------
// Scenario F: a worker panics inside send() on a closed channel. Main then
// proves the channel lock was released before the panic (is_closed returns,
// alloc works), and finally join re-panics with the worker's message.
// ---------------------------------------------------------------------------
std::string buildScenarioF(Asm& a) {
    emitNativeRuntime(a);
    emitNativeThreadRuntime(a);
    addCommonGlobals(a);
    TB t(a);
    emitMakeClosure(a);

    // Worker closure: cap0 = already-closed channel; the send panics inside
    // the worker ("send() on a closed channel").
    a.bind("wb_send_closed");
    saveRegs(a, {});
    a.ldr(X0, X8, 0);
    a.movImm(X1, 1);
    a.movz(X2, 0);
    a.bl("h_rt_channel_send");
    restoreRegs(a, {});
    a.ret();

    a.bind("_start");
    a.msrTpidrEl0(XZR);
    a.bl("h_rt_channel_new");
    t.storeReg("g_ch", X0);
    t.loadReg(X0, "g_ch");
    a.bl("h_rt_channel_close");
    a.movAbs(X0, "wb_send_closed");
    t.loadReg(X1, "g_ch");
    a.movz(X2, 0);
    a.movz(X3, 0);
    a.bl("t_make_closure");
    a.bl("h_rt_thread_spawn");
    t.storeReg("g_h0", X0);
    // Bounded acquire poll of the worker's done word (timeout -> exit 3).
    t.loadReg(X9, "g_h0");
    a.addi(X13, X9, H_TS_DONE);
    a.movImm(X10, 200000000);
    a.movz(X11, 1);
    {
        std::string poll = a.newLabel("f_poll");
        std::string got = a.newLabel("f_got");
        a.bind(poll);
        a.ldar(X12, X13);
        a.cbnz(X12, got);
        a.sub(X10, X10, X11);
        a.cbnz(X10, poll);
        t.emitPrintOnly("f.poll_timeout=1\n");
        a.movz(X0, 3);
        a.bl("h_rt_exit");
        a.bind(got);
    }
    // The channel lock must have been released before the worker panicked:
    // is_closed acquires the lock (would hang forever otherwise).
    t.loadReg(X0, "g_ch");
    a.bl("h_rt_channel_is_closed");
    t.storeReg("g_r0", X0);
    a.movz(X0, 32);
    a.bl("h_rt_alloc");
    t.setNonzero("g_r2", X0);
    t.echo("f.after_panic_alive=1\n");
    t.outBool("f.channel_closed", "g_r0", true);
    t.outBool("f.alloc_nonzero", "g_r2", true);
    // join re-panics with the worker's message on the main thread.
    t.loadReg(X0, "g_h0");
    a.bl("h_rt_thread_join");
    a.movz(X0, 0);
    a.bl("h_rt_exit");
    a.ret();
    return t.expected;
}

// ---------------------------------------------------------------------------
// Scenario G: a legacy-module-style main-thread panic with a clobbered X20.
// The older runtime modules use X20 as a saved scratch register inside their
// bodies, so a panic raised in the middle sees an arbitrary X20 (e.g. -1).
// h_rt_panic must still recognise the main thread via TPIDR_EL0 == 0: write
// stderr and exit 101, not crash.
// ---------------------------------------------------------------------------
std::string buildScenarioG(Asm& a) {
    emitNativeRuntime(a);
    emitNativeThreadRuntime(a);
    addCommonGlobals(a);
    TB t(a);
    std::string msg = a.addString("legacy main panic");
    a.bind("_start");
    a.msrTpidrEl0(XZR);
    // Simulate h_rt_str_repeat(n = -1): X20 holds a scratch value, not a state.
    a.movImm(X20, 0xFFFFFFFFFFFFFFFFULL);
    a.movAbs(X0, msg);
    a.addi(X0, X0, 8);
    a.bl("h_rt_panic");
    a.movz(X0, 0);
    a.bl("h_rt_exit");
    a.ret();
    return t.expected;  // empty stdout
}

// ---------------------------------------------------------------------------
// Scenario I: six concurrent workers, each with an independent outcome:
//   A, B : direct h_rt_panic with distinct messages;
//   C    : panics inside the channel send helper (send on a closed channel);
//   D    : finishes normally after writing a result;
//   E    : clobbers X20 as scratch, then panics;
//   F    : clobbers X20 as scratch, then returns normally.
// join_capture must return each worker's own error pointer (0 for D/F), a
// second call returns 0, the process stays alive, and F's join completes even
// though the closure left X20 dirty (the child exit path uses TPIDR_EL0).
// ---------------------------------------------------------------------------
std::string buildScenarioI(Asm& a) {
    emitNativeRuntime(a);
    emitNativeThreadRuntime(a);
    addCommonGlobals(a);
    TB t(a);
    emitMakeClosure(a);
    std::string msgA = a.addString("boom-A");
    std::string msgB = a.addString("boom-B");
    std::string msgE = a.addString("boom-E");

    a.bind("wi_panic_a");
    a.movAbs(X0, msgA);
    a.addi(X0, X0, 8);
    a.bl("h_rt_panic");
    a.ret();

    a.bind("wi_panic_b");
    a.movAbs(X0, msgB);
    a.addi(X0, X0, 8);
    a.bl("h_rt_panic");
    a.ret();

    // cap0 = already-closed channel; the runtime send helper panics.
    a.bind("wi_send_closed");
    saveRegs(a, {});
    a.ldr(X0, X8, 0);
    a.movImm(X1, 1);
    a.movz(X2, 0);
    a.bl("h_rt_channel_send");
    restoreRegs(a, {});
    a.ret();

    // cap0 = dest address; *dest = 77; returns normally.
    a.bind("wi_normal_store");
    a.ldr(X9, X8, 0);
    a.movImm(X10, 77);
    a.str(X10, X9, 0);
    a.ret();

    // Clobber X20 with a legacy-style scratch value, then panic.
    a.bind("wi_clobber_panic");
    a.movImm(X20, 0xDEADBEEFULL);
    a.movAbs(X0, msgE);
    a.addi(X0, X0, 8);
    a.bl("h_rt_panic");
    a.ret();

    // Clobber X20, write 55 to *cap0, return normally.
    a.bind("wi_clobber_ret");
    a.movImm(X20, 0x12345678ULL);
    a.ldr(X9, X8, 0);
    a.movImm(X10, 55);
    a.str(X10, X9, 0);
    a.ret();

    a.bind("_start");
    a.msrTpidrEl0(XZR);
    a.bl("h_rt_channel_new");
    t.storeReg("g_ch", X0);
    t.loadReg(X0, "g_ch");
    a.bl("h_rt_channel_close");

    auto spawn0 = [&](const char* fn, const std::string& handleGlobal) {
        a.movAbs(X0, fn);
        a.movz(X1, 0);
        a.movz(X2, 0);
        a.movz(X3, 0);
        a.bl("t_make_closure");
        a.bl("h_rt_thread_spawn");
        t.storeReg(handleGlobal, X0);
    };
    spawn0("wi_panic_a", "g_h0");
    spawn0("wi_panic_b", "g_h1");
    // C: cap0 = closed channel.
    a.movAbs(X0, "wi_send_closed");
    t.loadReg(X1, "g_ch");
    a.movz(X2, 0);
    a.movz(X3, 0);
    a.bl("t_make_closure");
    a.bl("h_rt_thread_spawn");
    t.storeReg("g_h2", X0);
    // D: cap0 = &g_worker_result.
    a.movAbs(X0, "wi_normal_store");
    a.movAbs(X1, "g_worker_result");
    a.movz(X2, 0);
    a.movz(X3, 0);
    a.bl("t_make_closure");
    a.bl("h_rt_thread_spawn");
    t.storeReg("g_h3", X0);
    spawn0("wi_clobber_panic", "g_h4");
    // F: cap0 = &g_r4.
    a.movAbs(X0, "wi_clobber_ret");
    a.movAbs(X1, "g_r4");
    a.movz(X2, 0);
    a.movz(X3, 0);
    a.bl("t_make_closure");
    a.bl("h_rt_thread_spawn");
    t.storeReg("g_h5", X0);

    // A and B: direct panics with independent messages.
    t.loadReg(X0, "g_h0");
    a.bl("h_rt_thread_join_capture");
    t.storeReg("g_err", X0);
    t.loadReg(X0, "g_err");
    t.setNonzero("g_r0", X0);
    t.outBool("i.a.nonzero", "g_r0", true);
    t.loadReg(X0, "g_err");
    t.eqRegToDataPtr("g_r1", X0, msgA, false);
    t.outBool("i.a.matches", "g_r1", true);
    t.loadReg(X0, "g_h0");
    a.bl("h_rt_thread_join_capture");
    t.storeReg("g_r2", X0);
    t.outInt("i.a.second_call", "g_r2", 0);

    t.loadReg(X0, "g_h1");
    a.bl("h_rt_thread_join_capture");
    t.storeReg("g_err", X0);
    t.loadReg(X0, "g_err");
    t.setNonzero("g_r0", X0);
    t.outBool("i.b.nonzero", "g_r0", true);
    t.loadReg(X0, "g_err");
    t.eqRegToDataPtr("g_r1", X0, msgB, false);
    t.outBool("i.b.matches", "g_r1", true);
    t.loadReg(X0, "g_h1");
    a.bl("h_rt_thread_join_capture");
    t.storeReg("g_r2", X0);
    t.outInt("i.b.second_call", "g_r2", 0);

    // C: runtime helper panic inside a worker; message is its own string.
    t.loadReg(X0, "g_h2");
    a.bl("h_rt_thread_join_capture");
    t.storeReg("g_err", X0);
    t.loadReg(X0, "g_err");
    t.setNonzero("g_r0", X0);
    t.outBool("i.c.nonzero", "g_r0", true);
    t.outStr("i.c.message", "g_err", "send() on a closed channel");
    t.loadReg(X0, "g_h2");
    a.bl("h_rt_thread_join_capture");
    t.storeReg("g_r2", X0);
    t.outInt("i.c.second_call", "g_r2", 0);

    // D: normal worker -> join_capture returns 0 and the result is visible.
    t.loadReg(X0, "g_h3");
    a.bl("h_rt_thread_join_capture");
    t.storeReg("g_r2", X0);
    t.outInt("i.d.capture", "g_r2", 0);
    t.outInt("i.d.result", "g_worker_result", 77);

    // E: clobbered X20 must not prevent the worker panic from being captured.
    t.loadReg(X0, "g_h4");
    a.bl("h_rt_thread_join_capture");
    t.storeReg("g_err", X0);
    t.loadReg(X0, "g_err");
    t.setNonzero("g_r0", X0);
    t.outBool("i.e.nonzero", "g_r0", true);
    t.loadReg(X0, "g_err");
    t.eqRegToDataPtr("g_r1", X0, msgE, false);
    t.outBool("i.e.matches", "g_r1", true);
    t.loadReg(X0, "g_h4");
    a.bl("h_rt_thread_join_capture");
    t.storeReg("g_r2", X0);
    t.outInt("i.e.second_call", "g_r2", 0);

    // F: clobbered X20 then a normal return; join must still complete.
    t.loadReg(X0, "g_h5");
    a.bl("h_rt_thread_join");
    t.storeReg("g_r2", X0);
    t.outInt("i.f.join_ret", "g_r2", 0);
    t.outInt("i.f.result", "g_r4", 55);
    t.echo("i.alive=1\n");
    a.mrsTpidrEl0(X10);
    t.storeReg("g_r3", X10);
    t.outInt("i.tls_main", "g_r3", 0);
    a.movz(X0, 0);
    a.bl("h_rt_exit");
    a.ret();
    return t.expected;
}

// ---------------------------------------------------------------------------
// C++ side: encoding / label checks, ELF writer and runner.
// ---------------------------------------------------------------------------

// Encodings of the atomic / memory-ordering instructions added to arm64.*.
// Constants taken from GNU as (binutils 2.44) disassembly on AArch64.
bool checkAtomicEncodings(std::string& diag) {
    Asm a;
    a.ldaxr(X13, X19);       // ldaxr x13, [x19]
    a.stlxr(X11, X12, X13);  // stlxr w11, x12, [x13]
    a.ldxr(X0, X1);          // ldxr  x0, [x1]
    a.stxr(X2, X0, X1);      // stxr  w2, x0, [x1]
    a.ldar(X9, X19);         // ldar  x9, [x19]
    a.stlr(X11, X10);        // stlr  x11, [x10]
    a.dmbIsh();              // dmb ish
    a.dmbSy();               // dmb sy
    a.dmbLd();               // dmb ld
    a.dmbSt();               // dmb st
    a.clrex();               // clrex
    a.yield();               // yield
    a.mrsTpidrEl0(X9);       // mrs x9, tpidr_el0
    a.msrTpidrEl0(X9);       // msr tpidr_el0, x9
    a.msrTpidrEl0(XZR);      // msr tpidr_el0, xzr
    const uint32_t expected[] = {
        0xC85FFE6Du, 0xC80BFDACu, 0xC85F7C20u, 0xC8027C20u, 0xC8DFFE69u,
        0xC89FFD4Bu, 0xD5033BBFu, 0xD5033FBFu, 0xD5033DBFu, 0xD5033EBFu,
        0xD5033F5Fu, 0xD503203Fu, 0xD53BD049u, 0xD51BD049u, 0xD51BD05Fu,
    };
    if (a.code.size() != sizeof(expected) / sizeof(expected[0])) {
        diag = "unexpected instruction count";
        return false;
    }
    for (size_t i = 0; i < a.code.size(); ++i) {
        if (a.code[i] != expected[i]) {
            char buf[160];
            std::snprintf(buf, sizeof(buf), "insn %zu: got 0x%08X expected 0x%08X", i,
                          a.code[i], expected[i]);
            diag = buf;
            return false;
        }
    }
    return true;
}

bool checkRuntimeLabels(std::string& diag) {
    Asm a;
    emitNativeRuntime(a);
    emitNativeThreadRuntime(a);
    emitNativeStart(a);
    const char* codeLabels[] = {
        "h_rt_thread_spawn", "h_rt_thread_join", "h_rt_thread_join_capture",
        "h_rt_channel_new", "h_rt_channel_send", "h_rt_channel_recv",
        "h_rt_channel_try_recv", "h_rt_channel_close", "h_rt_channel_is_closed",
        "h_rt_channel_is_empty",
        // base runtime labels still emitted
        "h_rt_alloc", "h_rt_realloc", "h_rt_panic", "h_rt_exit", "_start",
    };
    for (const char* l : codeLabels) {
        if (a.codeLabels.find(l) == a.codeLabels.end()) {
            diag = std::string("missing code label ") + l;
            return false;
        }
    }
    if (a.dataLabels.find(H_RT_ALLOC_LOCK) == a.dataLabels.end()) {
        diag = "missing alloc lock global";
        return false;
    }
    return true;
}

bool writeElfFile(Asm& a, const std::string& path) {
    Asm::Image img = a.buildElf("_start");
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(img.bytes.data()),
            static_cast<std::streamsize>(img.bytes.size()));
    if (!f) return false;
    f.close();
    return ::chmod(path.c_str(), 0755) == 0;
}

bool readFile(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

struct RunResult {
    int exitCode = -1;
    int termSig = 0;
    bool timeout = false;
    bool spawnError = false;
    std::string out;
    std::string err;
};

// Run the ELF with stdout/stderr redirected to temp files and a wall-clock
// timeout (so a lost-wakeup deadlock fails the test instead of hanging it).
RunResult runElf(const std::string& path, int timeoutSec) {
    RunResult r;
    std::string outPath = path + ".stdout";
    std::string errPath = path + ".stderr";
    ::unlink(outPath.c_str());
    ::unlink(errPath.c_str());
    pid_t pid = ::fork();
    if (pid < 0) {
        r.spawnError = true;
        return r;
    }
    if (pid == 0) {
        int ofd = ::open(outPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        int efd = ::open(errPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (ofd < 0 || efd < 0) ::_exit(127);
        if (::dup2(ofd, 1) < 0 || ::dup2(efd, 2) < 0) ::_exit(127);
        ::close(ofd);
        ::close(efd);
        char* argv[] = {const_cast<char*>(path.c_str()), nullptr};
        ::execv(path.c_str(), argv);
        ::_exit(127);
    }
    int status = 0;
    bool done = false;
    const int polls = timeoutSec * 100;
    for (int i = 0; i < polls; ++i) {
        pid_t w = ::waitpid(pid, &status, WNOHANG);
        if (w == pid) {
            done = true;
            break;
        }
        if (w < 0) break;
        struct timespec ts;
        ts.tv_sec = 0;
        ts.tv_nsec = 10 * 1000 * 1000;
        ::nanosleep(&ts, nullptr);
    }
    if (!done) {
        ::kill(pid, SIGKILL);
        ::waitpid(pid, &status, 0);
        r.timeout = true;
    } else if (WIFSIGNALED(status)) {
        r.termSig = WTERMSIG(status);
    } else if (WIFEXITED(status)) {
        r.exitCode = WEXITSTATUS(status);
    }
    readFile(outPath, r.out);
    readFile(errPath, r.err);
    ::unlink(outPath.c_str());
    ::unlink(errPath.c_str());
    return r;
}

void reportDiff(const std::string& expected, const std::string& actual) {
    size_t ePos = 0, aPos = 0;
    int line = 1;
    while (ePos < expected.size() && aPos < actual.size()) {
        size_t eEnd = expected.find('\n', ePos);
        size_t aEnd = actual.find('\n', aPos);
        std::string eLine =
            expected.substr(ePos, eEnd == std::string::npos ? std::string::npos : eEnd - ePos);
        std::string aLine =
            actual.substr(aPos, aEnd == std::string::npos ? std::string::npos : aEnd - aPos);
        if (eLine != aLine) {
            std::cout << "first stdout mismatch at line " << line << ":\n";
            std::cout << "  expected: " << eLine << "\n";
            std::cout << "  actual:   " << aLine << "\n";
            return;
        }
        ePos = (eEnd == std::string::npos) ? expected.size() : eEnd + 1;
        aPos = (aEnd == std::string::npos) ? actual.size() : aEnd + 1;
        ++line;
    }
    std::cout << "stdout length differs: expected " << expected.size() << " bytes, actual "
              << actual.size() << " bytes (first " << line - 1 << " lines match)\n";
}

template <class BuildFn>
bool runScenario(const std::string& name, int expectedExit, const std::string& errSubstr,
                 bool expectEmptyErr, bool dump, BuildFn build) {
    Asm a;
    std::string expected;
    try {
        expected = build(a);
    } catch (const std::exception& e) {
        std::cout << "FAIL: scenario " << name << ": build error: " << e.what() << "\n";
        return false;
    }
    std::string path =
        "/tmp/rt_thread_test_elf_" + std::to_string(static_cast<long>(::getpid())) + "_" + name;
    if (!writeElfFile(a, path)) {
        std::cout << "FAIL: scenario " << name << ": cannot write ELF " << path << "\n";
        return false;
    }
    RunResult r = runElf(path, 20);
    ::unlink(path.c_str());
    bool ok = true;
    std::string why;
    if (r.spawnError) {
        ok = false;
        why += "  fork/exec failed\n";
    }
    if (r.timeout) {
        ok = false;
        why += "  timeout: killed after 20s (deadlock / lost wakeup?)\n";
    }
    if (!r.timeout && r.termSig != 0) {
        ok = false;
        why += "  terminated by signal " + std::to_string(r.termSig) + "\n";
    }
    if (!r.timeout && r.termSig == 0 && r.exitCode != expectedExit) {
        ok = false;
        why += "  exit=" + std::to_string(r.exitCode) + " expected=" + std::to_string(expectedExit) +
               "\n";
    }
    if (r.out != expected) {
        ok = false;
        why += "  stdout mismatch: expected " + std::to_string(expected.size()) + " bytes, got " +
               std::to_string(r.out.size()) + " bytes\n";
    }
    if (expectEmptyErr) {
        if (!r.err.empty()) {
            ok = false;
            why += "  unexpected stderr: " + r.err + "\n";
        }
    } else {
        if (r.err.find(errSubstr) == std::string::npos) {
            ok = false;
            why += "  stderr missing '" + errSubstr + "', got: " + r.err + "\n";
        }
        size_t count = 0;
        size_t pos = 0;
        while ((pos = r.err.find("panic:", pos)) != std::string::npos) {
            ++count;
            pos += 6;
        }
        if (count != 1) {
            ok = false;
            why += "  expected exactly one 'panic:' on stderr, got " + std::to_string(count) + "\n";
        }
    }
    if (!ok) {
        std::cout << "FAIL: scenario " << name << "\n" << why;
        if (r.out != expected) reportDiff(expected, r.out);
        if (!r.err.empty()) std::cout << "  stderr was: " << r.err;
    } else {
        std::cout << "PASS: scenario " << name << " (exit " << expectedExit << ", "
                  << expected.size() << " stdout bytes)\n";
    }
    if (dump) {
        std::cout << "----- " << name << " stdout (" << r.out.size() << " bytes) -----\n"
                  << r.out << "----- " << name << " stderr (" << r.err.size() << " bytes) -----\n"
                  << r.err << "----- end -----\n";
    }
    return ok;
}

}  // namespace

int main(int argc, char** argv) {
    const bool dump = (argc > 1 && std::strcmp(argv[1], "--dump") == 0);
    bool ok = true;
    std::string diag;
    if (!checkAtomicEncodings(diag)) {
        std::cout << "FAIL: atomics encodings: " << diag << "\n";
        ok = false;
    } else {
        std::cout << "PASS: atomics/memory-order encodings match GNU as\n";
    }
    if (!checkRuntimeLabels(diag)) {
        std::cout << "FAIL: runtime labels: " << diag << "\n";
        ok = false;
    } else {
        std::cout << "PASS: runtime labels present (thread + channel + base)\n";
    }

    ok = runScenario("A_basic", 0, "", true, dump, buildScenarioA) && ok;
    ok = runScenario("B_thread_panic_join", 101, "panic: thread boom", false, dump,
                     buildScenarioB) &&
         ok;
    ok = runScenario("B2_join_capture", 0, "", true, dump, buildScenarioB2) && ok;
    ok = runScenario("C_send_closed_panic", 101, "panic: send() on a closed channel", false,
                     dump, buildScenarioC) &&
         ok;
    ok = runScenario("D_recv_closed_empty_panic", 101,
                     "panic: recv() on a closed empty channel", false, dump, buildScenarioD) &&
         ok;
    ok = runScenario("F_worker_send_closed_panic", 101, "panic: send() on a closed channel",
                     false, dump, buildScenarioF) &&
         ok;
    ok = runScenario("G_legacy_clobbered_x20_main_panic", 101, "panic: legacy main panic", false,
                     dump, buildScenarioG) &&
         ok;
    ok = runScenario("I_multi_worker_panics", 0, "", true, dump, buildScenarioI) && ok;

    if (ok) {
        std::cout << "PASS: rt_thread_test\n";
    } else {
        std::cout << "FAIL: rt_thread_test\n";
    }
    return ok ? 0 : 1;
}
