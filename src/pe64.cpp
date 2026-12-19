#include "pe64.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pe64 {

namespace {

constexpr uint64_t kU32Max = 0xFFFFFFFFULL;
constexpr uint64_t kRvaSpaceEnd = 0x100000000ULL;  // one past the last 32-bit RVA

[[noreturn]] void fail(const std::string& message) {
    throw std::invalid_argument("pe64: " + message);
}

bool isPowerOfTwo(uint64_t v) { return v != 0 && (v & (v - 1)) == 0; }

// Callers keep the inputs small enough that the addition cannot wrap a u64.
uint64_t alignUp(uint64_t value, uint64_t alignment) {
    return (value + (alignment - 1)) & ~(alignment - 1);
}

std::string hex64(uint64_t value) {
    static constexpr char kDigits[] = "0123456789abcdef";
    char buf[19];
    buf[18] = '\0';
    int pos = 18;
    do {
        buf[--pos] = kDigits[value & 0xF];
        value >>= 4;
    } while (value != 0);
    buf[--pos] = 'x';
    buf[--pos] = '0';
    return std::string(buf + pos);
}

std::string shortName(const std::string& name, std::size_t maxLen = 40) {
    if (name.size() <= maxLen) return name;
    return name.substr(0, maxLen) + "...";
}

unsigned char asciiLower(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
}

bool asciiIEquals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (asciiLower(static_cast<unsigned char>(a[i])) !=
            asciiLower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Bounds-checked little-endian writers
// ---------------------------------------------------------------------------

void checkWrite(const std::vector<uint8_t>& buffer, std::size_t offset, std::size_t length) {
    if (offset > buffer.size() || length > buffer.size() - offset) {
        throw std::logic_error("pe64: internal write outside the output buffer");
    }
}

void putU8(std::vector<uint8_t>& buffer, std::size_t offset, uint8_t value) {
    checkWrite(buffer, offset, 1);
    buffer[offset] = value;
}

void putU16(std::vector<uint8_t>& buffer, std::size_t offset, uint16_t value) {
    checkWrite(buffer, offset, 2);
    buffer[offset] = static_cast<uint8_t>(value & 0xFF);
    buffer[offset + 1] = static_cast<uint8_t>((value >> 8) & 0xFF);
}

void putU32(std::vector<uint8_t>& buffer, std::size_t offset, uint32_t value) {
    checkWrite(buffer, offset, 4);
    for (int i = 0; i < 4; ++i) {
        buffer[offset + static_cast<std::size_t>(i)] =
            static_cast<uint8_t>((value >> (8 * i)) & 0xFF);
    }
}

void putU64(std::vector<uint8_t>& buffer, std::size_t offset, uint64_t value) {
    checkWrite(buffer, offset, 8);
    for (int i = 0; i < 8; ++i) {
        buffer[offset + static_cast<std::size_t>(i)] =
            static_cast<uint8_t>((value >> (8 * i)) & 0xFF);
    }
}

void appendU16(std::vector<uint8_t>& buffer, uint16_t value) {
    buffer.push_back(static_cast<uint8_t>(value & 0xFF));
    buffer.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
}

void appendU32(std::vector<uint8_t>& buffer, uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        buffer.push_back(static_cast<uint8_t>((value >> (8 * i)) & 0xFF));
    }
}

// ---------------------------------------------------------------------------
// Option / name / section validation
// ---------------------------------------------------------------------------

bool isSupportedSubsystem(uint16_t subsystem) {
    switch (subsystem) {
        case 1:   // NATIVE
        case 2:   // WINDOWS_GUI
        case 3:   // WINDOWS_CUI
        case 5:   // OS2_CUI
        case 7:   // POSIX_CUI
        case 8:   // NATIVE_WINDOWS
        case 9:   // WINDOWS_CE_GUI
        case 10:  // EFI_APPLICATION
        case 11:  // EFI_BOOT_SERVICE_DRIVER
        case 12:  // EFI_RUNTIME_DRIVER
        case 13:  // EFI_ROM
        case 14:  // XBOX
        case 16:  // WINDOWS_BOOT_APPLICATION
            return true;
        default:
            return false;
    }
}

void validateOptions(const Options& o) {
    if (o.imageBase == 0) fail("ImageBase must not be zero");
    if (o.imageBase % 0x10000 != 0) {
        fail("ImageBase " + hex64(o.imageBase) + " must be a multiple of 64 KiB (0x10000)");
    }
    if (!isPowerOfTwo(o.sectionAlignment)) {
        fail("SectionAlignment " + hex64(o.sectionAlignment) + " must be a power of two");
    }
    if (o.sectionAlignment < 0x1000) {
        fail("SectionAlignment " + hex64(o.sectionAlignment) + " must be at least 0x1000");
    }
    if (!isPowerOfTwo(o.fileAlignment)) {
        fail("FileAlignment " + hex64(o.fileAlignment) + " must be a power of two");
    }
    if (o.fileAlignment < 0x200 || o.fileAlignment > 0x10000) {
        fail("FileAlignment " + hex64(o.fileAlignment) + " must be between 0x200 and 0x10000");
    }
    if (o.fileAlignment > o.sectionAlignment) {
        fail("FileAlignment " + hex64(o.fileAlignment) + " must not exceed SectionAlignment " +
             hex64(o.sectionAlignment));
    }
    if (!isSupportedSubsystem(o.subsystem)) {
        fail("unsupported subsystem " + std::to_string(o.subsystem) +
             " (expected one of 1, 2, 3, 5, 7, 8, 9, 10, 11, 12, 13, 14, 16)");
    }
    if ((static_cast<uint32_t>(o.dllCharacteristics) & ~0xFFE0u) != 0) {
        fail("DllCharacteristics " + hex64(o.dllCharacteristics) +
             " has reserved bits set (allowed mask is 0xFFE0)");
    }
    if (o.stackReserve == 0) {
        if (o.stackCommit != 0) fail("stackCommit must be zero when stackReserve is zero");
    } else if (o.stackCommit > o.stackReserve) {
        fail("stackCommit " + hex64(o.stackCommit) + " exceeds stackReserve " +
             hex64(o.stackReserve));
    }
    if (o.heapReserve == 0) {
        if (o.heapCommit != 0) fail("heapCommit must be zero when heapReserve is zero");
    } else if (o.heapCommit > o.heapReserve) {
        fail("heapCommit " + hex64(o.heapCommit) + " exceeds heapReserve " + hex64(o.heapReserve));
    }
}

void validateImportLibraryName(const std::string& library) {
    if (library.empty()) fail("import library name must not be empty");
    if (library.size() > kMaxDllNameLength) {
        fail("import library name is too long (" + std::to_string(library.size()) +
             " bytes, maximum " + std::to_string(kMaxDllNameLength) + "): " + shortName(library));
    }
    if (library.find('\0') != std::string::npos) {
        fail("import library name must not contain NUL bytes: " + shortName(library));
    }
}

void validateImportFunctionName(const std::string& function, const std::string& library) {
    if (function.empty()) {
        fail("import function name for library " + shortName(library) + " must not be empty");
    }
    if (function.size() > kMaxImportNameLength) {
        fail("import function name is too long for library " + shortName(library) + " (" +
             std::to_string(function.size()) + " bytes, maximum " +
             std::to_string(kMaxImportNameLength) + "): " + shortName(function));
    }
    if (function.find('\0') != std::string::npos) {
        fail("import function name must not contain NUL bytes: " + shortName(function));
    }
}

// `uninitialized` selects the .bss rules (no raw bytes); otherwise the section
// must be code or initialized data.
void validateCharacteristics(uint32_t characteristics, bool uninitialized,
                             const std::string& section) {
    const uint32_t memory = kScnMemRead | kScnMemWrite | kScnMemExecute;
    if ((characteristics & memory) == 0) {
        fail("section " + section +
             ": characteristics must grant at least one of MEM_READ, MEM_WRITE, MEM_EXECUTE");
    }
    const uint32_t content =
        characteristics & (kScnCntCode | kScnCntInitializedData | kScnCntUninitializedData);
    if (uninitialized) {
        if ((content & kScnCntUninitializedData) == 0) {
            fail("section " + section +
                 ": uninitialized sections must set IMAGE_SCN_CNT_UNINITIALIZED_DATA");
        }
        if ((content & (kScnCntCode | kScnCntInitializedData)) != 0) {
            fail("section " + section +
                 ": uninitialized sections must not set IMAGE_SCN_CNT_CODE or "
                 "IMAGE_SCN_CNT_INITIALIZED_DATA");
        }
    } else {
        if ((content & (kScnCntCode | kScnCntInitializedData)) == 0) {
            fail("section " + section +
                 ": initialized sections must set IMAGE_SCN_CNT_CODE or "
                 "IMAGE_SCN_CNT_INITIALIZED_DATA");
        }
        if ((content & kScnCntUninitializedData) != 0) {
            fail("section " + section +
                 ": initialized sections must not set IMAGE_SCN_CNT_UNINITIALIZED_DATA "
                 "(use addBss() for uninitialized sections)");
        }
    }
}

// Append `functions` to the matching DLL (case-insensitive) or create it.
// Function names are deduplicated exactly, keeping first-registration order.
void addLibraryNormalized(std::vector<ImportLibrary>& libraries, const std::string& library,
                          const std::vector<std::string>& functions) {
    auto it = std::find_if(libraries.begin(), libraries.end(),
                           [&](const ImportLibrary& l) { return asciiIEquals(l.dll, library); });
    if (it == libraries.end()) {
        libraries.push_back(ImportLibrary{library, {}});
        it = libraries.end() - 1;
    }
    for (const std::string& function : functions) {
        if (std::find(it->functions.begin(), it->functions.end(), function) ==
            it->functions.end()) {
            it->functions.push_back(function);
        }
    }
}

// ---------------------------------------------------------------------------
// Generated tables
// ---------------------------------------------------------------------------

struct ImportBuild {
    std::vector<uint8_t> bytes;
    std::vector<ImportSlot> slots;
    uint32_t dirSize = 0;
    uint32_t iatRva = 0;
    uint32_t iatSize = 0;
};

// Serialise the import tables for `libraries` placed at `baseRva` (.idata
// section RVA).  `libraries` must be non-empty and already normalised.
ImportBuild buildImportSection(const std::vector<ImportLibrary>& libraries, uint32_t baseRva) {
    const std::size_t n = libraries.size();
    std::vector<uint64_t> iltOff(n);
    std::vector<uint64_t> iatOff(n);
    std::vector<uint64_t> dllNameOff(n);
    std::vector<std::vector<uint64_t>> hintOff(n);

    // 1. Import Directory Table (n descriptors + zero terminator).
    uint64_t off = 20 * (static_cast<uint64_t>(n) + 1);
    // 2. ILTs, 8-byte aligned.
    off = alignUp(off, 8);
    for (std::size_t i = 0; i < n; ++i) {
        iltOff[i] = off;
        off += 8 * (static_cast<uint64_t>(libraries[i].functions.size()) + 1);
    }
    // 3. IATs, contiguous and 8-byte aligned (off is a multiple of 8 here).
    const uint64_t iatStart = off;
    for (std::size_t i = 0; i < n; ++i) {
        iatOff[i] = off;
        off += 8 * (static_cast<uint64_t>(libraries[i].functions.size()) + 1);
    }
    const uint64_t iatEnd = off;
    // 4. Hint/name entries, each starting at an even offset.
    for (std::size_t i = 0; i < n; ++i) {
        hintOff[i].resize(libraries[i].functions.size());
        for (std::size_t j = 0; j < libraries[i].functions.size(); ++j) {
            off = alignUp(off, 2);
            hintOff[i][j] = off;
            off += 2 + libraries[i].functions[j].size() + 1;
        }
    }
    // 5. DLL name strings.
    for (std::size_t i = 0; i < n; ++i) {
        dllNameOff[i] = off;
        off += libraries[i].dll.size() + 1;
    }
    const uint64_t total = off;
    if (total > kU32Max || static_cast<uint64_t>(baseRva) + total > kRvaSpaceEnd) {
        fail("import tables (" + hex64(total) + " bytes) overflow the 32-bit RVA space");
    }

    auto rvaOf = [baseRva](uint64_t offset) -> uint32_t {
        return static_cast<uint32_t>(static_cast<uint64_t>(baseRva) + offset);
    };

    std::vector<uint8_t> bytes(static_cast<std::size_t>(total), 0);
    ImportBuild out;
    out.dirSize = static_cast<uint32_t>(20 * (static_cast<uint64_t>(n) + 1));
    out.iatRva = rvaOf(iatStart);
    out.iatSize = static_cast<uint32_t>(iatEnd - iatStart);

    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t d = i * 20;
        putU32(bytes, d + 0, rvaOf(iltOff[i]));       // OriginalFirstThunk (ILT)
        putU32(bytes, d + 4, 0);                      // TimeDateStamp
        putU32(bytes, d + 8, 0);                      // ForwarderChain
        putU32(bytes, d + 12, rvaOf(dllNameOff[i]));  // Name
        putU32(bytes, d + 16, rvaOf(iatOff[i]));      // FirstThunk (IAT)
        // The zero terminator at n*20 is already present.
    }
    for (std::size_t i = 0; i < n; ++i) {
        const ImportLibrary& lib = libraries[i];
        for (std::size_t j = 0; j < lib.functions.size(); ++j) {
            const uint32_t hintRva = rvaOf(hintOff[i][j]);
            // ILT and IAT start out with identical pointers to hint/name entries.
            putU64(bytes, static_cast<std::size_t>(iltOff[i] + 8 * j), hintRva);
            putU64(bytes, static_cast<std::size_t>(iatOff[i] + 8 * j), hintRva);
            const std::size_t h = static_cast<std::size_t>(hintOff[i][j]);
            // WORD hint = 0 at h..h+1 (already zero), name at h+2, NUL after it.
            std::memcpy(bytes.data() + h + 2, lib.functions[j].data(), lib.functions[j].size());
            out.slots.push_back(ImportSlot{lib.dll, lib.functions[j],
                                           rvaOf(iatOff[i] + 8 * j), hintRva});
        }
        const std::size_t d = static_cast<std::size_t>(dllNameOff[i]);
        std::memcpy(bytes.data() + d, lib.dll.data(), lib.dll.size());
    }
    out.bytes = std::move(bytes);
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// Standalone helpers
// ---------------------------------------------------------------------------

int32_t ripRelativeDisplacement(uint32_t nextRva, uint32_t targetRva) {
    const int64_t diff = static_cast<int64_t>(targetRva) - static_cast<int64_t>(nextRva);
    if (diff < std::numeric_limits<int32_t>::min() || diff > std::numeric_limits<int32_t>::max()) {
        fail("RIP-relative displacement from next-instruction RVA " + hex64(nextRva) + " to " +
             hex64(targetRva) + " does not fit in a signed 32-bit rel32");
    }
    return static_cast<int32_t>(diff);
}

std::array<uint8_t, 6> makeImportStub(uint32_t stubRva, uint32_t iatRva) {
    if (iatRva % 8 != 0) {
        fail("import stub target RVA " + hex64(iatRva) + " is not 8-byte aligned");
    }
    if (stubRva > kU32Max - 6) {
        fail("import stub RVA " + hex64(stubRva) +
             " leaves no room for a 6-byte instruction in the 32-bit RVA space");
    }
    // The stub jmp is 6 bytes long, so RIP after it is stubRva + 6.
    const uint32_t u = static_cast<uint32_t>(ripRelativeDisplacement(stubRva + 6, iatRva));
    return {0xFF,
            0x25,
            static_cast<uint8_t>(u & 0xFF),
            static_cast<uint8_t>((u >> 8) & 0xFF),
            static_cast<uint8_t>((u >> 16) & 0xFF),
            static_cast<uint8_t>((u >> 24) & 0xFF)};
}

std::vector<uint8_t> buildBaseRelocSection(std::vector<uint32_t> rvas) {
    for (uint32_t rva : rvas) {
        if (rva % 8 != 0) {
            fail("base relocation RVA " + hex64(rva) + " is not 8-byte aligned");
        }
        if (rva > kU32Max - 7) {
            fail("base relocation RVA " + hex64(rva) + " is outside the 32-bit RVA space");
        }
    }
    std::sort(rvas.begin(), rvas.end());
    for (std::size_t i = 1; i < rvas.size(); ++i) {
        if (rvas[i] == rvas[i - 1]) fail("duplicate base relocation RVA " + hex64(rvas[i]));
    }

    std::vector<uint8_t> out;
    std::size_t i = 0;
    while (i < rvas.size()) {
        const uint32_t page = rvas[i] & ~0xFFFu;
        std::size_t j = i;
        while (j < rvas.size() && (rvas[j] & ~0xFFFu) == page) ++j;
        const std::size_t count = j - i;
        // BlockSize must be a multiple of 4; each DIR64 entry is one WORD.
        const bool pad = (count % 2) != 0;
        const uint32_t blockSize =
            static_cast<uint32_t>(8 + 2 * (count + (pad ? 1u : 0u)));
        appendU32(out, page);
        appendU32(out, blockSize);
        for (std::size_t k = i; k < j; ++k) {
            appendU16(out, static_cast<uint16_t>((kRelBasedDir64 << 12) |
                                                 (rvas[k] & 0xFFFu)));
        }
        if (pad) appendU16(out, kRelBasedAbsolute);
        i = j;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Layout queries
// ---------------------------------------------------------------------------

const SectionLayout& Layout::section(std::string_view name) const {
    for (const SectionLayout& s : sections) {
        if (s.name == name) return s;
    }
    fail("unknown section: " + shortName(std::string(name)));
}

uint32_t Layout::sectionRva(std::string_view name) const { return section(name).rva; }

uint32_t Layout::iatRva(std::string_view library, std::string_view function) const {
    for (const ImportSlot& slot : imports) {
        if (asciiIEquals(slot.library, library) && slot.function == function) {
            return slot.iatRva;
        }
    }
    fail("import not found: " + shortName(std::string(library)) + "!" +
         shortName(std::string(function)));
}

std::array<uint8_t, 6> Layout::importStub(uint32_t stubRva, std::string_view library,
                                          std::string_view function) const {
    return makeImportStub(stubRva, iatRva(library, function));
}

// ---------------------------------------------------------------------------
// Builder
// ---------------------------------------------------------------------------

struct Builder::Planned {
    Layout layout;
    std::vector<uint8_t> idata;
    std::vector<uint8_t> reloc;
    std::size_t idataIndex = static_cast<std::size_t>(-1);
    std::size_t relocIndex = static_cast<std::size_t>(-1);
};

Builder::Builder(Options options) : options_(options) { validateOptions(options_); }

void Builder::checkNewSectionName(const std::string& name) const {
    if (name.empty()) fail("section name must not be empty");
    if (name.size() > kMaxSectionNameLength) {
        fail("section name is too long (" + std::to_string(name.size()) + " bytes, maximum " +
             std::to_string(kMaxSectionNameLength) + "): " + shortName(name));
    }
    if (name.find('\0') != std::string::npos) {
        fail("section name must not contain NUL bytes: " + shortName(name));
    }
    if (name == ".idata" || name == ".reloc") {
        fail("section name " + name + " is reserved for writer-generated sections");
    }
    for (const UserSection& s : sections_) {
        if (s.name == name) fail("duplicate section name: " + name);
    }
}

SectionId Builder::addSection(std::string name, uint32_t characteristics,
                              std::vector<uint8_t> data, uint64_t virtualSize) {
    checkNewSectionName(name);
    if (data.empty()) {
        fail("section " + name + " is empty; use addBss() for uninitialized sections");
    }
    if (data.size() > kU32Max) fail("section " + name + ": data size overflows 32 bits");
    if (virtualSize == 0) {
        virtualSize = data.size();
    } else if (virtualSize < data.size()) {
        fail("section " + name + ": virtual size " + hex64(virtualSize) +
             " is smaller than its " + std::to_string(data.size()) + " initialized bytes");
    }
    if (virtualSize > kU32Max) {
        fail("section " + name + ": virtual size " + hex64(virtualSize) + " overflows 32 bits");
    }
    validateCharacteristics(characteristics, false, name);
    const uint64_t raw = alignUp(data.size(), options_.fileAlignment);
    if (raw > kU32Max) fail("section " + name + ": raw size overflows 32 bits");

    UserSection s;
    s.name = std::move(name);
    s.characteristics = characteristics;
    s.data = std::move(data);
    s.virtualSize = static_cast<uint32_t>(virtualSize);
    sections_.push_back(std::move(s));
    return static_cast<SectionId>(sections_.size() - 1);
}

SectionId Builder::addBss(std::string name, uint64_t virtualSize, uint32_t characteristics) {
    checkNewSectionName(name);
    if (virtualSize == 0 || virtualSize > kU32Max) {
        fail("section " + name + ": uninitialized size " + hex64(virtualSize) +
             " must be between 1 and 0xFFFFFFFF bytes");
    }
    validateCharacteristics(characteristics, true, name);

    UserSection s;
    s.name = std::move(name);
    s.characteristics = characteristics;
    s.virtualSize = static_cast<uint32_t>(virtualSize);
    sections_.push_back(std::move(s));
    return static_cast<SectionId>(sections_.size() - 1);
}

void Builder::addImports(const std::string& library, const std::vector<std::string>& functions) {
    validateImportLibraryName(library);
    if (functions.empty()) {
        fail("import library " + shortName(library) + " has no functions");
    }
    for (const std::string& function : functions) validateImportFunctionName(function, library);

    std::vector<ImportLibrary> merged = imports_;  // transactional: commit after all checks
    addLibraryNormalized(merged, library, functions);
    imports_ = std::move(merged);
}

void Builder::setImports(const std::vector<ImportLibrary>& libraries) {
    std::vector<ImportLibrary> normalized;
    for (const ImportLibrary& lib : libraries) {
        validateImportLibraryName(lib.dll);
        if (lib.functions.empty()) {
            fail("import library " + shortName(lib.dll) + " has no functions");
        }
        for (const std::string& function : lib.functions) {
            validateImportFunctionName(function, lib.dll);
        }
    }
    for (const ImportLibrary& lib : libraries) {
        addLibraryNormalized(normalized, lib.dll, lib.functions);
    }
    imports_ = std::move(normalized);
}

void Builder::setEntry(SectionId section, uint64_t offset) {
    if (section >= sections_.size()) {
        fail("entry references invalid section id " + std::to_string(section));
    }
    const UserSection& s = sections_[section];
    if ((s.characteristics & kScnCntCode) == 0 ||
        (s.characteristics & kScnMemExecute) == 0) {
        fail("entry section " + s.name + " must be code and executable (CNT_CODE + MEM_EXECUTE)");
    }
    if (offset >= s.data.size()) {
        fail("entry offset " + hex64(offset) + " is outside section " + s.name +
             "'s initialized bytes");
    }
    entrySection_ = section;
    entryOffset_ = offset;
}

void Builder::addReloc(SectionId section, uint64_t offset) {
    if (section >= sections_.size()) {
        fail("relocation references invalid section id " + std::to_string(section));
    }
    if (offset % 8 != 0) {
        fail("base relocation offset " + hex64(offset) + " in section " +
             sections_[section].name + " is not 8-byte aligned");
    }
    if (offset > kU32Max - 7) {
        fail("base relocation offset " + hex64(offset) + " overflows 32 bits");
    }
    relocOffsets_.emplace_back(section, offset);
}

void Builder::addRelocRva(uint32_t rva) {
    if (rva % 8 != 0) {
        fail("base relocation RVA " + hex64(rva) + " is not 8-byte aligned");
    }
    if (rva > kU32Max - 7) {
        fail("base relocation RVA " + hex64(rva) + " is outside the 32-bit RVA space");
    }
    relocRvas_.push_back(rva);
}

SectionId Builder::findSection(std::string_view name) const {
    for (std::size_t i = 0; i < sections_.size(); ++i) {
        if (sections_[i].name == name) return static_cast<SectionId>(i);
    }
    return kInvalidSection;
}

std::vector<uint8_t>& Builder::sectionData(SectionId section) {
    if (section >= sections_.size()) {
        fail("invalid section id " + std::to_string(section));
    }
    return sections_[section].data;
}

const std::vector<uint8_t>& Builder::sectionData(SectionId section) const {
    if (section >= sections_.size()) {
        fail("invalid section id " + std::to_string(section));
    }
    return sections_[section].data;
}

uint64_t Builder::sectionVirtualSize(SectionId section) const {
    if (section >= sections_.size()) {
        fail("invalid section id " + std::to_string(section));
    }
    return std::max<uint64_t>(sections_[section].virtualSize, sections_[section].data.size());
}

Builder::Planned Builder::compute() const {
    const uint64_t sectionAlignment = options_.sectionAlignment;
    const uint64_t fileAlignment = options_.fileAlignment;

    if (sections_.empty()) fail("at least one section is required");
    if (sections_.size() > 0xFFFF) {
        fail("too many sections: " + std::to_string(sections_.size()) +
             " exceeds the 16-bit COFF section count");
    }

    struct Pending {
        SectionLayout layout;
        enum class Source { User, Idata, Reloc };
        Source source = Source::User;
        std::size_t userIndex = 0;
        uint32_t initBytes = 0;  // caller-visible initialized bytes
    };
    std::vector<Pending> pending;
    pending.reserve(sections_.size() + 2);

    // Caller sections: effective sizes and characteristics consistency.
    for (std::size_t i = 0; i < sections_.size(); ++i) {
        const UserSection& s = sections_[i];
        if (s.data.size() > kU32Max) {
            fail("section " + s.name + ": initialized data size overflows 32 bits");
        }
        const uint64_t virtualSize = std::max<uint64_t>(s.virtualSize, s.data.size());
        if (virtualSize == 0 || virtualSize > kU32Max) {
            fail("section " + s.name + ": virtual size " + hex64(virtualSize) + " is not valid");
        }
        const bool uninitialized = s.data.empty();
        validateCharacteristics(s.characteristics, uninitialized, s.name);
        const uint64_t rawSize =
            s.data.empty() ? 0 : alignUp(s.data.size(), fileAlignment);
        if (rawSize > kU32Max) {
            fail("section " + s.name + ": raw size " + hex64(rawSize) + " overflows 32 bits");
        }
        Pending p;
        p.layout.name = s.name;
        p.layout.characteristics = s.characteristics;
        p.layout.virtualSize = static_cast<uint32_t>(virtualSize);
        p.layout.rawSize = static_cast<uint32_t>(rawSize);
        p.source = Pending::Source::User;
        p.userIndex = i;
        p.initBytes = static_cast<uint32_t>(s.data.size());
        pending.push_back(std::move(p));
    }

    // Assign RVAs in emission order.  `nextRva` is always section-aligned.
    uint64_t nextRva = sectionAlignment;
    auto assignRva = [&](Pending& p) {
        if (nextRva > kU32Max) {
            fail("image layout overflows the 32-bit RVA space before section " + p.layout.name);
        }
        p.layout.rva = static_cast<uint32_t>(nextRva);
        const uint64_t end = nextRva + p.layout.virtualSize;
        if (end > kRvaSpaceEnd) {
            fail("section " + p.layout.name + ": virtual range " + hex64(nextRva) + "+" +
                 hex64(p.layout.virtualSize) + " exceeds the 32-bit RVA space");
        }
        nextRva = alignUp(end, sectionAlignment);
    };
    for (Pending& p : pending) assignRva(p);

    Planned out;
    out.layout.imageBase = options_.imageBase;

    // Generated .idata section (right after caller sections, before .reloc).
    if (!imports_.empty()) {
        if (nextRva > kU32Max) fail("no 32-bit RVA space left for the .idata section");
        const uint32_t idataRva = static_cast<uint32_t>(nextRva);
        ImportBuild ib = buildImportSection(imports_, idataRva);
        const uint64_t rawSize = alignUp(ib.bytes.size(), fileAlignment);
        if (rawSize > kU32Max) fail(".idata: raw size " + hex64(rawSize) + " overflows 32 bits");
        Pending p;
        p.layout.name = ".idata";
        p.layout.characteristics = kIdataCharacteristics;
        p.layout.virtualSize = static_cast<uint32_t>(ib.bytes.size());
        p.layout.rawSize = static_cast<uint32_t>(rawSize);
        p.source = Pending::Source::Idata;
        p.initBytes = static_cast<uint32_t>(ib.bytes.size());
        assignRva(p);
        out.idataIndex = pending.size();
        out.layout.importDirRva = p.layout.rva;
        out.layout.importDirSize = ib.dirSize;
        out.layout.iatDirRva = ib.iatRva;
        out.layout.iatDirSize = ib.iatSize;
        out.layout.imports = std::move(ib.slots);
        out.idata = std::move(ib.bytes);
        pending.push_back(std::move(p));
    }

    // Resolve and validate base-relocation sites.
    std::vector<uint32_t> relocRvas;
    relocRvas.reserve(relocOffsets_.size() + relocRvas_.size());
    for (const auto& site : relocOffsets_) {
        const SectionId sid = site.first;
        const uint64_t offset = site.second;
        if (sid >= sections_.size()) {
            fail("relocation references invalid section id " + std::to_string(sid));
        }
        if (offset % 8 != 0) {
            fail("base relocation offset " + hex64(offset) + " in section " +
                 sections_[sid].name + " is not 8-byte aligned");
        }
        if (offset > kU32Max - 7) {
            fail("base relocation offset " + hex64(offset) + " overflows 32 bits");
        }
        const uint64_t rva = static_cast<uint64_t>(pending[sid].layout.rva) + offset;
        if (rva > kU32Max) fail("base relocation RVA overflows 32 bits");
        relocRvas.push_back(static_cast<uint32_t>(rva));
    }
    relocRvas.insert(relocRvas.end(), relocRvas_.begin(), relocRvas_.end());

    auto validateRelocSite = [&](uint32_t rva) {
        if (rva % 8 != 0) {
            fail("base relocation RVA " + hex64(rva) + " is not 8-byte aligned");
        }
        if (rva > 0xFFFFFFF8u) {
            fail("base relocation RVA " + hex64(rva) + " is outside the 32-bit RVA space");
        }
        // The relocated qword must be stored in caller-provided initialized
        // bytes; zero-filled .bss, virtual tails and generated tables are not
        // valid relocation sites.
        for (std::size_t i = 0; i < sections_.size(); ++i) {
            const Pending& p = pending[i];
            if (rva < p.layout.rva) continue;
            const uint64_t rel = static_cast<uint64_t>(rva) - p.layout.rva;
            if (rel + 8 <= p.initBytes) return;
        }
        fail("base relocation RVA " + hex64(rva) +
             " does not fall inside initialized bytes of a caller section");
    };
    for (uint32_t rva : relocRvas) validateRelocSite(rva);

    const std::vector<uint8_t> relocBytes = buildBaseRelocSection(relocRvas);
    if (!relocBytes.empty()) {
        if (nextRva > kU32Max) fail("no 32-bit RVA space left for the .reloc section");
        const uint64_t rawSize = alignUp(relocBytes.size(), fileAlignment);
        if (rawSize > kU32Max) fail(".reloc: raw size " + hex64(rawSize) + " overflows 32 bits");
        Pending p;
        p.layout.name = ".reloc";
        p.layout.characteristics = kRelocCharacteristics;
        p.layout.virtualSize = static_cast<uint32_t>(relocBytes.size());
        p.layout.rawSize = static_cast<uint32_t>(rawSize);
        p.source = Pending::Source::Reloc;
        p.initBytes = static_cast<uint32_t>(relocBytes.size());
        assignRva(p);
        out.relocIndex = pending.size();
        out.layout.relocDirRva = p.layout.rva;
        out.layout.relocDirSize = p.layout.virtualSize;
        out.reloc = relocBytes;
        pending.push_back(std::move(p));
    }

    // Entry point.
    if (entrySection_ == kInvalidSection) fail("entry point is not set");
    if (entrySection_ >= sections_.size()) {
        fail("entry references invalid section id " + std::to_string(entrySection_));
    }
    {
        const UserSection& es = sections_[entrySection_];
        if ((es.characteristics & kScnCntCode) == 0 ||
            (es.characteristics & kScnMemExecute) == 0) {
            fail("entry section " + es.name +
                 " must be code and executable (CNT_CODE + MEM_EXECUTE)");
        }
        if (entryOffset_ >= es.data.size()) {
            fail("entry offset " + hex64(entryOffset_) + " is outside section " + es.name +
                 "'s initialized bytes");
        }
        const uint64_t entryRva =
            static_cast<uint64_t>(pending[entrySection_].layout.rva) + entryOffset_;
        if (entryRva > kU32Max) fail("entry RVA overflows 32 bits");
        out.layout.entryRva = static_cast<uint32_t>(entryRva);
    }

    // Aggregate header sizes and BaseOfCode.
    uint64_t codeRaw = 0;
    uint64_t initializedRaw = 0;
    uint64_t uninitializedVirtual = 0;
    bool haveBaseOfCode = false;
    uint32_t baseOfCode = 0;
    for (const Pending& p : pending) {
        const uint32_t c = p.layout.characteristics;
        if ((c & kScnCntCode) != 0) {
            codeRaw += p.layout.rawSize;
            if (!haveBaseOfCode) {
                haveBaseOfCode = true;
                baseOfCode = p.layout.rva;
            }
        }
        if ((c & kScnCntInitializedData) != 0) initializedRaw += p.layout.rawSize;
        if ((c & kScnCntUninitializedData) != 0) uninitializedVirtual += p.layout.virtualSize;
    }
    if (!haveBaseOfCode) fail("image has no code section (CNT_CODE)");
    if (codeRaw > kU32Max) fail("SizeOfCode overflows 32 bits");
    if (initializedRaw > kU32Max) fail("SizeOfInitializedData overflows 32 bits");
    if (uninitializedVirtual > kU32Max) fail("SizeOfUninitializedData overflows 32 bits");
    out.layout.baseOfCode = baseOfCode;
    out.layout.sizeOfCode = static_cast<uint32_t>(codeRaw);
    out.layout.sizeOfInitializedData = static_cast<uint32_t>(initializedRaw);
    out.layout.sizeOfUninitializedData = static_cast<uint32_t>(uninitializedVirtual);

    // SizeOfImage is the end of the last section rounded up to SectionAlignment.
    if (nextRva > kU32Max || nextRva < sectionAlignment) {
        fail("SizeOfImage " + hex64(nextRva) + " overflows 32 bits (image too large)");
    }
    out.layout.sizeOfImage = static_cast<uint32_t>(nextRva);

    // Header size: 0x80 DOS+stub + 4 PE signature + 20 COFF + 240 optional
    // header (including 16 data directories) + 40 per section header.
    if (pending.size() > 0xFFFF) fail("too many sections: " + std::to_string(pending.size()));
    const uint64_t headerBytes =
        0x80 + 4 + 20 + 240 + 40 * static_cast<uint64_t>(pending.size());
    const uint64_t sizeOfHeaders = alignUp(headerBytes, fileAlignment);
    if (sizeOfHeaders > sectionAlignment) {
        fail("too many sections: header size " + hex64(sizeOfHeaders) +
             " exceeds SectionAlignment " + hex64(sectionAlignment));
    }
    if (sizeOfHeaders > kU32Max) fail("SizeOfHeaders overflows 32 bits");
    out.layout.sizeOfHeaders = static_cast<uint32_t>(sizeOfHeaders);

    // Raw file layout: headers, then raw sections in RVA order.
    uint64_t fileOffset = sizeOfHeaders;
    for (Pending& p : pending) {
        if (p.layout.rawSize == 0) {
            p.layout.rawOffset = 0;
            continue;
        }
        if (fileOffset > kU32Max) fail("file offset overflows 32 bits");
        p.layout.rawOffset = static_cast<uint32_t>(fileOffset);
        fileOffset += p.layout.rawSize;
        if (fileOffset > kU32Max) {
            fail("file size " + hex64(fileOffset) + " overflows 32 bits");
        }
    }
    out.layout.fileSize = static_cast<uint32_t>(fileOffset);

    // Effective COFF / Dll characteristics depend on whether relocations exist.
    uint16_t coff = static_cast<uint16_t>(kFileExecutableImage | kFileLargeAddressAware);
    uint16_t dll = options_.dllCharacteristics;
    if (relocRvas.empty()) {
        coff = static_cast<uint16_t>(coff | kFileRelocsStripped);
        dll = static_cast<uint16_t>(dll & ~(kDllDynamicBase | kDllHighEntropyVa));
    }
    out.layout.coffCharacteristics = coff;
    out.layout.dllCharacteristics = dll;

    if (options_.imageBase > std::numeric_limits<uint64_t>::max() - out.layout.sizeOfImage) {
        fail("ImageBase + SizeOfImage overflows 64 bits");
    }

    out.layout.sections.reserve(pending.size());
    for (Pending& p : pending) out.layout.sections.push_back(std::move(p.layout));
    return out;
}

Layout Builder::plan() const { return compute().layout; }

Image Builder::build() const {
    Planned planned = compute();
    const Layout& layout = planned.layout;
    std::vector<uint8_t> bytes(layout.fileSize, 0);

    // --- DOS header (64 bytes) and stub (64 bytes) -------------------------
    // Standard MZ header; e_lfanew at 0x3C points at 0x80.
    putU16(bytes, 0x00, 0x5A4D);  // e_magic "MZ"
    putU16(bytes, 0x02, 0x0090);  // e_cblp
    putU16(bytes, 0x04, 0x0003);  // e_cp
    putU16(bytes, 0x08, 0x0004);  // e_cparhdr
    putU16(bytes, 0x0C, 0xFFFF);  // e_maxalloc
    putU16(bytes, 0x10, 0x00B8);  // e_sp
    putU16(bytes, 0x18, 0x0040);  // e_lfarlc
    putU32(bytes, 0x3C, kPeHeaderOffset);
    static constexpr uint8_t kDosStub[64] = {
        0x0E, 0x1F, 0xBA, 0x0E, 0x00, 0xB4, 0x09, 0xCD,  // mov dx,msg; mov ah,9; int 21h
        0x21, 0xB8, 0x01, 0x4C, 0xCD, 0x21, 0x54, 0x68,  // mov ax,4C01h; int 21h; "Th"
        0x69, 0x73, 0x20, 0x70, 0x72, 0x6F, 0x67, 0x72,  // "is progr"
        0x61, 0x6D, 0x20, 0x63, 0x61, 0x6E, 0x6E, 0x6F,  // "am canno"
        0x74, 0x20, 0x62, 0x65, 0x20, 0x72, 0x75, 0x6E,  // "t be run"
        0x20, 0x69, 0x6E, 0x20, 0x44, 0x4F, 0x53, 0x20,  // " in DOS "
        0x6D, 0x6F, 0x64, 0x65, 0x2E, 0x0D, 0x0D, 0x0A,  // "mode.\r\r\n"
        0x24, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // "$" + zero pad
    };
    checkWrite(bytes, 0x40, sizeof(kDosStub));
    std::memcpy(bytes.data() + 0x40, kDosStub, sizeof(kDosStub));

    // --- PE signature + COFF FileHeader ------------------------------------
    const std::size_t peOffset = kPeHeaderOffset;
    putU32(bytes, peOffset, 0x00004550u);  // "PE\0\0"
    const std::size_t coff = peOffset + 4;
    putU16(bytes, coff + 0, 0x8664);       // IMAGE_FILE_MACHINE_AMD64
    putU16(bytes, coff + 2, static_cast<uint16_t>(layout.sections.size()));
    putU32(bytes, coff + 4, 0);            // TimeDateStamp (deterministic)
    putU32(bytes, coff + 8, 0);            // PointerToSymbolTable
    putU32(bytes, coff + 12, 0);           // NumberOfSymbols
    putU16(bytes, coff + 16, 240);         // SizeOfOptionalHeader
    putU16(bytes, coff + 18, layout.coffCharacteristics);

    // --- OptionalHeader64 (240 bytes incl. 16 data directories) ------------
    const std::size_t opt = coff + 20;
    putU16(bytes, opt + 0, 0x20B);  // PE32+ magic
    putU8(bytes, opt + 2, options_.linkerMajorVersion);
    putU8(bytes, opt + 3, options_.linkerMinorVersion);
    putU32(bytes, opt + 4, layout.sizeOfCode);
    putU32(bytes, opt + 8, layout.sizeOfInitializedData);
    putU32(bytes, opt + 12, layout.sizeOfUninitializedData);
    putU32(bytes, opt + 16, layout.entryRva);
    putU32(bytes, opt + 20, layout.baseOfCode);
    putU64(bytes, opt + 24, options_.imageBase);
    putU32(bytes, opt + 32, options_.sectionAlignment);
    putU32(bytes, opt + 36, options_.fileAlignment);
    putU16(bytes, opt + 40, options_.osMajorVersion);
    putU16(bytes, opt + 42, options_.osMinorVersion);
    putU16(bytes, opt + 44, options_.imageMajorVersion);
    putU16(bytes, opt + 46, options_.imageMinorVersion);
    putU16(bytes, opt + 48, options_.subsystemMajorVersion);
    putU16(bytes, opt + 50, options_.subsystemMinorVersion);
    putU32(bytes, opt + 52, 0);  // Win32VersionValue
    putU32(bytes, opt + 56, layout.sizeOfImage);
    putU32(bytes, opt + 60, layout.sizeOfHeaders);
    putU32(bytes, opt + 64, 0);  // CheckSum (not required for user-mode images)
    putU16(bytes, opt + 68, options_.subsystem);
    putU16(bytes, opt + 70, layout.dllCharacteristics);
    putU64(bytes, opt + 72, options_.stackReserve);
    putU64(bytes, opt + 80, options_.stackCommit);
    putU64(bytes, opt + 88, options_.heapReserve);
    putU64(bytes, opt + 96, options_.heapCommit);
    putU32(bytes, opt + 104, 0);   // LoaderFlags
    putU32(bytes, opt + 108, 16);  // NumberOfRvaAndSizes

    // Data directories (each RVA, Size).  Only import [1], base reloc [5] and
    // IAT [12] are populated; all others remain zero.
    const std::size_t dirs = opt + 112;
    if (layout.importDirRva != 0 || layout.importDirSize != 0) {
        putU32(bytes, dirs + 1 * 8 + 0, layout.importDirRva);
        putU32(bytes, dirs + 1 * 8 + 4, layout.importDirSize);
    }
    if (layout.relocDirRva != 0 || layout.relocDirSize != 0) {
        putU32(bytes, dirs + 5 * 8 + 0, layout.relocDirRva);
        putU32(bytes, dirs + 5 * 8 + 4, layout.relocDirSize);
    }
    if (layout.iatDirRva != 0 || layout.iatDirSize != 0) {
        putU32(bytes, dirs + 12 * 8 + 0, layout.iatDirRva);
        putU32(bytes, dirs + 12 * 8 + 4, layout.iatDirSize);
    }

    // --- Section table ------------------------------------------------------
    const std::size_t sectionTable = opt + 240;
    for (std::size_t i = 0; i < layout.sections.size(); ++i) {
        const SectionLayout& s = layout.sections[i];
        if (s.name.empty() || s.name.size() > kMaxSectionNameLength) {
            throw std::logic_error("pe64: internal section name does not fit Name[8]");
        }
        const std::size_t e = sectionTable + 40 * i;
        for (std::size_t j = 0; j < s.name.size(); ++j) {
            putU8(bytes, e + j, static_cast<uint8_t>(s.name[j]));
        }
        putU32(bytes, e + 8, s.virtualSize);
        putU32(bytes, e + 12, s.rva);
        putU32(bytes, e + 16, s.rawSize);
        putU32(bytes, e + 20, s.rawOffset);
        putU32(bytes, e + 24, 0);  // PointerToRelocations
        putU32(bytes, e + 28, 0);  // PointerToLinenumbers
        putU16(bytes, e + 32, 0);  // NumberOfRelocations
        putU16(bytes, e + 34, 0);  // NumberOfLinenumbers
        putU32(bytes, e + 36, s.characteristics);
    }

    // --- Section contents (raw padding stays zero) --------------------------
    for (std::size_t i = 0; i < layout.sections.size(); ++i) {
        const SectionLayout& s = layout.sections[i];
        if (s.rawSize == 0) continue;  // .bss: nothing in the file
        const std::vector<uint8_t>* content = nullptr;
        if (i < sections_.size()) {
            content = &sections_[i].data;
        } else if (i == planned.idataIndex) {
            content = &planned.idata;
        } else if (i == planned.relocIndex) {
            content = &planned.reloc;
        } else {
            throw std::logic_error("pe64: internal section content mapping is inconsistent");
        }
        if (content->size() > s.virtualSize || content->size() > s.rawSize) {
            throw std::logic_error("pe64: section content does not fit its computed layout");
        }
        if (static_cast<uint64_t>(s.rawOffset) + content->size() > bytes.size()) {
            throw std::logic_error("pe64: section content lies outside the output file");
        }
        if (!content->empty()) {
            std::memcpy(bytes.data() + s.rawOffset, content->data(), content->size());
        }
    }

    return Image{std::move(bytes), std::move(planned.layout)};
}

}  // namespace pe64
