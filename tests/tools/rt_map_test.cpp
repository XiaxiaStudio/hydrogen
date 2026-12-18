// rt_map_test.cpp -- standalone self-test for the native Map runtime
// (src/native_rt_map.{hpp,cpp}).
//
// This program assembles a native AArch64 ELF that contains:
//   * emitNativeRuntime()   (existing runtime: alloc, print, str_eq, array...)
//   * emitNativeMapRuntime() (the module under test)
//   * test callbacks (eq / clone / str helpers) and a hand-written `_start`
//     that exercises every h_rt_map_* label,
// then writes the ELF to /tmp, runs it natively, captures stdout and compares
// it byte-for-byte with the expected trace built alongside the emitted code.
//
// Build & run (from the repository root):
//   g++ -std=gnu++20 -O1 -Isrc tests/tools/rt_map_test.cpp src/native_rt_map.cpp
//       src/native_runtime.cpp src/arm64.cpp -o /tmp/rt_map_test && /tmp/rt_map_test
//
// Coverage:
//   * Int keys: new/len/contains/get/set (append + overwrite with old_value &
//     replaced)/remove (first/middle/last/missing, old value 0 with found=1),
//     growth across 150 entries (0 -> 4 -> 8 -> ... -> 256), clear & reuse
//     (including removing the only entry), keys/values arrays, clone
//     independence, capacity hints, eq_fn == 0 raw equality fallback, eq
//     callback call counting.
//   * String keys: content-based equality via h_rt_str_eq (fresh literal
//     objects for queries), overwrite returning old pointer + retaining the
//     originally stored key slot, remove returning old pointers, keys and
//     values multisets (clone & identity), fresh deep-cloned strings with
//     pointer independence, deep clone independence in both directions,
//     shallow clone (clone_fn == 0) sharing value pointers but not entries.
//   * ABI: x19-x28 and SP preserved across every public Map label, with
//     eq/clone callbacks active.

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "arm64.hpp"
#include "native_rt_map.hpp"
#include "native_runtime.hpp"

using namespace a64;

namespace {

// ---------------------------------------------------------------------------
// Small stack frame helpers for the test callbacks (same convention as the
// runtime: preserve x19-x30 and SP, 16-byte aligned stack).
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

// ---------------------------------------------------------------------------
// Test callbacks and helper subroutines (raw code addresses used as eq_fn /
// clone_fn or called directly from the test code).
// ---------------------------------------------------------------------------
void emitCallbacks(Asm& a) {
    // test_eq_int(x0, x1) -> x0 = (x0 == x1)
    a.bind("test_eq_int");
    a.cmp(X0, X1);
    a.cset(X0, EQ);
    a.ret();

    // test_eq_int_count(x0, x1): counts invocations in g_eq_calls, then eq.
    a.bind("test_eq_int_count");
    a.movAbs(X9, "g_eq_calls");
    a.ldr(X10, X9, 0);
    a.addi(X10, X10, 1);
    a.str(X10, X9, 0);
    a.cmp(X0, X1);
    a.cset(X0, EQ);
    a.ret();

    // test_clone_int(x0) -> x0 (identity clone callback)
    a.bind("test_clone_int");
    a.ret();

    // test_ptr_eq(x0, x1) -> x0 = (x0 == x1)
    a.bind("test_ptr_eq");
    a.cmp(X0, X1);
    a.cset(X0, EQ);
    a.ret();

    // test_clone_str(x0 = H String) -> newly allocated String copy (content
    // equal, different pointer, length header + trailing NUL).
    {
        a.bind("test_clone_str");
        saveRegs(a, {X19, X20, X21});
        a.mov(X19, X0);         // source string
        a.ldur(X20, X19, -8);   // len
        a.addi(X0, X20, 9);     // 8-byte len header + len bytes + NUL
        a.bl("h_rt_alloc");
        a.mov(X21, X0);         // new base
        a.str(X20, X21, 0);     // len header
        a.movz(X9, 0);          // i
        a.addi(X10, X21, 8);    // dst bytes
        std::string loop = a.newLabel("tclone_loop");
        std::string done = a.newLabel("tclone_done");
        a.bind(loop);
        a.cmp(X9, X20);
        a.bcond(GE, done);
        a.add(X11, X19, X9);
        a.ldrb(X12, X11, 0);
        a.add(X13, X10, X9);
        a.strb(X12, X13, 0);
        a.addi(X9, X9, 1);
        a.b(loop);
        a.bind(done);
        a.add(X13, X10, X20);
        a.movz(X14, 0);
        a.strb(X14, X13, 0);    // NUL terminator
        a.addi(X0, X21, 8);
        restoreRegs(a, {X19, X20, X21});
        a.ret();
    }

    // test_find_str(x0 = Array of Strings, x1 = needle String)
    //   -> x0 = index of first element with equal content, or -1.
    {
        a.bind("test_find_str");
        saveRegs(a, {X19, X20, X21, X22});
        a.mov(X19, X0);       // array
        a.mov(X20, X1);       // needle
        a.ldr(X21, X19, 0);   // len
        a.movz(X22, 0);       // i
        std::string loop = a.newLabel("tfind_loop");
        std::string next = a.newLabel("tfind_next");
        std::string nf = a.newLabel("tfind_nf");
        a.bind(loop);
        a.cmp(X22, X21);
        a.bcond(GE, nf);
        a.addi(X9, X19, 16);
        a.ldrReg(X0, X9, X22);
        a.mov(X1, X20);
        a.bl("h_rt_str_eq");
        a.cbz(X0, next);
        a.mov(X0, X22);
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
        a.bind(next);
        a.addi(X22, X22, 1);
        a.b(loop);
        a.bind(nf);
        a.movImm(X0, static_cast<uint64_t>(-1));
        restoreRegs(a, {X19, X20, X21, X22});
        a.ret();
    }

    // test_count_str(x0 = Array of Strings, x1 = needle String) -> count
    {
        a.bind("test_count_str");
        saveRegs(a, {X19, X20, X21, X22, X23});
        a.mov(X19, X0);       // array
        a.mov(X20, X1);       // needle
        a.ldr(X21, X19, 0);   // len
        a.movz(X22, 0);       // i
        a.movz(X23, 0);       // count
        std::string loop = a.newLabel("tcount_loop");
        std::string next = a.newLabel("tcount_next");
        std::string done = a.newLabel("tcount_done");
        a.bind(loop);
        a.cmp(X22, X21);
        a.bcond(GE, done);
        a.addi(X9, X19, 16);
        a.ldrReg(X0, X9, X22);
        a.mov(X1, X20);
        a.bl("h_rt_str_eq");
        a.cbz(X0, next);
        a.addi(X23, X23, 1);
        a.bind(next);
        a.addi(X22, X22, 1);
        a.b(loop);
        a.bind(done);
        a.mov(X0, X23);
        restoreRegs(a, {X19, X20, X21, X22, X23});
        a.ret();
    }
}

// test_abi_check(): loads sentinels into x19-x28, calls every public Map
// label (with eq/clone callbacks active), then returns the number of
// callee-saved registers (plus SP) that were clobbered (0 expected).
void emitAbiCheck(Asm& a) {
    const int regs[10] = {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28};
    const uint64_t sent[10] = {0x5A01, 0x5A02, 0x5A03, 0x5A04, 0x5A05,
                               0x5A06, 0x5A07, 0x5A08, 0x5A09, 0x5A0A};
    a.bind("test_abi_check");
    saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.addi(X10, SP, 0);  // copy SP (ADD imm with Rn=31 is SP)
    a.movAbs(X9, "g_sp_before");
    a.str(X10, X9, 0);
    for (int i = 0; i < 10; ++i) a.movImm(regs[i], sent[i]);

    auto loadAbiMap = [&](int reg) {
        a.movAbs(reg, "g_abi_map");
        a.ldr(reg, reg, 0);
    };
    auto eqInt = [&](int reg) { a.movAbs(reg, "test_eq_int"); };
    auto cloneInt = [&](int reg) { a.movAbs(reg, "test_clone_int"); };

    // h_rt_map_len
    loadAbiMap(X0);
    a.bl("h_rt_map_len");
    // h_rt_map_contains(1)
    loadAbiMap(X0);
    a.movImm(X1, 1);
    eqInt(X2);
    a.bl("h_rt_map_contains");
    // h_rt_map_get(1)
    loadAbiMap(X0);
    a.movImm(X1, 1);
    eqInt(X2);
    a.bl("h_rt_map_get");
    // h_rt_map_set(1, 111) -- overwrite
    loadAbiMap(X0);
    a.movImm(X1, 1);
    a.movImm(X2, 111);
    eqInt(X3);
    a.bl("h_rt_map_set");
    // h_rt_map_set(3, 33) -- append
    loadAbiMap(X0);
    a.movImm(X1, 3);
    a.movImm(X2, 33);
    eqInt(X3);
    a.bl("h_rt_map_set");
    // h_rt_map_remove(3)
    loadAbiMap(X0);
    a.movImm(X1, 3);
    eqInt(X2);
    a.bl("h_rt_map_remove");
    // h_rt_map_keys
    loadAbiMap(X0);
    cloneInt(X1);
    a.bl("h_rt_map_keys");
    // h_rt_map_values
    loadAbiMap(X0);
    cloneInt(X1);
    a.bl("h_rt_map_values");
    // h_rt_map_clone
    loadAbiMap(X0);
    eqInt(X1);
    cloneInt(X2);
    cloneInt(X3);
    a.bl("h_rt_map_clone");
    // h_rt_map_clear + len
    loadAbiMap(X0);
    a.bl("h_rt_map_clear");
    loadAbiMap(X0);
    a.bl("h_rt_map_len");
    // h_rt_map_new
    a.movImm(X0, 4);
    a.bl("h_rt_map_new");

    // Check SP.
    a.addi(X10, SP, 0);
    a.movAbs(X9, "g_sp_before");
    a.ldr(X11, X9, 0);
    a.cmp(X10, X11);
    std::string spOk = a.newLabel("abi_spok");
    std::string spDone = a.newLabel("abi_spdone");
    a.bcond(EQ, spOk);
    a.movz(X12, 1);
    a.b(spDone);
    a.bind(spOk);
    a.movz(X12, 0);
    a.bind(spDone);
    // Check sentinels; X12 accumulates mismatches, X10 is scratch.
    for (int i = 0; i < 10; ++i) {
        std::string ok = a.newLabel("abi_ok");
        a.movImm(X10, sent[i]);
        a.cmp(regs[i], X10);
        a.bcond(EQ, ok);
        a.addi(X12, X12, 1);
        a.bind(ok);
    }
    a.mov(X0, X12);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.ret();
}

// ---------------------------------------------------------------------------
// Test DSL: emits calls/checks and builds the expected stdout trace.
// All temporaries used across calls live in globals (g_*), so the emitted
// test code never relies on x0-x18 surviving a runtime/callback call.
// ---------------------------------------------------------------------------
struct TB {
    Asm& a;
    std::string expected;

