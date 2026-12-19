#pragma once

#include <cstdint>

#include "arm64.hpp"

// ---------------------------------------------------------------------------
// Hydrogen native backend: Thread / JoinHandle / Channel runtime (AArch64).
//
// Pure Linux-syscall machine code emitted by emitNativeThreadRuntime(a).
// Emit it after emitNativeRuntime(a): this module calls h_rt_alloc / h_rt_panic
// (and h_rt_write / h_rt_exit on the main-thread panic path), which the base
// runtime provides; labels resolve globally, so call order does not matter as
// long as both modules are emitted. No libc, no pthreads.
//
// Syscalls used (AArch64 Linux):
//   clone (220) with CLONE_VM|CLONE_FS|CLONE_FILES|CLONE_SIGHAND|
//                CLONE_THREAD|CLONE_SYSVSEM|CLONE_SETTLS, a dedicated mmap'd
//                stack and tls (syscall argument x3) = ThreadState*.
//                NOTE: on arm64 the clone syscall is
//                clone(flags=x0, newsp=x1, parent_tidptr=x2, tls=x3,
//                child_tidptr=x4); x4 is the child_tidptr, NOT tls (verified
//                against glibc's __clone and with a raw-syscall ELF).
//                CLONE_SETTLS installs the ThreadState* into the child's
//                TPIDR_EL0.
//   mmap (222)   thread stack: 1 MiB, PROT_READ|PROT_WRITE, MAP_PRIVATE|ANON
//   exit (93)    terminates only the calling thread (children and thread panic)
//   futex (98)   FUTEX_WAIT / FUTEX_WAKE on the join "done" word and the
//                channel sequence word, so sleep/wake is race-free
//   exit_group (94) only through h_rt_exit on the main-thread panic path
//
// Thread identity: TPIDR_EL0 (IMPORTANT for codegen and h_rt_panic)
// ------------------------------------------------------------------
// * The current thread's ThreadState pointer lives in the user thread pointer
//   register TPIDR_EL0, NOT in a general-purpose register:
//       main thread : TPIDR_EL0 == 0   (emitNativeStart executes
//                                        `msr TPIDR_EL0, XZR` at _start)
//       worker      : TPIDR_EL0 == its ThreadState* (the handle returned by
//                     h_rt_thread_spawn; clone(CLONE_SETTLS) installs it and
//                     the child re-issues `msr TPIDR_EL0, state` on entry)
//   TPIDR_EL0 is a kernel context register: the kernel saves/restores it per
//   thread and it is never shared between threads. User code does not need to
//   save or restore it across calls.
// * Why not a GPR such as X20: the older runtime modules (str/float/io/json/
//   map/math/net) use X19-X28, including X20, as callee-saved scratch inside
//   their bodies (they save at entry and restore before returning, but a panic
//   raised in the middle would see the scratch value). With the state in
//   TPIDR_EL0, h_rt_panic is correct no matter which registers a module
//   currently has live.
// * X20 is therefore an ordinary callee-saved register again. Codegen must
//   not write TPIDR_EL0; it should also keep the existing ABI contract of not
//   relying on X19-X28 surviving runtime calls (the runtime preserves
//   X19-X28 and SP at every public boundary, but codegen uses x0-x18).
// * Every h_rt_thread_* / h_rt_channel_* routine preserves X19-X28 and SP and
//   returns with SP 16-byte aligned. X0-X18 are scratch. TPIDR_EL0 is never
//   modified by these routines (only _start clears it for the main thread and
//   spawn sets it for a child thread).
//
// Closure ABI
// -----------
// A closure object is a heap block:
//   [ 0] u64 code address  (machine code entry point)
//   [ 8] ... captured slots (8 bytes each)
// Invoking a closure: X9 = closure pointer, X8 = closure + 8 (capture area),
// arguments in x0..x7 / d0..d7, then `blr` to the code address at [closure].
// spawn(x0 = closure pointer) runs the closure on a new thread; the closure
// receives X8/X9 exactly as above and no arguments (x0..x7 are zeroed).
// clone_fn callbacks (see channel_send) are raw code addresses in x0.. with
// the normal calling convention: x0 = slot, return cloned slot in x0; they
// must preserve X19-X30 and SP.
//
// ThreadState layout (H_TS_*, 64 bytes, allocated with h_rt_alloc and never
// moved; the pointer returned by h_rt_thread_spawn IS this block)
// --------------------------------------------------------------------------
//   [ 0] u64 closure     closure pointer to invoke
//   [ 8] u64 stack_base  mmap base of the 1 MiB thread stack
//   [16] u64 stack_size  stack size in bytes
//   [24] u64 error       H string data pointer of the panic message, or 0
//   [32] u64 done        0 while the thread runs, 1 after it finished/panicked
//                        (futex word: FUTEX_WAIT on == 0, FUTEX_WAKE after 1)
//   [40] u64 tid         kernel tid of the child (clone return in the parent)
//   [48] u64 reserved    always 0
//   [56] u64 reserved    always 0
//
// Channel layout (H_CH_*, 56 bytes, allocated with h_rt_alloc and never moved)
// ---------------------------------------------------------------------------
//   [ 0] u64 lock       spinlock word (0 free, 1 held; ldaxr/stlxr + stlr)
//   [ 8] u64 head       FIFO queue head node (0 when empty)
//   [16] u64 tail       FIFO queue tail node (0 when empty)
//   [24] u64 closed     0 open, 1 closed
//   [32] u64 seq        event sequence; incremented under the lock on every
//                       send, on close, and on every dequeue from a bounded
//                       channel (cap != 0). Receivers blocked on an empty
//                       channel AND bounded senders blocked on a full channel
//                       snapshot it under the lock, unlock, then futex-wait for
//                       *seq != observed, which closes the lost-wakeup window.
//                       Unbounded channels never block senders, so their
//                       recv/try_recv skip the seq bump and wake.
//   [40] u64 cap        capacity: 0 = unbounded, > 0 = bounded (max queued
//                       values). Set once at creation by h_rt_channel_new_cap
//                       (which panics when capacity <= 0); the legacy
//                       h_rt_channel_new leaves it 0.
//   [48] u64 count      number of values currently queued (0 <= count <= cap
//                       for bounded channels); maintained under the lock and
//                       returned by h_rt_channel_len.
// Queue node (16 bytes payload, allocated with h_rt_alloc):
//   [ 0] u64 value      H slot (cloned by send's clone_fn when non-zero)
//   [ 8] u64 next       next node or 0
// Option block returned by try_recv (16 bytes, allocated with h_rt_alloc):
//   [ 0] u64 tag        0 = Some, 1 = None
//   [ 8] u64 payload    value for Some, 0 for None
//
// Public labels (all emitted by emitNativeThreadRuntime)
// ------------------------------------------------------
//   h_rt_thread_spawn(x0 = closure) -> x0 = handle (ThreadState pointer)
//       Allocates the state, an mmap'd 1 MiB stack, then clone(2)s a thread
//       with CLONE_THREAD|CLONE_SETTLS (TPIDR_EL0 = state, X20 untouched).
//       Returns once the child has been created. On mmap/clone failure panics
//       ("out of memory" / "failed to create thread") without holding a lock.
//   h_rt_thread_join(x0 = handle) -> x0 = 0
//       Blocks until the thread is done (futex wait on done), then claims and
//       clears its error field. If the thread panicked (error != 0), calls
//       h_rt_panic(error) on the *calling* thread, reproducing the worker's
//       message on stderr and exit code 101 when the caller is the main
//       thread. A second join on the same handle returns 0 (error was cleared
//       by the first join, matching the C++ JoinHandle semantics).
//       Implementation: join_capture, then h_rt_panic(msg) when non-zero.
//   h_rt_thread_join_capture(x0 = handle) -> x0 = error message pointer or 0
//       Same blocking wait and error claim as join, but NEVER panics: returns
//       the H string data pointer (suitable for h_rt_panic, print_str, etc.)
//       or 0 if the thread succeeded / the error was already claimed.
//       Repeated calls return 0. Used by the native test mode.
//   h_rt_channel_new() -> x0 = Channel pointer
//       Legacy ABI (kept for existing callers): allocates a zero-initialised,
//       empty, open UNBOUNDED channel (cap = 0). Ignores X0; implemented as
//       h_rt_channel_new_cap(0).
//   h_rt_channel_new_cap(x0 = capacity) -> x0 = Channel pointer
//       capacity <= 0: panics("channel capacity must be positive") with no
//       lock held. capacity > 0: allocates an empty bounded channel whose
//       queue may hold at most capacity values. Codegen uses this label for
//       channel<T>(capacity); channel<T>() keeps using h_rt_channel_new.
//   h_rt_channel_send(x0 = ch, x1 = value, x2 = clone_fn) -> (void)
//       clone_fn != 0: calls clone_fn(value) *before* taking the channel lock
//       and enqueues the returned slot; clone_fn == 0 stores value as-is.
//       The queue node is allocated before taking the lock (and reused across
//       blocking retries). On a bounded channel that is full, blocks until a
//       receiver (recv/try_recv) frees a slot or the channel closes: snapshots
//       seq under the lock, unlocks, futex-waits for seq to change, re-checks.
//       If the channel is closed before or while waiting, releases the lock
//       and panics("send() on a closed channel") (close bumps seq and wakes
//       all waiters, so a blocked send can never sleep through a close).
//       Wakes any receiver blocked in recv.
//   h_rt_channel_try_send(x0 = ch, x1 = value, x2 = clone_fn) -> x0 = 0/1
//       Non-blocking send: 1 when enqueued, 0 when a bounded channel is full.
//       clone_fn and node allocation behave like send. A closed channel
//       panics exactly like send ("send() on a closed channel"), even if full.
//       Wakes a receiver blocked in recv when it enqueues.
//   h_rt_channel_recv(x0 = ch) -> x0 = value
//       Blocks until a value is queued or the channel is closed and empty.
//       Pops the oldest value (FIFO) and returns it. If closed and empty,
//       releases the lock and panics("recv() on a closed empty channel").
//       On a bounded channel the dequeue bumps seq and wakes all waiters so a
//       sender blocked on a full queue resumes.
//   h_rt_channel_try_recv(x0 = ch) -> x0 = Option block [tag,payload]
//       Non-blocking: tag 0 (Some) with the popped value, or tag 1 (None).
//       A closed channel with values still queued yields Some until drained.
//       On a bounded channel a successful pop also wakes blocked senders.
//   h_rt_channel_close(x0 = ch) -> (void)
//       Sets closed = 1, bumps seq and futex-wakes all waiters (receivers and
//       bounded senders; blocked senders then panic on re-check). Idempotent.
//       Values already queued remain receivable.
//   h_rt_channel_is_closed(x0 = ch) -> x0 = 0/1
//   h_rt_channel_is_empty(x0 = ch) -> x0 = 0/1
//   h_rt_channel_len(x0 = ch) -> x0 = number of values currently queued
//       0 when empty; never exceeds cap on a bounded channel.
//
// Panic/locking invariants
// -------------------------
// * h_rt_panic reads TPIDR_EL0 with `mrs X16, TPIDR_EL0`:
//     X16 == 0 -> main thread: write "panic: <msg>\n" to stderr, exit_group(101);
//     X16 != 0 -> worker: state = X16; store msg in state->error, publish
//                 done=1, futex-wake joiners, exit only this thread via
//                 exit(93) (never exit_group). The process keeps running and
//                 a later join()/join_capture() observes the error.
//   The worker path takes NO locks and uses NO heap, and h_rt_panic only uses
//   caller-saved registers (X0-X17), preserving X19-X28 and SP. Every runtime
//   path releases its spinlocks (alloc lock, channel lock) before branching to
//   h_rt_panic, so a panicking worker can never leave a lock held.
// * h_rt_alloc/h_rt_realloc are guarded by the global spinlock
//   H_RT_ALLOC_LOCK (declared by emitNativeRuntime) so concurrent allocations
//   from several threads are safe. h_rt_realloc copies into a fresh block and
//   never mutates the old block, so it is thread-safe for distinct objects
//   without holding the lock while copying.
// * Channel locks and the allocator lock are test-and-test-and-set spinlocks
//   built from ldaxr/stlxr (acquire) + stlr (release) + clrex/yield on the
//   contention path. Blocking waits use futex(FUTEX_WAIT) on a sequence word
//   that is bumped under the lock before FUTEX_WAKE, so EAGAIN/EINTR and the
//   classic lost-wakeup race are handled by re-checking state under the lock.
//
// Limitations (as of this implementation)
// ---------------------------------------
// * The bump allocator never frees memory: thread states, stacks, channel
//   nodes, Option blocks and queue nodes all leak. Threads cannot be detached
//   or joined twice concurrently; there is no explicit thread handle drop.
//   A joined thread's stack is deliberately NOT unmapped because the child
//   may still be executing the few instructions after publishing done=1
//   (futex wake + exit); it is reclaimed only when the process exits.
// * The queue is a linked list with one 16-byte node per queued value, so
//   memory grows with the number of queued values even for bounded channels
//   (a full try_send abandons its node; the bump allocator never frees). The
//   channel has a single sequence word shared by receivers and senders, so
//   send/dequeue/close wake all waiters (thundering herd is harmless for
//   correctness). Bounded channels block senders rather than dropping
//   values; there is no send timeout and no channel select.
// * Stacks are a fixed 1 MiB with no guard page / stack-overflow detection.
// * No cancellation, no timed waits, no channel select.
// * TPIDR_EL0 is owned by the thread runtime: codegen and other runtime
//   modules must not write it. No other TLS variables are provided.
// * The existing str/float/io/json/map/math/net modules use X19-X28 as saved
//   scratch inside their bodies; this is safe with the TLS-based panic
//   identity (they still preserve X19-X28 at public boundaries), and new
//   runtime code should keep to the same convention.
// ---------------------------------------------------------------------------
void emitNativeThreadRuntime(a64::Asm& a);

