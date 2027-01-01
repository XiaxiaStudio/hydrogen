#include "common.hpp"
#include "explain.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>

namespace {

std::string& diagnosticFormatStorage() {
    static std::string fmt = "human";
    return fmt;
}

bool hasSub(const std::string& s, const char* p) { return s.find(p) != std::string::npos; }
bool startsWith(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }

}  // namespace

void setDiagnosticFormat(const std::string& fmt) {
    diagnosticFormatStorage() = (fmt == "json") ? "json" : "human";
}

std::string diagnosticFormat() { return diagnosticFormatStorage(); }

std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)c);
                    out += buf;
                } else {
                    out.push_back((char)c);
                }
        }
    }
    return out;
}

static std::string shortHelpForCode(const std::string& code) {
    static const std::pair<const char*, const char*> table[] = {
        {"H0001", "check the path, import location, or hydrogen.toml entry"},
        {"H0002", "run 'hydrogen help' and check option names/targets"},
        {"H0100", "syntax error near the caret; see 'hydrogen explain H0100'"},
        {"H0101", "unexpected token/character; check delimiters and keywords near the caret"},
        {"H0102", "close the string or block-comment literal"},
        {"H0103", "a delimiter or keyword is missing before this point"},
        {"H0104", "invalid literal; see 'hydrogen explain H0104'"},
        {"H0200", "types must match exactly; use to_float()/to_int()/str() conversions"},
        {"H0201", "operator not defined for these operands; convert values first"},
        {"H0202", "argument count mismatch; check the signature or {} placeholders"},
        {"H0203", "make the error type match the function return type, or use match"},
        {"H0204", "value/type cannot be formatted or does not satisfy container requirements"},
        {"H0701", "invalid atomic ordering/sync usage; check SPEC atomics/sync rules"},
        {"H0300", "unknown name: check spelling, imports, or scope"},
        {"H0301", "no such field/method/associated item; check the type's docs"},
        {"H0302", "duplicate definition; rename or merge"},
        {"H0303", "binding is immutable: declare with 'var' or copy first"},
        {"H0304", "reserved name or statement in an invalid position"},
        {"H0400", "match is not exhaustive: add missing arms or a '_' arm"},
        {"H0401", "unreachable arm: remove it or reorder arms"},
        {"H0402", "pattern does not match the value type or has invalid bindings"},
        {"H0403", "for iterates Array/String/range/Iterator; ranges only directly in for"},
        {"H0500", "implement required trait items with matching signatures"},
        {"H0501", "trait is not object-safe for dyn Trait; use generics or change the trait"},
        {"H0502", "recursive value type: break the cycle with Box<T>"},
        {"H0503", "check generic type arguments/bounds; generic traits/aliases unsupported"},
        {"H0600", "FFI declaration/ABI issue; see 'hydrogen explain ffi'"},
        {"H0601", "attribute/hook misuse; see 'hydrogen explain H0601'"},
        {"H0700", "unsafe operation requires an unsafe block or unsafe fn"},
        {"H0800", "constant must be compile-time evaluable"},
        {"H0801", "compiler limit exceeded: split or simplify the code"},
        {"H0802", "feature not supported on this target/backend; see SPEC platform matrix"},
        {"H0900", "internal or uncategorized error; report with a minimal repro"},
        {"H0901", "cannot run this target on the current host; see 'hydrogen explain H0901'"},
    };
    for (const auto& row : table) {
        if (code == row.first) return row.second;
    }
    return "";
}

