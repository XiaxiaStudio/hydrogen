#include "native_rt_thread.hpp"

#include <vector>

// Thread / JoinHandle / Channel runtime for the Hydrogen native backend,
// emitted as AArch64 machine code. See native_rt_thread.hpp for the layout,
// ABI, label contracts and limitations.
//
// Register discipline in this file:
//   * The current thread's ThreadState pointer lives in TPIDR_EL0 (0 on the
//     main thread), installed by clone(CLONE_SETTLS) and re-asserted on child
//     entry. Runtime routines never modify TPIDR_EL0; only the spawn child
//     branch sets it, and emitNativeStart clears it for the main thread.
//   * Callee-saved registers used inside a public routine (X19, X21-X28) are
//     saved/restored with saveRegs/restoreRegs; X19-X28 and SP are therefore
//     preserved at every public boundary. X20 is a normal callee-saved
//     register (never treated specially).
//   * Internal helpers only touch X0-X13 so callers may keep values in X14-X18.
//   * Spinlocks and handshakes use ldaxr/stlxr/ldar/stlr + dmb ish, and the
//     futex syscall for blocking waits.

namespace {

using namespace a64;

static_assert(H_TS_CLOSURE % 8 == 0 && H_TS_STACK_BASE % 8 == 0 &&
                  H_TS_STACK_SIZE % 8 == 0 && H_TS_ERROR % 8 == 0 &&
                  H_TS_DONE % 8 == 0 && H_TS_TID % 8 == 0 && H_TS_SIZE == 64,
              "thread state offsets must be 8-byte aligned");
static_assert(H_CH_LOCK % 8 == 0 && H_CH_HEAD % 8 == 0 && H_CH_TAIL % 8 == 0 &&
                  H_CH_CLOSED % 8 == 0 && H_CH_SEQ % 8 == 0 && H_CH_CAP % 8 == 0 &&
                  H_CH_COUNT % 8 == 0 && H_CH_SIZE == 56,
              "channel offsets must be 8-byte aligned");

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

// Linux AArch64 clone flags for a pthread-like thread:
// CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD |
// CLONE_SYSVSEM | CLONE_SETTLS = 0x100 | 0x200 | 0x400 | 0x800 | 0x10000 |
// 0x40000 | 0x80000. CLONE_SETTLS installs the ThreadState* passed in the tls
// argument (syscall argument x3 on arm64; x4 is child_tidptr) into the child's
// TPIDR_EL0, which is how h_rt_panic identifies the current worker thread.
constexpr uint64_t CLONE_THREAD_FLAGS = (1ULL << 8) | (1ULL << 9) | (1ULL << 10) |
                                         (1ULL << 11) | (1ULL << 16) | (1ULL << 18) |
                                         (1ULL << 19);

// Syscall errors are returned as -errno in the top page (unsigned >= this).
constexpr uint64_t ERR_PAGE_MASK = 0xFFFFFFFFFFFFF000ULL;
constexpr uint64_t INT_MAX_VAL = 0x7FFFFFFFULL;

}  // namespace

