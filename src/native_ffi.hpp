#pragma once

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// Native-backend FFI metadata (phase 1).
//
// The H `extern "C"` declaration only says Int/Float/Bool/String/Unit; the C
// side's return width/signedness lives in the headers (which the native
// backend does not parse) or in the compiler's built-in table below. The
// C++ reference backend gets the C type from the included prototype and
// applies the right integer conversion in its generated wrapper; the native
// backend keeps the same information here:
//   * atoi/abs  -> C `int`       -> S32 (sign-extend w0 on return)
//   * strlen    -> C `size_t`    -> U64 (64-bit, no extension)
//   * sin/cos   -> C `double`    -> F64 (returned in d0)
// Unregistered symbols returning Int default to Raw (64-bit register value;
// wrappers should return int64_t/long). `--ffi-abi name=kind` overrides the
// table, e.g. `--ffi-abi my_int_fn=s32`.
//
// See docs/FFI_DESIGN.md sections 5.3 and 6.4 for the full discussion.

enum class CAbiRet {
    Raw,   // unknown / unregistered: treat x0 as a 64-bit value, no extension
    S32,   // C int / int32_t / signed 32-bit: sxtw x0, w0
    U32,   // C unsigned int: zero-extend w0 -> x0
    S64,   // C long / int64_t (LP64): 64-bit, no extension
    U64,   // C size_t / uint64_t: 64-bit, no extension
    F64,   // C double: return in d0
    CStr,  // C char*: NULL or NUL-terminated string copied to an H String
    Bool,  // C bool: normalize low 32 bits (non-zero -> 1)
    Void,  // C void: ignore result; H Unit is x0=0
};

struct NativeFfiOptions {
    std::vector<std::string> includes;      // --include / [ffi] includes
    std::vector<std::string> libs;          // --link / [ffi] libs (raw values)
    std::vector<std::string> abiOverrides;  // --ffi-abi name=kind entries (also [ffi.abi])
    // Project roots / source directory used to resolve relative --include and
    // --link entries (header and DSO search). The current directory and the
    // standard system directories are always searched after these.
    std::vector<std::string> searchPaths;
};

// One imported C/C++ symbol for the dynamic ELF builder.
struct FfiImport {
    std::string symbol;    // name in .dynsym/.dynstr; DT_NEEDED resolution uses it
    std::string pltLabel;  // code label of the 16-byte PLT stub (call sites bl this)
    CAbiRet ret = CAbiRet::Raw;
};

// Built-in table for standard libc/libm symbols (AArch64 glibc, LP64).
// Returns nullopt for symbols not in the table (caller then uses `Raw` for
// Int returns, or the H-declared class for Float/Bool/String/Unit).
std::optional<CAbiRet> lookupBuiltinCAbi(const std::string& symbol);

// Looks in `overrides` first, then the built-in table.
std::optional<CAbiRet> lookupCAbi(const std::string& symbol,
                                  const std::unordered_map<std::string, CAbiRet>& overrides);

// Parses one `--ffi-abi` spec: "name=s32|u32|s64|u64|f64|cstr|bool|void|raw".
bool parseFfiAbiOverride(const std::string& spec, std::string& symbol, CAbiRet& ret,
                         std::string& error);
bool parseFfiAbiOverrides(const std::vector<std::string>& specs,
                          std::unordered_map<std::string, CAbiRet>& out, std::string& error);

// Maps --link / manifest library values to DT_NEEDED names (deduped, order
// preserved): c->libc.so.6, m->libm.so.6, stdc++->libstdc++.so.6,
// gcc_s->libgcc_s.so.1, pthread/dl/rt->libc.so.6 (merged into glibc >= 2.34),
// anything else is used verbatim (e.g. "libfoo.so" or "./build/libfoo.so").
// The default libc.so.6 and libm.so.6 are appended at the end if not already
// present. Returns false with `error` set for empty entries.
bool computeNeededLibs(const std::vector<std::string>& libs, std::vector<std::string>& out,
                       std::string& error);

// Stable code-label name for a symbol's PLT stub. H identifiers contain only
// [A-Za-z0-9_], so the result is safe for the in-memory label table; other
// characters (e.g. C++ mangled names or versioned symbols supplied through
// `#[link_name = "..."]`) are replaced by '_'.
std::string ffiPltLabel(const std::string& symbol);

// Human-readable extern declaration description used in diagnostics:
//   extern "C" function 'hname'
//   extern "C" function 'hname' (link_name 'sym')   when #[link_name] maps it
std::string ffiExternDescription(const std::string& hName, const std::string& linkName);

