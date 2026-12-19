#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "pe64.hpp"

// A small, self-contained x86-64 (System V / Linux) machine-code assembler and
// static ELF64 executable writer for the Hydrogen native backend.  No external
// assembler, linker, C compiler, or libc is required: the compiler emits
// instruction bytes and ELF structures directly.
//
// Scope:
//   * 64-bit integer/pointer instructions (RAX..R15, byte loads/stores,
//     indexed memory operands, RIP-relative symbolic operands, rel32 branches
//     and calls, absolute 64-bit symbol addresses).
//   * Scalar double-precision SSE2 instructions (movq/movsd, addsd..divsd,
//     sqrtsd, ucomisd, cvtsi2sd/cvttsd2si, xorpd/andpd, and SSE4.1 roundsd).
//   * Static, non-PIE Linux ELF64 images with two PT_LOAD segments: RX for
//     headers+code and RW for data.  No PT_INTERP, no relocations, no libc.
//
// Encoding conventions (important when reading the API):
//   * Operand order is Intel order: `dst` first, `src` second.  E.g.
//     `add(RAX, RBX)` computes RAX = RAX + RBX; `cmp(lhs, rhs)` sets flags for
//     `lhs - rhs`; `mov(dst, Mem::at(base, disp))` loads a qword.
//   * GPR operands are always 64-bit unless the method name says otherwise
//     (`mov32`, `mov32Imm`, `movsx32`, `strb`, `setcc`, `movzx8`, `movsx8`).
//   * 8-bit operands are addressed by the 64-bit register number: the low byte
//     of RAX is AL, of R8 is R8B, of RSP is SPL, ...  AH/CH/DH/BH are NOT
//     reachable (low-byte forms of RSP/RBP/RSI/RDI are emitted as
//     SPL/BPL/SIL/DIL via a REX prefix, as required by x86-64).
//   * Memory operands: `Mem::at(base, disp)` encodes [base+disp] with disp8 or
//     disp32 automatically; `Mem::indexed(base, index, scale, disp)` encodes
//     [base+index*scale+disp] (SIB).  `base == -1` with an index gives
//     [index*scale+disp32] (absolute low-2GB address).  `Mem::ripSym(sym)` /
//     `Mem::ripDisp(d)` select RIP-relative addressing (symbol fixups are
//     resolved by buildElf).  RSP cannot be an index register (its index
//     encoding means "no index"); R12 is a valid index via REX.X.
//   * Immediate ALU forms (`addImm`, ...) take a signed 32-bit immediate that
//     is sign-extended to 64 bits.  `movImm` accepts a full 64-bit value and
//     picks the shortest semantically-correct encoding (mov r32,imm32 /
//     mov r64,imm32 / movabs r64,imm64).
//   * All relative displacements (branches, calls, RIP-relative operands) are
//     rel32.  They are range-checked against +/-2 GiB by buildElf.
//   * Labels live in two namespaces: code labels (bound with bind()) and data
//     labels (bound with dataBind(), addString(), addBytes(), addGlobal(),
//     addQword()).  `movAbs`, `leaSymbol`, symbolic Mem operands and `call`
//     resolve code labels first, then data labels.  Direct branches/calls must
//     target a code label.
//
// Error handling:
//   * Bad instruction operands (register out of range, invalid memory operand,
//     displacement not fitting in 32 bits, malformed labels/alignment, bad
//     buildElf arguments) throw std::invalid_argument.
//   * Assembler-state errors detected while finalizing (undefined symbol,
//     branch to a data symbol, missing entry label, rel32 out of range) throw
//     std::runtime_error.
//
// ELF layout produced by buildElf():
//
//   file offset 0                    ELF64 header (64 bytes)
//   file offset 64                   two Elf64_Phdr entries (56 bytes each)
//   file offset pageAlign            code (codeBase = loadBase + pageAlign)
//   file offset dataFileOffset       data (dataBase = loadBase + dataFileOffset)
//
//   PT_LOAD #1: p_offset=0, p_vaddr=loadBase, p_flags=R|X,
//               p_filesz=p_memsz=pageAlign+code.size(), p_align=pageAlign
//   PT_LOAD #2: p_offset=dataFileOffset, p_vaddr=dataBase, p_flags=R|W,
//               p_filesz=p_memsz=data payload, p_align=pageAlign
//   dataFileOffset = alignUp(pageAlign + code.size(), pageAlign)
//   e_entry = codeBase + offset of entryLabel; no PT_INTERP, no sections.
//
//   The second segment is always non-empty: if no data was emitted, one zero
//   byte is reserved so the RW PT_LOAD remains valid.
//
// `loadBase` must be aligned to `pageAlign` (default 0x400000 / 0x1000, like a
// typical non-PIE x86-64 executable); `pageAlign` must be a power of two and
// at least 0x1000.  dataBase is therefore 16-byte aligned, so values placed
// with dataAlign(16) (e.g. SSE masks) are suitably aligned.

