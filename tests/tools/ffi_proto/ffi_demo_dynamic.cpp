// Hydrogen FFI prototype: from-scratch dynamic ELF generator for AArch64 Linux.
//
// This is an *independent* prototype (it does not modify the compiler). It
// reuses only the public a64::Asm instruction encoder from src/arm64.* and
// implements its own dynamic ELF image builder:
//
//   ELF header + 6 program headers (PHDR/INTERP/LOAD/LOAD/DYNAMIC/GNU_STACK)
//   PT_DYNAMIC with DT_NEEDED, SysV hash, .dynsym/.dynstr, .rela.plt and
//   eager binding (DF_BIND_NOW | DF_1_NOW)
//   GOT (3 reserved slots + one slot per import) and PLT stubs
//     adrp x16, <got page>; ldr x16, [x16, #got]; br x16; nop
//   R_AARCH64_JUMP_SLOT relocations processed by the system ld.so
//
// The generated executables are ET_EXEC at 0x400000 and contain no section
// headers (the dynamic linker does not need them); this mirrors the static
// backend's fixed load base and avoids R_AARCH64_RELATIVE for v1.
//
// Usage:
//   ffi_demo_dynamic <ffi|cpp|throw> <output-file>
//
//   ffi   : tests/run/ffi_demo.hydro equivalent (libc strlen/atoi/abs, libm sin/cos)
//   cpp   : calls a user C++ shared library through extern "C" wrappers and
//           through one Itanium-mangled C++ symbol (needs libffi_proto_cpp.so)
//   cpp-noext : same as cpp but without the C `int` return sign-extension
//               (negative control: prints wrong negative results)
//   throw : calls a C++ function that throws, to demonstrate that a C++
//           exception cannot unwind through a H/native frame (no .eh_frame)
//
// The code is signed/unsigned-extended for C `int` returns according to the
// C ABI (see `Import::ret`): this is what makes atoi("-40") == -40 instead of
// 4294967256.  A production compiler needs the same C-side return-width
// information (from a symbol table or parsed headers); see docs/FFI_DESIGN.md.

#include "../../../src/arm64.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <utility>
#include <vector>

using namespace a64;

