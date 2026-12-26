#pragma once

// Conservative mark-sweep garbage collector for the AArch64 Linux native
// runtime. See docs/GC_DESIGN.md for the shared design (also implemented for
// x86-64 Linux/Windows by the x64 runtime).
//
// The runtime allocator (h_rt_alloc, emitted in native_runtime.cpp) keeps heap
// memory in mmap regions described by a fixed 1024-entry region table and
// serves reused blocks from size-class free lists. This file emits the
// collector helpers used by that allocator:
//
//   h_gc_init_meta    lazy mmap of the region table + free-list heads
//   h_gc_collect      stop-the-world conservative mark-sweep (called from
//                     h_rt_alloc with the allocator lock held, allocation not
//                     yet decided)
//   h_gc_mark_word    candidate-word test/mark (third conservative form:
//                     arbitrary interior offsets inside an allocated block)
//   h_gc_work_grow    mark-stack growth (mmap double + copy + munmap)
//
// None of these call h_rt_alloc. The collector uses direct mmap/munmap only.

#include "arm64.hpp"

#include <cstdint>

namespace hgc {

using namespace a64;

// ---- shared layout / policy constants (keep in sync with x64) -------------
inline constexpr uint64_t kRegionMinBytes = 16ULL * 1024 * 1024;  // 16 MiB
inline constexpr uint64_t kLargeMaxTotal = 16ULL * 1024 * 1024;   // > => huge list
inline constexpr uint64_t kSmallMaxTotal = 4096;
inline constexpr uint64_t kMinTotal = 32;  // round16(size+16), at least 32

// Free-list head array: 4352 slots (0x8800 bytes).
//   total 32..4096:        idx = (total >> 4) - 1      -> 1..255
//   4096 < total <= 16MiB: idx = 256 + (total >> 12) - 2 -> 256..4350
// (slot 0 and slot 4351 are unused; total > 4096 is rounded up to 4 KiB).
inline constexpr uint64_t kNumSmallClasses = 256;
inline constexpr uint64_t kNumFreeLists = 4352;
inline constexpr uint64_t kLargeClassBase = 256;

// Region table: 1024 fixed entries of 64 bytes. Layout of one entry:
//   +0  base
//   +8  end
//   +16 top          (bump top; blocks are [base, top))
//   +24 size         (mapping length)
//   +32 block_bitmap (1 bit per 8 bytes; bit set = allocated block start)
//   +40 mark_bitmap  (same indexing; set = marked this cycle)
inline constexpr uint64_t kRegionEntries = 1024;
inline constexpr uint64_t kRegionEntryBytes = 64;

inline constexpr uint64_t kRegionTableBytes = kRegionEntries * kRegionEntryBytes;  // 65536
inline constexpr uint64_t kFreeListsBytes = kNumFreeLists * 8;                       // 34816 (0x8800)
inline constexpr uint64_t kGcMetaBytes = 0x19000;  // page-rounded 0x18800
inline constexpr uint64_t kWorkStackBytes = 2ULL * 1024 * 1024;  // initial mark stack
inline constexpr uint64_t kDefaultThreshold = 8ULL * 1024 * 1024;

// ---- emitted GC runtime ---------------------------------------------------
inline void emitNativeGcRuntime(Asm& a) {
    // ------------------------------------------------------------------
    // h_gc_init_meta: lazily mmap the region table + free-list heads.
    //   returns x0 = 0 on success, 1 on mmap failure.
    //   preserves x1..x8 (h_rt_alloc keeps the rounded total in x1);
    //   clobbers x0, x9..x17.
    // ------------------------------------------------------------------
    {
        a.bind("h_gc_init_meta");
        a.stpPre(X29, X30, SP, -16);
        a.subi(SP, SP, 80);
        for (int r = 1; r <= 8; ++r) a.str(r, SP, static_cast<uint32_t>((r - 1) * 8));
        a.movAbs(X9, "h_gc_regions");
        a.ldr(X10, X9, 0);
        a.cbnz(X10, "gc_init_ok");
        a.movz(X0, 0);
        a.movImm(X1, kGcMetaBytes);
        a.movz(X2, 3);      // PROT_READ | PROT_WRITE
        a.movz(X3, 0x22);   // MAP_PRIVATE | MAP_ANONYMOUS
        a.movImm(X4, 0xFFFFFFFFFFFFFFFFULL);
        a.movz(X5, 0);
        a.movz(X8, 222);    // mmap
        a.svc(0);
        a.movImm(X9, 0xFFFFFFFFFFFFF000ULL);
        a.cmp(X0, X9);
        a.bcond(CS, "gc_init_fail");
        a.movAbs(X9, "h_gc_regions");
        a.str(X0, X9, 0);
        a.movImm(X10, kRegionTableBytes);
        a.add(X10, X0, X10);
        a.movAbs(X9, "h_gc_freelists");
        a.str(X10, X9, 0);
        a.bind("gc_init_ok");
        a.movz(X0, 0);
        a.b("gc_init_restore");
        a.bind("gc_init_fail");
        a.movz(X0, 1);
        a.bind("gc_init_restore");
        for (int r = 1; r <= 8; ++r) a.ldr(r, SP, static_cast<uint32_t>((r - 1) * 8));
        a.addi(SP, SP, 80);
        a.ldpPost(X29, X30, SP, 16);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_gc_work_grow: double the mark stack via mmap, copy live entries,
    // munmap the old mapping. On failure sets h_gc_abort = 1.
    //   preserves x0..x8, x19..x28; clobbers x9..x17.
    // ------------------------------------------------------------------
    {
        a.bind("h_gc_work_grow");
        a.stpPre(X29, X30, SP, -16);
        a.subi(SP, SP, 80);
        for (int r = 0; r <= 8; ++r) a.str(r, SP, static_cast<uint32_t>(r * 8));
        a.subi(SP, SP, 80);
        for (int r = 19; r <= 28; ++r)
            a.str(r, SP, static_cast<uint32_t>((r - 19) * 8));
        // new_size = (end - base) * 2
        a.movAbs(X9, "h_gc_work_base");
        a.ldr(X10, X9, 0);
        a.movAbs(X9, "h_gc_work_end");
        a.ldr(X11, X9, 0);
        a.sub(X13, X11, X10);
        a.movz(X14, 1);
        a.lslv(X13, X13, X14);
        a.movz(X0, 0);
        a.mov(X1, X13);
        a.movz(X2, 3);
        a.movz(X3, 0x22);
        a.movImm(X4, 0xFFFFFFFFFFFFFFFFULL);
        a.movz(X5, 0);
        a.movz(X8, 222);  // mmap
        a.svc(0);
        a.movImm(X9, 0xFFFFFFFFFFFFF000ULL);
        a.cmp(X0, X9);
        a.bcond(CS, "gc_grow_fail");
        a.mov(X9, X0);  // new base
        // Reload old base/top/end (the syscall may clobber caller-saved regs).
        a.movAbs(X10, "h_gc_work_base");
        a.ldr(X10, X10, 0);
        a.movAbs(X11, "h_gc_work_top");
        a.ldr(X11, X11, 0);
        a.movAbs(X12, "h_gc_work_end");
        a.ldr(X12, X12, 0);
        a.sub(X13, X12, X10);  // old size
        a.mov(X14, X10);       // src
        a.mov(X15, X9);        // dst
        a.bind("gc_grow_copy");
        a.cmp(X14, X11);
        a.bcond(CS, "gc_grow_copied");
        a.ldr(X16, X14, 0);
        a.str(X16, X15, 0);
        a.addi(X14, X14, 8);
        a.addi(X15, X15, 8);
        a.b("gc_grow_copy");
        a.bind("gc_grow_copied");
        a.movAbs(X16, "h_gc_work_base");
        a.str(X9, X16, 0);
        a.sub(X17, X11, X10);
        a.add(X17, X9, X17);
        a.movAbs(X16, "h_gc_work_top");
        a.str(X17, X16, 0);
        a.movz(X17, 1);
        a.lslv(X17, X13, X17);
        a.add(X17, X9, X17);
        a.movAbs(X16, "h_gc_work_end");
        a.str(X17, X16, 0);
        // munmap(old_base, old_size)
        a.mov(X0, X10);
        a.mov(X1, X13);
        a.movz(X8, 215);
        a.svc(0);
        a.b("gc_grow_restore");
        a.bind("gc_grow_fail");
        a.movAbs(X9, "h_gc_abort");
        a.movz(X10, 1);
        a.str(X10, X9, 0);
        a.bind("gc_grow_restore");
        for (int r = 19; r <= 28; ++r)
            a.ldr(r, SP, static_cast<uint32_t>((r - 19) * 8));
        a.addi(SP, SP, 80);
        for (int r = 0; r <= 8; ++r) a.ldr(r, SP, static_cast<uint32_t>(r * 8));
        a.addi(SP, SP, 80);
        a.ldpPost(X29, X30, SP, 16);
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_gc_mark_word: x0 = candidate 64-bit word. Preserves x19..x28 and
    // SP; clobbers x0..x18. If the word refers to an allocated block in any
    // region (payload ptr w=chunk+16, String ptr w=chunk+24, or an arbitrary
    // interior pointer chunk+16..chunk+total), sets its mark bit and pushes
    // the chunk on the mark stack exactly once.
    // ------------------------------------------------------------------
    {
        a.bind("h_gc_mark_word");
        a.cbz(X0, "gc_mw_ret");
        a.movAbs(X1, "h_gc_regions");
        a.ldr(X1, X1, 0);
        a.movAbs(X2, "h_gc_region_count");
        a.ldr(X2, X2, 0);
        a.movz(X9, 6);
        a.lslv(X2, X2, X9);
        a.add(X2, X1, X2);  // region table limit
        a.bind("gc_mw_region");
        a.cmp(X1, X2);
        a.bcond(CS, "gc_mw_ret");
        a.ldr(X3, X1, 0);   // base
        a.ldr(X4, X1, 16);  // top
        a.cmp(X0, X3);
        a.bcond(CC, "gc_mw_next_region");
        a.cmp(X0, X4);
        a.bcond(CS, "gc_mw_next_region");
        // w is in [base, top): idx = (w - base) >> 3
        a.sub(X4, X0, X3);
        a.movz(X9, 3);
        a.lsrv(X4, X4, X9);
        a.ldr(X5, X1, 32);  // block bitmap
        a.ldr(X6, X1, 40);  // mark bitmap
        // Forms 1/2 require an 8-byte-aligned w: the block-start bitmap is
        // indexed per 8-byte unit, so an unaligned word (e.g. an interior
        // byte pointer like String data+1 = chunk+25) would floor to a
        // neighbouring block-start bit and be treated as chunk+1.  Skip
        // straight to form 3 for unaligned words; it scans for the nearest
        // allocated block start and validates the payload bounds.
        a.movz(X9, 7);
        a.and_(X10, X0, X9);
        a.cbnz(X10, "gc_mw_interior");
        // form 1: block start at w - 16 (payload pointer)
        a.cmpi(X4, 2);
        a.bcond(CC, "gc_mw_check_b");
        a.subi(X7, X4, 2);
        a.movz(X9, 6);
        a.lsrv(X8, X7, X9);
        a.movz(X9, 3);
        a.lslv(X8, X8, X9);
        a.add(X8, X5, X8);
        a.ldr(X10, X8, 0);
        a.movImm(X11, 63);
        a.and_(X11, X7, X11);
        a.movz(X12, 1);
        a.lslv(X12, X12, X11);
        a.and_(X13, X10, X12);
        a.cbz(X13, "gc_mw_check_b");
        a.subi(X7, X0, 16);
        a.b("gc_mw_mark_chunk");
        // form 2: block start at w - 24 (String data pointer / closure env)
        a.bind("gc_mw_check_b");
        a.cmpi(X4, 3);
        a.bcond(CC, "gc_mw_interior");
        a.subi(X7, X4, 3);
        a.movz(X9, 6);
        a.lsrv(X8, X7, X9);
        a.movz(X9, 3);
        a.lslv(X8, X8, X9);
        a.add(X8, X5, X8);
        a.ldr(X10, X8, 0);
        a.movImm(X11, 63);
        a.and_(X11, X7, X11);
        a.movz(X12, 1);
        a.lslv(X12, X12, X11);
        a.and_(X13, X10, X12);
        a.cbz(X13, "gc_mw_interior");
        a.subi(X7, X0, 24);
        a.b("gc_mw_mark_chunk");
        // form 3: arbitrary interior pointer. Find the greatest allocated
        // block start <= w: scan the block bitmap backwards, skipping zero
        // bitmap words, then scan bits down from the bit position. Accept
        // only if w < chunk + total (blocks are contiguous, so if this
        // nearest allocated block does not cover w, w is in a free block and
        // no earlier block can cover it).
        a.bind("gc_mw_interior");
        a.movz(X9, 6);
        a.lsrv(X8, X4, X9);  // bitmap word index
        a.movImm(X9, 63);
        a.and_(X9, X4, X9);  // bit position within word
        a.movImm(X10, 63);
        a.sub(X10, X10, X9);
        a.movImm(X11, 0xFFFFFFFFFFFFFFFFULL);
        a.lsrv(X11, X11, X10);  // mask of bits 0..bitpos
        a.bind("gc_mw_int_word");
        a.movz(X12, 3);
        a.lslv(X13, X8, X12);
        a.add(X13, X5, X13);
        a.ldr(X14, X13, 0);
        a.and_(X14, X14, X11);
        a.cbnz(X14, "gc_mw_int_found");
        a.cbz(X8, "gc_mw_ret");  // no allocated block at or before w
        a.subi(X8, X8, 1);
        // Previous bitmap words are eligible in full: start the highest-set
        // bit search from bit 63 (the first word used the masked bit
        // position). Without this reset a set bit above the original bit
        // position would be missed and the loop would underflow to x9 < 0,
        // producing a bogus chunk address.
        a.movImm(X9, 63);
        a.movImm(X11, 0xFFFFFFFFFFFFFFFFULL);
        a.b("gc_mw_int_word");
        a.bind("gc_mw_int_found");
        a.bind("gc_mw_int_bit");
        a.movz(X15, 1);
        a.lslv(X15, X15, X9);
        a.and_(X16, X14, X15);
        a.cbnz(X16, "gc_mw_int_chunk");
        a.subi(X9, X9, 1);
        a.b("gc_mw_int_bit");
        a.bind("gc_mw_int_chunk");
        a.movz(X15, 6);
        a.lslv(X8, X8, X15);
        a.add(X8, X8, X9);
        a.movz(X15, 3);
        a.lslv(X8, X8, X15);
        a.add(X7, X3, X8);  // chunk
        a.ldr(X15, X7, 8);  // total
        // Only interior pointers into the payload count: reject the block
        // header words (chunk+0..chunk+15). H values are always chunk+16
        // (payload), chunk+24 (String data / closure env) or an interior
        // payload pointer, so this cannot drop a real reference.
        a.addi(X16, X7, 16);
        a.cmp(X0, X16);
        a.bcond(CC, "gc_mw_ret");
        a.add(X15, X7, X15);
        a.cmp(X0, X15);
        a.bcond(CS, "gc_mw_ret");
        // fall through: mark chunk x7
        a.bind("gc_mw_mark_chunk");
        // j = (chunk - base) >> 3 in x8
        a.sub(X8, X7, X3);
        a.movz(X9, 3);
        a.lsrv(X8, X8, X9);
        a.movz(X9, 6);
        a.lsrv(X10, X8, X9);
        a.movz(X9, 3);
        a.lslv(X10, X10, X9);
        a.add(X10, X6, X10);
        a.ldr(X11, X10, 0);
        a.movImm(X12, 63);
        a.and_(X12, X8, X12);
        a.movz(X13, 1);
        a.lslv(X13, X13, X12);
        a.and_(X14, X11, X13);
        a.cbnz(X14, "gc_mw_ret");  // already marked
        a.orr(X11, X11, X13);
        a.str(X11, X10, 0);
        // push chunk on the mark stack
        a.movAbs(X8, "h_gc_work_top");
        a.ldr(X9, X8, 0);
        a.movAbs(X10, "h_gc_work_end");
        a.ldr(X10, X10, 0);
        a.cmp(X9, X10);
        a.bcond(CC, "gc_mw_push");
        // mark_word was itself entered with BL, so its link register holds
        // the return address to the GC scan loop. Save it around the grow
        // call (grow preserves x0-x8/x19-x28 but of course clobbers x30).
        a.stpPre(X29, X30, SP, -16);
        a.bl("h_gc_work_grow");
        a.ldpPost(X29, X30, SP, 16);
        a.movAbs(X8, "h_gc_abort");
        a.ldr(X9, X8, 0);
        a.cbnz(X9, "gc_mw_ret");
        a.movAbs(X8, "h_gc_work_top");
        a.ldr(X9, X8, 0);
        a.bind("gc_mw_push");
        a.str(X7, X9, 0);
        a.addi(X9, X9, 8);
        a.str(X9, X8, 0);
        a.b("gc_mw_ret");
        a.bind("gc_mw_next_region");
        a.addi(X1, X1, 64);
        a.b("gc_mw_region");
        a.bind("gc_mw_ret");
        a.ret();
    }

    // ------------------------------------------------------------------
    // h_gc_collect: conservative mark-sweep. Called from h_rt_alloc under
    // the allocator lock before the allocation decision. Preserves every
    // general-purpose register x0..x30 (so h_rt_alloc keeps its x1=total and
    // x10=lock address across the call). Frames: 0x200 bytes; x0..x30 are
    // saved at [SP, SP+248) at entry, which is part of the root stack range.
    // ------------------------------------------------------------------
    {
        a.bind("h_gc_collect");
        a.subi(SP, SP, 0x200);
        for (int r = 0; r <= 30; ++r) a.str(r, SP, static_cast<uint32_t>(r * 8));

        // Without a captured stack top (hand-written _start harnesses that
        // only emit the runtime), the stack cannot be scanned safely: skip
        // collection and disable GC for the rest of the process.
        a.movAbs(X9, "h_stack_top");
        a.ldr(X10, X9, 0);
        a.cbnz(X10, "gc_has_stack_top");
        a.movAbs(X9, "h_gc_disabled");
        a.movz(X10, 1);
        a.str(X10, X9, 0);
        a.b("gc_epilogue");
        a.bind("gc_has_stack_top");
        a.movAbs(X9, "h_gc_in_progress");
        a.movz(X10, 1);
        a.str(X10, X9, 0);

        // Mark stack: mmap lazily (direct mmap, never h_rt_alloc).
        a.movAbs(X9, "h_gc_work_base");
        a.ldr(X10, X9, 0);
        a.cbnz(X10, "gc_work_ready");
        a.movz(X0, 0);
        a.movImm(X1, kWorkStackBytes);
        a.movz(X2, 3);
        a.movz(X3, 0x22);
        a.movImm(X4, 0xFFFFFFFFFFFFFFFFULL);
        a.movz(X5, 0);
        a.movz(X8, 222);
        a.svc(0);
        a.movImm(X9, 0xFFFFFFFFFFFFF000ULL);
        a.cmp(X0, X9);
        a.bcond(CS, "gc_work_fail");
        a.movAbs(X9, "h_gc_work_base");
        a.str(X0, X9, 0);
        a.movImm(X10, kWorkStackBytes);
        a.add(X10, X0, X10);
        a.movAbs(X9, "h_gc_work_end");
        a.str(X10, X9, 0);
        a.b("gc_work_ready");
        a.bind("gc_work_fail");
        a.movAbs(X9, "h_gc_disabled");
        a.movz(X10, 1);
        a.str(X10, X9, 0);
        a.b("gc_epilogue");
        a.bind("gc_work_ready");
        // top = base; abort = 0
        a.movAbs(X9, "h_gc_work_base");
        a.ldr(X10, X9, 0);
        a.movAbs(X9, "h_gc_work_top");
        a.str(X10, X9, 0);
        a.movAbs(X9, "h_gc_abort");
        a.str(XZR, X9, 0);

        // Clear every region's mark bitmap (needed after an aborted cycle,
        // since mark bits are only consumed by a completed sweep).
        a.movAbs(X9, "h_gc_regions");
        a.ldr(X19, X9, 0);
        a.movAbs(X9, "h_gc_region_count");
        a.ldr(X20, X9, 0);
        a.movz(X9, 6);
        a.lslv(X20, X20, X9);
        a.add(X20, X19, X20);
        a.bind("gc_clear_region");
        a.cmp(X19, X20);
        a.bcond(CS, "gc_clear_done");
        a.ldr(X21, X19, 40);  // mark bitmap
        a.ldr(X22, X19, 24);  // region size
        a.movz(X9, 6);
        a.lsrv(X22, X22, X9);  // bitmap bytes = size / 64
        a.add(X22, X21, X22);
        a.bind("gc_clear_word");
        a.cmp(X21, X22);
        a.bcond(CS, "gc_clear_next");
        a.str(XZR, X21, 0);
        a.addi(X21, X21, 8);
        a.b("gc_clear_word");
        a.bind("gc_clear_next");
        a.addi(X19, X19, 64);
        a.b("gc_clear_region");
        a.bind("gc_clear_done");

        // Root 1: the whole live main-thread stack, [current SP, h_stack_top).
        // The saved x0..x30 register block lives at the bottom of this range
        // and every caller frame / spilled stack slot above it is included,
        // so all general registers and stack-resident values are scanned.
        a.addi(X19, SP, 0);
        a.movAbs(X20, "h_stack_top");
        a.ldr(X20, X20, 0);
        a.bind("gc_stack_loop");
        a.cmp(X19, X20);
        a.bcond(CS, "gc_stack_done");
        a.ldr(X0, X19, 0);
        a.cbz(X0, "gc_stack_next");
        a.bl("h_gc_mark_word");
        a.bind("gc_stack_next");
        a.addi(X19, X19, 8);
        a.b("gc_stack_loop");
        a.bind("gc_stack_done");

        // Root 2: the whole writable data segment [h_data_lo, h_data_hi)
        // (H globals, lazy constant cells, runtime globals, ELF strings).
        a.movAbs(X19, "h_data_lo");
        a.movAbs(X20, "h_data_hi");
        a.bind("gc_data_loop");
        a.cmp(X19, X20);
        a.bcond(CS, "gc_data_done");
        a.ldr(X0, X19, 0);
        a.cbz(X0, "gc_data_next");
        a.bl("h_gc_mark_word");
        a.bind("gc_data_next");
        a.addi(X19, X19, 8);
        a.b("gc_data_loop");
        a.bind("gc_data_done");

        // Drain the mark stack, scanning each marked block's payload words
        // [chunk+16, chunk+total). Strings are scanned byte-wise as words;
        // this can only retain extra blocks (conservative).
        a.bind("gc_work_loop");
        a.movAbs(X19, "h_gc_work_top");
        a.ldr(X19, X19, 0);
        a.movAbs(X20, "h_gc_work_base");
        a.ldr(X20, X20, 0);
        a.cmp(X19, X20);
        a.bcond(LS, "gc_work_done");
        a.subi(X19, X19, 8);
        a.movAbs(X21, "h_gc_work_top");
        a.str(X19, X21, 0);
        a.ldr(X22, X19, 0);  // chunk
        a.addi(X23, X22, 16);
        a.ldr(X24, X22, 8);
        a.add(X24, X22, X24);  // block end
        a.bind("gc_scan_loop");
        a.cmp(X23, X24);
        a.bcond(CS, "gc_work_loop");
        a.ldr(X0, X23, 0);
        a.cbz(X0, "gc_scan_next");
        a.bl("h_gc_mark_word");
        a.bind("gc_scan_next");
        a.addi(X23, X23, 8);
        a.b("gc_scan_loop");
        a.bind("gc_work_done");

        // A mark-stack growth failure aborts this cycle conservatively: no
        // sweep, no bits cleared; disable GC (work-stack memory exhausted).
        a.movAbs(X9, "h_gc_abort");
        a.ldr(X10, X9, 0);
        a.cbz(X10, "gc_sweep_start");
        a.movAbs(X9, "h_gc_disabled");
        a.movz(X10, 1);
        a.str(X10, X9, 0);
        a.movAbs(X9, "h_gc_alloc_bytes");
        a.str(XZR, X9, 0);
        a.b("gc_epilogue");

        // Sweep: walk every region from base to top using header totals.
        // Marked blocks stay (mark cleared, live_bytes += total); unmarked
        // blocks lose their block-start bit and go on the free list for their
        // size class (or the >16 MiB first-fit list). tag=1 blocks are never
        // in regions and are never touched.
        a.bind("gc_sweep_start");
        a.movAbs(X9, "h_gc_regions");
        a.ldr(X19, X9, 0);
        a.movAbs(X9, "h_gc_region_count");
        a.ldr(X20, X9, 0);
        a.movz(X9, 6);
        a.lslv(X20, X20, X9);
        a.add(X20, X19, X20);
        a.movAbs(X9, "h_gc_freelists");
        a.ldr(X22, X9, 0);
        a.movz(X21, 0);  // live_bytes
        a.bind("gc_sw_region");
        a.cmp(X19, X20);
        a.bcond(CS, "gc_sw_done");
        a.ldr(X24, X19, 0);   // base
        a.ldr(X25, X19, 16);  // top
        a.ldr(X26, X19, 32);  // block bitmap
        a.ldr(X27, X19, 40);  // mark bitmap
        a.mov(X23, X24);      // chunk = base
        a.bind("gc_sw_block");
        a.cmp(X23, X25);
        a.bcond(CS, "gc_sw_next_region");
        a.ldr(X28, X23, 8);  // total
        a.sub(X9, X23, X24);
        a.movz(X10, 3);
        a.lsrv(X9, X9, X10);  // bit index j
        // mark bit test
        a.movz(X10, 6);
        a.lsrv(X11, X9, X10);
        a.movz(X10, 3);
        a.lslv(X11, X11, X10);
        a.add(X11, X27, X11);
        a.ldr(X12, X11, 0);
        a.movImm(X13, 63);
        a.and_(X13, X9, X13);
        a.movz(X14, 1);
        a.lslv(X14, X14, X13);
        a.and_(X15, X12, X14);
        a.cbz(X15, "gc_sw_free");
        // live: clear mark bit and count it
        a.mvn(X16, X14);
        a.and_(X12, X12, X16);
        a.str(X12, X11, 0);
        a.add(X21, X21, X28);
        a.b("gc_sw_advance");
        a.bind("gc_sw_free");
        // Read the block-start bit (same index as the mark bit, so X14 still
        // holds 1<<j). A zero block-start bit means the block was already
        // freed by an earlier cycle and is still sitting on a free list:
        // leave it there. Pushing it again would duplicate the free-list node
        // and later hand out a block that is still linked into a list.
        a.movz(X10, 6);
        a.lsrv(X11, X9, X10);
        a.movz(X10, 3);
        a.lslv(X11, X11, X10);
        a.add(X11, X26, X11);
        a.ldr(X12, X11, 0);
        a.and_(X15, X12, X14);
        a.cbz(X15, "gc_sw_advance");
        // Newly dead: clear the block-start bit and push it on a free list.
        a.mvn(X16, X14);
        a.and_(X12, X12, X16);
        a.str(X12, X11, 0);
        // choose a free list
        a.movImm(X10, kSmallMaxTotal);  // 4096 does not fit cmpi's 12-bit immediate
        a.cmp(X28, X10);
        a.bcond(HI, "gc_sw_large_class");
        a.movz(X10, 4);
        a.lsrv(X11, X28, X10);
        a.subi(X11, X11, 1);
        a.b("gc_sw_class_ready");
        a.bind("gc_sw_large_class");
        a.movImm(X10, kLargeMaxTotal);
        a.cmp(X28, X10);
        a.bcond(HI, "gc_sw_huge");
        a.movz(X10, 12);
        a.lsrv(X11, X28, X10);
        a.addi(X11, X11, static_cast<uint32_t>(kLargeClassBase - 2));
        a.b("gc_sw_class_ready");
        a.bind("gc_sw_huge");
        a.movAbs(X12, "h_gc_large_free");
        a.ldr(X13, X12, 0);
        a.str(X13, X23, 16);  // next
        a.str(X19, X23, 24);  // region entry (internal cache)
        a.str(X23, X12, 0);
        a.b("gc_sw_advance");
        a.bind("gc_sw_class_ready");
        // head slot = freelists + idx*8; free block payload[0]=old, payload[8]=entry
        a.movz(X12, 3);
        a.lslv(X11, X11, X12);
        a.add(X11, X22, X11);
        a.ldr(X13, X11, 0);
        a.str(X13, X23, 16);
        a.str(X19, X23, 24);
        a.str(X23, X11, 0);
        a.bind("gc_sw_advance");
        a.add(X23, X23, X28);
        a.b("gc_sw_block");
        a.bind("gc_sw_next_region");
        a.addi(X19, X19, 64);
        a.b("gc_sw_region");
        a.bind("gc_sw_done");
        a.movAbs(X9, "h_gc_live_bytes");
        a.str(X21, X9, 0);
        // threshold = max(8 MiB, live_bytes * 2)
        a.movz(X10, 1);
        a.lslv(X10, X21, X10);
        a.movImm(X11, kDefaultThreshold);
        a.cmp(X10, X11);
        a.csel(X10, X10, X11, HI);
        a.movAbs(X9, "h_gc_threshold");
        a.str(X10, X9, 0);
        // reset the allocation counter for the next cycle
        a.movAbs(X9, "h_gc_alloc_bytes");
        a.str(XZR, X9, 0);
        // fall through to the epilogue
        a.bind("gc_epilogue");
        a.movAbs(X9, "h_gc_in_progress");
        a.str(XZR, X9, 0);
        for (int r = 0; r <= 30; ++r) a.ldr(r, SP, static_cast<uint32_t>(r * 8));
        a.addi(SP, SP, 0x200);
        a.ret();
    }
}

}  // namespace hgc