namespace x64 {

// Code-generation target for the shared x86-64 runtime/codegen emitters:
// Linux emits a static ELF64 image (buildElf), Windows emits a PE32+ image
// (buildPe64).  The H-to-H calling convention is identical on both; only the
// small OS boundary in the runtime (write/exit/alloc/entry) differs.
enum class X64Target { Linux, Windows };

// 64-bit general purpose registers in x86 encoding order.
enum Reg : int {
    RAX = 0, RCX = 1, RDX = 2, RBX = 3, RSP = 4, RBP = 5, RSI = 6, RDI = 7,
    R8 = 8, R9 = 9, R10 = 10, R11 = 11, R12 = 12, R13 = 13, R14 = 14, R15 = 15,
};

// SSE2 scalar-double registers (0..15).
enum Xmm : int {
    XMM0 = 0, XMM1 = 1, XMM2 = 2, XMM3 = 3, XMM4 = 4, XMM5 = 5, XMM6 = 6, XMM7 = 7,
    XMM8 = 8, XMM9 = 9, XMM10 = 10, XMM11 = 11, XMM12 = 12, XMM13 = 13, XMM14 = 14,
    XMM15 = 15,
};

// x86 condition codes (4-bit values used by jcc / setcc / cmov).
// The short names are the canonical x86 condition names.  The EQ/LT/GT/HI/LS/
// CS/CC/MI/PL aliases match the AArch64 names used by src/arm64.hpp and make
// porting existing codegen easier.
enum Cond : uint32_t {
    O = 0x0,   // overflow
    NO = 0x1,  // not overflow
    B = 0x2,   // below (unsigned, CF=1)                 [a.k.a. C, NAE]
    AE = 0x3,  // above or equal (unsigned, CF=0)        [a.k.a. NC, NB]
    E = 0x4,   // equal (ZF=1)                           [a.k.a. Z]
    NE = 0x5,  // not equal (ZF=0)                       [a.k.a. NZ]
    BE = 0x6,  // below or equal (unsigned, CF=1 or ZF=1) [a.k.a. NA]
    A = 0x7,   // above (unsigned, CF=0 and ZF=0)        [a.k.a. NBE]
    S = 0x8,   // sign (SF=1)
    NS = 0x9,  // not sign (SF=0)
    P = 0xA,   // parity even (PF=1; unordered for ucomisd) [a.k.a. PE]
    NP = 0xB,  // parity odd (PF=0; ordered for ucomisd)    [a.k.a. PO]
    L = 0xC,   // less (signed, SF!=OF)                   [a.k.a. NGE]
    GE = 0xD,  // greater or equal (signed, SF=OF)         [a.k.a. NL]
    LE = 0xE,  // less or equal (signed, ZF=1 or SF!=OF)   [a.k.a. NG]
    G = 0xF,   // greater (signed, ZF=0 and SF=OF)         [a.k.a. NLE]
};

// AArch64-style aliases for porting convenience.
inline constexpr Cond EQ = E;
inline constexpr Cond LT = L;
inline constexpr Cond GT = G;
inline constexpr Cond HI = A;
inline constexpr Cond LS = BE;
inline constexpr Cond CS = B;
inline constexpr Cond CC = AE;
inline constexpr Cond MI = S;
inline constexpr Cond PL = NS;

// Negates a condition (E<->NE, L<->GE, B<->AE, ...).
inline Cond invertCond(Cond c) { return static_cast<Cond>(static_cast<uint32_t>(c) ^ 1u); }

// Condition equivalent to swapping the two operands of a comparison
// (L<->G, LE<->GE, B<->A, BE<->AE; symmetric conditions are unchanged).
inline Cond swapCond(Cond c) {
    switch (c) {
        case B: return A;
        case A: return B;
        case AE: return BE;
        case BE: return AE;
        case L: return G;
        case G: return L;
        case GE: return LE;
        case LE: return GE;
        default: return c;
    }
}

// Rounding mode immediate for roundsd (SSE4.1).  Values match the Intel
// encoding: 0 = round to nearest (ties to even), 1 = floor, 2 = ceil,
// 3 = truncate toward zero.
enum class RoundMode : uint8_t { Nearest = 0, Floor = 1, Ceil = 2, Trunc = 3 };

// Memory operand.  See the file header for the supported forms.  Fields are
// public so callers can start from one of the factories and tweak them.
struct Mem {
    int base = -1;         // base GPR (0..15), or -1 for none
    int index = -1;        // index GPR (0..15, not RSP), or -1 for none
    int scale = 1;         // 1, 2, 4, or 8 (only used when index >= 0)
    int32_t disp = 0;      // byte displacement (ignored when symbol is set)
    bool rip = false;      // RIP-relative operand
    std::string symbol;    // target label for rip-relative operand

