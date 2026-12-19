// Self-test driver for the Hydrogen x86-64 assembler / ELF64 writer (src/x64.*).
//
// Two layers of verification:
//   1. This C++ program exercises the API directly: it builds a manifest of
//      small instruction cases (bytes + expected Intel-syntax disassembly),
//      runs structural checks on data layout / ELF output / fixups / errors,
//      and writes ELF fixtures.
//   2. tests/tools/x64_selftest.py disassembles the emitted bytes with GNU
//      objdump (and capstone, when available), compares each instruction with
//      the expected mnemonic+operands, inspects the ELF fixtures with readelf
//      and an independent parser, and (when qemu-x86_64 is available) runs the
//      fixtures to verify their runtime semantics.
//
// Usage: x64_selftest [--dump <dir>]
//   With --dump, writes cases.bin, cases.json and the ELF fixtures into <dir>.

#include "x64.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace x64;

namespace {

// ---------------------------------------------------------------------------
// Tiny check framework
// ---------------------------------------------------------------------------

int g_checks = 0;
int g_failures = 0;

void check(bool cond, const std::string& what) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::cerr << "FAIL: " << what << "\n";
    }
}

template <typename Ex, typename F>
void checkThrows(F&& fn, const std::string& what) {
    ++g_checks;
    try {
        fn();
    } catch (const Ex&) {
        return;
    } catch (const std::exception& e) {
        ++g_failures;
        std::cerr << "FAIL: " << what << " (threw unexpected std::exception: " << e.what() << ")\n";
        return;
    } catch (...) {
        ++g_failures;
        std::cerr << "FAIL: " << what << " (threw non-std exception)\n";
        return;
    }
    ++g_failures;
    std::cerr << "FAIL: " << what << " (did not throw)\n";
}

// ---------------------------------------------------------------------------
// Formatting helpers
// ---------------------------------------------------------------------------

std::string toHex(const std::vector<uint8_t>& bytes) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (uint8_t b : bytes) {
        out.push_back(digits[b >> 4]);
        out.push_back(digits[b & 0xF]);
    }
    return out;
}