namespace {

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

// H string storage *without* a NUL terminator: [len:8][bytes...][sentinel].
// The native backend's own addString() happens to append a NUL for literals,
// but H strings created at run time are not NUL-terminated, so the prototype
// deliberately uses the worst case to exercise the h_to_cstr conversion.
std::string addHStringNoNul(Asm& a, const std::string& s) {
    a.dataAlign(8);
    std::string label = a.newLabel("hstr");
    a.dataBind(label);
    uint64_t len = s.size();
    for (int i = 0; i < 8; ++i) a.data.push_back(static_cast<uint8_t>((len >> (8 * i)) & 0xFF));
    for (char c : s) a.data.push_back(static_cast<uint8_t>(c));
    a.data.push_back(static_cast<uint8_t>('X'));  // sentinel: no NUL
    return label;
}

// sxtw xd, wn (not provided by a64::Asm; used for C `int` returns).
void emitSxtw(Asm& a, int xd, int wn) {
    a.code.push_back(0x93407C00u | ((static_cast<uint32_t>(wn) & 31u) << 5) |
                     (static_cast<uint32_t>(xd) & 31u));
}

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

enum class CRet { S32, S64, Double, Void };

struct Import {
    std::string name;
    CRet ret = CRet::Void;
};

// Emit the three small runtime helpers used by the prototype. In the real
// compiler h_to_cstr copies into h_rt_alloc(len+1); here we use a fixed
// scratch buffer because the demo strings are tiny.
void emitHelpers(Asm& a, const std::string& scratch) {
    // h_to_cstr(x0 = H String ptr) -> x0 = NUL-terminated C string copy.
    {
        a.bind("h_to_cstr");
        a.ldur(X1, X0, -8);  // len at [ptr-8]
        a.movAbs(X2, scratch);
        a.movz(X3, 0);
        std::string loop = a.newLabel("cstr_loop");
        std::string done = a.newLabel("cstr_done");
        a.bind(loop);
        a.cmp(X3, X1);
        a.bcond(GE, done);
        a.add(X4, X0, X3);
        a.ldrb(X5, X4, 0);
        a.add(X6, X2, X3);
        a.strb(X5, X6, 0);
        a.addi(X3, X3, 1);
        a.b(loop);
        a.bind(done);
        a.add(X4, X2, X1);
        a.strb(XZR, X4, 0);  // NUL terminator
        a.mov(X0, X2);
        a.ret();
    }

    // h_write(x0 = fd, x1 = buf, x2 = len): raw write(2) syscall, loops on
    // partial writes. Leaf function.
    {
        a.bind("h_write");
        a.mov(X9, X0);
        a.mov(X10, X1);
        a.mov(X11, X2);
        std::string loop = a.newLabel("write_loop");
        std::string done = a.newLabel("write_done");
        a.bind(loop);
        a.cbz(X11, done);
        a.mov(X0, X9);
        a.mov(X1, X10);
        a.mov(X2, X11);
        a.movz(X8, 64);  // __NR_write
        a.svc(0);
        a.cmpi(X0, 0);
        a.bcond(LE, done);
        a.add(X10, X10, X0);
        a.sub(X11, X11, X0);
        a.b(loop);
        a.bind(done);
        a.ret();
    }

    // h_print_int(x0 = signed 64-bit value): decimal + newline-free output.
    {
        a.bind("h_print_int");
        a.stpPre(X29, X30, SP, -16);
        a.subi(SP, SP, 64);
        a.mov(X4, X0);   // value
        a.movz(X3, 0);   // negative flag
        std::string positive = a.newLabel("pi_pos");
        a.cmpi(X4, 0);
        a.bcond(GE, positive);
        a.neg(X4, X4);
        a.movz(X3, 1);
        a.bind(positive);
        a.addi(X5, SP, 64);  // end of buffer (exclusive)
        a.mov(X6, X5);       // write cursor
        a.movz(X7, 10);
        std::string dloop = a.newLabel("pi_loop");
        std::string ddone = a.newLabel("pi_done");
        a.bind(dloop);
        a.udiv(X8, X4, X7);
        a.msub(X9, X8, X7, X4);  // digit = value - q*10
        a.addi(X9, X9, 48);
        a.subi(X6, X6, 1);
        a.strb(X9, X6, 0);
        a.mov(X4, X8);
        a.cbnz(X4, dloop);
        a.bind(ddone);
        std::string nonneg = a.newLabel("pi_nonneg");
        a.cbz(X3, nonneg);
        a.subi(X6, X6, 1);
        a.movz(X9, 45);
        a.strb(X9, X6, 0);
        a.bind(nonneg);
        a.movz(X0, 1);
        a.mov(X1, X6);
        a.sub(X2, X5, X6);
        a.bl("h_write");
        a.addi(SP, SP, 64);
        a.ldpPost(X29, X30, SP, 16);
        a.ret();
    }
}

struct Emitter {
    Asm& a;
    const std::map<std::string, std::string>& hstrings;