    // [base + disp]
    static Mem at(int base, int32_t disp = 0);
    // [base + index*scale + disp]; base may be -1 for [index*scale + disp32]
    static Mem indexed(int base, int index, int scale = 1, int32_t disp = 0);
    // [rip + disp] (no symbol fixup; raw displacement)
    static Mem ripDisp(int32_t disp);
    // [rip + symbol] (rel32 fixup resolved to the label's final address)
    static Mem ripSym(const std::string& symbol);
};

class Asm {
public:
    // Emitted machine code and data bytes.  Code offsets are byte offsets, so
    // code can be aligned to any byte boundary (see align()).
    std::vector<uint8_t> code;
    std::vector<uint8_t> data;
    std::map<std::string, int64_t> codeLabels;  // label -> code byte offset
    std::map<std::string, int64_t> dataLabels;  // label -> data byte offset

    // -----------------------------------------------------------------------
    // Labels and data
    // -----------------------------------------------------------------------
    std::string newLabel(const std::string& prefix = "L");
    void bind(const std::string& label);       // bind current code offset
    void dataBind(const std::string& label);   // bind current data offset
    void dataAlign(size_t alignment);          // pad data with zeros
    size_t here() const { return code.size(); }  // current code byte offset
    size_t dataHere() const { return data.size(); }

    // Hydrogen string layout: 8-byte little-endian length at the returned
    // label, UTF-8 bytes at label+8, trailing NUL, 8-byte aligned start.
    std::string addString(const std::string& s);
    // Raw bytes, 8-byte aligned, no header; returns the data label.
    std::string addBytes(const std::string& bytes);
    // 8-byte aligned labeled qword with an initial value (global variable).
    std::string addGlobal(const std::string& name, uint64_t initial = 0);
    // 8-byte aligned anonymous labeled qword (e.g. a double bit pattern).
    std::string addQword(uint64_t value);
    void dataDword(uint32_t v);   // little-endian u32 at current data offset
    void dataQword(uint64_t v);   // little-endian u64 at current data offset

