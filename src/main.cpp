#include "codegen.hpp"
#include "fmt.hpp"
#include "lexer.hpp"
#include "lsp.hpp"
#include "manifest.hpp"
#include "native_codegen.hpp"
#include "native_ffi.hpp"
#include "parser.hpp"
#include "runtime_embedded.hpp"
#include "sema.hpp"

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
    bool release = false;
    bool debug = false;
    bool emit_cpp = false;
    std::string backend = "cpp";  // cpp | native | auto
    std::string output;
    std::vector<std::string> includes;
    std::vector<std::string> libs;
    std::vector<std::string> ffiAbi;          // --ffi-abi name=kind overrides (native FFI)
    std::vector<std::string> manifestFfiAbi;  // [ffi.abi] entries (lower priority than CLI)
    std::vector<fs::path> searchPaths;
    std::vector<fs::path> ffiSearchPaths;     // project root/include roots for headers + DSOs
};

struct CompileOutput {
    std::string cpp;
    Program program;
    SemaResult sema;
};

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
    if (raw.extension().empty()) raw += ".hy";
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

void loadFile(const fs::path& path, Program& prog, std::set<std::string>& loaded,
              const std::vector<fs::path>& searchPaths) {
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
    prog.files.push_back(key);

    std::vector<ImportDeclPtr> imports = local.imports;
    mergeProgram(prog, local);

    fs::path dir = canon.parent_path();
    for (auto& imp : imports) {
        fs::path target = resolveImport(imp->path, dir, searchPaths, imp->loc);
        loadFile(target, prog, loaded, searchPaths);
    }
}

CompileOutput compileToCpp(const fs::path& input, bool testMode,
                           const std::vector<fs::path>& searchPaths,
                           const std::vector<std::string>& includes) {
    Program prog;
    std::set<std::string> loaded;
    loadFile(input, prog, loaded, searchPaths);
    Sema sema(prog);
    SemaResult result = sema.run();
    Codegen cg(prog, result, includes);
    std::string cpp = cg.generate(testMode);
    CompileOutput out;
    out.cpp = std::move(cpp);
    out.program = std::move(prog);
    out.sema = std::move(result);
    return out;
}