DiagnosticInfo classifyDiagnostic(const std::string& message) {
    std::string code = "H0900";
    std::string m = message;
    bool backendPrefixed = false;
    for (const char* pre : {"x64 backend: ", "native backend: "}) {
        size_t n = std::strlen(pre);
        if (m.compare(0, n, pre) == 0) {
            m = m.substr(n);
            backendPrefixed = true;
            break;
        }
    }

    // --- transport/host and IO/CLI -------------------------------------
    if (backendPrefixed && (hasSub(m, "not supported") || hasSub(m, "unsupported"))) {
        code = "H0802";
    } else if (startsWith(m, "internal error")) {
        code = "H0900";
    } else if (hasSub(m, "cannot open file") || hasSub(m, "file not found") ||
               hasSub(m, "cannot read") || hasSub(m, "cannot write") ||
               hasSub(m, "failed to read") || hasSub(m, "failed to write") ||
               hasSub(m, "cannot resolve import") || hasSub(m, "empty import path") ||
               hasSub(m, "already exists") || hasSub(m, "cannot create") ||
               hasSub(m, "no .hydro files found") || hasSub(m, "cannot open ") ||
               hasSub(m, "not found:") || hasSub(m, "failed to create")) {
        code = "H0001";
    } else if (hasSub(m, "cannot execute") || hasSub(m, "cannot run") ||
               hasSub(m, "fork failed") || hasSub(m, "failed to spawn") ||
               hasSub(m, "waitpid failed")) {
        code = "H0901";
    } else if (hasSub(m, "unknown command") || hasSub(m, "unknown option") ||
               hasSub(m, "unknown build option") || hasSub(m, "unknown run option") ||
               hasSub(m, "unknown check option") || hasSub(m, "unknown test option") ||
               hasSub(m, "unknown fmt option") || hasSub(m, "unknown new option") ||
               hasSub(m, "unknown doc option") || hasSub(m, "unknown explain option") ||
               hasSub(m, "unknown tour option") || hasSub(m, "unknown doctor option") ||
               hasSub(m, "unknown target") || hasSub(m, "unknown backend") ||
               hasSub(m, "unexpected argument") || hasSub(m, "takes no arguments") ||
               hasSub(m, "accepts at most") || hasSub(m, "requires a value") ||
               hasSub(m, "requires a header name") || hasSub(m, "requires a library name") ||
               hasSub(m, "requires a path") || hasSub(m, "requires a number") ||
               hasSub(m, "requires an input") || hasSub(m, "requires exactly one") ||
               hasSub(m, "requires markdown|json") || hasSub(m, "no input file") ||
               hasSub(m, "is no longer supported: the C++ backend")) {
        code = "H0002";
    }
    // --- feature-specific groups (before generic fallbacks) ------------
    else if (hasSub(m, "extern") || hasSub(m, "ABI") || hasSub(m, "link_name") ||
             hasSub(m, "variadic") || hasSub(m, "FFI") || hasSub(m, "calling convention") ||
             hasSub(m, "C signature") || hasSub(m, "linker")) {
        code = "H0600";
    } else if (hasSub(m, "attribute") || hasSub(m, "#[") || hasSub(m, "global allocator") ||
               hasSub(m, "panic handler") || hasSub(m, "repr")) {
        code = "H0601";
    } else if (hasSub(m, "unsafe") || hasSub(m, "raw pointer") || hasSub(m, "raw_alloc") ||
               hasSub(m, "raw_free") || hasSub(m, "volatile") || hasSub(m, "pointer arithmetic") ||
               hasSub(m, "offset_of") || hasSub(m, "dereferenc") || hasSub(m, "null pointer")) {
        code = "H0700";
    } else if (hasSub(m, "non-exhaustive")) {
        code = "H0400";
    } else if (hasSub(m, "unreachable")) {
        code = "H0401";
    } else if (hasSub(m, "or-pattern") || hasSub(m, "pattern") ||
               hasSub(m, "cannot match value of type") || hasSub(m, "does not match struct")) {
        code = "H0402";
    } else if (hasSub(m, "for loop") || hasSub(m, "range expressions are only allowed")) {
        code = "H0403";
    } else if (hasSub(m, "not object safe") || hasSub(m, "object safety") ||
               hasSub(m, "object safe")) {
        code = "H0501";
    } else if (hasSub(m, "recursive")) {
        code = "H0502";
    } else if (hasSub(m, "main() cannot be generic") || hasSub(m, "main() cannot be async") ||
               hasSub(m, "'.await' is only allowed inside async functions")) {
        code = "H0304";
    } else if (hasSub(m, "const generic parameter") &&
               (hasSub(m, "must have type") || hasSub(m, "conflicts with a function parameter"))) {
        code = hasSub(m, "must have type") ? "H0200" : "H0302";
    } else if (hasSub(m, "const generic parameters are only supported")) {
        code = "H0503";
    } else if (hasSub(m, "const generic parameters are not supported on trait impls") ||
               hasSub(m, "const generic parameters not supported on trait methods") ||
               hasSub(m, "const generic parameters on methods are not supported yet") ||
               hasSub(m, "const generic parameters are not supported on trait methods")) {
        code = "H0802";
    } else if (hasSub(m, "has const generic parameters; call it")) {
        code = "H0503";
    } else if (hasSub(m, "const argument for parameter")) {
        code = "H0800";
    } else if (hasSub(m, "generic trait") || hasSub(m, "generic type alias") ||
               hasSub(m, "generic type") || hasSub(m, "generic method") ||
               hasSub(m, "type parameter") || hasSub(m, "type argument") ||
               hasSub(m, "type arguments") || hasSub(m, "impl Trait")) {
        code = "H0503";
    } else if (hasSub(m, "does not implement trait") || hasSub(m, "trait signature") ||
               hasSub(m, "trait impl") || hasSub(m, "trait method") ||
               hasSub(m, "is missing method") || hasSub(m, "is missing associated") ||
               hasSub(m, "must take self") || hasSub(m, "impl for") ||
               hasSub(m, "already implemented for") || hasSub(m, "trait '") ||
               hasSub(m, "cannot coerce trait object") ||
               hasSub(m, "missing method") || hasSub(m, "missing associated")) {
        code = "H0500";
    } else if (hasSub(m, "unknown identifier") || hasSub(m, "unknown type") ||
               hasSub(m, "unknown trait") || hasSub(m, "unknown enum") ||
               hasSub(m, "unknown struct") || hasSub(m, "unknown field") ||
               hasSub(m, "unknown function") || hasSub(m, "unknown symbol")) {
        code = "H0300";
    } else if (hasSub(m, "no method") || hasSub(m, "has no method") ||
               hasSub(m, "no field") || hasSub(m, "has no field") ||
               hasSub(m, "missing field") || hasSub(m, "no associated") ||
               hasSub(m, "has no associated") || hasSub(m, "ambiguous associated type")) {
        code = "H0301";
    } else if (hasSub(m, "duplicate") || hasSub(m, "already defined") ||
               hasSub(m, "already implemented") || hasSub(m, "redefin") ||
               hasSub(m, "conflicts with")) {
        code = "H0302";
    } else if (hasSub(m, "is immutable") || hasSub(m, "immutable") ||
               hasSub(m, "cannot assign") || hasSub(m, "cannot mutate") ||
               hasSub(m, "is being iterated over") || hasSub(m, "cannot modify") ||
               hasSub(m, "cannot be modified") || hasSub(m, "read-only")) {
        code = "H0303";
    } else if (hasSub(m, "is reserved") || hasSub(m, "only allowed inside") ||
               hasSub(m, "return is only allowed") || hasSub(m, "cannot be used as a type") ||
               hasSub(m, "is static; call it as") || hasSub(m, "must be called")) {
        code = "H0304";
    } else if (hasSub(m, "cannot be formatted") || hasSub(m, "equality-comparable") ||
               hasSub(m, "map key type must be")) {
        code = "H0204";
    } else if (hasSub(m, "ordering") || hasSub(m, "atomic") || hasSub(m, "Condvar") ||
               hasSub(m, "Mutex") || hasSub(m, "RwLock")) {
        code = "H0701";
    } else if (hasSub(m, "if let scrutinee cannot have type Never")) {
        code = "H0304";
    } else if (hasSub(m, "compile time") || hasSub(m, "compile-time") ||
               hasSub(m, "at compile")) {
        code = "H0800";
    } else if (hasSub(m, "error type mismatch") || hasSub(m, "`?`") ||
               hasSub(m, "requires an Option or Result")) {
        code = "H0203";
    } else if (hasSub(m, "needs a type annotation") || hasSub(m, "cannot infer") ||
               hasSub(m, "type annotation")) {
        code = "H0200";
    } else if (hasSub(m, "type mismatch") &&
               (hasSub(m, "expected ") || hasSub(m, "expects ")) && hasSub(m, ", found ")) {
        code = "H0200";
    } else if (hasSub(m, ", found ") &&
               [&]() {
                   size_t p = m.find(", found ");
                   size_t q = p + 8;
                   if (q >= m.size()) return false;
                   unsigned char c = (unsigned char)m[q];
                   return std::isupper(c) || m.compare(q, 3, "fn(") == 0 ||
                          m.compare(q, 4, "dyn ") == 0 || m[q] == '_';
               }()) {
        code = "H0200";
    } else if ((hasSub(m, "expects ") || hasSub(m, "field access")) && hasSub(m, ", found ")) {
        code = "H0200";
    } else if (hasSub(m, "operator") || hasSub(m, "operands")) {
        code = "H0201";
    } else if (hasSub(m, "format string") ||
               (hasSub(m, "expects ") && hasSub(m, "argument")) ||
               hasSub(m, "wrong number of arguments") || hasSub(m, "argument(s)") ||
               hasSub(m, "takes exactly")) {
        code = "H0202";
    } else if (hasSub(m, "nesting depth") || hasSub(m, "recursion depth") ||
               hasSub(m, "too many") || hasSub(m, "too deep") || hasSub(m, "exceeds") ||
               hasSub(m, "limit")) {
        code = "H0801";
    } else if (hasSub(m, "constant") || hasSub(m, "const ")) {
        code = "H0800";
    } else if (hasSub(m, "not supported") || hasSub(m, "unsupported")) {
        code = "H0802";
    }
    // --- syntax/lexer ---------------------------------------------------
    else if (hasSub(m, "unterminated") || hasSub(m, "unclosed")) {
        code = "H0102";
    } else if (startsWith(m, "unexpected character") || startsWith(m, "unexpected") ||
               hasSub(m, "unexpected token") || hasSub(m, "unexpected end of file") ||
               hasSub(m, "unexpected end of input")) {
        code = "H0101";
    } else if (hasSub(m, "invalid integer literal") || hasSub(m, "invalid float") ||
               hasSub(m, "invalid exponent") || hasSub(m, "invalid \\u escape") ||
               hasSub(m, "invalid \\x escape") || hasSub(m, "invalid escape") ||
               hasSub(m, "invalid character literal")) {
        code = "H0104";
    } else if (startsWith(m, "expected ") || hasSub(m, "expected '") ||
               hasSub(m, "expected a ") || hasSub(m, "expected an ") ||
               hasSub(m, "missing ") || hasSub(m, "unmatched") ||
               hasSub(m, "unclosed") || hasSub(m, "unexpected ")) {
        code = "H0103";
    } else if (hasSub(m, "syntax") || hasSub(m, "parse error")) {
        code = "H0100";
    }

    DiagnosticInfo info;
    info.code = code;
    if (const ExplainCodeEntry* e = findExplainCode(code)) {
        info.title = e->title;
    }
    info.help = shortHelpForCode(code);
    return info;
}

