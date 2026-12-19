#include "native_rt_str.hpp"

#include <initializer_list>
#include <string>

// Native AArch64 runtime helpers for strings, arrays and parsing.
//
// Everything is emitted as AArch64 machine code through a64::Asm.  Only the
// bump allocator and the core helpers from emitNativeRuntime() are used at
// run time (h_rt_alloc, h_rt_realloc, h_rt_arr_new, h_rt_arr_push,
// h_rt_panic, h_rt_str_eq, ...).  See native_rt_str.hpp for the public ABI
// and the label list.

namespace {

using namespace a64;

// ---------------------------------------------------------------------------
// Code emission helpers
// ---------------------------------------------------------------------------

void saveRegs(Asm& a, std::initializer_list<int> regs) {
    a.stpPre(X29, X30, SP, -16);
    size_t bytes = regs.size() * 8;
    bytes = (bytes + 15) / 16 * 16;
    if (bytes) a.subi(SP, SP, static_cast<uint32_t>(bytes));
    size_t i = 0;
    for (int r : regs) {
        a.str(r, SP, static_cast<uint32_t>(i * 8));
        ++i;
    }
}

void restoreRegs(Asm& a, std::initializer_list<int> regs) {
    size_t bytes = regs.size() * 8;
    bytes = (bytes + 15) / 16 * 16;
    size_t i = 0;
    for (int r : regs) {
        a.ldr(r, SP, static_cast<uint32_t>(i * 8));
        ++i;
    }
    if (bytes) a.addi(SP, SP, static_cast<uint32_t>(bytes));
    a.ldpPost(X29, X30, SP, 16);
}

// dst[0..len) = src[0..len), 8 bytes per load/store with a 32-byte unrolled
// main loop and byte tails for non-multiple-of-8 lengths.  Clobbers only x9,
// x10, x11, x15, x16 and x17; srcReg, dstReg and lenReg are preserved and
// must not be one of those scratch registers.  (x12-x14 are deliberately left
// untouched because callers pass arguments in them and may rely on them
// staying live across the copy.)  Zero length is a no-op and both buffers may
// have any alignment (AArch64 Linux permits unaligned LDR/STR).  The
// destination is always freshly allocated memory (array clone/slice, string
// replace/repeat, array join), so source and destination never overlap and
// this is a memcpy, not a memmove.
void emitMemcpy(Asm& a, int srcReg, int dstReg, int lenReg) {
    std::string loop32 = a.newLabel("mc32");
    std::string loop8 = a.newLabel("mc8");
    std::string tail = a.newLabel("mctail");
    std::string tloop = a.newLabel("mctloop");
    std::string done = a.newLabel("mcdone");
    a.mov(X9, srcReg);
    a.mov(X10, dstReg);
    a.mov(X11, lenReg);
    a.bind(loop32);
    a.cmpi(X11, 32);
    a.bcond(CC, loop8);
    a.ldr(X15, X9, 0);
    a.ldr(X16, X9, 8);
    a.str(X15, X10, 0);
    a.str(X16, X10, 8);
    a.ldr(X15, X9, 16);
    a.ldr(X16, X9, 24);
    a.str(X15, X10, 16);
    a.str(X16, X10, 24);
    a.addi(X9, X9, 32);
    a.addi(X10, X10, 32);
    a.subi(X11, X11, 32);
    a.b(loop32);
    a.bind(loop8);
    a.cmpi(X11, 8);
    a.bcond(CC, tail);
    a.ldr(X15, X9, 0);
    a.str(X15, X10, 0);
    a.addi(X9, X9, 8);
    a.addi(X10, X10, 8);
    a.subi(X11, X11, 8);
    a.b(loop8);
    a.bind(tail);
    a.cbz(X11, done);
    a.bind(tloop);
    a.ldrb(X15, X9, 0);
    a.strb(X15, X10, 0);
    a.addi(X9, X9, 1);
    a.addi(X10, X10, 1);
    a.subi(X11, X11, 1);
    a.cbnz(X11, tloop);
    a.bind(done);
}

// Converts an ASCII byte in `reg` to lower case (A-Z -> a-z), leaving all
// other bytes unchanged.  Uses only `reg` and the flags.
void emitLowerAscii(Asm& a, int reg) {
    std::string skip = a.newLabel("low_skip");
    a.cmpi(reg, 65);
    a.bcond(LT, skip);
    a.cmpi(reg, 90);
    a.bcond(GT, skip);
    a.addi(reg, reg, 32);
    a.bind(skip);
}

// Static data labels owned by this module.
struct StrData {
    std::string emptyStr;   // ""
    std::string msgRepeat;  // "repeat count must be non-negative"
    std::string msgOob;     // "array index out of bounds"
    std::string ciInf;      // "inf"
    std::string ciInfinity; // "infinity"
    std::string ciNan;      // "nan"
};

StrData emitData(Asm& a) {
    StrData d;
    d.emptyStr = a.addString("");
    d.msgRepeat = a.addString("repeat count must be non-negative");
    d.msgOob = a.addString("array index out of bounds");
    d.ciInf = a.addString("inf");
    d.ciInfinity = a.addString("infinity");
    d.ciNan = a.addString("nan");
    return d;
}

// ---------------------------------------------------------------------------
// Shared helper functions
// ---------------------------------------------------------------------------

// h_rt_str_from_buf(x0=src bytes, x1=len) -> x0=new String
void emitStrFromBuf(Asm& a) {
    a.bind("h_rt_str_from_buf");
    saveRegs(a, {X19, X20, X21});
    a.mov(X19, X0);  // src
    a.mov(X20, X1);  // len
    a.addi(X0, X20, 8);
    a.bl("h_rt_alloc");
    a.mov(X21, X0);  // base (length header at [base])
    a.str(X20, X21, 0);
    a.addi(X12, X21, 8);  // dst bytes
    a.movz(X9, 0);
    std::string loop = a.newLabel("sfb_loop");
    std::string done = a.newLabel("sfb_done");
    a.bind(loop);
    a.cmp(X9, X20);
    a.bcond(GE, done);
    a.add(X10, X19, X9);
    a.ldrb(X11, X10, 0);
    a.add(X10, X12, X9);
    a.strb(X11, X10, 0);
    a.addi(X9, X9, 1);
    a.b(loop);
    a.bind(done);
    a.addi(X0, X21, 8);
    restoreRegs(a, {X19, X20, X21});
    a.ret();
}

// h_rt_str_make_some(x0=payload) -> x0=Option ptr
// h_rt_str_make_none() -> x0=Option ptr
void emitOptionMakers(Asm& a) {
    a.bind("h_rt_str_make_some");
    saveRegs(a, {X19});
    a.mov(X19, X0);
    a.movz(X0, 16);
    a.bl("h_rt_alloc");
    a.movz(X9, 0);
    a.str(X9, X0, 0);
    a.str(X19, X0, 8);
    restoreRegs(a, {X19});
    a.ret();

    a.bind("h_rt_str_make_none");
    saveRegs(a, {X19});
    a.movz(X0, 16);
    a.bl("h_rt_alloc");
    a.movz(X9, 1);
    a.str(X9, X0, 0);
    a.movz(X9, 0);
    a.str(X9, X0, 8);
    restoreRegs(a, {X19});
    a.ret();
}

// ---------------------------------------------------------------------------
// Array helpers
// ---------------------------------------------------------------------------

void emitArrCloneShallow(Asm& a) {
    a.bind("h_rt_arr_clone_shallow");
    saveRegs(a, {X19, X20, X21});
    a.mov(X19, X0);
    a.ldr(X20, X19, 0);  // len
    a.mov(X0, X20);
    a.bl("h_rt_arr_new");
    a.mov(X21, X0);
    a.str(X20, X21, 0);
    // Slots are 8 bytes each: copy len * 8 bytes in bulk.  emitMemcpy leaves
    // x12-x14 untouched, so caller-saved x12-x14 carry the arguments without
    // touching the callee-saved x22-x28.
    a.addi(X12, X19, 16);
    a.addi(X13, X21, 16);
    a.movz(X14, 8);
    a.mul(X14, X20, X14);
    emitMemcpy(a, X12, X13, X14);
    a.mov(X0, X21);
    restoreRegs(a, {X19, X20, X21});
    a.ret();
}

void emitArrSlice(Asm& a) {
    a.bind("h_rt_arr_slice");
    saveRegs(a, {X19, X20, X21, X22, X23});
    a.mov(X19, X0);       // arr
    a.mov(X20, X1);       // start
    a.mov(X21, X2);       // end
    a.ldr(X22, X19, 0);   // len
    std::string l1 = a.newLabel("asl1");
    std::string l2 = a.newLabel("asl2");
    std::string l3 = a.newLabel("asl3");
    std::string l4 = a.newLabel("asl4");
    a.cmpi(X20, 0);
    a.bcond(GE, l1);
    a.movz(X20, 0);
    a.bind(l1);
    a.cmpi(X21, 0);
    a.bcond(GE, l2);
    a.movz(X21, 0);
    a.bind(l2);
    a.cmp(X21, X22);
    a.bcond(LE, l3);
    a.mov(X21, X22);
    a.bind(l3);
    a.cmp(X20, X21);
    a.bcond(LE, l4);
    a.mov(X20, X21);
    a.bind(l4);
    a.sub(X23, X21, X20);  // new len
    a.mov(X0, X23);
    a.bl("h_rt_arr_new");
    a.mov(X22, X0);  // new arr
    a.str(X23, X22, 0);
    // Copy (end - start) 8-byte slots in bulk.  emitMemcpy leaves x12-x14
    // untouched, so x12-x14 carry the arguments without needing x24.
    a.movz(X14, 8);
    a.mul(X14, X20, X14);
    a.addi(X12, X19, 16);
    a.add(X12, X12, X14);  // src = arr + 16 + start * 8
    a.addi(X13, X22, 16);
    a.movz(X14, 8);
    a.mul(X14, X23, X14);
    emitMemcpy(a, X12, X13, X14);
    a.mov(X0, X22);
    restoreRegs(a, {X19, X20, X21, X22, X23});
    a.ret();
}

void emitArrContains(Asm& a) {
    a.bind("h_rt_arr_contains");
    saveRegs(a, {X19, X20, X21, X22, X23, X24});
    a.mov(X19, X0);       // arr
    a.mov(X20, X1);       // val
    a.mov(X21, X2);       // eq_fn
    a.ldr(X22, X19, 0);   // len
    a.addi(X24, X19, 16); // data base
    a.movz(X23, 0);       // i
    std::string loop = a.newLabel("ac_loop");
    std::string found = a.newLabel("ac_found");
    std::string done = a.newLabel("ac_done");
    std::string ret = a.newLabel("ac_ret");
    a.bind(loop);
    a.cmp(X23, X22);
    a.bcond(GE, done);
    a.ldrReg(X0, X24, X23);
    a.mov(X1, X20);
    a.blr(X21);
    a.cbnz(X0, found);
    a.addi(X23, X23, 1);
    a.b(loop);
    a.bind(found);
    a.movz(X0, 1);
    a.b(ret);
    a.bind(done);
    a.movz(X0, 0);
    a.bind(ret);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24});
    a.ret();
}

void emitArrSort(Asm& a) {
    a.bind("h_rt_arr_sort");
    saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.mov(X19, X0);        // arr
    a.mov(X20, X1);        // cmp_fn
    a.ldr(X21, X19, 0);    // len
    a.addi(X22, X19, 16);  // data
    std::string done = a.newLabel("sort_done");
    a.cmpi(X21, 2);
    a.bcond(LT, done);

    // Sift-down from root X25 with exclusive end X24 (max-heap according to
    // cmp_fn: cmp_fn(a, b) < 0 means a < b).  Clobbers X0, X1, X9, X10, X26,
    // X27; state lives in X20, X22, X24, X25.
    auto emitSift = [&]() {
        std::string loop = a.newLabel("sift_loop");
        std::string noright = a.newLabel("sift_noright");
        std::string sdone = a.newLabel("sift_done");
        a.bind(loop);
        a.add(X26, X25, X25);
        a.addi(X26, X26, 1);  // child = 2*root + 1
        a.cmp(X26, X24);
        a.bcond(GE, sdone);
        a.addi(X27, X26, 1);  // right = child + 1
        a.cmp(X27, X24);
        a.bcond(GE, noright);
        a.ldrReg(X0, X22, X26);
        a.ldrReg(X1, X22, X27);
        a.blr(X20);
        a.cmpi(X0, 0);
        a.bcond(GE, noright);
        a.mov(X26, X27);  // child = right
        a.bind(noright);
        a.ldrReg(X0, X22, X25);
        a.ldrReg(X1, X22, X26);
        a.blr(X20);
        a.cmpi(X0, 0);
        a.bcond(GE, sdone);
        a.ldrReg(X9, X22, X25);
        a.ldrReg(X10, X22, X26);
        a.strReg(X10, X22, X25);
        a.strReg(X9, X22, X26);
        a.mov(X25, X26);
        a.b(loop);
        a.bind(sdone);
    };

    // Build phase: for start = len/2 - 1 down to 0: sift(start, len).
    a.movz(X9, 1);
    a.lsrv(X23, X21, X9);
    a.subi(X23, X23, 1);
    std::string build = a.newLabel("sort_build");
    std::string buildDone = a.newLabel("sort_builddone");
    a.bind(build);
    a.cmpi(X23, 0);
    a.bcond(LT, buildDone);
    a.mov(X24, X21);
    a.mov(X25, X23);
    emitSift();
    a.subi(X23, X23, 1);
    a.b(build);
    a.bind(buildDone);

    // Extract phase: for end = len - 1 down to 1: swap data[0], data[end];
    // sift(0, end).
    a.subi(X23, X21, 1);
    std::string ext = a.newLabel("sort_ext");
    std::string extDone = a.newLabel("sort_extdone");
    a.bind(ext);
    a.cmpi(X23, 0);
    a.bcond(LE, extDone);
    a.ldr(X9, X22, 0);
    a.ldrReg(X10, X22, X23);
    a.str(X10, X22, 0);
    a.strReg(X9, X22, X23);
    a.mov(X24, X23);
    a.movz(X25, 0);
    emitSift();
    a.subi(X23, X23, 1);
    a.b(ext);
    a.bind(extDone);

    a.bind(done);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.ret();
}