    // -----------------------------------------------------------------------
    // Data movement
    // -----------------------------------------------------------------------
    // Loads a 64-bit constant into reg.  Uses, in order of preference:
    //   mov r32, imm32 (zero-extends to 64)   for value <= 0xFFFFFFFF
    //   mov r64, imm32 (sign-extends)         for values fitting in int32
    //   movabs r64, imm64                     otherwise
    void movImm(int reg, uint64_t value);
    // 64-bit register moves and loads/stores.
    void mov(int dst, int src);                 // mov dst, src
    void mov(int dst, const Mem& src);          // mov dst, [mem]
    void mov(const Mem& dst, int src);          // mov [mem], src
    // Atomic exchange of the 64-bit memory operand with reg (xchg r/m64, r64,
    // 0x87 /r; an xchg with a memory destination is implicitly LOCKed). Used
    // by the thread runtime's spinlocks and the join error claim.
    void xchg(const Mem& dst, int src);
    // Atomic compare-and-exchange of the 64-bit memory operand (LOCK cmpxchg
    // r/m64, r64, F0 [REX.W] 0F B1 /r; the LOCK prefix is emitted explicitly
    // because cmpxchg with a memory destination is NOT implicitly locked).
    // Compares RAX (the implicit accumulator) with [dst]: when equal, [dst]
    // is replaced by `src` and ZF=1; otherwise ZF=0 and RAX receives the old
    // [dst] value. On success RAX still holds the expected (old) value. Used
    // by the sync-primitive runtime (Mutex/RwLock/Condvar/Once) to mirror the
    // ARM64 ldaxr/stlxr compare-exchange loops.
    void cmpxchg(const Mem& dst, int src);
    // Width-specific atomic exchange (XCHG r/m, r; a memory destination is
    // implicitly LOCKed and returns the old value in `src`). 8/16/32-bit
    // forms only read/write the low byte/word/dword of the destination.
    void xchg8(const Mem& dst, int src);
    void xchg16(const Mem& dst, int src);
    void xchg32(const Mem& dst, int src);
    // Width-specific LOCK XADD r/m, r (0F C0 /r for 8-bit, 0F C1 /r with 66
    // prefix for 16-bit, without REX.W for 32-bit and with REX.W for 64-bit).
    // Adds `src` into [dst] (mod 2^width) and leaves the old value in `src`.
    void xadd8(const Mem& dst, int src);
    void xadd16(const Mem& dst, int src);
    void xadd32(const Mem& dst, int src);
    void xadd64(const Mem& dst, int src);
    // Width-specific LOCK CMPXCHG r/m, r (0F B0 /r for 8-bit, 0F B1 /r with
    // 66 for 16-bit, no REX.W for 32-bit, REX.W for 64-bit; the 64-bit form
    // is `cmpxchg` above).  Compares the accumulator (AL/AX/EAX/RAX) with
    // [dst]; on equality stores `src` (low width) and sets ZF, otherwise loads
    // the actual value into the accumulator (low width) and clears ZF.
    void cmpxchg8(const Mem& dst, int src);
    void cmpxchg16(const Mem& dst, int src);
    void cmpxchg32(const Mem& dst, int src);
    // Memory fences (0F AE E8/F0/F8).
    void lfence();
    void sfence();
    void mfence();
    void movLoad(int dst, int base, int32_t disp = 0);
    void movStore(int base, int32_t disp, int src);
    // 32-bit moves; like all x86-64 r32 writes they zero-extend to 64 bits.
    void mov32(int dst, int src);               // mov dst32, src32
    void mov32Imm(int dst, uint32_t value);     // mov dst32, imm32
    void mov32(int dst, const Mem& src);        // mov dst32, [mem] (zero-extends)
    void mov32(const Mem& dst, int src);        // mov [mem], src32 (truncates)
    // movabs dst, symbol (absolute 64-bit address, patched by buildElf).
    void movAbs(int dst, const std::string& symbol);
    // RIP-relative symbolic load/store of a qword (globals, data labels).
    void movSymbol(int dst, const std::string& symbol);       // mov dst, [rip+sym]
    void movSymbolStore(const std::string& symbol, int src);  // mov [rip+sym], src
    // Effective address.
    void lea(int dst, int base, int32_t disp = 0);
    void lea(int dst, const Mem& m);
    void leaSymbol(int dst, const std::string& symbol);       // lea dst, [rip+sym]

    // AArch64-style load/store aliases (dst/src, base, disp).
    void ldr(int dst, int base, int32_t disp = 0);
    void ldr(int dst, const Mem& m);
    void str(int src, int base, int32_t disp = 0);
    void str(int src, const Mem& m);

    // Byte load (zero-extended to 64 bits) / byte store (low byte of src).
    void ldrb(int dst, int base, int32_t disp = 0);  // movzx dst, byte [base+disp]
    void ldrb(int dst, const Mem& m);
    void strb(int src, int base, int32_t disp = 0);  // mov byte [base+disp], src
    void strb(int src, const Mem& m);
    // Halfword load (zero-extended to 64 bits) / halfword store (low word).
    void ldrh(int dst, int base, int32_t disp = 0);  // movzx dst, word [base+disp]
    void ldrh(int dst, const Mem& m);
    void strh(int src, int base, int32_t disp = 0);  // mov word [base+disp], src
    void strh(int src, const Mem& m);

