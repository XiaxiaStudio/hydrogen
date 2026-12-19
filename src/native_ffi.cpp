#include "native_ffi.hpp"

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

std::string ffiPltLabel(const std::string& symbol) {
    std::string out = "h_plt_";
    for (unsigned char c : symbol) {
        if (std::isalnum(c) || c == '_') out += static_cast<char>(c);
        else out += '_';
    }
    return out;
}

bool cAbiIsWideInt(CAbiRet ret) {
    return ret == CAbiRet::S64 || ret == CAbiRet::U64;
}
