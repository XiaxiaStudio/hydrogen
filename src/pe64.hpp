#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Hydrogen PE32+ (64-bit Windows) executable image writer.
//
// Standalone, deterministic, dependency-free groundwork for a future x86-64
// Windows target.  The writer turns caller-provided section bytes, DLL import
// lists and DIR64 base-relocation sites into a complete PE32+ EXE image.  It
// does not encode x86-64 instructions, does not parse .lib/.def files, and
// does not run the Windows loader (see docs/PE64_DESIGN.md for the target
// contract, ABI assumptions, limitations and verification status).
//
// Image layout (defaults: ImageBase 0x140000000, SectionAlignment 0x1000,
// FileAlignment 0x200):
//
//   file offset 0x000   DOS header (64 bytes) + DOS stub (64 bytes); e_lfanew=0x80
//   file offset 0x080   "PE\0\0" + COFF FileHeader (20) + OptionalHeader64 (240)
//   file offset 0x188   section headers (40 bytes each)
//   ...                 zero padding up to SizeOfHeaders (FileAlignment aligned)
//   then                raw section data in RVA order, each FileAlignment aligned
//
//   RVA 0x1000 + k*SectionAlignment : sections, in registration order:
//       caller sections (.text, .rdata, .data, .bss, ...),
//       then generated .idata (when imports were added),
//       then generated .rsrc (when Options::addDefaultResources is true),
//       then generated .reloc (when base relocations were added).
//
// Sections:
//   * VirtualSize is the effective virtual size (>= initialized bytes);
//     SizeOfRawData is the initialized bytes rounded up to FileAlignment.
//     Sections without initialized bytes (addBss) have VirtualSize > 0,
//     SizeOfRawData = 0, PointerToRawData = 0 and are zero-filled by the
//     loader (".bss").  A section added with initialized bytes may declare a
//     larger virtual size to request trailing zero fill.
//   * All raw padding and header padding bytes are zero.
//
// Imports (generated .idata, read/write):
//   [Import Directory Table: 20 bytes per DLL + one zero terminator]
//   [all ILTs (OriginalFirstThunk): 8 bytes per function + one zero terminator]
//   [all IATs (FirstThunk), contiguous: 8 bytes per function + zero terminator]
//   [IMAGE_IMPORT_BY_NAME entries: WORD hint=0 + NUL-terminated name, each at
//    an even RVA]
//   [DLL name strings, NUL-terminated]
//   Each ILT/IAT thunk initially holds the RVA of the function's hint/name
//   entry (PE32+ 64-bit thunks; imports by name only, no ordinals/forwarders).
//   DLL names are matched case-insensitively and merged; DLL and function
//   names are deduplicated, keeping first-registration order.  Data
//   directories: [1] = descriptor table, [12] = all IATs including per-DLL
//   terminators.
//
// Base relocations (generated .reloc, read/discardable):
//   addReloc()/addRelocRva() declare the 8-byte-aligned RVAs of 64-bit fields
//   whose contents are absolute virtual addresses.  The writer only emits the
//   relocation entries; it does not fill the fields.  The caller must store
//   the target's *preferred virtual address* (ImageBase + target RVA, i.e.
//   Layout::preferredVa(targetRva)) in each field: at the preferred base the
//   value is already correct, and the Windows loader adds
//   (actual load base - ImageBase) to every listed DIR64 field when the image
//   is loaded elsewhere.  Storing a bare RVA there is wrong (it would point
//   into the first 4 GiB instead of the image) whether or not relocation
//   happens.  Prefer RIP-relative references where possible; keep absolute
//   slots 8-byte aligned and list every one of them.
//   buildBaseRelocSection() emits sorted per-4KiB-page blocks of
//   IMAGE_REL_BASED_DIR64 entries (type 10, offset rva & 0xFFF), adding
//   IMAGE_REL_BASED_ABSOLUTE (0) padding when a block has an odd entry count
//   so every block size is a multiple of 4.  With relocations,
//   DataDirectory[5] points at .reloc; without them no .reloc section is
//   emitted, IMAGE_FILE_RELOCS_STRIPPED is set in the COFF header and
//   IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE | HIGH_ENTROPY_VA are cleared from
//   the optional header.
//
// Metadata hardening (both features are on by default; see Options):
//   * PE CheckSum: when Options::computeChecksum is true, build() sums the
//     image as 16-bit little-endian words with OptionalHeader.CheckSum
//     (opt+64) treated as zero, folds carries into 16 bits, adds the file
//     length and stores the result at opt+64 (the standard ImageHlp /
//     map-file checksum).  computePeChecksum() exposes the same algorithm.
//     plan() does not know the final bytes, so Layout::checksum is 0 there
//     and is filled in by build().
//   * Generated .rsrc: when Options::addDefaultResources is true, Builder
//     appends a read-only initialized-data ".rsrc" section after .idata and
//     before .reloc; DataDirectory[2] points at its root directory.  The
//     section contains RT_VERSION (type 16) id 1 with VS_VERSION_INFO
//     (VS_FIXEDFILEINFO, StringFileInfo "040904B0" and VarFileInfo
//     Translation (0x0409, 1200)) and RT_MANIFEST (type 24) id 1 with a
//     UTF-8 asInvoker / dpiAware application manifest.  FileVersion and
//     ProductVersion (and the manifest identity version) come from
//     Options::versionMajor/Minor/Patch/Build, default 1.0.0.0.  The bytes
//     are deterministic and internally 4-byte aligned; see
//     buildDefaultResourceSection().  With addDefaultResources=false no
//     .rsrc is emitted, DataDirectory[2] stays zero and ".rsrc" becomes an
//     ordinary caller section name.
//
// Typical use (codegen emits bytes first, asks for RVAs, patches in place):
//
//   pe64::Builder b;
//   auto text  = b.addSection(".text",  pe64::kTextCharacteristics, code);
//   auto rdata = b.addSection(".rdata", pe64::kRdataCharacteristics, rodata);
//   auto data  = b.addSection(".data",  pe64::kDataCharacteristics, dataBytes);
//   auto bss   = b.addBss(".bss", 0x1000);
//   b.addImports("KERNEL32.dll", {"ExitProcess", "WriteFile"});
//   b.setEntry(text, 0);
//   pe64::Layout layout = b.plan();          // all RVAs known from here on
//   auto& code = b.sectionData(text);        // patch in place (same size)
//   auto stub = layout.importStub(layout.sectionRva(".text") + off,
//                                 "KERNEL32.dll", "ExitProcess");
//   std::copy(stub.begin(), stub.end(), code.begin() + off);
//   // Absolute qword at .data+8: store the preferred VA (ImageBase + target
//   // RVA), then tell the loader where the field is so it can relocate it.
//   uint64_t va = layout.preferredVa(layout.sectionRva(".rdata") + 0x20);
//   auto& dataBytes = b.sectionData(data);
//   std::memcpy(dataBytes.data() + 8, &va, sizeof va);   // little-endian host
//   b.addReloc(data, 8);
//   pe64::Image image = b.build();
//   // image.bytes = complete PE file, image.layout = final layout
//
// plan() may be called again after any mutation.  Section base RVAs, IAT slot
// RVAs and the entry RVA returned by plan() stay valid across later
// addReloc()/addRelocRva() calls because .reloc is appended last; raw file
// offsets and SizeOfHeaders are only final after build().  Adding sections or
// imports, or resizing section data, after plan() requires a fresh plan()
// before further patching.  References/pointers into section data are
// invalidated by addSection()/addBss().
//
// Errors: all caller-visible validation failures throw std::invalid_argument
// with a "pe64: " prefix (bad/duplicate/reserved names, empty or oversized
// sections, invalid options/alignments, missing or out-of-range entry,
// undefined/duplicate/out-of-bounds relocations, unknown imports, 32-bit RVA
// or file-offset overflow).  Internal header-write bound failures throw
// std::logic_error.  No error path writes a partial image.
//
// Limits: PE32+ EXE only (no DLL flag, exports, TLS, exception
// directory/.pdata unwind info, debug, load config, ordinals or 32-bit
// relocations).  Resources are limited to the generated default .rsrc
// (RT_VERSION id 1 + RT_MANIFEST id 1); there is no API for arbitrary
// resource trees.  Names: DLL <= 255 bytes, function <= 1023 bytes, section <=
// 8 bytes; no NUL bytes.  RVAs and file offsets must fit in 32 bits.
// TimeDateStamp is 0 and every other field is a pure function of the inputs,
// so repeated builds are byte-identical (the CheckSum is derived from those
// same bytes).  Section count is bounded by SizeOfHeaders <= SectionAlignment
// (headers must fit before the first section).

