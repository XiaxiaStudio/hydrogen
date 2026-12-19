#include "native_runtime.hpp"

#include "native_rt_thread.hpp"

namespace {

using namespace a64;

// Save/restore a list of registers on the stack (16-byte aligned before/after).
void saveRegs(Asm& a, const std::vector<int>& regs) {
    a.stpPre(X29, X30, SP, -16);
    size_t bytes = regs.size() * 8;
    bytes = (bytes + 15) / 16 * 16;
    a.subi(SP, SP, static_cast<uint32_t>(bytes));
    for (size_t i = 0; i < regs.size(); ++i) {
        a.str(regs[i], SP, static_cast<uint32_t>(i * 8));
    }
}

void restoreRegs(Asm& a, const std::vector<int>& regs) {
    size_t bytes = regs.size() * 8;
    bytes = (bytes + 15) / 16 * 16;
    for (size_t i = 0; i < regs.size(); ++i) {
        a.ldr(regs[i], SP, static_cast<uint32_t>(i * 8));
    }
    a.addi(SP, SP, static_cast<uint32_t>(bytes));
    a.ldpPost(X29, X30, SP, 16);
}

// dst[0..len) = src[0..len), copying 8 bytes per load/store with a 32-byte
// unrolled main loop and byte tails for non-multiple-of-8 lengths.
// Clobbers only x9-x15; srcReg, dstReg and lenReg are preserved and must not
// be one of x9-x15.  Both buffers may have any alignment (AArch64 Linux
// permits unaligned LDR/STR), and zero length is a no-op.  All callers copy
// into freshly allocated (non-overlapping) memory: h_rt_realloc's new block,
// h_rt_str_concat's result and array clone/slice buffers; this is not a
// memmove (overlapping forward copies are not supported).
void emitWordCopy(Asm& a, int srcReg, int dstReg, int lenReg) {
    std::string loop32 = a.newLabel("wc32");
    std::string loop8 = a.newLabel("wc8");
    std::string tail = a.newLabel("wctail");
    std::string tloop = a.newLabel("wctloop");
    std::string done = a.newLabel("wcdone");
    a.mov(X9, srcReg);
    a.mov(X10, dstReg);
    a.mov(X11, lenReg);
    a.bind(loop32);
    a.cmpi(X11, 32);
    a.bcond(CC, loop8);
    a.ldr(X12, X9, 0);
    a.ldr(X13, X9, 8);
    a.ldr(X14, X9, 16);
    a.ldr(X15, X9, 24);
    a.str(X12, X10, 0);
    a.str(X13, X10, 8);
    a.str(X14, X10, 16);
    a.str(X15, X10, 24);
    a.addi(X9, X9, 32);
    a.addi(X10, X10, 32);
    a.subi(X11, X11, 32);
    a.b(loop32);
    a.bind(loop8);
    a.cmpi(X11, 8);
    a.bcond(CC, tail);
    a.ldr(X12, X9, 0);
    a.str(X12, X10, 0);
    a.addi(X9, X9, 8);
    a.addi(X10, X10, 8);
    a.subi(X11, X11, 8);
    a.b(loop8);
    a.bind(tail);
    a.cbz(X11, done);
    a.bind(tloop);
    a.ldrb(X12, X9, 0);
    a.strb(X12, X10, 0);
    a.addi(X9, X9, 1);
    a.addi(X10, X10, 1);
    a.subi(X11, X11, 1);
    a.cbnz(X11, tloop);
    a.bind(done);
}

}  // namespace

