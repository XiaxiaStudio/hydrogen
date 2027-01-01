#include "manifest.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <set>
#include <sstream>

#if defined(_WIN32)
// MinGW/MSVC CRT spell the pipe helpers with a leading underscore; system()
// runs through cmd.exe.  Commands below are git invocations quoted for the
// host shell by shellQuote().
#define popen _popen
#define pclose _pclose
#endif

namespace fs = std::filesystem;

namespace {

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool startsWith(const std::string& s, const std::string& p) {
    return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}

std::string tomlEscape(const std::string& s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            case '\r': out += "\\r"; break;
            default: out += c;
        }
    }
    return out;
}

std::string stripTomlComment(const std::string& line) {
    bool inDouble = false, inSingle = false, escape = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (inDouble) {
            if (escape) escape = false;
            else if (c == '\\') escape = true;
            else if (c == '"') inDouble = false;
        } else if (inSingle) {
            if (c == '\'') inSingle = false;
        } else {
            if (c == '"') inDouble = true;
            else if (c == '\'') inSingle = true;
            else if (c == '#') return line.substr(0, i);
        }
    }
    return line;
}

struct Value {
    enum class Kind { String, Array, Table };
    Kind kind = Kind::String;
    std::string str;
    std::vector<std::string> arr;
    std::map<std::string, std::string> table;
};

struct TomlDoc {
    std::map<std::string, std::map<std::string, Value>> sections;
};

class TomlParser {
public:
    TomlParser(std::string text, std::string file)
        : text_(text), file_(std::move(file)) {}

    TomlDoc parse() {
        std::istringstream in(text_);
        std::string line;
        std::string section;
        int lineNo = 0;
        while (std::getline(in, line)) {
            ++lineNo;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::string clean = trim(stripTomlComment(line));
            if (clean.empty()) continue;
            if (clean.front() == '[') {
                if (clean.size() < 2 || clean.back() != ']' || clean[1] == '[') {
                    error(lineNo, "unsupported table header (multi-line/array-of-table TOML is not supported)");
                }
                section = trim(clean.substr(1, clean.size() - 2));
                if (section.empty()) error(lineNo, "empty table name");
                doc_.sections[section];
                continue;
            }
            size_t eq = clean.find('=');
            if (eq == std::string::npos) error(lineNo, "expected 'key = value'");
            std::string key = trim(clean.substr(0, eq));
            std::string valueText = trim(clean.substr(eq + 1));
            if (key.empty()) error(lineNo, "empty key");
            size_t pos = 0;
            Value v = parseValue(valueText, pos, lineNo);
            skipSpace(valueText, pos);
            if (pos != valueText.size()) error(lineNo, "trailing characters after value");
            doc_.sections[section][key] = std::move(v);
        }
        return doc_;
    }

private:
    std::string text_;
    std::string file_;
    TomlDoc doc_;

    [[noreturn]] void error(int line, const std::string& msg) const {
        throw CompileError(SourceLoc{file_, line, 1}, msg);
    }

