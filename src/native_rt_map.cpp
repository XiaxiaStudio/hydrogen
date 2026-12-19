#include "native_rt_map.hpp"

#include <vector>

// Map<K, V> runtime for the Hydrogen native backend, emitted as AArch64
// machine code. See native_rt_map.hpp for the layout, ABI, label contracts
// and limitations.

namespace {

using namespace a64;

// Save/restore X29/X30 plus the requested callee-saved registers, keeping SP
// 16-byte aligned across the frame (same convention as native_runtime.cpp).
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

// dst = base + index * 16 (entry stride is 16 bytes). `tmp` and `dst` must
// not alias `base` or `index`.
void emitEntryAddr(Asm& a, int dst, int base, int index, int tmp) {
    a.add(tmp, index, index);  // 2i
    a.add(tmp, tmp, tmp);      // 4i
    a.add(tmp, tmp, tmp);      // 8i
    a.add(tmp, tmp, tmp);      // 16i
    a.add(dst, base, tmp);
}

// dst = base + index * 8 (Set entry stride is 8 bytes). `tmp` and `dst` must
// not alias `base` or `index`.
void emitSetEntryAddr(Asm& a, int dst, int base, int index, int tmp) {
    a.add(tmp, index, index);  // 2i
    a.add(tmp, tmp, tmp);      // 4i
    a.add(tmp, tmp, tmp);      // 8i
    a.add(dst, base, tmp);
}

}  // namespace

