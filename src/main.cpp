#include "docgen.hpp"
#include "explain.hpp"
#include "fmt.hpp"
#include "host.hpp"
#if !defined(_WIN32)
#include <sys/stat.h>
#endif
#include "lexer.hpp"
#include "lsp.hpp"
#include "manifest.hpp"
#include "mcp.hpp"
#include "native_codegen.hpp"
#include "native_ffi.hpp"
#include "parser.hpp"
#include "sema.hpp"
#include "settings.hpp"
#include "x64_codegen.hpp"

#include <chrono>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct BuildOptions {
    bool release = false;  // accepted for CLI compatibility; native output is always optimized
    bool debug = false;
    bool testMode = false;  // --test-mode: build test blocks into the runner (no main needed)
    std::string output;
    int target = 0;  // 0=auto/host, 1=aarch64-linux, 2=x86_64-linux, 3=x86_64-windows (see Target below)
    std::vector<std::string> includes;
    std::vector<std::string> libs;
    std::vector<std::string> ffiAbi;          // --ffi-abi name=kind overrides (native FFI)
    std::vector<std::string> manifestFfiAbi;  // [ffi.abi] entries (lower priority than CLI)
    std::vector<fs::path> searchPaths;
    std::vector<fs::path> ffiSearchPaths;     // project root/include roots for headers + DSOs
};

// Native code-generation target selected with --target. Auto/host resolves to
// the host: Windows x86-64 hosts default to x86_64-windows (the native PE
// target of hydrogen.exe); Linux x86-64 hosts default to x86_64-linux and
// ARM64 Linux hosts to aarch64-linux. Existing ARM64 behaviour is unchanged.
enum TargetValue {
    kTargetAuto = 0,
    kTargetAarch64 = 1,
    kTargetX86_64 = 2,
    kTargetX86_64Windows = 3,
};

bool hostIsX86_64() {
#if defined(__x86_64__)
    return true;
#else
    return false;
#endif
}

TargetValue resolveTarget(int t) {
    if (t == kTargetAarch64) return kTargetAarch64;
    if (t == kTargetX86_64) return kTargetX86_64;
    if (t == kTargetX86_64Windows) return kTargetX86_64Windows;
    if (host::kWindows) return kTargetX86_64Windows;
    return hostIsX86_64() ? kTargetX86_64 : kTargetAarch64;
}

const char* targetName(TargetValue t) {
    switch (t) {
        case kTargetAarch64: return "aarch64-linux";
        case kTargetX86_64: return "x86_64-linux";
        case kTargetX86_64Windows: return "x86_64-windows";
        default: return "auto";
    }
}

int parseTargetValue(const std::string& v) {
    if (v == "auto" || v == "host") return kTargetAuto;
    if (v == "aarch64" || v == "arm64" || v == "aarch64-linux") return kTargetAarch64;
    if (v == "x86_64" || v == "x86-64" || v == "x64" || v == "x86_64-linux") return kTargetX86_64;
    if (v == "x86_64-windows" || v == "x86-64-windows" || v == "x64-windows" || v == "win64")
        return kTargetX86_64Windows;
    throw std::runtime_error(
        "unknown target '" + v +
        "' (expected auto, host, aarch64, arm64, aarch64-linux, x86_64, x86-64, x64, x86_64-linux, "
        "x86_64-windows, x86-64-windows, x64-windows, or win64)");
}

BuildOptions defaultBuildOptions() {
    BuildOptions opts;
    opts.target = parseTargetValue(effectiveSettingValue("default-target"));
    return opts;
}

void applyProjectOptions(const Project& p, BuildOptions& opts) {
    for (auto& root : p.includeRoots) {
        opts.searchPaths.push_back(root);
        opts.ffiSearchPaths.push_back(root);
    }
    opts.ffiSearchPaths.push_back(p.root);
    for (auto& inc : p.manifest.ffiIncludes) opts.includes.push_back(inc);
    for (auto& lib : p.manifest.ffiLibs) opts.libs.push_back(lib);
    for (auto& abi : p.manifest.ffiAbi) opts.manifestFfiAbi.push_back(abi);
}

std::optional<Project> findProjectFromCwd() {
    auto mp = findManifestUpward(fs::current_path());
    if (!mp) return std::nullopt;
    return resolveProject(mp->parent_path());
}

void writeTextFile(const fs::path& path, const std::string& content) {
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("cannot write file: " + path.string());
    out << content;
    if (!out) throw std::runtime_error("failed to write file: " + path.string());
}

std::string readFileOrThrow(const fs::path& path) {
    try {
        return readFileText(path.string());
    } catch (const std::exception& e) {
        throw CompileError(SourceLoc{path.string(), 1, 1}, e.what());
    }
}

void mergeProgram(Program& dst, Program& src) {
    dst.structs.insert(dst.structs.end(), std::make_move_iterator(src.structs.begin()),
                       std::make_move_iterator(src.structs.end()));
    dst.enums.insert(dst.enums.end(), std::make_move_iterator(src.enums.begin()),
                     std::make_move_iterator(src.enums.end()));
    dst.traits.insert(dst.traits.end(), std::make_move_iterator(src.traits.begin()),
                      std::make_move_iterator(src.traits.end()));
    dst.functions.insert(dst.functions.end(), std::make_move_iterator(src.functions.begin()),
                         std::make_move_iterator(src.functions.end()));
    dst.impls.insert(dst.impls.end(), std::make_move_iterator(src.impls.begin()),
                     std::make_move_iterator(src.impls.end()));
    dst.consts.insert(dst.consts.end(), std::make_move_iterator(src.consts.begin()),
                      std::make_move_iterator(src.consts.end()));
    dst.aliases.insert(dst.aliases.end(), std::make_move_iterator(src.aliases.begin()),
                       std::make_move_iterator(src.aliases.end()));
    dst.tests.insert(dst.tests.end(), std::make_move_iterator(src.tests.begin()),
                     std::make_move_iterator(src.tests.end()));
}

fs::path resolveImport(const std::string& importPath, const fs::path& importerDir,
                       const std::vector<fs::path>& searchPaths, const SourceLoc& loc) {
    std::string p = importPath;
    if (p.empty()) throw CompileError(loc, "empty import path");
    fs::path raw(p);
    if (raw.extension().empty()) raw += ".hydro";
    std::vector<fs::path> candidates;
    if (raw.is_absolute()) {
        candidates.push_back(raw);
    } else {
        candidates.push_back(importerDir / raw);
        for (auto& root : searchPaths) candidates.push_back(root / raw);
        candidates.push_back(fs::current_path() / raw);
        candidates.push_back(fs::current_path() / "src" / raw);
    }
    std::error_code ec;
    for (auto& c : candidates) {
        if (fs::exists(c, ec) && fs::is_regular_file(c, ec)) {
            return fs::weakly_canonical(c, ec);
        }
    }
    throw CompileError(loc, "cannot resolve import '" + importPath + "'");
}

bool endsWithPathSuffix(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// Platform-gated FFI modules (W5).  A source file whose basename ends in
// ".linux.hydro" is only compiled for Linux targets; one ending in ".windows.hydro"
// is only compiled for x86_64-windows.  On the other target its `extern "C"`
// declarations are rewritten into ordinary zero-returning H functions before
// Sema, so the portable gfx backend can import both platform backends
// (stdlib/gfx/x11_ffi.linux.hydro, alsa_ffi.linux.hydro, win32_ffi.windows.hydro)
// without requiring the unavailable platform's headers, DLLs or symbols:
//   * the declarations disappear from the FFI import table (no linker/
//     GetProcAddress work for the other platform);
//   * calls that only run on the other platform (guarded at run time by
//     backend selection) compile to harmless zero-returning H functions.
// This is target selection at the front end so every backend (ARM64 native,
// x86-64 Linux, x86_64-windows) sees the same program shape.
void gatePlatformExterns(Program& local, const std::string& fileKey,
                         bool targetIsWindows) {
    std::string base = fs::path(fileKey).filename().string();
    const bool isWin = endsWithPathSuffix(base, ".windows.hydro");
    const bool isLin = endsWithPathSuffix(base, ".linux.hydro");
    if (!isWin && !isLin) return;
    if (isWin == targetIsWindows) return;
    for (auto& fn : local.functions) {
        if (!fn || !fn->is_extern) continue;
        fn->is_extern = false;
        fn->extern_abi.clear();
        fn->linkName = LinkNameAttr{};
        auto body = std::make_shared<Block>();
        body->loc = fn->loc;
        bool hasZero = false;
        const TypeExprPtr& rt = fn->ret_type;
        if (rt && rt->kind == TypeExpr::Kind::Named) {
            auto lit = std::make_shared<Expr>();
            lit->loc = fn->loc;
            if (rt->name == "Int") {
                lit->kind = Expr::Kind::IntLit;
                lit->int_value = 0;
                hasZero = true;
            } else if (rt->name == "Bool") {
                lit->kind = Expr::Kind::BoolLit;
                lit->bool_value = false;
                hasZero = true;
            } else if (rt->name == "Float") {
                lit->kind = Expr::Kind::FloatLit;
                lit->float_value = 0.0;
                hasZero = true;
            } else if (rt->name == "String") {
                lit->kind = Expr::Kind::StringLit;
                lit->str_value = "";
                hasZero = true;
            }
            if (hasZero) body->tail = lit;
        }
        fn->body = body;
    }
}

void loadFile(const fs::path& path, Program& prog, std::set<std::string>& loaded,
              const std::vector<fs::path>& searchPaths, int importDepth = 0,
              bool targetIsWindows = false) {
    if (importDepth > 256) {
        throw CompileError(SourceLoc{path.string(), 1, 1},
                           "import nesting too deep (limit 256)");
    }
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        throw CompileError(SourceLoc{path.string(), 1, 1}, "file not found");
    }
    fs::path canon = fs::weakly_canonical(path, ec);
    std::string key = canon.string();
    if (loaded.count(key)) return;
    loaded.insert(key);

    std::string text = readFileOrThrow(canon);
    Lexer lexer(text, key);
    std::vector<Token> tokens = lexer.tokenize();
    Parser parser(std::move(tokens), key);
    Program local = parser.parseProgram();
    gatePlatformExterns(local, key, targetIsWindows);
    prog.files.push_back(key);

    std::vector<ImportDeclPtr> imports = local.imports;
    mergeProgram(prog, local);

    fs::path dir = canon.parent_path();
    for (auto& imp : imports) {
        fs::path target = resolveImport(imp->path, dir, searchPaths, imp->loc);
        loadFile(target, prog, loaded, searchPaths, importDepth + 1, targetIsWindows);
    }
}