void emitArrReverseClear(Asm& a) {
    a.bind("h_rt_arr_reverse");
    a.ldr(X1, X0, 0);
    std::string done = a.newLabel("rev_done");
    std::string loop = a.newLabel("rev_loop");
    a.cmpi(X1, 2);
    a.bcond(LT, done);
    a.addi(X2, X0, 16);
    a.movz(X3, 0);
    a.subi(X4, X1, 1);
    a.bind(loop);
    a.cmp(X3, X4);
    a.bcond(GE, done);
    a.ldrReg(X5, X2, X3);
    a.ldrReg(X6, X2, X4);
    a.strReg(X6, X2, X3);
    a.strReg(X5, X2, X4);
    a.addi(X3, X3, 1);
    a.subi(X4, X4, 1);
    a.b(loop);
    a.bind(done);
    a.ret();

    a.bind("h_rt_arr_clear");
    a.movz(X1, 0);
    a.str(X1, X0, 0);
    a.ret();
}

void emitArrJoin(Asm& a) {
    a.bind("h_rt_arr_join");
    saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.mov(X19, X0);  // arr
    a.mov(X20, X1);  // sep
    a.ldr(X21, X19, 0);     // n
    a.ldur(X22, X20, -8);   // sepLen
    // Pass 1: total length.
    a.movz(X23, 0);  // total
    a.movz(X25, 0);  // i
    a.addi(X10, X19, 16);
    std::string p1 = a.newLabel("ajoin_p1");
    std::string p1d = a.newLabel("ajoin_p1done");
    a.bind(p1);
    a.cmp(X25, X21);
    a.bcond(GE, p1d);
    a.ldrReg(X28, X10, X25);
    a.ldur(X27, X28, -8);
    a.add(X23, X23, X27);
    a.addi(X25, X25, 1);
    a.b(p1);
    a.bind(p1d);
    std::string noSepCount = a.newLabel("ajoin_nosepcount");
    a.cmpi(X21, 0);
    a.bcond(LE, noSepCount);
    a.subi(X9, X21, 1);
    a.mul(X9, X9, X22);
    a.add(X23, X23, X9);
    a.bind(noSepCount);
    // Allocate.
    a.addi(X0, X23, 8);
    a.bl("h_rt_alloc");
    a.mov(X24, X0);
    a.str(X23, X24, 0);
    a.addi(X26, X24, 8);  // dst cursor
    a.movz(X25, 0);       // i
    // Pass 2: copy elements with separators in between.
    std::string p2 = a.newLabel("ajoin_p2");
    std::string p2d = a.newLabel("ajoin_p2done");
    std::string noSep = a.newLabel("ajoin_nosep");
    a.bind(p2);
    a.cmp(X25, X21);
    a.bcond(GE, p2d);
    a.cbz(X25, noSep);
    emitMemcpy(a, X20, X26, X22);
    a.add(X26, X26, X22);
    a.bind(noSep);
    a.addi(X10, X19, 16);
    a.ldrReg(X28, X10, X25);
    a.ldur(X27, X28, -8);
    emitMemcpy(a, X28, X26, X27);
    a.add(X26, X26, X27);
    a.addi(X25, X25, 1);
    a.b(p2);
    a.bind(p2d);
    a.addi(X0, X24, 8);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.ret();
}

void emitArrPop(Asm& a) {
    a.bind("h_rt_arr_pop");
    a.ldr(X1, X0, 0);
    std::string empty = a.newLabel("pop_empty");
    a.cbz(X1, empty);
    a.subi(X1, X1, 1);
    a.str(X1, X0, 0);
    a.addi(X2, X0, 16);
    a.ldrReg(X0, X2, X1);
    a.movz(X1, 1);
    a.ret();
    a.bind(empty);
    a.movz(X0, 0);
    a.movz(X1, 0);
    a.ret();
}

void emitArrInsertRemove(Asm& a, const StrData& d) {
    // h_rt_arr_insert(x0=arr, x1=idx, x2=val)
    a.bind("h_rt_arr_insert");
    saveRegs(a, {X19, X20, X21, X22, X23});
    a.mov(X19, X0);  // arr
    a.mov(X20, X1);  // idx
    a.mov(X21, X2);  // val
    std::string panic = a.newLabel("ins_panic");
    a.cmpi(X20, 0);
    a.bcond(LT, panic);
    a.ldr(X22, X19, 0);  // len
    a.cmp(X20, X22);
    a.bcond(GT, panic);
    a.ldr(X23, X19, 8);  // cap
    std::string haveCap = a.newLabel("ins_havecap");
    std::string capZero = a.newLabel("ins_capzero");
    std::string capSet = a.newLabel("ins_capset");
    a.cmp(X22, X23);
    a.bcond(NE, haveCap);
    a.cbz(X23, capZero);
    a.add(X23, X23, X23);
    a.b(capSet);
    a.bind(capZero);
    a.movz(X23, 4);
    a.bind(capSet);
    a.movz(X9, 8);
    a.mul(X1, X23, X9);
    a.addi(X1, X1, 16);
    a.mov(X0, X19);
    a.bl("h_rt_realloc");
    a.mov(X19, X0);
    a.str(X23, X19, 8);
    a.bind(haveCap);
    // Shift slots [idx, len) one position up.
    a.addi(X10, X19, 16);
    a.mov(X11, X22);
    std::string shift = a.newLabel("ins_shift");
    std::string shiftDone = a.newLabel("ins_shiftdone");
    a.bind(shift);
    a.cmp(X11, X20);
    a.bcond(LE, shiftDone);
    a.subi(X12, X11, 1);
    a.ldrReg(X13, X10, X12);
    a.strReg(X13, X10, X11);
    a.mov(X11, X12);
    a.b(shift);
    a.bind(shiftDone);
    a.strReg(X21, X10, X20);
    a.addi(X9, X22, 1);
    a.str(X9, X19, 0);
    // The array may have been moved by h_rt_realloc; return the (possibly
    // new) array pointer in x0 so callers can update their reference.
    a.mov(X0, X19);
    restoreRegs(a, {X19, X20, X21, X22, X23});
    a.ret();
    a.bind(panic);
    a.movAbs(X0, d.msgOob);
    a.addi(X0, X0, 8);
    a.b("h_rt_panic");

    // h_rt_arr_remove(x0=arr, x1=idx) -> x0=val
    a.bind("h_rt_arr_remove");
    saveRegs(a, {X19, X20, X21, X22, X23});
    a.mov(X19, X0);
    a.mov(X20, X1);
    std::string panic2 = a.newLabel("rem_panic");
    a.cmpi(X20, 0);
    a.bcond(LT, panic2);
    a.ldr(X21, X19, 0);  // len
    a.cmp(X20, X21);
    a.bcond(GE, panic2);
    a.addi(X22, X19, 16);
    a.ldrReg(X23, X22, X20);
    a.mov(X9, X20);
    std::string shift2 = a.newLabel("rem_shift");
    std::string shift2Done = a.newLabel("rem_shiftdone");
    a.bind(shift2);
    a.addi(X10, X9, 1);
    a.cmp(X10, X21);
    a.bcond(GE, shift2Done);
    a.ldrReg(X11, X22, X10);
    a.strReg(X11, X22, X9);
    a.mov(X9, X10);
    a.b(shift2);
    a.bind(shift2Done);
    a.subi(X10, X21, 1);
    a.str(X10, X19, 0);
    a.mov(X0, X23);
    restoreRegs(a, {X19, X20, X21, X22, X23});
    a.ret();
    a.bind(panic2);
    a.movAbs(X0, d.msgOob);
    a.addi(X0, X0, 8);
    a.b("h_rt_panic");
}

// ---------------------------------------------------------------------------
// String helpers
// ---------------------------------------------------------------------------

void emitStrSlice(Asm& a) {
    a.bind("h_rt_str_slice");
    saveRegs(a, {X19, X20, X21, X22});
    a.mov(X19, X0);             // s
    a.mov(X20, X1);             // start
    a.mov(X21, X2);             // end
    a.ldur(X22, X19, -8);       // len
    std::string l1 = a.newLabel("ssl1");
    std::string l2 = a.newLabel("ssl2");
    std::string l3 = a.newLabel("ssl3");
    std::string l4 = a.newLabel("ssl4");
    a.cmpi(X20, 0);
    a.bcond(GE, l1);
    a.movz(X20, 0);
    a.bind(l1);
    a.cmpi(X21, 0);
    a.bcond(GE, l2);
    a.movz(X21, 0);
    a.bind(l2);
    a.cmp(X21, X22);
    a.bcond(LE, l3);
    a.mov(X21, X22);
    a.bind(l3);
    a.cmp(X20, X21);
    a.bcond(LE, l4);
    a.mov(X20, X21);
    a.bind(l4);
    a.sub(X21, X21, X20);  // new length
    a.add(X0, X19, X20);   // src = s + start
    a.mov(X1, X21);
    a.bl("h_rt_str_from_buf");
    restoreRegs(a, {X19, X20, X21, X22});
    a.ret();
}

void emitStrTrim(Asm& a) {
    a.bind("h_rt_str_trim");
    saveRegs(a, {X19, X20, X21, X22, X23});
    a.mov(X19, X0);         // s
    a.ldur(X22, X19, -8);   // len
    a.mov(X21, X22);        // b = len
    a.movz(X20, 0);         // a = 0
    std::string l1 = a.newLabel("trim_l1");
    std::string a1 = a.newLabel("trim_a1");
    std::string d1 = a.newLabel("trim_d1");
    a.bind(l1);
    a.cmp(X20, X22);
    a.bcond(GE, d1);
    a.add(X9, X19, X20);
    a.ldrb(X23, X9, 0);
    a.cmpi(X23, 32);
    a.bcond(EQ, a1);
    a.cmpi(X23, 9);
    a.bcond(LT, d1);
    a.cmpi(X23, 13);
    a.bcond(GT, d1);
    a.bind(a1);
    a.addi(X20, X20, 1);
    a.b(l1);
    a.bind(d1);
    std::string l2 = a.newLabel("trim_l2");
    std::string dec2 = a.newLabel("trim_dec2");
    std::string d2 = a.newLabel("trim_d2");
    a.bind(l2);
    a.cmp(X21, X20);
    a.bcond(LE, d2);
    a.subi(X9, X21, 1);
    a.add(X10, X19, X9);
    a.ldrb(X23, X10, 0);
    a.cmpi(X23, 32);
    a.bcond(EQ, dec2);
    a.cmpi(X23, 9);
    a.bcond(LT, d2);
    a.cmpi(X23, 13);
    a.bcond(GT, d2);
    a.bind(dec2);
    a.subi(X21, X21, 1);
    a.b(l2);
    a.bind(d2);
    a.sub(X21, X21, X20);  // new length = b - a
    a.add(X0, X19, X20);
    a.mov(X1, X21);
    a.bl("h_rt_str_from_buf");
    restoreRegs(a, {X19, X20, X21, X22, X23});
    a.ret();
}

void emitStrContains(Asm& a) {
    // h_rt_str_contains(x0=s, x1=sub) -> 0/1   (leaf)
    a.bind("h_rt_str_contains");
    a.ldur(X2, X0, -8);  // slen
    a.ldur(X3, X1, -8);  // sublen
    std::string found = a.newLabel("sc_found");
    std::string notFound = a.newLabel("sc_notfound");
    std::string outer = a.newLabel("sc_outer");
    std::string inner = a.newLabel("sc_inner");
    std::string nextI = a.newLabel("sc_nexti");
    a.cbz(X3, found);            // empty sub -> true
    a.cmp(X3, X2);
    a.bcond(GT, notFound);       // sub longer than s -> false
    a.sub(X8, X2, X3);           // limit = slen - sublen
    a.movz(X4, 0);               // i
    a.bind(outer);
    a.cmp(X4, X8);
    a.bcond(GT, notFound);
    a.movz(X5, 0);               // j
    a.bind(inner);
    a.cmp(X5, X3);
    a.bcond(GE, found);
    a.add(X6, X4, X5);
    a.add(X6, X0, X6);
    a.ldrb(X9, X6, 0);
    a.add(X7, X1, X5);
    a.ldrb(X10, X7, 0);
    a.cmp(X9, X10);
    a.bcond(NE, nextI);
    a.addi(X5, X5, 1);
    a.b(inner);
    a.bind(nextI);
    a.addi(X4, X4, 1);
    a.b(outer);
    a.bind(found);
    a.movz(X0, 1);
    a.ret();
    a.bind(notFound);
    a.movz(X0, 0);
    a.ret();
}

