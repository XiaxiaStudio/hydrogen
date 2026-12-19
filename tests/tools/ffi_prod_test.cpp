// Standalone self-test for the native FFI production pieces:
//   * built-in C ABI return metadata table and --ffi-abi overrides
//   * --link -> DT_NEEDED mapping (defaults, dedup, --link -l forms)
//   * AArch64 FFI helper instruction encodings (sxtw / zeroExtendW / cmpZeroW)
//   * static buildElf still emits 2 PT_LOAD program headers and no PT_INTERP
//   * dynamic buildDynamicElf emits 6 program headers, PT_INTERP, eager
//     DT_FLAGS/DT_FLAGS_1, DT_HASH/STRTAB/SYMTAB, PLT/JMPREL relocations for
//     imports, and omits the PLT tags when there are no imports.
//
/* Build (from the repo root):
 *   g++ -std=gnu++20 -O2 -Isrc tests/tools/ffi_prod_test.cpp \
 *       src/native_ffi.cpp src/arm64.cpp -o /tmp/ffi_prod_test
 *   /tmp/ffi_prod_test
 */
#include "native_ffi.hpp"
#include "arm64.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int g_failures = 0;

static void check(bool ok, const std::string& what) {
    if (ok) {
        std::printf("PASS  %s\n", what.c_str());
    } else {
        std::printf("FAIL  %s\n", what.c_str());
        ++g_failures;
    }
}

static uint16_t rd16(const std::vector<uint8_t>& b, size_t o) {
    return static_cast<uint16_t>(b[o] | (b[o + 1] << 8));
}
static uint32_t rd32(const std::vector<uint8_t>& b, size_t o) {
    return static_cast<uint32_t>(b[o]) | (static_cast<uint32_t>(b[o + 1]) << 8) |
           (static_cast<uint32_t>(b[o + 2]) << 16) | (static_cast<uint32_t>(b[o + 3]) << 24);
}
static uint64_t rd64(const std::vector<uint8_t>& b, size_t o) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(b[o + i]) << (8 * i);
    return v;
}

struct Phdr {
    uint32_t type = 0, flags = 0;
    uint64_t offset = 0, vaddr = 0, filesz = 0, memsz = 0, align = 0;
};

static std::vector<Phdr> readPhdrs(const std::vector<uint8_t>& img) {
    std::vector<Phdr> out;
    uint64_t phoff = rd64(img, 32);
    uint16_t phnum = rd16(img, 56);
    uint16_t phentsize = rd16(img, 54);
    for (uint16_t i = 0; i < phnum; ++i) {
        size_t o = static_cast<size_t>(phoff) + i * phentsize;
        Phdr p;
        p.type = rd32(img, o + 0);
        p.flags = rd32(img, o + 4);
        p.offset = rd64(img, o + 8);
        p.vaddr = rd64(img, o + 16);
        p.filesz = rd64(img, o + 32);
        p.memsz = rd64(img, o + 40);
        p.align = rd64(img, o + 48);
        out.push_back(p);
    }
    return out;
}

static uint64_t v2f(const std::vector<Phdr>& phdrs, uint64_t vaddr) {
    for (const Phdr& p : phdrs) {
        if (p.type == 1 && vaddr >= p.vaddr && vaddr < p.vaddr + p.filesz) {
            return p.offset + (vaddr - p.vaddr);
        }
    }
    return UINT64_MAX;
}

static std::string cstrAt(const std::vector<uint8_t>& img, uint64_t off) {
    std::string s;
    while (off < img.size() && img[static_cast<size_t>(off)] != 0) {
        s.push_back(static_cast<char>(img[static_cast<size_t>(off)]));
        ++off;
    }
    return s;
}