namespace pe64 {

// ---------------------------------------------------------------------------
// PE constants
// ---------------------------------------------------------------------------

inline constexpr uint32_t kPeHeaderOffset = 0x80;  // e_lfanew; DOS header + stub

// Section characteristics (IMAGE_SCN_*).
inline constexpr uint32_t kScnCntCode = 0x00000020u;
inline constexpr uint32_t kScnCntInitializedData = 0x00000040u;
inline constexpr uint32_t kScnCntUninitializedData = 0x00000080u;
inline constexpr uint32_t kScnMemDiscardable = 0x02000000u;
inline constexpr uint32_t kScnMemExecute = 0x20000000u;
inline constexpr uint32_t kScnMemRead = 0x40000000u;
inline constexpr uint32_t kScnMemWrite = 0x80000000u;

inline constexpr uint32_t kTextCharacteristics =
    kScnCntCode | kScnMemExecute | kScnMemRead;  // 0x60000020, RX
inline constexpr uint32_t kRdataCharacteristics =
    kScnCntInitializedData | kScnMemRead;  // 0x40000040, R
inline constexpr uint32_t kDataCharacteristics =
    kScnCntInitializedData | kScnMemRead | kScnMemWrite;  // 0xC0000040, RW
inline constexpr uint32_t kBssCharacteristics =
    kScnCntUninitializedData | kScnMemRead | kScnMemWrite;  // 0xC0000080, RW
inline constexpr uint32_t kIdataCharacteristics =
    kScnCntInitializedData | kScnMemRead | kScnMemWrite;  // 0xC0000040, RW
inline constexpr uint32_t kRelocCharacteristics =
    kScnCntInitializedData | kScnMemDiscardable | kScnMemRead;  // 0x42000040
inline constexpr uint32_t kRsrcCharacteristics =
    kScnCntInitializedData | kScnMemRead;  // 0x40000040, R

// COFF FileHeader characteristics set automatically by the writer.
inline constexpr uint16_t kFileRelocsStripped = 0x0001;
inline constexpr uint16_t kFileExecutableImage = 0x0002;
inline constexpr uint16_t kFileLargeAddressAware = 0x0020;

// Optional header DllCharacteristics.
inline constexpr uint16_t kDllHighEntropyVa = 0x0020;
inline constexpr uint16_t kDllDynamicBase = 0x0040;
inline constexpr uint16_t kDllNxCompat = 0x0100;
inline constexpr uint16_t kDefaultDllCharacteristics =
    kDllHighEntropyVa | kDllDynamicBase | kDllNxCompat;  // 0x0160

// Common subsystem values (OptionalHeader.Subsystem).  The writer accepts the
// documented Windows subsystem values 1, 2, 3, 5, 7, 8, 9, 10, 11, 12, 13, 14
// and 16.
inline constexpr uint16_t kSubsystemNative = 1;
inline constexpr uint16_t kSubsystemWindowsGui = 2;
inline constexpr uint16_t kSubsystemWindowsCui = 3;
inline constexpr uint16_t kSubsystemEfiApplication = 10;

// Base relocation types (only DIR64 is generated; ABSOLUTE pads blocks).
inline constexpr uint16_t kRelBasedAbsolute = 0;
inline constexpr uint16_t kRelBasedDir64 = 10;

// Resource metadata emitted by buildDefaultResourceSection().
inline constexpr uint32_t kRsrcTypeVersion = 16;    // RT_VERSION
inline constexpr uint32_t kRsrcTypeManifest = 24;   // RT_MANIFEST
inline constexpr uint32_t kRsrcVersionId = 1;
inline constexpr uint32_t kRsrcManifestId = 1;  // CREATEPROCESS_MANIFEST_RESOURCE_ID
inline constexpr uint16_t kRsrcLanguageEnUs = 0x0409;
inline constexpr uint16_t kRsrcCodePageUnicode = 1200;
inline constexpr uint16_t kRsrcCodePageUtf8 = 65001;

// Input limits (bytes, excluding the terminating NUL).
inline constexpr std::size_t kMaxSectionNameLength = 8;
inline constexpr std::size_t kMaxDllNameLength = 255;
inline constexpr std::size_t kMaxImportNameLength = 1023;

// ---------------------------------------------------------------------------
// Options
// ---------------------------------------------------------------------------

// Header fields not listed here are fixed: DOS stub (standard "This program
// cannot be run in DOS mode." 0x80-byte header), linker-independent
// Win32VersionValue = 0, LoaderFlags = 0, TimeDateStamp = 0,
// NumberOfRvaAndSizes = 16, Machine = 0x8664, SizeOfOptionalHeader = 240.
// CheckSum is derived from the final bytes when computeChecksum is true.
struct Options {
    uint64_t imageBase = 0x140000000ULL;  // must be a non-zero multiple of 64 KiB
    uint32_t sectionAlignment = 0x1000;   // power of two, >= 0x1000
    uint32_t fileAlignment = 0x200;       // power of two, 0x200..0x10000, <= SectionAlignment
    uint16_t subsystem = kSubsystemWindowsCui;
    // When the image has no base relocations, DYNAMIC_BASE and HIGH_ENTROPY_VA
    // are cleared automatically (together with RELOCS_STRIPPED in COFF).
    uint16_t dllCharacteristics = kDefaultDllCharacteristics;
    uint16_t osMajorVersion = 6;
    uint16_t osMinorVersion = 0;
    uint16_t imageMajorVersion = 0;
    uint16_t imageMinorVersion = 0;
    uint16_t subsystemMajorVersion = 6;
    uint16_t subsystemMinorVersion = 0;
    uint8_t linkerMajorVersion = 1;
    uint8_t linkerMinorVersion = 0;
    uint64_t stackReserve = 0x100000;
    uint64_t stackCommit = 0x1000;
    uint64_t heapReserve = 0x100000;
    uint64_t heapCommit = 0x1000;

