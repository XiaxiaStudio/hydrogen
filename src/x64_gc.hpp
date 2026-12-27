#pragma once

// x86-64 Conservative mark-sweep GC + size-class free-list allocator.
//
// This header is included by src/x64_runtime.cpp and is emitted for BOTH x64
// targets (Linux ELF and Windows PE64); see docs/GC_DESIGN_X64.md.  It follows
// the shared design of the ARM64 runtime (docs/GC_DESIGN.md):
//
//   * Every heap block lives in an mmap/VirtualAlloc region (>= 16 MiB; a
//     > 16 MiB block gets its own dedicated region).  A fixed 1024-entry
//     region table records {base, end, top, block_bitmap, mark_bitmap}.
//     Both bitmaps have one bit per 8 bytes of region (region_size/64 bytes);
//     they are allocated directly from the OS, never through h_rt_alloc.
//   * Block layout is unchanged: 16-byte header [tag(0 normal, 1 custom
//     allocator), total], payload = chunk+16.  The block-start bitmap has a
//     bit set at every allocated chunk start.  total = max(32,
//     roundUp16(size + 16)); totals > 4096 are additionally rounded up to a
//     4096-byte multiple.
//   * Free lists: one 4352-slot head array.  Small (total 32..4096):
//     index = (total>>4)-1 (1..255).  Mid (8192..16 MiB): index =
//     256 + (total>>12) - 2 (256..4350).  > 16 MiB: a single first-fit,
//     non-splitting list (h_gc_free_large).  A freed block keeps its header
//     and gets the next pointer in its payload (chunk+16).  Reused blocks are
//     zeroed (payload only) before being handed out; fresh bump memory is
//     already zero because regions come from the OS.
//   * GC triggers in the h_rt_alloc entry while holding the allocator lock,
//     before deciding the allocation, once h_gc_alloc_bytes >=
//     h_gc_threshold (initial 8 MiB; after a GC max(8 MiB, live_bytes*2)).
//     The allocator adds the requested rounded total on every successful
//     allocation.  GC is skipped when h_gc_threads != 0 (a worker
//     is alive), h_alloc_ready != 0 (custom global allocator active),
//     h_gc_disabled != 0 (raw_alloc used or GC gave up), or h_gc_running != 0.
//   * Roots: all 15 GPRs are saved by h_rt_alloc at entry and h_gc_collect at
//     entry (so the stack scan covers them), the main thread stack
//     [RSP, h_stack_top), and the whole program data segment except the GC
//     metadata block [h_gc_meta_lo, h_gc_meta_hi).  SSE registers are not
//     scanned (H Floats are not pointers).
//   * Candidate validation for an 8-byte word w:
//       1. w-16 is an allocated block start (ordinary payload pointer), or
//       2. w-24 is an allocated block start (H String pointer: the length
//          header is at chunk+16 and the characters at chunk+24), or
//       3. w lies in a region [base, top) and the nearest allocated block
//          start at or before w covers w (interior pointers produced by
//          unsafe addr_of(arr[i]) / addr_of(struct.field)); conservative.
//     A marked block's payload [chunk+16, chunk+total) is scanned word by
//     word; marking uses the mark bitmap to deduplicate and an explicit work
//     stack (2 MiB initial, mmap/VirtualAlloc, doubled on growth) to handle
//     cycles and deep chains iteratively.
//   * Sweep walks each region base..top using [chunk+8]; marked blocks keep
//     their block-start bit (mark bits are cleared), unmarked blocks lose the
//     block-start bit and go to the free list for their size class.  tag=1
//     blocks are never touched (they never live in regions).
//   * Work-stack allocation failure aborts the current cycle (mark bits
//     cleared, heap untouched) and sets h_gc_disabled (sticky).  A missing
//     h_stack_top (hand-written _start in runtime unit tests) also disables
//     GC, mirroring ARM64.
//
// Everything below uses only raw mmap/VirtualAlloc inside GC (never
// h_rt_alloc), so a collection cannot recurse into the allocator.

#include <cstdint>
#include <string>

#include "x64.hpp"
#include "x64_runtime.hpp"