    // Extend moves to 64 bits.  movzx8: zero-extend byte; movsx8: sign-extend
    // byte; movsx32: sign-extend dword (movsxd).  (Zero-extending a dword is
    // just mov32(), because any r32 write clears the upper 32 bits.)
    void movzx8(int dst, int src);          // movzx dst, src8   (low byte of src)
    void movzx8(int dst, const Mem& m);     // movzx dst, byte [mem]
    void movzx16(int dst, int src);         // movzx dst, src16  (low word of src)
    void movzx16(int dst, const Mem& m);    // movzx dst, word [mem]
    void movsx8(int dst, int src);          // movsx dst, src8
    void movsx8(int dst, const Mem& m);     // movsx dst, byte [mem]
    void movsx32(int dst, int src);         // movsxd dst, src32

    // -----------------------------------------------------------------------
    // Integer arithmetic and logic (64-bit)
    // -----------------------------------------------------------------------
    // Two-operand forms: dst op= src.
    void add(int dst, int src);   // add dst, src
    void sub(int dst, int src);   // sub dst, src
    void and_(int dst, int src);  // and dst, src
    void or_(int dst, int src);   // or  dst, src
    void xor_(int dst, int src);  // xor dst, src
    void cmp(int lhs, int rhs);   // compare lhs with rhs (sets flags for lhs-rhs)
    void test(int lhs, int rhs);  // bitwise test lhs & rhs (sets flags, no result)
    // Immediate forms.  Imm is a signed 32-bit value sign-extended to 64 bits;
    // add/sub/and/or/xor/cmp use the compact imm8 encoding when possible.
    void addImm(int dst, int32_t imm);
    void subImm(int dst, int32_t imm);
    void andImm(int dst, int32_t imm);
    void orImm(int dst, int32_t imm);
    void xorImm(int dst, int32_t imm);
    void cmpImm(int lhs, int32_t imm);
    void testImm(int lhs, int32_t imm);
    // Multiply.  imul(dst, src): dst = dst * src.  imul(dst, src, imm):
    // dst = src * imm.  imulImm(dst, imm): dst = dst * imm.
    void imul(int dst, int src);
    void imulImm(int dst, int32_t imm);
    void imul(int dst, int src, int32_t imm);
    // Signed/unsigned division.  Callers set up RDX:RAX (use cqo() for signed;
    // zero RDX for unsigned); after idiv/div, RAX = quotient and RDX =
    // remainder.
    void cqo();          // sign-extend RAX into RDX:RAX
    void cdq();          // sign-extend EAX into EDX:EAX (32-bit)
    void idiv(int src);  // signed divide RDX:RAX by src
    void div(int src);   // unsigned divide RDX:RAX by src
    void neg(int reg);   // two's-complement negate
    void not_(int reg);  // bitwise NOT
    void inc(int reg);
    void dec(int reg);
    // Shifts.  x86 variable-count shifts take the count from CL only, hence
    // the explicit *Cl forms.  Immediate counts are 8-bit (the CPU masks them
    // to 6 bits for 64-bit operands); shlImm/shrImm/sarImm always emit the
    // imm8 form (C1 /ext ib), even for count 1.
    void shlImm(int dst, uint8_t count);
    void shrImm(int dst, uint8_t count);
    void sarImm(int dst, uint8_t count);
    void shlCl(int dst);  // shl dst, cl
    void shrCl(int dst);  // shr dst, cl
    void sarCl(int dst);  // sar dst, cl

    // -----------------------------------------------------------------------
    // Control flow and flags
    // -----------------------------------------------------------------------
    void jmp(const std::string& label);              // E9 rel32
    void jcc(Cond c, const std::string& label);      // 0F 8x rel32
    void call(const std::string& label);             // E8 rel32
    void jmpReg(int reg);                            // FF /4, indirect jump
    void callReg(int reg);                           // FF /2, indirect call
    // Indirect jump through a memory operand (FF /4).  The dynamic ELF
    // builder uses `jmpIndirect(Mem::ripSym(gotSlot))` for its 6-byte PLT
    // stubs (jmp qword ptr [rip + gotSlot]): the GOT slot is filled eagerly
    // by ld.so at load time, so no lazy resolver stub is needed.
    void jmpIndirect(const Mem& m);
    void ret();                                      // C3
    void push(int reg);                              // 50+rd
    void pop(int reg);                               // 58+rd
    void syscall();                                  // 0F 05
    void nop();                                      // 90
    void int3();                                     // CC
    void ud2();                                      // 0F 0B (invalid opcode trap)
    // Pad the code stream with `fill` bytes (default 0x90 NOP; pass 0xCC for
    // INT3 padding) until the byte offset is a multiple of `alignment`.
    void align(size_t alignment, uint8_t fill = 0x90);
    // Flags -> byte: sets the low byte of dst to 0/1 (use with cmp/test).
    // Combine with movzx8(dst, dst) to obtain a full 64-bit 0/1 result, e.g.
    //   cmp(lhs, rhs); setcc(L, RAX); movzx8(RAX, RAX);
    void setcc(Cond c, int dst);
    // Conditional move: if `c` holds, dst = src (64-bit GPR operands).
    void cmov(Cond c, int dst, int src);

