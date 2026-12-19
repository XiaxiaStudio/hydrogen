// Self-test for the x64::Asm::buildPe64() PE32+ image builder (src/x64_win.cpp)
// and the Windows-target runtime entry glue.  Runs on Linux without Windows:
// it only inspects the emitted PE bytes (headers, imports, stubs, fixups,
// DIR64 relocation fields).
//
// Build/run (also driven by tests/windows/run_windows_tests.py):
//   g++ -std=gnu++20 -O1 -Wall -Wextra -Isrc tests/tools/x64_pe_test.cpp
//       src/x64.cpp src/x64_win.cpp src/pe64.cpp -o build/x64_pe_test
//   ./build/x64_pe_test
//
// Usage: x64_pe_test [--dump DIR]   (writes the test executables when given)

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "pe64.hpp"
#include "x64.hpp"

using namespace x64;

namespace {

int gChecks = 0;
int gFailures = 0;

void check(bool ok, const std::string& name) {
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::printf("FAIL  %s\n", name.c_str());
    } else {
        std::printf("PASS  %s\n", name.c_str());
    }
}

template <typename E, typename F>
bool throwsWith(F&& f, const std::string& needle) {
    try {
        f();
    } catch (const E& e) {
        std::string msg = e.what();
        if (msg.find(needle) != std::string::npos) return true;
        std::printf("      wrong error: %s (wanted %s)\n", msg.c_str(), needle.c_str());
        return false;
    } catch (const std::exception& e) {
        std::printf("      wrong exception type: %s\n", e.what());
        return false;
    }
    std::printf("      no exception thrown (wanted %s)\n", needle.c_str());
    return false;
}

uint16_t r16(const std::vector<uint8_t>& b, size_t o) {
    return static_cast<uint16_t>(b.at(o) | (b.at(o + 1) << 8));
}
uint32_t r32(const std::vector<uint8_t>& b, size_t o) {
    return static_cast<uint32_t>(b.at(o)) | (static_cast<uint32_t>(b.at(o + 1)) << 8) |
           (static_cast<uint32_t>(b.at(o + 2)) << 16) |
           (static_cast<uint32_t>(b.at(o + 3)) << 24);
}
uint64_t r64(const std::vector<uint8_t>& b, size_t o) {
    return static_cast<uint64_t>(r32(b, o)) | (static_cast<uint64_t>(r32(b, o + 4)) << 32);
}

size_t peOffset(const std::vector<uint8_t>& b) { return r32(b, 0x3C); }
size_t optOffset(const std::vector<uint8_t>& b) { return peOffset(b) + 4 + 20; }
size_t dataDirOffset(const std::vector<uint8_t>& b, int index) {
    return optOffset(b) + 112 + static_cast<size_t>(index) * 8;
}
uint32_t dataDirRva(const std::vector<uint8_t>& b, int index) {
    return r32(b, dataDirOffset(b, index));
}
uint32_t dataDirSize(const std::vector<uint8_t>& b, int index) {
    return r32(b, dataDirOffset(b, index) + 4);
}
uint16_t numberOfSections(const std::vector<uint8_t>& b) { return r16(b, peOffset(b) + 6); }
size_t sectionTableOffset(const std::vector<uint8_t>& b) {
    return peOffset(b) + 4 + 20 + r16(b, peOffset(b) + 20);
}

struct Section {
    std::string name;
    uint32_t virtualSize = 0;
    uint32_t rva = 0;
    uint32_t rawSize = 0;
    uint32_t rawOffset = 0;
    uint32_t characteristics = 0;
};

std::vector<Section> sections(const std::vector<uint8_t>& b) {
    std::vector<Section> out;
    const size_t st = sectionTableOffset(b);
    for (uint16_t i = 0; i < numberOfSections(b); ++i) {
        const size_t s = st + 40u * i;
        Section sec;
        const char* nm = reinterpret_cast<const char*>(b.data() + s);
        sec.name.assign(nm, strnlen(nm, 8));
        sec.virtualSize = r32(b, s + 8);
        sec.rva = r32(b, s + 12);
        sec.rawSize = r32(b, s + 16);
        sec.rawOffset = r32(b, s + 20);
        sec.characteristics = r32(b, s + 36);
        out.push_back(sec);
    }
    return out;
}