    // --- Metadata hardening (all default on; keep images deterministic) ----
    // Compute and store OptionalHeader.CheckSum in build().  When false the
    // field is 0 (valid for user-mode images) and Layout::checksum stays 0.
    bool computeChecksum = true;
    // Append the generated ".rsrc" section (RT_VERSION + RT_MANIFEST) and
    // reserve the ".rsrc" section name.  Set false for low-level images and
    // fixtures that want no resource directory (DataDirectory[2] stays 0 and
    // callers may add a ".rsrc" section of their own).
    bool addDefaultResources = true;
    // FileVersion / ProductVersion, formatted as "major.minor.patch.build" and
    // encoded in VS_FIXEDFILEINFO as (major<<16|minor, patch<<16|build).  The
    // same string is used in the manifest's assemblyIdentity version.  The
    // remaining version strings are fixed (see docs/PE64_DESIGN.md).
    uint16_t versionMajor = 1;
    uint16_t versionMinor = 0;
    uint16_t versionPatch = 0;
    uint16_t versionBuild = 0;
};

// One DLL and the functions imported from it, in emission order.
struct ImportLibrary {
    std::string dll;
    std::vector<std::string> functions;
};

// ---------------------------------------------------------------------------
// Layout results
// ---------------------------------------------------------------------------

using SectionId = uint32_t;
inline constexpr SectionId kInvalidSection = 0xFFFFFFFFu;

struct SectionLayout {
    std::string name;
    uint32_t characteristics = 0;
    uint32_t rva = 0;
    uint32_t virtualSize = 0;
    uint32_t rawSize = 0;    // 0 for uninitialized (.bss) sections
    uint32_t rawOffset = 0;  // 0 when rawSize == 0
};

struct ImportSlot {
    std::string library;       // DLL name as emitted (first spelling)
    std::string function;
    uint32_t iatRva = 0;       // RVA of the 8-byte IAT slot (FirstThunk entry)
    uint32_t hintNameRva = 0;  // RVA of the IMAGE_IMPORT_BY_NAME entry
};

// Result of Builder::plan() (or Image::layout after Builder::build()).
// All values are image-relative RVAs unless stated otherwise.
struct Layout {
    uint64_t imageBase = 0;  // OptionalHeader.ImageBase (Options::imageBase)
    uint32_t sizeOfImage = 0;
    uint32_t sizeOfHeaders = 0;
    uint32_t fileSize = 0;  // total file size in bytes
    uint32_t entryRva = 0;
    uint32_t baseOfCode = 0;
    uint32_t sizeOfCode = 0;                 // sum of raw sizes of code sections
    uint32_t sizeOfInitializedData = 0;      // sum of raw sizes of initialized sections
    uint32_t sizeOfUninitializedData = 0;    // sum of virtual sizes of .bss sections
    uint32_t importDirRva = 0;               // DataDirectory[1]
    uint32_t importDirSize = 0;              // descriptor table incl. terminator
    uint32_t iatDirRva = 0;                  // DataDirectory[12]
    uint32_t iatDirSize = 0;                 // all IATs incl. per-DLL terminators
    uint32_t resourceDirRva = 0;             // DataDirectory[2], .rsrc root
    uint32_t resourceDirSize = 0;            // .rsrc initialized size
    uint32_t relocDirRva = 0;                // DataDirectory[5]
    uint32_t relocDirSize = 0;
    uint16_t coffCharacteristics = 0;        // effective FileHeader.Characteristics
    uint16_t dllCharacteristics = 0;         // effective OptionalHeader.DllCharacteristics
    uint32_t checksum = 0;                   // CheckSum written by build(); 0 from plan()
    std::vector<SectionLayout> sections;     // in RVA (= file) order
    std::vector<ImportSlot> imports;         // library-major, registration order