NativeRuntime emitNativeRuntime(Asm& a) {
    NativeRuntime rt;
    rt.emptyStr = a.addString("");
    rt.trueStr = a.addString("true");
    rt.falseStr = a.addString("false");
    rt.msgDiv0 = a.addString("division by zero");
    rt.msgMod0 = a.addString("modulo by zero");
    rt.msgOob = a.addString("array index out of bounds");
    rt.msgShift = a.addString("shift count out of range (expected 0..63)");
    rt.msgAssert = a.addString("assertion failed");
    rt.msgOom = a.addString("out of memory");
    rt.msgInvalidInt = a.addString("invalid Int string");
    rt.msgFilled = a.addString("filled_array count must be non-negative");
    std::string panicPrefix = a.addString("panic: ");
    std::string panicNl = a.addString("\n");
    a.addGlobal("h_argc", 0);
    a.addGlobal("h_argv", 0);
    a.addGlobal("h_heap_ptr", 0);
    a.addGlobal("h_heap_end", 0);
    // Global allocator spinlock shared with the thread runtime (h_rt_alloc and
    // the thread module's channel/spawn paths both allocate concurrently).
    a.addGlobal(H_RT_ALLOC_LOCK, 0);

    auto strPtr = [&](int reg, const std::string& headerLabel) {
        a.movAbs(reg, headerLabel);
        a.addi(reg, reg, 8);
    };

    // h_rt_write(fd=x0, buf=x1, len=x2)
    {
        a.bind("h_rt_write");
        std::string loop = a.newLabel("wr_loop");
        std::string done = a.newLabel("wr_done");
        a.mov(X9, X0);
        a.mov(X10, X1);
        a.mov(X11, X2);
        a.bind(loop);
        a.cbz(X11, done);
        a.mov(X0, X9);
        a.mov(X1, X10);
        a.mov(X2, X11);
        a.movz(X8, 64);
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LE, done);
        a.add(X10, X10, X0);
        a.sub(X11, X11, X0);
        a.b(loop);
        a.bind(done);
        a.ret();
    }

    // h_rt_exit(code=x0)
    {
        a.bind("h_rt_exit");
        a.movz(X8, 94);  // exit_group
        a.svc(0);
        a.ret();
    }

    // h_rt_panic(msg=x0)
    // Thread-aware via TPIDR_EL0 (the user thread pointer register):
    //   * X16 = TPIDR_EL0 == 0  -> main thread: original behaviour, write
    //     "panic: <msg>\n" to stderr and exit_group(101).
    //   * X16 != 0              -> worker thread: state = X16; store the message
    //     data pointer in state->error, publish done=1, futex-wake joiners and
    //     terminate only this thread with exit(93) (never exit_group). The
    //     process keeps running; a later join()/join_capture() observes the
    //     error (join re-panics on the joining thread).
    // TPIDR_EL0 is per-thread kernel context state: spawn(2) installs it with
    // clone(CLONE_SETTLS) and emitNativeStart clears it for the main thread.
    // The worker path takes no locks and uses no heap, and this routine only
    // touches caller-saved registers (X0-X17) so X19-X30 and SP are preserved.
    {
        a.bind("h_rt_panic");
        std::string worker = a.newLabel("panic_worker");
        std::string workerHalt = a.newLabel("panic_worker_halt");
        a.mrsTpidrEl0(X16);
        a.cbnz(X16, worker);
        // ---- main-thread panic: stderr + exit_group(101) ------------------
        saveRegs(a, {X19});
        a.mov(X19, X0);
        a.movz(X0, 2);
        strPtr(X1, panicPrefix);
        a.movz(X2, 7);
        a.bl("h_rt_write");
        a.ldur(X2, X19, -8);
        a.mov(X1, X19);
        a.movz(X0, 2);
        a.bl("h_rt_write");
        a.movz(X0, 2);
        strPtr(X1, panicNl);
        a.movz(X2, 1);
        a.bl("h_rt_write");
        a.movz(X0, 101);
        a.bl("h_rt_exit");
        restoreRegs(a, {X19});
        a.ret();
        // ---- worker-thread panic: X16 = ThreadState*, no locks/heap ------
        a.bind(worker);
        a.str(X0, X16, H_TS_ERROR);  // error = H string data pointer
        a.dmbIsh();                  // publish error before done
        a.movz(X1, 1);
        a.addi(X17, X16, H_TS_DONE);
        a.stlr(X1, X17);             // done = 1, release (futex word)
        a.addi(X0, X16, H_TS_DONE);
        a.movz(X1, 1);  // FUTEX_WAKE
        a.movImm(X2, 0x7FFFFFFFULL);
        a.movz(X3, 0);
        a.movz(X4, 0);
        a.movz(X5, 0);
        a.movz(X8, 98);  // futex
        a.svc(0);
        a.movz(X0, 0);
        a.movz(X8, 93);  // exit_thread: only the calling thread ends
        a.svc(0);
        a.bind(workerHalt);
        a.b(workerHalt);
    }

    // h_rt_print_int(x0 = int64)
    {
        a.bind("h_rt_print_int");
        a.stpPre(X29, X30, SP, -16);
        a.subi(SP, SP, 64);
        a.str(X19, SP, 32);
        a.str(X20, SP, 40);
        a.str(X21, SP, 48);
        a.mov(X19, X0);
        a.addi(X20, SP, 32);  // end of backwards digit buffer
        a.movz(X21, 0);
        std::string pos = a.newLabel("pi_pos");
        std::string dloop = a.newLabel("pi_loop");
        std::string noSign = a.newLabel("pi_nosign");
        a.cmpi(X19, 0);
        a.bcond(GE, pos);
        a.movz(X21, 1);
        a.neg(X19, X19);
        a.bind(pos);
        a.movz(X9, 10);
        a.bind(dloop);
        a.udiv(X10, X19, X9);
        a.msub(X11, X10, X9, X19);
        a.addi(X11, X11, 48);
        a.subi(X20, X20, 1);
        a.strb(X11, X20, 0);
        a.mov(X19, X10);
        a.cbnz(X19, dloop);
        a.cbz(X21, noSign);
        a.subi(X20, X20, 1);
        a.movz(X11, 45);
        a.strb(X11, X20, 0);
        a.bind(noSign);
        a.addi(X2, SP, 32);
        a.sub(X2, X2, X20);
        a.mov(X1, X20);
        a.movz(X0, 1);
        a.bl("h_rt_write");
        a.ldr(X19, SP, 32);
        a.ldr(X20, SP, 40);
        a.ldr(X21, SP, 48);
        a.addi(SP, SP, 64);
        a.ldpPost(X29, X30, SP, 16);
        a.ret();
    }

    // h_rt_print_str(x0 = char*)
    {
        a.bind("h_rt_print_str");
        a.ldur(X2, X0, -8);
        a.mov(X1, X0);
        a.movz(X0, 1);
        a.b("h_rt_write");
    }

    // h_rt_print_bool(x0 = 0/1)
    {
        a.bind("h_rt_print_bool");
        std::string isFalse = a.newLabel("pb_false");
        std::string go = a.newLabel("pb_go");
        a.cbz(X0, isFalse);
        strPtr(X1, rt.trueStr);
        a.movz(X2, 4);
        a.b(go);
        a.bind(isFalse);
        strPtr(X1, rt.falseStr);
        a.movz(X2, 5);
        a.bind(go);
        a.movz(X0, 1);
        a.b("h_rt_write");
    }

    // h_rt_str_len(x0 = ptr) -> x0
    {
        a.bind("h_rt_str_len");
        a.ldur(X0, X0, -8);
        a.ret();
    }

    // h_rt_bool_to_str(x0 = 0/1) -> ptr
    {
        a.bind("h_rt_bool_to_str");
        std::string isFalse = a.newLabel("bts_false");
        a.cbz(X0, isFalse);
        strPtr(X0, rt.trueStr);
        a.ret();
        a.bind(isFalse);
        strPtr(X0, rt.falseStr);
        a.ret();
    }

    // h_rt_panic_oob(): panic("array index out of bounds"). Out-of-line target
    // for array bounds checks so hot generated loops can branch directly to a
    // cold helper instead of jumping over an inline panic block.
    {
        a.bind("h_rt_panic_oob");
        a.movAbs(X0, rt.msgOob);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
    }

    // h_rt_str_eq(x0, x1) -> 0/1
    {
        a.bind("h_rt_str_eq");
        std::string ne = a.newLabel("eq_ne");
        std::string eq = a.newLabel("eq_eq");
        std::string loop32 = a.newLabel("eq_loop32");
        std::string loop8 = a.newLabel("eq_loop8");
        std::string tail = a.newLabel("eq_tail");
        std::string tloop = a.newLabel("eq_tloop");
        a.ldur(X2, X0, -8);
        a.ldur(X3, X1, -8);
        a.cmp(X2, X3);
        a.bcond(NE, ne);
        a.mov(X4, X0);  // p
        a.mov(X5, X1);  // q
        a.mov(X6, X2);  // remaining bytes
        a.bind(loop32);
        a.cmpi(X6, 32);
        a.bcond(CC, loop8);
        a.ldr(X7, X4, 0);
        a.ldr(X8, X5, 0);
        a.cmp(X7, X8);
        a.bcond(NE, ne);
        a.ldr(X7, X4, 8);
        a.ldr(X8, X5, 8);
        a.cmp(X7, X8);
        a.bcond(NE, ne);
        a.ldr(X7, X4, 16);
        a.ldr(X8, X5, 16);
        a.cmp(X7, X8);
        a.bcond(NE, ne);
        a.ldr(X7, X4, 24);
        a.ldr(X8, X5, 24);
        a.cmp(X7, X8);
        a.bcond(NE, ne);
        a.addi(X4, X4, 32);
        a.addi(X5, X5, 32);
        a.subi(X6, X6, 32);
        a.b(loop32);
        a.bind(loop8);
        a.cmpi(X6, 8);
        a.bcond(CC, tail);
        a.ldr(X7, X4, 0);
        a.ldr(X8, X5, 0);
        a.cmp(X7, X8);
        a.bcond(NE, ne);
        a.addi(X4, X4, 8);
        a.addi(X5, X5, 8);
        a.subi(X6, X6, 8);
        a.b(loop8);
        a.bind(tail);
        a.cbz(X6, eq);
        a.bind(tloop);
        a.ldrb(X7, X4, 0);
        a.ldrb(X8, X5, 0);
        a.cmp(X7, X8);
        a.bcond(NE, ne);
        a.addi(X4, X4, 1);
        a.addi(X5, X5, 1);
        a.subi(X6, X6, 1);
        a.cbnz(X6, tloop);
        a.bind(eq);
        a.movz(X0, 1);
        a.ret();
        a.bind(ne);
        a.movz(X0, 0);
        a.ret();
    }

    // h_rt_str_cmp(x0, x1) -> -1/0/1
    {
        a.bind("h_rt_str_cmp");
        std::string lt = a.newLabel("cmp_lt");
        std::string gt = a.newLabel("cmp_gt");
        std::string loop8 = a.newLabel("cmp_loop8");
        std::string tail = a.newLabel("cmp_tail");
        std::string tloop = a.newLabel("cmp_tloop");
        std::string diff8 = a.newLabel("cmp_diff8");
        std::string dloop = a.newLabel("cmp_dloop");
        std::string cmpbytes = a.newLabel("cmp_bytes");
        std::string done = a.newLabel("cmp_done");
        a.ldur(X2, X0, -8);  // lenA (kept for the length tie-break)
        a.ldur(X3, X1, -8);  // lenB
        a.cmp(X2, X3);
        a.csel(X9, X2, X3, LS);  // min len
        a.mov(X4, X0);  // p
        a.mov(X5, X1);  // q
        a.mov(X6, X9);  // remaining bytes
        a.bind(loop8);
        a.cmpi(X6, 8);
        a.bcond(CC, tail);
        a.ldr(X7, X4, 0);
        a.ldr(X8, X5, 0);
        a.cmp(X7, X8);
        a.bcond(NE, diff8);
        a.addi(X4, X4, 8);
        a.addi(X5, X5, 8);
        a.subi(X6, X6, 8);
        a.b(loop8);
        // The 8-byte words differ: find and compare the first differing byte.
        a.bind(diff8);
        a.bind(dloop);
        a.ldrb(X10, X4, 0);
        a.ldrb(X11, X5, 0);
        a.cmp(X10, X11);
        a.bcond(NE, cmpbytes);
        a.addi(X4, X4, 1);
        a.addi(X5, X5, 1);
        a.b(dloop);
        a.bind(tail);
        a.cbz(X6, done);
        a.bind(tloop);
        a.ldrb(X10, X4, 0);
        a.ldrb(X11, X5, 0);
        a.cmp(X10, X11);
        a.bcond(NE, cmpbytes);
        a.addi(X4, X4, 1);
        a.addi(X5, X5, 1);
        a.subi(X6, X6, 1);
        a.cbnz(X6, tloop);
        a.bind(done);
        a.cmp(X2, X3);
        a.bcond(LT, lt);
        a.bcond(GT, gt);
        a.movz(X0, 0);
        a.ret();
        a.bind(cmpbytes);
        a.cmp(X10, X11);
        a.bcond(CC, lt);
        a.bcond(HI, gt);
        a.movz(X0, 0);
        a.ret();
        a.bind(lt);
        a.movImm(X0, static_cast<uint64_t>(-1));
        a.ret();
        a.bind(gt);
        a.movz(X0, 1);
        a.ret();
    }

    // h_rt_str_to_int(x0 = string ptr) -> x0 int64; panics on invalid input
    {
        a.bind("h_rt_str_to_int");
        saveRegs(a, {X19, X20, X21, X22, X23});
        a.mov(X19, X0);
        a.ldur(X20, X19, -8);
        a.movz(X21, 0);
        std::string skipLoop = a.newLabel("stoi_skip");
        std::string skipDone = a.newLabel("stoi_skipdone");
        std::string invalid = a.newLabel("stoi_invalid");
        std::string checkMinus = a.newLabel("stoi_minus");
        std::string afterSign = a.newLabel("stoi_aftersign");
        std::string digLoop = a.newLabel("stoi_dig");
        std::string digDone = a.newLabel("stoi_digdone");
        std::string noNeg = a.newLabel("stoi_noneg");
        a.bind(skipLoop);
        a.cmp(X21, X20);
        a.bcond(GE, invalid);
        a.add(X9, X19, X21);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 32);
        a.bcond(NE, skipDone);
        a.addi(X21, X21, 1);
        a.b(skipLoop);
        a.bind(skipDone);
        a.movz(X22, 0);
        a.cmpi(X10, 45);
        a.bcond(EQ, checkMinus);
        a.cmpi(X10, 43);
        a.bcond(NE, afterSign);
        a.addi(X21, X21, 1);
        a.b(afterSign);
        a.bind(checkMinus);
        a.movz(X22, 1);
        a.addi(X21, X21, 1);
        a.bind(afterSign);
        a.movz(X23, 0);
        a.movz(X11, 0);
        a.bind(digLoop);
        a.cmp(X21, X20);
        a.bcond(GE, digDone);
        a.add(X9, X19, X21);
        a.ldrb(X10, X9, 0);
        a.subi(X10, X10, 48);
        a.cmpi(X10, 9);
        a.bcond(HI, digDone);
        a.movz(X12, 10);
        a.mul(X23, X23, X12);
        a.add(X23, X23, X10);
        a.addi(X11, X11, 1);
        a.addi(X21, X21, 1);
        a.b(digLoop);
        a.bind(digDone);
        a.cbz(X11, invalid);
        a.cmp(X21, X20);
        a.bcond(NE, invalid);
        a.cbz(X22, noNeg);
        a.neg(X23, X23);
        a.bind(noNeg);
        a.mov(X0, X23);
        restoreRegs(a, {X19, X20, X21, X22, X23});
        a.ret();
        a.bind(invalid);
        a.movAbs(X0, rt.msgInvalidInt);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
    }

    // h_rt_alloc(x0 = size) -> x0; bump allocator backed by mmap.
    // Layout: chunk header 16 bytes; total at [chunk+8]; user ptr = chunk+16.
    // Thread-safe: the whole bump/region-expansion sequence is protected by a
    // global test-and-test-and-set spinlock (ldaxr/stlxr acquire, stlr release)
    // so concurrent allocations from several threads never hand out the same
    // block. Only caller-saved registers are used (no saveRegs needed); the
    // OOM path releases the lock BEFORE panicking.
    {
        a.bind("h_rt_alloc");
        a.addi(X1, X0, 31);
        a.movz(X2, 4);
        a.lsrv(X1, X1, X2);
        a.lslv(X1, X1, X2);  // total = (size + 16 + 15) & ~15
        a.mov(X15, X1);       // keep total across the mmap syscall (X1 is length)
        // ---- acquire global alloc lock (X10 = lock address) --------------
        a.movAbs(X10, H_RT_ALLOC_LOCK);
        std::string lockTry = a.newLabel("alloc_lock_try");
        std::string lockBusy = a.newLabel("alloc_lock_busy");
        a.movz(X11, 1);
        a.bind(lockTry);
        a.ldaxr(X12, X10);
        a.cbnz(X12, lockBusy);
        a.stlxr(X13, X11, X10);
        a.cbnz(X13, lockTry);
        // ---- critical section --------------------------------------------
        // X10 still holds the lock address; no syscall has happened yet.
        a.movAbs(X2, "h_heap_ptr");
        a.ldr(X3, X2, 0);
        a.movAbs(X4, "h_heap_end");
        a.ldr(X5, X4, 0);
        a.add(X6, X3, X15);
        a.cmp(X6, X5);
        std::string have = a.newLabel("alloc_have");
        std::string oom = a.newLabel("alloc_oom");
        a.bcond(LS, have);
        // New region: max(total, 16 MB)
        a.movImm(X7, 16ULL * 1024 * 1024);
        a.cmp(X15, X7);
        a.csel(X7, X15, X7, HI);
        a.movz(X0, 0);
        a.mov(X1, X7);
        a.movz(X2, 3);      // PROT_READ | PROT_WRITE
        a.movz(X3, 0x22);   // MAP_PRIVATE | MAP_ANONYMOUS
        a.movImm(X4, 0xFFFFFFFFFFFFFFFFULL);
        a.movz(X5, 0);
        a.movz(X8, 222);    // mmap
        a.svc(0);
        a.movImm(X9, 0xFFFFFFFFFFFFF000ULL);
        a.cmp(X0, X9);
        a.bcond(CS, oom);
        a.mov(X3, X0);
        a.add(X5, X0, X7);
        a.movAbs(X2, "h_heap_ptr");
        a.str(X3, X2, 0);
        a.movAbs(X4, "h_heap_end");
        a.str(X5, X4, 0);
        a.add(X6, X3, X15);
        // The mmap syscall may clobber caller-saved registers: recompute the
        // lock address before releasing it on this (rare) expansion path.
        a.movAbs(X10, H_RT_ALLOC_LOCK);
        a.bind(have);
        a.str(X6, X2, 0);
        a.addi(X9, X3, 8);
        a.str(X15, X9, 0);   // store total at [ret-8]
        a.addi(X0, X3, 16);
        a.stlr(XZR, X10);    // release the alloc lock (store 0)
        a.ret();
        a.bind(lockBusy);
        a.clrex();
        a.yield();
        a.ldr(X12, X10, 0);
        a.cbnz(X12, lockBusy);
        a.b(lockTry);
        a.bind(oom);
        // Release the lock before panicking: a worker-thread panic exits the
        // thread, and other threads must not find the allocator locked forever.
        a.movAbs(X10, H_RT_ALLOC_LOCK);
        a.stlr(XZR, X10);
        a.movAbs(X0, rt.msgOom);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
    }

    // h_rt_realloc(x0 = old ptr, x1 = newsize) -> x0
    {
        a.bind("h_rt_realloc");
        std::string noOld = a.newLabel("re_noold");
        a.cbz(X0, noOld);
        saveRegs(a, {X19, X20, X21});
        a.mov(X19, X0);
        a.ldur(X21, X19, -8);  // old total
        a.mov(X0, X1);
        a.bl("h_rt_alloc");
        a.mov(X20, X0);        // new ptr (kept for the return value)
        a.ldur(X9, X20, -8);  // new total
        a.cmp(X21, X9);
        a.csel(X16, X21, X9, LS);  // min total
        a.subi(X16, X16, 16);      // bytes of payload to copy
        emitWordCopy(a, X19, X20, X16);
        a.mov(X0, X20);
        restoreRegs(a, {X19, X20, X21});
        a.ret();
        a.bind(noOld);
        a.mov(X0, X1);
        a.b("h_rt_alloc");
    }

    // h_rt_i64_to_str(x0) -> string ptr
    {
        a.bind("h_rt_i64_to_str");
        a.stpPre(X29, X30, SP, -16);
        a.subi(SP, SP, 64);
        a.str(X19, SP, 32);
        a.str(X20, SP, 40);
        a.str(X21, SP, 48);
        a.mov(X19, X0);
        a.addi(X20, SP, 32);
        a.movz(X21, 0);
        std::string pos = a.newLabel("i2s_pos");
        std::string dloop = a.newLabel("i2s_loop");
        std::string noSign = a.newLabel("i2s_nosign");
        std::string copyLoop = a.newLabel("i2s_copy");
        std::string copyDone = a.newLabel("i2s_copydone");
        a.cmpi(X19, 0);
        a.bcond(GE, pos);
        a.movz(X21, 1);
        a.neg(X19, X19);
        a.bind(pos);
        a.movz(X9, 10);
        a.bind(dloop);
        a.udiv(X10, X19, X9);
        a.msub(X11, X10, X9, X19);
        a.addi(X11, X11, 48);
        a.subi(X20, X20, 1);
        a.strb(X11, X20, 0);
        a.mov(X19, X10);
        a.cbnz(X19, dloop);
        a.cbz(X21, noSign);
        a.subi(X20, X20, 1);
        a.movz(X11, 45);
        a.strb(X11, X20, 0);
        a.bind(noSign);
        a.addi(X11, SP, 32);
        a.sub(X11, X11, X20);  // len
        a.mov(X19, X11);
        a.addi(X0, X11, 8);
        a.bl("h_rt_alloc");
        a.mov(X21, X0);
        a.str(X19, X21, 0);
        a.addi(X9, X21, 8);
        a.movz(X10, 0);
        a.bind(copyLoop);
        a.cmp(X10, X19);
        a.bcond(GE, copyDone);
        a.add(X11, X20, X10);
        a.ldrb(X12, X11, 0);
        a.add(X13, X9, X10);
        a.strb(X12, X13, 0);
        a.addi(X10, X10, 1);
        a.b(copyLoop);
        a.bind(copyDone);
        a.addi(X0, X21, 8);
        a.ldr(X19, SP, 32);
        a.ldr(X20, SP, 40);
        a.ldr(X21, SP, 48);
        a.addi(SP, SP, 64);
        a.ldpPost(X29, X30, SP, 16);
        a.ret();
    }

    // h_rt_str_concat(x0 = a, x1 = b) -> new string
    {
        a.bind("h_rt_str_concat");
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.ldur(X21, X19, -8);
        a.ldur(X22, X20, -8);
        a.add(X23, X21, X22);  // total length
        a.addi(X0, X23, 8);
        a.bl("h_rt_alloc");
        a.mov(X24, X0);
        a.str(X23, X24, 0);
        a.addi(X25, X24, 8);  // destination data pointer
        emitWordCopy(a, X19, X25, X21);
        a.add(X26, X25, X21);  // second destination = data + len(a)
        emitWordCopy(a, X20, X26, X22);
        a.mov(X0, X25);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26});
        a.ret();
    }

    // h_rt_arr_new(x0 = capacity) -> array ptr; layout: [0]=len, [8]=cap, [16..]=data
    {
        a.bind("h_rt_arr_new");
        saveRegs(a, {X19});
        a.mov(X19, X0);
        a.movz(X1, 8);
        a.mul(X0, X19, X1);
        a.addi(X0, X0, 16);
        a.bl("h_rt_alloc");
        a.movz(X1, 0);
        a.str(X1, X0, 0);
        a.str(X19, X0, 8);
        restoreRegs(a, {X19});
        a.ret();
    }

    // h_rt_arr_push(x0 = arr, x1 = value bits) -> arr
    {
        a.bind("h_rt_arr_push");
        // Fast path: len < cap, no call and no callee-saved registers touched.
        std::string slow = a.newLabel("push_slow");
        a.ldr(X2, X0, 0);  // len
        a.ldr(X3, X0, 8);  // cap
        a.cmp(X2, X3);
        a.bcond(CS, slow);  // len >= cap (normally len == cap) -> grow
        a.addi(X9, X0, 16);
        a.strReg(X1, X9, X2);
        a.addi(X2, X2, 1);
        a.str(X2, X0, 0);
        a.ret();
        a.bind(slow);
        saveRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.ldr(X21, X19, 0);  // len (== cap here)
        a.ldr(X22, X19, 8);  // cap
        std::string capZero = a.newLabel("push_capzero");
        std::string capSet = a.newLabel("push_capset");
        a.cbz(X22, capZero);
        a.add(X22, X22, X22);  // cap * 2
        a.b(capSet);
        a.bind(capZero);
        a.movz(X22, 4);
        a.bind(capSet);
        a.movz(X0, 8);
        a.mul(X1, X22, X0);
        a.addi(X1, X1, 16);
        a.mov(X0, X19);
        a.bl("h_rt_realloc");
        a.mov(X19, X0);
        a.str(X22, X19, 8);
        a.addi(X9, X19, 16);
        a.strReg(X20, X9, X21);
        a.addi(X21, X21, 1);
        a.str(X21, X19, 0);
        a.mov(X0, X19);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // h_rt_arr_filled(x0 = value bits, x1 = n) -> array
    {
        a.bind("h_rt_arr_filled");
        saveRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);
        a.mov(X20, X1);
        std::string ok = a.newLabel("fill_ok");
        a.cmpi(X20, 0);
        a.bcond(GE, ok);
        a.movAbs(X0, rt.msgFilled);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
        a.bind(ok);
        a.mov(X0, X20);
        a.bl("h_rt_arr_new");
        a.mov(X21, X0);
        a.str(X20, X21, 0);
        a.movz(X22, 0);
        std::string loop = a.newLabel("fill_loop");
        std::string done = a.newLabel("fill_done");
        a.bind(loop);
        a.cmp(X22, X20);
        a.bcond(GE, done);
        a.addi(X9, X21, 16);
        a.strReg(X19, X9, X22);
        a.addi(X22, X22, 1);
        a.b(loop);
        a.bind(done);
        a.mov(X0, X21);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // ------------------------------------------------------------------
    // Byte-packed Array<Bool> helpers (`h_rt_barr_*`).
    // Layout is identical to ordinary arrays except that the payload holds
    // one byte per element: [0]=len, [8]=cap (element count), [16..]=cap bytes.
    // Allocation size is 16 + cap bytes (h_rt_alloc aligns internally); growth
    // reallocs to 16 + newcap bytes. Only code that statically knows the array
    // is Array<Bool> calls these labels; ordinary arrays never use them.
    // ------------------------------------------------------------------

    // h_rt_barr_new(x0 = capacity in elements) -> array ptr
    {
        a.bind("h_rt_barr_new");
        saveRegs(a, {X19});
        a.mov(X19, X0);
        a.addi(X0, X19, 16);  // header (16) + cap bytes
        a.bl("h_rt_alloc");
        a.movz(X1, 0);
        a.str(X1, X0, 0);     // len = 0
        a.str(X19, X0, 8);    // cap = capacity (elements/bytes)
        restoreRegs(a, {X19});
        a.ret();
    }

    // h_rt_barr_push(x0 = arr, x1 = bool value bits) -> arr
    // Grows cap*2 (or 4 from zero) via h_rt_realloc(16 + newcap bytes).
    {
        a.bind("h_rt_barr_push");
        saveRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.ldr(X21, X19, 0);  // len
        a.ldr(X22, X19, 8);  // cap
        std::string haveCap = a.newLabel("bpush_havecap");
        std::string capZero = a.newLabel("bpush_capzero");
        std::string capSet = a.newLabel("bpush_capset");
        a.cmp(X21, X22);
        a.bcond(NE, haveCap);
        a.cbz(X22, capZero);
        a.add(X22, X22, X22);  // cap * 2
        a.b(capSet);
        a.bind(capZero);
        a.movz(X22, 4);
        a.bind(capSet);
        a.addi(X1, X22, 16);   // bytes = 16 + cap
        a.mov(X0, X19);
        a.bl("h_rt_realloc");
        a.mov(X19, X0);
        a.str(X22, X19, 8);
        a.bind(haveCap);
        a.addi(X9, X19, 16);
        a.add(X9, X9, X21);
        a.strb(X20, X9, 0);
        a.addi(X21, X21, 1);
        a.str(X21, X19, 0);
        a.mov(X0, X19);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // h_rt_barr_filled(x0 = value bits, x1 = n) -> array
    {
        a.bind("h_rt_barr_filled");
        saveRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);
        a.mov(X20, X1);
        std::string ok = a.newLabel("bfill_ok");
        a.cmpi(X20, 0);
        a.bcond(GE, ok);
        a.movAbs(X0, rt.msgFilled);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
        a.bind(ok);
        a.mov(X0, X20);
        a.bl("h_rt_barr_new");
        a.mov(X21, X0);
        a.str(X20, X21, 0);
        // Replicate the low byte across one 64-bit word, fill 8 bytes at a
        // time, then byte-fill the tail (avoids a byte store per element for
        // large arrays such as sieve's 10M-element table).
        a.movImm(X9, 0xFFULL);
        a.and_(X19, X19, X9);
        a.movImm(X9, 0x0101010101010101ULL);
        a.mul(X19, X19, X9);
        a.addi(X9, X21, 16);   // cursor
        a.movImm(X12, 3);
        a.lsrv(X22, X20, X12);
        a.lslv(X22, X22, X12); // word-covered bytes = n & ~7
        a.add(X10, X9, X22);   // end of 8-byte word region
        std::string wloop = a.newLabel("bfill_wloop");
        std::string wdone = a.newLabel("bfill_wdone");
        a.bind(wloop);
        a.cmp(X9, X10);
        a.bcond(GE, wdone);
        a.str(X19, X9, 0);
        a.addi(X9, X9, 8);
        a.b(wloop);
        a.bind(wdone);
        a.addi(X10, X21, 16);
        a.add(X10, X10, X20);  // end of data
        std::string loop = a.newLabel("bfill_loop");
        std::string done = a.newLabel("bfill_done");
        a.bind(loop);
        a.cmp(X9, X10);
        a.bcond(GE, done);
        a.strb(X19, X9, 0);
        a.addi(X9, X9, 1);
        a.b(loop);
        a.bind(done);
        a.mov(X0, X21);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // h_rt_barr_sort(x0 = array): in-place ascending sort of Bool bytes
    // (false < true). Counting pass finds the number of zero bytes, then
    // writes zeros followed by ones. Non-zero bytes are normalised to 1.
    {
        a.bind("h_rt_barr_sort");
        a.ldr(X1, X0, 0);  // len
        std::string done = a.newLabel("bsort_done");
        a.cmpi(X1, 2);
        a.bcond(LT, done);
        a.addi(X3, X0, 16);  // data
        a.movz(X2, 0);       // zero count
        a.movz(X4, 0);       // i
        std::string count = a.newLabel("bsort_count");
        std::string countDone = a.newLabel("bsort_countdone");
        std::string notZero = a.newLabel("bsort_notzero");
        a.bind(count);
        a.cmp(X4, X1);
        a.bcond(GE, countDone);
        a.add(X9, X3, X4);
        a.ldrb(X10, X9, 0);
        a.cbnz(X10, notZero);
        a.addi(X2, X2, 1);
        a.bind(notZero);
        a.addi(X4, X4, 1);
        a.b(count);
        a.bind(countDone);
        // zeros at [0, X2)
        a.movz(X4, 0);
        a.movz(X10, 0);
        std::string zloop = a.newLabel("bsort_zloop");
        std::string zdone = a.newLabel("bsort_zdone");
        a.bind(zloop);
        a.cmp(X4, X2);
        a.bcond(GE, zdone);
        a.add(X9, X3, X4);
        a.strb(X10, X9, 0);
        a.addi(X4, X4, 1);
        a.b(zloop);
        a.bind(zdone);
        // ones at [X2, len)
        a.movz(X10, 1);
        std::string oloop = a.newLabel("bsort_oloop");
        std::string odone = a.newLabel("bsort_odone");
        a.bind(oloop);
        a.cmp(X4, X1);
        a.bcond(GE, odone);
        a.add(X9, X3, X4);
        a.strb(X10, X9, 0);
        a.addi(X4, X4, 1);
        a.b(oloop);
        a.bind(odone);
        a.bind(done);
        a.ret();
    }

    // h_rt_barr_from_slots(x0 = ordinary 8-byte-slot array) -> byte array
    // Same length; each element is truncated to one byte (used to adapt the
    // runtime map keys()/values() helpers when the element type is Bool).
    {
        a.bind("h_rt_barr_from_slots");
        saveRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);       // src
        a.ldr(X20, X19, 0);   // len
        a.mov(X0, X20);
        a.bl("h_rt_barr_new");
        a.mov(X21, X0);       // dst
        a.str(X20, X21, 0);
        a.addi(X10, X19, 16);
        a.addi(X11, X21, 16);
        a.movz(X22, 0);
        std::string loop = a.newLabel("bfs_loop");
        std::string done = a.newLabel("bfs_done");
        a.bind(loop);
        a.cmp(X22, X20);
        a.bcond(GE, done);
        a.ldrReg(X9, X10, X22);
        a.add(X12, X11, X22);
        a.strb(X9, X12, 0);
        a.addi(X22, X22, 1);
        a.b(loop);
        a.bind(done);
        a.mov(X0, X21);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // h_rt_heap_sift(x0 = data, x1 = root, x2 = end): max-heap sift-down
    {
        a.bind("h_rt_heap_sift");
        a.mov(X3, X1);
        std::string loop = a.newLabel("sift_loop");
        std::string ret = a.newLabel("sift_ret");
        std::string noRight = a.newLabel("sift_noright");
        a.bind(loop);
        a.add(X4, X3, X3);
        a.addi(X4, X4, 1);  // child = 2*root + 1
        a.cmp(X4, X2);
        a.bcond(GE, ret);
        a.addi(X5, X4, 1);
        a.cmp(X5, X2);
        a.bcond(GE, noRight);
        a.ldrReg(X6, X0, X4);
        a.ldrReg(X7, X0, X5);
        a.cmp(X6, X7);
        a.bcond(GE, noRight);
        a.mov(X4, X5);
        a.bind(noRight);
        a.ldrReg(X6, X0, X3);
        a.ldrReg(X7, X0, X4);
        a.cmp(X6, X7);
        a.bcond(GE, ret);
        a.strReg(X7, X0, X3);
        a.strReg(X6, X0, X4);
        a.mov(X3, X4);
        a.b(loop);
        a.bind(ret);
        a.ret();
    }

    // h_rt_arr_sort_int(x0 = array): signed Int64 sort, in place.
    //   * n <= 128: insertion sort (no calls, caller-saved regs only).
    //   * n > 128: 6-pass LSD radix sort over 11-bit digits (shifts 0, 11,
    //     22, 33, 44, 55; the 11-bit mask 0x7FF also covers the top 9-bit
    //     digit).  Signed order is obtained by flipping the sign bit, which
    //     only affects the final pass (bit 63 -> bit 8 of the 11-bit digit).
    //     The temp buffer (n * 8 bytes) comes from mmap(2) and is released
    //     with munmap(2) (215); the 2048 x 8-byte digit counters live on the
    //     stack (16 KiB).  The sort is stable.  If mmap fails it falls back
    //     to the previous in-place heapsort.
    // Array layout: [0]=len, [8]=cap, [16..]=8-byte elements.
    // ABI: x0=array; preserves x19-x30 and SP (only x0-x18 are clobbered on
    // return; the radix path saves/restores the callee-saved regs it uses).
    {
        a.bind("h_rt_arr_sort_int");
        std::string ret = a.newLabel("sort_ret");
        std::string radix = a.newLabel("sort_radix");
        std::string insOuter = a.newLabel("sort_ins_outer");
        std::string insInner = a.newLabel("sort_ins_inner");
        std::string insPlace = a.newLabel("sort_ins_place");
        a.ldr(X1, X0, 0);
        a.cmpi(X1, 2);
        a.bcond(LT, ret);
        a.cmpi(X1, 128);
        a.bcond(GT, radix);
        // ---- insertion sort (2 <= n <= 128) ------------------------------
        a.addi(X2, X0, 16);  // data
        a.movz(X3, 1);       // i
        a.bind(insOuter);
        a.cmp(X3, X1);
        a.bcond(GE, ret);
        a.ldrReg(X4, X2, X3);  // key = data[i]
        a.subi(X5, X3, 1);     // j = i - 1
        a.bind(insInner);
        a.cmpi(X5, 0);
        a.bcond(LT, insPlace);
        a.ldrReg(X6, X2, X5);
        a.cmp(X6, X4);
        a.bcond(LE, insPlace);
        a.addi(X7, X5, 1);
        a.strReg(X6, X2, X7);
        a.subi(X5, X5, 1);
        a.b(insInner);
        a.bind(insPlace);
        a.addi(X7, X5, 1);
        a.strReg(X4, X2, X7);
        a.addi(X3, X3, 1);
        a.b(insOuter);
        a.bind(ret);
        a.ret();

        // ---- LSD radix sort (n > 128) ------------------------------------
        a.bind(radix);
        saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.addi(X20, X0, 16);  // data
        a.mov(X21, X1);       // n
        // temp = mmap(NULL, n * 8, PROT_READ|PROT_WRITE,
        //             MAP_PRIVATE|MAP_ANONYMOUS, -1, 0)
        a.movz(X9, 8);
        a.mul(X1, X21, X9);
        a.movz(X0, 0);
        a.movz(X2, 3);
        a.movz(X3, 0x22);
        a.movImm(X4, 0xFFFFFFFFFFFFFFFFULL);
        a.movz(X5, 0);
        a.movz(X8, 222);
        a.svc(0);
        a.movImm(X9, 0xFFFFFFFFFFFFF000ULL);
        a.cmp(X0, X9);
        std::string mmapFail = a.newLabel("sort_mmapfail");
        a.bcond(CS, mmapFail);
        a.mov(X19, X0);       // temp base (for munmap)
        a.mov(X22, X20);      // src = data
        a.mov(X23, X0);       // dst = temp
        a.movz(X24, 0);       // shift = 0, 11, ..., 55
        a.movz(X25, 0x7FF);   // digit mask (11 bits)
        // 2048 x 8-byte counters on the stack (16 KiB).
        for (int i = 0; i < 8; ++i) a.subi(SP, SP, 2048);
        std::string passLoop = a.newLabel("sort_pass");
        std::string noFlip = a.newLabel("sort_noflip");
        std::string zeroLoop = a.newLabel("sort_zero");
        std::string countLoop = a.newLabel("sort_count");
        std::string countDone = a.newLabel("sort_countdone");
        std::string prefixLoop = a.newLabel("sort_prefix");
        std::string prefixDone = a.newLabel("sort_prefixdone");
        std::string scatterLoop = a.newLabel("sort_scatter");
        std::string scatterDone = a.newLabel("sort_scatterdone");
        a.bind(passLoop);
        // Flip bit 63 only in the final pass; after the >> 55 shift it is
        // bit 8 of the digit (0x100).
        a.movz(X17, 0);
        a.cmpi(X24, 55);
        a.bcond(NE, noFlip);
        a.movImm(X17, 0x8000000000000000ULL);
        a.bind(noFlip);
        // Zero counters.
        a.movz(X27, 0);
        a.bind(zeroLoop);
        a.strReg(XZR, SP, X27);
        a.addi(X27, X27, 1);
        a.cmpi(X27, 2048);
        a.bcond(LT, zeroLoop);
        // Count digits.
        a.movz(X27, 0);
        a.bind(countLoop);
        a.cmp(X27, X21);
        a.bcond(GE, countDone);
        a.ldrReg(X0, X22, X27);
        a.eor(X1, X0, X17);
        a.lsrv(X1, X1, X24);
        a.and_(X1, X1, X25);
        a.ldrReg(X2, SP, X1);
        a.addi(X2, X2, 1);
        a.strReg(X2, SP, X1);
        a.addi(X27, X27, 1);
        a.b(countLoop);
        a.bind(countDone);
        // Exclusive prefix sum: counters become output positions.
        a.movz(X9, 0);
        a.movz(X10, 0);
        a.bind(prefixLoop);
        a.cmpi(X10, 2048);
        a.bcond(GE, prefixDone);
        a.ldrReg(X11, SP, X10);
        a.strReg(X9, SP, X10);
        a.add(X9, X9, X11);
        a.addi(X10, X10, 1);
        a.b(prefixLoop);
        a.bind(prefixDone);
        // Stable scatter.
        a.movz(X27, 0);
        a.bind(scatterLoop);
        a.cmp(X27, X21);
        a.bcond(GE, scatterDone);
        a.ldrReg(X12, X22, X27);
        a.eor(X0, X12, X17);
        a.lsrv(X1, X0, X24);
        a.and_(X1, X1, X25);
        a.ldrReg(X2, SP, X1);
        a.strReg(X12, X23, X2);
        a.addi(X2, X2, 1);
        a.strReg(X2, SP, X1);
        a.addi(X27, X27, 1);
        a.b(scatterLoop);
        a.bind(scatterDone);
        // Swap src/dst and advance to the next 11-bit digit.
        a.mov(X9, X22);
        a.mov(X22, X23);
        a.mov(X23, X9);
        a.addi(X24, X24, 11);
        a.cmpi(X24, 66);
        a.bcond(LT, passLoop);
        // Release the temp buffer with munmap(2).
        a.mov(X0, X19);
        a.movz(X9, 8);
        a.mul(X1, X21, X9);
        a.movz(X8, 215);
        a.svc(0);
        for (int i = 0; i < 8; ++i) a.addi(SP, SP, 2048);
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        a.ret();

        // ---- mmap failure fallback: previous in-place heapsort ------------
        a.bind(mmapFail);
        a.subi(X0, X20, 16);  // arr = data - 16
        restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
        saveRegs(a, {X19, X20, X21});
        a.addi(X19, X0, 16);  // data
        a.ldr(X20, X0, 0);    // n
        a.movz(X9, 1);
        a.lsrv(X21, X20, X9);
        a.subi(X21, X21, 1);  // start = n/2 - 1
        std::string buildLoop = a.newLabel("sort_build");
        std::string buildDone = a.newLabel("sort_builddone");
        a.bind(buildLoop);
        a.cmpi(X21, 0);
        a.bcond(LT, buildDone);
        a.mov(X0, X19);
        a.mov(X1, X21);
        a.mov(X2, X20);
        a.bl("h_rt_heap_sift");
        a.subi(X21, X21, 1);
        a.b(buildLoop);
        a.bind(buildDone);
        a.subi(X21, X20, 1);
        std::string extLoop = a.newLabel("sort_ext");
        std::string extDone = a.newLabel("sort_extdone");
        a.bind(extLoop);
        a.cmpi(X21, 0);
        a.bcond(LE, extDone);
        a.ldr(X9, X19, 0);
        a.ldrReg(X10, X19, X21);
        a.str(X10, X19, 0);
        a.strReg(X9, X19, X21);
        a.mov(X0, X19);
        a.movz(X1, 0);
        a.mov(X2, X21);
        a.bl("h_rt_heap_sift");
        a.subi(X21, X21, 1);
        a.b(extLoop);
        a.bind(extDone);
        restoreRegs(a, {X19, X20, X21});
        a.ret();
    }

    // h_rt_cstr_to_str(x0 = NUL-terminated C string) -> H string ptr
    {
        a.bind("h_rt_cstr_to_str");
        saveRegs(a, {X19, X20, X21});
        a.mov(X19, X0);
        a.movz(X20, 0);
        std::string lenLoop = a.newLabel("c2s_len");
        std::string lenDone = a.newLabel("c2s_lendone");
        std::string copyLoop = a.newLabel("c2s_copy");
        std::string copyDone = a.newLabel("c2s_copydone");
        a.bind(lenLoop);
        a.add(X9, X19, X20);
        a.ldrb(X10, X9, 0);
        a.cbz(X10, lenDone);
        a.addi(X20, X20, 1);
        a.b(lenLoop);
        a.bind(lenDone);
        a.addi(X0, X20, 8);
        a.bl("h_rt_alloc");
        a.mov(X21, X0);
        a.str(X20, X21, 0);
        a.addi(X9, X21, 8);
        a.movz(X10, 0);
        a.bind(copyLoop);
        a.cmp(X10, X20);
        a.bcond(GE, copyDone);
        a.add(X11, X19, X10);
        a.ldrb(X12, X11, 0);
        a.add(X13, X9, X10);
        a.strb(X12, X13, 0);
        a.addi(X10, X10, 1);
        a.b(copyLoop);
        a.bind(copyDone);
        a.addi(X0, X21, 8);
        restoreRegs(a, {X19, X20, X21});
        a.ret();
    }

    // h_rt_build_args() -> Array<String>
    {
        a.bind("h_rt_build_args");
        saveRegs(a, {X19, X20, X21, X22});
        a.movAbs(X9, "h_argc");
        a.ldr(X19, X9, 0);
        a.movAbs(X9, "h_argv");
        a.ldr(X20, X9, 0);
        a.mov(X0, X19);
        a.bl("h_rt_arr_new");
        a.mov(X21, X0);
        a.movz(X22, 0);
        std::string loop = a.newLabel("args_loop");
        std::string done = a.newLabel("args_done");
        a.bind(loop);
        a.cmp(X22, X19);
        a.bcond(GE, done);
        a.ldrReg(X1, X20, X22);
        a.mov(X0, X1);
        a.bl("h_rt_cstr_to_str");
        a.mov(X1, X0);
        a.mov(X0, X21);
        a.bl("h_rt_arr_push");
        a.mov(X21, X0);
        a.addi(X22, X22, 1);
        a.b(loop);
        a.bind(done);
        a.mov(X0, X21);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // h_rt_assert_fail(x0 = message ptr or 0)
    {
        a.bind("h_rt_assert_fail");
        std::string has = a.newLabel("assert_has");
        a.cbnz(X0, has);
        a.movAbs(X0, rt.msgAssert);
        a.addi(X0, X0, 8);
        a.bind(has);
        a.b("h_rt_panic");
    }

    return rt;
}

void emitNativeStart(a64::Asm& a) {
    using namespace a64;
    a.bind("_start");
    // TPIDR_EL0 holds the current thread's ThreadState pointer (0 = main
    // thread) and h_rt_panic reads it with `mrs`. The kernel starts a fresh
    // process with TPIDR_EL0 == 0, but clear it explicitly at _start: the main
    // thread's state must be 0 before anything can panic. Worker threads get
    // their state installed by clone(CLONE_SETTLS) in h_rt_thread_spawn.
    a.msrTpidrEl0(XZR);
    // Linux AArch64 process entry: sp -> argc, argv[].
    a.ldr(X0, SP, 0);
    a.addi(X1, SP, 8);
    a.movAbs(X2, "h_argc");
    a.str(X0, X2, 0);
    a.movAbs(X2, "h_argv");
    a.str(X1, X2, 0);
    a.bl("h_main");
    a.bl("h_rt_exit");
    a.brk(0);
}