    void skipSpace(const std::string& s, size_t& pos) const {
        while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) ++pos;
    }

    std::string parseString(const std::string& s, size_t& pos, int line) {
        char quote = s[pos++];
        std::string out;
        if (quote == '\'') {
            while (pos < s.size() && s[pos] != '\'') out += s[pos++];
            if (pos >= s.size()) error(line, "unterminated string");
            ++pos;
            return out;
        }
        while (pos < s.size() && s[pos] != '"') {
            char c = s[pos++];
            if (c != '\\') { out += c; continue; }
            if (pos >= s.size()) error(line, "unterminated string escape");
            char e = s[pos++];
            switch (e) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case '\\': out += '\\'; break;
                case '"': out += '"'; break;
                default: error(line, std::string("unknown string escape \\") + e);
            }
        }
        if (pos >= s.size()) error(line, "unterminated string");
        ++pos;
        return out;
    }

    std::string parseBare(const std::string& s, size_t& pos) const {
        size_t start = pos;
        while (pos < s.size() && !std::isspace(static_cast<unsigned char>(s[pos])) &&
               s[pos] != ',' && s[pos] != ']' && s[pos] != '}') {
            ++pos;
        }
        return s.substr(start, pos - start);
    }

    Value parseValue(const std::string& s, size_t& pos, int line) {
        skipSpace(s, pos);
        if (pos >= s.size()) error(line, "missing value");
        Value v;
        if (s[pos] == '"' || s[pos] == '\'') {
            v.kind = Value::Kind::String;
            v.str = parseString(s, pos, line);
            return v;
        }
        if (s[pos] == '[') {
            ++pos;
            v.kind = Value::Kind::Array;
            skipSpace(s, pos);
            if (pos < s.size() && s[pos] == ']') { ++pos; return v; }
            while (true) {
                Value item = parseValue(s, pos, line);
                if (item.kind != Value::Kind::String) error(line, "arrays may only contain strings");
                v.arr.push_back(item.str);
                skipSpace(s, pos);
                if (pos < s.size() && s[pos] == ',') { ++pos; skipSpace(s, pos); continue; }
                if (pos < s.size() && s[pos] == ']') { ++pos; break; }
                error(line, "expected ',' or ']' in array");
            }
            return v;
        }
        if (s[pos] == '{') {
            ++pos;
            v.kind = Value::Kind::Table;
            skipSpace(s, pos);
            if (pos < s.size() && s[pos] == '}') { ++pos; return v; }
            while (true) {
                skipSpace(s, pos);
                std::string key;
                if (pos < s.size() && (s[pos] == '"' || s[pos] == '\'')) key = parseString(s, pos, line);
                else key = parseBare(s, pos);
                key = trim(key);
                if (key.empty()) error(line, "expected key in inline table");
                skipSpace(s, pos);
                if (pos >= s.size() || s[pos] != '=') error(line, "expected '=' in inline table");
                ++pos;
                Value item = parseValue(s, pos, line);
                if (item.kind != Value::Kind::String) error(line, "inline table values must be strings");
                v.table[key] = item.str;
                skipSpace(s, pos);
                if (pos < s.size() && s[pos] == ',') { ++pos; continue; }
                if (pos < s.size() && s[pos] == '}') { ++pos; break; }
                error(line, "expected ',' or '}' in inline table");
            }
            return v;
        }
        v.kind = Value::Kind::String;
        v.str = parseBare(s, pos);
        if (v.str.empty()) error(line, "expected value");
        return v;
    }
};

std::string readText(const fs::path& p) {
    try {
        return readFileText(p.string());
    } catch (const std::exception& e) {
        throw CompileError(SourceLoc{p.string(), 1, 1}, e.what());
    }
}

void writeText(const fs::path& p, const std::string& content) {
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary);
    if (!out) throw CompileError(SourceLoc{p.string(), 1, 1}, "cannot write file");
    out << content;
    if (!out) throw CompileError(SourceLoc{p.string(), 1, 1}, "failed to write file");
}

std::string runCapture(const std::string& cmd) {
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) throw std::runtime_error("cannot run command: " + cmd);
    std::string out;
    char buf[4096];
    while (fgets(buf, sizeof(buf), pipe)) out += buf;
    int rc = pclose(pipe);
    if (rc != 0) throw std::runtime_error("command failed: " + cmd);
    return trim(out);
}

void runChecked(const std::string& cmd) {
    int rc = std::system(cmd.c_str());
    if (rc != 0) throw std::runtime_error("command failed: " + cmd);
}