// Translate an RVA to a file offset using the section table (throws when the
// RVA is not inside any section's initialized bytes).
size_t rvaToOffset(const std::vector<uint8_t>& b, uint32_t rva) {
    for (const Section& s : sections(b)) {
        if (rva >= s.rva && rva < s.rva + s.virtualSize) {
            const uint32_t delta = rva - s.rva;
            if (delta < s.rawSize) return s.rawOffset + delta;
            return 0;  // zero-filled virtual tail: not backed by the file
        }
    }
    throw std::runtime_error("RVA not mapped to any section");
}

std::string readCString(const std::vector<uint8_t>& b, size_t off, size_t maxLen = 256) {
    std::string s;
    for (size_t i = 0; i < maxLen && off + i < b.size(); ++i) {
        if (b[off + i] == 0) break;
        s.push_back(static_cast<char>(b[off + i]));
    }
    return s;
}

// Parse the import directory into (dll, function, iatRva) entries.
struct ImportEntry {
    std::string dll;
    std::string function;
    uint32_t iatRva = 0;
};

std::vector<ImportEntry> parseImports(const std::vector<uint8_t>& b) {
    std::vector<ImportEntry> out;
    const uint32_t dirRva = dataDirRva(b, 1);
    if (dirRva == 0) return out;
    const size_t dirOff = rvaToOffset(b, dirRva);
    for (size_t i = 0;; ++i) {
        const size_t d = dirOff + 20 * i;
        const uint32_t oft = r32(b, d);
        const uint32_t nameRva = r32(b, d + 12);
        const uint32_t ft = r32(b, d + 16);
        if (oft == 0 && nameRva == 0 && ft == 0) break;
        const std::string dll = readCString(b, rvaToOffset(b, nameRva));
        const size_t iltOff = rvaToOffset(b, oft);
        const size_t iatOff = rvaToOffset(b, ft);
        for (size_t j = 0;; ++j) {
            const uint64_t ilt = r64(b, iltOff + 8 * j);
            const uint64_t iat = r64(b, iatOff + 8 * j);
            if (ilt == 0) break;
            const uint64_t hintName = ilt & 0x7FFFFFFFULL;
            const size_t hn = rvaToOffset(b, static_cast<uint32_t>(hintName));
            const std::string fn = readCString(b, hn + 2);
            (void)iat;
            ImportEntry e;
            e.dll = dll;
            e.function = fn;
            e.iatRva = ft + static_cast<uint32_t>(8 * j);
            out.push_back(e);
        }
    }
    return out;
}

// Minimal valid code: h_entry-like `and rsp,-16; call h_main; ...; ret`.
void emitTinyEntry(Asm& a) {
    a.bind("entry");
    a.movImm(RAX, 7);
    a.ret();
}

}  // namespace

