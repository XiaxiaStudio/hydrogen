#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

// A small, self-contained AArch64 (ARM64) machine-code assembler and ELF64
// executable writer used by the Hydrogen native backend. No external
// assembler, linker, C compiler, or libc is required: the compiler emits
// instruction words and ELF structures directly.

namespace a64 {

// General-purpose registers: 0..30. 31 is XZR for most instructions and SP
// for stack-pointer forms; callers choose the intended role.
enum Reg : int {
    X0 = 0, X1, X2, X3, X4, X5, X6, X7, X8, X9, X10, X11, X12, X13, X14, X15,
    X16, X17, X18, X19, X20, X21, X22, X23, X24, X25, X26, X27, X28, X29, X30,
    XZR = 31,
    SP = 31,
};

enum Cond : uint32_t {
    EQ = 0, NE = 1, CS = 2, CC = 3, MI = 4, PL = 5, VS = 6, VC = 7,
    HI = 8, LS = 9, GE = 10, LT = 11, GT = 12, LE = 13, AL = 14,
};

enum DReg : int { D0 = 0, D1, D2, D3, D4, D5, D6, D7, D8, D9, D10, D11, D12, D13, D14, D15 };

inline Cond invertCond(Cond c) { return static_cast<Cond>(static_cast<uint32_t>(c) ^ 1u); }
inline Cond swapCond(Cond c) { return static_cast<Cond>(static_cast<uint32_t>(c) ^ 2u); }  // LT<->GT, LE<->GE

class Asm {
public:
    std::vector<uint32_t> code;
    std::vector<uint8_t> data;
    std::map<std::string, int64_t> codeLabels;
    std::map<std::string, int64_t> dataLabels;

    // Labels
    std::string newLabel(const std::string& prefix = "L");
    void bind(const std::string& label);
    void dataBind(const std::string& label);
    void dataAlign(size_t alignment);
    std::string addString(const std::string& s);  // returns label of length header; chars at label+8
    std::string addBytes(const std::string& bytes);  // raw bytes with no header, 8-aligned
    std::string addGlobal(const std::string& name, uint64_t initial = 0);
    void dataDword(uint32_t v);

    // Instruction emission helpers
    void movz(int rd, uint16_t imm, int hw = 0);
    void movk(int rd, uint16_t imm, int hw = 0);
    void movImm(int rd, uint64_t value);
    void mov(int rd, int rm);
    void add(int rd, int rn, int rm);
    void addi(int rd, int rn, uint32_t imm12);
    void sub(int rd, int rn, int rm);
    void subi(int rd, int rn, uint32_t imm12);
    void mul(int rd, int rn, int rm);
    void sdiv(int rd, int rn, int rm);
    void udiv(int rd, int rn, int rm);
    void msub(int rd, int rn, int rm, int ra);  // Rd = Ra - Rn * Rm
    void neg(int rd, int rm);
    void mvn(int rd, int rm);
    void and_(int rd, int rn, int rm);
    void orr(int rd, int rn, int rm);
    void eor(int rd, int rn, int rm);
    void lslv(int rd, int rn, int rm);
    void lsrv(int rd, int rn, int rm);
    void asrv(int rd, int rn, int rm);
    void cmp(int rn, int rm);
    void cmpi(int rn, uint32_t imm12);
    void cset(int rd, Cond c);
    void csel(int rd, int rn, int rm, Cond c);

    void b(const std::string& label);
    void bl(const std::string& label);
    void bcond(Cond c, const std::string& label);
    void cbz(int rt, const std::string& label);
    void cbnz(int rt, const std::string& label);
    void ret();
    void br(int rn);
    void blr(int rn);
    void svc(uint16_t imm = 0);
    void brk(uint16_t imm = 0);

    void ldr(int rt, int rn, uint32_t off = 0);   // unsigned offset, scaled by 8
    void str(int rt, int rn, uint32_t off = 0);
    void ldur(int rt, int rn, int32_t off);       // signed byte offset (unscaled)
    void stur(int rt, int rn, int32_t off);
    void ldrReg(int rt, int rn, int rm);          // [rn + rm*8]
    void strReg(int rt, int rn, int rm);          // [rn + rm*8]
    void ldrb(int rt, int rn, uint32_t off = 0);
    void strb(int rt, int rn, uint32_t off = 0);
    void stpPre(int rt, int rt2, int rn, int32_t off);
    void ldpPost(int rt, int rt2, int rn, int32_t off);
    // Loads a full 64-bit absolute address of a code or data label into rd.
    void movAbs(int rd, const std::string& symbol);

    // Floating point (double precision)
    void fmovDX(int d, int x);   // d = bits(x)
    void fmovXD(int x, int d);   // x = bits(d)
    void fadd(int dd, int dn, int dm);
    void fsub(int dd, int dn, int dm);
    void fmul(int dd, int dn, int dm);
    void fdiv(int dd, int dn, int dm);
    void fmadd(int dd, int dn, int dm, int da);  // dd = da + dn*dm
    void fmsub(int dd, int dn, int dm, int da);  // dd = da - dn*dm
    void fneg(int dd, int dn);
    void fabs(int dd, int dn);
    void fsqrt(int dd, int dn);
    void fcmp(int dn, int dm);
    void scvtf(int dd, int xn);
    void fcvtzs(int xd, int dn);
    void frinta(int dd, int dn);
    void frintm(int dd, int dn);
    void frintp(int dd, int dn);
    void frintz(int dd, int dn);

    // Patches a `sub sp, sp, #imm` placeholder emitted by the caller.
    size_t emitFrameSubPlaceholder();
    void patchFrameSub(size_t at, uint32_t frameSize);

    struct Image {
        std::vector<uint8_t> bytes;
        uint64_t entry = 0;
        uint64_t codeBase = 0;
        uint64_t dataBase = 0;
    };
    // Assemble the code and data into a static, self-contained Linux AArch64
    // ELF executable. `entryLabel` must be a code label.
    Image buildElf(const std::string& entryLabel, uint64_t loadBase = 0x400000);

private:
    struct Fixup {
        enum class Kind { B26, BL26, B19, CBZ19, CBNZ19, ABS };
        Kind kind;
        size_t at;  // byte offset of the instruction in code
        std::string symbol;
        int shift = 0;  // for ABS
    };
    std::vector<Fixup> fixups_;
    int labelCounter_ = 0;
    size_t here() const { return code.size() * 4; }
    uint64_t resolveSymbol(const std::string& symbol, uint64_t codeBase, uint64_t dataBase,
                           size_t codeSize, size_t dataFileOffset) const;
    void emit(uint32_t word) { code.push_back(word); }
};

}  // namespace a64