namespace {

using namespace x64;

// GC constants (kept local to this header so x64_runtime.cpp only needs the
// include).
constexpr uint64_t kGcAllocSizeLimit = 0x7FFFFFFFFFFFFF00ULL;  // same as h_rt_alloc
constexpr uint64_t kGcRegionMin = 16ULL * 1024 * 1024;
constexpr uint64_t kGcThresholdInit = 8ULL * 1024 * 1024;
constexpr uint64_t kGcWorkInit = 2ULL * 1024 * 1024;
constexpr uint64_t kGcRegionMax = 1024;
constexpr uint64_t kGcRegionEntrySize = 48;
constexpr uint64_t kGcSmallMax = 4096;
constexpr uint64_t kGcMidMax = 16ULL * 1024 * 1024;
constexpr uint64_t kGcFreeListSlots = 4352;
constexpr uint64_t kGcMinBlock = 32;
constexpr uint64_t kGcSysMmap = 9;
constexpr uint64_t kGcSysMunmap = 11;
constexpr uint64_t kGcMmapErrorLimit = 0xFFFFFFFFFFFFF000ULL;
// Region entry field offsets.
constexpr int32_t kGcRegBase = 0;
constexpr int32_t kGcRegEnd = 8;
constexpr int32_t kGcRegTop = 16;
constexpr int32_t kGcRegBlockBmp = 24;
constexpr int32_t kGcRegMarkBmp = 32;

// Emit an anonymous RW mapping of `sizeReg` bytes; RAX receives the base.
// `sizeReg` must be a callee-saved register.  On failure jumps to failLabel.
// Linux: mmap(NULL, size, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS,
// -1, 0).  Windows: VirtualAlloc(NULL, size, MEM_COMMIT|MEM_RESERVE,
// PAGE_READWRITE).  The caller guarantees RSP%16==0 and, on Windows, 32 bytes
// of shadow space at [RSP].
inline void emitGcOsMap(Asm& a, X64Target target, int sizeReg, const std::string& failLabel) {
    if (target == X64Target::Windows) {
        a.movImm(RCX, 0);
        a.mov(RDX, sizeReg);
        a.movImm(R8, 0x3000);  // MEM_COMMIT | MEM_RESERVE
        a.movImm(R9, 4);       // PAGE_READWRITE
        a.call("__imp_VirtualAlloc");
        a.test(RAX, RAX);
        a.jcc(E, failLabel);
    } else {
        a.movImm(RDI, 0);
        a.mov(RSI, sizeReg);
        a.movImm(RDX, 3);      // PROT_READ | PROT_WRITE
        a.movImm(R10, 0x22);   // MAP_PRIVATE | MAP_ANONYMOUS
        a.movImm(R8, 0xFFFFFFFFFFFFFFFFULL);  // fd = -1
        a.movImm(R9, 0);       // offset = 0
        a.movImm(RAX, kGcSysMmap);
        a.syscall();
        a.movImm(RCX, kGcMmapErrorLimit);
        a.cmp(RAX, RCX);
        a.jcc(AE, failLabel);
    }
}

// Release a mapping created by emitGcOsMap.  Linux: munmap(addr, size);
// Windows: VirtualFree(addr, 0, MEM_RELEASE).  addrReg/sizeReg must be
// callee-saved when target==Windows (the API call clobbers caller-saved
// registers); on Linux the syscall only clobbers RCX/R11/RAX.
inline void emitGcOsUnmap(Asm& a, X64Target target, int addrReg, int sizeReg) {
    if (target == X64Target::Windows) {
        a.mov(RCX, addrReg);
        a.movImm(RDX, 0);
        a.movImm(R8, 0x8000);  // MEM_RELEASE
        a.call("__imp_VirtualFree");
    } else {
        a.mov(RDI, addrReg);
        a.mov(RSI, sizeReg);
        a.movImm(RAX, kGcSysMunmap);
        a.syscall();
    }
}



// ---------------------------------------------------------------------------
// GC runtime helpers: h_gc_work_grow, h_gc_mark_word, h_gc_set_block_bit,
// h_gc_scan_words, h_gc_collect.
// ---------------------------------------------------------------------------
inline void emitX64GcRuntime(Asm& a, X64Target target) {
    // h_gc_work_grow: double the mark work stack (mmap/VirtualAlloc new, copy
    // used entries, release old).  Returns RAX=1 on success, 0 on failure
    // (the collector then aborts the cycle and disables GC).
    {
        std::string failL = a.newLabel("gcwork_fail");
        std::string haveSize = a.newLabel("gcwork_havesize");
        std::string copyDone = a.newLabel("gcwork_copied");
        std::string copyLoop = a.newLabel("gcwork_copyloop");
        std::string skipFree = a.newLabel("gcwork_skipfree");
        a.bind("h_gc_work_grow");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.push(RBX);
        a.push(R12);
        a.push(R13);
        a.push(R14);
        a.push(R15);
        // rbp%16==0; 5 pushes -> rsp%16==8; sub 0x48 (72) -> rsp%16==0 and
        // [rsp, rsp+32) is the Win64 shadow area.  Locals live at [rbp-48].
        a.subImm(RSP, 0x48);
        a.movSymbol(R12, "h_gc_work_base");
        a.movSymbol(R13, "h_gc_work_top");
        a.movSymbol(R14, "h_gc_work_end");
        a.mov(RBX, R14);
        a.sub(RBX, R12);  // old size
        a.mov(R15, RBX);
        a.shlImm(R15, 1);  // new size = 2 * old
        a.test(R15, R15);
        a.jcc(NE, haveSize);
        a.movImm(R15, kGcWorkInit);
        a.bind(haveSize);
        emitGcOsMap(a, target, R15, failL);  // RAX = new base
        a.mov(Mem::at(RBP, -48), RAX);
        // Copy the used prefix [base, top) (always 8-byte aligned).
        a.mov(R8, R13);
        a.sub(R8, R12);
        a.test(R8, R8);
        a.jcc(E, copyDone);
        a.mov(R9, R12);
        a.mov(R10, RAX);
        a.bind(copyLoop);
        a.mov(R11, Mem::at(R9, 0));
        a.mov(Mem::at(R10, 0), R11);
        a.addImm(R9, 8);
        a.addImm(R10, 8);
        a.subImm(R8, 8);
        a.jcc(NE, copyLoop);
        a.bind(copyDone);
        a.test(R12, R12);
        a.jcc(E, skipFree);
        emitGcOsUnmap(a, target, R12, RBX);
        a.bind(skipFree);
        a.mov(RAX, Mem::at(RBP, -48));
        a.movSymbolStore("h_gc_work_base", RAX);
        a.mov(R8, R13);
        a.sub(R8, R12);  // old used bytes
        a.mov(R9, RAX);
        a.add(R9, R8);
        a.movSymbolStore("h_gc_work_top", R9);
        a.mov(R9, RAX);
        a.add(R9, R15);
        a.movSymbolStore("h_gc_work_end", R9);
        a.movImm(RAX, 1);
        a.addImm(RSP, 0x48);
        a.pop(R15);
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.pop(RBP);
        a.ret();
        a.bind(failL);
        a.movImm(RAX, 0);
        a.addImm(RSP, 0x48);
        a.pop(R15);
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.pop(RBP);
        a.ret();
    }

    // h_gc_mark_word(RDI = word): conservative candidate validation and
    // marking.  Marks at most one block; already-marked blocks are a no-op.
    // Preserves all callee-saved registers (used inside GC scan loops).
    {
        std::string done = a.newLabel("gcmw_done");
        std::string deltaLoop = a.newLabel("gcmw_delta");
        std::string nextDelta = a.newLabel("gcmw_nextdelta");
        std::string regionLoop = a.newLabel("gcmw_region");
        std::string nextRegion = a.newLabel("gcmw_nextregion");
        std::string interior = a.newLabel("gcmw_interior");
        std::string intRegionLoop = a.newLabel("gcmw_intregion");
        std::string intNextRegion = a.newLabel("gcmw_intnextregion");
        std::string intWordScan = a.newLabel("gcmw_intword");
        std::string intBitLoop = a.newLabel("gcmw_intbit");
        std::string intPrevWord = a.newLabel("gcmw_intprev");
        std::string intFound = a.newLabel("gcmw_intfound");
        std::string markFound = a.newLabel("gcmw_markfound");
        std::string haveRoom = a.newLabel("gcmw_room");
        std::string growFail = a.newLabel("gcmw_growfail");
        a.bind("h_gc_mark_word");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.push(RBX);
        a.push(R12);
        a.push(R13);
        a.push(R14);
        a.push(R15);
        a.subImm(RSP, 56);  // rbp-40-56 = rbp-96, 16-byte aligned
        a.movSymbol(RAX, "h_gc_abort");
        a.test(RAX, RAX);
        a.jcc(NE, done);
        a.mov(R12, RDI);       // w
        // Forms 1/2 index the block-start bitmap with (w - delta - base) >> 3.
        // That only identifies a real block start when w is 8-byte aligned:
        // an unaligned interior pointer such as chunk+25 (String data + 1)
        // would round down onto chunk's block-start bit, mark the bogus
        // chunk+1, and crash while scanning its garbage "total".  Unaligned
        // words go straight to the interior form (nearest block start at or
        // before w, validated against [chunk+16, chunk+total)).
        a.test(R12, 7);
        a.jcc(NE, interior);
        a.movImm(R13, 16);     // delta (16 = payload, then 24 = String)
        a.bind(deltaLoop);
        a.mov(R14, R12);
        a.sub(R14, R13);       // candidate chunk
        a.leaSymbol(R15, "h_gc_regions");
        a.movImm(RBX, 0);
        a.bind(regionLoop);
        a.movSymbol(RAX, "h_gc_region_count");
        a.cmp(RBX, RAX);
        a.jcc(AE, nextDelta);
        a.mov(R10, RBX);
        a.imulImm(R10, 48);
        a.mov(R9, R15);
        a.add(R9, R10);  // region entry
        a.mov(RAX, Mem::at(R9, kGcRegBase));
        a.cmp(R14, RAX);
        a.jcc(B, nextRegion);
        a.mov(RAX, Mem::at(R9, kGcRegTop));
        a.cmp(R14, RAX);
        a.jcc(AE, nextRegion);
        a.mov(R11, Mem::at(R9, kGcRegBase));
        a.mov(R10, R14);
        a.sub(R10, R11);
        a.shrImm(R10, 3);  // bit index
        a.mov(R11, R10);
        a.shrImm(R11, 6);  // bitmap word index
        a.mov(RAX, Mem::at(R9, kGcRegBlockBmp));
        a.mov(RAX, Mem::indexed(RAX, R11, 8, 0));
        a.mov(RCX, R10);
        a.andImm(RCX, 63);
        a.movImm(RDX, 1);
        a.shlCl(RDX);
        a.test(RAX, RDX);
        a.jcc(NE, markFound);
        a.bind(nextRegion);
        a.inc(RBX);
        a.jmp(regionLoop);
        a.bind(nextDelta);
        a.cmpImm(R13, 16);
        a.jcc(NE, interior);
        a.movImm(R13, 24);
        a.jmp(deltaLoop);

        // Third form: interior pointer.  w must lie inside a region; the
        // nearest set block-start bit at or before w must belong to a block
        // that still covers w (chunk <= w < chunk+total), otherwise w points
        // into a free block or unallocated space and is not a live pointer.
        a.bind(interior);
        a.leaSymbol(R15, "h_gc_regions");
        a.movImm(RBX, 0);
        a.bind(intRegionLoop);
        a.movSymbol(RAX, "h_gc_region_count");
        a.cmp(RBX, RAX);
        a.jcc(AE, done);
        a.mov(R10, RBX);
        a.imulImm(R10, 48);
        a.mov(R9, R15);
        a.add(R9, R10);  // region entry
        a.mov(RAX, Mem::at(R9, kGcRegBase));
        a.cmp(R12, RAX);
        a.jcc(B, intNextRegion);
        a.mov(RAX, Mem::at(R9, kGcRegTop));
        a.cmp(R12, RAX);
        a.jcc(AE, intNextRegion);
        a.mov(R10, R12);
        a.mov(R11, Mem::at(R9, kGcRegBase));
        a.sub(R10, R11);
        a.shrImm(R10, 3);  // bit index of w
        a.mov(R11, R10);
        a.shrImm(R11, 6);  // bitmap word index
        a.mov(RCX, R10);
        a.andImm(RCX, 63);  // bit position within the word
        a.mov(RSI, Mem::at(R9, kGcRegBlockBmp));
        a.mov(RDX, Mem::indexed(RSI, R11, 8, 0));
        a.bind(intWordScan);
        a.test(RDX, RDX);
        a.jcc(E, intPrevWord);
        a.bind(intBitLoop);
        a.movImm(RAX, 1);
        a.shlCl(RAX);
        a.test(RDX, RAX);
        a.jcc(NE, intFound);
        a.dec(RCX);
        a.jcc(NS, intBitLoop);
        a.bind(intPrevWord);
        a.test(R11, R11);
        a.jcc(E, done);
        a.dec(R11);
        a.mov(RDX, Mem::indexed(RSI, R11, 8, 0));
        a.movImm(RCX, 63);
        a.jmp(intWordScan);
        a.bind(intFound);
        // chunk = base + bitIndex * 8 = base + wordIdx*512 + bit*8.
        a.mov(R14, R11);
        a.shlImm(R14, 9);
        a.mov(R10, RCX);
        a.shlImm(R10, 3);
        a.add(R14, R10);
        a.mov(RAX, Mem::at(R9, kGcRegBase));
        a.add(R14, RAX);
        // Reject unless w is inside the payload [chunk+16, chunk+total): the
        // block header and block end/outside addresses are not references
        // (shared candidate rule with ARM64).
        a.mov(RAX, R14);
        a.addImm(RAX, 16);
        a.cmp(R12, RAX);
        a.jcc(B, done);
        a.mov(RAX, Mem::at(R14, 8));
        a.add(RAX, R14);
        a.cmp(R12, RAX);
        a.jcc(AE, done);
        a.jmp(markFound);
        a.bind(intNextRegion);
        a.inc(RBX);
        a.jmp(intRegionLoop);

        a.bind(markFound);
        // R9 = region entry, R14 = chunk.
        a.mov(R11, Mem::at(R9, kGcRegBase));
        a.mov(R10, R14);
        a.sub(R10, R11);
        a.shrImm(R10, 3);
        a.mov(R11, R10);
        a.shrImm(R11, 6);
        a.mov(RCX, R10);
        a.andImm(RCX, 63);
        a.movImm(RDX, 1);
        a.shlCl(RDX);
        a.mov(RAX, Mem::at(R9, kGcRegMarkBmp));
        a.mov(RSI, Mem::indexed(RAX, R11, 8, 0));
        a.test(RSI, RDX);
        a.jcc(NE, done);  // already marked
        a.or_(RSI, RDX);
        a.mov(Mem::indexed(RAX, R11, 8, 0), RSI);
        // live_bytes += total
        a.mov(RAX, Mem::at(R14, 8));
        a.movSymbol(RDX, "h_gc_live_bytes");
        a.add(RDX, RAX);
        a.movSymbolStore("h_gc_live_bytes", RDX);
        // Push chunk onto the work stack (grow on demand).
        a.movSymbol(RAX, "h_gc_work_top");
        a.movSymbol(RDX, "h_gc_work_end");
        a.lea(RSI, Mem::at(RAX, 8));
        a.cmp(RSI, RDX);
        a.jcc(BE, haveRoom);
        a.call("h_gc_work_grow");
        a.test(RAX, RAX);
        a.jcc(E, growFail);
        a.movSymbol(RAX, "h_gc_work_top");
        a.bind(haveRoom);
        a.mov(Mem::at(RAX, 0), R14);
        a.addImm(RAX, 8);
        a.movSymbolStore("h_gc_work_top", RAX);
        a.jmp(done);
        a.bind(growFail);
        a.movImm(RAX, 1);
        a.movSymbolStore("h_gc_abort", RAX);
        a.bind(done);
        a.addImm(RSP, 56);
        a.pop(R15);
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(RBX);
        a.pop(RBP);
        a.ret();
    }

    // h_gc_set_block_bit(RDI = chunk): set the block-start bit of an allocated
    // block in whichever region contains it.  Caller-saved registers only.
    {
        std::string loop = a.newLabel("gcsb_loop");
        std::string next = a.newLabel("gcsb_next");
        std::string done = a.newLabel("gcsb_done");
        a.bind("h_gc_set_block_bit");
        a.leaSymbol(R9, "h_gc_regions");
        a.movImm(R8, 0);
        a.bind(loop);
        a.movSymbol(R10, "h_gc_region_count");
        a.cmp(R8, R10);
        a.jcc(AE, done);
        a.mov(RAX, Mem::at(R9, kGcRegBase));
        a.cmp(RDI, RAX);
        a.jcc(B, next);
        a.mov(RAX, Mem::at(R9, kGcRegEnd));
        a.cmp(RDI, RAX);
        a.jcc(AE, next);
        a.mov(R11, Mem::at(R9, kGcRegBase));
        a.mov(RCX, RDI);
        a.sub(RCX, R11);
        a.shrImm(RCX, 3);
        a.mov(RDX, RCX);
        a.shrImm(RDX, 6);
        a.andImm(RCX, 63);
        a.movImm(RAX, 1);
        a.shlCl(RAX);
        a.mov(RSI, Mem::at(R9, kGcRegBlockBmp));
        a.mov(R11, Mem::indexed(RSI, RDX, 8, 0));
        a.or_(R11, RAX);
        a.mov(Mem::indexed(RSI, RDX, 8, 0), R11);
        a.jmp(done);
        a.bind(next);
        a.addImm(R9, 48);
        a.inc(R8);
        a.jmp(loop);
        a.bind(done);
        a.ret();
    }

    // h_gc_scan_words(RDI = start, RSI = end): call h_gc_mark_word for every
    // 8-byte word in [start, end) whose full 8 bytes fit.  Preserves
    // callee-saved registers.
    {
        std::string loop = a.newLabel("gcsw_loop");
        std::string done = a.newLabel("gcsw_done");
        a.bind("h_gc_scan_words");
        a.push(RBP);
        a.mov(RBP, RSP);
        a.push(RBX);
        a.push(R12);
        a.mov(RBX, RDI);
        a.mov(R12, RSI);
        a.bind(loop);
        a.lea(RAX, Mem::at(RBX, 8));
        a.cmp(RAX, R12);
        a.jcc(A, done);
        a.mov(RDI, Mem::at(RBX, 0));
        a.call("h_gc_mark_word");
        a.addImm(RBX, 8);
        a.jmp(loop);
        a.bind(done);
        a.pop(R12);
        a.pop(RBX);
        a.pop(RBP);
        a.ret();
    }

    // h_gc_collect: one full conservative mark-sweep cycle.  Called from
    // h_rt_alloc with the allocator lock held and RSP%16==0 (after `call`,
    // entry RSP%16==8).  Saves/restores every GPR; never allocates from the H
    // heap.  On any internal failure the cycle is abandoned (mark bits
    // cleared) and GC is disabled for the rest of the process.
    {
        std::string noSync = a.newLabel("gcc_nosync");
        std::string skipStack = a.newLabel("gcc_skipstack");
        std::string skipData1 = a.newLabel("gcc_skipdata1");
        std::string skipData2 = a.newLabel("gcc_skipdata2");
        std::string workLoop = a.newLabel("gcc_work");
        std::string workScan = a.newLabel("gcc_workscan");
        std::string sweep = a.newLabel("gcc_sweep");
        std::string sweepDone = a.newLabel("gcc_sweepdone");
        std::string regionLoop = a.newLabel("gcc_region");
        std::string chunkLoop = a.newLabel("gcc_chunk");
        std::string chunkAdvance = a.newLabel("gcc_advance");
        std::string nextRegion = a.newLabel("gcc_nextregion");
        std::string freeBlock = a.newLabel("gcc_free");
        std::string freeMid = a.newLabel("gcc_freemid");
        std::string freeLarge = a.newLabel("gcc_freelarge");
        std::string pushFree = a.newLabel("gcc_pushfree");
        std::string threshOk = a.newLabel("gcc_threshok");
        std::string abort = a.newLabel("gcc_abort");
        std::string abortRegionLoop = a.newLabel("gcc_abortregion");
        std::string abortZeroLoop = a.newLabel("gcc_abortzero");
        std::string abortNextRegion = a.newLabel("gcc_abortnext");
        std::string abortDone = a.newLabel("gcc_abortdone");
        std::string disableExit = a.newLabel("gcc_disable");
        std::string cleanExit = a.newLabel("gcc_cleanexit");
        std::string restore = a.newLabel("gcc_restore");

        a.bind("h_gc_collect");
        // Save all 15 GPRs (root scan covers them) and anchor RBP at the save
        // block.  Entry RSP%16==8, 120 bytes of pushes -> RSP%16==0.
        a.push(RAX);
        a.push(RCX);
        a.push(RDX);
        a.push(RBX);
        a.push(RBP);
        a.push(RSI);
        a.push(RDI);
        a.push(R8);
        a.push(R9);
        a.push(R10);
        a.push(R11);
        a.push(R12);
        a.push(R13);
        a.push(R14);
        a.push(R15);
        a.mov(RBP, RSP);
        a.subImm(RSP, 0x60);  // 16-byte aligned frame; no OS calls made here
        a.movImm(RAX, 1);
        a.movSymbolStore("h_gc_running", RAX);
        a.movImm(RAX, 0);
        a.movSymbolStore("h_gc_abort", RAX);
        a.movSymbolStore("h_gc_live_bytes", RAX);
        // Hand-written _start (runtime unit tests) never sets h_stack_top:
        // scanning the stack is impossible, so disable GC for the process.
        a.movSymbol(RAX, "h_stack_top");
        a.test(RAX, RAX);
        a.jcc(E, disableExit);
        // Make the current region's sweep limit current before validation.
        a.movSymbol(RAX, "h_gc_cur");
        a.test(RAX, RAX);
        a.jcc(E, noSync);
        a.movSymbol(RCX, "h_heap_ptr");
        a.mov(Mem::at(RAX, kGcRegTop), RCX);
        a.bind(noSync);
        // Roots: main thread stack [RSP, h_stack_top) (includes the saved
        // registers of this frame and of h_rt_alloc).
        a.mov(RDI, RSP);
        a.movSymbol(RSI, "h_stack_top");
        a.cmp(RSI, RDI);
        a.jcc(BE, skipStack);
        a.call("h_gc_scan_words");
        a.bind(skipStack);
        // Roots: program data segment, excluding [h_gc_meta_lo, h_gc_meta_hi).
        a.leaSymbol(RDI, "h_data_lo");
        a.leaSymbol(RSI, "h_gc_meta_lo");
        a.cmp(RSI, RDI);
        a.jcc(BE, skipData1);
        a.call("h_gc_scan_words");
        a.bind(skipData1);
        a.leaSymbol(RDI, "h_gc_meta_hi");
        a.leaSymbol(RSI, "h_data_hi");
        a.cmp(RSI, RDI);
        a.jcc(BE, skipData2);
        a.call("h_gc_scan_words");
        a.bind(skipData2);
        // Transitive closure over the work stack.
        a.bind(workLoop);
        a.movSymbol(RAX, "h_gc_abort");
        a.test(RAX, RAX);
        a.jcc(NE, abort);
        a.movSymbol(R12, "h_gc_work_top");
        a.movSymbol(R13, "h_gc_work_base");
        a.cmp(R12, R13);
        a.jcc(BE, sweep);
        a.subImm(R12, 8);
        a.movSymbolStore("h_gc_work_top", R12);
        a.mov(R14, Mem::at(R12, 0));  // chunk
        a.mov(R15, Mem::at(R14, 8));
        a.add(R15, R14);  // end = chunk + total
        a.lea(R12, Mem::at(R14, 16));
        a.bind(workScan);
        a.movSymbol(RAX, "h_gc_abort");
        a.test(RAX, RAX);
        a.jcc(NE, abort);
        a.lea(RAX, Mem::at(R12, 8));
        a.cmp(RAX, R15);
        a.jcc(A, workLoop);
        a.mov(RDI, Mem::at(R12, 0));
        a.call("h_gc_mark_word");
        a.addImm(R12, 8);
        a.jmp(workScan);

        // Sweep.  No calls in this section; all GPRs are free scratch.
        a.bind(sweep);
        a.leaSymbol(R12, "h_gc_regions");
        a.movSymbol(R13, "h_gc_region_count");
        a.imulImm(R13, 48);
        a.leaSymbol(RAX, "h_gc_regions");
        a.add(R13, RAX);  // table end
        a.bind(regionLoop);
        a.cmp(R12, R13);
        a.jcc(AE, sweepDone);
        a.mov(R14, Mem::at(R12, kGcRegBase));
        a.mov(R15, Mem::at(R12, kGcRegTop));
        a.mov(R8, Mem::at(R12, kGcRegBlockBmp));
        a.mov(R9, Mem::at(R12, kGcRegMarkBmp));
        a.mov(R10, R14);  // p = base
        a.bind(chunkLoop);
        a.cmp(R10, R15);
        a.jcc(AE, nextRegion);
        a.mov(R11, Mem::at(R10, 8));  // total
        a.mov(RAX, Mem::at(R10, 0));  // tag
        a.cmpImm(RAX, 1);
        a.jcc(E, chunkAdvance);  // never touch tag=1 blocks
        a.mov(RAX, R10);
        a.sub(RAX, R14);
        a.shrImm(RAX, 3);  // bit index
        a.mov(RDX, RAX);
        a.shrImm(RDX, 6);
        a.mov(RCX, RAX);
        a.andImm(RCX, 63);
        a.movImm(RSI, 1);
        a.shlCl(RSI);
        a.mov(RAX, Mem::indexed(R9, RDX, 8, 0));
        a.test(RAX, RSI);
        a.jcc(E, freeBlock);
        // Marked: clear mark bit, keep block-start bit.
        a.mov(RDI, RSI);
        a.not_(RDI);
        a.and_(RAX, RDI);
        a.mov(Mem::indexed(R9, RDX, 8, 0), RAX);
        a.jmp(chunkAdvance);
        a.bind(freeBlock);
        // Unmarked.  A block whose block-start bit is already clear was freed
        // by an earlier GC and is still sitting on its free list: leave it
        // alone (pushing it again would create duplicate list nodes, and a
        // later allocation would hand out a live block twice).  Only blocks
        // that are currently allocated (block-start bit set) are cleared and
        // pushed onto the size-class list.
        a.mov(RAX, Mem::indexed(R8, RDX, 8, 0));
        a.test(RAX, RSI);
        a.jcc(E, chunkAdvance);
        a.mov(RDI, RSI);
        a.not_(RDI);
        a.and_(RAX, RDI);
        a.mov(Mem::indexed(R8, RDX, 8, 0), RAX);
        a.movImm(RAX, static_cast<int32_t>(kGcSmallMax));
        a.cmp(R11, RAX);
        a.jcc(A, freeMid);
        a.mov(RDI, R11);
        a.shrImm(RDI, 4);
        a.dec(RDI);
        a.leaSymbol(RAX, "h_gc_free_lists");
        a.lea(RDI, Mem::indexed(RAX, RDI, 8, 0));
        a.jmp(pushFree);
        a.bind(freeMid);
        a.movImm(RAX, static_cast<int32_t>(kGcMidMax));
        a.cmp(R11, RAX);
        a.jcc(A, freeLarge);
        a.mov(RDI, R11);
        a.shrImm(RDI, 12);
        a.addImm(RDI, 254);
        a.leaSymbol(RAX, "h_gc_free_lists");
        a.lea(RDI, Mem::indexed(RAX, RDI, 8, 0));
        a.jmp(pushFree);
        a.bind(freeLarge);
        a.leaSymbol(RDI, "h_gc_free_large");
        a.bind(pushFree);
        a.mov(RAX, Mem::at(RDI, 0));
        a.mov(Mem::at(R10, 16), RAX);
        a.lea(RAX, Mem::at(R10, 16));
        a.mov(Mem::at(RDI, 0), RAX);
        a.bind(chunkAdvance);
        a.add(R10, R11);
        a.jmp(chunkLoop);
        a.bind(nextRegion);
        a.addImm(R12, 48);
        a.jmp(regionLoop);

        a.bind(sweepDone);
        a.movImm(RAX, 0);
        a.movSymbolStore("h_gc_alloc_bytes", RAX);
        // threshold = max(8 MiB, live * 2)
        a.movSymbol(RAX, "h_gc_live_bytes");
        a.add(RAX, RAX);
        a.movImm(RCX, kGcThresholdInit);
        a.cmp(RAX, RCX);
        a.jcc(AE, threshOk);
        a.mov(RAX, RCX);
        a.bind(threshOk);
        a.movSymbolStore("h_gc_threshold", RAX);
        a.jmp(cleanExit);

        // Abandon the cycle: clear every mark bit (zero the mark bitmaps),
        // leave the heap untouched, reset the allocation counter, and make the
        // GC disable sticky.
        a.bind(abort);
        a.leaSymbol(R12, "h_gc_regions");
        a.movSymbol(R13, "h_gc_region_count");
        a.imulImm(R13, 48);
        a.leaSymbol(RAX, "h_gc_regions");
        a.add(R13, RAX);
        a.bind(abortRegionLoop);
        a.cmp(R12, R13);
        a.jcc(AE, abortDone);
        a.mov(R14, Mem::at(R12, kGcRegEnd));
        a.mov(R15, Mem::at(R12, kGcRegBase));
        a.sub(R14, R15);
        a.shrImm(R14, 9);  // bitmap bytes / 8 = qword count
        a.mov(R15, Mem::at(R12, kGcRegMarkBmp));
        a.bind(abortZeroLoop);
        a.test(R14, R14);
        a.jcc(E, abortNextRegion);
        a.movImm(RAX, 0);
        a.mov(Mem::at(R15, 0), RAX);
        a.addImm(R15, 8);
        a.dec(R14);
        a.jmp(abortZeroLoop);
        a.bind(abortNextRegion);
        a.addImm(R12, 48);
        a.jmp(abortRegionLoop);
        a.bind(abortDone);
        a.movImm(RAX, 0);
        a.movSymbolStore("h_gc_alloc_bytes", RAX);
        a.bind(disableExit);
        a.movImm(RAX, 1);
        a.movSymbolStore("h_gc_disabled", RAX);
        a.bind(cleanExit);
        a.movImm(RAX, 0);
        a.movSymbolStore("h_gc_running", RAX);
        a.bind(restore);
        a.mov(RSP, RBP);
        a.pop(R15);
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(R11);
        a.pop(R10);
        a.pop(R9);
        a.pop(R8);
        a.pop(RDI);
        a.pop(RSI);
        a.pop(RBP);
        a.pop(RBX);
        a.pop(RDX);
        a.pop(RCX);
        a.pop(RAX);
        a.ret();
    }
}

// ---------------------------------------------------------------------------
// h_rt_alloc (both targets) and the Linux-only h_rt_raw_alloc / h_rt_raw_free.
// ---------------------------------------------------------------------------
inline void emitX64AllocRuntime(Asm& a, X64RuntimeData& data, X64Target target,
                                const X64RuntimeHooks& hooks) {
    // ---- h_rt_alloc(size=RDI) -> RAX: 16-byte aligned, zero-initialized ----
    {
        std::string oomPlain = a.newLabel("alloc_oom_plain");
        std::string oomLocked = a.newLabel("alloc_oom_locked");
        std::string oomMsg = a.newLabel("alloc_oom_msg");
        std::string retL = a.newLabel("alloc_ret");
        std::string totalReady = a.newLabel("alloc_total_ready");
        std::string minOk = a.newLabel("alloc_minok");
        std::string roundOk = a.newLabel("alloc_roundok");
        std::string skipGc = a.newLabel("alloc_skipgc");
        std::string bumpL = a.newLabel("alloc_bump");
        std::string popL = a.newLabel("alloc_pop");
        std::string allocOk = a.newLabel("alloc_ok");
        std::string midL = a.newLabel("alloc_mid");
        std::string largeL = a.newLabel("alloc_large");
        std::string newRegL = a.newLabel("alloc_newregion");
        std::string noOld = a.newLabel("alloc_noold");
        std::string regionSizeOk = a.newLabel("alloc_rsok");
        std::string bmpFail = a.newLabel("alloc_bmpfail");
        std::string zeroLoop = a.newLabel("alloc_zero");
        std::string zeroDone = a.newLabel("alloc_zerodone");
        std::string largeLoop = a.newLabel("alloc_largeloop");
        std::string largeNext = a.newLabel("alloc_largenext");
        std::string largeZero = a.newLabel("alloc_largezero");
        std::string largeZeroDone = a.newLabel("alloc_largezerodone");

        a.bind("h_rt_alloc");
        // Save every GPR before anything is clobbered: the values in
        // caller-saved registers at the call site are conservative roots too.
        // Layout after the 15 pushes (RBP anchors the block):
        //   [rbp+0]=R15, +8=R14, +16=R13, +24=R12, +32=R11, +40=R10, +48=R9,
        //   +56=R8, +64=RDI, +72=RSI, +80=RBP, +88=RBX, +96=RDX, +104=RCX,
        //   +112=RAX.  RSP after pushes is 16-byte aligned (entry was 8).
        a.push(RAX);
        a.push(RCX);
        a.push(RDX);
        a.push(RBX);
        a.push(RBP);
        a.push(RSI);
        a.push(RDI);
        a.push(R8);
        a.push(R9);
        a.push(R10);
        a.push(R11);
        a.push(R12);
        a.push(R13);
        a.push(R14);
        a.push(R15);
        a.mov(RBP, RSP);
        // 0x80-byte frame: [rsp, rsp+0x20) is the Win64 shadow area and
        // [rbp-8 .. rbp-0x60) holds locals; RSP stays 16-byte aligned.
        a.subImm(RSP, 0x80);
        a.movImm(RAX, kGcAllocSizeLimit);
        a.cmp(RDI, RAX);
        a.jcc(A, oomPlain);  // unsigned: negative or huge size, lock not held

        if (hooks.customAllocator) {
            std::string bootstrap = a.newLabel("alloc_bootstrap");
            std::string customOom = a.newLabel("alloc_custom_oom");
            std::string zeroLoopC = a.newLabel("alloc_custom_zero");
            std::string zeroDoneC = a.newLabel("alloc_custom_zerodone");
            // total = (size + 16-byte header + 15) & ~15 (exact old semantics)
            a.mov(R8, RDI);
            a.addImm(R8, 31);
            a.andImm(R8, -16);
            a.movSymbol(RAX, "h_alloc_ready");
            a.test(RAX, RAX);
            a.jcc(E, bootstrap);
            // ---- custom allocator path (unchanged semantics) ------------
            a.mov(RBX, R8);
            a.movSymbol(RDI, "h_alloc_self");
            a.mov(RSI, RBX);
            a.call(hooks.allocatorAlloc);
            a.test(RAX, RAX);
            a.jcc(E, customOom);
            a.mov(R8, RAX);
            a.movImm(R10, 0);
            a.mov(R11, RBX);
            a.shrImm(R11, 3);
            a.bind(zeroLoopC);
            a.cmp(R10, R11);
            a.jcc(AE, zeroDoneC);
            a.movImm(RAX, 0);
            a.mov(Mem::indexed(R8, R10, 8, 0), RAX);
            a.inc(R10);
            a.jmp(zeroLoopC);
            a.bind(zeroDoneC);
            a.movImm(RAX, 1);
            a.mov(Mem::at(R8, 0), RAX);  // tag = 1 (custom-allocated block)
            a.mov(Mem::at(R8, 8), RBX);
            a.lea(RAX, Mem::at(R8, 16));
            a.jmp(retL);
            a.bind(customOom);
            a.lea(RSP, Mem::at(RBP, 120));
            a.jmp(oomMsg);
            a.bind(bootstrap);
            a.mov(RDI, R8);
            a.jmp(totalReady);
        } else {
            a.addImm(RDI, 31);
            a.andImm(RDI, -16);
        }
        a.bind(totalReady);
        // total = max(32, total) so the payload always fits the free-list
        // next pointer at chunk+16; > 4096 is rounded up to a 4 KiB multiple.
        a.movImm(RAX, static_cast<int32_t>(kGcMinBlock));
        a.cmp(RDI, RAX);
        a.jcc(AE, minOk);
        a.mov(RDI, RAX);
        a.bind(minOk);
        a.movImm(RAX, static_cast<int32_t>(kGcSmallMax));
        a.cmp(RDI, RAX);
        a.jcc(BE, roundOk);
        a.addImm(RDI, 4095);
        a.andImm(RDI, -4096);
        a.bind(roundOk);
        a.mov(R12, RDI);  // R12 = total (preserved across GC and helper calls)

        // Acquire the allocator lock (spinlock on Linux, SRW lock on Windows).
        a.leaSymbol(RDI, "h_rt__alloc_lock");
        a.call("h_rt_thread__lock");
        // GC trigger: only with no live workers, no custom allocator, raw_alloc
        // unused, not reentrant, and the allocation counter reached the
        // threshold.  Runs before deciding the allocation.
        a.movSymbol(RAX, "h_gc_disabled");
        a.test(RAX, RAX);
        a.jcc(NE, skipGc);
        a.movSymbol(RAX, "h_gc_running");
        a.test(RAX, RAX);
        a.jcc(NE, skipGc);
        a.movSymbol(RAX, "h_gc_threads");
        a.test(RAX, RAX);
        a.jcc(NE, skipGc);
        a.movSymbol(RAX, "h_alloc_ready");
        a.test(RAX, RAX);
        a.jcc(NE, skipGc);
        a.movSymbol(RAX, "h_gc_alloc_bytes");
        a.movSymbol(RCX, "h_gc_threshold");
        a.cmp(RAX, RCX);
        a.jcc(B, skipGc);
        a.call("h_gc_collect");
        a.bind(skipGc);

        // ---- free-list lookup: small (<= 4096) / mid (<= 16 MiB) ----------
        a.movImm(RAX, static_cast<int32_t>(kGcSmallMax));
        a.cmp(R12, RAX);
        a.jcc(A, midL);
        a.mov(R13, R12);
        a.shrImm(R13, 4);
        a.dec(R13);  // small index = (total>>4)-1, 1..255
        a.leaSymbol(R14, "h_gc_free_lists");
        a.lea(R13, Mem::indexed(R14, R13, 8, 0));
        a.jmp(popL);
        a.bind(midL);
        a.movImm(RAX, static_cast<int32_t>(kGcMidMax));
        a.cmp(R12, RAX);
        a.jcc(A, largeL);
        a.mov(R13, R12);
        a.shrImm(R13, 12);
        a.addImm(R13, 254);  // mid index = 256 + (total>>12) - 2
        a.leaSymbol(R14, "h_gc_free_lists");
        a.lea(R13, Mem::indexed(R14, R13, 8, 0));
        a.bind(popL);
        a.mov(RAX, Mem::at(R13, 0));
        a.test(RAX, RAX);
        a.jcc(E, bumpL);
        a.mov(RCX, Mem::at(RAX, 0));  // next
        a.mov(Mem::at(R13, 0), RCX);
        a.mov(R15, RAX);  // payload
        // Zero the payload (total read from the header at payload-8).
        a.mov(RSI, Mem::at(R15, -8));
        a.subImm(RSI, 16);
        a.shrImm(RSI, 3);
        a.mov(RDI, R15);
        a.movImm(RAX, 0);
        a.bind(zeroLoop);
        a.test(RSI, RSI);
        a.jcc(E, zeroDone);
        a.mov(Mem::at(RDI, 0), RAX);
        a.addImm(RDI, 8);
        a.dec(RSI);
        a.jmp(zeroLoop);
        a.bind(zeroDone);
        a.mov(RDI, R15);
        a.subImm(RDI, 16);
        a.call("h_gc_set_block_bit");
        a.mov(R14, R15);
        a.jmp(allocOk);

        // ---- > 16 MiB: first-fit, non-splitting large-block free list -----
        a.bind(largeL);
        a.leaSymbol(R13, "h_gc_free_large");  // pointer to the "next" slot
        a.mov(RAX, Mem::at(R13, 0));
        a.bind(largeLoop);
        a.test(RAX, RAX);
        a.jcc(E, bumpL);
        a.mov(R15, RAX);  // current payload
        a.mov(RCX, Mem::at(R15, -8));  // block total
        a.cmp(RCX, R12);
        a.jcc(B, largeNext);
        // First fit: unlink (prev slot R13, next in [R15]).
        a.mov(RDX, Mem::at(R15, 0));
        a.mov(Mem::at(R13, 0), RDX);
        a.mov(RSI, RCX);
        a.subImm(RSI, 16);
        a.shrImm(RSI, 3);
        a.mov(RDI, R15);
        a.movImm(RAX, 0);
        a.bind(largeZero);
        a.test(RSI, RSI);
        a.jcc(E, largeZeroDone);
        a.mov(Mem::at(RDI, 0), RAX);
        a.addImm(RDI, 8);
        a.dec(RSI);
        a.jmp(largeZero);
        a.bind(largeZeroDone);
        a.mov(RDI, R15);
        a.subImm(RDI, 16);
        a.call("h_gc_set_block_bit");
        a.mov(R14, R15);
        a.jmp(allocOk);
        a.bind(largeNext);
        a.mov(R13, R15);  // prev slot := address of current "next"
        a.mov(RAX, Mem::at(R15, 0));
        a.jmp(largeLoop);

        // ---- bump allocation from the current region ----------------------
        a.bind(bumpL);
        a.movSymbol(R9, "h_heap_ptr");
        a.movSymbol(R10, "h_heap_end");
        a.mov(RAX, R9);
        a.add(RAX, R12);
        a.jcc(B, newRegL);  // wrapped
        a.cmp(RAX, R10);
        a.jcc(A, newRegL);  // does not fit
        a.movSymbol(R13, "h_gc_cur");
        a.mov(RCX, Mem::at(R13, kGcRegBase));
        a.mov(RDX, R9);
        a.sub(RDX, RCX);
        a.shrImm(RDX, 3);  // bit index
        a.mov(RSI, RDX);
        a.shrImm(RSI, 6);
        a.mov(RCX, RDX);
        a.andImm(RCX, 63);
        a.movImm(RDX, 1);
        a.shlCl(RDX);
        a.mov(RCX, Mem::at(R13, kGcRegBlockBmp));
        a.mov(R8, Mem::indexed(RCX, RSI, 8, 0));
        a.or_(R8, RDX);
        a.mov(Mem::indexed(RCX, RSI, 8, 0), R8);
        a.mov(Mem::at(R9, 8), R12);  // block header: total at [chunk+8]
        a.movSymbolStore("h_heap_ptr", RAX);
        a.lea(R14, Mem::at(R9, 16));
        a.jmp(allocOk);

        // ---- create a new region (>= 16 MiB, or exactly total if larger) --
        a.bind(newRegL);
        a.movSymbol(R13, "h_gc_cur");
        a.test(R13, R13);
        a.jcc(E, noOld);
        a.movSymbol(R8, "h_heap_ptr");
        a.mov(Mem::at(R13, kGcRegTop), R8);  // finalize the old region's top
        a.bind(noOld);
        a.mov(R15, R12);
        a.movImm(RAX, static_cast<int32_t>(kGcRegionMin));
        a.cmp(R15, RAX);
        a.jcc(AE, regionSizeOk);
        a.mov(R15, RAX);
        a.bind(regionSizeOk);
        a.movSymbol(R13, "h_gc_region_count");
        a.movImm(RAX, static_cast<int32_t>(kGcRegionMax));
        a.cmp(R13, RAX);
        a.jcc(AE, oomLocked);
        emitGcOsMap(a, target, R15, oomLocked);  // RAX = region base
        a.mov(R14, RAX);
        // Both bitmaps come from one OS mapping: 2 * (region_size/64) bytes.
        a.mov(RBX, R15);
        a.shrImm(RBX, 6);
        a.shlImm(RBX, 1);
        emitGcOsMap(a, target, RBX, bmpFail);  // RAX = block bitmap base
        a.mov(RCX, RBX);
        a.shrImm(RCX, 1);
        a.add(RCX, RAX);
        a.mov(Mem::at(RBP, -8), RAX);   // block bitmap
        a.mov(Mem::at(RBP, -16), RCX);  // mark bitmap
        // Fill the region table entry.
        a.movSymbol(R13, "h_gc_region_count");
        a.mov(RBX, R13);
        a.imulImm(RBX, 48);
        a.leaSymbol(RAX, "h_gc_regions");
        a.add(RBX, RAX);  // entry
        a.mov(Mem::at(RBX, kGcRegBase), R14);
        a.mov(RAX, R14);
        a.add(RAX, R15);
        a.mov(Mem::at(RBX, kGcRegEnd), RAX);
        a.mov(RAX, R14);
        a.add(RAX, R12);
        a.mov(Mem::at(RBX, kGcRegTop), RAX);
        a.mov(RAX, Mem::at(RBP, -8));
        a.mov(Mem::at(RBX, kGcRegBlockBmp), RAX);
        a.mov(RAX, Mem::at(RBP, -16));
        a.mov(Mem::at(RBX, kGcRegMarkBmp), RAX);
        a.movImm(RAX, 0);
        a.mov(Mem::at(RBX, 40), RAX);
        a.inc(R13);
        a.movSymbolStore("h_gc_region_count", R13);
        a.movSymbolStore("h_gc_cur", RBX);
        a.mov(RAX, R14);
        a.add(RAX, R15);
        a.movSymbolStore("h_heap_end", RAX);
        a.mov(RAX, R14);
        a.add(RAX, R12);
        a.movSymbolStore("h_heap_ptr", RAX);
        // First block starts at the region base: set block-start bit 0.
        a.mov(RAX, Mem::at(RBP, -8));
        a.movImm(RDX, 1);
        a.mov(Mem::at(RAX, 0), RDX);
        a.mov(Mem::at(R14, 8), R12);  // block header: total at [chunk+8]
        a.lea(R14, Mem::at(R14, 16));
        a.jmp(allocOk);
        a.bind(bmpFail);
        emitGcOsUnmap(a, target, R14, R15);  // release the region mapping
        a.jmp(oomLocked);

        // ---- success: account, unlock, restore registers, return payload ---
        a.bind(allocOk);
        // Count the requested rounded total (shared rule: a first-fit reuse of
        // a larger block counts the request, not the block's actual size).
        a.movSymbol(RCX, "h_gc_alloc_bytes");
        a.add(RCX, R12);
        a.movSymbolStore("h_gc_alloc_bytes", RCX);
        a.leaSymbol(RDI, "h_rt__alloc_lock");
        a.call("h_rt_thread__unlock");
        a.mov(RAX, R14);
        a.jmp(retL);

        a.bind(oomPlain);
        a.bind(oomMsg);
        a.lea(RSP, Mem::at(RBP, 120));
        loadStrChars(a, RDI, data.msgOom);
        a.jmp("h_rt_panic");
        a.bind(oomLocked);
        a.leaSymbol(RDI, "h_rt__alloc_lock");
        a.call("h_rt_thread__unlock");
        a.jmp(oomPlain);

        a.bind(retL);
        // Put the result into the saved-RAX slot so the pop sequence returns
        // it in RAX while restoring every other register to its entry value.
        a.mov(Mem::at(RBP, 112), RAX);
        a.mov(RSP, RBP);
        a.pop(R15);
        a.pop(R14);
        a.pop(R13);
        a.pop(R12);
        a.pop(R11);
        a.pop(R10);
        a.pop(R9);
        a.pop(R8);
        a.pop(RDI);
        a.pop(RSI);
        a.pop(RBP);
        a.pop(RBX);
        a.pop(RDX);
        a.pop(RCX);
        a.pop(RAX);
        a.ret();
    }

    if (target == X64Target::Windows) return;

    // ---- Linux-only: h_rt_raw_alloc(size=RDI), h_rt_raw_free(ptr, size) ----
    // Direct mmap with a 16-byte hidden header; never touches the H heap or
    // the global allocator.  Calling raw_alloc disables GC permanently: raw
    // blocks live outside the region table and may contain arbitrary pointers.
    {
        auto emitRawAlloc = [&](const char* label, bool disableGc) {
            std::string fail = a.newLabel("raw_alloc_fail");
            std::string failPushed = a.newLabel("raw_alloc_failpushed");
            a.bind(label);
            if (disableGc) {
                a.movImm(RAX, 1);
                a.movSymbolStore("h_gc_disabled", RAX);
            }
            a.test(RDI, RDI);
            a.jcc(LE, fail);
            a.movImm(RAX, 1ULL << 40);
            a.cmp(RDI, RAX);
            a.jcc(A, fail);
            a.addImm(RDI, 16 + 4095);
            a.andImm(RDI, -4096);
            a.push(RBX);
            a.mov(RBX, RDI);
            a.movImm(RDI, 0);
            a.mov(RSI, RBX);
            a.movImm(RDX, 3);
            a.movImm(R10, 0x22);
            a.movImm(R8, 0xFFFFFFFFFFFFFFFFULL);
            a.movImm(R9, 0);
            a.movImm(RAX, kGcSysMmap);
            a.syscall();
            a.movImm(RCX, kGcMmapErrorLimit);
            a.cmp(RAX, RCX);
            a.jcc(AE, failPushed);
            a.mov(Mem::at(RAX, 8), RBX);
            a.addImm(RAX, 16);
            a.pop(RBX);
            a.ret();
            a.bind(failPushed);
            a.pop(RBX);
            a.bind(fail);
            a.movImm(RAX, 0);
            a.ret();
        };
        emitRawAlloc("h_rt_raw_alloc", true);
        emitRawAlloc("h_rt_raw_alloc_keepgc", false);
    }
    {
        std::string done = a.newLabel("raw_free_done");
        a.bind("h_rt_raw_free");
        a.test(RDI, RDI);
        a.jcc(E, done);
        a.mov(R8, Mem::at(RDI, -8));
        a.subImm(RDI, 16);
        a.mov(RSI, R8);
        a.movImm(RAX, kGcSysMunmap);
        a.syscall();
        a.bind(done);
        a.ret();
    }
}

}  // namespace