void emitStrStartsEnds(Asm& a) {
    // h_rt_str_starts_with(x0=s, x1=prefix) -> 0/1
    a.bind("h_rt_str_starts_with");
    a.ldur(X2, X0, -8);  // slen
    a.ldur(X3, X1, -8);  // plen
    std::string t1 = a.newLabel("sw_true");
    std::string f1 = a.newLabel("sw_false");
    std::string l1 = a.newLabel("sw_loop");
    a.cmp(X3, X2);
    a.bcond(GT, f1);
    a.movz(X4, 0);
    a.bind(l1);
    a.cmp(X4, X3);
    a.bcond(GE, t1);
    a.add(X5, X0, X4);
    a.ldrb(X6, X5, 0);
    a.add(X5, X1, X4);
    a.ldrb(X7, X5, 0);
    a.cmp(X6, X7);
    a.bcond(NE, f1);
    a.addi(X4, X4, 1);
    a.b(l1);
    a.bind(t1);
    a.movz(X0, 1);
    a.ret();
    a.bind(f1);
    a.movz(X0, 0);
    a.ret();

    // h_rt_str_ends_with(x0=s, x1=suffix) -> 0/1
    a.bind("h_rt_str_ends_with");
    a.ldur(X2, X0, -8);  // slen
    a.ldur(X3, X1, -8);  // suflen
    std::string t2 = a.newLabel("ew_true");
    std::string f2 = a.newLabel("ew_false");
    std::string l2 = a.newLabel("ew_loop");
    a.cmp(X2, X3);
    a.bcond(LT, f2);
    a.sub(X8, X2, X3);   // offset = slen - suflen
    a.movz(X4, 0);
    a.bind(l2);
    a.cmp(X4, X3);
    a.bcond(GE, t2);
    a.add(X5, X8, X4);
    a.add(X5, X0, X5);
    a.ldrb(X6, X5, 0);
    a.add(X5, X1, X4);
    a.ldrb(X7, X5, 0);
    a.cmp(X6, X7);
    a.bcond(NE, f2);
    a.addi(X4, X4, 1);
    a.b(l2);
    a.bind(t2);
    a.movz(X0, 1);
    a.ret();
    a.bind(f2);
    a.movz(X0, 0);
    a.ret();
}

void emitStrReplace(Asm& a) {
    a.bind("h_rt_str_replace");
    saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.mov(X19, X0);  // s
    a.mov(X20, X1);  // from
    a.mov(X21, X2);  // to
    a.ldur(X22, X19, -8);  // slen
    a.ldur(X23, X20, -8);  // flen
    a.ldur(X24, X21, -8);  // tlen
    std::string retOrig = a.newLabel("rpl_orig");
    a.cbz(X23, retOrig);
    // Pass 1: count non-overlapping occurrences.
    a.movz(X25, 0);  // i
    a.movz(X26, 0);  // count
    std::string p1 = a.newLabel("rpl_p1");
    std::string p1done = a.newLabel("rpl_p1done");
    std::string p1m = a.newLabel("rpl_p1match");
    std::string p1found = a.newLabel("rpl_p1found");
    std::string p1next = a.newLabel("rpl_p1next");
    a.bind(p1);
    a.sub(X16, X22, X23);
    a.cmp(X25, X16);
    a.bcond(GT, p1done);
    a.movz(X12, 0);
    a.bind(p1m);
    a.cmp(X12, X23);
    a.bcond(GE, p1found);
    a.add(X13, X25, X12);
    a.add(X14, X19, X13);
    a.ldrb(X15, X14, 0);
    a.add(X14, X20, X12);
    a.ldrb(X17, X14, 0);
    a.cmp(X15, X17);
    a.bcond(NE, p1next);
    a.addi(X12, X12, 1);
    a.b(p1m);
    a.bind(p1next);
    a.addi(X25, X25, 1);
    a.b(p1);
    a.bind(p1found);
    a.addi(X26, X26, 1);
    a.add(X25, X25, X23);
    a.b(p1);
    a.bind(p1done);
    // outlen = slen + count * (tlen - flen)
    a.sub(X9, X24, X23);
    a.mul(X9, X26, X9);
    a.add(X27, X22, X9);
    a.addi(X0, X27, 8);
    a.bl("h_rt_alloc");
    a.mov(X28, X0);
    a.str(X27, X28, 0);
    // Pass 2: emit pieces.
    a.addi(X27, X28, 8);  // dst cursor
    a.movz(X25, 0);       // i
    a.movz(X26, 0);       // copied
    std::string p2 = a.newLabel("rpl_p2");
    std::string p2tail = a.newLabel("rpl_p2tail");
    std::string p2m = a.newLabel("rpl_p2match");
    std::string p2found = a.newLabel("rpl_p2found");
    std::string p2next = a.newLabel("rpl_p2next");
    a.bind(p2);
    a.sub(X16, X22, X23);
    a.cmp(X25, X16);
    a.bcond(GT, p2tail);
    a.movz(X12, 0);
    a.bind(p2m);
    a.cmp(X12, X23);
    a.bcond(GE, p2found);
    a.add(X13, X25, X12);
    a.add(X14, X19, X13);
    a.ldrb(X15, X14, 0);
    a.add(X14, X20, X12);
    a.ldrb(X17, X14, 0);
    a.cmp(X15, X17);
    a.bcond(NE, p2next);
    a.addi(X12, X12, 1);
    a.b(p2m);
    a.bind(p2next);
    a.addi(X25, X25, 1);
    a.b(p2);
    a.bind(p2found);
    // copy s[copied, i)
    a.sub(X12, X25, X26);
    a.add(X13, X19, X26);
    a.mov(X14, X27);
    emitMemcpy(a, X13, X14, X12);
    a.add(X27, X27, X12);
    // copy to
    emitMemcpy(a, X21, X27, X24);
    a.add(X27, X27, X24);
    a.add(X25, X25, X23);
    a.mov(X26, X25);
    a.b(p2);
    a.bind(p2tail);
    a.sub(X12, X22, X26);
    a.add(X13, X19, X26);
    emitMemcpy(a, X13, X27, X12);
    a.addi(X0, X28, 8);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.ret();
    a.bind(retOrig);
    a.mov(X0, X19);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.ret();
}

void emitStrCase(Asm& a, bool upper) {
    a.bind(upper ? "h_rt_str_to_upper" : "h_rt_str_to_lower");
    saveRegs(a, {X19, X20, X21});
    a.mov(X19, X0);
    a.ldur(X20, X19, -8);
    a.mov(X0, X19);
    a.mov(X1, X20);
    a.bl("h_rt_str_from_buf");
    a.mov(X21, X0);
    a.movz(X9, 0);
    std::string loop = a.newLabel(upper ? "up_loop" : "lo_loop");
    std::string skip = a.newLabel(upper ? "up_skip" : "lo_skip");
    std::string done = a.newLabel(upper ? "up_done" : "lo_done");
    a.bind(loop);
    a.cmp(X9, X20);
    a.bcond(GE, done);
    a.add(X10, X21, X9);
    a.ldrb(X11, X10, 0);
    if (upper) {
        a.cmpi(X11, 97);
        a.bcond(LT, skip);
        a.cmpi(X11, 122);
        a.bcond(GT, skip);
        a.subi(X11, X11, 32);
    } else {
        a.cmpi(X11, 65);
        a.bcond(LT, skip);
        a.cmpi(X11, 90);
        a.bcond(GT, skip);
        a.addi(X11, X11, 32);
    }
    a.bind(skip);
    a.strb(X11, X10, 0);
    a.addi(X9, X9, 1);
    a.b(loop);
    a.bind(done);
    a.mov(X0, X21);
    restoreRegs(a, {X19, X20, X21});
    a.ret();
}

void emitStrRepeat(Asm& a, const StrData& d) {
    a.bind("h_rt_str_repeat");
    saveRegs(a, {X19, X20, X21, X22, X23, X24, X25});
    a.mov(X19, X0);  // s
    a.mov(X20, X1);  // n
    std::string ok = a.newLabel("rep_ok");
    a.cmpi(X20, 0);
    a.bcond(GE, ok);
    a.movAbs(X0, d.msgRepeat);
    a.addi(X0, X0, 8);
    a.b("h_rt_panic");
    a.bind(ok);
    a.ldur(X21, X19, -8);      // slen
    a.mul(X22, X21, X20);      // total = slen * n
    a.addi(X0, X22, 8);
    a.bl("h_rt_alloc");
    a.mov(X23, X0);
    a.str(X22, X23, 0);
    a.addi(X24, X23, 8);       // dst cursor
    a.movz(X25, 0);            // i
    std::string loop = a.newLabel("rep_loop");
    std::string done = a.newLabel("rep_done");
    a.cbz(X21, done);
    a.bind(loop);
    a.cmp(X25, X20);
    a.bcond(GE, done);
    emitMemcpy(a, X19, X24, X21);
    a.add(X24, X24, X21);
    a.addi(X25, X25, 1);
    a.b(loop);
    a.bind(done);
    a.addi(X0, X23, 8);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25});
    a.ret();
}

void emitStrSplit(Asm& a) {
    a.bind("h_rt_str_split");
    saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26});
    a.mov(X19, X0);          // s
    a.mov(X20, X1);          // sep
    a.ldur(X21, X19, -8);    // slen
    a.ldur(X22, X20, -8);    // seplen
    std::string emptySep = a.newLabel("spl_emptiesep");
    a.cbz(X22, emptySep);
    // Non-empty separator.
    a.sub(X26, X21, X22);    // slen - seplen
    a.movz(X0, 4);
    a.bl("h_rt_arr_new");
    a.mov(X23, X0);          // out array
    a.movz(X24, 0);          // start
    std::string loop = a.newLabel("spl_loop");
    std::string search = a.newLabel("spl_search");
    std::string cmpLoop = a.newLabel("spl_cmploop");
    std::string found = a.newLabel("spl_found");
    std::string nextPos = a.newLabel("spl_nextpos");
    std::string notFound = a.newLabel("spl_notfound");
    std::string pushTail = a.newLabel("spl_pushtail");
    std::string done = a.newLabel("spl_done");
    a.bind(loop);
    a.mov(X25, X24);  // pos = start
    a.bind(search);
    a.cmp(X25, X26);
    a.bcond(GT, notFound);
    a.movz(X10, 0);
    a.bind(cmpLoop);
    a.cmp(X10, X22);
    a.bcond(GE, found);
    a.add(X11, X25, X10);
    a.add(X12, X19, X11);
    a.ldrb(X13, X12, 0);
    a.add(X12, X20, X10);
    a.ldrb(X14, X12, 0);
    a.cmp(X13, X14);
    a.bcond(NE, nextPos);
    a.addi(X10, X10, 1);
    a.b(cmpLoop);
    a.bind(nextPos);
    a.addi(X25, X25, 1);
    a.b(search);
    a.bind(found);
    a.add(X0, X19, X24);     // s + start
    a.sub(X1, X25, X24);     // pos - start
    a.bl("h_rt_str_from_buf");
    a.mov(X1, X0);
    a.mov(X0, X23);
    a.bl("h_rt_arr_push");
    a.mov(X23, X0);
    a.add(X24, X25, X22);    // start = pos + seplen
    a.b(loop);
    a.bind(notFound);
    a.add(X0, X19, X24);
    a.sub(X1, X21, X24);
    a.bl("h_rt_str_from_buf");
    a.mov(X1, X0);
    a.mov(X0, X23);
    a.bl("h_rt_arr_push");
    a.mov(X23, X0);
    a.b(done);
    // Empty separator: one single-byte string per byte.
    a.bind(emptySep);
    a.movz(X0, 4);
    a.bl("h_rt_arr_new");
    a.mov(X23, X0);
    a.movz(X24, 0);
    std::string esLoop = a.newLabel("spl_esloop");
    std::string esDone = a.newLabel("spl_esdone");
    a.bind(esLoop);
    a.cmp(X24, X21);
    a.bcond(GE, esDone);
    a.add(X0, X19, X24);
    a.movz(X1, 1);
    a.bl("h_rt_str_from_buf");
    a.mov(X1, X0);
    a.mov(X0, X23);
    a.bl("h_rt_arr_push");
    a.mov(X23, X0);
    a.addi(X24, X24, 1);
    a.b(esLoop);
    a.bind(esDone);
    a.bind(done);
    a.mov(X0, X23);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26});
    a.ret();
}

void emitStrChars(Asm& a, const StrData& d) {
    a.bind("h_rt_str_chars");
    a.movAbs(X1, d.emptyStr);
    a.addi(X1, X1, 8);
    a.b("h_rt_str_split");
}

void emitStrHash(Asm& a) {
    a.bind("h_rt_str_hash");
    a.ldur(X2, X0, -8);  // len
    a.movImm(X3, 0xcbf29ce484222325ULL);
    a.movImm(X4, 0x00000100000001b3ULL);
    a.movz(X5, 0);
    std::string loop = a.newLabel("hash_loop");
    std::string done = a.newLabel("hash_done");
    a.bind(loop);
    a.cmp(X5, X2);
    a.bcond(GE, done);
    a.add(X6, X0, X5);
    a.ldrb(X7, X6, 0);
    a.eor(X3, X3, X7);
    a.mul(X3, X3, X4);
    a.addi(X5, X5, 1);
    a.b(loop);
    a.bind(done);
    a.mov(X0, X3);
    a.ret();
}

