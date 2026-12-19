// Self-test for the word-granular runtime helpers:
//   * h_rt_str_eq / h_rt_str_cmp / h_rt_str_concat / h_rt_realloc
//   * h_rt_arr_push fast path
//   * h_rt_arr_clone_shallow / h_rt_arr_slice / h_rt_arr_join and the
//     string replace/repeat helpers that share emitMemcpy
// in src/native_runtime.cpp and src/native_rt_str.cpp.
//
// Build and run from the project root (no make needed):
//   g++ -std=gnu++20 -O1 -Isrc tests/tools/rt_word_test.cpp
//       src/native_runtime.cpp src/native_rt_str.cpp src/arm64.cpp
//       -o /tmp/rt_word_test
//   /tmp/rt_word_test
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "arm64.hpp"
#include "native_rt_str.hpp"
#include "native_runtime.hpp"

namespace {

using namespace a64;

void tSaveRegs(Asm& a, std::initializer_list<int> regs) {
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

void tRestoreRegs(Asm& a, std::initializer_list<int> regs) {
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

void emitHelpers(Asm& a) {
    // t_emit_u64(x0=value)
    a.bind("t_emit_u64");
    a.stpPre(X29, X30, SP, -16);
    a.subi(SP, SP, 16);
    a.str(X0, SP, 0);
    a.movz(X0, 1);
    a.addi(X1, SP, 0);
    a.movz(X2, 8);
    a.bl("h_rt_write");
    a.addi(SP, SP, 16);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();

    // t_emit_bytes(x0=ptr, x1=len)
    a.bind("t_emit_bytes");
    tSaveRegs(a, {});
    a.mov(X2, X1);
    a.mov(X1, X0);
    a.movz(X0, 1);
    a.bl("h_rt_write");
    tRestoreRegs(a, {});
    a.ret();

    // t_emit_str(x0=String): u64 len followed by raw bytes
    a.bind("t_emit_str");
    tSaveRegs(a, {X19});
    a.mov(X19, X0);
    a.ldur(X0, X19, -8);
    a.bl("t_emit_u64");
    a.mov(X0, X19);
    a.ldur(X1, X19, -8);
    a.bl("t_emit_bytes");
    tRestoreRegs(a, {X19});
    a.ret();

    // t_hash_bytes(x0=ptr, x1=len) -> x0 = FNV-1a 64 over bytes
    a.bind("t_hash_bytes");
    a.movImm(X4, 0xcbf29ce484222325ULL);
    a.movImm(X5, 0x00000100000001b3ULL);
    a.movz(X6, 0);
    std::string hl = a.newLabel("thb_loop");
    std::string hd = a.newLabel("thb_done");
    a.bind(hl);
    a.cmp(X6, X1);
    a.bcond(GE, hd);
    a.add(X7, X0, X6);
    a.ldrb(X8, X7, 0);
    a.eor(X4, X4, X8);
    a.mul(X4, X4, X5);
    a.addi(X6, X6, 1);
    a.b(hl);
    a.bind(hd);
    a.mov(X0, X4);
    a.ret();

    // t_emit_int_arr(x0=Array<Int>): u64 len + elements
    a.bind("t_emit_int_arr");
    tSaveRegs(a, {X19, X20, X21});
    a.mov(X19, X0);
    a.ldr(X20, X19, 0);
    a.mov(X0, X20);
    a.bl("t_emit_u64");
    a.movz(X21, 0);
    std::string il = a.newLabel("teia_loop");
    std::string id = a.newLabel("teia_done");
    a.bind(il);
    a.cmp(X21, X20);
    a.bcond(GE, id);
    a.addi(X9, X19, 16);
    a.ldrReg(X0, X9, X21);
    a.bl("t_emit_u64");
    a.addi(X21, X21, 1);
    a.b(il);
    a.bind(id);
    tRestoreRegs(a, {X19, X20, X21});
    a.ret();

    // t_make_str(x0=bytes, x1=len) -> x0=String
    a.bind("t_make_str");
    tSaveRegs(a, {X19, X20, X21});
    a.mov(X19, X0);
    a.mov(X20, X1);
    a.addi(X0, X20, 8);
    a.bl("h_rt_alloc");
    a.mov(X21, X0);
    a.str(X20, X21, 0);
    a.movz(X9, 0);
    std::string ml = a.newLabel("tms_loop");
    std::string md = a.newLabel("tms_done");
    a.bind(ml);
    a.cmp(X9, X20);
    a.bcond(GE, md);
    a.add(X10, X19, X9);
    a.ldrb(X11, X10, 0);
    a.add(X10, X21, X9);
    a.strb(X11, X10, 8);
    a.addi(X9, X9, 1);
    a.b(ml);
    a.bind(md);
    a.addi(X0, X21, 8);
    tRestoreRegs(a, {X19, X20, X21});
    a.ret();

    // t_make_misaligned_str(x0=bytes, x1=len, x2=offset>=8) -> x0=String
    // whose data pointer is base+offset and length header is at [ptr-8].
    a.bind("t_make_misaligned_str");
    tSaveRegs(a, {X19, X20, X21, X22, X23});
    a.mov(X19, X0);
    a.mov(X20, X1);
    a.mov(X21, X2);
    a.add(X0, X20, X21);
    a.addi(X0, X0, 8);
    a.bl("h_rt_alloc");
    a.mov(X22, X0);       // base
    a.add(X23, X22, X21); // p = base + offset
    a.subi(X9, X23, 8);
    a.str(X20, X9, 0);
    a.movz(X9, 0);
    std::string mml = a.newLabel("tmm_loop");
    std::string mmd = a.newLabel("tmm_done");
    a.bind(mml);
    a.cmp(X9, X20);
    a.bcond(GE, mmd);
    a.add(X10, X19, X9);
    a.ldrb(X11, X10, 0);
    a.add(X10, X23, X9);
    a.strb(X11, X10, 0);
    a.addi(X9, X9, 1);
    a.b(mml);
    a.bind(mmd);
    a.mov(X0, X23);
    tRestoreRegs(a, {X19, X20, X21, X22, X23});
    a.ret();

    // t_make_int_arr(x0=raw data, x1=count) -> x0=Array<Int>
    a.bind("t_make_int_arr");
    tSaveRegs(a, {X19, X20, X21, X22});
    a.mov(X19, X0);
    a.mov(X20, X1);
    a.mov(X0, X20);
    a.bl("h_rt_arr_new");
    a.mov(X21, X0);
    a.str(X20, X21, 0);
    a.movz(X22, 0);
    std::string l = a.newLabel("tmia_loop");
    std::string d = a.newLabel("tmia_done");
    a.bind(l);
    a.cmp(X22, X20);
    a.bcond(GE, d);
    a.ldrReg(X9, X19, X22);
    a.addi(X10, X21, 16);
    a.strReg(X9, X10, X22);
    a.addi(X22, X22, 1);
    a.b(l);
    a.bind(d);
    a.mov(X0, X21);
    tRestoreRegs(a, {X19, X20, X21, X22});
    a.ret();

    // t_realloc_emit(x0=oldsize, x1=newsize): alloc old, fill pattern byte
    // (i*37+11)&amp;0xff, realloc, emit total, ptr&15, hash of first min bytes.
    a.bind("t_realloc_emit");
    tSaveRegs(a, {X19, X20, X21, X22, X23});
    a.mov(X20, X0);
    a.mov(X21, X1);
    a.mov(X0, X20);
    a.bl("h_rt_alloc");
    a.mov(X19, X0);
    // fill oldsize bytes with (i*37+11)&0xff
    a.movz(X22, 0);
    a.movz(X10, 37);
    a.movz(X11, 0xFF);
    std::string fl = a.newLabel("tre_fill");
    std::string fd = a.newLabel("tre_filldone");
    a.bind(fl);
    a.cmp(X22, X20);
    a.bcond(GE, fd);
    a.mul(X9, X22, X10);
    a.addi(X9, X9, 11);
    a.and_(X9, X9, X11);
    a.add(X12, X19, X22);
    a.strb(X9, X12, 0);
    a.addi(X22, X22, 1);
    a.b(fl);
    a.bind(fd);
    a.mov(X0, X19);
    a.mov(X1, X21);
    a.bl("h_rt_realloc");
    a.mov(X23, X0);
    a.ldur(X0, X23, -8);
    a.bl("t_emit_u64");
    a.mov(X0, X23);
    a.movz(X1, 15);
    a.and_(X0, X0, X1);
    a.bl("t_emit_u64");
    // minlen = min(oldsize, newsize)
    a.cmp(X20, X21);
    a.csel(X1, X20, X21, LS);
    a.mov(X0, X23);
    a.bl("t_hash_bytes");
    a.bl("t_emit_u64");
    tRestoreRegs(a, {X19, X20, X21, X22, X23});
    a.ret();

    // t_realloc_null_emit(x0=newsize): realloc(NULL, newsize)
    a.bind("t_realloc_null_emit");
    tSaveRegs(a, {X19});
    a.mov(X1, X0);
    a.movz(X0, 0);
    a.bl("h_rt_realloc");
    a.mov(X19, X0);
    a.ldur(X0, X19, -8);
    a.bl("t_emit_u64");
    a.mov(X0, X19);
    a.movz(X1, 15);
    a.and_(X0, X0, X1);
    a.bl("t_emit_u64");
    tRestoreRegs(a, {X19});
    a.ret();

    // t_realloc_chain_emit(): 100 -> 1000 -> 50 -> 500, emit total, align,
    // hash of the first 50 bytes.
    a.bind("t_realloc_chain_emit");
    tSaveRegs(a, {X19, X20, X21});
    a.movImm(X0, 100);
    a.bl("h_rt_alloc");
    a.mov(X19, X0);
    a.movz(X20, 0);
    a.movz(X10, 37);
    a.movz(X11, 0xFF);
    std::string cl = a.newLabel("trc_fill");
    std::string cd = a.newLabel("trc_filldone");
    a.bind(cl);
    a.cmpi(X20, 100);
    a.bcond(GE, cd);
    a.mul(X9, X20, X10);
    a.addi(X9, X9, 11);
    a.and_(X9, X9, X11);
    a.add(X12, X19, X20);
    a.strb(X9, X12, 0);
    a.addi(X20, X20, 1);
    a.b(cl);
    a.bind(cd);
    auto grow = [&](uint64_t sz) {
        a.mov(X0, X19);
        a.movImm(X1, sz);
        a.bl("h_rt_realloc");
        a.mov(X19, X0);
    };
    grow(1000);
    grow(50);
    grow(500);
    a.ldur(X0, X19, -8);
    a.bl("t_emit_u64");
    a.mov(X0, X19);
    a.movz(X1, 15);
    a.and_(X0, X0, X1);
    a.bl("t_emit_u64");
    a.mov(X0, X19);
    a.movz(X1, 50);
    a.bl("t_hash_bytes");
    a.bl("t_emit_u64");
    tRestoreRegs(a, {X19, X20, X21});
    a.ret();

    // t_push_emit(x0=n): arr_new(0), push values i*3-7 for i=1..n, emit array
    a.bind("t_push_emit");
    tSaveRegs(a, {X19, X20, X21});
    a.mov(X20, X0);
    a.movz(X0, 0);
    a.bl("h_rt_arr_new");
    a.mov(X19, X0);
    a.movz(X21, 1);
    std::string pl = a.newLabel("tpe_loop");
    std::string pd = a.newLabel("tpe_done");
    a.bind(pl);
    a.cmp(X21, X20);
    a.bcond(GT, pd);
    a.movz(X9, 3);
    a.mul(X1, X21, X9);
    a.subi(X1, X1, 7);
    a.mov(X0, X19);
    a.bl("h_rt_arr_push");
    a.mov(X19, X0);
    a.addi(X21, X21, 1);
    a.b(pl);
    a.bind(pd);
    a.mov(X0, X19);
    a.bl("t_emit_int_arr");
    tRestoreRegs(a, {X19, X20, X21});
    a.ret();

    // t_arr_word_emit(x0=n, x1=start, x2=end): build arr[i]=i*7-3, clone and
    // slice, emit both arrays.
    a.bind("t_arr_word_emit");
    tSaveRegs(a, {X19, X20, X21, X22, X23, X24});
    a.mov(X20, X0);  // n
    a.mov(X21, X1);  // start
    a.mov(X22, X2);  // end
    a.mov(X0, X20);
    a.bl("h_rt_arr_new");
    a.mov(X19, X0);
    a.str(X20, X19, 0);
    a.movz(X23, 0);
    a.movz(X10, 7);
    std::string al = a.newLabel("tawe_fill");
    std::string ad = a.newLabel("tawe_filldone");
    a.bind(al);
    a.cmp(X23, X20);
    a.bcond(GE, ad);
    a.mul(X9, X23, X10);
    a.subi(X9, X9, 3);
    a.addi(X11, X19, 16);
    a.strReg(X9, X11, X23);
    a.addi(X23, X23, 1);
    a.b(al);
    a.bind(ad);
    a.mov(X0, X19);
    a.bl("h_rt_arr_clone_shallow");
    a.mov(X0, X0);
    a.bl("t_emit_int_arr");
    a.mov(X0, X19);
    a.mov(X1, X21);
    a.mov(X2, X22);
    a.bl("h_rt_arr_slice");
    a.bl("t_emit_int_arr");
    tRestoreRegs(a, {X19, X20, X21, X22, X23, X24});
    a.ret();
}

struct RunResult {
    bool ok = false;
    int exitCode = -1;
    std::string out;
    std::string err;
};

RunResult runElf(const std::string& path) {
    RunResult r;
    int outPipe[2], errPipe[2];
    if (pipe(outPipe) != 0 || pipe(errPipe) != 0) return r;
    pid_t pid = fork();
    if (pid < 0) return r;
    if (pid == 0) {
        dup2(outPipe[1], STDOUT_FILENO);
        dup2(errPipe[1], STDERR_FILENO);
        close(outPipe[0]); close(outPipe[1]);
        close(errPipe[0]); close(errPipe[1]);
        char* argv[] = {const_cast<char*>(path.c_str()), nullptr};
        execv(path.c_str(), argv);
        _exit(127);
    }
    close(outPipe[1]); close(errPipe[1]);
    char buf[8192];
    for (;;) {
        ssize_t n = read(outPipe[0], buf, sizeof buf);
        if (n > 0) r.out.append(buf, static_cast<size_t>(n));
        else if (n == 0) break;
        else if (errno != EINTR) break;
    }
    for (;;) {
        ssize_t n = read(errPipe[0], buf, sizeof buf);
        if (n > 0) r.err.append(buf, static_cast<size_t>(n));
        else if (n == 0) break;
        else if (errno != EINTR) break;
    }
    close(outPipe[0]); close(errPipe[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    r.ok = true;
    r.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return r;
}

void appendU64(std::string& out, uint64_t v) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}

void appendBytes(std::string& out, const std::string& s) {
    out.append(s.data(), s.size());
}

void appendStrOut(std::string& out, const std::string& s) {
    appendU64(out, s.size());
    appendBytes(out, s);
}

std::string fnvBytes(const std::string& s) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 0x00000100000001b3ULL;
    }
    return std::string(reinterpret_cast<char*>(&h), 8);
}

std::string patternBytes(size_t n) {
    std::string s;
    s.resize(n);
    for (size_t i = 0; i < n; ++i) s[i] = static_cast<char>((i * 37 + 11) & 0xFF);
    return s;
}

std::string hostReplace(const std::string& s, const std::string& from, const std::string& to) {
    if (from.empty()) return s;
    std::string out;
    size_t i = 0;
    while (i + from.size() <= s.size()) {
        if (s.compare(i, from.size(), from) == 0) {
            out += to;
            i += from.size();
        } else {
            out += s[i];
            ++i;
        }
    }
    out.append(s, i, std::string::npos);
    return out;
}

struct Emitted {
    size_t start;
    std::string name;
};

}  // namespace

int main() {
    Asm a;
    emitNativeRuntime(a);
    emitNativeStrRuntime(a);
    emitNativeStart(a);
    emitHelpers(a);

    std::string expected;
    std::vector<Emitted> emitted;

    auto bytesLabel = [&](const std::string& s) {
        return a.addBytes(s);
    };

    // Driver code will be appended to h_main; wrap with LR save.
    a.bind("h_main");
    a.stpPre(X29, X30, SP, -16);

    // ---- helpers to emit self-contained cases ----
    auto caseStrPair = [&](const std::string& name, const std::string& s,
                           const std::string& t) {
        std::string ls = bytesLabel(s);
        std::string lt = bytesLabel(t);
        size_t start = expected.size();
        a.movAbs(X0, ls);
        a.movImm(X1, s.size());
        a.bl("t_make_str");
        a.mov(X26, X0);
        a.movAbs(X0, lt);
        a.movImm(X1, t.size());
        a.bl("t_make_str");
        a.mov(X27, X0);
        // eq
        a.mov(X0, X26);
        a.mov(X1, X27);
        a.bl("h_rt_str_eq");
        a.bl("t_emit_u64");
        // cmp
        a.mov(X0, X26);
        a.mov(X1, X27);
        a.bl("h_rt_str_cmp");
        a.bl("t_emit_u64");
        // concat
        a.mov(X0, X26);
        a.mov(X1, X27);
        a.bl("h_rt_str_concat");
        a.bl("t_emit_str");
        // expected
        appendU64(expected, s == t ? 1 : 0);
        int cmp = s < t ? -1 : (s > t ? 1 : 0);
        appendU64(expected, static_cast<uint64_t>(static_cast<int64_t>(cmp)));
        appendStrOut(expected, s + t);
        emitted.push_back({start, name});
    };

    caseStrPair("empty-empty", "", "");
    caseStrPair("empty-a", "", "a");
    caseStrPair("a-empty", "a", "");
    caseStrPair("a-a", "a", "a");
    caseStrPair("a-b", "a", "b");
    caseStrPair("abc-abc", "abc", "abc");
    caseStrPair("abc-abd", "abc", "abd");
    caseStrPair("abc-ab", "abc", "ab");
    caseStrPair("ab-abc", "ab", "abc");
    caseStrPair("byte-7f-80", std::string("\x7f", 1), std::string("\x80", 1));
    caseStrPair("byte-80-7f", std::string("\x80", 1), std::string("\x7f", 1));
    caseStrPair("nul-mid", std::string("a\0b", 3), std::string("a\0c", 3));
    caseStrPair("nul-eq", std::string("a\0b", 3), std::string("a\0b", 3));
    caseStrPair("nul-prefix", std::string("a\0", 2), std::string("a\0b", 3));

    // Lengths around the 8/32-byte word/tail boundaries.
    for (size_t len : {size_t(0), size_t(1), size_t(7), size_t(8), size_t(9), size_t(15),
                       size_t(16), size_t(17), size_t(31), size_t(32), size_t(33),
                       size_t(63), size_t(64), size_t(65), size_t(100), size_t(257)}) {
        std::string base;
        for (size_t i = 0; i < len; ++i) base.push_back(static_cast<char>('a' + (i % 26)));
        std::string tag = "len" + std::to_string(len);
        caseStrPair(tag + "-eq", base, base);
        if (len >= 1) {
            std::string d0 = base;
            d0[0] = static_cast<char>(d0[0] + 1);
            caseStrPair(tag + "-d0", base, d0);
            std::string dl = base;
            dl[len - 1] = static_cast<char>(dl[len - 1] - 1);
            caseStrPair(tag + "-dlast", base, dl);
            caseStrPair(tag + "-prefix", base, base.substr(0, len - 1));
            caseStrPair(tag + "-suffix", base, base + "z");
            if (len >= 2) {
                std::string dm = base;
                dm[len / 2] = static_cast<char>(dm[len / 2] + 2);
                caseStrPair(tag + "-dmid", base, dm);
            }
        }
    }
    // High-byte / NUL-filled long strings.
    {
        std::string hi, hi2;
        for (int i = 0; i < 200; ++i) {
            hi.push_back(static_cast<char>((i * 7 + 250) & 0xFF));
            hi2.push_back(static_cast<char>((i * 7 + 250) & 0xFF));
        }
        hi2[137] = static_cast<char>(hi2[137] ^ 0x40);
        caseStrPair("highbytes-eq", hi, hi);
        caseStrPair("highbytes-diff", hi, hi2);
        std::string nuls(100, '\0');
        caseStrPair("nuls-eq", nuls, nuls);
        std::string nuls2 = nuls;
        nuls2[99] = '\1';
        caseStrPair("nuls-diff", nuls, nuls2);
    }

    // Misaligned string data pointers (offset 8 is aligned, 9..15 unaligned).
    auto caseMisaligned = [&](const std::string& name, const std::string& s,
                              const std::string& t, int off1, int off2) {
        std::string ls = bytesLabel(s);
        std::string lt = bytesLabel(t);
        size_t start = expected.size();
        a.movAbs(X0, ls);
        a.movImm(X1, s.size());
        a.movz(X2, off1);
        a.bl("t_make_misaligned_str");
        a.mov(X26, X0);
        a.movAbs(X0, lt);
        a.movImm(X1, t.size());
        a.movz(X2, off2);
        a.bl("t_make_misaligned_str");
        a.mov(X27, X0);
        a.mov(X0, X26);
        a.mov(X1, X27);
        a.bl("h_rt_str_eq");
        a.bl("t_emit_u64");
        a.mov(X0, X26);
        a.mov(X1, X27);
        a.bl("h_rt_str_cmp");
        a.bl("t_emit_u64");
        a.mov(X0, X26);
        a.mov(X1, X27);
        a.bl("h_rt_str_concat");
        a.bl("t_emit_str");
        appendU64(expected, s == t ? 1 : 0);
        int cmp = s < t ? -1 : (s > t ? 1 : 0);
        appendU64(expected, static_cast<uint64_t>(static_cast<int64_t>(cmp)));
        appendStrOut(expected, s + t);
        emitted.push_back({start, name});
    };
    {
        std::string s33;
        for (int i = 0; i < 33; ++i) s33.push_back(static_cast<char>('A' + i));
        std::string s33b = s33;
        s33b[32] = '!';
        std::string s100;
        for (int i = 0; i < 100; ++i) s100.push_back(static_cast<char>(i & 0x7F));
        caseMisaligned("mis-9-13-eq", s33, s33, 9, 13);
        caseMisaligned("mis-9-13-diff", s33, s33b, 9, 13);
        caseMisaligned("mis-15-9-len100", s100, s100, 15, 9);
        caseMisaligned("mis-10-14-prefix", s100, s100.substr(0, 99), 10, 14);
        caseMisaligned("mis-8-8", s33, s33, 8, 8);
        caseMisaligned("mis-9-9-empty", "", "", 9, 9);
    }

    // ---- realloc ----
    auto reallocCase = [&](const std::string& name, size_t oldsize, size_t newsize) {
        size_t start = expected.size();
        a.movImm(X0, oldsize);
        a.movImm(X1, newsize);
        a.bl("t_realloc_emit");
        uint64_t total = ((newsize + 16 + 15) / 16) * 16;
        appendU64(expected, total);
        appendU64(expected, 0);  // 16-byte aligned user pointer
        appendBytes(expected, fnvBytes(patternBytes(std::min(oldsize, newsize))));
        emitted.push_back({start, name});
    };
    reallocCase("realloc-0-0", 0, 0);
    reallocCase("realloc-0-1", 0, 1);
    reallocCase("realloc-1-0", 1, 0);
    reallocCase("realloc-1-1", 1, 1);
    reallocCase("realloc-7-9", 7, 9);
    reallocCase("realloc-8-8", 8, 8);
    reallocCase("realloc-15-17", 15, 17);
    reallocCase("realloc-16-100", 16, 100);
    reallocCase("realloc-100-16", 100, 16);
    reallocCase("realloc-100-100", 100, 100);
    reallocCase("realloc-257-1023", 257, 1023);
    reallocCase("realloc-1023-257", 1023, 257);
    reallocCase("realloc-4096-8192", 4096, 8192);
    reallocCase("realloc-8192-4096", 8192, 4096);
    reallocCase("realloc-5-5000", 5, 5000);
    reallocCase("realloc-5000-5", 5000, 5);
    {
        size_t start = expected.size();
        for (uint64_t ns : {uint64_t(0), uint64_t(1), uint64_t(100), uint64_t(4097)}) {
            a.movImm(X0, ns);
            a.bl("t_realloc_null_emit");
            uint64_t total = ((ns + 16 + 15) / 16) * 16;
            appendU64(expected, total);
            appendU64(expected, 0);
        }
        emitted.push_back({start, "realloc-null"});
    }
    {
        size_t start = expected.size();
        a.bl("t_realloc_chain_emit");
        appendU64(expected, ((500 + 16 + 15) / 16) * 16);
        appendU64(expected, 0);
        appendBytes(expected, fnvBytes(patternBytes(50)));
        emitted.push_back({start, "realloc-chain"});
    }

    // ---- arr_push ----
    auto pushCase = [&](size_t n) {
        size_t start = expected.size();
        a.movImm(X0, n);
        a.bl("t_push_emit");
        appendU64(expected, n);
        for (size_t i = 1; i <= n; ++i)
            appendU64(expected, static_cast<uint64_t>(static_cast<int64_t>(i * 3 - 7)));
        emitted.push_back({start, "push-" + std::to_string(n)});
    };
    for (size_t n : {size_t(0), size_t(1), size_t(2), size_t(3), size_t(4), size_t(5),
                     size_t(17), size_t(100), size_t(1000)}) {
        pushCase(n);
    }

    // ---- clone_shallow / slice word copy ----
    auto arrWordCase = [&](size_t n, int64_t startIdx, int64_t endIdx) {
        size_t start = expected.size();
        a.movImm(X0, n);
        a.movImm(X1, static_cast<uint64_t>(startIdx));
        a.movImm(X2, static_cast<uint64_t>(endIdx));
        a.bl("t_arr_word_emit");
        std::vector<int64_t> orig(n);
        for (size_t i = 0; i < n; ++i) orig[i] = static_cast<int64_t>(i * 7 - 3);
        appendU64(expected, n);
        for (int64_t v : orig) appendU64(expected, static_cast<uint64_t>(v));
        int64_t st = startIdx, en = endIdx;
        int64_t nn = static_cast<int64_t>(n);
        if (st < 0) st = 0;
        if (en < 0) en = 0;
        if (en > nn) en = nn;
        if (st > en) st = en;
        appendU64(expected, static_cast<uint64_t>(en - st));
        for (int64_t i = st; i < en; ++i) appendU64(expected, static_cast<uint64_t>(orig[i]));
        emitted.push_back({start, "arrword-" + std::to_string(n) + "-" +
                                      std::to_string(startIdx) + "-" + std::to_string(endIdx)});
    };
    for (size_t n : {size_t(0), size_t(1), size_t(2), size_t(3), size_t(4), size_t(7),
                     size_t(8), size_t(9), size_t(15), size_t(16), size_t(17),
                     size_t(31), size_t(32), size_t(33), size_t(63), size_t(64),
                     size_t(65), size_t(100), size_t(257), size_t(1000)}) {
        int64_t s = n >= 3 ? static_cast<int64_t>(n / 3) : 0;
        int64_t e = n >= 5 ? static_cast<int64_t>(2 * (n / 3) + 1) : static_cast<int64_t>(n);
        arrWordCase(n, s, e);
    }
    arrWordCase(10, -5, 100);
    arrWordCase(10, 7, 3);
    arrWordCase(10, 10, 10);

    // ---- repeat / replace / join (shared emitMemcpy path) ----
    auto repeatCase = [&](const std::string& name, const std::string& s, int64_t n) {
        std::string ls = bytesLabel(s);
        size_t start = expected.size();
        a.movAbs(X0, ls);
        a.movImm(X1, s.size());
        a.bl("t_make_str");
        a.movImm(X1, static_cast<uint64_t>(n));
        a.bl("h_rt_str_repeat");
        a.bl("t_emit_str");
        std::string out;
        for (int64_t i = 0; i < n; ++i) out += s;
        appendStrOut(expected, out);
        emitted.push_back({start, name});
    };
    repeatCase("repeat-abc-3", "abc", 3);
    repeatCase("repeat-7x100", "abcdefg", 100);
    repeatCase("repeat-33x3", std::string(33, 'Q'), 3);
    repeatCase("repeat-empty-5", "", 5);
    repeatCase("repeat-x-0", "x", 0);
    repeatCase("repeat-1x31", "Z", 31);

    auto replaceCase = [&](const std::string& name, const std::string& s,
                           const std::string& from, const std::string& to) {
        std::string ls = bytesLabel(s), lf = bytesLabel(from), lt = bytesLabel(to);
        size_t start = expected.size();
        a.movAbs(X0, ls);
        a.movImm(X1, s.size());
        a.bl("t_make_str");
        a.mov(X26, X0);
        a.movAbs(X0, lf);
        a.movImm(X1, from.size());
        a.bl("t_make_str");
        a.mov(X27, X0);
        a.movAbs(X0, lt);
        a.movImm(X1, to.size());
        a.bl("t_make_str");
        a.mov(X28, X0);
        a.mov(X0, X26);
        a.mov(X1, X27);
        a.mov(X2, X28);
        a.bl("h_rt_str_replace");
        a.bl("t_emit_str");
        appendStrOut(expected, hostReplace(s, from, to));
        emitted.push_back({start, name});
    };
    replaceCase("replace-xxababcababxab", "xxababcababxab", "ab", "XYZ");
    replaceCase("replace-none", "abcdef", "zz", "Q");
    replaceCase("replace-empty-from", "abcdef", "", "Q");
    {
        std::string s;
        for (int i = 0; i < 137; ++i) s.push_back(static_cast<char>('a' + (i % 7)));
        replaceCase("replace-long-odd", s, "ab", "12345");
        replaceCase("replace-long-shrink", s, "abcdefg", "");
        replaceCase("replace-long-grow", s, "a", "LONGER");
        replaceCase("replace-33x31", s, std::string(31, 'a'), std::string(7, 'B'));
    }

    auto joinCase = [&](const std::string& name, const std::vector<std::string>& parts,
                        const std::string& sep) {
        std::vector<std::string> labels;
        for (const auto& p : parts) labels.push_back(bytesLabel(p));
        std::string sepLbl = bytesLabel(sep);
        size_t start = expected.size();
        a.movImm(X0, parts.size());
        a.bl("h_rt_arr_new");
        a.mov(X26, X0);
        a.movImm(X1, parts.size());
        a.str(X1, X26, 0);
        for (size_t i = 0; i < parts.size(); ++i) {
            a.movAbs(X0, labels[i]);
            a.movImm(X1, parts[i].size());
            a.bl("t_make_str");
            a.addi(X9, X26, 16);
            a.movz(X10, static_cast<uint16_t>(i));
            a.strReg(X0, X9, X10);
        }
        a.movAbs(X0, sepLbl);
        a.movImm(X1, sep.size());
        a.bl("t_make_str");
        a.mov(X1, X0);
        a.mov(X0, X26);
        a.bl("h_rt_arr_join");
        a.bl("t_emit_str");
        std::string out;
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i) out += sep;
            out += parts[i];
        }
        appendStrOut(expected, out);
        emitted.push_back({start, name});
    };
    joinCase("join-short", {"a", "bb", "ccc"}, ",");
    joinCase("join-empty-parts", {"", "x", "", "yz", ""}, "--");
    joinCase("join-empty-sep", {"alpha", "beta", "gamma"}, "");
    joinCase("join-single", {"only"}, "|||");
    joinCase("join-no-parts", {}, ",");
    {
        std::vector<std::string> parts;
        for (int i = 0; i < 20; ++i) parts.push_back(std::string(static_cast<size_t>(i % 7), static_cast<char>('A' + i)));
        joinCase("join-long", parts, "xyz");
        joinCase("join-long-sep7", parts, "septext");
    }

    a.movz(X0, 0);
    a.ldpPost(X29, X30, SP, 16);
    a.ret();

    a64::Asm::Image img;
    try {
        img = a.buildElf("_start");
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "ELF build failed: %s\n", ex.what());
        return 2;
    }
    std::string elfPath = "/tmp/rt_word_test_" + std::to_string(getpid()) + ".elf";
    {
        std::ofstream out(elfPath, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(img.bytes.data()),
                  static_cast<std::streamsize>(img.bytes.size()));
        if (!out) {
            std::fprintf(stderr, "cannot write %s\n", elfPath.c_str());
            return 2;
        }
    }
    chmod(elfPath.c_str(), 0755);
    RunResult rr = runElf(elfPath);
    unlink(elfPath.c_str());
    if (!rr.ok) {
        std::fprintf(stderr, "failed to run test ELF\n");
        return 2;
    }
    if (rr.exitCode != 0 || !rr.err.empty()) {
        std::fprintf(stderr, "test ELF failed: exit=%d stderr=%s\n", rr.exitCode, rr.err.c_str());
        return 1;
    }
    int failures = 0;
    size_t pos = 0;
    for (size_t i = 0; i < emitted.size(); ++i) {
        size_t end = (i + 1 < emitted.size()) ? emitted[i + 1].start : expected.size();
        size_t len = end - emitted[i].start;
        bool ok = pos + len <= rr.out.size() &&
                  std::memcmp(rr.out.data() + pos, expected.data() + emitted[i].start, len) == 0;
        if (!ok) {
            ++failures;
            if (failures <= 25) {
                std::fprintf(stderr, "MISMATCH [%s] (expected %zu bytes at output offset %zu)\n",
                             emitted[i].name.c_str(), len, pos);
                if (failures <= 6 && len > 0 && pos + len <= rr.out.size()) {
                    size_t d = 0;
                    while (d < len && rr.out[pos + d] == expected[emitted[i].start + d]) ++d;
                    std::fprintf(stderr, "  first diff at byte %zu: exp=%02x act=%02x\n", d,
                                 (unsigned char)expected[emitted[i].start + std::min(d, len-1)],
                                 (unsigned char)rr.out[pos + std::min(d, len-1)]);
                    std::fprintf(stderr, "  exp u64s:");
                    for (size_t k = 0; k < 10 && k*8+8 <= len; ++k) {
                        uint64_t v; std::memcpy(&v, expected.data()+emitted[i].start+k*8, 8);
                        std::fprintf(stderr, " %llx", (unsigned long long)v);
                    }
                    std::fprintf(stderr, "\n  act u64s:");
                    for (size_t k = 0; k < 10 && pos+k*8+8 <= rr.out.size(); ++k) {
                        uint64_t v; std::memcpy(&v, rr.out.data()+pos+k*8, 8);
                        std::fprintf(stderr, " %llx", (unsigned long long)v);
                    }
                    std::fprintf(stderr, "\n");
                }
            }
        }
        pos += len;
    }
    if (pos != rr.out.size()) {
        std::fprintf(stderr, "output length mismatch: expected %zu bytes, got %zu\n", pos,
                     rr.out.size());
        ++failures;
    }
    if (failures == 0) {
        std::printf("PASS: rt_word_test: %zu cases, %zu bytes compared\n", emitted.size(),
                    expected.size());
        return 0;
    }
    std::printf("FAIL: rt_word_test: %d failure(s)\n", failures);
    return 1;
}