std::vector<uint8_t> compileToNative(const fs::path& input,
                                     const std::vector<fs::path>& searchPaths,
                                     bool testMode = false,
                                     const std::vector<std::string>& includes = {},
                                     const std::vector<std::string>& libs = {},
                                     const std::vector<std::string>& ffiAbi = {},
                                     const std::vector<fs::path>& ffiSearchPaths = {},
                                     TargetValue target = kTargetAarch64,
                                     bool debug = false) {
    Program prog;
    std::set<std::string> loaded;
    loadFile(input, prog, loaded, searchPaths, 0, target == kTargetX86_64Windows);
    Sema sema(prog);
    SemaResult result = sema.run();
    NativeFfiOptions ffi;
    ffi.includes = includes;
    ffi.libs = libs;
    ffi.abiOverrides = ffiAbi;
    // Resolution order for headers/libraries: project root and entry/include
    // roots, then the directory of the source file, then cwd and system dirs
    // (handled inside native_ffi).
    for (auto& p : ffiSearchPaths) {
        std::string s = fs::absolute(p).lexically_normal().string();
        if (std::find(ffi.searchPaths.begin(), ffi.searchPaths.end(), s) == ffi.searchPaths.end()) {
            ffi.searchPaths.push_back(s);
        }
    }
    {
        std::error_code ec;
        fs::path absInput = fs::absolute(input, ec);
        fs::path dir = absInput.parent_path();
        if (!dir.empty()) {
            std::string s = dir.lexically_normal().string();
            if (std::find(ffi.searchPaths.begin(), ffi.searchPaths.end(), s) == ffi.searchPaths.end()) {
                ffi.searchPaths.push_back(s);
            }
        }
    }
    if (target == kTargetX86_64 || target == kTargetX86_64Windows) {
        // x86-64 Linux and x86_64-windows use the same FFI metadata (headers,
        // ABI overrides); the Windows backend maps --link to DLLs resolved at
        // run time through KERNEL32 instead of ELF DT_NEEDED entries.
        const bool windows = target == kTargetX86_64Windows;
        X64Codegen xg(prog, result, std::move(ffi));
        return xg.generate(testMode,
                           windows ? x64::X64Target::Windows : x64::X64Target::Linux);
    }
    NativeCodegen ng(prog, result, std::move(ffi));
    return ng.generate(testMode, debug);
}

void writeBinaryFile(const fs::path& path, const std::vector<uint8_t>& bytes) {
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("cannot write file: " + path.string());
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out) throw std::runtime_error("failed to write file: " + path.string());
    out.close();
#if !defined(_WIN32)
    ::chmod(path.c_str(), 0755);
#endif
}

// Returns a human-readable reason when the resolved target cannot be run on
// this host with the current environment, or an empty string when it can.
std::string runTargetProblem(TargetValue target, bool testMode = false) {
    if (host::kWindows) {
        if (target == kTargetX86_64Windows) return "";
        std::string what = target == kTargetX86_64 ? "an x86_64-linux ELF executable"
                                                   : "an aarch64-linux ELF executable";
        return std::string("cannot run ") + what + " on this Windows host" +
               (testMode ? ": build the test runner with 'hydrogen build --test-mode --target="
                           + std::string(targetName(target)) +
                           " -o tests.exe' and run it on Linux; use --target=x86_64-windows (the default) "
                           "to build and run PE tests here"
                         : ": cross-build it with 'hydrogen build --target=" +
                               std::string(targetName(target)) +
                               " -o prog' and run it on Linux (or use --target=x86_64-windows)");
    }
    if (target == kTargetX86_64Windows) {
        return "cannot run an x86_64-windows PE executable on this host: build it with "
               "'hydrogen build --target=x86_64-windows -o prog.exe' and run it on Windows "
               "(for example via tests/tools/remote_run.py --host <win> --platform windows "
               "--target x86_64-windows --fixture FILE)";
    }
    if (target == kTargetX86_64 && !hostIsX86_64()) {
        const char* q = std::getenv("HYDROGEN_QEMU");
        if (!q || !*q) {
            return "cannot run an x86_64-linux binary on this aarch64 host: set "
                   "HYDROGEN_QEMU to a qemu-x86_64-static binary, or use "
                   "'hydrogen build --target=x86_64-linux' and run the binary under qemu";
        }
    }
    if (target == kTargetAarch64 && hostIsX86_64()) {
        return "cannot run an aarch64-linux binary on this x86_64 host "
               "(cross-run is not supported)";
    }
    return "";
}

int runProcess(const fs::path& binary, const std::vector<std::string>& args, bool execReplace,
               TargetValue target = kTargetAarch64) {
    std::string problem = runTargetProblem(target);
    if (!problem.empty()) {
        std::cerr << "hydrogen: " << problem << "\n";
        return 1;
    }
    // On an ARM64 Linux host an x86_64-linux binary is launched through the
    // qemu user-mode emulator named by HYDROGEN_QEMU.  Windows hosts run the
    // PE binary directly (CreateProcessW inside host::processRun).
    std::string launcher;
    bool useQemu = false;
    if (!host::kWindows && target == kTargetX86_64 && !hostIsX86_64()) {
        const char* q = std::getenv("HYDROGEN_QEMU");
        launcher = q ? q : "";
        useQemu = true;
    }
    std::vector<std::string> launchArgs;
    fs::path exePath = binary;
    if (useQemu) {
        exePath = launcher;
        launchArgs.push_back(binary.string());
    }
    launchArgs.insert(launchArgs.end(), args.begin(), args.end());
    std::string error;
    int rc = host::processRun(exePath, launchArgs, execReplace, error);
    if (!error.empty()) std::cerr << "hydrogen: " << error << "\n";
    return rc;
}

struct BuildResult {
    fs::path binary;
    fs::path buildDir;
    int status = 0;
};

BuildResult buildFile(const fs::path& input, const BuildOptions& opts, bool testMode,
                      const std::string& cacheKind) {
    BuildResult br;
    TargetValue target = resolveTarget(opts.target);
    std::string key = fs::absolute(input).lexically_normal().string();
    std::hash<std::string> hasher;
    std::string suffix = std::to_string(hasher(key) & 0xffffffffu);
    std::string stem = input.stem().string();
    br.buildDir = fs::current_path() / ".hydrogen" / cacheKind / (stem + "_" + suffix);
    fs::create_directories(br.buildDir);

    fs::path bin;
    if (cacheKind == "build" && !opts.output.empty()) {
        bin = fs::path(opts.output);
    } else {
        // Windows targets are PE32+ images: cached run/test binaries need the
        // .exe suffix so CreateProcessW (and users) can launch them directly.
        std::string suffixExt = target == kTargetX86_64Windows ? ".exe" : "";
        bin = br.buildDir / (stem + suffixExt);
    }
    br.binary = bin;
    if (bin.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(bin.parent_path(), ec);
    }

    try {
        std::vector<std::string> abi = opts.manifestFfiAbi;
        abi.insert(abi.end(), opts.ffiAbi.begin(), opts.ffiAbi.end());
        std::vector<uint8_t> image = compileToNative(input, opts.searchPaths, testMode,
                                                     opts.includes, opts.libs, abi,
                                                     opts.ffiSearchPaths, target, opts.debug);
        writeBinaryFile(bin, image);
        br.status = 0;
        return br;
    } catch (const NativeUnsupported& e) {
        SourceLoc loc = e.loc;
        if (loc.file.empty()) loc.file = "<native>";
        std::string prefix = (target == kTargetX86_64 || target == kTargetX86_64Windows)
                                 ? "x64 backend: "
                                 : "native backend: ";
        std::cerr << formatDiagnostic(CompileError{
            loc, prefix + e.what()});
        br.status = 1;
        return br;
    }
}