std::string formatDiagnosticJson(const CompileError& e) {
    DiagnosticInfo info = classifyDiagnostic(e.what());
    std::string source;
    if (!e.loc.file.empty() && e.loc.line > 0) source = sourceLineAt(e.loc.file, e.loc.line);
    std::string msg = e.what();
    std::ostringstream out;
    out << "{\"severity\":\"error\",\"code\":\"" << jsonEscape(info.code) << "\",\"title\":\""
        << jsonEscape(info.title) << "\",\"message\":\"" << jsonEscape(msg) << "\",\"file\":\""
        << jsonEscape(e.loc.file) << "\",\"line\":" << std::max(0, e.loc.line)
        << ",\"column\":" << std::max(0, e.loc.col) << ",\"source\":\"" << jsonEscape(source)
        << "\",\"help\":\"" << jsonEscape(info.help) << "\"}\n";
    return out.str();
}

std::string readFileText(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open file: " + path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string sourceLineAt(const std::string& path, int line) {
    if (line <= 0) return "";
    std::ifstream in(path);
    if (!in) return "";
    std::string s;
    for (int i = 1; i <= line; ++i) {
        if (!std::getline(in, s)) return "";
    }
    if (!s.empty() && s.back() == '\r') s.pop_back();
    return s;
}

std::string formatDiagnostic(const CompileError& e) {
    if (diagnosticFormat() == "json") return formatDiagnosticJson(e);
    DiagnosticInfo info = classifyDiagnostic(e.what());
    std::ostringstream out;
    std::string msg = e.what();
    constexpr size_t kMaxMsg = 400;
    if (msg.size() > kMaxMsg) {
        // Keep diagnostics bounded even when the offending token is a huge
        // literal/identifier; the caret still points at its start.
        msg = msg.substr(0, kMaxMsg) + "... (" + std::to_string(msg.size()) + " chars)";
    }
    out << e.loc.file << ":" << e.loc.line << ":" << e.loc.col
        << ": error: [" << info.code << "] " << msg << "\n";
    std::string line = sourceLineAt(e.loc.file, e.loc.line);
    if (!line.empty()) {
        int col = std::max(1, e.loc.col);
        // Keep diagnostics bounded on pathological single-line inputs: show a
        // window around the error column instead of the whole source line.
        constexpr int kMaxShown = 240;
        if ((int)line.size() > kMaxShown) {
            int start = std::max(0, std::min(col - 1 - 90, (int)line.size() - (kMaxShown - 20)));
            if (start < 0) start = 0;
            int end = std::min((int)line.size(), start + kMaxShown - 20);
            std::string prefix = start > 0 ? "..." : "";
            std::string suffix = end < (int)line.size() ? "..." : "";
            line = prefix + line.substr((size_t)start, (size_t)(end - start)) + suffix;
            col = col - start + (int)prefix.size();
        }
        out << "  " << line << "\n  ";
        for (int i = 1; i < col; ++i) {
            if (i - 1 < (int)line.size() && line[i - 1] == '\t') out << '\t';
            else out << ' ';
        }
        out << "^\n";
    }
    if (!info.help.empty()) out << "  = help: " << info.help << "\n";
    return out.str();
}