// Shared layout constants (single source of truth for native_runtime.cpp's
// thread-aware h_rt_panic and the thread runtime itself).
inline constexpr uint32_t H_TS_CLOSURE = 0;
inline constexpr uint32_t H_TS_STACK_BASE = 8;
inline constexpr uint32_t H_TS_STACK_SIZE = 16;
inline constexpr uint32_t H_TS_ERROR = 24;
inline constexpr uint32_t H_TS_DONE = 32;
inline constexpr uint32_t H_TS_TID = 40;
inline constexpr uint32_t H_TS_SIZE = 64;

inline constexpr uint32_t H_CH_LOCK = 0;
inline constexpr uint32_t H_CH_HEAD = 8;
inline constexpr uint32_t H_CH_TAIL = 16;
inline constexpr uint32_t H_CH_CLOSED = 24;
inline constexpr uint32_t H_CH_SEQ = 32;
inline constexpr uint32_t H_CH_CAP = 40;
inline constexpr uint32_t H_CH_COUNT = 48;
inline constexpr uint32_t H_CH_SIZE = 56;

inline constexpr uint32_t H_NODE_VALUE = 0;
inline constexpr uint32_t H_NODE_NEXT = 8;
inline constexpr uint32_t H_NODE_SIZE = 16;

inline constexpr uint32_t H_OPTION_TAG = 0;
inline constexpr uint32_t H_OPTION_PAYLOAD = 8;
inline constexpr uint32_t H_OPTION_SIZE = 16;

inline constexpr uint64_t H_THREAD_STACK_BYTES = 1ULL << 20;  // 1 MiB

// Data symbol of the global allocator spinlock, emitted by emitNativeRuntime
// and used by h_rt_alloc. Zero-initialised.
inline constexpr const char* H_RT_ALLOC_LOCK = "h_rt__alloc_lock";
