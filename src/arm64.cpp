#include "arm64.hpp"

#include <cassert>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace a64 {

namespace {

uint64_t alignUp(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }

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
void append32(std::vector<uint8_t>& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}
void append16(std::vector<uint8_t>& b, uint16_t v) {
    for (int i = 0; i < 2; ++i) b.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}
// DWARF LEB128 encoders (unsigned and signed).
void appendUleb(std::vector<uint8_t>& b, uint64_t v) {
    do {
        uint8_t byte = static_cast<uint8_t>(v & 0x7F);
        v >>= 7;
        if (v) byte |= 0x80;
        b.push_back(byte);
    } while (v);
}
void appendSleb(std::vector<uint8_t>& b, int64_t v) {
    bool more = true;
    while (more) {
        uint8_t byte = static_cast<uint8_t>(v & 0x7F);
        v >>= 7;
        if ((v == 0 && (byte & 0x40) == 0) || (v == -1 && (byte & 0x40) != 0)) {
            more = false;
        } else {
            byte |= 0x80;
        }
        b.push_back(byte);
    }
}
void appendStr(std::vector<uint8_t>& b, const std::string& s) {
    b.insert(b.end(), s.begin(), s.end());
    b.push_back(0);
}

// SysV ELF hash used by DT_HASH (only emitted for completeness; the main
// executable exports no symbols in v1, so the dynamic linker never looks up a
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

std::string Asm::newLabel(const std::string& prefix) {
    return "." + prefix + "_" + std::to_string(labelCounter_++);
}

void Asm::bind(const std::string& label) { codeLabels[label] = static_cast<int64_t>(here()); }

void Asm::dataBind(const std::string& label) { dataLabels[label] = static_cast<int64_t>(data.size()); }

void Asm::dataAlign(size_t alignment) {
    while (data.size() % alignment != 0) data.push_back(0);
}

void Asm::dataDword(uint32_t v) {
    for (int i = 0; i < 4; ++i) data.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}

std::string Asm::addString(const std::string& s) {
    dataAlign(8);
    std::string lbl = newLabel("str");
    dataBind(lbl);
    uint64_t len = s.size();
    for (int i = 0; i < 8; ++i) data.push_back(static_cast<uint8_t>((len >> (8 * i)) & 0xFF));
    for (char c : s) data.push_back(static_cast<uint8_t>(c));
    data.push_back(0);
    return lbl;  // header label; byte data starts at lbl+8
}

std::string Asm::addBytes(const std::string& bytes) {
    dataAlign(8);
    std::string lbl = newLabel("bytes");
    dataBind(lbl);
    for (char c : bytes) data.push_back(static_cast<uint8_t>(c));
    return lbl;
}

std::string Asm::addGlobal(const std::string& name, uint64_t initial) {
    dataAlign(8);
    dataBind(name);
    for (int i = 0; i < 8; ++i) data.push_back(static_cast<uint8_t>((initial >> (8 * i)) & 0xFF));
    return name;
}

// ---------------------------------------------------------------------------
// Instructions
// ---------------------------------------------------------------------------

void Asm::movz(int rd, uint16_t imm, int hw) {
    emit(0xD2800000u | (static_cast<uint32_t>(hw & 3) << 21) | (static_cast<uint32_t>(imm) << 5) |
         static_cast<uint32_t>(rd & 31));
}

void Asm::movk(int rd, uint16_t imm, int hw) {
    emit(0xF2800000u | (static_cast<uint32_t>(hw & 3) << 21) | (static_cast<uint32_t>(imm) << 5) |
         static_cast<uint32_t>(rd & 31));
}

void Asm::movImm(int rd, uint64_t value) {
    uint16_t c0 = static_cast<uint16_t>(value & 0xFFFF);
    uint16_t c1 = static_cast<uint16_t>((value >> 16) & 0xFFFF);
    uint16_t c2 = static_cast<uint16_t>((value >> 32) & 0xFFFF);
    uint16_t c3 = static_cast<uint16_t>((value >> 48) & 0xFFFF);
    movz(rd, c0, 0);
    if (c1) movk(rd, c1, 1);
    if (c2) movk(rd, c2, 2);
    if (c3) movk(rd, c3, 3);
}

void Asm::mov(int rd, int rm) { emit(0xAA0003E0u | (static_cast<uint32_t>(rm & 31) << 16) | (rd & 31)); }

void Asm::add(int rd, int rn, int rm) {
    emit(0x8B000000u | (static_cast<uint32_t>(rm & 31) << 16) | (static_cast<uint32_t>(rn & 31) << 5) | (rd & 31));
}
void Asm::addi(int rd, int rn, uint32_t imm12) {
    emit(0x91000000u | ((imm12 & 0xFFF) << 10) | (static_cast<uint32_t>(rn & 31) << 5) | (rd & 31));
}
void Asm::sub(int rd, int rn, int rm) {
    emit(0xCB000000u | (static_cast<uint32_t>(rm & 31) << 16) | (static_cast<uint32_t>(rn & 31) << 5) | (rd & 31));
}
void Asm::subi(int rd, int rn, uint32_t imm12) {
    emit(0xD1000000u | ((imm12 & 0xFFF) << 10) | (static_cast<uint32_t>(rn & 31) << 5) | (rd & 31));
}
void Asm::mul(int rd, int rn, int rm) {
    emit(0x9B007C00u | (static_cast<uint32_t>(rm & 31) << 16) | (static_cast<uint32_t>(rn & 31) << 5) | (rd & 31));
}
void Asm::sdiv(int rd, int rn, int rm) {
    emit(0x9AC00C00u | (static_cast<uint32_t>(rm & 31) << 16) | (static_cast<uint32_t>(rn & 31) << 5) | (rd & 31));
}
void Asm::udiv(int rd, int rn, int rm) {
    emit(0x9AC00800u | (static_cast<uint32_t>(rm & 31) << 16) | (static_cast<uint32_t>(rn & 31) << 5) | (rd & 31));
}
void Asm::msub(int rd, int rn, int rm, int ra) {
    emit(0x9B008000u | (static_cast<uint32_t>(rm & 31) << 16) |
         (static_cast<uint32_t>(ra & 31) << 10) | (static_cast<uint32_t>(rn & 31) << 5) | (rd & 31));
}
void Asm::neg(int rd, int rm) {
    emit(0xCB0003E0u | (static_cast<uint32_t>(rm & 31) << 16) | (rd & 31));
}
void Asm::mvn(int rd, int rm) {
    emit(0xAA2003E0u | (static_cast<uint32_t>(rm & 31) << 16) | (rd & 31));
}
void Asm::and_(int rd, int rn, int rm) {
    emit(0x8A000000u | (static_cast<uint32_t>(rm & 31) << 16) | (static_cast<uint32_t>(rn & 31) << 5) | (rd & 31));
}
void Asm::orr(int rd, int rn, int rm) {
    emit(0xAA000000u | (static_cast<uint32_t>(rm & 31) << 16) | (static_cast<uint32_t>(rn & 31) << 5) | (rd & 31));
}
void Asm::eor(int rd, int rn, int rm) {
    emit(0xCA000000u | (static_cast<uint32_t>(rm & 31) << 16) | (static_cast<uint32_t>(rn & 31) << 5) | (rd & 31));
}
void Asm::lslv(int rd, int rn, int rm) {
    emit(0x9AC02000u | (static_cast<uint32_t>(rm & 31) << 16) | (static_cast<uint32_t>(rn & 31) << 5) | (rd & 31));
}
void Asm::lsrv(int rd, int rn, int rm) {
    emit(0x9AC02400u | (static_cast<uint32_t>(rm & 31) << 16) | (static_cast<uint32_t>(rn & 31) << 5) | (rd & 31));
}
void Asm::asrv(int rd, int rn, int rm) {
    emit(0x9AC02800u | (static_cast<uint32_t>(rm & 31) << 16) | (static_cast<uint32_t>(rn & 31) << 5) | (rd & 31));
}
void Asm::cmp(int rn, int rm) {
    emit(0xEB00001Fu | (static_cast<uint32_t>(rm & 31) << 16) | (static_cast<uint32_t>(rn & 31) << 5));
}
void Asm::cmpi(int rn, uint32_t imm12) {
    emit(0xF100001Fu | ((imm12 & 0xFFF) << 10) | (static_cast<uint32_t>(rn & 31) << 5));
}
void Asm::cset(int rd, Cond c) {
    emit(0x9A9F07E0u | (static_cast<uint32_t>(invertCond(c)) << 12) | (rd & 31));
}
void Asm::csel(int rd, int rn, int rm, Cond c) {
    emit(0x9A800000u | (static_cast<uint32_t>(rm & 31) << 16) | (static_cast<uint32_t>(c) << 12) |
         (static_cast<uint32_t>(rn & 31) << 5) | (rd & 31));
}

void Asm::sxtw(int xd, int wn) {
    // SBFM Xd, Xn, #0, #31
    emit(0x93407C00u | (static_cast<uint32_t>(wn & 31) << 5) |
         static_cast<uint32_t>(xd & 31));
}

void Asm::zeroExtendW(int xd, int wn) {
    // ORR Wd, WZR, Wm (mov wd, wm): writing Wd clears Xd[63:32].
    emit(0x2A0003E0u | (static_cast<uint32_t>(wn & 31) << 16) |
         static_cast<uint32_t>(xd & 31));
}

void Asm::cmpZeroW(int rn) {
    // SUBS WZR, Wn, #0 (cmp wn, #0)
    emit(0x7100001Fu | (static_cast<uint32_t>(rn & 31) << 5));
}

void Asm::b(const std::string& label) {
    fixups_.push_back(Fixup{Fixup::Kind::B26, here(), label, 0});
    emit(0x14000000u);
}
void Asm::bl(const std::string& label) {
    fixups_.push_back(Fixup{Fixup::Kind::BL26, here(), label, 0});
    emit(0x94000000u);
}
void Asm::bcond(Cond c, const std::string& label) {
    fixups_.push_back(Fixup{Fixup::Kind::B19, here(), label, 0});
    emit(0x54000000u | (static_cast<uint32_t>(c) & 15));
}
void Asm::cbz(int rt, const std::string& label) {
    fixups_.push_back(Fixup{Fixup::Kind::CBZ19, here(), label, 0});
    emit(0xB4000000u | (rt & 31));
}
void Asm::cbnz(int rt, const std::string& label) {
    fixups_.push_back(Fixup{Fixup::Kind::CBNZ19, here(), label, 0});
    emit(0xB5000000u | (rt & 31));
}
void Asm::ret() { emit(0xD65F03C0u); }
void Asm::br(int rn) { emit(0xD61F0000u | (static_cast<uint32_t>(rn & 31) << 5)); }
void Asm::blr(int rn) { emit(0xD63F0000u | (static_cast<uint32_t>(rn & 31) << 5)); }
void Asm::svc(uint16_t imm) { emit(0xD4000001u | (static_cast<uint32_t>(imm) << 5)); }
void Asm::brk(uint16_t imm) { emit(0xD4200000u | (static_cast<uint32_t>(imm) << 5)); }

void Asm::ldr(int rt, int rn, uint32_t off) {
    assert(off % 8 == 0);
    emit(0xF9400000u | (((off / 8) & 0xFFF) << 10) | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::str(int rt, int rn, uint32_t off) {
    assert(off % 8 == 0);
    emit(0xF9000000u | (((off / 8) & 0xFFF) << 10) | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::ldur(int rt, int rn, int32_t off) {
    emit(0xF8400000u | ((static_cast<uint32_t>(off) & 0x1FF) << 12) | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::stur(int rt, int rn, int32_t off) {
    emit(0xF8000000u | ((static_cast<uint32_t>(off) & 0x1FF) << 12) | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::ldrReg(int rt, int rn, int rm) {
    emit(0xF8607800u | (static_cast<uint32_t>(rm & 31) << 16) | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::strReg(int rt, int rn, int rm) {
    emit(0xF8207800u | (static_cast<uint32_t>(rm & 31) << 16) | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::ldrb(int rt, int rn, uint32_t off) {
    emit(0x39400000u | ((off & 0xFFF) << 10) | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::strb(int rt, int rn, uint32_t off) {
    emit(0x39000000u | ((off & 0xFFF) << 10) | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
// 32-bit and 16-bit plain loads/stores. Encodings checked against GNU as:
//   ldr w0,[x1]       = 0xB9400020   str w0,[x1]  = 0xB9000020
//   ldr w2,[x3,#4]    = 0xB9400462   str w4,[x5,#8] = 0xB90008A4
//   ldrh w0,[x1]      = 0x79400020   strh w0,[x1] = 0x79000020
//   ldrh w2,[x3,#2]   = 0x79400462   strh w4,[x5,#4] = 0x790008A4
void Asm::ldrW(int rt, int rn, uint32_t off) {
    assert(off % 4 == 0);
    emit(0xB9400000u | (((off / 4) & 0xFFF) << 10) | (static_cast<uint32_t>(rn & 31) << 5) |
         (rt & 31));
}
void Asm::strW(int rt, int rn, uint32_t off) {
    assert(off % 4 == 0);
    emit(0xB9000000u | (((off / 4) & 0xFFF) << 10) | (static_cast<uint32_t>(rn & 31) << 5) |
         (rt & 31));
}
void Asm::ldrh(int rt, int rn, uint32_t off) {
    assert(off % 2 == 0);
    emit(0x79400000u | (((off / 2) & 0xFFF) << 10) | (static_cast<uint32_t>(rn & 31) << 5) |
         (rt & 31));
}
void Asm::strh(int rt, int rn, uint32_t off) {
    assert(off % 2 == 0);
    emit(0x79000000u | (((off / 2) & 0xFFF) << 10) | (static_cast<uint32_t>(rn & 31) << 5) |
         (rt & 31));
}
// Atomics / memory ordering. Encodings verified against GNU as:
//   ldaxr x0,[x1]        = 0xC85FFC20     stlxr w2,x0,[x1] = 0xC802FC20
//   ldxr  x0,[x1]        = 0xC85F7C20     stxr  w2,x0,[x1] = 0xC8027C20
//   ldar  x0,[x1]        = 0xC8DFFC20     stlr  x0,[x1]    = 0xC89FFC20
//   ldarb w0,[x1]        = 0x08DFFC20     ldarh w0,[x1]    = 0x48DFFC20
//   ldar  w0,[x1]        = 0x88DFFC20
//   stlrb w0,[x1]        = 0x089FFC20     stlrh w0,[x1]    = 0x489FFC20
//   stlr  w0,[x1]        = 0x889FFC20
//   ldxrb w0,[x1]        = 0x085F7C20     stxrb w2,w0,[x1] = 0x08027C20
//   ldaxrb w0,[x1]       = 0x085FFC20     stlxrb w2,w0,[x1] = 0x0802FC20
//   ldxrh w0,[x1]        = 0x485F7C20     stxrh w2,w0,[x1] = 0x48027C20
//   ldaxrh w0,[x1]       = 0x485FFC20     stlxrh w2,w0,[x1] = 0x4802FC20
//   ldxr  w0,[x1]        = 0x885F7C20     stxr  w2,w0,[x1] = 0x88027C20
//   ldaxr w0,[x1]        = 0x885FFC20     stlxr w2,w0,[x1] = 0x8802FC20
//   dmb ish/sy/ld/st     = 0xD5033BBF / 0xD5033FBF / 0xD5033DBF / 0xD5033EBF
//   dmb ishld/ishst      = 0xD50339BF / 0xD5033ABF
//   clrex                = 0xD5033F5F     yield            = 0xD503203F
void Asm::ldaxr(int rt, int rn) {
    emit(0xC85FFC00u | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::stlxr(int rs, int rt, int rn) {
    emit(0xC800FC00u | (static_cast<uint32_t>(rs & 31) << 16) |
         (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::ldxr(int rt, int rn) {
    emit(0xC85F7C00u | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::stxr(int rs, int rt, int rn) {
    emit(0xC8007C00u | (static_cast<uint32_t>(rs & 31) << 16) |
         (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::ldar(int rt, int rn) {
    emit(0xC8DFFC00u | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::stlr(int rt, int rn) {
    emit(0xC89FFC00u | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::ldarb(int rt, int rn) {
    emit(0x08DFFC00u | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::ldarh(int rt, int rn) {
    emit(0x48DFFC00u | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::ldarW(int rt, int rn) {
    emit(0x88DFFC00u | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::stlrb(int rt, int rn) {
    emit(0x089FFC00u | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::stlrh(int rt, int rn) {
    emit(0x489FFC00u | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::stlrW(int rt, int rn) {
    emit(0x889FFC00u | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::ldxrb(int rt, int rn) {
    emit(0x085F7C00u | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::stxrb(int rs, int rt, int rn) {
    emit(0x08007C00u | (static_cast<uint32_t>(rs & 31) << 16) |
         (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::ldaxrb(int rt, int rn) {
    emit(0x085FFC00u | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::stlxrb(int rs, int rt, int rn) {
    emit(0x0800FC00u | (static_cast<uint32_t>(rs & 31) << 16) |
         (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::ldxrh(int rt, int rn) {
    emit(0x485F7C00u | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::stxrh(int rs, int rt, int rn) {
    emit(0x48007C00u | (static_cast<uint32_t>(rs & 31) << 16) |
         (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::ldaxrh(int rt, int rn) {
    emit(0x485FFC00u | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::stlxrh(int rs, int rt, int rn) {
    emit(0x4800FC00u | (static_cast<uint32_t>(rs & 31) << 16) |
         (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::ldxrW(int rt, int rn) {
    emit(0x885F7C00u | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::stxrW(int rs, int rt, int rn) {
    emit(0x88007C00u | (static_cast<uint32_t>(rs & 31) << 16) |
         (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::ldaxrW(int rt, int rn) {
    emit(0x885FFC00u | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::stlxrW(int rs, int rt, int rn) {
    emit(0x8800FC00u | (static_cast<uint32_t>(rs & 31) << 16) |
         (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::dmbIsh() { emit(0xD5033BBFu); }
void Asm::dmbIshld() { emit(0xD50339BFu); }
void Asm::dmbIshst() { emit(0xD5033ABFu); }
void Asm::dmbSy() { emit(0xD5033FBFu); }
void Asm::dmbLd() { emit(0xD5033DBFu); }
void Asm::dmbSt() { emit(0xD5033EBFu); }
void Asm::clrex() { emit(0xD5033F5Fu); }
void Asm::yield() { emit(0xD503203Fu); }
// MRS/MSR TPIDR_EL0: 0xD53BD049 for `mrs x9, tpidr_el0`,
// 0xD51BD049 for `msr tpidr_el0, x9` and 0xD51BD05F for `msr tpidr_el0, xzr`.
void Asm::mrsTpidrEl0(int rt) { emit(0xD53BD040u | (rt & 31)); }
void Asm::msrTpidrEl0(int rt) { emit(0xD51BD040u | (rt & 31)); }

void Asm::stpPre(int rt, int rt2, int rn, int32_t off) {
    assert(off % 8 == 0);
    emit(0xA9800000u | ((static_cast<uint32_t>(off / 8) & 0x7F) << 15) |
         (static_cast<uint32_t>(rt2 & 31) << 10) | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}
void Asm::ldpPost(int rt, int rt2, int rn, int32_t off) {
    assert(off % 8 == 0);
    emit(0xA8C00000u | ((static_cast<uint32_t>(off / 8) & 0x7F) << 15) |
         (static_cast<uint32_t>(rt2 & 31) << 10) | (static_cast<uint32_t>(rn & 31) << 5) | (rt & 31));
}

void Asm::movAbs(int rd, const std::string& symbol) {
    struct Part { uint16_t imm; int hw; };
    // movz + three movk, all patched at finalization.
    movz(rd, 0, 0);
    fixups_.push_back(Fixup{Fixup::Kind::ABS, here() - 4, symbol, 0});
    for (int hw = 1; hw <= 3; ++hw) {
        movk(rd, 0, hw);
        fixups_.push_back(Fixup{Fixup::Kind::ABS, here() - 4, symbol, hw * 16});
    }
}

void Asm::fmovDX(int d, int x) { emit(0x9E670000u | (static_cast<uint32_t>(x & 31) << 5) | (d & 31)); }
void Asm::fmovXD(int x, int d) { emit(0x9E660000u | (static_cast<uint32_t>(d & 31) << 5) | (x & 31)); }
void Asm::fadd(int dd, int dn, int dm) {
    emit(0x1E602800u | (static_cast<uint32_t>(dm & 31) << 16) | (static_cast<uint32_t>(dn & 31) << 5) | (dd & 31));
}
void Asm::fsub(int dd, int dn, int dm) {
    emit(0x1E603800u | (static_cast<uint32_t>(dm & 31) << 16) | (static_cast<uint32_t>(dn & 31) << 5) | (dd & 31));
}
void Asm::fmul(int dd, int dn, int dm) {
    emit(0x1E600800u | (static_cast<uint32_t>(dm & 31) << 16) | (static_cast<uint32_t>(dn & 31) << 5) | (dd & 31));
}
void Asm::fdiv(int dd, int dn, int dm) {
    emit(0x1E601800u | (static_cast<uint32_t>(dm & 31) << 16) | (static_cast<uint32_t>(dn & 31) << 5) | (dd & 31));
}
void Asm::fmadd(int dd, int dn, int dm, int da) {
    emit(0x1F400000u | (static_cast<uint32_t>(dm & 31) << 16) |
         (static_cast<uint32_t>(da & 31) << 10) | (static_cast<uint32_t>(dn & 31) << 5) | (dd & 31));
}
void Asm::fmsub(int dd, int dn, int dm, int da) {
    emit(0x1F408000u | (static_cast<uint32_t>(dm & 31) << 16) |
         (static_cast<uint32_t>(da & 31) << 10) | (static_cast<uint32_t>(dn & 31) << 5) | (dd & 31));
}
void Asm::fneg(int dd, int dn) { emit(0x1E614000u | (static_cast<uint32_t>(dn & 31) << 5) | (dd & 31)); }
void Asm::fabs(int dd, int dn) { emit(0x1E60C000u | (static_cast<uint32_t>(dn & 31) << 5) | (dd & 31)); }
void Asm::fsqrt(int dd, int dn) { emit(0x1E61C000u | (static_cast<uint32_t>(dn & 31) << 5) | (dd & 31)); }
void Asm::fcmp(int dn, int dm) {
    emit(0x1E602000u | (static_cast<uint32_t>(dm & 31) << 16) | (static_cast<uint32_t>(dn & 31) << 5));
}
void Asm::scvtf(int dd, int xn) { emit(0x9E620000u | (static_cast<uint32_t>(xn & 31) << 5) | (dd & 31)); }
void Asm::fcvtzs(int xd, int dn) { emit(0x9E780000u | (static_cast<uint32_t>(dn & 31) << 5) | (xd & 31)); }
void Asm::frinta(int dd, int dn) { emit(0x1E664000u | (static_cast<uint32_t>(dn & 31) << 5) | (dd & 31)); }
void Asm::frintm(int dd, int dn) { emit(0x1E654000u | (static_cast<uint32_t>(dn & 31) << 5) | (dd & 31)); }
void Asm::frintp(int dd, int dn) { emit(0x1E64C000u | (static_cast<uint32_t>(dn & 31) << 5) | (dd & 31)); }
void Asm::frintz(int dd, int dn) { emit(0x1E65C000u | (static_cast<uint32_t>(dn & 31) << 5) | (dd & 31)); }

size_t Asm::emitFrameSubPlaceholder() {
    size_t at = here();
    emit(0xD10003FFu);  // sub sp, sp, #0
    return at;
}

void Asm::patchFrameSub(size_t at, uint32_t frameSize) {
    assert(at % 4 == 0 && at / 4 < code.size());
    code[at / 4] = 0xD10003FFu | ((frameSize & 0xFFF) << 10);
}

uint64_t Asm::resolveSymbol(const std::string& symbol, uint64_t codeBase, uint64_t dataBase,
                            size_t /*codeSize*/, size_t /*dataFileOffset*/) const {
    auto cit = codeLabels.find(symbol);
    if (cit != codeLabels.end()) return codeBase + static_cast<uint64_t>(cit->second);
    auto dit = dataLabels.find(symbol);
    if (dit != dataLabels.end()) return dataBase + static_cast<uint64_t>(dit->second);
    throw std::runtime_error("native assembler: undefined symbol '" + symbol + "'");
}

void Asm::resolveFixups(uint64_t codeBase, uint64_t dataBase) {
    for (const Fixup& f : fixups_) {
        uint64_t target = 0;
        bool targetIsCode = false;
        if (auto cit = codeLabels.find(f.symbol); cit != codeLabels.end()) {
            target = codeBase + static_cast<uint64_t>(cit->second);
            targetIsCode = true;
        } else if (auto dit = dataLabels.find(f.symbol); dit != dataLabels.end()) {
            target = dataBase + static_cast<uint64_t>(dit->second);
        } else {
            throw std::runtime_error("native assembler: undefined symbol '" + f.symbol + "'");
        }
        uint32_t& insn = code[f.at / 4];
        if (f.kind == Fixup::Kind::B26 || f.kind == Fixup::Kind::BL26) {
            if (!targetIsCode) throw std::runtime_error("native assembler: branch to data symbol");
            int64_t delta = static_cast<int64_t>(target) - static_cast<int64_t>(codeBase + f.at);
            if (delta % 4 != 0) throw std::runtime_error("native assembler: unaligned branch");
            int64_t imm26 = delta / 4;
            if (imm26 < -(1 << 25) || imm26 >= (1 << 25)) {
                throw std::runtime_error("native assembler: branch out of range");
            }
            insn = (insn & 0xFC000000u) | (static_cast<uint32_t>(imm26) & 0x03FFFFFFu);
        } else if (f.kind == Fixup::Kind::B19 || f.kind == Fixup::Kind::CBZ19 ||
                   f.kind == Fixup::Kind::CBNZ19) {
            if (!targetIsCode) throw std::runtime_error("native assembler: branch to data symbol");
            int64_t delta = static_cast<int64_t>(target) - static_cast<int64_t>(codeBase + f.at);
            int64_t imm19 = delta / 4;
            if (imm19 < -(1 << 18) || imm19 >= (1 << 18)) {
                throw std::runtime_error("native assembler: conditional branch out of range");
            }
            insn = (insn & 0xFF00001Fu) | ((static_cast<uint32_t>(imm19) & 0x7FFFFu) << 5);
        } else {  // ABS
            uint32_t chunk = static_cast<uint32_t>((target >> f.shift) & 0xFFFFu);
            insn = (insn & ~0x001F0000u) | (chunk << 5);
        }
    }
}

// ---------------------------------------------------------------------------
// Debug information (DWARF v4) + symbol table for the static ELF path
// ---------------------------------------------------------------------------

uint32_t Asm::debugFileIndex(const std::string& file) {
    for (size_t i = 0; i < debugFiles.size(); ++i) {
        if (debugFiles[i] == file) return static_cast<uint32_t>(i);
    }
    debugFiles.push_back(file);
    return static_cast<uint32_t>(debugFiles.size() - 1);
}

void Asm::markLine(const std::string& file, int line, int col) {
    if (!debugInfo || file.empty() || line <= 0) return;
    DebugLineMark m;
    m.offset = static_cast<uint32_t>(here());
    m.line = static_cast<uint32_t>(line);
    m.col = col > 0 ? static_cast<uint32_t>(col) : 1;
    m.file = debugFileIndex(file);
    debugLines.push_back(m);
}

void Asm::recordDebugFunction(const std::string& name, const std::string& label, size_t start,
                              size_t size, const std::string& file, int line, int col) {
    if (!debugInfo) return;
    DebugFunction f;
    f.name = name;
    f.label = label;
    f.start = static_cast<uint32_t>(start);
    f.size = static_cast<uint32_t>(size);
    f.file = debugFileIndex(file.empty() ? debugMainFile : file);
    f.line = line > 0 ? static_cast<uint32_t>(line) : 1;
    f.col = col > 0 ? static_cast<uint32_t>(col) : 1;
    debugFunctions.push_back(f);
}

void Asm::appendDebugSections(std::vector<uint8_t>& image, uint64_t codeBase, uint64_t codeFileOff,
                              uint64_t codeBytes, uint64_t dataBase, uint64_t dataFileOff,
                              uint64_t dataBytes) {
    // DWARF v4 constants (DWARF4 spec, section 7.5).
    constexpr uint32_t kTagCompileUnit = 0x11;
    constexpr uint32_t kTagSubprogram = 0x2e;
    constexpr uint32_t kAtName = 0x03;
    constexpr uint32_t kAtStmtList = 0x10;
    constexpr uint32_t kAtLowPc = 0x11;
    constexpr uint32_t kAtHighPc = 0x12;
    constexpr uint32_t kAtLanguage = 0x13;
    constexpr uint32_t kAtCompDir = 0x1b;
    constexpr uint32_t kAtProducer = 0x25;
    constexpr uint32_t kAtDeclColumn = 0x39;
    constexpr uint32_t kAtDeclFile = 0x3a;
    constexpr uint32_t kAtDeclLine = 0x3b;
    constexpr uint32_t kFormAddr = 0x01;
    constexpr uint32_t kFormData2 = 0x05;
    constexpr uint32_t kFormData8 = 0x07;
    constexpr uint32_t kFormString = 0x08;
    constexpr uint32_t kFormUdata = 0x0f;
    constexpr uint32_t kFormSecOffset = 0x17;
    constexpr uint16_t kLangC99 = 0x000c;

    // File table: index 0 is the primary source file (DWARF file numbers are
    // 1-based, so debugFiles[i] is file i+1). All entries carry absolute
    // paths and directory index 0 (the CU's DW_AT_comp_dir).
    std::vector<std::string> files = debugFiles;
    if (files.empty() && !debugMainFile.empty()) files.push_back(debugMainFile);
    const std::string cuName = debugMainFile.empty() ? (files.empty() ? "<unknown>" : files[0])
                                                     : debugMainFile;
    const std::string compDir = debugCompDir.empty() ? "." : debugCompDir;

    // ---- .debug_line ------------------------------------------------------
    // Line table rows: one per distinct code address (the first mark recorded
    // at an address wins; repeated identical lines at later addresses are
    // dropped because the previous row already covers that range).
    struct Row {
        uint64_t addr;
        uint32_t file;
        uint32_t line;
        uint32_t col;
    };
    std::vector<Row> rows;
    for (const DebugLineMark& m : debugLines) {
        if (m.offset >= codeBytes) continue;
        Row r{codeBase + m.offset, m.file, m.line, m.col};
        if (!rows.empty() && rows.back().addr == r.addr) continue;
        if (!rows.empty() && rows.back().file == r.file && rows.back().line == r.line &&
            rows.back().col == r.col) {
            continue;
        }
        rows.push_back(r);
    }

    std::vector<uint8_t> lineProg;
    auto emitSetAddress = [&](uint64_t addr) {
        lineProg.push_back(0);  // extended opcode escape
        appendUleb(lineProg, 9);  // length: 1 opcode byte + 8 address bytes
        lineProg.push_back(2);   // DW_LNE_set_address
        append64(lineProg, addr);
    };
    uint64_t curAddr = 0;
    uint32_t curFile = 1, curLine = 1, curCol = 0;
    bool firstRow = true;
    for (const Row& r : rows) {
        if (firstRow) {
            emitSetAddress(r.addr);
            curAddr = r.addr;
            firstRow = false;
        } else if (r.addr != curAddr) {
            lineProg.push_back(2);  // DW_LNS_advance_pc
            appendUleb(lineProg, (r.addr - curAddr) / 4);
            curAddr = r.addr;
        }
        if (r.file + 1 != curFile) {
            lineProg.push_back(4);  // DW_LNS_set_file
            appendUleb(lineProg, r.file + 1);
            curFile = r.file + 1;
        }
        if (r.col != curCol) {
            lineProg.push_back(5);  // DW_LNS_set_column
            appendUleb(lineProg, r.col);
            curCol = r.col;
        }
        if (r.line != curLine) {
            lineProg.push_back(3);  // DW_LNS_advance_line
            appendSleb(lineProg, static_cast<int64_t>(r.line) - static_cast<int64_t>(curLine));
            curLine = r.line;
        }
        lineProg.push_back(1);  // DW_LNS_copy
    }
    if (firstRow) emitSetAddress(codeBase);
    lineProg.push_back(0);  // DW_LNE_end_sequence
    appendUleb(lineProg, 1);
    lineProg.push_back(1);

    std::vector<uint8_t> lineHeader;
    lineHeader.push_back(4);   // minimum_instruction_length (all insns are 4 bytes)
    lineHeader.push_back(1);   // maximum_operations_per_instruction
    lineHeader.push_back(1);   // default_is_stmt
    lineHeader.push_back(static_cast<uint8_t>(-5));  // line_base
    lineHeader.push_back(14);  // line_range
    lineHeader.push_back(13);  // opcode_base
    static const uint8_t kStdOpcodeLengths[12] = {0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1};
    for (uint8_t n : kStdOpcodeLengths) lineHeader.push_back(n);
    lineHeader.push_back(0);  // no include_directories (dir 0 = comp_dir)
    for (const std::string& f : files) {
        appendStr(lineHeader, f);
        appendUleb(lineHeader, 0);  // directory index: comp_dir
        appendUleb(lineHeader, 0);  // mtime
        appendUleb(lineHeader, 0);  // length
    }
    lineHeader.push_back(0);  // end of file_names

    std::vector<uint8_t> debugLine;
    append32(debugLine, 0);  // unit_length placeholder
    append16(debugLine, 4);  // version
    append32(debugLine, static_cast<uint32_t>(lineHeader.size()));  // header_length
    debugLine.insert(debugLine.end(), lineHeader.begin(), lineHeader.end());
    debugLine.insert(debugLine.end(), lineProg.begin(), lineProg.end());
    put32(debugLine, 0, static_cast<uint32_t>(debugLine.size() - 4));

    // ---- .debug_abbrev ----------------------------------------------------
    std::vector<uint8_t> debugAbbrev;
    // Abbrev 1: DW_TAG_compile_unit (children).
    appendUleb(debugAbbrev, 1);
    appendUleb(debugAbbrev, kTagCompileUnit);
    debugAbbrev.push_back(1);
    appendUleb(debugAbbrev, kAtProducer); appendUleb(debugAbbrev, kFormString);
    appendUleb(debugAbbrev, kAtLanguage); appendUleb(debugAbbrev, kFormData2);
    appendUleb(debugAbbrev, kAtName); appendUleb(debugAbbrev, kFormString);
    appendUleb(debugAbbrev, kAtCompDir); appendUleb(debugAbbrev, kFormString);
    appendUleb(debugAbbrev, kAtLowPc); appendUleb(debugAbbrev, kFormAddr);
    appendUleb(debugAbbrev, kAtHighPc); appendUleb(debugAbbrev, kFormData8);
    appendUleb(debugAbbrev, kAtStmtList); appendUleb(debugAbbrev, kFormSecOffset);
    appendUleb(debugAbbrev, 0); appendUleb(debugAbbrev, 0);
    // Abbrev 2: DW_TAG_subprogram (no children).
    appendUleb(debugAbbrev, 2);
    appendUleb(debugAbbrev, kTagSubprogram);
    debugAbbrev.push_back(0);
    appendUleb(debugAbbrev, kAtName); appendUleb(debugAbbrev, kFormString);
    appendUleb(debugAbbrev, kAtLowPc); appendUleb(debugAbbrev, kFormAddr);
    appendUleb(debugAbbrev, kAtHighPc); appendUleb(debugAbbrev, kFormData8);
    appendUleb(debugAbbrev, kAtDeclFile); appendUleb(debugAbbrev, kFormUdata);
    appendUleb(debugAbbrev, kAtDeclLine); appendUleb(debugAbbrev, kFormUdata);
    appendUleb(debugAbbrev, kAtDeclColumn); appendUleb(debugAbbrev, kFormUdata);
    appendUleb(debugAbbrev, 0); appendUleb(debugAbbrev, 0);
    debugAbbrev.push_back(0);  // end of abbreviation table

    // ---- .debug_info ------------------------------------------------------
    std::vector<uint8_t> infoBody;
    appendUleb(infoBody, 1);  // abbrev 1: compile unit
    appendStr(infoBody, "Hydrogen (H) native backend");
    append16(infoBody, kLangC99);
    appendStr(infoBody, cuName);
    appendStr(infoBody, compDir);
    append64(infoBody, codeBase);
    append64(infoBody, codeBytes);
    append32(infoBody, 0);  // DW_AT_stmt_list -> start of .debug_line
    for (const DebugFunction& f : debugFunctions) {
        appendUleb(infoBody, 2);  // abbrev 2: subprogram
        appendStr(infoBody, f.name);
        append64(infoBody, codeBase + f.start);
        append64(infoBody, f.size);
        appendUleb(infoBody, f.file + 1);
        appendUleb(infoBody, f.line);
        appendUleb(infoBody, f.col);
    }
    appendUleb(infoBody, 0);  // end of compile-unit children

    std::vector<uint8_t> debugInfo;
    append32(debugInfo, 0);  // unit_length placeholder
    append16(debugInfo, 4);  // version
    append32(debugInfo, 0);  // debug_abbrev_offset
    debugInfo.push_back(8);  // address_size
    debugInfo.insert(debugInfo.end(), infoBody.begin(), infoBody.end());
    put32(debugInfo, 0, static_cast<uint32_t>(debugInfo.size() - 4));

    // ---- .symtab / .strtab ------------------------------------------------
    std::vector<uint8_t> strtab(1, 0);
    std::vector<uint8_t> symtab(24, 0);  // index 0: null symbol
    for (const DebugFunction& f : debugFunctions) {
        uint32_t nameOff = static_cast<uint32_t>(strtab.size());
        appendStr(strtab, f.name);
        size_t e = symtab.size();
        symtab.resize(e + 24, 0);
        put32(symtab, e + 0, nameOff);
        symtab[e + 4] = 0x12;  // (STB_GLOBAL << 4) | STT_FUNC
        symtab[e + 5] = 0;     // st_other
        put16(symtab, e + 6, 1);  // st_shndx: .text
        put64(symtab, e + 8, codeBase + f.start);  // st_value
        put64(symtab, e + 16, f.size);             // st_size
    }

    // ---- sections + .shstrtab --------------------------------------------
    // .text and .data are already in the image (inside the PT_LOAD segments):
    // their section headers point at the existing bytes. Everything else is
    // appended after the data segment, outside all loadable segments.
    struct Sec {
        std::string name;
        uint32_t type = 0;
        uint64_t flags = 0;
        uint64_t addr = 0;
        uint64_t align = 1;
        uint64_t entsize = 0;
        uint32_t link = 0;
        uint32_t info = 0;
        uint64_t offset = 0;
        uint64_t size = 0;
        bool inImage = false;
        std::vector<uint8_t> data;
    };
    std::vector<Sec> secs;
    secs.push_back(Sec{});  // 0: SHT_NULL
    auto addSec = [&](const std::string& name, uint32_t type, uint64_t flags, uint64_t addr,
                      uint64_t align, uint64_t entsize, uint32_t link, uint32_t info,
                      std::vector<uint8_t> data) {
        Sec s;
        s.name = name;
        s.type = type;
        s.flags = flags;
        s.addr = addr;
        s.align = align;
        s.entsize = entsize;
        s.link = link;
        s.info = info;
        s.size = data.size();
        s.data = std::move(data);
        secs.push_back(std::move(s));
    };
    constexpr uint32_t kProgBits = 1;
    constexpr uint32_t kSymTab = 2;
    constexpr uint32_t kStrTab = 3;
    constexpr uint64_t kWrite = 0x1, kAlloc = 0x2, kExec = 0x4;
    addSec(".text", kProgBits, kAlloc | kExec, codeBase, 4, 0, 0, 0, {});
    secs.back().offset = codeFileOff;
    secs.back().size = codeBytes;
    secs.back().inImage = true;
    addSec(".data", kProgBits, kWrite | kAlloc, dataBase, 8, 0, 0, 0, {});
    secs.back().offset = dataFileOff;
    secs.back().size = dataBytes;
    secs.back().inImage = true;
    addSec(".symtab", kSymTab, 0, 0, 8, 24, 4 /* .strtab */, 1 /* first global */,
           std::move(symtab));
    addSec(".strtab", kStrTab, 0, 0, 1, 0, 0, 0, std::move(strtab));
    addSec(".debug_info", kProgBits, 0, 0, 1, 0, 0, 0, std::move(debugInfo));
    addSec(".debug_abbrev", kProgBits, 0, 0, 1, 0, 0, 0, std::move(debugAbbrev));
    addSec(".debug_line", kProgBits, 0, 0, 1, 0, 0, 0, std::move(debugLine));

    std::vector<uint8_t> shstrtab(1, 0);
    std::vector<uint32_t> nameOffs(secs.size(), 0);
    for (size_t i = 1; i < secs.size(); ++i) {
        nameOffs[i] = static_cast<uint32_t>(shstrtab.size());
        appendStr(shstrtab, secs[i].name);
    }
    uint32_t shstrtabNameOff = static_cast<uint32_t>(shstrtab.size());
    appendStr(shstrtab, ".shstrtab");
    addSec(".shstrtab", kStrTab, 0, 0, 1, 0, 0, 0, std::move(shstrtab));
    nameOffs.push_back(shstrtabNameOff);
    const size_t shstrndx = secs.size() - 1;

    // Lay section contents out after the data segment, then the section
    // header table. Nothing before dataFileOff + dataBytes changes.
    uint64_t off = dataFileOff + dataBytes;
    for (size_t i = 1; i < secs.size(); ++i) {
        if (secs[i].inImage) continue;
        off = alignUp(off, secs[i].align);
        secs[i].offset = off;
        off += secs[i].size;
    }
    const uint64_t shoff = alignUp(off, 8);
    const size_t shnum = secs.size();
    image.resize(static_cast<size_t>(shoff + shnum * 64), 0);
    for (size_t i = 1; i < secs.size(); ++i) {
        if (secs[i].inImage || secs[i].data.empty()) continue;
        std::memcpy(image.data() + secs[i].offset, secs[i].data.data(), secs[i].data.size());
    }
    for (size_t i = 0; i < secs.size(); ++i) {
        size_t e = static_cast<size_t>(shoff) + i * 64;
        const Sec& s = secs[i];
        put32(image, e + 0, nameOffs[i]);
        put32(image, e + 4, s.type);
        put64(image, e + 8, s.flags);
        put64(image, e + 16, s.addr);
        put64(image, e + 24, s.offset);
        put64(image, e + 32, s.size);
        put32(image, e + 40, s.link);
        put32(image, e + 44, s.info);
        put64(image, e + 48, s.align);
        put64(image, e + 56, s.entsize);
    }
    put64(image, 40, shoff);  // e_shoff
    put16(image, 58, 64);     // e_shentsize
    put16(image, 60, static_cast<uint16_t>(shnum));  // e_shnum
    put16(image, 62, static_cast<uint16_t>(shstrndx));  // e_shstrndx
}

Asm::Image Asm::buildElf(const std::string& entryLabel, uint64_t loadBase) {
    // Conservative-GC data root range. native_codegen and the runtime test
    // harnesses do not have to bind these labels: the whole emitted data
    // segment is scanned for H heap pointers, so bind [h_data_lo, h_data_hi)
    // to the exact data extent here if the program did not bind them itself.
    if (dataLabels.find("h_data_lo") == dataLabels.end()) dataLabels["h_data_lo"] = 0;
    if (dataLabels.find("h_data_hi") == dataLabels.end())
        dataLabels["h_data_hi"] = static_cast<int64_t>(data.size());
    const uint64_t ehdrSize = 64;
    const uint64_t phdrSize = 56;
    const uint64_t phnum = 2;
    const uint64_t codeFileOff = ehdrSize + phdrSize * phnum;  // 176, 8-aligned
    const uint64_t codeBase = loadBase + codeFileOff;
    const uint64_t codeBytes = static_cast<uint64_t>(code.size()) * 4;
    // Linux AArch64 kernels may use 4 KB, 16 KB, or 64 KB pages. Align the
    // second segment to 64 KB so the code and data mappings can never share a
    // page on any supported kernel (this Raspberry Pi kernel uses 16 KB pages).
    const uint64_t segAlign = 0x10000;
    const uint64_t dataFileOff = alignUp(codeFileOff + codeBytes, segAlign);
    const uint64_t dataBase = loadBase + dataFileOff;
    const uint64_t dataBytes = data.size();

    auto entryIt = codeLabels.find(entryLabel);
    if (entryIt == codeLabels.end()) throw std::runtime_error("native assembler: missing entry label");
    uint64_t entry = codeBase + static_cast<uint64_t>(entryIt->second);

    resolveFixups(codeBase, dataBase);

    // Assemble file image.
    std::vector<uint8_t> image(static_cast<size_t>(dataFileOff + dataBytes), 0);
    // ELF header
    image[0] = 0x7F;
    image[1] = 'E';
    image[2] = 'L';
    image[3] = 'F';
    image[4] = 2;  // ELFCLASS64
    image[5] = 1;  // ELFDATA2LSB
    image[6] = 1;  // EV_CURRENT
    image[7] = 0;  // ELFOSABI_NONE
    put16(image, 16, 2);    // ET_EXEC
    put16(image, 18, 183);  // EM_AARCH64
    put32(image, 20, 1);    // EV_CURRENT
    put64(image, 24, entry);
    put64(image, 32, 64);   // e_phoff
    put64(image, 40, 0);    // e_shoff
    put32(image, 48, 0);    // e_flags
    put16(image, 52, 64);   // e_ehsize
    put16(image, 54, 56);   // e_phentsize
    put16(image, 56, 2);    // e_phnum
    put16(image, 58, 0);    // e_shentsize
    put16(image, 60, 0);    // e_shnum
    put16(image, 62, 0);    // e_shstrndx

    auto writePhdr = [&](size_t off, uint32_t type, uint32_t flags, uint64_t p_offset,
                         uint64_t p_vaddr, uint64_t filesz, uint64_t memsz) {
        put32(image, off + 0, type);
        put32(image, off + 4, flags);
        put64(image, off + 8, p_offset);
        put64(image, off + 16, p_vaddr);
        put64(image, off + 24, p_vaddr);
        put64(image, off + 32, filesz);
        put64(image, off + 40, memsz);
        put64(image, off + 48, segAlign);
    };
    writePhdr(64, 1 /*PT_LOAD*/, 5 /*R|X*/, 0, loadBase, codeFileOff + codeBytes, codeFileOff + codeBytes);
    writePhdr(64 + 56, 1 /*PT_LOAD*/, 6 /*R|W*/, dataFileOff, dataBase, dataBytes, dataBytes);

    // Code
    for (size_t i = 0; i < code.size(); ++i) put32(image, codeFileOff + i * 4, code[i]);
    // Data
    for (size_t i = 0; i < data.size(); ++i) image[dataFileOff + i] = data[i];

    Image out;
    out.bytes = std::move(image);
    out.entry = entry;
    out.codeBase = codeBase;
    out.dataBase = dataBase;
    if (debugInfo) {
        appendDebugSections(out.bytes, codeBase, codeFileOff, codeBytes, dataBase, dataFileOff,
                            dataBytes);
    }
    return out;
}

Asm::Image Asm::buildDynamicElf(const std::string& entryLabel, const DynamicElfOptions& options,
                                uint64_t loadBase) {
    // Conservative-GC data root range: bind [h_data_lo, h_data_hi) to the H
    // program data (before the dynamic tables appended below). The collector
    // never needs to scan the GOT/dynamic tables: they contain libc/code
    // addresses and strings, never H heap pointers.
    if (dataLabels.find("h_data_lo") == dataLabels.end()) dataLabels["h_data_lo"] = 0;
    if (dataLabels.find("h_data_hi") == dataLabels.end())
        dataLabels["h_data_hi"] = static_cast<int64_t>(data.size());
    // Layout (see docs/FFI_DESIGN.md):
    //   ELF header + 6 program headers, code (+ PLT stubs), 64 KiB aligned RW
    //   data segment (H data + GOT + .dynstr/.dynsym/DT_HASH/.rela.plt/
    //   PT_DYNAMIC/PT_INTERP string). No section headers are required.
    const uint64_t ehdrSize = 64;
    const uint64_t phdrSize = 56;
    const uint64_t phnum = 6;  // PHDR, INTERP, LOAD RX, LOAD RW, DYNAMIC, GNU_STACK
    const uint64_t codeFileOff = ehdrSize + phdrSize * phnum;  // 0x190
    const uint64_t segAlign = 0x10000;
    const size_t N = options.imports.size();

    const uint64_t codeBytesBefore = static_cast<uint64_t>(code.size()) * 4;
    uint64_t finalCodeBytes = codeBytesBefore;
    if (N > 0) {
        const uint64_t stubBase = alignUp(codeBytesBefore, 16);
        while (static_cast<uint64_t>(code.size()) * 4 < stubBase) emit(0xD503201Fu);  // nop
        finalCodeBytes = stubBase + static_cast<uint64_t>(N) * 16;
    }
    const uint64_t codeBase = loadBase + codeFileOff;
    const uint64_t dataFileOff = alignUp(codeFileOff + finalCodeBytes, segAlign);
    const uint64_t dataBase = loadBase + dataFileOff;

    auto entryIt = codeLabels.find(entryLabel);
    if (entryIt == codeLabels.end()) throw std::runtime_error("native assembler: missing entry label");
    uint64_t entry = codeBase + static_cast<uint64_t>(entryIt->second);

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

    // GOT: 3 reserved slots + one JUMP_SLOT slot per import.
    alignData(8);
    const size_t gotOff = data.size();
    data.insert(data.end(), (3 + N) * 8, 0);
    const uint64_t gotV = dataBase + gotOff;

    // .dynstr: leading NUL, DT_NEEDED library names, then imported symbol names.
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

    // .rela.plt: one R_AARCH64_JUMP_SLOT per import (eagerly resolved at load).
    std::vector<uint8_t> rela(24 * N, 0);
    for (size_t i = 0; i < N; ++i) {
        put64(rela, 24 * i + 0, gotV + (3 + i) * 8);
        put64(rela, 24 * i + 8, ((static_cast<uint64_t>(i + 1)) << 32) | 1026u);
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

    // PT_DYNAMIC entries.
    std::vector<std::pair<int64_t, uint64_t>> dyn;
    for (size_t i = 0; i < options.needed.size(); ++i) dyn.push_back({1, neededNameOff[i]});  // DT_NEEDED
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

    const std::string interpPath = "/lib/ld-linux-aarch64.so.1";
    std::vector<uint8_t> interpBytes(interpPath.begin(), interpPath.end());
    interpBytes.push_back(0);
    const size_t interpOff = appendBytes(interpBytes, 1);

    // PLT stubs: adrp x16, page(GOT slot); ldr x16, [x16, #lo12]; br x16; nop
    // (16 bytes each, bound at the label call sites already target). Call
    // sites use `bl <pltLabel>`, which resolveFixups patches below.
    for (size_t i = 0; i < N; ++i) {
        const std::string& label = options.imports[i].pltLabel;
        if (label.empty()) throw std::runtime_error("native assembler: empty PLT label");
        if (codeLabels.find(label) != codeLabels.end()) {
            throw std::runtime_error("native assembler: duplicate PLT label '" + label + "'");
        }
        bind(label);
        const uint64_t stubV = codeBase + static_cast<uint64_t>(code.size()) * 4;
        if ((stubV & 0xF) != 0) throw std::runtime_error("native assembler: unaligned PLT stub");
        const uint64_t slotV = gotV + (3 + i) * 8;
        if ((slotV & 7) != 0) throw std::runtime_error("native assembler: unaligned GOT slot");
        const uint64_t pageDelta = (slotV & ~0xFFFULL) - (stubV & ~0xFFFULL);
        if (pageDelta % 0x1000 != 0) throw std::runtime_error("native assembler: unaligned GOT page");
        const int64_t imm = static_cast<int64_t>(pageDelta) >> 12;
        if (imm < -(1 << 20) || imm >= (1 << 20)) {
            throw std::runtime_error("native assembler: PLT adrp out of range");
        }
        const uint32_t immlo = static_cast<uint32_t>(imm & 3);
        const uint32_t immhi = static_cast<uint32_t>((static_cast<uint64_t>(imm) >> 2) & 0x7FFFF);
        emit(0x90000000u | (immlo << 29) | (immhi << 5) | 16u);  // adrp x16, page
        const uint32_t lo12 = static_cast<uint32_t>((slotV & 0xFFF) >> 3);
        emit(0xF9400000u | (lo12 << 10) | (16u << 5) | 16u);     // ldr x16, [x16, #lo12]
        emit(0xD61F0200u);                                       // br x16
        emit(0xD503201Fu);                                       // nop (16-byte slot)
    }
    if (static_cast<uint64_t>(code.size()) * 4 != finalCodeBytes) {
        throw std::runtime_error("native assembler: internal PLT size mismatch");
    }

    resolveFixups(codeBase, dataBase);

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
    put16(image, 18, 183);        // EM_AARCH64
    put32(image, 20, 1);          // EV_CURRENT
    put64(image, 24, entry);
    put64(image, 32, 64);         // e_phoff
    put64(image, 40, 0);          // e_shoff
    put32(image, 48, 0);          // e_flags
    put16(image, 52, 64);         // e_ehsize
    put16(image, 54, 56);         // e_phentsize
    put16(image, 56, static_cast<uint16_t>(phnum));
    put16(image, 58, 64);         // e_shentsize (no sections; conventional value)
    put16(image, 60, 0);          // e_shnum
    put16(image, 62, 0);          // e_shstrndx

    auto writePhdr = [&](size_t idx, uint32_t type, uint32_t flags, uint64_t p_offset,
                         uint64_t p_vaddr, uint64_t filesz, uint64_t memsz, uint64_t align) {
        size_t off = 64 + idx * 56;
        put32(image, off + 0, type);
        put32(image, off + 4, flags);
        put64(image, off + 8, p_offset);
        put64(image, off + 16, p_vaddr);
        put64(image, off + 24, p_vaddr);
        put64(image, off + 32, filesz);
        put64(image, off + 40, memsz);
        put64(image, off + 48, align);
    };
    writePhdr(0, 6 /*PT_PHDR*/, 4 /*R*/, 64, loadBase + 64, phnum * phdrSize, phnum * phdrSize, 8);
    writePhdr(1, 3 /*PT_INTERP*/, 4 /*R*/, dataFileOff + interpOff,
              dataBase + interpOff, interpBytes.size(), interpBytes.size(), 1);
    writePhdr(2, 1 /*PT_LOAD*/, 5 /*R|X*/, 0, loadBase, codeFileOff + finalCodeBytes,
              codeFileOff + finalCodeBytes, segAlign);
    writePhdr(3, 1 /*PT_LOAD*/, 6 /*R|W*/, dataFileOff, dataBase, dataBytes, dataBytes, segAlign);
    writePhdr(4, 2 /*PT_DYNAMIC*/, 6 /*R|W*/, dataFileOff + dynOff, dataBase + dynOff,
              dynSize, dynSize, 8);
    writePhdr(5, 0x6474e551 /*PT_GNU_STACK*/, 6 /*R|W*/, 0, 0, 0, 0, 16);

    for (size_t i = 0; i < code.size(); ++i) put32(image, codeFileOff + i * 4, code[i]);
    for (size_t i = 0; i < data.size(); ++i) image[dataFileOff + i] = data[i];

    Image out;
    out.bytes = std::move(image);
    out.entry = entry;
    out.codeBase = codeBase;
    out.dataBase = dataBase;
    return out;
}

}  // namespace a64
