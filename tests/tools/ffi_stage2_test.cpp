// Standalone self-test for FFI stage 2:
//   * C header prototype parsing (types, pointers, extern "C", attributes,
//     multi-line declarations, macro/function-pointer/struct skipping,
//     quoted nested includes, missing headers, system headers)
//   * ABI inference priority inputs and Hydrogen <-> C signature checks
//   * ELF64 .dynsym/.dynstr/.dynamic reader (real libc/libm)
//   * --link resolution (known mappings, SONAME, DT_RUNPATH, unlocatable
//     compatibility, -l errors, static archives) and symbol validation
//   * buildDynamicElf DT_RUNPATH emission (and no DT_RUNPATH by default)
//
/* Build and run from the repository root:
 *   g++ -std=gnu++20 -O2 -Isrc tests/tools/ffi_stage2_test.cpp \
 *       src/native_ffi.cpp src/arm64.cpp -o /tmp/ffi_stage2_test
 *   /tmp/ffi_stage2_test
 */
#include "native_ffi.hpp"
#include "arm64.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

static int g_failures = 0;
static int g_checks = 0;

static void check(bool ok, const std::string& what) {
    ++g_checks;
    if (ok) {
        std::printf("PASS  %s\n", what.c_str());
    } else {
        std::printf("FAIL  %s\n", what.c_str());
        ++g_failures;
    }
}

static bool contains(const std::string& s, const std::string& needle) {
    return s.find(needle) != std::string::npos;
}

static const CFunctionProto* findProto(const HeaderParseOutcome& o, const std::string& name) {
    for (const CFunctionProto& p : o.prototypes) {
        if (p.name == name) return &p;
    }
    return nullptr;
}

static void writeFile(const fs::path& p, const std::string& content) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << content;
    f.close();
}

static std::string tempDirPath() {
    return (fs::temp_directory_path() / ("ffi_stage2_ut_" + std::to_string(getpid()))).string();
}

static std::string findSystemLib(const std::string& name) {
    for (const char* dir : {"/lib/aarch64-linux-gnu", "/usr/lib/aarch64-linux-gnu", "/usr/lib64",
                            "/lib64", "/usr/lib", "/lib"}) {
        fs::path p = fs::path(dir) / name;
        std::error_code ec;
        if (fs::is_regular_file(p, ec)) return p.string();
    }
    return "";
}