void printUsage(std::ostream& os) {
    if (diagnosticLanguage() == "zh-CN") {
        os << "Hydrogen (H) 1.6.1 — 轻量级编译型语言\n\n"
           << "用法：\n"
           << "  hydrogen run [file.hydro] [--target auto|aarch64-linux|x86_64-linux|x86_64-windows] [--backend native] [-g] [--test-mode] [--include hdr] [--link lib] [-- 程序参数...]\n"
           << "  hydrogen build [file.hydro] [-o output] [--target auto|aarch64-linux|x86_64-linux|x86_64-windows] [--backend native] [-g] [--include hdr] [--link lib] [--test-mode]\n"
           << "  hydrogen check [file.hydro] [--target ...] [--message-format human|json]\n"
           << "  hydrogen test [file.hydro|dir ...] [--target auto|aarch64-linux|x86_64-linux|x86_64-windows] [--backend native] [--include hdr] [--link lib]\n"
           << "  hydrogen new <name> [--template basic|cli|lib]\n"
           << "  hydrogen init\n"
           << "  hydrogen fmt [--check] [--quiet] [file.hydro|dir ...]\n"
           << "  hydrogen doc [--format markdown|json] [--out FILE] [file.hydro|dir ...]\n"
           << "  hydrogen explain [--list] [--json] <code|topic>\n"
           << "  hydrogen tour [--list] [--lesson N] [--dir DIR] [--self-test]\n"
           << "  hydrogen doctor\n"
           << "  hydrogen config [list|get KEY|set KEY VALUE|unset KEY|path]\n"
           << "  hydrogen mcp\n"
           << "  hydrogen lsp\n"
           << "  hydrogen version\n"
           << "  hydrogen help\n\n"
           << "后端：仅原生 —— 直接发射自包含的 AArch64 或 x86-64 机器码与 ELF64\n"
           << "（程序无需 C/C++ 编译器、汇编器、链接器、libc 或 libm；含 extern \"C\" 声明的\n"
           << "程序会生成链接 C/C++ 库的动态 ELF）。C++ 后端与 --emit-cpp 已移除；--backend native\n"
           << "为兼容而保留。未指定输入文件时，build/run/check/test 使用最近的\n"
           << "hydrogen.toml。-g/--debug 为静态 aarch64-linux 构建生成 DWARF 调试信息\n"
           << "（.symtab/.debug_info/.debug_line）；--release 仍是空操作，x86-64 目标暂不发射调试信息。\n\n"
           << "目标：--target 选择原生后端。auto/host（默认）在 Windows 宿主选 x86_64-windows，\n"
           << "x86-64 Linux 宿主选 x86_64-linux，ARM64 Linux 宿主选 aarch64-linux；显式值接受\n"
           << "aarch64/arm64/aarch64-linux、x86_64/x86-64/x64/x86_64-linux 与\n"
           << "x86_64-windows/x86-64-windows/x64-windows/win64。\n"
           << "x86-64 Linux 产物是仅用系统调用的静态 ELF；程序声明 extern \"C\" 函数时生成链接\n"
           << "C/C++ 库的动态 ELF。在 ARM64 宿主上运行 x86-64 二进制需把 HYDROGEN_QEMU 指向\n"
           << "qemu-x86_64-static（否则 run 报错）。Windows 宿主上 x86_64-windows（PE32+）是原生目标，\n"
           << "run/test 直接执行；ELF 目标可在 Windows 上交叉构建但不能运行。check/fmt 与目标无关，\n"
           << "始终使用语法/语义前端。\n\n"
           << "x86_64-windows 产物是 PE32+ 控制台可执行文件；print/println/eprintln、panic/assert/exit、\n"
           << "字符串/数组/format/数学/parse/Map/Json、args()/stdin/文件/env/时间/exec、线程/TLS/Channel/\n"
           << "JoinHandle、TCP/DNS/IPv6（Winsock2）与 --test-mode 可用。extern \"C\" FFI 通过 KERNEL32\n"
           << "（LoadLibraryW/GetProcAddress）动态加载 DLL，使用 Win64 ABI；支持 unsafe/裸指针/volatile/\n"
           << "布局（addr_of/repr/size_of）。该目标仍拒绝：数组模式、Set<T>、原子、同步原语\n"
           << "（Mutex/RwLock/Condvar/Once）和 no_std 风格系统钩子（panic_handler/global_allocator/\n"
           << "raw_alloc/free）。Windows 宿主上 `hydrogen run`/`test` 原生执行 PE；Linux/macOS 宿主上\n"
           << "`run` 不能运行 PE（可构建后到 Windows 运行，例如 tests/tools/remote_run.py）。\n\n"
           << "FFI：--include <hdr> 选择 C 头文件（解析原型并推断 ABI）；\n"
           << "--link <lib> 在 x86_64-linux 映射为 DT_NEEDED（m/stdc++/c/... 或 .so 名称/路径；\n"
           << "定位到的 DSO 会校验并写入 DT_RUNPATH），在 x86_64-windows 映射为 DLL 名称\n"
           << "（裸名 -> <name>.dll，c/m -> ucrtbase.dll，或以 .dll 结尾的路径；符号在启动时通过\n"
           << "GetProcAddress 解析，缺失 DLL/符号会 panic）；--ffi-abi name=kind 覆盖 C 返回 ABI\n"
           << "（s32|u32|s64|u64|f64|cstr|bool|void|raw）。hydrogen.toml 的 [ffi.abi] 同样有效。\n\n"
           << "编译器设置（用户全局配置 + `hydrogen config`；项目 `hydrogen.toml` 的 `[compiler]`；\n"
           << "环境变量 HYDROGEN_LANG/HYDROGEN_COLOR/HYDROGEN_DEFAULT_TARGET/HYDROGEN_MESSAGE_FORMAT；\n"
           << "命令行 --lang en|zh-CN、--color auto|always|never、\n"
           << "--default-target auto|aarch64-linux|x86_64-linux|x86_64-windows）：\n"
           << "  lang、color、default-target、message-format；优先级：命令行 > 环境变量 > 项目 > 全局配置。\n"
           << "  `hydrogen config list` 显示生效值及来源；`--lang zh-CN` 启用中文诊断与中文帮助。\n";
        return;
    }
    os << "Hydrogen (H) 1.6.1 — a lightweight compiled language\n\n"
       << "Usage:\n"
       << "  hydrogen run [file.hydro] [--target auto|aarch64-linux|x86_64-linux|x86_64-windows] [--backend native] [-g] [--test-mode] [--include hdr] [--link lib] [-- program-args...]\n"
       << "  hydrogen build [file.hydro] [-o output] [--target auto|aarch64-linux|x86_64-linux|x86_64-windows] [--backend native] [-g] [--include hdr] [--link lib] [--test-mode]\n"
       << "  hydrogen check [file.hydro] [--target ...] [--message-format human|json]\n"
       << "  hydrogen test [file.hydro|dir ...] [--target auto|aarch64-linux|x86_64-linux|x86_64-windows] [--backend native] [--include hdr] [--link lib]\n"
       << "  hydrogen check [file.hydro] [--message-format human|json]\n"
       << "  hydrogen new <name> [--template basic|cli|lib]\n"
       << "  hydrogen init\n"
       << "  hydrogen fmt [--check] [--quiet] [file.hydro|dir ...]\n"
       << "  hydrogen doc [--format markdown|json] [--out FILE] [file.hydro|dir ...]\n"
       << "  hydrogen explain [--list] [--json] <code|topic>\n"
       << "  hydrogen tour [--list] [--lesson N] [--dir DIR] [--self-test]\n"
       << "  hydrogen doctor\n"
       << "  hydrogen config [list|get KEY|set KEY VALUE|unset KEY|path]\n"
       << "  hydrogen mcp\n"
       << "  hydrogen lsp\n"
       << "  hydrogen version\n"
       << "  hydrogen help\n\n"
       << "Backend: native only — self-contained AArch64 or x86-64 machine code + ELF64 emitted\n"
       << "directly (no C/C++ compiler, assembler, linker, libc or libm for programs;\n"
       << "programs with extern \"C\" declarations emit a dynamic ELF linked against C/C++\n"
       << "libraries). C++ backend and --emit-cpp have been removed; --backend native is\n"
       << "accepted for compatibility. With no input file, build/run/check/test use the\n"
       << "nearest hydrogen.toml. -g/--debug emit DWARF debug info (.symtab,\n"
       << ".debug_info, .debug_line) for static aarch64-linux builds; --release remains a\n"
       << "no-op and x86-64 targets do not emit debug info yet.\n\n"
       << "Targets: --target selects the native backend. auto/host (default) picks\n"
       << "x86_64-windows on Windows hosts, x86_64-linux on x86-64 Linux hosts and\n"
       << "aarch64-linux on ARM64 Linux hosts; the explicit values accept\n"
       << "aarch64/arm64/aarch64-linux, x86_64/x86-64/x64/x86_64-linux, and\n"
       << "x86_64-windows/x86-64-windows/x64-windows/win64.\n"
       << "x86-64 Linux output is a static syscall-only ELF, or a dynamic ELF linked against\n"
       << "C/C++ libraries when the program declares extern \"C\" functions; when running\n"
       << "an x86-64 binary on an ARM64 host, set HYDROGEN_QEMU to a\n"
       << "qemu-x86_64-static binary (otherwise run reports an error). On Windows hosts\n"
       << "x86_64-windows (PE32+) is the native target and run/test execute it directly;\n"
       << "ELF targets can be built (cross-compiled) there but not run. check/fmt are\n"
       << "target-independent and always use the syntax/sema front end.\n\n"
       << "x86_64-windows output is a PE32+ console executable; print/println/eprintln,\n"
       << "panic/assert/exit, strings/arrays/format/math/parse/Map/Json, args()/stdin/\n"
       << "files/env/time/exec, threads/TLS/Channel/JoinHandle, TCP/DNS/IPv6 (Winsock2),\n"
       << "and --test-mode work. extern \"C\" FFI loads DLLs dynamically through KERNEL32\n"
       << "(LoadLibraryW/GetProcAddress) with the Win64 ABI; unsafe/raw pointers/volatile/\n"
       << "layout (addr_of/repr/size_of) are supported. Still rejected on this target:\n"
       << "array patterns, Set<T>, atomics, sync primitives (Mutex/RwLock/Condvar/Once),\n"
       << "and no_std-style system hooks (panic_handler/global_allocator/raw_alloc/free).\n"
       << "On Windows hosts `hydrogen run`/`test` execute the PE natively; on Linux/macOS\n"
       << "hosts `run` cannot run a PE (build it and run it on Windows, e.g. with\n"
       << "tests/tools/remote_run.py).\n\n"
       << "FFI: --include <hdr> selects C headers (parsed for prototypes and ABI inference),\n"
       << "--link <lib> maps to DT_NEEDED on x86_64-linux (m/stdc++/c/... or a .so name/path;\n"
       << "located DSOs are validated and get DT_RUNPATH) and to DLL names on x86_64-windows\n"
       << "(bare name -> <name>.dll, c/m -> ucrtbase.dll, or a path ending .dll; symbols\n"
       << "resolve at startup via GetProcAddress and a missing DLL/symbol panics),\n"
       << "--ffi-abi name=kind overrides the C return ABI\n"
       << "(s32|u32|s64|u64|f64|cstr|bool|void|raw). [ffi.abi] in hydrogen.toml works too.\n\n"
       << "Compiler settings (global config + `hydrogen config`; project `hydrogen.toml`\n"
       << "[compiler]; environment HYDROGEN_LANG/HYDROGEN_COLOR/HYDROGEN_DEFAULT_TARGET/\n"
       << "HYDROGEN_MESSAGE_FORMAT; CLI --lang en|zh-CN, --color auto|always|never,\n"
       << "--default-target auto|aarch64-linux|x86_64-linux|x86_64-windows):\n"
       << "  lang, color, default-target, message-format; priority is flag > env > project > global.\n"
       << "  `hydrogen config list` shows effective values and their sources; `--lang zh-CN`\n"
       << "  enables Chinese diagnostic labels/help with common messages localized.\n";
}

bool parseBuildFlag(const std::string& arg, BuildOptions& opts) {
    if (arg == "--release") { opts.release = true; return true; }
    if (arg == "-g" || arg == "--debug") { opts.debug = true; return true; }
    if (arg == "--test-mode") { opts.testMode = true; return true; }
    if (arg == "--emit-cpp") {
        throw std::runtime_error("--emit-cpp is no longer supported: the C++ backend has been removed");
    }
    return false;
}

bool parseSharedOption(const std::vector<std::string>& args, size_t& i, BuildOptions& opts) {
    const std::string& a = args[i];
    if (a == "--message-format") {
        if (i + 1 >= args.size())
            throw std::runtime_error("--message-format requires a value (human|json)");
        std::string v = args[++i];
        if (v != "human" && v != "json")
            throw std::runtime_error("unknown --message-format '" + v + "' (expected human or json)");
        setDiagnosticFormat(v);
        return true;
    }
    if (a.rfind("--message-format=", 0) == 0) {
        std::string v = a.substr(17);
        if (v != "human" && v != "json")
            throw std::runtime_error("unknown --message-format '" + v + "' (expected human or json)");
        setDiagnosticFormat(v);
        return true;
    }
    if (a == "--backend") {
        if (i + 1 >= args.size()) throw std::runtime_error("--backend requires a value (native)");
        std::string v = args[++i];
        if (v != "native") {
            if (v == "cpp" || v == "auto")
                throw std::runtime_error("--backend=" + v + " is no longer supported: the C++ backend has been removed; the native backend is the only backend");
            throw std::runtime_error("unknown backend '" + v + "' (expected native)");
        }
        return true;
    }
    if (a.rfind("--backend=", 0) == 0) {
        std::string v = a.substr(10);
        if (v != "native") {
            if (v == "cpp" || v == "auto")
                throw std::runtime_error("--backend=" + v + " is no longer supported: the C++ backend has been removed; the native backend is the only backend");
            throw std::runtime_error("unknown backend '" + v + "' (expected native)");
        }
        return true;
    }
    if (a == "--target") {
        if (i + 1 >= args.size()) {
            throw std::runtime_error(
                "--target requires a value (auto|host|aarch64-linux|x86_64-linux|x86_64-windows)");
        }
        opts.target = parseTargetValue(args[++i]);
        return true;
    }
    if (a.rfind("--target=", 0) == 0) {
        opts.target = parseTargetValue(a.substr(9));
        return true;
    }
    if (a == "--include") {
        if (i + 1 >= args.size()) throw std::runtime_error("--include requires a header name");
        opts.includes.push_back(args[++i]);
        return true;
    }
    if (a == "--link") {
        if (i + 1 >= args.size()) throw std::runtime_error("--link requires a library name");
        opts.libs.push_back(args[++i]);
        return true;
    }
    if (a == "--ffi-abi") {
        if (i + 1 >= args.size())
            throw std::runtime_error("--ffi-abi requires name=s32|u32|s64|u64|f64|cstr|bool|void|raw");
        std::string value = args[++i];
        std::string symbol;
        CAbiRet ret = CAbiRet::Raw;
        std::string err;
        if (!parseFfiAbiOverride(value, symbol, ret, err)) throw std::runtime_error(err);
        opts.ffiAbi.push_back(value);
        return true;
    }
    if (a.rfind("--ffi-abi=", 0) == 0) {
        std::string value = a.substr(10);
        std::string symbol;
        CAbiRet ret = CAbiRet::Raw;
        std::string err;
        if (!parseFfiAbiOverride(value, symbol, ret, err)) throw std::runtime_error(err);
        opts.ffiAbi.push_back(value);
        return true;
    }
    return false;
}