void emitNativeMapRuntime(Asm& a) {
    // =====================================================================
    // Internal helpers (not part of the public Map ABI)
    // =====================================================================

    // h_rt_map__eq(x0 = a, x1 = b, x2 = eq_fn_or_0) -> x0 = 0/1
    // eq_fn == 0 falls back to raw 64-bit slot equality.
    {
        a.bind("h_rt_map__eq");
        std::string raw = a.newLabel("meq_raw");
        a.cbz(X2, raw);
        // blr clobbers X30 (LR); callbacks preserve X19-X30, but our own LR
        // must be saved around the indirect call.
        a.stpPre(X29, X30, SP, -16);
        a.blr(X2);
        a.ldpPost(X29, X30, SP, 16);
        a.cmpi(X0, 0);
        a.cset(X0, NE);  // normalize any non-zero truthy return to 1
        a.ret();
        a.bind(raw);
        a.cmp(X0, X1);
        a.cset(X0, EQ);
        a.ret();
    }

    // h_rt_map__find(x0 = map, x1 = key, x2 = eq_fn_or_0)
    //   -> x0 = entry index (>= 0) if found, else -1.
    // Linear scan from index 0; stops at the first equal key. All traversal
    // state lives in callee-saved registers so callbacks may clobber x0-x18.
    {
        a.bind("h_rt_map__find");
        const std::vector<int> regs = {X19, X20, X21, X22, X23, X24};
        saveRegs(a, regs);
        a.mov(X19, X0);        // map
        a.mov(X20, X1);        // query key
        a.mov(X21, X2);        // eq_fn
        a.ldr(X24, X19, 0);    // len
        a.ldr(X23, X19, 16);   // entries
        a.movz(X22, 0);        // i = 0
        std::string loop = a.newLabel("mfind_loop");
        std::string next = a.newLabel("mfind_next");
        std::string notFound = a.newLabel("mfind_nf");
        a.bind(loop);
        a.cmp(X22, X24);
        a.bcond(GE, notFound);
        emitEntryAddr(a, X9, X23, X22, X10);  // X9 = &entries[i]
        a.ldr(X0, X9, 0);                     // stored key
        a.mov(X1, X20);                       // query key
        a.mov(X2, X21);                       // eq_fn
        a.bl("h_rt_map__eq");
        a.cbz(X0, next);
        a.mov(X0, X22);  // found: return index
        restoreRegs(a, regs);
        a.ret();
        a.bind(next);
        a.addi(X22, X22, 1);
        a.b(loop);
        a.bind(notFound);
        a.movImm(X0, static_cast<uint64_t>(-1));
        restoreRegs(a, regs);
        a.ret();
    }

    // h_rt_map__reserve(x0 = map, x1 = needed_cap)
    // Ensures map.cap >= needed_cap; grows entries with h_rt_realloc.
    // Growth: cap == 0 -> 4, otherwise cap * 2, repeated until >= needed.
    {
        a.bind("h_rt_map__reserve");
        const std::vector<int> regs = {X19, X20, X21, X22};
        saveRegs(a, regs);
        a.mov(X19, X0);       // map
        a.mov(X20, X1);       // needed
        a.ldr(X21, X19, 8);   // cap
        std::string done = a.newLabel("mres_done");
        std::string zero = a.newLabel("mres_zero");
        std::string loop = a.newLabel("mres_loop");
        std::string grow = a.newLabel("mres_grow");
        a.cmp(X21, X20);
        a.bcond(GE, done);
        a.cbz(X21, zero);
        a.add(X21, X21, X21);
        a.b(loop);
        a.bind(zero);
        a.movz(X21, 4);
        a.bind(loop);
        a.cmp(X21, X20);
        a.bcond(GE, grow);
        a.add(X21, X21, X21);
        a.b(loop);
        a.bind(grow);
        a.ldr(X0, X19, 16);   // old entries ptr (may be 0)
        a.mov(X22, X21);      // new cap
        a.movz(X9, 16);
        a.mul(X1, X22, X9);   // new bytes = newCap * 16
        a.bl("h_rt_realloc");
        a.str(X0, X19, 16);   // entries = new buffer
        a.str(X22, X19, 8);   // cap = newCap
        a.bind(done);
        restoreRegs(a, regs);
        a.ret();
    }

    // h_rt_map__push_entry(x0 = map, x1 = key, x2 = value)
    // Appends an entry without equality checks (caller guarantees capacity
    // demand via reserve; reserve handles growth).
    {
        a.bind("h_rt_map__push_entry");
        const std::vector<int> regs = {X19, X20, X21};
        saveRegs(a, regs);
        a.mov(X19, X0);  // map
        a.mov(X20, X1);  // key
        a.mov(X21, X2);  // value
        a.ldr(X9, X19, 0);   // len
        a.addi(X1, X9, 1);   // needed = len + 1
        a.mov(X0, X19);
        a.bl("h_rt_map__reserve");
        a.ldr(X9, X19, 0);    // len
        a.ldr(X10, X19, 16);  // entries
        emitEntryAddr(a, X11, X10, X9, X12);  // X11 = &entries[len]
        a.str(X20, X11, 0);   // key
        a.str(X21, X11, 8);   // value
        a.addi(X9, X9, 1);
        a.str(X9, X19, 0);    // len += 1
        restoreRegs(a, regs);
        a.ret();
    }

    // =====================================================================
    // Public Map API
    // =====================================================================

    // h_rt_map_new(x0 = cap_hint) -> x0 = map
    // Header: [0]=len, [8]=cap, [16]=entries, [24]=reserved.
    {
        a.bind("h_rt_map_new");
        const std::vector<int> regs = {X19, X20};
        saveRegs(a, regs);
        a.mov(X19, X0);  // cap_hint
        std::string hintOk = a.newLabel("mnew_hintok");
        std::string done = a.newLabel("mnew_done");
        a.cmpi(X19, 0);
        a.bcond(GE, hintOk);
        a.movz(X19, 0);  // negative hint: treat as 0
        a.bind(hintOk);
        // Clamp absurd hints so cap_hint * 16 cannot overflow; a surviving
        // huge hint will fail in h_rt_alloc (mmap) and panic "out of memory".
        a.movImm(X9, 0x1000000000ULL);  // 2^36 entries
        a.cmp(X19, X9);
        a.csel(X19, X19, X9, LE);
        a.movz(X0, 32);
        a.bl("h_rt_alloc");
        a.mov(X20, X0);  // map header
        a.movz(X9, 0);
        a.str(X9, X20, 0);   // len = 0
        a.str(X19, X20, 8);  // cap = cap_hint
        a.str(X9, X20, 16);  // entries = 0
        a.str(X9, X20, 24);  // reserved = 0
        a.cbz(X19, done);
        a.movz(X9, 16);
        a.mul(X0, X19, X9);  // cap_hint * 16 bytes
        a.bl("h_rt_alloc");
        a.str(X0, X20, 16);  // entries = preallocated buffer
        a.bind(done);
        a.mov(X0, X20);
        restoreRegs(a, regs);
        a.ret();
    }

    // h_rt_map_len(x0 = map) -> x0 = len
    {
        a.bind("h_rt_map_len");
        a.ldr(X0, X0, 0);
        a.ret();
    }

    // h_rt_map_clear(x0 = map)
    // len = 0; cap and entries buffer are kept for reuse.
    {
        a.bind("h_rt_map_clear");
        a.movz(X9, 0);
        a.str(X9, X0, 0);
        a.ret();
    }

    // h_rt_map_get(x0 = map, x1 = key, x2 = eq_fn)
    //   -> x0 = value (0 if not found), x1 = found(0/1)
    {
        a.bind("h_rt_map_get");
        const std::vector<int> regs = {X19, X20, X21};
        saveRegs(a, regs);
        a.mov(X19, X0);  // map
        a.mov(X20, X1);  // key
        a.mov(X21, X2);  // eq_fn
        a.mov(X0, X19);
        a.mov(X1, X20);
        a.mov(X2, X21);
        a.bl("h_rt_map__find");
        std::string notFound = a.newLabel("mget_nf");
        a.cmpi(X0, 0);
        a.bcond(LT, notFound);
        a.mov(X9, X0);        // index
        a.ldr(X10, X19, 16);  // entries
        emitEntryAddr(a, X11, X10, X9, X12);  // X11 = &entries[index]
        a.ldr(X0, X11, 8);    // value
        a.movz(X1, 1);        // found
        restoreRegs(a, regs);
        a.ret();
        a.bind(notFound);
        a.movz(X0, 0);
        a.movz(X1, 0);
        restoreRegs(a, regs);
        a.ret();
    }

    // h_rt_map_contains(x0 = map, x1 = key, x2 = eq_fn) -> x0 = 0/1
    {
        a.bind("h_rt_map_contains");
        saveRegs(a, {});
        a.bl("h_rt_map__find");
        a.cmpi(X0, 0);
        a.cset(X0, GE);  // index >= 0 -> 1; -1 -> 0
        restoreRegs(a, {});
        a.ret();
    }

    // h_rt_map_set(x0 = map, x1 = key, x2 = value, x3 = eq_fn)
    //   -> x0 = old_value, x1 = replaced(0/1)
    {
        a.bind("h_rt_map_set");
        const std::vector<int> regs = {X19, X20, X21, X22};
        saveRegs(a, regs);
        a.mov(X19, X0);  // map
        a.mov(X20, X1);  // key
        a.mov(X21, X2);  // new value
        a.mov(X22, X3);  // eq_fn
        a.mov(X0, X19);
        a.mov(X1, X20);
        a.mov(X2, X22);
        a.bl("h_rt_map__find");
        std::string notFound = a.newLabel("mset_nf");
        a.cmpi(X0, 0);
        a.bcond(LT, notFound);
        // Existing key: replace value only, keep the stored key slot.
        a.mov(X9, X0);        // index
        a.ldr(X10, X19, 16);  // entries
        emitEntryAddr(a, X11, X10, X9, X12);  // X11 = &entries[index]
        a.ldr(X0, X11, 8);    // old value
        a.str(X21, X11, 8);   // value = new value
        a.movz(X1, 1);        // replaced
        restoreRegs(a, regs);
        a.ret();
        a.bind(notFound);
        a.mov(X0, X19);
        a.mov(X1, X20);
        a.mov(X2, X21);
        a.bl("h_rt_map__push_entry");
        a.movz(X0, 0);  // no old value
        a.movz(X1, 0);  // not replaced
        restoreRegs(a, regs);
        a.ret();
    }

    // h_rt_map_remove(x0 = map, x1 = key, x2 = eq_fn)
    //   -> x0 = old_value, x1 = found(0/1)
    // Removes by moving the last entry into the hole (order not preserved).
    {
        a.bind("h_rt_map_remove");
        const std::vector<int> regs = {X19, X20, X21, X22};
        saveRegs(a, regs);
        a.mov(X19, X0);  // map
        a.mov(X20, X1);  // key
        a.mov(X21, X2);  // eq_fn
        a.mov(X0, X19);
        a.mov(X1, X20);
        a.mov(X2, X21);
        a.bl("h_rt_map__find");
        std::string notFound = a.newLabel("mrem_nf");
        std::string lastCase = a.newLabel("mrem_last");
        a.cmpi(X0, 0);
        a.bcond(LT, notFound);
        a.mov(X9, X0);        // index
        a.ldr(X10, X19, 16);  // entries
        a.ldr(X11, X19, 0);   // old len
        a.subi(X11, X11, 1);  // new len = old len - 1
        emitEntryAddr(a, X12, X10, X9, X13);  // X12 = &entries[index]
        a.ldr(X13, X12, 8);                   // old value to return
        a.cmp(X9, X11);
        a.bcond(EQ, lastCase);  // removing the last entry: no move needed
        emitEntryAddr(a, X14, X10, X11, X15);  // X14 = &entries[newLen] (last)
        a.ldr(X15, X14, 0);                    // last key
        a.ldr(X16, X14, 8);                    // last value
        a.str(X15, X12, 0);
        a.str(X16, X12, 8);
        a.bind(lastCase);
        a.str(X11, X19, 0);  // len = new len
        a.mov(X0, X13);      // old value
        a.movz(X1, 1);       // found
        restoreRegs(a, regs);
        a.ret();
        a.bind(notFound);
        a.movz(X0, 0);
        a.movz(X1, 0);
        restoreRegs(a, regs);
        a.ret();
    }

    // h_rt_map_keys(x0 = map, x1 = clone_key_fn_or_0) -> x0 = Array
    // h_rt_map_values(x0 = map, x1 = clone_val_fn_or_0) -> x0 = Array
    // Both build a new Array with capacity == len and push each slot in
    // storage order, optionally through the clone callback.
    for (int which = 0; which < 2; ++which) {
        const bool isKeys = (which == 0);
        const std::string fnName = isKeys ? "h_rt_map_keys" : "h_rt_map_values";
        const std::string pfx = isKeys ? "mkeys" : "mvals";
        const uint32_t fieldOff = isKeys ? 0u : 8u;
        a.bind(fnName);
        const std::vector<int> regs = {X19, X20, X21, X22, X23};
        saveRegs(a, regs);
        a.mov(X19, X0);       // map
        a.mov(X20, X1);       // clone_fn (0 = identity)
        a.ldr(X23, X19, 0);   // len snapshot
        a.mov(X0, X23);       // capacity = len (no push-time growth needed)
        a.bl("h_rt_arr_new");
        a.mov(X21, X0);       // result array
        a.movz(X22, 0);       // i = 0
        std::string loop = a.newLabel(pfx + "_loop");
        std::string done = a.newLabel(pfx + "_done");
        std::string haveVal = a.newLabel(pfx + "_haveval");
        a.bind(loop);
        a.cmp(X22, X23);
        a.bcond(GE, done);
        a.ldr(X10, X19, 16);  // entries
        emitEntryAddr(a, X11, X10, X22, X12);  // X11 = &entries[i]
        a.ldr(X0, X11, fieldOff);              // key or value slot
        a.cbz(X20, haveVal);                   // clone_fn == 0: identity
        a.blr(X20);                            // x0 = cloned slot
        a.bind(haveVal);
        a.mov(X1, X0);
        a.mov(X0, X21);
        a.bl("h_rt_arr_push");  // returns (possibly grown) array
        a.mov(X21, X0);
        a.addi(X22, X22, 1);
        a.b(loop);
        a.bind(done);
        a.mov(X0, X21);
        restoreRegs(a, regs);
        a.ret();
    }

    // h_rt_map_clone(x0 = map, x1 = eq_fn, x2 = clone_key_fn, x3 = clone_val_fn)
    //   -> x0 = new map
    // Deep copy: new map with capacity len; each key/value is cloned when the
    // respective clone_fn is non-zero. Entries are appended directly because
    // the source map's keys are unique by construction (eq_fn is unused).
    {
        a.bind("h_rt_map_clone");
        const std::vector<int> regs = {X19, X20, X21, X22, X23, X24, X25};
        saveRegs(a, regs);
        a.mov(X19, X0);       // source map (x1 = eq_fn accepted, unused)
        a.mov(X20, X2);       // clone_key_fn
        a.mov(X21, X3);       // clone_val_fn
        a.ldr(X22, X19, 0);   // len
        a.mov(X0, X22);
        a.bl("h_rt_map_new");  // preallocates len entry slots
        a.mov(X23, X0);        // destination map
        a.movz(X24, 0);        // i = 0
        std::string loop = a.newLabel("mclone_loop");
        std::string done = a.newLabel("mclone_done");
        std::string keyRaw = a.newLabel("mclone_keyraw");
        std::string keyDone = a.newLabel("mclone_keydone");
        std::string valRaw = a.newLabel("mclone_valraw");
        std::string valDone = a.newLabel("mclone_valdone");
        a.bind(loop);
        a.cmp(X24, X22);
        a.bcond(GE, done);
        // --- clone key ---
        a.ldr(X10, X19, 16);
        emitEntryAddr(a, X11, X10, X24, X12);  // X11 = &src.entries[i]
        a.ldr(X0, X11, 0);                     // source key
        a.cbz(X20, keyRaw);
        a.blr(X20);  // x0 = cloned key
        a.b(keyDone);
        a.bind(keyRaw);
        // clone_fn == 0: x0 still holds source key (identity)
        a.bind(keyDone);
        a.mov(X25, X0);  // new key (callee-saved across value callback)
        // --- clone value --- (entries ptr may be stale after callback: reload)
        a.ldr(X10, X19, 16);
        emitEntryAddr(a, X11, X10, X24, X12);
        a.ldr(X0, X11, 8);  // source value
        a.cbz(X21, valRaw);
        a.blr(X21);  // x0 = cloned value
        a.b(valDone);
        a.bind(valRaw);
        // clone_fn == 0: x0 still holds source value (identity)
        a.bind(valDone);
        a.mov(X2, X0);   // new value
        a.mov(X1, X25);  // new key
        a.mov(X0, X23);  // destination map
        a.bl("h_rt_map__push_entry");
        a.addi(X24, X24, 1);
        a.b(loop);
        a.bind(done);
        a.mov(X0, X23);
        restoreRegs(a, regs);
        a.ret();
    }
}