static void testHeaderParsing() {
    const std::string dir = tempDirPath();
    fs::remove_all(dir);
    fs::create_directories(dir);
    writeFile(fs::path(dir) / "unit_inner.h",
              "#ifndef UNIT_INNER_H\n"
              "#define UNIT_INNER_H\n"
              "/* nested quoted include */\n"
              "int u_inner(int x);\n"
              "int u_dup(int x);\n"
              "#endif\n");
    writeFile(fs::path(dir) / "unit.h",
              "/* unit.h fixture: noise, attributes, multi-line prototypes */\n"
              "#ifndef UNIT_H\n"
              "#define UNIT_H\n"
              "#include <stddef.h>\n"
              "#include \"unit_inner.h\"\n"
              "#ifdef __cplusplus\n"
              "extern \"C\" {\n"
              "#endif\n"
              "extern int u_add(int a, int b) __attribute__((unused));\n"
              "unsigned int u_shift (unsigned int a, int n);\n"
              "long long u_big(long long a);\n"
              "size_t u_len(const char *s);\n"
              "const char* u_name(void);\n"
              "double u_mul(double a,\n"
              "             double b) __attribute__((pure));\n"
              "bool u_flag(_Bool v);\n"
              "void u_void(void);\n"
              "int u_novoid(void);\n"
              "int u_many(int a, int b, int c,\n"
              "           int d);\n"
              "int u_varargs(const char *fmt, ...);\n"
              "int u_skip_cb(int (*cb)(int), int value);\n"
              "struct u_point *u_point(void);\n"
              "int u_point_x(const struct u_point *p);\n"
              "char *u_plain_char(void);\n"
              "float u_float(float x);\n"
              "short u_short(void);\n"
              "typedef int u_int_alias;\n"
              "u_int_alias u_alias(u_int_alias x);\n"
              "int u_dup(int x);\n"
              "void *u_voidp(void *p);\n"
              "unsigned long u_ulong(unsigned long v);\n"
              "#ifdef __cplusplus\n"
              "}\n"
              "#endif\n"
              "#endif\n");
    writeFile(fs::path(dir) / "weird.h",
              "/* unbalanced { comment */\n"
              "#define FN(x) { x }\n"
              "static const char *g_noise = \"} { ;\";\n"
              "#if 0\n"
              "int not_here(int x);\n"
              "#endif\n"
              "int after_noise(int x);\n"
              "extern \"C\" int after_extern_c(int x);\n"
              "int after_continuation(int a, \\\n"
              "                       int b);\n"
              "void broken(int x {\n");
    HeaderParseOutcome o = parseFfiHeaders({"unit.h"}, {dir});
    check(o.missingHeaders.empty() && o.parsedFiles.size() == 2,
          "header: unit.h + quoted inner header parsed");
    const CFunctionProto* p = nullptr;
    p = findProto(o, "u_add");
    check(p && p->ret.kind == CTypeKind::SInt32 && p->params.size() == 2 &&
              p->params[0].kind == CTypeKind::SInt32 && p->params[1].kind == CTypeKind::SInt32,
          "header: int u_add(int, int) parsed (attribute noise skipped)");
    check(p && p->signature() == "int u_add(int, int)", "header: signature formatting");
    check(contains(p ? p->header : "", "unit.h") && p && p->line == 9,
          "header: source location recorded (line of function name)");
    p = findProto(o, "u_shift");
    check(p && p->ret.kind == CTypeKind::UInt32 && p->params.size() == 2 &&
              p->params[0].kind == CTypeKind::UInt32 && p->params[1].kind == CTypeKind::SInt32,
          "header: unsigned int -> UInt32");
    p = findProto(o, "u_big");
    check(p && p->ret.kind == CTypeKind::SInt64 && p->params.size() == 1 &&
              p->params[0].kind == CTypeKind::SInt64,
          "header: long long -> SInt64");
    p = findProto(o, "u_len");
    check(p && p->ret.kind == CTypeKind::UInt64 && p->params.size() == 1 &&
              p->params[0].kind == CTypeKind::CharPtr &&
              p->params[0].text == "const char*",
          "header: size_t + const char *");
    p = findProto(o, "u_name");
    check(p && p->ret.kind == CTypeKind::CharPtr && p->zeroParams,
          "header: const char* return + (void) zero params");
    p = findProto(o, "u_mul");
    check(p && p->ret.kind == CTypeKind::Double && p->params.size() == 2 &&
              p->params[0].kind == CTypeKind::Double && p->params[1].kind == CTypeKind::Double &&
              p->line == 14,
          "header: multi-line double prototype");
    p = findProto(o, "u_flag");
    check(p && p->ret.kind == CTypeKind::Bool && p->params.size() == 1 &&
              p->params[0].kind == CTypeKind::Bool,
          "header: bool/_Bool");
    p = findProto(o, "u_void");
    check(p && p->ret.kind == CTypeKind::Void, "header: void return");
    p = findProto(o, "u_many");
    check(p && p->params.size() == 4, "header: multi-line 4 params");
    p = findProto(o, "u_varargs");
    check(p && p->variadic && p->params.size() == 1 && p->params[0].kind == CTypeKind::CharPtr,
          "header: variadic prototype keeps named prefix");
    check(findProto(o, "u_skip_cb") == nullptr, "header: function-pointer param skipped");
    p = findProto(o, "u_point");
    check(p && p->ret.kind == CTypeKind::Ptr && p->zeroParams,
          "header: struct pointer return -> Ptr");
    p = findProto(o, "u_point_x");
    check(p && p->ret.kind == CTypeKind::SInt32 && p->params.size() == 1 &&
              p->params[0].kind == CTypeKind::Ptr,
          "header: struct pointer parameter -> Ptr");
    p = findProto(o, "u_plain_char");
    check(p && p->ret.kind == CTypeKind::CharPtr, "header: char* return -> CharPtr");
    p = findProto(o, "u_float");
    check(p && p->ret.kind == CTypeKind::Float32 && p->params.size() == 1 &&
              p->params[0].kind == CTypeKind::Float32,
          "header: C float classified as Float32");
    p = findProto(o, "u_short");
    check(p && p->ret.kind == CTypeKind::SIntSmall, "header: short classified as small int");
    check(findProto(o, "u_alias") == nullptr, "header: unknown typedef by value skipped");
    p = findProto(o, "u_voidp");
    check(p && p->ret.kind == CTypeKind::VoidPtr && p->params.size() == 1 &&
              p->params[0].kind == CTypeKind::VoidPtr,
          "header: void* return and parameter -> VoidPtr");
    p = findProto(o, "u_ulong");
    check(p && p->ret.kind == CTypeKind::UInt64 && p->params.size() == 1 &&
              p->params[0].kind == CTypeKind::UInt64,
          "header: unsigned long -> UInt64");
    p = findProto(o, "u_inner");
    check(p && p->ret.kind == CTypeKind::SInt32 && p->params.size() == 1,
          "header: quoted nested include followed");
    int dupCount = 0;
    for (const CFunctionProto& pr : o.prototypes) {
        if (pr.name == "u_dup") ++dupCount;
    }
    check(dupCount == 1, "header: duplicate prototype across includes kept once");

    HeaderParseOutcome weird = parseFfiHeaders({"weird.h"}, {dir});
    const CFunctionProto* wn = findProto(weird, "after_noise");
    check(wn && wn->ret.kind == CTypeKind::SInt32 && wn->params.size() == 1,
          "header: malformed/noisy header does not stop later prototypes");
    const CFunctionProto* wec = findProto(weird, "after_extern_c");
    check(wec && wec->ret.kind == CTypeKind::SInt32 && wec->params.size() == 1,
          "header: single extern \"C\" declaration parsed");
    const CFunctionProto* wcont = findProto(weird, "after_continuation");
    check(wcont && wcont->params.size() == 2 && wcont->params[0].kind == CTypeKind::SInt32 &&
              wcont->params[1].kind == CTypeKind::SInt32,
          "header: backslash-newline continuation handled");
    check(findProto(weird, "broken") == nullptr, "header: unbalanced prototype skipped safely");

    HeaderParseOutcome missing = parseFfiHeaders({"no_such_header_xyz.h"}, {dir});
    check(missing.prototypes.empty() && missing.missingHeaders.size() == 1 &&
              missing.missingHeaders[0] == "no_such_header_xyz.h",
          "header: missing header reported without error");
    auto quoted = resolveFfiHeaderPath("\"unit.h\"", {dir});
    auto angled = resolveFfiHeaderPath("<unit.h>", {dir});
    check(quoted && angled && *quoted == *angled, "header: <...> and \"...\" decorations stripped");
    auto sys = resolveFfiHeaderPath("string.h", {});
    check(sys && fs::is_regular_file(*sys), "header: system header found in /usr/include");

    // System headers (large, macro-heavy) must parse safely and quickly.
    HeaderParseOutcome sysOut = parseFfiHeaders({"string.h", "stdlib.h", "unistd.h"}, {});
    check(sysOut.missingHeaders.empty(), "header: system headers resolved");
    const CFunctionProto* strlenP = findProto(sysOut, "strlen");
    const CFunctionProto* atoiP = findProto(sysOut, "atoi");
    const CFunctionProto* absP = findProto(sysOut, "abs");
    const CFunctionProto* getenvP = findProto(sysOut, "getenv");
    const CFunctionProto* readP = findProto(sysOut, "read");
    check(strlenP && strlenP->ret.kind == CTypeKind::UInt64 && strlenP->params.size() == 1 &&
              strlenP->params[0].kind == CTypeKind::CharPtr,
          "system header: strlen(const char*) -> size_t");
    check(atoiP && atoiP->ret.kind == CTypeKind::SInt32 && atoiP->params.size() == 1,
          "system header: atoi -> int");
    check(absP && absP->ret.kind == CTypeKind::SInt32, "system header: abs -> int");
    check(getenvP && getenvP->ret.kind == CTypeKind::CharPtr, "system header: getenv -> char*");
    check(readP && readP->ret.kind == CTypeKind::SInt64 && readP->params.size() == 3,
          "system header: read -> ssize_t");
    HeaderParseOutcome mathOut = parseFfiHeaders({"math.h"}, {});
    check(mathOut.missingHeaders.empty(), "system header: math.h does not crash");
    // sin/cos are macro-generated in glibc math.h; the parser may skip them
    // (the built-in table still covers them) but must not invent garbage.
    const CFunctionProto* sinP = findProto(mathOut, "sin");
    check(!sinP || (sinP->ret.kind == CTypeKind::Double && sinP->params.size() == 1 &&
                    sinP->params[0].kind == CTypeKind::Double),
          "system header: math.h sin is absent or correctly parsed");

    fs::remove_all(dir);
}