int cmdBuild(const std::vector<std::string>& args) {
    BuildOptions opts = defaultBuildOptions();
    std::string input;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (parseSharedOption(args, i, opts)) continue;
        if (a == "-o" || a == "--output") {
            if (i + 1 >= args.size()) {
                std::cerr << "hydrogen: " << a << " requires a path\n";
                return 2;
            }
            opts.output = args[++i];
        } else if (parseBuildFlag(a, opts)) {
        } else if (!a.empty() && a[0] == '-') {
            std::cerr << "hydrogen: unknown build option '" << a << "'\n";
            return 2;
        } else if (input.empty()) {
            input = a;
        } else {
            std::cerr << "hydrogen: unexpected argument '" << a << "'\n";
            return 2;
        }
    }
    // Windows targets produce a PE32+ executable; default the output name to
    // `<name>.exe` (an explicit -o path is used verbatim).
    const TargetValue target = resolveTarget(opts.target);
    const std::string defaultExt = target == kTargetX86_64Windows ? ".exe" : "";
    std::optional<Project> project;
    if (input.empty()) {
        project = findProjectFromCwd();
        if (!project) {
            std::cerr << "hydrogen: build requires an input file or a hydrogen.toml project\n";
            return 2;
        }
        input = project->entryPath().string();
        applyProjectOptions(*project, opts);
        if (opts.output.empty()) {
            opts.output =
                (project->root / "target" / (project->manifest.name + defaultExt)).string();
        }
    } else {
        project = findProjectFromCwd();
        if (project) applyProjectOptions(*project, opts);
        if (opts.output.empty()) {
            opts.output = fs::path(input).stem().string() + defaultExt;
        }
    }
    BuildResult br = buildFile(input, opts, opts.testMode, "build");
    if (br.status != 0) return br.status;
    std::cout << "built " << br.binary.string() << "\n";
    return 0;
}

int cmdRun(const std::vector<std::string>& args) {
    BuildOptions opts = defaultBuildOptions();
    std::string input;
    std::vector<std::string> progArgs;
    bool afterDash = false;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (afterDash) {
            progArgs.push_back(a);
            continue;
        }
        if (a == "--") {
            afterDash = true;
            continue;
        }
        if (parseSharedOption(args, i, opts)) continue;
        if (parseBuildFlag(a, opts)) {
            continue;
        }
        if (!a.empty() && a[0] == '-') {
            std::cerr << "hydrogen: unknown run option '" << a << "'\n";
            return 2;
        }
        if (input.empty()) input = a;
        else progArgs.push_back(a);
    }
    std::optional<Project> project;
    if (input.empty()) {
        project = findProjectFromCwd();
        if (!project) {
            std::cerr << "hydrogen: run requires an input file or a hydrogen.toml project\n";
            return 2;
        }
        input = project->entryPath().string();
        applyProjectOptions(*project, opts);
    } else {
        project = findProjectFromCwd();
        if (project) applyProjectOptions(*project, opts);
    }
    TargetValue target = resolveTarget(opts.target);
    {
        std::string problem = runTargetProblem(target);
        if (!problem.empty()) {
            std::cerr << "hydrogen: " << problem << "\n";
            return 1;
        }
    }
    BuildResult br = buildFile(input, opts, opts.testMode, "run");
    if (br.status != 0) return br.status;
    return runProcess(br.binary, progArgs, true, target);
}

int cmdCheck(const std::vector<std::string>& args) {
    BuildOptions opts = defaultBuildOptions();
    std::string input;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (parseSharedOption(args, i, opts)) continue;
        if (!a.empty() && a[0] == '-') {
            std::cerr << "hydrogen: unknown check option '" << a << "'\n";
            return 2;
        }
        if (!input.empty()) {
            std::cerr << "hydrogen: check accepts at most one input file\n";
            return 2;
        }
        input = a;
    }
    std::optional<Project> project;
    if (input.empty()) {
        project = findProjectFromCwd();
        if (!project) {
            std::cerr << "hydrogen: check requires an input file or a hydrogen.toml project\n";
            return 2;
        }
        input = project->entryPath().string();
        applyProjectOptions(*project, opts);
    } else {
        project = findProjectFromCwd();
        if (project) applyProjectOptions(*project, opts);
    }
    Program prog;
    std::set<std::string> loaded;
    TargetValue checkTarget = resolveTarget(opts.target);
    loadFile(input, prog, loaded, opts.searchPaths, 0, checkTarget == kTargetX86_64Windows);
    Sema sema(prog);
    sema.run();
    std::cout << "ok: " << input << "\n";
    return 0;
}

int cmdTest(const std::vector<std::string>& args) {
    BuildOptions opts = defaultBuildOptions();
    std::vector<std::string> paths;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (parseSharedOption(args, i, opts)) continue;
        if (parseBuildFlag(a, opts)) continue;
        if (!a.empty() && a[0] == '-') {
            std::cerr << "hydrogen: unknown test option '" << a << "'\n";
            return 2;
        }
        paths.push_back(a);
    }
    TargetValue target = resolveTarget(opts.target);
    if (host::kWindows) {
        if (target != kTargetX86_64Windows) {
            std::string msg = runTargetProblem(target, true);
            std::cerr << "hydrogen: " << (msg.empty() ? "cannot run this target on Windows" : msg)
                      << "\n";
            return 1;
        }
    } else if (target == kTargetX86_64Windows) {
        std::cerr << "hydrogen: cannot run an x86_64-windows PE executable on this host: build "
                     "the test runner with 'hydrogen build --test-mode --target=x86_64-windows "
                     "-o tests.exe' and run it on Windows (for example via "
                     "tests/tools/remote_run.py --host <win> --platform windows "
                     "--target x86_64-windows --fixture FILE)\n";
        return 1;
    }
    std::optional<Project> project = findProjectFromCwd();
    if (project) applyProjectOptions(*project, opts);
    if (paths.empty()) {
        std::error_code ec;
        fs::path base = project ? project->root : fs::current_path();
        if (fs::is_directory(base / "tests" / "test_blocks", ec)) {
            paths.push_back((base / "tests" / "test_blocks").string());
        } else if (fs::is_directory(base / "tests", ec)) {
            paths.push_back((base / "tests").string());
        } else {
            paths.push_back(base.string());
        }
    }
    std::vector<std::string> files;
    std::error_code ec;
    for (auto& p : paths) {
        fs::path fp(p);
        if (fs::is_directory(fp, ec)) {
            std::vector<std::string> found;
            for (auto& entry : fs::recursive_directory_iterator(fp, ec)) {
                if (entry.is_regular_file() && entry.path().extension() == ".hydro") {
                    found.push_back(entry.path().string());
                }
            }
            std::sort(found.begin(), found.end());
            files.insert(files.end(), found.begin(), found.end());
        } else {
            files.push_back(p);
        }
    }
    if (files.empty()) {
        std::cerr << "hydrogen: no .hydro test files found\n";
        return 1;
    }
    int failures = 0;
    for (auto& f : files) {
        std::cout << "== " << f << " ==\n";
        try {
            BuildResult br = buildFile(f, opts, true, "test");
            if (br.status != 0) {
                ++failures;
                continue;
            }
            int rc = runProcess(br.binary, {}, false, target);
            if (rc != 0) ++failures;
        } catch (const CompileError& e) {
            std::cerr << formatDiagnostic(e);
            ++failures;
        } catch (const std::exception& e) {
            std::cerr << "hydrogen: " << e.what() << "\n";
            ++failures;
        }
    }
    if (failures) {
        std::cerr << failures << " test file(s) failed\n";
        return 1;
    }
    std::cout << "all test files passed\n";
    return 0;
}

void writeTemplateCli(const fs::path& dir, const std::string& name) {
    writeTextFile(dir / "src" / "main.hydro",
        "// " + name + " - Hydrogen CLI template (generated by `hydrogen new --template cli`).\n"
        "// Run: hydrogen run -- --name world\n"
        "//      hydrogen test\n"
        "\n"
        "fn usage() -> Unit {\n"
        "    println(\"usage: {} [--name NAME] <words...>\", \"app\");\n"
        "    println(\"  --name NAME   greeting name (default: world)\");\n"
        "    println(\"  --help        show this help\");\n"
        "}\n"
        "\n"
        "fn greeting(who: String) -> String {\n"
        "    \"Hello, \" + who + \"!\"\n"
        "}\n"
        "\n"
        "fn main() -> Int {\n"
        "    let argv = args();\n"
        "    var who = \"world\";\n"
        "    var words: Array<String> = [];\n"
        "    var i = 1; // args()[0] is the program path\n"
        "    while i < argv.len() {\n"
        "        let a = argv[i];\n"
        "        if a == \"--help\" || a == \"-h\" {\n"
        "            usage();\n"
        "            return 0;\n"
        "        } else if a == \"--name\" && i + 1 < argv.len() {\n"
        "            i += 1;\n"
        "            who = argv[i];\n"
        "        } else {\n"
        "            words.push(a);\n"
        "        }\n"
        "        i += 1;\n"
        "    }\n"
        "    println(\"{}\", greeting(who));\n"
        "    if words.len() > 0 {\n"
        "        println(\"you said: {}\", words.join(\" \"));\n"
        "    }\n"
        "    0\n"
        "}\n"
        "\n"
        "test \"greeting\" {\n"
        "    assert(greeting(\"H\") == \"Hello, H!\");\n"
        "}\n");
}

