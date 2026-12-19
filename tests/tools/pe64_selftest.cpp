// Self-test driver for the Hydrogen PE32+ image writer (src/pe64.*).
//
// This program exercises the writer API directly and writes synthetic PE32+
// fixtures for tests/tools/pe64_selftest.py:
//
//   1. Free helpers: DIR64 base-relocation block builder (odd/even entry
//      counts, ABSOLUTE padding, page splitting, top of the RVA space, error
//      cases) and the `FF 25 rel32` import-stub encoder.
//   2. Layout / determinism / plan-before-relocation stability / import
//      normalisation (DLL case folding, function deduplication, ordering).
//   3. Ten fixtures built end to end (headers, sections, imports, .bss,
//      relocations, the default .rsrc/CheckSum metadata, custom options) with
//      structural header/layout checks and byte checks for patched import
//      stubs, IAT slots, relocated data and the generated resource section.
//   4. Error handling: options, section names/content, imports, entry point,
//      relocation sites, 32-bit RVA/file-size overflow and query failures.
//
// The Python driver compiles and runs this binary, independently parses the
// emitted fixtures (tests/tools/pe64_selftest.py), compares them against an
// independent expected-layout model plus golden SHA-256 hashes, and runs
// optional external PE tools when available.
//
// Usage: pe64_selftest [--dump <dir>]
//   With --dump, writes the ten fixture files into <dir>.

#include "pe64.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const std::string& what) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::cerr << "FAIL: " << what << "\n";
    }
}

void checkEq(uint64_t got, uint64_t want, const std::string& what) {
    ++g_checks;
    if (got != want) {
        ++g_failures;
        std::cerr << "FAIL: " << what << " (got 0x" << std::hex << got << ", want 0x" << want
                  << std::dec << ")\n";
    }
}

void checkStr(const std::string& got, const std::string& want, const std::string& what) {
    ++g_checks;
    if (got != want) {
        ++g_failures;
        std::cerr << "FAIL: " << what << " (got \"" << got << "\", want \"" << want << "\")\n";
    }
}

// Expect std::invalid_argument with the "pe64: " prefix and (optionally) a
// message substring.
template <typename F>
void checkInvalid(F&& fn, const std::string& what, const std::string& needle = "") {
    ++g_checks;
    try {
        fn();
    } catch (const std::invalid_argument& e) {
        const std::string msg = e.what();
        if (msg.rfind("pe64: ", 0) != 0) {
            ++g_failures;
            std::cerr << "FAIL: " << what << " (invalid_argument without 'pe64: ' prefix: " << msg
                      << ")\n";
        } else if (!needle.empty() && msg.find(needle) == std::string::npos) {
            ++g_failures;
            std::cerr << "FAIL: " << what << " (message lacks \"" << needle << "\": " << msg
                      << ")\n";
        }
        return;
    } catch (const std::exception& e) {
        ++g_failures;
        std::cerr << "FAIL: " << what << " (threw wrong exception type: " << e.what() << ")\n";
        return;
    } catch (...) {
        ++g_failures;
        std::cerr << "FAIL: " << what << " (threw a non-standard exception)\n";
        return;
    }
    ++g_failures;
    std::cerr << "FAIL: " << what << " (did not throw)\n";
}

// ---------------------------------------------------------------------------
// Byte helpers
// ---------------------------------------------------------------------------

std::vector<uint8_t> hexBytes(const std::string& text) {
    std::vector<uint8_t> out;
    int hi = -1;
    for (char c : text) {
        int v = 0;
        if (c >= '0' && c <= '9') {
            v = c - '0';
        } else if (c >= 'a' && c <= 'f') {
            v = c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            v = c - 'A' + 10;
        } else if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            continue;
        } else {
            throw std::runtime_error("hexBytes: invalid character in test literal");
        }
        if (hi < 0) {
            hi = v;
        } else {
            out.push_back(static_cast<uint8_t>((hi << 4) | v));
            hi = -1;
        }
    }
    if (hi >= 0) throw std::runtime_error("hexBytes: odd number of hex digits in test literal");
    return out;
}

std::vector<uint8_t> patternBytes(std::size_t count, unsigned mul, unsigned add) {
    std::vector<uint8_t> out(count);
    for (std::size_t i = 0; i < count; ++i) {
        out[i] = static_cast<uint8_t>((i * mul + add) & 0xFFu);
    }
    return out;
}

void patchU64(std::vector<uint8_t>& buffer, std::size_t offset, uint64_t value) {
    if (offset + 8 > buffer.size()) throw std::runtime_error("patchU64: test bug, offset out of range");
    for (int i = 0; i < 8; ++i) {
        buffer[offset + static_cast<std::size_t>(i)] =
            static_cast<uint8_t>((value >> (8 * i)) & 0xFF);
    }
}

void putU16(std::vector<uint8_t>& buffer, std::size_t offset, uint16_t value) {
    if (offset + 2 > buffer.size()) throw std::runtime_error("putU16: test bug, offset out of range");
    buffer[offset] = static_cast<uint8_t>(value & 0xFF);
    buffer[offset + 1] = static_cast<uint8_t>((value >> 8) & 0xFF);
}

void putU32(std::vector<uint8_t>& buffer, std::size_t offset, uint32_t value) {
    if (offset + 4 > buffer.size()) throw std::runtime_error("putU32: test bug, offset out of range");
    for (int i = 0; i < 4; ++i) {
        buffer[offset + static_cast<std::size_t>(i)] =
            static_cast<uint8_t>((value >> (8 * i)) & 0xFF);
    }
}

uint8_t rdU8(const std::vector<uint8_t>& b, std::size_t off) { return b.at(off); }

uint16_t rdU16(const std::vector<uint8_t>& b, std::size_t off) {
    return static_cast<uint16_t>(static_cast<uint16_t>(b.at(off)) |
                                 static_cast<uint16_t>(static_cast<uint16_t>(b.at(off + 1)) << 8));
}

uint32_t rdU32(const std::vector<uint8_t>& b, std::size_t off) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(b.at(off + static_cast<std::size_t>(i))) << (8 * i);
    return v;
}

uint64_t rdU64(const std::vector<uint8_t>& b, std::size_t off) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(b.at(off + static_cast<std::size_t>(i))) << (8 * i);
    return v;
}

bool bytesAt(const std::vector<uint8_t>& b, std::size_t off, const std::vector<uint8_t>& want) {
    if (off > b.size() || want.size() > b.size() - off) return false;
    return std::equal(want.begin(), want.end(), b.begin() + static_cast<std::ptrdiff_t>(off));
}

bool allZero(const std::vector<uint8_t>& b, std::size_t off, std::size_t len) {
    if (off > b.size() || len > b.size() - off) return false;
    for (std::size_t i = 0; i < len; ++i) {
        if (b[off + i] != 0) return false;
    }
    return true;
}

std::vector<uint8_t> ascii(const std::string& s) {
    return std::vector<uint8_t>(s.begin(), s.end());
}

bool isPowerOfTwo(uint64_t v) { return v != 0 && (v & (v - 1)) == 0; }