// ---------------------------------------------------------------------------
// Big-integer helpers used by h_rt_str_parse_float
//
// Buffers are arrays of 64-bit slots; each slot holds one 32-bit little-endian
// limb (bits 32..63 are always zero).  Buffers are pre-zeroed by the caller,
// which lets fixed-size limbs (e.g. 40 slots) be compared/subtracted without
// tracking live lengths.  All helpers are leaf functions: they clobber only
// x0..x18 and preserve x19..x30 and SP.
// ---------------------------------------------------------------------------

void emitBigIntHelpers(Asm& a) {
    // h_rt_big_zero(x0=ptr, x1=nslots)
    a.bind("h_rt_big_zero");
    a.movz(X2, 0);
    std::string zLoop = a.newLabel("bz_loop");
    std::string zDone = a.newLabel("bz_done");
    a.bind(zLoop);
    a.cmp(X2, X1);
    a.bcond(GE, zDone);
    a.strReg(XZR, X0, X2);
    a.addi(X2, X2, 1);
    a.b(zLoop);
    a.bind(zDone);
    a.ret();

    // h_rt_big_from_u64(x0=buf, x1=value) -> x0=2
    a.bind("h_rt_big_from_u64");
    a.movImm(X2, 0xFFFFFFFFULL);
    a.and_(X3, X1, X2);
    a.str(X3, X0, 0);
    a.movz(X4, 32);
    a.lsrv(X3, X1, X4);
    a.str(X3, X0, 8);
    a.movz(X0, 2);
    a.ret();

    // h_rt_big_mul5(x0=buf, x1=nlimbs) -> x0=new nlimbs (buf *= 5)
    a.bind("h_rt_big_mul5");
    a.mov(X2, X0);
    a.mov(X3, X1);
    a.movz(X4, 0);  // carry
    a.movz(X5, 0);  // i
    a.movImm(X6, 0xFFFFFFFFULL);
    a.movz(X7, 5);
    a.movz(X10, 32);
    std::string mLoop = a.newLabel("bm5_loop");
    std::string mDone = a.newLabel("bm5_done");
    std::string mNoCarry = a.newLabel("bm5_nocarry");
    a.bind(mLoop);
    a.cmp(X5, X3);
    a.bcond(GE, mDone);
    a.ldrReg(X8, X2, X5);
    a.mul(X8, X8, X7);
    a.add(X8, X8, X4);
    a.and_(X9, X8, X6);
    a.strReg(X9, X2, X5);
    a.lsrv(X4, X8, X10);
    a.addi(X5, X5, 1);
    a.b(mLoop);
    a.bind(mDone);
    a.cbz(X4, mNoCarry);
    a.strReg(X4, X2, X3);
    a.addi(X3, X3, 1);
    a.bind(mNoCarry);
    a.mov(X0, X3);
    a.ret();

    // h_rt_big_shl(x0=dst, x1=src, x2=nlimbs, x3=shift) -> x0=result nlimbs
    // dst must be pre-zeroed and have room for nlimbs + (shift>>5) + 2 slots.
    a.bind("h_rt_big_shl");
    a.mov(X13, X0);   // dst
    a.mov(X14, X2);   // n
    a.mov(X4, X3);
    a.movz(X5, 5);
    a.lsrv(X4, X4, X5);  // wordShift
    a.movImm(X6, 31);
    a.and_(X5, X3, X6);  // bitShift
    a.movz(X7, 32);
    a.sub(X7, X7, X5);   // 32 - bitShift
    a.movImm(X6, 0xFFFFFFFFULL);
    a.movz(X8, 0);       // i
    std::string shLoop = a.newLabel("bshl_loop");
    std::string shDone = a.newLabel("bshl_done");
    a.bind(shLoop);
    a.cmp(X8, X14);
    a.bcond(GE, shDone);
    a.ldrReg(X9, X1, X8);
    a.lslv(X10, X9, X5);
    a.and_(X10, X10, X6);
    a.add(X11, X8, X4);
    a.ldrReg(X12, X13, X11);
    a.orr(X12, X12, X10);
    a.strReg(X12, X13, X11);
    a.lsrv(X10, X9, X7);
    a.addi(X11, X11, 1);
    a.ldrReg(X12, X13, X11);
    a.orr(X12, X12, X10);
    a.strReg(X12, X13, X11);
    a.addi(X8, X8, 1);
    a.b(shLoop);
    a.bind(shDone);
    std::string shCheck = a.newLabel("bshl_check");
    std::string shRet = a.newLabel("bshl_ret");
    a.add(X0, X14, X4);
    a.cbz(X5, shCheck);
    a.addi(X0, X0, 1);
    a.bind(shCheck);
    a.cmpi(X0, 1);
    a.bcond(LT, shRet);
    a.subi(X9, X0, 1);
    a.ldrReg(X10, X13, X9);
    a.cbnz(X10, shRet);
    a.subi(X0, X0, 1);
    a.b(shCheck);
    a.bind(shRet);
    a.ret();

    // h_rt_big_shr1(x0=buf, x1=nlimbs) -> x0=new nlimbs (buf >>= 1)
    a.bind("h_rt_big_shr1");
    a.mov(X2, X0);
    a.mov(X3, X1);
    a.movz(X4, 0);
    a.movImm(X6, 0xFFFFFFFFULL);
    a.movz(X10, 1);
    a.movz(X11, 31);
    std::string rLoop = a.newLabel("bshr_loop");
    std::string rDone = a.newLabel("bshr_done");
    std::string rNoNext = a.newLabel("bshr_nonext");
    std::string rHaveNext = a.newLabel("bshr_havenext");
    std::string rTrim = a.newLabel("bshr_trim");
    std::string rRet = a.newLabel("bshr_ret");
    a.bind(rLoop);
    a.cmp(X4, X3);
    a.bcond(GE, rDone);
    a.ldrReg(X7, X2, X4);
    a.addi(X8, X4, 1);
    a.cmp(X8, X3);
    a.bcond(GE, rNoNext);
    a.ldrReg(X9, X2, X8);
    a.b(rHaveNext);
    a.bind(rNoNext);
    a.movz(X9, 0);
    a.bind(rHaveNext);
    a.lsrv(X7, X7, X10);
    a.lslv(X9, X9, X11);
    a.orr(X7, X7, X9);
    a.and_(X7, X7, X6);
    a.strReg(X7, X2, X4);
    a.addi(X4, X4, 1);
    a.b(rLoop);
    a.bind(rDone);
    a.mov(X0, X3);
    a.bind(rTrim);
    a.cmpi(X0, 1);
    a.bcond(LT, rRet);
    a.subi(X7, X0, 1);
    a.ldrReg(X8, X2, X7);
    a.cbnz(X8, rRet);
    a.subi(X0, X0, 1);
    a.b(rTrim);
    a.bind(rRet);
    a.ret();

    // h_rt_big_cmp(x0=a, x1=b, x2=nlimbs) -> x0 = -1/0/1 (unsigned limbs)
    a.bind("h_rt_big_cmp");
    a.mov(X3, X2);
    std::string cLoop = a.newLabel("bcmp_loop");
    std::string cEq = a.newLabel("bcmp_eq");
    std::string cLess = a.newLabel("bcmp_less");
    std::string cGreater = a.newLabel("bcmp_greater");
    a.bind(cLoop);
    a.cbz(X3, cEq);
    a.subi(X3, X3, 1);
    a.ldrReg(X4, X0, X3);
    a.ldrReg(X5, X1, X3);
    a.cmp(X4, X5);
    a.bcond(LT, cLess);
    a.bcond(GT, cGreater);
    a.b(cLoop);
    a.bind(cEq);
    a.movz(X0, 0);
    a.ret();
    a.bind(cLess);
    a.movImm(X0, 0xFFFFFFFFFFFFFFFFULL);
    a.ret();
    a.bind(cGreater);
    a.movz(X0, 1);
    a.ret();

    // h_rt_big_sub(x0=a, x1=b, x2=nlimbs): a -= b (requires a >= b)
    a.bind("h_rt_big_sub");
    a.movImm(X5, 0xFFFFFFFFULL);
    a.movz(X3, 0);  // i
    a.movz(X4, 0);  // borrow
    std::string sLoop = a.newLabel("bsub_loop");
    std::string sDone = a.newLabel("bsub_done");
    a.bind(sLoop);
    a.cmp(X3, X2);
    a.bcond(GE, sDone);
    a.ldrReg(X6, X0, X3);
    a.ldrReg(X7, X1, X3);
    a.sub(X6, X6, X7);
    a.sub(X6, X6, X4);
    a.cmpi(X6, 0);  // sub does not set flags; test sign of result
    a.cset(X4, LT);
    a.and_(X8, X6, X5);
    a.strReg(X8, X0, X3);
    a.addi(X3, X3, 1);
    a.b(sLoop);
    a.bind(sDone);
    a.ret();

    // h_rt_big_bitlen(x0=buf, x1=nlimbs) -> x0 bit length
    a.bind("h_rt_big_bitlen");
    a.mov(X2, X1);
    a.mov(X3, X0);
    std::string blLoop = a.newLabel("bbl_loop");
    std::string blEmpty = a.newLabel("bbl_empty");
    std::string blFound = a.newLabel("bbl_found");
    std::string blCount = a.newLabel("bbl_count");
    std::string blDone = a.newLabel("bbl_done");
    a.bind(blLoop);
    a.cbz(X2, blEmpty);
    a.subi(X2, X2, 1);
    a.ldrReg(X4, X3, X2);
    a.cbnz(X4, blFound);
    a.b(blLoop);
    a.bind(blEmpty);
    a.movz(X0, 0);
    a.ret();
    a.bind(blFound);
    a.movz(X5, 0);
    a.movz(X6, 1);
    a.bind(blCount);
    a.cbz(X4, blDone);
    a.lsrv(X4, X4, X6);
    a.addi(X5, X5, 1);
    a.b(blCount);
    a.bind(blDone);
    a.movz(X7, 5);
    a.lslv(X2, X2, X7);  // limb index * 32
    a.add(X0, X2, X5);
    a.ret();

    // h_rt_big_extract(x0=buf, x1=bitpos) -> x0 = bits [bitpos, bitpos+64)
    a.bind("h_rt_big_extract");
    a.mov(X2, X0);
    a.movz(X3, 5);
    a.lsrv(X3, X1, X3);  // limb
    a.movImm(X4, 31);
    a.and_(X4, X1, X4);  // off
    a.addi(X5, X3, 1);
    a.addi(X6, X3, 2);
    a.ldrReg(X7, X2, X3);
    a.ldrReg(X8, X2, X5);
    a.ldrReg(X9, X2, X6);
    a.movz(X10, 32);
    a.sub(X11, X10, X4);
    a.lsrv(X12, X7, X4);
    a.lslv(X13, X8, X11);
    a.orr(X12, X12, X13);
    a.lsrv(X14, X8, X4);
    a.lslv(X15, X9, X11);
    a.orr(X14, X14, X15);
    a.lslv(X14, X14, X10);
    a.orr(X0, X12, X14);
    a.ret();

    // h_rt_big_bit(x0=buf, x1=bitpos) -> x0 = 0/1
    a.bind("h_rt_big_bit");
    a.mov(X2, X1);
    a.movz(X3, 5);
    a.lsrv(X2, X2, X3);
    a.movImm(X4, 31);
    a.and_(X4, X1, X4);
    a.ldrReg(X5, X0, X2);
    a.lsrv(X5, X5, X4);
    a.movz(X6, 1);
    a.and_(X0, X5, X6);
    a.ret();

    // h_rt_big_any_below(x0=buf, x1=bitpos) -> x0 = 1 if any bit < bitpos set
    a.bind("h_rt_big_any_below");
    a.mov(X2, X0);
    a.mov(X3, X1);
    a.movz(X4, 5);
    a.lsrv(X4, X3, X4);  // limb
    a.movImm(X5, 31);
    a.and_(X5, X3, X5);  // off
    a.movz(X6, 0);
    std::string abLoop = a.newLabel("bab_loop");
    std::string abPartial = a.newLabel("bab_partial");
    std::string abYes = a.newLabel("bab_yes");
    a.bind(abLoop);
    a.cmp(X6, X4);
    a.bcond(GE, abPartial);
    a.ldrReg(X7, X2, X6);
    a.cbnz(X7, abYes);
    a.addi(X6, X6, 1);
    a.b(abLoop);
    a.bind(abPartial);
    a.movz(X8, 1);
    a.lslv(X8, X8, X5);
    a.subi(X8, X8, 1);
    a.ldrReg(X7, X2, X4);
    a.and_(X7, X7, X8);
    a.cbnz(X7, abYes);
    a.movz(X0, 0);
    a.ret();
    a.bind(abYes);
    a.movz(X0, 1);
    a.ret();

    // h_rt_big_iszero(x0=buf, x1=nlimbs) -> x0 = 1 if all limbs zero
    a.bind("h_rt_big_iszero");
    a.movz(X2, 0);
    std::string izLoop = a.newLabel("biz_loop");
    std::string izZero = a.newLabel("biz_zero");
    std::string izNz = a.newLabel("biz_nz");
    a.bind(izLoop);
    a.cmp(X2, X1);
    a.bcond(GE, izZero);
    a.ldrReg(X3, X0, X2);
    a.cbnz(X3, izNz);
    a.addi(X2, X2, 1);
    a.b(izLoop);
    a.bind(izZero);
    a.movz(X0, 1);
    a.ret();
    a.bind(izNz);
    a.movz(X0, 0);
    a.ret();

    // h_rt_big_copy(x0=dst, x1=src, x2=nlimbs): copy nlimbs slots
    a.bind("h_rt_big_copy");
    a.movz(X3, 0);
    std::string cpLoop = a.newLabel("bcp_loop");
    std::string cpDone = a.newLabel("bcp_done");
    a.bind(cpLoop);
    a.cmp(X3, X2);
    a.bcond(GE, cpDone);
    a.ldrReg(X4, X1, X3);
    a.strReg(X4, X0, X3);
    a.addi(X3, X3, 1);
    a.b(cpLoop);
    a.bind(cpDone);
    a.ret();
}