static void testAbiInference() {
    auto kind = [](CTypeKind k) {
        CProtoType t;
        t.kind = k;
        return inferAbiFromCProto(t);
    };
    auto is = [&](CTypeKind k, CAbiRet want) {
        auto got = kind(k);
        return got && *got == want;
    };
    check(is(CTypeKind::SInt32, CAbiRet::S32), "abi: int -> s32");
    check(is(CTypeKind::UInt32, CAbiRet::U32), "abi: unsigned int -> u32");
    check(is(CTypeKind::SInt64, CAbiRet::S64), "abi: long/long long -> s64");
    check(is(CTypeKind::UInt64, CAbiRet::U64), "abi: size_t -> u64");
    check(is(CTypeKind::Double, CAbiRet::F64), "abi: double -> f64");
    check(is(CTypeKind::CharPtr, CAbiRet::CStr), "abi: char* -> cstr");
    check(is(CTypeKind::Bool, CAbiRet::Bool), "abi: bool -> bool");
    check(is(CTypeKind::Void, CAbiRet::Void), "abi: void -> void");
    check(is(CTypeKind::Ptr, CAbiRet::S64), "abi: pointer -> s64 (64-bit raw)");
    check(is(CTypeKind::VoidPtr, CAbiRet::S64), "abi: void* -> s64 (64-bit raw)");
    check(!kind(CTypeKind::Float32), "abi: C float has no mapping (rejected/documented)");
    check(!kind(CTypeKind::SIntSmall), "abi: char/short return has no safe mapping");
    check(!kind(CTypeKind::Unknown), "abi: unknown has no mapping");
}