uint64_t fnv1a(const std::string& s) {
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

std::string hexU64(uint64_t v) {
    std::ostringstream os;
    os << std::hex << v;
    return os.str();
}

std::vector<int> versionNumbers(const std::string& s) {
    std::vector<int> parts;
    std::string cur;
    for (char c : s) {
        if (c == '-' || c == '+') break;
        if (c == '.') {
            parts.push_back(cur.empty() ? 0 : std::atoi(cur.c_str()));
            cur.clear();
        } else if (std::isdigit(static_cast<unsigned char>(c))) {
            cur += c;
        } else if (!cur.empty()) {
            break;
        }
    }
    parts.push_back(cur.empty() ? 0 : std::atoi(cur.c_str()));
    while (parts.size() < 3) parts.push_back(0);
    return parts;
}

bool versionAtLeast(const std::vector<int>& have, const std::vector<int>& want) {
    for (size_t i = 0; i < 3; ++i) {
        if (have[i] != want[i]) return have[i] > want[i];
    }
    return true;
}

}  // namespace

std::string shellQuote(const std::string& s) {
#if defined(_WIN32)
    // cmd.exe: wrap in double quotes and escape embedded quotes for the
    // MSVCRT argv parser.  Paths/URLs/refs used by manifest git commands do
    // not contain cmd metacharacters outside the quotes.
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    out += "\"";
    return out;
#else
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
#endif
}

bool semverSatisfies(const std::string& have, const std::string& wantIn) {
    std::string want = trim(wantIn);
    if (want.empty() || want == "*") return true;
    if (want[0] != '^' && want[0] != '~') return have == want;
    std::vector<int> h = versionNumbers(have);
    std::vector<int> w = versionNumbers(want.substr(1));
    if (!versionAtLeast(h, w)) return false;
    if (want[0] == '^') {
        if (w[0] > 0) return h[0] == w[0];
        if (w[1] > 0) return h[0] == 0 && h[1] == w[1];
        return h[0] == 0 && h[1] == 0 && h[2] == w[2];
    }
    return h[0] == w[0] && h[1] == w[1];
}

std::filesystem::path Project::entryPath() const {
    return (root / manifest.entry).lexically_normal();
}

Manifest loadManifest(const std::filesystem::path& manifestPath) {
    std::error_code ec;
    fs::path abs = fs::absolute(manifestPath, ec).lexically_normal();
    if (!fs::exists(abs, ec)) {
        throw CompileError(SourceLoc{abs.string(), 1, 1}, "manifest not found");
    }
    TomlParser parser(readText(abs), abs.string());
    TomlDoc doc = parser.parse();
    Manifest m;
    m.dir = abs.parent_path();

    auto pit = doc.sections.find("package");
    if (pit != doc.sections.end()) {
        for (auto& [key, val] : pit->second) {
            if (val.kind != Value::Kind::String) {
                throw CompileError(SourceLoc{abs.string(), 1, 1}, "package." + key + " must be a string");
            }
            if (key == "name") m.name = val.str;
            else if (key == "version") m.version = val.str;
            else if (key == "entry") m.entry = val.str;
        }
    }
    if (m.name.empty()) m.name = m.dir.filename().string();
    if (m.name.empty()) m.name = "app";
    if (m.version.empty()) m.version = "0.1.0";
    if (m.entry.empty()) m.entry = "src/main.hydro";

    auto dit = doc.sections.find("dependencies");
    if (dit != doc.sections.end()) {
        for (auto& [name, val] : dit->second) {
            DepSpec d;
            d.name = name;
            if (val.kind == Value::Kind::String) {
                d.path = val.str;
            } else if (val.kind == Value::Kind::Table) {
                auto get = [&](const std::string& k) -> std::string {
                    auto it = val.table.find(k);
                    return it == val.table.end() ? "" : it->second;
                };
                d.path = get("path");
                d.git = get("git");
                d.rev = get("rev");
                d.version = get("version");
            } else {
                throw CompileError(SourceLoc{abs.string(), 1, 1},
                                   "dependency '" + name + "' must be a string or inline table");
            }
            if (!d.path.empty() && !d.git.empty()) {
                throw CompileError(SourceLoc{abs.string(), 1, 1},
                                   "dependency '" + name + "' cannot have both path and git");
            }
            if (d.path.empty() && d.git.empty()) {
                throw CompileError(SourceLoc{abs.string(), 1, 1},
                                   "dependency '" + name + "' needs path or git");
            }
            m.deps.push_back(std::move(d));
        }
    }

    auto fit = doc.sections.find("ffi");
    if (fit != doc.sections.end()) {
        for (auto& [key, val] : fit->second) {
            if (key != "includes" && key != "libs") continue;
            if (val.kind != Value::Kind::Array) {
                throw CompileError(SourceLoc{abs.string(), 1, 1}, "ffi." + key + " must be an array of strings");
            }
            if (key == "includes") m.ffiIncludes = val.arr;
            else m.ffiLibs = val.arr;
        }
    }
    // Optional [compiler] table: lang/color/default-target/message-format.
    auto cit = doc.sections.find("compiler");
    if (cit != doc.sections.end()) {
        for (auto& [key, val] : cit->second) {
            if (val.kind != Value::Kind::String) {
                throw CompileError(SourceLoc{abs.string(), 1, 1},
                                   "compiler." + key + " must be a string");
            }
            std::string err;
            if (!applySetting(m.compiler, key, val.str, err)) {
                throw CompileError(SourceLoc{abs.string(), 1, 1}, "hydrogen.toml [compiler] " + err);
            }
        }
    }
    // Optional [ffi.abi] table: symbol = "s32|u32|s64|u64|f64|cstr|bool|void|raw".
    // The value is validated (syntax and kind) by parseFfiAbiOverrides later;
    // here we only require strings and preserve them as name=kind specs.
    auto abit = doc.sections.find("ffi.abi");
    if (abit != doc.sections.end()) {
        for (auto& [key, val] : abit->second) {
            if (val.kind != Value::Kind::String) {
                throw CompileError(SourceLoc{abs.string(), 1, 1},
                                   "ffi.abi." + key + " must be a string");
            }
            m.ffiAbi.push_back(key + "=" + val.str);
        }
    }
    return m;
}