static void testAbiTable() {
    auto s = [](const char* name) { return lookupBuiltinCAbi(name); };
    check(s("strlen") && *s("strlen") == CAbiRet::U64, "ABI: strlen -> U64 (size_t)");
    check(s("atoi") && *s("atoi") == CAbiRet::S32, "ABI: atoi -> S32 (int)");
    check(s("abs") && *s("abs") == CAbiRet::S32, "ABI: abs -> S32 (int)");
    check(s("sin") && *s("sin") == CAbiRet::F64, "ABI: sin -> F64 (double)");
    check(s("cos") && *s("cos") == CAbiRet::F64, "ABI: cos -> F64 (double)");
    check(!s("definitely_not_a_libc_symbol"), "ABI: unknown symbol has no table entry (default Raw)");
    check(s("labs") && *s("labs") == CAbiRet::S64, "ABI: labs -> S64 (long)");
    check(s("getenv") && *s("getenv") == CAbiRet::CStr, "ABI: getenv -> CStr");

    std::unordered_map<std::string, CAbiRet> overrides;
    std::string err;
    check(parseFfiAbiOverrides({"my_int_fn=s32", "my_bool_fn=bool", "atoi=u32"}, overrides, err) &&
              overrides.size() == 3 && overrides["my_int_fn"] == CAbiRet::S32 &&
              overrides["atoi"] == CAbiRet::U32,
          "ABI: parse --ffi-abi overrides");
    check(lookupCAbi("atoi", overrides) && *lookupCAbi("atoi", overrides) == CAbiRet::U32,
          "ABI: override takes precedence over built-in table");
    check(lookupCAbi("strlen", overrides) && *lookupCAbi("strlen", overrides) == CAbiRet::U64,
          "ABI: built-in table still used for non-overridden symbols");
    std::string sym;
    CAbiRet retKind = CAbiRet::Raw;
    std::string perr;
    check(!parseFfiAbiOverride("missing_equals", sym, retKind, perr) && !perr.empty(),
          "ABI: malformed override rejected");
    check(!parseFfiAbiOverride("x=not_a_kind", sym, retKind, perr), "ABI: unknown kind rejected");
    check(parseFfiAbiOverride("x=int", sym, retKind, perr) && sym == "x" && retKind == CAbiRet::S32,
          "ABI: kind alias accepted");
    check(cAbiIsWideInt(CAbiRet::S64) && cAbiIsWideInt(CAbiRet::U64) &&
              !cAbiIsWideInt(CAbiRet::S32) && !cAbiIsWideInt(CAbiRet::Bool),
          "ABI: wide-int classification for Bool normalisation");
    check(ffiPltLabel("abs") == "h_plt_abs", "ABI: PLT label for identifier");
    check(ffiPltLabel("_ZN4demo5scaleEl") == "h_plt__ZN4demo5scaleEl",
          "ABI: PLT label for mangled identifier");
    check(ffiPltLabel("a.b") == "h_plt_a_b", "ABI: PLT label sanitises non-identifier chars");
}

static void testLinkMapping() {
    std::vector<std::string> out;
    std::string err;
    check(computeNeededLibs({}, out, err) && out.size() == 2 && out[0] == "libc.so.6" &&
              out[1] == "libm.so.6",
          "link: defaults libc.so.6 + libm.so.6");
    check(computeNeededLibs({"m"}, out, err) && out.size() == 2 && out[0] == "libm.so.6" &&
              out[1] == "libc.so.6",
          "link: m -> libm.so.6 (deduped, user-first order)");
    check(computeNeededLibs({"stdc++", "libfoo.so", "stdc++"}, out, err) && out.size() == 4 &&
              out[0] == "libstdc++.so.6" && out[1] == "libfoo.so" && out[2] == "libc.so.6" &&
              out[3] == "libm.so.6",
          "link: stdc++ -> libstdc++.so.6, user library verbatim, dedup");
    check(computeNeededLibs({"pthread", "dl", "rt", "-lm", "libc.so.6"}, out, err) &&
              out.size() == 2 && out[0] == "libc.so.6" && out[1] == "libm.so.6",
          "link: pthread/dl/rt -> libc.so.6, -l form stripped, dedup");
    check(computeNeededLibs({"gcc_s"}, out, err) && out.size() == 3 &&
              out[0] == "libgcc_s.so.1",
          "link: gcc_s -> libgcc_s.so.1");
    check(computeNeededLibs({"/opt/lib/libbar.so.2"}, out, err) && out[0] == "/opt/lib/libbar.so.2",
          "link: explicit path used verbatim");
    check(!computeNeededLibs({""}, out, err) && !err.empty(), "link: empty entry rejected");
    check(!computeNeededLibs({"-l"}, out, err), "link: bare -l rejected");
    check(!computeNeededLibs({"-lfoo"}, out, err) && err.find("DT_NEEDED") != std::string::npos,
          "link: unknown -l<name> rejected with a clear message (pass .so name/path)");
}