    // Preferred virtual address of an image-relative RVA: imageBase + rva.
    // Use this for 64-bit absolute pointer fields (and list each field with
    // addReloc()); RIP-relative references, IAT thunks, import tables and
    // entry/section headers all use RVAs instead.
    uint64_t preferredVa(uint32_t rva) const { return imageBase + rva; }

    // Exact-name section lookup; throws std::invalid_argument if absent.
    const SectionLayout& section(std::string_view name) const;
    uint32_t sectionRva(std::string_view name) const;
    // RVA of the IAT slot for library!function (library matched
    // case-insensitively, function exactly); throws if not imported.
    uint32_t iatRva(std::string_view library, std::string_view function) const;
    // 6-byte import stub `FF 25 rel32` (jmp qword ptr [rip+rel32]) placed at
    // stubRva that jumps through library!function's IAT slot.  Convenience
    // wrapper around makeImportStub(stubRva, iatRva(library, function)).
    std::array<uint8_t, 6> importStub(uint32_t stubRva, std::string_view library,
                                      std::string_view function) const;
};

// Complete built image.
struct Image {
    std::vector<uint8_t> bytes;
    Layout layout;
};

// ---------------------------------------------------------------------------
// Standalone helpers
// ---------------------------------------------------------------------------

// Signed 32-bit displacement targetRva - nextRva, for a RIP-relative operand
// or branch whose next instruction is at nextRva (e.g. patch the disp32 of a
// `lea reg, [rip+disp]` / `mov reg, [rip+disp]` / `call rel32` after plan()).
// Throws std::invalid_argument when the difference does not fit in int32.
int32_t ripRelativeDisplacement(uint32_t nextRva, uint32_t targetRva);

// Encode a 6-byte RIP-relative indirect jump through an IAT slot:
//   FF 25 <rel32>   jmp qword ptr [rip + rel32]
// where rel32 = iatRva - (stubRva + 6).  `stubRva` is the RVA at which the
// caller will place the stub.  Throws std::invalid_argument when iatRva is not
// 8-byte aligned, the stub would extend past the 32-bit RVA space, or rel32
// does not fit in a signed 32-bit displacement.
std::array<uint8_t, 6> makeImportStub(uint32_t stubRva, uint32_t iatRva);

// Build `.reloc` section contents for the given 8-byte-aligned RVAs of DIR64
// fields (the fields themselves hold preferred VAs and are not touched here).
// Input order is irrelevant: the result is sorted by page RVA and offset.
// Blocks are emitted per 4 KiB page (PageRVA + BlockSize + WORD entries); a
// block with an odd number of DIR64 entries ends with one
// IMAGE_REL_BASED_ABSOLUTE (0x0000) padding entry.  Returns an empty vector
// for empty input.  Throws std::invalid_argument on misaligned RVAs, RVAs
// beyond 0xFFFFFFF8, or duplicate RVAs.
std::vector<uint8_t> buildBaseRelocSection(std::vector<uint32_t> rvas);

// Compute the standard PE checksum of a complete PE image: the sum of every
// 16-bit little-endian word of the image with the 4-byte
// OptionalHeader.CheckSum field (optional-header offset 64) treated as zero,
// carries folded into 16 bits after every addition and once at the end, plus
// the file length.  The stored CheckSum value is ignored, so the result is
// exactly the value that should be stored in that field.  Accepts PE32 and
// PE32+ images.  Throws std::invalid_argument ("pe64: ...") when the image is
// too small, lacks the PE signature, has an unsupported optional-header magic,
// or is too short to contain the CheckSum field.
uint32_t computePeChecksum(const std::vector<uint8_t>& image);

// Build the default ".rsrc" section body to be placed at `sectionRva`:
//   * RT_VERSION (type 16) id 1, language 0x0409, code page 1200:
//     VS_VERSION_INFO with VS_FIXEDFILEINFO (signature 0xFEEF04BD, file and
//     product version from options, flags 0, OS VOS_NT_WINDOWS32 0x00040004,
//     type VFT_APP 1), StringFileInfo "040904B0" (CompanyName "Hydrogen
//     Project", FileDescription "Hydrogen program", FileVersion/ProductVersion
//     "major.minor.patch.build", InternalName "program", OriginalFilename
//     "program.exe", ProductName "Hydrogen") and VarFileInfo Translation
//     (0x0409, 1200); the resource data entry CodePage is 1200 (Unicode).
//   * RT_MANIFEST (type 24) id 1, language 0x0409, code page 65001: UTF-8
//     application manifest (assemblyIdentity, asInvoker execution level,
//     supportedOS GUIDs for Windows 7/8/8.1/10/11, dpiAware and
//     longPathAware true); the resource data entry CodePage is 65001
//     (UTF-8).
// The result is a sorted root -> type -> id -> language tree of
// IMAGE_RESOURCE_DIRECTORY entries ending in IMAGE_RESOURCE_DATA_ENTRY
// records whose RVAs are sectionRva + 4-byte-aligned data offsets.  The
// layout and every byte are deterministic; only versionMajor/Minor/Patch/Build
// are read from `options`.  Throws std::invalid_argument when an RVA or size
// overflows 32 bits.  Builder emits exactly these bytes after .idata and
// before .reloc when Options::addDefaultResources is true.
std::vector<uint8_t> buildDefaultResourceSection(uint32_t sectionRva, const Options& options);

// ---------------------------------------------------------------------------
// Builder
// ---------------------------------------------------------------------------

// Section bytes are copied into the builder.  Registration order is emission
// order (both RVA and raw file order).  The names ".idata" and ".reloc" are
// reserved for generated sections; ".rsrc" is reserved as well while
// Options::addDefaultResources is true.
class Builder {
public:
    explicit Builder(Options options = {});