std::optional<std::filesystem::path> findManifestUpward(const std::filesystem::path& start) {
    std::error_code ec;
    fs::path dir = fs::absolute(start, ec).lexically_normal();
    if (!fs::is_directory(dir, ec)) dir = dir.parent_path();
    while (true) {
        if (fs::exists(dir / "hydrogen.toml", ec)) return dir / "hydrogen.toml";
        fs::path parent = dir.parent_path();
        if (parent == dir || parent.empty()) break;
        dir = parent;
    }
    return std::nullopt;
}

Project resolveProject(const std::filesystem::path& projectDir) {
    std::error_code ec;
    fs::path root = fs::weakly_canonical(fs::absolute(projectDir, ec), ec);
    if (!fs::exists(root / "hydrogen.toml", ec)) {
        throw CompileError(SourceLoc{(root / "hydrogen.toml").string(), 1, 1}, "manifest not found");
    }
    Project project;
    project.root = root;

    std::map<std::string, LockEntry> oldLock;
    fs::path lockPath = root / "hydrogen.lock";
    if (fs::exists(lockPath, ec)) {
        TomlParser parser(readText(lockPath), lockPath.string());
        TomlDoc doc = parser.parse();
        for (auto& [section, values] : doc.sections) {
            if (!startsWith(section, "package.")) continue;
            LockEntry e;
            e.name = section.substr(8);
            for (auto& [k, v] : values) {
                if (v.kind != Value::Kind::String) continue;
                if (k == "source") e.source = v.str;
                else if (k == "version") e.version = v.str;
                else if (k == "rev") e.rev = v.str;
                else if (k == "commit") e.commit = v.str;
            }
            oldLock[e.name] = e;
        }
    }

    std::set<std::string> visiting;
    std::set<std::string> resolved;
    std::set<std::string> includeRootSeen;
    std::map<std::string, LockEntry> lockMap;
    std::vector<LockEntry> lockEntries;

    std::function<void(const fs::path&, bool)> resolveDir;
    resolveDir = [&](const fs::path& dirIn, bool isRoot) {
        fs::path dir = fs::weakly_canonical(dirIn, ec);
        std::string key = dir.string();
        if (resolved.count(key)) return;
        if (visiting.count(key)) {
            throw CompileError(SourceLoc{(dir / "hydrogen.toml").string(), 1, 1},
                               "cyclic dependency involving '" + key + "'");
        }
        visiting.insert(key);
        fs::path manifestPath = dir / "hydrogen.toml";
        if (!fs::exists(manifestPath, ec)) {
            throw CompileError(SourceLoc{manifestPath.string(), 1, 1}, "dependency manifest not found");
        }
        Manifest m = loadManifest(manifestPath);
        if (isRoot) project.manifest = m;

        fs::path entryDir = (dir / m.entry).lexically_normal().parent_path();
        if (!entryDir.empty() && includeRootSeen.insert(entryDir.string()).second) {
            project.includeRoots.push_back(entryDir);
        }

        for (auto& dep : m.deps) {
            fs::path depDir;
            std::string source;
            std::string commit;
            std::string rev = dep.rev;
            if (!dep.path.empty()) {
                depDir = fs::weakly_canonical(dir / dep.path, ec);
                source = "path:" + dep.path;
                if (!fs::exists(depDir / "hydrogen.toml", ec)) {
                    throw CompileError(SourceLoc{(dir / "hydrogen.toml").string(), 1, 1},
                                       "dependency '" + dep.name + "' path has no hydrogen.toml: " +
                                           (dir / dep.path).string());
                }
            } else {
                source = "git:" + dep.git;
                if (rev.empty()) rev = "HEAD";
                std::string cacheName = dep.name + "-" + hexU64(fnv1a(dep.git + "\n" + rev));
                depDir = root / ".hydrogen" / "deps" / cacheName;
                fs::path cachedManifest = depDir / "hydrogen.toml";
                auto old = oldLock.find(dep.name);
                std::string wanted = rev;
                if (old != oldLock.end() && old->second.source == source &&
                    old->second.rev == dep.rev && !old->second.commit.empty()) {
                    wanted = old->second.commit;
                }
                if (!fs::exists(cachedManifest, ec)) {
                    fs::create_directories(depDir.parent_path(), ec);
                    if (fs::exists(depDir, ec)) fs::remove_all(depDir, ec);
                    runChecked("git clone --quiet " + shellQuote(dep.git) + " " + shellQuote(depDir.string()));
                    if (wanted != "HEAD") {
                        try {
                            runChecked("git -C " + shellQuote(depDir.string()) + " checkout --quiet " +
                                       shellQuote(wanted));
                        } catch (...) {
                            runChecked("git -C " + shellQuote(depDir.string()) +
                                       " fetch --all --tags --quiet");
                            runChecked("git -C " + shellQuote(depDir.string()) + " checkout --quiet " +
                                       shellQuote(wanted));
                        }
                    }
                } else if (wanted != "HEAD") {
                    try {
                        runChecked("git -C " + shellQuote(depDir.string()) + " checkout --quiet " +
                                   shellQuote(wanted));
                    } catch (...) {
                        runChecked("git -C " + shellQuote(depDir.string()) + " fetch --all --tags --quiet");
                        runChecked("git -C " + shellQuote(depDir.string()) + " checkout --quiet " +
                                   shellQuote(wanted));
                    }
                }
                commit = runCapture("git -C " + shellQuote(depDir.string()) + " rev-parse HEAD");
            }
            Manifest dm = loadManifest(depDir / "hydrogen.toml");
            if (!dep.version.empty() && !semverSatisfies(dm.version, dep.version)) {
                throw CompileError(SourceLoc{(dir / "hydrogen.toml").string(), 1, 1},
                                   "dependency '" + dep.name + "' version " + dm.version +
                                       " does not satisfy " + dep.version);
            }
            LockEntry le;
            le.name = dep.name;
            le.source = source;
            le.version = dm.version;
            le.rev = dep.rev;
            le.commit = commit;
            auto existing = lockMap.find(dep.name);
            if (existing != lockMap.end() && existing->second.source != le.source) {
                throw CompileError(SourceLoc{(dir / "hydrogen.toml").string(), 1, 1},
                                   "dependency name '" + dep.name + "' is used for different sources");
            }
            if (existing == lockMap.end()) {
                lockMap[dep.name] = le;
                lockEntries.push_back(le);
            }
            resolveDir(depDir, false);
        }
        visiting.erase(key);
        resolved.insert(key);
    };

    resolveDir(root, true);
    std::sort(lockEntries.begin(), lockEntries.end(),
              [](const LockEntry& a, const LockEntry& b) { return a.name < b.name; });
    project.lockEntries = lockEntries;

    std::ostringstream lock;
    lock << "# Generated by Hydrogen. Do not edit by hand.\n";
    lock << "version = 1\n";
    for (auto& e : lockEntries) {
        lock << "\n[package." << e.name << "]\n";
        lock << "source = \"" << tomlEscape(e.source) << "\"\n";
        lock << "version = \"" << tomlEscape(e.version) << "\"\n";
        if (!e.rev.empty()) lock << "rev = \"" << tomlEscape(e.rev) << "\"\n";
        if (!e.commit.empty()) lock << "commit = \"" << tomlEscape(e.commit) << "\"\n";
    }
    writeText(lockPath, lock.str());
    return project;
}