static void testEncodings() {
    a64::Asm a;
    a.sxtw(a64::X0, a64::X0);
    a.zeroExtendW(a64::X0, a64::X0);
    a.cmpZeroW(a64::X0);
    check(a.code.size() == 3 && a.code[0] == 0x93407C00u && a.code[1] == 0x2A0003E0u &&
              a.code[2] == 0x7100001Fu,
          "enc: sxtw/zeroExtendW/cmpZeroW words");
}

static void testStaticElf() {
    a64::Asm a;
    a.addString("static");
    a.bind("_start");
    a.ret();
    auto img = a.buildElf("_start");
    auto ph = readPhdrs(img.bytes);
    check(rd16(img.bytes, 16) == 2 && rd16(img.bytes, 18) == 183, "static ELF: ET_EXEC/EM_AARCH64");
    check(ph.size() == 2 && ph[0].type == 1 && ph[1].type == 1, "static ELF: exactly 2 PT_LOAD");
    bool hasInterp = false;
    for (const Phdr& p : ph) hasInterp = hasInterp || p.type == 3;
    check(!hasInterp, "static ELF: no PT_INTERP");
    check((ph[1].flags & 6) == 6 && (ph[0].flags & 5) == 5, "static ELF: RX code / RW data");
}

static std::vector<std::pair<uint64_t, uint64_t>> dynamicTags(const std::vector<uint8_t>& img,
                                                              const std::vector<Phdr>& ph) {
    std::vector<std::pair<uint64_t, uint64_t>> tags;
    for (const Phdr& p : ph) {
        if (p.type != 2) continue;
        for (uint64_t o = p.offset; o + 16 <= p.offset + p.filesz; o += 16) {
            tags.push_back({rd64(img, static_cast<size_t>(o)), rd64(img, static_cast<size_t>(o + 8))});
        }
    }
    return tags;
}

static uint64_t tagValue(const std::vector<std::pair<uint64_t, uint64_t>>& tags, uint64_t tag) {
    for (const auto& t : tags) {
        if (t.first == tag) return t.second;
    }
    return UINT64_MAX;
}

static void testDynamicElfNoImports() {
    a64::Asm a;
    a.bind("_start");
    a.ret();
    a64::Asm::DynamicElfOptions opts;
    opts.needed = {"libc.so.6", "libm.so.6"};
    auto img = a.buildDynamicElf("_start", opts);
    auto ph = readPhdrs(img.bytes);
    check(rd16(img.bytes, 16) == 2 && rd16(img.bytes, 18) == 183 && ph.size() == 6,
          "dynamic ELF: ET_EXEC, 6 program headers");
    bool phdr = false, interp = false, rx = false, rw = false, dyn = false, stack = false;
    std::string interpPath;
    for (const Phdr& p : ph) {
        if (p.type == 6) phdr = true;
        if (p.type == 3) {
            interp = true;
            interpPath = cstrAt(img.bytes, p.offset);
        }
        if (p.type == 1 && (p.flags & 1)) rx = true;
        if (p.type == 1 && (p.flags & 2)) {
            rw = true;
            check(p.align == 0x10000 && (p.offset % 0x10000 == 0) && (p.vaddr % 0x10000 == 0),
                  "dynamic ELF: RW PT_LOAD 64 KiB aligned");
        }
        if (p.type == 2) dyn = true;
        if (p.type == 0x6474e551) stack = true;
    }
    check(phdr && interp && rx && rw && dyn && stack,
          "dynamic ELF: PHDR/INTERP/LOAD RX/LOAD RW/DYNAMIC/GNU_STACK present");
    check(interpPath == "/lib/ld-linux-aarch64.so.1", "dynamic ELF: PT_INTERP path");
    check(img.codeBase == 0x400190 && img.dataBase == 0x410000,
          "dynamic ELF: codeBase 0x400190, dataBase 0x410000 (small program)");

    auto tags = dynamicTags(img.bytes, ph);
    check(!tags.empty() && tags.back().first == 0, "dynamic ELF: DT_NULL terminates PT_DYNAMIC");
    uint64_t strtab = tagValue(tags, 5);
    check(strtab != UINT64_MAX, "dynamic ELF: DT_STRTAB present");
    std::vector<std::string> needed;
    for (const auto& t : tags) {
        if (t.first == 1) needed.push_back(cstrAt(img.bytes, v2f(ph, strtab) + t.second));
    }
    check(needed.size() == 2 && needed[0] == "libc.so.6" && needed[1] == "libm.so.6",
          "dynamic ELF: DT_NEEDED libc.so.6 + libm.so.6");
    check(tagValue(tags, 4) != UINT64_MAX && tagValue(tags, 6) != UINT64_MAX &&
              tagValue(tags, 10) != UINT64_MAX && tagValue(tags, 11) == 24,
          "dynamic ELF: DT_HASH/DT_SYMTAB/DT_STRSZ/DT_SYMENT present");
    uint64_t flags = tagValue(tags, 30), flags1 = tagValue(tags, 0x6ffffffb);
    check(flags == 0x8 && flags1 == 0x1, "dynamic ELF: eager binding flags DF_BIND_NOW/DF_1_NOW");
    check(tagValue(tags, 2) == UINT64_MAX && tagValue(tags, 23) == UINT64_MAX &&
              tagValue(tags, 20) == UINT64_MAX,
          "dynamic ELF: no JMPREL/PLTRELSZ/PLTREL when there are no imports");
}