    // Add an initialized section.  `data` must be non-empty.  `virtualSize`
    // 0 means data.size(); a non-zero value must be >= data.size() and extends
    // the section with trailing zero fill beyond the raw bytes.
    SectionId addSection(std::string name, uint32_t characteristics,
                         std::vector<uint8_t> data, uint64_t virtualSize = 0);
    // Add an uninitialized section (.bss): VirtualSize = `virtualSize`,
    // no raw bytes; the loader zero-fills it.  `virtualSize` must be 1..2^32-1.
    SectionId addBss(std::string name, uint64_t virtualSize,
                     uint32_t characteristics = kBssCharacteristics);

    // Append imports for one DLL.  Duplicate functions and a case-variant of
    // an already registered DLL are merged (first spelling/order wins).
    // Validation is transactional: on error nothing is modified.
    void addImports(const std::string& library, const std::vector<std::string>& functions);
    // Replace the entire import set (same normalisation/merging rules).
    void setImports(const std::vector<ImportLibrary>& libraries);

    // Set the entry point to section RVA + offset.  The section must be
    // CNT_CODE + MEM_EXECUTE and offset must lie inside its initialized bytes;
    // both conditions are re-checked by plan()/build().
    void setEntry(SectionId section, uint64_t offset);

    // Declare a DIR64 base-relocation site at section RVA + offset (offset is
    // relative to the section's first byte and must be 8-byte aligned), or at
    // an absolute image-relative RVA.  The 8 bytes at the site must hold the
    // target's preferred VA (Layout::preferredVa); see "Base relocations"
    // above.  Sites must fall inside initialized bytes of a caller section,
    // must not overlap, and are validated and emitted by plan()/build()
    // (duplicates are rejected there).
    void addReloc(SectionId section, uint64_t offset);
    void addRelocRva(uint32_t rva);