static void testSignatureChecks() {
    auto make = [](const std::string& name, const std::vector<CTypeKind>& params, CTypeKind ret,
                   bool variadic = false) {
        CFunctionProto p;
        p.name = name;
        p.ret.kind = ret;
        p.ret.text = ret == CTypeKind::SInt32   ? "int"
                     : ret == CTypeKind::Double ? "double"
                     : ret == CTypeKind::Bool   ? "bool"
                     : ret == CTypeKind::CharPtr ? "const char *"
                     : ret == CTypeKind::Void   ? "void"
                     : ret == CTypeKind::UInt64 ? "size_t"
                     : ret == CTypeKind::Float32 ? "float"
                                                 : "int";
        for (CTypeKind k : params) {
            CProtoType t;
            t.kind = k;
            t.text = k == CTypeKind::SInt32   ? "int"
                     : k == CTypeKind::Double ? "double"
                     : k == CTypeKind::Bool   ? "bool"
                     : k == CTypeKind::CharPtr ? "const char *"
                     : k == CTypeKind::UInt64 ? "size_t"
                     : k == CTypeKind::Float32 ? "float"
                                               : "int";
            p.params.push_back(t);
        }
        p.variadic = variadic;
        if (params.empty() && !variadic) p.zeroParams = true;
        p.header = "/tmp/fixture.h";
        p.line = 7;
        return p;
    };
    CFunctionProto add = make("add", {CTypeKind::SInt32, CTypeKind::SInt32}, CTypeKind::SInt32);
    std::string e = checkFfiSignature({FfiHType::Int, FfiHType::Int}, FfiHType::Int, add);
    check(e.empty(), "sig: Int,Int -> Int matches int add(int,int)");
    e = checkFfiSignature({FfiHType::Float, FfiHType::Int}, FfiHType::Int, add);
    check(contains(e, "parameter 1") && contains(e, "Float") && contains(e, "int add(int, int)") &&
              contains(e, "fixture.h:7"),
          "sig: Float param vs int rejected with signature/location");
    e = checkFfiSignature({FfiHType::Int}, FfiHType::Int, add);
    check(contains(e, "parameter count") && contains(e, "takes 2"),
          "sig: wrong parameter count rejected");
    e = checkFfiSignature({FfiHType::Int, FfiHType::Int}, FfiHType::Unit, add);
    check(contains(e, "return type") && contains(e, "Unit") && contains(e, "void"),
          "sig: Unit return requires C void");
    CFunctionProto mul =
        make("mul", {CTypeKind::Double, CTypeKind::Double}, CTypeKind::Double);
    check(checkFfiSignature({FfiHType::Float, FfiHType::Float}, FfiHType::Float, mul).empty(),
          "sig: Float,Float -> Float matches double");
    e = checkFfiSignature({FfiHType::Int, FfiHType::Float}, FfiHType::Float, mul);
    check(contains(e, "parameter 1") && contains(e, "Int") && contains(e, "double"),
          "sig: Int param vs double rejected");
    CFunctionProto len = make("len", {CTypeKind::CharPtr}, CTypeKind::UInt64);
    check(checkFfiSignature({FfiHType::String}, FfiHType::Int, len).empty(),
          "sig: String -> Int matches size_t len(const char*)");
    e = checkFfiSignature({FfiHType::Int}, FfiHType::Int, len);
    check(contains(e, "parameter 1") && contains(e, "char *"),
          "sig: Int param vs const char* rejected");
    e = checkFfiSignature({FfiHType::String}, FfiHType::String, len);
    check(contains(e, "return type") && contains(e, "size_t"),
          "sig: String return vs size_t rejected");
    CFunctionProto flag = make("flag", {CTypeKind::Bool}, CTypeKind::Bool);
    check(checkFfiSignature({FfiHType::Bool}, FfiHType::Bool, flag).empty(),
          "sig: Bool -> Bool matches bool");
    e = checkFfiSignature({FfiHType::Int}, FfiHType::Bool, flag);
    check(!e.empty() && contains(e, "parameter 1"), "sig: Int param vs bool rejected");
    e = checkFfiSignature({FfiHType::Bool}, FfiHType::Int, flag);
    check(!e.empty() && contains(e, "return type"), "sig: Int return vs bool rejected");
    CFunctionProto pt = make("pt", {}, CTypeKind::Ptr);
    check(checkFfiSignature({}, FfiHType::Int, pt).empty(),
          "sig: Int return matches pointer return (handle convention)");
    CFunctionProto ptx = make("ptx", {CTypeKind::Ptr}, CTypeKind::SInt32);
    check(checkFfiSignature({FfiHType::Int}, FfiHType::Int, ptx).empty(),
          "sig: Int param matches pointer param (handle convention)");
    CFunctionProto vd = make("vd", {}, CTypeKind::Void);
    check(checkFfiSignature({}, FfiHType::Unit, vd).empty(), "sig: Unit matches void");
    e = checkFfiSignature({}, FfiHType::Int, vd);
    check(!e.empty() && contains(e, "return type"), "sig: Int return vs void rejected");
    CFunctionProto var = make("var", {CTypeKind::CharPtr}, CTypeKind::SInt32, true);
    check(checkFfiSignature({FfiHType::String}, FfiHType::Int, var).empty(),
          "sig: variadic accepts exactly the named prefix");
    check(checkFfiSignature({FfiHType::String, FfiHType::Int, FfiHType::Float}, FfiHType::Int, var)
              .empty(),
          "sig: variadic accepts extra H arguments");
    e = checkFfiSignature({}, FfiHType::Int, var);
    check(contains(e, "at least 1"), "sig: variadic requires at least the named parameters");
    CFunctionProto fl = make("fl", {CTypeKind::Float32}, CTypeKind::Float32);
    e = checkFfiSignature({FfiHType::Float}, FfiHType::Float, fl);
    check(contains(e, "C 'float' is not supported") && contains(e, "IEEE double"),
          "sig: C float explicitly rejected and documented in the message");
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

static void testElfAndLibraries() {
    const std::string libcPath = findSystemLib("libc.so.6");
    const std::string libmPath = findSystemLib("libm.so.6");
    check(!libcPath.empty() && !libmPath.empty(), "elf: system libc/libm located");
    if (libcPath.empty() || libmPath.empty()) return;

    ElfLibraryInfo libc;
    std::string err;
    check(readElfLibraryInfo(libcPath, libc, err), "elf: libc ELF64 parsed");
    check(libc.soname == "libc.so.6", "elf: libc DT_SONAME");
    bool hasStrlen = false, hasPrintf = false, hasMissing = false;
    for (const std::string& s : libc.definedSymbols) {
        if (s == "strlen") hasStrlen = true;
        if (s == "printf") hasPrintf = true;
        if (s == "definitely_missing_symbol_xyz") hasMissing = true;
    }
    check(hasStrlen && hasPrintf && !hasMissing,
          "elf: libc .dynsym has defined strlen/printf, not the bogus symbol");
    ElfLibraryInfo libm;
    check(readElfLibraryInfo(libmPath, libm, err) && libm.soname == "libm.so.6",
          "elf: libm DT_SONAME");
    bool hasSin = false;
    for (const std::string& s : libm.definedSymbols) {
        if (s == "sin") hasSin = true;
    }
    check(hasSin, "elf: libm defines sin");
    ElfLibraryInfo bad;
    check(!readElfLibraryInfo("/etc/hostname", bad, err) && !err.empty(),
          "elf: non-ELF file rejected cleanly");

    FfiLinkPlan plan;
    check(resolveFfiLibraries({}, {}, plan, err), "link: default plan resolves");
    check(plan.needed.size() == 2 && plan.needed[0] == "libc.so.6" && plan.needed[1] == "libm.so.6" &&
              plan.runpaths.empty(),
          "link: defaults libc.so.6 + libm.so.6, no runpath");
    check(plan.canValidateSymbols, "link: validation available with system libc/libm");
    std::string missing, searched;
    check(validateFfiSymbols({"strlen", "atoi", "sin", "cos", "printf"}, plan, missing, searched),
          "symbols: common libc/libm symbols validate");
    check(!validateFfiSymbols({"strlen", "definitely_missing_symbol_xyz"}, plan, missing, searched) &&
              missing == "definitely_missing_symbol_xyz" && contains(searched, "libc.so.6"),
          "symbols: missing symbol reported with inspected libraries");

    FfiLinkPlan mPlan;
    check(resolveFfiLibraries({"m"}, {}, mPlan, err) && mPlan.needed.size() == 2 &&
              mPlan.needed[0] == "libm.so.6" && mPlan.needed[1] == "libc.so.6" &&
              mPlan.libs.size() == 1 && mPlan.libs[0].located,
          "link: mapped m -> libm.so.6 and located for validation");

    FfiLinkPlan pathPlan;
    check(resolveFfiLibraries({libmPath}, {}, pathPlan, err),
          "link: explicit path to libm resolves");
    check(pathPlan.libs.size() == 1 && pathPlan.libs[0].located &&
              pathPlan.libs[0].soname == "libm.so.6" && pathPlan.libs[0].needed == "libm.so.6" &&
              !pathPlan.runpaths.empty() &&
              pathPlan.needed.size() == 2 && pathPlan.needed[0] == "libm.so.6",
          "link: path library uses DT_SONAME for DT_NEEDED and adds DT_RUNPATH dir");

    FfiLinkPlan missingLibPlan;
    check(resolveFfiLibraries({"libdefinitely_absent_xyz.so"}, {}, missingLibPlan, err),
          "link: unlocatable bare .so name kept for compatibility");
    check(!missingLibPlan.libs[0].located && missingLibPlan.needed[0] == "libdefinitely_absent_xyz.so" &&
              !missingLibPlan.canValidateSymbols && missingLibPlan.runpaths.empty(),
          "link: unlocatable bare name is not validated and gets no runpath");
    check(validateFfiSymbols({"anything_at_all"}, missingLibPlan, missing, searched),
          "symbols: validation skipped when a linked library is unlocatable");

    FfiLinkPlan badLPlan;
    err.clear();
    check(!resolveFfiLibraries({"-ldefinitely_absent_xyz"}, {}, badLPlan, err) && !err.empty() &&
              contains(err, "cannot find library"),
          "link: unlocatable -l<name> rejected with a clear error");
    err.clear();
    check(!resolveFfiLibraries({"libfoo.a"}, {}, badLPlan, err) && contains(err, "static library"),
          "link: static archive rejected");
    FfiLinkPlan lmPlan;
    check(resolveFfiLibraries({"-lm"}, {}, lmPlan, err) && lmPlan.needed[0] == "libm.so.6",
          "link: -lm accepted and mapped");
}

static void testDynamicRunpath() {
    a64::Asm a;
    a.addString("x");
    a.bind("_start");
    a.bl("h_plt_strlen");
    a.ret();
    a64::Asm::DynamicElfOptions opts;
    opts.needed = {"libc.so.6", "libm.so.6"};
    opts.imports.push_back({"strlen", "h_plt_strlen"});
    opts.runpaths = {"/opt/foo", "/opt/bar"};
    auto img = a.buildDynamicElf("_start", opts);
    uint64_t phoff = rd64(img.bytes, 32);
    uint16_t phentsize = rd16(img.bytes, 54);
    uint16_t phnum = rd16(img.bytes, 56);
    auto fileOff = [&](uint64_t vaddr) -> uint64_t {
        for (uint16_t i = 0; i < phnum; ++i) {
            size_t o = static_cast<size_t>(phoff) + i * phentsize;
            uint32_t type = rd32(img.bytes, o);
            if (type != 1) continue;
            uint64_t off = rd64(img.bytes, o + 8);
            uint64_t va = rd64(img.bytes, o + 16);
            uint64_t fsz = rd64(img.bytes, o + 32);
            if (vaddr >= va && vaddr < va + fsz) return off + (vaddr - va);
        }
        return UINT64_MAX;
    };
    std::map<uint64_t, uint64_t> tags;
    for (uint16_t i = 0; i < phnum; ++i) {
        size_t o = static_cast<size_t>(phoff) + i * phentsize;
        if (rd32(img.bytes, o) != 2) continue;
        uint64_t off = rd64(img.bytes, o + 8);
        uint64_t sz = rd64(img.bytes, o + 32);
        for (uint64_t k = off; k + 16 <= off + sz; k += 16) {
            uint64_t tag = rd64(img.bytes, static_cast<size_t>(k));
            if (tag == 0) break;
            if (!tags.count(tag)) tags[tag] = rd64(img.bytes, static_cast<size_t>(k + 8));
        }
    }
    auto stringAt = [&](uint64_t strtabV, uint64_t off) -> std::string {
        uint64_t base = fileOff(strtabV);
        if (base == UINT64_MAX) return "";
        std::string s;
        while (base + off < img.bytes.size() && img.bytes[static_cast<size_t>(base + off)] != 0) {
            s.push_back(static_cast<char>(img.bytes[static_cast<size_t>(base + off)]));
            ++off;
        }
        return s;
    };
    check(tags.count(29) && tags.count(5) &&
              stringAt(tags[5], tags[29]) == "/opt/foo:/opt/bar",
          "dynamic ELF: DT_RUNPATH emitted as colon-separated string");
    check(tags.count(1) && tags[23] != UINT64_MAX,
          "dynamic ELF: DT_NEEDED and PLT relocations still emitted with runpath");

    a64::Asm b;
    b.bind("_start");
    b.ret();
    a64::Asm::DynamicElfOptions plain;
    plain.needed = {"libc.so.6"};
    auto img2 = b.buildDynamicElf("_start", plain);
    bool hasRunpath = false;
    uint64_t phoff2 = rd64(img2.bytes, 32);
    uint16_t phnum2 = rd16(img2.bytes, 56);
    uint16_t phentsize2 = rd16(img2.bytes, 54);
    for (uint16_t i = 0; i < phnum2; ++i) {
        size_t o = static_cast<size_t>(phoff2) + i * phentsize2;
        if (rd32(img2.bytes, o) != 2) continue;
        uint64_t off = rd64(img2.bytes, o + 8);
        uint64_t sz = rd64(img2.bytes, o + 32);
        for (uint64_t k = off; k + 16 <= off + sz; k += 16) {
            uint64_t tag = rd64(img2.bytes, static_cast<size_t>(k));
            if (tag == 0) break;
            if (tag == 29) hasRunpath = true;
        }
    }
    check(!hasRunpath, "dynamic ELF: no DT_RUNPATH when runpaths are empty");
}

int main() {
    testHeaderParsing();
    testAbiInference();
    testSignatureChecks();
    testElfAndLibraries();
    testDynamicRunpath();
    if (g_failures) {
        std::printf("\n%d of %d check(s) failed\n", g_failures, g_checks);
        return 1;
    }
    std::printf("\nall %d FFI stage-2 self-tests passed\n", g_checks);
    return 0;
}
