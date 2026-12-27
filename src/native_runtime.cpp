#include "native_runtime.hpp"

#include "native_gc.hpp"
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

// Zero len bytes at base (len must be a multiple of 8; base need not be
// aligned). Clobbers only ptrTmp/endTmp, which must be distinct from baseReg
// and lenReg and from each other.
void emitZeroBytes(Asm& a, int baseReg, int lenReg, int ptrTmp, int endTmp) {
    std::string loop = a.newLabel("zb_loop");
    std::string done = a.newLabel("zb_done");
    a.mov(ptrTmp, baseReg);
    a.add(endTmp, baseReg, lenReg);
    a.bind(loop);
    a.cmp(ptrTmp, endTmp);
    a.bcond(CS, done);  // unsigned ptr >= end
    a.str(XZR, ptrTmp, 0);
    a.addi(ptrTmp, ptrTmp, 8);
    a.b(loop);
    a.bind(done);
}

// Bit-packed Array<Bool> limit: 2^48 elements. Keeps (cap + 63), the word
// count, *8 payload bytes, and +16 header far below 2^64 so no allocation
// size computation can wrap. Requests above the limit panic "out of memory".
constexpr uint64_t kMaxBarrCap = 1ULL << 48;

// outReg = 8 * ceil(capReg / 64) (payload bytes). capReg <= kMaxBarrCap and
// outReg != capReg; clobbers tmpReg (tmpReg distinct from capReg/outReg).
void emitBarrPayloadBytes(Asm& a, int outReg, int capReg, int tmpReg) {
    a.addi(outReg, capReg, 63);
    a.movImm(tmpReg, 6);
    a.lsrv(outReg, outReg, tmpReg);
    a.movImm(tmpReg, 3);
    a.lslv(outReg, outReg, tmpReg);
}

// Load bool element idxReg of bit array arrReg into dstReg as 0/1.
// Preserves arrReg and idxReg; dstReg may alias arrReg or idxReg. t0/t1 are
// scratch and must be distinct from each other and from arr/idx/dst when
// aliasing matters (dst is written last after arr/idx are no longer needed).
void emitBarrLoadBit(Asm& a, int arrReg, int idxReg, int dstReg, int t0, int t1) {
    a.movImm(t0, 6);
    a.lsrv(t0, idxReg, t0);
    a.addi(t0, t0, 2);  // word selector: [arr + (wordIdx + 2)*8]
    a.movImm(t1, 63);
    a.and_(t1, idxReg, t1);
    a.ldrReg(dstReg, arrReg, t0);
    a.lsrv(dstReg, dstReg, t1);
    a.movImm(t0, 1);
    a.and_(dstReg, dstReg, t0);
}

// Store bool element idxReg of bit array arrReg = (valReg != 0). Preserves
// arrReg, idxReg, valReg; t0/t1/t2 are scratch (distinct from all three).
void emitBarrStoreBit(Asm& a, int arrReg, int idxReg, int valReg, int t0, int t1, int t2) {
    a.movImm(t0, 6);
    a.lsrv(t0, idxReg, t0);
    a.addi(t0, t0, 2);
    a.ldrReg(t2, arrReg, t0);  // old word
    a.movImm(t0, 63);
    a.and_(t1, idxReg, t0);    // bit index
    a.movImm(t0, 1);
    a.lslv(t0, t0, t1);        // mask = 1 << bit
    a.mvn(t1, t0);
    a.and_(t2, t2, t1);        // clear target bit
    a.cmpi(valReg, 0);
    a.csel(t1, t0, XZR, NE);
    a.orr(t2, t2, t1);
    a.movImm(t0, 6);
    a.lsrv(t0, idxReg, t0);
    a.addi(t0, t0, 2);
    a.strReg(t2, arrReg, t0);
}

}  // namespace