int main(int argc, char** argv) {
    std::string dumpDir;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--dump" && i + 1 < argc) dumpDir = argv[++i];
    }
    auto maybeDump = [&](const std::string& name, const std::vector<uint8_t>& bytes) {
        if (dumpDir.empty()) return;
        const std::string path = dumpDir + "/" + name;
        FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) throw std::runtime_error("cannot write " + path);
        std::fwrite(bytes.data(), 1, bytes.size(), f);
        std::fclose(f);
    };

    // ------------------------------------------------------------------
    // 1. Minimal image: entry + return, no imports, no data.
    // ------------------------------------------------------------------
    {
        Asm a;
        emitTinyEntry(a);
        auto img = a.buildPe64("entry", {});
        const auto& b = img.bytes;
        check(b.size() > 0x200 && b[0] == 'M' && b[1] == 'Z', "minimal: MZ header");
        check(r32(b, 0x3C) == 0x80, "minimal: e_lfanew == 0x80");
        check(b[0x80] == 'P' && b[0x81] == 'E' && b[0x82] == 0 && b[0x83] == 0,
              "minimal: PE signature");
        check(r16(b, 0x80 + 4) == 0x8664, "minimal: machine == AMD64");
        check((r16(b, 0x80 + 4 + 18) & 0x0002) != 0, "minimal: EXECUTABLE_IMAGE");
        check(r16(b, optOffset(b)) == 0x20B, "minimal: PE32+ optional header magic");
        check(r16(b, optOffset(b) + 68) == 3, "minimal: console subsystem");
        check(r32(b, optOffset(b) + 16) == img.entryRva, "minimal: AddressOfEntryPoint");
        check(img.entry == r64(b, optOffset(b) + 24) + img.entryRva,
              "minimal: entry preferred VA == ImageBase + entry RVA");
        check(dataDirRva(b, 1) == 0 && dataDirRva(b, 12) == 0 && dataDirRva(b, 5) == 0,
              "minimal: no import/IAT/reloc directories");
        const auto secs = sections(b);
        check(secs.size() == 2 && secs[0].name == ".text" && secs[1].name == ".rsrc",
              "minimal: .text + default .rsrc resources section");
        check(secs[0].characteristics == pe64::kTextCharacteristics,
              "minimal: .text characteristics RX");
        check(secs[1].characteristics == pe64::kRsrcCharacteristics,
              "minimal: .rsrc characteristics initialized read-only");
        check(dataDirRva(b, 2) != 0 && dataDirSize(b, 2) != 0,
              "minimal: resource data directory present");
        check((r16(b, 0x80 + 4 + 18) & pe64::kFileRelocsStripped) != 0,
              "minimal: RELOCS_STRIPPED without relocations");
        check((r16(b, optOffset(b) + 70) & (pe64::kDllDynamicBase | pe64::kDllHighEntropyVa)) == 0,
              "minimal: ASLR bits cleared without relocations");
        const uint32_t entryOff = static_cast<uint32_t>(rvaToOffset(b, img.entryRva));
        check(b[entryOff] == 0xB8 && b[entryOff + 5] == 0xC3,
              "minimal: entry code bytes (mov eax,7; ret) at entry RVA");
        check(secs[0].virtualSize == img.textSize && img.textSize == 8,
              "minimal: text aligned to 8 (6 code bytes -> 8)");
        maybeDump("minimal.exe", b);
    }

    // ------------------------------------------------------------------
    // 2. One import: call __imp_ExitProcess resolves to an FF 25 stub that
    //    jumps through the IAT slot, and the import table names the DLL and
    //    function.
    // ------------------------------------------------------------------
    {
        Asm a;
        a.bind("entry");
        a.subImm(RSP, 0x28);
        a.mov32Imm(RCX, 3);
        a.call("__imp_ExitProcess");
        a.ud2();
        const std::string k32 = "KERNEL32.dll";
        auto img = a.buildPe64("entry", {{k32, {"ExitProcess"}}});
        const auto& b = img.bytes;
        check(img.imports.size() == 1, "import: one stub slot");
        check(img.imports[0].library == k32 && img.imports[0].function == "ExitProcess",
              "import: slot names");
        check(img.imports[0].stubRva == img.textRva + img.imports[0].stubOffset,
              "import: stub RVA = text RVA + offset");
        check(img.imports[0].stubOffset == 16, "import: stub after 8-aligned code (16)");
        check(img.textSize == 24, "import: text = code + pad + 8-byte stub");
        const size_t stubOff = rvaToOffset(b, img.imports[0].stubRva);
        check(b[stubOff] == 0xFF && b[stubOff + 1] == 0x25 && b[stubOff + 6] == 0x90 &&
                  b[stubOff + 7] == 0x90,
              "import: stub seed FF 25 rel32 90 90");
        const uint32_t disp = r32(b, stubOff + 2);
        check(img.imports[0].stubRva + 6 + disp == img.imports[0].iatRva,
              "import: stub rel32 targets the IAT slot");
        const auto parsed = parseImports(b);
        check(parsed.size() == 1 && parsed[0].dll == k32 && parsed[0].function == "ExitProcess",
              "import: IDT/ILT/IAT parse to KERNEL32!ExitProcess");
        check(parsed.size() == 1 && parsed[0].iatRva == img.imports[0].iatRva,
              "import: parsed IAT RVA matches");
        check(dataDirSize(b, 1) == 40, "import: one descriptor + terminator (0x28 bytes)");
        // call __imp_ExitProcess at code offset 4+5=9: E8 rel32 -> stub RVA.
        const size_t textOff = rvaToOffset(b, img.textRva);
        const uint32_t callOff = 4 + 5;
        check(b[textOff + callOff] == 0xE8, "import: call instruction before stub");
        const int32_t callDisp = static_cast<int32_t>(r32(b, textOff + callOff + 1));
        check(static_cast<int64_t>(img.textRva + callOff + 5) + callDisp ==
                  static_cast<int64_t>(img.imports[0].stubRva),
              "import: call __imp_ExitProcess targets the stub");
        maybeDump("one_import.exe", b);
    }

    // ------------------------------------------------------------------
    // 3. Multiple imports from one DLL, duplicate functions, IAT order.
    // ------------------------------------------------------------------
    {
        Asm a;
        a.bind("entry");
        a.call("__imp_GetStdHandle");
        a.call("__imp_WriteFile");
        a.call("__imp_GetStdHandle");
        a.ret();
        auto img = a.buildPe64("entry", {{"kernel32.DLL", {"GetStdHandle", "WriteFile", "GetStdHandle"}}});
        check(img.imports.size() == 2, "multi: duplicate function deduped to 2 stubs");
        check(img.imports[0].function == "GetStdHandle" && img.imports[1].function == "WriteFile",
              "multi: stubs keep registration order");
        check(img.imports[0].iatRva != img.imports[1].iatRva, "multi: distinct IAT slots");
        const auto parsed = parseImports(img.bytes);
        check(parsed.size() == 2 && parsed[0].function == "GetStdHandle" &&
                  parsed[1].function == "WriteFile",
              "multi: import table has both functions in order");
        check(parsed[0].dll == "kernel32.DLL", "multi: DLL name kept as first spelling");
        const size_t stub0 = rvaToOffset(img.bytes, img.imports[0].stubRva);
        check(img.imports[0].stubRva + 6 + r32(img.bytes, stub0 + 2) ==
                  img.imports[0].iatRva,
              "multi: first stub rel32 -> first IAT slot");
        const size_t stub1 = rvaToOffset(img.bytes, img.imports[1].stubRva);
        check(img.imports[1].stubRva + 6 + r32(img.bytes, stub1 + 2) ==
                  img.imports[1].iatRva,
              "multi: second stub rel32 -> second IAT slot");
    }

    // ------------------------------------------------------------------
    // 4. movAbs to a data label: unaligned field rejected, aligned field
    //    written as preferred VA and registered as DIR64.
    // ------------------------------------------------------------------
    {
        Asm a;
        a.bind("entry");
        a.movAbs(RAX, "d");
        a.ret();
        a.dataBind("d");
        a.dataQword(0x1122334455667788ULL);
        check(throwsWith<std::runtime_error>(
                  [&] { (void)a.buildPe64("entry", {}); }, "not 8-byte aligned"),
              "abs64: unaligned field rejected with a clear error");
    }
    {
        Asm a;
        a.bind("entry");
        while ((a.here() + 2) % 8 != 0) a.nop();  // movabs imm64 starts at offset+2
        const size_t movAt = a.here();
        a.movAbs(RAX, "d");
        a.ret();
        a.dataBind("d");
        a.dataQword(0x1122334455667788ULL);
        auto img = a.buildPe64("entry", {});
        check((movAt + 2) % 8 == 0, "abs64: test layout has an 8-byte aligned field");
        check(img.relocDirRva != 0 && img.relocDirSize > 0, "abs64: .reloc directory present");
        const auto secs = sections(img.bytes);
        check(secs.size() >= 2 && secs[0].name == ".text" && secs[1].name == ".data",
              "data: .text + .data when data was emitted");
        check(secs.size() >= 2 && secs[0].characteristics == pe64::kTextCharacteristics &&
                  secs[1].characteristics == pe64::kDataCharacteristics,
              "data: section characteristics RX / RW");
        bool hasReloc = false;
        for (const auto& s : secs)
            if (s.name == ".reloc") hasReloc = true;
        check(hasReloc, "abs64: .reloc section emitted");
        check((r16(img.bytes, 0x80 + 4 + 18) & pe64::kFileRelocsStripped) == 0,
              "abs64: RELOCS_STRIPPED cleared when relocations exist");
        check((r16(img.bytes, optOffset(img.bytes) + 70) &
               (pe64::kDllDynamicBase | pe64::kDllHighEntropyVa)) ==
                  (pe64::kDllDynamicBase | pe64::kDllHighEntropyVa),
              "abs64: ASLR bits kept when relocations exist");
        const size_t fieldOff = rvaToOffset(img.bytes, img.textRva + static_cast<uint32_t>(movAt + 2));
        const uint64_t expectedVa = r64(img.bytes, optOffset(img.bytes) + 24) + img.dataRva;
        check(r64(img.bytes, fieldOff) == expectedVa,
              "abs64: field holds target preferred VA (ImageBase + data RVA)");
        check(img.dataRva != 0 && r64(img.bytes, rvaToOffset(img.bytes, img.dataRva)) ==
                                      0x1122334455667788ULL,
              "abs64: target data payload intact");
        // The .reloc block for the text page must list the field's offset.
        const size_t relocOff = rvaToOffset(img.bytes, img.relocDirRva);
        const uint32_t pageRva = r32(img.bytes, relocOff);
        const uint32_t blockSize = r32(img.bytes, relocOff + 4);
        bool found = false;
        for (uint32_t i = 8; i < blockSize; i += 2) {
            const uint16_t entry = r16(img.bytes, relocOff + i);
            if ((entry >> 12) == pe64::kRelBasedDir64 &&
                pageRva + (entry & 0xFFF) == img.textRva + movAt + 2) {
                found = true;
            }
        }
        check(found, "abs64: DIR64 entry points at the movabs immediate");
    }

    // ------------------------------------------------------------------
    // 5. setRipRelativeAbs(true): movAbs -> lea [rip+sym], no relocations.
    // ------------------------------------------------------------------
    {
        Asm a;
        a.setRipRelativeAbs(true);
        check(a.ripRelativeAbs(), "ripabs: flag getter");
        a.bind("entry");
        a.movAbs(RAX, "d");
        a.ret();
        a.dataBind("d");
        a.dataQword(0xCAFEBABE12345678ULL);
        auto img = a.buildPe64("entry", {});
        check(img.relocDirRva == 0 && img.relocDirSize == 0, "ripabs: no relocations emitted");
        check((r16(img.bytes, 0x80 + 4 + 18) & pe64::kFileRelocsStripped) != 0,
              "ripabs: RELOCS_STRIPPED set");
        const size_t off = rvaToOffset(img.bytes, img.entryRva);
        check(img.bytes[off] == 0x48 && img.bytes[off + 1] == 0x8D && img.bytes[off + 2] == 0x05,
              "ripabs: entry starts with lea rax,[rip+disp32]");
        const int32_t disp = static_cast<int32_t>(r32(img.bytes, off + 3));
        check(img.entryRva + 7 + disp == img.dataRva, "ripabs: lea target is the data label");
        check(r64(img.bytes, rvaToOffset(img.bytes, img.dataRva)) == 0xCAFEBABE12345678ULL,
              "ripabs: data payload intact");
    }

    // ------------------------------------------------------------------
    // 6. Error paths.
    // ------------------------------------------------------------------
    {
        Asm a;
        a.bind("entry");
        a.call("__imp_Nope");
        a.ret();
        check(throwsWith<std::runtime_error>(
                  [&] { (void)a.buildPe64("entry", {{"KERNEL32.dll", {"ExitProcess"}}}); },
                  "undefined import symbol '__imp_Nope'"),
              "errors: call to an unimported __imp_ symbol");
        check(throwsWith<std::runtime_error>(
                  [&] { (void)a.buildPe64("entry", {}); },
                  "undefined import symbol '__imp_Nope'"),
              "errors: empty import list gives the same clear message");
    }
    {
        Asm a;
        a.bind("entry");
        a.ret();
        check(throwsWith<std::runtime_error>(
                  [&] {
                      (void)a.buildPe64("entry",
                                        {{"A.dll", {"Foo"}}, {"B.dll", {"Foo"}}});
                  },
                  "two different DLLs"),
              "errors: same function imported from two DLLs");
        check(throwsWith<std::runtime_error>(
                  [&] { (void)a.buildPe64("missing_entry", {}); }, "missing entry label"),
              "errors: missing entry label");
        Asm b;
        b.dataBind("only_data");
        b.dataQword(1);
        check(throwsWith<std::runtime_error>(
                  [&] { (void)b.buildPe64("only_data", {}); }, "refers to data"),
              "errors: entry label refers to data");
    }
    {
        Asm a;
        emitTinyEntry(a);
        auto img = a.buildPe64("entry", {{"KERNEL32.dll", {"Foo", "Foo"}}});
        check(img.imports.size() == 1, "errors: duplicate in one DLL deduped");
    }

    std::printf("x64_pe_test: %d checks, %d failures\n", gChecks, gFailures);
    return gFailures == 0 ? 0 : 1;
}