    // AArch64-style aliases (unconditional branch / conditional branch).
    void b(const std::string& label) { jmp(label); }
    void bcond(Cond c, const std::string& label) { jcc(c, label); }

    // -----------------------------------------------------------------------
    // Scalar double precision (SSE2; roundsd is SSE4.1)
    // -----------------------------------------------------------------------
    // Bit transfer between a 64-bit GPR and the low qword of an XMM register.
    // movqToXmm zeroes the upper 64 bits of xmmDst; movqFromXmm reads the low
    // qword of xmmSrc and leaves the rest of the GPR untouched.
    void movqToXmm(int xmmDst, int gprSrc);   // movq xmmDst, gprSrc
    void movqFromXmm(int gprDst, int xmmSrc); // movq gprDst, xmmSrc
    // Scalar double moves: reg-reg (low 64 copied, upper cleared), load from
    // memory, store to memory.
    void movsd(int dst, int src);
    void movsd(int dst, const Mem& src);
    void movsd(const Mem& dst, int src);
    void addsd(int dst, int src);   // dst = dst + src
    void subsd(int dst, int src);   // dst = dst - src
    void mulsd(int dst, int src);   // dst = dst * src
    void divsd(int dst, int src);   // dst = dst / src
    void sqrtsd(int dst, int src);  // dst = sqrt(src)
    // Unordered scalar compare: sets ZF/PF/CF according to lhs vs rhs:
    //   lhs > rhs: ZF=0 PF=0 CF=0   | lhs < rhs: ZF=0 PF=0 CF=1
    //   lhs == rhs: ZF=1 PF=0 CF=0  | unordered (NaN): ZF=1 PF=1 CF=1
    // Ordered comparisons should combine setcc with NP / swap operands; see
    // tests/tools/x64_notes.md for recommended sequences.
    void ucomisd(int lhs, int rhs);
    void cvtsi2sd(int xmmDst, int gprSrc);    // signed 64-bit integer -> double
    void cvttsd2si(int gprDst, int xmmSrc);   // double -> signed 64-bit int, trunc
    void xorpd(int dst, int src);             // dst ^= src (e.g. flip sign bit)
    void andpd(int dst, int src);             // dst &= src (e.g. clear sign bit)
    // SSE4.1 round scalar double to integral value.  IMPORTANT: this is an
    // SSE4.1 instruction, not baseline SSE2; only use it on CPUs known to
    // support SSE4.1 (or provide an SSE2 fallback).
    void roundsd(int dst, int src, RoundMode mode);

    // -----------------------------------------------------------------------
    // Frame placeholder (porting aid for the existing native codegen pattern)
    // -----------------------------------------------------------------------
    // Emits a fixed 7-byte `sub rsp, imm32` placeholder (`48 81 EC 00 00 00 00`)
    // and returns its code offset; patchFrameSub() fills in the imm32 later.
    size_t emitFrameSubPlaceholder();
    void patchFrameSub(size_t at, uint32_t frameSize);