// Validates an explicit extern ABI string ("C", "aapcs64", "sysv", "win64")
// against a backend target ("aarch64-linux", "x86_64-linux",
// "x86_64-windows"). Returns an empty string when accepted, otherwise a
// user-facing diagnostic. Known-ABI and win64 validation also happens in Sema;
// this is the per-target check applied by the native code generators (the
// front end is target-independent so cross-compilation and `check` work).
// x86_64-windows accepts "C" (Win64 ABI) and "win64" as an alias; "sysv" and
// "aapcs64" are rejected. (Sema currently rejects "win64" globally before the
// backend runs, so in practice only "C" reaches the Windows target.)
std::string externAbiTargetProblem(const std::string& abi, const std::string& target);

// True for C integer kinds that are passed in full 64-bit registers (used when
// normalising a C `bool`-like result: 64-bit kinds must test x0, not w0).
bool cAbiIsWideInt(CAbiRet ret);

// ---------------------------------------------------------------------------
// Phase 2: C header prototype parsing, ABI inference and signature checks
// ---------------------------------------------------------------------------

// Classification of a C parameter/return type as seen in a header prototype.
// Only the scalar/pointer subset the native FFI can pass or receive is
// classified; anything else (structs by value, function pointers, references,
// long double, ...) causes the declaration to be skipped.
enum class CTypeKind {
    Unknown,
    Void,
    Bool,
    Float32,    // C float: NOT compatible with H Float (which is an IEEE double)
    Double,
    SInt32,     // int, signed int, int32_t, pid_t...
    UInt32,     // unsigned int, uint32_t...
    SInt64,     // long, long long, ssize_t, int64_t, ptrdiff_t, time_t...
    UInt64,     // unsigned long, unsigned long long, size_t, uint64_t...
    SIntSmall,  // char, signed char, short, int8_t, int16_t
    UIntSmall,  // unsigned char, unsigned short, uint8_t, uint16_t
    CharPtr,    // char*, const char*
    VoidPtr,    // void* (and const void*)
    Ptr,        // any other pointer type (handle convention with H Int)
};

struct CProtoType {
    CTypeKind kind = CTypeKind::Unknown;
    std::string text;  // normalized spelling, e.g. "const char *" / "unsigned int"
    bool isConst = false;
};

struct CFunctionProto {
    std::string name;
    CProtoType ret;
    std::vector<CProtoType> params;
    bool variadic = false;
    bool zeroParams = false;  // `f(void)` / `f()`
    std::string header;       // resolved header file path
    int line = 0;             // line of the function name in the header

    // Human-readable prototype, e.g. "int add(int, int)".
    std::string signature() const;
};

struct HeaderParseOutcome {
    std::vector<CFunctionProto> prototypes;
    std::vector<std::string> parsedFiles;
    std::vector<std::string> missingHeaders;
};

// Resolves a --include value to a readable header file. Strips <...>/"...",
// searches relativeToDir (for nested quoted includes), the project search
// paths, the current directory, /usr/local/include and /usr/include. Returns
// nullopt when no candidate exists.
std::optional<std::string> resolveFfiHeaderPath(const std::string& include,
                                                const std::vector<std::string>& searchPaths,
                                                const std::string& relativeToDir = {});

// Best-effort parser for C/C++ headers: strips comments and preprocessor
// lines, follows quoted #include directives (depth-limited), handles
// extern "C" blocks, attributes and multi-line declarations, skips anything
// it does not understand safely, and keeps the first parseable prototype per
// function name.
HeaderParseOutcome parseFfiHeaders(const std::vector<std::string>& includes,
                                   const std::vector<std::string>& searchPaths);

// Maps a C return type to the native FFI return ABI kind. Returns nullopt for
// types without a safe mapping (C float, char/short integer returns): callers
// fall back to the built-in table/override/default raw.
std::optional<CAbiRet> inferAbiFromCProto(const CProtoType& ret);

// Hydrogen-side extern parameter/return categories.
enum class FfiHType { Int, Float, Bool, String, Unit };

// Compares an H extern declaration against a parsed C prototype. Returns an
// empty string when compatible, otherwise a human-readable diagnostic naming
// the offending parameter/return type and including the C signature and
// header location. Variadic prototypes accept H parameter counts >= the
// named parameters (only the named prefix is type-checked).
std::string checkFfiSignature(const std::vector<FfiHType>& params, FfiHType ret,
                              const CFunctionProto& proto);

