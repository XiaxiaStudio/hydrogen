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
    std::vector<std::string> includes;      // --include / [ffi] includes (non-empty check only in phase 1)
    std::vector<std::string> libs;          // --link / [ffi] libs (raw values)
    std::vector<std::string> abiOverrides;  // --ffi-abi name=kind entries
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
// characters (future mangled-symbol support) are replaced by '_'.
std::string ffiPltLabel(const std::string& symbol);

// True for C integer kinds that are passed in full 64-bit registers (used when
// normalising a C `bool`-like result: 64-bit kinds must test x0, not w0).
bool cAbiIsWideInt(CAbiRet ret);