NativeRuntime emitNativeRuntime(Asm& a, const NativeRuntimeHooks& hooks) {
    // Hard bounds for allocation arithmetic: every ordinary Array element is
    // an 8-byte slot, so cap * 8 + 16 stays below 2^32 with this cap.  Larger
    // requests (including negative/huge values interpreted unsigned) panic
    // "out of memory" before any arithmetic can wrap or a huge write loop can
    // start.  h_rt_alloc additionally rejects single allocations over 4 GiB.
    constexpr uint64_t kMaxArrCap = 1ULL << 28;          // 268,435,456 elements
    constexpr uint64_t kMaxAllocBytes = 4ULL << 30;      // 4 GiB per allocation
    // raw_alloc rejects sizes above 1 TiB (and size <= 0) by returning null,
    // so the page-rounding arithmetic can never overflow.
    constexpr uint64_t kMaxRawAllocBytes = 1ULL << 40;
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
    // ---- conservative GC state (docs/GC_DESIGN.md) --------------------
    // h_stack_top: SP captured at _start (main thread); scanned stack range
    // is [current SP, h_stack_top). Zero in hand-written-_start harnesses,
    // where the collector skips itself and disables GC.
    a.addGlobal("h_stack_top", 0);
    // sticky disable flag: raw_alloc sets it; custom-allocator programs start
    // with it set; collector failures (e.g. mark-stack mmap) set it too.
    a.addGlobal("h_gc_disabled", hooks.customAllocator ? 1 : 0);
    a.addGlobal("h_gc_in_progress", 0);
    // Region table (mmap'd lazily by h_gc_init_meta), free-list heads, and
    // per-cycle counters. h_gc_alloc_bytes counts every allocated total since
    // the last completed collection; threshold starts at 8 MiB.
    a.addGlobal("h_gc_regions", 0);
    a.addGlobal("h_gc_freelists", 0);
    a.addGlobal("h_gc_region_count", 0);
    a.addGlobal("h_gc_cur_region", 0);
    a.addGlobal("h_gc_alloc_bytes", 0);
    a.addGlobal("h_gc_threshold", hgc::kDefaultThreshold);
    a.addGlobal("h_gc_live_bytes", 0);
    a.addGlobal("h_gc_large_free", 0);
    a.addGlobal("h_gc_work_base", 0);
    a.addGlobal("h_gc_work_top", 0);
    a.addGlobal("h_gc_work_end", 0);
    a.addGlobal("h_gc_abort", 0);
    // Scratch slot used by h_rt_alloc's leaf frame to keep its link register
    // across the two helper calls (init + collect) made while holding the
    // allocator lock. Never read by the collector; never a GC root.
    a.addGlobal("h_gc_alloc_lr", 0);
    // Number of live (spawned, not yet exited) worker threads. The collector
    // only runs while this is 0, i.e. with only the main thread alive; worker
    // stacks are never scanned. Updated atomically by the thread runtime.
    a.addGlobal("h_thread_count", 0);
    // Global allocator spinlock shared with the thread runtime (h_rt_alloc and
    // the thread module's channel/spawn paths both allocate concurrently).
    a.addGlobal(H_RT_ALLOC_LOCK, 0);
    if (hooks.customAllocator) {
        // Global allocator hooks (SPEC §14.7): h_alloc_self holds the
        // allocator value returned by the #[global_allocator] factory (passed
        // as `self` to alloc/dealloc); h_alloc_ready is set to 1 right after
        // the factory returns. Before that, h_rt_alloc/h_rt_realloc use the
        // bootstrap bump allocator so the factory itself can allocate.
        a.addGlobal("h_alloc_self", 0);
        a.addGlobal("h_alloc_ready", 0);
        // A user global allocator owns all memory after the factory returns;
        // the collector only understands region blocks (tag=0), so
        // custom-allocator programs start with GC disabled (see above).
    }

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

    // h_rt_live_inc / h_rt_live_dec: atomic +/-1 on the live worker-thread
    // count (h_thread_count). Spawn increments before clone(2); every worker
    // exit path (normal completion, worker panic) decrements just before
    // exit_thread. The collector runs only while the count is 0, so it never
    // has to scan a worker stack (the one decrementing thread is already on
    // its way to exit(2) and touches no H heap again). Caller-saved only:
    // clobbers x9..x12, preserves x0..x8 and x13..x30.
    {
        a.bind("h_rt_live_inc");
        a.movAbs(X9, "h_thread_count");
        a.movz(X10, 1);
        std::string loop = a.newLabel("live_inc_loop");
        a.bind(loop);
        a.ldaxr(X11, X9);
        a.add(X11, X11, X10);
        a.stlxr(X12, X11, X9);
        a.cbnz(X12, loop);
        a.ret();
        a.bind("h_rt_live_dec");
        a.movAbs(X9, "h_thread_count");
        a.movz(X10, 1);
        std::string decLoop = a.newLabel("live_dec_loop");
        a.bind(decLoop);
        a.ldaxr(X11, X9);
        a.sub(X11, X11, X10);
        a.stlxr(X12, X11, X9);
        a.cbnz(X12, decLoop);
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
    // With a `#[panic_handler]` (SPEC §14.7) every panic - main thread or
    // worker thread, explicit, assert, bounds/div/OOM/atomic/sync - calls the
    // user handler with the message String in x0 instead; the default path
    // below is then not emitted at all.
    {
        a.bind("h_rt_panic");
        if (!hooks.panicHandler.empty()) {
            // User handler: x0 is the message String (data pointer with the
            // length at [x0-8], the normal H String representation). It must
            // not return (typed fn(String) -> Never); BRK is a defensive trap
            // in case generated code ever falls through.
            a.bl(hooks.panicHandler);
            a.brk(1);
            a.ret();
        } else {
            std::string worker = a.newLabel("panic_worker");
            std::string workerHalt = a.newLabel("panic_worker_halt");
            a.mrsTpidrEl0(X16);
            a.cbnz(X16, worker);
            // ---- main-thread panic: stderr + exit_group(101) --------------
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
            // ---- worker-thread panic: X16 = ThreadState*, no locks/heap ---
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
            // This worker is done with the H heap; drop it from the live
            // count so the main thread can collect again. (x16 = state is
            // still valid; h_rt_live_dec only touches x9..x12.)
            a.bl("h_rt_live_dec");
            a.movz(X0, 0);
            a.movz(X8, 93);  // exit_thread: only the calling thread ends
            a.svc(0);
            a.bind(workerHalt);
            a.b(workerHalt);
        }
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

    // h_rt_alloc(x0 = size) -> x0; zero-initialized, 16-byte-aligned payload.
    // Layout: chunk header 16 bytes ([chunk]=tag, [chunk+8]=total incl.
    // header); returned user pointer = chunk+16. Totals are rounded up to 16
    // bytes (and at least 32), then to 4 KiB above 4096; a block's `total`
    // never changes after allocation.
    //
    // Memory comes from mmap regions tracked by the conservative GC region
    // table (docs/GC_DESIGN.md). The allocator is protected by the global
    // test-and-test-and-set spinlock. Freed blocks are reused through per-size
    // class free lists or a >16 MiB first-fit list; reused blocks are zeroed
    // explicitly (fresh mmap memory is already zero). The collector runs here,
    // under the lock, before the allocation is decided, when the allocation
    // counter reaches the threshold and GC is enabled.
    //
    // With a custom global allocator (SPEC §14.7), h_rt_alloc instead calls
    // the user `Allocator::alloc(self, total)` hook with the 16-byte-rounded
    // total (size + 16-byte header), zeroes the returned block so existing
    // callers keep the zeroed-memory invariant, writes the header (tag = 1
    // custom, total) and returns chunk+16. A null return from the hook panics
    // "out of memory". Before the #[global_allocator] factory returns
    // (h_alloc_ready == 0), the region allocator below is used; GC is
    // permanently disabled in custom-allocator programs (tag=1 blocks are not
    // in any region and are never touched by the collector).
    {
        a.bind("h_rt_alloc");
        {
            std::string sizeOk = a.newLabel("alloc_sizeok");
            a.movImm(X9, kMaxAllocBytes);
            a.cmp(X0, X9);
            a.bcond(LS, sizeOk);
            a.movAbs(X0, rt.msgOom);
            a.addi(X0, X0, 8);
            a.b("h_rt_panic");
            a.bind(sizeOk);
        }
        if (hooks.customAllocator) {
            std::string bootstrap = a.newLabel("alloc_bootstrap");
            a.movAbs(X9, "h_alloc_ready");
            a.ldr(X9, X9, 0);
            a.cbz(X9, bootstrap);
            // ---- custom allocator path -----------------------------------
            saveRegs(a, {X19, X20});
            a.addi(X20, X0, 31);
            a.movz(X9, 4);
            a.lsrv(X20, X20, X9);
            a.lslv(X20, X20, X9);  // total = (size + 16 + 15) & ~15
            a.movAbs(X9, "h_alloc_self");
            a.ldr(X0, X9, 0);      // self
            a.mov(X1, X20);        // size passed to the hook (rounded total)
            a.bl(hooks.allocatorAlloc);
            std::string customOom = a.newLabel("alloc_custom_oom");
            a.cbz(X0, customOom);
            a.mov(X19, X0);        // chunk
            // Zero the whole block: the runtime's pre-existing call sites rely
            // on allocations being zero-initialized.
            emitZeroBytes(a, X19, X20, X9, X10);
            a.movz(X9, 1);
            a.str(X9, X19, 0);     // tag = 1 (custom-allocated block)
            a.addi(X9, X19, 8);
            a.str(X20, X9, 0);     // total
            a.addi(X0, X19, 16);
            restoreRegs(a, {X19, X20});
            a.ret();
            a.bind(customOom);
            restoreRegs(a, {X19, X20});
            a.movAbs(X0, rt.msgOom);
            a.addi(X0, X0, 8);
            a.b("h_rt_panic");
            a.bind(bootstrap);
        }
        // ---- total = min 32, round16, then 4 KiB above 4096 --------------
        a.addi(X1, X0, 31);
        a.movz(X2, 4);
        a.lsrv(X1, X1, X2);
        a.lslv(X1, X1, X2);
        {
            std::string minOk = a.newLabel("alloc_min_ok");
            a.cmpi(X1, static_cast<uint32_t>(hgc::kMinTotal));
            a.bcond(CS, minOk);
            a.movz(X1, static_cast<uint16_t>(hgc::kMinTotal));
            a.bind(minOk);
        }
        {
            std::string small = a.newLabel("alloc_total_small");
            // NB: cmpi only encodes a 12-bit immediate; 4096 must go through
            // a register (cmpi(X1, 4096) would silently encode #0).
            a.movImm(X2, hgc::kSmallMaxTotal);
            a.cmp(X1, X2);
            a.bcond(LS, small);
            a.movImm(X2, 4095);
            a.add(X1, X1, X2);
            a.movImm(X2, ~4095ULL);
            a.and_(X1, X1, X2);
            a.bind(small);
        }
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
        // X1 = total, X10 = lock address.
        // Lazy metadata: region table + free-list heads (mmap, never h_rt_alloc).
        a.movAbs(X9, "h_gc_regions");
        a.ldr(X9, X9, 0);
        std::string metaOk = a.newLabel("alloc_meta_ok");
        a.cbnz(X9, metaOk);
        a.movAbs(X9, "h_gc_alloc_lr");
        a.str(X30, X9, 0);
        a.bl("h_gc_init_meta");
        a.movAbs(X9, "h_gc_alloc_lr");
        a.ldr(X30, X9, 0);
        a.cbz(X0, metaOk);
        // metadata mmap failed: release the lock and panic "out of memory".
        a.movAbs(X10, H_RT_ALLOC_LOCK);
        a.stlr(XZR, X10);
        a.movAbs(X0, rt.msgOom);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
        a.bind(metaOk);
        a.movAbs(X10, H_RT_ALLOC_LOCK);  // init_meta clobbers x10
        // ---- GC trigger (under the lock, before deciding the allocation) --
        a.movAbs(X9, "h_gc_alloc_bytes");
        a.ldr(X11, X9, 0);
        a.movAbs(X9, "h_gc_threshold");
        a.ldr(X12, X9, 0);
        a.cmp(X11, X12);
        std::string noGc = a.newLabel("alloc_no_gc");
        a.bcond(CC, noGc);
        a.movAbs(X9, "h_gc_disabled");
        a.ldr(X9, X9, 0);
        a.cbnz(X9, noGc);
        a.movAbs(X9, "h_gc_in_progress");
        a.ldr(X9, X9, 0);
        a.cbnz(X9, noGc);
        a.movAbs(X9, "h_thread_count");
        a.ldr(X9, X9, 0);
        a.cbnz(X9, noGc);
        a.movAbs(X9, "h_gc_alloc_lr");
        a.str(X30, X9, 0);
        a.bl("h_gc_collect");  // preserves x0..x30 (x1=total, x10=lock)
        a.movAbs(X9, "h_gc_alloc_lr");
        a.ldr(X30, X9, 0);
        a.bind(noGc);
        // ---- size class / free list --------------------------------------
        std::string largePath = a.newLabel("alloc_large_total");
        std::string hugePath = a.newLabel("alloc_huge_total");
        std::string classReady = a.newLabel("alloc_class_ready");
        std::string bumpPath = a.newLabel("alloc_bump");
        std::string reuse = a.newLabel("alloc_reuse");
        a.movImm(X2, hgc::kSmallMaxTotal);
        a.cmp(X1, X2);
        a.bcond(HI, largePath);
        a.movz(X2, 4);
        a.lsrv(X2, X1, X2);
        a.subi(X2, X2, 1);
        a.b(classReady);
        a.bind(largePath);
        a.movImm(X2, hgc::kLargeMaxTotal);
        a.cmp(X1, X2);
        a.bcond(HI, hugePath);
        a.movz(X2, 12);
        a.lsrv(X2, X1, X2);
        a.addi(X2, X2, static_cast<uint32_t>(hgc::kLargeClassBase - 2));
        a.bind(classReady);
        // X2 = class index; head slot = h_gc_freelists + idx*8
        a.movAbs(X3, "h_gc_freelists");
        a.ldr(X3, X3, 0);
        a.movz(X4, 3);
        a.lslv(X2, X2, X4);
        a.add(X2, X3, X2);
        a.ldr(X3, X2, 0);  // head chunk
        a.cbz(X3, bumpPath);
        a.ldr(X5, X3, 24);  // owning region entry (cached in payload[8])
        a.ldr(X4, X3, 16);  // next
        a.str(X4, X2, 0);
        a.b(reuse);
        // >16 MiB: first-fit on the large-block list, no splitting.
        a.bind(hugePath);
        a.movAbs(X2, "h_gc_large_free");
        a.ldr(X3, X2, 0);
        a.movz(X4, 0);  // prev
        std::string hugeLoop = a.newLabel("alloc_huge_loop");
        std::string hugeFound = a.newLabel("alloc_huge_found");
        std::string hugeHead = a.newLabel("alloc_huge_head");
        std::string hugeUnlinked = a.newLabel("alloc_huge_unlinked");
        a.bind(hugeLoop);
        a.cbz(X3, bumpPath);
        a.ldr(X5, X3, 8);  // block total
        a.cmp(X5, X1);
        a.bcond(CS, hugeFound);
        a.mov(X4, X3);
        a.ldr(X3, X3, 16);
        a.b(hugeLoop);
        a.bind(hugeFound);
        a.ldr(X5, X3, 16);  // next
        a.cbz(X4, hugeHead);
        a.str(X5, X4, 16);
        a.b(hugeUnlinked);
        a.bind(hugeHead);
        a.str(X5, X2, 0);
        a.bind(hugeUnlinked);
        a.ldr(X5, X3, 24);  // owning region entry
        // ---- reuse block X3 with region entry X5 --------------------------
        a.bind(reuse);
        // Set the block-start bit again (the collector cleared it when the
        // block was freed).
        a.ldr(X6, X3, 8);    // block total (a huge first-fit block may be larger)
        a.ldr(X7, X5, 0);    // region base
        a.ldr(X8, X5, 32);   // block bitmap
        a.sub(X4, X3, X7);
        a.movz(X9, 3);
        a.lsrv(X4, X4, X9);
        a.movz(X9, 6);
        a.lsrv(X7, X4, X9);
        a.movz(X9, 3);
        a.lslv(X7, X7, X9);
        a.add(X8, X8, X7);
        a.ldr(X9, X8, 0);
        a.movImm(X7, 63);
        a.and_(X7, X4, X7);
        a.movz(X0, 1);
        a.lslv(X0, X0, X7);
        a.orr(X9, X9, X0);
        a.str(X9, X8, 0);
        // Zero the whole payload (total - 16 bytes, a multiple of 8).
        a.addi(X0, X3, 16);
        a.subi(X6, X6, 16);
        a.add(X7, X0, X6);
        a.mov(X8, X0);
        std::string zeroLoop = a.newLabel("alloc_zero_loop");
        std::string zeroDone = a.newLabel("alloc_zero_done");
        a.bind(zeroLoop);
        a.cmp(X8, X7);
        a.bcond(CS, zeroDone);
        a.str(XZR, X8, 0);
        a.addi(X8, X8, 8);
        a.b(zeroLoop);
        a.bind(zeroDone);
        a.movAbs(X7, "h_gc_alloc_bytes");
        a.ldr(X8, X7, 0);
        a.add(X8, X8, X1);
        a.str(X8, X7, 0);
        a.stlr(XZR, X10);
        a.ret();
        // ---- bump allocation ----------------------------------------------
        a.bind(bumpPath);
        a.movAbs(X2, "h_gc_cur_region");
        a.ldr(X2, X2, 0);
        std::string newRegion = a.newLabel("alloc_new_region");
        a.cbz(X2, newRegion);
        a.movAbs(X3, "h_heap_ptr");
        a.ldr(X4, X3, 0);
        a.movAbs(X5, "h_heap_end");
        a.ldr(X6, X5, 0);
        a.add(X7, X4, X1);
        a.cmp(X7, X6);
        std::string haveSpace = a.newLabel("alloc_have_space");
        a.bcond(LS, haveSpace);
        a.bind(newRegion);
        // New region: size = max(16 MiB, roundUp(total, 4096)).
        saveRegs(a, {X19, X20, X21, X22, X23});
        a.mov(X19, X1);   // total
        a.mov(X20, X10);  // lock address
        a.movImm(X21, hgc::kRegionMinBytes);
        std::string regSizeOk = a.newLabel("alloc_regsize_ok");
        a.cmp(X19, X21);
        a.bcond(LS, regSizeOk);
        a.movImm(X22, 4095);
        a.add(X21, X19, X22);
        a.movImm(X22, ~4095ULL);
        a.and_(X21, X21, X22);
        a.bind(regSizeOk);
        std::string regionFail = a.newLabel("alloc_region_fail");
        // mmap the region.
        a.movz(X0, 0);
        a.mov(X1, X21);
        a.movz(X2, 3);
        a.movz(X3, 0x22);
        a.movImm(X4, 0xFFFFFFFFFFFFFFFFULL);
        a.movz(X5, 0);
        a.movz(X8, 222);
        a.svc(0);
        a.movImm(X9, 0xFFFFFFFFFFFFF000ULL);
        a.cmp(X0, X9);
        a.bcond(CS, regionFail);
        a.mov(X22, X0);  // region base
        // mmap the block+mark bitmaps: 2 * (size/64) = size/32 bytes.
        a.movz(X9, 5);
        a.lsrv(X1, X21, X9);
        a.movz(X0, 0);
        a.movz(X2, 3);
        a.movz(X3, 0x22);
        a.movImm(X4, 0xFFFFFFFFFFFFFFFFULL);
        a.movz(X5, 0);
        a.movz(X8, 222);
        a.svc(0);
        a.movImm(X9, 0xFFFFFFFFFFFFF000ULL);
        a.cmp(X0, X9);
        a.bcond(CS, regionFail);
        a.mov(X23, X0);  // block bitmap (second half is the mark bitmap)
        // Fill a region-table slot.
        a.movAbs(X9, "h_gc_region_count");
        a.ldr(X10, X9, 0);
        a.cmpi(X10, static_cast<uint32_t>(hgc::kRegionEntries));
        a.bcond(CS, regionFail);
        a.movAbs(X11, "h_gc_regions");
        a.ldr(X12, X11, 0);
        a.mov(X13, X10);
        a.movz(X14, 6);
        a.lslv(X13, X13, X14);
        a.add(X13, X12, X13);  // entry
        a.add(X14, X22, X21);  // region end
        a.str(X22, X13, 0);
        a.str(X14, X13, 8);
        a.str(X22, X13, 16);  // top
        a.str(X21, X13, 24);
        a.str(X23, X13, 32);
        a.movz(X15, 6);
        a.lsrv(X15, X21, X15);  // bitmap bytes
        a.add(X15, X23, X15);
        a.str(X15, X13, 40);  // mark bitmap
        a.addi(X10, X10, 1);
        a.movAbs(X11, "h_gc_region_count");
        a.str(X10, X11, 0);
        a.movAbs(X11, "h_gc_cur_region");
        a.str(X13, X11, 0);
        a.movAbs(X11, "h_heap_ptr");
        a.str(X22, X11, 0);
        a.movAbs(X11, "h_heap_end");
        a.str(X14, X11, 0);
        // First block at the region base: bit 0 is the block-start bit.
        a.ldr(X14, X23, 0);
        a.movz(X15, 1);
        a.orr(X14, X14, X15);
        a.str(X14, X23, 0);
        a.str(XZR, X22, 0);   // tag 0
        a.str(X19, X22, 8);   // total
        a.add(X14, X22, X19);
        a.movAbs(X11, "h_heap_ptr");
        a.str(X14, X11, 0);
        a.str(X14, X13, 16);  // entry top
        a.movAbs(X11, "h_gc_alloc_bytes");
        a.ldr(X15, X11, 0);
        a.add(X15, X15, X19);
        a.str(X15, X11, 0);
        a.addi(X0, X22, 16);
        a.stlr(XZR, X20);
        restoreRegs(a, {X19, X20, X21, X22, X23});
        a.ret();
        a.bind(regionFail);
        a.stlr(XZR, X20);  // release the lock before panicking
        restoreRegs(a, {X19, X20, X21, X22, X23});
        a.movAbs(X0, rt.msgOom);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
        // Existing current region has room: X2 = entry, X4 = chunk, X7 = new top.
        a.bind(haveSpace);
        a.ldr(X3, X2, 0);   // base
        a.ldr(X5, X2, 32);  // block bitmap
        a.sub(X6, X4, X3);
        a.movz(X8, 3);
        a.lsrv(X6, X6, X8);
        a.movz(X8, 6);
        a.lsrv(X3, X6, X8);
        a.movz(X8, 3);
        a.lslv(X3, X3, X8);
        a.add(X5, X5, X3);
        a.ldr(X9, X5, 0);
        a.movImm(X3, 63);
        a.and_(X3, X6, X3);
        a.movz(X8, 1);
        a.lslv(X8, X8, X3);
        a.orr(X9, X9, X8);
        a.str(X9, X5, 0);
        a.str(XZR, X4, 0);  // tag 0
        a.str(X1, X4, 8);   // total
        a.movAbs(X3, "h_heap_ptr");
        a.str(X7, X3, 0);
        a.str(X7, X2, 16);  // entry top
        a.movAbs(X3, "h_gc_alloc_bytes");
        a.ldr(X5, X3, 0);
        a.add(X5, X5, X1);
        a.str(X5, X3, 0);
        a.addi(X0, X4, 16);
        a.stlr(XZR, X10);
        a.ret();
        a.bind(lockBusy);
        a.clrex();
        a.yield();
        a.ldr(X12, X10, 0);
        a.cbnz(X12, lockBusy);
        a.b(lockTry);
    }

    // h_rt_realloc(x0 = old ptr, x1 = newsize) -> x0
    // Default bump path: allocate a new block (the old one is never freed)
    // and copy min(old,new) payload bytes. With a custom global allocator
    // (SPEC §14.7), blocks allocated by the hook (header tag 1) are resized as
    // alloc-new + copy + dealloc-old: h_rt_alloc calls the user alloc hook,
    // the payload is copied and the old block is released through the user
    // dealloc hook with the exact size previously passed to alloc. Blocks
    // from the bootstrap bump allocator (tag 0, e.g. one captured by the
    // allocator factory before h_alloc_ready) take the default copy path and
    // are never handed to the user dealloc hook.
    {
        a.bind("h_rt_realloc");
        std::string noOld = a.newLabel("re_noold");
        a.cbz(X0, noOld);
        std::string bumpBody = a.newLabel("re_bump");
        if (hooks.customAllocator) {
            a.movAbs(X9, "h_alloc_ready");
            a.ldr(X9, X9, 0);
            a.cbz(X9, bumpBody);
            a.ldur(X9, X0, -16);   // tag
            a.cbz(X9, bumpBody);   // bootstrap block: copy only, no dealloc
            // Validate the new size before touching the old block.
            {
                std::string sizeOk = a.newLabel("re_custom_sizeok");
                a.movImm(X9, kMaxAllocBytes);
                a.cmp(X1, X9);
                a.bcond(LS, sizeOk);
                a.movAbs(X0, rt.msgOom);
                a.addi(X0, X0, 8);
                a.b("h_rt_panic");
                a.bind(sizeOk);
            }
            saveRegs(a, {X19, X20, X21, X22, X23, X24, X25});
            a.mov(X19, X0);        // old payload ptr (chunk + 16)
            a.addi(X20, X1, 31);
            a.movz(X9, 4);
            a.lsrv(X20, X20, X9);
            a.lslv(X20, X20, X9);  // new_total
            a.ldur(X21, X19, -8);  // old_total
            // New block via h_rt_alloc (validates, rounds, zeroes, writes the
            // tag/total header, calls the user alloc hook).
            a.mov(X0, X1);
            a.bl("h_rt_alloc");
            std::string customOom = a.newLabel("re_custom_oom");
            a.cbz(X0, customOom);
            a.mov(X22, X0);        // new payload ptr
            // Payload copy length = min(old_total, new_total) - 16.
            a.cmp(X20, X21);
            a.csel(X23, X20, X21, LS);
            a.subi(X23, X23, 16);
            a.mov(X24, X22);       // dst payload
            a.mov(X25, X19);       // src payload
            emitWordCopy(a, X25, X24, X23);
            // Release the old block through the user dealloc hook. The hook
            // pointer is the payload pointer minus the 16-byte runtime header.
            a.movAbs(X9, "h_alloc_self");
            a.ldr(X0, X9, 0);
            a.subi(X1, X19, 16);
            a.mov(X2, X21);
            a.bl(hooks.allocatorDealloc);
            a.mov(X0, X22);
            restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25});
            a.ret();
            a.bind(customOom);
            restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25});
            a.movAbs(X0, rt.msgOom);
            a.addi(X0, X0, 8);
            a.b("h_rt_panic");
        }
        a.bind(bumpBody);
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

    // h_rt_raw_alloc(x0 = size) -> x0 = 16-byte-aligned, zero-initialized
    // block or 0 on failure. Direct mmap (page-rounded, 16-byte hidden header
    // like h_rt_alloc) and never touches the H heap or the global allocator,
    // so allocator hooks can call it without recursing. size <= 0 or
    // size > 1 TiB returns null instead of panicking. Layout: [chunk+8] =
    // total mmap length; returned pointer = chunk + 16.
    {
        auto emitRawAlloc = [&](const char* label, bool disableGc) {
            a.bind(label);
            // raw_alloc returns OS mappings outside the GC region table; user
            // code may keep H pointers only inside those raw blocks, which the
            // conservative scan does not cover. raw_alloc and GC therefore never
            // coexist: the first raw_alloc call permanently disables collection.
            // raw_alloc_keepgc is the bootstrap variant used for compiler-side
            // integer arenas and leaves the collector active; the mapping is
            // still outside the GC region table (and raw blocks are not roots).
            if (disableGc) {
                a.movAbs(X9, "h_gc_disabled");
                a.movz(X10, 1);
                a.str(X10, X9, 0);
            }
            std::string fail = a.newLabel("raw_alloc_fail");
            a.cmpi(X0, 0);
            a.bcond(LE, fail);
            a.movImm(X9, kMaxRawAllocBytes);
            a.cmp(X0, X9);
            a.bcond(HI, fail);
            saveRegs(a, {X19});
            // total = (size + 16 + 4095) & ~4095 (4111 does not fit the 12-bit
            // addi immediate, so materialize it in a register).
            a.movImm(X9, 16 + 4095);
            a.add(X19, X0, X9);
            a.movImm(X9, ~4095ULL);
            a.and_(X19, X19, X9);  // total = (size + 16 + 4095) & ~4095
            a.movz(X0, 0);
            a.mov(X1, X19);
            a.movz(X2, 3);      // PROT_READ | PROT_WRITE
            a.movz(X3, 0x22);   // MAP_PRIVATE | MAP_ANONYMOUS
            a.movImm(X4, 0xFFFFFFFFFFFFFFFFULL);
            a.movz(X5, 0);
            a.movz(X8, 222);    // mmap
            a.svc(0);
            a.movImm(X9, 0xFFFFFFFFFFFFF000ULL);
            a.cmp(X0, X9);
            std::string ok = a.newLabel("raw_alloc_ok");
            a.bcond(CC, ok);
            restoreRegs(a, {X19});
            a.movz(X0, 0);
            a.ret();
            a.bind(ok);
            a.addi(X9, X0, 8);
            a.str(X19, X9, 0);     // total mmap length
            a.addi(X0, X0, 16);
            restoreRegs(a, {X19});
            a.ret();
            a.bind(fail);
            a.movz(X0, 0);
            a.ret();
        };
        emitRawAlloc("h_rt_raw_alloc", true);
        emitRawAlloc("h_rt_raw_alloc_keepgc", false);
    }

    // h_rt_raw_free(x0 = ptr, x1 = size): release a block from h_rt_raw_alloc.
    // Null is a no-op. The size argument must match the one passed to
    // raw_alloc; the runtime reads the hidden header for the mapping length
    // (munmap needs the exact length), so a mismatched size is not fatal.
    {
        a.bind("h_rt_raw_free");
        std::string done = a.newLabel("raw_free_done");
        a.cbz(X0, done);
        a.ldur(X9, X0, -8);
        a.subi(X0, X0, 16);
        a.mov(X1, X9);
        a.movz(X8, 215);  // munmap
        a.svc(0);
        a.bind(done);
        a.ret();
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
        {
            std::string capOk = a.newLabel("arr_new_capok");
            a.movImm(X9, kMaxArrCap);
            a.cmp(X19, X9);
            a.bcond(LS, capOk);
            a.movAbs(X0, rt.msgOom);
            a.addi(X0, X0, 8);
            a.b("h_rt_panic");
            a.bind(capOk);
        }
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
        a.movImm(X9, kMaxArrCap);
        a.cmp(X22, X9);
        {
            std::string growOk = a.newLabel("push_capgrow_ok");
            a.bcond(LT, growOk);  // cap < kMaxArrCap: doubling can still exceed
            a.movAbs(X0, rt.msgOom);
            a.addi(X0, X0, 8);
            a.b("h_rt_panic");
            a.bind(growOk);
        }
        a.add(X22, X22, X22);  // cap * 2
        {
            std::string doubledOk = a.newLabel("push_capdouble_ok");
            a.movImm(X9, kMaxArrCap);
            a.cmp(X22, X9);
            a.bcond(LS, doubledOk);
            a.movAbs(X0, rt.msgOom);
            a.addi(X0, X0, 8);
            a.b("h_rt_panic");
            a.bind(doubledOk);
        }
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
        {
            std::string capOk = a.newLabel("fill_capok");
            a.movImm(X9, kMaxArrCap);
            a.cmp(X20, X9);
            a.bcond(LS, capOk);
            a.movAbs(X0, rt.msgOom);
            a.addi(X0, X0, 8);
            a.b("h_rt_panic");
            a.bind(capOk);
        }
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
    // Bit-packed Array<Bool> helpers (`h_rt_barr_*`).
    // Header: [0]=len (elements), [8]=cap (capacity in elements, >= len),
    // [16 + 8*w] = 64-bit payload words, w = 0 .. ceil(cap/64)-1.
    // Element i lives at word i>>6, bit i&63 (LSB-first); loads always return
    // 0/1 regardless of unrelated bits. Unused bits in the last word are not
    // semantically meaningful (stale high bits after pop/remove are allowed;
    // new allocations zero their words so literals/slices start clean).
    // Allocation size is 16 + 8*ceil(cap/64) bytes. Capacity is capped at
    // kMaxBarrCap (2^48 elements) so the word/byte size computations cannot
    // overflow 64 bits; larger or negative (as unsigned) capacities and
    // growth past the cap panic with the standard "out of memory" message
    // before any allocation arithmetic can wrap. Only code that statically
    // knows the array is Array<Bool> calls these labels; ordinary arrays keep
    // the 8-byte-slot layout and never use them.
    // ------------------------------------------------------------------

    // h_rt_barr_new(x0 = capacity in elements) -> array ptr
    {
        a.bind("h_rt_barr_new");
        saveRegs(a, {X19, X20});
        a.mov(X19, X0);              // capacity
        a.movImm(X20, kMaxBarrCap);
        a.cmp(X19, X20);
        std::string capOk = a.newLabel("bnew_capok");
        a.bcond(LS, capOk);          // unsigned cap <= kMaxBarrCap
        a.movAbs(X0, rt.msgOom);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
        a.bind(capOk);
        emitBarrPayloadBytes(a, X1, X19, X2);  // payload bytes = ceil(cap/64)*8
        a.addi(X0, X1, 16);          // header + payload
        a.bl("h_rt_alloc");
        a.mov(X20, X0);              // array ptr
        a.movz(X1, 0);
        a.str(X1, X20, 0);           // len = 0
        a.str(X19, X20, 8);          // cap = capacity (elements)
        // Zero every payload word so new arrays never expose uninitialized
        // memory and literals/slices/clones have clean tail words.
        emitBarrPayloadBytes(a, X1, X19, X2);
        a.addi(X9, X20, 16);
        std::string zloop = a.newLabel("bnew_zloop");
        std::string zdone = a.newLabel("bnew_zdone");
        a.bind(zloop);
        a.cbz(X1, zdone);
        a.str(XZR, X9, 0);
        a.addi(X9, X9, 8);
        a.subi(X1, X1, 8);
        a.b(zloop);
        a.bind(zdone);
        a.mov(X0, X20);
        restoreRegs(a, {X19, X20});
        a.ret();
    }

    // h_rt_barr_push(x0 = arr, x1 = bool value bits) -> arr
    // Fast path len < cap stores one bit inline. Growth: cap==0 -> 4, else
    // cap*2 (with overflow/limit checks), raised to len+1 if needed; realloc
    // to 16 + 8*ceil(newcap/64) bytes and zero the newly added words.
    {
        a.bind("h_rt_barr_push");
        // Fast path: len < cap, no call and no callee-saved registers touched.
        a.ldr(X2, X0, 0);  // len
        a.ldr(X3, X0, 8);  // cap
        a.cmp(X2, X3);
        std::string slow = a.newLabel("bpush_slow");
        a.bcond(CS, slow);  // unsigned len >= cap -> grow
        emitBarrStoreBit(a, X0, X2, X1, X9, X10, X11);
        a.addi(X2, X2, 1);
        a.str(X2, X0, 0);
        a.ret();
        a.bind(slow);
        saveRegs(a, {X19, X20, X21, X22, X23});
        a.mov(X19, X0);       // arr
        a.mov(X20, X1);       // value bits
        a.ldr(X21, X19, 0);   // len
        a.ldr(X22, X19, 8);   // cap
        std::string oom = a.newLabel("bpush_oom");
        a.movImm(X9, kMaxBarrCap);
        a.cmp(X21, X9);
        a.bcond(CS, oom);     // len >= kMaxBarrCap: no room for len+1
        std::string capZero = a.newLabel("bpush_capzero");
        std::string capSet = a.newLabel("bpush_capset");
        a.cbz(X22, capZero);
        a.movImm(X9, kMaxBarrCap / 2);
        a.cmp(X22, X9);
        a.bcond(HI, oom);     // cap*2 would exceed kMaxBarrCap
        a.add(X23, X22, X22); // newcap = cap * 2
        a.b(capSet);
        a.bind(capZero);
        a.movz(X23, 4);
        a.bind(capSet);
        a.addi(X9, X21, 1);   // need = len + 1 (<= kMaxBarrCap)
        a.cmp(X23, X9);
        a.csel(X23, X9, X23, CC);  // newcap = max(newcap, len + 1)
        emitBarrPayloadBytes(a, X1, X23, X9);
        a.addi(X1, X1, 16);
        a.mov(X0, X19);
        a.bl("h_rt_realloc");
        a.mov(X19, X0);
        a.str(X23, X19, 8);   // cap = newcap
        // Zero words [ceil(oldcap/64), ceil(newcap/64)).
        a.addi(X9, X22, 63);
        a.movImm(X10, 6);
        a.lsrv(X9, X9, X10);  // oldWords
        a.addi(X10, X23, 63);
        a.movImm(X11, 6);
        a.lsrv(X10, X10, X11);  // newWords
        a.sub(X10, X10, X9);    // count
        a.movImm(X11, 3);
        a.lslv(X9, X9, X11);    // oldWords * 8
        a.addi(X11, X19, 16);
        a.add(X9, X11, X9);
        std::string zloop = a.newLabel("bpush_zloop");
        std::string zdone = a.newLabel("bpush_zdone");
        a.bind(zloop);
        a.cbz(X10, zdone);
        a.str(XZR, X9, 0);
        a.addi(X9, X9, 8);
        a.subi(X10, X10, 1);
        a.b(zloop);
        a.bind(zdone);
        // Store at old len, then publish len + 1.
        emitBarrStoreBit(a, X19, X21, X20, X9, X10, X11);
        a.addi(X21, X21, 1);
        a.str(X21, X19, 0);
        a.mov(X0, X19);
        restoreRegs(a, {X19, X20, X21, X22, X23});
        a.ret();
        a.bind(oom);
        a.movAbs(X0, rt.msgOom);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
    }

    // h_rt_barr_filled(x0 = value bits, x1 = n) -> array
    {
        a.bind("h_rt_barr_filled");
        saveRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);       // value bits
        a.mov(X20, X1);       // n
        std::string ok = a.newLabel("bfill_ok");
        a.cmpi(X20, 0);
        a.bcond(GE, ok);
        a.movAbs(X0, rt.msgFilled);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
        a.bind(ok);
        a.mov(X0, X20);
        a.bl("h_rt_barr_new");  // validates upper limit; words zeroed
        a.mov(X21, X0);
        a.str(X20, X21, 0);     // len = n
        std::string done = a.newLabel("bfill_done");
        a.cmpi(X19, 0);
        a.bcond(EQ, done);      // false fill: zeroed words are already correct
        // True fill: full words = n >> 6 get all-ones, the partial tail word
        // gets (1 << (n & 63)) - 1 (bits above n stay zero).
        a.movImm(X9, 6);
        a.lsrv(X22, X20, X9);
        a.addi(X10, X21, 16);
        a.movImm(X11, 0xFFFFFFFFFFFFFFFFULL);
        std::string wloop = a.newLabel("bfill_wloop");
        std::string wdone = a.newLabel("bfill_wdone");
        a.bind(wloop);
        a.cbz(X22, wdone);
        a.str(X11, X10, 0);
        a.addi(X10, X10, 8);
        a.subi(X22, X22, 1);
        a.b(wloop);
        a.bind(wdone);
        a.movImm(X9, 63);
        a.and_(X22, X20, X9);
        std::string tailDone = a.newLabel("bfill_taildone");
        a.cbz(X22, tailDone);
        a.movz(X9, 1);
        a.lslv(X9, X9, X22);
        a.subi(X9, X9, 1);
        a.str(X9, X10, 0);
        a.bind(tailDone);
        a.bind(done);
        a.mov(X0, X21);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // h_rt_barr_sort(x0 = array): in-place ascending sort of Bool bits
    // (false < true). Counting pass finds the number of true bits, then
    // writes zeros followed by ones. Only bits [0, len) are touched.
    {
        a.bind("h_rt_barr_sort");
        a.ldr(X1, X0, 0);  // len
        std::string done = a.newLabel("bsort_done");
        a.cmpi(X1, 2);
        a.bcond(LT, done);
        a.movz(X2, 0);       // ones count
        a.movz(X4, 0);       // i
        std::string count = a.newLabel("bsort_count");
        std::string countDone = a.newLabel("bsort_countdone");
        a.bind(count);
        a.cmp(X4, X1);
        a.bcond(GE, countDone);
        emitBarrLoadBit(a, X0, X4, X5, X9, X10);
        a.add(X2, X2, X5);
        a.addi(X4, X4, 1);
        a.b(count);
        a.bind(countDone);
        a.sub(X3, X1, X2);   // zeros = len - ones
        // zeros at [0, X3)
        a.movz(X4, 0);
        a.movz(X11, 0);
        std::string zloop = a.newLabel("bsort_zloop");
        std::string zdone = a.newLabel("bsort_zdone");
        a.bind(zloop);
        a.cmp(X4, X3);
        a.bcond(GE, zdone);
        emitBarrStoreBit(a, X0, X4, X11, X9, X10, X12);
        a.addi(X4, X4, 1);
        a.b(zloop);
        a.bind(zdone);
        // ones at [X3, len)
        a.movz(X11, 1);
        std::string oloop = a.newLabel("bsort_oloop");
        std::string odone = a.newLabel("bsort_odone");
        a.bind(oloop);
        a.cmp(X4, X1);
        a.bcond(GE, odone);
        emitBarrStoreBit(a, X0, X4, X11, X9, X10, X12);
        a.addi(X4, X4, 1);
        a.b(oloop);
        a.bind(odone);
        a.bind(done);
        a.ret();
    }

    // h_rt_barr_from_slots(x0 = ordinary 8-byte-slot array) -> bit array
    // Same length; each slot becomes one bit (nonzero -> true, also clears
    // the tail bits of the new array since h_rt_barr_new zeroes its words).
    // Used to adapt the runtime map keys()/values() helpers when the element
    // type is Bool.
    {
        a.bind("h_rt_barr_from_slots");
        saveRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);       // src
        a.ldr(X20, X19, 0);   // len
        a.mov(X0, X20);
        a.bl("h_rt_barr_new");
        a.mov(X21, X0);       // dst
        a.str(X20, X21, 0);
        a.addi(X10, X19, 16);  // src data base (8-byte slots)
        a.movz(X22, 0);
        std::string loop = a.newLabel("bfs_loop");
        std::string skip = a.newLabel("bfs_skip");
        std::string done = a.newLabel("bfs_done");
        a.bind(loop);
        a.cmp(X22, X20);
        a.bcond(GE, done);
        a.ldrReg(X9, X10, X22);
        a.cbz(X9, skip);
        emitBarrStoreBit(a, X21, X22, X9, X11, X12, X13);
        a.bind(skip);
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

    // Conservative mark-sweep collector helpers (h_gc_init_meta,
    // h_gc_collect, h_gc_mark_word, h_gc_work_grow). See native_gc.hpp and
    // docs/GC_DESIGN.md. They never call h_rt_alloc; the mark stack is
    // mmap'd directly on demand.
    hgc::emitNativeGcRuntime(a);

    return rt;
}

void emitNativeStart(a64::Asm& a, const NativeRuntimeHooks& hooks) {
    using namespace a64;
    a.bind("_start");
    // Capture the main thread's initial stack pointer before any call, so
    // the collector can scan the complete live stack [current SP, h_stack_top).
    a.movAbs(X9, "h_stack_top");
    // STR with Rt=31 stores XZR, not SP, so copy SP through a scratch reg.
    a.addi(X10, SP, 0);
    a.str(X10, X9, 0);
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
    if (!hooks.allocatorFactory.empty()) {
        // Construct the #[global_allocator] value once, before h_main. Until
        // h_alloc_ready is set, allocations made by the factory (the
        // allocator struct itself, its Atomic* cells, any captured values)
        // use the bootstrap bump allocator; every allocation after this point
        // (including worker-thread and runtime allocations) goes through the
        // user allocator hooks (SPEC §14.7).
        a.bl(hooks.allocatorFactory);
        a.movAbs(X9, "h_alloc_self");
        a.str(X0, X9, 0);
        a.movz(X9, 1);
        a.movAbs(X10, "h_alloc_ready");
        a.str(X9, X10, 0);
    }
    a.bl("h_main");
    a.bl("h_rt_exit");
    a.brk(0);
}