// ---------------------------------------------------------------------------
// Phase 2: DSO validation and link metadata
// ---------------------------------------------------------------------------

struct ElfLibraryInfo {
    std::string path;
    std::string soname;
    std::vector<std::string> needed;
    std::vector<std::string> runpaths;        // own DT_RUNPATH/DT_RPATH entries (split on ':')
    std::vector<std::string> definedSymbols;  // global/weak defined .dynsym names
    bool symbolTableValid = false;            // false when .dynsym could not be enumerated
};

struct FfiResolvedLibrary {
    std::string spec;      // original --link / [ffi] libs entry
    std::string needed;    // DT_NEEDED name emitted for it
    std::string path;      // located file path (empty when not found)
    std::string soname;    // DT_SONAME if the located file had one
    bool located = false;  // located and parsed as ELF64
};

struct FfiLinkPlan {
    std::vector<FfiResolvedLibrary> libs;       // explicit libraries in order
    std::vector<std::string> needed;            // final DT_NEEDED list (defaults appended)
    std::vector<std::string> runpaths;          // final DT_RUNPATH directories
    std::vector<ElfLibraryInfo> symbolSources;  // located explicit libs + deps + libc/libm
    bool canValidateSymbols = false;            // false if any explicit lib was not locatable
};

// Reads ELF64 .dynsym/.dynstr/.dynamic from an existing DSO or executable.
bool readElfLibraryInfo(const std::string& path, ElfLibraryInfo& out, std::string& error);

// Resolves --link / [ffi] libs values: maps known names (c/m/stdc++/gcc_s/
// pthread/dl/rt), locates user libraries (searching project search paths, cwd,
// LD_LIBRARY_PATH and standard library dirs), uses DT_SONAME (or the file
// basename) for DT_NEEDED and adds the library directory as a DT_RUNPATH
// entry. Unlocatable bare names are kept verbatim for backwards compatibility;
// unlocatable -l<name> values are an error; static archives are rejected.
bool resolveFfiLibraries(const std::vector<std::string>& libs,
                         const std::vector<std::string>& searchPaths, FfiLinkPlan& plan,
                         std::string& error);

// Checks imported symbols against the plan's symbol sources. Returns true when
// every symbol is defined or when validation is unavailable (a linked library
// could not be located/parsed). On failure sets `missing` and fills `searched`
// with the inspected libraries.
bool validateFfiSymbols(const std::vector<std::string>& symbols, const FfiLinkPlan& plan,
                        std::string& missing, std::string& searched);

// ---------------------------------------------------------------------------
// Windows (PE64) FFI: dynamic DLL loading through KERNEL32
// ---------------------------------------------------------------------------

// Link plan for the x86_64-windows target: ordered, deduplicated DLL names
// passed to GetModuleHandleW/LoadLibraryW at program startup. Unlike the ELF
// plan this does not locate or inspect libraries at compile time (the test
// host is usually Linux and the DLLs live on the Windows machine); symbols
// are resolved at run time with GetProcAddress and a missing DLL/symbol is a
// clear runtime panic.
struct WindowsFfiLinkPlan {
    std::vector<std::string> dlls;
};

// Maps --link / [ffi] libs values to Windows DLL names:
//   * "c", "m", "crt", "ucrt", "ucrtbase"  -> ucrtbase.dll (the default CRT)
//   * "msvcrt"                              -> msvcrt.dll
//   * "<name>" or "-l<name>"                -> <name>.dll
//   * "<name>.dll" or a path ending .dll    -> used verbatim
// ELF/static-library values (.so/.a/.dylib/.lib or paths not ending .dll)
// are rejected with a clear diagnostic. ucrtbase.dll is appended as the
// default when not already present (the Windows counterpart of the implicit
// libc/libm on Linux). Duplicates (case-insensitive) are dropped, preserving
// the first occurrence.
bool resolveWindowsFfiLibraries(const std::vector<std::string>& libs,
                                WindowsFfiLinkPlan& plan, std::string& error);

// Stable data-label name for a Windows FFI function-pointer slot:
// "h_ffi_slot_<sanitized symbol>" (the same character mapping as
// ffiPltLabel). The slot is a zero-initialised 8-byte global filled in by
// h_rt_ffi_init from GetProcAddress; Windows call sites load it and call
// indirectly.
std::string ffiWindowsSlotLabel(const std::string& symbol);