void emitNativeSetRuntime(Asm& a) {
    // =====================================================================
    // Internal helpers (not part of the public Set ABI)
    // =====================================================================

    // h_rt_set__find(x0 = set, x1 = value, x2 = eq_fn)
    //   -> x0 = entry index (>= 0) if found, else -1.
    // Linear scan from index 0; stops at the first equal element. All
    // traversal state lives in callee-saved registers so callbacks may
    // clobber x0-x18.
    {
        a.bind("h_rt_set__find");
        const std::vector<int> regs = {X19, X20, X21, X22, X23, X24};
        saveRegs(a, regs);
        a.mov(X19, X0);       // set
        a.mov(X20, X1);       // query value
        a.mov(X21, X2);       // eq_fn
        a.ldr(X24, X19, 0);   // len
        a.ldr(X23, X19, 16);  // entries
        a.movz(X22, 0);       // i = 0
        std::string loop = a.newLabel("sfind_loop");
        std::string next = a.newLabel("sfind_next");
        std::string notFound = a.newLabel("sfind_nf");
        a.bind(loop);
        a.cmp(X22, X24);
        a.bcond(GE, notFound);
        emitSetEntryAddr(a, X9, X23, X22, X10);  // X9 = &entries[i]
        a.ldr(X0, X9, 0);                        // stored value
        a.mov(X1, X20);                          // query value
        a.mov(X2, X21);                          // eq_fn
        a.bl("h_rt_map__eq");
        a.cbz(X0, next);
        a.mov(X0, X22);  // found: return index
        restoreRegs(a, regs);
        a.ret();
        a.bind(next);
        a.addi(X22, X22, 1);
        a.b(loop);
        a.bind(notFound);
        a.movImm(X0, static_cast<uint64_t>(-1));
        restoreRegs(a, regs);
        a.ret();
    }

    // h_rt_set__reserve(x0 = set, x1 = needed_cap)
    // Ensures set.cap >= needed_cap; grows entries with h_rt_realloc.
    // Growth: cap == 0 -> 4, otherwise cap * 2, repeated until >= needed.
    {
        a.bind("h_rt_set__reserve");
        const std::vector<int> regs = {X19, X20, X21, X22};
        saveRegs(a, regs);
        a.mov(X19, X0);       // set
        a.mov(X20, X1);       // needed
        a.ldr(X21, X19, 8);   // cap
        std::string done = a.newLabel("sres_done");
        std::string zero = a.newLabel("sres_zero");
        std::string loop = a.newLabel("sres_loop");
        std::string grow = a.newLabel("sres_grow");
        a.cmp(X21, X20);
        a.bcond(GE, done);
        a.cbz(X21, zero);
        a.add(X21, X21, X21);
        a.b(loop);
        a.bind(zero);
        a.movz(X21, 4);
        a.bind(loop);
        a.cmp(X21, X20);
        a.bcond(GE, grow);
        a.add(X21, X21, X21);
        a.b(loop);
        a.bind(grow);
        a.ldr(X0, X19, 16);   // old entries ptr (may be 0)
        a.mov(X22, X21);      // new cap
        a.movImm(X9, 8);
        a.mul(X1, X22, X9);   // new bytes = newCap * 8
        a.bl("h_rt_realloc");
        a.str(X0, X19, 16);   // entries = new buffer
        a.str(X22, X19, 8);   // cap = newCap
        a.bind(done);
        restoreRegs(a, regs);
        a.ret();
    }

    // h_rt_set__push_entry(x0 = set, x1 = value)
    // Appends an entry without equality checks (caller guarantees capacity
    // demand via reserve; reserve handles growth).
    {
        a.bind("h_rt_set__push_entry");
        const std::vector<int> regs = {X19, X20};
        saveRegs(a, regs);
        a.mov(X19, X0);  // set
        a.mov(X20, X1);  // value
        a.ldr(X9, X19, 0);   // len
        a.addi(X1, X9, 1);   // needed = len + 1
        a.mov(X0, X19);
        a.bl("h_rt_set__reserve");
        a.ldr(X9, X19, 0);    // len
        a.ldr(X10, X19, 16);  // entries
        emitSetEntryAddr(a, X11, X10, X9, X12);  // X11 = &entries[len]
        a.str(X20, X11, 0);   // value
        a.addi(X9, X9, 1);
        a.str(X9, X19, 0);    // len += 1
        restoreRegs(a, regs);
        a.ret();
    }

    // =====================================================================
    // Public Set API
    // =====================================================================

    // h_rt_set_new(x0 = cap_hint) -> x0 = set
    // Header: [0]=len, [8]=cap, [16]=entries, [24]=reserved.
    {
        a.bind("h_rt_set_new");
        const std::vector<int> regs = {X19, X20};
        saveRegs(a, regs);
        a.mov(X19, X0);  // cap_hint
        std::string hintOk = a.newLabel("snew_hintok");
        std::string done = a.newLabel("snew_done");
        a.cmpi(X19, 0);
        a.bcond(GE, hintOk);
        a.movz(X19, 0);  // negative hint: treat as 0
        a.bind(hintOk);
        a.movImm(X9, 0x1000000000ULL);  // 2^36 entries
        a.cmp(X19, X9);
        a.csel(X19, X19, X9, LE);
        a.movz(X0, 32);
        a.bl("h_rt_alloc");
        a.mov(X20, X0);  // set header
        a.movz(X9, 0);
        a.str(X9, X20, 0);   // len = 0
        a.str(X19, X20, 8);  // cap = cap_hint
        a.str(X9, X20, 16);  // entries = 0
        a.str(X9, X20, 24);  // reserved = 0
        a.cbz(X19, done);
        a.movImm(X9, 8);
        a.mul(X0, X19, X9);  // cap_hint * 8 bytes
        a.bl("h_rt_alloc");
        a.str(X0, X20, 16);  // entries = preallocated buffer
        a.bind(done);
        a.mov(X0, X20);
        restoreRegs(a, regs);
        a.ret();
    }

    // h_rt_set_len(x0 = set) -> x0 = len
    {
        a.bind("h_rt_set_len");
        a.ldr(X0, X0, 0);
        a.ret();
    }

    // h_rt_set_clear(x0 = set)
    // len = 0; cap and entries buffer are kept for reuse.
    {
        a.bind("h_rt_set_clear");
        a.movz(X9, 0);
        a.str(X9, X0, 0);
        a.ret();
    }

    // h_rt_set_contains(x0 = set, x1 = value, x2 = eq_fn) -> x0 = 0/1
    {
        a.bind("h_rt_set_contains");
        saveRegs(a, {});
        a.bl("h_rt_set__find");
        a.cmpi(X0, 0);
        a.cset(X0, GE);  // index >= 0 -> 1; -1 -> 0
        restoreRegs(a, {});
        a.ret();
    }

    // h_rt_set_insert(x0 = set, x1 = value, x2 = eq_fn) -> x0 = inserted(0/1)
    {
        a.bind("h_rt_set_insert");
        const std::vector<int> regs = {X19, X20, X21};
        saveRegs(a, regs);
        a.mov(X19, X0);  // set
        a.mov(X20, X1);  // value
        a.mov(X21, X2);  // eq_fn
        a.mov(X0, X19);
        a.mov(X1, X20);
        a.mov(X2, X21);
        a.bl("h_rt_set__find");
        std::string exists = a.newLabel("sins_exists");
        a.cmpi(X0, 0);
        a.bcond(GE, exists);
        a.mov(X0, X19);
        a.mov(X1, X20);
        a.bl("h_rt_set__push_entry");
        a.movz(X0, 1);  // newly inserted
        restoreRegs(a, regs);
        a.ret();
        a.bind(exists);
        a.movz(X0, 0);  // duplicate: unchanged
        restoreRegs(a, regs);
        a.ret();
    }

    // h_rt_set_remove(x0 = set, x1 = value, x2 = eq_fn) -> x0 = removed(0/1)
    // Removes the matching entry and shifts every later entry one slot left,
    // preserving insertion order.
    {
        a.bind("h_rt_set_remove");
        const std::vector<int> regs = {X19, X20, X21, X22, X23, X24, X25};
        saveRegs(a, regs);
        a.mov(X19, X0);  // set
        a.mov(X20, X1);  // value
        a.mov(X21, X2);  // eq_fn
        a.mov(X0, X19);
        a.mov(X1, X20);
        a.mov(X2, X21);
        a.bl("h_rt_set__find");
        std::string notFound = a.newLabel("srem_nf");
        std::string shift = a.newLabel("srem_shift");
        std::string done = a.newLabel("srem_done");
        a.cmpi(X0, 0);
        a.bcond(LT, notFound);
        a.mov(X22, X0);        // index to remove
        a.ldr(X23, X19, 0);    // old len
        a.ldr(X24, X19, 16);   // entries
        a.subi(X25, X23, 1);   // new len
        a.mov(X9, X22);        // i = index
        a.bind(shift);
        a.cmp(X9, X25);
        a.bcond(GE, done);
        a.addi(X11, X9, 1);                        // i + 1
        emitSetEntryAddr(a, X12, X24, X11, X10);   // &entries[i + 1]
        a.ldr(X13, X12, 0);
        emitSetEntryAddr(a, X14, X24, X9, X10);    // &entries[i]
        a.str(X13, X14, 0);
        a.addi(X9, X9, 1);
        a.b(shift);
        a.bind(done);
        a.str(X25, X19, 0);  // len = new len
        a.movz(X0, 1);       // removed
        restoreRegs(a, regs);
        a.ret();
        a.bind(notFound);
        a.movz(X0, 0);
        restoreRegs(a, regs);
        a.ret();
    }

    // h_rt_set_values(x0 = set, x1 = clone_fn_or_0) -> x0 = ordinary Array
    // Builds a new Array with capacity == len and pushes each element in
    // insertion order, optionally through the clone callback.
    {
        a.bind("h_rt_set_values");
        const std::vector<int> regs = {X19, X20, X21, X22, X23};
        saveRegs(a, regs);
        a.mov(X19, X0);       // set
        a.mov(X20, X1);       // clone_fn (0 = identity)
        a.ldr(X23, X19, 0);   // len snapshot
        a.mov(X0, X23);       // capacity = len
        a.bl("h_rt_arr_new");
        a.mov(X21, X0);       // result array
        a.movz(X22, 0);       // i = 0
        std::string loop = a.newLabel("svals_loop");
        std::string done = a.newLabel("svals_done");
        std::string haveVal = a.newLabel("svals_haveval");
        a.bind(loop);
        a.cmp(X22, X23);
        a.bcond(GE, done);
        a.ldr(X10, X19, 16);  // entries
        emitSetEntryAddr(a, X11, X10, X22, X12);  // X11 = &entries[i]
        a.ldr(X0, X11, 0);                        // element slot
        a.cbz(X20, haveVal);                      // clone_fn == 0: identity
        a.blr(X20);                               // x0 = cloned slot
        a.bind(haveVal);
        a.mov(X1, X0);
        a.mov(X0, X21);
        a.bl("h_rt_arr_push");  // returns (possibly grown) array
        a.mov(X21, X0);
        a.addi(X22, X22, 1);
        a.b(loop);
        a.bind(done);
        a.mov(X0, X21);
        restoreRegs(a, regs);
        a.ret();
    }

    // h_rt_set_clone(x0 = set, x1 = clone_fn_or_0) -> x0 = new set
    // Deep copy: new set with capacity len; each element is cloned when
    // clone_fn is non-zero. Entries are appended directly because the source
    // set's elements are unique by construction; insertion order is kept.
    {
        a.bind("h_rt_set_clone");
        const std::vector<int> regs = {X19, X20, X21, X22, X23};
        saveRegs(a, regs);
        a.mov(X19, X0);       // source set
        a.mov(X20, X1);       // clone_fn
        a.ldr(X21, X19, 0);   // len
        a.mov(X0, X21);
        a.bl("h_rt_set_new");  // preallocates len entry slots
        a.mov(X22, X0);        // destination set
        a.movz(X23, 0);        // i = 0
        std::string loop = a.newLabel("sclone_loop");
        std::string done = a.newLabel("sclone_done");
        std::string raw = a.newLabel("sclone_raw");
        a.bind(loop);
        a.cmp(X23, X21);
        a.bcond(GE, done);
        a.ldr(X10, X19, 16);
        emitSetEntryAddr(a, X11, X10, X23, X12);  // X11 = &src.entries[i]
        a.ldr(X0, X11, 0);                        // source element
        a.cbz(X20, raw);
        a.blr(X20);  // x0 = cloned element
        a.bind(raw);
        a.mov(X1, X0);
        a.mov(X0, X22);
        a.bl("h_rt_set__push_entry");
        a.addi(X23, X23, 1);
        a.b(loop);
        a.bind(done);
        a.mov(X0, X22);
        restoreRegs(a, regs);
        a.ret();
    }
}
