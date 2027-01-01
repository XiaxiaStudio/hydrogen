#pragma once

// `hydrogen doc`: scans /// doc comments and top-level declarations.
// Header-only and dependency-free (besides common.hpp) so the compiler stays a
// single binary with no data files.

#include "common.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <set>

namespace docgen {

struct Symbol {
    std::string name;
    std::string kind;       // fn | method | struct | enum | trait | const | type | test | impl | module
    std::string signature;  // header without body
    std::string doc;        // joined /// lines (raw markdown-ish text)
    std::string file;
    int line = 0;
};

inline std::string trimCopy(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}

inline bool isIdentChar(char c) {
    return std::isalnum((unsigned char)c) || c == '_';
}

inline std::string identAt(const std::string& s, size_t pos) {
    size_t start = pos;
    if (start < s.size() && (std::isalpha((unsigned char)s[start]) || s[start] == '_')) {
        size_t e = start + 1;
        while (e < s.size() && isIdentChar(s[e])) ++e;
        return s.substr(start, e - start);
    }
    return "";
}

// Rough brace counting that ignores braces inside string/char literals and // comments.
inline std::string stripForBraces(const std::string& line) {
    std::string out;
    bool inStr = false;
    char prev = 0;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (inStr) {
            if (c == '\\' && i + 1 < line.size()) {
                ++i;
                continue;
            }
            if (c == '"') inStr = false;
            continue;
        }
        if (c == '/' && i + 1 < line.size() && line[i + 1] == '/') break;
        if (c == '"') {
            inStr = true;
            prev = c;
            continue;
        }
        out.push_back(c);
        prev = c;
        (void)prev;
    }
    return out;
}