    explicit TB(Asm& asm_) : a(asm_) {}

    // ---- memory helpers ---------------------------------------------------
    void storeGlobal(const std::string& g, int reg) {
        a.movAbs(X9, g);
        a.str(reg, X9, 0);
    }
    void loadGlobal(int reg, const std::string& g) {
        a.movAbs(X9, g);
        a.ldr(reg, X9, 0);
    }
    void zeroGlobal(const std::string& g) {
        a.movz(X9, 0);
        a.movAbs(X10, g);
        a.str(X9, X10, 0);
    }
    void loadMap(int reg, const std::string& g) {
        a.movAbs(reg, g);
        a.ldr(reg, reg, 0);
    }
    void loadStr(int reg, const std::string& lbl) {
        a.movAbs(reg, lbl);
        a.addi(reg, reg, 8);
    }
    void setEqOrClone(int reg, const std::string& fn) {
        if (fn.empty()) a.movz(reg, 0);
        else a.movAbs(reg, fn);
    }
    void saveR() {
        storeGlobal("g_r0", X0);
        storeGlobal("g_r1", X1);
    }

    // ---- output / assertions ---------------------------------------------
    void printLit(const std::string& s) {
        std::string lbl = a.addString(s);
        a.movAbs(X0, lbl);
        a.addi(X0, X0, 8);
        a.bl("h_rt_print_str");
    }
    void checkInt(const std::string& label, int reg, long long exp) {
        storeGlobal("g_tmp", reg);
        printLit(label + "=");
        loadGlobal(X0, "g_tmp");
        a.bl("h_rt_print_int");
        printLit("\n");
        expected += label + "=" + std::to_string(exp) + "\n";
    }
    void checkBool(const std::string& label, int reg, bool exp) {
        storeGlobal("g_tmp", reg);
        printLit(label + "=");
        loadGlobal(X0, "g_tmp");
        a.bl("h_rt_print_bool");
        printLit("\n");
        expected += label + "=" + (exp ? "true" : "false") + "\n";
    }
    void checkStr(const std::string& label, int reg, const std::string& exp) {
        storeGlobal("g_tmp", reg);
        printLit(label + "=");
        loadGlobal(X0, "g_tmp");
        a.bl("h_rt_print_str");
        printLit("\n");
        expected += label + "=" + exp + "\n";
    }
    void checkGlobalInt(const std::string& label, const std::string& g, long long exp) {
        loadGlobal(X10, g);
        checkInt(label, X10, exp);
    }
    void checkGlobalBool(const std::string& label, const std::string& g, bool exp) {
        loadGlobal(X10, g);
        checkBool(label, X10, exp);
    }
    void checkGlobalStr(const std::string& label, const std::string& g, const std::string& exp) {
        loadGlobal(X10, g);
        checkStr(label, X10, exp);
    }

    // ---- Map calls: generic -------------------------------------------------
    void mapNew(const std::string& g, long long hint) {
        a.movImm(X0, static_cast<uint64_t>(hint));
        a.bl("h_rt_map_new");
        storeGlobal(g, X0);
    }
    void mapLen(const std::string& g) {
        loadMap(X0, g);
        a.bl("h_rt_map_len");
    }
    void mapClear(const std::string& g) {
        loadMap(X0, g);
        a.bl("h_rt_map_clear");
    }
    void mapKeys(const std::string& g, const std::string& cloneFn, const std::string& outG) {
        loadMap(X0, g);
        setEqOrClone(X1, cloneFn);
        a.bl("h_rt_map_keys");
        storeGlobal(outG, X0);
    }
    void mapValues(const std::string& g, const std::string& cloneFn, const std::string& outG) {
        loadMap(X0, g);
        setEqOrClone(X1, cloneFn);
        a.bl("h_rt_map_values");
        storeGlobal(outG, X0);
    }
    void mapClone(const std::string& srcG, const std::string& eq, const std::string& ck,
                  const std::string& cv, const std::string& outG) {
        loadMap(X0, srcG);
        setEqOrClone(X1, eq);
        setEqOrClone(X2, ck);
        setEqOrClone(X3, cv);
        a.bl("h_rt_map_clone");
        storeGlobal(outG, X0);
    }

    // ---- Map calls: Int keys ------------------------------------------------
    void mapSetInt(const std::string& g, long long k, long long v, const std::string& eq) {
        loadMap(X0, g);
        a.movImm(X1, static_cast<uint64_t>(k));
        a.movImm(X2, static_cast<uint64_t>(v));
        setEqOrClone(X3, eq);
        a.bl("h_rt_map_set");
    }
    void mapGetInt(const std::string& g, long long k, const std::string& eq) {
        loadMap(X0, g);
        a.movImm(X1, static_cast<uint64_t>(k));
        setEqOrClone(X2, eq);
        a.bl("h_rt_map_get");
    }
    void mapContainsInt(const std::string& g, long long k, const std::string& eq) {
        loadMap(X0, g);
        a.movImm(X1, static_cast<uint64_t>(k));
        setEqOrClone(X2, eq);
        a.bl("h_rt_map_contains");
    }
    void mapRemoveInt(const std::string& g, long long k, const std::string& eq) {
        loadMap(X0, g);
        a.movImm(X1, static_cast<uint64_t>(k));
        setEqOrClone(X2, eq);
        a.bl("h_rt_map_remove");
    }

    // ---- Map calls: String keys (labels are string objects) -----------------
    void mapSetStr(const std::string& g, const std::string& keyLbl, const std::string& valLbl,
                   const std::string& eq) {
        loadMap(X0, g);
        loadStr(X1, keyLbl);
        loadStr(X2, valLbl);
        setEqOrClone(X3, eq);
        a.bl("h_rt_map_set");
    }
    void mapGetStr(const std::string& g, const std::string& keyLbl, const std::string& eq) {
        loadMap(X0, g);
        loadStr(X1, keyLbl);
        setEqOrClone(X2, eq);
        a.bl("h_rt_map_get");
    }
    void mapContainsStr(const std::string& g, const std::string& keyLbl, const std::string& eq) {
        loadMap(X0, g);
        loadStr(X1, keyLbl);
        setEqOrClone(X2, eq);
        a.bl("h_rt_map_contains");
    }
    void mapRemoveStr(const std::string& g, const std::string& keyLbl, const std::string& eq) {
        loadMap(X0, g);
        loadStr(X1, keyLbl);
        setEqOrClone(X2, eq);
        a.bl("h_rt_map_remove");
    }
    void mapGetStrPtr(const std::string& g, const std::string& ptrG, const std::string& eq) {
        loadMap(X0, g);
        loadGlobal(X1, ptrG);
        setEqOrClone(X2, eq);
        a.bl("h_rt_map_get");
    }