void writeTemplateLib(const fs::path& dir, const std::string& name) {
    (void)name;
    writeTextFile(dir / "src" / "lib.hydro",
        "// Reusable library module: import \"lib.hydro\" from main/tests.\n"
        "\n"
        "struct Point {\n"
        "    x: Int,\n"
        "    y: Int,\n"
        "}\n"
        "\n"
        "impl Point {\n"
        "    fn sum(self) -> Int {\n"
        "        self.x + self.y\n"
        "    }\n"
        "}\n"
        "\n"
        "fn add(a: Int, b: Int) -> Int {\n"
        "    a + b\n"
        "}\n"
        "\n"
        "fn average(xs: Array<Int>) -> Option<Float> {\n"
        "    if xs.len() == 0 {\n"
        "        return Option::None;\n"
        "    }\n"
        "    var total = 0;\n"
        "    var i = 0;\n"
        "    while i < xs.len() {\n"
        "        total += xs[i];\n"
        "        i += 1;\n"
        "    }\n"
        "    Option::Some(total.to_float() / xs.len().to_float())\n"
        "}\n");
    writeTextFile(dir / "src" / "main.hydro",
        "import \"lib.hydro\";\n"
        "\n"
        "fn main() -> Int {\n"
        "    let p = Point { x: 3, y: 4 };\n"
        "    println(\"point sum = {}\", p.sum());\n"
        "    println(\"add = {}\", add(2, 3));\n"
        "    match average([2, 4, 6]) {\n"
        "        Option::Some(v) => println(\"average = {}\", v),\n"
        "        Option::None => println(\"average = <empty>\"),\n"
        "    }\n"
        "    0\n"
        "}\n");
    writeTextFile(dir / "tests" / "test_blocks" / "basic.hydro",
        "import \"../../src/lib.hydro\";\n"
        "\n"
        "test \"add\" {\n"
        "    assert(add(2, 3) == 5);\n"
        "}\n"
        "\n"
        "test \"point sum\" {\n"
        "    let p = Point { x: 10, y: 20 };\n"
        "    assert(p.sum() == 30);\n"
        "}\n"
        "\n"
        "test \"average empty\" {\n"
        "    assert(average([]).is_none());\n"
        "}\n");
}

int cmdNew(const std::vector<std::string>& args) {
    std::string tmpl = "basic";
    std::vector<std::string> rest;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (a == "--template" || a == "-t") {
            if (i + 1 >= args.size()) {
                std::cerr << "hydrogen: " << a << " requires a value (basic|cli|lib)\n";
                return 2;
            }
            tmpl = args[++i];
        } else if (a.rfind("--template=", 0) == 0) {
            tmpl = a.substr(11);
        } else if (!a.empty() && a[0] == '-') {
            std::cerr << "hydrogen: unknown new option '" << a << "'\n";
            return 2;
        } else {
            rest.push_back(a);
        }
    }
    if (rest.size() != 1) {
        std::cerr << "hydrogen: new requires exactly one project name/path\n";
        return 2;
    }
    if (tmpl != "basic" && tmpl != "cli" && tmpl != "lib") {
        std::cerr << "hydrogen: unknown template '" << tmpl << "' (expected basic, cli, or lib)\n";
        return 2;
    }
    fs::path dir = fs::path(rest[0]);
    if (!dir.is_absolute()) dir = fs::current_path() / dir;
    std::string name = dir.filename().string();
    createNewProject(dir, name);
    if (tmpl == "cli") writeTemplateCli(dir, name);
    if (tmpl == "lib") writeTemplateLib(dir, name);
    std::cout << "created " << tmpl << " project " << name << " in " << fs::absolute(dir).string() << "\n";
    std::cout << "  cd " << dir.string() << " && hydrogen run\n";
    std::cout << "  cd " << dir.string() << " && hydrogen test\n";
    return 0;
}

int cmdInit(const std::vector<std::string>& args) {
    if (!args.empty()) {
        std::cerr << "hydrogen: init takes no arguments\n";
        return 2;
    }
    initProject(fs::current_path());
    std::cout << "initialized Hydrogen project in " << fs::current_path().string() << "\n";
    return 0;
}