void emitNativeThreadRuntime(Asm& a) {
    // H strings (length header at label, bytes at label+8) for panic messages
    // raised by this module. h_rt_panic expects the data pointer (label+8).
    std::string msgSendClosed = a.addString("send() on a closed channel");
    std::string msgRecvClosed = a.addString("recv() on a closed empty channel");
    std::string msgCap = a.addString("channel capacity must be positive");
    std::string msgStackFail = a.addString("out of memory");
    std::string msgCloneFail = a.addString("failed to create thread");
    std::string msgMutexSelfDead = a.addString("cannot lock a Mutex already held by this thread");
    std::string msgMutexUnlockNotHeld =
        a.addString("cannot unlock a Mutex not held by this thread");
    std::string msgRwReadSelfDead =
        a.addString("cannot read-lock a RwLock while this thread holds its write lock");
    std::string msgRwWriteSelfDead =
        a.addString("cannot write-lock a RwLock already held by this thread");
    std::string msgRwReadUnlock = a.addString("cannot unlock a RwLock not held for reading");
    std::string msgRwWriteUnlock = a.addString("cannot unlock a RwLock not held for writing");

    // =====================================================================
    // Internal helpers (not part of the public ABI; only touch X0-X13)
    // =====================================================================

    // h_rt_thread__lock(x0 = lock word address): acquire a test-and-test-and-set
    // spinlock with acquire semantics. Preserves X19-X30 and SP; clobbers
    // X9-X13. On contention it spins on a plain load (no exclusive monitor
    // traffic) and yields.
    {
        a.bind("h_rt_thread__lock");
        std::string tryLoop = a.newLabel("lk_try");
        std::string busy = a.newLabel("lk_busy");
        a.movz(X11, 1);
        a.bind(tryLoop);
        a.ldaxr(X12, X0);
        a.cbnz(X12, busy);
        a.stlxr(X13, X11, X0);
        a.cbnz(X13, tryLoop);
        a.ret();
        a.bind(busy);
        a.clrex();
        a.yield();
        a.ldr(X12, X0, 0);
        a.cbnz(X12, busy);
        a.b(tryLoop);
    }

    // h_rt_thread__unlock(x0 = lock word address): release with stlr.
    {
        a.bind("h_rt_thread__unlock");
        a.movz(X9, 0);
        a.stlr(X9, X0);
        a.ret();
    }

    // h_rt_thread__wake(x0 = futex word address): FUTEX_WAKE, INT_MAX.
    // Used after a send/close to wake receivers blocked in recv.
    {
        a.bind("h_rt_thread__wake");
        a.movz(X1, 1);  // FUTEX_WAKE
        a.movImm(X2, INT_MAX_VAL);
        a.movz(X3, 0);
        a.movz(X4, 0);
        a.movz(X5, 0);
        a.movz(X8, 98);  // futex
        a.svc(0);
        a.ret();
    }

    // h_rt_thread__wait(x0 = futex word address, x1 = expected value):
    // FUTEX_WAIT with NULL timeout. Returns 0 on wake, or a negative errno
    // (-EAGAIN when the word already changed, -EINTR on a signal, ...). Callers
    // always re-check state under the lock afterwards, so EAGAIN/EINTR just
    // make the caller loop and re-test.
    {
        a.bind("h_rt_thread__wait");
        a.mov(X2, X1);
        a.movz(X1, 0);  // FUTEX_WAIT
        a.movz(X3, 0);
        a.movz(X4, 0);
        a.movz(X5, 0);
        a.movz(X8, 98);  // futex
        a.svc(0);
        a.ret();
    }

    // =====================================================================
    // Threads
    // =====================================================================

    // h_rt_thread_spawn(x0 = closure) -> x0 = handle (ThreadState pointer)
    {
        a.bind("h_rt_thread_spawn");
        saveRegs(a, {X19, X21, X22, X23});
        std::string child = a.newLabel("spawn_child");
        std::string childHalt = a.newLabel("spawn_childhalt");
        std::string cloneFail = a.newLabel("spawn_clonefail");
        std::string stackFail = a.newLabel("spawn_stackfail");

        a.mov(X19, X0);  // closure
        a.movz(X0, H_TS_SIZE);
        a.bl("h_rt_alloc");
        a.mov(X21, X0);  // state
        // Zero the whole state block, then install the closure pointer.
        a.movz(X9, 0);
        for (uint32_t off = 0; off < H_TS_SIZE; off += 8) a.str(X9, X21, off);
        a.str(X19, X21, H_TS_CLOSURE);

        // Dedicated stack: mmap(NULL, 1 MiB, RW, PRIVATE|ANONYMOUS, -1, 0).
        a.movz(X0, 0);
        a.movImm(X1, H_THREAD_STACK_BYTES);
        a.movz(X2, 3);     // PROT_READ | PROT_WRITE
        a.movz(X3, 0x22);  // MAP_PRIVATE | MAP_ANONYMOUS
        a.movImm(X4, 0xFFFFFFFFFFFFFFFFULL);
        a.movz(X5, 0);
        a.movz(X8, 222);  // mmap
        a.svc(0);
        a.movImm(X9, ERR_PAGE_MASK);
        a.cmp(X0, X9);
        a.bcond(CS, stackFail);
        a.mov(X22, X0);  // stack base
        a.movImm(X9, H_THREAD_STACK_BYTES);
        a.str(X22, X21, H_TS_STACK_BASE);
        a.str(X9, X21, H_TS_STACK_SIZE);
        a.add(X23, X22, X9);  // stack top (page aligned, hence 16-byte aligned)

        // Count the child as live before clone(2) so it can never decrement
        // before the increment is visible. h_rt_live_inc atomically adds 1
        // to h_thread_count (the GC's "no worker alive" gate); the clone
        // failure path below undoes it and every worker exit path decrements.
        a.bl("h_rt_live_inc");

        // clone(flags, stack_top, 0, state, 0). The child resumes after svc
        // with x0 == 0 and SP == stack_top; the parent receives the child tid.
        // CLONE_SETTLS installs state into the child's TPIDR_EL0.
        a.movImm(X0, CLONE_THREAD_FLAGS);
        a.mov(X1, X23);
        a.movz(X2, 0);    // parent_tidptr
        a.mov(X3, X21);   // tls = ThreadState*
        a.movz(X4, 0);    // child_tidptr
        a.movz(X8, 220);  // clone
        a.dmbIsh();       // publish state->closure (and the closure contents)
        a.svc(0);
        a.cbz(X0, child);
        a.movImm(X9, ERR_PAGE_MASK);
        a.cmp(X0, X9);
        a.bcond(CS, cloneFail);
        a.str(X0, X21, H_TS_TID);
        a.mov(X0, X21);
        restoreRegs(a, {X19, X21, X22, X23});
        a.ret();

        // ---- child branch (SP is already the new stack top) -------------
        a.bind(child);
        // The kernel already installed state in TPIDR_EL0 via CLONE_SETTLS;
        // re-assert it here as cheap insurance, then invoke the closure.
        a.msrTpidrEl0(X21);
        a.dmbIsh();
        a.ldr(X9, X21, H_TS_CLOSURE);
        a.addi(X8, X9, 8);  // X8 = capture area, X9 = closure object
        for (int r = X0; r <= X7; ++r) a.movz(r, 0);
        a.movz(X29, 0);
        a.ldr(X16, X9, 0);  // code address
        a.blr(X16);
        // Normal completion: locate our state via TPIDR_EL0, publish done = 1
        // (release), wake joiners, then exit only this thread. The dmb orders
        // the closure's own stores (results written to shared memory) before
        // the done flag is visible.
        a.mrsTpidrEl0(X9);
        a.dmbIsh();
        a.movz(X1, 1);
        a.addi(X10, X9, H_TS_DONE);
        a.stlr(X1, X10);
        a.addi(X0, X9, H_TS_DONE);
        a.bl("h_rt_thread__wake");
        // The closure is done and the result/done flag is published; nothing
        // touches the H heap from here on. Drop out of the live-worker count
        // so the main thread's collector may run again.
        a.bl("h_rt_live_dec");
        a.movz(X0, 0);
        a.movz(X8, 93);  // exit (thread)
        a.svc(0);
        a.bind(childHalt);
        a.b(childHalt);

        // ---- failure paths (no lock is held) ---------------------------
        a.bind(cloneFail);
        a.bl("h_rt_live_dec");  // undo the pre-clone increment
        restoreRegs(a, {X19, X21, X22, X23});
        a.movAbs(X0, msgCloneFail);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");

        a.bind(stackFail);
        restoreRegs(a, {X19, X21, X22, X23});
        a.movAbs(X0, msgStackFail);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
    }

    // h_rt_thread_join_capture(x0 = handle) -> x0 = error msg ptr or 0
    // Blocks until done, then atomically claims (loads and clears) the error
    // field. Never panics, so a second call returns 0 and the process keeps
    // running. Used by join and by the native test mode.
    {
        a.bind("h_rt_thread_join_capture");
        saveRegs(a, {X19});
        std::string none = a.newLabel("jcap_none");
        std::string wait = a.newLabel("jcap_wait");
        std::string done = a.newLabel("jcap_done");
        std::string claim = a.newLabel("jcap_claim");
        a.mov(X19, X0);
        a.cbz(X19, none);
        a.addi(X13, X19, H_TS_DONE);
        a.bind(wait);
        a.ldar(X9, X13);  // acquire: pairs with the worker's release of done
        a.cbnz(X9, done);
        a.mov(X0, X13);
        a.movz(X1, 0);  // expected done value
        a.bl("h_rt_thread__wait");
        a.b(wait);
        a.bind(done);
        // Claim the error field: atomically load and clear it so exactly one
        // joiner observes a worker panic and repeated joins return 0.
        a.addi(X13, X19, H_TS_ERROR);
        a.movz(X12, 0);
        a.bind(claim);
        a.ldaxr(X10, X13);
        a.stlxr(X11, X12, X13);
        a.cbnz(X11, claim);
        a.mov(X0, X10);
        restoreRegs(a, {X19});
        a.ret();
        a.bind(none);
        a.movz(X0, 0);
        restoreRegs(a, {X19});
        a.ret();
    }

    // h_rt_thread_join(x0 = handle) -> x0 = 0
    // join_capture + re-panic on the calling thread when the worker panicked.
    {
        a.bind("h_rt_thread_join");
        std::string ok = a.newLabel("join_ok");
        a.stpPre(X29, X30, SP, -16);
        a.bl("h_rt_thread_join_capture");
        a.ldpPost(X29, X30, SP, 16);
        a.cbz(X0, ok);
        a.b("h_rt_panic");  // X0 already holds the H string data pointer
        a.bind(ok);
        a.movz(X0, 0);
        a.ret();
    }

    // =====================================================================
    // Channels
    // =====================================================================
    //
    // Channel layout (H_CH_*, see native_rt_thread.hpp):
    //   lock, head, tail, closed, seq, cap, count.
    // cap == 0 means unbounded; cap > 0 bounds count to cap. The single seq
    // word is the futex word for BOTH receivers (wait for data/close) and
    // senders (wait for space/close): every enqueue, every dequeue on a
    // bounded channel and every close bumps seq under the lock before waking
    // all waiters (FUTEX_WAKE INT_MAX), so a lost wakeup is impossible and
    // each waiter re-checks the real state under the lock after waking.
    // Unbounded channels never block senders, so recv/try_recv only bump seq
    // (and issue a wake) when cap != 0.

    // h_rt_channel__alloc(x0 = cap) -> x0 = Channel pointer
    // Internal helper: allocates a zeroed channel and stores cap (0 = unbounded,
    // > 0 = bounded). Performs no validation; callers validate first.
    {
        a.bind("h_rt_channel__alloc");
        saveRegs(a, {X19});
        a.mov(X19, X0);
        a.movz(X0, H_CH_SIZE);
        a.bl("h_rt_alloc");
        a.movz(X9, 0);
        for (uint32_t off = 0; off < H_CH_SIZE; off += 8) a.str(X9, X0, off);
        a.str(X19, X0, H_CH_CAP);
        restoreRegs(a, {X19});
        a.ret();
    }

    // h_rt_channel_new() -> x0 = Channel pointer (legacy ABI: unbounded)
    // Ignores X0 so old callers that never set up a capacity argument keep
    // working. No-arg channel<T>() lowers here.
    {
        a.bind("h_rt_channel_new");
        a.movz(X0, 0);
        a.b("h_rt_channel__alloc");
    }

    // h_rt_channel_new_cap(x0 = capacity) -> x0 = Channel pointer
    // capacity <= 0 panics ("channel capacity must be positive"); capacity > 0
    // creates a bounded channel. channel<T>(capacity) lowers here.
    {
        a.bind("h_rt_channel_new_cap");
        saveRegs(a, {X19});
        std::string ok = a.newLabel("chnew_ok");
        a.mov(X19, X0);
        a.cmpi(X19, 0);
        a.bcond(GT, ok);
        // Invalid capacity: release nothing (no lock held) and panic.
        restoreRegs(a, {X19});
        a.movAbs(X0, msgCap);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
        a.bind(ok);
        a.mov(X0, X19);
        restoreRegs(a, {X19});
        a.b("h_rt_channel__alloc");
    }

    // h_rt_channel_send(x0 = ch, x1 = value, x2 = clone_fn) -> (void)
    // Blocks while a bounded channel is full (waiting for a dequeue or close).
    // If the channel is closed (before or while waiting), releases the lock
    // and panics("send() on a closed channel").
    {
        a.bind("h_rt_channel_send");
        saveRegs(a, {X19, X21, X22, X23, X24});
        std::string noClone = a.newLabel("send_noclone");
        std::string loop = a.newLabel("send_loop");
        std::string closed = a.newLabel("send_closed");
        std::string hasTail = a.newLabel("send_hastail");
        std::string setTail = a.newLabel("send_settail");
        std::string notFull = a.newLabel("send_notfull");
        a.mov(X19, X0);  // ch
        a.mov(X21, X1);  // value
        a.mov(X22, X2);  // clone_fn
        // Clone first (outside the lock), as required by the value semantics.
        a.cbz(X22, noClone);
        a.mov(X0, X21);
        a.blr(X22);
        a.mov(X21, X0);
        a.bind(noClone);
        // Allocate the node before taking the channel lock so a possible OOM
        // panic can never happen while the channel lock is held. The node is
        // reused across blocking retries.
        a.movz(X0, H_NODE_SIZE);
        a.bl("h_rt_alloc");
        a.mov(X23, X0);
        a.str(X21, X23, H_NODE_VALUE);
        a.movz(X9, 0);
        a.str(X9, X23, H_NODE_NEXT);
        // Lock and re-check state; after a wait we loop back here.
        a.bind(loop);
        a.mov(X0, X19);
        a.bl("h_rt_thread__lock");
        a.ldr(X9, X19, H_CH_CLOSED);
        a.cbnz(X9, closed);
        // Bounded: wait while count >= cap. Snapshot seq under the lock,
        // unlock, then futex-wait until seq changes; a receiver/close bumps
        // seq under the lock before waking, so if it wins the race our
        // FUTEX_WAIT returns EAGAIN and we re-check.
        a.ldr(X9, X19, H_CH_CAP);
        a.cbz(X9, notFull);
        a.ldr(X10, X19, H_CH_COUNT);
        a.cmp(X10, X9);
        a.bcond(LT, notFull);
        a.ldr(X24, X19, H_CH_SEQ);
        a.mov(X0, X19);
        a.bl("h_rt_thread__unlock");
        a.addi(X0, X19, H_CH_SEQ);
        a.mov(X1, X24);
        a.bl("h_rt_thread__wait");
        a.b(loop);
        a.bind(notFull);
        // Append at tail.
        a.ldr(X10, X19, H_CH_TAIL);
        a.cbnz(X10, hasTail);
        a.str(X23, X19, H_CH_HEAD);
        a.b(setTail);
        a.bind(hasTail);
        a.str(X23, X10, H_NODE_NEXT);
        a.bind(setTail);
        a.str(X23, X19, H_CH_TAIL);
        a.ldr(X10, X19, H_CH_COUNT);
        a.addi(X10, X10, 1);
        a.str(X10, X19, H_CH_COUNT);
        // Bump seq under the lock so a receiver cannot sleep through this send.
        a.ldr(X11, X19, H_CH_SEQ);
        a.addi(X11, X11, 1);
        a.str(X11, X19, H_CH_SEQ);
        a.mov(X0, X19);
        a.bl("h_rt_thread__unlock");
        a.addi(X0, X19, H_CH_SEQ);
        a.bl("h_rt_thread__wake");
        restoreRegs(a, {X19, X21, X22, X23, X24});
        a.ret();
        a.bind(closed);
        // Release the lock BEFORE panicking (panic path must hold no locks).
        a.mov(X0, X19);
        a.bl("h_rt_thread__unlock");
        restoreRegs(a, {X19, X21, X22, X23, X24});
        a.movAbs(X0, msgSendClosed);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
    }

    // h_rt_channel_try_send(x0 = ch, x1 = value, x2 = clone_fn) -> x0 = 0/1
    // Non-blocking: x0 = 1 when enqueued, 0 when a bounded channel is full.
    // Panics("send() on a closed channel") like send() when closed.
    {
        a.bind("h_rt_channel_try_send");
        saveRegs(a, {X19, X21, X22, X23});
        std::string noClone = a.newLabel("trysend_noclone");
        std::string closed = a.newLabel("trysend_closed");
        std::string hasTail = a.newLabel("trysend_hastail");
        std::string setTail = a.newLabel("trysend_settail");
        std::string full = a.newLabel("trysend_full");
        std::string enqueue = a.newLabel("trysend_enqueue");
        a.mov(X19, X0);  // ch
        a.mov(X21, X1);  // value
        a.mov(X22, X2);  // clone_fn
        // Clone and allocate before taking the lock (panic-safe, like send).
        a.cbz(X22, noClone);
        a.mov(X0, X21);
        a.blr(X22);
        a.mov(X21, X0);
        a.bind(noClone);
        a.movz(X0, H_NODE_SIZE);
        a.bl("h_rt_alloc");
        a.mov(X23, X0);
        a.str(X21, X23, H_NODE_VALUE);
        a.movz(X9, 0);
        a.str(X9, X23, H_NODE_NEXT);
        a.mov(X0, X19);
        a.bl("h_rt_thread__lock");
        a.ldr(X9, X19, H_CH_CLOSED);
        a.cbnz(X9, closed);
        a.ldr(X9, X19, H_CH_CAP);
        a.cbz(X9, enqueue);
        a.ldr(X10, X19, H_CH_COUNT);
        a.cmp(X10, X9);
        a.bcond(GE, full);
        a.bind(enqueue);
        a.ldr(X10, X19, H_CH_TAIL);
        a.cbnz(X10, hasTail);
        a.str(X23, X19, H_CH_HEAD);
        a.b(setTail);
        a.bind(hasTail);
        a.str(X23, X10, H_NODE_NEXT);
        a.bind(setTail);
        a.str(X23, X19, H_CH_TAIL);
        a.ldr(X10, X19, H_CH_COUNT);
        a.addi(X10, X10, 1);
        a.str(X10, X19, H_CH_COUNT);
        a.ldr(X11, X19, H_CH_SEQ);
        a.addi(X11, X11, 1);
        a.str(X11, X19, H_CH_SEQ);
        a.mov(X0, X19);
        a.bl("h_rt_thread__unlock");
        a.addi(X0, X19, H_CH_SEQ);
        a.bl("h_rt_thread__wake");
        a.movz(X0, 1);
        restoreRegs(a, {X19, X21, X22, X23});
        a.ret();
        a.bind(full);
        // Bounded and full: drop the (unused) node and report failure. The
        // bump allocator never frees, so the node is simply abandoned.
        a.mov(X0, X19);
        a.bl("h_rt_thread__unlock");
        a.movz(X0, 0);
        restoreRegs(a, {X19, X21, X22, X23});
        a.ret();
        a.bind(closed);
        a.mov(X0, X19);
        a.bl("h_rt_thread__unlock");
        restoreRegs(a, {X19, X21, X22, X23});
        a.movAbs(X0, msgSendClosed);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
    }

    // h_rt_channel_recv(x0 = ch) -> x0 = value (blocks; FIFO)
    {
        a.bind("h_rt_channel_recv");
        saveRegs(a, {X19, X21, X22});
        std::string loop = a.newLabel("recv_loop");
        std::string have = a.newLabel("recv_have");
        std::string closed = a.newLabel("recv_closed");
        std::string nonempty = a.newLabel("recv_nonempty");
        std::string bounded = a.newLabel("recv_bounded");
        std::string noWake = a.newLabel("recv_nowake");
        std::string noWakeDone = a.newLabel("recv_nowakedone");
        a.mov(X19, X0);
        a.bind(loop);
        a.mov(X0, X19);
        a.bl("h_rt_thread__lock");
        a.ldr(X9, X19, H_CH_HEAD);
        a.cbnz(X9, have);
        a.ldr(X10, X19, H_CH_CLOSED);
        a.cbnz(X10, closed);
        // Empty and open: snapshot seq under the lock, unlock, then sleep until
        // seq changes. A sender bumps seq under the lock before waking, so if
        // it wins the race our FUTEX_WAIT returns EAGAIN and we re-check.
        a.ldr(X21, X19, H_CH_SEQ);
        a.mov(X0, X19);
        a.bl("h_rt_thread__unlock");
        a.addi(X0, X19, H_CH_SEQ);
        a.mov(X1, X21);
        a.bl("h_rt_thread__wait");
        a.b(loop);
        a.bind(have);
        a.ldr(X21, X9, H_NODE_VALUE);
        a.ldr(X10, X9, H_NODE_NEXT);
        a.str(X10, X19, H_CH_HEAD);
        a.cbnz(X10, nonempty);
        a.movz(X11, 0);
        a.str(X11, X19, H_CH_TAIL);
        a.bind(nonempty);
        // Decrement the queue count (len()).
        a.ldr(X11, X19, H_CH_COUNT);
        a.subi(X11, X11, 1);
        a.str(X11, X19, H_CH_COUNT);
        // A freed slot on a bounded channel may unblock a sender: bump seq
        // under the lock and wake all waiters after unlocking. Unbounded
        // channels have no blocked senders, so they skip both.
        a.movz(X22, 0);
        a.ldr(X11, X19, H_CH_CAP);
        a.cbz(X11, noWake);
        a.ldr(X11, X19, H_CH_SEQ);
        a.addi(X11, X11, 1);
        a.str(X11, X19, H_CH_SEQ);
        a.movz(X22, 1);
        a.bind(noWake);
        a.mov(X0, X19);
        a.bl("h_rt_thread__unlock");
        a.cbz(X22, noWakeDone);
        a.addi(X0, X19, H_CH_SEQ);
        a.bl("h_rt_thread__wake");
        a.bind(noWakeDone);
        a.mov(X0, X21);
        restoreRegs(a, {X19, X21, X22});
        a.ret();
        a.bind(closed);
        a.mov(X0, X19);
        a.bl("h_rt_thread__unlock");
        restoreRegs(a, {X19, X21, X22});
        a.movAbs(X0, msgRecvClosed);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
    }

    // h_rt_channel_try_recv(x0 = ch) -> x0 = Option block [tag, payload]
    {
        a.bind("h_rt_channel_try_recv");
        saveRegs(a, {X19, X21, X22, X23});
        std::string none = a.newLabel("try_none");
        std::string nonempty = a.newLabel("try_nonempty");
        std::string noWake = a.newLabel("try_nowake");
        std::string noWakeDone = a.newLabel("try_nowakedone");
        a.mov(X19, X0);
        a.mov(X0, X19);
        a.bl("h_rt_thread__lock");
        a.ldr(X9, X19, H_CH_HEAD);
        a.cbz(X9, none);
        a.ldr(X21, X9, H_NODE_VALUE);
        a.ldr(X10, X9, H_NODE_NEXT);
        a.str(X10, X19, H_CH_HEAD);
        a.cbnz(X10, nonempty);
        a.movz(X11, 0);
        a.str(X11, X19, H_CH_TAIL);
        a.bind(nonempty);
        // Decrement the queue count (len()).
        a.ldr(X11, X19, H_CH_COUNT);
        a.subi(X11, X11, 1);
        a.str(X11, X19, H_CH_COUNT);
        // Freeing a slot on a bounded channel may unblock a blocked sender.
        a.movz(X23, 0);
        a.ldr(X11, X19, H_CH_CAP);
        a.cbz(X11, noWake);
        a.ldr(X11, X19, H_CH_SEQ);
        a.addi(X11, X11, 1);
        a.str(X11, X19, H_CH_SEQ);
        a.movz(X23, 1);
        a.bind(noWake);
        a.mov(X0, X19);
        a.bl("h_rt_thread__unlock");
        a.cbz(X23, noWakeDone);
        a.addi(X0, X19, H_CH_SEQ);
        a.bl("h_rt_thread__wake");
        a.bind(noWakeDone);
        // Build the Option block outside the lock (allocation may panic on OOM).
        a.movz(X0, H_OPTION_SIZE);
        a.bl("h_rt_alloc");
        a.mov(X22, X0);
        a.movz(X9, 0);  // tag: Some
        a.str(X9, X22, H_OPTION_TAG);
        a.str(X21, X22, H_OPTION_PAYLOAD);
        a.mov(X0, X22);
        restoreRegs(a, {X19, X21, X22, X23});
        a.ret();
        a.bind(none);
        a.mov(X0, X19);
        a.bl("h_rt_thread__unlock");
        a.movz(X0, H_OPTION_SIZE);
        a.bl("h_rt_alloc");
        a.mov(X22, X0);
        a.movz(X9, 1);  // tag: None
        a.str(X9, X22, H_OPTION_TAG);
        a.movz(X9, 0);
        a.str(X9, X22, H_OPTION_PAYLOAD);
        a.mov(X0, X22);
        restoreRegs(a, {X19, X21, X22, X23});
        a.ret();
    }

    // h_rt_channel_close(x0 = ch)
    // Sets closed = 1, bumps seq and futex-wakes ALL waiters (blocked receivers
    // and blocked bounded senders, which re-check and panic on send).
    {
        a.bind("h_rt_channel_close");
        saveRegs(a, {X19});
        a.mov(X19, X0);
        a.mov(X0, X19);
        a.bl("h_rt_thread__lock");
        a.movz(X9, 1);
        a.str(X9, X19, H_CH_CLOSED);
        a.ldr(X10, X19, H_CH_SEQ);
        a.addi(X10, X10, 1);
        a.str(X10, X19, H_CH_SEQ);
        a.mov(X0, X19);
        a.bl("h_rt_thread__unlock");
        a.addi(X0, X19, H_CH_SEQ);
        a.bl("h_rt_thread__wake");
        restoreRegs(a, {X19});
        a.ret();
    }

    // h_rt_channel_is_closed(x0 = ch) -> x0 = 0/1
    {
        a.bind("h_rt_channel_is_closed");
        saveRegs(a, {X19, X21});
        a.mov(X19, X0);
        a.mov(X0, X19);
        a.bl("h_rt_thread__lock");
        a.ldr(X21, X19, H_CH_CLOSED);
        a.mov(X0, X19);
        a.bl("h_rt_thread__unlock");
        a.cmpi(X21, 0);
        a.cset(X0, NE);
        restoreRegs(a, {X19, X21});
        a.ret();
    }

    // h_rt_channel_is_empty(x0 = ch) -> x0 = 0/1
    {
        a.bind("h_rt_channel_is_empty");
        saveRegs(a, {X19, X21});
        a.mov(X19, X0);
        a.mov(X0, X19);
        a.bl("h_rt_thread__lock");
        a.ldr(X21, X19, H_CH_HEAD);
        a.mov(X0, X19);
        a.bl("h_rt_thread__unlock");
        a.cmpi(X21, 0);
        a.cset(X0, EQ);
        restoreRegs(a, {X19, X21});
        a.ret();
    }

    // h_rt_channel_len(x0 = ch) -> x0 = number of queued values
    {
        a.bind("h_rt_channel_len");
        saveRegs(a, {X19, X21});
        a.mov(X19, X0);
        a.mov(X0, X19);
        a.bl("h_rt_thread__lock");
        a.ldr(X21, X19, H_CH_COUNT);
        a.mov(X0, X19);
        a.bl("h_rt_thread__unlock");
        a.mov(X0, X21);
        restoreRegs(a, {X19, X21});
        a.ret();
    }

    // =====================================================================
    // Synchronization primitives (Mutex / RwLock / Condvar / Once)
    // =====================================================================
    // See native_rt_thread.hpp for the cell layouts, futex protocols, owner
    // identity (TPIDR_EL0 + 1) and panic messages. All owner/self-deadlock
    // checks are ordered so a lock's owner field is cleared before the lock
    // word is released; a waiter can therefore never observe a stale owner.
    {
        // h_rt_sync__wake_one(x0 = futex word address): FUTEX_WAKE, 1 waiter.
        a.bind("h_rt_sync__wake_one");
        a.movz(X1, 1);
        a.movz(X2, 1);
        a.movz(X3, 0);
        a.movz(X4, 0);
        a.movz(X5, 0);
        a.movz(X8, 98);  // futex
        a.svc(0);
        a.ret();
    }

    // h_rt_mutex_new(x0 = payload bits) -> x0 = Mutex cell
    {
        a.bind("h_rt_mutex_new");
        saveRegs(a, {X19});
        a.mov(X19, X0);
        a.movz(X0, H_MTX_SIZE);
        a.bl("h_rt_alloc");
        a.movz(X9, 0);
        a.str(X9, X0, H_MTX_LOCK);
        a.str(X9, X0, H_MTX_OWNER);
        a.str(X9, X0, H_MTX_RESERVED);
        a.str(X19, X0, H_MTX_VALUE);
        restoreRegs(a, {X19});
        a.ret();
    }

    // h_rt_mutex_lock(x0 = m) -> x0 = m
    // Fast path: 0 -> 1 via ldaxr/stlxr. Slow path: mark waiters (1 -> 2),
    // park in futex_wait(lock, 2), re-check after every wake.
    {
        a.bind("h_rt_mutex_lock");
        saveRegs(a, {X19, X20});
        std::string fastLoop = a.newLabel("mtx_fast");
        std::string slow = a.newLabel("mtx_slow");
        std::string slowLoop = a.newLabel("mtx_slowloop");
        std::string tryClaim = a.newLabel("mtx_claim");
        std::string sleep = a.newLabel("mtx_sleep");
        std::string selfDead = a.newLabel("mtx_selfdead");
        a.mov(X19, X0);
        a.mrsTpidrEl0(X20);
        a.addi(X20, X20, 1);  // owner id: main == 1, worker == state + 1
        a.movz(X10, 1);
        a.bind(fastLoop);
        a.ldaxr(X11, X19);
        a.cbnz(X11, slow);
        a.stlxr(X12, X10, X19);
        a.cbnz(X12, fastLoop);
        a.addi(X9, X19, H_MTX_OWNER);
        a.stlr(X20, X9);
        a.mov(X0, X19);
        restoreRegs(a, {X19, X20});
        a.ret();

        a.bind(slow);
        a.clrex();
        // Self-deadlock: owner == this thread while the lock is held.
        a.addi(X9, X19, H_MTX_OWNER);
        a.ldar(X11, X9);
        a.cmp(X11, X20);
        a.bcond(EQ, selfDead);
        a.bind(slowLoop);
        a.ldaxr(X11, X19);
        a.cbz(X11, tryClaim);
        a.cmpi(X11, 1);
        a.bcond(NE, sleep);
        a.movz(X12, 2);
        a.stlxr(X13, X12, X19);
        a.cbnz(X13, slowLoop);
        a.bind(sleep);
        a.clrex();
        a.mov(X0, X19);
        a.movz(X1, 2);
        a.bl("h_rt_thread__wait");
        a.b(slowLoop);
        a.bind(tryClaim);
        a.movz(X10, 1);  // reload: the futex wait/syscall may clobber caller-saved regs
        a.stlxr(X13, X10, X19);
        a.cbnz(X13, slowLoop);
        a.addi(X9, X19, H_MTX_OWNER);
        a.stlr(X20, X9);
        a.mov(X0, X19);
        restoreRegs(a, {X19, X20});
        a.ret();

        a.bind(selfDead);
        restoreRegs(a, {X19, X20});
        a.movAbs(X0, msgMutexSelfDead);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
    }

    // h_rt_mutex_trylock(x0 = m) -> x0 = 1 acquired / 0 held
    {
        a.bind("h_rt_mutex_trylock");
        std::string fail = a.newLabel("mtx_try_fail");
        a.movz(X10, 1);
        a.ldaxr(X11, X0);
        a.cbnz(X11, fail);
        a.stlxr(X12, X10, X0);
        a.cbnz(X12, fail);
        a.mrsTpidrEl0(X13);
        a.addi(X13, X13, 1);
        a.addi(X9, X0, H_MTX_OWNER);
        a.stlr(X13, X9);
        a.movz(X0, 1);
        a.ret();
        a.bind(fail);
        a.clrex();
        a.movz(X0, 0);
        a.ret();
    }

    // h_rt_mutex_unlock(x0 = m) -> x0 = 0
    // Verifies this thread owns the lock, clears the owner, atomically
    // releases the lock word, and wakes all waiters when the old word was 2.
    {
        a.bind("h_rt_mutex_unlock");
        saveRegs(a, {X19});
        std::string loop = a.newLabel("mtx_unlock_loop");
        std::string noWake = a.newLabel("mtx_unlock_nowake");
        std::string notHeld = a.newLabel("mtx_unlock_notheld");
        a.mov(X19, X0);
        a.mrsTpidrEl0(X11);
        a.addi(X11, X11, 1);
        a.addi(X9, X19, H_MTX_OWNER);
        a.ldar(X12, X9);
        a.cmp(X12, X11);
        a.bcond(NE, notHeld);
        a.movz(X10, 0);
        a.stlr(X10, X9);  // clear owner before releasing the lock word
        a.bind(loop);
        a.ldaxr(X11, X19);
        a.cbz(X11, notHeld);
        a.stlxr(X12, X10, X19);  // release lock word to 0
        a.cbnz(X12, loop);
        a.cmpi(X11, 2);
        a.bcond(NE, noWake);
        a.mov(X0, X19);
        a.bl("h_rt_thread__wake");
        a.bind(noWake);
        a.movz(X0, 0);
        restoreRegs(a, {X19});
        a.ret();
        a.bind(notHeld);
        a.clrex();
        restoreRegs(a, {X19});
        a.movAbs(X0, msgMutexUnlockNotHeld);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
    }

    // h_rt_rwlock_new(x0 = payload bits) -> x0 = RwLock cell
    {
        a.bind("h_rt_rwlock_new");
        saveRegs(a, {X19});
        a.mov(X19, X0);
        a.movz(X0, H_RW_SIZE);
        a.bl("h_rt_alloc");
        a.movz(X9, 0);
        a.str(X9, X0, H_RW_STATE);
        a.str(X9, X0, H_RW_OWNER);
        a.str(X19, X0, H_RW_VALUE);
        restoreRegs(a, {X19});
        a.ret();
    }

    // h_rt_rwlock_read(x0 = rw) -> x0 = rw (read guard)
    {
        a.bind("h_rt_rwlock_read");
        saveRegs(a, {X19, X20});
        std::string loop = a.newLabel("rw_read_loop");
        std::string blocked = a.newLabel("rw_read_blocked");
        std::string selfDead = a.newLabel("rw_read_selfdead");
        a.mov(X19, X0);
        a.mrsTpidrEl0(X20);
        a.addi(X20, X20, 1);
        a.bind(loop);
        a.movImm(X12, H_RW_WRITER_BIT);
        a.ldaxr(X11, X19);
        a.and_(X13, X11, X12);
        a.cbnz(X13, blocked);
        a.addi(X10, X11, 1);
        a.stlxr(X13, X10, X19);
        a.cbnz(X13, loop);
        a.mov(X0, X19);
        restoreRegs(a, {X19, X20});
        a.ret();
        a.bind(blocked);
        a.clrex();
        a.addi(X9, X19, H_RW_OWNER);
        a.ldar(X14, X9);
        a.cmp(X14, X20);
        a.bcond(EQ, selfDead);
        a.mov(X0, X19);
        a.mov(X1, X11);  // expected state (low 32 bits compared by futex)
        a.bl("h_rt_thread__wait");
        a.b(loop);
        a.bind(selfDead);
        a.clrex();
        restoreRegs(a, {X19, X20});
        a.movAbs(X0, msgRwReadSelfDead);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
    }

    // h_rt_rwlock_try_read(x0 = rw) -> x0 = 1/0
    {
        a.bind("h_rt_rwlock_try_read");
        std::string loop = a.newLabel("rw_tryread_loop");
        std::string fail = a.newLabel("rw_tryread_fail");
        a.movImm(X12, H_RW_WRITER_BIT);
        a.bind(loop);
        a.ldaxr(X11, X0);
        a.and_(X13, X11, X12);
        a.cbnz(X13, fail);
        a.addi(X10, X11, 1);
        a.stlxr(X13, X10, X0);
        a.cbnz(X13, loop);
        a.movz(X0, 1);
        a.ret();
        a.bind(fail);
        a.clrex();
        a.movz(X0, 0);
        a.ret();
    }

    // h_rt_rwlock_read_unlock(x0 = rw) -> x0 = 0
    {
        a.bind("h_rt_rwlock_read_unlock");
        saveRegs(a, {X19});
        std::string loop = a.newLabel("rw_runlock_loop");
        std::string bad = a.newLabel("rw_runlock_bad");
        std::string noWake = a.newLabel("rw_runlock_nowake");
        a.mov(X19, X0);
        a.movImm(X12, H_RW_WRITER_BIT);
        a.bind(loop);
        a.ldaxr(X11, X19);
        a.cbz(X11, bad);
        a.and_(X13, X11, X12);
        a.cbnz(X13, bad);
        a.subi(X10, X11, 1);
        a.stlxr(X13, X10, X19);
        a.cbnz(X13, loop);
        a.cbnz(X10, noWake);  // readers remain; a writer only needs waking at 0
        a.mov(X0, X19);
        a.bl("h_rt_thread__wake");
        a.bind(noWake);
        a.movz(X0, 0);
        restoreRegs(a, {X19});
        a.ret();
        a.bind(bad);
        a.clrex();
        restoreRegs(a, {X19});
        a.movAbs(X0, msgRwReadUnlock);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
    }

    // h_rt_rwlock_write(x0 = rw) -> x0 = rw (write guard)
    {
        a.bind("h_rt_rwlock_write");
        saveRegs(a, {X19, X20});
        std::string loop = a.newLabel("rw_write_loop");
        std::string claim = a.newLabel("rw_write_claim");
        std::string selfDead = a.newLabel("rw_write_selfdead");
        a.mov(X19, X0);
        a.mrsTpidrEl0(X20);
        a.addi(X20, X20, 1);
        a.bind(loop);
        a.movImm(X12, H_RW_WRITER_BIT);
        a.ldaxr(X11, X19);
        a.cbz(X11, claim);
        a.clrex();
        a.addi(X9, X19, H_RW_OWNER);
        a.ldar(X14, X9);
        a.cmp(X14, X20);
        a.bcond(EQ, selfDead);
        a.mov(X0, X19);
        a.mov(X1, X11);
        a.bl("h_rt_thread__wait");
        a.b(loop);
        a.bind(claim);
        a.movImm(X12, H_RW_WRITER_BIT);  // reload across a possible futex wait
        a.stlxr(X13, X12, X19);
        a.cbnz(X13, loop);
        a.addi(X9, X19, H_RW_OWNER);
        a.stlr(X20, X9);
        a.mov(X0, X19);
        restoreRegs(a, {X19, X20});
        a.ret();
        a.bind(selfDead);
        a.clrex();
        restoreRegs(a, {X19, X20});
        a.movAbs(X0, msgRwWriteSelfDead);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
    }

    // h_rt_rwlock_try_write(x0 = rw) -> x0 = 1/0
    {
        a.bind("h_rt_rwlock_try_write");
        std::string fail = a.newLabel("rw_trywrite_fail");
        a.movImm(X12, H_RW_WRITER_BIT);
        a.ldaxr(X11, X0);
        a.cbnz(X11, fail);
        a.stlxr(X13, X12, X0);
        a.cbnz(X13, fail);
        a.mrsTpidrEl0(X14);
        a.addi(X14, X14, 1);
        a.addi(X9, X0, H_RW_OWNER);
        a.stlr(X14, X9);
        a.movz(X0, 1);
        a.ret();
        a.bind(fail);
        a.clrex();
        a.movz(X0, 0);
        a.ret();
    }

    // h_rt_rwlock_write_unlock(x0 = rw) -> x0 = 0
    {
        a.bind("h_rt_rwlock_write_unlock");
        saveRegs(a, {X19});
        std::string bad = a.newLabel("rw_wunlock_bad");
        std::string loop = a.newLabel("rw_wunlock_loop");
        a.mov(X19, X0);
        a.mrsTpidrEl0(X11);
        a.addi(X11, X11, 1);
        a.addi(X9, X19, H_RW_OWNER);
        a.ldar(X12, X9);
        a.cmp(X12, X11);
        a.bcond(NE, bad);
        a.movz(X10, 0);
        a.stlr(X10, X9);
        a.movImm(X12, H_RW_WRITER_BIT);
        a.bind(loop);
        a.ldaxr(X11, X19);
        a.and_(X13, X11, X12);
        a.cbz(X13, bad);
        a.stlxr(X13, X10, X19);  // X10 == 0
        a.cbnz(X13, loop);
        a.mov(X0, X19);
        a.bl("h_rt_thread__wake");
        a.movz(X0, 0);
        restoreRegs(a, {X19});
        a.ret();
        a.bind(bad);
        a.clrex();
        restoreRegs(a, {X19});
        a.movAbs(X0, msgRwWriteUnlock);
        a.addi(X0, X0, 8);
        a.b("h_rt_panic");
    }

    // h_rt_condvar_new() -> x0 = Condvar cell
    {
        a.bind("h_rt_condvar_new");
        saveRegs(a, {});
        a.movz(X0, H_CV_SIZE);
        a.bl("h_rt_alloc");
        a.movz(X9, 0);
        a.str(X9, X0, H_CV_SEQ);
        a.str(X9, X0, 8);
        restoreRegs(a, {});
        a.ret();
    }

    // h_rt_condvar_wait(x0 = cv, x1 = mutex) -> x0 = mutex
    {
        a.bind("h_rt_condvar_wait");
        saveRegs(a, {X19, X20, X21});
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.ldr(X21, X19, H_CV_SEQ);  // snapshot under the held mutex
        a.mov(X0, X20);
        a.bl("h_rt_mutex_unlock");
        a.mov(X0, X19);
        a.mov(X1, X21);
        a.bl("h_rt_thread__wait");
        a.mov(X0, X20);
        a.bl("h_rt_mutex_lock");
        a.mov(X0, X20);
        restoreRegs(a, {X19, X20, X21});
        a.ret();
    }

    // h_rt_condvar_notify_one(x0 = cv) -> x0 = 0
    {
        a.bind("h_rt_condvar_notify_one");
        saveRegs(a, {X19});
        std::string loop = a.newLabel("cv_notify1_loop");
        a.mov(X19, X0);
        a.bind(loop);
        a.ldaxr(X9, X19);
        a.addi(X9, X9, 1);
        a.stlxr(X10, X9, X19);
        a.cbnz(X10, loop);
        a.mov(X0, X19);
        a.bl("h_rt_sync__wake_one");
        a.movz(X0, 0);
        restoreRegs(a, {X19});
        a.ret();
    }

    // h_rt_condvar_notify_all(x0 = cv) -> x0 = 0
    {
        a.bind("h_rt_condvar_notify_all");
        saveRegs(a, {X19});
        std::string loop = a.newLabel("cv_notifyall_loop");
        a.mov(X19, X0);
        a.bind(loop);
        a.ldaxr(X9, X19);
        a.addi(X9, X9, 1);
        a.stlxr(X10, X9, X19);
        a.cbnz(X10, loop);
        a.mov(X0, X19);
        a.bl("h_rt_thread__wake");
        a.movz(X0, 0);
        restoreRegs(a, {X19});
        a.ret();
    }

    // h_rt_once_new() -> x0 = Once cell
    {
        a.bind("h_rt_once_new");
        saveRegs(a, {});
        a.movz(X0, H_ONCE_SIZE);
        a.bl("h_rt_alloc");
        a.movz(X9, 0);
        a.str(X9, X0, H_ONCE_STATE);
        a.str(X9, X0, 8);
        restoreRegs(a, {});
        a.ret();
    }

    // h_rt_once_is_done(x0 = once) -> x0 = 0/1
    {
        a.bind("h_rt_once_is_done");
        a.ldar(X9, X0);
        a.cmpi(X9, 1);
        a.cset(X0, EQ);
        a.ret();
    }

    // h_rt_once_call_once(x0 = once, x1 = closure) -> x0 = 0
    // Closure ABI: X9 = closure object, X8 = closure + 8 (capture area),
    // code pointer at [closure]; no arguments.
    {
        a.bind("h_rt_once_call_once");
        saveRegs(a, {X19, X20});
        std::string loop = a.newLabel("once_loop");
        std::string claim = a.newLabel("once_claim");
        std::string done = a.newLabel("once_done");
        a.mov(X19, X0);
        a.mov(X20, X1);
        a.bind(loop);
        a.ldaxr(X9, X19);
        a.cbz(X9, claim);
        a.cmpi(X9, 2);
        a.bcond(NE, done);  // state 1: already done
        a.clrex();
        a.mov(X0, X19);
        a.movz(X1, 2);
        a.bl("h_rt_thread__wait");
        a.b(loop);
        a.bind(claim);
        a.movz(X10, 2);
        a.stlxr(X11, X10, X19);
        a.cbnz(X11, loop);
        // Run the initializer closure.
        a.mov(X9, X20);
        a.addi(X8, X20, 8);
        a.ldr(X16, X20, 0);
        a.movz(X0, 0);
        a.blr(X16);
        a.movz(X9, 1);
        a.stlr(X9, X19);  // publish done (release)
        a.mov(X0, X19);
        a.bl("h_rt_thread__wake");
        a.movz(X0, 0);
        restoreRegs(a, {X19, X20});
        a.ret();
        a.bind(done);
        a.clrex();
        a.movz(X0, 0);
        restoreRegs(a, {X19, X20});
        a.ret();
    }
}