    // -----------------------------------------------------------------------
    // ELF64 output
    // -----------------------------------------------------------------------
    struct Image {
        std::vector<uint8_t> bytes;   // complete ELF file image
        uint64_t entry = 0;           // e_entry (virtual address of entryLabel)
        uint64_t codeBase = 0;        // virtual address of code offset 0
        uint64_t dataBase = 0;        // virtual address of data offset 0
        uint64_t codeFileOffset = 0;  // file offset of code bytes (pageAlign)
        uint64_t dataFileOffset = 0;  // file offset of data bytes
        uint64_t codeSize = 0;        // bytes of code
        uint64_t dataSize = 0;        // logical bytes of data (payload may be padded to 1)
    };
    // Assemble code and data into a static, self-contained Linux x86-64 ELF
    // executable.  `entryLabel` must be a code label.  Patches all fixups in
    // `code` in place, so call this only after all emission is complete; it may
    // be called again with a different loadBase/pageAlign (fixups are
    // recomputed).  Labels must be bound (including any data labels referenced
    // by fixups) before the first call.
    Image buildElf(const std::string& entryLabel, uint64_t loadBase = 0x400000,
                   uint64_t pageAlign = 0x1000);

    // -----------------------------------------------------------------------
    // Dynamic ELF64 output (Linux FFI programs: extern "C")
    // -----------------------------------------------------------------------
    // One imported C symbol: `symbol` is the name emitted in .dynsym/.dynstr
    // and `pltLabel` is the code label of its 16-byte PLT stub.  Call sites use
    // `call(pltLabel)`; buildDynamicElf binds the stub, which is simply
    //   jmp qword ptr [rip + got_slot]      (FF 25 rel32, padded with NOPs)
    // because every relocation is resolved eagerly (DT_FLAGS=DF_BIND_NOW,
    // DT_FLAGS_1=DF_1_NOW, DT_BIND_NOW): ld.so writes the resolved target
    // address into the GOT slot before the entry point runs.
    struct DynamicImport {
        std::string symbol;
        std::string pltLabel;
    };
    struct DynamicElfOptions {
        std::vector<DynamicImport> imports;
        std::vector<std::string> needed;    // DT_NEEDED library names
        std::vector<std::string> runpaths;  // DT_RUNPATH directories (joined with ':')
    };
    // Assemble the emitted code/data into a dynamically linked, non-PIE
    // (ET_EXEC, fixed loadBase) x86-64 Linux executable laid out like the
    // static image plus PT_INTERP `/lib64/ld-linux-x86-64.so.2`:
    //
    //   ELF header + 6 phdrs (PT_PHDR, PT_INTERP, PT_LOAD R|X, PT_LOAD R|W,
    //   PT_DYNAMIC, PT_GNU_STACK), code (+ PLT stubs appended at the end),
    //   page-aligned RW data segment = program data + GOT + .dynstr + .dynsym
    //   + SysV DT_HASH + .rela.plt + PT_DYNAMIC + interp string.
    //
    // The GOT holds 3 reserved slots (DT_PLTGOT points at its start) followed
    // by one 8-byte R_X86_64_JUMP_SLOT (type 7) relocation slot per import.
    // No section headers are emitted.  Like buildElf this patches fixups in
    // `code`/`data`; it also appends the PLT stubs and dynamic tables, so it
    // is intended to be called once, after all emission is complete.
    Image buildDynamicElf(const std::string& entryLabel, const DynamicElfOptions& options,
                          uint64_t loadBase = 0x400000, uint64_t pageAlign = 0x1000);