void collectHyFiles(const fs::path& p, std::vector<fs::path>& out) {
    std::error_code ec;
    if (fs::is_regular_file(p, ec)) {
        if (p.extension() == ".hydro") out.push_back(p);
        return;
    }
    if (!fs::is_directory(p, ec)) return;
    fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec);
    fs::recursive_directory_iterator end;
    for (; it != end; it.increment(ec)) {
        if (ec) break;
        const fs::path& cur = it->path();
        if (it->is_directory(ec)) {
            std::string name = cur.filename().string();
            if (name == ".hydrogen" || name == "target" || name == ".git" || name == "node_modules") {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (it->is_regular_file(ec) && cur.extension() == ".hydro") out.push_back(cur);
    }
}

int cmdFmt(const std::vector<std::string>& args) {
    bool check = false;
    bool quiet = false;
    std::vector<std::string> paths;
    for (auto& a : args) {
        if (a == "--check") {
            check = true;
        } else if (a == "--quiet" || a == "-q") {
            quiet = true;
        } else if (a == "-h" || a == "--help") {
            if (diagnosticLanguage() == "zh-CN") {
                std::cout << "用法：hydrogen fmt [--check] [--quiet] [file.hydro|dir ...]\n"
                          << "原地格式化 Hydrogen 源文件；--check 在文件会变化时以非零状态退出。\n"
                          << "未指定路径时，格式化当前项目或目录。\n";
            } else {
                std::cout << "Usage: hydrogen fmt [--check] [--quiet] [file.hydro|dir ...]\n"
                          << "Formats Hydrogen source files in place; --check exits non-zero if any\n"
                          << "file would change. With no paths, formats the current project or directory.\n";
            }
            return 0;
        } else if (!a.empty() && a[0] == '-') {
            std::cerr << "hydrogen: unknown fmt option '" << a << "'\n";
            return 2;
        } else {
            paths.push_back(a);
        }
    }
    std::vector<fs::path> roots;
    if (paths.empty()) {
        auto mp = findManifestUpward(fs::current_path());
        roots.push_back(mp ? mp->parent_path() : fs::current_path());
    } else {
        for (auto& p : paths) roots.push_back(fs::path(p));
    }
    std::vector<fs::path> files;
    for (auto& r : roots) collectHyFiles(r, files);
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    if (files.empty()) {
        std::cerr << "hydrogen: no .hydro files found\n";
        return 1;
    }
    int failures = 0;
    int changedCount = 0;
    for (auto& f : files) {
        std::string original;
        try {
            original = readFileText(f.string());
        } catch (const std::exception& e) {
            std::cerr << "hydrogen: cannot read " << f.string() << ": " << e.what() << "\n";
            ++failures;
            continue;
        }
        std::string formatted;
        try {
            formatted = formatHydrogenSource(original, f.string());
        } catch (const CompileError& e) {
            std::cerr << formatDiagnostic(e);
            ++failures;
            continue;
        } catch (const std::exception& e) {
            std::cerr << "hydrogen: fmt " << f.string() << ": " << e.what() << "\n";
            ++failures;
            continue;
        }
        if (formatted == original) continue;
        ++changedCount;
        if (check) {
            std::cout << f.string() << ": would reformat\n";
            ++failures;
        } else {
            try {
                writeTextFile(f, formatted);
            } catch (const std::exception& e) {
                std::cerr << "hydrogen: cannot write " << f.string() << ": " << e.what() << "\n";
                ++failures;
                continue;
            }
            if (!quiet) std::cout << "formatted " << f.string() << "\n";
        }
    }
    if (check) {
        if (changedCount == 0) {
            if (!quiet) std::cout << "all " << files.size() << " file(s) are formatted\n";
        } else {
            std::cerr << changedCount << " file(s) would be reformatted; run 'hydrogen fmt' to fix\n";
        }
        return failures ? 1 : 0;
    }
    if (!quiet && changedCount == 0) std::cout << "all " << files.size() << " file(s) are formatted\n";
    return failures ? 1 : 0;
}


struct TourLesson {
    const char* id;
    const char* title;
    const char* prompt;
    const char* starter;
    const char* solution;
    const char* expected;
    bool testMode;
};

const std::vector<TourLesson>& tourLessons() {
    static const std::vector<TourLesson> lessons = {
        {"hello",
         "Lesson 1: Hello, Hydrogen",
         "用 println 打印一行文字。\n目标：让程序输出 `Hello, Hydrogen!`（注意大小写与感叹号）。",
         "fn main() {\n    println(\"Hello, World!\")\n}\n",
         "fn main() {\n    println(\"Hello, Hydrogen!\")\n}\n",
         "Hello, Hydrogen!", false},
        {"variables",
         "Lesson 2: let / var 与算术",
         "`let` 只读、`var` 可重新赋值。\n目标：把 b 改成 6，使程序输出 `7 * 6 = 42`。",
         "fn main() {\n    let a = 7\n    let b = 5\n    println(\"{} * {} = {}\", a, b, a * b)\n}\n",
         "fn main() {\n    let a = 7\n    let b = 6\n    println(\"{} * {} = {}\", a, b, a * b)\n}\n",
         "7 * 6 = 42", false},
        {"functions",
         "Lesson 3: 函数与返回值",
         "函数体最后一个表达式（不带分号）就是返回值。\n目标：修正 `add`，让程序输出 `3 + 4 = 7`。",
         "fn add(a: Int, b: Int) -> Int {\n    a - b\n}\n\nfn main() {\n    println(\"3 + 4 = {}\", add(3, 4))\n}\n",
         "fn add(a: Int, b: Int) -> Int {\n    a + b\n}\n\nfn main() {\n    println(\"3 + 4 = {}\", add(3, 4))\n}\n",
         "3 + 4 = 7", false},
        {"conditionals",
         "Lesson 4: if / else if / else",
         "`if` 是表达式，每个分支返回同类型的值。\n目标：补全 `classify` 使 0 输出 `zero`。\n期望输出三行：neg、zero、pos。",
         "fn classify(n: Int) -> String {\n    if n < 0 {\n        \"neg\"\n    } else {\n        \"pos\"\n    }\n}\n\nfn main() {\n    let xs = [-2, 0, 5]\n    var i = 0\n    while i < xs.len() {\n        println(\"{}\", classify(xs[i]))\n        i += 1\n    }\n}\n",
         "fn classify(n: Int) -> String {\n    if n < 0 {\n        \"neg\"\n    } else if n == 0 {\n        \"zero\"\n    } else {\n        \"pos\"\n    }\n}\n\nfn main() {\n    let xs = [-2, 0, 5]\n    var i = 0\n    while i < xs.len() {\n        println(\"{}\", classify(xs[i]))\n        i += 1\n    }\n}\n",
         "neg\nzero\npos", false},
        {"loops",
         "Lesson 5: while 循环与数组",
         "数组下标从 0 开始，`xs.len()` 是元素个数。\n目标：修正循环边界，使输出 `sum = 15`。",
         "fn main() {\n    let xs = [1, 2, 3, 4, 5]\n    var sum = 0\n    var i = 0\n    while i < xs.len() - 1 {\n        sum += xs[i]\n        i += 1\n    }\n    println(\"sum = {}\", sum)\n}\n",
         "fn main() {\n    let xs = [1, 2, 3, 4, 5]\n    var sum = 0\n    var i = 0\n    while i < xs.len() {\n        sum += xs[i]\n        i += 1\n    }\n    println(\"sum = {}\", sum)\n}\n",
         "sum = 15", false},
        {"strings",
         "Lesson 6: 字符串方法",
         "字符串是 UTF-8 字节序列，`len()` 返回字节数。\n目标：让程序输出 `HYDROGEN (8)`（大写 + 字节长度）。",
         "fn main() {\n    let s = \"Hydrogen\"\n    println(\"{} ({})\", s, s.len())\n}\n",
         "fn main() {\n    let s = \"Hydrogen\"\n    println(\"{} ({})\", s.to_upper(), s.len())\n}\n",
         "HYDROGEN (8)", false},
        {"structs",
         "Lesson 7: 结构体与方法",
         "`impl` 为类型添加方法，`self` 是接收者。\n目标：修正 `sum`，使输出 `point = (3, 4), sum = 7`。",
         "struct Point {\n    x: Int,\n    y: Int,\n}\n\nimpl Point {\n    fn sum(self) -> Int {\n        self.x\n    }\n}\n\nfn main() {\n    let p = Point { x: 3, y: 4 }\n    println(\"point = ({}, {}), sum = {}\", p.x, p.y, p.sum())\n}\n",
         "struct Point {\n    x: Int,\n    y: Int,\n}\n\nimpl Point {\n    fn sum(self) -> Int {\n        self.x + self.y\n    }\n}\n\nfn main() {\n    let p = Point { x: 3, y: 4 }\n    println(\"point = ({}, {}), sum = {}\", p.x, p.y, p.sum())\n}\n",
         "point = (3, 4), sum = 7", false},
        {"enums",
         "Lesson 8: 枚举与 match",
         "`match` 必须穷尽所有变体；`Square(s)` 把负载绑定到 s。\n目标：修正 area，使输出两行：25 和 12。",
         "enum Shape {\n    Square(Int),\n    Rect(Int, Int),\n}\n\nfn area(sh: Shape) -> Int {\n    match sh {\n        Shape::Square(s) => s,\n        Shape::Rect(w, h) => w * h,\n    }\n}\n\nfn main() {\n    println(\"{}\", area(Shape::Square(5)))\n    println(\"{}\", area(Shape::Rect(3, 4)))\n}\n",
         "enum Shape {\n    Square(Int),\n    Rect(Int, Int),\n}\n\nfn area(sh: Shape) -> Int {\n    match sh {\n        Shape::Square(s) => s * s,\n        Shape::Rect(w, h) => w * h,\n    }\n}\n\nfn main() {\n    println(\"{}\", area(Shape::Square(5)))\n    println(\"{}\", area(Shape::Rect(3, 4)))\n}\n",
         "25\n12", false},
        {"options",
         "Lesson 9: Option、match 与 ?",
         "`Option<T>` 表示可能缺失的值；`?` 在 None 时提前返回。\n目标：修正 `quarter`，使 20 -> 5、10 -> none。\n期望输出两行：5、none。",
         "fn half(n: Int) -> Option<Int> {\n    if n % 2 == 0 {\n        Option::Some(n / 2)\n    } else {\n        Option::None\n    }\n}\n\nfn quarter(n: Int) -> Option<Int> {\n    half(n)\n}\n\nfn show(o: Option<Int>) -> String {\n    match o {\n        Option::Some(v) => str(v),\n        Option::None => \"none\",\n    }\n}\n\nfn main() {\n    println(\"{}\", show(quarter(20)))\n    println(\"{}\", show(quarter(10)))\n}\n",
         "fn half(n: Int) -> Option<Int> {\n    if n % 2 == 0 {\n        Option::Some(n / 2)\n    } else {\n        Option::None\n    }\n}\n\nfn quarter(n: Int) -> Option<Int> {\n    let h = half(n)?\n    half(h)\n}\n\nfn show(o: Option<Int>) -> String {\n    match o {\n        Option::Some(v) => str(v),\n        Option::None => \"none\",\n    }\n}\n\nfn main() {\n    println(\"{}\", show(quarter(20)))\n    println(\"{}\", show(quarter(10)))\n}\n",
         "5\nnone", false},
        {"tests",
         "Lesson 10: 写测试",
         "`test \"名称\" { assert(条件) }` 定义一个测试；`hydrogen test file.hydro` 运行它们。\n目标：修正 `square`，让 `hydrogen test` 全部通过。",
         "fn square(n: Int) -> Int {\n    n * n\n}\n\ntest \"square\" {\n    assert(square(4) == 15)\n}\n\nfn main() {\n    println(\"{}\", square(4))\n}\n",
         "fn square(n: Int) -> Int {\n    n * n\n}\n\ntest \"square\" {\n    assert(square(4) == 16)\n}\n\nfn main() {\n    println(\"{}\", square(4))\n}\n",
         "all tests pass", true},
    };
    return lessons;
}

int runCapture(const std::string& self, const std::vector<std::string>& args,
               std::string& outText, std::string& errText) {
    host::CaptureResult r = host::captureProcess(self, args, outText, errText, 0);
    if (r.spawnFailed) {
        errText += r.error + "\n";
        return 127;
    }
    return r.exitCode;
}

std::string currentExePath() {
    return host::selfExePath();
}

int cmdTour(const std::vector<std::string>& args) {
    bool list = false;
    bool selfTest = false;
    int startLesson = 1;
    fs::path dir = fs::current_path() / "hydrogen-tour";
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (a == "--list" || a == "-l") {
            list = true;
        } else if (a == "--self-test") {
            selfTest = true;
        } else if (a == "--lesson" || a == "-n") {
            if (i + 1 >= args.size()) {
                std::cerr << "hydrogen: --lesson requires a number\n";
                return 2;
            }
            try {
                startLesson = std::stoi(args[++i]);
            } catch (...) {
                std::cerr << "hydrogen: invalid --lesson value\n";
                return 2;
            }
        } else if (a == "--dir") {
            if (i + 1 >= args.size()) {
                std::cerr << "hydrogen: --dir requires a path\n";
                return 2;
            }
            dir = args[++i];
        } else if (a == "--help" || a == "-h") {
            if (diagnosticLanguage() == "zh-CN") {
                std::cout << "用法：hydrogen tour [--list] [--lesson N] [--dir DIR] [--self-test]\n"
                          << "交互式课程：编辑生成的 .hydro 文件并按回车检查；输入 's' 跳过、'q' 退出。\n"
                          << "--list 显示课程列表；--self-test 验证全部内置参考解。\n";
            } else {
                std::cout << "Usage: hydrogen tour [--list] [--lesson N] [--dir DIR] [--self-test]\n"
                          << "Interactive lessons: edit the generated .hydro file, press Enter to check,\n"
                          << "type 's' to skip and 'q' to quit. --list shows the lesson list;\n"
                          << "--self-test verifies every built-in reference solution.\n";
            }
            return 0;
        } else {
            std::cerr << "hydrogen: unknown tour option '" << a << "'\n";
            return 2;
        }
    }
    const auto& lessons = tourLessons();
    if (list) {
        for (size_t i = 0; i < lessons.size(); ++i) {
            std::cout << (i + 1) << ". " << lessons[i].title << "  [" << lessons[i].id << "]\n";
        }
        return 0;
    }
    std::string self = currentExePath();
    if (self.empty()) {
        std::cerr << "hydrogen: cannot locate own executable for tour\n";
        return 1;
    }
    if (selfTest) {
        std::error_code ec;
        fs::path tmp = host::tempDirectory();
        fs::path tdir = tmp / ("hydrogen-tour-selftest-" +
                               std::to_string((long long)host::processId()));
        fs::create_directories(tdir, ec);
        int failed = 0;
        for (size_t i = 0; i < lessons.size(); ++i) {
            const auto& L = lessons[i];
            fs::path f = tdir / ("lesson-" + std::to_string(i + 1) + "-" + L.id + ".hydro");
            writeTextFile(f, L.solution);
            std::string out, err;
            int rc;
            if (L.testMode) {
                rc = runCapture(self, {"test", f.string()}, out, err);
                bool ok = rc == 0 && out.find("all test files passed") != std::string::npos;
                std::cout << (ok ? "PASS" : "FAIL") << "  lesson " << (i + 1) << " " << L.id
                          << (ok ? "" : "  rc=" + std::to_string(rc) + "\n" + out + err) << "\n";
                if (!ok) ++failed;
            } else {
                rc = runCapture(self, {"run", f.string()}, out, err);
                std::string got = out;
                while (!got.empty() && (got.back() == '\n' || got.back() == '\r')) got.pop_back();
                std::string want = L.expected;
                bool ok = rc == 0 && got == want;
                std::cout << (ok ? "PASS" : "FAIL") << "  lesson " << (i + 1) << " " << L.id
                          << (ok ? "" : "  rc=" + std::to_string(rc) + " got=[" + got + "] want=[" +
                                         want + "]\n" + err)
                          << "\n";
                if (!ok) ++failed;
            }
        }
        fs::remove_all(tdir, ec);
        if (failed) {
            std::cerr << failed << " lesson(s) failed self-test\n";
            return 1;
        }
        std::cout << "all " << lessons.size() << " lessons passed self-test\n";
        return 0;
    }
    if (startLesson < 1 || startLesson > (int)lessons.size()) {
        std::cerr << "hydrogen: --lesson must be between 1 and " << lessons.size() << "\n";
        return 2;
    }
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::cout << "Hydrogen tour - lessons in " << fs::absolute(dir).string() << "\n"
              << "Edit the file in your editor, save it, then press Enter here to check.\n"
              << "Commands: Enter = check, s = skip lesson, q = quit.\n\n";
    for (int idx = startLesson - 1; idx < (int)lessons.size(); ++idx) {
        const auto& L = lessons[idx];
        std::string filename = "lesson-" + std::to_string(idx + 1) + "-" + L.id + ".hydro";
        fs::path file = dir / filename;
        if (!fs::exists(file, ec)) writeTextFile(file, L.starter);
        std::cout << "============================================================\n"
                  << L.title << "\n"
                  << "File: " << file.string() << "\n\n"
                  << L.prompt << "\n"
                  << "------------------------------------------------------------\n";
        bool passed = false;
        while (!passed) {
            std::cout << "Press Enter to check (s = skip, q = quit): " << std::flush;
            std::string line;
            if (!std::getline(std::cin, line)) {
                std::cout << "\n";
                return 0;
            }
            std::string cmd = line;
            // Windows consoles deliver CRLF even with stdin in binary mode;
            // strip the CR so q/s/Enter work interactively on Windows too.
            if (!cmd.empty() && cmd.back() == '\r') cmd.pop_back();
            if (cmd == "q" || cmd == "quit") {
                std::cout << "bye - progress is saved in " << fs::absolute(dir).string() << "\n";
                return 0;
            }
            if (cmd == "s" || cmd == "skip") {
                std::cout << "skipped " << L.title << "\n\n";
                passed = true;
                break;
            }
            std::string out, err;
            if (L.testMode) {
                int rc = runCapture(self, {"test", file.string()}, out, err);
                bool ok = rc == 0 && out.find("all test files passed") != std::string::npos;
                if (ok) {
                    std::cout << "PASS! " << L.title << "\n\n";
                    passed = true;
                } else {
                    std::cout << "Not yet (exit " << rc << ").\n";
                    if (!out.empty()) std::cout << out;
                    if (!err.empty()) std::cout << err;
                }
            } else {
                int rc = runCapture(self, {"run", file.string()}, out, err);
                std::string got = out;
                while (!got.empty() && (got.back() == '\n' || got.back() == '\r')) got.pop_back();
                if (rc == 0 && got == L.expected) {
                    std::cout << "PASS! " << L.title << "\n\n";
                    passed = true;
                } else {
                    std::cout << "Not yet (exit " << rc << ").\n";
                    if (!err.empty()) std::cout << err;
                    std::cout << "Expected output:\n  " << L.expected << "\n";
                    std::cout << "Actual output:\n  " << got << "\n";
                }
            }
        }
    }
    std::cout << "Congratulations! You finished the Hydrogen tour.\n"
              << "Next: read docs/learn/README.md, run `hydrogen new --template cli myapp`,\n"
              << "or explore examples/ and `hydrogen explain --list`.\n";
    return 0;
}