std::string hex64(uint64_t v) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    if (v == 0) return "0";
    while (v) {
        out.push_back(digits[v & 0xF]);
        v >>= 4;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

std::string jsonEscape(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out;
}

// Intel-syntax RIP-relative memory operand with a (possibly negative) raw
// displacement: "[rip + 0x20]" / "[rip - 0x8]".  The Python normalizer turns
// both objdump's unsigned hex form and capstone's signed form into this shape.
std::string ripMem(int64_t disp) {
    if (disp >= 0) return "[rip + 0x" + hex64(static_cast<uint64_t>(disp)) + "]";
    return "[rip - 0x" + hex64(static_cast<uint64_t>(-disp)) + "]";
}

const char* condSuffix(int c) {
    static const char* suffixes[16] = {"o",  "no", "b",  "ae", "e",  "ne", "be", "a",
                                       "s",  "ns", "p",  "np", "l",  "ge", "le", "g"};
    return suffixes[c & 15];
}

// ---------------------------------------------------------------------------
// Instruction cases (raw bytes + expected disassembly)
// ---------------------------------------------------------------------------

struct TestCase {
    std::string name;
    size_t offset = 0;
    size_t size = 0;
    std::vector<std::string> expected;
};

struct CaseRecorder {
    Asm& a;
    std::vector<TestCase>& cases;
    std::string name;
    size_t start;
    CaseRecorder(Asm& as, std::vector<TestCase>& cs, std::string n)
        : a(as), cases(cs), name(std::move(n)), start(as.code.size()) {}
    void finish(std::vector<std::string> expected) {
        cases.push_back(TestCase{name, start, a.code.size() - start, std::move(expected)});
    }
};

// Emits instruction cases into `a` and records their expected disassembly.
// `_cases_entry` is bound at offset 0 before the first case so the manifest
// builder can run buildElf() over the whole blob to patch every fixup (branch
// targets, RIP-relative symbolic operands) before the bytes are dumped.
void buildCases(Asm& a, std::vector<TestCase>& cases) {
    a.bind("_cases_entry");

    auto addCase = [&](const std::string& name, std::vector<std::string> expected,
                       const std::function<void()>& fn) {
        CaseRecorder rec(a, cases, name);
        fn();
        rec.finish(std::move(expected));
    };

    // -----------------------------------------------------------------------
    // mov / load / store / lea
    // -----------------------------------------------------------------------
    addCase("mov reg,reg", {"mov rax, rbx"}, [&] { a.mov(RAX, RBX); });
    addCase("mov reg,reg extended", {"mov r8, r15"}, [&] { a.mov(R8, R15); });
    addCase("mov reg,[rbx+disp8]", {"mov rax, qword ptr [rbx + 0x8]"},
            [&] { a.mov(RAX, Mem::at(RBX, 8)); });
    addCase("mov reg,[rbx+disp32]", {"mov rax, qword ptr [rbx + 0x1234]"},
            [&] { a.mov(RAX, Mem::at(RBX, 0x1234)); });
    addCase("mov reg,[rbx]", {"mov rax, qword ptr [rbx]"},
            [&] { a.mov(RAX, Mem::at(RBX, 0)); });
    addCase("mov reg,[rbx-0x1234]", {"mov rax, qword ptr [rbx - 0x1234]"},
            [&] { a.mov(RAX, Mem::at(RBX, -0x1234)); });
    addCase("mov reg,[rsp+8]", {"mov rax, qword ptr [rsp + 0x8]"},
            [&] { a.mov(RAX, Mem::at(RSP, 8)); });
    addCase("mov reg,[r12]", {"mov rax, qword ptr [r12]"},
            [&] { a.mov(RAX, Mem::at(R12, 0)); });
    addCase("mov reg,[rbp]", {"mov rax, qword ptr [rbp]"},
            [&] { a.mov(RAX, Mem::at(RBP, 0)); });
    addCase("mov reg,[r13+disp32]", {"mov rax, qword ptr [r13 + 0x1234]"},
            [&] { a.mov(RAX, Mem::at(R13, 0x1234)); });
    addCase("mov reg,[r8+r9*8+0x10]",
            {"mov rax, qword ptr [r8 + r9*8 + 0x10]"},
            [&] { a.mov(RAX, Mem::indexed(R8, R9, 8, 0x10)); });
    addCase("mov reg,[rbp+rsi*8]", {"mov rax, qword ptr [rbp + rsi*8]"},
            [&] { a.mov(RAX, Mem::indexed(RBP, RSI, 8, 0)); });
    addCase("mov reg,[r9*8+0x10]", {"mov rax, qword ptr [r9*8 + 0x10]"},
            [&] { a.mov(RAX, Mem::indexed(-1, R9, 8, 0x10)); });
    addCase("mov reg,[r13+r14*4-8]", {"mov rax, qword ptr [r13 + r14*4 - 0x8]"},
            [&] { a.mov(RAX, Mem::indexed(R13, R14, 4, -8)); });
    addCase("mov reg,[r8+r9+4]", {"mov rax, qword ptr [r8 + r9 + 0x4]"},
            [&] { a.mov(RAX, Mem::indexed(R8, R9, 1, 4)); });
    addCase("mov reg,[rbx+rcx*2]", {"mov rax, qword ptr [rbx + rcx*2]"},
            [&] { a.mov(RAX, Mem::indexed(RBX, RCX, 2, 0)); });
    addCase("mov reg,[rsp+rcx*8+0x10] (SIB base rsp + index)",
            {"mov rax, qword ptr [rsp + rcx*8 + 0x10]"},
            [&] { a.mov(RAX, Mem::indexed(RSP, RCX, 8, 0x10)); });
    addCase("mov reg,[r12+r9*4] (extended base+index)",
            {"mov rax, qword ptr [r12 + r9*4]"},
            [&] { a.mov(RAX, Mem::indexed(R12, R9, 4, 0)); });
    addCase("mov reg,[rbx+rbp*2] (rbp as index)",
            {"mov rax, qword ptr [rbx + rbp*2]"},
            [&] { a.mov(RAX, Mem::indexed(RBX, RBP, 2, 0)); });
    addCase("lea r10,[r12*4+8] (no base, r12 index)",
            {"lea r10, [r12*4 + 0x8]"},
            [&] { a.lea(R10, Mem::indexed(-1, R12, 4, 8)); });
    addCase("mov [rbx+8],rax", {"mov qword ptr [rbx + 0x8], rax"},
            [&] { a.mov(Mem::at(RBX, 8), RAX); });
    addCase("mov [rbx+disp32],r8", {"mov qword ptr [rbx + 0x1234], r8"},
            [&] { a.mov(Mem::at(RBX, 0x1234), R8); });
    addCase("mov [rsp+0x10],r12", {"mov qword ptr [rsp + 0x10], r12"},
            [&] { a.mov(Mem::at(RSP, 16), R12); });
    addCase("mov [r13],rax", {"mov qword ptr [r13], rax"},
            [&] { a.mov(Mem::at(R13, 0), RAX); });
    addCase("mov [r8+r9*8+0x10],r10",
            {"mov qword ptr [r8 + r9*8 + 0x10], r10"},
            [&] { a.mov(Mem::indexed(R8, R9, 8, 0x10), R10); });
    addCase("movLoad/movStore aliases",
            {"mov rax, qword ptr [rdi + 0x18]", "mov qword ptr [rsi + 0x18], rax"},
            [&] {
                a.movLoad(RAX, RDI, 24);
                a.movStore(RSI, 24, RAX);
            });
    addCase("xchg / lock cmpxchg memory",
            {"xchg qword ptr [rbx], rax",
             "lock cmpxchg qword ptr [rbx], rcx",
             "lock cmpxchg qword ptr [rbx + 0x8], r8",
             "lock cmpxchg qword ptr [r12 + 0x10], r9"},
            [&] {
                a.xchg(Mem::at(RBX, 0), RAX);
                a.cmpxchg(Mem::at(RBX, 0), RCX);
                a.cmpxchg(Mem::at(RBX, 8), R8);
                a.cmpxchg(Mem::at(R12, 16), R9);
            });
    addCase("lea reg,[rbx+8]", {"lea rax, [rbx + 0x8]"},
            [&] { a.lea(RAX, RBX, 8); });
    addCase("lea reg,[rbp-0x10]", {"lea r10, [rbp - 0x10]"},
            [&] { a.lea(R10, RBP, -16); });
    addCase("lea reg,[r11+r12*4+7]", {"lea r10, [r11 + r12*4 + 0x7]"},
            [&] { a.lea(R10, Mem::indexed(R11, R12, 4, 7)); });
    addCase("lea reg,[rsp]", {"lea r9, [rsp]"}, [&] { a.lea(R9, RSP, 0); });
    addCase("lea reg,[r13]", {"lea rax, [r13]"}, [&] { a.lea(RAX, R13, 0); });
    addCase("ldr/str aliases",
            {"mov rax, qword ptr [rdi + 0x10]", "mov qword ptr [rdi + 0x10], rax",
             "mov r8, qword ptr [r9 - 0x8]"},
            [&] {
                a.ldr(RAX, RDI, 16);
                a.str(RAX, RDI, 16);
                a.ldr(R8, Mem::at(R9, -8));
            });
    addCase("mov rsp,rbp", {"mov rsp, rbp"}, [&] { a.mov(RSP, RBP); });

    // mov immediate encodings
    addCase("movImm 0", {"mov eax, 0x0"}, [&] { a.movImm(RAX, 0); });
    addCase("movImm 0xffffffff", {"mov eax, 0xffffffff"}, [&] { a.movImm(RAX, 0xFFFFFFFFull); });
    addCase("movImm r8d imm32", {"mov r8d, 0x12345678"},
            [&] { a.movImm(R8, 0x12345678ull); });
    addCase("movImm movabs 0x100000000", {"movabs rax, 0x100000000"},
            [&] { a.movImm(RAX, 0x100000000ull); });
    addCase("movImm sign-extend imm32 (-1)", {"mov rax, 0xffffffffffffffff"},
            [&] { a.movImm(RAX, static_cast<uint64_t>(-1)); });
    addCase("movImm sign-extend imm32 (-5)", {"mov rbx, 0xfffffffffffffffb"},
            [&] { a.movImm(RBX, static_cast<uint64_t>(-5)); });
    addCase("movImm sign-extend INT32_MIN", {"mov r9, 0xffffffff80000000"},
            [&] { a.movImm(R9, 0xFFFFFFFF80000000ull); });
    addCase("movImm movabs r15", {"movabs r15, 0x1122334455667788"},
            [&] { a.movImm(R15, 0x1122334455667788ull); });
    addCase("mov32 reg,reg", {"mov r8d, r9d"}, [&] { a.mov32(R8, R9); });
    addCase("mov32Imm", {"mov r10d, 0xffffffff"}, [&] { a.mov32Imm(R10, 0xFFFFFFFFu); });

    // movzx / movsx / byte stores
    addCase("movzx8 rax,bl", {"movzx rax, bl"}, [&] { a.movzx8(RAX, RBX); });
    addCase("movzx8 r8,r9b", {"movzx r8, r9b"}, [&] { a.movzx8(R8, R9); });
    addCase("movzx8 rax,spl", {"movzx rax, spl"}, [&] { a.movzx8(RAX, RSP); });
    addCase("movzx8 rax,r12b", {"movzx rax, r12b"}, [&] { a.movzx8(RAX, R12); });
    addCase("movzx8 mem", {"movzx rax, byte ptr [rbx + 0x1]"},
            [&] { a.movzx8(RAX, Mem::at(RBX, 1)); });
    addCase("ldrb r8,[r12+1]", {"movzx r8, byte ptr [r12 + 0x1]"},
            [&] { a.ldrb(R8, R12, 1); });
    addCase("movsx8 reg", {"movsx rax, r9b"}, [&] { a.movsx8(RAX, R9); });
    addCase("movsx8 mem", {"movsx r8, byte ptr [r12 + 0x1]"},
            [&] { a.movsx8(R8, Mem::at(R12, 1)); });
    addCase("movsx32 reg", {"movsxd rax, r9d"}, [&] { a.movsx32(RAX, R9); });
    addCase("movsx32 ext", {"movsxd r10, r11d"}, [&] { a.movsx32(R10, R11); });
    addCase("strb al,[rbx]", {"mov byte ptr [rbx], al"}, [&] { a.strb(RAX, RBX, 0); });
    addCase("strb r8b,[rbx+1]", {"mov byte ptr [rbx + 0x1], r8b"},
            [&] { a.strb(R8, RBX, 1); });
    addCase("strb spl,[r12+2]", {"mov byte ptr [r12 + 0x2], spl"},
            [&] { a.strb(RSP, R12, 2); });
    addCase("strb dil,[r8+r9+4]", {"mov byte ptr [r8 + r9 + 0x4], dil"},
            [&] { a.strb(RDI, Mem::indexed(R8, R9, 1, 4)); });
    addCase("strb r12b,[r13]", {"mov byte ptr [r13], r12b"}, [&] { a.strb(R12, R13, 0); });

    // RIP-relative symbolic operands (targets are code labels inside the blob;
    // expected text uses the raw disp32, which is what disassemblers print).
    // For each symbolic RIP case the expected raw disp32 is
    //   target_label_offset - offset_of_next_instruction,
    // exactly what disassemblers print (the blob is disassembled at base 0 and
    // the bytes are patched by buildElf before dumping).
    auto ripDispOf = [&](const std::string& label, size_t next) {
        return static_cast<int64_t>(a.codeLabels[label]) - static_cast<int64_t>(next);
    };
    {
        CaseRecorder rec(a, cases, "leaSymbol backward (negative disp)");
        const std::string L = a.newLabel("t");
        a.bind(L);
        a.leaSymbol(RAX, L);
        const size_t next = a.here();
        rec.finish({"lea rax, " + ripMem(ripDispOf(L, next))});
    }
    {
        CaseRecorder rec(a, cases, "leaSymbol forward (positive disp)");
        const std::string L = a.newLabel("t");
        a.leaSymbol(RAX, L);
        const size_t next = a.here();
        a.nop();
        a.bind(L);
        rec.finish({"lea rax, " + ripMem(ripDispOf(L, next)), "nop"});
    }
    {
        CaseRecorder rec(a, cases, "movSymbol forward (positive disp)");
        const std::string L = a.newLabel("t");
        a.movSymbol(RAX, L);
        const size_t next = a.here();
        a.nop();
        a.bind(L);
        rec.finish({"mov rax, qword ptr " + ripMem(ripDispOf(L, next)), "nop"});
    }
    {
        CaseRecorder rec(a, cases, "movSymbolStore backward (negative disp)");
        const std::string L = a.newLabel("t");
        a.bind(L);
        a.movSymbolStore(L, R8);
        const size_t next = a.here();
        rec.finish({"mov qword ptr " + ripMem(ripDispOf(L, next)) + ", r8"});
    }
    {
        CaseRecorder rec(a, cases, "movsd symbolic RIP load (disp 0)");
        const std::string L = a.newLabel("t");
        a.movsd(XMM0, Mem::ripSym(L));
        const size_t next = a.here();
        a.bind(L);
        rec.finish({"movsd xmm0, qword ptr " + ripMem(ripDispOf(L, next))});
    }
    {
        CaseRecorder rec(a, cases, "movsd symbolic RIP store (extended xmm, negative disp)");
        const std::string L = a.newLabel("t");
        a.bind(L);
        a.movsd(Mem::ripSym(L), XMM8);
        const size_t next = a.here();
        rec.finish({"movsd qword ptr " + ripMem(ripDispOf(L, next)) + ", xmm8"});
    }
    addCase("mov reg,[rip+0x20] raw disp", {"mov rax, qword ptr [rip + 0x20]"},
            [&] { a.mov(RAX, Mem::ripDisp(0x20)); });
    addCase("movsd xmm,[rip-8] raw disp", {"movsd xmm0, qword ptr [rip - 0x8]"},
            [&] { a.movsd(XMM0, Mem::ripDisp(-8)); });

    // -----------------------------------------------------------------------
    // Integer ALU
    // -----------------------------------------------------------------------
    addCase("add rax,rbx", {"add rax, rbx"}, [&] { a.add(RAX, RBX); });
    addCase("add r8,r9", {"add r8, r9"}, [&] { a.add(R8, R9); });
    addCase("sub rax,rbx", {"sub rax, rbx"}, [&] { a.sub(RAX, RBX); });
    addCase("sub r8,r9", {"sub r8, r9"}, [&] { a.sub(R8, R9); });
    addCase("and rax,rbx", {"and rax, rbx"}, [&] { a.and_(RAX, RBX); });
    addCase("and r10,r11", {"and r10, r11"}, [&] { a.and_(R10, R11); });
    addCase("or rax,rbx", {"or rax, rbx"}, [&] { a.or_(RAX, RBX); });
    addCase("xor rax,rbx", {"xor rax, rbx"}, [&] { a.xor_(RAX, RBX); });
    addCase("cmp rax,rbx", {"cmp rax, rbx"}, [&] { a.cmp(RAX, RBX); });
    addCase("cmp r8,r9", {"cmp r8, r9"}, [&] { a.cmp(R8, R9); });
    addCase("test rax,rbx", {"test rax, rbx"}, [&] { a.test(RAX, RBX); });
    addCase("test r10,r11", {"test r10, r11"}, [&] { a.test(R10, R11); });

    addCase("addImm imm8 5", {"add rax, 0x5"}, [&] { a.addImm(RAX, 5); });
    addCase("addImm imm8 -5", {"add rax, -0x5"}, [&] { a.addImm(RAX, -5); });
    addCase("addImm imm32 0x1234", {"add rax, 0x1234"}, [&] { a.addImm(RAX, 0x1234); });
    addCase("addImm r8 imm8", {"add r8, 0x7"}, [&] { a.addImm(R8, 7); });
    addCase("addImm r8 imm32", {"add r8, 0x1234"}, [&] { a.addImm(R8, 0x1234); });
    addCase("subImm imm8", {"sub rax, 0x5"}, [&] { a.subImm(RAX, 5); });
    addCase("subImm imm32", {"sub rax, 0x1234"}, [&] { a.subImm(RAX, 0x1234); });
    addCase("andImm imm32", {"and rax, 0xff"}, [&] { a.andImm(RAX, 0xFF); });
    addCase("andImm r8 imm8 -2", {"and r8, -0x2"}, [&] { a.andImm(R8, -2); });
    addCase("orImm imm32", {"or rax, 0x1234"}, [&] { a.orImm(RAX, 0x1234); });
    addCase("orImm r9 imm8", {"or r9, 0x1"}, [&] { a.orImm(R9, 1); });
    addCase("xorImm imm32", {"xor rax, 0x1234"}, [&] { a.xorImm(RAX, 0x1234); });
    addCase("xorImm r10 imm8 -1", {"xor r10, -0x1"}, [&] { a.xorImm(R10, -1); });
    addCase("cmpImm imm32", {"cmp rax, 0x1234"}, [&] { a.cmpImm(RAX, 0x1234); });
    addCase("cmpImm r8 imm8 -5", {"cmp r8, -0x5"}, [&] { a.cmpImm(R8, -5); });
    addCase("testImm 0x1234", {"test rax, 0x1234"}, [&] { a.testImm(RAX, 0x1234); });
    addCase("testImm r8 1", {"test r8, 0x1"}, [&] { a.testImm(R8, 1); });

    addCase("imul rax,rbx", {"imul rax, rbx"}, [&] { a.imul(RAX, RBX); });
    addCase("imul r8,r9", {"imul r8, r9"}, [&] { a.imul(R8, R9); });
    addCase("imulImm rax,5", {"imul rax, rax, 0x5"}, [&] { a.imulImm(RAX, 5); });
    addCase("imulImm r10,0x1234", {"imul r10, r10, 0x1234"}, [&] { a.imulImm(R10, 0x1234); });
    addCase("imul rax,rbx,5", {"imul rax, rbx, 0x5"}, [&] { a.imul(RAX, RBX, 5); });
    addCase("imul rax,rbx,0x1234", {"imul rax, rbx, 0x1234"},
            [&] { a.imul(RAX, RBX, 0x1234); });
    addCase("imul r8,r9,-3", {"imul r8, r9, -0x3"}, [&] { a.imul(R8, R9, -3); });
    addCase("cqo", {"cqo"}, [&] { a.cqo(); });
    addCase("cdq", {"cdq"}, [&] { a.cdq(); });
    addCase("idiv rbx", {"idiv rbx"}, [&] { a.idiv(RBX); });
    addCase("idiv r8", {"idiv r8"}, [&] { a.idiv(R8); });
    addCase("div rbx", {"div rbx"}, [&] { a.div(RBX); });
    addCase("div r8", {"div r8"}, [&] { a.div(R8); });
    addCase("neg rax", {"neg rax"}, [&] { a.neg(RAX); });
    addCase("not r8", {"not r8"}, [&] { a.not_(R8); });
    addCase("inc rax", {"inc rax"}, [&] { a.inc(RAX); });
    addCase("dec r15", {"dec r15"}, [&] { a.dec(R15); });
    addCase("shlImm rax,1", {"shl rax, 0x1"}, [&] { a.shlImm(RAX, 1); });
    addCase("shlImm r8,7", {"shl r8, 0x7"}, [&] { a.shlImm(R8, 7); });
    addCase("shrImm r8,3", {"shr r8, 0x3"}, [&] { a.shrImm(R8, 3); });
    addCase("sarImm r9,63", {"sar r9, 0x3f"}, [&] { a.sarImm(R9, 63); });
    addCase("shlCl rax", {"shl rax, cl"}, [&] { a.shlCl(RAX); });
    addCase("shrCl r8", {"shr r8, cl"}, [&] { a.shrCl(R8); });
    addCase("sarCl r9", {"sar r9, cl"}, [&] { a.sarCl(R9); });

    // -----------------------------------------------------------------------
    // setcc / cmov / jcc / branches / calls / stack
    // -----------------------------------------------------------------------
    {
        CaseRecorder rec(a, cases, "setcc all conditions (al)");
        std::vector<std::string> expected;
        for (int c = 0; c < 16; ++c) {
            a.setcc(static_cast<Cond>(c), RAX);
            expected.push_back(std::string("set") + condSuffix(c) + " al");
        }
        rec.finish(std::move(expected));
    }
    addCase("setcc extended/byte regs",
            {"sete r8b", "setl dil", "setb spl", "setne r12b", "setg bpl"},
            [&] {
                a.setcc(E, R8);
                a.setcc(L, RDI);
                a.setcc(B, RSP);
                a.setcc(NE, R12);
                a.setcc(G, RBP);
            });
    {
        CaseRecorder rec(a, cases, "cmov all conditions (rax,rbx)");
        std::vector<std::string> expected;
        for (int c = 0; c < 16; ++c) {
            a.cmov(static_cast<Cond>(c), RAX, RBX);
            expected.push_back(std::string("cmov") + condSuffix(c) + " rax, rbx");
        }
        rec.finish(std::move(expected));
    }
    addCase("cmov extended", {"cmovl r8, r9", "cmovae r12, r13"},
            [&] {
                a.cmov(L, R8, R9);
                a.cmov(AE, R12, R13);
            });
    {
        CaseRecorder rec(a, cases, "jcc all conditions (rel32)");
        const std::string L = a.newLabel("jall");
        std::vector<std::string> expected;
        for (int c = 0; c < 16; ++c) a.jcc(static_cast<Cond>(c), L);
        a.bind(L);
        const uint64_t target = static_cast<uint64_t>(a.codeLabels[L]);
        for (int c = 0; c < 16; ++c) {
            expected.push_back(std::string("j") + condSuffix(c) + " 0x" + hex64(target));
        }
        rec.finish(std::move(expected));
    }
    {
        CaseRecorder rec(a, cases, "jcc backward (rel32 negative)");
        const size_t start = a.here();
        const std::string L = a.newLabel("jb");
        a.bind(L);
        a.nop();
        a.jcc(NE, L);
        rec.finish({"nop", "jne 0x" + hex64(static_cast<uint64_t>(a.codeLabels[L]))});
        check(a.codeLabels[L] == static_cast<int64_t>(start), "backward label offset");
    }
    {
        CaseRecorder rec(a, cases, "jmp forward (rel32)");
        const std::string L = a.newLabel("jf");
        a.jmp(L);
        a.bind(L);
        a.nop();
        rec.finish({"jmp 0x" + hex64(static_cast<uint64_t>(a.codeLabels[L])), "nop"});
    }
    {
        CaseRecorder rec(a, cases, "jmp backward (rel32 negative)");
        const std::string L = a.newLabel("jbk");
        a.bind(L);
        a.nop();
        a.jmp(L);
        rec.finish({"nop", "jmp 0x" + hex64(static_cast<uint64_t>(a.codeLabels[L]))});
    }
    {
        CaseRecorder rec(a, cases, "call forward (rel32)");
        const std::string L = a.newLabel("cf");
        a.call(L);
        a.bind(L);
        a.ret();
        rec.finish({"call 0x" + hex64(static_cast<uint64_t>(a.codeLabels[L])), "ret"});
    }
    {
        CaseRecorder rec(a, cases, "b/bcond aliases");
        const std::string L = a.newLabel("ali");
        a.b(L);
        a.bind(L);
        a.bcond(EQ, L);
        const uint64_t target = static_cast<uint64_t>(a.codeLabels[L]);
        rec.finish({"jmp 0x" + hex64(target), "je 0x" + hex64(target)});
    }
    addCase("jmpReg/callReg", {"jmp rax", "jmp r15", "call rax", "call r10"},
            [&] {
                a.jmpReg(RAX);
                a.jmpReg(R15);
                a.callReg(RAX);
                a.callReg(R10);
            });
    addCase("push/pop/ret/syscall",
            {"push rax", "push r15", "pop rbx", "pop r12", "ret", "syscall"},
            [&] {
                a.push(RAX);
                a.push(R15);
                a.pop(RBX);
                a.pop(R12);
                a.ret();
                a.syscall();
            });
    addCase("nop/int3/ud2", {"nop", "int3", "ud2"},
            [&] {
                a.nop();
                a.int3();
                a.ud2();
            });
    {
        CaseRecorder rec(a, cases, "align(8) pads with nop");
        std::vector<std::string> expected;
        while (a.here() % 8 != 3) {
            a.nop();
            expected.push_back("nop");
        }
        const size_t before = a.here();
        a.align(8);
        const size_t pad = a.here() - before;
        check(pad == 5, "align(8) from offset 3 mod 8 emits 5 bytes");
        for (size_t i = 0; i < pad; ++i) expected.push_back("nop");
        rec.finish(std::move(expected));
    }
    {
        CaseRecorder rec(a, cases, "align(8, int3) pads with int3");
        std::vector<std::string> expected;
        while (a.here() % 8 != 3) {
            a.nop();
            expected.push_back("nop");
        }
        const size_t before = a.here();
        a.align(8, 0xCC);
        const size_t pad = a.here() - before;
        check(pad == 5, "align(8, int3) from offset 3 mod 8 emits 5 bytes");
        for (size_t i = 0; i < pad; ++i) expected.push_back("int3");
        rec.finish(std::move(expected));
    }
    addCase("frame placeholder patched (sub rsp,0x1234)", {"sub rsp, 0x1234"}, [&] {
        const size_t at = a.emitFrameSubPlaceholder();
        a.patchFrameSub(at, 0x1234);
    });

    // -----------------------------------------------------------------------
    // Scalar double precision (SSE2 + roundsd)
    // -----------------------------------------------------------------------
    addCase("movq xmm0,rax", {"movq xmm0, rax"}, [&] { a.movqToXmm(XMM0, RAX); });
    addCase("movq xmm10,r11", {"movq xmm10, r11"}, [&] { a.movqToXmm(XMM10, R11); });
    addCase("movq rax,xmm1", {"movq rax, xmm1"}, [&] { a.movqFromXmm(RAX, XMM1); });
    addCase("movq r8,xmm9", {"movq r8, xmm9"}, [&] { a.movqFromXmm(R8, XMM9); });
    addCase("movsd reg,reg", {"movsd xmm0, xmm1", "movsd xmm8, xmm9"},
            [&] {
                a.movsd(XMM0, XMM1);
                a.movsd(XMM8, XMM9);
            });
    addCase("movsd load",
            {"movsd xmm0, qword ptr [rbx + 0x8]", "movsd xmm8, qword ptr [r12 + 0x10]"},
            [&] {
                a.movsd(XMM0, Mem::at(RBX, 8));
                a.movsd(XMM8, Mem::at(R12, 16));
            });
    addCase("movsd store",
            {"movsd qword ptr [rbx + 0x8], xmm0", "movsd qword ptr [rsp + 0x8], xmm9"},
            [&] {
                a.movsd(Mem::at(RBX, 8), XMM0);
                a.movsd(Mem::at(RSP, 8), XMM9);
            });
    addCase("addsd", {"addsd xmm0, xmm1", "addsd xmm10, xmm11", "addsd xmm0, xmm9"},
            [&] {
                a.addsd(XMM0, XMM1);
                a.addsd(XMM10, XMM11);
                a.addsd(XMM0, XMM9);
            });
    addCase("subsd", {"subsd xmm2, xmm3"}, [&] { a.subsd(XMM2, XMM3); });
    addCase("mulsd", {"mulsd xmm4, xmm5"}, [&] { a.mulsd(XMM4, XMM5); });
    addCase("divsd", {"divsd xmm6, xmm7"}, [&] { a.divsd(XMM6, XMM7); });
    addCase("sqrtsd", {"sqrtsd xmm8, xmm9"}, [&] { a.sqrtsd(XMM8, XMM9); });
    addCase("ucomisd", {"ucomisd xmm0, xmm1", "ucomisd xmm10, xmm11"},
            [&] {
                a.ucomisd(XMM0, XMM1);
                a.ucomisd(XMM10, XMM11);
            });
    addCase("cvtsi2sd", {"cvtsi2sd xmm0, rax", "cvtsi2sd xmm8, r9"},
            [&] {
                a.cvtsi2sd(XMM0, RAX);
                a.cvtsi2sd(XMM8, R9);
            });
    addCase("cvttsd2si", {"cvttsd2si rax, xmm1", "cvttsd2si r10, xmm11"},
            [&] {
                a.cvttsd2si(RAX, XMM1);
                a.cvttsd2si(R10, XMM11);
            });
    addCase("xorpd/andpd",
            {"xorpd xmm0, xmm1", "xorpd xmm8, xmm9", "andpd xmm2, xmm3",
             "andpd xmm14, xmm15"},
            [&] {
                a.xorpd(XMM0, XMM1);
                a.xorpd(XMM8, XMM9);
                a.andpd(XMM2, XMM3);
                a.andpd(XMM14, XMM15);
            });
    addCase("roundsd modes",
            {"roundsd xmm0, xmm1, 0x0", "roundsd xmm0, xmm1, 0x1",
             "roundsd xmm0, xmm1, 0x2", "roundsd xmm0, xmm1, 0x3",
             "roundsd xmm8, xmm9, 0x3"},
            [&] {
                a.roundsd(XMM0, XMM1, RoundMode::Nearest);
                a.roundsd(XMM0, XMM1, RoundMode::Floor);
                a.roundsd(XMM0, XMM1, RoundMode::Ceil);
                a.roundsd(XMM0, XMM1, RoundMode::Trunc);
                a.roundsd(XMM8, XMM9, RoundMode::Trunc);
            });
}

// ---------------------------------------------------------------------------
// Structural tests
// ---------------------------------------------------------------------------

uint16_t rd16(const std::vector<uint8_t>& b, size_t off) {
    return static_cast<uint16_t>(b.at(off) | (static_cast<uint16_t>(b.at(off + 1)) << 8));
}

uint32_t rd32(const std::vector<uint8_t>& b, size_t off) {
    return static_cast<uint32_t>(b.at(off)) | (static_cast<uint32_t>(b.at(off + 1)) << 8) |
           (static_cast<uint32_t>(b.at(off + 2)) << 16) |
           (static_cast<uint32_t>(b.at(off + 3)) << 24);
}

uint64_t rd64(const std::vector<uint8_t>& b, size_t off) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(b.at(off + static_cast<size_t>(i))) << (8 * i);
    return v;
}