// h_rt_str_ci_match(x0=s, x1=pos, x2=lit, x3=litlen, x4=slen) -> x0=0/1
// Case-insensitive ASCII prefix match of lit at s[pos..pos+litlen).
void emitCiMatch(Asm& a) {
    a.bind("h_rt_str_ci_match");
    std::string fail = a.newLabel("cim_fail");
    std::string loop = a.newLabel("cim_loop");
    std::string ok = a.newLabel("cim_ok");
    a.cmp(X1, X4);
    a.bcond(HI, fail);
    a.sub(X6, X4, X1);
    a.cmp(X6, X3);
    a.bcond(LT, fail);
    a.movz(X7, 0);
    a.bind(loop);
    a.cmp(X7, X3);
    a.bcond(GE, ok);
    a.add(X8, X0, X1);
    a.add(X8, X8, X7);
    a.ldrb(X9, X8, 0);
    a.add(X10, X2, X7);
    a.ldrb(X11, X10, 0);
    emitLowerAscii(a, X9);
    emitLowerAscii(a, X11);
    a.cmp(X9, X11);
    a.bcond(NE, fail);
    a.addi(X7, X7, 1);
    a.b(loop);
    a.bind(ok);
    a.movz(X0, 1);
    a.ret();
    a.bind(fail);
    a.movz(X0, 0);
    a.ret();
}

