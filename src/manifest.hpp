#pragma once

#include "common.hpp"
#include "settings.hpp"

struct DepSpec {
    std::string name;
    std::string path;     // path dependency (relative to the manifest directory)
    std::string git;      // git URL
    std::string rev;      // branch/tag/commit for git deps
    std::string version;  // optional version requirement (exact, ^x.y.z, ~x.y.z, *)
};

struct Manifest {
    std::filesystem::path dir;
    std::string name;
    std::string version = "0.1.0";
    std::string entry = "src/main.hydro";
    std::vector<DepSpec> deps;
    std::vector<std::string> ffiIncludes;
    std::vector<std::string> ffiLibs;
    // `[ffi.abi] key = "kind"` entries, normalized as "key=kind" specs in
    // manifest order (sorted by key); CLI --ffi-abi is applied after these.
    std::vector<std::string> ffiAbi;
    // `[compiler]` table: lang/color/default-target/message-format settings.
    CompilerSettings compiler;
};

struct LockEntry {
    std::string name;
    std::string source;
    std::string version;
    std::string rev;
    std::string commit;
};

struct Project {
    std::filesystem::path root;
    Manifest manifest;
    std::vector<std::filesystem::path> includeRoots;
    std::vector<LockEntry> lockEntries;

    std::filesystem::path entryPath() const;
};

// Load and validate a hydrogen.toml.
Manifest loadManifest(const std::filesystem::path& manifestPath);

// Search the given directory and its parents for hydrogen.toml.
std::optional<std::filesystem::path> findManifestUpward(const std::filesystem::path& start);

// Resolve path/git dependencies, check versions, prepare include roots, and
// read/write hydrogen.lock.
Project resolveProject(const std::filesystem::path& projectDir);

// Scaffolding helpers.
void createNewProject(const std::filesystem::path& dir, const std::string& name);
void initProject(const std::filesystem::path& dir);

std::string shellQuote(const std::string& s);