    // ---- checks on results / arrays / strings -------------------------------
    void accumResults() {  // g_acc += g_r0 + g_r1
        saveR();
        loadGlobal(X10, "g_r0");
        loadGlobal(X11, "g_r1");
        loadGlobal(X12, "g_acc");
        a.add(X12, X12, X10);
        a.add(X12, X12, X11);
        storeGlobal("g_acc", X12);
    }
    void accumBadGet(long long expVal) {  // assumes x0=val, x1=found
        a.movImm(X10, static_cast<uint64_t>(expVal));
        a.cmp(X0, X10);
        a.cset(X11, NE);
        a.movAbs(X9, "g_bad");
        a.ldr(X12, X9, 0);
        a.add(X12, X12, X11);
        a.str(X12, X9, 0);
        a.cmpi(X1, 1);
        a.cset(X11, NE);
        a.movAbs(X9, "g_bad");
        a.ldr(X12, X9, 0);
        a.add(X12, X12, X11);
        a.str(X12, X9, 0);
    }
    void checkArrLen(const std::string& label, const std::string& arrG, long long exp) {
        loadGlobal(X10, arrG);
        a.ldr(X10, X10, 0);
        checkInt(label, X10, exp);
    }
    void sortArr(const std::string& arrG) {
        loadGlobal(X0, arrG);
        a.bl("h_rt_arr_sort_int");
    }
    void checkArrElemInt(const std::string& label, const std::string& arrG, int idx,
                         long long exp) {
        loadGlobal(X10, arrG);
        a.addi(X11, X10, 16);
        a.movz(X12, static_cast<uint16_t>(idx));
        a.ldrReg(X13, X11, X12);
        checkInt(label, X13, exp);
    }
    void checkArrCountStr(const std::string& label, const std::string& arrG,
                          const std::string& needleLbl, long long exp) {
        loadGlobal(X0, arrG);
        loadStr(X1, needleLbl);
        a.bl("test_count_str");
        checkInt(label, X0, exp);
    }
    void loadElemAtIdx(const std::string& arrG, int dst) {
        loadGlobal(X10, arrG);
        a.addi(X11, X10, 16);
        loadGlobal(X12, "g_idx");
        a.ldrReg(dst, X11, X12);
    }
    void checkFindFound(const std::string& label, const std::string& arrG,
                        const std::string& needleLbl, bool exp) {
        loadGlobal(X0, arrG);
        loadStr(X1, needleLbl);
        a.bl("test_find_str");
        a.cmpi(X0, 0);
        a.cset(X0, GE);
        checkBool(label, X0, exp);
    }
    void checkPtrEq(const std::string& label, const std::string& g1, const std::string& g2,
                    bool exp) {
        loadGlobal(X0, g1);
        loadGlobal(X1, g2);
        a.bl("test_ptr_eq");
        checkBool(label, X0, exp);
    }
    void checkRegPtrEqStr(const std::string& label, int reg, const std::string& strLbl, bool exp) {
        storeGlobal("g_tmp", reg);
        loadGlobal(X0, "g_tmp");
        loadStr(X1, strLbl);
        a.bl("test_ptr_eq");
        checkBool(label, X0, exp);
    }
    void checkRegStrEqStr(const std::string& label, int reg, const std::string& strLbl, bool exp) {
        storeGlobal("g_tmp", reg);
        loadGlobal(X0, "g_tmp");
        loadStr(X1, strLbl);
        a.bl("h_rt_str_eq");
        checkBool(label, X0, exp);
    }
    void checkGlobalStrEq(const std::string& label, const std::string& g,
                          const std::string& strLbl, bool exp) {
        loadGlobal(X0, g);
        loadStr(X1, strLbl);
        a.bl("h_rt_str_eq");
        checkBool(label, X0, exp);
    }
    void checkGlobalPtrEqStr(const std::string& label, const std::string& g,
                             const std::string& strLbl, bool exp) {
        loadGlobal(X0, g);
        loadStr(X1, strLbl);
        a.bl("test_ptr_eq");
        checkBool(label, X0, exp);
    }
    // Multiset check for a fresh-cloned string array element: found (by
    // content), content equal, pointer different from the original object.
    void checkClonedStr(const std::string& pfx, const std::string& arrG,
                        const std::string& origLbl) {
        loadGlobal(X0, arrG);
        loadStr(X1, origLbl);
        a.bl("test_find_str");
        storeGlobal("g_idx", X0);
        loadGlobal(X10, "g_idx");
        a.cmpi(X10, 0);
        a.cset(X10, GE);
        checkBool(pfx + ".found", X10, true);
        loadElemAtIdx(arrG, X0);
        checkRegStrEqStr(pfx + ".content", X0, origLbl, true);
        loadElemAtIdx(arrG, X0);
        checkRegPtrEqStr(pfx + ".same_ptr", X0, origLbl, false);
    }
};

// ---------------------------------------------------------------------------
// The test program itself (bound at `_start`).
// ---------------------------------------------------------------------------
void emitTests(TB& t) {
    Asm& a = t.a;
    const std::string EQ_INT = "test_eq_int";
    const std::string EQ_COUNT = "test_eq_int_count";
    const std::string EQ_STR = "h_rt_str_eq";
    const std::string CLONE_STR = "test_clone_str";

    a.bind("_start");

    // ===================== ABI preservation ==============================
    t.mapNew("g_abi_map", 4);
    t.mapSetInt("g_abi_map", 1, 11, EQ_INT);
    t.mapSetInt("g_abi_map", 2, 22, EQ_INT);
    a.bl("test_abi_check");
    t.storeGlobal("g_abi_mismatch", X0);
    t.checkGlobalInt("abi.preserved_mismatches", "g_abi_mismatch", 0);

    // ===================== Int basic ops =================================
    t.mapNew("g_mapA", 0);
    t.mapLen("g_mapA");
    t.checkInt("basic.new_len", X0, 0);

    t.mapContainsInt("g_mapA", 10, EQ_INT);
    t.checkBool("basic.empty_contains", X0, false);

    t.mapGetInt("g_mapA", 10, EQ_INT);
    t.saveR();
    t.checkGlobalInt("basic.missing_get_val", "g_r0", 0);
    t.checkGlobalBool("basic.missing_get_found", "g_r1", false);

    t.mapSetInt("g_mapA", 10, 100, EQ_INT);
    t.saveR();
    t.checkGlobalInt("basic.set10_old", "g_r0", 0);
    t.checkGlobalBool("basic.set10_replaced", "g_r1", false);
    t.mapLen("g_mapA");
    t.checkInt("basic.len_after_set10", X0, 1);

    t.mapSetInt("g_mapA", 20, 200, EQ_INT);
    t.saveR();
    t.checkGlobalInt("basic.set20_old", "g_r0", 0);
    t.checkGlobalBool("basic.set20_replaced", "g_r1", false);
    t.mapLen("g_mapA");
    t.checkInt("basic.len_after_set20", X0, 2);

    t.mapSetInt("g_mapA", 30, 300, EQ_INT);
    t.saveR();
    t.checkGlobalInt("basic.set30_old", "g_r0", 0);
    t.checkGlobalBool("basic.set30_replaced", "g_r1", false);
    t.mapLen("g_mapA");
    t.checkInt("basic.len_after_set30", X0, 3);

    t.mapGetInt("g_mapA", 20, EQ_INT);
    t.saveR();
    t.checkGlobalInt("basic.get20_val", "g_r0", 200);
    t.checkGlobalBool("basic.get20_found", "g_r1", true);

    t.mapContainsInt("g_mapA", 20, EQ_INT);
    t.checkBool("basic.contains20", X0, true);
    t.mapContainsInt("g_mapA", 99, EQ_INT);
    t.checkBool("basic.contains99", X0, false);

    // Overwrite: value replaced, key slot kept, old value returned.
    t.mapSetInt("g_mapA", 20, 222, EQ_INT);
    t.saveR();
    t.checkGlobalInt("basic.overwrite20_old", "g_r0", 200);
    t.checkGlobalBool("basic.overwrite20_replaced", "g_r1", true);
    t.mapLen("g_mapA");
    t.checkInt("basic.len_after_overwrite20", X0, 3);
    t.mapGetInt("g_mapA", 20, EQ_INT);
    t.saveR();
    t.checkGlobalInt("basic.get20_after_overwrite_val", "g_r0", 222);
    t.checkGlobalBool("basic.get20_after_overwrite_found", "g_r1", true);

    // ===================== Empty map: keys/values/clone ==================
    t.mapNew("g_mapA", 0);
    t.mapKeys("g_mapA", "", "g_arr");
    t.checkArrLen("empty.keys_len", "g_arr", 0);
    t.mapValues("g_mapA", CLONE_STR, "g_arr2");
    t.checkArrLen("empty.values_len", "g_arr2", 0);
    t.mapClone("g_mapA", EQ_INT, CLONE_STR, CLONE_STR, "g_cloneA");
    t.mapLen("g_cloneA");
    t.checkInt("empty.clone_len", X0, 0);
    t.mapSetInt("g_cloneA", 1, 7, EQ_INT);
    t.saveR();
    t.checkGlobalInt("empty.clone_set1_old", "g_r0", 0);
    t.checkGlobalBool("empty.clone_set1_replaced", "g_r1", false);
    t.mapLen("g_cloneA");
    t.checkInt("empty.clone_len_after_set", X0, 1);
    t.mapGetInt("g_cloneA", 1, EQ_INT);
    t.saveR();
    t.checkGlobalInt("empty.clone_get1_val", "g_r0", 7);
    t.checkGlobalBool("empty.clone_get1_found", "g_r1", true);

    // ===================== Growth: 150 entries ===========================
    t.mapNew("g_mapA", 0);
    t.zeroGlobal("g_acc");
    t.zeroGlobal("g_bad");
    for (int i = 0; i < 150; ++i) {
        t.mapSetInt("g_mapA", i * 2 + 1, i * 10, EQ_INT);
        t.accumResults();
    }
    t.checkGlobalInt("expand.set_bad_sum", "g_acc", 0);
    t.mapLen("g_mapA");
    t.checkInt("expand.len", X0, 150);
    for (int i = 0; i < 150; ++i) {
        t.mapGetInt("g_mapA", i * 2 + 1, EQ_INT);
        t.accumBadGet(i * 10);
    }
    t.checkGlobalInt("expand.get_bad", "g_bad", 0);

    t.mapKeys("g_mapA", "", "g_arr");
    t.checkArrLen("expand.keys_len", "g_arr", 150);
    t.sortArr("g_arr");
    t.checkArrElemInt("expand.keys_sorted_0", "g_arr", 0, 1);
    t.checkArrElemInt("expand.keys_sorted_74", "g_arr", 74, 149);
    t.checkArrElemInt("expand.keys_sorted_149", "g_arr", 149, 299);
    t.mapValues("g_mapA", "", "g_arr2");
    t.checkArrLen("expand.values_len", "g_arr2", 150);
    t.sortArr("g_arr2");
    t.checkArrElemInt("expand.values_sorted_0", "g_arr2", 0, 0);
    t.checkArrElemInt("expand.values_sorted_74", "g_arr2", 74, 740);
    t.checkArrElemInt("expand.values_sorted_149", "g_arr2", 149, 1490);

    // Remove first / middle / last / value-0 / missing.
    t.mapRemoveInt("g_mapA", 149, EQ_INT);
    t.saveR();
    t.checkGlobalInt("expand.remove149_old", "g_r0", 740);
    t.checkGlobalBool("expand.remove149_found", "g_r1", true);
    t.mapLen("g_mapA");
    t.checkInt("expand.len_after_remove149", X0, 149);
    t.mapRemoveInt("g_mapA", 1, EQ_INT);  // key 1 has value 0: old=0 but found=1
    t.saveR();
    t.checkGlobalInt("expand.remove1_old", "g_r0", 0);
    t.checkGlobalBool("expand.remove1_found", "g_r1", true);
    t.mapLen("g_mapA");
    t.checkInt("expand.len_after_remove1", X0, 148);
    t.mapRemoveInt("g_mapA", 299, EQ_INT);
    t.saveR();
    t.checkGlobalInt("expand.remove299_old", "g_r0", 1490);
    t.checkGlobalBool("expand.remove299_found", "g_r1", true);
    t.mapLen("g_mapA");
    t.checkInt("expand.len_after_remove299", X0, 147);
    t.mapRemoveInt("g_mapA", 1, EQ_INT);  // already removed
    t.saveR();
    t.checkGlobalInt("expand.remove1_again_old", "g_r0", 0);
    t.checkGlobalBool("expand.remove1_again_found", "g_r1", false);
    t.mapLen("g_mapA");
    t.checkInt("expand.len_after_remove1_again", X0, 147);
    t.mapGetInt("g_mapA", 149, EQ_INT);
    t.saveR();
    t.checkGlobalInt("expand.get149_val", "g_r0", 0);
    t.checkGlobalBool("expand.get149_found", "g_r1", false);
    t.mapGetInt("g_mapA", 3, EQ_INT);
    t.saveR();
    t.checkGlobalInt("expand.get3_val", "g_r0", 10);
    t.checkGlobalBool("expand.get3_found", "g_r1", true);

    // Entry array after removals: remaining keys 3..297 (149 removed), sorted.
    t.mapKeys("g_mapA", "", "g_arr");
    t.checkArrLen("expand.keys_len_after_remove", "g_arr", 147);
    t.sortArr("g_arr");
    t.checkArrElemInt("expand.keys_after_remove_0", "g_arr", 0, 3);
    t.checkArrElemInt("expand.keys_after_remove_73", "g_arr", 73, 151);
    t.checkArrElemInt("expand.keys_after_remove_146", "g_arr", 146, 297);
    t.mapValues("g_mapA", "", "g_arr2");
    t.checkArrLen("expand.values_len_after_remove", "g_arr2", 147);
    t.sortArr("g_arr2");
    t.checkArrElemInt("expand.values_after_remove_0", "g_arr2", 0, 10);
    t.checkArrElemInt("expand.values_after_remove_73", "g_arr2", 73, 750);
    t.checkArrElemInt("expand.values_after_remove_146", "g_arr2", 146, 1480);

    // ===================== clear & reuse =================================
    t.mapClear("g_mapA");
    t.mapLen("g_mapA");
    t.checkInt("clear.len", X0, 0);
    t.mapContainsInt("g_mapA", 3, EQ_INT);
    t.checkBool("clear.contains3", X0, false);
    t.mapGetInt("g_mapA", 3, EQ_INT);
    t.saveR();
    t.checkGlobalInt("clear.get3_val", "g_r0", 0);
    t.checkGlobalBool("clear.get3_found", "g_r1", false);
    t.mapSetInt("g_mapA", 7, 70, EQ_INT);
    t.saveR();
    t.checkGlobalInt("clear.reset7_old", "g_r0", 0);
    t.checkGlobalBool("clear.reset7_replaced", "g_r1", false);
    t.mapLen("g_mapA");
    t.checkInt("clear.len_after_reset", X0, 1);
    t.mapGetInt("g_mapA", 7, EQ_INT);
    t.saveR();
    t.checkGlobalInt("clear.get7_val", "g_r0", 70);
    t.checkGlobalBool("clear.get7_found", "g_r1", true);

    // Removing the only entry (len 1 -> 0) and clearing an empty map.
    t.mapRemoveInt("g_mapA", 7, EQ_INT);
    t.saveR();
    t.checkGlobalInt("clear.remove7_old", "g_r0", 70);
    t.checkGlobalBool("clear.remove7_found", "g_r1", true);
    t.mapLen("g_mapA");
    t.checkInt("clear.len_after_remove7", X0, 0);
    t.mapGetInt("g_mapA", 7, EQ_INT);
    t.saveR();
    t.checkGlobalInt("clear.get7_after_remove_val", "g_r0", 0);
    t.checkGlobalBool("clear.get7_after_remove_found", "g_r1", false);
    t.mapClear("g_mapA");
    t.mapLen("g_mapA");
    t.checkInt("clear.empty_clear_len", X0, 0);

    // ===================== Int keys/values arrays ========================
    t.mapNew("g_mapB", 0);
    t.mapSetInt("g_mapB", 3, 30, EQ_INT);
    t.mapSetInt("g_mapB", 1, 10, EQ_INT);
    t.mapSetInt("g_mapB", 2, 20, EQ_INT);
    t.mapKeys("g_mapB", "", "g_arr");
    t.checkArrLen("intkv.keys_len", "g_arr", 3);
    t.sortArr("g_arr");
    t.checkArrElemInt("intkv.keys_0", "g_arr", 0, 1);
    t.checkArrElemInt("intkv.keys_1", "g_arr", 1, 2);
    t.checkArrElemInt("intkv.keys_2", "g_arr", 2, 3);
    t.mapValues("g_mapB", "", "g_arr2");
    t.checkArrLen("intkv.values_len", "g_arr2", 3);
    t.sortArr("g_arr2");
    t.checkArrElemInt("intkv.values_0", "g_arr2", 0, 10);
    t.checkArrElemInt("intkv.values_1", "g_arr2", 1, 20);
    t.checkArrElemInt("intkv.values_2", "g_arr2", 2, 30);

    // ===================== String-key map ================================
    std::string kApple = a.addString("apple");
    std::string kBanana = a.addString("banana");
    std::string kCherry = a.addString("cherry");
    std::string kDate = a.addString("date");
    std::string kElder = a.addString("elderberry");
    std::string kGrape = a.addString("grape");
    std::string kKiwi = a.addString("kiwi");
    std::string vRed = a.addString("red");
    std::string vYellow = a.addString("yellow");
    std::string vDark = a.addString("dark");
    std::string vBrown = a.addString("brown");
    std::string vGreen = a.addString("green");
    std::string vPurple = a.addString("purple");

    t.mapNew("g_mapA", 0);
    t.mapSetStr("g_mapA", kApple, vRed, EQ_STR);
    t.saveR();
    t.checkGlobalInt("str.set_apple_old", "g_r0", 0);
    t.checkGlobalBool("str.set_apple_replaced", "g_r1", false);
    t.mapSetStr("g_mapA", kBanana, vYellow, EQ_STR);
    t.saveR();
    t.checkGlobalInt("str.set_banana_old", "g_r0", 0);
    t.checkGlobalBool("str.set_banana_replaced", "g_r1", false);
    t.mapSetStr("g_mapA", kCherry, vDark, EQ_STR);
    t.saveR();
    t.checkGlobalInt("str.set_cherry_old", "g_r0", 0);
    t.checkGlobalBool("str.set_cherry_replaced", "g_r1", false);
    t.mapSetStr("g_mapA", kDate, vBrown, EQ_STR);
    t.saveR();
    t.checkGlobalInt("str.set_date_old", "g_r0", 0);
    t.checkGlobalBool("str.set_date_replaced", "g_r1", false);
    t.mapLen("g_mapA");
    t.checkInt("str.len4", X0, 4);

    // Queries use fresh string objects with equal content -> content eq.
    t.mapContainsStr("g_mapA", a.addString("banana"), EQ_STR);
    t.checkBool("str.contains_banana_fresh", X0, true);
    t.mapContainsStr("g_mapA", kGrape, EQ_STR);
    t.checkBool("str.contains_grape", X0, false);

    t.mapGetStr("g_mapA", a.addString("banana"), EQ_STR);
    t.saveR();
    t.checkGlobalStr("str.get_banana_val", "g_r0", "yellow");
    t.checkGlobalBool("str.get_banana_found", "g_r1", true);
    t.mapGetStr("g_mapA", kCherry, EQ_STR);
    t.saveR();
    t.checkGlobalStr("str.get_cherry_val", "g_r0", "dark");
    t.checkGlobalBool("str.get_cherry_found", "g_r1", true);
    t.mapGetStr("g_mapA", kGrape, EQ_STR);
    t.saveR();
    t.checkGlobalInt("str.get_grape_val", "g_r0", 0);
    t.checkGlobalBool("str.get_grape_found", "g_r1", false);
    t.mapGetStr("g_mapA", kApple, EQ_STR);
    t.saveR();
    t.checkGlobalStr("str.get_apple_val", "g_r0", "red");
    t.checkGlobalBool("str.get_apple_found", "g_r1", true);

    // Overwrite apple: old value is the vRed object, replaced=1, len stays 4.
    // Use a *fresh* "apple" string object as the query key: the stored key
    // slot must keep the original kApple object (unordered_map::insert_or_assign
    // semantics), verified below via keys(map, 0) pointer identity.
    std::string kAppleFresh = a.addString("apple");
    t.mapSetStr("g_mapA", kAppleFresh, vGreen, EQ_STR);
    t.saveR();
    t.checkGlobalBool("str.overwrite_apple_replaced", "g_r1", true);
    t.checkGlobalPtrEqStr("str.overwrite_apple_old_is_red_ptr", "g_r0", vRed, true);
    t.checkGlobalStrEq("str.overwrite_apple_old_content_red", "g_r0", vRed, true);
    t.mapLen("g_mapA");
    t.checkInt("str.len_after_overwrite", X0, 4);
    t.mapGetStr("g_mapA", a.addString("apple"), EQ_STR);
    t.saveR();
    t.checkGlobalStr("str.get_apple_after_val", "g_r0", "green");
    t.checkGlobalBool("str.get_apple_after_found", "g_r1", true);
    t.mapContainsStr("g_mapA", kApple, EQ_STR);
    t.checkBool("str.contains_apple", X0, true);
    // Stored key slot retained: keys(map, 0) yields original kApple, not fresh.
    t.mapKeys("g_mapA", "", "g_arr2");
    t.loadGlobal(X0, "g_arr2");
    t.loadStr(X1, kAppleFresh);
    a.bl("test_find_str");
    t.storeGlobal("g_idx", X0);
    t.loadElemAtIdx("g_arr2", X0);
    t.storeGlobal("g_el", X0);
    t.checkGlobalPtrEqStr("str.overwrite_apple_key_kept_orig", "g_el", kApple, true);
    t.checkGlobalPtrEqStr("str.overwrite_apple_key_same_as_fresh_ptr", "g_el", kAppleFresh,
                          false);

    // Append elderberry -> len 5.
    t.mapSetStr("g_mapA", kElder, vPurple, EQ_STR);
    t.saveR();
    t.checkGlobalInt("str.set_elderberry_old", "g_r0", 0);
    t.checkGlobalBool("str.set_elderberry_replaced", "g_r1", false);
    t.mapLen("g_mapA");
    t.checkInt("str.len5", X0, 5);

    // Remove cherry, then missing kiwi -> len 4.
    t.mapRemoveStr("g_mapA", kCherry, EQ_STR);
    t.saveR();
    t.checkGlobalBool("str.remove_cherry_found", "g_r1", true);
    t.checkGlobalPtrEqStr("str.remove_cherry_old_ptr_is_dark", "g_r0", vDark, true);
    t.checkGlobalStrEq("str.remove_cherry_old_content_dark", "g_r0", vDark, true);
    t.mapRemoveStr("g_mapA", kKiwi, EQ_STR);
    t.saveR();
    t.checkGlobalInt("str.remove_kiwi_old", "g_r0", 0);
    t.checkGlobalBool("str.remove_kiwi_found", "g_r1", false);
    t.mapLen("g_mapA");
    t.checkInt("str.len_after_removes", X0, 4);
    t.mapContainsStr("g_mapA", kCherry, EQ_STR);
    t.checkBool("str.contains_cherry_after_remove", X0, false);
    t.mapGetStr("g_mapA", kCherry, EQ_STR);
    t.saveR();
    t.checkGlobalInt("str.get_cherry_after_val", "g_r0", 0);
    t.checkGlobalBool("str.get_cherry_after_found", "g_r1", false);

    // State now: {apple->green, banana->yellow, elderberry->purple, date->brown}
    // keys with deep clone callback: multiset + fresh pointers + content.
    t.mapKeys("g_mapA", CLONE_STR, "g_arr");
    t.checkArrLen("str.keys.clone_len", "g_arr", 4);
    t.checkArrCountStr("str.keys.count_apple", "g_arr", kApple, 1);
    t.checkArrCountStr("str.keys.count_banana", "g_arr", kBanana, 1);
    t.checkArrCountStr("str.keys.count_elderberry", "g_arr", kElder, 1);
    t.checkArrCountStr("str.keys.count_date", "g_arr", kDate, 1);
    t.checkArrCountStr("str.keys.count_cherry", "g_arr", kCherry, 0);
    t.checkClonedStr("str.keys.clone_apple", "g_arr", kApple);
    t.checkClonedStr("str.keys.clone_banana", "g_arr", kBanana);
    t.checkClonedStr("str.keys.clone_elderberry", "g_arr", kElder);
    t.checkClonedStr("str.keys.clone_date", "g_arr", kDate);
    // A cloned key must still match the original map via content equality.
    t.loadGlobal(X0, "g_arr");
    t.loadStr(X1, kApple);
    a.bl("test_find_str");
    t.storeGlobal("g_idx", X0);
    t.loadElemAtIdx("g_arr", X0);
    t.storeGlobal("g_el", X0);
    t.mapGetStrPtr("g_mapA", "g_el", EQ_STR);
    t.saveR();
    t.checkGlobalBool("str.keys.clone_apple.lookup_found", "g_r1", true);
    t.checkGlobalStr("str.keys.clone_apple.lookup_val", "g_r0", "green");

    // values with deep clone callback.
    t.mapValues("g_mapA", CLONE_STR, "g_arr2");
    t.checkArrLen("str.values.clone_len", "g_arr2", 4);
    t.checkArrCountStr("str.values.count_green", "g_arr2", vGreen, 1);
    t.checkArrCountStr("str.values.count_yellow", "g_arr2", vYellow, 1);
    t.checkArrCountStr("str.values.count_purple", "g_arr2", vPurple, 1);
    t.checkArrCountStr("str.values.count_brown", "g_arr2", vBrown, 1);
    t.checkArrCountStr("str.values.count_red", "g_arr2", vRed, 0);
    t.checkArrCountStr("str.values.count_dark", "g_arr2", vDark, 0);
    t.checkClonedStr("str.values.clone_green", "g_arr2", vGreen);
    t.checkClonedStr("str.values.clone_yellow", "g_arr2", vYellow);
    t.checkClonedStr("str.values.clone_purple", "g_arr2", vPurple);
    t.checkClonedStr("str.values.clone_brown", "g_arr2", vBrown);

    // identity (clone_fn == 0): raw key/value pointers are returned as-is.
    t.mapKeys("g_mapA", "", "g_arr2");
    t.checkArrLen("str.keys.identity_len", "g_arr2", 4);
    t.loadGlobal(X0, "g_arr2");
    t.loadStr(X1, kApple);
    a.bl("test_find_str");
    t.storeGlobal("g_idx", X0);
    t.loadElemAtIdx("g_arr2", X0);
    t.checkRegPtrEqStr("str.keys.identity_apple_same_ptr", X0, kApple, true);
    t.loadGlobal(X0, "g_arr2");
    t.loadStr(X1, kDate);
    a.bl("test_find_str");
    t.storeGlobal("g_idx", X0);
    t.loadElemAtIdx("g_arr2", X0);
    t.checkRegPtrEqStr("str.keys.identity_date_same_ptr", X0, kDate, true);
    t.mapValues("g_mapA", "", "g_arr2");
    t.checkArrLen("str.values.identity_len", "g_arr2", 4);
    t.loadGlobal(X0, "g_arr2");
    t.loadStr(X1, vYellow);
    a.bl("test_find_str");
    t.storeGlobal("g_idx", X0);
    t.loadElemAtIdx("g_arr2", X0);
    t.checkRegPtrEqStr("str.values.identity_yellow_same_ptr", X0, vYellow, true);

    // ===================== Deep clone: String map ========================
    std::string kA = a.addString("a");
    std::string kB = a.addString("b");
    std::string kC = a.addString("c");
    std::string vA1 = a.addString("A1");
    std::string vB1 = a.addString("B1");
    std::string vC1 = a.addString("C1");
    t.mapNew("g_mapB", 0);
    t.mapSetStr("g_mapB", kA, vA1, EQ_STR);
    t.mapSetStr("g_mapB", kB, vB1, EQ_STR);
    t.mapSetStr("g_mapB", kC, vC1, EQ_STR);
    t.mapLen("g_mapB");
    t.checkInt("strclone.len_src", X0, 3);

    t.mapClone("g_mapB", EQ_STR, CLONE_STR, CLONE_STR, "g_cloneA");
    t.mapLen("g_cloneA");
    t.checkInt("strclone.len_clone", X0, 3);
    t.mapGetStr("g_cloneA", a.addString("a"), EQ_STR);
    t.saveR();
    t.checkGlobalStr("strclone.get_a_val", "g_r0", "A1");
    t.checkGlobalBool("strclone.get_a_found", "g_r1", true);
    t.mapGetStr("g_cloneA", a.addString("b"), EQ_STR);
    t.saveR();
    t.checkGlobalStr("strclone.get_b_val", "g_r0", "B1");
    t.checkGlobalBool("strclone.get_b_found", "g_r1", true);
    t.mapGetStr("g_cloneA", a.addString("c"), EQ_STR);
    t.saveR();
    t.checkGlobalStr("strclone.get_c_val", "g_r0", "C1");
    t.checkGlobalBool("strclone.get_c_found", "g_r1", true);

    // Value pointer independence: source "a" value vs clone "a" value.
    t.mapGetStr("g_mapB", kA, EQ_STR);
    t.storeGlobal("g_p1", X0);
    t.mapGetStr("g_cloneA", a.addString("a"), EQ_STR);
    t.storeGlobal("g_p2", X0);
    t.checkPtrEq("strclone.val_a_same_ptr", "g_p1", "g_p2", false);
    t.checkGlobalStrEq("strclone.val_a_content_equal", "g_p2", vA1, true);

    // Key pointer independence via raw keys arrays of source and clone.
    t.mapKeys("g_mapB", "", "g_arr");
    t.mapKeys("g_cloneA", "", "g_arr2");
    t.loadGlobal(X0, "g_arr");
    t.loadStr(X1, kB);
    a.bl("test_find_str");
    t.storeGlobal("g_idx", X0);
    t.loadElemAtIdx("g_arr", X0);
    t.storeGlobal("g_p1", X0);
    t.loadGlobal(X0, "g_arr2");
    t.loadStr(X1, kB);
    a.bl("test_find_str");
    t.storeGlobal("g_idx", X0);
    t.loadElemAtIdx("g_arr2", X0);
    t.storeGlobal("g_p2", X0);
    t.checkPtrEq("strclone.key_b_same_ptr", "g_p1", "g_p2", false);
    t.checkGlobalStrEq("strclone.key_b_content", "g_p2", kB, true);

    // Mutate the source; clone must be untouched.
    std::string vANew = a.addString("A_NEW");
    std::string kD = a.addString("d");
    std::string vD = a.addString("D1");
    t.mapSetStr("g_mapB", kA, vANew, EQ_STR);
    t.saveR();
    t.checkGlobalBool("strclone.orig_set_a_replaced", "g_r1", true);
    t.checkGlobalPtrEqStr("strclone.orig_set_a_old_was_vA1", "g_r0", vA1, true);
    t.mapSetStr("g_mapB", kD, vD, EQ_STR);
    t.saveR();
    t.checkGlobalInt("strclone.orig_set_d_old", "g_r0", 0);
    t.checkGlobalBool("strclone.orig_set_d_replaced", "g_r1", false);
    t.mapRemoveStr("g_mapB", kB, EQ_STR);
    t.saveR();
    t.checkGlobalBool("strclone.orig_remove_b_found", "g_r1", true);
    t.checkGlobalStrEq("strclone.orig_remove_b_old_content_b1", "g_r0", vB1, true);
    t.mapLen("g_mapB");
    t.checkInt("strclone.orig_len", X0, 3);
    t.mapLen("g_cloneA");
    t.checkInt("strclone.clone_len_unchanged", X0, 3);
    t.mapGetStr("g_cloneA", kA, EQ_STR);
    t.saveR();
    t.checkGlobalStr("strclone.clone_get_a_val", "g_r0", "A1");
    t.checkGlobalBool("strclone.clone_get_a_found", "g_r1", true);
    t.mapGetStr("g_cloneA", kB, EQ_STR);
    t.saveR();
    t.checkGlobalStr("strclone.clone_get_b_val", "g_r0", "B1");
    t.checkGlobalBool("strclone.clone_get_b_found", "g_r1", true);
    t.mapGetStr("g_cloneA", kC, EQ_STR);
    t.saveR();
    t.checkGlobalStr("strclone.clone_get_c_val", "g_r0", "C1");
    t.checkGlobalBool("strclone.clone_get_c_found", "g_r1", true);
    t.mapContainsStr("g_cloneA", kD, EQ_STR);
    t.checkBool("strclone.clone_contains_d", X0, false);
    t.mapGetStr("g_mapB", kA, EQ_STR);
    t.saveR();
    t.checkGlobalStr("strclone.orig_get_a_val", "g_r0", "A_NEW");
    t.checkGlobalBool("strclone.orig_get_a_found", "g_r1", true);
    t.mapContainsStr("g_mapB", kB, EQ_STR);
    t.checkBool("strclone.orig_contains_b", X0, false);
    t.mapContainsStr("g_mapB", kD, EQ_STR);
    t.checkBool("strclone.orig_contains_d", X0, true);

    // Mutate the clone; source must be untouched.
    std::string vCClone = a.addString("C_CLONE");
    t.mapSetStr("g_cloneA", kC, vCClone, EQ_STR);
    t.saveR();
    t.checkGlobalBool("strclone.clone_set_c_replaced", "g_r1", true);
    t.checkGlobalStrEq("strclone.clone_set_c_old_content_c1", "g_r0", vC1, true);
    t.mapRemoveStr("g_cloneA", kA, EQ_STR);
    t.saveR();
    t.checkGlobalBool("strclone.clone_remove_a_found", "g_r1", true);
    t.checkGlobalStrEq("strclone.clone_remove_a_old_content_a1", "g_r0", vA1, true);
    t.mapLen("g_cloneA");
    t.checkInt("strclone.clone_len_after", X0, 2);
    t.mapGetStr("g_cloneA", kC, EQ_STR);
    t.saveR();
    t.checkGlobalStr("strclone.clone_get_c_val", "g_r0", "C_CLONE");
    t.checkGlobalBool("strclone.clone_get_c_found", "g_r1", true);
    t.mapGetStr("g_cloneA", kB, EQ_STR);
    t.saveR();
    t.checkGlobalStr("strclone.clone_get_b_val", "g_r0", "B1");
    t.checkGlobalBool("strclone.clone_get_b_found", "g_r1", true);
    t.mapGetStr("g_mapB", kC, EQ_STR);
    t.saveR();
    t.checkGlobalStr("strclone.orig_get_c_val", "g_r0", "C1");
    t.checkGlobalBool("strclone.orig_get_c_found", "g_r1", true);
    t.mapGetStr("g_mapB", kA, EQ_STR);
    t.saveR();
    t.checkGlobalStr("strclone.orig_get_a_after_val", "g_r0", "A_NEW");
    t.checkGlobalBool("strclone.orig_get_a_after_found", "g_r1", true);
    t.mapLen("g_mapB");
    t.checkInt("strclone.orig_len_final", X0, 3);

    // ===================== Clone: Int map (identity callbacks) ===========
    t.mapNew("g_mapA", 0);
    for (int k = 1; k <= 5; ++k) t.mapSetInt("g_mapA", k, k * 10, EQ_INT);
    t.mapLen("g_mapA");
    t.checkInt("intclone.len_src", X0, 5);
    t.mapClone("g_mapA", EQ_INT, "", "", "g_cloneA");
    t.mapLen("g_cloneA");
    t.checkInt("intclone.len_clone", X0, 5);
    t.mapGetInt("g_cloneA", 1, EQ_INT);
    t.saveR();
    t.checkGlobalInt("intclone.clone_get1_val", "g_r0", 10);
    t.checkGlobalBool("intclone.clone_get1_found", "g_r1", true);
    t.mapGetInt("g_cloneA", 5, EQ_INT);
    t.saveR();
    t.checkGlobalInt("intclone.clone_get5_val", "g_r0", 50);
    t.checkGlobalBool("intclone.clone_get5_found", "g_r1", true);

    t.mapSetInt("g_mapA", 1, 111, EQ_INT);
    t.saveR();
    t.checkGlobalInt("intclone.orig_set1_old", "g_r0", 10);
    t.checkGlobalBool("intclone.orig_set1_replaced", "g_r1", true);
    t.mapRemoveInt("g_mapA", 2, EQ_INT);
    t.saveR();
    t.checkGlobalInt("intclone.orig_remove2_old", "g_r0", 20);
    t.checkGlobalBool("intclone.orig_remove2_found", "g_r1", true);
    t.mapSetInt("g_mapA", 6, 60, EQ_INT);
    t.saveR();
    t.checkGlobalInt("intclone.orig_set6_old", "g_r0", 0);
    t.checkGlobalBool("intclone.orig_set6_replaced", "g_r1", false);
    t.mapLen("g_mapA");
    t.checkInt("intclone.orig_len", X0, 5);

    t.mapLen("g_cloneA");
    t.checkInt("intclone.clone_len_unchanged", X0, 5);
    t.mapGetInt("g_cloneA", 1, EQ_INT);
    t.saveR();
    t.checkGlobalInt("intclone.clone_get1_val_unchanged", "g_r0", 10);
    t.checkGlobalBool("intclone.clone_get1_found_unchanged", "g_r1", true);
    t.mapGetInt("g_cloneA", 2, EQ_INT);
    t.saveR();
    t.checkGlobalInt("intclone.clone_get2_val", "g_r0", 20);
    t.checkGlobalBool("intclone.clone_get2_found", "g_r1", true);
    t.mapGetInt("g_cloneA", 6, EQ_INT);
    t.saveR();
    t.checkGlobalInt("intclone.clone_get6_val", "g_r0", 0);
    t.checkGlobalBool("intclone.clone_get6_found", "g_r1", false);

    t.mapSetInt("g_cloneA", 1, 99, EQ_INT);
    t.saveR();
    t.checkGlobalInt("intclone.clone_set1_old", "g_r0", 10);
    t.checkGlobalBool("intclone.clone_set1_replaced", "g_r1", true);
    t.mapRemoveInt("g_cloneA", 5, EQ_INT);
    t.saveR();
    t.checkGlobalInt("intclone.clone_remove5_old", "g_r0", 50);
    t.checkGlobalBool("intclone.clone_remove5_found", "g_r1", true);
    t.mapLen("g_cloneA");
    t.checkInt("intclone.clone_len_after", X0, 4);
    t.mapGetInt("g_mapA", 1, EQ_INT);
    t.saveR();
    t.checkGlobalInt("intclone.orig_get1_val", "g_r0", 111);
    t.checkGlobalBool("intclone.orig_get1_found", "g_r1", true);
    t.mapGetInt("g_mapA", 5, EQ_INT);
    t.saveR();
    t.checkGlobalInt("intclone.orig_get5_val", "g_r0", 50);
    t.checkGlobalBool("intclone.orig_get5_found", "g_r1", true);
    t.mapLen("g_mapA");
    t.checkInt("intclone.orig_len_final", X0, 5);

    // ===================== Shallow clone: String map =====================
    // g_mapB is {a->A_NEW, c->C1, d->D1} (len 3).
    t.mapClone("g_mapB", EQ_STR, "", "", "g_cloneA");
    t.mapLen("g_cloneA");
    t.checkInt("strshallow.len", X0, 3);
    t.mapGetStr("g_mapB", kA, EQ_STR);
    t.storeGlobal("g_p1", X0);
    t.mapGetStr("g_cloneA", kA, EQ_STR);
    t.storeGlobal("g_p2", X0);  // must store before any print call clobbers X0
    t.saveR();
    t.checkGlobalStr("strshallow.get_a_val", "g_r0", "A_NEW");
    t.checkGlobalBool("strshallow.get_a_found", "g_r1", true);
    t.checkPtrEq("strshallow.val_a_same_ptr", "g_p1", "g_p2", true);

    // Mutate source: clone keeps old entries/values.
    std::string vANew2 = a.addString("A_NEW2");
    t.mapSetStr("g_mapB", kA, vANew2, EQ_STR);
    t.saveR();
    t.checkGlobalBool("strshallow.orig_set_a_replaced", "g_r1", true);
    t.checkPtrEq("strshallow.orig_set_a_old_same_ptr", "g_r0", "g_p1", true);
    t.mapRemoveStr("g_mapB", kD, EQ_STR);
    t.saveR();
    t.checkGlobalBool("strshallow.orig_remove_d_found", "g_r1", true);
    t.mapLen("g_mapB");
    t.checkInt("strshallow.orig_len", X0, 2);
    t.mapLen("g_cloneA");
    t.checkInt("strshallow.clone_len_unchanged", X0, 3);
    t.mapGetStr("g_cloneA", kA, EQ_STR);
    t.saveR();
    t.checkGlobalStr("strshallow.clone_get_a_val", "g_r0", "A_NEW");
    t.checkGlobalBool("strshallow.clone_get_a_found", "g_r1", true);
    t.mapContainsStr("g_cloneA", kD, EQ_STR);
    t.checkBool("strshallow.clone_contains_d", X0, true);
    t.mapGetStr("g_cloneA", kC, EQ_STR);
    t.saveR();
    t.checkGlobalStr("strshallow.clone_get_c_val", "g_r0", "C1");
    t.checkGlobalBool("strshallow.clone_get_c_found", "g_r1", true);

    // Mutate shallow clone: source unaffected.
    std::string vC2 = a.addString("C2");
    t.mapSetStr("g_cloneA", kC, vC2, EQ_STR);
    t.saveR();
    t.checkGlobalBool("strshallow.clone_set_c_replaced", "g_r1", true);
    t.checkGlobalStrEq("strshallow.clone_set_c_old_content_c1", "g_r0", vC1, true);
    t.mapGetStr("g_mapB", kC, EQ_STR);
    t.saveR();
    t.checkGlobalStr("strshallow.orig_get_c_val", "g_r0", "C1");
    t.checkGlobalBool("strshallow.orig_get_c_found", "g_r1", true);

    // ===================== Capacity hints ================================
    t.mapNew("g_mapA", 8);
    t.mapLen("g_mapA");
    t.checkInt("hint.len0", X0, 0);
    for (int i = 0; i < 8; ++i) t.mapSetInt("g_mapA", i, i * 100, EQ_INT);
    t.mapLen("g_mapA");
    t.checkInt("hint.len8", X0, 8);
    t.mapGetInt("g_mapA", 0, EQ_INT);
    t.saveR();
    t.checkGlobalInt("hint.get0_val", "g_r0", 0);
    t.checkGlobalBool("hint.get0_found", "g_r1", true);
    t.mapGetInt("g_mapA", 7, EQ_INT);
    t.saveR();
    t.checkGlobalInt("hint.get7_val", "g_r0", 700);
    t.checkGlobalBool("hint.get7_found", "g_r1", true);
    t.mapSetInt("g_mapA", 8, 800, EQ_INT);  // 9th entry forces growth 8 -> 16
    t.saveR();
    t.checkGlobalInt("hint.set8_old", "g_r0", 0);
    t.checkGlobalBool("hint.set8_replaced", "g_r1", false);
    t.mapLen("g_mapA");
    t.checkInt("hint.len9", X0, 9);
    t.mapGetInt("g_mapA", 8, EQ_INT);
    t.saveR();
    t.checkGlobalInt("hint.get8_val", "g_r0", 800);
    t.checkGlobalBool("hint.get8_found", "g_r1", true);
    t.mapGetInt("g_mapA", 3, EQ_INT);
    t.saveR();
    t.checkGlobalInt("hint.get3_val", "g_r0", 300);
    t.checkGlobalBool("hint.get3_found", "g_r1", true);

    t.mapNew("g_mapB", -5);  // negative hint -> empty, no preallocation
    t.mapLen("g_mapB");
    t.checkInt("hint.neg_len0", X0, 0);
    t.mapSetInt("g_mapB", 42, 4242, EQ_INT);
    t.saveR();
    t.checkGlobalInt("hint.neg_set42_old", "g_r0", 0);
    t.checkGlobalBool("hint.neg_set42_replaced", "g_r1", false);
    t.mapLen("g_mapB");
    t.checkInt("hint.neg_len1", X0, 1);
    t.mapGetInt("g_mapB", 42, EQ_INT);
    t.saveR();
    t.checkGlobalInt("hint.neg_get42_val", "g_r0", 4242);
    t.checkGlobalBool("hint.neg_get42_found", "g_r1", true);

    // ===================== eq_fn == 0 raw equality fallback ==============
    t.mapNew("g_mapA", 0);
    t.mapSetInt("g_mapA", 5, 55, "");
    t.saveR();
    t.checkGlobalInt("eq0.set5_old", "g_r0", 0);
    t.checkGlobalBool("eq0.set5_replaced", "g_r1", false);
    t.mapSetInt("g_mapA", 9, 99, "");
    t.saveR();
    t.checkGlobalInt("eq0.set9_old", "g_r0", 0);
    t.checkGlobalBool("eq0.set9_replaced", "g_r1", false);
    t.mapGetInt("g_mapA", 5, "");
    t.saveR();
    t.checkGlobalInt("eq0.get5_val", "g_r0", 55);
    t.checkGlobalBool("eq0.get5_found", "g_r1", true);
    t.mapContainsInt("g_mapA", 9, "");
    t.checkBool("eq0.contains9", X0, true);
    t.mapContainsInt("g_mapA", 6, "");
    t.checkBool("eq0.contains6", X0, false);
    t.mapSetInt("g_mapA", 5, 555, "");
    t.saveR();
    t.checkGlobalInt("eq0.overwrite5_old", "g_r0", 55);
    t.checkGlobalBool("eq0.overwrite5_replaced", "g_r1", true);
    t.mapLen("g_mapA");
    t.checkInt("eq0.len2", X0, 2);
    t.mapRemoveInt("g_mapA", 9, "");
    t.saveR();
    t.checkGlobalInt("eq0.remove9_old", "g_r0", 99);
    t.checkGlobalBool("eq0.remove9_found", "g_r1", true);
    t.mapGetInt("g_mapA", 9, "");
    t.saveR();
    t.checkGlobalInt("eq0.get9_after_val", "g_r0", 0);
    t.checkGlobalBool("eq0.get9_after_found", "g_r1", false);
    t.mapLen("g_mapA");
    t.checkInt("eq0.len1", X0, 1);

    // ===================== eq callback invocation count ==================
    // Each set/get does one eq call per entry visited until a match / the end.
    // set10: 0; set20: 1; set30: 2; get20: 2; get99: 3 -> total 8.
    t.mapNew("g_mapA", 0);
    t.mapSetInt("g_mapA", 10, 100, EQ_COUNT);
    t.saveR();
    t.checkGlobalInt("eqcalls.set10_old", "g_r0", 0);
    t.checkGlobalBool("eqcalls.set10_replaced", "g_r1", false);
    t.mapSetInt("g_mapA", 20, 200, EQ_COUNT);
    t.saveR();
    t.checkGlobalInt("eqcalls.set20_old", "g_r0", 0);
    t.checkGlobalBool("eqcalls.set20_replaced", "g_r1", false);
    t.mapSetInt("g_mapA", 30, 300, EQ_COUNT);
    t.saveR();
    t.checkGlobalInt("eqcalls.set30_old", "g_r0", 0);
    t.checkGlobalBool("eqcalls.set30_replaced", "g_r1", false);
    t.mapGetInt("g_mapA", 20, EQ_COUNT);
    t.saveR();
    t.checkGlobalInt("eqcalls.get20_val", "g_r0", 200);
    t.checkGlobalBool("eqcalls.get20_found", "g_r1", true);
    t.mapGetInt("g_mapA", 99, EQ_COUNT);
    t.saveR();
    t.checkGlobalInt("eqcalls.get99_val", "g_r0", 0);
    t.checkGlobalBool("eqcalls.get99_found", "g_r1", false);
    t.checkGlobalInt("eqcalls.total", "g_eq_calls", 8);
    t.mapLen("g_mapA");
    t.checkInt("eqcalls.len", X0, 3);

    // ===================== Done ===========================================
    a.movz(X0, 0);
    a.bl("h_rt_exit");
    a.ret();
}

// Find the first differing line for a compact failure report.
void reportDiff(const std::string& expected, const std::string& actual) {
    size_t ePos = 0, aPos = 0;
    int line = 1;
    while (ePos < expected.size() && aPos < actual.size()) {
        size_t eEnd = expected.find('\n', ePos);
        size_t aEnd = actual.find('\n', aPos);
        std::string eLine = expected.substr(ePos, eEnd == std::string::npos ? std::string::npos : eEnd - ePos);
        std::string aLine = actual.substr(aPos, aEnd == std::string::npos ? std::string::npos : aEnd - aPos);
        if (eLine != aLine) {
            std::cout << "first mismatch at output line " << line << ":\n";
            std::cout << "  expected: " << eLine << "\n";
            std::cout << "  actual:   " << aLine << "\n";
            return;
        }
        ePos = (eEnd == std::string::npos) ? expected.size() : eEnd + 1;
        aPos = (aEnd == std::string::npos) ? actual.size() : aEnd + 1;
        ++line;
    }
    std::cout << "output length differs: expected " << expected.size() << " bytes, actual "
              << actual.size() << " bytes (first " << line - 1 << " lines match)\n";
}

}  // namespace