static void testDynamicElfWithImport() {
    a64::Asm a;
    a.bind("_start");
    a.bl("h_plt_strlen");
    a.ret();
    a64::Asm::DynamicElfOptions opts;
    opts.needed = {"libc.so.6"};
    opts.imports.push_back({"strlen", "h_plt_strlen"});
    auto img = a.buildDynamicElf("_start", opts);
    auto ph = readPhdrs(img.bytes);
    auto tags = dynamicTags(img.bytes, ph);
    check(ph.size() == 6 && tags.back().first == 0, "dynamic ELF (import): headers and DT_NULL");
    uint64_t pltrelsz = tagValue(tags, 2);
    uint64_t jmprel = tagValue(tags, 23);
    uint64_t pltrel = tagValue(tags, 20);
    uint64_t pltgot = tagValue(tags, 3);
    check(pltrelsz == 24 && pltrel == 7 && jmprel != UINT64_MAX && pltgot != UINT64_MAX,
          "dynamic ELF (import): one R_AARCH64_JUMP_SLOT in DT_JMPREL (RELA)");
    uint64_t relaOff = v2f(ph, jmprel);
    check(relaOff != UINT64_MAX && rd64(img.bytes, static_cast<size_t>(relaOff)) == pltgot + 24 &&
              rd64(img.bytes, static_cast<size_t>(relaOff + 8)) == ((1ull << 32) | 1026u),
          "dynamic ELF (import): rela r_offset=GOT+24, r_info=(sym1<<32)|JUMP_SLOT");
    // PLT stub appended at the 16-byte aligned end of the original code.
    uint64_t codeOff = 64 + 6 * 56;
    uint64_t stubOff = codeOff + 16;
    uint32_t w0 = rd32(img.bytes, static_cast<size_t>(stubOff));
    uint32_t w1 = rd32(img.bytes, static_cast<size_t>(stubOff + 4));
    uint32_t w2 = rd32(img.bytes, static_cast<size_t>(stubOff + 8));
    uint32_t w3 = rd32(img.bytes, static_cast<size_t>(stubOff + 12));
    check((w0 & 0x9F00001Fu) == 0x90000010u && (w1 & 0xFFC003FFu) == 0xF9400210u &&
              w2 == 0xD61F0200u && w3 == 0xD503201Fu,
          "dynamic ELF (import): PLT stub is adrp x16 / ldr x16,[x16,#lo12] / br x16 / nop");
    // Verify the stub's adrp+ldr resolves to the GOT slot (GOT+24).
    int64_t imm = static_cast<int64_t>((w0 >> 5) & 0x7FFFF) << 2 | ((w0 >> 29) & 3);
    if (imm & (1 << 20)) imm -= (1 << 21);
    uint64_t stubV = 0x400190 + 16;
    uint64_t page = (stubV & ~0xFFFULL) + (static_cast<uint64_t>(imm) << 12);
    uint64_t ldrOff = static_cast<uint64_t>((w1 >> 10) & 0xFFF) * 8;
    check(page + ldrOff == pltgot + 24, "dynamic ELF (import): PLT stub targets GOT slot for strlen");
}

int main() {
    testAbiTable();
    testLinkMapping();
    testEncodings();
    testStaticElf();
    testDynamicElfNoImports();
    testDynamicElfWithImport();
    if (g_failures) {
        std::printf("\n%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("\nall FFI production self-tests passed\n");
    return 0;
}