int cmdExplain(const std::vector<std::string>& args) {
    bool list = false;
    bool json = false;
    std::vector<std::string> topics;
    for (const auto& a : args) {
        if (a == "--list" || a == "-l") list = true;
        else if (a == "--json") json = true;
        else if (a == "--help" || a == "-h") {
            if (diagnosticLanguage() == "zh-CN") {
                std::cout << "用法：hydrogen explain [--list] [--json] <code|topic>\n"
                          << "  <code>   诊断码，例如 H0200\n"
                          << "  <topic>  概念主题，例如 mutability、strings、memory、ffi、gui、settings\n";
            } else {
                std::cout << "Usage: hydrogen explain [--list] [--json] <code|topic>\n"
                          << "  <code>   diagnostic code such as H0200\n"
                          << "  <topic>  concept such as mutability, strings, memory, ffi, gui\n";
            }
            return 0;
        } else if (!a.empty() && a[0] == '-') {
            std::cerr << "hydrogen: unknown explain option '" << a << "'\n";
            return 2;
        } else {
            topics.push_back(a);
        }
    }
    if (list) {
        if (json) {
            std::cout << "{\"codes\":[";
            const auto& codes = explainCodeEntries();
            for (size_t i = 0; i < codes.size(); ++i) {
                if (i) std::cout << ",";
                std::cout << "{\"code\":\"" << codes[i].code << "\",\"title\":\""
                          << jsonEscape(codes[i].title) << "\"}";
            }
            std::cout << "],\"topics\":[";
            const auto& ts = explainTopicEntries();
            for (size_t i = 0; i < ts.size(); ++i) {
                if (i) std::cout << ",";
                std::cout << "\"" << ts[i].name << "\"";
            }
            std::cout << "]}\n";
        } else {
            const bool zh = diagnosticLanguage() == "zh-CN";
            std::cout << (zh ? "诊断码：\n" : "Diagnostic codes:\n");
            for (const auto& e : explainCodeEntries()) {
                std::cout << "  " << e.code << "  " << e.title << "\n";
            }
            std::cout << (zh ? "\n主题：\n  " : "\nTopics:\n  ");
            const auto& ts = explainTopicEntries();
            for (size_t i = 0; i < ts.size(); ++i) {
                if (i) std::cout << ", ";
                std::cout << ts[i].name;
            }
            std::cout << (zh ? "\n\n使用 `hydrogen explain <code|topic>` 查看详情。\n"
                             : "\n\nUse `hydrogen explain <code|topic>` for details.\n");
        }
        return 0;
    }
    if (topics.empty()) {
        if (diagnosticLanguage() == "zh-CN") {
            std::cout << "用法：hydrogen explain [--list] [--json] <code|topic>\n";
            std::cout << "示例：hydrogen explain H0200 | hydrogen explain mutability\n";
            std::cout << "运行 `hydrogen explain --list` 查看全部诊断码和主题。\n";
        } else {
            std::cout << "Usage: hydrogen explain [--list] [--json] <code|topic>\n";
            std::cout << "Examples: hydrogen explain H0200 | hydrogen explain mutability\n";
            std::cout << "Run `hydrogen explain --list` to see all codes and topics.\n";
        }
        return 0;
    }
    for (const auto& q : topics) {
        if (const ExplainCodeEntry* c = findExplainCode(q)) {
            if (json) {
                std::cout << "{\"code\":\"" << c->code << "\",\"title\":\"" << jsonEscape(c->title)
                          << "\",\"text\":\"" << jsonEscape(c->text) << "\"}\n";
            } else {
                std::cout << c->code << " - " << c->title << "\n\n" << c->text << "\n";
            }
        } else if (const ExplainTopicEntry* t = findExplainTopic(q)) {
            if (json) {
                std::cout << "{\"topic\":\"" << t->name << "\",\"text\":\"" << jsonEscape(t->text)
                          << "\"}\n";
            } else {
                std::cout << t->text << "\n";
            }
        } else {
            std::cerr << "hydrogen: unknown code or topic '" << q
                      << "' (run `hydrogen explain --list`)\n";
            return 1;
        }
    }
    return 0;
}

int cmdDoc(const std::vector<std::string>& args) {
    std::string format = "markdown";
    std::string outFile;
    std::vector<std::string> paths;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (a == "--format" || a == "-f") {
            if (i + 1 >= args.size()) {
                std::cerr << "hydrogen: --format requires markdown|json\n";
                return 2;
            }
            format = args[++i];
        } else if (a.rfind("--format=", 0) == 0) {
            format = a.substr(9);
        } else if (a == "--out" || a == "-o") {
            if (i + 1 >= args.size()) {
                std::cerr << "hydrogen: --out requires a path\n";
                return 2;
            }
            outFile = args[++i];
        } else if (a == "--help" || a == "-h") {
            if (diagnosticLanguage() == "zh-CN") {
                std::cout << "用法：hydrogen doc [--format markdown|json] [--out FILE] [file.hydro|dir ...]\n"
                          << "从 /// 文档注释和声明生成文档。\n"
                          << "未指定路径时，扫描当前项目（hydrogen.toml）或目录。\n";
            } else {
                std::cout << "Usage: hydrogen doc [--format markdown|json] [--out FILE] [file.hydro|dir ...]\n"
                          << "Generates documentation from /// doc comments and declarations.\n"
                          << "With no paths, scans the current project (hydrogen.toml) or directory.\n";
            }
            return 0;
        } else if (!a.empty() && a[0] == '-') {
            std::cerr << "hydrogen: unknown doc option '" << a << "'\n";
            return 2;
        } else {
            paths.push_back(a);
        }
    }
    if (format != "markdown" && format != "json") {
        std::cerr << "hydrogen: unknown doc format '" << format << "' (expected markdown or json)\n";
        return 2;
    }
    std::vector<fs::path> roots;
    std::string displayBase;
    if (paths.empty()) {
        auto mp = findManifestUpward(fs::current_path());
        if (mp) {
            roots.push_back(mp->parent_path());
            displayBase = mp->parent_path().string();
        } else {
            roots.push_back(fs::current_path());
            displayBase = fs::current_path().string();
        }
    } else {
        for (const auto& p : paths) roots.push_back(fs::path(p));
        displayBase = fs::current_path().string();
    }
    std::vector<fs::path> files;
    for (auto& r : roots) collectHyFiles(r, files);
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    if (files.empty()) {
        std::cerr << "hydrogen: no .hydro files found\n";
        return 1;
    }
    std::vector<std::string> fileStrs;
    for (auto& f : files) fileStrs.push_back(f.string());
    auto syms = docgen::scanFiles(fileStrs, displayBase);
    std::string rendered = format == "json" ? docgen::renderJson(syms) : docgen::renderMarkdown(syms);
    if (!outFile.empty()) {
        try {
            writeTextFile(outFile, rendered);
        } catch (const std::exception& e) {
            std::cerr << "hydrogen: cannot write " << outFile << ": " << e.what() << "\n";
            return 1;
        }
        std::cout << "wrote " << syms.size() << " symbol(s) to " << outFile << "\n";
    } else {
        std::cout << rendered;
    }
    return 0;
}

int cmdConfig(const std::vector<std::string>& args) {
    auto usage = [&]() {
        if (diagnosticLanguage() == "zh-CN") {
            std::cout << "用法：hydrogen config [list|get KEY|set KEY VALUE|unset KEY|path]\n"
                      << "设置项：\n"
                      << "  lang            en | zh-CN          诊断显示语言\n"
                      << "  color           auto | always | never   人类可读诊断的 ANSI 颜色\n"
                      << "  default-target  auto | aarch64-linux | x86_64-linux | x86_64-windows\n"
                      << "  message-format  human | json        默认诊断输出格式\n"
                      << "\n优先级：--flag > HYDROGEN_* 环境变量 > hydrogen.toml [compiler] > 全局配置 > 默认值\n"
                      << "全局配置文件：" << globalConfigPath().string() << "\n"
                      << "  （可用 HYDROGEN_CONFIG 覆盖路径；项目覆盖写在 hydrogen.toml [compiler]）\n";
            return;
        }
        std::cout << "Usage: hydrogen config [list|get KEY|set KEY VALUE|unset KEY|path]\n"
                  << "Settings:\n"
                  << "  lang            en | zh-CN          diagnostic display language\n"
                  << "  color           auto | always | never   ANSI colors in human diagnostics\n"
                  << "  default-target  auto | aarch64-linux | x86_64-linux | x86_64-windows\n"
                  << "  message-format  human | json        default diagnostic output format\n"
                  << "\nPriority: --flag > HYDROGEN_* env > hydrogen.toml [compiler] > global config > defaults\n"
                  << "Global config file: " << globalConfigPath().string() << "\n"
                  << "  (override path with HYDROGEN_CONFIG; project overrides live in hydrogen.toml [compiler])\n";
    };
    if (args.empty() || args[0] == "list") {
        if (args.size() > 1) {
            std::cerr << "hydrogen: config list takes no arguments\n";
            return 2;
        }
        for (const auto& row : effectiveSettingList()) {
            std::cout << row.key << " = " << row.value << "    # " << row.source << "\n";
        }
        std::cout << "config: " << globalConfigPath().string() << "\n";
        auto mp = findManifestUpward(fs::current_path());
        std::cout << "project: " << (mp ? mp->string() : "(none)") << "\n";
        return 0;
    }
    if (args[0] == "--help" || args[0] == "-h") {
        usage();
        return 0;
    }
    if (args[0] == "path") {
        if (args.size() > 1) {
            std::cerr << "hydrogen: config path takes no arguments\n";
            return 2;
        }
        std::cout << globalConfigPath().string() << "\n";
        return 0;
    }
    if (args[0] == "get") {
        if (args.size() != 2) {
            std::cerr << "hydrogen: config get requires exactly one setting key\n";
            return 2;
        }
        std::string key;
        if (!canonicalSettingKey(args[1], key)) {
            std::cerr << "hydrogen: unknown setting '" << args[1]
                      << "' (expected lang, color, default-target, or message-format)\n";
            return 2;
        }
        std::cout << effectiveSettingValue(key) << "\n";
        return 0;
    }
    if (args[0] == "set") {
        if (args.size() != 3) {
            std::cerr << "hydrogen: config set requires KEY VALUE\n";
            return 2;
        }
        std::string key;
        if (!canonicalSettingKey(args[1], key)) {
            std::cerr << "hydrogen: unknown setting '" << args[1]
                      << "' (expected lang, color, default-target, or message-format)\n";
            return 2;
        }
        std::string normalized, err;
        if (!normalizeSettingValue(key, args[2], normalized, err)) {
            std::cerr << "hydrogen: " << err << "\n";
            return 2;
        }
        CompilerSettings global;
        if (!loadGlobalSettings(global, err)) {
            std::cerr << "hydrogen: " << err << "\n";
            return 1;
        }
        if (!applySetting(global, key, normalized, err)) {
            std::cerr << "hydrogen: " << err << "\n";
            return 2;
        }
        if (!saveGlobalSettings(global, err)) {
            std::cerr << "hydrogen: " << err << "\n";
            return 1;
        }
        std::cout << "set " << key << " = " << normalized << "\n";
        return 0;
    }
    if (args[0] == "unset") {
        if (args.size() != 2) {
            std::cerr << "hydrogen: config unset requires exactly one setting key\n";
            return 2;
        }
        std::string key;
        if (!canonicalSettingKey(args[1], key)) {
            std::cerr << "hydrogen: unknown setting '" << args[1]
                      << "' (expected lang, color, default-target, or message-format)\n";
            return 2;
        }
        CompilerSettings global;
        std::string err;
        if (!loadGlobalSettings(global, err)) {
            std::cerr << "hydrogen: " << err << "\n";
            return 1;
        }
        clearSetting(global, key);
        if (!saveGlobalSettings(global, err)) {
            std::cerr << "hydrogen: " << err << "\n";
            return 1;
        }
        std::cout << "unset " << key << "\n";
        return 0;
    }
    std::cerr << "hydrogen: unknown config option '" << args[0] << "'\n";
    usage();
    return 2;
}