int64_t rdS32(const std::vector<uint8_t>& b, size_t off) {
    return static_cast<int32_t>(rd32(b, off));
}

uint64_t alignUp64(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }

void runStructuralTests() {
    // -----------------------------------------------------------------------
    // Golden byte encodings (independent of external disassemblers).
    // Every byte sequence here is also verified through objdump/capstone by
    // tests/tools/x64_selftest.py; these checks keep `x64_selftest` useful on
    // machines without an x86-64 disassembler.
    // -----------------------------------------------------------------------
    auto enc = [&](const std::string& what, const std::function<void(Asm&)>& fn,
                   const std::string& expectedHex) {
        Asm a;
        fn(a);
        check(toHex(a.code) == expectedHex,
              what + ": bytes " + toHex(a.code) + " != expected " + expectedHex);
    };

    enc("mov rax,rbx", [](Asm& a) { a.mov(RAX, RBX); }, "4889d8");
    enc("mov r8,r15", [](Asm& a) { a.mov(R8, R15); }, "4d89f8");
    enc("mov rax,[rbx+8]", [](Asm& a) { a.mov(RAX, Mem::at(RBX, 8)); }, "488b4308");
    enc("mov rax,[rbx+0x1234]", [](Asm& a) { a.mov(RAX, Mem::at(RBX, 0x1234)); },
        "488b8334120000");
    enc("mov [rbx+8],rax", [](Asm& a) { a.mov(Mem::at(RBX, 8), RAX); }, "48894308");
    enc("mov rax,[rsp+8]", [](Asm& a) { a.mov(RAX, Mem::at(RSP, 8)); }, "488b442408");
    enc("mov rax,[rbp]", [](Asm& a) { a.mov(RAX, Mem::at(RBP, 0)); }, "488b4500");
    enc("mov rax,[r12]", [](Asm& a) { a.mov(RAX, Mem::at(R12, 0)); }, "498b0424");
    enc("mov rax,[r13+0x1234]", [](Asm& a) { a.mov(RAX, Mem::at(R13, 0x1234)); },
        "498b8534120000");
    enc("mov rax,[r8+r9*8+0x10]",
        [](Asm& a) { a.mov(RAX, Mem::indexed(R8, R9, 8, 0x10)); }, "4b8b44c810");
    enc("mov rax,[r9*8+0x10]",
        [](Asm& a) { a.mov(RAX, Mem::indexed(-1, R9, 8, 0x10)); }, "4a8b04cd10000000");
    enc("mov rax,[r11+r12*4+7] (r12 index via REX.X)",
        [](Asm& a) { a.mov(RAX, Mem::indexed(R11, R12, 4, 7)); }, "4b8b44a307");
    enc("lea r10,[r11+r12*4+7]",
        [](Asm& a) { a.lea(R10, Mem::indexed(R11, R12, 4, 7)); }, "4f8d54a307");
    enc("mov rax,rsp", [](Asm& a) { a.mov(RAX, RSP); }, "4889e0");
    enc("mov rsp,rbp", [](Asm& a) { a.mov(RSP, RBP); }, "4889ec");
    enc("movImm 0", [](Asm& a) { a.movImm(RAX, 0); }, "b800000000");
    enc("movImm r8d 0x12345678", [](Asm& a) { a.movImm(R8, 0x12345678); }, "41b878563412");
    enc("movImm -1 (sign-extend)", [](Asm& a) { a.movImm(RAX, static_cast<uint64_t>(-1)); },
        "48c7c0ffffffff");
    enc("movImm -5 (sign-extend)", [](Asm& a) { a.movImm(RBX, static_cast<uint64_t>(-5)); },
        "48c7c3fbffffff");
    enc("movImm movabs rbx",
        [](Asm& a) { a.movImm(RBX, 0x1122334455667788ull); }, "48bb8877665544332211");
    enc("movImm movabs r15",
        [](Asm& a) { a.movImm(R15, 0x1122334455667788ull); }, "49bf8877665544332211");
    enc("mov32 r8,r9", [](Asm& a) { a.mov32(R8, R9); }, "4589c8");
    enc("mov32Imm r8", [](Asm& a) { a.mov32Imm(R8, 0x12345678); }, "41b878563412");
    enc("movsx32 r10,r11", [](Asm& a) { a.movsx32(R10, R11); }, "4d63d3");
    enc("movzx8 rax,spl", [](Asm& a) { a.movzx8(RAX, RSP); }, "480fb6c4");
    enc("movzx8 r8,r12b", [](Asm& a) { a.movzx8(R8, R12); }, "4d0fb6c4");
    enc("movsx8 rax,r9b", [](Asm& a) { a.movsx8(RAX, R9); }, "490fbec1");
    enc("strb spl,[rbx+1]", [](Asm& a) { a.strb(RSP, RBX, 1); }, "40886301");
    enc("strb r8b,[rbx+1]", [](Asm& a) { a.strb(R8, RBX, 1); }, "44884301");
    enc("strb r12b,[r13]", [](Asm& a) { a.strb(R12, R13, 0); }, "45886500");
    enc("add rax,rbx", [](Asm& a) { a.add(RAX, RBX); }, "4801d8");
    enc("sub r8,r9", [](Asm& a) { a.sub(R8, R9); }, "4d29c8");
    enc("and rax,rbx", [](Asm& a) { a.and_(RAX, RBX); }, "4821d8");
    enc("or rax,rbx", [](Asm& a) { a.or_(RAX, RBX); }, "4809d8");
    enc("xor rax,rbx", [](Asm& a) { a.xor_(RAX, RBX); }, "4831d8");
    enc("cmp rax,rbx", [](Asm& a) { a.cmp(RAX, RBX); }, "4839d8");
    enc("test rax,rbx", [](Asm& a) { a.test(RAX, RBX); }, "4885d8");
    enc("addImm 5", [](Asm& a) { a.addImm(RAX, 5); }, "4883c005");
    enc("addImm -5", [](Asm& a) { a.addImm(RAX, -5); }, "4883c0fb");
    enc("addImm 0x1234", [](Asm& a) { a.addImm(RAX, 0x1234); }, "4881c034120000");
    enc("subImm r8,0x1234", [](Asm& a) { a.subImm(R8, 0x1234); }, "4981e834120000");
    enc("andImm 0xff", [](Asm& a) { a.andImm(RAX, 0xFF); }, "4881e0ff000000");
    enc("orImm r9,1", [](Asm& a) { a.orImm(R9, 1); }, "4983c901");
    enc("xorImm r10,-1", [](Asm& a) { a.xorImm(R10, -1); }, "4983f2ff");
    enc("testImm 0x1234", [](Asm& a) { a.testImm(RAX, 0x1234); }, "48f7c034120000");
    enc("imul rax,rbx", [](Asm& a) { a.imul(RAX, RBX); }, "480fafc3");
    enc("imul rax,rbx,5", [](Asm& a) { a.imul(RAX, RBX, 5); }, "486bc305");
    enc("imul rax,rbx,0x1234", [](Asm& a) { a.imul(RAX, RBX, 0x1234); }, "4869c334120000");
    enc("imulImm rax,5", [](Asm& a) { a.imulImm(RAX, 5); }, "486bc005");
    enc("cqo", [](Asm& a) { a.cqo(); }, "4899");
    enc("cdq", [](Asm& a) { a.cdq(); }, "99");
    enc("idiv rbx", [](Asm& a) { a.idiv(RBX); }, "48f7fb");
    enc("div r8", [](Asm& a) { a.div(R8); }, "49f7f0");
    enc("neg rax", [](Asm& a) { a.neg(RAX); }, "48f7d8");
    enc("not r8", [](Asm& a) { a.not_(R8); }, "49f7d0");
    enc("inc rax", [](Asm& a) { a.inc(RAX); }, "48ffc0");
    enc("dec r15", [](Asm& a) { a.dec(R15); }, "49ffcf");
    enc("shlImm rax,1", [](Asm& a) { a.shlImm(RAX, 1); }, "48c1e001");
    enc("shrImm r8,3", [](Asm& a) { a.shrImm(R8, 3); }, "49c1e803");
    enc("sarImm r9,63", [](Asm& a) { a.sarImm(R9, 63); }, "49c1f93f");
    enc("shlCl rax", [](Asm& a) { a.shlCl(RAX); }, "48d3e0");
    enc("shrCl r8", [](Asm& a) { a.shrCl(R8); }, "49d3e8");
    enc("sarCl r9", [](Asm& a) { a.sarCl(R9); }, "49d3f9");
    enc("setcc E,RAX", [](Asm& a) { a.setcc(E, RAX); }, "0f94c0");
    enc("setcc L,RDI (dil)", [](Asm& a) { a.setcc(L, RDI); }, "400f9cc7");
    enc("setcc B,RSP (spl)", [](Asm& a) { a.setcc(B, RSP); }, "400f92c4");
    enc("setcc E,R8", [](Asm& a) { a.setcc(E, R8); }, "410f94c0");
    enc("cmov L,R8,R9", [](Asm& a) { a.cmov(L, R8, R9); }, "4d0f4cc1");
    enc("jmpReg rax", [](Asm& a) { a.jmpReg(RAX); }, "ffe0");
    enc("jmpReg r15", [](Asm& a) { a.jmpReg(R15); }, "41ffe7");
    enc("callReg rax", [](Asm& a) { a.callReg(RAX); }, "ffd0");
    enc("callReg r10", [](Asm& a) { a.callReg(R10); }, "41ffd2");
    enc("ret", [](Asm& a) { a.ret(); }, "c3");
    enc("push rax", [](Asm& a) { a.push(RAX); }, "50");
    enc("push r15", [](Asm& a) { a.push(R15); }, "4157");
    enc("pop r8", [](Asm& a) { a.pop(R8); }, "4158");
    enc("syscall", [](Asm& a) { a.syscall(); }, "0f05");
    enc("nop/int3/ud2", [](Asm& a) { a.nop(); a.int3(); a.ud2(); }, "90cc0f0b");
    enc("movqToXmm xmm0,rax", [](Asm& a) { a.movqToXmm(XMM0, RAX); }, "66480f6ec0");
    enc("movqToXmm xmm10,r11", [](Asm& a) { a.movqToXmm(XMM10, R11); }, "664d0f6ed3");
    enc("movqFromXmm rax,xmm1", [](Asm& a) { a.movqFromXmm(RAX, XMM1); }, "66480f7ec8");
    enc("movqFromXmm r8,xmm9", [](Asm& a) { a.movqFromXmm(R8, XMM9); }, "664d0f7ec8");
    enc("movsd xmm0,xmm1", [](Asm& a) { a.movsd(XMM0, XMM1); }, "f20f10c1");
    enc("movsd xmm0,[rbx+8]", [](Asm& a) { a.movsd(XMM0, Mem::at(RBX, 8)); }, "f20f104308");
    enc("movsd [rbx+8],xmm0", [](Asm& a) { a.movsd(Mem::at(RBX, 8), XMM0); }, "f20f114308");
    enc("addsd xmm0,xmm1", [](Asm& a) { a.addsd(XMM0, XMM1); }, "f20f58c1");
    enc("subsd xmm2,xmm3", [](Asm& a) { a.subsd(XMM2, XMM3); }, "f20f5cd3");
    enc("mulsd xmm4,xmm5", [](Asm& a) { a.mulsd(XMM4, XMM5); }, "f20f59e5");
    enc("divsd xmm6,xmm7", [](Asm& a) { a.divsd(XMM6, XMM7); }, "f20f5ef7");
    enc("sqrtsd xmm8,xmm9", [](Asm& a) { a.sqrtsd(XMM8, XMM9); }, "f2450f51c1");
    enc("ucomisd xmm0,xmm1", [](Asm& a) { a.ucomisd(XMM0, XMM1); }, "660f2ec1");
    enc("cvtsi2sd xmm0,rax", [](Asm& a) { a.cvtsi2sd(XMM0, RAX); }, "f2480f2ac0");
    enc("cvtsi2sd xmm8,r9", [](Asm& a) { a.cvtsi2sd(XMM8, R9); }, "f24d0f2ac1");
    enc("cvttsd2si rax,xmm1", [](Asm& a) { a.cvttsd2si(RAX, XMM1); }, "f2480f2cc1");
    enc("cvttsd2si r10,xmm11", [](Asm& a) { a.cvttsd2si(R10, XMM11); }, "f24d0f2cd3");
    enc("xorpd xmm0,xmm1", [](Asm& a) { a.xorpd(XMM0, XMM1); }, "660f57c1");
    enc("andpd xmm2,xmm3", [](Asm& a) { a.andpd(XMM2, XMM3); }, "660f54d3");
    enc("roundsd xmm0,xmm1,floor", [](Asm& a) { a.roundsd(XMM0, XMM1, RoundMode::Floor); },
        "660f3a0bc101");
    enc("roundsd xmm8,xmm9,trunc", [](Asm& a) { a.roundsd(XMM8, XMM9, RoundMode::Trunc); },
        "66450f3a0bc103");
    enc("mov RAX,[rip+0x20] raw disp",
        [](Asm& a) { a.mov(RAX, Mem::ripDisp(0x20)); }, "488b0520000000");

    // -----------------------------------------------------------------------
    // align() and frame placeholder
    // -----------------------------------------------------------------------
    {
        Asm a;
        a.nop();
        check(a.here() == 1, "here() after one nop");
        a.align(8);
        check(a.here() == 8, "align(8) from offset 1 pads to 8");
        std::string wantNops;
        for (int i = 0; i < 8; ++i) wantNops += "90";
        check(toHex(a.code) == wantNops, "align fill bytes: 8 nops");
        a.align(8);
        check(a.here() == 8, "align(8) at aligned offset is a no-op");
        a.align(16, 0xCC);
        check(a.here() == 16, "align(16, 0xCC) pads to 16");
        check(a.code[8] == 0xCC && a.code[15] == 0xCC, "align int3 fill bytes");
        checkThrows<std::invalid_argument>([&] { a.align(0); }, "align(0) throws");
        checkThrows<std::invalid_argument>([&] { a.align(3); }, "align(3) throws");
    }
    {
        Asm a;
        a.nop();
        a.nop();
        a.nop();
        check(a.emitFrameSubPlaceholder() == 3, "frame placeholder offset after 3 bytes");
        Asm b;
        const size_t at = b.emitFrameSubPlaceholder();
        check(at == 0, "placeholder at offset 0");
        check(toHex(b.code) == "4881ec00000000", "placeholder bytes before patch");
        b.patchFrameSub(at, 0x40);
        check(toHex(b.code) == "4881ec40000000", "patchFrameSub 0x40");
        b.patchFrameSub(at, 0x12345678);
        check(toHex(b.code) == "4881ec78563412", "patchFrameSub 0x12345678");
        checkThrows<std::invalid_argument>([&] { b.patchFrameSub(at + 1, 0); },
                                           "patchFrameSub misaligned offset throws");
        checkThrows<std::invalid_argument>([&] { b.patchFrameSub(100, 0); },
                                           "patchFrameSub out of range throws");
        Asm c;
        c.nop();
        checkThrows<std::invalid_argument>([&] { c.patchFrameSub(0, 16); },
                                           "patchFrameSub wrong bytes throws");
    }

    // -----------------------------------------------------------------------
    // Data layout: H strings, addBytes, addGlobal, addQword, dword/qword
    // -----------------------------------------------------------------------
    {
        Asm a;
        check(a.dataHere() == 0, "dataHere() starts at 0");
        const std::string n1 = a.newLabel("x");
        const std::string n2 = a.newLabel("x");
        check(n1 != n2 && n1.rfind(".x_", 0) == 0 && n2.rfind(".x_", 0) == 0,
              "newLabel generates unique .prefix_N labels");
        const std::string s0 = a.addString("hi");
        check(s0 == ".str_2", "addString auto label (counter after newLabel calls)");
        check(a.dataLabels.at(s0) == 0, "first string at data offset 0");
        check(a.data.size() == 11, "string data size: 8+2+1");
        check(rd64(a.data, 0) == 2, "string length header u64 = 2");
        check(a.data[8] == 'h' && a.data[9] == 'i' && a.data[10] == 0,
              "string chars at label+8 with NUL");

        const std::string b0 = a.addBytes(std::string("abc", 3));
        check(a.dataLabels.at(b0) == 16, "addBytes 8-aligns after 11-byte string");
        check(a.data.size() == 19, "addBytes appends raw bytes");
        check(a.data[16] == 'a' && a.data[17] == 'b' && a.data[18] == 'c',
              "addBytes payload");

        const std::string g = a.addGlobal("g_test", 0x1122334455667788ull);
        check(g == "g_test" && a.dataLabels.at(g) == 24, "addGlobal offset 24");
        check(a.data.size() == 32, "addGlobal size 8");
        for (int i = 0; i < 8; ++i) {
            check(a.data[24 + static_cast<size_t>(i)] ==
                      static_cast<uint8_t>((0x1122334455667788ull >> (8 * i)) & 0xFF),
                  "addGlobal little-endian byte " + std::to_string(i));
        }
        check(a.addGlobal("g_zero", 0) == "g_zero" && a.dataLabels.at("g_zero") == 32,
              "second addGlobal offset 32");
        check(a.dataHere() == 40, "dataHere() tracks data size");

        a.dataBind("d0");
        check(a.dataLabels.at("d0") == 40, "dataBind offset 40");
        a.dataDword(0x11223344);
        check(a.data.size() == 44, "dataDword size 4");
        check(a.data[40] == 0x44 && a.data[41] == 0x33 && a.data[42] == 0x22 &&
                  a.data[43] == 0x11,
              "dataDword little-endian");
        a.dataQword(0x0102030405060708ull);
        check(a.data.size() == 52, "dataQword size 8");
        check(a.data[44] == 0x08 && a.data[51] == 0x01, "dataQword little-endian");

        const std::string q = a.addQword(0xAABBCCDDEEFF0011ull);
        check(a.dataLabels.at(q) == 56, "addQword 8-aligns to offset 56");
        check(a.data.size() == 64, "addQword size 8");
        check(a.data[56] == 0x11 && a.data[63] == 0xAA, "addQword little-endian");

        const std::string s1 = a.addString("x");
        check(a.dataLabels.at(s1) == 64, "second string at 64");
        check(a.data.size() == 74, "second string size 8+1+1");
        check(rd64(a.data, 64) == 1 && a.data[72] == 'x' && a.data[73] == 0,
              "second string layout");

        a.dataAlign(16);
        check(a.data.size() == 80, "dataAlign(16) pads 74 -> 80");
        for (size_t i = 74; i < 80; ++i) check(a.data[i] == 0, "dataAlign zero padding");
        checkThrows<std::invalid_argument>([&] { a.dataAlign(0); }, "dataAlign(0) throws");
        checkThrows<std::invalid_argument>([&] { a.dataAlign(3); }, "dataAlign(3) throws");
    }

    // -----------------------------------------------------------------------
    // ELF header / program headers / fixup patching
    // -----------------------------------------------------------------------
    Asm e;
    e.bind("_start");
    const std::string strLabel = e.addString("hi");  // data offset 0
    e.addGlobal("g", 7);                              // data offset 16
    const size_t callDisp = e.here() + 1;
    e.call("fn");
    const size_t jmpDisp = e.here() + 1;
    e.jmp("fn");
    const size_t jccDisp = e.here() + 2;
    e.jcc(E, "fn");
    const size_t leaDisp = e.here() + 3;
    e.leaSymbol(RBX, "g");
    const size_t movSymDisp = e.here() + 3;
    e.movSymbol(RCX, "g");
    const size_t movStoreDisp = e.here() + 3;
    e.movSymbolStore("g", RDX);
    const size_t movAbsDataImm = e.here() + 2;
    e.movAbs(R8, "g");
    const size_t movAbsCodeImm = e.here() + 2;
    e.movAbs(R9, "fn");
    const size_t movsdDisp = e.here() + 4;
    e.movsd(XMM0, Mem::ripSym("g"));
    e.bind("fn");
    e.ret();

    const uint64_t fnOff = static_cast<uint64_t>(e.codeLabels.at("fn"));
    const uint64_t gOff = static_cast<uint64_t>(e.dataLabels.at("g"));
    const uint64_t strOff = static_cast<uint64_t>(e.dataLabels.at(strLabel));
    check(strOff == 0, "string data offset 0 in ELF test");
    check(gOff == 16, "global data offset 16 in ELF test");
    check(e.data.size() == 24, "ELF test data size 24");
    check(e.code.size() > 0, "ELF test code non-empty");

    Image img = e.buildElf("_start");
    const auto& b = img.bytes;
    const uint64_t page = 0x1000;
    const uint64_t loadBase = 0x400000;

    // Header fields.
    check(b.size() >= 176 && b[0] == 0x7F && b[1] == 'E' && b[2] == 'L' && b[3] == 'F',
          "ELF magic");
    check(b[4] == 2 && b[5] == 1 && b[6] == 1 && b[7] == 0, "ELF ident class/data/version/osabi");
    check(rd16(b, 16) == 2, "e_type = ET_EXEC");
    check(rd16(b, 18) == 62, "e_machine = EM_X86_64 (62)");
    check(rd32(b, 20) == 1, "e_version = 1");
    check(rd64(b, 24) == img.entry, "e_entry matches Image::entry");
    check(rd64(b, 32) == 64, "e_phoff = 64");
    check(rd64(b, 40) == 0, "e_shoff = 0");
    check(rd32(b, 48) == 0, "e_flags = 0");
    check(rd16(b, 52) == 64, "e_ehsize = 64");
    check(rd16(b, 54) == 56, "e_phentsize = 56");
    check(rd16(b, 56) == 2, "e_phnum = 2");
    check(rd16(b, 58) == 0, "e_shentsize = 0");
    check(rd16(b, 60) == 0, "e_shnum = 0");
    check(rd16(b, 62) == 0, "e_shstrndx = 0");

    // Image metadata.
    const uint64_t expectedCodeOff = alignUp64(176, page);
    const uint64_t expectedDataOff = alignUp64(expectedCodeOff + e.code.size(), page);
    check(img.codeFileOffset == expectedCodeOff, "codeFileOffset = alignUp(176, page)");
    check(img.codeBase == loadBase + img.codeFileOffset, "codeBase = loadBase + codeFileOffset");
    check(img.dataFileOffset == expectedDataOff, "dataFileOffset = alignUp(code end, page)");
    check(img.dataBase == loadBase + img.dataFileOffset, "dataBase = loadBase + dataFileOffset");
    check(img.codeSize == e.code.size(), "Image::codeSize");
    check(img.dataSize == e.data.size(), "Image::dataSize");
    check(img.entry == img.codeBase + static_cast<uint64_t>(e.codeLabels.at("_start")),
          "entry = codeBase + entry label offset (0)");
    check(b.size() == img.dataFileOffset + e.data.size(), "file size = data offset + data size");

    // Program headers.
    struct Phdr {
        uint32_t type, flags;
        uint64_t offset, vaddr, paddr, filesz, memsz, align;
    };
    auto readPhdr = [&](size_t off) {
        Phdr p;
        p.type = rd32(b, off + 0);
        p.flags = rd32(b, off + 4);
        p.offset = rd64(b, off + 8);
        p.vaddr = rd64(b, off + 16);
        p.paddr = rd64(b, off + 24);
        p.filesz = rd64(b, off + 32);
        p.memsz = rd64(b, off + 40);
        p.align = rd64(b, off + 48);
        return p;
    };
    const Phdr p0 = readPhdr(64);
    const Phdr p1 = readPhdr(64 + 56);
    check(p0.type == 1 && p1.type == 1, "both phdrs are PT_LOAD; no PT_INTERP");
    check(p0.flags == 5, "seg0 flags R|X");
    check(p1.flags == 6, "seg1 flags R|W");
    check(p0.offset == 0 && p0.vaddr == loadBase && p0.paddr == loadBase,
          "seg0 offset 0 at loadBase");
    check(p0.filesz == expectedCodeOff + e.code.size() && p0.memsz == p0.filesz,
          "seg0 filesz/memsz covers headers+code");
    check(p0.align == page && p1.align == page, "p_align = page");
    check(p1.offset == img.dataFileOffset && p1.vaddr == img.dataBase &&
              p1.paddr == img.dataBase,
          "seg1 maps dataFileOffset at dataBase");
    check(p1.filesz == e.data.size() && p1.memsz == e.data.size(), "seg1 filesz/memsz = data");
    check(p0.offset % p0.align == p0.vaddr % p0.align, "seg0 offset/vaddr congruent");
    check(p1.offset % p1.align == p1.vaddr % p1.align, "seg1 offset/vaddr congruent");
    check(p0.vaddr + p0.memsz <= p1.vaddr, "segments do not overlap in memory");
    check(p0.offset + p0.filesz <= p1.offset, "segments do not overlap in file");
    check(p0.vaddr <= img.entry && img.entry < p0.vaddr + p0.filesz,
          "entry lies in RX segment");
    check(p1.offset + p1.filesz <= b.size(), "seg1 lies in file");

    // Code and data payload bytes.
    for (size_t i = 0; i < e.code.size(); ++i) {
        if (b[img.codeFileOffset + i] != e.code[i]) {
            check(false, "code byte mismatch in ELF at offset " + std::to_string(i));
            break;
        }
    }
    check(true, "code bytes copied into ELF");
    for (size_t i = 0; i < e.data.size(); ++i) {
        if (b[img.dataFileOffset + i] != e.data[i]) {
            check(false, "data byte mismatch in ELF at offset " + std::to_string(i));
            break;
        }
    }
    check(true, "data bytes copied into ELF");

    // Fixup patching.
    const size_t co = static_cast<size_t>(img.codeFileOffset);
    const uint64_t fnAddr = img.codeBase + fnOff;
    const uint64_t gAddr = img.dataBase + gOff;
    auto expectRel = [&](const std::string& what, size_t fieldOff, uint64_t target) {
        const int64_t got = rdS32(b, co + fieldOff);
        const int64_t want = static_cast<int64_t>(target) -
                             static_cast<int64_t>(img.codeBase + fieldOff + 4);
        check(got == want, what + ": disp " + std::to_string(got) + " != " +
                               std::to_string(want));
    };
    expectRel("call rel32", callDisp, fnAddr);
    expectRel("jmp rel32", jmpDisp, fnAddr);
    expectRel("jcc rel32", jccDisp, fnAddr);
    expectRel("leaSymbol RIP disp", leaDisp, gAddr);
    expectRel("movSymbol RIP disp", movSymDisp, gAddr);
    expectRel("movSymbolStore RIP disp", movStoreDisp, gAddr);
    expectRel("movsd RIP disp", movsdDisp, gAddr);
    check(rd64(b, co + movAbsDataImm) == gAddr, "movAbs data absolute address");
    check(rd64(b, co + movAbsCodeImm) == fnAddr, "movAbs code absolute address");

    // -----------------------------------------------------------------------
    // Re-running buildElf with a different loadBase repatches absolute
    // addresses while relative fixups stay identical.
    // -----------------------------------------------------------------------
    Image img2 = e.buildElf("_start", 0x10000000ull);
    check(img2.codeBase == 0x10000000ull + img2.codeFileOffset, "img2 codeBase");
    check(img2.dataBase == 0x10000000ull + img2.dataFileOffset, "img2 dataBase");
    check(img2.entry == img2.codeBase, "img2 entry");
    check(rd64(img2.bytes, static_cast<size_t>(img2.codeFileOffset) + movAbsDataImm) ==
              img2.dataBase + gOff,
          "img2 movAbs data address repatched");
    check(rd64(img2.bytes, static_cast<size_t>(img2.codeFileOffset) + movAbsCodeImm) ==
              img2.codeBase + fnOff,
          "img2 movAbs code address repatched");
    check(rdS32(img2.bytes, static_cast<size_t>(img2.codeFileOffset) + callDisp) ==
              rdS32(b, co + callDisp),
          "img2 call disp unchanged across loadBase");
    check(rdS32(img2.bytes, static_cast<size_t>(img2.codeFileOffset) + leaDisp) ==
              rdS32(b, co + leaDisp),
          "img2 RIP disp unchanged across loadBase");
    check(rd64(b, 24) == img.entry && rd64(img2.bytes, 24) == img2.entry,
          "first image keeps its own entry after second buildElf");
    check(rd64(b, co + movAbsDataImm) == gAddr,
          "first image bytes unchanged by second buildElf");

    // -----------------------------------------------------------------------
    // Entry at a non-zero code offset.
    // -----------------------------------------------------------------------
    {
        Asm a;
        a.nop();
        a.bind("_start");
        a.movImm(RAX, 231);
        a.movImm(RDI, 0);
        a.syscall();
        Image im = a.buildElf("_start");
        check(im.codeBase == 0x401000, "nonzero-entry codeBase");
        check(im.entry == im.codeBase + 1, "entry = codeBase + 1");
        check(rd64(im.bytes, 24) == im.codeBase + 1, "e_entry = codeBase + 1");
        check(im.bytes[static_cast<size_t>(im.codeFileOffset)] == 0x90, "nop before entry");
    }

    // -----------------------------------------------------------------------
    // Empty data segment is kept valid via a 1-byte payload.
    // -----------------------------------------------------------------------
    {
        Asm a;
        a.bind("_start");
        a.movImm(RAX, 231);
        a.movImm(RDI, 0);
        a.syscall();
        Image im = a.buildElf("_start");
        check(im.dataSize == 0, "empty data: Image::dataSize = 0");
        check(im.dataFileOffset == alignUp64(im.codeFileOffset + im.codeSize, 0x1000),
              "empty data: dataFileOffset aligned");
        check(im.bytes.size() == im.dataFileOffset + 1, "empty data: 1-byte RW payload");
        check(im.bytes[static_cast<size_t>(im.dataFileOffset)] == 0,
              "empty data: payload byte is zero");
        check(rd64(im.bytes, 64 + 56 + 32) == 1 && rd64(im.bytes, 64 + 56 + 40) == 1,
              "empty data: seg1 filesz/memsz = 1");
    }

    // -----------------------------------------------------------------------
    // Custom page alignment (2 MiB) and custom loadBase.
    // -----------------------------------------------------------------------
    {
        Asm a;
        a.bind("_start");
        a.addGlobal("g", 0x1234);
        const size_t leaAt = a.here() + 3;
        a.leaSymbol(RBX, "g");
        const size_t absAt = a.here() + 2;
        a.movAbs(RAX, "g");
        a.movImm(RAX, 231);
        a.movImm(RDI, 0);
        a.syscall();
        const uint64_t bigPage = 0x200000;
        const uint64_t base = 0x20000000ull;
        Image im = a.buildElf("_start", base, bigPage);
        const uint64_t codeOff = alignUp64(176, bigPage);
        const uint64_t dataOff = alignUp64(codeOff + a.code.size(), bigPage);
        check(im.codeFileOffset == codeOff && im.codeFileOffset == bigPage,
              "2MiB-aligned codeFileOffset");
        check(im.codeBase == base + codeOff, "2MiB-aligned codeBase");
        check(im.dataFileOffset == dataOff && im.dataFileOffset == bigPage * 2,
              "2MiB-aligned dataFileOffset");
        check(im.dataBase == base + dataOff, "2MiB-aligned dataBase");
        check(im.bytes.size() == dataOff + a.data.size(), "2MiB image size");
        check(rd64(im.bytes, 64 + 48) == bigPage && rd64(im.bytes, 64 + 56 + 48) == bigPage,
              "p_align = 2MiB");
        const uint64_t bigGAddr = im.dataBase + static_cast<uint64_t>(a.dataLabels.at("g"));
        check(rd64(im.bytes, static_cast<size_t>(im.codeFileOffset) + absAt) == bigGAddr,
              "custom base: movAbs patched to custom dataBase");
        const int64_t bigLeaDisp = rdS32(im.bytes, static_cast<size_t>(im.codeFileOffset) + leaAt);
        const int64_t wantLea = static_cast<int64_t>(bigGAddr) -
                                static_cast<int64_t>(im.codeBase + leaAt + 4);
        check(bigLeaDisp == wantLea, "custom base: RIP disp includes 2MiB segment gap");
        check(rd64(im.bytes, 24) == im.codeBase, "custom base: entry");
    }

    // -----------------------------------------------------------------------
    // Error paths
    // -----------------------------------------------------------------------
    {
        // Missing / wrong entry label.
        Asm a;
        a.bind("x");
        a.nop();
        checkThrows<std::runtime_error>([&] { a.buildElf("_start"); },
                                        "missing entry label throws runtime_error");
    }
    {
        Asm a;
        a.bind("_start");
        a.addGlobal("g", 0);
        checkThrows<std::runtime_error>([&] { a.buildElf("g"); },
                                        "data label as entry throws runtime_error");
    }
    {
        Asm a;
        a.bind("_start");
        a.nop();
        a.bind("end");
        checkThrows<std::runtime_error>([&] { a.buildElf("end"); },
                                        "entry label past code end throws runtime_error");
    }
    {
        Asm a;
        a.bind("_start");
        checkThrows<std::runtime_error>([&] { a.buildElf("_start"); },
                                        "empty code entry throws runtime_error");
    }
    {
        Asm a;
        a.bind("_start");
        a.movAbs(RAX, "ghost");
        a.movImm(RAX, 231);
        a.movImm(RDI, 0);
        a.syscall();
        checkThrows<std::runtime_error>([&] { a.buildElf("_start"); },
                                        "undefined symbol throws runtime_error");
    }
    {
        Asm a;
        a.bind("_start");
        a.addGlobal("g", 0);
        a.jmp("g");
        checkThrows<std::runtime_error>([&] { a.buildElf("_start"); },
                                        "branch to data symbol throws runtime_error");
    }
    {
        Asm a;
        a.bind("_start");
        a.addGlobal("d", 0);
        a.leaSymbol(RAX, "d");
        a.movImm(RAX, 231);
        a.movImm(RDI, 0);
        a.syscall();
        // pageAlign 4 GiB -> data segment is >2 GiB away from code: RIP rel32
        // out of range.  (Fixups are patched before image allocation.)
        checkThrows<std::runtime_error>(
            [&] { a.buildElf("_start", 0, 0x100000000ull); },
            "rel32 out of range throws runtime_error");
    }
    {
        Asm a;
        a.bind("_start");
        a.nop();
        checkThrows<std::invalid_argument>([&] { a.buildElf("_start", 0x400000, 0x800); },
                                           "pageAlign < 0x1000 throws invalid_argument");
        checkThrows<std::invalid_argument>([&] { a.buildElf("_start", 0x400000, 0x1800); },
                                           "non-power-of-two pageAlign throws invalid_argument");
        checkThrows<std::invalid_argument>([&] { a.buildElf("_start", 0x400000, 0); },
                                           "pageAlign 0 throws invalid_argument");
        checkThrows<std::invalid_argument>([&] { a.buildElf("_start", 0x400001, 0x1000); },
                                           "misaligned loadBase throws invalid_argument");
    }

    // Invalid instruction operands / labels.
    {
        Asm a;
        checkThrows<std::invalid_argument>([&] { a.mov(16, RAX); }, "mov reg 16 throws");
        checkThrows<std::invalid_argument>([&] { a.mov(RAX, -1); }, "mov reg -1 throws");
        checkThrows<std::invalid_argument>([&] { a.push(16); }, "push reg 16 throws");
        checkThrows<std::invalid_argument>([&] { a.pop(-1); }, "pop reg -1 throws");
        checkThrows<std::invalid_argument>([&] { a.movImm(16, 0); }, "movImm reg 16 throws");
        checkThrows<std::invalid_argument>([&] { a.inc(16); }, "inc reg 16 throws");
        checkThrows<std::invalid_argument>([&] { a.movzx8(16, RAX); },
                                           "movzx8 dst 16 throws");
        checkThrows<std::invalid_argument>([&] { a.movsx32(RAX, 16); },
                                           "movsx32 src 16 throws");
        checkThrows<std::invalid_argument>([&] { a.jmpReg(16); }, "jmpReg 16 throws");
        checkThrows<std::invalid_argument>([&] { a.callReg(-1); }, "callReg -1 throws");
        checkThrows<std::invalid_argument>([&] { a.movAbs(16, "x"); },
                                           "movAbs reg 16 throws");
        checkThrows<std::invalid_argument>([&] { a.movAbs(RAX, ""); },
                                           "movAbs empty symbol throws");
        checkThrows<std::invalid_argument>([&] { a.bind(""); }, "bind empty label throws");
        checkThrows<std::invalid_argument>([&] { a.dataBind(""); },
                                           "dataBind empty label throws");
        checkThrows<std::invalid_argument>([&] { a.addGlobal("", 0); },
                                           "addGlobal empty name throws");
        checkThrows<std::invalid_argument>([&] { a.jmp(""); }, "jmp empty label throws");
        checkThrows<std::invalid_argument>([&] { a.call(""); }, "call empty label throws");
        checkThrows<std::invalid_argument>([&] { a.jcc(static_cast<Cond>(16), "x"); },
                                           "jcc invalid cond throws");
        checkThrows<std::invalid_argument>([&] { a.setcc(static_cast<Cond>(16), RAX); },
                                           "setcc invalid cond throws");
        checkThrows<std::invalid_argument>([&] { a.cmov(static_cast<Cond>(16), RAX, RBX); },
                                           "cmov invalid cond throws");
    }
    {
        Asm a;
        Mem none;
        checkThrows<std::invalid_argument>([&] { a.mov(RAX, none); },
                                           "mem with no base/index throws");
        checkThrows<std::invalid_argument>([&] { a.mov(RAX, Mem::at(16)); },
                                           "mem base 16 throws");
        Mem badIdx = Mem::at(RBX);
        badIdx.index = 16;
        checkThrows<std::invalid_argument>([&] { a.mov(RAX, badIdx); },
                                           "mem index 16 throws");
        Mem rspIdx = Mem::indexed(RBX, RSP, 1);
        checkThrows<std::invalid_argument>([&] { a.mov(RAX, rspIdx); },
                                           "RSP index throws");
        Mem badScale = Mem::indexed(RBX, RCX, 3);
        checkThrows<std::invalid_argument>([&] { a.mov(RAX, badScale); },
                                           "SIB scale 3 throws");
        Mem nonRipSym = Mem::at(RBX);
        nonRipSym.symbol = "s";
        checkThrows<std::invalid_argument>([&] { a.mov(RAX, nonRipSym); },
                                           "symbol on non-RIP mem throws");
        Mem ripBase = Mem::ripDisp(0);
        ripBase.base = RBX;
        checkThrows<std::invalid_argument>([&] { a.mov(RAX, ripBase); },
                                           "RIP mem with base throws");
        Mem ripDispSym = Mem::ripSym("s");
        ripDispSym.disp = 8;
        checkThrows<std::invalid_argument>([&] { a.mov(RAX, ripDispSym); },
                                           "RIP symbol with nonzero disp throws");
        Mem ripIndex = Mem::ripDisp(0);
        ripIndex.index = RCX;
        checkThrows<std::invalid_argument>([&] { a.mov(RAX, ripIndex); },
                                           "RIP mem with index throws");
        checkThrows<std::invalid_argument>([&] { a.lea(RAX, -1, 0); },
                                           "lea no base/index throws");
    }
    {
        Asm a;
        checkThrows<std::invalid_argument>([&] { a.movqToXmm(16, RAX); },
                                           "movqToXmm xmm 16 throws");
        checkThrows<std::invalid_argument>([&] { a.movqFromXmm(RAX, 16); },
                                           "movqFromXmm xmm 16 throws");
        checkThrows<std::invalid_argument>([&] { a.addsd(XMM0, 16); },
                                           "addsd xmm 16 throws");
        checkThrows<std::invalid_argument>([&] { a.cvtsi2sd(16, RAX); },
                                           "cvtsi2sd xmm 16 throws");
        checkThrows<std::invalid_argument>([&] { a.cvttsd2si(RAX, 16); },
                                           "cvttsd2si xmm 16 throws");
        checkThrows<std::invalid_argument>(
            [&] { a.roundsd(XMM0, XMM1, static_cast<RoundMode>(4)); },
            "roundsd mode 4 throws");
        checkThrows<std::invalid_argument>([&] { a.movsd(16, XMM0); },
                                           "movsd xmm 16 throws");
    }

    // Condition helpers.
    check(invertCond(E) == NE && invertCond(L) == GE && invertCond(B) == AE,
          "invertCond pairings");
    check(swapCond(L) == G && swapCond(GE) == LE && swapCond(B) == A,
          "swapCond pairings");
}

