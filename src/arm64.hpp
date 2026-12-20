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
    // Sign-extend the low 32 bits of wn into xd (C `int` return values).
    void sxtw(int xd, int wn);
    // Zero-extend the low 32 bits of wn into xd (mov wd, wm; writes wd clear xd[63:32]).
    void zeroExtendW(int xd, int wn);
    // Compare wn against zero using a 32-bit SUBS (sets the same NZCV a C caller
    // gets from `cmp w0, #0`), for normalising C `bool`/`int` returns.
    void cmpZeroW(int rn);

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
    // 32-bit word and 16-bit halfword loads/stores (unsigned scaled offset).
    void ldrW(int rt, int rn, uint32_t off = 0);
    void strW(int rt, int rn, uint32_t off = 0);
    void ldrh(int rt, int rn, uint32_t off = 0);
    void strh(int rt, int rn, uint32_t off = 0);
    void stpPre(int rt, int rt2, int rn, int32_t off);
    void ldpPost(int rt, int rt2, int rn, int32_t off);
    // Loads a full 64-bit absolute address of a code or data label into rd.
    void movAbs(int rd, const std::string& symbol);

    // Atomics and memory ordering (64-bit, base register only; no offsets).
    // Used by the native thread/channel runtime to build spinlocks and
    // release/acquire handshakes without libc atomics.
    void ldaxr(int rt, int rn);          // LDAXR Xt, [Xn]  (load-acquire exclusive)
    void stlxr(int rs, int rt, int rn);  // STLXR Ws, Xt, [Xn] (store-release exclusive;
                                         //   Ws is set to 0 on success, 1 on failure)
    void ldxr(int rt, int rn);           // LDXR Xt, [Xn]   (plain exclusive load)
    void stxr(int rs, int rt, int rn);   // STXR Ws, Xt, [Xn] (plain exclusive store)
    void ldar(int rt, int rn);           // LDAR Xt, [Xn]   (load-acquire)
    void stlr(int rt, int rn);           // STLR Xt, [Xn]   (store-release)
    // Byte/halfword/32-bit acquire/release single-copy atomics (used by the
    // AtomicU8/U16/U32 load/store paths).
    void ldarb(int rt, int rn);          // LDARB Wt, [Xn]
    void ldarh(int rt, int rn);          // LDARH Wt, [Xn]
    void ldarW(int rt, int rn);          // LDAR Wt, [Xn]
    void stlrb(int rt, int rn);          // STLRB Wt, [Xn]
    void stlrh(int rt, int rn);          // STLRH Wt, [Xn]
    void stlrW(int rt, int rn);          // STLR Wt, [Xn]
    // Byte/halfword/32-bit exclusive load/store pairs (native atomic RMW
    // loops for AtomicU8/U16/U32; the 64-bit forms are above).
    void ldxrb(int rt, int rn);          // LDXRB Wt, [Xn]
    void stxrb(int rs, int rt, int rn);  // STXRB Ws, Wt, [Xn]
    void ldaxrb(int rt, int rn);         // LDAXRB Wt, [Xn]
    void stlxrb(int rs, int rt, int rn); // STLXRB Ws, Wt, [Xn]
    void ldxrh(int rt, int rn);          // LDXRH Wt, [Xn]
    void stxrh(int rs, int rt, int rn);  // STXRH Ws, Wt, [Xn]
    void ldaxrh(int rt, int rn);         // LDAXRH Wt, [Xn]
    void stlxrh(int rs, int rt, int rn); // STLXRH Ws, Wt, [Xn]
    void ldxrW(int rt, int rn);          // LDXR Wt, [Xn]
    void stxrW(int rs, int rt, int rn);  // STXR Ws, Wt, [Xn]
    void ldaxrW(int rt, int rn);         // LDAXR Wt, [Xn]
    void stlxrW(int rs, int rt, int rn); // STLXR Ws, Wt, [Xn]
    void dmbIsh();                       // DMB ISH  (full barrier, inner shareable)
    void dmbIshld();                     // DMB ISHLD (load-load/store barrier, inner shareable)
    void dmbIshst();                     // DMB ISHST (store-store barrier, inner shareable)
    void dmbSy();                        // DMB SY   (full system barrier)
    void dmbLd();                        // DMB LD   (load-load/store barrier)
    void dmbSt();                        // DMB ST   (store-store barrier)
    void clrex();                        // CLREX    (clear exclusive monitor)
    void yield();                        // YIELD    (spin-wait hint)
    // User thread pointer (TPIDR_EL0). The thread runtime stores the current
    // ThreadState* here for spawned workers via clone(CLONE_SETTLS) (0 on the
    // main thread), so h_rt_panic identifies the current thread independently
    // of which GPRs a runtime module currently has live.
    void mrsTpidrEl0(int rt);            // MRS Xt, TPIDR_EL0 (0xD53BD040 | Rt)
    void msrTpidrEl0(int rt);            // MSR TPIDR_EL0, Xt (XZR allowed; 0xD51BD040 | Rt)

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
    // ---- Debug information (DWARF v4, static ELF only) --------------------
    // When `debugInfo` is true the code generator may record line marks and
    // function ranges. Recording never emits instructions or changes code
    // layout: a debug build's loadable image (ELF header/program headers, code
    // and data) is byte-identical to a non-debug build; buildElf() only
    // appends section headers + .symtab/.strtab/.debug_* sections after the
    // data segment. Recording calls are cheap no-ops while `debugInfo` is
    // false (the default).
    struct DebugLineMark {
        uint32_t offset = 0;  // byte offset inside the code segment
        uint32_t line = 1;
        uint32_t col = 1;
        uint32_t file = 0;  // index into debugFiles
    };
    struct DebugFunction {
        std::string name;   // source-level symbol name (e.g. "main")
        std::string label;  // assembler label (e.g. "h_main")
        uint32_t start = 0; // byte offset inside the code segment
        uint32_t size = 0;  // byte length of the function body
        uint32_t file = 0;  // declaration file index into debugFiles
        uint32_t line = 1;  // declaration line
        uint32_t col = 1;   // declaration column
    };
    bool debugInfo = false;
    std::string debugMainFile;  // primary source file (CU DW_AT_name)
    std::string debugCompDir;   // compilation directory (CU DW_AT_comp_dir)
    std::vector<std::string> debugFiles;
    std::vector<DebugLineMark> debugLines;
    std::vector<DebugFunction> debugFunctions;
    // Register a source file in the debug file table; returns its 0-based
    // index (the first registered file should be the primary source file).
    uint32_t debugFileIndex(const std::string& file);
    // Record that code emitted from this point on belongs to file:line:col.
    void markLine(const std::string& file, int line, int col);
    // Record a function symbol and its code range [start, start + size).
    void recordDebugFunction(const std::string& name, const std::string& label, size_t start,
                             size_t size, const std::string& file, int line, int col);
    // One imported C/C++ symbol for a dynamically linked executable. `symbol`
    // is the name placed in .dynsym/.dynstr (and used for DT_NEEDED lookup);
    // `pltLabel` is the code label the generated `bl` instruction targets. The
    // dynamic ELF builder binds that label to a 16-byte PLT stub and appends one
    // R_AARCH64_JUMP_SLOT relocation for it (in vector order; GOT slot 3+i).
    struct DynamicImport {
        std::string symbol;
        std::string pltLabel;
    };
    struct DynamicElfOptions {
        std::vector<DynamicImport> imports;
        std::vector<std::string> needed;    // DT_NEEDED order, already mapped/deduped
        // Optional DT_RUNPATH directories (emitted as one colon-separated
        // DT_RUNPATH string, e.g. the directories containing linked user
        // libraries). Empty means no DT_RUNPATH entry is produced.
        std::vector<std::string> runpaths;
    };
    // Assemble the code and data into a static, self-contained Linux AArch64
    // ELF executable. `entryLabel` must be a code label.
    Image buildElf(const std::string& entryLabel, uint64_t loadBase = 0x400000);
    // Assemble the code and data into a dynamically linked ET_EXEC that uses
    // the system dynamic linker (PT_INTERP), eager R_AARCH64_JUMP_SLOT binding
    // and one PLT stub per import. The data segment is 64 KiB aligned. The
    // code/data bytes already emitted are unchanged apart from appended PLT
    // stubs at the end of the code segment; fixups are resolved against the
    // dynamic layout. If `options.imports` is empty, no PLT/JMPREL is emitted
    // but the PT_NEEDED libraries and dynamic tables are still produced.
    Image buildDynamicElf(const std::string& entryLabel, const DynamicElfOptions& options,
                          uint64_t loadBase = 0x400000);

private:
    // Appends the DWARF/symbol section headers and section contents to the
    // static ELF image built by buildElf(). Only called when debugInfo is set.
    void appendDebugSections(std::vector<uint8_t>& image, uint64_t codeBase, uint64_t codeFileOff,
                             uint64_t codeBytes, uint64_t dataBase, uint64_t dataFileOff,
                             uint64_t dataBytes);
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
    // Patches branch/ABS fixups in `code` for the given layout. Shared by
    // buildElf (static) and buildDynamicElf (dynamic); the static path's
    // behaviour is identical to the original inline loop.
    void resolveFixups(uint64_t codeBase, uint64_t dataBase);
    uint64_t resolveSymbol(const std::string& symbol, uint64_t codeBase, uint64_t dataBase,
                           size_t codeSize, size_t dataFileOffset) const;
    void emit(uint32_t word) { code.push_back(word); }
};

}  // namespace a64
