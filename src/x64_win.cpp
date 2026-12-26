// PE64 (x86-64 Windows) image builder for the Hydrogen x64 assembler.
//
// This is the Windows counterpart of Asm::buildElf(): it takes the emitted
// code/data, appends one 8-byte import stub slot per imported function to
// .text, resolves every assembler fixup against PE RVAs and hands the result
// to the standalone pe64::Builder (src/pe64.*) for the PE32+ headers, import
// tables and section serialisation.  The H-to-H ABI and the instruction
// stream are unchanged; only the OS imports use the Win64 calling convention
// (arranged by the runtime emitters in src/x64_runtime.cpp).
//
// Import stubs: each imported function gets the synthetic code label
// `__imp_<function>` bound to its 8-byte slot at the end of .text.  The slot
// holds the 6-byte `FF 25 rel32` IAT thunk produced by
// pe64::Layout::importStub() followed by two NOPs, so `call __imp_<function>`
// (a normal Branch32 fixup emitted by the runtime) lands on the thunk.
//
// Fixups:
//   * Branch32: target must be a code label or an import label; disp32 is
//     targetRva - nextRva.
//   * Rip32: target may be a code label, an import label or a data label;
//     disp32 is targetRva - nextRva where nextRva = RVA of the field + 4.
//   * Abs64: requires an 8-byte-aligned field in the code stream (the pe64
//     writer only accepts 8-byte-aligned DIR64 sites).  The field is written
//     with the target's preferred VA and registered with Builder::addReloc().
//     The Windows target avoids Abs64 entirely by enabling
//     Asm::setRipRelativeAbs(true) in the code generator, which turns
//     movAbs() into a RIP-relative lea; an unaligned Abs64 is rejected with a
//     clear error.

#include "x64.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "pe64.hpp"