inline std::string headerBeforeBrace(const std::string& raw) {
    // Find the first '{' outside string literals; return trimmed text before it.
    bool inStr = false;
    for (size_t i = 0; i < raw.size(); ++i) {
        char c = raw[i];
        if (inStr) {
            if (c == '\\' && i + 1 < raw.size()) { ++i; continue; }
            if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') { inStr = true; continue; }
        if (c == '{') {
            std::string head = trimCopy(raw.substr(0, i));
            if (!head.empty() && head.back() == ')') {
                // keep as is
            }
            return head;
        }
        if (c == '/' && i + 1 < raw.size() && raw[i + 1] == '/') break;
    }
    return trimCopy(raw);
}

inline std::vector<Symbol> scanFile(const std::string& path, const std::string& displayPath) {
    std::vector<Symbol> out;
    std::string text;
    try {
        text = readFileText(path);
    } catch (...) {
        return out;
    }
    std::vector<std::string> lines;
    {
        size_t start = 0;
        for (size_t i = 0; i <= text.size(); ++i) {
            if (i == text.size() || text[i] == '\n') {
                std::string ln = text.substr(start, i - start);
                if (!ln.empty() && ln.back() == '\r') ln.pop_back();
                lines.push_back(ln);
                start = i + 1;
            }
        }
    }
    std::vector<std::string> pendingDoc;
    int pendingLine = 0;
    std::string moduleDoc;
    int moduleLine = 0;
    int crateBraceDepth = 0;  // total braces
    int implDepth = -1;       // brace depth at which current impl started
    std::string implLabel;

    auto flushDoc = [&]() {
        pendingDoc.clear();
        pendingLine = 0;
    };

    for (size_t li = 0; li < lines.size(); ++li) {
        const std::string& line = lines[li];
        std::string t = trimCopy(line);
        if (t.rfind("///", 0) == 0) {
            std::string rest = t.substr(3);
            if (!rest.empty() && rest[0] == ' ') rest.erase(rest.begin());
            if (pendingDoc.empty()) pendingLine = (int)li + 1;
            pendingDoc.push_back(rest);
            continue;
        }
        if (t.rfind("//!", 0) == 0) {
            std::string rest = t.substr(3);
            if (!rest.empty() && rest[0] == ' ') rest.erase(rest.begin());
            if (moduleDoc.empty()) moduleLine = (int)li + 1;
            if (!moduleDoc.empty()) moduleDoc += "\n";
            moduleDoc += rest;
            continue;
        }
        if (t.empty() || t.rfind("//", 0) == 0) {
            flushDoc();
            continue;
        }
        if (t.rfind("#[", 0) == 0) {
            // Attributes between doc comments and the item keep the pending doc.
            continue;
        }

        // Build the full declaration header (may span lines) starting here.
        std::string decl = t;
        std::string codeDecl = stripForBraces(decl);
        size_t joinLimit = li;
        bool startsItem = false;
        {
            std::string u = t;
            if (u.rfind("pub ", 0) == 0) u = trimCopy(u.substr(4));
            if (u.rfind("pub(", 0) == 0) {
                size_t p = u.find(')');
                if (p != std::string::npos) u = trimCopy(u.substr(p + 1));
            }
            auto kwAt = [&](const char* kw) {
                size_t n = strlen(kw);
                if (u.compare(0, n, kw) != 0) return false;
                return u.size() == n || std::isspace((unsigned char)u[n]) || u[n] == '<';
            };
            startsItem = kwAt("fn") || kwAt("struct") || kwAt("enum") || kwAt("trait") ||
                         kwAt("const") || kwAt("type") || kwAt("impl") || kwAt("test") ||
                         kwAt("extern") || kwAt("unsafe") || kwAt("async");
        }
        if (!startsItem) {
            flushDoc();
            std::string stripped = stripForBraces(line);
            for (char c : stripped) {
                if (c == '{') ++crateBraceDepth;
                else if (c == '}') {
                    --crateBraceDepth;
                    if (implDepth >= 0 && crateBraceDepth <= implDepth) {
                        implDepth = -1;
                        implLabel.clear();
                    }
                }
            }
            continue;
        }

        // Join continuation lines until we see '{' or ';' or a line with '}'
        // (cap to avoid runaway on malformed input).
        int parenDepth = 0;
        std::string full = t;
        auto scanChunk = [&](const std::string& chunk, bool first) {
            bool inStr = false;
            for (size_t k = 0; k < chunk.size(); ++k) {
                char c = chunk[k];
                if (inStr) {
                    if (c == '\\' && k + 1 < chunk.size()) { ++k; continue; }
                    if (c == '"') inStr = false;
                    continue;
                }
                if (c == '"') { inStr = true; continue; }
                if (!first && c == '/' && k + 1 < chunk.size() && chunk[k + 1] == '/') break;
                if (c == '(' || c == '[') ++parenDepth;
                else if (c == ')' || c == ']') --parenDepth;
            }
        };
        scanChunk(t, true);
        std::string scanAll = t;  // includes strings; only for stopping at '{'
        auto hasTerminator = [](const std::string& s) {
            bool inStr = false;
            for (size_t k = 0; k < s.size(); ++k) {
                char c = s[k];
                if (inStr) {
                    if (c == '\\' && k + 1 < s.size()) { ++k; continue; }
                    if (c == '"') inStr = false;
                    continue;
                }
                if (c == '"') { inStr = true; continue; }
                if (c == '/' && k + 1 < s.size() && s[k + 1] == '/') break;
                if (c == '{' || c == ';') return true;
            }
            return false;
        };
        // For test "name" { ... } the brace is on the same line; for fn/etc.
        // signatures we stop at the first top-level '{' or ';'.
        while (!hasTerminator(scanAll) && joinLimit + 1 < lines.size() &&
               joinLimit - li < 12 && !trimCopy(lines[joinLimit + 1]).empty() &&
               trimCopy(lines[joinLimit + 1]).rfind("///", 0) != 0) {
            ++joinLimit;
            std::string cont = trimCopy(lines[joinLimit]);
            full += " " + cont;
            scanAll += " " + cont;
        }
        // Normalise signature: header before the first '{' (outside strings).
        std::string sig = headerBeforeBrace(full);
        // If there is a ';' before '{' (e.g., extern fn), strip the ';'.
        {
            size_t semi = sig.find(';');
            if (semi != std::string::npos) sig = trimCopy(sig.substr(0, semi));
        }
        // Collapse whitespace.
        {
            std::string norm;
            bool sp = false;
            for (char c : sig) {
                if (std::isspace((unsigned char)c)) { sp = true; continue; }
                if (sp && !norm.empty()) norm.push_back(' ');
                sp = false;
                norm.push_back(c);
            }
            sig = norm;
        }

        Symbol sym;
        sym.signature = sig;
        sym.doc = [&]() {
            std::string d;
            for (size_t k = 0; k < pendingDoc.size(); ++k) {
                if (k) d += "\n";
                d += pendingDoc[k];
            }
            return d;
        }();
        sym.file = displayPath;
        sym.line = pendingDoc.empty() ? (int)li + 1 : pendingLine;

        std::string u = sig;
        if (u.rfind("pub ", 0) == 0) u = trimCopy(u.substr(4));
        auto afterKw = [&](const char* kw) -> std::string {
            size_t p = u.find(kw);
            if (p == std::string::npos) return "";
            size_t q = p + strlen(kw);
            while (q < u.size() && std::isspace((unsigned char)u[q])) ++q;
            return identAt(u, q);
        };
        auto startsKw = [&](const char* kw) {
            size_t n = strlen(kw);
            return u.compare(0, n, kw) == 0 && (u.size() == n || std::isspace((unsigned char)u[n]) || u[n] == '<');
        };
        if (u.rfind("impl", 0) == 0) {
            sym.kind = "impl";
            // label: everything after "impl" (generic params skipped crudely)
            std::string rest = trimCopy(u.substr(4));
            if (!rest.empty() && rest[0] == '<') {
                int d = 0;
                size_t p = 0;
                for (; p < rest.size(); ++p) {
                    if (rest[p] == '<') ++d;
                    else if (rest[p] == '>') { --d; if (d == 0) { ++p; break; } }
                }
                rest = trimCopy(rest.substr(p));
            }
            sym.name = rest;
            implLabel = rest;
            implDepth = crateBraceDepth;  // impl header's '{' will increment below
        } else if (startsKw("test")) {
            sym.kind = "test";
            size_t q1 = u.find('"');
            size_t q2 = q1 == std::string::npos ? std::string::npos : u.find('"', q1 + 1);
            sym.name = (q1 != std::string::npos && q2 != std::string::npos)
                           ? u.substr(q1 + 1, q2 - q1 - 1)
                           : "";
        } else if (u.rfind("fn ", 0) == 0 || u.rfind("unsafe fn ", 0) == 0 ||
                   u.rfind("async fn ", 0) == 0 || u.rfind("unsafe async fn ", 0) == 0 ||
                   u == "fn") {
            sym.name = afterKw("fn ");
            bool inImpl = implDepth >= 0 && crateBraceDepth >= implDepth && !implLabel.empty();
            sym.kind = inImpl ? "method" : "fn";
            if (inImpl) {
                // Use the type name from "Trait for Type" when present.
                std::string label = implLabel;
                size_t fp = label.rfind(" for ");
                if (fp != std::string::npos) label = trimCopy(label.substr(fp + 5));
                sym.name = label + "::" + sym.name;
            }
        } else if (startsKw("struct")) {
            sym.kind = "struct";
            sym.name = afterKw("struct ");
        } else if (startsKw("enum")) {
            sym.kind = "enum";
            sym.name = afterKw("enum ");
        } else if (startsKw("trait")) {
            sym.kind = "trait";
            sym.name = afterKw("trait ");
        } else if (startsKw("const")) {
            sym.kind = "const";
            sym.name = afterKw("const ");
        } else if (startsKw("type")) {
            sym.kind = "type";
            sym.name = afterKw("type ");
        } else if (startsKw("extern")) {
            sym.kind = "extern fn";
            sym.name = afterKw("fn ");
        } else {
            flushDoc();
            continue;
        }
        if (!sym.name.empty()) out.push_back(sym);
        flushDoc();

        // Update brace depth over all lines consumed for this declaration.
        for (size_t k = li; k <= joinLimit && k < lines.size(); ++k) {
            std::string stripped = stripForBraces(lines[k]);
            for (char c : stripped) {
                if (c == '{') {
                    ++crateBraceDepth;
                    if (implDepth == crateBraceDepth - 1 && sym.kind == "impl") {
                        // impl body opened at depth implDepth+1
                    }
                } else if (c == '}') {
                    --crateBraceDepth;
                }
            }
        }
        if (sym.kind == "impl") {
            // implDepth was set to the depth before the '{' was counted; body is
            // inside when crateBraceDepth > implDepth. Rewind for the loop:
            // set implDepth to depth at body start (before counting consumed lines).
            // Simplest: recompute by tracking from now on: the body is active when
            // crateBraceDepth >= implDepth + 1. If the impl was one-line with both
            // '{' and '}' the depth is back to implDepth -> clear.
            if (crateBraceDepth <= implDepth) {
                implDepth = -1;
                implLabel.clear();
            }
        }
        li = joinLimit;
    }
    if (!moduleDoc.empty()) {
        Symbol mod;
        mod.name = "<module>";
        mod.kind = "module";
        mod.signature = "//! " + trimCopy(displayPath);
        mod.doc = moduleDoc;
        mod.file = displayPath;
        mod.line = moduleLine;
        out.insert(out.begin(), mod);
    }
    return out;
}

inline std::vector<Symbol> scanFiles(const std::vector<std::string>& files, const std::string& displayBase) {
    std::vector<Symbol> all;
    for (const auto& f : files) {
        std::string disp = f;
        if (!displayBase.empty()) {
            std::error_code ec;
            auto rel = std::filesystem::relative(f, displayBase, ec);
            if (!ec && !rel.empty()) disp = rel.generic_string();
        }
        auto syms = scanFile(f, disp);
        all.insert(all.end(), syms.begin(), syms.end());
    }
    return all;
}

inline std::string renderMarkdown(const std::vector<Symbol>& syms) {
    std::ostringstream out;
    out << "# Hydrogen (H) API Documentation\n\n";
    out << "Generated by `hydrogen doc` from `///` doc comments. "
        << "Symbol count: " << syms.size() << ".\n\n";
    std::string currentFile;
    for (const auto& s : syms) {
        if (s.file != currentFile) {
            currentFile = s.file;
            out << "## `" << currentFile << "`\n\n";
        }
        out << "### `" << s.name << "`";
        if (!s.kind.empty()) out << " *(" << s.kind << ")*";
        out << "\n\n";
        if (!s.signature.empty()) {
            out << "```hydro\n" << s.signature << "\n```\n\n";
        }
        if (!s.doc.empty()) out << s.doc << "\n\n";
        out << "_" << s.file << ":" << s.line << "_\n\n";
    }
    if (syms.empty()) {
        out << "_No documented or declared symbols found (looked for .hydro files)._\n";
    }
    return out.str();
}

inline std::string renderJson(const std::vector<Symbol>& syms) {
    std::ostringstream out;
    out << "{\"symbols\":[";
    for (size_t i = 0; i < syms.size(); ++i) {
        const auto& s = syms[i];
        if (i) out << ",";
        out << "{\"name\":\"" << jsonEscape(s.name) << "\",\"kind\":\"" << jsonEscape(s.kind)
            << "\",\"signature\":\"" << jsonEscape(s.signature) << "\",\"doc\":\""
            << jsonEscape(s.doc) << "\",\"file\":\"" << jsonEscape(s.file) << "\",\"line\":"
            << s.line << ",\"documented\":" << (s.doc.empty() ? "false" : "true") << "}";
    }
    out << "]}\n";
    return out.str();
}

}  // namespace docgen