std::vector<uint8_t> compileToNative(const fs::path& input,
                                     const std::vector<fs::path>& searchPaths,
                                     bool testMode = false,
                                     const std::vector<std::string>& includes = {},
                                     const std::vector<std::string>& libs = {},
                                     const std::vector<std::string>& ffiAbi = {},
                                     const std::vector<fs::path>& ffiSearchPaths = {}) {
    Program prog;
    std::set<std::string> loaded;
    loadFile(input, prog, loaded, searchPaths);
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
    NativeCodegen ng(prog, result, std::move(ffi));
    return ng.generate(testMode);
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

std::string compilerCommand(const fs::path& cppFile, const fs::path& includeDir,
                            const fs::path& output, const BuildOptions& opts) {
    const char* envCxx = std::getenv("CXX");
    std::string cxx = envCxx && *envCxx ? envCxx : "g++";
    std::string flags = "-std=gnu++20 -fwrapv -w -pthread";
    if (opts.release) flags += " -O3 -DNDEBUG";
    else if (opts.debug) flags += " -O0 -g";
    else flags += " -O2";
    std::ostringstream cmd;
    cmd << shellQuote(cxx) << " " << flags << " -I" << shellQuote(includeDir.string()) << " "
        << shellQuote(cppFile.string());
    for (auto& lib : opts.libs) cmd << " -l" << shellQuote(lib);
    cmd << " -o " << shellQuote(output.string());
    return cmd.str();
}

int runProcess(const fs::path& binary, const std::vector<std::string>& args, bool execReplace) {
    if (execReplace) {
        std::vector<char*> argv;
        std::string bin = binary.string();
        argv.push_back(const_cast<char*>(bin.c_str()));
        for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        std::cout.flush();
        std::cerr.flush();
        execv(binary.c_str(), argv.data());
        std::cerr << "hydrogen: cannot execute " << binary << ": " << std::strerror(errno) << "\n";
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
        std::vector<char*> argv;
        std::string bin = binary.string();
        argv.push_back(const_cast<char*>(bin.c_str()));
        for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execv(binary.c_str(), argv.data());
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

    bool wantNative = (opts.backend == "native" || opts.backend == "auto") && !opts.emit_cpp;
    if (wantNative) {
        try {
            std::vector<std::string> abi = opts.manifestFfiAbi;
            abi.insert(abi.end(), opts.ffiAbi.begin(), opts.ffiAbi.end());
            std::vector<uint8_t> image = compileToNative(input, opts.searchPaths, testMode,
                                                         opts.includes, opts.libs, abi,
                                                         opts.ffiSearchPaths);
            writeBinaryFile(bin, image);
            br.status = 0;
            return br;
        } catch (const NativeUnsupported& e) {
            if (opts.backend == "native") {
                SourceLoc loc = e.loc;
                if (loc.file.empty()) loc.file = "<native>";
                std::cerr << formatDiagnostic(CompileError{
                    loc, std::string("native backend: ") + e.what()});
                br.status = 1;
                return br;
            }
            // --backend=auto: fall through to the C++ backend.
        }
    }

    CompileOutput co = compileToCpp(input, testMode, opts.searchPaths, opts.includes);
    writeTextFile(br.buildDir / "h_runtime.hpp", kHydrogenRuntimeHeader);
    writeTextFile(br.buildDir / "program.cpp", co.cpp);

    if (opts.emit_cpp) {
        std::cout << co.cpp;
        br.status = 0;
        return br;
    }

    std::string cmd = compilerCommand(br.buildDir / "program.cpp", br.buildDir, bin, opts);
    int rc = std::system(cmd.c_str());
    if (rc != 0) {
        std::cerr << "hydrogen: C++ compiler failed\n";
        std::cerr << "  command: " << cmd << "\n";
        br.status = 1;
    } else {
        br.status = 0;
    }
    return br;
}

void printUsage(std::ostream& os) {
    os << "Hydrogen (H) 0.5.0-dev — a lightweight compiled language (pre-development)\n\n"
       << "Usage:\n"
       << "  hydrogen run [file.hy] [--release|--debug] [--backend cpp|native|auto] [--include hdr] [--link lib] [-- program-args...]\n"
       << "  hydrogen build [file.hy] [-o output] [--release|--debug] [--emit-cpp] [--backend cpp|native|auto] [--include hdr] [--link lib]\n"
       << "  hydrogen check [file.hy]\n"
       << "  hydrogen test [file.hy|dir ...] [--release|--debug] [--include hdr] [--link lib]\n"
       << "  hydrogen new <name>\n"
       << "  hydrogen init\n"
       << "  hydrogen fmt [--check] [--quiet] [file.hy|dir ...]\n"
       << "  hydrogen lsp\n"
       << "  hydrogen version\n"
       << "  hydrogen help\n\n"
       << "Backends: cpp (default, full language + stdlib, needs a C++ compiler), native\n"
       << "(self-contained AArch64 ELF + syscall-only runtime emitted directly; complete core\n"
       << "language + JSON/IO/time/exec, experimental), auto (native when supported, else cpp).\n"
       << "With no input file, build/run/check/test use the nearest hydrogen.toml.\n\n"
       << "Environment:\n"
       << "  CXX   C++ compiler used by the generated-code backend (default: g++)\n"
       << "FFI (native backend): --include <hdr> selects C headers (parsed for prototypes and ABI\n"
       << "inference), --link <lib> maps to DT_NEEDED (m/stdc++/c/... or a .so name/path; located\n"
       << "DSOs are validated and get DT_RUNPATH), --ffi-abi name=kind overrides the C return ABI\n"
       << "(s32|u32|s64|u64|f64|cstr|bool|void|raw). [ffi.abi] in hydrogen.toml works too.\n";
}

bool parseBuildFlag(const std::string& arg, BuildOptions& opts) {
    if (arg == "--release") { opts.release = true; return true; }
    if (arg == "--debug") { opts.debug = true; return true; }
    if (arg == "--emit-cpp") { opts.emit_cpp = true; return true; }
    return false;
}

bool parseSharedOption(const std::vector<std::string>& args, size_t& i, BuildOptions& opts) {
    const std::string& a = args[i];
    if (a == "--backend") {
        if (i + 1 >= args.size()) throw std::runtime_error("--backend requires a value (cpp|native|auto)");
        std::string v = args[++i];
        if (v != "cpp" && v != "native" && v != "auto") {
            throw std::runtime_error("unknown backend '" + v + "' (expected cpp, native, or auto)");
        }
        opts.backend = v;
        return true;
    }
    if (a.rfind("--backend=", 0) == 0) {
        std::string v = a.substr(10);
        if (v != "cpp" && v != "native" && v != "auto") {
            throw std::runtime_error("unknown backend '" + v + "' (expected cpp, native, or auto)");
        }
        opts.backend = v;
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
    std::optional<Project> project;
    if (input.empty()) {
        project = findProjectFromCwd();
        if (!project) {
            std::cerr << "hydrogen: build requires an input file or a hydrogen.toml project\n";
            return 2;
        }
        input = project->entryPath().string();
        applyProjectOptions(*project, opts);
        if (opts.output.empty() && !opts.emit_cpp) {
            opts.output = (project->root / "target" / project->manifest.name).string();
        }
    } else {
        project = findProjectFromCwd();
        if (project) applyProjectOptions(*project, opts);
        if (opts.output.empty() && !opts.emit_cpp) {
            opts.output = fs::path(input).stem().string();
        }
    }
    BuildResult br = buildFile(input, opts, false, "build");
    if (br.status != 0) return br.status;
    if (!opts.emit_cpp) {
        std::cout << "built " << br.binary.string() << "\n";
    }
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
            if (opts.emit_cpp) {
                std::cerr << "hydrogen: --emit-cpp is not supported with run\n";
                return 2;
            }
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
    BuildResult br = buildFile(input, opts, false, "run");
    if (br.status != 0) return br.status;
    return runProcess(br.binary, progArgs, true);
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
    loadFile(input, prog, loaded, opts.searchPaths);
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
        if (a == "--emit-cpp") {
            std::cerr << "hydrogen: --emit-cpp is not supported with test\n";
            return 2;
        }
        if (!a.empty() && a[0] == '-') {
            std::cerr << "hydrogen: unknown test option '" << a << "'\n";
            return 2;
        }
        paths.push_back(a);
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
                if (entry.is_regular_file() && entry.path().extension() == ".hy") {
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
        std::cerr << "hydrogen: no .hy test files found\n";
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
            int rc = runProcess(br.binary, {}, false);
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
        if (p.extension() == ".hy") out.push_back(p);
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
        if (it->is_regular_file(ec) && cur.extension() == ".hy") out.push_back(cur);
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
            std::cout << "Usage: hydrogen fmt [--check] [--quiet] [file.hy|dir ...]\n"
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
        std::cerr << "hydrogen: no .hy files found\n";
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
            std::cout << "Hydrogen (H) 0.5.0-dev\n";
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