namespace x64 {

namespace {

uint64_t alignUp64(uint64_t value, uint64_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

char lowerAscii(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string lowerAsciiString(std::string s) {
    for (char& c : s) c = lowerAscii(c);
    return s;
}

void putU32(std::vector<uint8_t>& bytes, size_t at, uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        bytes[at + static_cast<size_t>(i)] =
            static_cast<uint8_t>((value >> (8 * i)) & 0xFF);
    }
}

void putU64(std::vector<uint8_t>& bytes, size_t at, uint64_t value) {
    for (int i = 0; i < 8; ++i) {
        bytes[at + static_cast<size_t>(i)] =
            static_cast<uint8_t>((value >> (8 * i)) & 0xFF);
    }
}

}  // namespace

Asm::Pe64Image Asm::buildPe64(const std::string& entryLabel,
                              const std::vector<pe64::ImportLibrary>& imports,
                              const pe64::Options& options) {
    // ---- entry validation (mirrors buildElf) -----------------------------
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
    if (entryOffset > 0xFFFFFFFFull) {
        throw std::runtime_error("x64 assembler: entry label offset is too large for PE64");
    }

    // ---- flatten imports into 8-byte stub slots --------------------------
    // Synthetic labels are keyed by function name only ("__imp_<function>"),
    // so the same function may not be imported from two different DLLs.
    std::map<std::string, uint32_t> importLabels;  // "__imp_fn" -> .text offset
    std::map<std::string, std::string> importOwner;  // label -> lowercased DLL
    std::vector<Pe64ImportSlot> slots;
    std::vector<std::string> slotLibraries;
    const uint64_t stubBase = alignUp64(codeBytes, 8);
    if (stubBase > 0xFFFFFFFFull) {
        throw std::runtime_error("x64 assembler: .text is too large for PE64");
    }
    for (const pe64::ImportLibrary& lib : imports) {
        const std::string libKey = lowerAsciiString(lib.dll);
        for (const std::string& fn : lib.functions) {
            const std::string label = "__imp_" + fn;
            auto owner = importOwner.find(label);
            if (owner != importOwner.end()) {
                if (owner->second != libKey) {
                    throw std::runtime_error(
                        "x64 Windows PE: import symbol '" + label +
                        "' is requested from two different DLLs ('" + owner->second + "' and '" +
                        libKey + "'); import names must be unique across DLLs");
                }
                continue;  // duplicate function in the same DLL: pe64 merges it too
            }
            if (codeLabels.find(label) != codeLabels.end() ||
                dataLabels.find(label) != dataLabels.end()) {
                throw std::runtime_error("x64 Windows PE: import symbol '" + label +
                                         "' collides with an emitted label");
            }
            const uint64_t stubOffset = stubBase + 8ull * slots.size();
            if (stubOffset + 8 > 0xFFFFFFFFull) {
                throw std::runtime_error("x64 assembler: .text is too large for PE64");
            }
            importOwner[label] = libKey;
            importLabels[label] = static_cast<uint32_t>(stubOffset);
            Pe64ImportSlot slot;
            slot.library = lib.dll;
            slot.function = fn;
            slot.stubOffset = static_cast<uint32_t>(stubOffset);
            slots.push_back(std::move(slot));
            slotLibraries.push_back(lib.dll);
        }
    }
    const uint64_t textSize64 = stubBase + 8ull * slots.size();
    if (textSize64 > 0xFFFFFFFFull) {
        throw std::runtime_error("x64 assembler: .text is too large for PE64");
    }

    // ---- .text = code + alignment padding + stub slots -------------------
    std::vector<uint8_t> text;
    text.reserve(static_cast<size_t>(textSize64));
    text.insert(text.end(), code.begin(), code.end());
    text.resize(static_cast<size_t>(stubBase), 0xCC);
    static const uint8_t kSeedStub[8] = {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00, 0x90, 0x90};
    for (size_t i = 0; i < slots.size(); ++i) {
        text.insert(text.end(), kSeedStub, kSeedStub + sizeof kSeedStub);
    }

    // ---- register sections/imports/entry and compute RVAs ----------------
    pe64::Builder builder(options);
    const pe64::SectionId textId =
        builder.addSection(".text", pe64::kTextCharacteristics, std::move(text));
    pe64::SectionId dataId = pe64::kInvalidSection;
    if (!data.empty()) {
        dataId = builder.addSection(".data", pe64::kDataCharacteristics, data);
    }
    // Conservative GC data-segment bounds: bind h_data_lo/h_data_hi to the
    // .data section if the runtime did not already do so.  The GC root
    // scanner scans [h_data_lo, h_data_hi) inside the PE image's .data.
    if (dataLabels.find("h_data_lo") == dataLabels.end()) {
        dataLabels["h_data_lo"] = 0;
        dataLabels["h_data_hi"] = static_cast<int64_t>(data.size());
    }
    for (const pe64::ImportLibrary& lib : imports) {
        builder.addImports(lib.dll, lib.functions);
    }
    builder.setEntry(textId, entryOffset);
    const pe64::Layout layout = builder.plan();

    const uint32_t textRva = layout.sectionRva(".text");
    const uint32_t dataRva =
        dataId == pe64::kInvalidSection ? 0u : layout.sectionRva(".data");

    // Resolve a label to its final PE RVA.  Code labels come first (as in
    // buildElf), then synthetic import labels, then data labels.
    auto resolveRva = [&](const std::string& symbol, bool* isCode) -> uint32_t {
        auto cit = codeLabels.find(symbol);
        if (cit != codeLabels.end()) {
            if (isCode) *isCode = true;
            return textRva + static_cast<uint32_t>(cit->second);
        }
        auto iit = importLabels.find(symbol);
        if (iit != importLabels.end()) {
            if (isCode) *isCode = true;
            return textRva + iit->second;
        }
        auto dit = dataLabels.find(symbol);
        if (dit != dataLabels.end()) {
            if (isCode) *isCode = false;
            if (dataId == pe64::kInvalidSection) {
                throw std::runtime_error("x64 assembler: internal error: data label '" + symbol +
                                         "' referenced but no data was emitted");
            }
            return dataRva + static_cast<uint32_t>(dit->second);
        }
        if (symbol.rfind("__imp_", 0) == 0) {
            throw std::runtime_error(
                "x64 Windows PE: undefined import symbol '" + symbol +
                "' (add the function to the imports passed to buildPe64)");
        }
        throw std::runtime_error("x64 assembler: undefined symbol '" + symbol + "'");
    };

    // ---- patch the text section ------------------------------------------
    std::vector<uint8_t>& textBytes = builder.sectionData(textId);
    for (const Fixup& f : fixups_) {
        bool targetIsCode = false;
        const uint32_t targetRva = resolveRva(f.symbol, &targetIsCode);
        if (f.kind == Fixup::Kind::Abs64) {
            if (f.at + 8 > textBytes.size()) {
                throw std::runtime_error("x64 assembler: internal fixup offset out of range");
            }
            if (f.at % 8 != 0) {
                throw std::runtime_error(
                    "x64 Windows PE: absolute 64-bit address for '" + f.symbol +
                    "' at .text offset " + std::to_string(f.at) +
                    " is not 8-byte aligned; use Asm::setRipRelativeAbs(true) so movAbs() "
                    "emits a RIP-relative lea, or align the field");
            }
            putU64(textBytes, f.at, layout.preferredVa(targetRva));
            builder.addReloc(textId, f.at);
            continue;
        }
        if (f.kind == Fixup::Kind::Branch32 && !targetIsCode) {
            throw std::runtime_error("x64 assembler: branch/call target '" + f.symbol +
                                     "' is a data label, not code");
        }
        if (f.at + 4 > textBytes.size()) {
            throw std::runtime_error("x64 assembler: internal fixup offset out of range");
        }
        const int64_t nextRva = static_cast<int64_t>(textRva) + static_cast<int64_t>(f.at) + 4;
        const int64_t delta = static_cast<int64_t>(targetRva) - nextRva;
        if (delta < -0x80000000LL || delta > 0x7FFFFFFFLL) {
            throw std::runtime_error("x64 assembler: rel32 target '" + f.symbol +
                                     "' is out of range");
        }
        putU32(textBytes, f.at, static_cast<uint32_t>(static_cast<int32_t>(delta)));
    }

    // ---- patch import stubs (FF 25 rel32 -> IAT slot) ---------------------
    for (size_t i = 0; i < slots.size(); ++i) {
        const uint32_t stubRva = textRva + slots[i].stubOffset;
        const auto stub = layout.importStub(stubRva, slotLibraries[i], slots[i].function);
        if (static_cast<size_t>(slots[i].stubOffset) + stub.size() > textBytes.size()) {
            throw std::runtime_error("x64 assembler: internal error: import stub out of range");
        }
        std::copy(stub.begin(), stub.end(),
                  textBytes.begin() + static_cast<std::ptrdiff_t>(slots[i].stubOffset));
    }

    // ---- final build ------------------------------------------------------
    pe64::Image image = builder.build();
    const pe64::Layout& finalLayout = image.layout;
    Pe64Image out;
    out.bytes = std::move(image.bytes);
    out.entryRva = finalLayout.entryRva;
    out.entry = finalLayout.preferredVa(finalLayout.entryRva);
    out.textRva = finalLayout.sectionRva(".text");
    out.textSize = static_cast<uint32_t>(textSize64);
    out.dataRva = dataId == pe64::kInvalidSection ? 0u : finalLayout.sectionRva(".data");
    out.dataSize = static_cast<uint32_t>(data.size());
    out.importDirRva = finalLayout.importDirRva;
    out.importDirSize = finalLayout.importDirSize;
    out.relocDirRva = finalLayout.relocDirRva;
    out.relocDirSize = finalLayout.relocDirSize;
    out.imports = std::move(slots);
    for (Pe64ImportSlot& slot : out.imports) {
        slot.stubRva = out.textRva + slot.stubOffset;
        slot.iatRva = finalLayout.iatRva(slot.library, slot.function);
    }
    return out;
}

}  // namespace x64