    // -----------------------------------------------------------------------
    // PE64 (x86-64 Windows) output
    // -----------------------------------------------------------------------
    // One imported function: the DLL and function name together with the
    // 8-byte import stub slot reserved at the end of .text.
    struct Pe64ImportSlot {
        std::string library;
        std::string function;
        uint32_t stubOffset = 0;  // offset from the start of .text
        uint32_t stubRva = 0;
        uint32_t iatRva = 0;
    };
    // Result of buildPe64(): complete PE32+ file bytes plus the layout facts
    // that tests/diagnostics need (all RVAs are image-relative).
    struct Pe64Image {
        std::vector<uint8_t> bytes;
        uint64_t entry = 0;       // preferred VA of entryLabel
        uint32_t entryRva = 0;
        uint32_t textRva = 0;
        uint32_t textSize = 0;    // code + padding + 8-byte import stub slots
        uint32_t dataRva = 0;     // 0 when no data was emitted
        uint32_t dataSize = 0;
        uint32_t importDirRva = 0;
        uint32_t importDirSize = 0;
        uint32_t relocDirRva = 0;
        uint32_t relocDirSize = 0;
        std::vector<Pe64ImportSlot> imports;
    };
    // Assemble the emitted code/data into a PE32+ console executable:
    //   .text = code + padding to 8 bytes + one 8-byte `FF 25 rel32` import
    //           stub slot per imported function;
    //   .data = data (RW) when non-empty;
    //   imports are registered with pe64::Builder::addImports, entry = RVA of
    //   `entryLabel`, and every fixup is resolved against the PE RVAs
    //   (Branch32/Rip32 via section RVAs, Abs64 via preferred VA + DIR64
    //   relocation when 8-byte aligned).
    // Each imported function gets the synthetic code label
    // `__imp_<function>` at its stub slot, so `call("__imp_ExitProcess")`
    // resolves to the stub; the stub jumps through the IAT slot built by
    // pe64.  When setRipRelativeAbs(true) is enabled, movAbs() emits a
    // RIP-relative `lea` instead, so no ABS64 fixups (and no relocations)
    // are produced.  Duplicate function names across DLLs are rejected.
    // Does not modify the assembler state; like buildElf it expects all
    // labels to be bound before the first call.
    Pe64Image buildPe64(const std::string& entryLabel,
                        const std::vector<pe64::ImportLibrary>& imports,
                        const pe64::Options& options = {});
    // Emit movAbs() as a position-independent RIP-relative `lea`.  Off by
    // default so Linux ELF output is byte-identical; the Windows target
    // enables it so absolute addresses need no DIR64 relocations.
    void setRipRelativeAbs(bool on) { ripRelativeAbs_ = on; }
    bool ripRelativeAbs() const { return ripRelativeAbs_; }

private:
    struct Fixup {
        enum class Kind {
            Branch32,  // rel32 branch/call; target must be a code label
            Rip32,     // rel32 RIP-relative memory operand; code or data label
            Abs64,     // 64-bit absolute address immediate (movAbs)
        };
        Kind kind;
        size_t at;          // byte offset in code of the patched field
        std::string symbol;
    };
    std::vector<Fixup> fixups_;
    int labelCounter_ = 0;
    bool ripRelativeAbs_ = false;

    // Core REX + legacy prefix + opcode + ModRM/SIB/disp emitter.
    //   legacy/legacyLen: mandatory prefix bytes (e.g. 0x66, 0xF2) (optional)
    //   opcode/opcodeLen: opcode bytes
    //   rexW/forceRex:    REX.W bit; force a REX byte even if no extension bit
    //   regField:         value placed in ModRM.reg (0..15; 0..7 for /ext)
    //   rmReg:            register in ModRM.rm when `mem == nullptr` (0..15)
    //   mem:              memory operand when non-null (rmReg ignored)
    // RIP-relative symbolic operands record a Rip32 fixup automatically.
    void emitInsn(const uint8_t* legacy, size_t legacyLen, const uint8_t* opcode,
                  size_t opcodeLen, bool rexW, bool forceRex, int regField, int rmReg,
                  const Mem* mem);
    // Convenience wrappers for the common no-prefix and 1-byte-prefix cases.
    void emitOp(uint8_t opcode, bool rexW, bool forceRex, int regField, int rmReg,
                const Mem* mem = nullptr) {
        emitInsn(nullptr, 0, &opcode, 1, rexW, forceRex, regField, rmReg, mem);
    }
    void emitLegacyOp(uint8_t legacy, const uint8_t* opcode, size_t opcodeLen, bool rexW,
                      bool forceRex, int regField, int rmReg, const Mem* mem = nullptr) {
        emitInsn(&legacy, 1, opcode, opcodeLen, rexW, forceRex, regField, rmReg, mem);
    }
    void emitBytes(const uint8_t* p, size_t n);
    void emitU8(uint8_t v) { code.push_back(v); }
    void emitU32(uint32_t v);
    void emitU64(uint64_t v);

    void emitAluImm(int ext, int dst, int32_t imm);
    // Patch Branch32/Rip32/Abs64 fixups against the final segment bases (shared
    // by buildElf and buildDynamicElf).
    void patchFixups(uint64_t codeBase, uint64_t dataBase);
    uint64_t resolveSymbol(const std::string& symbol, uint64_t codeBase, uint64_t dataBase,
                           bool* isCode = nullptr) const;
};

// Allow both x64::Asm::Image and x64::Image.
using Image = Asm::Image;

}  // namespace x64