// h_rt_str_parse_float(x0=s) -> x0=Option<Float>
//
// Matches std::stod(s, &idx) with idx == s.size(), catching exceptions, i.e.
// h::str_parse_float.  glibc sets ERANGE for overflow (rounded result inf) and
// for any non-zero exact value below DBL_MIN (even if it rounds up to
// DBL_MIN); std::stod turns ERANGE into std::out_of_range, which the C++
// runtime maps to None.  This implementation therefore:
//   * returns None for exact values < 2^-1022 or values rounding to infinity;
//   * returns Some(bits) only for normal doubles (plus +/-0, inf, nan);
//   * uses exact big-integer arithmetic for decimal -> binary conversion
//     (up to 19 significant digits are kept exactly and any further non-zero
//     digit is folded into a sticky bit).
void emitParseFloat(Asm& a, const StrData& d) {
    constexpr uint32_t FRAME = 1280;
    constexpr uint32_t N_BUF = 0;
    constexpr uint32_t D_BUF = 320;
    constexpr uint32_t R_BUF = 640;
    constexpr uint32_t DS_BUF = 960;
    constexpr int NSLOTS = 40;  // 40 * 8 = 320 bytes per buffer

    // Shared core: returns status in x0 and, for status 0/2, the double bits
    // in x1:
    //   0 = OK (finite normal/zero/subnormal exactly representable, or the
    //       explicit "inf"/"nan" literals)
    //   1 = overflow (a numeric value rounds to infinity)
    //   2 = underflow/inexact (exact value is below DBL_MIN and was rounded;
    //       x1 still holds the correctly rounded zero/subnormal/DBL_MIN bits)
    //   3 = invalid syntax, trailing characters, or malformed literal
    // Public wrappers below turn this into Option<Float>: h_rt_str_parse_float
    // matches std::stod/strtod ERANGE rules, h_rt_str_parse_float_json matches
    // the JSON parser's strtod-finite rule (accepts status 2).
    a.bind("h_rt_str_parse_float_core");
    saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.subi(SP, SP, FRAME);
    a.mov(X19, X0);        // s
    a.ldur(X20, X19, -8);  // len
    // Zero all four big buffers.
    a.addi(X0, SP, 0);
    a.movImm(X1, 4 * NSLOTS);
    a.bl("h_rt_big_zero");

    std::string none = a.newLabel("pf_invalid");
    std::string retOk = a.newLabel("pf_retok");
    std::string retUnder = a.newLabel("pf_retunder");
    std::string retOver = a.newLabel("pf_retover");
    std::string retUnderZero = a.newLabel("pf_retunderzero");
    std::string retLbl = a.newLabel("pf_ret");

    // --- leading whitespace ---
    a.movz(X21, 0);  // pos
    {
        std::string ws = a.newLabel("pf_ws");
        std::string wsDone = a.newLabel("pf_wsdone");
        std::string wsAdv = a.newLabel("pf_wsadv");
        a.bind(ws);
        a.cmp(X21, X20);
        a.bcond(GE, none);
        a.add(X9, X19, X21);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 32);
        a.bcond(EQ, wsAdv);
        a.cmpi(X10, 9);
        a.bcond(LT, wsDone);
        a.cmpi(X10, 13);
        a.bcond(GT, wsDone);
        a.bind(wsAdv);
        a.addi(X21, X21, 1);
        a.b(ws);
        a.bind(wsDone);
    }
    a.cmp(X21, X20);
    a.bcond(GE, none);
    // --- sign ---
    a.movz(X22, 0);
    {
        std::string afterSign = a.newLabel("pf_aftersign");
        std::string signPlus = a.newLabel("pf_signplus");
        a.add(X9, X19, X21);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 45);
        a.bcond(NE, signPlus);
        a.movImm(X22, 0x8000000000000000ULL);
        a.addi(X21, X21, 1);
        a.b(afterSign);
        a.bind(signPlus);
        a.cmpi(X10, 43);
        a.bcond(NE, afterSign);
        a.addi(X21, X21, 1);
        a.bind(afterSign);
    }
    a.cmp(X21, X20);
    a.bcond(GE, none);
    // --- inf / nan ---
    {
        std::string tryInf = a.newLabel("pf_tryinf");
        std::string tryNan = a.newLabel("pf_trynan");
        std::string tryDec = a.newLabel("pf_trydec");
        a.add(X9, X19, X21);
        a.ldrb(X10, X9, 0);
        emitLowerAscii(a, X10);
        a.cmpi(X10, 105);  // 'i'
        a.bcond(EQ, tryInf);
        a.cmpi(X10, 110);  // 'n'
        a.bcond(EQ, tryNan);
        a.b(tryDec);

        // ---- inf / infinity ----
        a.bind(tryInf);
        {
            std::string inf3 = a.newLabel("pf_inf3");
            std::string inf8 = a.newLabel("pf_inf8");
            std::string infGo = a.newLabel("pf_infgo");
            a.sub(X13, X20, X21);
            a.cmpi(X13, 3);
            a.bcond(EQ, inf3);
            a.cmpi(X13, 8);
            a.bcond(EQ, inf8);
            a.b(none);
            a.bind(inf3);
            a.mov(X0, X19);
            a.mov(X1, X21);
            a.movAbs(X2, d.ciInf);
            a.addi(X2, X2, 8);
            a.movz(X3, 3);
            a.mov(X4, X20);
            a.bl("h_rt_str_ci_match");
            a.cbz(X0, none);
            a.b(infGo);
            a.bind(inf8);
            a.mov(X0, X19);
            a.mov(X1, X21);
            a.movAbs(X2, d.ciInfinity);
            a.addi(X2, X2, 8);
            a.movz(X3, 8);
            a.mov(X4, X20);
            a.bl("h_rt_str_ci_match");
            a.cbz(X0, none);
            a.bind(infGo);
            a.movImm(X9, 0x7FF0000000000000ULL);
            a.orr(X0, X22, X9);
            a.b(retOk);
        }

        // ---- nan / nan(n-char-sequence) ----
        a.bind(tryNan);
        {
            std::string nanPlain = a.newLabel("pf_nanplain");
            std::string valLoop = a.newLabel("pf_nanval");
            std::string valNext = a.newLabel("pf_nanvalnext");
            std::string valOk = a.newLabel("pf_nanvalok");
            std::string notDigit = a.newLabel("pf_nannotdigit");
            std::string chkUs = a.newLabel("pf_nanchkus");
            std::string decBase = a.newLabel("pf_nandec");
            std::string octBase = a.newLabel("pf_nanoct");
            std::string hexBase = a.newLabel("pf_nanhex");
            std::string parseLoop = a.newLabel("pf_nanparse");
            std::string haveDigit = a.newLabel("pf_nanhavedigit");
            std::string setOverflow = a.newLabel("pf_nanoverflow");
            std::string parseNext = a.newLabel("pf_nannext");
            std::string badDigit = a.newLabel("pf_nanbad");
            std::string payloadDone = a.newLabel("pf_nanpayload");
            a.sub(X13, X20, X21);
            a.cmpi(X13, 3);
            a.bcond(LT, none);
            a.mov(X0, X19);
            a.mov(X1, X21);
            a.movAbs(X2, d.ciNan);
            a.addi(X2, X2, 8);
            a.movz(X3, 3);
            a.mov(X4, X20);
            a.bl("h_rt_str_ci_match");
            a.cbz(X0, none);
            a.sub(X13, X20, X21);
            a.cmpi(X13, 3);
            a.bcond(EQ, nanPlain);
            // need '(' at pos+3 and ')' as last char
            a.addi(X9, X21, 3);
            a.add(X9, X19, X9);
            a.ldrb(X10, X9, 0);
            a.cmpi(X10, 40);
            a.bcond(NE, none);
            a.subi(X9, X20, 1);
            a.add(X9, X19, X9);
            a.ldrb(X10, X9, 0);
            a.cmpi(X10, 41);
            a.bcond(NE, none);
            // validate n-char-sequence: alnum or '_'
            a.addi(X11, X21, 4);   // seqStart
            a.subi(X12, X20, 1);   // seqEnd
            a.mov(X14, X11);
            a.bind(valLoop);
            a.cmp(X14, X12);
            a.bcond(GE, valOk);
            a.add(X9, X19, X14);
            a.ldrb(X10, X9, 0);
            a.cmpi(X10, 48);
            a.bcond(LT, notDigit);
            a.cmpi(X10, 57);
            a.bcond(LE, valNext);
            a.bind(notDigit);
            a.cmpi(X10, 65);
            a.bcond(LT, chkUs);
            a.cmpi(X10, 90);
            a.bcond(LE, valNext);
            a.cmpi(X10, 97);
            a.bcond(LT, chkUs);
            a.cmpi(X10, 122);
            a.bcond(LE, valNext);
            a.bind(chkUs);
            a.cmpi(X10, 95);  // '_'
            a.bcond(NE, none);
            a.bind(valNext);
            a.addi(X14, X14, 1);
            a.b(valLoop);
            a.bind(valOk);
            a.movz(X15, 0);  // payload value
            a.movz(X14, 0);  // overflow flag
            a.cmp(X11, X12);
            a.bcond(GE, payloadDone);  // empty sequence
            a.add(X9, X19, X11);
            a.ldrb(X10, X9, 0);
            a.cmpi(X10, 48);  // '0'
            a.bcond(NE, decBase);
            a.addi(X16, X11, 1);
            a.cmp(X16, X12);
            a.bcond(GE, octBase);
            a.add(X9, X19, X16);
            a.ldrb(X10, X9, 0);
            emitLowerAscii(a, X10);
            a.cmpi(X10, 120);  // 'x'
            a.bcond(EQ, hexBase);
            a.b(octBase);
            a.bind(decBase);
            a.movz(X13, 10);
            a.mov(X16, X11);
            a.b(parseLoop);
            a.bind(octBase);
            a.movz(X13, 8);
            a.b(parseLoop);
            a.bind(hexBase);
            a.movz(X13, 16);
            a.addi(X16, X11, 2);
            a.bind(parseLoop);
            a.cmp(X16, X12);
            a.bcond(GE, payloadDone);
            a.add(X9, X19, X16);
            a.ldrb(X10, X9, 0);
            a.subi(X17, X10, 48);
            a.cmpi(X17, 9);
            a.bcond(LS, haveDigit);
            emitLowerAscii(a, X10);
            a.subi(X17, X10, 97);
            a.cmpi(X17, 5);
            a.bcond(HI, badDigit);
            a.addi(X17, X17, 10);
            a.bind(haveDigit);
            a.cmp(X17, X13);
            a.bcond(CS, badDigit);  // d >= base
            a.cbnz(X14, parseNext);
            a.movImm(X9, 0xFFFFFFFFFFFFFFFFULL);
            a.sub(X9, X9, X17);
            a.udiv(X9, X9, X13);
            a.cmp(X15, X9);
            a.bcond(HI, setOverflow);
            a.mul(X10, X15, X13);
            a.add(X15, X10, X17);
            a.b(parseNext);
            a.bind(setOverflow);
            a.movImm(X15, 0xFFFFFFFFFFFFFFFFULL);
            a.movz(X14, 1);
            a.bind(parseNext);
            a.addi(X16, X16, 1);
            a.b(parseLoop);
            a.bind(badDigit);
            a.movz(X15, 0);
            a.bind(payloadDone);
            a.movImm(X9, 0x0007FFFFFFFFFFFFULL);  // low 51 bits
            a.and_(X15, X15, X9);
            a.movImm(X9, 0x7FF8000000000000ULL);
            a.orr(X0, X22, X9);
            a.orr(X0, X0, X15);
            a.b(retOk);
            a.bind(nanPlain);
            a.movImm(X0, 0x7FF8000000000000ULL);
            a.orr(X0, X0, X22);
            a.b(retOk);
        }

        // ---- decimal / hex float ----
        a.bind(tryDec);
        {
            // Hex-float literal: 0x/0X prefix, optional '.', optional p/P
            // binary exponent (strtod / std::stod accept these).  Conversion
            // is exact bit arithmetic: 15 significant hex digits (60 bits)
            // plus a sticky digit, then IEEE-754 round-to-nearest-even with
            // subnormal and overflow handling (same status conventions as
            // the decimal path).
            std::string decimalStart = a.newLabel("pf_decstart");
            std::string hexGo = a.newLabel("pf_hexgo");
            a.add(X9, X19, X21);
            a.ldrb(X10, X9, 0);
            a.cmpi(X10, 48);  // '0'
            a.bcond(NE, decimalStart);
            a.addi(X11, X21, 1);
            a.cmp(X11, X20);
            a.bcond(GE, decimalStart);
            a.add(X9, X19, X11);
            a.ldrb(X10, X9, 0);
            a.cmpi(X10, 120);  // 'x'
            a.bcond(EQ, hexGo);
            a.cmpi(X10, 88);  // 'X'
            a.bcond(NE, decimalStart);

            a.bind(hexGo);
            a.addi(X21, X21, 2);  // skip "0x"
            a.movz(X23, 0);  // m
            a.movz(X24, 0);  // k: significant hex digits accumulated
            a.movz(X25, 0);  // t: total hex digits seen
            a.movz(X26, 0);  // I: integer digit count
            a.movz(X27, 0);  // firstIdx: index of first non-zero digit
            a.movz(X28, 0);  // tail sticky flag
            a.movz(X15, 0);  // afterDot flag
            std::string hxLoop = a.newLabel("hx_loop");
            std::string hxDigit = a.newLabel("hx_digit");
            std::string hxHexOk = a.newLabel("hx_hexok");
            std::string hxNotLead = a.newLabel("hx_notlead");
            std::string hxTail = a.newLabel("hx_tail");
            std::string hxNext = a.newLabel("hx_next");
            std::string hxDone = a.newLabel("hx_done");
            std::string hxHaveI = a.newLabel("hx_havei");
            a.bind(hxLoop);
            a.cmp(X21, X20);
            a.bcond(GE, hxDone);
            a.add(X9, X19, X21);
            a.ldrb(X10, X9, 0);
            a.cmpi(X10, 46);  // '.'
            a.bcond(NE, hxDigit);
            a.cbnz(X15, hxDone);  // second dot ends the mantissa
            a.movz(X15, 1);
            a.mov(X26, X25);  // I = digits before the dot
            a.addi(X21, X21, 1);
            a.b(hxLoop);
            a.bind(hxDigit);
            a.subi(X11, X10, 48);
            a.cmpi(X11, 9);
            a.bcond(LS, hxHexOk);
            emitLowerAscii(a, X10);
            a.subi(X11, X10, 97);
            a.cmpi(X11, 5);
            a.bcond(HI, hxDone);
            a.addi(X11, X11, 10);
            a.bind(hxHexOk);
            a.addi(X21, X21, 1);
            a.cbnz(X24, hxNotLead);
            a.cbz(X11, hxNext);  // leading zero
            a.mov(X23, X11);
            a.movz(X24, 1);
            a.mov(X27, X25);  // firstIdx = t
            a.b(hxNext);
            a.bind(hxNotLead);
            a.cmpi(X24, 15);
            a.bcond(GE, hxTail);
            a.movz(X9, 4);
            a.lslv(X23, X23, X9);
            a.add(X23, X23, X11);
            a.addi(X24, X24, 1);
            a.b(hxNext);
            a.bind(hxTail);
            a.cbz(X11, hxNext);
            a.movz(X28, 1);
            a.bind(hxNext);
            a.addi(X25, X25, 1);
            a.b(hxLoop);
            a.bind(hxDone);
            a.cbz(X25, none);  // "0x" with no hex digits is invalid
            a.cbnz(X15, hxHaveI);
            a.mov(X26, X25);  // no dot: I = total digits
            a.bind(hxHaveI);

            // Optional binary exponent "p"/"P" [+-] digits (saturated).
            a.movz(X14, 0);  // exponent magnitude
            std::string hxNoExp = a.newLabel("hx_noexp");
            std::string hxExpSeen = a.newLabel("hx_expseen");
            std::string hxExpSign = a.newLabel("hx_expsign");
            std::string hxExpDigits = a.newLabel("hx_expdigits");
            std::string hxExpLoop = a.newLabel("hx_exploop");
            std::string hxExpDone = a.newLabel("hx_expdone");
            std::string hxExpSkip = a.newLabel("hx_expskip");
            a.cmp(X21, X20);
            a.bcond(GE, hxNoExp);
            a.add(X9, X19, X21);
            a.ldrb(X10, X9, 0);
            a.cmpi(X10, 112);  // 'p'
            a.bcond(EQ, hxExpSeen);
            a.cmpi(X10, 80);  // 'P'
            a.bcond(NE, hxNoExp);
            a.bind(hxExpSeen);
            a.addi(X21, X21, 1);
            a.movz(X15, 0);  // exponent negative flag
            a.cmp(X21, X20);
            a.bcond(GE, none);
            a.add(X9, X19, X21);
            a.ldrb(X10, X9, 0);
            a.cmpi(X10, 45);
            a.bcond(NE, hxExpSign);
            a.movz(X15, 1);
            a.addi(X21, X21, 1);
            a.b(hxExpDigits);
            a.bind(hxExpSign);
            a.cmpi(X10, 43);
            a.bcond(NE, hxExpDigits);
            a.addi(X21, X21, 1);
            a.bind(hxExpDigits);
            a.movz(X16, 0);  // digit count
            a.movImm(X17, 1000000);
            a.bind(hxExpLoop);
            a.cmp(X21, X20);
            a.bcond(GE, hxExpDone);
            a.add(X9, X19, X21);
            a.ldrb(X10, X9, 0);
            a.subi(X11, X10, 48);
            a.cmpi(X11, 9);
            a.bcond(HI, hxExpDone);
            a.cmp(X14, X17);
            a.bcond(CS, hxExpSkip);
            a.movz(X12, 10);
            a.mul(X9, X14, X12);
            a.add(X14, X9, X11);
            a.cmp(X14, X17);
            a.bcond(LS, hxExpSkip);
            a.mov(X14, X17);
            a.bind(hxExpSkip);
            a.addi(X16, X16, 1);
            a.addi(X21, X21, 1);
            a.b(hxExpLoop);
            a.bind(hxExpDone);
            a.cbz(X16, none);
            a.cbz(X15, hxNoExp);
            a.neg(X14, X14);
            a.bind(hxNoExp);
            a.cmp(X21, X20);
            a.bcond(NE, none);  // trailing characters

            // Zero significand -> signed zero, exact.
            std::string hxNonzero = a.newLabel("hx_nonzero");
            a.cbnz(X23, hxNonzero);
            a.mov(X0, X22);
            a.b(retOk);
            a.bind(hxNonzero);

            // L = bitlen(m), 1..60.
            a.mov(X9, X23);
            a.movz(X10, 0);
            std::string hxBl = a.newLabel("hx_bl");
            std::string hxBlDone = a.newLabel("hx_bldone");
            a.bind(hxBl);
            a.cbz(X9, hxBlDone);
            a.movz(X11, 1);
            a.lsrv(X9, X9, X11);
            a.addi(X10, X10, 1);
            a.b(hxBl);
            a.bind(hxBlDone);
            // e2 = 4 * (I - firstIdx - k) + exponent
            a.sub(X11, X26, X27);
            a.sub(X11, X11, X24);
            a.movz(X12, 2);
            a.lslv(X11, X11, X12);
            a.add(X11, X11, X14);
            // msb = L - 1 + e2
            a.subi(X12, X10, 1);
            a.add(X12, X12, X11);
            a.movImm(X13, 1023);
            a.cmp(X12, X13);
            a.bcond(GT, retOver);
            std::string hxSub = a.newLabel("hx_sub");
            a.movImm(X13, 0xFFFFFFFFFFFFFC02ULL);  // -1022
            a.cmp(X12, X13);
            a.bcond(LT, hxSub);

            // Normal: round m (with sticky tail) to 53 significant bits.
            std::string hxNormBig = a.newLabel("hx_normbig");
            std::string hxNormReady = a.newLabel("hx_normready");
            std::string hxNormUp = a.newLabel("hx_normup");
            std::string hxNormNoUp = a.newLabel("hx_normnoup");
            std::string hxNormNoCarry = a.newLabel("hx_normnocarry");
            a.cmpi(X10, 53);
            a.bcond(GT, hxNormBig);
            a.movz(X13, 53);
            a.sub(X13, X13, X10);
            a.lslv(X14, X23, X13);
            a.b(hxNormReady);
            a.bind(hxNormBig);
            a.subi(X13, X10, 53);  // s
            a.lsrv(X14, X23, X13);  // mant
            a.subi(X15, X13, 1);
            a.lsrv(X16, X23, X15);
            a.movz(X17, 1);
            a.and_(X16, X16, X17);  // guard
            a.lslv(X17, X17, X15);
            a.subi(X17, X17, 1);
            a.and_(X17, X23, X17);
            a.cmpi(X17, 0);
            a.cset(X17, NE);
            a.orr(X17, X17, X28);  // sticky
            a.cbz(X16, hxNormNoUp);
            a.cbnz(X17, hxNormUp);
            a.movz(X18, 1);
            a.and_(X18, X14, X18);
            a.cbz(X18, hxNormNoUp);
            a.bind(hxNormUp);
            a.addi(X14, X14, 1);
            a.bind(hxNormNoUp);
            a.bind(hxNormReady);
            a.movImm(X13, 0x0020000000000000ULL);
            a.cmp(X14, X13);
            a.bcond(NE, hxNormNoCarry);
            a.movz(X13, 1);
            a.lsrv(X14, X14, X13);
            a.addi(X12, X12, 1);
            a.bind(hxNormNoCarry);
            a.movImm(X13, 1023);
            a.cmp(X12, X13);
            a.bcond(GT, retOver);
            a.addi(X13, X12, 1023);
            a.movz(X15, 52);
            a.lslv(X13, X13, X15);
            a.movImm(X15, 0x000FFFFFFFFFFFFFULL);
            a.and_(X14, X14, X15);
            a.orr(X0, X13, X14);
            a.orr(X0, X0, X22);
            a.b(retOk);

            // Subnormal / underflow: S = value * 2^1074 = m * 2^(1074+e2).
            std::string hxSubNeg = a.newLabel("hx_subneg");
            std::string hxSubSmall = a.newLabel("hx_subsmall");
            std::string hxSubUp = a.newLabel("hx_subup");
            std::string hxSubDown = a.newLabel("hx_subdown");
            std::string hxSubInexact = a.newLabel("hx_subinexact");
            a.bind(hxSub);
            a.addi(X13, X11, 1074);  // shift
            a.cmpi(X13, 0);
            a.bcond(LT, hxSubNeg);
            // shift >= 0 (only when k < 15, hence exact): M = m << shift
            a.lslv(X14, X23, X13);
            a.orr(X0, X22, X14);
            a.b(retOk);
            a.bind(hxSubNeg);
            a.neg(X13, X13);  // sh
            a.cmpi(X13, 64);
            a.bcond(LT, hxSubSmall);
            a.mov(X0, X22);
            a.b(retUnder);
            a.bind(hxSubSmall);
            a.lsrv(X14, X23, X13);  // mant
            a.movz(X15, 1);
            a.lslv(X15, X15, X13);
            a.subi(X15, X15, 1);
            a.and_(X15, X23, X15);  // rem
            a.subi(X16, X13, 1);
            a.movz(X17, 1);
            a.lslv(X17, X17, X16);  // half
            a.cmp(X15, X17);
            a.bcond(GT, hxSubUp);
            a.bcond(LT, hxSubDown);
            a.cbnz(X28, hxSubUp);
            a.movz(X16, 1);
            a.and_(X16, X14, X16);
            a.cbnz(X16, hxSubUp);
            a.b(hxSubDown);
            a.bind(hxSubUp);
            a.addi(X14, X14, 1);
            a.bind(hxSubDown);
            a.cbnz(X28, hxSubInexact);
            a.cbnz(X15, hxSubInexact);
            a.orr(X0, X22, X14);
            a.b(retOk);
            a.bind(hxSubInexact);
            a.orr(X0, X22, X14);
            a.b(retUnder);

            a.bind(decimalStart);
        }
    }

    // We arrive here with pos at the first mantissa character.
    a.movz(X23, 0);  // m
    a.movz(X24, 0);  // fracLen
    a.movz(X25, 0);  // sigCount
    a.movz(X26, 0);  // sticky
    a.movz(X27, 0);  // afterDot
    a.movz(X28, 0);  // anyDigit

    auto emitAccumDigit = [&]() {
        // digit value in X11 (0..9); X9/X12 scratch.
        a.movz(X28, 1);
        std::string skip = a.newLabel("pf_acc_skip");
        std::string notLead = a.newLabel("pf_acc_notlead");
        std::string many = a.newLabel("pf_acc_many");
        std::string stickySet = a.newLabel("pf_acc_sticky");
        std::string incCount = a.newLabel("pf_acc_inc");
        a.cbnz(X25, notLead);
        a.cbz(X11, skip);  // skip leading zeros only
        a.bind(notLead);
        a.cmpi(X25, 19);
        a.bcond(GE, many);
        a.movz(X9, 10);
        a.mul(X12, X23, X9);
        a.add(X23, X12, X11);
        a.addi(X25, X25, 1);
        a.b(skip);
        a.bind(many);
        a.cbnz(X11, stickySet);
        a.b(incCount);
        a.bind(stickySet);
        a.movz(X26, 1);
        a.bind(incCount);
        a.addi(X25, X25, 1);
        a.bind(skip);
    };

    // Mantissa: digits, optional '.', digits.
    {
        std::string decLoop = a.newLabel("pf_decloop");
        std::string decDone = a.newLabel("pf_decdone");
        std::string dotSeen = a.newLabel("pf_dot");
        std::string noFrac = a.newLabel("pf_nofrac");
        a.bind(decLoop);
        a.cmp(X21, X20);
        a.bcond(GE, decDone);
        a.add(X9, X19, X21);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 46);
        a.bcond(EQ, dotSeen);
        a.subi(X11, X10, 48);
        a.cmpi(X11, 9);
        a.bcond(HI, decDone);
        a.cbz(X27, noFrac);
        a.addi(X24, X24, 1);
        a.bind(noFrac);
        emitAccumDigit();
        a.addi(X21, X21, 1);
        a.b(decLoop);
        a.bind(dotSeen);
        a.cbnz(X27, decDone);
        a.movz(X27, 1);
        a.addi(X21, X21, 1);
        a.b(decLoop);
        a.bind(decDone);
    }
    a.cbz(X28, none);  // no digit at all

    // Optional exponent.
    {
        std::string noExp = a.newLabel("pf_noexp");
        std::string expSeen = a.newLabel("pf_expseen");
        std::string expPlus = a.newLabel("pf_expplus");
        std::string expDigits = a.newLabel("pf_expdigits");
        std::string expLoop = a.newLabel("pf_exploop");
        std::string expDone = a.newLabel("pf_expdone");
        std::string expSkip = a.newLabel("pf_expskip");
        std::string expReady = a.newLabel("pf_expready");
        a.movz(X13, 0);  // exp magnitude
        a.cmp(X21, X20);
        a.bcond(GE, noExp);
        a.add(X9, X19, X21);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 101);  // 'e'
        a.bcond(EQ, expSeen);
        a.cmpi(X10, 69);   // 'E'
        a.bcond(NE, noExp);
        a.bind(expSeen);
        a.addi(X21, X21, 1);
        a.movz(X14, 0);  // exp negative flag
        a.cmp(X21, X20);
        a.bcond(GE, none);  // 'e' at end: cannot consume whole string
        a.add(X9, X19, X21);
        a.ldrb(X10, X9, 0);
        a.cmpi(X10, 45);
        a.bcond(NE, expPlus);
        a.movz(X14, 1);
        a.addi(X21, X21, 1);
        a.b(expDigits);
        a.bind(expPlus);
        a.cmpi(X10, 43);
        a.bcond(NE, expDigits);
        a.addi(X21, X21, 1);
        a.bind(expDigits);
        a.movz(X15, 0);  // digit count
        a.movImm(X16, 1000000000000000ULL);
        a.bind(expLoop);
        a.cmp(X21, X20);
        a.bcond(GE, expDone);
        a.add(X9, X19, X21);
        a.ldrb(X10, X9, 0);
        a.subi(X11, X10, 48);
        a.cmpi(X11, 9);
        a.bcond(HI, expDone);
        a.cmp(X13, X16);
        a.bcond(CS, expSkip);
        a.movz(X12, 10);
        a.mul(X9, X13, X12);
        a.add(X13, X9, X11);
        a.bind(expSkip);
        a.addi(X15, X15, 1);
        a.addi(X21, X21, 1);
        a.b(expLoop);
        a.bind(expDone);
        a.cbz(X15, none);  // malformed exponent
        a.cbz(X14, expReady);
        a.neg(X13, X13);
        a.b(expReady);
        a.bind(noExp);
        a.movz(X13, 0);
        a.bind(expReady);
    }
    // Whole string must be consumed.
    a.cmp(X21, X20);
    a.bcond(NE, none);
    // All-zero significand -> signed zero.
    {
        std::string retZero = a.newLabel("pf_retzero");
        a.cbz(X25, retZero);
        // fall through into exponent handling below
        std::string afterZero = a.newLabel("pf_afterzero");
        a.b(afterZero);
        a.bind(retZero);
        a.mov(X0, X22);
        a.b(retOk);
        a.bind(afterZero);
    }
    // e10 = exp - fracLen + max(0, sigCount - 19)
    {
        std::string noExtra = a.newLabel("pf_noextra");
        a.movz(X9, 0);
        a.cmpi(X25, 19);
        a.bcond(LE, noExtra);
        a.subi(X9, X25, 19);
        a.bind(noExtra);
        a.sub(X13, X13, X24);
        a.add(X24, X13, X9);  // X24 = e10
    }
    {
        std::string negExp = a.newLabel("pf_negexp");
        a.cmpi(X24, 0);
        a.bcond(LT, negExp);

        // ================= e10 >= 0: value = m * 5^e * 2^e ================
        {
            std::string powLoop = a.newLabel("pf_powloop");
            std::string powDone = a.newLabel("pf_powdone");
            std::string noShift = a.newLabel("pf_noshift");
            std::string afterRound = a.newLabel("pf_afterround");
            std::string noRound = a.newLabel("pf_noround");
            std::string doRound = a.newLabel("pf_doround");
            std::string noCarry = a.newLabel("pf_nocarry");
            // e10 > 308 => value >= 10^309 > DBL_MAX => overflow.
            a.cmpi(X24, 308);
            a.bcond(GT, retOver);
            // N = m * 5^e10
            a.addi(X0, SP, N_BUF);
            a.mov(X1, X23);
            a.bl("h_rt_big_from_u64");
            a.mov(X25, X0);
            a.mov(X27, X24);
            a.bind(powLoop);
            a.cbz(X27, powDone);
            a.addi(X0, SP, N_BUF);
            a.mov(X1, X25);
            a.bl("h_rt_big_mul5");
            a.mov(X25, X0);
            a.subi(X27, X27, 1);
            a.b(powLoop);
            a.bind(powDone);
            // L = bitlen(N)
            a.addi(X0, SP, N_BUF);
            a.mov(X1, X25);
            a.bl("h_rt_big_bitlen");
            a.mov(X27, X0);  // L
            // msb = L - 1 + e10
            a.add(X28, X27, X24);
            a.subi(X28, X28, 1);
            a.movImm(X9, 1023);
            a.cmp(X28, X9);
            a.bcond(GT, retOver);
            // s = L - 53
            a.subi(X23, X27, 53);
            a.cmpi(X23, 0);
            a.bcond(LE, noShift);
            // mant = extract(N, s)
            a.addi(X0, SP, N_BUF);
            a.mov(X1, X23);
            a.bl("h_rt_big_extract");
            a.mov(X19, X0);
            // guard = bit(N, s-1); stickyN = any_below(N, s-1)
            a.addi(X0, SP, N_BUF);
            a.subi(X1, X23, 1);
            a.bl("h_rt_big_bit");
            a.mov(X20, X0);
            a.addi(X0, SP, N_BUF);
            a.subi(X1, X23, 1);
            a.bl("h_rt_big_any_below");
            a.mov(X21, X0);
            a.orr(X21, X21, X26);  // st = stickyN | decimal sticky
            a.cbz(X20, noRound);
            a.cbnz(X21, doRound);
            a.movz(X9, 1);
            a.and_(X9, X19, X9);
            a.cbz(X9, noRound);
            a.bind(doRound);
            a.addi(X19, X19, 1);
            a.bind(noRound);
            a.b(afterRound);
            a.bind(noShift);
            a.addi(X0, SP, N_BUF);
            a.movz(X1, 0);
            a.bl("h_rt_big_extract");
            a.mov(X19, X0);
            a.neg(X9, X23);  // 53 - L
            a.lslv(X19, X19, X9);
            a.bind(afterRound);
            // Carry out of the 53-bit mantissa.
            a.movImm(X9, 0x0020000000000000ULL);  // 2^53
            a.cmp(X19, X9);
            a.bcond(NE, noCarry);
            a.movz(X10, 1);
            a.lsrv(X19, X19, X10);
            a.addi(X28, X28, 1);
            a.bind(noCarry);
            a.movImm(X9, 1023);
            a.cmp(X28, X9);
            a.bcond(GT, retOver);
            a.addi(X9, X28, 1023);
            a.movz(X10, 52);
            a.lslv(X9, X9, X10);
            a.movImm(X10, 0x000FFFFFFFFFFFFFULL);
            a.and_(X19, X19, X10);
            a.orr(X0, X9, X19);
            a.orr(X0, X0, X22);
            a.b(retOk);
        }

        // ================= e10 < 0: value = m / (5^k * 2^k) ===============
        a.bind(negExp);
        {
            std::string dLoop = a.newLabel("pf_dloop");
            std::string dDone = a.newLabel("pf_ddone");
            std::string divLoop = a.newLabel("pf_divloop");
            std::string divDone = a.newLabel("pf_divdone");
            std::string noSub = a.newLabel("pf_nosub");
            std::string stChk = a.newLabel("pf_stchk");
            std::string noRound2 = a.newLabel("pf_noround2");
            std::string doRound2 = a.newLabel("pf_doround2");
            std::string noCarry2 = a.newLabel("pf_nocarry2");
            std::string subPath = a.newLabel("pf_subpath");
            std::string subSmall = a.newLabel("pf_subsmall");
            std::string subRoundUp = a.newLabel("pf_subup");
            std::string subRoundDown = a.newLabel("pf_subdown");
            std::string subInexact = a.newLabel("pf_subinexact");
            a.neg(X19, X24);  // k
            // k > 342: even the largest 19-digit m gives value < 2^-1075, so
            // the result rounds to signed zero and is inexact (underflow).
            a.cmpi(X19, 342);
            a.bcond(GT, retUnderZero);
            a.mov(X21, X23);  // m
            // D = 5^k
            a.addi(X0, SP, D_BUF);
            a.movz(X1, 1);
            a.bl("h_rt_big_from_u64");
            a.mov(X20, X0);
            a.mov(X25, X19);
            a.bind(dLoop);
            a.cbz(X25, dDone);
            a.addi(X0, SP, D_BUF);
            a.mov(X1, X20);
            a.bl("h_rt_big_mul5");
            a.mov(X20, X0);
            a.subi(X25, X25, 1);
            a.b(dLoop);
            a.bind(dDone);
            // LD = bitlen(D)
            a.addi(X0, SP, D_BUF);
            a.mov(X1, X20);
            a.bl("h_rt_big_bitlen");
            a.mov(X23, X0);  // LD
            // Lm = bitlen(m) (put m temporarily into R)
            a.addi(X0, SP, R_BUF);
            a.movImm(X1, NSLOTS);
            a.bl("h_rt_big_zero");
            a.addi(X0, SP, R_BUF);
            a.mov(X1, X21);
            a.bl("h_rt_big_from_u64");
            a.addi(X0, SP, R_BUF);
            a.movImm(X1, NSLOTS);
            a.bl("h_rt_big_bitlen");
            // B = LD + 62 - Lm
            a.movImm(X9, 62);
            a.add(X27, X23, X9);
            a.sub(X27, X27, X0);
            // N = m << B  (source R has m in slots 0..1)
            a.addi(X0, SP, N_BUF);
            a.movImm(X1, NSLOTS);
            a.bl("h_rt_big_zero");
            a.addi(X0, SP, N_BUF);
            a.addi(X1, SP, R_BUF);
            a.movz(X2, 2);
            a.mov(X3, X27);
            a.bl("h_rt_big_shl");
            a.mov(X25, X0);  // nN
            // Ds = D << 62
            a.addi(X0, SP, DS_BUF);
            a.movImm(X1, NSLOTS);
            a.bl("h_rt_big_zero");
            a.addi(X0, SP, DS_BUF);
            a.addi(X1, SP, D_BUF);
            a.mov(X2, X20);
            a.movImm(X3, 62);
            a.bl("h_rt_big_shl");
            // R = N (remainder register)
            a.addi(X0, SP, R_BUF);
            a.movImm(X1, NSLOTS);
            a.bl("h_rt_big_zero");
            a.addi(X0, SP, R_BUF);
            a.addi(X1, SP, N_BUF);
            a.mov(X2, X25);
            a.bl("h_rt_big_copy");
            a.mov(X23, X27);  // save B
            a.movz(X24, 0);   // Q
            a.movz(X28, 62);  // bit index
            a.bind(divLoop);
            a.addi(X0, SP, R_BUF);
            a.addi(X1, SP, DS_BUF);
            a.movImm(X2, NSLOTS);
            a.bl("h_rt_big_cmp");
            a.cmpi(X0, 0);
            a.bcond(LT, noSub);
            a.addi(X0, SP, R_BUF);
            a.addi(X1, SP, DS_BUF);
            a.movImm(X2, NSLOTS);
            a.bl("h_rt_big_sub");
            a.movz(X9, 1);
            a.lslv(X9, X9, X28);
            a.orr(X24, X24, X9);
            a.bind(noSub);
            a.cbz(X28, divDone);
            a.addi(X0, SP, DS_BUF);
            a.movImm(X1, NSLOTS);
            a.bl("h_rt_big_shr1");
            a.subi(X28, X28, 1);
            a.b(divLoop);
            a.bind(divDone);
            // stickyQ = (R != 0) | decimal sticky
            a.addi(X0, SP, R_BUF);
            a.movImm(X1, NSLOTS);
            a.bl("h_rt_big_iszero");
            a.cmpi(X0, 0);
            a.cset(X28, EQ);
            a.orr(X28, X28, X26);
            // L = (Q >= 2^62) ? 63 : 62
            a.movImm(X9, 0x4000000000000000ULL);
            a.cmp(X24, X9);
            a.cset(X27, CS);
            a.addi(X27, X27, 62);
            // msb = L - 1 - B - k
            a.sub(X9, X27, X23);
            a.sub(X9, X9, X19);
            a.subi(X9, X9, 1);
            a.movImm(X10, 1023);
            a.cmp(X9, X10);
            a.bcond(GT, retOver);
            a.movImm(X10, 0xFFFFFFFFFFFFFC02ULL);  // -1022
            a.cmp(X9, X10);
            a.bcond(LT, subPath);
            // s = L - 53; mant = Q >> s; guard = bit(s-1); stickyN = low bits
            a.subi(X10, X27, 53);
            a.lsrv(X11, X24, X10);
            a.subi(X13, X10, 1);
            a.lsrv(X12, X24, X13);
            a.movz(X14, 1);
            a.and_(X12, X12, X14);
            a.lslv(X15, X14, X13);
            a.subi(X15, X15, 1);
            a.and_(X15, X24, X15);
            a.cbz(X15, stChk);
            a.movz(X15, 1);
            a.bind(stChk);
            a.orr(X15, X15, X28);
            a.cbz(X12, noRound2);
            a.cbnz(X15, doRound2);
            a.and_(X14, X11, X14);
            a.cbz(X14, noRound2);
            a.bind(doRound2);
            a.addi(X11, X11, 1);
            a.bind(noRound2);
            a.movImm(X14, 0x0020000000000000ULL);
            a.cmp(X11, X14);
            a.bcond(NE, noCarry2);
            a.movz(X15, 1);
            a.lsrv(X11, X11, X15);
            a.addi(X9, X9, 1);
            a.bind(noCarry2);
            a.movImm(X14, 1023);
            a.cmp(X9, X14);
            a.bcond(GT, retOver);
            a.addi(X9, X9, 1023);
            a.movz(X14, 52);
            a.lslv(X9, X9, X14);
            a.movImm(X14, 0x000FFFFFFFFFFFFFULL);
            a.and_(X11, X11, X14);
            a.orr(X0, X9, X11);
            a.orr(X0, X0, X22);
            a.b(retOk);

            // ---- subnormal / underflow: exact value < 2^-1022 ------------
            // S = value * 2^1074 = (Q + frac) * 2^(-sh) with
            // sh = B + k - 1074 = L - msb - 1075 (in [10, ...]); rounding S
            // to the nearest integer (ties to even) gives the subnormal
            // mantissa M, and bits = sign | M (M == 2^52 is DBL_MIN).
            a.bind(subPath);
            a.add(X10, X23, X19);      // B + k
            a.movImm(X11, 1074);
            a.sub(X10, X10, X11);      // sh
            a.cmpi(X10, 64);
            a.bcond(LT, subSmall);
            // sh >= 64: far below half of the smallest subnormal -> 0.
            a.mov(X0, X22);
            a.b(retUnder);
            a.bind(subSmall);
            a.lsrv(X21, X24, X10);     // mant = Q >> sh
            a.movz(X11, 1);
            a.lslv(X11, X11, X10);
            a.subi(X11, X11, 1);
            a.and_(X11, X24, X11);     // rem = Q & ((1<<sh)-1)
            a.subi(X12, X10, 1);
            a.movz(X13, 1);
            a.lslv(X13, X13, X12);     // half = 1 << (sh-1)
            a.cmp(X11, X13);
            a.bcond(GT, subRoundUp);
            a.bcond(LT, subRoundDown);
            // rem == half: > half when the remainder/truncated digits are
            // non-zero, otherwise an exact tie -> round to even.
            a.cbnz(X28, subRoundUp);
            a.movz(X12, 1);
            a.and_(X12, X21, X12);
            a.cbnz(X12, subRoundUp);
            a.b(subRoundDown);
            a.bind(subRoundUp);
            a.addi(X21, X21, 1);
            a.bind(subRoundDown);
            // Exact only when no bits were dropped (rem == 0) and no
            // remainder/decimal-sticky bits exist (stickyQ == 0).
            a.cbnz(X28, subInexact);
            a.cbnz(X11, subInexact);
            a.orr(X0, X22, X21);
            a.b(retOk);
            a.bind(subInexact);
            a.orr(X0, X22, X21);
            a.b(retUnder);
        }
    }

    // Exit paths of the core.
    a.bind(retUnderZero);
    a.mov(X0, X22);  // signed zero
    a.b(retUnder);
    a.bind(none);
    a.movz(X0, 3);
    a.movz(X1, 0);
    a.b(retLbl);
    a.bind(retOk);
    a.mov(X1, X0);
    a.movz(X0, 0);
    a.b(retLbl);
    a.bind(retUnder);
    a.mov(X1, X0);
    a.movz(X0, 2);
    a.b(retLbl);
    a.bind(retOver);
    a.movz(X0, 1);
    a.movz(X1, 0);
    a.bind(retLbl);
    a.addi(SP, SP, FRAME);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.ret();

    // h_rt_str_parse_float(x0=s) -> Option<Float> (std::stod semantics).
    // Some(bits) only for status 0; overflow / underflow / invalid -> None.
    {
        a.bind("h_rt_str_parse_float");
        a.stpPre(X29, X30, SP, -16);
        a.bl("h_rt_str_parse_float_core");
        std::string retNone = a.newLabel("pfw_none");
        std::string ret = a.newLabel("pfw_ret");
        a.cbnz(X0, retNone);
        a.mov(X0, X1);
        a.bl("h_rt_str_make_some");
        a.b(ret);
        a.bind(retNone);
        a.bl("h_rt_str_make_none");
        a.bind(ret);
        a.ldpPost(X29, X30, SP, 16);
        a.ret();
    }

    // h_rt_str_parse_float_json(x0=s) -> Option<Float> for the JSON parser.
    // Accepts status 0 and 2 (underflow/subnormals round like strtod), rejects
    // overflow (status 1) and invalid syntax (status 3) with None.
    {
        a.bind("h_rt_str_parse_float_json");
        a.stpPre(X29, X30, SP, -16);
        a.bl("h_rt_str_parse_float_core");
        std::string retSome = a.newLabel("pfj_some");
        std::string retNone = a.newLabel("pfj_none");
        std::string ret = a.newLabel("pfj_ret");
        a.cmpi(X0, 0);
        a.bcond(EQ, retSome);
        a.cmpi(X0, 2);
        a.bcond(EQ, retSome);
        a.b(retNone);
        a.bind(retSome);
        a.mov(X0, X1);
        a.bl("h_rt_str_make_some");
        a.b(ret);
        a.bind(retNone);
        a.bl("h_rt_str_make_none");
        a.bind(ret);
        a.ldpPost(X29, X30, SP, 16);
        a.ret();
    }
}