// Independent implementation of the standard PE CheckSum algorithm over a
// complete image: sum 16-bit little-endian words with the CheckSum field
// (OptionalHeader+64) treated as zero, fold carries after each addition and
// once at the end, then add the file length.
uint32_t rawPeChecksum(const std::vector<uint8_t>& b) {
    const std::size_t pe = rdU32(b, 0x3C);
    const std::size_t ck = pe + 4 + 20 + 64;
    auto byteAt = [&](std::size_t i) -> uint64_t {
        return (i >= ck && i < ck + 4) ? 0u : b[i];
    };
    uint64_t sum = 0;
    std::size_t i = 0;
    while (i + 1 < b.size()) {
        sum += byteAt(i) | (byteAt(i + 1) << 8);
        sum = (sum & 0xFFFFu) + (sum >> 16);
        i += 2;
    }
    if (i < b.size()) {
        sum += byteAt(i);
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    sum = (sum & 0xFFFFu) + (sum >> 16);
    return static_cast<uint32_t>(sum + b.size());
}

// ---------------------------------------------------------------------------
// Fixture builders (all pure: no test side effects)
// ---------------------------------------------------------------------------

// Shared stub + padding block: `FF 25 00 00 00 00` followed by two NOPs.
std::array<uint8_t, 8> stubSlot() { return {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00, 0x90, 0x90}; }

pe64::Builder validBuilder() {
    pe64::Builder b;
    auto text = b.addSection(".text", pe64::kTextCharacteristics, hexBytes("31 c0 c3"));
    b.setEntry(text, 0);
    return b;
}

// The six original low-level fixtures opt out of the generated .rsrc section
// (all other defaults, including CheckSum computation, still apply).  The
// default-on resource/checksum behaviour has its own fixtures below.
pe64::Options lowLevelOptions() {
    pe64::Options opts;
    opts.addDefaultResources = false;
    return opts;
}

// minimal.exe: one .text section, no imports, no relocations, one page.
pe64::Image buildMinimal() {
    pe64::Builder b(lowLevelOptions());
    auto text = b.addSection(".text", pe64::kTextCharacteristics,
                             hexBytes("48 83 ec 28 31 c0 48 83 c4 28 c3"));
    b.setEntry(text, 0);
    return b.build();
}

// imports_single.exe: one DLL, duplicate function name in the addImports call,
// two patched FF 25 stubs and a .rdata string.
pe64::Image buildImportsSingle() {
    pe64::Builder b(lowLevelOptions());
    std::vector<uint8_t> text;
    for (int i = 0; i < 2; ++i) {
        const auto slot = stubSlot();
        text.insert(text.end(), slot.begin(), slot.end());
    }
    text.insert(text.end(), {0x31, 0xC0, 0xC3});
    text.resize(32, 0);
    auto textId = b.addSection(".text", pe64::kTextCharacteristics, text);
    b.addSection(".rdata", pe64::kRdataCharacteristics,
                 hexBytes("48 65 6c 6c 6f 2c 20 50 45 36 34 21 0a 00"));  // "Hello, PE64!\n\0"
    b.addImports("KERNEL32.dll", {"ExitProcess", "WriteFile", "GetStdHandle", "WriteFile"});
    b.setEntry(textId, 0);

    pe64::Layout layout = b.plan();
    auto& code = b.sectionData(textId);
    auto patch = [&](std::size_t off, const char* fn) {
        const auto stub = layout.importStub(layout.sectionRva(".text") + static_cast<uint32_t>(off),
                                            "KERNEL32.dll", fn);
        std::copy(stub.begin(), stub.end(), code.begin() + static_cast<std::ptrdiff_t>(off));
    };
    patch(0, "ExitProcess");
    patch(8, "WriteFile");
    return b.build();
}

// imports_multi.exe: three DLLs (one added twice with different case, with a
// duplicate function) and four patched stubs.
pe64::Image buildImportsMulti() {
    pe64::Builder b(lowLevelOptions());
    std::vector<uint8_t> text;
    for (int i = 0; i < 4; ++i) {
        const auto slot = stubSlot();
        text.insert(text.end(), slot.begin(), slot.end());
    }
    auto textId = b.addSection(".text", pe64::kTextCharacteristics, text);
    b.addSection(".data", pe64::kDataCharacteristics, patternBytes(16, 1, 0));
    b.addImports("KERNEL32.dll", {"ExitProcess", "GetStdHandle", "WriteFile"});
    b.addImports("USER32.dll", {"MessageBoxW", "MessageBoxW"});
    b.addImports("kernel32.DLL", {"WriteFile", "CloseHandle"});
    b.addImports("ADVAPI32.dll", {"RegCloseKey", "RegOpenKeyExW"});
    b.setEntry(textId, 0);

    pe64::Layout layout = b.plan();
    auto& code = b.sectionData(textId);
    auto patch = [&](std::size_t off, const char* dll, const char* fn) {
        const auto stub = layout.importStub(layout.sectionRva(".text") + static_cast<uint32_t>(off),
                                            dll, fn);
        std::copy(stub.begin(), stub.end(), code.begin() + static_cast<std::ptrdiff_t>(off));
    };
    patch(0, "KERNEL32.dll", "ExitProcess");
    patch(8, "USER32.dll", "MessageBoxW");
    patch(16, "kernel32.DLL", "CloseHandle");  // case-insensitive DLL lookup
    patch(24, "ADVAPI32.dll", "RegCloseKey");
    return b.build();
}

// reloc_basic.exe: .text + .rdata + .data + .bss (virtual only) + two imports
// + four DIR64 relocation sites (one on .rdata's page, three on .data's page).
pe64::Image buildRelocBasic() {
    pe64::Builder b(lowLevelOptions());
    std::vector<uint8_t> text = hexBytes(
        "ff 25 00 00 00 00 90 90 "
        "b8 2a 00 00 00 c3 "
        "ff 25 00 00 00 00 90 90");
    text.resize(32, 0);  // bytes 22..31 stay zero
    auto textId = b.addSection(".text", pe64::kTextCharacteristics, text);

    std::vector<uint8_t> rdata(8, 0);  // [0..7] relocated pointer placeholder
    const auto message = hexBytes("68 69 20 66 72 6f 6d 20 72 64 61 74 61 0a 00");  // "hi from rdata\n\0"
    rdata.insert(rdata.end(), message.begin(), message.end());
    rdata.push_back(0);  // 8 + 15 + 1 = 24 bytes
    auto rdataId = b.addSection(".rdata", pe64::kRdataCharacteristics, rdata);

    auto dataId = b.addSection(".data", pe64::kDataCharacteristics, std::vector<uint8_t>(32, 0));
    auto bssId = b.addBss(".bss", 0x1234);
    (void)bssId;
    b.addImports("KERNEL32.dll", {"ExitProcess", "WriteFile"});
    b.setEntry(textId, 0);
    b.addReloc(rdataId, 0);
    b.addReloc(dataId, 0);
    b.addReloc(dataId, 8);
    b.addReloc(dataId, 16);

    pe64::Layout layout = b.plan();
    auto& code = b.sectionData(textId);
    auto& rd = b.sectionData(rdataId);
    auto& da = b.sectionData(dataId);
    // Absolute pointer fields hold preferred VAs (ImageBase + target RVA); the
    // .reloc entries below let the loader adjust them if the image moves.
    patchU64(rd, 0, layout.preferredVa(layout.sectionRva(".rdata") + 8));  // -> "hi from rdata"
    patchU64(da, 0, layout.preferredVa(layout.sectionRva(".text") + 8));   // -> mov eax, 42; ret
    patchU64(da, 8, layout.preferredVa(layout.sectionRva(".rdata") + 8));
    patchU64(da, 16, layout.preferredVa(layout.sectionRva(".bss")));       // -> uninitialized data
    patchU64(da, 24, 0x1122334455667788ULL);  // plain constant, not relocated
    const auto s1 = layout.importStub(layout.sectionRva(".text") + 0, "KERNEL32.dll", "ExitProcess");
    const auto s2 = layout.importStub(layout.sectionRva(".text") + 16, "KERNEL32.dll", "WriteFile");
    std::copy(s1.begin(), s1.end(), code.begin());
    std::copy(s2.begin(), s2.end(), code.begin() + 16);
    return b.build();
}

// reloc_even.exe: no imports, two relocation sites on one page (even block, no
// ABSOLUTE padding); .data has a virtual size larger than its raw bytes.
pe64::Image buildRelocEven() {
    pe64::Builder b(lowLevelOptions());
    auto textId = b.addSection(".text", pe64::kTextCharacteristics, hexBytes("31 c0 c3"));
    auto dataId = b.addSection(".data", pe64::kDataCharacteristics, std::vector<uint8_t>(16, 0), 0x1000);
    b.setEntry(textId, 0);
    pe64::Layout layout = b.plan();
    patchU64(b.sectionData(dataId), 0, layout.preferredVa(layout.sectionRva(".text")));
    patchU64(b.sectionData(dataId), 8, layout.preferredVa(layout.sectionRva(".data")));
    b.addRelocRva(layout.sectionRva(".data") + 8);
    b.addReloc(dataId, 0);
    return b.build();
}

// options_custom.exe: non-default image base, 0x2000/0x400 alignments, GUI
// subsystem, custom versions/stack/heap, one import and one relocation.
pe64::Image buildOptionsCustom() {
    pe64::Options opts;
    opts.imageBase = 0x180000000ULL;
    opts.sectionAlignment = 0x2000;
    opts.fileAlignment = 0x400;
    opts.subsystem = pe64::kSubsystemWindowsGui;
    opts.dllCharacteristics = 0x0140;  // DYNAMIC_BASE | NX_COMPAT
    opts.osMajorVersion = 10;
    opts.osMinorVersion = 0;
    opts.imageMajorVersion = 2;
    opts.imageMinorVersion = 3;
    opts.subsystemMajorVersion = 6;
    opts.subsystemMinorVersion = 1;
    opts.linkerMajorVersion = 2;
    opts.linkerMinorVersion = 7;
    opts.stackReserve = 0x200000;
    opts.stackCommit = 0x2000;
    opts.heapReserve = 0x300000;
    opts.heapCommit = 0x4000;
    opts.addDefaultResources = false;

    pe64::Builder b(opts);
    auto textId = b.addSection(".text", pe64::kTextCharacteristics, patternBytes(300, 7, 3));
    auto dataId = b.addSection(".data", pe64::kDataCharacteristics, std::vector<uint8_t>(8, 0));
    b.addImports("KERNEL32.dll", {"ExitProcess"});
    b.setEntry(textId, 0);
    b.addReloc(dataId, 0);
    pe64::Layout layout = b.plan();
    patchU64(b.sectionData(dataId), 0, layout.preferredVa(layout.sectionRva(".text")));
    return b.build();
}

// default_resources.exe: default Options → .text + generated .rsrc, with the
// default 1.0.0.0 version resource, manifest and CheckSum.
pe64::Image buildDefaultResources() {
    pe64::Builder b;
    auto text = b.addSection(".text", pe64::kTextCharacteristics,
                             hexBytes("48 83 ec 28 31 c0 48 83 c4 28 c3"));
    b.setEntry(text, 0);
    return b.build();
}

// resources_custom.exe: custom version 2.3.4.5, one import, one DIR64 site;
// .rsrc sits between .idata and .reloc.
pe64::Image buildResourcesCustom() {
    pe64::Options opts;
    opts.versionMajor = 2;
    opts.versionMinor = 3;
    opts.versionPatch = 4;
    opts.versionBuild = 5;
    pe64::Builder b(opts);
    std::vector<uint8_t> text = hexBytes("ff 25 00 00 00 00 90 90 b8 2a 00 00 00 c3");
    text.resize(32, 0);
    auto textId = b.addSection(".text", pe64::kTextCharacteristics, text);
    auto dataId = b.addSection(".data", pe64::kDataCharacteristics, std::vector<uint8_t>(16, 0));
    b.addImports("KERNEL32.dll", {"ExitProcess"});
    b.setEntry(textId, 0);
    b.addReloc(dataId, 0);
    pe64::Layout layout = b.plan();
    patchU64(b.sectionData(dataId), 0, layout.preferredVa(layout.sectionRva(".text")));
    const auto stub = layout.importStub(layout.sectionRva(".text"), "KERNEL32.dll", "ExitProcess");
    auto& code = b.sectionData(textId);
    std::copy(stub.begin(), stub.end(), code.begin());
    return b.build();
}

// no_resources.exe: both metadata options disabled → bare .text only, zero
// CheckSum, no resource directory.
pe64::Image buildNoResources() {
    pe64::Options opts;
    opts.addDefaultResources = false;
    opts.computeChecksum = false;
    pe64::Builder b(opts);
    auto text = b.addSection(".text", pe64::kTextCharacteristics,
                             hexBytes("48 83 ec 28 31 c0 48 83 c4 28 c3"));
    b.setEntry(text, 0);
    return b.build();
}

// resources_no_checksum.exe: default .rsrc but CheckSum left zero.
pe64::Image buildResourcesNoChecksum() {
    pe64::Options opts;
    opts.computeChecksum = false;
    pe64::Builder b(opts);
    auto text = b.addSection(".text", pe64::kTextCharacteristics,
                             hexBytes("48 83 ec 28 31 c0 48 83 c4 28 c3"));
    b.setEntry(text, 0);
    return b.build();
}

struct Fixture {
    std::string name;
    pe64::Image image;
};

std::vector<Fixture> makeFixtures() {
    return {
        {"minimal.exe", buildMinimal()},
        {"imports_single.exe", buildImportsSingle()},
        {"imports_multi.exe", buildImportsMulti()},
        {"reloc_basic.exe", buildRelocBasic()},
        {"reloc_even.exe", buildRelocEven()},
        {"options_custom.exe", buildOptionsCustom()},
        {"default_resources.exe", buildDefaultResources()},
        {"resources_custom.exe", buildResourcesCustom()},
        {"no_resources.exe", buildNoResources()},
        {"resources_no_checksum.exe", buildResourcesNoChecksum()},
    };
}

const pe64::Image& fixture(const std::vector<Fixture>& fixtures, std::string_view name) {
    for (const Fixture& f : fixtures) {
        if (f.name == name) return f.image;
    }
    throw std::runtime_error("test bug: missing fixture " + std::string(name));
}

// ---------------------------------------------------------------------------
// Structural checks shared by all fixtures
// ---------------------------------------------------------------------------

constexpr std::size_t kCoff = 0x84;
constexpr std::size_t kOpt = 0x98;
constexpr std::size_t kDirs = kOpt + 112;      // 0x108
constexpr std::size_t kSecTable = kOpt + 240;  // 0x188

void checkLayoutSummary(const pe64::Image& img, const std::string& name, uint32_t sectionCount,
                        uint32_t sizeOfHeaders, uint32_t fileSize, uint32_t sizeOfImage,
                        uint32_t entryRva, uint32_t baseOfCode, uint32_t sizeOfCode,
                        uint32_t sizeOfInitializedData, uint32_t sizeOfUninitializedData,
                        uint16_t coffCharacteristics, uint16_t dllCharacteristics) {
    const pe64::Layout& l = img.layout;
    const std::string p = name + ": ";
    checkEq(l.sections.size(), sectionCount, p + "section count");
    checkEq(l.sizeOfHeaders, sizeOfHeaders, p + "SizeOfHeaders");
    checkEq(l.fileSize, fileSize, p + "file size");
    checkEq(l.sizeOfImage, sizeOfImage, p + "SizeOfImage");
    checkEq(l.entryRva, entryRva, p + "entry RVA");
    checkEq(l.baseOfCode, baseOfCode, p + "BaseOfCode");
    checkEq(l.sizeOfCode, sizeOfCode, p + "SizeOfCode");
    checkEq(l.sizeOfInitializedData, sizeOfInitializedData, p + "SizeOfInitializedData");
    checkEq(l.sizeOfUninitializedData, sizeOfUninitializedData, p + "SizeOfUninitializedData");
    checkEq(l.coffCharacteristics, coffCharacteristics, p + "COFF characteristics");
    checkEq(l.dllCharacteristics, dllCharacteristics, p + "DllCharacteristics");
}

void checkSection(const pe64::Layout& l, std::size_t index, const std::string& name,
                  uint32_t characteristics, uint32_t rva, uint32_t virtualSize, uint32_t rawSize,
                  uint32_t rawOffset, const std::string& ctx) {
    if (index >= l.sections.size()) {
        check(false, ctx + ": section index " + std::to_string(index) + " is missing");
        return;
    }
    const pe64::SectionLayout& s = l.sections[index];
    ++g_checks;
    if (s.name != name || s.characteristics != characteristics || s.rva != rva ||
        s.virtualSize != virtualSize || s.rawSize != rawSize || s.rawOffset != rawOffset) {
        ++g_failures;
        std::cerr << "FAIL: " << ctx << ": section " << index << " got " << s.name << " chars=0x"
                  << std::hex << s.characteristics << " rva=0x" << s.rva << " vsize=0x"
                  << std::dec << s.virtualSize << " rawSize=0x" << std::hex << s.rawSize
                  << " rawOffset=0x" << s.rawOffset << std::dec << " (want " << name << " chars=0x"
                  << std::hex << characteristics << " rva=0x" << rva << " vsize=0x" << std::dec
                  << virtualSize << " rawSize=0x" << std::hex << rawSize << " rawOffset=0x"
                  << rawOffset << std::dec << ")\n";
    }
}

void checkDirs(const pe64::Image& img, const std::string& name, uint32_t importRva,
               uint32_t importSize, uint32_t iatRva, uint32_t iatSize, uint32_t relocRva,
               uint32_t relocSize) {
    const pe64::Layout& l = img.layout;
    const std::string p = name + ": ";
    checkEq(l.importDirRva, importRva, p + "import directory RVA");
    checkEq(l.importDirSize, importSize, p + "import directory size");
    checkEq(l.iatDirRva, iatRva, p + "IAT directory RVA");
    checkEq(l.iatDirSize, iatSize, p + "IAT directory size");
    checkEq(l.relocDirRva, relocRva, p + "base relocation directory RVA");
    checkEq(l.relocDirSize, relocSize, p + "base relocation directory size");
}

void checkImportSlot(const pe64::Layout& l, std::size_t index, const std::string& dll,
                     const std::string& function, uint32_t iatRva, uint32_t hintNameRva,
                     const std::string& ctx) {
    if (index >= l.imports.size()) {
        check(false, ctx + ": import slot " + std::to_string(index) + " is missing");
        return;
    }
    const pe64::ImportSlot& s = l.imports[index];
    check(s.library == dll && s.function == function && s.iatRva == iatRva &&
              s.hintNameRva == hintNameRva,
          ctx + ": import slot " + std::to_string(index) + " = " + s.library + "!" + s.function +
              " iat=0x" + std::to_string(s.iatRva) + " hint=0x" + std::to_string(s.hintNameRva));
}

void checkCommonHeaders(const pe64::Image& img, const std::string& name) {
    const std::vector<uint8_t>& b = img.bytes;
    const pe64::Layout& l = img.layout;
    const std::string p = name + ": ";
    check(b.size() == l.fileSize, p + "file size equals layout.fileSize");
    check(rdU16(b, 0) == 0x5A4D, p + "DOS MZ signature");
    checkEq(rdU32(b, 0x3C), pe64::kPeHeaderOffset, p + "e_lfanew");
    checkEq(rdU32(b, 0x80), 0x00004550u, p + "PE signature");
    checkEq(rdU16(b, kCoff + 0), 0x8664, p + "COFF Machine AMD64");
    checkEq(rdU16(b, kCoff + 2), l.sections.size(), p + "COFF NumberOfSections");
    checkEq(rdU32(b, kCoff + 4), 0, p + "COFF TimeDateStamp");
    checkEq(rdU32(b, kCoff + 8), 0, p + "COFF PointerToSymbolTable");
    checkEq(rdU32(b, kCoff + 12), 0, p + "COFF NumberOfSymbols");
    checkEq(rdU16(b, kCoff + 16), 240, p + "COFF SizeOfOptionalHeader");
    checkEq(rdU16(b, kCoff + 18), l.coffCharacteristics, p + "COFF Characteristics");
    checkEq(rdU16(b, kOpt + 0), 0x20B, p + "PE32+ optional header magic");
    checkEq(rdU32(b, kOpt + 4), l.sizeOfCode, p + "SizeOfCode");
    checkEq(rdU32(b, kOpt + 8), l.sizeOfInitializedData, p + "SizeOfInitializedData");
    checkEq(rdU32(b, kOpt + 12), l.sizeOfUninitializedData, p + "SizeOfUninitializedData");
    checkEq(rdU32(b, kOpt + 16), l.entryRva, p + "AddressOfEntryPoint");
    checkEq(rdU32(b, kOpt + 20), l.baseOfCode, p + "BaseOfCode");
    const uint64_t imageBase = rdU64(b, kOpt + 24);
    check(imageBase != 0 && imageBase % 0x10000 == 0, p + "ImageBase nonzero 64 KiB multiple");
    checkEq(imageBase, l.imageBase, p + "ImageBase matches layout");
    const uint32_t sa = rdU32(b, kOpt + 32);
    const uint32_t fa = rdU32(b, kOpt + 36);
    check(isPowerOfTwo(sa) && sa >= 0x1000, p + "SectionAlignment power of two >= 0x1000");
    check(isPowerOfTwo(fa) && fa >= 0x200 && fa <= 0x10000 && fa <= sa,
          p + "FileAlignment valid");
    checkEq(rdU32(b, kOpt + 52), 0, p + "Win32VersionValue");
    checkEq(rdU32(b, kOpt + 56), l.sizeOfImage, p + "SizeOfImage");
    checkEq(rdU32(b, kOpt + 60), l.sizeOfHeaders, p + "SizeOfHeaders");
    const uint32_t checksum = rdU32(b, kOpt + 64);
    checkEq(checksum, l.checksum, p + "CheckSum matches layout.checksum");
    if (checksum != 0) {
        checkEq(checksum, rawPeChecksum(b), p + "CheckSum equals the standard PE checksum");
    }
    check(rdU16(b, kOpt + 68) != 0, p + "Subsystem nonzero");
    checkEq(rdU16(b, kOpt + 70), l.dllCharacteristics, p + "DllCharacteristics");
    checkEq(rdU32(b, kOpt + 104), 0, p + "LoaderFlags");
    checkEq(rdU32(b, kOpt + 108), 16, p + "NumberOfRvaAndSizes");

    // Data directories: only [1] import, [2] resources, [5] base reloc and
    // [12] IAT may be set.
    bool dirsOk = true;
    for (int i = 0; i < 16; ++i) {
        uint32_t wantRva = 0;
        uint32_t wantSize = 0;
        if (i == 1) {
            wantRva = l.importDirRva;
            wantSize = l.importDirSize;
        } else if (i == 2) {
            wantRva = l.resourceDirRva;
            wantSize = l.resourceDirSize;
        } else if (i == 5) {
            wantRva = l.relocDirRva;
            wantSize = l.relocDirSize;
        } else if (i == 12) {
            wantRva = l.iatDirRva;
            wantSize = l.iatDirSize;
        }
        if (rdU32(b, kDirs + 8 * static_cast<std::size_t>(i)) != wantRva ||
            rdU32(b, kDirs + 8 * static_cast<std::size_t>(i) + 4) != wantSize) {
            dirsOk = false;
        }
    }
    check(dirsOk, p + "data directories match layout");

    // Section table: names, sizes, RVAs, raw pointers, characteristics.
    bool secOk = true;
    for (std::size_t i = 0; i < l.sections.size(); ++i) {
        const pe64::SectionLayout& s = l.sections[i];
        const std::size_t e = kSecTable + 40 * i;
        if (e + 40 > b.size()) {
            secOk = false;
            break;
        }
        std::string tableName = s.name;
        if (tableName.size() > 8) tableName.resize(8);
        std::vector<uint8_t> nameBytes(8, 0);
        std::copy(tableName.begin(), tableName.end(), nameBytes.begin());
        if (!bytesAt(b, e, nameBytes) || rdU32(b, e + 8) != s.virtualSize ||
            rdU32(b, e + 12) != s.rva || rdU32(b, e + 16) != s.rawSize ||
            rdU32(b, e + 20) != s.rawOffset || rdU32(b, e + 24) != 0 ||
            rdU32(b, e + 28) != 0 || rdU16(b, e + 32) != 0 || rdU16(b, e + 34) != 0 ||
            rdU32(b, e + 36) != s.characteristics) {
            secOk = false;
        }
    }
    check(secOk, p + "section table entries match layout");
    const std::size_t tableEnd = kSecTable + 40 * l.sections.size();
    check(tableEnd <= l.sizeOfHeaders, p + "section table fits headers");
    if (tableEnd <= l.sizeOfHeaders) {
        check(allZero(b, tableEnd, l.sizeOfHeaders - tableEnd), p + "header padding is zero");
    }

    // Section geometry: alignment, ordering, no overlaps, raw data in file.
    bool geomOk = true;
    uint64_t prevVirtualEnd = l.sizeOfHeaders;
    uint64_t prevRawEnd = 0;
    for (const pe64::SectionLayout& s : l.sections) {
        if (s.virtualSize == 0 || s.rva % sa != 0) geomOk = false;
        if (s.rva < prevVirtualEnd) geomOk = false;
        prevVirtualEnd = static_cast<uint64_t>(s.rva) + s.virtualSize;
        if (s.rawSize % fa != 0) geomOk = false;
        if (s.rawSize == 0) {
            if (s.rawOffset != 0) geomOk = false;
        } else {
            if (s.rawOffset % fa != 0 || s.rawOffset < prevRawEnd ||
                s.rawOffset < l.sizeOfHeaders) {
                geomOk = false;
            }
            if (static_cast<uint64_t>(s.rawOffset) + s.rawSize > b.size()) geomOk = false;
            prevRawEnd = static_cast<uint64_t>(s.rawOffset) + s.rawSize;
        }
        if (s.rva + s.virtualSize > l.sizeOfImage) geomOk = false;
    }
    check(geomOk, p + "section alignment, ordering and bounds");
    check(prevVirtualEnd <= l.sizeOfImage, p + "sections end within SizeOfImage");
    check(l.sizeOfImage % sa == 0, p + "SizeOfImage is SectionAlignment aligned");
    check(l.sizeOfHeaders % fa == 0, p + "SizeOfHeaders is FileAlignment aligned");
    check(l.sizeOfHeaders <= sa, p + "headers fit before the first section");
}

// ---------------------------------------------------------------------------
// Free-helper tests
// ---------------------------------------------------------------------------

void testRelocBuilder() {
    check(pe64::buildBaseRelocSection({}).empty(), "reloc: empty input yields empty section");

    check(pe64::buildBaseRelocSection({0x2000}) ==
              hexBytes("00 20 00 00 0c 00 00 00 00 a0 00 00"),
          "reloc: single entry gets one ABSOLUTE padding entry");

    check(pe64::buildBaseRelocSection({0x3FF8, 0x3008, 0x1000, 0x2000, 0x3000, 0x2008}) ==
              hexBytes("00 10 00 00 0c 00 00 00 00 a0 00 00 "
                       "00 20 00 00 0c 00 00 00 00 a0 08 a0 "
                       "00 30 00 00 10 00 00 00 00 a0 08 a0 f8 af 00 00"),
          "reloc: unsorted input sorted into page blocks with padding");

    // 512 entries fill one 4 KiB page exactly: even count, no padding, 1032 bytes.
    std::vector<uint32_t> rvas;
    for (uint32_t i = 0; i < 512; ++i) rvas.push_back(0x4000 + 8 * i);
    {
        const auto bytes = pe64::buildBaseRelocSection(rvas);
        checkEq(bytes.size(), 8 + 512 * 2, "reloc: full page block size (no padding)");
        checkEq(rdU32(bytes, 0), 0x4000, "reloc: full page PageRVA");
        checkEq(rdU32(bytes, 4), 1032, "reloc: full page BlockSize");
        checkEq(rdU16(bytes, bytes.size() - 2), 0xAFF8,
                "reloc: full page last entry is DIR64 offset 0xFF8");
    }
    rvas.pop_back();  // 511 entries: odd count, one ABSOLUTE pad, still 1032 bytes
    {
        const auto bytes = pe64::buildBaseRelocSection(rvas);
        checkEq(bytes.size(), 1032, "reloc: 511 entries + pad occupy 1032 bytes");
        checkEq(rdU32(bytes, 4), 1032, "reloc: 511-entry BlockSize");
        checkEq(rdU16(bytes, 1028), 0xAFF0, "reloc: 511-entry last DIR64 is offset 0xFF0");
        checkEq(rdU16(bytes, 1030), 0x0000, "reloc: 511-entry block ends with ABSOLUTE");
    }

    check(pe64::buildBaseRelocSection({0xFFFFFFF8}) ==
              hexBytes("00 f0 ff ff 0c 00 00 00 f8 af 00 00"),
          "reloc: top of 32-bit RVA space (page 0xFFFFF000, offset 0xFF8)");

    checkInvalid([] { pe64::buildBaseRelocSection({0x1004}); }, "reloc: misaligned RVA",
                 "not 8-byte aligned");
    checkInvalid([] { pe64::buildBaseRelocSection({0xFFFFFFFC}); },
                 "reloc: misaligned RVA at top of space", "not 8-byte aligned");
    checkInvalid([] { pe64::buildBaseRelocSection({0x2000, 0x2000}); },
                 "reloc: duplicate RVA", "duplicate base relocation");
    checkInvalid([] { pe64::buildBaseRelocSection({0x3000, 0x2000, 0x3000}); },
                 "reloc: duplicate RVA in unsorted input", "duplicate base relocation");
    checkInvalid([] { pe64::buildBaseRelocSection({0x2008, 0x2000, 0x2010, 0x2008}); },
                 "reloc: duplicate after sorting", "duplicate base relocation");
}

void testRipRelative() {
    checkEq(static_cast<uint64_t>(pe64::ripRelativeDisplacement(0x1006, 0x3048)), 0x2042,
            "ripRelative: positive displacement");
    checkEq(static_cast<uint64_t>(static_cast<int64_t>(pe64::ripRelativeDisplacement(0x2006, 0x1000))),
            0xFFFFFFFFFFFFEFFAULL, "ripRelative: negative displacement");
    checkEq(static_cast<uint64_t>(pe64::ripRelativeDisplacement(0x2000, 0x2000)), 0,
            "ripRelative: zero displacement");
    check(pe64::ripRelativeDisplacement(0x1000, 0x80000FFF) == 0x7FFFFFFF,
          "ripRelative: INT32_MAX accepted");
    check(pe64::ripRelativeDisplacement(0x80001000, 0x1000) == std::numeric_limits<int32_t>::min(),
          "ripRelative: INT32_MIN accepted");
    checkInvalid([] { pe64::ripRelativeDisplacement(0x1000, 0x80001000); },
                 "ripRelative: above INT32_MAX rejected", "rel32");
    checkInvalid([] { pe64::ripRelativeDisplacement(0x80001001, 0x1000); },
                 "ripRelative: below INT32_MIN rejected", "rel32");
}

void testImportStub() {
    check(pe64::makeImportStub(0x1010, 0x2040) ==
              (std::array<uint8_t, 6>{0xFF, 0x25, 0x2A, 0x10, 0x00, 0x00}),
          "stub: positive rel32 (FF 25 rel32)");
    check(pe64::makeImportStub(0x2000, 0x1000) ==
              (std::array<uint8_t, 6>{0xFF, 0x25, 0xFA, 0xEF, 0xFF, 0xFF}),
          "stub: negative rel32");
    check(pe64::makeImportStub(0x1002, 0x1008) ==
              (std::array<uint8_t, 6>{0xFF, 0x25, 0x00, 0x00, 0x00, 0x00}),
          "stub: zero displacement (stubRva + 6 == iatRva)");

    checkInvalid([] { pe64::makeImportStub(0x1000, 0x1004); }, "stub: unaligned IAT RVA",
                 "not 8-byte aligned");
    checkInvalid([] { pe64::makeImportStub(0xFFFFFFFA, 0x1000); }, "stub: no room at top of RVA space",
                 "no room");
    checkInvalid([] { pe64::makeImportStub(0x1000, 0x90000000); }, "stub: rel32 too large",
                 "rel32");
    checkInvalid([] { pe64::makeImportStub(0x90000000, 0x1000); }, "stub: rel32 too negative",
                 "rel32");
    // Boundary displacements: the largest 8-aligned positive one and exactly
    // INT32_MIN (0x80000000) are accepted; INT32_MIN - 1 is rejected.
    check(pe64::makeImportStub(0x1000, 0x80001000) ==
              (std::array<uint8_t, 6>{0xFF, 0x25, 0xFA, 0xFF, 0xFF, 0x7F}),
          "stub: large positive displacement accepted");
    check(pe64::makeImportStub(0x80000FFA, 0x1000) ==
              (std::array<uint8_t, 6>{0xFF, 0x25, 0x00, 0x00, 0x00, 0x80}),
          "stub: INT32_MIN displacement accepted");
    checkInvalid([] { pe64::makeImportStub(0x80000FFB, 0x1000); },
                 "stub: displacement below INT32_MIN rejected", "rel32");
}

// plan() before adding relocations must yield the same section/IAT/entry RVAs
// as the final build; only the appended .reloc changes SizeOfImage/raw layout.
void testPlanStability() {
    pe64::Builder b(lowLevelOptions());
    auto text = b.addSection(".text", pe64::kTextCharacteristics, hexBytes("31 c0 c3"));
    auto data = b.addSection(".data", pe64::kDataCharacteristics, std::vector<uint8_t>(16, 0), 0x1000);
    b.setEntry(text, 0);
    const pe64::Layout before = b.plan();
    checkEq(before.sections.size(), 2, "plan: no generated .reloc before addReloc");
    checkEq(before.relocDirRva, 0, "plan: reloc dir RVA zero before addReloc");
    checkEq(before.relocDirSize, 0, "plan: reloc dir size zero before addReloc");
    checkEq(before.sizeOfImage, 0x3000, "plan: SizeOfImage before .reloc");
    checkEq(before.sectionRva(".text"), 0x1000, "plan: .text RVA before .reloc");
    checkEq(before.sectionRva(".data"), 0x2000, "plan: .data RVA before .reloc");
    checkEq(before.section(".data").virtualSize, 0x1000, "plan: .data virtual size");
    checkEq(before.section(".data").rawSize, 0x200, "plan: .data raw size");

    patchU64(b.sectionData(data), 0, before.preferredVa(before.sectionRva(".text")));
    patchU64(b.sectionData(data), 8, before.preferredVa(before.sectionRva(".data")));
    b.addRelocRva(before.sectionRva(".data") + 8);
    b.addReloc(data, 0);

    const pe64::Layout after = b.plan();
    checkEq(after.sections.size(), 3, "plan: .reloc appended by addReloc");
    checkEq(after.sectionRva(".text"), before.sectionRva(".text"),
            "plan: .text RVA stable across addReloc");
    checkEq(after.sectionRva(".data"), before.sectionRva(".data"),
            "plan: .data RVA stable across addReloc");
    checkEq(after.entryRva, before.entryRva, "plan: entry RVA stable across addReloc");
    checkEq(after.relocDirRva, 0x3000, "plan: reloc dir RVA after addReloc");
    checkEq(after.relocDirSize, 12, "plan: reloc dir size after addReloc");
    checkEq(after.sizeOfImage, 0x4000, "plan: SizeOfImage after .reloc");

    const pe64::Image img = b.build();
    check(img.bytes == buildRelocEven().bytes, "build: matches independent reloc_even fixture");
    checkEq(img.layout.relocDirRva, 0x3000, "build: final reloc dir RVA");
    check(b.build().bytes == img.bytes, "build: repeated build() is deterministic");
}

void testImportNormalization() {
    pe64::Builder b;
    auto text = b.addSection(".text", pe64::kTextCharacteristics, hexBytes("31 c0 c3"));
    b.setEntry(text, 0);

    b.addImports("KERNEL32.dll", {"ExitProcess", "WriteFile", "ExitProcess"});
    b.addImports("kernel32.DLL", {"WriteFile", "CloseHandle"});
    b.addImports("USER32.dll", {"MessageBoxW"});
    pe64::Layout l = b.plan();
    checkEq(l.imports.size(), 4, "imports: duplicate functions merged");
    const char* wantDll[4] = {"KERNEL32.dll", "KERNEL32.dll", "KERNEL32.dll", "USER32.dll"};
    const char* wantFn[4] = {"ExitProcess", "WriteFile", "CloseHandle", "MessageBoxW"};
    for (std::size_t i = 0; i < 4; ++i) {
        check(l.imports[i].library == wantDll[i] && l.imports[i].function == wantFn[i],
              "imports: normalized order " + std::to_string(i));
        check(l.imports[i].iatRva != 0 && l.imports[i].hintNameRva != 0,
              "imports: normalized slot RVAs are set " + std::to_string(i));
    }
    check(l.imports[0].iatRva + 8 == l.imports[1].iatRva &&
              l.imports[1].iatRva + 8 == l.imports[2].iatRva &&
              l.imports[3].iatRva == l.imports[2].iatRva + 16,
          "imports: IAT slots are contiguous with per-DLL terminators");

    b.setImports({{"ADVAPI32.dll", {"RegCloseKey", "RegCloseKey"}},
                  {"advapi32.dll", {"RegOpenKeyExW"}}});
    l = b.plan();
    checkEq(l.imports.size(), 2, "setImports: replaces and deduplicates");
    checkStr(l.imports[0].library, "ADVAPI32.dll", "setImports: first DLL spelling kept");
    checkStr(l.imports[0].function, "RegCloseKey", "setImports: first function");
    checkStr(l.imports[1].library, "ADVAPI32.dll", "setImports: case-variant DLL merged");
    checkStr(l.imports[1].function, "RegOpenKeyExW", "setImports: merged function appended");

    checkInvalid([&] { b.addImports("KERNEL32.dll", {std::string(1024, 'A')}); },
                 "imports: failed addImports throws", "too long");
    l = b.plan();
    checkEq(l.imports.size(), 2, "imports: failed addImports leaves state unchanged");

    b.addImports("KERNEL32.dll", {"ExitProcess"});
    l = b.plan();
    checkEq(l.imports.size(), 3, "imports: addImports after failure works");
    checkStr(l.imports[2].library, "KERNEL32.dll", "imports: new library appended");
    check(l.iatRva("ADVAPI32.dll", "RegOpenKeyExW") == l.imports[1].iatRva,
          "imports: Layout::iatRva finds case-insensitive DLL");
    check(l.iatRva("advapi32.DLL", "RegOpenKeyExW") == l.imports[1].iatRva,
          "imports: Layout::iatRva accepts case-variant query");
}

// ---------------------------------------------------------------------------
// Fixture checks
// ---------------------------------------------------------------------------

void testFixtures(const std::vector<Fixture>& fixtures) {
    // ---- minimal.exe -------------------------------------------------------
    {
        const pe64::Image& img = fixture(fixtures, "minimal.exe");
        const pe64::Layout& l = img.layout;
        checkLayoutSummary(img, "minimal.exe", 1, 0x200, 0x400, 0x2000, 0x1000, 0x1000, 0x200, 0,
                           0, 0x0023, 0x0100);
        checkSection(l, 0, ".text", pe64::kTextCharacteristics, 0x1000, 11, 0x200, 0x200,
                     "minimal.exe");
        checkDirs(img, "minimal.exe", 0, 0, 0, 0, 0, 0);
        check(l.imports.empty(), "minimal.exe: no imports");
        check(bytesAt(img.bytes, 0x200, hexBytes("48 83 ec 28 31 c0 48 83 c4 28 c3")),
              "minimal.exe: .text bytes");
        check(allZero(img.bytes, 0x200 + 11, 0x200 - 11), "minimal.exe: .text raw padding is zero");
        checkEq(rdU64(img.bytes, kOpt + 24), 0x140000000ULL, "minimal.exe: ImageBase");
        checkEq(l.imageBase, 0x140000000ULL, "minimal.exe: layout ImageBase");
        checkEq(l.preferredVa(0x1000), 0x140001000ULL, "minimal.exe: preferredVa(0x1000)");
        checkEq(l.preferredVa(l.sectionRva(".text") + 0), 0x140001000ULL,
                "minimal.exe: preferredVa of .text entry");
    }
    // ---- imports_single.exe ------------------------------------------------
    {
        const pe64::Image& img = fixture(fixtures, "imports_single.exe");
        const pe64::Layout& l = img.layout;
        checkLayoutSummary(img, "imports_single.exe", 3, 0x200, 0x800, 0x4000, 0x1000, 0x1000,
                           0x200, 0x400, 0, 0x0023, 0x0100);
        checkSection(l, 0, ".text", pe64::kTextCharacteristics, 0x1000, 32, 0x200, 0x200,
                     "imports_single.exe");
        checkSection(l, 1, ".rdata", pe64::kRdataCharacteristics, 0x2000, 14, 0x200, 0x400,
                     "imports_single.exe");
        checkSection(l, 2, ".idata", pe64::kIdataCharacteristics, 0x3000, 0x9E, 0x200, 0x600,
                     "imports_single.exe");
        checkDirs(img, "imports_single.exe", 0x3000, 0x28, 0x3048, 0x20, 0, 0);
        checkEq(l.imports.size(), 3, "imports_single.exe: deduplicated import count");
        checkImportSlot(l, 0, "KERNEL32.dll", "ExitProcess", 0x3048, 0x3068, "imports_single.exe");
        checkImportSlot(l, 1, "KERNEL32.dll", "WriteFile", 0x3050, 0x3076, "imports_single.exe");
        checkImportSlot(l, 2, "KERNEL32.dll", "GetStdHandle", 0x3058, 0x3082, "imports_single.exe");
        check(l.iatRva("kernel32.DLL", "ExitProcess") == 0x3048,
              "imports_single.exe: Layout::iatRva case-insensitive");
        check(l.importStub(0x1000, "KERNEL32.dll", "ExitProcess") ==
                  pe64::makeImportStub(0x1000, 0x3048),
              "imports_single.exe: Layout::importStub matches free helper");

        // Patched stubs at .text+0 and .text+8.
        const auto singleStub0 = pe64::makeImportStub(0x1000, 0x3048);
        const auto singleStub1 = pe64::makeImportStub(0x1008, 0x3050);
        check(bytesAt(img.bytes, 0x200, std::vector<uint8_t>(singleStub0.begin(), singleStub0.end())),
              "imports_single.exe: ExitProcess stub bytes");
        check(bytesAt(img.bytes, 0x208, std::vector<uint8_t>(singleStub1.begin(), singleStub1.end())),
              "imports_single.exe: WriteFile stub bytes");
        check(bytesAt(img.bytes, 0x210, hexBytes("31 c0 c3")), "imports_single.exe: trailing code");
        check(bytesAt(img.bytes, 0x400,
                      hexBytes("48 65 6c 6c 6f 2c 20 50 45 36 34 21 0a 00")),
              "imports_single.exe: .rdata bytes");
        check(allZero(img.bytes, 0x400 + 14, 0x200 - 14), "imports_single.exe: .rdata padding");

        // Import directory table: one descriptor + zero terminator.
        const std::size_t idata = 0x600;
        checkEq(rdU32(img.bytes, idata + 0), 0x3028, "imports_single.exe: IDT OriginalFirstThunk");
        checkEq(rdU32(img.bytes, idata + 4), 0, "imports_single.exe: IDT TimeDateStamp");
        checkEq(rdU32(img.bytes, idata + 8), 0, "imports_single.exe: IDT ForwarderChain");
        checkEq(rdU32(img.bytes, idata + 12), 0x3091, "imports_single.exe: IDT Name RVA");
        checkEq(rdU32(img.bytes, idata + 16), 0x3048, "imports_single.exe: IDT FirstThunk RVA");
        check(allZero(img.bytes, idata + 20, 20), "imports_single.exe: IDT null terminator");
        // ILT at 0x3028 and IAT at 0x3048: three hint/name RVAs + terminator.
        const uint64_t thunks[4] = {0x3068, 0x3076, 0x3082, 0};
        for (std::size_t i = 0; i < 4; ++i) {
            checkEq(rdU64(img.bytes, idata + 0x28 + 8 * i), thunks[i],
                    "imports_single.exe: ILT thunk " + std::to_string(i));
            checkEq(rdU64(img.bytes, idata + 0x48 + 8 * i), thunks[i],
                    "imports_single.exe: IAT thunk " + std::to_string(i));
        }
        check(bytesAt(img.bytes, idata + 0x68, hexBytes("00 00 45 78 69 74 50 72 6f 63 65 73 73 00")),
              "imports_single.exe: hint/name ExitProcess");
        check(bytesAt(img.bytes, idata + 0x76, hexBytes("00 00 57 72 69 74 65 46 69 6c 65 00")),
              "imports_single.exe: hint/name WriteFile");
        check(bytesAt(img.bytes, idata + 0x82,
                      hexBytes("00 00 47 65 74 53 74 64 48 61 6e 64 6c 65 00")),
              "imports_single.exe: hint/name GetStdHandle");
        check(bytesAt(img.bytes, idata + 0x91, ascii("KERNEL32.dll")),
              "imports_single.exe: DLL name string");
        check(allZero(img.bytes, idata + 0x9E, 0x200 - 0x9E), "imports_single.exe: .idata padding");
    }
    // ---- imports_multi.exe -------------------------------------------------
    {
        const pe64::Image& img = fixture(fixtures, "imports_multi.exe");
        const pe64::Layout& l = img.layout;
        checkLayoutSummary(img, "imports_multi.exe", 3, 0x200, 0x800, 0x4000, 0x1000, 0x1000,
                           0x200, 0x400, 0, 0x0023, 0x0100);
        checkSection(l, 0, ".text", pe64::kTextCharacteristics, 0x1000, 32, 0x200, 0x200,
                     "imports_multi.exe");
        checkSection(l, 1, ".data", pe64::kDataCharacteristics, 0x2000, 16, 0x200, 0x400,
                     "imports_multi.exe");
        checkSection(l, 2, ".idata", pe64::kIdataCharacteristics, 0x3000, 0x179, 0x200, 0x600,
                     "imports_multi.exe");
        checkDirs(img, "imports_multi.exe", 0x3000, 0x50, 0x30A0, 0x50, 0, 0);
        checkEq(l.imports.size(), 7, "imports_multi.exe: import count");
        checkImportSlot(l, 0, "KERNEL32.dll", "ExitProcess", 0x30A0, 0x30F0, "imports_multi.exe");
        checkImportSlot(l, 1, "KERNEL32.dll", "GetStdHandle", 0x30A8, 0x30FE, "imports_multi.exe");
        checkImportSlot(l, 2, "KERNEL32.dll", "WriteFile", 0x30B0, 0x310E, "imports_multi.exe");
        checkImportSlot(l, 3, "KERNEL32.dll", "CloseHandle", 0x30B8, 0x311A, "imports_multi.exe");
        checkImportSlot(l, 4, "USER32.dll", "MessageBoxW", 0x30C8, 0x3128, "imports_multi.exe");
        checkImportSlot(l, 5, "ADVAPI32.dll", "RegCloseKey", 0x30D8, 0x3136, "imports_multi.exe");
        checkImportSlot(l, 6, "ADVAPI32.dll", "RegOpenKeyExW", 0x30E0, 0x3144, "imports_multi.exe");
        checkEq(l.imports[6].iatRva, 0x30E0, "imports_multi.exe: seventh IAT slot RVA");

        check(bytesAt(img.bytes, 0x400, patternBytes(16, 1, 0)), "imports_multi.exe: .data bytes");
        check(allZero(img.bytes, 0x410, 0x200 - 16), "imports_multi.exe: .data padding");
        const std::size_t idata = 0x600;
        checkEq(rdU32(img.bytes, idata + 0 * 20 + 0), 0x3050, "imports_multi.exe: IDT[0] ILT");
        checkEq(rdU32(img.bytes, idata + 0 * 20 + 12), 0x3154, "imports_multi.exe: IDT[0] Name");
        checkEq(rdU32(img.bytes, idata + 0 * 20 + 16), 0x30A0, "imports_multi.exe: IDT[0] IAT");
        checkEq(rdU32(img.bytes, idata + 1 * 20 + 0), 0x3078, "imports_multi.exe: IDT[1] ILT");
        checkEq(rdU32(img.bytes, idata + 1 * 20 + 12), 0x3161, "imports_multi.exe: IDT[1] Name");
        checkEq(rdU32(img.bytes, idata + 1 * 20 + 16), 0x30C8, "imports_multi.exe: IDT[1] IAT");
        checkEq(rdU32(img.bytes, idata + 2 * 20 + 0), 0x3088, "imports_multi.exe: IDT[2] ILT");
        checkEq(rdU32(img.bytes, idata + 2 * 20 + 12), 0x316C, "imports_multi.exe: IDT[2] Name");
        checkEq(rdU32(img.bytes, idata + 2 * 20 + 16), 0x30D8, "imports_multi.exe: IDT[2] IAT");
        check(allZero(img.bytes, idata + 60, 20), "imports_multi.exe: IDT terminator");
        const uint64_t kernelIlt[5] = {0x30F0, 0x30FE, 0x310E, 0x311A, 0};
        const uint64_t kernelIat[5] = {0x30F0, 0x30FE, 0x310E, 0x311A, 0};
        for (std::size_t i = 0; i < 5; ++i) {
            checkEq(rdU64(img.bytes, idata + 0x50 + 8 * i), kernelIlt[i],
                    "imports_multi.exe: KERNEL32 ILT " + std::to_string(i));
            checkEq(rdU64(img.bytes, idata + 0xA0 + 8 * i), kernelIat[i],
                    "imports_multi.exe: KERNEL32 IAT " + std::to_string(i));
        }
        checkEq(rdU64(img.bytes, idata + 0xC8), 0x3128, "imports_multi.exe: USER32 IAT slot");
        checkEq(rdU64(img.bytes, idata + 0xD8), 0x3136, "imports_multi.exe: ADVAPI32 IAT slot 0");
        checkEq(rdU64(img.bytes, idata + 0xE0), 0x3144, "imports_multi.exe: ADVAPI32 IAT slot 1");
        checkEq(rdU64(img.bytes, idata + 0xE8), 0, "imports_multi.exe: ADVAPI32 IAT terminator");
        check(bytesAt(img.bytes, idata + 0x154, ascii("KERNEL32.dll")),
              "imports_multi.exe: KERNEL32.dll name");
        check(bytesAt(img.bytes, idata + 0x161, ascii("USER32.dll")),
              "imports_multi.exe: USER32.dll name");
        check(bytesAt(img.bytes, idata + 0x16C, ascii("ADVAPI32.dll")),
              "imports_multi.exe: ADVAPI32.dll name");
        check(allZero(img.bytes, idata + 0x179, 0x200 - 0x179),
              "imports_multi.exe: .idata padding");
        // Stubs: at text+0, +8, +16, +24.
        const struct {
            std::size_t off;
            uint32_t iat;
        } stubs[4] = {{0, 0x30A0}, {8, 0x30C8}, {16, 0x30B8}, {24, 0x30D8}};
        for (const auto& st : stubs) {
            const auto expected = pe64::makeImportStub(0x1000 + static_cast<uint32_t>(st.off), st.iat);
            check(bytesAt(img.bytes, 0x200 + st.off,
                          std::vector<uint8_t>(expected.begin(), expected.end())),
                  "imports_multi.exe: stub at .text+" + std::to_string(st.off));
        }
    }
    // ---- reloc_basic.exe ---------------------------------------------------
    {
        const pe64::Image& img = fixture(fixtures, "reloc_basic.exe");
        const pe64::Layout& l = img.layout;
        checkLayoutSummary(img, "reloc_basic.exe", 6, 0x400, 0xE00, 0x8000, 0x1000, 0x1000, 0x200,
                           0x800, 0x1234, 0x0022, 0x0160);
        checkSection(l, 0, ".text", pe64::kTextCharacteristics, 0x1000, 32, 0x200, 0x400,
                     "reloc_basic.exe");
        checkSection(l, 1, ".rdata", pe64::kRdataCharacteristics, 0x2000, 24, 0x200, 0x600,
                     "reloc_basic.exe");
        checkSection(l, 2, ".data", pe64::kDataCharacteristics, 0x3000, 32, 0x200, 0x800,
                     "reloc_basic.exe");
        checkSection(l, 3, ".bss", pe64::kBssCharacteristics, 0x4000, 0x1234, 0, 0,
                     "reloc_basic.exe");
        checkSection(l, 4, ".idata", pe64::kIdataCharacteristics, 0x6000, 0x7F, 0x200, 0xA00,
                     "reloc_basic.exe");
        checkSection(l, 5, ".reloc", pe64::kRelocCharacteristics, 0x7000, 0x1C, 0x200, 0xC00,
                     "reloc_basic.exe");
        checkDirs(img, "reloc_basic.exe", 0x6000, 0x28, 0x6040, 0x18, 0x7000, 0x1C);
        checkEq(l.imports.size(), 2, "reloc_basic.exe: import count");
        checkImportSlot(l, 0, "KERNEL32.dll", "ExitProcess", 0x6040, 0x6058, "reloc_basic.exe");
        checkImportSlot(l, 1, "KERNEL32.dll", "WriteFile", 0x6048, 0x6066, "reloc_basic.exe");

        checkEq(rdU64(img.bytes, 0x600), 0x140002008ULL,
                "reloc_basic.exe: .rdata pointer (preferred VA) -> string");
        check(bytesAt(img.bytes, 0x608, hexBytes("68 69 20 66 72 6f 6d 20 72 64 61 74 61 0a 00")),
              "reloc_basic.exe: .rdata string");
        checkEq(rdU64(img.bytes, 0x800), 0x140001008ULL,
                "reloc_basic.exe: .data pointer (preferred VA) -> code");
        checkEq(rdU64(img.bytes, 0x808), 0x140002008ULL,
                "reloc_basic.exe: .data pointer (preferred VA) -> string");
        checkEq(rdU64(img.bytes, 0x810), 0x140004000ULL,
                "reloc_basic.exe: .data pointer (preferred VA) -> .bss");
        checkEq(rdU64(img.bytes, 0x818), 0x1122334455667788ULL,
                "reloc_basic.exe: .data plain constant");
        check(bytesAt(img.bytes, 0xC00,
                      hexBytes("00 20 00 00 0c 00 00 00 00 a0 00 00 "
                               "00 30 00 00 10 00 00 00 00 a0 08 a0 10 a0 00 00")),
              "reloc_basic.exe: .reloc block bytes (odd blocks padded)");
        check(allZero(img.bytes, 0xC00 + 0x1C, 0x200 - 0x1C), "reloc_basic.exe: .reloc padding");
        check(allZero(img.bytes, 0x820, 0x200 - 32), "reloc_basic.exe: .data padding");

        const auto s1 = pe64::makeImportStub(0x1000, 0x6040);
        const auto s2 = pe64::makeImportStub(0x1010, 0x6048);
        check(bytesAt(img.bytes, 0x400, std::vector<uint8_t>(s1.begin(), s1.end())),
              "reloc_basic.exe: ExitProcess stub");
        check(bytesAt(img.bytes, 0x410, std::vector<uint8_t>(s2.begin(), s2.end())),
              "reloc_basic.exe: WriteFile stub");
        check(bytesAt(img.bytes, 0x408, hexBytes("b8 2a 00 00 00 c3")),
              "reloc_basic.exe: mov eax, 42; ret");
    }
    // ---- reloc_even.exe ----------------------------------------------------
    {
        const pe64::Image& img = fixture(fixtures, "reloc_even.exe");
        const pe64::Layout& l = img.layout;
        checkLayoutSummary(img, "reloc_even.exe", 3, 0x200, 0x800, 0x4000, 0x1000, 0x1000, 0x200,
                           0x400, 0, 0x0022, 0x0160);
        checkSection(l, 0, ".text", pe64::kTextCharacteristics, 0x1000, 3, 0x200, 0x200,
                     "reloc_even.exe");
        checkSection(l, 1, ".data", pe64::kDataCharacteristics, 0x2000, 0x1000, 0x200, 0x400,
                     "reloc_even.exe");
        checkSection(l, 2, ".reloc", pe64::kRelocCharacteristics, 0x3000, 12, 0x200, 0x600,
                     "reloc_even.exe");
        checkDirs(img, "reloc_even.exe", 0, 0, 0, 0, 0x3000, 12);
        check(l.imports.empty(), "reloc_even.exe: no imports");
        checkEq(rdU64(img.bytes, 0x400), 0x140001000ULL,
                "reloc_even.exe: .data pointer (preferred VA) -> .text");
        checkEq(rdU64(img.bytes, 0x408), 0x140002000ULL,
                "reloc_even.exe: .data pointer (preferred VA) -> .data");
        checkEq(l.preferredVa(l.sectionRva(".text")), 0x140001000ULL,
                "reloc_even.exe: preferredVa(.text)");
        check(bytesAt(img.bytes, 0x600, hexBytes("00 20 00 00 0c 00 00 00 00 a0 08 a0")),
              "reloc_even.exe: .reloc block bytes (even block, no padding)");
        check(allZero(img.bytes, 0x60C, 0x200 - 12), "reloc_even.exe: .reloc padding");
        check(allZero(img.bytes, 0x410, 0x200 - 16), "reloc_even.exe: .data raw padding");
    }
    // ---- options_custom.exe ------------------------------------------------
    {
        const pe64::Image& img = fixture(fixtures, "options_custom.exe");
        const pe64::Layout& l = img.layout;
        const std::vector<uint8_t>& b = img.bytes;
        checkLayoutSummary(img, "options_custom.exe", 4, 0x400, 0x1400, 0xA000, 0x2000, 0x2000,
                           0x400, 0xC00, 0, 0x0022, 0x0140);
        checkSection(l, 0, ".text", pe64::kTextCharacteristics, 0x2000, 300, 0x400, 0x400,
                     "options_custom.exe");
        checkSection(l, 1, ".data", pe64::kDataCharacteristics, 0x4000, 8, 0x400, 0x800,
                     "options_custom.exe");
        checkSection(l, 2, ".idata", pe64::kIdataCharacteristics, 0x6000, 0x63, 0x400, 0xC00,
                     "options_custom.exe");
        checkSection(l, 3, ".reloc", pe64::kRelocCharacteristics, 0x8000, 12, 0x400, 0x1000,
                     "options_custom.exe");
        checkDirs(img, "options_custom.exe", 0x6000, 0x28, 0x6038, 0x10, 0x8000, 12);
        checkEq(l.imports.size(), 1, "options_custom.exe: import count");
        checkImportSlot(l, 0, "KERNEL32.dll", "ExitProcess", 0x6038, 0x6048, "options_custom.exe");

        checkEq(rdU64(b, kOpt + 24), 0x180000000ULL, "options_custom.exe: ImageBase header");
        checkEq(rdU32(b, kOpt + 32), 0x2000, "options_custom.exe: SectionAlignment header");
        checkEq(rdU32(b, kOpt + 36), 0x400, "options_custom.exe: FileAlignment header");
        checkEq(rdU16(b, kOpt + 40), 10, "options_custom.exe: OS major");
        checkEq(rdU16(b, kOpt + 42), 0, "options_custom.exe: OS minor");
        checkEq(rdU16(b, kOpt + 44), 2, "options_custom.exe: image major");
        checkEq(rdU16(b, kOpt + 46), 3, "options_custom.exe: image minor");
        checkEq(rdU16(b, kOpt + 48), 6, "options_custom.exe: subsystem major");
        checkEq(rdU16(b, kOpt + 50), 1, "options_custom.exe: subsystem minor");
        checkEq(rdU8(b, kOpt + 2), 2, "options_custom.exe: linker major");
        checkEq(rdU8(b, kOpt + 3), 7, "options_custom.exe: linker minor");
        checkEq(rdU16(b, kOpt + 68), 2, "options_custom.exe: GUI subsystem");
        checkEq(rdU16(b, kOpt + 70), 0x0140, "options_custom.exe: DllCharacteristics header");
        checkEq(rdU64(b, kOpt + 72), 0x200000, "options_custom.exe: stack reserve");
        checkEq(rdU64(b, kOpt + 80), 0x2000, "options_custom.exe: stack commit");
        checkEq(rdU64(b, kOpt + 88), 0x300000, "options_custom.exe: heap reserve");
        checkEq(rdU64(b, kOpt + 96), 0x4000, "options_custom.exe: heap commit");

        check(bytesAt(b, 0x400, patternBytes(300, 7, 3)), "options_custom.exe: .text bytes");
        check(allZero(b, 0x400 + 300, 0x400 - 300), "options_custom.exe: .text raw padding");
        checkEq(rdU64(b, 0x800), 0x180002000ULL,
                "options_custom.exe: .data pointer (preferred VA) -> .text");
        checkEq(l.imageBase, 0x180000000ULL, "options_custom.exe: layout ImageBase");
        checkEq(l.preferredVa(0x2000), 0x180002000ULL, "options_custom.exe: preferredVa(0x2000)");
        check(bytesAt(b, 0x1000, hexBytes("00 40 00 00 0c 00 00 00 00 a0 00 00")),
              "options_custom.exe: .reloc block bytes");
    }
    // ---- default_resources.exe --------------------------------------------
    {
        const pe64::Image& img = fixture(fixtures, "default_resources.exe");
        const pe64::Layout& l = img.layout;
        const std::vector<uint8_t>& b = img.bytes;
        checkLayoutSummary(img, "default_resources.exe", 2, 0x200, 0xE00, 0x3000, 0x1000,
                           0x1000, 0x200, 0xA00, 0, 0x0023, 0x0100);
        checkSection(l, 0, ".text", pe64::kTextCharacteristics, 0x1000, 11, 0x200, 0x200,
                     "default_resources.exe");
        checkSection(l, 1, ".rsrc", pe64::kRsrcCharacteristics, 0x2000, 0x853, 0xA00, 0x400,
                     "default_resources.exe");
        checkDirs(img, "default_resources.exe", 0, 0, 0, 0, 0, 0);
        checkEq(l.resourceDirRva, 0x2000, "default_resources.exe: resource directory RVA");
        checkEq(l.resourceDirSize, 0x853, "default_resources.exe: resource directory size");
        check(l.imports.empty(), "default_resources.exe: no imports");
        check(l.checksum != 0, "default_resources.exe: CheckSum computed");
        checkEq(rdU32(b, kOpt + 64), l.checksum, "default_resources.exe: CheckSum field");
        checkEq(pe64::computePeChecksum(b), l.checksum,
                "default_resources.exe: computePeChecksum matches stored CheckSum");

        check(bytesAt(b, 0x200, hexBytes("48 83 ec 28 31 c0 48 83 c4 28 c3")),
              "default_resources.exe: .text bytes");
        check(allZero(b, 0x200 + 11, 0x200 - 11), "default_resources.exe: .text padding");
        // .rsrc content equals the standalone helper output at the same RVA.
        const std::vector<uint8_t> expectedRsrc =
            pe64::buildDefaultResourceSection(0x2000, pe64::Options{});
        checkEq(expectedRsrc.size(), 0x853, "default_resources.exe: helper resource length");
        check(std::equal(expectedRsrc.begin(), expectedRsrc.end(), b.begin() + 0x400),
              "default_resources.exe: .rsrc bytes match buildDefaultResourceSection");
        // Resource tree: root (2 id entries) -> type dirs -> id dirs -> data.
        checkEq(rdU32(b, 0x400 + 0), 0, "default_resources.exe: root Characteristics");
        checkEq(rdU32(b, 0x400 + 4), 0, "default_resources.exe: root TimeDateStamp");
        checkEq(rdU16(b, 0x400 + 12), 0, "default_resources.exe: root named entries");
        checkEq(rdU16(b, 0x400 + 14), 2, "default_resources.exe: root id entries");
        checkEq(rdU32(b, 0x400 + 16 + 0), 16, "default_resources.exe: RT_VERSION type");
        checkEq(rdU32(b, 0x400 + 16 + 4), 0x80000020u, "default_resources.exe: type dir 0 offset");
        checkEq(rdU32(b, 0x400 + 16 + 8), 24, "default_resources.exe: RT_MANIFEST type");
        checkEq(rdU32(b, 0x400 + 16 + 12), 0x80000038u, "default_resources.exe: type dir 1 offset");
        checkEq(rdU32(b, 0x400 + 0x80 + 8), 1200, "default_resources.exe: version data codepage");
        checkEq(rdU32(b, 0x400 + 0x90 + 8), 65001, "default_resources.exe: manifest data codepage");
        // VS_VERSION_INFO header and VS_FIXEDFILEINFO (1.0.0.0).
        checkEq(rdU16(b, 0x400 + 0xA0), 0x274, "default_resources.exe: VS_VERSION_INFO wLength");
        checkEq(rdU16(b, 0x400 + 0xA2), 0x34, "default_resources.exe: VS_VERSION_INFO wValueLength");
        checkEq(rdU16(b, 0x400 + 0xA4), 0, "default_resources.exe: VS_VERSION_INFO wType");
        check(bytesAt(b, 0x400 + 0xC8, hexBytes("bd 04 ef fe")),
              "default_resources.exe: VS_FIXEDFILEINFO signature");
        checkEq(rdU32(b, 0x400 + 0xC8 + 8), 0x00010000u, "default_resources.exe: FileVersionMS");
        checkEq(rdU32(b, 0x400 + 0xC8 + 12), 0, "default_resources.exe: FileVersionLS");
        checkEq(rdU32(b, 0x400 + 0xC8 + 16), 0x00010000u, "default_resources.exe: ProductVersionMS");
        checkEq(rdU32(b, 0x400 + 0xC8 + 32), 0x00040004u, "default_resources.exe: dwFileOS");
        checkEq(rdU32(b, 0x400 + 0xC8 + 36), 1, "default_resources.exe: dwFileType VFT_APP");
        // Manifest bytes.
        check(bytesAt(b, 0x400 + 0x314, ascii("<?xml version=\"1.0\" encoding=\"UTF-8\"")),
              "default_resources.exe: manifest XML prolog");
        check(bytesAt(b, 0x400 + 0x853 - 12, ascii("</assembly>\n")),
              "default_resources.exe: manifest XML closing tag");
        check(allZero(b, 0x400 + 0x853, 0xA00 - 0x853), "default_resources.exe: .rsrc padding");
    }
    // ---- resources_custom.exe ---------------------------------------------
    {
        const pe64::Image& img = fixture(fixtures, "resources_custom.exe");
        const pe64::Layout& l = img.layout;
        const std::vector<uint8_t>& b = img.bytes;
        checkLayoutSummary(img, "resources_custom.exe", 5, 0x400, 0x1600, 0x6000, 0x1000,
                           0x1000, 0x200, 0x1000, 0, 0x0022, 0x0160);
        checkSection(l, 0, ".text", pe64::kTextCharacteristics, 0x1000, 32, 0x200, 0x400,
                     "resources_custom.exe");
        checkSection(l, 1, ".data", pe64::kDataCharacteristics, 0x2000, 16, 0x200, 0x600,
                     "resources_custom.exe");
        checkSection(l, 2, ".idata", pe64::kIdataCharacteristics, 0x3000, 0x63, 0x200, 0x800,
                     "resources_custom.exe");
        checkSection(l, 3, ".rsrc", pe64::kRsrcCharacteristics, 0x4000, 0x853, 0xA00, 0xA00,
                     "resources_custom.exe");
        checkSection(l, 4, ".reloc", pe64::kRelocCharacteristics, 0x5000, 0xC, 0x200, 0x1400,
                     "resources_custom.exe");
        checkDirs(img, "resources_custom.exe", 0x3000, 0x28, 0x3038, 0x10, 0x5000, 0xC);
        checkEq(l.resourceDirRva, 0x4000, "resources_custom.exe: resource directory RVA");
        checkEq(l.resourceDirSize, 0x853, "resources_custom.exe: resource directory size");
        checkEq(l.imports.size(), 1, "resources_custom.exe: import count");
        checkImportSlot(l, 0, "KERNEL32.dll", "ExitProcess", 0x3038, 0x3048,
                        "resources_custom.exe");
        check(l.checksum != 0, "resources_custom.exe: CheckSum computed");
        checkEq(rdU32(b, kOpt + 64), l.checksum, "resources_custom.exe: CheckSum field");
        checkEq(pe64::computePeChecksum(b), l.checksum,
                "resources_custom.exe: computePeChecksum matches");
        const auto stub = pe64::makeImportStub(0x1000, 0x3038);
        check(bytesAt(b, 0x400, std::vector<uint8_t>(stub.begin(), stub.end())),
              "resources_custom.exe: ExitProcess stub");
        check(bytesAt(b, 0x406, hexBytes("90 90 b8 2a 00 00 00 c3")),
              "resources_custom.exe: code after stub");
        check(allZero(b, 0x400 + 14, 0x200 - 14), "resources_custom.exe: .text padding");
        checkEq(rdU64(b, 0x600), 0x140001000ULL,
                "resources_custom.exe: .data preferred VA pointer");
        check(allZero(b, 0x608, 0x200 - 8), "resources_custom.exe: .data padding");
        check(bytesAt(b, 0x1400, hexBytes("00 20 00 00 0c 00 00 00 00 a0")),
              "resources_custom.exe: .reloc block bytes");
        check(allZero(b, 0x1400 + 0xC, 0x200 - 0xC), "resources_custom.exe: .reloc padding");
        // VS_FIXEDFILEINFO 2.3.4.5 at .rsrc+0xC8.
        checkEq(rdU32(b, 0xA00 + 0xC8 + 8), 0x00020003u, "resources_custom.exe: FileVersionMS");
        checkEq(rdU32(b, 0xA00 + 0xC8 + 12), 0x00040005u, "resources_custom.exe: FileVersionLS");
        checkEq(rdU32(b, 0xA00 + 0xC8 + 16), 0x00020003u, "resources_custom.exe: ProductVersionMS");
        checkEq(rdU32(b, 0xA00 + 0xC8 + 20), 0x00040005u, "resources_custom.exe: ProductVersionLS");
        // FileVersion / ProductVersion UTF-16 strings "2.3.4.5" (with NUL).
        const auto utf16 = [](std::string_view s) {
            std::vector<uint8_t> out;
            for (char c : s) {
                out.push_back(static_cast<uint8_t>(c));
                out.push_back(0);
            }
            out.push_back(0);
            out.push_back(0);
            return out;
        };
        const std::vector<uint8_t> verStr = utf16("2.3.4.5");
        check(std::search(b.begin() + 0xA00, b.begin() + 0xA00 + 0x853, verStr.begin(),
                          verStr.end()) != b.begin() + 0xA00 + 0x853,
              "resources_custom.exe: FileVersion string 2.3.4.5 present");
        const std::vector<uint8_t> manVer = ascii("version=\"2.3.4.5\"");
        check(std::search(b.begin() + 0xA00, b.begin() + 0xA00 + 0x853, manVer.begin(),
                          manVer.end()) != b.begin() + 0xA00 + 0x853,
              "resources_custom.exe: manifest assemblyIdentity version 2.3.4.5");
    }
    // ---- no_resources.exe -------------------------------------------------
    {
        const pe64::Image& img = fixture(fixtures, "no_resources.exe");
        const pe64::Layout& l = img.layout;
        const std::vector<uint8_t>& b = img.bytes;
        checkLayoutSummary(img, "no_resources.exe", 1, 0x200, 0x400, 0x2000, 0x1000, 0x1000,
                           0x200, 0, 0, 0x0023, 0x0100);
        checkSection(l, 0, ".text", pe64::kTextCharacteristics, 0x1000, 11, 0x200, 0x200,
                     "no_resources.exe");
        checkDirs(img, "no_resources.exe", 0, 0, 0, 0, 0, 0);
        checkEq(l.resourceDirRva, 0, "no_resources.exe: resource directory RVA is zero");
        checkEq(l.resourceDirSize, 0, "no_resources.exe: resource directory size is zero");
        checkEq(l.checksum, 0, "no_resources.exe: layout checksum zero when disabled");
        checkEq(rdU32(b, kOpt + 64), 0, "no_resources.exe: CheckSum field zero when disabled");
        checkEq(pe64::computePeChecksum(b), rawPeChecksum(b),
                "no_resources.exe: computePeChecksum agrees with independent sum");
        check(pe64::computePeChecksum(b) != 0,
              "no_resources.exe: checksum disabled, not an invalid image");
        check(bytesAt(b, 0x200, hexBytes("48 83 ec 28 31 c0 48 83 c4 28 c3")),
              "no_resources.exe: .text bytes");
    }
    // ---- resources_no_checksum.exe ----------------------------------------
    {
        const pe64::Image& img = fixture(fixtures, "resources_no_checksum.exe");
        const pe64::Layout& l = img.layout;
        const std::vector<uint8_t>& b = img.bytes;
        checkLayoutSummary(img, "resources_no_checksum.exe", 2, 0x200, 0xE00, 0x3000, 0x1000,
                           0x1000, 0x200, 0xA00, 0, 0x0023, 0x0100);
        checkSection(l, 0, ".text", pe64::kTextCharacteristics, 0x1000, 11, 0x200, 0x200,
                     "resources_no_checksum.exe");
        checkSection(l, 1, ".rsrc", pe64::kRsrcCharacteristics, 0x2000, 0x853, 0xA00, 0x400,
                     "resources_no_checksum.exe");
        checkDirs(img, "resources_no_checksum.exe", 0, 0, 0, 0, 0, 0);
        checkEq(l.resourceDirRva, 0x2000,
                "resources_no_checksum.exe: resource directory RVA");
        checkEq(l.resourceDirSize, 0x853, "resources_no_checksum.exe: resource directory size");
        checkEq(l.checksum, 0, "resources_no_checksum.exe: layout checksum zero");
        checkEq(rdU32(b, kOpt + 64), 0, "resources_no_checksum.exe: CheckSum field zero");
        checkEq(pe64::computePeChecksum(b), rawPeChecksum(b),
                "resources_no_checksum.exe: computePeChecksum agrees with independent sum");
        // Same generated .rsrc bytes as default_resources.exe (same options).
        const pe64::Image& full = fixture(fixtures, "default_resources.exe");
        check(std::equal(b.begin() + 0x400, b.begin() + 0x400 + 0x853, full.bytes.begin() + 0x400),
              "resources_no_checksum.exe: .rsrc identical to default_resources.exe");
    }
}

// ---------------------------------------------------------------------------
// Metadata helpers: CheckSum, default .rsrc, option defaults / interactions
// ---------------------------------------------------------------------------

void testMetadata() {
    // --- Option defaults ---
    const pe64::Options def;
    check(def.computeChecksum, "metadata: computeChecksum defaults true");
    check(def.addDefaultResources, "metadata: addDefaultResources defaults true");
    checkEq(def.versionMajor, 1, "metadata: default versionMajor");
    checkEq(def.versionMinor, 0, "metadata: default versionMinor");
    checkEq(def.versionPatch, 0, "metadata: default versionPatch");
    checkEq(def.versionBuild, 0, "metadata: default versionBuild");

    // --- computePeChecksum ---
    // Synthetic odd-length PE32+ header: only e_lfanew (0x40), the PE
    // signature (0x4550), the optional magic (0x20B), a non-zero CheckSum
    // field (ignored) and one trailing odd byte (0x12) contribute; plus the
    // file length 0x9D.
    auto makeTinyPe = [](uint16_t magic) {
        std::vector<uint8_t> b(0x9D, 0);
        putU32(b, 0x3C, 0x40);
        putU32(b, 0x40, 0x00004550u);
        putU16(b, 0x40 + 4 + 20, magic);
        putU32(b, 0x40 + 4 + 20 + 64, 0xFFFFFFFFu);  // ignored CheckSum field
        b[0x9C] = 0x12;  // final odd byte
        return b;
    };
    {
        const std::vector<uint8_t> tiny = makeTinyPe(0x20B);
        const uint64_t expected = 0x40 + 0x4550 + 0x020B + 0x12 + 0x9D;  // 0x484A
        checkEq(pe64::computePeChecksum(tiny), expected,
                "checksum: odd-length PE32+ synthetic sum");
        const std::vector<uint8_t> before = tiny;
        (void)pe64::computePeChecksum(tiny);
        check(tiny == before, "checksum: computePeChecksum does not modify input");
        std::vector<uint8_t> zeroField = tiny;
        putU32(zeroField, 0x40 + 4 + 20 + 64, 0);
        checkEq(pe64::computePeChecksum(zeroField), pe64::computePeChecksum(tiny),
                "checksum: stored CheckSum value is ignored");
        checkEq(pe64::computePeChecksum(makeTinyPe(0x10B)), expected - 0x100,
                "checksum: PE32 optional header magic is accepted");
    }
    {
        // Even-length image with carry folding: two 0xFFFF words and a 1.
        std::vector<uint8_t> b(0x9C, 0);
        putU32(b, 0x3C, 0x40);
        putU32(b, 0x40, 0x00004550u);
        putU16(b, 0x40 + 4 + 20, 0x20B);
        putU16(b, 0x00, 0xFFFF);
        putU16(b, 0x02, 0xFFFF);
        // Make every other byte zero including the CheckSum field.
        // Contributions with a carry fold after each 16-bit word:
        // 0xFFFF, +0xFFFF -> 0xFFFF, +0x40 -> 0x40, +0x4550 -> 0x4590,
        // +0x20B -> 0x479B; plus the 0x9C-byte file length -> 0x4837.
        checkEq(pe64::computePeChecksum(b), 0x4837u,
                "checksum: carry folding and file length");
    }
    checkInvalid([] { (void)pe64::computePeChecksum({}); }, "checksum: empty image",
                 "too small");
    checkInvalid([] { (void)pe64::computePeChecksum(std::vector<uint8_t>(0x40, 0)); },
                 "checksum: 64-byte image", "too small");
    checkInvalid([] {
        std::vector<uint8_t> b(0x9C, 0);
        putU32(b, 0x3C, 0x10);
        // e_lfanew=0x10, "PE\0\0" absent.
        (void)pe64::computePeChecksum(b);
    }, "checksum: bad PE signature", "bad PE signature");
    checkInvalid([&] {
        auto b = makeTinyPe(0x20B);
        putU16(b, 0x40 + 4 + 20, 0x1234);
        (void)pe64::computePeChecksum(b);
    }, "checksum: unsupported optional magic", "unsupported optional header magic");
    checkInvalid([&] {
        auto b = makeTinyPe(0x20B);
        putU32(b, 0x3C, 0x1000);
        (void)pe64::computePeChecksum(b);
    }, "checksum: e_lfanew beyond the file", "too small");

    // --- buildDefaultResourceSection ---
    {
        const std::vector<uint8_t> r1 = pe64::buildDefaultResourceSection(0x2000, pe64::Options{});
        const std::vector<uint8_t> r2 = pe64::buildDefaultResourceSection(0x2000, pe64::Options{});
        check(r1 == r2, "resources: buildDefaultResourceSection is deterministic");
        checkEq(r1.size(), 0x853, "resources: default section size");
        // Directory tree: root -> 2 type dirs -> 2 id dirs -> 2 data entries.
        checkEq(rdU16(r1, 0 + 14), 2, "resources: root has two id entries");
        checkEq(rdU32(r1, 16 + 0), pe64::kRsrcTypeVersion, "resources: root entry 0 type");
        checkEq(rdU32(r1, 16 + 4), 0x80000020u, "resources: root entry 0 subdir offset");
        checkEq(rdU32(r1, 16 + 8), pe64::kRsrcTypeManifest, "resources: root entry 1 type");
        checkEq(rdU32(r1, 16 + 12), 0x80000038u, "resources: root entry 1 subdir offset");
        // Type dir 0 (RT_VERSION): id 1 -> id dir at 0x50.
        checkEq(rdU16(r1, 0x20 + 14), 1, "resources: RT_VERSION has one id entry");
        checkEq(rdU32(r1, 0x20 + 16), pe64::kRsrcVersionId, "resources: RT_VERSION id");
        checkEq(rdU32(r1, 0x20 + 20), 0x80000050u, "resources: RT_VERSION id subdir");
        // Type dir 1 (RT_MANIFEST): id 1 -> id dir at 0x68.
        checkEq(rdU16(r1, 0x38 + 14), 1, "resources: RT_MANIFEST has one id entry");
        checkEq(rdU32(r1, 0x38 + 16), pe64::kRsrcManifestId, "resources: RT_MANIFEST id");
        checkEq(rdU32(r1, 0x38 + 20), 0x80000068u, "resources: RT_MANIFEST id subdir");
        // Id dirs: language 0x0409 -> data entries at 0x80 / 0x90.
        checkEq(rdU32(r1, 0x50 + 16), pe64::kRsrcLanguageEnUs, "resources: version language");
        checkEq(rdU32(r1, 0x50 + 20), 0x80u, "resources: version data entry offset");
        checkEq(rdU32(r1, 0x68 + 16), pe64::kRsrcLanguageEnUs, "resources: manifest language");
        checkEq(rdU32(r1, 0x68 + 20), 0x90u, "resources: manifest data entry offset");
        // Data entries.
        checkEq(rdU32(r1, 0x80 + 0), 0x20A0u, "resources: version data RVA");
        checkEq(rdU32(r1, 0x80 + 4), 628u, "resources: version data size");
        checkEq(rdU32(r1, 0x80 + 8), pe64::kRsrcCodePageUnicode, "resources: version code page");
        checkEq(rdU32(r1, 0x80 + 12), 0, "resources: version reserved");
        checkEq(rdU32(r1, 0x90 + 0), 0x2314u, "resources: manifest data RVA");
        checkEq(rdU32(r1, 0x90 + 4), 1343u, "resources: manifest data size");
        checkEq(rdU32(r1, 0x90 + 8), pe64::kRsrcCodePageUtf8, "resources: manifest code page");
        checkEq(rdU32(r1, 0x90 + 12), 0, "resources: manifest reserved");
        checkEq(0xA0u + 628u, 0x314u, "resources: version data ends at 4-byte boundary");
        checkEq(0x314u + 1343u, 0x853u, "resources: section ends after manifest data");
        // UTF-16 keys at the start of each data blob.
        auto utf16le = [](std::string_view s) {
            std::vector<uint8_t> out;
            for (char c : s) {
                out.push_back(static_cast<uint8_t>(c));
                out.push_back(0);
            }
            return out;
        };
        const std::vector<uint8_t> key = utf16le("VS_VERSION_INFO");
        check(std::equal(key.begin(), key.end(), r1.begin() + 0xA0 + 6),
              "resources: VS_VERSION_INFO key UTF-16");
        const std::vector<uint8_t> mkey = ascii("<?xml version=\"1.0\" encoding=\"UTF-8\"");
        check(std::equal(mkey.begin(), mkey.end(), r1.begin() + 0x314),
              "resources: manifest starts with UTF-8 XML prolog");

        // Moving sectionRva relocates only the two data entry RVAs.
        const std::vector<uint8_t> shifted =
            pe64::buildDefaultResourceSection(0x3000, pe64::Options{});
        check(shifted.size() == r1.size(), "resources: RVA does not change section size");
        checkEq(rdU32(shifted, 0x80), 0x30A0u, "resources: shifted version data RVA");
        checkEq(rdU32(shifted, 0x90), 0x3314u, "resources: shifted manifest data RVA");
        std::vector<uint8_t> expectShifted = r1;
        putU32(expectShifted, 0x80, 0x30A0u);
        putU32(expectShifted, 0x90, 0x3314u);
        check(expectShifted == shifted,
              "resources: only data entry RVAs depend on sectionRva");

        // Non-default versions flow into VS_FIXEDFILEINFO, strings and manifest.
        pe64::Options v;
        v.versionMajor = 10;
        v.versionMinor = 20;
        v.versionPatch = 300;
        v.versionBuild = 4000;
        const std::vector<uint8_t> rv = pe64::buildDefaultResourceSection(0x2000, v);
        check(rv.size() > r1.size(), "resources: longer version string grows .rsrc");
        checkEq(rdU32(rv, 0x80 + 4), 0x294u, "resources: custom version data size");
        checkEq(rdU32(rv, 0x80 + 0), 0x20A0u, "resources: custom version data RVA");
        checkEq(rdU32(rv, 0xC8 + 8), (10u << 16) | 20u, "resources: custom FileVersionMS");
        checkEq(rdU32(rv, 0xC8 + 12), (300u << 16) | 4000u, "resources: custom FileVersionLS");
        const std::vector<uint8_t> vstr = utf16le("10.20.300.4000");
        check(std::search(rv.begin(), rv.end(), vstr.begin(), vstr.end()) != rv.end(),
              "resources: custom version UTF-16 string present");
        const std::vector<uint8_t> mstr = ascii("version=\"10.20.300.4000\"");
        check(std::search(rv.begin(), rv.end(), mstr.begin(), mstr.end()) != rv.end(),
              "resources: custom manifest version present");
        checkEq(rdU32(rv, 0x90 + 0), 0x20A0u + 0x294u, "resources: custom manifest data RVA");
        checkEq(rdU32(rv, 0x90 + 4), rv.size() - (0xA0u + 0x294u),
                "resources: custom manifest fills the section tail");

        // Version fields are fixed for fixed options (determinism).
        pe64::Options same;
        same.versionMajor = 10;
        same.versionMinor = 20;
        same.versionPatch = 300;
        same.versionBuild = 4000;
        check(rv == pe64::buildDefaultResourceSection(0x2000, same),
              "resources: identical custom options give identical bytes");

        checkInvalid([] {
            pe64::Options o;
            (void)pe64::buildDefaultResourceSection(0xFFFFFF00u, o);
        }, "resources: section RVA overflow", "overflow");
    }

    // --- Builder integration ---
    {
        // A plan() before build() has no CheckSum value yet but already knows
        // the generated .rsrc layout.
        pe64::Builder b;
        auto text = b.addSection(".text", pe64::kTextCharacteristics, hexBytes("31 c0 c3"));
        b.setEntry(text, 0);
        const pe64::Layout planned = b.plan();
        checkEq(planned.sections.size(), 2, "builder: default plan includes .rsrc");
        checkStr(planned.sections[1].name, ".rsrc", "builder: generated .rsrc is appended");
        checkEq(planned.sections[1].rva, 0x2000, "builder: generated .rsrc RVA");
        checkEq(planned.sections[1].characteristics, pe64::kRsrcCharacteristics,
                "builder: .rsrc characteristics");
        checkEq(planned.resourceDirRva, 0x2000, "builder: planned resource dir RVA");
        checkEq(planned.resourceDirSize, 0x853, "builder: planned resource dir size");
        checkEq(planned.checksum, 0, "builder: plan() checksum is zero before build");
        const pe64::Image img = b.build();
        checkEq(img.layout.resourceDirRva, 0x2000, "builder: built resource dir RVA");
        checkEq(img.layout.resourceDirSize, 0x853, "builder: built resource dir size");
        check(img.layout.checksum != 0, "builder: built checksum is set");
        checkEq(rdU32(img.bytes, kOpt + 64), img.layout.checksum,
                "builder: built CheckSum field matches layout");
        checkEq(pe64::computePeChecksum(img.bytes), img.layout.checksum,
                "builder: built CheckSum recomputes");
        const pe64::Layout rebuilt = b.plan();
        checkEq(rebuilt.checksum, 0, "builder: plan() after build() still has checksum zero");
        check(b.build().bytes == img.bytes, "builder: repeated build() with metadata is deterministic");

        // The generated .rsrc name is reserved while default resources are on.
        checkInvalid([] {
            pe64::Builder b2;
            b2.addSection(".rsrc", pe64::kRsrcCharacteristics, {0});
        }, "builder: .rsrc reserved with default resources", "reserved");
    }
    {
        // With addDefaultResources=false a caller may supply its own .rsrc
        // section and no automatic resource directory is emitted.
        pe64::Options opts;
        opts.addDefaultResources = false;
        pe64::Builder b(opts);
        auto text = b.addSection(".text", pe64::kTextCharacteristics, hexBytes("31 c0 c3"));
        auto rsrc = b.addSection(".rsrc", pe64::kRsrcCharacteristics, hexBytes("de ad be ef"));
        b.setEntry(text, 0);
        const pe64::Layout l = b.plan();
        checkEq(l.sections.size(), 2, "builder: custom .rsrc allowed when disabled");
        checkStr(l.sections[1].name, ".rsrc", "builder: caller .rsrc section name");
        checkEq(l.sections[1].virtualSize, 4, "builder: caller .rsrc virtual size");
        checkEq(l.sections[1].rva, 0x2000, "builder: caller .rsrc RVA");
        checkEq(l.resourceDirRva, 0, "builder: no resource directory when disabled");
        checkEq(l.resourceDirSize, 0, "builder: no resource directory size when disabled");
        checkEq(l.checksum, 0, "builder: plan checksum zero");
        const pe64::Image img = b.build();
        checkEq(rdU32(img.bytes, kDirs + 2 * 8), 0, "builder: DataDirectory[2] zero when disabled");
        checkEq(rdU32(img.bytes, kDirs + 2 * 8 + 4), 0,
                "builder: DataDirectory[2] size zero when disabled");
        check(bytesAt(img.bytes, 0x400, hexBytes("de ad be ef")),
              "builder: caller .rsrc bytes preserved");
        checkEq(rdU32(img.bytes, kOpt + 64), img.layout.checksum,
                "builder: caller .rsrc covered by CheckSum");
        check(img.layout.checksum != 0, "builder: CheckSum still computed");
        (void)rsrc;
    }
    {
        // computeChecksum=false leaves the field zero and does not alter any
        // other byte relative to the computed image.
        pe64::Options off;
        off.computeChecksum = false;
        pe64::Builder b(off);
        auto text = b.addSection(".text", pe64::kTextCharacteristics, hexBytes("31 c0 c3"));
        b.setEntry(text, 0);
        const pe64::Image imgOff = b.build();
        checkEq(imgOff.layout.checksum, 0, "builder: disabled checksum layout value");
        checkEq(rdU32(imgOff.bytes, kOpt + 64), 0, "builder: disabled checksum field");
        pe64::Builder bOn;
        auto textOn = bOn.addSection(".text", pe64::kTextCharacteristics, hexBytes("31 c0 c3"));
        bOn.setEntry(textOn, 0);
        const pe64::Image imgOn = bOn.build();
        std::vector<uint8_t> zeroed = imgOn.bytes;
        putU32(zeroed, kOpt + 64, 0);
        check(zeroed == imgOff.bytes,
              "builder: checksum-off output equals checksum-on output with the field zeroed");
        checkEq(pe64::computePeChecksum(imgOn.bytes), imgOn.layout.checksum,
                "builder: enabled checksum equals computePeChecksum");

        // Options with version fields change the resource section (and thus
        // the checksum), but not the layout sizes for fixed-width components.
        pe64::Options v2;
        v2.versionMajor = 2;
        v2.versionMinor = 3;
        v2.versionPatch = 4;
        v2.versionBuild = 5;
        pe64::Builder bv(v2);
        auto tv = bv.addSection(".text", pe64::kTextCharacteristics, hexBytes("31 c0 c3"));
        bv.setEntry(tv, 0);
        const pe64::Image imgV = bv.build();
        check(imgV.bytes != imgOn.bytes, "builder: version options alter the image");
        checkEq(imgV.layout.sections.size(), 2, "builder: version options keep section count");
        checkEq(imgV.layout.resourceDirSize, 0x853, "builder: same-width version size");
        check(imgV.layout.checksum != imgOn.layout.checksum,
              "builder: version options alter the checksum");
    }
    {
        // Generated .rsrc is placed between .idata and .reloc, after
        // caller sections, and is read-only initialized data.
        pe64::Options opts;
        pe64::Builder b(opts);
        auto text = b.addSection(".text", pe64::kTextCharacteristics, hexBytes("31 c0 c3"));
        auto data = b.addSection(".data", pe64::kDataCharacteristics, std::vector<uint8_t>(8, 0));
        b.addImports("KERNEL32.dll", {"ExitProcess"});
        b.setEntry(text, 0);
        pe64::Layout l = b.plan();
        checkEq(l.sections.size(), 4, "builder: caller + .idata + .rsrc");
        checkStr(l.sections[2].name, ".idata", "builder: .idata before .rsrc");
        checkStr(l.sections[3].name, ".rsrc", "builder: .rsrc after .idata");
        const uint32_t rsrcRva = l.sectionRva(".rsrc");
        checkEq(rsrcRva, 0x4000, "builder: .rsrc follows .idata");
        checkEq(l.resourceDirRva, rsrcRva, "builder: resource dir points at .rsrc");
        patchU64(b.sectionData(data), 0, l.preferredVa(l.sectionRva(".text")));
        b.addReloc(data, 0);
        l = b.plan();
        checkEq(l.sections.size(), 5, "builder: .reloc appended after .rsrc");
        checkStr(l.sections[3].name, ".rsrc", "builder: .rsrc before .reloc");
        checkStr(l.sections[4].name, ".reloc", "builder: .reloc last");
        checkEq(l.sectionRva(".rsrc"), rsrcRva, "builder: .rsrc RVA stable across addReloc");
        checkEq(l.resourceDirRva, rsrcRva, "builder: resource dir RVA stable");
    }
}

// ---------------------------------------------------------------------------
// Error-handling tests
// ---------------------------------------------------------------------------

void testErrors() {
    // --- Options ---
    checkInvalid([] {
        pe64::Options o;
        o.imageBase = 0;
        pe64::Builder b(o);
    }, "options: zero ImageBase", "ImageBase must not be zero");
    checkInvalid([] {
        pe64::Options o;
        o.imageBase = 0x140001000ULL;
        pe64::Builder b(o);
    }, "options: unaligned ImageBase", "64 KiB");
    checkInvalid([] {
        pe64::Options o;
        o.sectionAlignment = 0x800;
        pe64::Builder b(o);
    }, "options: SectionAlignment below 0x1000", "at least 0x1000");
    checkInvalid([] {
        pe64::Options o;
        o.sectionAlignment = 0x1800;
        pe64::Builder b(o);
    }, "options: SectionAlignment not power of two", "power of two");
    checkInvalid([] {
        pe64::Options o;
        o.fileAlignment = 0x100;
        pe64::Builder b(o);
    }, "options: FileAlignment below 0x200", "between 0x200");
    checkInvalid([] {
        pe64::Options o;
        o.fileAlignment = 0x180;
        pe64::Builder b(o);
    }, "options: FileAlignment not power of two", "power of two");
    checkInvalid([] {
        pe64::Options o;
        o.fileAlignment = 0x2000;
        pe64::Builder b(o);
    }, "options: FileAlignment above SectionAlignment", "must not exceed SectionAlignment");
    checkInvalid([] {
        pe64::Options o;
        o.fileAlignment = 0x20000;
        pe64::Builder b(o);
    }, "options: FileAlignment above 0x10000", "between 0x200");
    checkInvalid([] {
        pe64::Options o;
        o.subsystem = 4;
        pe64::Builder b(o);
    }, "options: unsupported subsystem", "unsupported subsystem");
    checkInvalid([] {
        pe64::Options o;
        o.dllCharacteristics = 0x0001;
        pe64::Builder b(o);
    }, "options: reserved DllCharacteristics bits", "reserved bits");
    checkInvalid([] {
        pe64::Options o;
        o.stackReserve = 0x1000;
        o.stackCommit = 0x2000;
        pe64::Builder b(o);
    }, "options: stackCommit above stackReserve", "exceeds stackReserve");
    checkInvalid([] {
        pe64::Options o;
        o.stackReserve = 0;
        o.stackCommit = 0x1000;
        pe64::Builder b(o);
    }, "options: stackCommit without reserve", "stackCommit must be zero");
    checkInvalid([] {
        pe64::Options o;
        o.heapReserve = 0x1000;
        o.heapCommit = 0x2000;
        pe64::Builder b(o);
    }, "options: heapCommit above heapReserve", "exceeds heapReserve");
    checkInvalid([] {
        pe64::Options o;
        o.heapReserve = 0;
        o.heapCommit = 0x1000;
        pe64::Builder b(o);
    }, "options: heapCommit without reserve", "heapCommit must be zero");

    // --- Section names and contents ---
    checkInvalid([] {
        pe64::Builder b;
        b.addSection("", pe64::kTextCharacteristics, {0xC3});
    }, "sections: empty name", "must not be empty");
    checkInvalid([] {
        pe64::Builder b;
        b.addSection("123456789", pe64::kTextCharacteristics, {0xC3});
    }, "sections: 9-byte name", "too long");
    checkInvalid([] {
        pe64::Builder b;
        b.addSection(std::string("ab\0cd", 5), pe64::kTextCharacteristics, {0xC3});
    }, "sections: NUL in name", "NUL");
    checkInvalid([] {
        pe64::Builder b;
        b.addSection(".text", pe64::kTextCharacteristics, {0xC3});
        b.addSection(".text", pe64::kTextCharacteristics, {0xC3});
    }, "sections: duplicate name", "duplicate section name");
    checkInvalid([] {
        pe64::Builder b;
        b.addSection(".idata", pe64::kRdataCharacteristics, {0});
    }, "sections: reserved .idata", "reserved");
    checkInvalid([] {
        pe64::Builder b;
        b.addSection(".reloc", pe64::kRdataCharacteristics, {0});
    }, "sections: reserved .reloc", "reserved");
    checkInvalid([] {
        pe64::Builder b;
        b.addSection(".data", pe64::kDataCharacteristics, {});
    }, "sections: empty data", "is empty");
    checkInvalid([] {
        pe64::Builder b;
        b.addSection(".data", pe64::kDataCharacteristics, {1, 2, 3, 4}, 3);
    }, "sections: virtual size below data size", "smaller than");
    checkInvalid([] {
        pe64::Builder b;
        b.addSection(".data", pe64::kBssCharacteristics, {0});
    }, "sections: initialized data with UNINITIALIZED flag", "must set IMAGE_SCN_CNT_CODE");
    checkInvalid([] {
        pe64::Builder b;
        b.addSection(".data", pe64::kScnMemRead, {0});
    }, "sections: initialized data without content flag", "must set IMAGE_SCN_CNT_CODE");
    checkInvalid([] {
        pe64::Builder b;
        b.addSection(".data", pe64::kScnCntInitializedData, {0});
    }, "sections: no memory access flag", "must grant at least one of MEM_READ");
    checkInvalid([] {
        pe64::Builder b;
        b.addSection(".data", pe64::kScnMemRead | pe64::kScnCntInitializedData |
                                  pe64::kScnCntUninitializedData, {0});
    }, "sections: initialized data with mixed flags", "UNINITIALIZED_DATA");
    checkInvalid([] {
        pe64::Builder b;
        b.addBss(".bss", 0);
    }, "sections: zero-size .bss", "between 1 and 0xFFFFFFFF");
    checkInvalid([] {
        pe64::Builder b;
        b.addBss(".bss", 0x100000000ULL);
    }, "sections: .bss size above 32 bits", "between 1 and 0xFFFFFFFF");
    checkInvalid([] {
        pe64::Builder b;
        b.addBss(".bss", 16, pe64::kScnMemRead);
    }, "sections: .bss without UNINITIALIZED flag", "must set IMAGE_SCN_CNT_UNINITIALIZED_DATA");
    checkInvalid([] {
        pe64::Builder b;
        b.addBss(".bss", 16, pe64::kDataCharacteristics);
    }, "sections: .bss with initialized flags", "must set IMAGE_SCN_CNT_UNINITIALIZED_DATA");

    // --- Layout overflow / too many sections ---
    checkInvalid([] { pe64::Builder b; b.plan(); }, "layout: no sections", "at least one section");
    checkInvalid([] {
        pe64::Builder b;
        b.addSection(".text", pe64::kTextCharacteristics, {0xC3});
        b.plan();
    }, "layout: entry not set", "entry point is not set");
    checkInvalid([] {
        pe64::Builder b;
        auto t = b.addSection(".text", pe64::kTextCharacteristics, {0xC3});
        b.addBss(".bss", 0xFFFFF000ULL);
        b.setEntry(t, 0);
        b.plan();
    }, "layout: section virtual range exceeds 32-bit RVA space", "exceeds the 32-bit RVA space");
    checkInvalid([] {
        pe64::Builder b;
        auto t = b.addSection(".text", pe64::kTextCharacteristics, {0xC3});
        for (int i = 0; i < 99; ++i) {
            b.addSection("s" + std::to_string(i), pe64::kRdataCharacteristics, {0});
        }
        b.setEntry(t, 0);
        b.plan();
    }, "layout: too many sections for header space", "too many sections");
    checkInvalid([] {
        pe64::Options o;
        o.imageBase = 0xFFFFFFFFFFFF0000ULL;
        pe64::Builder b(o);
        auto t = b.addSection(".text", pe64::kTextCharacteristics, {0xC3});
        b.addBss(".bss", 0x20000ULL);
        b.setEntry(t, 0);
        b.plan();
    }, "layout: ImageBase + SizeOfImage overflow", "ImageBase + SizeOfImage overflows 64 bits");

    // --- Imports ---
    checkInvalid([] {
        auto b = validBuilder();
        b.addImports("", {"ExitProcess"});
    }, "imports: empty DLL name", "must not be empty");
    checkInvalid([] {
        auto b = validBuilder();
        b.addImports(std::string(256, 'K') + ".dll", {"ExitProcess"});
    }, "imports: DLL name too long", "too long");
    checkInvalid([] {
        auto b = validBuilder();
        b.addImports(std::string("KERNEL32\0.dll", 13), {"ExitProcess"});
    }, "imports: NUL in DLL name", "NUL");
    checkInvalid([] {
        auto b = validBuilder();
        b.addImports("KERNEL32.dll", {});
    }, "imports: empty function list", "has no functions");
    checkInvalid([] {
        auto b = validBuilder();
        b.addImports("KERNEL32.dll", {""});
    }, "imports: empty function name", "must not be empty");
    checkInvalid([] {
        auto b = validBuilder();
        b.addImports("KERNEL32.dll", {std::string(1024, 'A')});
    }, "imports: function name too long", "too long");
    checkInvalid([] {
        auto b = validBuilder();
        b.addImports("KERNEL32.dll", {std::string("Ex\0it", 5)});
    }, "imports: NUL in function name", "NUL");
    checkInvalid([] {
        auto b = validBuilder();
        b.setImports({{"KERNEL32.dll", {}}});
    }, "imports: setImports empty function list", "has no functions");
    checkInvalid([] {
        auto b = validBuilder();
        b.setImports({{"", {"ExitProcess"}}});
    }, "imports: setImports empty DLL name", "must not be empty");

    // --- Entry point ---
    checkInvalid([] {
        auto b = validBuilder();
        b.setEntry(5, 0);
    }, "entry: invalid section id", "invalid section id");
    checkInvalid([] {
        pe64::Builder b;
        b.addSection(".text", pe64::kTextCharacteristics, {0xC3});
        auto d = b.addSection(".data", pe64::kDataCharacteristics, {0});
        b.setEntry(d, 0);
    }, "entry: data section", "must be code and executable");
    checkInvalid([] {
        auto b = validBuilder();
        b.setEntry(0, 3);
    }, "entry: offset outside initialized bytes", "outside section");

    // --- Relocations ---
    checkInvalid([] {
        auto b = validBuilder();
        b.addReloc(9, 0);
    }, "reloc: invalid section id", "invalid section id");
    checkInvalid([] {
        auto b = validBuilder();
        b.addReloc(0, 4);
    }, "reloc: unaligned offset", "not 8-byte aligned");
    checkInvalid([] {
        auto b = validBuilder();
        b.addRelocRva(0x1004);
    }, "reloc: unaligned RVA", "not 8-byte aligned");
    checkInvalid([] {
        auto b = validBuilder();
        b.addRelocRva(0xFFFFFFFC);
    }, "reloc: unaligned top RVA", "not 8-byte aligned");
    checkInvalid([] {
        auto b = validBuilder();
        b.addRelocRva(0xFFFFFFF8);
        b.plan();
    }, "reloc: site outside any section", "does not fall inside initialized bytes");
    checkInvalid([] {
        pe64::Builder b;
        auto t = b.addSection(".text", pe64::kTextCharacteristics, {0xC3});
        auto d = b.addSection(".data", pe64::kDataCharacteristics, std::vector<uint8_t>(16, 0));
        b.setEntry(t, 0);
        b.addReloc(d, 0);
        b.addReloc(d, 0);
        b.plan();
    }, "reloc: duplicate sites", "duplicate base relocation");
    checkInvalid([] {
        pe64::Builder b;
        auto t = b.addSection(".text", pe64::kTextCharacteristics, {0xC3});
        auto d = b.addSection(".data", pe64::kDataCharacteristics, std::vector<uint8_t>(8, 0));
        b.setEntry(t, 0);
        b.addReloc(d, 8);
        b.plan();
    }, "reloc: site past initialized data", "does not fall inside initialized bytes");
    checkInvalid([] {
        pe64::Builder b;
        auto t = b.addSection(".text", pe64::kTextCharacteristics, {0xC3});
        (void)b.addSection(".data", pe64::kDataCharacteristics, std::vector<uint8_t>(8, 0));
        auto z = b.addBss(".bss", 0x100);
        b.setEntry(t, 0);
        b.addReloc(z, 0);
        b.plan();
    }, "reloc: site in .bss", "does not fall inside initialized bytes");
    checkInvalid([] {
        pe64::Builder b;
        auto t = b.addSection(".text", pe64::kTextCharacteristics, {0xC3});
        auto d = b.addSection(".data", pe64::kDataCharacteristics, std::vector<uint8_t>(8, 0), 0x1000);
        b.setEntry(t, 0);
        b.addReloc(d, 0x100);
        b.plan();
    }, "reloc: site in virtual zero tail", "does not fall inside initialized bytes");
    checkInvalid([] {
        auto b = validBuilder();
        b.addImports("KERNEL32.dll", {"ExitProcess"});
        const pe64::Layout l = b.plan();
        b.addRelocRva(l.sectionRva(".idata"));
        b.plan();
    }, "reloc: site in generated .idata", "does not fall inside initialized bytes");
    checkInvalid([] {
        pe64::Builder b;
        auto t = b.addSection(".text", pe64::kTextCharacteristics, {0xC3});
        auto d = b.addSection(".data", pe64::kDataCharacteristics, std::vector<uint8_t>(8, 0));
        b.setEntry(t, 0);
        b.addReloc(d, 0xFFFFFFF8ULL);
        b.plan();
    }, "reloc: site RVA overflows 32 bits", "overflows 32 bits");

    // --- Queries on built layouts ---
    const pe64::Image single = buildImportsSingle();
    checkInvalid([&] { single.layout.section(".nope"); }, "layout: unknown section", "unknown section");
    checkInvalid([&] { single.layout.iatRva("KERNEL32.dll", "NoSuchFunction"); },
                 "layout: unknown import function", "import not found");
    checkInvalid([&] { single.layout.iatRva("NOPE.dll", "ExitProcess"); },
                 "layout: unknown import library", "import not found");
    checkInvalid([&] { single.layout.importStub(0x1000, "KERNEL32.dll", "NoSuchFunction"); },
                 "layout: importStub unknown import", "import not found");
    checkInvalid([&] { (void)single.layout.sectionRva(".missing"); },
                 "layout: sectionRva unknown section", "unknown section");

    pe64::Builder b = validBuilder();
    check(b.findSection(".text") == 0, "builder: findSection finds .text");
    check(b.findSection(".nope") == pe64::kInvalidSection, "builder: findSection missing");
    check(b.sectionData(0).size() == 3, "builder: sectionData returns bytes");
    checkEq(b.sectionVirtualSize(0), 3, "builder: sectionVirtualSize");
    checkInvalid([&] { (void)b.sectionData(42); }, "builder: sectionData invalid id", "invalid section id");
    checkInvalid([&] { (void)b.sectionVirtualSize(42); }, "builder: sectionVirtualSize invalid id",
                 "invalid section id");
    checkInvalid([&] { static_cast<const pe64::Builder&>(b).sectionData(42); },
                 "builder: const sectionData invalid id", "invalid section id");
    // Resizing section data is picked up by the next plan().
    b.sectionData(0).push_back(0xCC);
    const pe64::Layout grown = b.plan();
    checkEq(grown.section(".text").virtualSize, 4, "builder: resized data grows virtual size");
    checkEq(grown.section(".text").rawSize, 0x200, "builder: resized data raw size");
}

// ---------------------------------------------------------------------------
// Fixture output
// ---------------------------------------------------------------------------

void writeFixtures(const std::vector<Fixture>& fixtures, const std::string& dir) {
    std::filesystem::create_directories(dir);
    for (const Fixture& f : fixtures) {
        const std::filesystem::path path = std::filesystem::path(dir) / f.name;
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) throw std::runtime_error("cannot open " + path.string() + " for writing");
        out.write(reinterpret_cast<const char*>(f.image.bytes.data()),
                  static_cast<std::streamsize>(f.image.bytes.size()));
        if (!out) throw std::runtime_error("failed while writing " + path.string());
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::string dumpDir;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--dump" && i + 1 < argc) {
            dumpDir = argv[++i];
        } else {
            std::cerr << "usage: pe64_selftest [--dump <dir>]\n";
            return 2;
        }
    }

    try {
        const std::vector<Fixture> fixtures = makeFixtures();
        const std::vector<Fixture> again = makeFixtures();

        // Cross-build determinism (same process, independent builders).
        check(fixtures.size() == again.size(), "determinism: fixture count");
        const std::size_t n = std::min(fixtures.size(), again.size());
        for (std::size_t i = 0; i < n; ++i) {
            check(fixtures[i].name == again[i].name, "determinism: fixture name");
            check(fixtures[i].image.bytes == again[i].image.bytes,
                  "determinism: " + fixtures[i].name + " is byte-identical across builds");
        }
        checkEq(fixtures.size(), 10, "fixtures: ten PE images built");

        testRelocBuilder();
        testRipRelative();
        testImportStub();
        testPlanStability();
        testImportNormalization();
        testMetadata();
        testFixtures(fixtures);

        // Common header/section-table checks for every fixture, plus the DOS stub.
        for (const Fixture& f : fixtures) {
            checkCommonHeaders(f.image, f.name);
            const std::vector<uint8_t>& bytes = f.image.bytes;
            check(bytesAt(bytes, 0x40, hexBytes("0e 1f ba 0e 00 b4 09 cd 21 b8 01 4c cd 21")),
                  f.name + ": DOS stub code bytes");
            check(bytesAt(bytes, 0x40 + 14, ascii("This program cannot be run in DOS mode.\r\r\n$")),
                  f.name + ": DOS stub message");
            check(allZero(bytes, 0x40 + 57, 7), f.name + ": DOS stub zero padding");
        }

        testErrors();

        if (!dumpDir.empty()) writeFixtures(fixtures, dumpDir);

        std::cout << "pe64_selftest: " << g_checks << " checks, " << g_failures << " failures";
        if (!dumpDir.empty()) {
            std::cout << ", " << fixtures.size() << " fixtures written to " << dumpDir;
        }
        std::cout << "\n";
        return g_failures == 0 ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << "pe64_selftest: unexpected exception: " << e.what() << "\n";
        return 2;
    }
}
