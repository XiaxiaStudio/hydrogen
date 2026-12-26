#include "native_ffi.hpp"
#include "host.hpp"

#include <algorithm>
#include <cctype>

namespace {

std::string trim(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

struct BuiltinEntry {
    const char* name;
    CAbiRet ret;
};

// Curated standard C library return types (AArch64 glibc, LP64). Keep this
// list in sync with docs/FFI_DESIGN.md section 5.3. Only the *return* class is
// needed for ABI correctness; parameters are passed by the H declaration's
// categories (Int/Float/Bool/String).
const BuiltinEntry kBuiltinAbi[] = {
    {"strlen", CAbiRet::U64},   // size_t strlen(const char*)
    {"atoi", CAbiRet::S32},     // int atoi(const char*)
    {"abs", CAbiRet::S32},      // int abs(int)
    {"sin", CAbiRet::F64},      // double sin(double)
    {"cos", CAbiRet::F64},      // double cos(double)
    {"atol", CAbiRet::S64},     // long atol(const char*)
    {"labs", CAbiRet::S64},     // long labs(long)
    {"llabs", CAbiRet::S64},    // long long llabs(long long)
    {"atof", CAbiRet::F64},     // double atof(const char*)
    {"strcmp", CAbiRet::S32},   // int strcmp(const char*, const char*)
    {"strncmp", CAbiRet::S32},  // int strncmp(const char*, const char*, size_t)
    {"memcmp", CAbiRet::S32},   // int memcmp(const void*, const void*, size_t)
    {"getpid", CAbiRet::S32},   // pid_t getpid(void)
    {"getppid", CAbiRet::S32},  // pid_t getppid(void)
    {"rand", CAbiRet::S32},     // int rand(void)
    {"read", CAbiRet::S64},     // ssize_t read(int, void*, size_t)
    {"write", CAbiRet::S64},    // ssize_t write(int, const void*, size_t)
    {"open", CAbiRet::S32},     // int open(const char*, int, ...)
    {"close", CAbiRet::S32},    // int close(int)
    {"sqrt", CAbiRet::F64},     // double sqrt(double)
    {"pow", CAbiRet::F64},      // double pow(double, double)
    {"fabs", CAbiRet::F64},     // double fabs(double)
    {"floor", CAbiRet::F64},    // double floor(double)
    {"ceil", CAbiRet::F64},     // double ceil(double)
    {"exp", CAbiRet::F64},      // double exp(double)
    {"log", CAbiRet::F64},      // double log(double)
    {"getenv", CAbiRet::CStr},  // char* getenv(const char*)
    {"puts", CAbiRet::S32},     // int puts(const char*)
    {"putchar", CAbiRet::S32},  // int putchar(int)
    {"time", CAbiRet::S64},     // time_t time(time_t*)
};

}  // namespace

std::optional<CAbiRet> lookupBuiltinCAbi(const std::string& symbol) {
    for (const BuiltinEntry& e : kBuiltinAbi) {
        if (symbol == e.name) return e.ret;
    }
    return std::nullopt;
}

std::optional<CAbiRet> lookupCAbi(const std::string& symbol,
                                  const std::unordered_map<std::string, CAbiRet>& overrides) {
    auto it = overrides.find(symbol);
    if (it != overrides.end()) return it->second;
    return lookupBuiltinCAbi(symbol);
}

bool parseFfiAbiOverride(const std::string& spec, std::string& symbol, CAbiRet& ret,
                         std::string& error) {
    std::string s = trim(spec);
    size_t eq = s.find('=');
    if (eq == std::string::npos) {
        error = "invalid --ffi-abi '" + spec + "' (expected name=s32|u32|s64|u64|f64|cstr|bool|void|raw)";
        return false;
    }
    symbol = trim(s.substr(0, eq));
    std::string kind = trim(s.substr(eq + 1));
    for (char& c : kind) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (symbol.empty() || kind.empty()) {
        error = "invalid --ffi-abi '" + spec + "' (expected name=kind)";
        return false;
    }
    if (kind == "s32" || kind == "i32" || kind == "int") ret = CAbiRet::S32;
    else if (kind == "u32") ret = CAbiRet::U32;
    else if (kind == "s64" || kind == "i64" || kind == "long") ret = CAbiRet::S64;
    else if (kind == "u64" || kind == "size_t" || kind == "usize") ret = CAbiRet::U64;
    else if (kind == "f64" || kind == "double") ret = CAbiRet::F64;
    else if (kind == "cstr" || kind == "char*" || kind == "str") ret = CAbiRet::CStr;
    else if (kind == "bool") ret = CAbiRet::Bool;
    else if (kind == "void") ret = CAbiRet::Void;
    else if (kind == "raw") ret = CAbiRet::Raw;
    else {
        error = "invalid C ABI kind '" + kind + "' in --ffi-abi '" + spec + "'";
        return false;
    }
    return true;
}

bool parseFfiAbiOverrides(const std::vector<std::string>& specs,
                          std::unordered_map<std::string, CAbiRet>& out, std::string& error) {
    out.clear();
    for (const std::string& spec : specs) {
        std::string symbol;
        CAbiRet ret = CAbiRet::Raw;
        if (!parseFfiAbiOverride(spec, symbol, ret, error)) return false;
        out[symbol] = ret;
    }
    return true;
}

bool computeNeededLibs(const std::vector<std::string>& libs, std::vector<std::string>& out,
                       std::string& error) {
    out.clear();
    auto add = [&](const std::string& lib) {
        if (std::find(out.begin(), out.end(), lib) == out.end()) out.push_back(lib);
    };
    for (const std::string& raw : libs) {
        std::string v = trim(raw);
        if (v.empty()) {
            error = "empty library name for --link";
            return false;
        }
        bool dashL = false;
        if (v.rfind("-l", 0) == 0) {
            dashL = true;
            v = trim(v.substr(2));
        }
        if (v.empty()) {
            error = "invalid --link value '" + raw + "'";
            return false;
        }
        if (v == "c") add("libc.so.6");
        else if (v == "m") add("libm.so.6");
        else if (v == "stdc++") add("libstdc++.so.6");
        else if (v == "gcc_s") add("libgcc_s.so.1");
        else if (v == "pthread" || v == "dl" || v == "rt") add("libc.so.6");
        else if (dashL) {
            // The C++ backend hands `-l<name>` to the system linker, which
            // searches -L paths and reads DT_SONAME. The native backend has no
            // linker/soname scanner in phase 1, so only known names and
            // explicit .so names/paths can be mapped; reject instead of
            // emitting a bogus DT_NEEDED entry ("<name>").
            error = "cannot map --link -l" + v + " to a DT_NEEDED name; pass the .so file name or path "
                    "(e.g. --link lib" + v + ".so)";
            return false;
        }
        else add(v);  // user library: soname or path, used verbatim
    }
    // Defaults mirror what the C++ reference backend gets from g++'s default
    // link line (-lstdc++ -lm -lc): ffi_demo.flags has no --link but calls
    // sin/cos, which live in libm.so.6.
    add("libc.so.6");
    add("libm.so.6");
    return true;
}

bool resolveWindowsFfiLibraries(const std::vector<std::string>& libs,
                                WindowsFfiLinkPlan& plan, std::string& error) {
    plan = WindowsFfiLinkPlan{};
    auto lowerAscii = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    auto endsWith = [](const std::string& s, const std::string& suffix) {
        return s.size() >= suffix.size() &&
               s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    auto add = [&](const std::string& dll) {
        std::string key = lowerAscii(dll);
        for (const std::string& existing : plan.dlls) {
            if (lowerAscii(existing) == key) return;
        }
        plan.dlls.push_back(dll);
    };
    for (const std::string& raw : libs) {
        std::string v = trim(raw);
        if (v.empty()) {
            error = "empty library name for --link";
            return false;
        }
        if (v.rfind("-l", 0) == 0) v = trim(v.substr(2));
        if (v.empty()) {
            error = "invalid --link value '" + raw + "'";
            return false;
        }
        const std::string lower = lowerAscii(v);
        const bool hasPathSep =
            v.find('/') != std::string::npos || v.find('\\') != std::string::npos;
        if (endsWith(lower, ".dll")) {
            add(v);  // bare foo.dll or a path to a DLL: passed to LoadLibraryW verbatim
            continue;
        }
        const bool looksNonDll =
            hasPathSep || lower.find(".so") != std::string::npos || endsWith(lower, ".a") ||
            endsWith(lower, ".dylib") || endsWith(lower, ".lib") || endsWith(lower, ".o") ||
            endsWith(lower, ".obj");
        if (looksNonDll) {
            error = "cannot use --link '" + raw +
                    "' for the x86_64-windows target: expected a DLL name (e.g. 'msvcrt' or "
                    "'foo.dll') or a path ending in .dll";
            return false;
        }
        if (lower == "c" || lower == "m" || lower == "crt" || lower == "ucrt" ||
            lower == "ucrtbase") {
            add("ucrtbase.dll");
        } else if (lower == "msvcrt") {
            add("msvcrt.dll");
        } else {
            add(v + ".dll");
        }
    }
    // Default CRT: mirrors the implicit libc/libm appended on Linux.
    add("ucrtbase.dll");
    return true;
}

std::string ffiPltLabel(const std::string& symbol) {
    std::string out = "h_plt_";
    for (unsigned char c : symbol) {
        if (std::isalnum(c) || c == '_') out += static_cast<char>(c);
        else out += '_';
    }
    return out;
}

std::string ffiWindowsSlotLabel(const std::string& symbol) {
    std::string out = "h_ffi_slot_";
    for (unsigned char c : symbol) {
        if (std::isalnum(c) || c == '_') out += static_cast<char>(c);
        else out += '_';
    }
    return out;
}

bool cAbiIsWideInt(CAbiRet ret) {
    return ret == CAbiRet::S64 || ret == CAbiRet::U64;
}

std::string ffiExternDescription(const std::string& hName, const std::string& linkName) {
    std::string out = "extern \"C\" function '" + hName + "'";
    if (!linkName.empty()) out += " (link_name '" + linkName + "')";
    return out;
}

std::string externAbiTargetProblem(const std::string& abi, const std::string& target) {
    if (abi != "C" && abi != "aapcs64" && abi != "sysv" && abi != "win64") {
        return "unknown extern ABI '" + abi +
               "' (supported: \"C\", \"aapcs64\", \"sysv\", \"win64\")";
    }
    if (target == "x86_64-windows") {
        if (abi == "C" || abi == "win64") return "";
        return "extern \"" + abi +
               "\" ABI is not supported for the x86_64-windows target (use extern \"C\"; the "
               "Win64 ABI is the Windows target's \"C\" ABI)";
    }
    if (target == "aarch64-linux") {
        if (abi == "C" || abi == "aapcs64") return "";
        return "extern \"" + abi +
               "\" ABI is not supported for the aarch64-linux target (use extern \"C\" or extern "
               "\"aapcs64\")";
    }
    if (target == "x86_64-linux") {
        if (abi == "C" || abi == "sysv") return "";
        return "extern \"" + abi +
               "\" ABI is not supported for the x86_64-linux target (use extern \"C\" or extern "
               "\"sysv\")";
    }
    return "";
}

// ===========================================================================
// Phase 2: C header parsing, ABI inference, and DSO/link validation
// ===========================================================================

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_set>

namespace {

namespace fs = std::filesystem;

bool fileIsRegular(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

std::string pathJoin(const std::string& dir, const std::string& rel) {
    if (dir.empty()) return rel;
    return (fs::path(dir) / rel).lexically_normal().string();
}

bool allUpperIdent(const std::string& s) {
    bool anyAlpha = false;
    for (char c : s) {
        if (std::isalpha(static_cast<unsigned char>(c))) {
            anyAlpha = true;
            if (!std::isupper(static_cast<unsigned char>(c))) return false;
        } else if (!(std::isdigit(static_cast<unsigned char>(c)) || c == '_')) {
            return false;
        }
    }
    return anyAlpha;
}

// Header macros that decorate declarations and are never user symbols.
bool isMacroNoiseIdent(const std::string& s) {
    if (s.size() >= 2 && s[0] == '_' && s[1] == '_') return true;
    if (s.size() >= 3 && s[0] == '_' && std::isupper(static_cast<unsigned char>(s[1])) &&
        allUpperIdent(s.substr(1))) {
        return true;
    }
    if (s.size() >= 3 && allUpperIdent(s)) return true;
    return false;
}

const char* const kHeaderNoiseIdents[] = {
    "static", "inline", "__inline", "__inline__", "__extern_inline",
    "__extern_always_inline", "__extension__", "_Noreturn", "__noreturn__", "__THROW",
    "__THROWNL", "__wur", "__attribute_pure__", "__attribute_const__", "__attribute_malloc__",
    "__attribute_deprecated__", "__attribute_noinline__", "__attribute_unused__",
    "__attribute_warn_unused_result__", "__attribute_alloc_size__", "__attribute_pure",
    "__restrict", "__restrict__", "restrict", "__const", "__const__", "__volatile__",
    "__volatile", "_Nullable", "_Nonnull", "_Null_unspecified", "__unaligned", "__LEAF",
    "__LEAF_ATTR", "__extension__", "volatile", "__signed", "__signed__", "__extension",
};
bool isNoiseIdent(const std::string& s) {
    for (const char* n : kHeaderNoiseIdents) {
        if (s == n) return true;
    }
    return false;
}

bool isAttrCallName(const std::string& s) {
    static const char* const kNames[] = {
        "__attribute__", "__attribute", "__declspec", "__asm__", "__asm", "asm",
        "__nonnull", "__nonnull__", "__attribute_alloc_size__", "__attribute_copy__",
        "__attr_access", "__attr_dealloc", "__attr_dealloc_free", "_Alignas", "__alignof__",
        "__attribute_returns_twice__", "__builtin_va_list",
    };
    for (const char* n : kNames) {
        if (s == n) return true;
    }
    return false;
}

bool isTypeKeyword(const std::string& s) {
    static const char* const kNames[] = {
        "void", "char", "short", "int", "long", "float", "double", "signed", "unsigned",
        "bool", "_Bool", "size_t", "ssize_t", "ptrdiff_t", "intptr_t", "uintptr_t",
        "int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t", "uint32_t",
        "uint64_t", "time_t", "pid_t", "off_t", "off64_t", "mode_t", "uid_t", "gid_t",
        "wchar_t", "rsize_t",
    };
    for (const char* n : kNames) {
        if (s == n) return true;
    }
    return false;
}

bool isQualifierIdent(const std::string& s) {
    return s == "const" || s == "__const" || s == "__const__" || s == "volatile" ||
           s == "__volatile" || s == "__volatile__" || s == "restrict" || s == "__restrict" ||
           s == "__restrict__" || s == "_Nullable" || s == "_Nonnull" || s == "_Null_unspecified" ||
           s == "__unaligned" || s == "_Atomic";
}

// ---------------------------------------------------------------------------
// Header text preprocessing + tokenizer
// ---------------------------------------------------------------------------

struct HToken {
    enum class Kind { Ident, Number, String, Char, Punct };
    Kind kind = Kind::Punct;
    std::string text;
    int line = 1;
};

// Removes comments, joins backslash-newline continuations and records the
// physical line of every emitted character. String/char literals are kept so
// comment markers and braces inside them are not misinterpreted.
std::string cleanHeaderSource(const std::string& raw, std::vector<int>& lineOf) {
    std::string out;
    std::vector<int> lines;
    out.reserve(raw.size());
    lines.reserve(raw.size());
    int line = 1;
    size_t i = 0, n = raw.size();
    auto emit = [&](char c) {
        out.push_back(c);
        lines.push_back(line);
    };
    while (i < n) {
        char c = raw[i];
        if (c == '\\' && i + 1 < n &&
            (raw[i + 1] == '\n' || (raw[i + 1] == '\r' && i + 2 < n && raw[i + 2] == '\n'))) {
            if (raw[i + 1] == '\r') i += 3;
            else i += 2;
            ++line;
            emit(' ');
            continue;
        }
        if (c == '/' && i + 1 < n && raw[i + 1] == '/') {
            i += 2;
            while (i < n && raw[i] != '\n') ++i;
            continue;
        }
        if (c == '/' && i + 1 < n && raw[i + 1] == '*') {
            emit(' ');
            i += 2;
            while (i < n) {
                if (raw[i] == '*' && i + 1 < n && raw[i + 1] == '/') {
                    i += 2;
                    break;
                }
                if (raw[i] == '\n') {
                    ++line;
                    emit('\n');
                }
                ++i;
            }
            continue;
        }
        if (c == '"' || c == '\'') {
            char q = c;
            emit(c);
            ++i;
            while (i < n) {
                char d = raw[i];
                if (d == '\\' && i + 1 < n) {
                    emit(d);
                    ++i;
                    if (raw[i] == '\n') ++line;
                    emit(raw[i]);
                    ++i;
                    continue;
                }
                if (d == '\n') ++line;
                emit(d);
                ++i;
                if (d == q) break;
            }
            continue;
        }
        if (c == '\n') {
            ++line;
            emit(c);
            ++i;
            continue;
        }
        emit(c);
        ++i;
    }
    lineOf = std::move(lines);
    return out;
}

struct HeaderText {
    std::string text;
    std::vector<int> lineOf;
    std::vector<std::string> quotedIncludes;
};

// Strips preprocessor directive lines (keeping line numbers) and records
// quoted #include targets. Angle-bracket includes are not followed: system
// headers are macro-heavy and the built-in table covers their common symbols.
HeaderText stripHeaderDirectives(const std::string& clean, const std::vector<int>& lines) {
    HeaderText out;
    out.text.reserve(clean.size());
    out.lineOf.reserve(clean.size());
    size_t i = 0, n = clean.size();
    while (i < n) {
        size_t end = clean.find('\n', i);
        bool hasNewline = end != std::string::npos;
        if (!hasNewline) end = n;
        size_t first = i;
        while (first < end && (clean[first] == ' ' || clean[first] == '\t' || clean[first] == '\r')) ++first;
        bool directive = first < end && clean[first] == '#';
        if (directive) {
            std::string d = trim(clean.substr(first + 1, end - first - 1));
            if (d.rfind("include", 0) == 0 && (d.size() == 7 || !(std::isalnum(static_cast<unsigned char>(d[7])) || d[7] == '_'))) {
                std::string rest = trim(d.substr(7));
                if (!rest.empty() && rest[0] == '"') {
                    size_t q = rest.find('"', 1);
                    if (q != std::string::npos && q > 1) out.quotedIncludes.push_back(rest.substr(1, q - 1));
                }
            }
        } else {
            for (size_t k = i; k < end; ++k) {
                out.text.push_back(clean[k]);
                out.lineOf.push_back(lines[k]);
            }
        }
        if (hasNewline) {
            out.text.push_back('\n');
            out.lineOf.push_back(lines[end]);
            i = end + 1;
        } else {
            break;
        }
    }
    return out;
}

std::vector<HToken> tokenizeHeader(const HeaderText& ht) {
    const std::string& t = ht.text;
    std::vector<HToken> toks;
    auto lineAt = [&](size_t pos) -> int {
        return pos < ht.lineOf.size() ? ht.lineOf[pos] : (ht.lineOf.empty() ? 1 : ht.lineOf.back());
    };
    auto isIdentStart = [](char c) {
        return std::isalpha(static_cast<unsigned char>(c)) || c == '_' || c == '$';
    };
    auto isIdentChar = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$';
    };
    size_t i = 0, n = t.size();
    while (i < n) {
        unsigned char uc = static_cast<unsigned char>(t[i]);
        if (std::isspace(uc)) {
            ++i;
            continue;
        }
        HToken tok;
        tok.line = lineAt(i);
        char c = t[i];
        if (isIdentStart(c)) {
            size_t j = i + 1;
            while (j < n && isIdentChar(t[j])) ++j;
            tok.kind = HToken::Kind::Ident;
            tok.text = t.substr(i, j - i);
            i = j;
        } else if (std::isdigit(uc) ||
                   (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(t[i + 1])))) {
            size_t j = i + 1;
            while (j < n) {
                char d = t[j];
                if (std::isalnum(static_cast<unsigned char>(d)) || d == '.' || d == '_') {
                    ++j;
                } else if ((d == '+' || d == '-') && j > i &&
                           (t[j - 1] == 'e' || t[j - 1] == 'E' || t[j - 1] == 'p' || t[j - 1] == 'P')) {
                    ++j;
                } else {
                    break;
                }
            }
            tok.kind = HToken::Kind::Number;
            tok.text = t.substr(i, j - i);
            i = j;
        } else if (c == '"' || c == '\'') {
            char q = c;
            size_t j = i + 1;
            std::string content;
            while (j < n) {
                char d = t[j];
                if (d == '\\' && j + 1 < n) {
                    content.push_back(d);
                    content.push_back(t[j + 1]);
                    j += 2;
                    continue;
                }
                if (d == q) {
                    ++j;
                    break;
                }
                content.push_back(d);
                ++j;
            }
            tok.kind = (q == '"') ? HToken::Kind::String : HToken::Kind::Char;
            tok.text = content;
            i = j;
        } else if (c == '.' && i + 2 < n && t[i + 1] == '.' && t[i + 2] == '.') {
            tok.kind = HToken::Kind::Punct;
            tok.text = "...";
            i += 3;
        } else if (c == ':' && i + 1 < n && t[i + 1] == ':') {
            tok.kind = HToken::Kind::Punct;
            tok.text = "::";
            i += 2;
        } else if (c == '&' && i + 1 < n && t[i + 1] == '&') {
            tok.kind = HToken::Kind::Punct;
            tok.text = "&&";
            i += 2;
        } else {
            tok.kind = HToken::Kind::Punct;
            tok.text = std::string(1, c);
            ++i;
        }
        toks.push_back(std::move(tok));
    }
    return toks;
}

// Returns the index of the ')' matching toks[open] == "(", or npos.
size_t matchParen(const std::vector<HToken>& toks, size_t open, size_t end) {
    if (open >= end || toks[open].kind != HToken::Kind::Punct || toks[open].text != "(") {
        return std::string::npos;
    }
    int depth = 0;
    for (size_t i = open; i < end; ++i) {
        if (toks[i].kind != HToken::Kind::Punct) continue;
        if (toks[i].text == "(") ++depth;
        else if (toks[i].text == ")") {
            --depth;
            if (depth == 0) return i;
        }
    }
    return std::string::npos;
}

// Returns the index just past the balanced group opened at `open`
// (toks[open] must be "("); returns `end` when unbalanced.
size_t skipBalancedParen(const std::vector<HToken>& toks, size_t open, size_t end) {
    if (open >= end || toks[open].text != "(") return open;
    int depth = 0;
    for (size_t i = open; i < end; ++i) {
        if (toks[i].kind != HToken::Kind::Punct) continue;
        if (toks[i].text == "(") ++depth;
        else if (toks[i].text == ")") {
            --depth;
            if (depth == 0) return i + 1;
        }
    }
    return end;
}

bool tokenLooksLikeAttributeCall(const std::vector<HToken>& raw, size_t i) {
    if (i >= raw.size() || raw[i].kind != HToken::Kind::Ident) return false;
    const std::string& s = raw[i].text;
    if (i + 1 >= raw.size() || raw[i + 1].kind != HToken::Kind::Punct || raw[i + 1].text != "(") {
        return false;
    }
    if (isAttrCallName(s)) return true;
    bool prefixNoise = (s.rfind("__", 0) == 0) || isMacroNoiseIdent(s) || s.rfind("_GL_", 0) == 0 ||
                       s.rfind("__attribute", 0) == 0 || s.rfind("__nonnull", 0) == 0;
    if (!prefixNoise) return false;
    // A `__`-prefixed function name can legitimately follow its return type
    // (e.g. `int __xpg_strerror_r (...)` or `FILE *__fopen_x (...)`); do not
    // eat it as an attribute when it sits in the function-name position.
    if (i > 0) {
        const HToken& prev = raw[i - 1];
        if (prev.kind == HToken::Kind::Punct && (prev.text == "*" || prev.text == "&")) return false;
        if (prev.kind == HToken::Kind::Ident) {
            const std::string& ps = prev.text;
            if (ps == "const" || ps == "volatile" || ps == "restrict") return false;
            if (isTypeKeyword(ps) && !isMacroNoiseIdent(ps)) return false;
        }
    }
    return true;
}

// Removes __attribute__((...))-style decorations and known decorator idents
// from a declaration so the remaining grammar is a plain C prototype.
std::vector<HToken> stripDeclNoise(const std::vector<HToken>& raw) {
    std::vector<HToken> out;
    out.reserve(raw.size());
    size_t i = 0, n = raw.size();
    while (i < n) {
        const HToken& t = raw[i];
        if (t.kind == HToken::Kind::Ident) {
            if (tokenLooksLikeAttributeCall(raw, i)) {
                i = skipBalancedParen(raw, i + 1, n);
                continue;
            }
            if (isAttrCallName(t.text) || isNoiseIdent(t.text)) {
                ++i;
                continue;
            }
        }
        out.push_back(t);
        ++i;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Header declaration parser
// ---------------------------------------------------------------------------

struct Specifiers {
    bool saw = false;
    bool isUnsigned = false;
    bool isSigned = false;
    int longs = 0;
    bool isShort = false;
    bool isInt = false;
    bool isChar = false;
    bool isVoid = false;
    bool isFloat = false;
    bool isDouble = false;
    bool isBool = false;
    bool unknownBase = false;
    bool isStructTag = false;
    std::string alias;
};

CTypeKind classifyTypedef(const std::string& s) {
    if (s == "size_t" || s == "rsize_t" || s == "uint64_t" || s == "uintptr_t") return CTypeKind::UInt64;
    if (s == "ssize_t" || s == "ptrdiff_t" || s == "int64_t" || s == "intptr_t" || s == "time_t" ||
        s == "off_t" || s == "off64_t") {
        return CTypeKind::SInt64;
    }
    if (s == "int32_t" || s == "pid_t" || s == "wchar_t") return CTypeKind::SInt32;
    if (s == "uint32_t" || s == "mode_t" || s == "uid_t" || s == "gid_t") return CTypeKind::UInt32;
    if (s == "int8_t" || s == "int16_t") return CTypeKind::SIntSmall;
    if (s == "uint8_t" || s == "uint16_t") return CTypeKind::UIntSmall;
    return CTypeKind::Unknown;
}

CTypeKind classifySpecifiers(const Specifiers& sp) {
    if (sp.unknownBase) return CTypeKind::Unknown;
    if (sp.isVoid && !sp.isChar && !sp.isInt && sp.longs == 0 && !sp.isShort && !sp.isFloat &&
        !sp.isDouble && !sp.isBool && !sp.isUnsigned && !sp.isSigned) {
        return CTypeKind::Void;
    }
    if (sp.isBool) return CTypeKind::Bool;
    if (sp.isFloat) return CTypeKind::Float32;
    if (sp.isDouble) return sp.longs > 0 ? CTypeKind::Unknown : CTypeKind::Double;
    if (sp.isChar) return sp.isUnsigned ? CTypeKind::UIntSmall : CTypeKind::SIntSmall;
    if (sp.isShort) return sp.isUnsigned ? CTypeKind::UIntSmall : CTypeKind::SIntSmall;
    if (sp.longs > 0) return sp.isUnsigned ? CTypeKind::UInt64 : CTypeKind::SInt64;
    if (sp.isInt || sp.isSigned || sp.isUnsigned) {
        return sp.isUnsigned ? CTypeKind::UInt32 : CTypeKind::SInt32;
    }
    if (!sp.alias.empty()) return classifyTypedef(sp.alias);
    return CTypeKind::Unknown;
}

std::string joinTypeTokens(const std::vector<HToken>& toks, size_t begin, size_t end) {
    std::string out;
    for (size_t i = begin; i < end; ++i) {
        const std::string& s = toks[i].text;
        if (s == "," || s == ")" || s == "]" || s == ";") continue;
        bool noSpaceBefore = (s == "*" || s == "[" || s == "(" || s == ")" || s == ",");
        bool prevOpen = !out.empty() && (out.back() == '*' || out.back() == '(' || out.back() == '[');
        if (!out.empty() && !noSpaceBefore && !prevOpen) out.push_back(' ');
        out += s;
    }
    return trim(out);
}

// Parses a C type (qualifiers + specifiers + pointer stars) at toks[p..end).
// Advances p past the consumed type. Returns false for unsupported/complex
// types (references, long double, unknown by-value typedefs, ...).
bool parseCType(const std::vector<HToken>& toks, size_t& p, size_t end, CProtoType& out) {
    size_t start = p;
    Specifiers sp;
    bool isConst = false;
    size_t q = p;
    while (q < end) {
        const HToken& t = toks[q];
        if (t.kind != HToken::Kind::Ident) break;
        const std::string& s = t.text;
        if (isQualifierIdent(s)) {
            if (s == "const" || s == "__const" || s == "__const__") isConst = true;
            ++q;
            continue;
        }
        if (s == "signed" || s == "__signed" || s == "__signed__") {
            sp.isSigned = true;
            sp.saw = true;
            ++q;
            continue;
        }
        if (s == "unsigned") {
            sp.isUnsigned = true;
            sp.saw = true;
            ++q;
            continue;
        }
        if (s == "long") {
            ++sp.longs;
            sp.saw = true;
            ++q;
            continue;
        }
        if (s == "short") {
            sp.isShort = true;
            sp.saw = true;
            ++q;
            continue;
        }
        if (s == "int") {
            sp.isInt = true;
            sp.saw = true;
            ++q;
            continue;
        }
        if (s == "char") {
            sp.isChar = true;
            sp.saw = true;
            ++q;
            continue;
        }
        if (s == "void") {
            sp.isVoid = true;
            sp.saw = true;
            ++q;
            continue;
        }
        if (s == "float") {
            sp.isFloat = true;
            sp.saw = true;
            ++q;
            continue;
        }
        if (s == "double") {
            sp.isDouble = true;
            sp.saw = true;
            ++q;
            continue;
        }
        if (s == "bool" || s == "_Bool") {
            sp.isBool = true;
            sp.saw = true;
            ++q;
            continue;
        }
        if (s == "struct" || s == "union" || s == "enum" || s == "class") {
            sp.unknownBase = true;
            sp.saw = true;
            sp.isStructTag = true;
            ++q;
            // Optional tag name (and optional C++ template arguments, skipped).
            if (q < end && toks[q].kind == HToken::Kind::Ident && !isQualifierIdent(toks[q].text)) ++q;
            if (q < end && toks[q].text == "<") {
                int depth = 0;
                while (q < end) {
                    if (toks[q].text == "<") ++depth;
                    else if (toks[q].text == ">") {
                        --depth;
                        if (depth == 0) {
                            ++q;
                            break;
                        }
                    }
                    ++q;
                }
            }
            continue;
        }
        if (isTypeKeyword(s)) {
            if (sp.saw) {
                // Combination such as `unsigned size_t` or `long size_t`: treat
                // as an unknown base rather than guessing.
                if (!sp.alias.empty() || sp.isStructTag) sp.unknownBase = true;
                if (sp.longs > 0 || sp.isUnsigned || sp.isSigned || sp.isInt || sp.isShort || sp.isChar) {
                    sp.unknownBase = true;
                }
            }
            if (!sp.alias.empty() && sp.alias != s) sp.unknownBase = true;
            sp.alias = s;
            sp.saw = true;
            ++q;
            continue;
        }
        // Unknown identifier: either an unknown typedef base or the function/
        // parameter name. Handled by the caller (parseCType fails unless it is
        // followed by a pointer star, meaning a pointer-to-unknown type).
        break;
    }
    if (!sp.saw) {
        if (q < end && toks[q].kind == HToken::Kind::Ident) {
            // `FILE *fopen(...)` / `struct tm *localtime(...)`: unknown base
            // used through a pointer is still a pointer parameter/return.
            size_t look = q + 1;
            while (look < end && toks[look].kind == HToken::Kind::Ident &&
                   isQualifierIdent(toks[look].text)) {
                ++look;
            }
            if (look < end && toks[look].kind == HToken::Kind::Punct && toks[look].text == "*") {
                sp.unknownBase = true;
                sp.saw = true;
                ++q;  // consume the unknown typedef name
            } else {
                return false;
            }
        } else {
            return false;
        }
    }
    // Pointer / reference suffix.
    int stars = 0;
    while (q < end) {
        const HToken& t = toks[q];
        if (t.kind == HToken::Kind::Ident && isQualifierIdent(t.text)) {
            if (t.text == "const" || t.text == "__const" || t.text == "__const__") isConst = true;
            ++q;
            continue;
        }
        if (t.kind == HToken::Kind::Punct && t.text == "*") {
            ++stars;
            ++q;
            continue;
        }
        if (t.kind == HToken::Kind::Punct && (t.text == "&" || t.text == "&&")) {
            return false;  // C++ references are not representable in H externs
        }
        break;
    }
    CTypeKind base = classifySpecifiers(sp);
    CTypeKind kind = base;
    if (stars > 0) {
        if (sp.isChar && !sp.isUnsigned && !sp.isSigned && sp.longs == 0 && !sp.isShort) {
            kind = CTypeKind::CharPtr;
        } else if (sp.isVoid && !sp.isChar && !sp.isInt && sp.longs == 0 && !sp.isShort &&
                   !sp.isFloat && !sp.isDouble && !sp.isBool && !sp.isUnsigned && !sp.isSigned) {
            kind = CTypeKind::VoidPtr;
        } else {
            kind = CTypeKind::Ptr;
        }
    } else {
        if (base == CTypeKind::Unknown) return false;
        kind = base;
    }
    // `char *` etc: preserve the actual constness of the pointee for display;
    // for CharPtr, isConst is informational (both forms map to CStr).
    CProtoType ct;
    ct.kind = kind;
    ct.isConst = isConst;
    ct.text = joinTypeTokens(toks, start, q);
    if (ct.text.empty()) ct.text = "?";
    out = std::move(ct);
    p = q;
    return true;
}

bool splitParamRanges(const std::vector<HToken>& toks, size_t begin, size_t end,
                      std::vector<std::pair<size_t, size_t>>& out) {
    size_t start = begin;
    int paren = 0, brack = 0, brace = 0, angle = 0;
    for (size_t i = begin; i < end; ++i) {
        if (toks[i].kind != HToken::Kind::Punct) continue;
        const std::string& s = toks[i].text;
        if (s == "(") ++paren;
        else if (s == ")") {
            if (paren == 0) return false;
            --paren;
        } else if (s == "[") ++brack;
        else if (s == "]") {
            if (brack == 0) return false;
            --brack;
        } else if (s == "{") ++brace;
        else if (s == "}") {
            if (brace == 0) return false;
            --brace;
        } else if (s == "<" && paren == 0 && brack == 0) {
            ++angle;
        } else if (s == ">" && paren == 0 && brack == 0 && angle > 0) {
            --angle;
        } else if (s == "," && paren == 0 && brack == 0 && brace == 0 && angle == 0) {
            out.push_back({start, i});
            start = i + 1;
        }
    }
    if (paren || brack || brace) return false;
    if (start < end) out.push_back({start, end});
    else if (begin < end) return false;  // trailing comma
    return true;
}

bool parseParamRange(const std::vector<HToken>& toks, size_t begin, size_t end, CProtoType& out) {
    // Ignore C++ default arguments (`int x = 0`) from the top-level '=' on.
    size_t stop = end;
    for (size_t i = begin; i < end; ++i) {
        if (toks[i].kind == HToken::Kind::Punct && toks[i].text == "=") {
            stop = i;
            break;
        }
    }
    size_t p = begin;
    CProtoType pt;
    if (!parseCType(toks, p, stop, pt)) return false;
    bool isArray = false;
    for (size_t i = p; i < stop; ++i) {
        const HToken& t = toks[i];
        if (t.kind == HToken::Kind::Punct) {
            if (t.text == "(") return false;  // function pointer parameter
            if (t.text == "[" ) isArray = true;
            else if (t.text == "&" || t.text == "&&" || t.text == "::" || t.text == "<" ||
                     t.text == ">") {
                return false;
            }
        }
    }
    if (isArray) {
        // Array parameters decay to pointers. `char x[]` is a C string; any
        // other array is an opaque pointer (Int handle).
        bool plainChar = pt.kind == CTypeKind::SIntSmall && pt.text.find("char") != std::string::npos &&
                         pt.text.find("unsigned") == std::string::npos &&
                         pt.text.find("signed") == std::string::npos &&
                         pt.text.find('*') == std::string::npos;
        pt.kind = plainChar ? CTypeKind::CharPtr : CTypeKind::Ptr;
        pt.text += "[]";
    }
    out = std::move(pt);
    return true;
}

bool parseFunctionDeclTokens(const std::vector<HToken>& toks, CFunctionProto& out) {
    if (toks.empty()) return false;
    size_t p = 0;
    // Skip leading storage/annotations; `extern "C"` may prefix the type.
    while (p < toks.size()) {
        const HToken& t = toks[p];
        if (t.kind == HToken::Kind::String) {
            ++p;
            continue;
        }
        if (t.kind == HToken::Kind::Ident) {
            const std::string& s = t.text;
            if (s == "extern") {
                ++p;
                if (p < toks.size() && toks[p].kind == HToken::Kind::String) ++p;
                continue;
            }
            if (isNoiseIdent(s)) {
                ++p;
                continue;
            }
            if (s == "typedef" || s == "using" || s == "namespace" || s == "template" ||
                s == "class" || s == "friend" || s == "static_assert" || s == "_Static_assert" ||
                s == "public" || s == "private" || s == "protected") {
                return false;
            }
            if (isMacroNoiseIdent(s) && !isTypeKeyword(s)) {
                ++p;
                continue;
            }
        }
        break;
    }
    if (p >= toks.size()) return false;
    // Reject declarations that are clearly not plain C function prototypes.
    if (toks[p].kind == HToken::Kind::Ident && toks[p].text == "typedef") return false;
    CProtoType ret;
    if (!parseCType(toks, p, toks.size(), ret)) return false;
    if (p >= toks.size() || toks[p].kind != HToken::Kind::Ident) return false;
    std::string name = toks[p].text;
    if (name.empty()) return false;
    int nameLine = toks[p].line;
    ++p;
    if (p >= toks.size() || toks[p].kind != HToken::Kind::Punct || toks[p].text != "(") return false;
    size_t open = p;
    size_t close = matchParen(toks, open, toks.size());
    if (close == std::string::npos) return false;
    CFunctionProto proto;
    proto.name = name;
    proto.ret = ret;
    proto.line = nameLine;
    if (close == open + 1) {
        proto.zeroParams = true;
    } else {
        std::vector<std::pair<size_t, size_t>> ranges;
        if (!splitParamRanges(toks, open + 1, close, ranges)) return false;
        if (ranges.size() == 1 && ranges[0].second == ranges[0].first + 1 &&
            toks[ranges[0].first].kind == HToken::Kind::Ident &&
            toks[ranges[0].first].text == "void") {
            proto.zeroParams = true;
        } else {
            for (size_t r = 0; r < ranges.size(); ++r) {
                size_t b = ranges[r].first, e = ranges[r].second;
                if (b >= e) return false;
                if (e == b + 1 && toks[b].kind == HToken::Kind::Punct && toks[b].text == "...") {
                    if (r + 1 != ranges.size()) return false;
                    proto.variadic = true;
                    break;
                }
                CProtoType pt;
                if (!parseParamRange(toks, b, e, pt)) return false;
                if (pt.kind == CTypeKind::Void && ranges.size() > 1) return false;
                proto.params.push_back(std::move(pt));
            }
        }
    }
    out = std::move(proto);
    return true;
}

void scanHeaderTokens(const std::vector<HToken>& toks, const std::string& headerPath,
                      std::vector<CFunctionProto>& out, std::unordered_set<std::string>& seen) {
    std::vector<HToken> decl;
    bool overflow = false;
    size_t i = 0, n = toks.size();
    auto record = [&](const std::vector<HToken>& raw) {
        if (overflow || raw.empty()) return;
        std::vector<HToken> cleaned = stripDeclNoise(raw);
        CFunctionProto proto;
        if (!parseFunctionDeclTokens(cleaned, proto)) return;
        proto.header = headerPath;
        if (seen.insert(proto.name).second) out.push_back(std::move(proto));
    };
    while (i < n) {
        const HToken& t = toks[i];
        if (t.kind == HToken::Kind::Punct && t.text == "{") {
            std::vector<HToken> cleaned = stripDeclNoise(decl);
            size_t q = 0;
            while (q < cleaned.size() && cleaned[q].kind == HToken::Kind::Ident &&
                   isMacroNoiseIdent(cleaned[q].text)) {
                ++q;
            }
            bool isExternC = q + 1 < cleaned.size() && cleaned[q].kind == HToken::Kind::Ident &&
                             cleaned[q].text == "extern" &&
                             cleaned[q + 1].kind == HToken::Kind::String && cleaned[q + 1].text == "C";
            if (isExternC) {
                decl.clear();
                overflow = false;
                ++i;
                continue;
            }
            record(decl);
            decl.clear();
            overflow = false;
            // Skip the balanced block (struct/class/namespace/function body).
            int depth = 1;
            ++i;
            while (i < n && depth > 0) {
                if (toks[i].kind == HToken::Kind::Punct && toks[i].text == "{") ++depth;
                else if (toks[i].kind == HToken::Kind::Punct && toks[i].text == "}") --depth;
                ++i;
            }
            continue;
        }
        if (t.kind == HToken::Kind::Punct && t.text == "}") {
            decl.clear();
            overflow = false;
            ++i;
            continue;
        }
        if (t.kind == HToken::Kind::Punct && t.text == ";") {
            record(decl);
            decl.clear();
            overflow = false;
            ++i;
            continue;
        }
        if (!overflow) {
            if (decl.size() >= 2048) {
                decl.clear();
                overflow = true;
            } else {
                decl.push_back(t);
            }
        }
        ++i;
    }
}

void parseHeaderFileRecursive(const std::string& path, const std::vector<std::string>& searchPaths,
                              int depth, std::unordered_set<std::string>& visited,
                              std::unordered_set<std::string>& seen, HeaderParseOutcome& outcome) {
    std::error_code ec;
    fs::path canon = fs::weakly_canonical(fs::path(path), ec);
    std::string key = ec ? path : canon.string();
    if (!visited.insert(key).second) return;
    std::error_code sizeEc;
    uintmax_t fileSize = fs::file_size(path, sizeEc);
    if (sizeEc || fileSize > (8u << 20)) return;  // unreadable or absurdly large
    std::ifstream in(path, std::ios::binary);
    if (!in) return;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (raw.empty() && !in.good() && !in.eof()) return;
    outcome.parsedFiles.push_back(path);
    std::vector<int> lines;
    std::string clean = cleanHeaderSource(raw, lines);
    HeaderText ht = stripHeaderDirectives(clean, lines);
    // Follow quoted includes relative to this header's directory first.
    if (depth < 8) {
        std::string dir = fs::path(path).parent_path().string();
        for (const std::string& inc : ht.quotedIncludes) {
            auto resolved = resolveFfiHeaderPath(inc, searchPaths, dir);
            if (resolved) {
                parseHeaderFileRecursive(*resolved, searchPaths, depth + 1, visited, seen, outcome);
            }
        }
    }
    std::vector<HToken> toks = tokenizeHeader(ht);
    scanHeaderTokens(toks, path, outcome.prototypes, seen);
}

}  // namespace

std::string CFunctionProto::signature() const {
    std::string s = ret.text.empty() ? "?" : ret.text;
    s += " " + name + "(";
    bool first = true;
    for (const CProtoType& p : params) {
        if (!first) s += ", ";
        first = false;
        s += p.text.empty() ? "?" : p.text;
    }
    if (variadic) {
        if (!first) s += ", ";
        s += "...";
        first = false;
    }
    if (first) s += zeroParams ? "void" : "";
    s += ")";
    return s;
}

std::optional<std::string> resolveFfiHeaderPath(const std::string& include,
                                                const std::vector<std::string>& searchPaths,
                                                const std::string& relativeToDir) {
    std::string name = trim(include);
    if (name.size() >= 2) {
        if ((name.front() == '<' && name.back() == '>') ||
            (name.front() == '"' && name.back() == '"')) {
            name = trim(name.substr(1, name.size() - 2));
        }
    }
    if (name.empty()) return std::nullopt;
    fs::path raw(name);
    std::vector<fs::path> candidates;
    if (raw.is_absolute()) {
        candidates.push_back(raw);
    } else {
        if (!relativeToDir.empty()) candidates.push_back(fs::path(relativeToDir) / raw);
        for (const std::string& root : searchPaths) {
            if (!root.empty()) candidates.push_back(fs::path(root) / raw);
        }
        std::error_code ec;
        fs::path cwd = fs::current_path(ec);
        if (!ec) candidates.push_back(cwd / raw);
        candidates.push_back(fs::path("/usr/local/include") / raw);
        candidates.push_back(fs::path("/usr/include") / raw);
#if defined(_WIN32)
        // Windows host: INCLUDE/CPATH (e.g. a Visual Studio or MinGW shell),
        // the Windows SDK UCRT/UM/shared headers, common MinGW/MSYS2 installs
        // and headers shipped next to hydrogen.exe.  Standard headers are
        // best-effort: when none are found the built-in ABI table and the H
        // declaration still drive code generation (see parseFfiHeaders).
        for (const char* var : {"INCLUDE", "CPATH", "C_INCLUDE_PATH"}) {
            const char* env = std::getenv(var);
            if (!env || !*env) continue;
            for (const std::string& dir : host::splitPathList(env)) {
                if (!dir.empty()) candidates.push_back(fs::path(dir) / raw);
            }
        }
        auto addSdkRoot = [&](const fs::path& base) {
            std::error_code ec;
            if (!fs::is_directory(base, ec)) return;
            for (fs::directory_iterator it(base, ec), end; !ec && it != end; it.increment(ec)) {
                if (!it->is_directory(ec)) continue;
                const fs::path& p = it->path();
                candidates.push_back(p / "ucrt" / raw);
                candidates.push_back(p / "um" / raw);
                candidates.push_back(p / "shared" / raw);
                candidates.push_back(p / raw);
            }
        };
        addSdkRoot(fs::path("C:/Program Files (x86)/Windows Kits/10/Include"));
        addSdkRoot(fs::path("C:/Program Files/Windows Kits/10/Include"));
        for (const char* d : {"C:/msys64/ucrt64/include", "C:/msys64/mingw64/include",
                              "C:/msys64/clang64/include", "C:/mingw64/include",
                              "C:/mingw32/include", "C:/TDM-GCC-64/include"}) {
            candidates.push_back(fs::path(d) / raw);
        }
        {
            std::string self = host::selfExePath();
            if (!self.empty()) {
                fs::path dir = fs::path(self).parent_path();
                candidates.push_back(dir / "include" / raw);
                candidates.push_back(dir / ".." / "include" / raw);
                candidates.push_back(dir / ".." / "x86_64-w64-mingw32" / "include" / raw);
            }
        }
#endif
    }
    for (const fs::path& cand : candidates) {
        if (fileIsRegular(cand)) {
            std::error_code ec;
            fs::path abs = fs::weakly_canonical(cand, ec);
            return ec ? cand.lexically_normal().string() : abs.string();
        }
    }
    return std::nullopt;
}

HeaderParseOutcome parseFfiHeaders(const std::vector<std::string>& includes,
                                   const std::vector<std::string>& searchPaths) {
    HeaderParseOutcome outcome;
    std::unordered_set<std::string> visited;
    std::unordered_set<std::string> seen;
    for (const std::string& inc : includes) {
        auto resolved = resolveFfiHeaderPath(inc, searchPaths);
        if (!resolved) {
            outcome.missingHeaders.push_back(inc);
            continue;
        }
        parseHeaderFileRecursive(*resolved, searchPaths, 0, visited, seen, outcome);
    }
    return outcome;
}

std::optional<CAbiRet> inferAbiFromCProto(const CProtoType& ret) {
    switch (ret.kind) {
        case CTypeKind::SInt32:
            return CAbiRet::S32;
        case CTypeKind::UInt32:
            return CAbiRet::U32;
        case CTypeKind::SInt64:
            return CAbiRet::S64;
        case CTypeKind::UInt64:
            return CAbiRet::U64;
        case CTypeKind::Double:
            return CAbiRet::F64;
        case CTypeKind::Bool:
            return CAbiRet::Bool;
        case CTypeKind::CharPtr:
            return CAbiRet::CStr;
        case CTypeKind::Void:
            return CAbiRet::Void;
        case CTypeKind::Ptr:
        case CTypeKind::VoidPtr:
            return CAbiRet::S64;
        case CTypeKind::Float32:
        case CTypeKind::SIntSmall:
        case CTypeKind::UIntSmall:
        case CTypeKind::Unknown:
        default:
            return std::nullopt;
    }
}

namespace {

const char* hTypeName(FfiHType t) {
    switch (t) {
        case FfiHType::Int: return "Int";
        case FfiHType::Float: return "Float";
        case FfiHType::Bool: return "Bool";
        case FfiHType::String: return "String";
        case FfiHType::Unit: return "Unit";
    }
    return "?";
}

bool cTypeAcceptsHInt(CTypeKind k) {
    switch (k) {
        case CTypeKind::SInt32:
        case CTypeKind::UInt32:
        case CTypeKind::SInt64:
        case CTypeKind::UInt64:
        case CTypeKind::SIntSmall:
        case CTypeKind::UIntSmall:
        case CTypeKind::Ptr:
        case CTypeKind::VoidPtr:
            return true;
        default:
            return false;
    }
}

std::string floatUnsupportedNote(CTypeKind k) {
    if (k == CTypeKind::Float32) {
        return " (C 'float' is not supported: Hydrogen Float is an IEEE double; declare the C "
               "function with 'double' or wrap it)";
    }
    return "";
}

bool paramCompatible(FfiHType h, CTypeKind c) {
    switch (h) {
        case FfiHType::Int: return cTypeAcceptsHInt(c);
        case FfiHType::Float: return c == CTypeKind::Double;
        case FfiHType::Bool: return c == CTypeKind::Bool;
        case FfiHType::String: return c == CTypeKind::CharPtr;
        case FfiHType::Unit: return false;  // sema rejects Unit parameters
    }
    return false;
}

bool returnCompatible(FfiHType h, CTypeKind c) {
    switch (h) {
        case FfiHType::Int: return cTypeAcceptsHInt(c);
        case FfiHType::Float: return c == CTypeKind::Double;
        case FfiHType::Bool: return c == CTypeKind::Bool;
        case FfiHType::String: return c == CTypeKind::CharPtr;
        case FfiHType::Unit: return c == CTypeKind::Void;
    }
    return false;
}

std::string protoLocation(const CFunctionProto& proto) {
    if (proto.header.empty()) return "";
    return " (" + proto.header + ":" + std::to_string(proto.line) + ")";
}

}  // namespace

std::string checkFfiSignature(const std::vector<FfiHType>& params, FfiHType ret,
                              const CFunctionProto& proto) {
    const std::string sig = proto.signature();
    const std::string loc = protoLocation(proto);
    size_t named = proto.params.size();
    if (proto.variadic) {
        if (params.size() < named) {
            return "parameter count mismatch: Hydrogen declaration takes " +
                   std::to_string(params.size()) + " parameter(s) but C prototype '" + sig + "'" +
                   loc + " requires at least " + std::to_string(named) + " named parameter(s)";
        }
    } else {
        if (params.size() != named) {
            return "parameter count mismatch: Hydrogen declaration takes " +
                   std::to_string(params.size()) + " parameter(s) but C prototype '" + sig + "'" +
                   loc + " takes " + std::to_string(named);
        }
    }
    for (size_t i = 0; i < named; ++i) {
        if (!paramCompatible(params[i], proto.params[i].kind)) {
            std::string msg = "parameter " + std::to_string(i + 1) + " has Hydrogen type '" +
                              hTypeName(params[i]) + "', which is not compatible with C type '" +
                              proto.params[i].text + "' in header prototype '" + sig + "'" + loc;
            msg += floatUnsupportedNote(proto.params[i].kind);
            return msg;
        }
    }
    if (!returnCompatible(ret, proto.ret.kind)) {
        std::string target = proto.ret.kind == CTypeKind::Void ? "void" : proto.ret.text;
        std::string msg = "return type Hydrogen '" + std::string(hTypeName(ret)) +
                          "' is not compatible with C return type '" + target +
                          "' in header prototype '" + sig + "'" + loc;
        if (ret == FfiHType::Unit && proto.ret.kind != CTypeKind::Void) {
            msg += " (Unit requires a C function returning 'void')";
        }
        msg += floatUnsupportedNote(proto.ret.kind);
        return msg;
    }
    return "";
}

// ===========================================================================
// ELF64 .dynamic/.dynsym reader
// ===========================================================================

namespace {

uint16_t elf16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}
uint32_t elf32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
uint64_t elf64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(p[i]) << (8 * i);
    return v;
}

struct BinaryFile {
    std::ifstream f;
    uint64_t size = 0;
    std::string path;

    bool open(const std::string& p, std::string& error) {
        path = p;
        f.open(p, std::ios::binary);
        if (!f) {
            error = "cannot open '" + p + "'";
            return false;
        }
        f.seekg(0, std::ios::end);
        std::streamoff end = f.tellg();
        if (end < 0) {
            error = "cannot determine size of '" + p + "'";
            return false;
        }
        size = static_cast<uint64_t>(end);
        return true;
    }

    bool read(uint64_t off, uint64_t len, void* dst, std::string& error) {
        if (off > size || len > size - off) {
            error = "truncated file '" + path + "'";
            return false;
        }
        if (len == 0) return true;
        f.clear();
        f.seekg(static_cast<std::streamoff>(off), std::ios::beg);
        f.read(static_cast<char*>(dst), static_cast<std::streamsize>(len));
        if (!f) {
            error = "read failed on '" + path + "'";
            return false;
        }
        return true;
    }

    bool readVec(uint64_t off, uint64_t len, std::vector<uint8_t>& out, std::string& error) {
        if (len > (256u << 20)) {
            error = "unreasonable ELF table size in '" + path + "'";
            return false;
        }
        out.resize(static_cast<size_t>(len));
        return read(off, len, out.data(), error);
    }
};

struct ElfLoadSegment {
    uint64_t off = 0, vaddr = 0, filesz = 0, memsz = 0;
};

bool gnuHashSymbolCount(BinaryFile& file, const std::vector<ElfLoadSegment>& loads, uint64_t gnuHashV,
                        uint32_t& count, std::string& error) {
    auto v2o = [&](uint64_t v, uint64_t len, uint64_t& out) -> bool {
        for (const ElfLoadSegment& l : loads) {
            if (v >= l.vaddr && v - l.vaddr < l.filesz && len <= l.filesz - (v - l.vaddr)) {
                out = l.off + (v - l.vaddr);
                return true;
            }
        }
        return false;
    };
    uint64_t off = 0;
    if (!v2o(gnuHashV, 16, off)) {
        error = "GNU hash header is not mapped by a PT_LOAD segment";
        return false;
    }
    uint8_t hdr[16];
    if (!file.read(off, 16, hdr, error)) return false;
    uint32_t nbuckets = elf32(hdr + 0);
    uint32_t symoffset = elf32(hdr + 4);
    uint32_t bloomSize = elf32(hdr + 8);
    if (nbuckets == 0 || nbuckets > 4000000u || bloomSize > 4000000u || symoffset > 40000000u) {
        error = "invalid GNU hash header";
        return false;
    }
    uint64_t bucketsV = gnuHashV + 16 + static_cast<uint64_t>(bloomSize) * 8;
    uint64_t chainsV = bucketsV + static_cast<uint64_t>(nbuckets) * 4;
    uint64_t bucketsOff = 0;
    if (!v2o(bucketsV, static_cast<uint64_t>(nbuckets) * 4, bucketsOff)) {
        error = "GNU hash buckets are not mapped";
        return false;
    }
    std::vector<uint8_t> buckets(static_cast<size_t>(nbuckets) * 4);
    if (!file.read(bucketsOff, buckets.size(), buckets.data(), error)) return false;
    uint64_t maxIndex = symoffset;
    bool any = false;
    const uint64_t kMaxSymbols = 5000000;
    for (uint32_t b = 0; b < nbuckets; ++b) {
        uint32_t idx = elf32(buckets.data() + b * 4);
        if (idx == 0) continue;
        if (idx < symoffset) {
            error = "invalid GNU hash bucket index";
            return false;
        }
        uint64_t cur = idx;
        uint64_t guard = 0;
        while (true) {
            if (++guard > kMaxSymbols || cur >= kMaxSymbols) {
                error = "GNU hash chain too long";
                return false;
            }
            uint64_t chainOff = 0;
            if (!v2o(chainsV + (cur - symoffset) * 4, 4, chainOff)) {
                error = "GNU hash chain is not mapped";
                return false;
            }
            uint8_t word[4];
            if (!file.read(chainOff, 4, word, error)) return false;
            any = true;
            if (cur + 1 > maxIndex) maxIndex = cur + 1;
            if (elf32(word) & 1u) break;
            ++cur;
        }
    }
    count = static_cast<uint32_t>(any ? maxIndex : symoffset);
    return true;
}

bool splitRunpath(const std::string& s, std::vector<std::string>& out) {
    size_t i = 0;
    while (i <= s.size()) {
        size_t c = s.find(':', i);
        if (c == std::string::npos) c = s.size();
        if (c > i) out.push_back(s.substr(i, c - i));
        if (c == s.size()) break;
        i = c + 1;
    }
    return true;
}

}  // namespace

bool readElfLibraryInfo(const std::string& path, ElfLibraryInfo& out, std::string& error) {
    out = ElfLibraryInfo{};
    out.path = path;
    BinaryFile file;
    if (!file.open(path, error)) return false;
    if (file.size < 64) {
        error = "not an ELF file (too small)";
        return false;
    }
    uint8_t eh[64];
    if (!file.read(0, 64, eh, error)) return false;
    if (eh[0] != 0x7f || eh[1] != 'E' || eh[2] != 'L' || eh[3] != 'F') {
        error = "not an ELF file";
        return false;
    }
    if (eh[4] != 2) {
        error = "not a 64-bit ELF file";
        return false;
    }
    if (eh[5] != 1) {
        error = "not a little-endian ELF file";
        return false;
    }
    uint64_t phoff = elf64(eh + 32);
    uint16_t phentsize = elf16(eh + 54);
    uint16_t phnum = elf16(eh + 56);
    if (phentsize < 56 || phnum == 0 || phnum > 4096) {
        error = "invalid ELF program header table";
        return false;
    }
    std::vector<uint8_t> phbuf;
    if (!file.readVec(phoff, static_cast<uint64_t>(phentsize) * phnum, phbuf, error)) return false;
    std::vector<ElfLoadSegment> loads;
    bool haveDynamic = false;
    uint64_t dynOff = 0, dynSize = 0;
    for (uint16_t i = 0; i < phnum; ++i) {
        const uint8_t* ph = phbuf.data() + static_cast<size_t>(i) * phentsize;
        uint32_t type = elf32(ph);
        uint64_t off = elf64(ph + 8);
        uint64_t vaddr = elf64(ph + 16);
        uint64_t filesz = elf64(ph + 32);
        uint64_t memsz = elf64(ph + 40);
        if (type == 1) loads.push_back({off, vaddr, filesz, memsz});
        else if (type == 2) {
            haveDynamic = true;
            dynOff = off;
            dynSize = filesz;
        }
    }
    if (!haveDynamic || dynSize == 0 || dynSize > (4u << 20)) {
        error = "ELF file has no usable PT_DYNAMIC segment";
        return false;
    }
    std::vector<uint8_t> dynbuf;
    if (!file.readVec(dynOff, dynSize, dynbuf, error)) return false;
    std::vector<std::pair<uint64_t, uint64_t>> dyn;
    for (size_t o = 0; o + 16 <= dynbuf.size(); o += 16) {
        uint64_t tag = elf64(dynbuf.data() + o);
        uint64_t val = elf64(dynbuf.data() + o + 8);
        if (tag == 0) break;
        dyn.push_back({tag, val});
    }
    auto tagVal = [&](uint64_t tag, uint64_t& val) -> bool {
        for (const auto& kv : dyn) {
            if (kv.first == tag) {
                val = kv.second;
                return true;
            }
        }
        return false;
    };
    auto v2o = [&](uint64_t v, uint64_t len, uint64_t& off) -> bool {
        for (const ElfLoadSegment& l : loads) {
            if (v >= l.vaddr && v - l.vaddr < l.filesz && len <= l.filesz - (v - l.vaddr)) {
                off = l.off + (v - l.vaddr);
                return true;
            }
        }
        return false;
    };
    uint64_t strtabV = 0, strsz = 0;
    if (!tagVal(5, strtabV) || !tagVal(10, strsz) || strsz == 0 || strsz > (64u << 20)) {
        error = "ELF file has no usable DT_STRTAB/DT_STRSZ";
        return false;
    }
    uint64_t strtabOff = 0;
    if (!v2o(strtabV, strsz, strtabOff)) {
        error = "DT_STRTAB is not mapped by a PT_LOAD segment";
        return false;
    }
    std::vector<uint8_t> strtab;
    if (!file.readVec(strtabOff, strsz, strtab, error)) return false;
    auto strAt = [&](uint64_t off, std::string& s) -> bool {
        if (off >= strtab.size()) return false;
        size_t end = static_cast<size_t>(off);
        size_t limit = std::min(strtab.size(), end + (1u << 16));
        while (end < limit && strtab[end] != 0) ++end;
        if (end >= limit) return false;
        s.assign(reinterpret_cast<const char*>(strtab.data() + off), end - static_cast<size_t>(off));
        return true;
    };
    uint64_t sonameOff = 0;
    if (tagVal(14, sonameOff)) strAt(sonameOff, out.soname);
    for (const auto& kv : dyn) {
        if (kv.first == 1) {
            std::string name;
            if (strAt(kv.second, name) && !name.empty()) out.needed.push_back(name);
        }
    }
    for (const auto& kv : dyn) {
        if (kv.first == 29 || kv.first == 15) {
            std::string rp;
            if (strAt(kv.second, rp)) splitRunpath(rp, out.runpaths);
        }
    }
    // Symbol table.
    uint64_t symtabV = 0, syment = 24;
    if (!tagVal(6, symtabV)) {
        error = "ELF file has no DT_SYMTAB";
        return false;
    }
    tagVal(11, syment);
    if (syment != 24) {
        error = "unsupported ELF64 symbol entry size";
        return false;
    }
    auto noSymbolTable = [&](const std::string& why) {
        // Metadata (SONAME/DT_NEEDED/RUNPATH) is still usable; symbol
        // validation is simply disabled for this library.
        out.symbolTableValid = false;
        out.definedSymbols.clear();
        error = why;
        return true;
    };
    uint32_t symCount = 0;
    uint64_t hashV = 0;
    if (tagVal(4, hashV)) {
        uint64_t hashOff = 0;
        if (!v2o(hashV, 8, hashOff)) return noSymbolTable("DT_HASH is not mapped");
        uint8_t hh[8];
        if (!file.read(hashOff, 8, hh, error)) {
            out.symbolTableValid = false;
            return true;
        }
        symCount = elf32(hh + 4);
    } else if (tagVal(0x6ffffef5, hashV)) {
        if (!gnuHashSymbolCount(file, loads, hashV, symCount, error)) return noSymbolTable(error);
    } else {
        return noSymbolTable("ELF file has neither DT_HASH nor DT_GNU_HASH");
    }
    if (symCount == 0 || symCount > 5000000u) return noSymbolTable("invalid ELF symbol table size");
    uint64_t symtabOff = 0;
    if (!v2o(symtabV, static_cast<uint64_t>(symCount) * 24, symtabOff)) {
        return noSymbolTable("DT_SYMTAB is not mapped by a PT_LOAD segment");
    }
    std::vector<uint8_t> symtab;
    if (!file.readVec(symtabOff, static_cast<uint64_t>(symCount) * 24, symtab, error)) {
        out.symbolTableValid = false;
        return true;
    }
    std::unordered_set<std::string> seen;
    for (uint32_t i = 1; i < symCount; ++i) {
        const uint8_t* e = symtab.data() + static_cast<size_t>(i) * 24;
        uint32_t nameOff = elf32(e + 0);
        uint8_t info = e[4];
        uint16_t shndx = elf16(e + 6);
        if (shndx == 0) continue;  // SHN_UNDEF: imported, not defined here
        uint8_t bind = static_cast<uint8_t>(info >> 4);
        if (bind != 1 && bind != 2 && bind != 10) continue;  // GLOBAL, WEAK, GNU_UNIQUE
        std::string name;
        if (!strAt(nameOff, name) || name.empty()) continue;
        if (seen.insert(name).second) out.definedSymbols.push_back(name);
    }
    out.symbolTableValid = true;
    return true;
}

// ===========================================================================
// Link resolution + symbol validation
// ===========================================================================

namespace {

std::vector<std::string> environmentLibraryDirs() {
    std::vector<std::string> dirs;
    const char* env = std::getenv("LD_LIBRARY_PATH");
    if (!env) return dirs;
    std::string s(env);
    size_t i = 0;
    while (i <= s.size()) {
        size_t c = s.find(':', i);
        if (c == std::string::npos) c = s.size();
        if (c > i) dirs.push_back(s.substr(i, c - i));
        if (c == s.size()) break;
        i = c + 1;
    }
    return dirs;
}

std::vector<std::string> standardLibraryDirs() {
    // Both Linux targets are supported by the same compiler binary, so both
    // multiarch library directories are searched (the symbols/SONAMEs of
    // libc/libm are target-independent for validation; missing directories
    // are simply skipped).  AArch64 paths stay first to keep ARM64 behaviour
    // unchanged.
    return {"/usr/lib/aarch64-linux-gnu", "/lib/aarch64-linux-gnu",
            "/usr/lib/x86_64-linux-gnu", "/lib/x86_64-linux-gnu", "/usr/local/lib",
            "/usr/lib", "/lib", "/usr/lib64", "/lib64"};
}

std::vector<std::string> baseSearchDirs(const std::vector<std::string>& searchPaths) {
    std::vector<std::string> dirs;
    for (const std::string& p : searchPaths) {
        if (!p.empty()) dirs.push_back(p);
    }
    std::error_code ec;
    fs::path cwd = fs::current_path(ec);
    if (!ec) dirs.push_back(cwd.string());
    for (const std::string& d : environmentLibraryDirs()) dirs.push_back(d);
    for (const std::string& d : standardLibraryDirs()) dirs.push_back(d);
    // Dedup preserving order.
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    for (const std::string& d : dirs) {
        std::string norm = fs::path(d).lexically_normal().string();
        if (norm.empty()) continue;
        if (seen.insert(norm).second) out.push_back(norm);
    }
    return out;
}

std::string findFileInDirs(const std::string& name, const std::vector<std::string>& dirs) {
    if (name.empty()) return {};
    std::error_code ec;
    fs::path raw(name);
    if (raw.is_absolute()) return fileIsRegular(raw) ? raw.lexically_normal().string() : std::string();
    for (const std::string& d : dirs) {
        fs::path cand = fs::path(d) / raw;
        if (fileIsRegular(cand)) return cand.lexically_normal().string();
    }
    return {};
}

// Finds `lib<name>.so.<version>` in dirs when no plain `lib<name>.so` exists.
std::string findVersionedLib(const std::string& name, const std::vector<std::string>& dirs) {
    std::string prefix = "lib" + name + ".so.";
    for (const std::string& d : dirs) {
        std::error_code ec;
        fs::directory_iterator it(d, fs::directory_options::skip_permission_denied, ec);
        if (ec) continue;
        std::vector<std::string> matches;
        for (const auto& entry : it) {
            std::error_code fec;
            if (!entry.is_regular_file(fec)) continue;
            std::string fn = entry.path().filename().string();
            if (fn.rfind(prefix, 0) == 0 && fn.size() > prefix.size()) matches.push_back(entry.path().string());
        }
        if (!matches.empty()) {
            std::sort(matches.begin(), matches.end());
            return matches.back();
        }
    }
    return {};
}

std::optional<std::string> mapKnownLibraryName(const std::string& v) {
    if (v == "c") return "libc.so.6";
    if (v == "m") return "libm.so.6";
    if (v == "stdc++") return "libstdc++.so.6";
    if (v == "gcc_s") return "libgcc_s.so.1";
    if (v == "pthread" || v == "dl" || v == "rt") return "libc.so.6";
    return std::nullopt;
}

void addUnique(std::vector<std::string>& v, const std::string& s) {
    if (s.empty()) return;
    if (std::find(v.begin(), v.end(), s) == v.end()) v.push_back(s);
}

std::string canonicalDirOf(const std::string& path) {
    std::error_code ec;
    fs::path canon = fs::weakly_canonical(fs::path(path), ec);
    if (ec) canon = fs::absolute(fs::path(path), ec).lexically_normal();
    return canon.parent_path().string();
}

std::string filterOrigin(const std::string& rp, const std::string& originDir) {
    std::string out;
    size_t i = 0;
    while (i <= rp.size()) {
        size_t c = rp.find(':', i);
        if (c == std::string::npos) c = rp.size();
        std::string part = rp.substr(i, c - i);
        if (part.rfind("$ORIGIN", 0) == 0 || part.rfind("${ORIGIN}", 0) == 0) {
            size_t skip = part.rfind("${ORIGIN}", 0) == 0 ? 9 : 7;
            std::string rest = part.substr(skip);
            while (!rest.empty() && rest[0] == '/') rest.erase(0, 1);
            part = pathJoin(originDir, rest);
        }
        if (part.empty()) part = ".";
        if (!out.empty()) out += ":";
        out += part;
        if (c == rp.size()) break;
        i = c + 1;
    }
    return out;
}

std::string libraryLabel(const ElfLibraryInfo& info) {
    std::string name = info.soname.empty() ? fs::path(info.path).filename().string() : info.soname;
    return name + " (" + info.path + ")";
}

}  // namespace

bool resolveFfiLibraries(const std::vector<std::string>& libs,
                         const std::vector<std::string>& searchPaths, FfiLinkPlan& plan,
                         std::string& error) {
    plan = FfiLinkPlan{};
    const std::vector<std::string> baseDirs = baseSearchDirs(searchPaths);
    std::unordered_map<std::string, ElfLibraryInfo> infoCache;
    std::unordered_set<std::string> cacheFailed;
    std::vector<ElfLibraryInfo> pool;
    std::unordered_set<std::string> poolKeys;
    std::unordered_set<std::string> poolNames;

    auto readInfo = [&](const std::string& path, ElfLibraryInfo& info) -> bool {
        std::error_code ec;
        fs::path canon = fs::weakly_canonical(fs::path(path), ec);
        std::string key = ec ? path : canon.string();
        auto it = infoCache.find(key);
        if (it != infoCache.end()) {
            info = it->second;
            return true;
        }
        if (cacheFailed.count(key)) return false;
        std::string ierr;
        ElfLibraryInfo tmp;
        if (!readElfLibraryInfo(key, tmp, ierr)) {
            cacheFailed.insert(key);
            return false;
        }
        infoCache.emplace(key, tmp);
        info = tmp;
        return true;
    };
    auto addToPool = [&](const ElfLibraryInfo& info) {
        std::error_code ec;
        fs::path canon = fs::weakly_canonical(fs::path(info.path), ec);
        std::string key = ec ? info.path : canon.string();
        if (poolKeys.insert(key).second) {
            pool.push_back(info);
            if (!info.soname.empty()) poolNames.insert(info.soname);
            poolNames.insert(fs::path(info.path).filename().string());
        }
    };

    bool allExplicitLocated = true;
    std::vector<ElfLibraryInfo> explicitInfos;
    std::vector<std::string> pendingDeps;  // needed names from explicit libs
    std::vector<std::string> pendingDirs;  // origin dirs aligned with pendingDeps
    std::vector<std::vector<std::string>> pendingRunpaths;

    for (const std::string& raw : libs) {
        std::string spec = trim(raw);
        if (spec.empty()) {
            error = "empty library name for --link";
            return false;
        }
        std::string v = spec;
        bool dashL = false;
        if (v.rfind("-l", 0) == 0) {
            dashL = true;
            v = trim(v.substr(2));
            if (v.empty()) {
                error = "invalid --link value '" + raw + "'";
                return false;
            }
            if (v.rfind(":", 0) == 0) v = v.substr(1);  // -l:filename exact
        }
        if (v.size() >= 2 && v.compare(v.size() - 2, 2, ".a") == 0) {
            error = "static library '" + spec + "' cannot be linked by the native backend (pass a "
                    "shared .so or wrap it)";
            return false;
        }
        FfiResolvedLibrary rl;
        rl.spec = spec;
        auto mapped = mapKnownLibraryName(v);
        if (mapped) {
            rl.needed = *mapped;
            std::string found = findFileInDirs(*mapped, baseDirs);
            ElfLibraryInfo info;
            if (!found.empty() && readInfo(found, info)) {
                rl.path = info.path;
                rl.soname = info.soname;
                rl.located = true;
                explicitInfos.push_back(info);
                for (const std::string& dep : info.needed) {
                    pendingDeps.push_back(dep);
                    pendingDirs.push_back(canonicalDirOf(info.path));
                    pendingRunpaths.push_back(info.runpaths);
                }
            } else {
                rl.located = false;
                allExplicitLocated = false;
            }
            plan.libs.push_back(rl);
            addUnique(plan.needed, rl.needed);
            continue;
        }
        // Locate the library file.
        std::string found;
        if (dashL) {
            // -lfoo -> libfoo.so, then libfoo.so.*
            std::string base = v;
            if (base.rfind("lib", 0) == 0 && base.find(".so") != std::string::npos) {
                found = findFileInDirs(base, baseDirs);
            } else {
                std::string name = base.rfind("lib", 0) == 0 ? base : ("lib" + base);
                found = findFileInDirs(name + ".so", baseDirs);
                if (found.empty()) found = findVersionedLib(name, baseDirs);
            }
        } else if (v.find('/') != std::string::npos) {
            fs::path rawPath(v);
            if (rawPath.is_absolute()) {
                if (fileIsRegular(rawPath)) found = rawPath.lexically_normal().string();
            } else {
                std::error_code ec;
                fs::path cwd = fs::current_path(ec);
                if (!ec && fileIsRegular(cwd / rawPath)) found = (cwd / rawPath).lexically_normal().string();
                if (found.empty()) {
                    for (const std::string& root : searchPaths) {
                        if (root.empty()) continue;
                        if (fileIsRegular(fs::path(root) / rawPath)) {
                            found = (fs::path(root) / rawPath).lexically_normal().string();
                            break;
                        }
                    }
                }
            }
        } else {
            found = findFileInDirs(v, baseDirs);
            if (found.empty() && v.find(".so") == std::string::npos) {
                found = findFileInDirs("lib" + v + ".so", baseDirs);
                if (found.empty()) found = findVersionedLib(v.rfind("lib", 0) == 0 ? v.substr(3) : v, baseDirs);
            }
        }

        if (found.empty()) {
            if (dashL) {
                error = "cannot find library '-l" + trim(spec.substr(2)) + "' (searched project paths, "
                        "LD_LIBRARY_PATH and standard library directories); pass the .so path or add "
                        "its directory to LD_LIBRARY_PATH";
                return false;
            }
            // Backwards compatibility: keep the bare name / path verbatim as
            // DT_NEEDED when no file could be located. Runtime ld.so (e.g.
            // with LD_LIBRARY_PATH) may still resolve it.
            rl.needed = v;
            rl.located = false;
            allExplicitLocated = false;
            plan.libs.push_back(rl);
            addUnique(plan.needed, rl.needed);
            continue;
        }

        ElfLibraryInfo info;
        if (!readInfo(found, info)) {
            // Located but not a readable ELF64 DSO (e.g. a GNU ld script or a
            // non-ELF file): keep legacy DT_NEEDED behaviour and skip
            // validation for safety.
            if (dashL) {
                error = "cannot read ELF64 dynamic information from '" + found + "' (linked as '" +
                        spec + "')";
                return false;
            }
            rl.needed = v;
            rl.located = false;
            allExplicitLocated = false;
            plan.libs.push_back(rl);
            addUnique(plan.needed, rl.needed);
            continue;
        }
        rl.path = info.path;
        rl.soname = info.soname;
        rl.needed = info.soname.empty() ? fs::path(info.path).filename().string() : info.soname;
        rl.located = true;
        plan.libs.push_back(rl);
        addUnique(plan.needed, rl.needed);
        std::string dir = canonicalDirOf(info.path);
        addUnique(plan.runpaths, dir);
        explicitInfos.push_back(info);
        for (const std::string& dep : info.needed) {
            pendingDeps.push_back(dep);
            pendingDirs.push_back(dir);
            pendingRunpaths.push_back(info.runpaths);
        }
    }
    addUnique(plan.needed, "libc.so.6");
    addUnique(plan.needed, "libm.so.6");

    // Locate the default libc/libm (and any known mapped libs) for symbol
    // information. Explicit mapped entries were already read above; dedup via
    // the pool later.
    for (const std::string& dflt : {std::string("libc.so.6"), std::string("libm.so.6")}) {
        std::string found = findFileInDirs(dflt, baseDirs);
        ElfLibraryInfo info;
        if (!found.empty() && readInfo(found, info)) explicitInfos.push_back(info);
    }
    for (const ElfLibraryInfo& info : explicitInfos) addToPool(info);

    // Follow direct DT_NEEDED dependencies of explicit libraries (bounded), so
    // that a symbol satisfied by a transitive dependency is not flagged.
    bool haveLibc = poolNames.count("libc.so.6") > 0;
    bool haveLibm = poolNames.count("libm.so.6") > 0;
    size_t maxDeps = 64;
    size_t cursor = 0;
    while (cursor < pendingDeps.size() && pool.size() < maxDeps) {
        std::string dep = pendingDeps[cursor];
        std::string originDir = pendingDirs[cursor];
        std::vector<std::string> runpaths = pendingRunpaths[cursor];
        ++cursor;
        if (poolNames.count(dep)) continue;
        std::vector<std::string> dirs;
        if (!originDir.empty()) dirs.push_back(originDir);
        for (const std::string& rp : runpaths) {
            std::string filtered = filterOrigin(rp, originDir);
            size_t i = 0;
            while (i <= filtered.size()) {
                size_t c = filtered.find(':', i);
                if (c == std::string::npos) c = filtered.size();
                if (c > i) dirs.push_back(filtered.substr(i, c - i));
                if (c == filtered.size()) break;
                i = c + 1;
            }
        }
        for (const std::string& d : baseDirs) dirs.push_back(d);
        std::string found = findFileInDirs(dep, dirs);
        if (found.empty()) continue;
        ElfLibraryInfo info;
        if (!readInfo(found, info)) continue;
        if (poolNames.count(dep)) continue;
        addToPool(info);
        std::string dir = canonicalDirOf(info.path);
        for (const std::string& nd : info.needed) {
            pendingDeps.push_back(nd);
            pendingDirs.push_back(dir);
            pendingRunpaths.push_back(info.runpaths);
        }
        if (info.soname == "libc.so.6") haveLibc = true;
        if (info.soname == "libm.so.6") haveLibm = true;
    }
    for (const ElfLibraryInfo& info : pool) {
        if (info.soname == "libc.so.6" || fs::path(info.path).filename() == "libc.so.6") haveLibc = true;
        if (info.soname == "libm.so.6" || fs::path(info.path).filename() == "libm.so.6") haveLibm = true;
    }
    plan.symbolSources = pool;
    bool tablesOk = true;
    for (const ElfLibraryInfo& info : pool) {
        if (!info.symbolTableValid) tablesOk = false;
    }
    plan.canValidateSymbols = allExplicitLocated && haveLibc && haveLibm && tablesOk;
    return true;
}

bool validateFfiSymbols(const std::vector<std::string>& symbols, const FfiLinkPlan& plan,
                        std::string& missing, std::string& searched) {
    missing.clear();
    searched.clear();
    if (!plan.canValidateSymbols) return true;
    std::unordered_set<std::string> defined;
    for (const ElfLibraryInfo& lib : plan.symbolSources) {
        for (const std::string& s : lib.definedSymbols) defined.insert(s);
    }
    for (const std::string& s : symbols) {
        if (defined.count(s)) continue;
        missing = s;
        bool first = true;
        for (const ElfLibraryInfo& lib : plan.symbolSources) {
            if (!first) searched += ", ";
            first = false;
            searched += libraryLabel(lib);
        }
        if (searched.empty()) searched = "(no library information)";
        return false;
    }
    return true;
}