int cmdDoctor(const std::vector<std::string>& args) {
    for (const auto& a : args) {
        if (a == "--help" || a == "-h") {
            if (diagnosticLanguage() == "zh-CN") {
                std::cout << "用法：hydrogen doctor\n"
                          << "检查编译器环境：宿主平台、默认目标、项目检测、PATH 与外部工具（gcc/qemu/git）。\n";
            } else {
                std::cout << "Usage: hydrogen doctor\n"
                          << "Checks the compiler environment: host platform, default target,\n"
                          << "project detection, PATH, and external tools (gcc/qemu/git).\n";
            }
            return 0;
        }
        std::cerr << "hydrogen: unknown doctor option '" << a << "'\n";
        return 2;
    }
    std::cout << "Hydrogen doctor\n";
    std::cout << "  version: 1.6.1\n";
#if defined(__aarch64__)
    const char* hostArch = "aarch64";
#elif defined(__x86_64__)
    const char* hostArch = "x86_64";
#else
    const char* hostArch = "unknown";
#endif
#if defined(_WIN32)
    const char* hostOs = "windows";
#elif defined(__linux__)
    const char* hostOs = "linux";
#else
    const char* hostOs = "unknown";
#endif
    std::cout << "  host: " << hostOs << "-" << hostArch << "\n";
    TargetValue hostTarget = resolveTarget(kTargetAuto);
    TargetValue configuredTarget = resolveTarget(parseTargetValue(effectiveSettingValue("default-target")));
    std::cout << "  default target: " << targetName(configuredTarget) << "\n";
    std::cout << "  supported targets: aarch64-linux, x86_64-linux, x86_64-windows"
              << (host::kWindows ? " (this host can run x86_64-windows; ELF targets build only)"
                                 : "")
              << "\n";
    if (configuredTarget != hostTarget) {
        std::cout << "  host target: " << targetName(hostTarget)
                  << " (configured default via default-target setting)\n";
    }
    std::cout << "  settings:\n";
    for (const auto& row : effectiveSettingList()) {
        std::cout << "    " << row.key << " = " << row.value << "    # " << row.source << "\n";
    }
    std::cout << "  config file: " << globalConfigPath().string() << "\n";

    // Project detection
    auto mp = findManifestUpward(fs::current_path());
    if (mp) {
        std::cout << "  project: " << mp->string() << " (hydrogen.toml found)\n";
    } else {
        std::cout << "  project: none in current directory or parents (run `hydrogen new` or `hydrogen init`)\n";
    }

    // PATH check for hydrogen
    bool inPath = false;
    std::string selfPath = currentExePath();
    if (selfPath.empty()) selfPath = "(unknown)";
    {
        const char* p = std::getenv("PATH");
        if (p) {
            std::string selfCanon;
            {
                std::error_code ec;
                selfCanon = fs::weakly_canonical(fs::path(selfPath), ec).string();
                if (ec) selfCanon = selfPath;
            }
            for (const std::string& dir : host::splitPathList(p)) {
                std::vector<fs::path> candidates;
                if (host::kWindows) {
                    candidates.push_back(fs::path(dir) / "hydrogen.exe");
                    candidates.push_back(fs::path(dir) / "hydrogen");
                } else {
                    candidates.push_back(fs::path(dir) / "hydrogen");
                }
                for (const auto& cand : candidates) {
                    std::error_code ec2;
                    if (!fs::exists(cand, ec2)) continue;
                    std::error_code ec3;
                    auto c = fs::weakly_canonical(cand, ec3);
                    std::error_code ec4;
                    if (!ec3 && (c.string() == selfCanon || fs::equivalent(cand, fs::path(selfPath), ec4))) {
                        inPath = true;
                        break;
                    }
                }
                if (inPath) break;
            }
        }
    }
    std::cout << "  compiler path: " << selfPath << "\n";
    std::cout << "  hydrogen in PATH: " << (inPath ? "yes" : "no (add the directory above to PATH)") << "\n";

    // External tools
    auto toolExists = [](const std::string& name) -> bool {
        const char* p = std::getenv("PATH");
        if (!p) return false;
        for (const std::string& dir : host::splitPathList(p)) {
            if (dir.empty()) continue;
            std::vector<std::string> names{name};
            if (host::kWindows) names.push_back(name + ".exe");
            for (const auto& n : names) {
                std::error_code ec;
                if (fs::exists(fs::path(dir) / n, ec)) return true;
            }
        }
        return false;
    };
    std::cout << "  gcc: " << (toolExists("gcc") ? "found (needed only for FFI/--include builds)" : "not found (optional; FFI builds may need it)")
              << "\n";
    std::cout << "  git: " << (toolExists("git") ? "found" : "not found (optional; git dependencies)") << "\n";
    const char* qemu = std::getenv("HYDROGEN_QEMU");
    std::cout << "  HYDROGEN_QEMU: "
              << (qemu && *qemu ? qemu
                                : (host::kWindows ? "(not used on Windows hosts)"
                                                  : "(not set; only needed to run x86_64-linux binaries on ARM64 hosts)"))
              << "\n";
    std::cout << "\nNext steps:\n"
              << "  hydrogen tour            interactive lessons\n"
              << "  hydrogen new --template cli myapp\n"
              << "  hydrogen explain --list  diagnostics and topics\n"
              << "  hydrogen doc --format markdown\n";
    return 0;
}


}  // namespace

int main(int argc, char** argv) {
    host::initStdio();
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);

    // Global settings overrides accepted anywhere before a literal "--":
    // --lang <en|zh-CN>, --color <auto|always|never>,
    // --default-target <auto|aarch64-linux|x86_64-linux|x86_64-windows>.
    std::vector<std::string> cleaned;
    CompilerSettings cliSettings;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (a == "--") {
            for (; i < args.size(); ++i) cleaned.push_back(args[i]);
            break;
        }
        std::string key;
        std::string value;
        if (a == "--lang" || a == "--color" || a == "--default-target") {
            key = a.substr(2);
            if (i + 1 >= args.size()) {
                std::cerr << "hydrogen: " << a << " requires a value\n";
                return 2;
            }
            value = args[++i];
        } else if (a.rfind("--lang=", 0) == 0) {
            key = "lang";
            value = a.substr(7);
        } else if (a.rfind("--color=", 0) == 0) {
            key = "color";
            value = a.substr(8);
        } else if (a.rfind("--default-target=", 0) == 0) {
            key = "default-target";
            value = a.substr(17);
        }
        if (!key.empty()) {
            std::string err;
            if (!applySetting(cliSettings, key, value, err)) {
                std::cerr << "hydrogen: " << err << "\n";
                return 2;
            }
            continue;
        }
        cleaned.push_back(a);
    }
    args.swap(cleaned);
    if (args.empty()) {
        printUsage(std::cout);
        return 0;
    }

    // Resolve compiler settings: CLI > environment > project > global > defaults.
    try {
        CompilerSettings globalSettings;
        std::string err;
        if (!loadGlobalSettings(globalSettings, err)) {
            std::cerr << "hydrogen: " << err << "\n";
            return 1;
        }
        CompilerSettings projectSettings;
        // Best-effort project settings from the nearest hydrogen.toml. Commands
        // that actually use the project still validate/report manifest errors.
        try {
            auto mp = findManifestUpward(fs::current_path());
            if (mp) projectSettings = loadManifest(*mp).compiler;
        } catch (...) {
        }
        std::string envErr;
        CompilerSettings envSettings = loadEnvSettings(envErr);
        if (!envErr.empty()) {
            std::cerr << "hydrogen: " << envErr << "\n";
            return 2;
        }
        setGlobalSettings(globalSettings);
        setProjectSettings(projectSettings);
        setEnvSettings(envSettings);
        setCliSettings(cliSettings);
        applyEffectiveSettings();
    } catch (const std::exception& e) {
        std::cerr << "hydrogen: " << e.what() << "\n";
        return 1;
    }

    const std::string cmd = args[0];
    try {
        if (cmd == "help" || cmd == "--help" || cmd == "-h") {
            printUsage(std::cout);
            return 0;
        }
        if (cmd == "version" || cmd == "--version" || cmd == "-V") {
            std::cout << "Hydrogen (H) 1.6.1\n";
            return 0;
        }
        std::vector<std::string> rest(args.begin() + 1, args.end());
        if (cmd == "build") return cmdBuild(rest);
        if (cmd == "run") return cmdRun(rest);
        if (cmd == "check") return cmdCheck(rest);
        if (cmd == "test") return cmdTest(rest);
        if (cmd == "new") return cmdNew(rest);
        if (cmd == "init") return cmdInit(rest);
        if (cmd == "fmt") return cmdFmt(rest);
        if (cmd == "doc") return cmdDoc(rest);
        if (cmd == "explain") return cmdExplain(rest);
        if (cmd == "doctor") return cmdDoctor(rest);
        if (cmd == "config") return cmdConfig(rest);
        if (cmd == "tour") return cmdTour(rest);
        if (cmd == "mcp") return mcp::runMcpServer();
        if (cmd == "lsp") return runLspServer();
        std::cerr << "hydrogen: unknown command '" << cmd << "'\n";
        printUsage(std::cerr);
        return 2;
    } catch (const CompileError& e) {
        std::cerr << formatDiagnostic(e);
        return 1;
    } catch (const std::exception& e) {
        std::cerr << "hydrogen: error: " << localizeDiagnosticMessage(e.what()) << "\n";
        return 1;
    }
}
