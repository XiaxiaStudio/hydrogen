#include "fmt.hpp"
#include "lexer.hpp"
#include "lsp.hpp"
#include "manifest.hpp"
#include "native_codegen.hpp"
#include "native_ffi.hpp"
#include "parser.hpp"
#include "sema.hpp"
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
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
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
// the host architecture (x86-64 hosts default to x86_64-linux, ARM64 hosts to
// aarch64-linux) so existing ARM64 behaviour is unchanged.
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
    return hostIsX86_64() ? kTargetX86_64 : kTargetAarch64;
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
    ::chmod(path.c_str(), 0755);
}

// Returns a human-readable reason when the resolved target cannot be run on
// this host with the current environment, or an empty string when it can.
std::string runTargetProblem(TargetValue target) {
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
    // On a cross host the binary is launched through the qemu user-mode
    // emulator named by HYDROGEN_QEMU (x86_64-linux target on an ARM64 host).
    std::string launcher;
    bool useQemu = false;
    if (target == kTargetX86_64 && !hostIsX86_64()) {
        const char* q = std::getenv("HYDROGEN_QEMU");
        launcher = q ? q : "";
        useQemu = true;
    }
    if (execReplace) {
        std::string launcherStorage = useQemu ? launcher : binary.string();
        std::string binaryStorage = binary.string();
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(launcherStorage.c_str()));
        if (useQemu) argv.push_back(const_cast<char*>(binaryStorage.c_str()));
        for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        std::cout.flush();
        std::cerr.flush();
        if (useQemu) {
            execvp(launcher.c_str(), argv.data());
            std::cerr << "hydrogen: cannot execute HYDROGEN_QEMU=" << launcher << ": "
                      << std::strerror(errno) << "\n";
        } else {
            execv(binary.c_str(), argv.data());
            std::cerr << "hydrogen: cannot execute " << binary << ": " << std::strerror(errno)
                      << "\n";
        }
        return 127;
    }
    std::cout.flush();
    std::cerr.flush();
    pid_t pid = fork();
    if (pid < 0) {
        std::cerr << "hydrogen: fork failed\n";
        return 1;
    }
    if (pid == 0) {
        std::string launcherStorage = useQemu ? launcher : binary.string();
        std::string binaryStorage = binary.string();
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(launcherStorage.c_str()));
        if (useQemu) argv.push_back(const_cast<char*>(binaryStorage.c_str()));
        for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        if (useQemu) {
            execvp(launcher.c_str(), argv.data());
        } else {
            execv(binary.c_str(), argv.data());
        }
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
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
        bin = br.buildDir / stem;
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
    os << "Hydrogen (H) 1.1.0 — a lightweight compiled language\n\n"
       << "Usage:\n"
       << "  hydrogen run [file.hydro] [--target auto|aarch64-linux|x86_64-linux|x86_64-windows] [--backend native] [-g] [--test-mode] [--include hdr] [--link lib] [-- program-args...]\n"
       << "  hydrogen build [file.hydro] [-o output] [--target auto|aarch64-linux|x86_64-linux|x86_64-windows] [--backend native] [-g] [--include hdr] [--link lib] [--test-mode]\n"
       << "  hydrogen check [file.hydro]\n"
       << "  hydrogen test [file.hydro|dir ...] [--target auto|aarch64-linux|x86_64-linux|x86_64-windows] [--backend native] [--include hdr] [--link lib]\n"
       << "  hydrogen new <name>\n"
       << "  hydrogen init\n"
       << "  hydrogen fmt [--check] [--quiet] [file.hydro|dir ...]\n"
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
       << "x86_64-linux on x86-64 build hosts and aarch64-linux otherwise; the explicit\n"
       << "values accept aarch64/arm64/aarch64-linux, x86_64/x86-64/x64/x86_64-linux, and\n"
       << "x86_64-windows/x86-64-windows/x64-windows/win64.\n"
       << "x86-64 Linux output is a static syscall-only ELF, or a dynamic ELF linked against\n"
       << "C/C++ libraries when the program declares extern \"C\" functions; when running\n"
       << "an x86-64 binary on an ARM64 host, set HYDROGEN_QEMU to a\n"
       << "qemu-x86_64-static binary (otherwise run reports an error). check/fmt are\n"
       << "target-independent and always use the syntax/sema front end.\n\n"
       << "x86_64-windows output is a PE32+ console executable importing KERNEL32 and\n"
       << "SHELL32; print/println/eprintln, panic/assert/exit, strings/arrays/format/\n"
       << "math/parse/Map/Json and args()/stdin/files/env/time/exec/threads/TLS/\n"
       << "Channel/JoinHandle work, and --test-mode builds the test-block runner\n"
       << "(worker per test; FAILED lines on stderr, summary on stdout). extern \"C\" FFI\n"
       << "loads DLLs dynamically through KERNEL32 (LoadLibraryW/GetProcAddress) with the\n"
       << "Win64 ABI; sync primitives, atomics, raw pointers and net are not supported\n"
       << "yet; `run` cannot run a PE on this host (build it and run it on Windows, e.g.\n"
       << "with tests/tools/remote_run.py).\n\n"
       << "FFI: --include <hdr> selects C headers (parsed for prototypes and ABI inference),\n"
       << "--link <lib> maps to DT_NEEDED on x86_64-linux (m/stdc++/c/... or a .so name/path;\n"
       << "located DSOs are validated and get DT_RUNPATH) and to DLL names on x86_64-windows\n"
       << "(bare name -> <name>.dll, c/m -> ucrtbase.dll, or a path ending .dll; symbols\n"
       << "resolve at startup via GetProcAddress and a missing DLL/symbol panics),\n"
       << "--ffi-abi name=kind overrides the C return ABI\n"
       << "(s32|u32|s64|u64|f64|cstr|bool|void|raw). [ffi.abi] in hydrogen.toml works too.\n";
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
    BuildOptions opts;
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
    BuildOptions opts;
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
    BuildOptions opts;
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
    BuildOptions opts;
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
    if (target == kTargetX86_64Windows) {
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

int cmdNew(const std::vector<std::string>& args) {
    if (args.size() != 1) {
        std::cerr << "hydrogen: new requires exactly one project name/path\n";
        return 2;
    }
    fs::path dir = fs::path(args[0]);
    if (!dir.is_absolute()) dir = fs::current_path() / dir;
    std::string name = dir.filename().string();
    createNewProject(dir, name);
    std::cout << "created project " << name << " in " << dir.string() << "\n";
    std::cout << "  cd " << dir.string() << " && hydrogen run\n";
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
            std::cout << "Usage: hydrogen fmt [--check] [--quiet] [file.hydro|dir ...]\n"
                      << "Formats Hydrogen source files in place; --check exits non-zero if any\n"
                      << "file would change. With no paths, formats the current project or directory.\n";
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

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
    if (args.empty()) {
        printUsage(std::cout);
        return 0;
    }
    const std::string& cmd = args[0];
    try {
        if (cmd == "help" || cmd == "--help" || cmd == "-h") {
            printUsage(std::cout);
            return 0;
        }
        if (cmd == "version" || cmd == "--version" || cmd == "-V") {
            std::cout << "Hydrogen (H) 1.1.0\n";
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
        if (cmd == "lsp") return runLspServer();
        std::cerr << "hydrogen: unknown command '" << cmd << "'\n";
        printUsage(std::cerr);
        return 2;
    } catch (const CompileError& e) {
        std::cerr << formatDiagnostic(e);
        return 1;
    } catch (const std::exception& e) {
        std::cerr << "hydrogen: error: " << e.what() << "\n";
        return 1;
    }
}