int main(int argc, char** argv) {
    const bool dump = (argc > 1 && std::strcmp(argv[1], "--dump") == 0);

    a64::Asm a;
    emitNativeRuntime(a);
    emitNativeMapRuntime(a);
    emitCallbacks(a);
    emitAbiCheck(a);

    // Globals used by the generated test program (all zero-initialized).
    const char* globals[] = {
        "g_r0", "g_r1", "g_tmp", "g_idx", "g_el", "g_p1", "g_p2", "g_acc", "g_bad",
        "g_eq_calls", "g_sp_before", "g_abi_mismatch", "g_abi_map", "g_mapA", "g_mapB",
        "g_cloneA", "g_arr", "g_arr2",
    };
    for (const char* g : globals) a.addGlobal(g, 0);

    TB tb(a);
    emitTests(tb);

    auto img = a.buildElf("_start");
    std::string path = "/tmp/rt_map_test_elf_" + std::to_string(static_cast<long>(::getpid()));
    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        if (!f) {
            std::cerr << "FAIL: cannot open " << path << " for writing\n";
            return 2;
        }
        f.write(reinterpret_cast<const char*>(img.bytes.data()),
                static_cast<std::streamsize>(img.bytes.size()));
        if (!f) {
            std::cerr << "FAIL: cannot write ELF\n";
            return 2;
        }
    }
    if (::chmod(path.c_str(), 0755) != 0) {
        std::cerr << "FAIL: chmod failed\n";
        ::unlink(path.c_str());
        return 2;
    }

    FILE* p = ::popen(path.c_str(), "r");
    if (!p) {
        std::cerr << "FAIL: popen failed\n";
        ::unlink(path.c_str());
        return 2;
    }
    std::string actual;
    char buf[4096];
    size_t n;
    while ((n = ::fread(buf, 1, sizeof(buf), p)) > 0) actual.append(buf, n);
    int st = ::pclose(p);
    ::unlink(path.c_str());

    bool ok = true;
    if (st == -1 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        ok = false;
        std::cout << "ELF run failed: ";
        if (st != -1 && WIFSIGNALED(st))
            std::cout << "terminated by signal " << WTERMSIG(st) << "\n";
        else if (st != -1 && WIFEXITED(st))
            std::cout << "exit status " << WEXITSTATUS(st) << "\n";
        else
            std::cout << "unknown status " << st << "\n";
    }
    if (actual != tb.expected) {
        ok = false;
        reportDiff(tb.expected, actual);
    }
    if (dump) {
        std::cout << "----- ELF stdout (" << actual.size() << " bytes) -----\n";
        std::cout << actual;
        std::cout << "----- end ELF stdout -----\n";
    }

    size_t lines = 0;
    for (char c : tb.expected)
        if (c == '\n') ++lines;
    if (ok) {
        std::cout << "PASS: rt_map_test: " << lines << " checks, " << tb.expected.size()
                  << " output bytes, ELF " << img.bytes.size() << " bytes\n";
    } else {
        std::cout << "FAIL: rt_map_test\n";
    }
    return ok ? 0 : 1;
}