void createNewProject(const std::filesystem::path& dirIn, const std::string& nameIn) {
    std::error_code ec;
    fs::path dir = fs::absolute(dirIn, ec).lexically_normal();
    if (fs::exists(dir, ec)) {
        if (!fs::is_directory(dir, ec) || !fs::is_empty(dir, ec)) {
            throw std::runtime_error("directory already exists and is not empty: " + dir.string());
        }
    } else {
        fs::create_directories(dir, ec);
    }
    std::string name = nameIn.empty() ? dir.filename().string() : nameIn;
    if (name.empty()) name = "app";
    writeText(dir / "hydrogen.toml",
              "[package]\nname = \"" + tomlEscape(name) +
                  "\"\nversion = \"0.1.0\"\nentry = \"src/main.hydro\"\n\n[dependencies]\n\n[ffi]\n"
                  "includes = []\nlibs = []\n");
    writeText(dir / "src" / "main.hydro", "fn main() {\n    println(\"Hello from " + name + "!\")\n}\n");
    writeText(dir / "tests" / "test_blocks" / "basic.hydro",
              "fn add(a: Int, b: Int) -> Int { a + b }\n\n"
              "test \"addition\" {\n    assert(add(2, 3) == 5)\n}\n");
    writeText(dir / ".gitignore", ".hydrogen/\ntarget/\n");
}

void initProject(const std::filesystem::path& dirIn) {
    std::error_code ec;
    fs::path dir = fs::absolute(dirIn, ec).lexically_normal();
    fs::create_directories(dir, ec);
    if (fs::exists(dir / "hydrogen.toml", ec)) {
        throw std::runtime_error("hydrogen.toml already exists in " + dir.string());
    }
    std::string name = dir.filename().string();
    if (name.empty()) name = "app";
    writeText(dir / "hydrogen.toml",
              "[package]\nname = \"" + tomlEscape(name) +
                  "\"\nversion = \"0.1.0\"\nentry = \"src/main.hydro\"\n\n[dependencies]\n\n[ffi]\n"
                  "includes = []\nlibs = []\n");
    if (!fs::exists(dir / "src" / "main.hydro", ec)) {
        writeText(dir / "src" / "main.hydro", "fn main() {\n    println(\"Hello from " + name + "!\")\n}\n");
    }
    if (!fs::exists(dir / "tests" / "test_blocks" / "basic.hydro", ec)) {
        writeText(dir / "tests" / "test_blocks" / "basic.hydro",
                  "test \"smoke\" {\n    assert(1 + 1 == 2)\n}\n");
    }
}