// ---------------------------------------------------------------------------
// Parsing helpers (emitted by emitParseInt / emitParseFloat)
// ---------------------------------------------------------------------------

void emitParseInt(Asm& a) {
    a.bind("h_rt_str_parse_int");
    saveRegs(a, {X19, X20, X21, X22, X23, X24, X25});
    a.mov(X19, X0);        // s
    a.ldur(X20, X19, -8);  // len
    a.movz(X21, 0);        // idx
    a.movz(X22, 0);        // neg
    a.movz(X23, 0);        // magnitude
    a.movz(X24, 0);        // digit count
    std::string none = a.newLabel("pint_none");
    std::string retLbl = a.newLabel("pint_ret");
    // Leading whitespace (std::isspace: space, \t \n \v \f \r).
    std::string ws = a.newLabel("pint_ws");
    std::string wsDone = a.newLabel("pint_wsdone");
    std::string wsAdv = a.newLabel("pint_wsadv");
    a.bind(ws);
    a.cmp(X21, X20);
    a.bcond(GE, none);
    a.add(X9, X19, X21);
    a.ldrb(X10, X9, 0);
    a.cmpi(X10, 32);
    a.bcond(EQ, wsAdv);
    a.cmpi(X10, 9);
    a.bcond(LT, wsDone);
    a.cmpi(X10, 13);
    a.bcond(GT, wsDone);
    a.bind(wsAdv);
    a.addi(X21, X21, 1);
    a.b(ws);
    a.bind(wsDone);
    // Optional sign.
    std::string afterSign = a.newLabel("pint_aftersign");
    std::string signPlus = a.newLabel("pint_signplus");
    a.cmpi(X10, 45);
    a.bcond(NE, signPlus);
    a.movz(X22, 1);
    a.addi(X21, X21, 1);
    a.b(afterSign);
    a.bind(signPlus);
    a.cmpi(X10, 43);
    a.bcond(NE, afterSign);
    a.addi(X21, X21, 1);
    a.bind(afterSign);
    // Digits with unsigned-64 overflow detection.
    std::string dloop = a.newLabel("pint_digloop");
    std::string ddone = a.newLabel("pint_digdone");
    a.bind(dloop);
    a.cmp(X21, X20);
    a.bcond(GE, ddone);
    a.add(X9, X19, X21);
    a.ldrb(X10, X9, 0);
    a.subi(X11, X10, 48);
    a.cmpi(X11, 9);
    a.bcond(HI, ddone);
    // limit = (UINT64_MAX - d) / 10; if acc > limit -> overflow -> None.
    a.movImm(X12, 0xFFFFFFFFFFFFFFFFULL);
    a.sub(X12, X12, X11);
    a.movz(X13, 10);
    a.udiv(X12, X12, X13);
    a.cmp(X23, X12);
    a.bcond(HI, none);
    a.mul(X14, X23, X13);
    a.add(X23, X14, X11);
    a.addi(X24, X24, 1);
    a.addi(X21, X21, 1);
    a.b(dloop);
    a.bind(ddone);
    a.cbz(X24, none);          // at least one digit required
    a.cmp(X21, X20);
    a.bcond(NE, none);         // must consume whole string
    // Signed range check.
    std::string negPath = a.newLabel("pint_neg");
    std::string valReady = a.newLabel("pint_valready");
    a.cbnz(X22, negPath);
    a.movImm(X9, 0x7FFFFFFFFFFFFFFFULL);
    a.cmp(X23, X9);
    a.bcond(HI, none);
    a.mov(X25, X23);
    a.b(valReady);
    a.bind(negPath);
    a.movImm(X9, 0x8000000000000000ULL);
    a.cmp(X23, X9);
    a.bcond(HI, none);
    a.neg(X25, X23);
    a.bind(valReady);
    a.mov(X0, X25);
    a.bl("h_rt_str_make_some");
    a.b(retLbl);
    a.bind(none);
    a.bl("h_rt_str_make_none");
    a.bind(retLbl);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25});
    a.ret();
}

}  // namespace

void emitNativeStrRuntime(a64::Asm& a) {
    StrData d = emitData(a);
    emitStrFromBuf(a);
    emitOptionMakers(a);
    emitArrCloneShallow(a);
    emitArrSlice(a);
    emitArrContains(a);
    emitArrSort(a);
    emitArrReverseClear(a);
    emitArrJoin(a);
    emitArrPop(a);
    emitArrInsertRemove(a, d);
    emitStrSlice(a);
    emitStrTrim(a);
    emitStrContains(a);
    emitStrStartsEnds(a);
    emitStrReplace(a);
    emitStrCase(a, true);
    emitStrCase(a, false);
    emitStrRepeat(a, d);
    emitStrSplit(a);
    emitStrChars(a, d);
    emitStrHash(a);
    emitBigIntHelpers(a);
    emitCiMatch(a);
    emitParseInt(a);
    emitParseFloat(a, d);
}