    void printLit(const std::string& s) {
        std::string lbl = a.addBytes(s);
        a.movAbs(X1, lbl);
        a.movz(X0, 1);
        a.movz(X2, static_cast<uint16_t>(s.size()));
        a.bl("h_write");
    }
    void printValue(const std::string& label, int reg) {
        printLit(label);
        a.mov(X0, reg);
        a.bl("h_print_int");
    }
    void hStringArg(const std::string& key) {
        a.movAbs(X0, hstrings.at(key));
        a.addi(X0, X0, 8);
        a.bl("h_to_cstr");
    }
    void call(const std::string& symbol) { a.bl("plt_" + symbol); }
    // Apply the C ABI's return extension for C `int`.
    void extendS32() { emitSxtw(a, X0, X0); }
};

// ---------------------------------------------------------------------------
// Dynamic ELF builder
// ---------------------------------------------------------------------------

struct LayoutInfo {
    uint64_t codeBase = 0;
    uint64_t dataBase = 0;
    uint64_t dataFileOff = 0;
    size_t codeBytes = 0;
    size_t dataBytes = 0;
    size_t gotFileOffInData = 0;
    size_t dynFileOffInData = 0;
    size_t relaFileOffInData = 0;
    size_t interpFileOffInData = 0;
    size_t dynEntries = 0;
    size_t relaEntries = 0;
    size_t codeOff = 0;
};

constexpr uint64_t kLoadBase = 0x400000;
constexpr uint64_t kPhnum = 6;
constexpr uint64_t kCodeOff = 64 + kPhnum * 56;  // 0x190
constexpr uint64_t kBuildElfCodeOff = 64 + 2 * 56;  // 0xb0, used by a64::Asm::buildElf
constexpr const char* kInterpPath = "/lib/ld-linux-aarch64.so.1";

std::vector<uint8_t> buildDynamicElf(Asm& as, const std::vector<Import>& imports,
                                     const std::vector<std::string>& needed, LayoutInfo& info) {
    const size_t N = imports.size();
    const uint64_t codeBase = kLoadBase + kCodeOff;
    const uint64_t buildLoadBase = codeBase - kBuildElfCodeOff;
    // a64::Asm::buildElf places data at alignUp(0xb0 + codeBytes, 0x10000). We
    // arrange for its code/data addresses to match ours exactly; the code-size
    // check below guarantees the first 64 KiB alignment step.
    const uint64_t assumedDataBase = buildLoadBase + 0x10000;

    auto alignData = [&](size_t align) {
        while (as.data.size() % align != 0) as.data.push_back(0);
    };
    auto appendData = [&](const std::vector<uint8_t>& bytes, size_t align) -> size_t {
        alignData(align);
        size_t off = as.data.size();
        as.data.insert(as.data.end(), bytes.begin(), bytes.end());
        return off;
    };

    // ---- .got.plt: 3 reserved slots + one slot per import -----------------
    alignData(8);
    const size_t gotOff = as.data.size();
    as.data.insert(as.data.end(), (3 + N) * 8, 0);
    const uint64_t gotV = assumedDataBase + gotOff;

    // ---- .dynstr ----------------------------------------------------------
    std::vector<uint8_t> dynstr;
    dynstr.push_back(0);
    auto addDynStr = [&](const std::string& s) -> uint32_t {
        uint32_t off = static_cast<uint32_t>(dynstr.size());
        dynstr.insert(dynstr.end(), s.begin(), s.end());
        dynstr.push_back(0);
        return off;
    };
    std::vector<uint32_t> neededOff;
    for (auto& n : needed) neededOff.push_back(addDynStr(n));
    std::vector<uint32_t> symNameOff;
    for (auto& im : imports) symNameOff.push_back(addDynStr(im.name));

    // ---- .dynsym: null + one STB_GLOBAL/STT_FUNC/SHN_UNDEF per import -----
    std::vector<uint8_t> dynsym(24 * (N + 1), 0);
    for (size_t i = 0; i < N; ++i) {
        size_t e = 24 * (i + 1);
        put32(dynsym, e + 0, symNameOff[i]);
        dynsym[e + 4] = 0x12;  // st_info = (STB_GLOBAL << 4) | STT_FUNC
        // st_other = 0, st_shndx = SHN_UNDEF, st_value = 0, st_size = 0
    }

    // ---- SysV hash (DT_HASH): nbucket buckets + nchain chains --------------
    const uint32_t nbucket = 4;
    const uint32_t nchain = static_cast<uint32_t>(N + 1);
    std::vector<uint32_t> buckets(nbucket, 0), chains(nchain, 0);
    for (size_t i = 1; i <= N; ++i) {
        uint32_t b = elfHash(imports[i - 1].name) % nbucket;
        chains[i] = buckets[b];
        buckets[b] = static_cast<uint32_t>(i);
    }
    std::vector<uint8_t> hash(8 + 4 * nbucket + 4 * nchain, 0);
    put32(hash, 0, nbucket);
    put32(hash, 4, nchain);
    for (uint32_t i = 0; i < nbucket; ++i) put32(hash, 8 + 4 * i, buckets[i]);
    for (uint32_t i = 0; i < nchain; ++i) put32(hash, 8 + 4 * nbucket + 4 * i, chains[i]);

    // ---- .rela.plt: one R_AARCH64_JUMP_SLOT per import ---------------------
    std::vector<uint8_t> rela(24 * N, 0);
    for (size_t i = 0; i < N; ++i) {
        put64(rela, 24 * i + 0, gotV + (3 + i) * 8);  // r_offset = GOT slot
        // r_info = (symbol index << 32) | R_AARCH64_JUMP_SLOT (1026)
        put64(rela, 24 * i + 8, ((static_cast<uint64_t>(i + 1)) << 32) | 1026u);
        put64(rela, 24 * i + 16, 0);  // r_addend
    }

    // ---- Append read-only dynamic tables in the RW segment (v1 prototype) --
    const size_t dynstrOff = appendData(dynstr, 8);
    const uint64_t dynstrV = assumedDataBase + dynstrOff;
    const size_t dynsymOff = appendData(dynsym, 8);
    const uint64_t dynsymV = assumedDataBase + dynsymOff;
    const size_t hashOff = appendData(hash, 8);
    const uint64_t hashV = assumedDataBase + hashOff;
    const size_t relaOff = appendData(rela, 8);
    const uint64_t relaV = assumedDataBase + relaOff;

    // ---- .dynamic ---------------------------------------------------------
    std::vector<std::pair<int64_t, uint64_t>> dyn;
    for (size_t i = 0; i < needed.size(); ++i) dyn.push_back({1, neededOff[i]});  // DT_NEEDED
    dyn.push_back({4, hashV});                  // DT_HASH
    dyn.push_back({5, dynstrV});                // DT_STRTAB
    dyn.push_back({6, dynsymV});                // DT_SYMTAB
    dyn.push_back({10, dynstr.size()});         // DT_STRSZ
    dyn.push_back({11, 24});                    // DT_SYMENT
    dyn.push_back({3, gotV});                   // DT_PLTGOT
    dyn.push_back({2, 24 * N});                 // DT_PLTRELSZ
    dyn.push_back({20, 7});                     // DT_PLTREL = DT_RELA
    dyn.push_back({23, relaV});                 // DT_JMPREL
    dyn.push_back({30, 0x8});                   // DT_FLAGS = DF_BIND_NOW (eager)
    dyn.push_back({0x6ffffffb, 0x1});           // DT_FLAGS_1 = DF_1_NOW
    dyn.push_back({24, 0});                     // DT_BIND_NOW (belt and braces)
    dyn.push_back({0, 0});                      // DT_NULL
    std::vector<uint8_t> dynBytes(dyn.size() * 16, 0);
    for (size_t i = 0; i < dyn.size(); ++i) {
        put64(dynBytes, 16 * i + 0, static_cast<uint64_t>(dyn[i].first));
        put64(dynBytes, 16 * i + 8, dyn[i].second);
    }
    const size_t dynOff = appendData(dynBytes, 8);
    const size_t dynSize = dynBytes.size();

    // ---- PT_INTERP string --------------------------------------------------
    std::vector<uint8_t> interp(kInterpPath, kInterpPath + std::strlen(kInterpPath));
    interp.push_back(0);
    const size_t interpOff = appendData(interp, 1);

    // ---- PLT stubs --------------------------------------------------------
    // Each stub: adrp x16, <page of GOT slot>; ldr x16, [x16, #lo12]; br x16; nop
    // (16 bytes). Eager binding means the GOT slot holds the final address
    // before _start runs, so no lazy resolver trampoline is needed.
    for (size_t i = 0; i < N; ++i) {
        std::string label = "plt_" + imports[i].name;
        as.bind(label);
        uint64_t stubV = codeBase + static_cast<uint64_t>(as.code.size()) * 4;
        uint64_t slotV = gotV + (3 + i) * 8;
        uint64_t pageDelta = (slotV & ~0xFFFULL) - (stubV & ~0xFFFULL);
        if (pageDelta % 0x1000 != 0) throw std::runtime_error("internal: unaligned GOT page delta");
        int64_t imm = static_cast<int64_t>(pageDelta) >> 12;
        if (imm < -(1 << 20) || imm >= (1 << 20)) throw std::runtime_error("PLT adrp out of range");
        uint32_t immlo = static_cast<uint32_t>(imm & 3);
        uint32_t immhi = static_cast<uint32_t>((static_cast<uint64_t>(imm) >> 2) & 0x7FFFF);
        as.code.push_back(0x90000000u | (immlo << 29) | (immhi << 5) | 16u);  // adrp x16, page
        uint32_t lo12 = static_cast<uint32_t>((slotV & 0xFFF) >> 3);
        as.code.push_back(0xF9400000u | (lo12 << 10) | (16u << 5) | 16u);  // ldr x16, [x16, #lo12]
        as.code.push_back(0xD61F0200u);  // br x16
        as.code.push_back(0xD503201Fu);  // nop (16-byte alignment)
    }

    const uint64_t codeBytes = static_cast<uint64_t>(as.code.size()) * 4;
    const uint64_t dataBytes = as.data.size();
    if (kBuildElfCodeOff + codeBytes > 0x10000) {
        throw std::runtime_error("prototype layout: code+headers exceed 64 KiB");
    }

    // Reuse a64::Asm's fixup resolution (branches and movAbs) via its static
    // image builder, then discard its ELF headers and rebuild the image with
    // our own program headers and dynamic tables. The addresses must agree.
    Asm::Image base = as.buildElf("_start", buildLoadBase);
    if (base.codeBase != codeBase || base.dataBase != assumedDataBase) {
        throw std::runtime_error("prototype layout: address mismatch with a64::Asm::buildElf");
    }
    const size_t baseDataOff = static_cast<size_t>(base.dataBase - buildLoadBase);
    if (base.bytes.size() < baseDataOff + dataBytes) {
        throw std::runtime_error("prototype layout: truncated base image");
    }
    std::vector<uint8_t> code(codeBytes);
    std::memcpy(code.data(), base.bytes.data() + kBuildElfCodeOff, codeBytes);
    std::vector<uint8_t> data(dataBytes);
    std::memcpy(data.data(), base.bytes.data() + baseDataOff, dataBytes);

    // ---- Final image -------------------------------------------------------
    const uint64_t finalDataFileOff = assumedDataBase - kLoadBase;
    std::vector<uint8_t> out(static_cast<size_t>(finalDataFileOff + dataBytes), 0);

    // ELF header
    out[0] = 0x7F; out[1] = 'E'; out[2] = 'L'; out[3] = 'F';
    out[4] = 2;  // ELFCLASS64
    out[5] = 1;  // ELFDATA2LSB
    out[6] = 1;  // EV_CURRENT
    out[7] = 0;  // ELFOSABI_NONE
    put16(out, 16, 2);    // ET_EXEC
    put16(out, 18, 183);  // EM_AARCH64
    put32(out, 20, 1);    // EV_CURRENT
    put64(out, 24, codeBase + static_cast<uint64_t>(as.codeLabels.at("_start")));  // e_entry
    put64(out, 32, 64);   // e_phoff
    put64(out, 40, 0);    // e_shoff
    put32(out, 48, 0);    // e_flags
    put16(out, 52, 64);   // e_ehsize
    put16(out, 54, 56);   // e_phentsize
    put16(out, 56, static_cast<uint16_t>(kPhnum));  // e_phnum
    put16(out, 58, 64);   // e_shentsize (no sections)
    put16(out, 60, 0);    // e_shnum
    put16(out, 62, 0);    // e_shstrndx

    auto writePhdr = [&](size_t idx, uint32_t type, uint32_t flags, uint64_t p_offset,
                         uint64_t p_vaddr, uint64_t filesz, uint64_t memsz, uint64_t align) {
        size_t off = 64 + idx * 56;
        put32(out, off + 0, type);
        put32(out, off + 4, flags);
        put64(out, off + 8, p_offset);
        put64(out, off + 16, p_vaddr);
        put64(out, off + 24, p_vaddr);
        put64(out, off + 32, filesz);
        put64(out, off + 40, memsz);
        put64(out, off + 48, align);
    };
    writePhdr(0, 6 /*PT_PHDR*/, 4 /*R*/, 64, kLoadBase + 64, kPhnum * 56, kPhnum * 56, 8);
    writePhdr(1, 3 /*PT_INTERP*/, 4 /*R*/, finalDataFileOff + interpOff,
              assumedDataBase + interpOff, interp.size(), interp.size(), 1);
    writePhdr(2, 1 /*PT_LOAD*/, 5 /*R|X*/, 0, kLoadBase, kCodeOff + codeBytes,
              kCodeOff + codeBytes, 0x10000);
    writePhdr(3, 1 /*PT_LOAD*/, 6 /*R|W*/, finalDataFileOff, assumedDataBase, dataBytes,
              dataBytes, 0x10000);
    writePhdr(4, 2 /*PT_DYNAMIC*/, 6 /*R|W*/, finalDataFileOff + dynOff,
              assumedDataBase + dynOff, dynSize, dynSize, 8);
    writePhdr(5, 0x6474e551 /*PT_GNU_STACK*/, 6 /*R|W*/, 0, 0, 0, 0, 16);

    std::memcpy(out.data() + kCodeOff, code.data(), codeBytes);
    std::memcpy(out.data() + finalDataFileOff, data.data(), dataBytes);

    info.codeBase = codeBase;
    info.dataBase = assumedDataBase;
    info.dataFileOff = finalDataFileOff;
    info.codeBytes = codeBytes;
    info.dataBytes = dataBytes;
    info.gotFileOffInData = gotOff;
    info.dynFileOffInData = dynOff;
    info.relaFileOffInData = relaOff;
    info.interpFileOffInData = interpOff;
    info.dynEntries = dyn.size();
    info.relaEntries = N;
    info.codeOff = kCodeOff;
    return out;
}

void writeExecutable(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) throw std::runtime_error("cannot write " + path);
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!f) throw std::runtime_error("failed writing " + path);
    f.close();
    if (::chmod(path.c_str(), 0755) != 0) throw std::runtime_error("chmod failed: " + path);
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 3) {
            std::fprintf(stderr, "usage: %s <ffi|cpp|cpp-noext|throw> <output-elf>\n", argv[0]);
            return 2;
        }
        std::string mode = argv[1];
        std::string outPath = argv[2];

        Asm as;
        // Runtime data used by the helpers.
        std::string scratch = as.addBytes(std::string(256, '\0'));
        std::map<std::string, std::string> hstrings;
        hstrings["hydrogen"] = addHStringNoNul(as, "hydrogen");
        hstrings["123"] = addHStringNoNul(as, "123");
        hstrings["-40"] = addHStringNoNul(as, "-40");

        emitHelpers(as, scratch);
        Emitter em{as, hstrings};

        std::vector<Import> imports;
        std::vector<std::string> needed;
        std::string description;

        if (mode == "ffi") {
            imports = {
                {"strlen", CRet::S64},   // size_t strlen(const char *)
                {"atoi", CRet::S32},     // int atoi(const char *)
                {"abs", CRet::S32},      // int abs(int)
                {"sin", CRet::Double},   // double sin(double)
                {"cos", CRet::Double},   // double cos(double)
            };
            needed = {"libc.so.6", "libm.so.6"};
            description = "tests/run/ffi_demo.hydro equivalent";

            as.bind("_start");
            // strlen("hydrogen")
            em.hStringArg("hydrogen");
            em.call("strlen");
            as.mov(X19, X0);  // size_t: already 64-bit
            // atoi("123") + atoi("-40")
            em.hStringArg("123");
            em.call("atoi");
            em.extendS32();
            as.mov(X20, X0);
            em.hStringArg("-40");
            em.call("atoi");
            em.extendS32();
            as.add(X20, X20, X0);
            // abs(-7)
            as.movz(X0, 7);
            as.neg(X0, X0);
            em.call("abs");
            em.extendS32();
            as.mov(X21, X0);
            // sin(0.0), cos(0.0): Float bits live in d-registers
            as.fmovDX(D0, XZR);
            em.call("sin");
            as.fcvtzs(X22, D0);
            as.fmovDX(D0, XZR);
            em.call("cos");
            as.fcvtzs(X23, D0);

            em.printValue("strlen=", X19);
            em.printLit("\n");
            em.printValue("atoi=", X20);
            em.printLit("\n");
            em.printValue("abs=", X21);
            em.printValue(" sin=", X22);
            em.printValue(" cos=", X23);
            em.printLit("\n");
        } else if (mode == "cpp" || mode == "cpp-noext") {
            const bool applyS32 = (mode == "cpp");
            auto s32 = [&]() {
                if (applyS32) em.extendS32();
            };
            imports = {
                {"cpp_add", CRet::S32},               // extern "C" int cpp_add(int,int)
                {"cpp_str_len", CRet::S32},           // extern "C" int cpp_str_len(const char*)
                {"_ZN4demo5scaleEl", CRet::S64},      // namespace demo { long scale(long); }
                {"cpp_throw_caught", CRet::S32},      // extern "C" wrapper catching C++ exceptions
                {"cpp_static_init_ran", CRet::S32},   // C++ global constructor in the DSO ran
            };
            needed = {"libc.so.6", "libm.so.6", "libstdc++.so.6", "libffi_proto_cpp.so"};
            description = applyS32
                              ? "C++ shared library through extern \"C\" wrappers + one mangled C++ symbol"
                              : "negative control: same program without C `int` return extension";

            as.bind("_start");
            // cpp_add(20, 22) == 42
            as.movz(X0, 20);
            as.movz(X1, 22);
            em.call("cpp_add");
            s32();
            as.mov(X19, X0);
            // cpp_add(-20, 3) == -17: a negative C `int` return. Without sxtw,
            // the callee's w0 write leaves x0 = 0x00000000FFFFFFEF.
            as.movz(X0, 20);
            as.neg(X0, X0);
            as.movz(X1, 3);
            em.call("cpp_add");
            s32();
            as.mov(X23, X0);
            // cpp_str_len("hydrogen") == 8 (uses std::string inside the C++ library)
            em.hStringArg("hydrogen");
            em.call("cpp_str_len");
            s32();
            as.mov(X20, X0);
            // demo::scale(7) == 21 via the Itanium-mangled symbol _ZN4demo5scaleEl
            as.movz(X0, 7);
            em.call("_ZN4demo5scaleEl");
            as.mov(X21, X0);  // long: 64-bit
            // cpp_throw_caught(-5) == -1 (exception caught inside the C++ wrapper)
            as.movz(X0, 5);
            as.neg(X0, X0);
            em.call("cpp_throw_caught");
            s32();
            as.mov(X22, X0);
            // cpp_static_init_ran() == 1: the C++ library's global constructor
            // ran via its DT_INIT_ARRAY before our _start.
            em.call("cpp_static_init_ran");
            s32();
            as.mov(X24, X0);

            em.printValue("cpp_add=", X19);
            em.printLit("\n");
            em.printValue("cpp_add_neg=", X23);
            em.printLit("\n");
            em.printValue("cpp_str_len=", X20);
            em.printLit("\n");
            em.printValue("cpp_scale=", X21);
            em.printLit("\n");
            em.printValue("cpp_catch=", X22);
            em.printLit("\n");
            em.printValue("cpp_init=", X24);
            em.printLit("\n");
        } else if (mode == "throw") {
            imports = {{"cpp_throw", CRet::Void}};
            needed = {"libc.so.6", "libm.so.6", "libstdc++.so.6", "libffi_proto_cpp.so"};
            description = "exception-crossing probe (expected to std::terminate)";

            as.bind("_start");
            as.movz(X0, 1);
            em.call("cpp_throw");
        } else {
            std::fprintf(stderr, "unknown mode '%s'\n", mode.c_str());
            return 2;
        }

        // Normal exit path for ffi/cpp (the throw probe never reaches it).
        as.movz(X0, 0);
        as.movz(X8, 94);  // __NR_exit_group
        as.svc(0);
        as.brk(0);

        LayoutInfo info;
        std::vector<uint8_t> image = buildDynamicElf(as, imports, needed, info);
        writeExecutable(outPath, image);

        std::printf("generated %s\n", outPath.c_str());
        std::printf("  mode          : %s (%s)\n", mode.c_str(), description.c_str());
        std::printf("  size          : %zu bytes\n", image.size());
        std::printf("  code base     : 0x%llx (file offset 0x%llx, %zu bytes, incl. %zu PLT stubs)\n",
                    static_cast<unsigned long long>(info.codeBase),
                    static_cast<unsigned long long>(info.codeOff), info.codeBytes, imports.size());
        std::printf("  data base     : 0x%llx (file offset 0x%llx, %zu bytes)\n",
                    static_cast<unsigned long long>(info.dataBase),
                    static_cast<unsigned long long>(info.dataFileOff), info.dataBytes);
        std::printf("  DT_NEEDED     :");
        for (auto& n : needed) std::printf(" %s", n.c_str());
        std::printf("\n");
        std::printf("  imports       :");
        for (auto& im : imports) std::printf(" %s", im.name.c_str());
        std::printf("\n");
        std::printf("  DT_JMPREL     : %zu R_AARCH64_JUMP_SLOT entries, DT_PLTGOT at data+0x%zx, "
                    "DT_DYNAMIC at data+0x%zx (%zu entries), PT_INTERP at data+0x%zx\n",
                    info.relaEntries, info.gotFileOffInData, info.dynFileOffInData, info.dynEntries,
                    info.interpFileOffInData);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ffi_demo_dynamic: %s\n", e.what());
        return 1;
    }
}