// ---------------------------------------------------------------------------
// ELF fixtures
// ---------------------------------------------------------------------------

struct RunExpect {
    bool enabled = false;
    std::string stdOut;
    int exitCode = 0;
};

struct FixtureMeta {
    std::string name;
    std::string entryLabel;
    uint64_t loadBase = 0;
    uint64_t pageAlign = 0;
    Image img;
    std::map<std::string, int64_t> codeLabels;
    std::map<std::string, int64_t> dataLabels;
    std::map<std::string, std::string> strings;  // label -> expected string content
    std::vector<std::string> checks;             // prog.elf: check id (1-based) -> description
    RunExpect run;
};

// Builds the fixture metadata from an Asm whose code/data/fixups are final.
FixtureMeta makeFixture(const std::string& name, Asm& a, const std::string& entryLabel,
                        uint64_t loadBase, uint64_t pageAlign,
                        const std::map<std::string, std::string>& strings, RunExpect run,
                        std::vector<std::string> checks = {}) {
    FixtureMeta fx;
    fx.name = name;
    fx.entryLabel = entryLabel;
    fx.loadBase = loadBase;
    fx.pageAlign = pageAlign;
    fx.img = a.buildElf(entryLabel, loadBase, pageAlign);
    fx.codeLabels = a.codeLabels;
    fx.dataLabels = a.dataLabels;
    fx.strings = strings;
    fx.checks = std::move(checks);
    fx.run = std::move(run);
    return fx;
}