    // Exact-name lookup; returns kInvalidSection when absent.
    SectionId findSection(std::string_view name) const;
    // Mutable access for in-place patching after plan().  Resizing data
    // changes the layout: call plan() again before relying on any RVA.
    std::vector<uint8_t>& sectionData(SectionId section);
    const std::vector<uint8_t>& sectionData(SectionId section) const;
    // Effective virtual size: max(declared virtual size, data.size()).
    uint64_t sectionVirtualSize(SectionId section) const;
    const Options& options() const { return options_; }

    // Validate the current state and compute all RVAs, sizes, generated
    // .idata contents and (if relocations have already been declared) the
    // .reloc section.  Does not mutate the builder.  Throws on any error.
    Layout plan() const;
    // Final build: re-runs plan(), generates .idata/.rsrc/.reloc, serialises all
    // headers and section bytes, computes CheckSum (unless disabled), and
    // returns the complete PE32+ file.
    Image build() const;

private:
    struct UserSection {
        std::string name;
        uint32_t characteristics = 0;
        std::vector<uint8_t> data;
        uint32_t virtualSize = 0;  // declared; effective size is >= data.size()
    };

    struct Planned;
    Planned compute() const;
    void checkNewSectionName(const std::string& name) const;

    Options options_;
    std::vector<UserSection> sections_;
    std::vector<ImportLibrary> imports_;
    SectionId entrySection_ = kInvalidSection;
    uint64_t entryOffset_ = 0;
    std::vector<std::pair<SectionId, uint64_t>> relocOffsets_;
    std::vector<uint32_t> relocRvas_;
};

}  // namespace pe64
