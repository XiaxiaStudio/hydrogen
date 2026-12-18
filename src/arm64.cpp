#include "arm64.hpp"

#include <cassert>
#include <cstring>
#include <stdexcept>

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

Asm::Image Asm::buildElf(const std::string& entryLabel, uint64_t loadBase) {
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

    // Patch fixups.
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
    return out;
}

}  // namespace a64