// hello.elf: default layout (loadBase 0x400000, 4 KiB pages).  Writes a Hydrogen
// string from the data segment via write(2) (using movAbs to form the buffer
// address, movSymbol for the length header and syscall) and exits with 42.
FixtureMeta buildHelloFixture() {
    Asm a;
    const std::string msg = a.addString("Hello, x86-64!\n");
    a.bind("_start");
    a.movImm(RAX, 1);      // SYS_write
    a.movImm(RDI, 1);      // stdout
    a.movAbs(RSI, msg);    // absolute 64-bit address of the length header
    a.addImm(RSI, 8);      // H strings: characters start at label+8
    a.movSymbol(RDX, msg); // length header (RIP-relative load)
    a.syscall();
    a.movImm(RAX, 231);    // SYS_exit_group
    a.movImm(RDI, 42);
    a.syscall();
    a.ud2();               // unreachable; keeps ud2 in an executable image
    RunExpect run;
    run.enabled = true;
    run.stdOut = "Hello, x86-64!\n";
    run.exitCode = 42;
    return makeFixture("hello.elf", a, "_start", 0x400000, 0x1000,
                       {{msg, "Hello, x86-64!\n"}}, run);
}

// minimal.elf: no data at all.  Verifies the empty-data policy (the RW segment
// is kept valid with a 1-byte zero payload) and a smallest-possible program
// under qemu: exit_group(5).
FixtureMeta buildMinimalFixture() {
    Asm a;
    a.bind("_start");
    a.movImm(RAX, 231);
    a.movImm(RDI, 5);
    a.syscall();
    RunExpect run;
    run.enabled = true;
    run.stdOut = "";
    run.exitCode = 5;
    return makeFixture("minimal.elf", a, "_start", 0x400000, 0x1000, {}, run);
}

