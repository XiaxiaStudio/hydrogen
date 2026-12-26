#include "x64.hpp"

#include <cstring>
#include <limits>
#include <stdexcept>

namespace x64 {

namespace {

constexpr int32_t kInt32Min = std::numeric_limits<int32_t>::min();
constexpr int32_t kInt32Max = std::numeric_limits<int32_t>::max();

uint64_t alignUp(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }

bool isPow2(uint64_t v) { return v != 0 && (v & (v - 1)) == 0; }

bool fitsInt8(int64_t v) { return v >= -128 && v <= 127; }

bool fitsInt32(int64_t v) { return v >= kInt32Min && v <= kInt32Max; }

[[noreturn]] void badArg(const std::string& msg) {
    throw std::invalid_argument("x64: " + msg);
}

int checkGpr(int r, const char* what) {
    if (r < 0 || r > 15) badArg(std::string("invalid general-purpose register for ") + what);
    return r;
}

int checkXmm(int r, const char* what) {
    if (r < 0 || r > 15) badArg(std::string("invalid XMM register for ") + what);
    return r;
}

int checkCond(Cond c, const char* what) {
    if (static_cast<uint32_t>(c) > 15) badArg(std::string("invalid condition code for ") + what);
    return static_cast<int>(c);
}

// Little-endian writers into a raw byte buffer (used for ELF headers).
void put16(std::vector<uint8_t>& b, size_t off, uint16_t v) {
    b[off] = static_cast<uint8_t>(v & 0xFF);
    b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}

void put32(std::vector<uint8_t>& b, size_t off, uint32_t v) {
    for (int i = 0; i < 4; ++i) b[off + i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFF);
}

void put64(std::vector<uint8_t>& b, size_t off, uint64_t v) {
    for (int i = 0; i < 8; ++i) b[off + i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFF);
}

void append64(std::vector<uint8_t>& b, uint64_t v) {
    for (int i = 0; i < 8; ++i) b.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}

// SysV ELF hash used by DT_HASH (only emitted for completeness; the main
// executable exports no symbols, so the dynamic linker never looks up a
// symbol in our hash table, but the table must be well formed for tools and
// future exports).
uint32_t elfHash(const std::string& s) {
    uint32_t h = 0;
    for (unsigned char c : s) {
        h = (h << 4) + c;
        uint32_t g = h & 0xF0000000u;
        if (g) h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

}  // namespace

// ---------------------------------------------------------------------------
// Mem factories
// ---------------------------------------------------------------------------

Mem Mem::at(int base, int32_t disp) {
    Mem m;
    m.base = base;
    m.disp = disp;
    return m;
}

Mem Mem::indexed(int base, int index, int scale, int32_t disp) {
    Mem m;
    m.base = base;
    m.index = index;
    m.scale = scale;
    m.disp = disp;
    return m;
}

Mem Mem::ripDisp(int32_t disp) {
    Mem m;
    m.rip = true;
    m.disp = disp;
    return m;
}

Mem Mem::ripSym(const std::string& symbol) {
    Mem m;
    m.rip = true;
    m.symbol = symbol;
    return m;
}

// ---------------------------------------------------------------------------
// Labels and data
// ---------------------------------------------------------------------------

std::string Asm::newLabel(const std::string& prefix) {
    return "." + prefix + "_" + std::to_string(labelCounter_++);
}

void Asm::bind(const std::string& label) {
    if (label.empty()) badArg("bind() requires a non-empty label");
    codeLabels[label] = static_cast<int64_t>(code.size());
}

void Asm::dataBind(const std::string& label) {
    if (label.empty()) badArg("dataBind() requires a non-empty label");
    dataLabels[label] = static_cast<int64_t>(data.size());
}

void Asm::dataAlign(size_t alignment) {
    if (!isPow2(alignment)) badArg("dataAlign() requires a power-of-two alignment");
    while (data.size() % alignment != 0) data.push_back(0);
}

std::string Asm::addString(const std::string& s) {
    dataAlign(8);
    std::string lbl = newLabel("str");
    dataBind(lbl);
    uint64_t len = static_cast<uint64_t>(s.size());
    for (int i = 0; i < 8; ++i) data.push_back(static_cast<uint8_t>((len >> (8 * i)) & 0xFF));
    for (char c : s) data.push_back(static_cast<uint8_t>(c));
    data.push_back(0);
    return lbl;  // header label; character bytes start at label+8
}

std::string Asm::addBytes(const std::string& bytes) {
    dataAlign(8);
    std::string lbl = newLabel("bytes");
    dataBind(lbl);
    for (char c : bytes) data.push_back(static_cast<uint8_t>(c));
    return lbl;
}

std::string Asm::addGlobal(const std::string& name, uint64_t initial) {
    if (name.empty()) badArg("addGlobal() requires a non-empty name");
    dataAlign(8);
    dataBind(name);
    for (int i = 0; i < 8; ++i) data.push_back(static_cast<uint8_t>((initial >> (8 * i)) & 0xFF));
    return name;
}

std::string Asm::addQword(uint64_t value) {
    dataAlign(8);
    std::string lbl = newLabel("qword");
    dataBind(lbl);
    for (int i = 0; i < 8; ++i) data.push_back(static_cast<uint8_t>((value >> (8 * i)) & 0xFF));
    return lbl;
}

void Asm::dataDword(uint32_t v) {
    for (int i = 0; i < 4; ++i) data.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}

void Asm::dataQword(uint64_t v) {
    for (int i = 0; i < 8; ++i) data.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}

// ---------------------------------------------------------------------------
// Low-level emitters
// ---------------------------------------------------------------------------

void Asm::emitBytes(const uint8_t* p, size_t n) {
    code.insert(code.end(), p, p + n);
}

void Asm::emitU32(uint32_t v) {
    for (int i = 0; i < 4; ++i) code.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}

void Asm::emitU64(uint64_t v) {
    for (int i = 0; i < 8; ++i) code.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}

// The heart of the encoder: legacy prefixes, REX, opcode bytes, ModRM, optional
// SIB and displacement.  Handles all x86-64 addressing corner cases:
//   * disp8 / disp32 automatic selection, zero displacement elision
//   * RSP/R12 base -> SIB byte (index=4)
//   * RBP/R13 base -> cannot use mod=00 (that would encode RIP-relative), so a
//     zero displacement uses mod=01 disp8=0
//   * indexed with base=-1 -> SIB with base=101 and disp32
//   * RIP-relative -> mod=00 rm=101 disp32; symbolic operands register a fixup
//   * RSP rejected as index (index=100 with REX.X=0 means "no index"); R12 is
//     encoded as index=100 with REX.X=1
void Asm::emitInsn(const uint8_t* legacy, size_t legacyLen, const uint8_t* opcode,
                   size_t opcodeLen, bool rexW, bool forceRex, int regField, int rmReg,
                   const Mem* mem) {
    if (regField < 0 || regField > 15) badArg("invalid ModRM.reg field");

    const int rexR = (regField >> 3) & 1;
    int rexB = 0;
    int rexX = 0;

    int mod = 3;
    int rmBits = 0;
    int dispSize = 0;  // 0, 1, or 4 bytes
    int32_t disp = 0;
    bool emitSib = false;
    int sibByte = 0;
    bool ripSymbol = false;
    const Mem* m = mem;

    if (m == nullptr) {
        checkGpr(rmReg, "r/m operand");
        rexB = (rmReg >> 3) & 1;
        rmBits = rmReg & 7;
    } else {
        const Mem& mm = *m;
        if (mm.rip) {
            if (mm.base != -1 || mm.index != -1 || mm.scale != 1) {
                badArg("RIP-relative memory operand cannot have a base, index, or scale");
            }
            if (!mm.symbol.empty()) {
                if (mm.disp != 0) {
                    badArg("RIP-relative symbolic operand cannot also carry a displacement");
                }
                ripSymbol = true;
                disp = 0;
            } else {
                if (!fitsInt32(mm.disp)) badArg("RIP-relative displacement does not fit in 32 bits");
                disp = mm.disp;
            }
            mod = 0;
            rmBits = 5;
            dispSize = 4;
        } else {
            if (!mm.symbol.empty()) {
                badArg("symbolic memory operand must use the RIP-relative form (Mem::ripSym)");
            }
            if (mm.base < -1 || mm.base > 15) badArg("invalid base register in memory operand");
            if (mm.index < -1 || mm.index > 15) badArg("invalid index register in memory operand");
            if (mm.index == RSP) {
                badArg("RSP cannot be used as an index register (encoding means no index)");
            }
            if (mm.scale != 1 && mm.scale != 2 && mm.scale != 4 && mm.scale != 8) {
                badArg("SIB scale must be 1, 2, 4, or 8");
            }
            if (mm.base == -1 && mm.index == -1) {
                badArg("memory operand needs a base register, an index register, or RIP-relative form");
            }
            if (!fitsInt32(mm.disp)) badArg("memory displacement does not fit in a signed 32-bit value");
            disp = mm.disp;
            const bool hasBase = mm.base >= 0;
            const bool hasIndex = mm.index >= 0;
            const int scaleBits = mm.scale == 1 ? 0 : mm.scale == 2 ? 1 : mm.scale == 4 ? 2 : 3;
            if (!hasBase) {
                // [index*scale + disp32]: mod=00 rm=100 SIB(base=101,index,scale) disp32
                mod = 0;
                rmBits = 4;
                emitSib = true;
                sibByte = (scaleBits << 6) | ((mm.index & 7) << 3) | 5;
                rexX = (mm.index >> 3) & 1;
                rexB = 0;
                dispSize = 4;
            } else {
                const int base = mm.base;
                rexB = (base >> 3) & 1;
                rexX = hasIndex ? ((mm.index >> 3) & 1) : 0;
                if (hasIndex) {
                    mod = (disp == 0 && base != RBP && base != R13) ? 0 : (fitsInt8(disp) ? 1 : 2);
                    dispSize = mod == 0 ? 0 : mod == 1 ? 1 : 4;
                    rmBits = 4;
                    emitSib = true;
                    sibByte = (scaleBits << 6) | ((mm.index & 7) << 3) | (base & 7);
                } else if (base == RSP || base == R12) {
                    mod = disp == 0 ? 0 : (fitsInt8(disp) ? 1 : 2);
                    dispSize = mod == 0 ? 0 : mod == 1 ? 1 : 4;
                    rmBits = 4;
                    emitSib = true;
                    sibByte = (0 << 6) | (4 << 3) | (base & 7);
                } else if (base == RBP || base == R13) {
                    // mod=00 rm=101 is RIP-relative, so RBP/R13 always need disp8/disp32.
                    mod = fitsInt8(disp) ? 1 : 2;  // disp==0 -> mod=01, disp8=0
                    dispSize = mod == 1 ? 1 : 4;
                    rmBits = base & 7;
                } else {
                    mod = disp == 0 ? 0 : (fitsInt8(disp) ? 1 : 2);
                    dispSize = mod == 0 ? 0 : mod == 1 ? 1 : 4;
                    rmBits = base & 7;
                }
            }
        }
    }

    const bool needRex = rexW || rexR || rexX || rexB || forceRex;
    for (size_t i = 0; i < legacyLen; ++i) emitU8(legacy[i]);
    if (needRex) {
        emitU8(static_cast<uint8_t>(0x40 | (rexW ? 8 : 0) | (rexR ? 4 : 0) | (rexX ? 2 : 0) |
                                    (rexB ? 1 : 0)));
    }
    for (size_t i = 0; i < opcodeLen; ++i) emitU8(opcode[i]);
    emitU8(static_cast<uint8_t>((mod << 6) | ((regField & 7) << 3) | rmBits));
    if (emitSib) emitU8(static_cast<uint8_t>(sibByte));
    if (dispSize == 1) {
        emitU8(static_cast<uint8_t>(static_cast<int8_t>(disp)));
    } else if (dispSize == 4) {
        const size_t at = code.size();
        emitU32(static_cast<uint32_t>(disp));
        if (ripSymbol) fixups_.push_back(Fixup{Fixup::Kind::Rip32, at, m->symbol});
    }
}

// ---------------------------------------------------------------------------
// Data movement
// ---------------------------------------------------------------------------

void Asm::movImm(int reg, uint64_t value) {
    checkGpr(reg, "movImm");
    if (value <= 0xFFFFFFFFull) {
        // mov r32, imm32 -- zero-extends to 64 bits.
        if (reg >= 8) emitU8(0x41);  // REX.B
        emitU8(static_cast<uint8_t>(0xB8 + (reg & 7)));
        emitU32(static_cast<uint32_t>(value));
        return;
    }
    const bool fitsS32 = value <= 0x7FFFFFFFull || value >= 0xFFFFFFFF80000000ull;
    if (fitsS32) {
        // mov r/m64, imm32 -- sign-extends to 64 bits.
        emitOp(0xC7, true, false, 0, reg);
        emitU32(static_cast<uint32_t>(value));
        return;
    }
    // movabs r64, imm64
    emitU8(reg >= 8 ? 0x49 : 0x48);
    emitU8(static_cast<uint8_t>(0xB8 + (reg & 7)));
    emitU64(value);
}

void Asm::mov(int dst, int src) {
    checkGpr(dst, "mov dst");
    checkGpr(src, "mov src");
    emitOp(0x89, true, false, src, dst);  // mov r/m64, r64
}

void Asm::mov(int dst, const Mem& src) {
    checkGpr(dst, "mov dst");
    emitOp(0x8B, true, false, dst, 0, &src);  // mov r64, r/m64
}

void Asm::mov(const Mem& dst, int src) {
    checkGpr(src, "mov src");
    emitOp(0x89, true, false, src, 0, &dst);  // mov r/m64, r64
}

void Asm::xchg(const Mem& dst, int src) {
    checkGpr(src, "xchg src");
    // XCHG r/m64, r64 (0x87 /r). With a memory operand this is implicitly
    // atomic (LOCK semantics); the CPU provides a full memory barrier.
    emitOp(0x87, true, false, src, 0, &dst);
}

void Asm::cmpxchg(const Mem& dst, int src) {
    checkGpr(src, "cmpxchg src");
    // LOCK CMPXCHG r/m64, r64 (F0 0F B1 /r): compares RAX with [dst]; if
    // equal, [dst] = src and ZF=1, else RAX = [dst] and ZF=0. Unlike XCHG,
    // CMPXCHG with a memory destination is NOT implicitly locked, so the
    // LOCK prefix is emitted explicitly (full atomic barrier).
    static const uint8_t lock = 0xF0;
    static const uint8_t op[2] = {0x0F, 0xB1};
    emitInsn(&lock, 1, op, 2, true, false, src, 0, &dst);
}

void Asm::xchg8(const Mem& dst, int src) {
    checkGpr(src, "xchg8 src");
    // XCHG r/m8, r8 (0x86 /r). Low-byte registers 4..7 require a REX prefix
    // so they address SPL/BPL/SIL/DIL rather than AH/CH/DH/BH.
    const bool forceRex = src >= 4 && src <= 7;
    emitOp(0x86, false, forceRex, src, 0, &dst);
}

void Asm::xchg16(const Mem& dst, int src) {
    checkGpr(src, "xchg16 src");
    // 66 87 /r: XCHG r/m16, r16.
    static const uint8_t p66 = 0x66;
    static const uint8_t op = 0x87;
    emitInsn(&p66, 1, &op, 1, false, false, src, 0, &dst);
}

void Asm::xchg32(const Mem& dst, int src) {
    checkGpr(src, "xchg32 src");
    // 87 /r without REX.W: XCHG r/m32, r32.
    emitOp(0x87, false, false, src, 0, &dst);
}

void Asm::xadd8(const Mem& dst, int src) {
    checkGpr(src, "xadd8 src");
    // F0 0F C0 /r: LOCK XADD r/m8, r8.
    static const uint8_t lock = 0xF0;
    static const uint8_t op[2] = {0x0F, 0xC0};
    const bool forceRex = src >= 4 && src <= 7;
    emitInsn(&lock, 1, op, 2, false, forceRex, src, 0, &dst);
}

void Asm::xadd16(const Mem& dst, int src) {
    checkGpr(src, "xadd16 src");
    // 66 F0 0F C1 /r: LOCK XADD r/m16, r16.
    static const uint8_t legacy[2] = {0x66, 0xF0};
    static const uint8_t op[2] = {0x0F, 0xC1};
    emitInsn(legacy, 2, op, 2, false, false, src, 0, &dst);
}

void Asm::xadd32(const Mem& dst, int src) {
    checkGpr(src, "xadd32 src");
    // F0 0F C1 /r: LOCK XADD r/m32, r32.
    static const uint8_t lock = 0xF0;
    static const uint8_t op[2] = {0x0F, 0xC1};
    emitInsn(&lock, 1, op, 2, false, false, src, 0, &dst);
}

void Asm::xadd64(const Mem& dst, int src) {
    checkGpr(src, "xadd64 src");
    // F0 48 0F C1 /r: LOCK XADD r/m64, r64.
    static const uint8_t lock = 0xF0;
    static const uint8_t op[2] = {0x0F, 0xC1};
    emitInsn(&lock, 1, op, 2, true, false, src, 0, &dst);
}

void Asm::cmpxchg8(const Mem& dst, int src) {
    checkGpr(src, "cmpxchg8 src");
    // F0 0F B0 /r: LOCK CMPXCHG r/m8, r8 (compares AL with [dst]).
    static const uint8_t lock = 0xF0;
    static const uint8_t op[2] = {0x0F, 0xB0};
    const bool forceRex = src >= 4 && src <= 7;
    emitInsn(&lock, 1, op, 2, false, forceRex, src, 0, &dst);
}

void Asm::cmpxchg16(const Mem& dst, int src) {
    checkGpr(src, "cmpxchg16 src");
    // 66 F0 0F B1 /r: LOCK CMPXCHG r/m16, r16 (compares AX with [dst]).
    static const uint8_t legacy[2] = {0x66, 0xF0};
    static const uint8_t op[2] = {0x0F, 0xB1};
    emitInsn(legacy, 2, op, 2, false, false, src, 0, &dst);
}

void Asm::cmpxchg32(const Mem& dst, int src) {
    checkGpr(src, "cmpxchg32 src");
    // F0 0F B1 /r: LOCK CMPXCHG r/m32, r32 (compares EAX with [dst]).
    static const uint8_t lock = 0xF0;
    static const uint8_t op[2] = {0x0F, 0xB1};
    emitInsn(&lock, 1, op, 2, false, false, src, 0, &dst);
}

void Asm::lfence() {
    static const uint8_t op[3] = {0x0F, 0xAE, 0xE8};
    emitBytes(op, 3);
}

void Asm::sfence() {
    static const uint8_t op[3] = {0x0F, 0xAE, 0xF8};
    emitBytes(op, 3);
}

void Asm::mfence() {
    static const uint8_t op[3] = {0x0F, 0xAE, 0xF0};
    emitBytes(op, 3);
}

void Asm::movLoad(int dst, int base, int32_t disp) { mov(dst, Mem::at(base, disp)); }

void Asm::movStore(int base, int32_t disp, int src) { mov(Mem::at(base, disp), src); }

void Asm::mov32(int dst, int src) {
    checkGpr(dst, "mov32 dst");
    checkGpr(src, "mov32 src");
    emitOp(0x89, false, false, src, dst);  // mov r/m32, r32
}

void Asm::mov32Imm(int dst, uint32_t value) {
    checkGpr(dst, "mov32Imm");
    if (dst >= 8) emitU8(0x41);  // REX.B
    emitU8(static_cast<uint8_t>(0xB8 + (dst & 7)));
    emitU32(value);
}

void Asm::mov32(int dst, const Mem& src) {
    checkGpr(dst, "mov32 dst");
    // 8B /r without REX.W: mov r32, r/m32 (zero-extends to 64 bits).
    emitOp(0x8B, false, false, dst, 0, &src);
}

void Asm::mov32(const Mem& dst, int src) {
    checkGpr(src, "mov32 src");
    // 89 /r without REX.W: mov r/m32, r32.
    emitOp(0x89, false, false, src, 0, &dst);
}

void Asm::movAbs(int dst, const std::string& symbol) {
    checkGpr(dst, "movAbs");
    if (symbol.empty()) badArg("movAbs() requires a non-empty symbol");
    if (ripRelativeAbs_) {
        // PE64/Windows target: load the address position-independently with
        // `lea dst, [rip + symbol]` so the image needs no DIR64 relocations.
        lea(dst, Mem::ripSym(symbol));
        return;
    }
    emitU8(dst >= 8 ? 0x49 : 0x48);  // REX.W (+REX.B)
    emitU8(static_cast<uint8_t>(0xB8 + (dst & 7)));
    const size_t at = code.size();
    emitU64(0);
    fixups_.push_back(Fixup{Fixup::Kind::Abs64, at, symbol});
}

void Asm::movSymbol(int dst, const std::string& symbol) {
    mov(dst, Mem::ripSym(symbol));
}

void Asm::movSymbolStore(const std::string& symbol, int src) {
    mov(Mem::ripSym(symbol), src);
}

void Asm::lea(int dst, int base, int32_t disp) {
    checkGpr(dst, "lea dst");
    const Mem m = Mem::at(base, disp);
    emitOp(0x8D, true, false, dst, 0, &m);  // lea r64, m
}

void Asm::lea(int dst, const Mem& m) {
    checkGpr(dst, "lea dst");
    emitOp(0x8D, true, false, dst, 0, &m);
}

void Asm::leaSymbol(int dst, const std::string& symbol) {
    lea(dst, Mem::ripSym(symbol));
}

void Asm::ldr(int dst, int base, int32_t disp) { movLoad(dst, base, disp); }
void Asm::ldr(int dst, const Mem& m) { mov(dst, m); }
void Asm::str(int src, int base, int32_t disp) { movStore(base, disp, src); }
void Asm::str(int src, const Mem& m) { mov(m, src); }

void Asm::ldrb(int dst, int base, int32_t disp) { movzx8(dst, Mem::at(base, disp)); }
void Asm::ldrb(int dst, const Mem& m) { movzx8(dst, m); }

void Asm::strb(int src, int base, int32_t disp) { strb(src, Mem::at(base, disp)); }

void Asm::strb(int src, const Mem& m) {
    checkGpr(src, "strb src");
    // mov r/m8, r8.  Low-byte registers 4..7 need a REX byte so that SPL/BPL/
    // SIL/DIL are addressed instead of AH/CH/DH/BH.
    const bool forceRex = src >= 4 && src <= 7;
    emitOp(0x88, false, forceRex, src, 0, &m);
}

void Asm::ldrh(int dst, int base, int32_t disp) { ldrh(dst, Mem::at(base, disp)); }

void Asm::ldrh(int dst, const Mem& m) {
    checkGpr(dst, "ldrh dst");
    // 0F B7 /r with REX.W: movzx r64, word [mem] (zero-extends).
    static const uint8_t op[2] = {0x0F, 0xB7};
    emitInsn(nullptr, 0, op, 2, true, false, dst, 0, &m);
}

void Asm::strh(int src, int base, int32_t disp) { strh(src, Mem::at(base, disp)); }

void Asm::strh(int src, const Mem& m) {
    checkGpr(src, "strh src");
    // 66 89 /r: mov word [mem], r16 (stores the low 16 bits).
    static const uint8_t p66 = 0x66;
    static const uint8_t op = 0x89;
    emitInsn(&p66, 1, &op, 1, false, false, src, 0, &m);
}

void Asm::movzx8(int dst, int src) {
    checkGpr(dst, "movzx8 dst");
    checkGpr(src, "movzx8 src");
    static const uint8_t op[2] = {0x0F, 0xB6};
    // REX.W is always present (64-bit destination), so low-byte src 4..7 means
    // SPL/BPL/SIL/DIL; never AH/CH/DH/BH.
    emitInsn(nullptr, 0, op, 2, true, false, dst, src, nullptr);
}

void Asm::movzx8(int dst, const Mem& m) {
    checkGpr(dst, "movzx8 dst");
    static const uint8_t op[2] = {0x0F, 0xB6};
    emitInsn(nullptr, 0, op, 2, true, false, dst, 0, &m);
}

void Asm::movzx16(int dst, int src) {
    checkGpr(dst, "movzx16 dst");
    checkGpr(src, "movzx16 src");
    // 0F B7 /r with REX.W: movzx r64, r16 (low word of src).
    static const uint8_t op[2] = {0x0F, 0xB7};
    emitInsn(nullptr, 0, op, 2, true, false, dst, src, nullptr);
}

void Asm::movzx16(int dst, const Mem& m) {
    checkGpr(dst, "movzx16 dst");
    // 0F B7 /r with REX.W: movzx r64, word [mem].
    static const uint8_t op[2] = {0x0F, 0xB7};
    emitInsn(nullptr, 0, op, 2, true, false, dst, 0, &m);
}

void Asm::movsx8(int dst, int src) {
    checkGpr(dst, "movsx8 dst");
    checkGpr(src, "movsx8 src");
    static const uint8_t op[2] = {0x0F, 0xBE};
    emitInsn(nullptr, 0, op, 2, true, false, dst, src, nullptr);
}

void Asm::movsx8(int dst, const Mem& m) {
    checkGpr(dst, "movsx8 dst");
    static const uint8_t op[2] = {0x0F, 0xBE};
    emitInsn(nullptr, 0, op, 2, true, false, dst, 0, &m);
}

void Asm::movsx32(int dst, int src) {
    checkGpr(dst, "movsx32 dst");
    checkGpr(src, "movsx32 src");
    emitOp(0x63, true, false, dst, src);  // movsxd r64, r/m32
}

// ---------------------------------------------------------------------------
// Integer arithmetic and logic
// ---------------------------------------------------------------------------

void Asm::add(int dst, int src) {
    checkGpr(dst, "add dst");
    checkGpr(src, "add src");
    emitOp(0x01, true, false, src, dst);  // add r/m64, r64
}

void Asm::sub(int dst, int src) {
    checkGpr(dst, "sub dst");
    checkGpr(src, "sub src");
    emitOp(0x29, true, false, src, dst);  // sub r/m64, r64
}

void Asm::and_(int dst, int src) {
    checkGpr(dst, "and dst");
    checkGpr(src, "and src");
    emitOp(0x21, true, false, src, dst);  // and r/m64, r64
}

void Asm::or_(int dst, int src) {
    checkGpr(dst, "or dst");
    checkGpr(src, "or src");
    emitOp(0x09, true, false, src, dst);  // or r/m64, r64
}

void Asm::xor_(int dst, int src) {
    checkGpr(dst, "xor dst");
    checkGpr(src, "xor src");
    emitOp(0x31, true, false, src, dst);  // xor r/m64, r64
}

void Asm::cmp(int lhs, int rhs) {
    checkGpr(lhs, "cmp lhs");
    checkGpr(rhs, "cmp rhs");
    emitOp(0x39, true, false, rhs, lhs);  // cmp r/m64, r64
}

void Asm::test(int lhs, int rhs) {
    checkGpr(lhs, "test lhs");
    checkGpr(rhs, "test rhs");
    emitOp(0x85, true, false, rhs, lhs);  // test r/m64, r64
}

void Asm::emitAluImm(int ext, int dst, int32_t imm) {
    checkGpr(dst, "ALU immediate destination");
    if (fitsInt8(imm)) {
        emitOp(0x83, true, false, ext, dst);  // op r/m64, imm8 (sign-extended)
        emitU8(static_cast<uint8_t>(static_cast<int8_t>(imm)));
    } else {
        emitOp(0x81, true, false, ext, dst);  // op r/m64, imm32 (sign-extended)
        emitU32(static_cast<uint32_t>(imm));
    }
}

void Asm::addImm(int dst, int32_t imm) { emitAluImm(0, dst, imm); }
void Asm::orImm(int dst, int32_t imm) { emitAluImm(1, dst, imm); }
void Asm::andImm(int dst, int32_t imm) { emitAluImm(4, dst, imm); }
void Asm::subImm(int dst, int32_t imm) { emitAluImm(5, dst, imm); }
void Asm::xorImm(int dst, int32_t imm) { emitAluImm(6, dst, imm); }
void Asm::cmpImm(int lhs, int32_t imm) { emitAluImm(7, lhs, imm); }

void Asm::testImm(int lhs, int32_t imm) {
    checkGpr(lhs, "testImm");
    emitOp(0xF7, true, false, 0, lhs);  // test r/m64, imm32 (sign-extended)
    emitU32(static_cast<uint32_t>(imm));
}

void Asm::imul(int dst, int src) {
    checkGpr(dst, "imul dst");
    checkGpr(src, "imul src");
    static const uint8_t op[2] = {0x0F, 0xAF};
    emitInsn(nullptr, 0, op, 2, true, false, dst, src, nullptr);  // imul r64, r/m64
}

void Asm::imul(int dst, int src, int32_t imm) {
    checkGpr(dst, "imul dst");
    checkGpr(src, "imul src");
    if (fitsInt8(imm)) {
        emitOp(0x6B, true, false, dst, src);  // imul r64, r/m64, imm8
        emitU8(static_cast<uint8_t>(static_cast<int8_t>(imm)));
    } else {
        emitOp(0x69, true, false, dst, src);  // imul r64, r/m64, imm32
        emitU32(static_cast<uint32_t>(imm));
    }
}

void Asm::imulImm(int dst, int32_t imm) { imul(dst, dst, imm); }

void Asm::cqo() { emitU8(0x48); emitU8(0x99); }
void Asm::cdq() { emitU8(0x99); }

void Asm::idiv(int src) {
    checkGpr(src, "idiv src");
    emitOp(0xF7, true, false, 7, src);  // idiv r/m64
}

void Asm::div(int src) {
    checkGpr(src, "div src");
    emitOp(0xF7, true, false, 6, src);  // div r/m64
}

void Asm::neg(int reg) {
    checkGpr(reg, "neg");
    emitOp(0xF7, true, false, 3, reg);  // neg r/m64
}

void Asm::not_(int reg) {
    checkGpr(reg, "not");
    emitOp(0xF7, true, false, 2, reg);  // not r/m64
}

void Asm::inc(int reg) {
    checkGpr(reg, "inc");
    emitOp(0xFF, true, false, 0, reg);  // inc r/m64
}

void Asm::dec(int reg) {
    checkGpr(reg, "dec");
    emitOp(0xFF, true, false, 1, reg);  // dec r/m64
}

void Asm::shlImm(int dst, uint8_t count) {
    checkGpr(dst, "shlImm");
    emitOp(0xC1, true, false, 4, dst);  // shl r/m64, imm8
    emitU8(count);
}

void Asm::shrImm(int dst, uint8_t count) {
    checkGpr(dst, "shrImm");
    emitOp(0xC1, true, false, 5, dst);  // shr r/m64, imm8
    emitU8(count);
}

void Asm::sarImm(int dst, uint8_t count) {
    checkGpr(dst, "sarImm");
    emitOp(0xC1, true, false, 7, dst);  // sar r/m64, imm8
    emitU8(count);
}

void Asm::shlCl(int dst) {
    checkGpr(dst, "shlCl");
    emitOp(0xD3, true, false, 4, dst);  // shl r/m64, cl
}

void Asm::shrCl(int dst) {
    checkGpr(dst, "shrCl");
    emitOp(0xD3, true, false, 5, dst);  // shr r/m64, cl
}

void Asm::sarCl(int dst) {
    checkGpr(dst, "sarCl");
    emitOp(0xD3, true, false, 7, dst);  // sar r/m64, cl
}

// ---------------------------------------------------------------------------
// Control flow and flags
// ---------------------------------------------------------------------------

void Asm::jmp(const std::string& label) {
    if (label.empty()) badArg("jmp() requires a non-empty label");
    const size_t at = code.size() + 1;
    emitU8(0xE9);
    emitU32(0);
    fixups_.push_back(Fixup{Fixup::Kind::Branch32, at, label});
}

void Asm::jcc(Cond c, const std::string& label) {
    const int cc = checkCond(c, "jcc");
    if (label.empty()) badArg("jcc() requires a non-empty label");
    const size_t at = code.size() + 2;
    emitU8(0x0F);
    emitU8(static_cast<uint8_t>(0x80 + cc));
    emitU32(0);
    fixups_.push_back(Fixup{Fixup::Kind::Branch32, at, label});
}

void Asm::call(const std::string& label) {
    if (label.empty()) badArg("call() requires a non-empty label");
    const size_t at = code.size() + 1;
    emitU8(0xE8);
    emitU32(0);
    fixups_.push_back(Fixup{Fixup::Kind::Branch32, at, label});
}

void Asm::jmpReg(int reg) {
    checkGpr(reg, "jmpReg");
    emitOp(0xFF, false, false, 4, reg);  // jmp r/m64
}

void Asm::jmpIndirect(const Mem& m) {
    // jmp r/m64 (FF /4); with Mem::ripSym this is `jmp qword ptr [rip+disp32]`
    // (FF 25 rel32), the 6-byte PLT stub used by the dynamic ELF builder.
    emitOp(0xFF, false, false, 4, 0, &m);
}

void Asm::callReg(int reg) {
    checkGpr(reg, "callReg");
    emitOp(0xFF, false, false, 2, reg);  // call r/m64
}

void Asm::ret() { emitU8(0xC3); }

void Asm::push(int reg) {
    checkGpr(reg, "push");
    if (reg >= 8) emitU8(0x41);  // REX.B
    emitU8(static_cast<uint8_t>(0x50 + (reg & 7)));
}

void Asm::pop(int reg) {
    checkGpr(reg, "pop");
    if (reg >= 8) emitU8(0x41);  // REX.B
    emitU8(static_cast<uint8_t>(0x58 + (reg & 7)));
}

void Asm::syscall() {
    emitU8(0x0F);
    emitU8(0x05);
}

void Asm::nop() { emitU8(0x90); }
void Asm::int3() { emitU8(0xCC); }
void Asm::ud2() {
    emitU8(0x0F);
    emitU8(0x0B);
}

void Asm::align(size_t alignment, uint8_t fill) {
    if (!isPow2(alignment)) badArg("align() requires a power-of-two alignment");
    while (code.size() % alignment != 0) emitU8(fill);
}

void Asm::setcc(Cond c, int dst) {
    const int cc = checkCond(c, "setcc");
    checkGpr(dst, "setcc dst");
    // 0F 90+cc /0: low byte of dst.  Low-byte regs 4..7 need REX for SPL etc.
    const bool forceRex = dst >= 4 && dst <= 7;
    static const uint8_t opBase[2] = {0x0F, 0x90};
    const uint8_t op[2] = {opBase[0], static_cast<uint8_t>(opBase[1] + cc)};
    emitInsn(nullptr, 0, op, 2, false, forceRex, 0, dst, nullptr);
}

void Asm::cmov(Cond c, int dst, int src) {
    const int cc = checkCond(c, "cmov");
    checkGpr(dst, "cmov dst");
    checkGpr(src, "cmov src");
    static const uint8_t opBase[2] = {0x0F, 0x40};
    const uint8_t op[2] = {opBase[0], static_cast<uint8_t>(opBase[1] + cc)};
    emitInsn(nullptr, 0, op, 2, true, false, dst, src, nullptr);
}

// ---------------------------------------------------------------------------
// Scalar double precision (SSE2, plus SSE4.1 roundsd)
// ---------------------------------------------------------------------------

void Asm::movqToXmm(int xmmDst, int gprSrc) {
    checkXmm(xmmDst, "movqToXmm dst");
    checkGpr(gprSrc, "movqToXmm src");
    static const uint8_t op[2] = {0x0F, 0x6E};
    emitLegacyOp(0x66, op, 2, true, false, xmmDst, gprSrc, nullptr);  // movq xmm, r64
}

void Asm::movqFromXmm(int gprDst, int xmmSrc) {
    checkGpr(gprDst, "movqFromXmm dst");
    checkXmm(xmmSrc, "movqFromXmm src");
    static const uint8_t op[2] = {0x0F, 0x7E};
    emitLegacyOp(0x66, op, 2, true, false, xmmSrc, gprDst, nullptr);  // movq r64, xmm
}

void Asm::movsd(int dst, int src) {
    checkXmm(dst, "movsd dst");
    checkXmm(src, "movsd src");
    static const uint8_t op[2] = {0x0F, 0x10};
    emitLegacyOp(0xF2, op, 2, false, false, dst, src, nullptr);  // movsd xmm, xmm
}

void Asm::movsd(int dst, const Mem& src) {
    checkXmm(dst, "movsd dst");
    static const uint8_t op[2] = {0x0F, 0x10};
    emitLegacyOp(0xF2, op, 2, false, false, dst, 0, &src);  // movsd xmm, m64
}

void Asm::movsd(const Mem& dst, int src) {
    checkXmm(src, "movsd src");
    static const uint8_t op[2] = {0x0F, 0x11};
    emitLegacyOp(0xF2, op, 2, false, false, src, 0, &dst);  // movsd m64, xmm
}

void Asm::addsd(int dst, int src) {
    checkXmm(dst, "addsd dst");
    checkXmm(src, "addsd src");
    static const uint8_t op[2] = {0x0F, 0x58};
    emitLegacyOp(0xF2, op, 2, false, false, dst, src, nullptr);
}

void Asm::subsd(int dst, int src) {
    checkXmm(dst, "subsd dst");
    checkXmm(src, "subsd src");
    static const uint8_t op[2] = {0x0F, 0x5C};
    emitLegacyOp(0xF2, op, 2, false, false, dst, src, nullptr);
}

void Asm::mulsd(int dst, int src) {
    checkXmm(dst, "mulsd dst");
    checkXmm(src, "mulsd src");
    static const uint8_t op[2] = {0x0F, 0x59};
    emitLegacyOp(0xF2, op, 2, false, false, dst, src, nullptr);
}

void Asm::divsd(int dst, int src) {
    checkXmm(dst, "divsd dst");
    checkXmm(src, "divsd src");
    static const uint8_t op[2] = {0x0F, 0x5E};
    emitLegacyOp(0xF2, op, 2, false, false, dst, src, nullptr);
}

void Asm::sqrtsd(int dst, int src) {
    checkXmm(dst, "sqrtsd dst");
    checkXmm(src, "sqrtsd src");
    static const uint8_t op[2] = {0x0F, 0x51};
    emitLegacyOp(0xF2, op, 2, false, false, dst, src, nullptr);
}

void Asm::ucomisd(int lhs, int rhs) {
    checkXmm(lhs, "ucomisd lhs");
    checkXmm(rhs, "ucomisd rhs");
    static const uint8_t op[2] = {0x0F, 0x2E};
    emitLegacyOp(0x66, op, 2, false, false, lhs, rhs, nullptr);
}

void Asm::cvtsi2sd(int xmmDst, int gprSrc) {
    checkXmm(xmmDst, "cvtsi2sd dst");
    checkGpr(gprSrc, "cvtsi2sd src");
    static const uint8_t op[2] = {0x0F, 0x2A};
    emitLegacyOp(0xF2, op, 2, true, false, xmmDst, gprSrc, nullptr);  // signed 64-bit int
}

void Asm::cvttsd2si(int gprDst, int xmmSrc) {
    checkGpr(gprDst, "cvttsd2si dst");
    checkXmm(xmmSrc, "cvttsd2si src");
    static const uint8_t op[2] = {0x0F, 0x2C};
    emitLegacyOp(0xF2, op, 2, true, false, gprDst, xmmSrc, nullptr);  // 64-bit int result
}

void Asm::xorpd(int dst, int src) {
    checkXmm(dst, "xorpd dst");
    checkXmm(src, "xorpd src");
    static const uint8_t op[2] = {0x0F, 0x57};
    emitLegacyOp(0x66, op, 2, false, false, dst, src, nullptr);
}

void Asm::andpd(int dst, int src) {
    checkXmm(dst, "andpd dst");
    checkXmm(src, "andpd src");
    static const uint8_t op[2] = {0x0F, 0x54};
    emitLegacyOp(0x66, op, 2, false, false, dst, src, nullptr);
}

void Asm::roundsd(int dst, int src, RoundMode mode) {
    checkXmm(dst, "roundsd dst");
    checkXmm(src, "roundsd src");
    const uint8_t imm = static_cast<uint8_t>(mode);
    if (imm > 3) badArg("roundsd mode must be Nearest, Floor, Ceil, or Trunc");
    static const uint8_t op[3] = {0x0F, 0x3A, 0x0B};
    emitLegacyOp(0x66, op, 3, false, false, dst, src, nullptr);
    emitU8(imm);
}

// ---------------------------------------------------------------------------
// Frame placeholder
// ---------------------------------------------------------------------------

size_t Asm::emitFrameSubPlaceholder() {
    const size_t at = code.size();
    // 48 81 EC imm32 = sub rsp, imm32 (fixed 7 bytes so it can be patched).
    static const uint8_t bytes[7] = {0x48, 0x81, 0xEC, 0, 0, 0, 0};
    emitBytes(bytes, 7);
    return at;
}

void Asm::patchFrameSub(size_t at, uint32_t frameSize) {
    if (at + 7 > code.size()) badArg("patchFrameSub offset is out of range");
    if (code[at] != 0x48 || code[at + 1] != 0x81 || code[at + 2] != 0xEC) {
        badArg("patchFrameSub offset does not point at a `sub rsp, imm32` placeholder");
    }
    for (int i = 0; i < 4; ++i) {
        code[at + 3 + i] = static_cast<uint8_t>((frameSize >> (8 * i)) & 0xFF);
    }
}

// ---------------------------------------------------------------------------
// ELF64 output
// ---------------------------------------------------------------------------

uint64_t Asm::resolveSymbol(const std::string& symbol, uint64_t codeBase, uint64_t dataBase,
                            bool* isCode) const {
    auto cit = codeLabels.find(symbol);
    if (cit != codeLabels.end()) {
        if (isCode) *isCode = true;
        return codeBase + static_cast<uint64_t>(cit->second);
    }
    auto dit = dataLabels.find(symbol);
    if (dit != dataLabels.end()) {
        if (isCode) *isCode = false;
        return dataBase + static_cast<uint64_t>(dit->second);
    }
    throw std::runtime_error("x64 assembler: undefined symbol '" + symbol + "'");
}

Asm::Image Asm::buildElf(const std::string& entryLabel, uint64_t loadBase, uint64_t pageAlign) {
    if (!isPow2(pageAlign) || pageAlign < 0x1000) {
        throw std::invalid_argument("x64: pageAlign must be a power of two >= 0x1000");
    }
    if (loadBase % pageAlign != 0) {
        throw std::invalid_argument("x64: loadBase must be aligned to pageAlign");
    }
    auto entryIt = codeLabels.find(entryLabel);
    if (entryIt == codeLabels.end()) {
        if (dataLabels.find(entryLabel) != dataLabels.end()) {
            throw std::runtime_error("x64 assembler: entry label '" + entryLabel +
                                     "' refers to data, not code");
        }
        throw std::runtime_error("x64 assembler: missing entry label '" + entryLabel + "'");
    }
    const uint64_t entryOffset = static_cast<uint64_t>(entryIt->second);
    const uint64_t codeBytes = code.size();
    if (codeBytes == 0 || entryOffset >= codeBytes) {
        throw std::runtime_error("x64 assembler: entry label '" + entryLabel +
                                 "' does not point at emitted code");
    }

    constexpr uint64_t kEhdrSize = 64;
    constexpr uint64_t kPhdrSize = 56;
    constexpr uint64_t kPhnum = 2;
    const uint64_t headerBytes = kEhdrSize + kPhdrSize * kPhnum;  // 176
    const uint64_t codeFileOff = alignUp(headerBytes, pageAlign);
    const uint64_t codeBase = loadBase + codeFileOff;
    const uint64_t dataFileOff = alignUp(codeFileOff + codeBytes, pageAlign);
    const uint64_t dataBase = loadBase + dataFileOff;
    // Keep the RW PT_LOAD non-empty even when the program emits no data.
    const uint64_t dataPayload = data.empty() ? 1 : static_cast<uint64_t>(data.size());
    const uint64_t entry = codeBase + entryOffset;

    // Conservative GC data-segment bounds: bind h_data_lo/h_data_hi to the
    // program's RW data segment if the runtime did not already do so.  The
    // GC root scanner reads [h_data_lo, h_data_hi) word by word.
    if (dataLabels.find("h_data_lo") == dataLabels.end()) {
        dataLabels["h_data_lo"] = 0;
        dataLabels["h_data_hi"] = static_cast<int64_t>(data.size());
    }

    // Patch fixups into `code` (in place, so buildElf can be called again).
    patchFixups(codeBase, dataBase);

    // Assemble the file image.
    const uint64_t fileSize = dataFileOff + dataPayload;
    std::vector<uint8_t> image(static_cast<size_t>(fileSize), 0);

    // ELF64 header.
    image[0] = 0x7F;
    image[1] = 'E';
    image[2] = 'L';
    image[3] = 'F';
    image[4] = 2;  // ELFCLASS64
    image[5] = 1;  // ELFDATA2LSB
    image[6] = 1;  // EV_CURRENT
    image[7] = 0;  // ELFOSABI_NONE
    put16(image, 16, 2);     // e_type = ET_EXEC
    put16(image, 18, 62);    // e_machine = EM_X86_64
    put32(image, 20, 1);     // e_version = EV_CURRENT
    put64(image, 24, entry); // e_entry
    put64(image, 32, 64);    // e_phoff
    put64(image, 40, 0);     // e_shoff (no section headers)
    put32(image, 48, 0);     // e_flags
    put16(image, 52, 64);    // e_ehsize
    put16(image, 54, 56);    // e_phentsize
    put16(image, 56, 2);     // e_phnum
    put16(image, 58, 0);     // e_shentsize
    put16(image, 60, 0);     // e_shnum
    put16(image, 62, 0);     // e_shstrndx

    auto writePhdr = [&](size_t off, uint32_t type, uint32_t flags, uint64_t p_offset,
                         uint64_t p_vaddr, uint64_t filesz, uint64_t memsz) {
        put32(image, off + 0, type);
        put32(image, off + 4, flags);
        put64(image, off + 8, p_offset);
        put64(image, off + 16, p_vaddr);
        put64(image, off + 24, p_vaddr);
        put64(image, off + 32, filesz);
        put64(image, off + 40, memsz);
        put64(image, off + 48, pageAlign);
    };
    constexpr uint32_t kPtLoad = 1;
    constexpr uint32_t kPfX = 1;
    constexpr uint32_t kPfW = 2;
    constexpr uint32_t kPfR = 4;
    // Segment 1 (R|X): ELF header, program headers, padding and code.
    writePhdr(kEhdrSize, kPtLoad, kPfR | kPfX, 0, loadBase, codeFileOff + codeBytes,
              codeFileOff + codeBytes);
    // Segment 2 (R|W): data.
    writePhdr(kEhdrSize + kPhdrSize, kPtLoad, kPfR | kPfW, dataFileOff, dataBase, dataPayload,
              dataPayload);

    // Code and data payloads.
    std::memcpy(image.data() + static_cast<size_t>(codeFileOff), code.data(), code.size());
    if (!data.empty()) {
        std::memcpy(image.data() + static_cast<size_t>(dataFileOff), data.data(), data.size());
    }

    Image out;
    out.bytes = std::move(image);
    out.entry = entry;
    out.codeBase = codeBase;
    out.dataBase = dataBase;
    out.codeFileOffset = codeFileOff;
    out.dataFileOffset = dataFileOff;
    out.codeSize = codeBytes;
    out.dataSize = static_cast<uint64_t>(data.size());
    return out;
}

void Asm::patchFixups(uint64_t codeBase, uint64_t dataBase) {
    for (const Fixup& f : fixups_) {
        bool targetIsCode = false;
        const uint64_t target = resolveSymbol(f.symbol, codeBase, dataBase, &targetIsCode);
        if (f.kind == Fixup::Kind::Abs64) {
            if (f.at + 8 > code.size()) {
                throw std::runtime_error("x64 assembler: internal fixup offset out of range");
            }
            for (int i = 0; i < 8; ++i) {
                code[f.at + static_cast<size_t>(i)] =
                    static_cast<uint8_t>((target >> (8 * i)) & 0xFF);
            }
            continue;
        }
        if (f.kind == Fixup::Kind::Branch32 && !targetIsCode) {
            throw std::runtime_error("x64 assembler: branch/call target '" + f.symbol +
                                     "' is a data label, not code");
        }
        if (f.at + 4 > code.size()) {
            throw std::runtime_error("x64 assembler: internal fixup offset out of range");
        }
        const uint64_t next = codeBase + static_cast<uint64_t>(f.at) + 4;
        // rel32 displacement, computed modulo 2^64; a displacement fits in a
        // signed 32-bit field iff its two's-complement residue is <= 0x7fffffff
        // (non-negative) or >= 0xffffffff80000000 (negative).
        const uint64_t rawDelta = target - next;
        const bool fitsRel32 =
            rawDelta <= 0x7FFFFFFFull || rawDelta >= 0xFFFFFFFF80000000ull;
        if (!fitsRel32) {
            throw std::runtime_error("x64 assembler: rel32 target '" + f.symbol +
                                     "' is out of range");
        }
        const uint32_t bits = static_cast<uint32_t>(rawDelta);
        for (int i = 0; i < 4; ++i) {
            code[f.at + static_cast<size_t>(i)] =
                static_cast<uint8_t>((bits >> (8 * i)) & 0xFF);
        }
    }
}

Asm::Image Asm::buildDynamicElf(const std::string& entryLabel,
                                const DynamicElfOptions& options, uint64_t loadBase,
                                uint64_t pageAlign) {
    if (!isPow2(pageAlign) || pageAlign < 0x1000) {
        throw std::invalid_argument("x64: pageAlign must be a power of two >= 0x1000");
    }
    if (loadBase % pageAlign != 0) {
        throw std::invalid_argument("x64: loadBase must be aligned to pageAlign");
    }
    if (codeLabels.find(entryLabel) == codeLabels.end()) {
        if (dataLabels.find(entryLabel) != dataLabels.end()) {
            throw std::runtime_error("x64 assembler: entry label '" + entryLabel +
                                     "' refers to data, not code");
        }
        throw std::runtime_error("x64 assembler: missing entry label '" + entryLabel + "'");
    }
    const uint64_t codeBefore = static_cast<uint64_t>(code.size());
    if (codeBefore == 0) {
        throw std::runtime_error("x64 assembler: entry label '" + entryLabel +
                                 "' does not point at emitted code");
    }

    constexpr uint64_t kEhdrSize = 64;
    constexpr uint64_t kPhdrSize = 56;
    constexpr uint64_t kPhnum = 6;  // PHDR, INTERP, LOAD RX, LOAD RW, DYNAMIC, GNU_STACK
    const uint64_t headerBytes = kEhdrSize + kPhdrSize * kPhnum;  // 0x190
    const size_t N = options.imports.size();
    // PLT stubs are appended to the code right after the program's code,
    // aligned to 16 bytes; each is a 6-byte `jmp [rip+got_slot]` padded with
    // NOPs.  The code segment starts immediately after the program headers
    // (like the ARM64 dynamic builder); the RW segment is page-aligned.
    const uint64_t codeFileOff = headerBytes;
    const uint64_t stubBase = alignUp(codeBefore, 16);
    const uint64_t finalCodeBytes = stubBase + static_cast<uint64_t>(N) * 16;
    const uint64_t codeBase = loadBase + codeFileOff;
    const uint64_t dataFileOff = alignUp(codeFileOff + finalCodeBytes, pageAlign);
    const uint64_t dataBase = loadBase + dataFileOff;

    // GC data-segment bounds cover only the program's own data emitted so far
    // (the dynamic tables appended below are not roots).  Bind them before the
    // GOT/dynamic tables are appended to `data`.
    if (dataLabels.find("h_data_lo") == dataLabels.end()) {
        dataLabels["h_data_lo"] = 0;
        dataLabels["h_data_hi"] = static_cast<int64_t>(data.size());
    }

    // ---- Dynamic data, appended after the program's own data ----------------
    auto alignData = [&](size_t alignment) {
        while (data.size() % alignment != 0) data.push_back(0);
    };
    auto appendBytes = [&](const std::vector<uint8_t>& bytes, size_t alignment) -> size_t {
        alignData(alignment);
        size_t off = data.size();
        data.insert(data.end(), bytes.begin(), bytes.end());
        return off;
    };

    // GOT: 3 reserved slots (DT_PLTGOT points at its start) + one JUMP_SLOT
    // slot per import.  Data labels are bound now so the PLT stubs emitted
    // below can reference the slots through ordinary RIP-relative fixups.
    alignData(8);
    const size_t gotOff = data.size();
    data.insert(data.end(), 3 * 8, 0);
    std::vector<std::string> gotLabels;
    gotLabels.reserve(N);
    for (size_t i = 0; i < N; ++i) {
        const std::string& label = options.imports[i].pltLabel;
        if (label.empty()) throw std::runtime_error("x64 assembler: empty PLT label");
        if (codeLabels.find(label) != codeLabels.end()) {
            throw std::runtime_error("x64 assembler: duplicate PLT label '" + label + "'");
        }
        std::string got = ".x64_got_" + std::to_string(i);
        dataBind(got);
        data.insert(data.end(), 8, 0);
        gotLabels.push_back(got);
    }
    const uint64_t gotV = dataBase + gotOff;

    // .dynstr: leading NUL, DT_NEEDED library names, optional DT_RUNPATH, then
    // imported symbol names.
    std::vector<uint8_t> dynstr;
    dynstr.push_back(0);
    auto addDynStr = [&](const std::string& s) -> uint32_t {
        uint32_t off = static_cast<uint32_t>(dynstr.size());
        dynstr.insert(dynstr.end(), s.begin(), s.end());
        dynstr.push_back(0);
        return off;
    };
    std::vector<uint32_t> neededNameOff;
    for (const std::string& lib : options.needed) neededNameOff.push_back(addDynStr(lib));
    uint32_t runpathNameOff = 0;
    bool hasRunpath = false;
    if (!options.runpaths.empty()) {
        std::string joined;
        for (const std::string& dir : options.runpaths) {
            if (dir.empty()) continue;
            if (!joined.empty()) joined += ':';
            joined += dir;
        }
        if (!joined.empty()) {
            runpathNameOff = addDynStr(joined);
            hasRunpath = true;
        }
    }
    std::vector<uint32_t> symbolNameOff;
    for (const DynamicImport& imp : options.imports) symbolNameOff.push_back(addDynStr(imp.symbol));

    // .dynsym: null entry + one STB_GLOBAL/STT_FUNC/SHN_UNDEF entry per import.
    std::vector<uint8_t> dynsym(24 * (N + 1), 0);
    for (size_t i = 0; i < N; ++i) {
        size_t e = 24 * (i + 1);
        put32(dynsym, e + 0, symbolNameOff[i]);
        dynsym[e + 4] = 0x12;  // (STB_GLOBAL << 4) | STT_FUNC
    }

    // SysV hash (DT_HASH): nbucket buckets + nchain chains.
    const uint32_t nbucket = 4;
    const uint32_t nchain = static_cast<uint32_t>(N + 1);
    std::vector<uint32_t> buckets(nbucket, 0), chains(nchain, 0);
    for (size_t i = 1; i <= N; ++i) {
        uint32_t b = elfHash(options.imports[i - 1].symbol) % nbucket;
        chains[i] = buckets[b];
        buckets[b] = static_cast<uint32_t>(i);
    }
    std::vector<uint8_t> hash(8 + 4 * nbucket + 4 * nchain, 0);
    put32(hash, 0, nbucket);
    put32(hash, 4, nchain);
    for (uint32_t i = 0; i < nbucket; ++i) put32(hash, 8 + 4 * i, buckets[i]);
    for (uint32_t i = 0; i < nchain; ++i) put32(hash, 8 + 4 * nbucket + 4 * i, chains[i]);

    // .rela.plt: one R_X86_64_JUMP_SLOT (type 7) per import; eager binding
    // fills the GOT slots before the entry point runs.
    std::vector<uint8_t> rela(24 * N, 0);
    for (size_t i = 0; i < N; ++i) {
        put64(rela, 24 * i + 0, gotV + (3 + i) * 8);
        put64(rela, 24 * i + 8, ((static_cast<uint64_t>(i + 1)) << 32) | 7u);
        put64(rela, 24 * i + 16, 0);
    }

    const size_t dynstrOff = appendBytes(dynstr, 8);
    const size_t dynsymOff = appendBytes(dynsym, 8);
    const size_t hashOff = appendBytes(hash, 8);
    const size_t relaOff = appendBytes(rela, 8);
    const uint64_t dynstrV = dataBase + dynstrOff;
    const uint64_t dynsymV = dataBase + dynsymOff;
    const uint64_t hashV = dataBase + hashOff;
    const uint64_t relaV = dataBase + relaOff;

    // PT_DYNAMIC entries (same set as the ARM64 dynamic builder, adapted to
    // x86-64: DT_PLTREL=DT_RELA, R_X86_64_JUMP_SLOT relocations).
    std::vector<std::pair<int64_t, uint64_t>> dyn;
    for (size_t i = 0; i < options.needed.size(); ++i) {
        dyn.push_back({1, neededNameOff[i]});  // DT_NEEDED
    }
    if (hasRunpath) dyn.push_back({29, runpathNameOff});  // DT_RUNPATH (colon-separated)
    dyn.push_back({4, hashV});                    // DT_HASH
    dyn.push_back({5, dynstrV});                  // DT_STRTAB
    dyn.push_back({6, dynsymV});                  // DT_SYMTAB
    dyn.push_back({10, dynstr.size()});           // DT_STRSZ
    dyn.push_back({11, 24});                      // DT_SYMENT
    dyn.push_back({3, gotV});                     // DT_PLTGOT
    if (N > 0) {
        dyn.push_back({2, 24 * N});               // DT_PLTRELSZ
        dyn.push_back({20, 7});                   // DT_PLTREL = DT_RELA
        dyn.push_back({23, relaV});               // DT_JMPREL
    }
    dyn.push_back({30, 0x8});                     // DT_FLAGS = DF_BIND_NOW
    dyn.push_back({0x6ffffffb, 0x1});             // DT_FLAGS_1 = DF_1_NOW
    dyn.push_back({24, 0});                       // DT_BIND_NOW
    dyn.push_back({0, 0});                        // DT_NULL
    std::vector<uint8_t> dynBytes;
    for (const auto& kv : dyn) {
        append64(dynBytes, static_cast<uint64_t>(kv.first));
        append64(dynBytes, kv.second);
    }
    const size_t dynOff = appendBytes(dynBytes, 8);
    const size_t dynSize = dynBytes.size();

    const std::string interpPath = "/lib64/ld-linux-x86-64.so.2";
    std::vector<uint8_t> interpBytes(interpPath.begin(), interpPath.end());
    interpBytes.push_back(0);
    const size_t interpOff = appendBytes(interpBytes, 1);

    // PLT stubs: codeLabels[pltLabel] -> `jmp qword ptr [rip + got_slot]`
    // (FF 25 rel32) padded with NOPs to a 16-byte slot.  Call sites already
    // reference the label; patchFixups below resolves both the call rel32 and
    // the stub's RIP-relative GOT reference.
    while (static_cast<uint64_t>(code.size()) < stubBase) emitU8(0x90);
    for (size_t i = 0; i < N; ++i) {
        const std::string& label = options.imports[i].pltLabel;
        bind(label);
        const size_t slotStart = code.size();
        jmpIndirect(Mem::ripSym(gotLabels[i]));
        while (code.size() < slotStart + 16) emitU8(0x90);
        if (code.size() != slotStart + 16) {
            throw std::runtime_error("x64 assembler: internal PLT size mismatch");
        }
    }
    if (static_cast<uint64_t>(code.size()) != finalCodeBytes) {
        throw std::runtime_error("x64 assembler: internal PLT size mismatch");
    }

    patchFixups(codeBase, dataBase);

    const uint64_t entryOffset = static_cast<uint64_t>(codeLabels.find(entryLabel)->second);
    if (entryOffset >= code.size()) {
        throw std::runtime_error("x64 assembler: entry label '" + entryLabel +
                                 "' does not point at emitted code");
    }
    const uint64_t entry = codeBase + entryOffset;

    // ---- Final image --------------------------------------------------------
    const uint64_t dataBytes = data.size();
    std::vector<uint8_t> image(static_cast<size_t>(dataFileOff + dataBytes), 0);
    image[0] = 0x7F;
    image[1] = 'E';
    image[2] = 'L';
    image[3] = 'F';
    image[4] = 2;  // ELFCLASS64
    image[5] = 1;  // ELFDATA2LSB
    image[6] = 1;  // EV_CURRENT
    image[7] = 0;  // ELFOSABI_NONE
    put16(image, 16, 2);          // ET_EXEC
    put16(image, 18, 62);         // EM_X86_64
    put32(image, 20, 1);          // EV_CURRENT
    put64(image, 24, entry);
    put64(image, 32, 64);         // e_phoff
    put64(image, 40, 0);          // e_shoff (no section headers)
    put32(image, 48, 0);          // e_flags
    put16(image, 52, 64);         // e_ehsize
    put16(image, 54, 56);         // e_phentsize
    put16(image, 56, static_cast<uint16_t>(kPhnum));
    put16(image, 58, 64);         // e_shentsize (no sections; conventional value)
    put16(image, 60, 0);          // e_shnum
    put16(image, 62, 0);          // e_shstrndx

    auto writePhdr = [&](size_t idx, uint32_t type, uint32_t flags, uint64_t p_offset,
                         uint64_t p_vaddr, uint64_t filesz, uint64_t memsz, uint64_t align) {
        size_t off = kEhdrSize + idx * kPhdrSize;
        put32(image, off + 0, type);
        put32(image, off + 4, flags);
        put64(image, off + 8, p_offset);
        put64(image, off + 16, p_vaddr);
        put64(image, off + 24, p_vaddr);
        put64(image, off + 32, filesz);
        put64(image, off + 40, memsz);
        put64(image, off + 48, align);
    };
    writePhdr(0, 6 /*PT_PHDR*/, 4 /*R*/, 64, loadBase + 64, kPhnum * kPhdrSize,
              kPhnum * kPhdrSize, 8);
    writePhdr(1, 3 /*PT_INTERP*/, 4 /*R*/, dataFileOff + interpOff, dataBase + interpOff,
              interpBytes.size(), interpBytes.size(), 1);
    writePhdr(2, 1 /*PT_LOAD*/, 5 /*R|X*/, 0, loadBase, codeFileOff + finalCodeBytes,
              codeFileOff + finalCodeBytes, pageAlign);
    writePhdr(3, 1 /*PT_LOAD*/, 6 /*R|W*/, dataFileOff, dataBase, dataBytes, dataBytes,
              pageAlign);
    writePhdr(4, 2 /*PT_DYNAMIC*/, 6 /*R|W*/, dataFileOff + dynOff, dataBase + dynOff, dynSize,
              dynSize, 8);
    writePhdr(5, 0x6474e551 /*PT_GNU_STACK*/, 6 /*R|W*/, 0, 0, 0, 0, 16);

    std::memcpy(image.data() + static_cast<size_t>(codeFileOff), code.data(), code.size());
    std::memcpy(image.data() + static_cast<size_t>(dataFileOff), data.data(), data.size());

    Image out;
    out.bytes = std::move(image);
    out.entry = entry;
    out.codeBase = codeBase;
    out.dataBase = dataBase;
    out.codeFileOffset = codeFileOff;
    out.dataFileOffset = dataFileOff;
    out.codeSize = finalCodeBytes;
    out.dataSize = dataBytes;
    return out;
}

}  // namespace x64