// atomic.elf: xchg and lock cmpxchg semantics (old-value result, ZF on
// success/failure, RAX loading the current memory value on failure, and a
// compare-exchange increment loop). Exits 13 on success, or the failing check
// id (1..4) in R14 on failure.
FixtureMeta buildAtomicFixture() {
    Asm a;
    const std::string msg = a.addString("atomic-ok\n");
    a.addGlobal("atom_word", 3);
    a.bind("_start");
    const std::string fail = a.newLabel("atom_fail");
    const std::string loop = a.newLabel("atom_loop");
    const std::string done = a.newLabel("atom_done");
    // xchg: RAX=5, [word]=3 -> RAX=3, [word]=5.
    a.movImm(R14, 1);
    a.movImm(RAX, 5);
    a.xchg(Mem::ripSym("atom_word"), RAX);
    a.cmpImm(RAX, 3);
    a.jcc(NE, fail);
    a.movSymbol(RAX, "atom_word");
    a.cmpImm(RAX, 5);
    a.jcc(NE, fail);
    // cmpxchg success: expected RAX=5 matches, src RCX=9 -> ZF=1, RAX=5,
    // [word]=9.
    a.movImm(R14, 2);
    a.movImm(RAX, 5);
    a.movImm(RCX, 9);
    a.cmpxchg(Mem::ripSym("atom_word"), RCX);
    a.jcc(NE, fail);
    a.cmpImm(RAX, 5);
    a.jcc(NE, fail);
    a.movSymbol(RAX, "atom_word");
    a.cmpImm(RAX, 9);
    a.jcc(NE, fail);
    // cmpxchg failure: expected RAX=4 != 9 -> ZF=0, RAX=9, [word]=9.
    a.movImm(R14, 3);
    a.movImm(RAX, 4);
    a.movImm(RCX, 11);
    a.cmpxchg(Mem::ripSym("atom_word"), RCX);
    a.jcc(E, fail);
    a.cmpImm(RAX, 9);
    a.jcc(NE, fail);
    a.movSymbol(RAX, "atom_word");
    a.cmpImm(RAX, 9);
    a.jcc(NE, fail);
    // CAS increment loop: [word] 9 -> 19, one by one.
    a.movImm(R14, 4);
    a.movSymbol(RAX, "atom_word");
    a.bind(loop);
    a.cmpImm(RAX, 19);
    a.jcc(E, done);
    a.lea(RCX, RAX, 1);
    a.cmpxchg(Mem::ripSym("atom_word"), RCX);
    a.jcc(NE, loop);  // failure: RAX reloaded with the current value
    a.addImm(RAX, 1);  // success: RAX still holds the old value
    a.jmp(loop);
    a.bind(done);
    a.movSymbol(RAX, "atom_word");
    a.cmpImm(RAX, 19);
    a.jcc(NE, fail);
    // Write "atomic-ok\n" and exit 13.
    a.movImm(RAX, 1);
    a.movImm(RDI, 1);
    a.leaSymbol(RSI, msg);
    a.addImm(RSI, 8);
    a.movSymbol(RDX, msg);
    a.syscall();
    a.movImm(RAX, 231);
    a.movImm(RDI, 13);
    a.syscall();
    a.bind(fail);
    a.movImm(RAX, 231);
    a.mov(RDI, R14);
    a.syscall();
    a.ud2();
    RunExpect run;
    run.enabled = true;
    run.stdOut = "atomic-ok\n";
    run.exitCode = 13;
    return makeFixture("atomic.elf", a, "_start", 0x400000, 0x1000,
                       {{msg, "atomic-ok\n"}}, run);
}

// layout.elf: custom loadBase (0x10000000) and 64 KiB page alignment, a
// non-zero entry offset, RIP-relative leaSymbol/movSymbol/movSymbolStore to
// data symbols (crossing the 64 KiB segment gap), an H string and a global.
// Writes "layout-ok\n", increments and verifies a global, exits with 9.
FixtureMeta buildLayoutFixture() {
    Asm a;
    const std::string msg = a.addString("layout-ok\n");
    a.addGlobal("g_value", 1234);
    a.nop();  // dead byte before entry: entry label is at code offset 1
    a.bind("_start");
    a.movImm(RAX, 1);
    a.movImm(RDI, 1);
    a.leaSymbol(RSI, msg);  // RIP-relative LEA across the segment gap
    a.addImm(RSI, 8);
    a.movSymbol(RDX, msg);
    a.syscall();
    // g_value = g_value + 1; verify read-back; exit 1 on mismatch.
    a.movSymbol(RAX, "g_value");
    a.addImm(RAX, 1);
    a.movSymbolStore("g_value", RAX);
    a.movSymbol(RDI, "g_value");
    a.cmp(RAX, RDI);
    const std::string ok = a.newLabel("lok");
    a.jcc(E, ok);
    a.movImm(RAX, 231);
    a.movImm(RDI, 1);
    a.syscall();
    a.bind(ok);
    a.movImm(RAX, 231);
    a.movImm(RDI, 9);
    a.syscall();
    RunExpect run;
    run.enabled = true;
    run.stdOut = "layout-ok\n";
    run.exitCode = 9;
    return makeFixture("layout.elf", a, "_start", 0x10000000ull, 0x10000, {{msg, "layout-ok\n"}},
                       run);
}

// prog.elf: self-checking semantic program.  Every check loads a unique id into
// R14; the shared fail label exits with that id, so a failed run's exit status
// identifies the failing check in the manifest's "checks" list.  On success it
// writes "ok\n" and exits 0.  Covers integer ALU/div/shifts, all 16 condition
// codes (jcc + setcc), cmov, movImm variants, mov32/movzx/movsx, byte ops,
// indexed/SIB memory, globals/strings, push/pop, calls/recursion, frame
// placeholder, callReg/jmpReg, SSE2 doubles (add/sub/mul/div/sqrt, conversions,
// movq, movsd, xorpd/andpd, ucomisd flags) and SSE4.1 roundsd.
FixtureMeta buildProgFixture() {
    Asm a;
    const std::string msgOk = a.addString("ok\n");
    const std::string msgHello = a.addString("Hello");
    const std::string bufBytes = a.addBytes(std::string(8, '\0'));
    const std::string byteNeg = a.addBytes(std::string("\x80\x7f", 2));
    a.addGlobal("g_counter", 0);
    a.dataBind("g_arr");
    a.dataQword(10);
    a.dataQword(20);
    a.dataQword(30);
    auto bits = [](double d) { return std::bit_cast<uint64_t>(d); };
    const std::string c25 = a.addQword(bits(2.5));
    const std::string c125 = a.addQword(bits(1.25));
    const std::string c40 = a.addQword(bits(4.0));
    const std::string c90 = a.addQword(bits(9.0));
    const std::string c144 = a.addQword(bits(144.0));
    const std::string c130 = a.addQword(bits(13.0));
    const std::string c35 = a.addQword(bits(3.5));
    const std::string cNeg25 = a.addQword(bits(-2.5));
    const std::string cSignMask = a.addQword(0x8000000000000000ull);
    const std::string cAbsMask = a.addQword(0x7FFFFFFFFFFFFFFFull);
    const std::string cNaN = a.addQword(0x7FF8000000000000ull);

    a.bind("_start");
    const std::string failLabel = a.newLabel("fail");
    std::vector<std::string> checks;
    auto beginCheck = [&](const std::string& name) {
        checks.push_back(name);
        a.movImm(R14, static_cast<uint64_t>(checks.size()));
    };
    auto finishRax = [&](int64_t expected) {
        a.movImm(RDI, static_cast<uint64_t>(expected));
        a.cmp(RAX, RDI);
        a.jcc(NE, failLabel);
    };
    auto checkRax = [&](const std::string& name, int64_t expected) {
        beginCheck(name);
        finishRax(expected);
    };
    auto toIntCheck = [&](const std::string& name, int xmm, int64_t expected) {
        beginCheck(name);
        a.cvttsd2si(RAX, xmm);
        finishRax(expected);
    };
    auto checkJcc = [&](const std::string& name, Cond c, int64_t lhs, int64_t rhs,
                        bool taken) {
        beginCheck(name);
        a.movImm(RAX, static_cast<uint64_t>(lhs));
        a.movImm(RDI, static_cast<uint64_t>(rhs));
        a.cmp(RAX, RDI);
        if (taken) {
            const std::string ok = a.newLabel("jok");
            a.jcc(c, ok);
            a.jmp(failLabel);
            a.bind(ok);
        } else {
            a.jcc(c, failLabel);
        }
    };
    auto checkSetcc = [&](const std::string& name, Cond c, int64_t lhs, int64_t rhs,
                          int expected) {
        beginCheck(name);
        a.movImm(RAX, static_cast<uint64_t>(lhs));
        a.movImm(RDI, static_cast<uint64_t>(rhs));
        a.cmp(RAX, RDI);
        a.setcc(c, R8);
        a.movzx8(RAX, R8);
        finishRax(expected);
    };
    auto checkUcomisd = [&](const std::string& name, int lhsXmm, int rhsXmm, Cond c,
                            int expected) {
        beginCheck(name);
        a.ucomisd(lhsXmm, rhsXmm);
        a.setcc(c, R8);
        a.movzx8(RAX, R8);
        finishRax(expected);
    };

    const int64_t i64min = std::numeric_limits<int64_t>::min();

    // --- movImm variants ---------------------------------------------------
    a.movImm(RAX, 0);
    checkRax("movImm 0", 0);
    a.movImm(RAX, 0xFFFFFFFFull);
    checkRax("movImm 0xffffffff zero-extends", 4294967295LL);
    a.movImm(RAX, static_cast<uint64_t>(-1));
    checkRax("movImm -1 sign-extends", -1);
    a.movImm(RAX, static_cast<uint64_t>(-2147483648LL));
    checkRax("movImm INT32_MIN sign-extends", -2147483648LL);
    a.movImm(RAX, 0x1122334455667788ull);
    checkRax("movImm movabs", 0x1122334455667788LL);
    a.movImm(R15, 0x1122334455667788ull);
    a.mov(RAX, R15);
    checkRax("movImm movabs r15", 0x1122334455667788LL);
    a.movImm(R8, 0x12345678ull);
    a.mov(RAX, R8);
    checkRax("movImm r8d zero-extends", 0x12345678LL);
    a.movImm(RAX, static_cast<uint64_t>(i64min));
    checkRax("movImm INT64_MIN", i64min);

    // --- mov32 / movzx / movsx ---------------------------------------------
    a.movImm(RBX, static_cast<uint64_t>(-1));
    a.mov32(RAX, RBX);
    checkRax("mov32 zero-extends", 4294967295LL);
    a.mov32Imm(R8, 0xDEADBEEFu);
    a.mov(RAX, R8);
    checkRax("mov32Imm", 0xDEADBEEFLL);
    a.movImm(RAX, 0x1FF);
    a.movzx8(RAX, RAX);
    checkRax("movzx8 low byte", 0xFF);
    a.movImm(R9, 0x80);
    a.movsx8(RAX, R9);
    checkRax("movsx8 from r9b", -128);
    a.movImm(R10, 0x1FF);
    a.movzx8(RAX, R10);
    checkRax("movzx8 from r10b", 0xFF);
    a.movImm(RAX, 0xFFFFFFFFull);
    a.movsx32(RAX, RAX);
    checkRax("movsx32 negative", -1);
    a.movImm(R11, 0x7FFFFFFF);
    a.movsx32(RAX, R11);
    checkRax("movsx32 positive", 0x7FFFFFFFLL);
    a.leaSymbol(RBX, byteNeg);
    a.movsx8(RAX, Mem::at(RBX, 0));
    checkRax("movsx8 mem 0x80", -128);
    a.movzx8(RAX, Mem::at(RBX, 0));
    checkRax("movzx8 mem 0x80", 128);
    a.movsx8(RAX, Mem::at(RBX, 1));
    checkRax("movsx8 mem 0x7f", 127);

    // --- integer ALU -------------------------------------------------------
    a.movImm(RAX, 40);
    a.movImm(RBX, 2);
    a.add(RAX, RBX);
    checkRax("add", 42);
    a.addImm(RAX, -50);
    checkRax("addImm -50", -8);
    a.movImm(RAX, 100);
    a.sub(RAX, RBX);
    checkRax("sub", 98);
    a.subImm(RAX, 1000);
    checkRax("subImm 1000", -902);
    a.movImm(RAX, 0xF0F0);
    a.movImm(RBX, 0x0FF0);
    a.and_(RAX, RBX);
    checkRax("and", 0x00F0);
    a.or_(RAX, RBX);
    checkRax("or", 0x0FF0);
    a.xor_(RAX, RBX);
    checkRax("xor", 0);
    a.xorImm(RAX, 0x1234);
    checkRax("xorImm", 0x1234);
    a.andImm(RAX, 0xFF);
    checkRax("andImm", 0x34);
    a.orImm(RAX, 0x100);
    checkRax("orImm", 0x134);
    a.movImm(RAX, 7);
    a.movImm(RBX, 6);
    a.imul(RAX, RBX);
    checkRax("imul reg", 42);
    a.imulImm(RAX, 10);
    checkRax("imulImm", 420);
    a.imul(RAX, RBX, 3);
    checkRax("imul 3-operand", 18);
    a.movImm(RAX, 5);
    a.neg(RAX);
    checkRax("neg", -5);
    a.not_(RAX);
    checkRax("not", 4);
    a.inc(RAX);
    checkRax("inc", 5);
    a.dec(RAX);
    checkRax("dec", 4);
    a.movImm(RAX, 1);
    a.shlImm(RAX, 4);
    checkRax("shlImm", 16);
    a.shrImm(RAX, 2);
    checkRax("shrImm", 4);
    a.sarImm(RAX, 1);
    checkRax("sarImm", 2);
    a.movImm(RAX, 3);
    a.movImm(RCX, 5);
    a.shlCl(RAX);
    checkRax("shlCl", 96);
    a.shrCl(RAX);
    checkRax("shrCl", 3);
    a.movImm(RAX, 96);
    a.sarCl(RAX);
    checkRax("sarCl positive 96 >> 5 = 3", 3);
    a.movImm(RAX, static_cast<uint64_t>(-16));
    a.movImm(RCX, 2);
    a.sarCl(RAX);
    checkRax("sarCl negative", -4);

    // --- division / sign extension -----------------------------------------
    a.movImm(RAX, 100);
    a.movImm(RBX, 7);
    a.cqo();
    a.idiv(RBX);
    checkRax("idiv quotient", 14);
    a.mov(RAX, RDX);
    checkRax("idiv remainder", 2);
    a.movImm(RAX, static_cast<uint64_t>(-100));
    a.cqo();
    a.idiv(RBX);
    checkRax("idiv negative quotient", -14);
    a.mov(RAX, RDX);
    checkRax("idiv negative remainder", -2);
    a.movImm(RAX, 100);
    a.xor_(RDX, RDX);
    a.div(RBX);
    checkRax("div unsigned quotient", 14);
    a.mov(RAX, RDX);
    checkRax("div unsigned remainder", 2);
    a.movImm(RAX, static_cast<uint64_t>(-5));
    a.cqo();
    a.mov(RAX, RDX);
    checkRax("cqo sign-fills rdx", -1);
    a.movImm(RAX, static_cast<uint64_t>(-5));
    a.cdq();
    a.mov(RAX, RDX);
    checkRax("cdq zero-extends edx into rdx", 4294967295LL);

    // --- test / cmp immediate flag checks ----------------------------------
    a.movImm(RAX, 0x10);
    a.testImm(RAX, 0x10);
    a.setcc(NE, R8);
    a.movzx8(RAX, R8);
    checkRax("testImm nonzero (ZF=0)", 1);
    a.movImm(RAX, 0x10);
    a.testImm(RAX, 0x01);
    a.setcc(E, R8);
    a.movzx8(RAX, R8);
    checkRax("testImm zero (ZF=1)", 1);
    a.movImm(RAX, 0x0F);
    a.movImm(RBX, 0x10);
    a.test(RAX, RBX);
    a.setcc(E, R8);
    a.movzx8(RAX, R8);
    checkRax("test reg zero (ZF=1)", 1);
    a.movImm(RAX, 5);
    a.cmpImm(RAX, 5);
    a.setcc(E, R8);
    a.movzx8(RAX, R8);
    checkRax("cmpImm equal (ZF=1)", 1);

    // --- all 16 condition codes: jcc and setcc -----------------------------
    struct CondCase {
        Cond c;
        int64_t lhs;
        int64_t rhs;
        bool result;
        const char* desc;
    };
    const std::vector<CondCase> condCases = {
        {O, i64min, 1, true, "overflow: INT64_MIN - 1"},
        {O, 1, 1, false, "no overflow: 1 - 1"},
        {NO, 1, 1, true, "no overflow: 1 - 1"},
        {NO, i64min, 1, false, "overflow: INT64_MIN - 1"},
        {B, 1, -1, true, "unsigned below: 1 < 0xff..ff"},
        {B, -1, 1, false, "unsigned not below: 0xff..ff vs 1"},
        {AE, -1, 1, true, "unsigned above-or-equal: 0xff..ff vs 1"},
        {AE, 1, -1, false, "unsigned below: 1 < 0xff..ff"},
        {E, 5, 5, true, "equal"},
        {E, 5, 6, false, "not equal"},
        {NE, 5, 6, true, "not equal"},
        {NE, 5, 5, false, "equal"},
        {BE, 1, -1, true, "unsigned below-or-equal: 1 <= 0xff..ff"},
        {BE, 5, 5, true, "equal is below-or-equal"},
        {BE, -1, 1, false, "unsigned above: 0xff..ff vs 1"},
        {A, -1, 1, true, "unsigned above: 0xff..ff > 1"},
        {A, 1, -1, false, "unsigned below: 1 < 0xff..ff"},
        {A, 5, 5, false, "equal is not above"},
        {S, -1, 0, true, "sign set: -1 - 0"},
        {S, 1, 0, false, "sign clear: 1 - 0"},
        {NS, 1, 0, true, "sign clear: 1 - 0"},
        {NS, -1, 0, false, "sign set: -1 - 0"},
        {P, 5, 5, true, "parity even: result 0x00"},
        {P, 1, 0, false, "parity odd: result 0x01"},
        {NP, 1, 0, true, "parity odd: result 0x01"},
        {NP, 5, 5, false, "parity even: result 0x00"},
        {L, -3, 2, true, "signed less: -3 < 2"},
        {L, 2, -3, false, "signed greater: 2 vs -3"},
        {GE, 2, -3, true, "signed greater-or-equal: 2 >= -3"},
        {GE, -3, 2, false, "signed less: -3 < 2"},
        {GE, 5, 5, true, "equal is >="},
        {LE, -3, 2, true, "signed less-or-equal: -3 <= 2"},
        {LE, 2, -3, false, "signed greater: 2 vs -3"},
        {LE, 5, 5, true, "equal is <="},
        {G, 2, -3, true, "signed greater: 2 > -3"},
        {G, -3, 2, false, "signed less: -3 vs 2"},
        {G, 5, 5, false, "equal is not greater"},
    };
    for (const CondCase& cc : condCases) {
        checkJcc(std::string("j") + condSuffix(cc.c) + ": " + cc.desc, cc.c, cc.lhs, cc.rhs,
                 cc.result);
        checkSetcc(std::string("set") + condSuffix(cc.c) + ": " + cc.desc, cc.c, cc.lhs,
                   cc.rhs, cc.result ? 1 : 0);
    }

    // --- cmov --------------------------------------------------------------
    a.movImm(RAX, 10);
    a.movImm(RBX, 20);
    a.cmp(RAX, RBX);
    a.cmov(L, RAX, RBX);
    checkRax("cmov taken (10 < 20 -> 20)", 20);
    a.movImm(RAX, 20);
    a.movImm(RBX, 10);
    a.cmp(RAX, RBX);
    a.cmov(L, RAX, RBX);
    checkRax("cmov not taken (20 < 10 false)", 20);
    a.movImm(R10, 5);
    a.movImm(R11, 9);
    a.cmp(R10, R11);
    a.cmov(G, R10, R11);
    a.mov(RAX, R10);
    checkRax("cmov extended regs (5 > 9 false)", 5);
    a.movImm(R10, 9);
    a.movImm(R11, 5);
    a.cmp(R10, R11);
    a.cmov(G, R10, R11);
    a.mov(RAX, R10);
    checkRax("cmov extended regs (9 > 5 -> 5)", 5);

    // --- globals / arrays / strings / byte memory / RSP-relative ------------
    a.movSymbol(RAX, "g_counter");
    checkRax("global initial value", 0);
    a.movImm(RDI, 42);
    a.movSymbolStore("g_counter", RDI);
    a.movSymbol(RAX, "g_counter");
    checkRax("global store/load via RIP", 42);
    a.leaSymbol(RBX, "g_arr");
    a.movImm(RCX, 1);
    a.mov(RAX, Mem::indexed(RBX, RCX, 8));
    checkRax("indexed array load [base+index*8]", 20);
    a.movImm(RAX, 99);
    a.movImm(RCX, 2);
    a.mov(Mem::indexed(RBX, RCX, 8), RAX);
    a.mov(RAX, Mem::at(RBX, 16));
    checkRax("indexed array store", 99);
    a.movAbs(R8, "g_arr");
    a.mov(RAX, Mem::at(R8, 0));
    checkRax("movAbs data address", 10);
    a.lea(RDI, RBX, 16);
    a.mov(RAX, Mem::at(RDI, 0));
    checkRax("lea address", 99);
    a.movLoad(RAX, RBX, 8);
    checkRax("movLoad alias", 20);
    a.movImm(RAX, 55);
    a.movStore(RBX, 0, RAX);
    a.ldr(RAX, RBX, 0);
    checkRax("movStore/ldr alias", 55);

    a.movSymbol(RAX, msgHello);
    checkRax("H string length header", 5);
    a.leaSymbol(RBX, msgHello);
    a.addImm(RBX, 8);
    a.ldrb(RAX, RBX, 0);
    checkRax("H string first char (H)", 'H');
    a.movImm(RCX, 4);
    a.ldrb(RAX, Mem::indexed(RBX, RCX, 1));
    checkRax("H string indexed char (o)", 'o');

    a.leaSymbol(RBX, bufBytes);
    a.movImm(RCX, 2);
    a.movImm(RAX, 0x41);
    a.strb(RAX, Mem::indexed(RBX, RCX, 1));
    a.ldrb(RAX, Mem::indexed(RBX, RCX, 1));
    checkRax("strb/ldrb indexed byte", 0x41);
    a.movImm(R8, 0x42);
    a.strb(R8, RBX, 3);
    a.ldrb(RAX, RBX, 3);
    checkRax("strb r8b", 0x42);
    a.movImm(RDI, 0x43);
    a.strb(RDI, RBX, 4);
    a.ldrb(RAX, RBX, 4);
    checkRax("strb dil", 0x43);

    a.addImm(RSP, -16);
    a.movImm(RAX, 0x777);
    a.str(RAX, RSP, 8);
    a.ldr(RDI, RSP, 8);
    a.mov(RAX, RDI);
    checkRax("str/ldr rsp-relative", 0x777);
    a.addImm(RSP, 16);

    // --- stack / calls / push-pop / jmp / callReg / frame placeholder -------
    a.movImm(RBX, 123);
    a.push(RBX);
    a.push(RBX);  // keep RSP 16-byte aligned at the call
    a.movImm(RDI, 6);
    a.call("fn_fact_rec");
    a.pop(RBX);
    a.pop(RBX);
    checkRax("recursive call fn_fact_rec(6)", 720);
    a.mov(RAX, RBX);
    checkRax("push/pop preserves caller rbx", 123);
    a.movImm(RDI, 10);
    a.call("fn_sum_frame");
    checkRax("frame-placeholder function fn_sum_frame(10)", 55);
    a.movImm(R15, 0x123456789ABCLL);
    a.push(R15);
    a.pop(R12);
    a.mov(RAX, R12);
    checkRax("push/pop r15 -> r12", 0x123456789ABCLL);
    a.movImm(RAX, 41);
    a.leaSymbol(R10, "fn_inc");
    a.callReg(R10);
    checkRax("callReg + leaSymbol code address", 42);
    a.movImm(RAX, 40);
    a.call("fn_tail");
    checkRax("jmpReg tail call", 42);
    a.movImm(RAX, 7);
    {
        const std::string skip = a.newLabel("skip");
        a.jmp(skip);
        a.movImm(RAX, 999);
        a.bind(skip);
    }
    checkRax("jmp forward skips poison instruction", 7);

    // --- SSE2 scalar doubles ------------------------------------------------
    a.movsd(XMM0, Mem::ripSym(c25));    // 2.5
    a.movsd(XMM1, Mem::ripSym(c125));   // 1.25
    a.addsd(XMM0, XMM1);
    toIntCheck("addsd 2.5 + 1.25 = 3.75", XMM0, 3);
    a.movsd(XMM0, Mem::ripSym(c90));  // 9.0
    a.movsd(XMM1, Mem::ripSym(c125));
    a.subsd(XMM0, XMM1);
    toIntCheck("subsd 9.0 - 1.25 = 7.75", XMM0, 7);
    a.movsd(XMM0, Mem::ripSym(c25));
    a.movsd(XMM1, Mem::ripSym(c40));
    a.mulsd(XMM0, XMM1);
    toIntCheck("mulsd 2.5 * 4.0 = 10.0", XMM0, 10);
    a.movsd(XMM0, Mem::ripSym(c130));  // 13.0
    a.movsd(XMM1, Mem::ripSym(c40));
    a.divsd(XMM0, XMM1);
    toIntCheck("divsd 13.0 / 4.0 = 3.25", XMM0, 3);
    a.movsd(XMM0, Mem::ripSym(c144));  // 144.0
    a.sqrtsd(XMM0, XMM0);
    toIntCheck("sqrtsd sqrt(144.0) = 12.0", XMM0, 12);

    a.movImm(RAX, 1234567);
    a.cvtsi2sd(XMM0, RAX);
    a.cvttsd2si(RAX, XMM0);
    checkRax("cvtsi2sd/cvttsd2si roundtrip 1234567", 1234567);
    a.movImm(RAX, static_cast<uint64_t>(-42));
    a.cvtsi2sd(XMM0, RAX);
    a.cvttsd2si(RAX, XMM0);
    checkRax("cvtsi2sd/cvttsd2si roundtrip -42", -42);

    // movq between GPR and XMM (bits of 3.5 = 0x400c000000000000).
    a.movImm(R9, 0x400C000000000000ull);
    a.movqToXmm(XMM8, R9);
    toIntCheck("movqToXmm xmm8 <- r9 (bits of 3.5)", XMM8, 3);
    a.movqFromXmm(R10, XMM8);
    a.mov(RAX, R10);
    checkRax("movqFromXmm r10 <- xmm8 (3.5 bits)", 0x400C000000000000LL);

    // movsd reg-reg copy and stack store/load.
    a.movsd(XMM8, Mem::ripSym(c90));
    a.movsd(XMM9, XMM8);
    toIntCheck("movsd reg-reg copy", XMM9, 9);
    a.addImm(RSP, -16);
    a.movsd(XMM0, Mem::ripSym(c25));
    a.movsd(Mem::at(RSP, 0), XMM0);
    a.movsd(XMM2, Mem::at(RSP, 0));
    a.addImm(RSP, 16);
    toIntCheck("movsd stack store/load", XMM2, 2);

    // Sign-bit flip via xorpd, sign clear via andpd (masks loaded from data).
    a.movsd(XMM0, Mem::ripSym(c40));  // 4.0
    a.movsd(XMM14, Mem::ripSym(cSignMask));
    a.xorpd(XMM0, XMM14);
    toIntCheck("xorpd sign flip: 4.0 -> -4.0", XMM0, -4);
    a.movsd(XMM15, Mem::ripSym(cAbsMask));
    a.andpd(XMM0, XMM15);
    toIntCheck("andpd abs: -4.0 -> 4.0", XMM0, 4);

    // ucomisd flag semantics.  Comment: raw x86 flags for unordered (NaN) are
    // ZF=1, PF=1, CF=1, so E/B/BE/P are true for NaN; ordered predicates such as
    // A (CF=0 && ZF=0) are false.  C-style a < b should be implemented as
    // ucomisd(b, a); setcc(A) (or swap operands / branch).
    a.movsd(XMM0, Mem::ripSym(c25));   // 2.5
    a.movsd(XMM1, Mem::ripSym(c125));  // 1.25
    a.movsd(XMM2, Mem::ripSym(c25));   // 2.5
    a.movsd(XMM3, Mem::ripSym(cNaN));  // NaN
    a.movsd(XMM4, Mem::ripSym(c125));  // 1.25
    a.movsd(XMM5, Mem::ripSym(c25));   // 2.5
    checkUcomisd("ucomisd 2.5 vs 1.25: seta=1", XMM0, XMM1, A, 1);
    checkUcomisd("ucomisd 2.5 vs 1.25: setb=0", XMM0, XMM1, B, 0);
    checkUcomisd("ucomisd 2.5 vs 1.25: setae=1", XMM0, XMM1, AE, 1);
    checkUcomisd("ucomisd 2.5 vs 1.25: sete=0", XMM0, XMM1, E, 0);
    checkUcomisd("ucomisd 2.5 vs 2.5: sete=1", XMM0, XMM2, E, 1);
    checkUcomisd("ucomisd 2.5 vs 2.5: seta=0", XMM0, XMM2, A, 0);
    checkUcomisd("ucomisd 2.5 vs 2.5: setbe=1", XMM0, XMM2, BE, 1);
    checkUcomisd("ucomisd 1.25 vs 2.5: setb=1", XMM1, XMM0, B, 1);
    checkUcomisd("ucomisd 1.25 vs 2.5: seta=0", XMM1, XMM0, A, 0);
    checkUcomisd("ucomisd 1.25 vs 2.5: setae=0", XMM1, XMM0, AE, 0);
    checkUcomisd("ucomisd 2.5 vs NaN: setp=1", XMM0, XMM3, P, 1);
    checkUcomisd("ucomisd 2.5 vs NaN: setnp=0", XMM0, XMM3, NP, 0);
    checkUcomisd("ucomisd 2.5 vs NaN: seta=0", XMM0, XMM3, A, 0);
    checkUcomisd("ucomisd 2.5 vs NaN: setb=1 (CF=1)", XMM0, XMM3, B, 1);
    checkUcomisd("ucomisd 2.5 vs NaN: sete=1 (ZF=1)", XMM0, XMM3, E, 1);
    checkUcomisd("ucomisd NaN vs 2.5: seta=0", XMM3, XMM0, A, 0);
    // Ordered less-than idiom: (a < b) == ucomisd(b, a); seta.
    checkUcomisd("ordered a<b (1.25<2.5): ucomisd(2.5,1.25); seta=1", XMM5, XMM4, A, 1);
    checkUcomisd("ordered a<b (2.5<1.25): ucomisd(1.25,2.5); seta=0", XMM4, XMM5, A, 0);
    checkUcomisd("ordered a<b (2.5<NaN): ucomisd(NaN,2.5); seta=0", XMM3, XMM5, A, 0);

    // roundsd (SSE4.1): 2.5, -2.5, 3.5.
    a.movsd(XMM0, Mem::ripSym(c25));
    a.roundsd(XMM1, XMM0, RoundMode::Nearest);
    toIntCheck("roundsd nearest 2.5 -> 2", XMM1, 2);
    a.roundsd(XMM1, XMM0, RoundMode::Floor);
    toIntCheck("roundsd floor 2.5 -> 2", XMM1, 2);
    a.roundsd(XMM1, XMM0, RoundMode::Ceil);
    toIntCheck("roundsd ceil 2.5 -> 3", XMM1, 3);
    a.roundsd(XMM1, XMM0, RoundMode::Trunc);
    toIntCheck("roundsd trunc 2.5 -> 2", XMM1, 2);
    a.movsd(XMM2, Mem::ripSym(cNeg25));
    a.roundsd(XMM1, XMM2, RoundMode::Nearest);
    toIntCheck("roundsd nearest -2.5 -> -2", XMM1, -2);
    a.roundsd(XMM1, XMM2, RoundMode::Floor);
    toIntCheck("roundsd floor -2.5 -> -3", XMM1, -3);
    a.roundsd(XMM1, XMM2, RoundMode::Ceil);
    toIntCheck("roundsd ceil -2.5 -> -2", XMM1, -2);
    a.roundsd(XMM1, XMM2, RoundMode::Trunc);
    toIntCheck("roundsd trunc -2.5 -> -2", XMM1, -2);
    a.movsd(XMM3, Mem::ripSym(c35));
    a.roundsd(XMM1, XMM3, RoundMode::Nearest);
    toIntCheck("roundsd nearest 3.5 -> 4", XMM1, 4);

    // --- success: write "ok\n" and exit 0 -----------------------------------
    a.movImm(RAX, 1);
    a.movImm(RDI, 1);
    a.leaSymbol(RSI, msgOk);
    a.addImm(RSI, 8);
    a.movSymbol(RDX, msgOk);
    a.syscall();
    a.movImm(RAX, 231);
    a.movImm(RDI, 0);
    a.syscall();

    // --- helper functions (all defined after the pass block) -----------------
    // fn_fact_rec(rdi=n) -> rax = n!  (recursive; n <= 1 returns 1)
    a.bind("fn_fact_rec");
    {
        a.cmpImm(RDI, 1);
        const std::string base = a.newLabel("fact_base");
        a.jcc(LE, base);
        a.push(RDI);
        a.dec(RDI);
        a.call("fn_fact_rec");
        a.pop(RDI);
        a.imul(RAX, RDI);
        a.ret();
        a.bind(base);
        a.movImm(RAX, 1);
        a.ret();
    }
    // fn_sum_frame(rdi=n) -> rax = 1+2+...+n; uses patched frame placeholder,
    // [rbp-8] local, ldr/str and mov rsp,rbp epilogue.
    a.bind("fn_sum_frame");
    {
        a.push(RBP);
        a.mov(RBP, RSP);
        const size_t frameAt = a.emitFrameSubPlaceholder();
        a.movImm(RAX, 0);
        a.str(RAX, RBP, -8);
        const std::string loop = a.newLabel("sum_loop");
        a.bind(loop);
        a.ldr(RAX, Mem::at(RBP, -8));
        a.add(RAX, RDI);
        a.str(RAX, RBP, -8);
        a.dec(RDI);
        a.cmpImm(RDI, 0);
        a.jcc(G, loop);
        a.ldr(RAX, Mem::at(RBP, -8));
        a.mov(RSP, RBP);
        a.pop(RBP);
        a.ret();
        a.patchFrameSub(frameAt, 16);
    }
    // fn_inc(rax) -> rax+1 (for callReg)
    a.bind("fn_inc");
    a.addImm(RAX, 1);
    a.ret();
    // fn_tail(rax) -> jmpReg tail call into fn_add2_impl
    a.bind("fn_tail");
    a.leaSymbol(R11, "fn_add2_impl");
    a.jmpReg(R11);
    a.bind("fn_add2_impl");
    a.addImm(RAX, 2);
    a.ret();

    // Shared failure exit: exit_group(check_id in R14).
    a.bind(failLabel);
    a.mov(RDI, R14);
    a.movImm(RAX, 231);
    a.syscall();
    a.ud2();

    RunExpect run;
    run.enabled = true;
    run.stdOut = "ok\n";
    run.exitCode = 0;
    return makeFixture("prog.elf", a, "_start", 0x400000, 0x1000,
                       {{msgOk, "ok\n"}, {msgHello, "Hello"}}, run, std::move(checks));
}

// ---------------------------------------------------------------------------
// Manifest / fixture writing
// ---------------------------------------------------------------------------

void writeBinary(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
    std::ofstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open for writing: " + path.string());
    if (!bytes.empty()) {
        f.write(reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
    }
    if (!f) throw std::runtime_error("failed writing: " + path.string());
}

void writeText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open for writing: " + path.string());
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!f) throw std::runtime_error("failed writing: " + path.string());
}

std::string labelsJson(const std::map<std::string, int64_t>& labels) {
    std::ostringstream os;
    os << "{";
    bool first = true;
    for (const auto& [name, off] : labels) {
        if (!first) os << ", ";
        first = false;
        os << "\"" << jsonEscape(name) << "\": " << off;
    }
    os << "}";
    return os.str();
}

void writeManifest(const std::filesystem::path& dir, const std::vector<TestCase>& cases,
                   const std::vector<FixtureMeta>& fixtures, size_t casesCodeSize) {
    std::ostringstream os;
    os << "{\n";
    os << "  \"code_size\": " << casesCodeSize << ",\n";
    os << "  \"cases\": [\n";
    for (size_t i = 0; i < cases.size(); ++i) {
        const TestCase& c = cases[i];
        os << "    {\"name\": \"" << jsonEscape(c.name) << "\", \"offset\": " << c.offset
           << ", \"size\": " << c.size << ", \"expected\": [";
        for (size_t j = 0; j < c.expected.size(); ++j) {
            if (j) os << ", ";
            os << "\"" << jsonEscape(c.expected[j]) << "\"";
        }
        os << "]}" << (i + 1 < cases.size() ? "," : "") << "\n";
    }
    os << "  ],\n";
    os << "  \"fixtures\": {\n";
    for (size_t i = 0; i < fixtures.size(); ++i) {
        const FixtureMeta& fx = fixtures[i];
        os << "    \"" << jsonEscape(fx.name) << "\": {\n";
        os << "      \"entryLabel\": \"" << jsonEscape(fx.entryLabel) << "\",\n";
        os << "      \"loadBase\": " << fx.loadBase << ",\n";
        os << "      \"pageAlign\": " << fx.pageAlign << ",\n";
        os << "      \"entry\": " << fx.img.entry << ",\n";
        os << "      \"codeBase\": " << fx.img.codeBase << ",\n";
        os << "      \"dataBase\": " << fx.img.dataBase << ",\n";
        os << "      \"codeFileOffset\": " << fx.img.codeFileOffset << ",\n";
        os << "      \"dataFileOffset\": " << fx.img.dataFileOffset << ",\n";
        os << "      \"codeSize\": " << fx.img.codeSize << ",\n";
        os << "      \"dataSize\": " << fx.img.dataSize << ",\n";
        os << "      \"codeLabels\": " << labelsJson(fx.codeLabels) << ",\n";
        os << "      \"dataLabels\": " << labelsJson(fx.dataLabels) << ",\n";
        os << "      \"strings\": {";
        bool first = true;
        for (const auto& [label, content] : fx.strings) {
            if (!first) os << ", ";
            first = false;
            os << "\"" << jsonEscape(label) << "\": \"" << jsonEscape(content) << "\"";
        }
        os << "}";
        if (!fx.checks.empty()) {
            os << ",\n      \"checks\": [";
            for (size_t j = 0; j < fx.checks.size(); ++j) {
                if (j) os << ", ";
                os << "\"" << jsonEscape(fx.checks[j]) << "\"";
            }
            os << "]";
        }
        if (fx.run.enabled) {
            os << ",\n      \"run\": {\"stdout\": \"" << jsonEscape(fx.run.stdOut)
               << "\", \"exit\": " << fx.run.exitCode << "}";
        }
        os << "\n    }" << (i + 1 < fixtures.size() ? "," : "") << "\n";
    }
    os << "  }\n";
    os << "}\n";
    writeText(dir / "cases.json", os.str());
}

}  // namespace

int main(int argc, char** argv) {
    std::string dumpDir;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--dump" && i + 1 < argc) {
            dumpDir = argv[++i];
        } else {
            std::cerr << "usage: " << argv[0] << " [--dump <dir>]\n";
            return 2;
        }
    }

    try {
        // --- Instruction cases ---------------------------------------------
        Asm casesAsm;
        std::vector<TestCase> cases;
        buildCases(casesAsm, cases);
        // Patching the cases blob exercises all rel32/RIP/abs fixups before the
        // bytes are disassembled (expected disassembly reflects the patched
        // operands; branches target their label's offset within the blob).
        Image casesImg;
        try {
            casesImg = casesAsm.buildElf("_cases_entry");
        } catch (const std::exception& e) {
            check(false, std::string("buildElf on cases blob threw: ") + e.what());
        }
        (void)casesImg;

        // --- Structural tests ----------------------------------------------
        runStructuralTests();

        // --- Fixtures ------------------------------------------------------
        std::vector<FixtureMeta> fixtures;
        fixtures.push_back(buildMinimalFixture());
        fixtures.push_back(buildHelloFixture());
        fixtures.push_back(buildLayoutFixture());
        fixtures.push_back(buildAtomicFixture());
        fixtures.push_back(buildProgFixture());

        // --- Dump ----------------------------------------------------------
        if (!dumpDir.empty()) {
            const std::filesystem::path dir(dumpDir);
            std::filesystem::create_directories(dir);
            writeBinary(dir / "cases.bin", casesAsm.code);
            for (const FixtureMeta& fx : fixtures) {
                writeBinary(dir / fx.name, fx.img.bytes);
            }
            writeManifest(dir, cases, fixtures, casesAsm.code.size());
        }

        std::cout << "x64 selftest: " << g_checks << " checks, " << g_failures << " failures; "
                  << cases.size() << " instruction cases, " << fixtures.size() << " fixtures\n";
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << "FATAL: " << e.what() << "\n";
        return 2;
    }
}
