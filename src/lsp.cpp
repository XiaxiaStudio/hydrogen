#include "lsp.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "hjson.hpp"
#include "common.hpp"
#include "fmt.hpp"
#include "lexer.hpp"
#include "manifest.hpp"
#include "parser.hpp"
#include "sema.hpp"

namespace fs = std::filesystem;
using Json = h::Json;

// ---------------------------------------------------------------------------
// JSON helpers
// ---------------------------------------------------------------------------

namespace {

Json jstr(const std::string& s) { return Json::make_string(s); }
Json jint(int64_t v) { return Json::make_int(v); }
Json jbool(bool v) { return Json::make_bool(v); }
Json jnull() { return Json::make_null(); }

Json jobj(std::initializer_list<std::pair<const std::string, Json>> items) {
    std::unordered_map<std::string, Json> m;
    for (auto& kv : items) m[kv.first] = kv.second;
    return Json::make_object(std::move(m));
}

Json jarr(std::initializer_list<Json> items) {
    return Json::make_array(std::vector<Json>(items));
}

Json jarrv(std::vector<Json> items) { return Json::make_array(std::move(items)); }

std::optional<Json> jget(const Json& j, const std::string& key) {
    auto o = j.get(key);
    if (o.is_some()) return o.unwrap();
    return std::nullopt;
}

std::string jstrOr(const Json& j, const std::string& key, const std::string& def = "") {
    auto v = jget(j, key);
    if (!v) return def;
    auto s = v->as_string();
    return s.is_some() ? s.unwrap() : def;
}

int64_t jintOr(const Json& j, const std::string& key, int64_t def = 0) {
    auto v = jget(j, key);
    if (!v) return def;
    auto n = v->as_int();
    return n.is_some() ? n.unwrap() : def;
}

// ---------------------------------------------------------------------------
// URI and path helpers
// ---------------------------------------------------------------------------

std::string percentDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            out.push_back(static_cast<char>(std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16)));
            i += 2;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::string uriToPath(const std::string& uri) {
    const std::string prefix = "file://";
    std::string p = uri;
    if (p.rfind(prefix, 0) == 0) p = p.substr(prefix.size());
    return percentDecode(p);
}

std::string pathToUri(const std::string& path) {
    std::error_code ec;
    fs::path abs = fs::weakly_canonical(fs::absolute(path, ec), ec);
    std::string p = abs.string();
    std::string out = "file://";
    for (unsigned char c : p) {
        if (c == ' ') out += "%20";
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string normalizePath(const std::string& p) {
    std::error_code ec;
    return fs::weakly_canonical(fs::absolute(p, ec), ec).string();
}

// ---------------------------------------------------------------------------
// Loading and analysis
// ---------------------------------------------------------------------------

struct Analysis {
    bool parsed = false;
    bool ok = false;
    SourceLoc errLoc;
    std::string errMsg;
    Program prog;
    SemaResult sema;
};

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
    dst.imports.insert(dst.imports.end(), std::make_move_iterator(src.imports.begin()),
                       std::make_move_iterator(src.imports.end()));
}

std::vector<fs::path> searchPathsFor(const fs::path& docPath) {
    std::vector<fs::path> out;
    auto mp = findManifestUpward(docPath.parent_path());
    if (mp) {
        fs::path root = mp->parent_path();
        out.push_back(root / "src");
        out.push_back(root);
    }
    return out;
}

fs::path resolveImportPath(const std::string& importPath, const fs::path& importerDir,
                           const std::vector<fs::path>& searchPaths) {
    fs::path raw(importPath);
    if (raw.extension().empty()) raw += ".hydro";
    std::vector<fs::path> cands;
    if (raw.is_absolute()) {
        cands.push_back(raw);
    } else {
        cands.push_back(importerDir / raw);
        for (auto& sp : searchPaths) cands.push_back(sp / raw);
        cands.push_back(fs::current_path() / raw);
        cands.push_back(fs::current_path() / "src" / raw);
    }
    std::error_code ec;
    for (auto& c : cands) {
        if (fs::exists(c, ec) && fs::is_regular_file(c, ec)) return fs::weakly_canonical(c, ec);
    }
    return {};
}

struct LoadState {
    Program prog;
    std::set<std::string> loaded;
    std::vector<fs::path> searchPaths;
};

void loadText(const fs::path& pathIn, const std::string& text, LoadState& st) {
    std::error_code ec;
    fs::path canon = fs::weakly_canonical(fs::absolute(pathIn, ec), ec);
    std::string key = canon.string();
    if (st.loaded.count(key)) return;
    st.loaded.insert(key);
    Lexer lexer(text, key);
    std::vector<Token> toks = lexer.tokenize();
    Parser parser(std::move(toks), key);
    Program local = parser.parseProgram();
    auto imports = local.imports;
    mergeProgram(st.prog, local);
    fs::path dir = canon.parent_path();
    for (auto& imp : imports) {
        fs::path target = resolveImportPath(imp->path, dir, st.searchPaths);
        if (target.empty()) {
            throw CompileError(imp->loc, "cannot resolve import '" + imp->path + "'");
        }
        std::string content;
        try {
            content = readFileText(target.string());
        } catch (const std::exception& e) {
            throw CompileError(SourceLoc{target.string(), 1, 1}, e.what());
        }
        loadText(target, content, st);
    }
}

std::shared_ptr<Analysis> analyzeDocument(const std::string& path, const std::string& text) {
    auto a = std::make_shared<Analysis>();
    try {
        LoadState st;
        st.searchPaths = searchPathsFor(path);
        loadText(fs::path(path), text, st);
        a->prog = std::move(st.prog);
        a->parsed = true;
        Sema sema(a->prog);
        a->sema = sema.run();
        a->ok = true;
    } catch (const CompileError& e) {
        a->errLoc = e.loc;
        a->errMsg = e.what();
        if (a->errLoc.file.empty()) a->errLoc.file = path;
    } catch (const std::exception& e) {
        a->errLoc = SourceLoc{path, 1, 1};
        a->errMsg = e.what();
    }
    return a;
}

// ---------------------------------------------------------------------------
// LSP range/position helpers
// ---------------------------------------------------------------------------

long long keyOf(int line, int col) {
    return (static_cast<long long>(line) << 32) | static_cast<unsigned int>(col);
}

Json makePos(int line, int character) {
    return jobj({{"line", jint(std::max(0, line))}, {"character", jint(std::max(0, character))}});
}

Json makeRange(int line, int col, int endCol) {
    return jobj({{"start", makePos(line, col)}, {"end", makePos(line, endCol)}});
}

std::string lineAt(const std::string& text, int line1) {
    size_t pos = 0;
    int line = 1;
    while (line < line1 && pos < text.size()) {
        if (text[pos] == '\n') ++line;
        ++pos;
    }
    if (line != line1) return "";
    size_t end = text.find('\n', pos);
    if (end == std::string::npos) end = text.size();
    std::string s = text.substr(pos, end - pos);
    if (!s.empty() && s.back() == '\r') s.pop_back();
    return s;
}

int lineCountOf(const std::string& text) {
    int n = 1;
    for (char c : text) {
        if (c == '\n') ++n;
    }
    return n;
}

int lastLineLength(const std::string& text) {
    size_t nl = text.rfind('\n');
    if (nl == std::string::npos) return static_cast<int>(text.size());
    return static_cast<int>(text.size() - nl - 1);
}

SourceLoc findNameLoc(const SourceLoc& kwLoc, const std::string& name, const std::string& text) {
    SourceLoc out = kwLoc;
    std::string line = lineAt(text, kwLoc.line);
    if (line.empty()) return out;
    size_t start = static_cast<size_t>(std::max(0, kwLoc.col - 1));
    size_t found = line.find(name, start);
    if (found != std::string::npos) out.col = static_cast<int>(found) + 1;
    return out;
}

// ---------------------------------------------------------------------------
// Source positions, token index and safe type views
// ---------------------------------------------------------------------------

struct SrcPos {
    int line = 1;
    int col = 1;
};

SrcPos posOf(const SourceLoc& l) { return SrcPos{l.line, l.col}; }

bool posLE(const SrcPos& a, const SrcPos& b) {
    return a.line < b.line || (a.line == b.line && a.col <= b.col);
}

bool posLT(const SrcPos& a, const SrcPos& b) {
    return a.line < b.line || (a.line == b.line && a.col < b.col);
}

// Cursor positions are treated as inclusive on the end boundary so a cursor
// sitting right after a token still belongs to the enclosing construct.
bool posInSpan(const SrcPos& p, const SrcPos& start, const SrcPos& end) {
    return !posLT(p, start) && posLE(p, end);
}

int tokenTextLen(const Token& t) {
    int len = static_cast<int>(t.text.size());
    if (t.kind == TokKind::StringLit) len += 2;
    if (t.kind == TokKind::KwTrue) len = 4;
    if (t.kind == TokKind::KwFalse) len = 5;
    if (len < 1) len = 1;
    return len;
}

struct TokenIndex {
    bool valid = false;
    std::vector<Token> toks;
    std::unordered_map<long long, int> byLoc;
    std::unordered_map<int, int> closeOf;  // open bracket token index -> close bracket index

    int size() const { return static_cast<int>(toks.size()); }
    SrcPos start(int i) const { return SrcPos{toks[i].loc.line, toks[i].loc.col}; }
    SrcPos end(int i) const {
        const Token& t = toks[i];
        return SrcPos{t.loc.line, t.loc.col + tokenTextLen(t)};
    }
    int findAt(int line, int col) const {
        auto it = byLoc.find(keyOf(line, col));
        return it == byLoc.end() ? -1 : it->second;
    }
    int findAtOrAfter(const SrcPos& p) const {
        int lo = 0;
        int hi = size();
        while (lo < hi) {
            int mid = (lo + hi) / 2;
            if (posLT(start(mid), p)) lo = mid + 1;
            else hi = mid;
        }
        return lo;
    }
    SrcPos endOfTokenAt(const SrcPos& p) const {
        int idx = findAt(p.line, p.col);
        if (idx >= 0) return end(idx);
        return p;
    }
};

TokenIndex buildTokenIndex(const std::string& text, const std::string& file) {
    TokenIndex ti;
    try {
        Lexer lexer(text, file);
        std::vector<Token> toks = lexer.tokenize();
        for (const Token& t : toks) {
            if (t.kind == TokKind::Eof || t.loc.line <= 0 || t.loc.col <= 0) continue;
            int idx = static_cast<int>(ti.toks.size());
            ti.byLoc[keyOf(t.loc.line, t.loc.col)] = idx;
            ti.toks.push_back(t);
        }
        std::vector<std::pair<TokKind, int>> stack;
        for (int i = 0; i < ti.size(); ++i) {
            TokKind k = ti.toks[i].kind;
            if (k == TokKind::LParen || k == TokKind::LBrace || k == TokKind::LBracket) {
                stack.push_back({k, i});
            } else if (k == TokKind::RParen || k == TokKind::RBrace || k == TokKind::RBracket) {
                TokKind want = k == TokKind::RParen
                                   ? TokKind::LParen
                                   : (k == TokKind::RBrace ? TokKind::LBrace : TokKind::LBracket);
                for (int s = static_cast<int>(stack.size()) - 1; s >= 0; --s) {
                    if (stack[s].first == want) {
                        ti.closeOf[stack[s].second] = i;
                        stack.resize(static_cast<size_t>(s));
                        break;
                    }
                }
            }
        }
        ti.valid = true;
    } catch (...) {
        ti.valid = false;
        ti.toks.clear();
        ti.byLoc.clear();
        ti.closeOf.clear();
    }
    return ti;
}

size_t lineStartOffset(const std::string& text, int line0) {
    size_t pos = 0;
    int line = 0;
    while (line < line0 && pos < text.size()) {
        if (text[pos] == '\n') ++line;
        ++pos;
    }
    return pos;
}

// Append closing brackets for every unmatched `(`, `[`, `{` so a partially
// typed document can still be parsed far enough to recover declarations and
// the AST around the cursor. Bracket characters inside strings/comments are
// ignored because the token stream is used.
std::string closeUnbalancedBrackets(const std::string& src) {
    try {
        Lexer lexer(src, "<lsp-heal>");
        std::vector<Token> toks = lexer.tokenize();
        std::vector<TokKind> stack;
        for (const Token& t : toks) {
            if (t.kind == TokKind::Eof || t.kind == TokKind::IntLit ||
                t.kind == TokKind::FloatLit || t.kind == TokKind::StringLit) {
                continue;
            }
            if (t.kind == TokKind::LParen || t.kind == TokKind::LBrace ||
                t.kind == TokKind::LBracket) {
                stack.push_back(t.kind);
            } else if (t.kind == TokKind::RParen || t.kind == TokKind::RBrace ||
                       t.kind == TokKind::RBracket) {
                TokKind want = t.kind == TokKind::RParen
                                   ? TokKind::LParen
                                   : (t.kind == TokKind::RBrace ? TokKind::LBrace
                                                                : TokKind::LBracket);
                for (int s = static_cast<int>(stack.size()) - 1; s >= 0; --s) {
                    if (stack[s] == want) {
                        stack.resize(static_cast<size_t>(s));
                        break;
                    }
                }
            }
        }
        if (stack.empty()) return src;
        std::string out = src;
        if (!out.empty() && out.back() != '\n') out.push_back('\n');
        for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
            out.push_back(*it == TokKind::LParen ? ')' : (*it == TokKind::LBrace ? '}' : ']'));
            out.push_back('\n');
        }
        return out;
    } catch (...) {
        return src;
    }
}

// End position (exclusive) of the block's closing brace.
SrcPos blockEndPos(const TokenIndex& ti, const BlockPtr& b) {
    if (!b) return SrcPos{1, 1};
    if (!ti.valid) return SrcPos{1 << 29, 1};
    int idx = ti.findAt(b->loc.line, b->loc.col);
    if (idx < 0 || ti.toks[idx].kind != TokKind::LBrace) {
        // Synthetic blocks produced by `if let` / `while let` desugaring reuse
        // the keyword location instead of a `{` token; fall back to the first
        // brace-delimited body after that location.
        int start = ti.findAtOrAfter(posOf(b->loc));
        for (int j = start; j < ti.size(); ++j) {
            TokKind k = ti.toks[j].kind;
            if (k == TokKind::LBrace) {
                auto it = ti.closeOf.find(j);
                if (it != ti.closeOf.end()) return ti.end(it->second);
                return ti.end(ti.toks.size() - 1);
            }
            if (k == TokKind::Semicolon) break;
        }
        return posOf(b->loc);
    }
    auto it = ti.closeOf.find(idx);
    if (it == ti.closeOf.end()) return ti.size() > 0 ? ti.end(ti.size() - 1) : posOf(b->loc);
    return ti.end(it->second);
}

// End position of the first brace-delimited declaration body starting at
// `start` (used for impl/trait/struct/enum ranges).
SrcPos braceBodyEnd(const TokenIndex& ti, const SrcPos& start) {
    if (!ti.valid) return SrcPos{1 << 29, 1};
    int idx = ti.findAtOrAfter(start);
    for (int j = idx; j < ti.size(); ++j) {
        TokKind k = ti.toks[j].kind;
        if (k == TokKind::LBrace) {
            auto it = ti.closeOf.find(j);
            if (it != ti.closeOf.end()) return ti.end(it->second);
            return ti.size() > 0 ? ti.end(ti.size() - 1) : ti.start(j);
        }
        if (k == TokKind::Semicolon) break;
    }
    return start;
}

SrcPos exprEndPos(const TokenIndex& ti, const ExprPtr& e, int depth = 0) {
    if (!e) return SrcPos{1 << 29, 1};
    SrcPos st = posOf(e->loc);
    if (!ti.valid) return SrcPos{1 << 29, 1};
    if (depth > 300) return st;
    auto tokEnd = [&](const SrcPos& s) {
        int idx = ti.findAt(s.line, s.col);
        return idx >= 0 ? ti.end(idx) : s;
    };
    auto bracketAt = [&](const SrcPos& s, TokKind want) -> SrcPos {
        int idx = ti.findAt(s.line, s.col);
        if (idx >= 0 && ti.toks[idx].kind == want) {
            auto it = ti.closeOf.find(idx);
            if (it != ti.closeOf.end()) return ti.end(it->second);
            return ti.end(ti.toks.size() - 1);
        }
        return tokEnd(s);
    };
    switch (e->kind) {
        case Expr::Kind::IntLit:
        case Expr::Kind::FloatLit:
        case Expr::Kind::StringLit:
        case Expr::Kind::BoolLit:
            return tokEnd(st);
        case Expr::Kind::Ident: {
            int len = std::max(1, static_cast<int>(e->str_value.size()));
            if (e->str_value.empty()) len = 1;
            return SrcPos{st.line, st.col + len};
        }
        case Expr::Kind::Field: {
            int idx = ti.findAt(st.line, st.col);
            if (idx >= 0 && idx + 1 < ti.size()) return ti.end(idx + 1);
            return SrcPos{st.line, st.col + 1 + static_cast<int>(e->op.size())};
        }
        case Expr::Kind::MethodCall: {
            int idx = ti.findAt(st.line, st.col);
            if (idx >= 0) {
                for (int j = idx + 1; j < ti.size() && j < idx + 8; ++j) {
                    if (ti.toks[j].kind == TokKind::LParen) {
                        auto it = ti.closeOf.find(j);
                        if (it != ti.closeOf.end()) return ti.end(it->second);
                        break;
                    }
                }
            }
            return e->a ? exprEndPos(ti, e->a, depth + 1) : tokEnd(st);
        }
        case Expr::Kind::Call: {
            int idx = ti.findAt(st.line, st.col);
            if (idx >= 0 && ti.toks[idx].kind == TokKind::LParen) {
                auto it = ti.closeOf.find(idx);
                if (it != ti.closeOf.end()) return ti.end(it->second);
            }
            if (!e->args.empty()) return exprEndPos(ti, e->args.back(), depth + 1);
            return tokEnd(st);
        }
        case Expr::Kind::Index:
            return bracketAt(st, TokKind::LBracket);
        case Expr::Kind::ArrayLit:
            return bracketAt(st, TokKind::LBracket);
        case Expr::Kind::MapLit:
        case Expr::Kind::StructInit:
            return bracketAt(st, TokKind::LBrace);
        case Expr::Kind::Block:
            return blockEndPos(ti, e->block);
        case Expr::Kind::If: {
            if (e->c) return exprEndPos(ti, e->c, depth + 1);
            return blockEndPos(ti, e->block);
        }
        case Expr::Kind::Lambda: {
            if (e->lambda_is_block && e->block) return blockEndPos(ti, e->block);
            if (e->lambda_body) return exprEndPos(ti, e->lambda_body, depth + 1);
            return tokEnd(st);
        }
        case Expr::Kind::Match: {
            if (e->match_sugar == Expr::MatchSugar::None) {
                int idx = ti.findAtOrAfter(st);
                for (int j = idx; j < ti.size(); ++j) {
                    TokKind k = ti.toks[j].kind;
                    if (k == TokKind::LBrace) {
                        auto it = ti.closeOf.find(j);
                        if (it != ti.closeOf.end()) return ti.end(it->second);
                        return ti.end(ti.toks.size() - 1);
                    }
                    if (k == TokKind::Semicolon) break;
                }
                return st;
            }
            SrcPos best = st;
            for (auto& arm : e->arms) {
                if (!arm.body) continue;
                SrcPos en = exprEndPos(ti, arm.body, depth + 1);
                if (posLT(best, en)) best = en;
            }
            return best;
        }
        case Expr::Kind::Unary:
            return e->a ? exprEndPos(ti, e->a, depth + 1) : tokEnd(st);
        case Expr::Kind::Try: {
            int idx = ti.findAt(st.line, st.col);
            if (idx >= 0 && ti.toks[idx].kind == TokKind::Question) return ti.end(idx);
            return tokEnd(st);
        }
        case Expr::Kind::Binary:
        case Expr::Kind::Assign:
            if (e->b) return exprEndPos(ti, e->b, depth + 1);
            return e->a ? exprEndPos(ti, e->a, depth + 1) : tokEnd(st);
        case Expr::Kind::Range: {
            if (e->b) return exprEndPos(ti, e->b, depth + 1);
            SrcPos aend = e->a ? exprEndPos(ti, e->a, depth + 1) : tokEnd(st);
            return SrcPos{aend.line, aend.col + 2};
        }
        case Expr::Kind::Cast: {
            SrcPos aend = e->a ? exprEndPos(ti, e->a, depth + 1) : st;
            int idx = ti.findAtOrAfter(aend);
            int last = -1;
            int angle = 0;
            for (int j = idx; j < ti.size(); ++j) {
                const Token& t = ti.toks[j];
                if (last >= 0 && t.loc.line != ti.toks[last].loc.line) break;
                TokKind k = t.kind;
                if (k == TokKind::Lt) ++angle;
                else if (k == TokKind::Gt) {
                    if (angle > 0) --angle;
                } else if (k == TokKind::GtGt) {
                    angle = std::max(0, angle - 2);
                } else if (angle == 0 && last >= 0 &&
                           (k == TokKind::Semicolon || k == TokKind::Comma ||
                            k == TokKind::RParen || k == TokKind::RBracket ||
                            k == TokKind::RBrace || k == TokKind::FatArrow ||
                            k == TokKind::KwElse || k == TokKind::Plus ||
                            k == TokKind::Minus || k == TokKind::Star ||
                            k == TokKind::Slash || k == TokKind::Percent ||
                            k == TokKind::EqEq || k == TokKind::BangEq ||
                            k == TokKind::AmpAmp || k == TokKind::PipePipe)) {
                    break;
                }
                last = j;
                if (last >= 0 && ti.toks[last].loc.line > aend.line) break;
            }
            if (last >= 0 && last >= idx) return ti.end(last);
            return aend;
        }
        default:
            return st;
    }
}

SrcPos stmtEndPos(const TokenIndex& ti, const StmtPtr& s) {
    if (!s) return SrcPos{1, 1};
    switch (s->kind) {
        case Stmt::Kind::Let:
        case Stmt::Kind::Var:
        case Stmt::Kind::Expr:
            return s->expr ? exprEndPos(ti, s->expr) : posOf(s->loc);
        case Stmt::Kind::Assign:
            return s->value ? exprEndPos(ti, s->value)
                            : (s->target ? exprEndPos(ti, s->target) : posOf(s->loc));
        case Stmt::Kind::Return:
            return s->expr ? exprEndPos(ti, s->expr) : posOf(s->loc);
        case Stmt::Kind::While:
        case Stmt::Kind::For:
        case Stmt::Kind::Loop:
        case Stmt::Kind::Block:
            return blockEndPos(ti, s->block);
        default:
            return posOf(s->loc);
    }
}

// Safe view of semantic types for the LSP. SemaResult owns the builtin
// Option/Result/IterPair/Indexed declarations; when analysis fails part-way
// through body checking those declarations have already been destroyed, so
// the view remembers which pointers are still alive and never dereferences a
// dead StructDecl/EnumDecl.
struct TypeView {
    const Program* prog = nullptr;
    const SemaResult* sema = nullptr;
    std::unordered_set<const StructDecl*> liveStructs;
    std::unordered_set<const EnumDecl*> liveEnums;

    static TypeView from(const Analysis& a) { return make(&a.prog, a.sema.program ? &a.sema : nullptr); }

    static TypeView make(const Program* p, const SemaResult* s) {
        TypeView v;
        v.prog = p;
        v.sema = s;
        if (p) {
            for (auto& sp : p->structs) v.liveStructs.insert(sp.get());
            for (auto& ep : p->enums) v.liveEnums.insert(ep.get());
        }
        if (s) {
            for (auto& sp : s->owned_structs) v.liveStructs.insert(sp.get());
            for (auto& ep : s->owned_enums) v.liveEnums.insert(ep.get());
        }
        return v;
    }

    const StructDecl* liveStruct(const TypePtr& t) const {
        if (!t || t->kind != TypeKind::Struct || !t->sdef) return nullptr;
        return liveStructs.count(t->sdef) ? t->sdef : nullptr;
    }
    const EnumDecl* liveEnum(const TypePtr& t) const {
        if (!t || t->kind != TypeKind::Enum || !t->edef) return nullptr;
        return liveEnums.count(t->edef) ? t->edef : nullptr;
    }
    bool isOption(const TypePtr& tIn) const {
        TypePtr t = pruneType(tIn);
        if (!t || t->kind != TypeKind::Enum) return false;
        if (const EnumDecl* ed = liveEnum(t)) return ed->name == "Option";
        return t->edef != nullptr && t->args.size() == 1;
    }
    bool isResult(const TypePtr& tIn) const {
        TypePtr t = pruneType(tIn);
        if (!t || t->kind != TypeKind::Enum) return false;
        if (const EnumDecl* ed = liveEnum(t)) return ed->name == "Result";
        return t->edef != nullptr && t->args.size() == 2;
    }
    std::string baseName(const TypePtr& tIn) const {
        TypePtr t = pruneType(tIn);
        if (!t) return "";
        switch (t->kind) {
            case TypeKind::Int: return "Int";
            case TypeKind::Float: return "Float";
            case TypeKind::Bool: return "Bool";
            case TypeKind::String: return "String";
            case TypeKind::Json: return "Json";
            case TypeKind::Box: return "Box";
            case TypeKind::Array: return "Array";
            case TypeKind::Map: return "Map";
            case TypeKind::Range: return "Range";
            case TypeKind::Channel: return "Channel";
            case TypeKind::JoinHandle: return "JoinHandle";
            case TypeKind::Iterator: return "Iterator";
            case TypeKind::Mutex: return "Mutex";
            case TypeKind::MutexGuard: return "MutexGuard";
            case TypeKind::RwLock: return "RwLock";
            case TypeKind::RwReadGuard: return "RwReadGuard";
            case TypeKind::RwWriteGuard: return "RwWriteGuard";
            case TypeKind::Condvar: return "Condvar";
            case TypeKind::Once: return "Once";
            case TypeKind::Dyn: return t->tdef ? "dyn " + t->tdef->name : "dyn";
            case TypeKind::TypeParam: return t->name;
            case TypeKind::Struct: {
                if (const StructDecl* sd = liveStruct(t)) return sd->name;
                if (t->sdef) {
                    if (t->args.size() == 2) return "IterPair";
                    if (t->args.size() == 1) return "Indexed";
                }
                return "";
            }
            case TypeKind::Enum: {
                if (const EnumDecl* ed = liveEnum(t)) return ed->name;
                if (isOption(t)) return "Option";
                if (isResult(t)) return "Result";
                return "";
            }
            default:
                return "";
        }
    }

    std::string argsText(const std::vector<TypePtr>& args, int depth) const {
        if (args.empty()) return "";
        std::string s = "<";
        for (size_t i = 0; i < args.size(); ++i) {
            if (i) s += ", ";
            s += strRec(args[i], depth + 1);
        }
        s += ">";
        return s;
    }

    std::string str(const TypePtr& t) const { return strRec(t, 0); }

    std::string strRec(const TypePtr& tIn, int depth) const {
        if (depth > 64) return "...";
        TypePtr t = pruneType(tIn);
        if (!t) return "?";
        switch (t->kind) {
            case TypeKind::Int: return "Int";
            case TypeKind::Float: return "Float";
            case TypeKind::Bool: return "Bool";
            case TypeKind::String: return "String";
            case TypeKind::Unit: return "Unit";
            case TypeKind::Never: return "Never";
            case TypeKind::Range: return "Range";
            case TypeKind::JoinHandle: return "JoinHandle";
            case TypeKind::Json: return "Json";
            case TypeKind::Condvar: return "Condvar";
            case TypeKind::Once: return "Once";
            case TypeKind::Ordering: return "Ordering";
            case TypeKind::Atomic: return atomicKindName(t->atomic_kind);
            case TypeKind::Mutex: return "Mutex" + argsText(t->args, depth);
            case TypeKind::MutexGuard: return "MutexGuard" + argsText(t->args, depth);
            case TypeKind::RwLock: return "RwLock" + argsText(t->args, depth);
            case TypeKind::RwReadGuard: return "RwReadGuard" + argsText(t->args, depth);
            case TypeKind::RwWriteGuard: return "RwWriteGuard" + argsText(t->args, depth);
            case TypeKind::Channel: return "Channel" + argsText(t->args, depth);
            case TypeKind::Iterator: return "Iterator" + argsText(t->args, depth);
            case TypeKind::Array: return "Array" + argsText(t->args, depth);
            case TypeKind::Box: return "Box" + argsText(t->args, depth);
            case TypeKind::Map: return "Map" + argsText(t->args, depth);
            case TypeKind::Set: return "Set" + argsText(t->args, depth);
            case TypeKind::Pointer:
                return std::string(t->isMut ? "*mut " : "*const ") +
                       (t->args.empty() ? std::string("<unknown>") : strRec(t->args[0], depth + 1));
            case TypeKind::Dyn:
                return "dyn " + (t->tdef ? t->tdef->name : std::string("<trait>"));
            case TypeKind::Projection: {
                std::string b = t->base ? strRec(t->base, depth + 1) : std::string("<unknown>");
                return b + "::" + t->assoc_name;
            }
            case TypeKind::Struct: {
                if (const StructDecl* sd = liveStruct(t)) return sd->name + argsText(t->args, depth);
                if (t->sdef) {
                    if (t->args.size() == 2) return "IterPair" + argsText(t->args, depth);
                    if (t->args.size() == 1) return "Indexed" + argsText(t->args, depth);
                }
                return "<struct>";
            }
            case TypeKind::Enum: {
                if (const EnumDecl* ed = liveEnum(t)) return ed->name + argsText(t->args, depth);
                if (isOption(t)) return "Option" + argsText(t->args, depth);
                if (isResult(t)) return "Result" + argsText(t->args, depth);
                return "<enum>";
            }
            case TypeKind::TypeParam:
                return t->name.empty() ? ("T" + std::to_string(t->index)) : t->name;
            case TypeKind::TypeVar: return "_" + std::to_string(t->var_id);
            case TypeKind::Function: {
                std::string s = "fn(";
                for (size_t i = 0; i < t->args.size(); ++i) {
                    if (i) s += ", ";
                    s += strRec(t->args[i], depth + 1);
                }
                s += ") -> " + strRec(t->ret, depth + 1);
                return s;
            }
        }
        return "?";
    }
};

// ---------------------------------------------------------------------------
// Hover / definition context
// ---------------------------------------------------------------------------

struct HoverCtx {
    std::map<long long, std::string> exprTypes;
    std::map<long long, std::string> declHover;
    std::unordered_map<std::string, std::vector<SourceLoc>> declDefs;
    // Hover text for associated type names, used when the cursor is on a
    // projection type such as `Self::Item` or `T::Item`.
    std::unordered_map<std::string, std::string> assocHover;
    // Dynamic-dispatch method calls on `dyn Trait`: hover text and the trait
    // method declaration targeted by go-to-definition, keyed by the method
    // name token (the dot's position + 1).
    std::map<long long, SourceLoc> callDefs;
    const Program* prog = nullptr;
    const SemaResult* sema = nullptr;
    TypeView view;
    const std::string* text = nullptr;
};

std::string typeExprDisplay(const TypeExprPtr& te);

std::string traitBoundText(const TraitBoundDecl& b) {
    std::string s = b.name;
    if (!b.args.empty()) {
        s += "<";
        for (size_t i = 0; i < b.args.size(); ++i) {
            if (i) s += ", ";
            s += typeExprDisplay(b.args[i]);
        }
        s += ">";
    }
    return s;
}

std::string typeParamsText(const std::vector<TypeParamDecl>& tps,
                           const std::vector<ConstParamDecl>& cps = {}) {
    if (tps.empty() && cps.empty()) return "";
    std::string s = "<";
    bool first = true;
    for (auto& tp : tps) {
        if (!first) s += ", ";
        first = false;
        s += tp.name;
        for (auto& b : tp.bounds) s += ": " + traitBoundText(b);
    }
    for (auto& cp : cps) {
        if (!first) s += ", ";
        first = false;
        s += "const " + cp.name + ": Int";
    }
    s += ">";
    return s;
}

std::string typeExprDisplay(const TypeExprPtr& te);

std::string fnSignature(const FnDecl* fn, const TypeView& view) {
    std::string s = std::string(fn->is_async ? "async " : "") + "fn " + fn->name +
                    typeParamsText(fn->type_params, fn->const_params) + "(";
    for (size_t i = 0; i < fn->params.size(); ++i) {
        if (i) s += ", ";
        const Param& p = fn->params[i];
        if (p.is_self) {
            s += "self";
            continue;
        }
        s += p.name + ": ";
        if (i < fn->resolved_params.size()) s += view.str(fn->resolved_params[i]);
        else s += "?";
    }
    s += ")";
    if (fn->is_async && fn->async_ret_type) {
        std::string ret = typeExprDisplay(fn->async_ret_type);
        if (ret != "Unit" && !ret.empty()) s += " -> " + ret;
    } else if (fn->resolved_ret) {
        TypePtr rt = pruneType(fn->resolved_ret);
        if (rt && rt->kind != TypeKind::Unit) s += " -> " + view.str(rt);
    }
    return s;
}

void addExprTypes(const ExprPtr& e, HoverCtx& ctx);
void addBlockHover(const BlockPtr& b, HoverCtx& ctx, const std::string& text);

// Record hover / definition entries for pattern bindings (`if let`, `while let`,
// `match` arms — the former two desugar to Match, so all share this path).
void addPatternHover(const PatternPtr& p, HoverCtx& ctx) {
    if (!p) return;
    if (p->kind == Pattern::Kind::Binding) {
        std::string ts = p->type ? ctx.view.str(p->type) : "?";
        ctx.declHover[keyOf(p->loc.line, p->loc.col)] = p->name + ": " + ts;
        ctx.declDefs[p->name].push_back(p->loc);
    }
    for (auto& a : p->args) addPatternHover(a, ctx);
    if (p->kind == Pattern::Kind::Array && p->rest_has_binding && !p->rest_name.empty() &&
        p->rest_name != "_") {
        std::string ts = p->type ? ctx.view.str(p->type) : "Array<?>";
        ctx.declHover[keyOf(p->loc.line, p->loc.col)] = p->rest_name + ": " + ts;
        ctx.declDefs[p->rest_name].push_back(p->loc);
    }
    // Parse-only fallback: before Sema fills `args`, struct patterns keep
    // their field sub-patterns in `struct_fields`.
    if (p->kind == Pattern::Kind::Struct && p->args.empty()) {
        for (auto& f : p->struct_fields) addPatternHover(f.second, ctx);
    }
}

void addBlockHover(const BlockPtr& b, HoverCtx& ctx, const std::string& text) {
    if (!b) return;
    for (auto& s : b->stmts) {
        if (!s) continue;
        switch (s->kind) {
            case Stmt::Kind::Let:
            case Stmt::Kind::Var: {
                SourceLoc nameLoc = findNameLoc(s->loc, s->name, text);
                std::string ts = s->resolved_type ? ctx.view.str(s->resolved_type) : "?";
                ctx.declHover[keyOf(nameLoc.line, nameLoc.col)] = s->name + ": " + ts;
                ctx.declDefs[s->name].push_back(nameLoc);
                addExprTypes(s->expr, ctx);
                break;
            }
            case Stmt::Kind::Expr:
                addExprTypes(s->expr, ctx);
                break;
            case Stmt::Kind::Return:
                addExprTypes(s->expr, ctx);
                break;
            case Stmt::Kind::While:
                addExprTypes(s->expr, ctx);
                break;
            case Stmt::Kind::For:
                addExprTypes(s->iter_expr, ctx);
                if (!s->iter_name.empty()) {
                    SourceLoc nl = findNameLoc(s->loc, s->iter_name, text);
                    std::string ts = s->iter_type ? ctx.view.str(s->iter_type) : "?";
                    ctx.declHover[keyOf(nl.line, nl.col)] = s->iter_name + ": " + ts;
                    ctx.declDefs[s->iter_name].push_back(nl);
                }
                break;
            case Stmt::Kind::Loop:
            case Stmt::Kind::Block:
                break;
            default:
                break;
        }
        if ((s->kind == Stmt::Kind::While || s->kind == Stmt::Kind::For ||
             s->kind == Stmt::Kind::Loop || s->kind == Stmt::Kind::Block) && s->block) {
            addBlockHover(s->block, ctx, text);
        }
    }
    if (b->tail) addExprTypes(b->tail, ctx);
}

// Hover text for the built-in iterator protocol methods (on `Iterator<T>`
// receivers) and for the IntoIterator conversion methods on Array / String /
// Map / Range. The method name token sits at the dot's position + 1.
std::string iteratorMethodHover(const std::string& name, const TypePtr& recvIn) {
    TypePtr recv = pruneType(recvIn);
    if (!recv) return "";
    if (recv->kind == TypeKind::Iterator) {
        static const std::unordered_map<std::string, std::string> table = {
            {"next", "fn next(self) -> Option<T>  // advances a mutable iterator"},
            {"map", "fn map<U>(self, f: fn(T) -> U) -> Iterator<U>"},
            {"filter", "fn filter(self, f: fn(T) -> Bool) -> Iterator<T>"},
            {"filter_map", "fn filter_map<U>(self, f: fn(T) -> Option<U>) -> Iterator<U>"},
            {"take", "fn take(self, n: Int) -> Iterator<T>  // lazy; at most n items"},
            {"skip", "fn skip(self, n: Int) -> Iterator<T>  // lazy; drops the first n items"},
            {"zip", "fn zip<U>(self, other: Iterator<U>) -> Iterator<IterPair<T, U>>"},
            {"enumerate", "fn enumerate(self) -> Iterator<Indexed<T>>"},
            {"chain", "fn chain(self, other: Iterator<T>) -> Iterator<T>"},
            {"rev", "fn rev(self) -> Iterator<T>  // materializes the iterator and reverses it"},
            {"into_iter", "fn into_iter(self) -> Iterator<T>  // snapshot copy"},
            {"collect", "fn collect(self) -> Array<T>"},
            {"count", "fn count(self) -> Int"},
            {"any", "fn any(self, f: fn(T) -> Bool) -> Bool"},
            {"all", "fn all(self, f: fn(T) -> Bool) -> Bool"},
            {"find", "fn find(self, f: fn(T) -> Bool) -> Option<T>"},
            {"fold", "fn fold<U>(self, init: U, f: fn(U, T) -> U) -> U"},
            {"reduce", "fn reduce<U>(self, init: U, f: fn(U, T) -> U) -> U"},
            {"last", "fn last(self) -> Option<T>"},
            {"nth", "fn nth(self, n: Int) -> Option<T>"},
        };
        auto it = table.find(name);
        return it == table.end() ? "" : it->second;
    }
    if (name != "iter" && name != "into_iter") return "";
    if (recv->kind == TypeKind::Array || recv->kind == TypeKind::String ||
        recv->kind == TypeKind::Map || recv->kind == TypeKind::Range) {
        return "fn " + name + "(self) -> Iterator<T>  // IntoIterator: lazy iterator snapshot";
    }
    return "";
}

std::string memberHoverText(const Program& prog, const SemaResult* sema, const TypePtr& recv,
                            const std::string& name);

void addExprTypes(const ExprPtr& e, HoverCtx& ctx) {
    if (!e) return;
    if (e->type) {
        std::string ts = ctx.view.str(e->type);
        if (e->kind == Expr::Kind::Ident && !e->str_value.empty()) ts = e->str_value + ": " + ts;
        ctx.exprTypes[keyOf(e->loc.line, e->loc.col)] = ts;
    }
    if (e->kind == Expr::Kind::Field && e->a && e->a->type && e->type) {
        long long key = keyOf(e->loc.line, e->loc.col + 1);
        if (!ctx.declHover.count(key)) ctx.declHover[key] = e->op + ": " + ctx.view.str(e->type);
    }
    if (e->kind == Expr::Kind::MethodCall && e->method_kind == MethodKind::Trait &&
        ctx.prog && e->a && e->a->type) {
        // Hover on the method name after `value.method(` shows the trait
        // method signature (including method-level generic parameters); go
        // to definition targets the trait's declaration (for `dyn Trait` this
        // is the statically known vtable declaration, otherwise the static
        // dispatch target).
        for (auto& tp : ctx.prog->traits) {
            if (tp->name != e->method_trait) continue;
            for (auto& mp : tp->methods) {
                if (mp->name != e->op) continue;
                std::string text = ctx.text ? *ctx.text : "";
                SourceLoc ml = findNameLoc(mp->loc, mp->name, text);
                long long key = keyOf(e->loc.line, e->loc.col + 1);
                if (!ctx.declHover.count(key)) {
                    ctx.declHover[key] =
                        "trait " + tp->name + ": " + fnSignature(mp.get(), ctx.view);
                }
                if (!ctx.callDefs.count(key)) ctx.callDefs[key] = ml;
            }
            break;
        }
    }
    if (e->kind == Expr::Kind::MethodCall && e->a && e->a->type) {
        TypePtr rt = pruneType(e->a->type);
        std::string hov = iteratorMethodHover(e->op, rt);
        if (hov.empty() && ctx.prog) {
            hov = memberHoverText(*ctx.prog, ctx.sema, rt, e->op);
        }
        if (!hov.empty()) {
            long long key = keyOf(e->loc.line, e->loc.col + 1);
            if (!ctx.declHover.count(key)) ctx.declHover[key] = hov;
        }
    }
    addExprTypes(e->a, ctx);
    addExprTypes(e->b, ctx);
    addExprTypes(e->c, ctx);
    for (auto& x : e->args) addExprTypes(x, ctx);
    for (auto& pr : e->pairs) {
        addExprTypes(pr.first, ctx);
        addExprTypes(pr.second, ctx);
    }
    for (auto& f : e->fields) addExprTypes(f.second, ctx);
    for (auto& arm : e->arms) {
        addPatternHover(arm.pattern, ctx);
        addExprTypes(arm.guard, ctx);
        addExprTypes(arm.body, ctx);
    }
    addExprTypes(e->lambda_body, ctx);
    if (e->block) {
        addBlockHover(e->block, ctx, ctx.text ? *ctx.text : "");
    }
}

void collectHoverCtx(const Analysis& a, const std::string& text, HoverCtx& ctx) {
    ctx.text = &text;
    const Program& prog = a.prog;
    ctx.prog = &prog;
    ctx.sema = a.sema.program ? &a.sema : nullptr;
    ctx.view = TypeView::from(a);
    for (auto& fp : prog.functions) {
        const FnDecl* fn = fp.get();
        SourceLoc nameLoc = findNameLoc(fn->loc, fn->name, text);
        ctx.declHover[keyOf(nameLoc.line, nameLoc.col)] = fnSignature(fn, ctx.view);
        ctx.declDefs[fn->name].push_back(nameLoc);
        for (size_t i = 0; i < fn->params.size(); ++i) {
            const Param& p = fn->params[i];
            if (i < fn->resolved_params.size()) {
                std::string nm = p.is_self ? "self" : p.name;
                ctx.declHover[keyOf(p.loc.line, p.loc.col)] =
                    nm + ": " + ctx.view.str(fn->resolved_params[i]);
                ctx.declDefs[nm].push_back(p.loc);
            }
        }
        addBlockHover(fn->body, ctx, text);
    }
    for (auto& ip : prog.impls) {
        const ImplDecl* impl = ip.get();
        const ImplInfo* implInfo = nullptr;
        for (auto& ii : a.sema.impls) {
            if (ii->decl == impl) {
                implInfo = ii.get();
                break;
            }
        }
        for (auto& ab : impl->assoc_types) {
            std::string hov = "associated type " +
                              (impl->trait_name.empty() ? std::string("")
                                                        : impl->trait_name + "::") +
                              ab.name;
            if (implInfo) {
                auto bit = implInfo->assoc_bindings.find(ab.name);
                if (bit != implInfo->assoc_bindings.end()) {
                    hov += " = " + ctx.view.str(bit->second);
                }
            }
            ctx.declHover[keyOf(ab.loc.line, ab.loc.col)] = hov;
            ctx.declDefs[ab.name].push_back(ab.loc);
        }
        for (auto& mp : impl->methods) {
            const FnDecl* m = mp.get();
            SourceLoc nameLoc = findNameLoc(m->loc, m->name, text);
            ctx.declHover[keyOf(nameLoc.line, nameLoc.col)] = fnSignature(m, ctx.view);
            ctx.declDefs[m->name].push_back(nameLoc);
            for (size_t i = 0; i < m->params.size(); ++i) {
                const Param& p = m->params[i];
                if (i < m->resolved_params.size()) {
                    std::string nm = p.is_self ? "self" : p.name;
                    ctx.declHover[keyOf(p.loc.line, p.loc.col)] =
                        nm + ": " + ctx.view.str(m->resolved_params[i]);
                    ctx.declDefs[nm].push_back(p.loc);
                }
            }
            addBlockHover(m->body, ctx, text);
        }
    }
    for (auto& tp : prog.traits) {
        const TraitDecl* t = tp.get();
        SourceLoc nameLoc = findNameLoc(t->loc, t->name, text);
        std::string sig = "trait " + t->name + typeParamsText(t->type_params, t->const_params) + " { ";
        bool firstMember = true;
        for (auto& a : t->assoc_types) {
            if (!firstMember) sig += "; ";
            firstMember = false;
            sig += "type " + a.name;
            if (!a.resolved_bounds.empty()) {
                sig += ": ";
                for (size_t bi = 0; bi < a.resolved_bounds.size(); ++bi) {
                    if (bi) sig += " + ";
                    sig += traitRefToString(a.resolved_bounds[bi]);
                }
            }
            std::string ahov = "associated type " + a.name + " (trait " + t->name + ")";
            if (!a.resolved_bounds.empty()) {
                ahov += ": ";
                for (size_t bi = 0; bi < a.resolved_bounds.size(); ++bi) {
                    if (bi) ahov += " + ";
                    ahov += traitRefToString(a.resolved_bounds[bi]);
                }
            }
            ctx.declHover[keyOf(a.loc.line, a.loc.col)] = ahov;
            ctx.declDefs[a.name].push_back(a.loc);
            if (!ctx.assocHover.count(a.name)) ctx.assocHover[a.name] = ahov;
        }
        for (size_t i = 0; i < t->methods.size(); ++i) {
            if (!firstMember) sig += "; ";
            firstMember = false;
            sig += fnSignature(t->methods[i].get(), ctx.view);
        }
        sig += " }";
        ctx.declHover[keyOf(nameLoc.line, nameLoc.col)] = sig;
        ctx.declDefs[t->name].push_back(nameLoc);
        for (auto& mp : t->methods) {
            const FnDecl* m = mp.get();
            SourceLoc ml = findNameLoc(m->loc, m->name, text);
            ctx.declHover[keyOf(ml.line, ml.col)] = fnSignature(m, ctx.view);
            ctx.declDefs[m->name].push_back(ml);
            for (size_t i = 0; i < m->params.size(); ++i) {
                const Param& p = m->params[i];
                if (i < m->resolved_params.size()) {
                    std::string nm = p.is_self ? "self" : p.name;
                    ctx.declHover[keyOf(p.loc.line, p.loc.col)] =
                        nm + ": " + ctx.view.str(m->resolved_params[i]);
                    ctx.declDefs[nm].push_back(p.loc);
                }
            }
            addBlockHover(m->body, ctx, text);
        }
    }
    for (auto& sp : prog.structs) {
        const StructDecl* s = sp.get();
        SourceLoc nameLoc = findNameLoc(s->loc, s->name, text);
        std::string sig = "struct " + s->name + typeParamsText(s->type_params, s->const_params) + " {";
        for (size_t i = 0; i < s->fields.size(); ++i) {
            sig += (i ? ", " : " ");
            sig += s->fields[i].name + ": ";
            if (i < s->resolved_field_types.size())
                sig += ctx.view.str(s->resolved_field_types[i]);
            else sig += "?";
        }
        if (!s->fields.empty()) sig += " ";
        sig += "}";
        ctx.declHover[keyOf(nameLoc.line, nameLoc.col)] = sig;
        ctx.declDefs[s->name].push_back(nameLoc);
        for (size_t i = 0; i < s->fields.size(); ++i) {
            const StructField& f = s->fields[i];
            std::string ft = i < s->resolved_field_types.size()
                                 ? ctx.view.str(s->resolved_field_types[i])
                                 : "?";
            ctx.declHover[keyOf(f.loc.line, f.loc.col)] = f.name + ": " + ft;
            ctx.declDefs[f.name].push_back(f.loc);
        }
    }
    for (auto& ep : prog.enums) {
        const EnumDecl* e = ep.get();
        SourceLoc nameLoc = findNameLoc(e->loc, e->name, text);
        std::string sig = "enum " + e->name + typeParamsText(e->type_params, e->const_params) + " {";
        for (size_t i = 0; i < e->variants.size(); ++i) {
            const EnumVariant& v = e->variants[i];
            sig += (i ? ", " : " ") + v.name;
            if (!v.resolved_types.empty()) {
                sig += "(";
                for (size_t k = 0; k < v.resolved_types.size(); ++k) {
                    if (k) sig += ", ";
                    sig += ctx.view.str(v.resolved_types[k]);
                }
                sig += ")";
            }
        }
        sig += " }";
        ctx.declHover[keyOf(nameLoc.line, nameLoc.col)] = sig;
        ctx.declDefs[e->name].push_back(nameLoc);
        for (auto& v : e->variants) {
            ctx.declDefs[v.name].push_back(v.loc);
            std::string vsig = e->name + "::" + v.name;
            if (!v.resolved_types.empty()) {
                vsig += "(";
                for (size_t k = 0; k < v.resolved_types.size(); ++k) {
                    if (k) vsig += ", ";
                    vsig += ctx.view.str(v.resolved_types[k]);
                }
                vsig += ")";
            }
            ctx.declHover[keyOf(v.loc.line, v.loc.col)] = vsig;
        }
    }
    for (auto& cp : prog.consts) {
        const ConstDecl* c = cp.get();
        SourceLoc nameLoc = findNameLoc(c->loc, c->name, text);
        std::string ts = c->resolved_type ? ctx.view.str(c->resolved_type) : "?";
        ctx.declHover[keyOf(nameLoc.line, nameLoc.col)] = "const " + c->name + ": " + ts;
        ctx.declDefs[c->name].push_back(nameLoc);
        addExprTypes(c->value, ctx);
    }
    for (auto& ap : prog.aliases) {
        const TypeAliasDecl* al = ap.get();
        SourceLoc nameLoc = findNameLoc(al->loc, al->name, text);
        std::string ts = al->resolved_type ? ctx.view.str(al->resolved_type) : "?";
        ctx.declHover[keyOf(nameLoc.line, nameLoc.col)] = "type " + al->name + " = " + ts;
        ctx.declDefs[al->name].push_back(nameLoc);
    }
    for (auto& tp : prog.tests) {
        addBlockHover(tp->body, ctx, text);
    }
}

// ---------------------------------------------------------------------------
// Token at position
// ---------------------------------------------------------------------------

struct TokenHit {
    bool found = false;
    std::string text;
    TokKind kind = TokKind::Eof;
    int line = 1;
    int col = 1;
    int len = 1;
};

TokenHit tokenAt(const std::string& text, int line0, int char0) {
    TokenHit hit;
    int targetLine = line0 + 1;
    int targetCol = char0 + 1;
    try {
        Lexer lexer(text, "<lsp>");
        std::vector<Token> toks = lexer.tokenize();
        for (const Token& t : toks) {
            if (t.loc.line != targetLine) continue;
            int len = static_cast<int>(t.text.size());
            if (t.kind == TokKind::StringLit) len += 2;
            if (t.kind == TokKind::KwTrue) len = 4;
            if (t.kind == TokKind::KwFalse) len = 5;
            if (len < 1) len = 1;
            if (targetCol >= t.loc.col && targetCol < t.loc.col + len) {
                hit.found = true;
                hit.text = t.text;
                hit.kind = t.kind;
                hit.line = t.loc.line;
                hit.col = t.loc.col;
                hit.len = len;
                return hit;
            }
        }
    } catch (...) {
    }
    return hit;
}

// ---------------------------------------------------------------------------
// Request handlers
// ---------------------------------------------------------------------------

std::string docTextFor(const std::string& uri, std::map<std::string, std::string>& docs) {
    std::string path = normalizePath(uriToPath(uri));
    auto it = docs.find(path);
    if (it != docs.end()) return it->second;
    try {
        return readFileText(path);
    } catch (...) {
        return "";
    }
}

const std::unordered_map<std::string, std::string>& builtinTable() {
    static const std::unordered_map<std::string, std::string> table = {
        {"print", "fn print(fmt: String, ...) -> Unit"},
        {"println", "fn println(fmt: String, ...) -> Unit"},
        {"eprintln", "fn eprintln(fmt: String, ...) -> Unit"},
        {"format", "fn format(fmt: String, ...) -> String"},
        {"len", "fn len(value: String | Array<T> | Map<K, V>) -> Int"},
        {"Set", "type Set<T>  // insertion-ordered set (linear scan): Set { ... }, Set::new(), .insert/.remove/.contains/.len/.values/.iter"},
        {"Set::new", "fn Set::new<T>() -> Set<T>  // empty set (or Set::new::<T>())"},
        {"Map", "type Map<K, V>  // hash map: Map { ... }, Map::new(), .get/.insert/.remove/.contains_key/.len/.keys/.values/.iter"},
        {"Map::new", "fn Map::new<K, V>() -> Map<K, V>  // empty map (or Map::new::<K, V>())"},
        {"values", "fn values(self) -> Array<T>  // Set<T>/Map<K, V>: insertion-order snapshot"},
        {"str", "fn str(value: T) -> String"},
        {"int", "fn int(value: Int | Float | Bool | String) -> Int"},
        {"float", "fn float(value: Int | Float | String) -> Float"},
        {"abs", "fn abs(x: Int | Float) -> T"},
        {"min", "fn min(a: T, b: T) -> T"},
        {"max", "fn max(a: T, b: T) -> T"},
        {"sqrt", "fn sqrt(x: Float) -> Float"},
        {"pow", "fn pow(x: Float, y: Float) -> Float"},
        {"floor", "fn floor(x: Float) -> Float"},
        {"ceil", "fn ceil(x: Float) -> Float"},
        {"round", "fn round(x: Float) -> Float"},
        {"panic", "fn panic(message: String) -> Never"},
        {"assert", "fn assert(cond: Bool, message: String = \"assertion failed\") -> Unit"},
        {"exit", "fn exit(code: Int) -> Never"},
        {"args", "fn args() -> Array<String>"},
        {"env", "fn env(name: String) -> Option<String>"},
        {"read_line", "fn read_line() -> Option<String>"},
        {"read_file", "fn read_file(path: String) -> Result<String, String>"},
        {"write_file", "fn write_file(path: String, content: String) -> Result<Unit, String>"},
        {"clock", "fn clock() -> Float"},
        {"filled_array", "fn filled_array<T>(value: T, count: Int) -> Array<T>"},
        {"spawn", "fn spawn(f: fn() -> Unit) -> JoinHandle"},
        {"channel", "fn channel<T>() -> Channel<T>"},
        {"Box", "type Box<T>  // heap cell for recursive types: Box::new(value), .get(), .set(value)"},
        {"Box::new", "fn Box::new<T>(value: T) -> Box<T>"},
        {"get", "fn get(self) -> T  // Box<T> payload (deep clone); also MutexGuard/RwReadGuard/RwWriteGuard payload"},
        {"set", "fn set(self, value: T) -> Unit  // Box<T> / guard payload replacement"},
        {"Mutex", "type Mutex<T>  // futex mutex handle (shared on copy): Mutex::new(value), .lock(), .try_lock(), .with(f)"},
        {"MutexGuard", "type MutexGuard<T>  // locked mutex handle: .get(), .set(value), .unlock()"},
        {"Mutex::new", "fn Mutex::new<T>(value: T) -> Mutex<T>"},
        {"lock", "fn lock(self) -> MutexGuard<T>  // Mutex<T>: blocks until acquired"},
        {"try_lock", "fn try_lock(self) -> Option<MutexGuard<T>>  // Mutex<T>: non-blocking"},
        {"with", "fn with(self, f: fn(T) -> T) -> T  // Mutex<T>: lock, f(payload), store, unlock"},
        {"unlock", "fn unlock(self) -> Unit  // release a MutexGuard / RwReadGuard / RwWriteGuard"},
        {"RwLock", "type RwLock<T>  // reader-writer lock handle (shared on copy): RwLock::new(value), .read(), .write(), .try_read(), .try_write()"},
        {"RwLock::new", "fn RwLock::new<T>(value: T) -> RwLock<T>"},
        {"RwReadGuard", "type RwReadGuard<T>  // shared read guard: .get(), .unlock()"},
        {"RwWriteGuard", "type RwWriteGuard<T>  // exclusive write guard: .get(), .set(value), .unlock()"},
        {"read", "fn read(self) -> RwReadGuard<T>  // RwLock<T>: shared read lock; raw pointer read (unsafe)"},
        {"write", "fn write(self) -> RwWriteGuard<T>  // RwLock<T>: exclusive write lock; raw pointer write (unsafe)"},
        {"try_read", "fn try_read(self) -> Option<RwReadGuard<T>>  // RwLock<T>: non-blocking read lock"},
        {"try_write", "fn try_write(self) -> Option<RwWriteGuard<T>>  // RwLock<T>: non-blocking write lock"},
        {"Condvar", "type Condvar  // condition variable: Condvar::new(), .wait(guard), .notify_one(), .notify_all()"},
        {"Condvar::new", "fn Condvar::new() -> Condvar"},
        {"wait", "fn wait(self, guard: MutexGuard<T>) -> MutexGuard<T>  // Condvar: atomically release, sleep, re-acquire"},
        {"notify_one", "fn notify_one(self) -> Unit  // Condvar: wake one waiter"},
        {"notify_all", "fn notify_all(self) -> Unit  // Condvar: wake all waiters"},
        {"Once", "type Once  // run-once cell: Once::new(), .call_once(|| ...), .is_done()"},
        {"Once::new", "fn Once::new() -> Once"},
        {"call_once", "fn call_once(self, f: fn() -> Unit) -> Unit  // Once: run f exactly once across threads"},
        {"is_done", "fn is_done(self) -> Bool  // Once: whether the initializer finished"},
        {"AtomicBool", "type AtomicBool  // shared atomic flag handle: AtomicBool::new(false), .load/.store/.swap/.compare_exchange(order)"},
        {"AtomicU8", "type AtomicU8  // shared atomic u8 handle: new(v), load/store/swap/compare_exchange/fetch_add|sub|and|or|xor(order)"},
        {"AtomicU16", "type AtomicU16  // shared atomic u16 handle: new(v), load/store/swap/compare_exchange/fetch_add|sub|and|or|xor(order)"},
        {"AtomicU32", "type AtomicU32  // shared atomic u32 handle: new(v), load/store/swap/compare_exchange/fetch_add|sub|and|or|xor(order)"},
        {"AtomicU64", "type AtomicU64  // shared atomic u64 handle: new(v), load/store/swap/compare_exchange/fetch_add|sub|and|or|xor(order)"},
        {"AtomicUsize", "type AtomicUsize  // shared atomic pointer-sized handle: new(v), load/store/swap/compare_exchange/fetch_add|sub|and|or|xor(order)"},
        {"Ordering", "type Ordering  // atomic memory ordering: Relaxed, Acquire, Release, AcqRel, SeqCst"},
        {"Relaxed", "Ordering::Relaxed  // no ordering constraints"},
        {"Acquire", "Ordering::Acquire  // load/swap/CAS acquire"},
        {"Release", "Ordering::Release  // store/swap/fetch release"},
        {"AcqRel", "Ordering::AcqRel  // acquire + release (RMW)"},
        {"SeqCst", "Ordering::SeqCst  // sequentially consistent"},
        {"fence", "fn fence(order: Ordering) -> Unit  // memory barrier (dmb ish/ishld/ishst)"},
        {"compiler_fence", "fn compiler_fence(order: Ordering) -> Unit  // compiler-only barrier; backend never reorders memory accesses"},
        {"load", "fn load(self, order: Ordering) -> T  // atomic load (zero-extends U8/U16/U32)"},
        {"store", "fn store(self, value: T, order: Ordering) -> Unit  // atomic store (truncates to width)"},
        {"swap", "fn swap(self, value: T, order: Ordering) -> T  // atomic swap; returns previous value"},
        {"compare_exchange", "fn compare_exchange(self, current: T, new: T, success: Ordering, failure: Ordering) -> Result<T, T>  // Ok=old on success, Err=actual on failure"},
        {"compare_exchange_weak", "fn compare_exchange_weak(self, current: T, new: T, success: Ordering, failure: Ordering) -> Result<T, T>"},
        {"fetch_add", "fn fetch_add(self, value: Int, order: Ordering) -> Int  // returns previous value (wrapping)"},
        {"fetch_sub", "fn fetch_sub(self, value: Int, order: Ordering) -> Int  // returns previous value (wrapping)"},
        {"fetch_and", "fn fetch_and(self, value: Int, order: Ordering) -> Int  // returns previous value"},
        {"fetch_or", "fn fetch_or(self, value: Int, order: Ordering) -> Int  // returns previous value"},
        {"fetch_xor", "fn fetch_xor(self, value: Int, order: Ordering) -> Int  // returns previous value"},
        {"unsafe", "unsafe { ... } / unsafe fn  // explicit unsafe context for raw pointers, volatile access, and calls to unsafe functions"},
        {"as", "expr as Type  // cast: integer <-> raw pointer (*const T / *mut T), raw pointer <-> raw pointer, Int <-> Int"},
        {"mut", "*mut T  // mutable raw pointer type (paired with *const T)"},
        {"addr_of", "fn addr_of<T>(place: T) -> *const T  // raw pointer to a place (safe to create; deref/arithmetic require unsafe)"},
        {"addr_of_mut", "fn addr_of_mut<T>(place: T) -> *mut T  // mutable raw pointer to a mutable place"},
        {"size_of", "fn size_of<T>() -> Int  // compile-time byte size of T (Bool = 1, Int/Float/pointers = 8)"},
        {"align_of", "fn align_of<T>() -> Int  // compile-time alignment of T"},
        {"offset_of", "fn offset_of<T>(field: String) -> Int  // compile-time byte offset of a struct field"},
        {"is_null", "fn is_null(self) -> Bool  // raw pointer: address == 0"},
        {"add", "fn add(self, n: Int) -> *T  // raw pointer arithmetic: pointer + n * size_of::<T>() (unsafe)"},
        {"sub", "fn sub(self, n: Int) -> *T  // raw pointer arithmetic: pointer - n * size_of::<T>() (unsafe)"},
        {"offset", "fn offset(self, n: Int) -> *T  // raw pointer offset: pointer + n * size_of::<T>() (unsafe)"},
        {"byte_add", "fn byte_add(self, n: Int) -> *T  // raw pointer arithmetic by n bytes (unsafe)"},
        {"byte_sub", "fn byte_sub(self, n: Int) -> *T  // raw pointer arithmetic by n bytes (unsafe)"},
        {"read_volatile", "fn read_volatile(self) -> T  // raw pointer volatile load (unsafe; emits a real ldr/ldrb)"},
        {"write_volatile", "fn write_volatile(self, v: T) -> Unit  // raw pointer volatile store (unsafe; emits a real str/strb)"},
        {"now_ms", "fn now_ms() -> Int"},
        {"monotonic_ms", "fn monotonic_ms() -> Int"},
        {"sleep_ms", "fn sleep_ms(ms: Int) -> Unit"},
        {"exec", "fn exec(cmd: String, args: Array<String>) -> Result<String, String>"},
        {"read_dir", "fn read_dir(path: String) -> Result<Array<String>, String>"},
        {"is_file", "fn is_file(path: String) -> Bool"},
        {"is_dir", "fn is_dir(path: String) -> Bool"},
        {"create_dir_all", "fn create_dir_all(path: String) -> Result<Unit, String>"},
        {"remove_dir_all", "fn remove_dir_all(path: String) -> Result<Unit, String>"},
        {"cwd", "fn cwd() -> String"},
        {"canonical_path", "fn canonical_path(path: String) -> Result<String, String>"},
        {"self_exe_path", "fn self_exe_path() -> String"},
        {"host_target", "fn host_target() -> String"},
        {"read_stdin", "fn read_stdin(max: Int) -> String"},
        {"run_inherit", "fn run_inherit(cmd: String, args: Array<String>) -> Result<Int, String>"},
        {"capture_process", "fn capture_process(cmd: String, args: Array<String>, cwd: String, stdin: String, timeout_ms: Int) -> Result<ProcessOutput, String>"},
        {"ProcessOutput", "type ProcessOutput { exit_code: Int, stdout: String, stderr: String, timed_out: Bool }"},
        {"chmod", "fn chmod(path: String, mode: Int) -> Result<Unit, String>"},
        {"temp_dir", "fn temp_dir() -> String"},
        {"process_id", "fn process_id() -> Int"},
        {"remove_file", "fn remove_file(path: String) -> Result<Unit, String>"},
        {"create_dir", "fn create_dir(path: String) -> Result<Unit, String>"},
        {"tcp_listen", "fn tcp_listen(port: Int) -> Result<Int, String>"},
        {"tcp_accept", "fn tcp_accept(fd: Int) -> Result<Int, String>"},
        {"tcp_read", "fn tcp_read(fd: Int, max_bytes: Int) -> Result<String, String>"},
        {"tcp_write", "fn tcp_write(fd: Int, data: String) -> Result<Unit, String>"},
        {"tcp_close", "fn tcp_close(fd: Int) -> Result<Unit, String>"},
        {"tcp_connect", "fn tcp_connect(host: String, port: Int) -> Result<Int, String>"},
        {"json_parse", "fn json_parse(text: String) -> Result<Json, String>"},
        {"json_stringify", "fn json_stringify(value: Json) -> String"},
        {"json_stringify_pretty", "fn json_stringify_pretty(value: Json) -> String"},
        {"json_null", "fn json_null() -> Json"},
        {"json_bool", "fn json_bool(value: Bool) -> Json"},
        {"json_int", "fn json_int(value: Int) -> Json"},
        {"json_float", "fn json_float(value: Float) -> Json"},
        {"json_string", "fn json_string(value: String) -> Json"},
        {"json_array", "fn json_array(items: Array<Json>) -> Json"},
        {"json_object", "fn json_object(fields: Map<String, Json>) -> Json"},
    };
    return table;
}

std::string builtinHover(const std::string& name) {
    const auto& table = builtinTable();
    auto it = table.find(name);
    return it == table.end() ? "" : it->second;
}

Json handleHover(const Json& params, std::map<std::string, std::string>& docs) {
    std::string uri;
    if (auto td = jget(params, "textDocument")) uri = jstrOr(*td, "uri");
    auto pos = jget(params, "position");
    int line0 = pos ? static_cast<int>(jintOr(*pos, "line")) : 0;
    int ch0 = pos ? static_cast<int>(jintOr(*pos, "character")) : 0;
    std::string text = docTextFor(uri, docs);
    if (text.empty()) return jnull();
    TokenHit hit = tokenAt(text, line0, ch0);
    if (!hit.found) return jnull();
    std::string path = normalizePath(uriToPath(uri));
    auto a = analyzeDocument(path, text);
    HoverCtx ctx;
    collectHoverCtx(*a, text, ctx);
    long long key = keyOf(hit.line, hit.col);
    std::string value;
    auto dh = ctx.declHover.find(key);
    if (dh != ctx.declHover.end()) value = dh->second;
    if (value.empty()) {
        auto et = ctx.exprTypes.find(key);
        if (et != ctx.exprTypes.end()) value = et->second;
    }
    if (value.empty()) {
        auto ah = ctx.assocHover.find(hit.text);
        if (ah != ctx.assocHover.end()) value = ah->second;
    }
    if (value.empty()) {
        auto dd = ctx.declDefs.find(hit.text);
        if (dd != ctx.declDefs.end() && !dd->second.empty()) {
            const SourceLoc& l = dd->second.front();
            value = "declared at " + fs::path(l.file).filename().string() + ":" +
                    std::to_string(l.line) + ":" + std::to_string(l.col);
        }
    }
    if (value.empty() && hit.kind == TokKind::Ident) value = builtinHover(hit.text);
    if (value.empty() && hit.kind == TokKind::Ident && hit.text == "dyn") {
        value = "dyn Trait — trait object (vtable-based dynamic dispatch)";
    }
    if (value.empty()) return jnull();
    return jobj({{"contents", jobj({{"kind", jstr("markdown")},
                                    {"value", jstr("```hydrogen\n" + value + "\n```")}})},
                 {"range", makeRange(hit.line - 1, hit.col - 1, hit.col - 1 + hit.len)}});
}

Json handleDefinition(const Json& params, std::map<std::string, std::string>& docs) {
    std::string uri;
    if (auto td = jget(params, "textDocument")) uri = jstrOr(*td, "uri");
    auto pos = jget(params, "position");
    int line0 = pos ? static_cast<int>(jintOr(*pos, "line")) : 0;
    int ch0 = pos ? static_cast<int>(jintOr(*pos, "character")) : 0;
    std::string text = docTextFor(uri, docs);
    if (text.empty()) return jnull();
    TokenHit hit = tokenAt(text, line0, ch0);
    if (!hit.found || hit.kind != TokKind::Ident) return jnull();
    std::string path = normalizePath(uriToPath(uri));
    auto a = analyzeDocument(path, text);
    HoverCtx ctx;
    collectHoverCtx(*a, text, ctx);
    auto cit = ctx.callDefs.find(keyOf(hit.line, hit.col));
    if (cit != ctx.callDefs.end()) {
        const SourceLoc& l = cit->second;
        int endCol = l.col - 1 + static_cast<int>(hit.text.size());
        return jobj({{"uri", jstr(pathToUri(l.file))},
                     {"range", makeRange(l.line - 1, l.col - 1, endCol)}});
    }
    auto it = ctx.declDefs.find(hit.text);
    if (it == ctx.declDefs.end() || it->second.empty()) return jnull();
    // Prefer the nearest preceding declaration in the same file.
    const SourceLoc* best = nullptr;
    for (const SourceLoc& l : it->second) {
        std::string lpath = normalizePath(l.file);
        if (lpath == path && (l.line < hit.line || (l.line == hit.line && l.col <= hit.col))) {
            if (!best || l.line > best->line || (l.line == best->line && l.col > best->col)) {
                best = &l;
            }
        }
    }
    if (!best) {
        for (const SourceLoc& l : it->second) {
            if (normalizePath(l.file) == path) {
                best = &l;
                break;
            }
        }
    }
    if (!best) best = &it->second.front();
    int endCol = best->col - 1 + static_cast<int>(hit.text.size());
    return jobj({{"uri", jstr(pathToUri(best->file))},
                 {"range", makeRange(best->line - 1, best->col - 1, endCol)}});
}

struct CompletionEntry {
    std::string label;
    int kind = 3;
    std::string detail;
};

bool locInFile(const SourceLoc& l, const std::string& path) {
    return normalizePath(l.file) == path;
}

bool isWordChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '_';
}

void addUniqueEntry(std::vector<CompletionEntry>& out, const std::string& label, int kind,
                    const std::string& detail) {
    for (auto& e : out) {
        if (e.label == label) return;
    }
    out.push_back({label, kind, detail});
}

// ---------------------------------------------------------------------------
// Type-driven member completion
// ---------------------------------------------------------------------------

std::string resolveTypeExprName(const TypeExprPtr& te, const Program& prog, int depth = 0) {
    if (!te || depth > 8) return "";
    if (te->kind == TypeExpr::Kind::Dyn) return te->name;
    if (te->kind != TypeExpr::Kind::Named) return "";
    for (auto& al : prog.aliases) {
        if (al && al->name == te->name) return resolveTypeExprName(al->target, prog, depth + 1);
    }
    return te->name;
}

std::string resolveAliasNameString(const std::string& name, const Program& prog) {
    std::string cur = name;
    for (int depth = 0; depth < 8; ++depth) {
        bool changed = false;
        for (auto& al : prog.aliases) {
            if (!al || al->name != cur) continue;
            std::string next = resolveTypeExprName(al->target, prog);
            if (!next.empty() && next != cur) {
                cur = next;
                changed = true;
            }
            break;
        }
        if (!changed) break;
    }
    return cur;
}

std::string implTargetName(const ImplDecl* impl, const Program& prog) {
    if (!impl) return "";
    return resolveTypeExprName(impl->target, prog);
}

std::unordered_map<std::string, TypePtr> implSubstNames(const ImplDecl* impl, const TypePtr& recv) {
    std::unordered_map<std::string, TypePtr> names;
    if (!impl || !recv || impl->type_params.empty() || recv->args.empty()) return names;
    if (!impl->target || impl->target->kind != TypeExpr::Kind::Named) return names;
    const auto& targs = impl->target->args;
    for (size_t i = 0; i < targs.size() && i < recv->args.size(); ++i) {
        if (!targs[i] || targs[i]->kind != TypeExpr::Kind::Named) continue;
        for (auto& tp : impl->type_params) {
            if (tp.name == targs[i]->name) {
                names[tp.name] = recv->args[i];
                break;
            }
        }
    }
    return names;
}

void collectTypeParamSubst(const TypePtr& tIn, const std::unordered_map<std::string, TypePtr>& names,
                           std::unordered_map<long long, TypePtr>& subst, int depth = 0) {
    TypePtr t = pruneType(tIn);
    if (!t || depth > 64) return;
    if (t->kind == TypeKind::TypeParam) {
        auto it = names.find(t->name);
        if (it != names.end()) subst[typeParamKey(t->owner_id, t->index)] = it->second;
        return;
    }
    for (auto& a : t->args) collectTypeParamSubst(a, names, subst, depth + 1);
    if (t->kind == TypeKind::Function && t->ret) collectTypeParamSubst(t->ret, names, subst, depth + 1);
}

std::string fnSignatureSubst(const FnDecl* fn, const TypeView& view,
                             const std::unordered_map<std::string, TypePtr>& names) {
    if (!fn) return "";
    std::unordered_map<long long, TypePtr> subst;
    for (auto& pt : fn->resolved_params) collectTypeParamSubst(pt, names, subst);
    if (fn->resolved_ret) collectTypeParamSubst(fn->resolved_ret, names, subst);
    std::string s = std::string(fn->is_async ? "async " : "") + "fn " + fn->name +
                    typeParamsText(fn->type_params, fn->const_params) + "(";
    for (size_t i = 0; i < fn->params.size(); ++i) {
        if (i) s += ", ";
        const Param& p = fn->params[i];
        if (p.is_self) {
            s += "self";
            continue;
        }
        s += p.name + ": ";
        if (i < fn->resolved_params.size()) s += view.str(substituteType(fn->resolved_params[i], subst));
        else s += "?";
    }
    s += ")";
    if (fn->is_async && fn->async_ret_type) {
        std::string ret = typeExprDisplay(fn->async_ret_type);
        if (ret != "Unit" && !ret.empty()) s += " -> " + ret;
    } else if (fn->resolved_ret) {
        TypePtr rt = pruneType(substituteType(fn->resolved_ret, subst));
        if (rt && rt->kind != TypeKind::Unit) s += " -> " + view.str(rt);
    }
    return s;
}

void addStructFieldItems(const TypePtr& rt, const TypeView& view,
                         std::vector<CompletionEntry>& out) {
    if (!rt || rt->kind != TypeKind::Struct) return;
    if (const StructDecl* sd = view.liveStruct(rt)) {
        std::unordered_map<long long, TypePtr> subst;
        for (size_t i = 0; i < sd->type_params.size() && i < rt->args.size(); ++i) {
            subst[typeParamKey(sd->owner_id, static_cast<int>(i))] = rt->args[i];
        }
        for (size_t i = 0; i < sd->fields.size(); ++i) {
            TypePtr ft = i < sd->resolved_field_types.size()
                             ? substituteType(sd->resolved_field_types[i], subst)
                             : nullptr;
            addUniqueEntry(out, sd->fields[i].name, 5, ft ? view.str(ft) : "?");
        }
        return;
    }
    if (!rt->sdef) return;
    // Builtin iterator-adapter structs (IterPair / Indexed) whose Sema-owned
    // declaration is gone after a failed analysis.
    if (rt->args.size() == 2) {
        addUniqueEntry(out, "first", 5, view.str(rt->args[0]));
        addUniqueEntry(out, "second", 5, view.str(rt->args[1]));
    } else if (rt->args.size() == 1) {
        addUniqueEntry(out, "index", 5, "Int");
        addUniqueEntry(out, "value", 5, view.str(rt->args[0]));
    }
}

void addTraitMethodItems(const TraitDecl* tr, const TypeView& view,
                         std::vector<CompletionEntry>& out) {
    if (!tr) return;
    for (auto& mp : tr->methods) {
        const FnDecl* m = mp.get();
        if (!m) continue;
        addUniqueEntry(out, m->name, 2, "trait " + tr->name + ": " + fnSignature(m, view));
    }
}

void addImplMethodItems(const Program& prog, const std::string& targetName, const TypePtr& recv,
                        const TypeView& view, bool staticOnly,
                        std::vector<CompletionEntry>& out) {
    if (targetName.empty()) return;
    for (int pass = 0; pass < 2; ++pass) {
        for (auto& ip : prog.impls) {
            const ImplDecl* impl = ip.get();
            if (!impl) continue;
            bool isTrait = !impl->trait_name.empty();
            if ((pass == 1) != isTrait) continue;
            if (implTargetName(impl, prog) != targetName) continue;
            auto names = implSubstNames(impl, recv);
            for (auto& mp : impl->methods) {
                const FnDecl* m = mp.get();
                if (!m) continue;
                if (m->is_self_method == staticOnly) continue;
                std::string detail = (isTrait ? "trait " + impl->trait_name + ": " : "") +
                                     fnSignatureSubst(m, view, names);
                addUniqueEntry(out, m->name, 2, detail);
            }
        }
    }
}

void addBuiltinMemberMethods(const TypePtr& rt, const TypeView& view,
                             std::vector<CompletionEntry>& out) {
    auto add = [&](const std::string& name, const std::string& detail) {
        addUniqueEntry(out, name, 2, detail);
    };
    auto argStr = [&](size_t i, const char* fallback) {
        return (i < rt->args.size() && rt->args[i]) ? view.str(rt->args[i])
                                                    : std::string(fallback);
    };
    switch (rt->kind) {
        case TypeKind::String: {
            add("len", "fn len(self) -> Int");
            add("is_empty", "fn is_empty(self) -> Bool");
            add("trim", "fn trim(self) -> String");
            add("split", "fn split(self, sep: String) -> Array<String>");
            add("contains", "fn contains(self, needle: String) -> Bool");
            add("starts_with", "fn starts_with(self, prefix: String) -> Bool");
            add("ends_with", "fn ends_with(self, suffix: String) -> Bool");
            add("replace", "fn replace(self, from: String, to: String) -> String");
            add("to_upper", "fn to_upper(self) -> String");
            add("to_lower", "fn to_lower(self) -> String");
            add("repeat", "fn repeat(self, n: Int) -> String");
            add("parse_int", "fn parse_int(self) -> Option<Int>");
            add("parse_float", "fn parse_float(self) -> Option<Float>");
            add("slice", "fn slice(self, start: Int, end: Int) -> String");
            add("chars", "fn chars(self) -> Array<String>");
            add("iter", "fn iter(self) -> Iterator<String>");
            add("into_iter", "fn into_iter(self) -> Iterator<String>");
            break;
        }
        case TypeKind::Array: {
            std::string t = argStr(0, "T");
            add("len", "fn len(self) -> Int");
            add("is_empty", "fn is_empty(self) -> Bool");
            add("push", "fn push(self, value: " + t + ") -> Unit");
            add("pop", "fn pop(self) -> Option<" + t + ">");
            add("insert", "fn insert(self, index: Int, value: " + t + ") -> Unit");
            add("remove", "fn remove(self, index: Int) -> " + t);
            add("clear", "fn clear(self) -> Unit");
            add("reverse", "fn reverse(self) -> Unit");
            add("sort", "fn sort(self) -> Unit");
            add("contains", "fn contains(self, value: " + t + ") -> Bool");
            add("first", "fn first(self) -> Option<" + t + ">");
            add("last", "fn last(self) -> Option<" + t + ">");
            add("slice", "fn slice(self, start: Int, end: Int) -> Array<" + t + ">");
            add("join", "fn join(self, sep: String) -> String");
            add("map", "fn map<U>(self, f: fn(" + t + ") -> U) -> Array<U>");
            add("filter", "fn filter(self, f: fn(" + t + ") -> Bool) -> Array<" + t + ">");
            add("reduce", "fn reduce<U>(self, init: U, f: fn(U, " + t + ") -> U) -> U");
            add("any", "fn any(self, f: fn(" + t + ") -> Bool) -> Bool");
            add("all", "fn all(self, f: fn(" + t + ") -> Bool) -> Bool");
            add("find", "fn find(self, f: fn(" + t + ") -> Bool) -> Option<" + t + ">");
            add("iter", "fn iter(self) -> Iterator<" + t + ">");
            add("into_iter", "fn into_iter(self) -> Iterator<" + t + ">");
            break;
        }
        case TypeKind::Map: {
            std::string k = argStr(0, "K");
            std::string v = argStr(1, "V");
            add("len", "fn len(self) -> Int");
            add("is_empty", "fn is_empty(self) -> Bool");
            add("insert", "fn insert(self, key: " + k + ", value: " + v + ") -> Unit");
            add("get", "fn get(self, key: " + k + ") -> Option<" + v + ">");
            add("contains_key", "fn contains_key(self, key: " + k + ") -> Bool");
            add("remove", "fn remove(self, key: " + k + ") -> Option<" + v + ">");
            add("clear", "fn clear(self) -> Unit");
            add("keys", "fn keys(self) -> Array<" + k + ">");
            add("values", "fn values(self) -> Array<" + v + ">");
            add("iter", "fn iter(self) -> Iterator<IterPair<" + k + ", " + v + ">>");
            add("into_iter", "fn into_iter(self) -> Iterator<IterPair<" + k + ", " + v + ">>");
            add("keys_iter", "fn keys_iter(self) -> Iterator<" + k + ">");
            add("values_iter", "fn values_iter(self) -> Iterator<" + v + ">");
            break;
        }
        case TypeKind::Set: {
            std::string t = argStr(0, "T");
            add("len", "fn len(self) -> Int");
            add("is_empty", "fn is_empty(self) -> Bool");
            add("insert", "fn insert(self, value: " + t + ") -> Bool");
            add("remove", "fn remove(self, value: " + t + ") -> Bool");
            add("contains", "fn contains(self, value: " + t + ") -> Bool");
            add("clear", "fn clear(self) -> Unit");
            add("values", "fn values(self) -> Array<" + t + ">");
            add("iter", "fn iter(self) -> Iterator<" + t + ">");
            add("into_iter", "fn into_iter(self) -> Iterator<" + t + ">");
            break;
        }
        case TypeKind::Range: {
            add("iter", "fn iter(self) -> Iterator<Int>");
            add("into_iter", "fn into_iter(self) -> Iterator<Int>");
            break;
        }
        case TypeKind::Iterator: {
            std::string t = argStr(0, "T");
            add("next", "fn next(self) -> Option<" + t + ">");
            add("map", "fn map<U>(self, f: fn(" + t + ") -> U) -> Iterator<U>");
            add("filter", "fn filter(self, f: fn(" + t + ") -> Bool) -> Iterator<" + t + ">");
            add("filter_map", "fn filter_map<U>(self, f: fn(" + t + ") -> Option<U>) -> Iterator<U>");
            add("take", "fn take(self, n: Int) -> Iterator<" + t + ">");
            add("skip", "fn skip(self, n: Int) -> Iterator<" + t + ">");
            add("zip", "fn zip<U>(self, other: Iterator<U>) -> Iterator<IterPair<" + t + ", U>>");
            add("enumerate", "fn enumerate(self) -> Iterator<Indexed<" + t + ">>");
            add("chain", "fn chain(self, other: Iterator<" + t + ">) -> Iterator<" + t + ">");
            add("rev", "fn rev(self) -> Iterator<" + t + ">");
            add("into_iter", "fn into_iter(self) -> Iterator<" + t + ">");
            add("collect", "fn collect(self) -> Array<" + t + ">");
            add("count", "fn count(self) -> Int");
            add("any", "fn any(self, f: fn(" + t + ") -> Bool) -> Bool");
            add("all", "fn all(self, f: fn(" + t + ") -> Bool) -> Bool");
            add("find", "fn find(self, f: fn(" + t + ") -> Bool) -> Option<" + t + ">");
            add("fold", "fn fold<U>(self, init: U, f: fn(U, " + t + ") -> U) -> U");
            add("reduce", "fn reduce<U>(self, init: U, f: fn(U, " + t + ") -> U) -> U");
            add("last", "fn last(self) -> Option<" + t + ">");
            add("nth", "fn nth(self, n: Int) -> Option<" + t + ">");
            break;
        }
        case TypeKind::Box: {
            std::string t = argStr(0, "T");
            add("get", "fn get(self) -> " + t);
            add("set", "fn set(self, value: " + t + ") -> Unit");
            break;
        }
        case TypeKind::Channel: {
            std::string t = argStr(0, "T");
            add("send", "fn send(self, value: " + t + ") -> Unit");
            add("try_send", "fn try_send(self, value: " + t + ") -> Bool");
            add("recv", "fn recv(self) -> " + t);
            add("try_recv", "fn try_recv(self) -> Option<" + t + ">");
            add("close", "fn close(self) -> Unit");
            add("is_closed", "fn is_closed(self) -> Bool");
            add("is_empty", "fn is_empty(self) -> Bool");
            add("len", "fn len(self) -> Int");
            break;
        }
        case TypeKind::JoinHandle: {
            add("join", "fn join(self) -> Unit");
            break;
        }
        case TypeKind::Json: {
            add("is_null", "fn is_null(self) -> Bool");
            add("is_bool", "fn is_bool(self) -> Bool");
            add("is_int", "fn is_int(self) -> Bool");
            add("is_float", "fn is_float(self) -> Bool");
            add("is_string", "fn is_string(self) -> Bool");
            add("is_array", "fn is_array(self) -> Bool");
            add("is_object", "fn is_object(self) -> Bool");
            add("as_bool", "fn as_bool(self) -> Option<Bool>");
            add("as_int", "fn as_int(self) -> Option<Int>");
            add("as_float", "fn as_float(self) -> Option<Float>");
            add("as_string", "fn as_string(self) -> Option<String>");
            add("as_array", "fn as_array(self) -> Option<Array<Json>>");
            add("as_object", "fn as_object(self) -> Option<Map<String, Json>>");
            add("get", "fn get(self, key: String) -> Option<Json>");
            add("at", "fn at(self, index: Int) -> Option<Json>");
            add("len", "fn len(self) -> Int");
            add("to_string", "fn to_string(self) -> String");
            add("to_pretty", "fn to_pretty(self) -> String");
            break;
        }
        case TypeKind::Mutex: {
            std::string t = argStr(0, "T");
            add("lock", "fn lock(self) -> MutexGuard<" + t + ">");
            add("try_lock", "fn try_lock(self) -> Option<MutexGuard<" + t + ">>");
            add("with", "fn with(self, f: fn(" + t + ") -> " + t + ") -> " + t);
            break;
        }
        case TypeKind::MutexGuard: {
            std::string t = argStr(0, "T");
            add("get", "fn get(self) -> " + t);
            add("set", "fn set(self, value: " + t + ") -> Unit");
            add("unlock", "fn unlock(self) -> Unit");
            break;
        }
        case TypeKind::RwLock: {
            std::string t = argStr(0, "T");
            add("read", "fn read(self) -> RwReadGuard<" + t + ">");
            add("write", "fn write(self) -> RwWriteGuard<" + t + ">");
            add("try_read", "fn try_read(self) -> Option<RwReadGuard<" + t + ">>");
            add("try_write", "fn try_write(self) -> Option<RwWriteGuard<" + t + ">>");
            break;
        }
        case TypeKind::RwReadGuard: {
            std::string t = argStr(0, "T");
            add("get", "fn get(self) -> " + t);
            add("unlock", "fn unlock(self) -> Unit");
            break;
        }
        case TypeKind::RwWriteGuard: {
            std::string t = argStr(0, "T");
            add("get", "fn get(self) -> " + t);
            add("set", "fn set(self, value: " + t + ") -> Unit");
            add("unlock", "fn unlock(self) -> Unit");
            break;
        }
        case TypeKind::Condvar: {
            add("wait", "fn wait(self, guard: MutexGuard<T>) -> MutexGuard<T>");
            add("notify_one", "fn notify_one(self) -> Unit");
            add("notify_all", "fn notify_all(self) -> Unit");
            break;
        }
        case TypeKind::Once: {
            add("call_once", "fn call_once(self, f: fn() -> Unit) -> Unit");
            add("is_done", "fn is_done(self) -> Bool");
            break;
        }
        case TypeKind::Ordering: {
            break;
        }
        case TypeKind::Atomic: {
            bool isBool = rt->atomic_kind == AtomicKind::Bool;
            std::string ty = isBool ? "Bool" : "Int";
            add("load", "fn load(self, order: Ordering) -> " + ty);
            add("store", "fn store(self, value: " + ty + ", order: Ordering) -> Unit");
            add("swap", "fn swap(self, value: " + ty + ", order: Ordering) -> " + ty);
            add("compare_exchange", "fn compare_exchange(self, current: " + ty + ", new: " + ty +
                                        ", success: Ordering, failure: Ordering) -> Result<" + ty + ", " + ty + ">");
            add("compare_exchange_weak", "fn compare_exchange_weak(self, current: " + ty + ", new: " + ty +
                                             ", success: Ordering, failure: Ordering) -> Result<" + ty + ", " + ty + ">");
            if (!isBool) {
                add("fetch_add", "fn fetch_add(self, value: Int, order: Ordering) -> Int");
                add("fetch_sub", "fn fetch_sub(self, value: Int, order: Ordering) -> Int");
                add("fetch_and", "fn fetch_and(self, value: Int, order: Ordering) -> Int");
                add("fetch_or", "fn fetch_or(self, value: Int, order: Ordering) -> Int");
                add("fetch_xor", "fn fetch_xor(self, value: Int, order: Ordering) -> Int");
            }
            break;
        }
        case TypeKind::Int: {
            add("abs", "fn abs(self) -> Int");
            add("to_float", "fn to_float(self) -> Float");
            add("to_string", "fn to_string(self) -> String");
            break;
        }
        case TypeKind::Float: {
            add("abs", "fn abs(self) -> Float");
            add("sqrt", "fn sqrt(self) -> Float");
            add("floor", "fn floor(self) -> Float");
            add("ceil", "fn ceil(self) -> Float");
            add("round", "fn round(self) -> Float");
            add("sin", "fn sin(self) -> Float");
            add("cos", "fn cos(self) -> Float");
            add("tan", "fn tan(self) -> Float");
            add("log", "fn log(self) -> Float");
            add("exp", "fn exp(self) -> Float");
            add("pow", "fn pow(self, y: Float) -> Float");
            add("to_int", "fn to_int(self) -> Int");
            add("to_string", "fn to_string(self) -> String");
            break;
        }
        case TypeKind::Bool: {
            add("to_string", "fn to_string(self) -> String");
            add("to_int", "fn to_int(self) -> Int");
            break;
        }
        case TypeKind::Pointer: {
            std::string t = argStr(0, "T");
            add("is_null", "fn is_null(self) -> Bool");
            add("add", "fn add(self, n: Int) -> " + view.str(rt));
            add("sub", "fn sub(self, n: Int) -> " + view.str(rt));
            add("offset", "fn offset(self, n: Int) -> " + view.str(rt));
            add("byte_add", "fn byte_add(self, n: Int) -> " + view.str(rt));
            add("byte_sub", "fn byte_sub(self, n: Int) -> " + view.str(rt));
            add("read", "fn read(self) -> " + t);
            add("read_volatile", "fn read_volatile(self) -> " + t);
            add("write", "fn write(self, value: " + t + ") -> Unit");
            add("write_volatile", "fn write_volatile(self, value: " + t + ") -> Unit");
            break;
        }
        default:
            break;
    }
    if (view.isOption(rt)) {
        std::string t = argStr(0, "T");
        add("is_some", "fn is_some(self) -> Bool");
        add("is_none", "fn is_none(self) -> Bool");
        add("unwrap", "fn unwrap(self) -> " + t);
        add("unwrap_or", "fn unwrap_or(self, default: " + t + ") -> " + t);
        add("expect", "fn expect(self, message: String) -> " + t);
        add("map", "fn map<U>(self, f: fn(" + t + ") -> U) -> Option<U>");
        add("and_then", "fn and_then<U>(self, f: fn(" + t + ") -> Option<U>) -> Option<U>");
    } else if (view.isResult(rt)) {
        std::string t = argStr(0, "T");
        std::string e = argStr(1, "E");
        add("is_ok", "fn is_ok(self) -> Bool");
        add("is_err", "fn is_err(self) -> Bool");
        add("unwrap", "fn unwrap(self) -> " + t);
        add("unwrap_err", "fn unwrap_err(self) -> " + e);
        add("unwrap_or", "fn unwrap_or(self, default: " + t + ") -> " + t);
        add("expect", "fn expect(self, message: String) -> " + t);
        add("map", "fn map<U>(self, f: fn(" + t + ") -> U) -> Result<U, " + e + ">");
        add("map_err", "fn map_err<F>(self, f: fn(" + e + ") -> F) -> Result<" + t + ", F>");
    }
}

void collectMemberItems(const Program& prog, const SemaResult* sema, const TypePtr& recvIn,
                        std::vector<CompletionEntry>& out) {
    TypeView view = TypeView::make(&prog, sema);
    TypePtr rt = pruneType(recvIn);
    if (!rt) return;
    if (rt->kind == TypeKind::Dyn) {
        if (rt->tdef) addTraitMethodItems(rt->tdef, view, out);
        return;
    }
    if (rt->kind == TypeKind::TypeParam || rt->kind == TypeKind::Projection) {
        for (const TraitRef& boundRef : rt->bounds) {
            if (boundRef.trait) addTraitMethodItems(boundRef.trait, view, out);
        }
        return;
    }
    if (rt->kind == TypeKind::Struct) {
        addStructFieldItems(rt, view, out);
        addImplMethodItems(prog, view.baseName(rt), rt, view, false, out);
        return;
    }
    if (rt->kind == TypeKind::Enum) {
        if (view.isOption(rt) || view.isResult(rt)) {
            addBuiltinMemberMethods(rt, view, out);
            return;
        }
        addImplMethodItems(prog, view.baseName(rt), rt, view, false, out);
        return;
    }
    addBuiltinMemberMethods(rt, view, out);
    addImplMethodItems(prog, view.baseName(rt), rt, view, false, out);
}

std::string memberHoverText(const Program& prog, const SemaResult* sema, const TypePtr& recv,
                            const std::string& name) {
    std::vector<CompletionEntry> items;
    collectMemberItems(prog, sema, recv, items);
    for (auto& it : items) {
        if (it.label == name) return it.detail;
    }
    return "";
}

// ---------------------------------------------------------------------------
// Path completion after `Type::`
// ---------------------------------------------------------------------------

void addStaticImplItems(const Program& prog, const std::string& targetName, const TypeView& view,
                        std::vector<CompletionEntry>& out) {
    if (targetName.empty()) return;
    std::unordered_map<std::string, TypePtr> noNames;
    for (int pass = 0; pass < 2; ++pass) {
        for (auto& ip : prog.impls) {
            const ImplDecl* impl = ip.get();
            if (!impl) continue;
            bool isTrait = !impl->trait_name.empty();
            if ((pass == 1) != isTrait) continue;
            if (implTargetName(impl, prog) != targetName) continue;
            for (auto& mp : impl->methods) {
                const FnDecl* m = mp.get();
                if (!m || m->is_self_method) continue;
                std::string detail = (isTrait ? "trait " + impl->trait_name + ": " : "") +
                                     fnSignatureSubst(m, view, noNames);
                addUniqueEntry(out, m->name, 2, detail);
            }
        }
    }
}

void addVariantItems(const EnumDecl* ed, const TypeView& view, std::vector<CompletionEntry>& out) {
    if (!ed) return;
    for (auto& v : ed->variants) {
        std::string detail = "enum variant of " + ed->name;
        if (!v.resolved_types.empty()) {
            detail += "(";
            for (size_t i = 0; i < v.resolved_types.size(); ++i) {
                if (i) detail += ", ";
                detail += view.str(v.resolved_types[i]);
            }
            detail += ")";
        }
        addUniqueEntry(out, v.name, 20, detail);
    }
}

void collectPathItems(const Program& prog, const SemaResult* sema, const std::string& qualifier,
                      const TokenIndex& ti, int curLine, int curCol,
                      std::vector<CompletionEntry>& out) {
    TypeView view = TypeView::make(&prog, sema);
    SrcPos cur{curLine, curCol};
    if (qualifier == "Self") {
        bool found = false;
        for (auto& ip : prog.impls) {
            if (!ti.valid) break;
            SrcPos s = posOf(ip->loc);
            SrcPos e = braceBodyEnd(ti, s);
            if (!posInSpan(cur, s, e)) continue;
            found = true;
            for (auto& mp : ip->methods) {
                const FnDecl* m = mp.get();
                if (!m || m->is_self_method) continue;
                addUniqueEntry(out, m->name, 2, fnSignatureSubst(m, view, {}));
            }
            if (!ip->trait_name.empty()) {
                for (auto& tp : prog.traits) {
                    if (tp->name != ip->trait_name) continue;
                    for (auto& a : tp->assoc_types) {
                        addUniqueEntry(out, a.name, 26,
                                       "associated type " + tp->name + "::" + a.name);
                    }
                    break;
                }
            }
            addStaticImplItems(prog, implTargetName(ip.get(), prog), view, out);
            break;
        }
        if (!found) {
            for (auto& tp : prog.traits) {
                if (!ti.valid) break;
                SrcPos s = posOf(tp->loc);
                SrcPos e = braceBodyEnd(ti, s);
                if (!posInSpan(cur, s, e)) continue;
                for (auto& a : tp->assoc_types) {
                    addUniqueEntry(out, a.name, 26, "associated type " + tp->name + "::" + a.name);
                }
                break;
            }
        }
        return;
    }
    std::string q = resolveAliasNameString(qualifier, prog);
    for (auto& ep : prog.enums) {
        if (ep->name != q) continue;
        addVariantItems(ep.get(), view, out);
        addStaticImplItems(prog, ep->name, view, out);
        return;
    }
    for (auto& sp : prog.structs) {
        if (sp->name != q) continue;
        addStaticImplItems(prog, sp->name, view, out);
        return;
    }
    for (auto& tp : prog.traits) {
        if (tp->name != q) continue;
        for (auto& a : tp->assoc_types) {
            addUniqueEntry(out, a.name, 26, "associated type " + tp->name + "::" + a.name);
        }
        return;
    }
    if (q == "Option") {
        addUniqueEntry(out, "Some", 20, "Option::Some(T)");
        addUniqueEntry(out, "None", 20, "Option::None");
        return;
    }
    if (q == "Result") {
        addUniqueEntry(out, "Ok", 20, "Result::Ok(T)");
        addUniqueEntry(out, "Err", 20, "Result::Err(E)");
        return;
    }
    if (q == "Box") {
        addUniqueEntry(out, "new", 2, "fn Box::new<T>(value: T) -> Box<T>");
        return;
    }
    if (q == "Mutex") {
        addUniqueEntry(out, "new", 2, "fn Mutex::new<T>(value: T) -> Mutex<T>");
        return;
    }
    if (q == "RwLock") {
        addUniqueEntry(out, "new", 2, "fn RwLock::new<T>(value: T) -> RwLock<T>");
        return;
    }
    if (q == "Condvar") {
        addUniqueEntry(out, "new", 2, "fn Condvar::new() -> Condvar");
        return;
    }
    if (q == "Once") {
        addUniqueEntry(out, "new", 2, "fn Once::new() -> Once");
        return;
    }
    if (q == "Set") {
        addUniqueEntry(out, "new", 2, "fn Set::new<T>() -> Set<T>");
        return;
    }
    if (q == "Map") {
        addUniqueEntry(out, "new", 2, "fn Map::new<K, V>() -> Map<K, V>");
        return;
    }
    if (q == "Ordering") {
        addUniqueEntry(out, "Relaxed", 21, "Ordering::Relaxed");
        addUniqueEntry(out, "Acquire", 21, "Ordering::Acquire");
        addUniqueEntry(out, "Release", 21, "Ordering::Release");
        addUniqueEntry(out, "AcqRel", 21, "Ordering::AcqRel");
        addUniqueEntry(out, "SeqCst", 21, "Ordering::SeqCst");
        return;
    }
    if (q == "AtomicBool" || q == "AtomicU8" || q == "AtomicU16" || q == "AtomicU32" ||
        q == "AtomicU64" || q == "AtomicUsize") {
        std::string valTy = (q == "AtomicBool") ? "Bool" : "Int";
        addUniqueEntry(out, "new", 2, "fn " + q + "::new(value: " + valTy + ") -> " + q);
        return;
    }
    // A trait/struct/enum reachable only through an impl target alias has been
    // handled above; unknown qualifiers intentionally produce no completions.
}

// ---------------------------------------------------------------------------
// Struct literal / struct pattern field completion
// ---------------------------------------------------------------------------

struct FieldCompletionCtx {
    bool ok = false;
    std::string structName;
    std::vector<std::string> used;
};

FieldCompletionCtx detectStructLiteralFieldCtx(const std::string& text, const std::string& path,
                                               int line0, int ch0, int wstart, int col,
                                               const std::string& prefix) {
    FieldCompletionCtx fc;
    TokenIndex ti = buildTokenIndex(text, path);
    if (!ti.valid || ti.toks.empty()) return fc;
    SrcPos cur{line0 + 1, ch0 + 1};
    int idx = ti.findAtOrAfter(cur);
    int lastBefore = idx - 1;
    if (lastBefore < 0) return fc;
    int effPrev = lastBefore;
    int endIdx = lastBefore;
    const Token& lt = ti.toks[lastBefore];
    SrcPos ls = ti.start(lastBefore);
    SrcPos le = ti.end(lastBefore);
    bool currentWord = lt.kind == TokKind::Ident && posLE(ls, cur) && posLE(cur, le) &&
                       !prefix.empty() && lt.text.size() >= prefix.size() &&
                       lt.text.compare(0, prefix.size(), prefix) == 0;
    if (currentWord) {
        effPrev = lastBefore - 1;
        endIdx = lastBefore - 1;
    }
    if (effPrev < 0) return fc;
    TokKind pk = ti.toks[effPrev].kind;
    if (pk != TokKind::LBrace && pk != TokKind::Comma) return fc;
    int depth = 0;
    int brace = -1;
    for (int i = effPrev; i >= 0; --i) {
        TokKind k = ti.toks[i].kind;
        if (k == TokKind::RParen || k == TokKind::RBracket || k == TokKind::RBrace) {
            ++depth;
            continue;
        }
        if (k == TokKind::LParen || k == TokKind::LBracket || k == TokKind::LBrace) {
            if (depth > 0) {
                --depth;
                continue;
            }
            if (k == TokKind::LBrace) brace = i;
            break;
        }
    }
    if (brace <= 0) return fc;
    int nameIdx = brace - 1;
    if (ti.toks[nameIdx].kind != TokKind::Ident) return fc;
    if (nameIdx > 0) {
        TokKind bk = ti.toks[nameIdx - 1].kind;
        switch (bk) {
            case TokKind::KwImpl:
            case TokKind::KwStruct:
            case TokKind::KwEnum:
            case TokKind::KwTrait:
            case TokKind::KwMatch:
            case TokKind::KwWhile:
            case TokKind::KwIf:
            case TokKind::KwFor:
            case TokKind::KwIn:
            case TokKind::KwFn:
            case TokKind::KwLoop:
            case TokKind::KwElse:
            case TokKind::KwTest:
            case TokKind::KwExtern:
            case TokKind::KwConst:
            case TokKind::KwType:
            case TokKind::Arrow:
                return fc;
            default:
                break;
        }
        if (ti.toks[nameIdx - 1].text == "unsafe") return fc;
    }
    int braceDepth = 0;
    int paren = 0;
    int brack = 0;
    for (int j = brace + 1; j <= endIdx && j < ti.size(); ++j) {
        TokKind k = ti.toks[j].kind;
        if (k == TokKind::LBrace) ++braceDepth;
        else if (k == TokKind::RBrace) {
            if (braceDepth == 0) break;
            --braceDepth;
        } else if (k == TokKind::LParen) ++paren;
        else if (k == TokKind::RParen) {
            if (paren > 0) --paren;
        } else if (k == TokKind::LBracket) ++brack;
        else if (k == TokKind::RBracket) {
            if (brack > 0) --brack;
        }
        if (braceDepth != 0 || paren != 0 || brack != 0) continue;
        if (k != TokKind::Ident) continue;
        bool prevSep = j == brace + 1 || ti.toks[j - 1].kind == TokKind::Comma ||
                       ti.toks[j - 1].kind == TokKind::LBrace;
        bool nextColon = j + 1 < ti.size() && ti.toks[j + 1].kind == TokKind::Colon;
        bool nextEnd = j == endIdx || (j + 1 < ti.size() &&
                                       (ti.toks[j + 1].kind == TokKind::Comma ||
                                        ti.toks[j + 1].kind == TokKind::RBrace));
        if (nextColon || (prevSep && nextEnd)) {
            bool dup = false;
            for (auto& u : fc.used) {
                if (u == ti.toks[j].text) {
                    dup = true;
                    break;
                }
            }
            if (!dup) fc.used.push_back(ti.toks[j].text);
        }
    }
    fc.ok = true;
    fc.structName = ti.toks[nameIdx].text;
    (void)wstart;
    (void)col;
    return fc;
}

// ---------------------------------------------------------------------------
// Probe receiver type for a `receiver.` completion
// ---------------------------------------------------------------------------

ExprPtr findExprInBlock(const BlockPtr& b, const std::string& path, int line1, int col1,
                        Expr::Kind kind, int depth = 0);

ExprPtr findExprNodeFull(const ExprPtr& e, const std::string& path, int line1, int col1,
                         Expr::Kind kind, int depth = 0) {
    if (!e || depth > 400) return nullptr;
    if (e->kind == kind && e->loc.line == line1 && e->loc.col == col1 && locInFile(e->loc, path)) {
        return e;
    }
    ExprPtr r;
    if ((r = findExprNodeFull(e->a, path, line1, col1, kind, depth + 1))) return r;
    if ((r = findExprNodeFull(e->b, path, line1, col1, kind, depth + 1))) return r;
    if ((r = findExprNodeFull(e->c, path, line1, col1, kind, depth + 1))) return r;
    for (auto& x : e->args) {
        if ((r = findExprNodeFull(x, path, line1, col1, kind, depth + 1))) return r;
    }
    for (auto& pr : e->pairs) {
        if ((r = findExprNodeFull(pr.first, path, line1, col1, kind, depth + 1))) return r;
        if ((r = findExprNodeFull(pr.second, path, line1, col1, kind, depth + 1))) return r;
    }
    for (auto& f : e->fields) {
        if ((r = findExprNodeFull(f.second, path, line1, col1, kind, depth + 1))) return r;
    }
    for (auto& arm : e->arms) {
        if ((r = findExprNodeFull(arm.guard, path, line1, col1, kind, depth + 1))) return r;
        if ((r = findExprNodeFull(arm.body, path, line1, col1, kind, depth + 1))) return r;
    }
    if ((r = findExprNodeFull(e->lambda_body, path, line1, col1, kind, depth + 1))) return r;
    if (e->block) {
        if ((r = findExprInBlock(e->block, path, line1, col1, kind, depth + 1))) return r;
    }
    return nullptr;
}

ExprPtr findExprInBlock(const BlockPtr& b, const std::string& path, int line1, int col1,
                        Expr::Kind kind, int depth) {
    if (!b || depth > 400) return nullptr;
    ExprPtr r;
    for (auto& s : b->stmts) {
        if (!s) continue;
        if ((r = findExprNodeFull(s->expr, path, line1, col1, kind, depth + 1))) return r;
        if ((r = findExprNodeFull(s->target, path, line1, col1, kind, depth + 1))) return r;
        if ((r = findExprNodeFull(s->value, path, line1, col1, kind, depth + 1))) return r;
        if ((r = findExprNodeFull(s->iter_expr, path, line1, col1, kind, depth + 1))) return r;
        if ((r = findExprInBlock(s->block, path, line1, col1, kind, depth + 1))) return r;
    }
    if (b->tail) return findExprNodeFull(b->tail, path, line1, col1, kind, depth + 1);
    return nullptr;
}

ExprPtr findExprAtLoc(const Program& prog, const std::string& path, int line1, int col1,
                      Expr::Kind kind) {
    for (auto& fp : prog.functions) {
        if (!fp || !locInFile(fp->loc, path)) continue;
        ExprPtr r = findExprInBlock(fp->body, path, line1, col1, kind);
        if (r) return r;
    }
    for (auto& ip : prog.impls) {
        if (!ip || !locInFile(ip->loc, path)) continue;
        for (auto& mp : ip->methods) {
            if (!mp || !locInFile(mp->loc, path)) continue;
            ExprPtr r = findExprInBlock(mp->body, path, line1, col1, kind);
            if (r) return r;
        }
    }
    for (auto& tp : prog.traits) {
        if (!tp || !locInFile(tp->loc, path)) continue;
        for (auto& mp : tp->methods) {
            if (!mp || !locInFile(mp->loc, path)) continue;
            ExprPtr r = findExprInBlock(mp->body, path, line1, col1, kind);
            if (r) return r;
        }
    }
    for (auto& cp : prog.consts) {
        if (!cp || !locInFile(cp->loc, path)) continue;
        ExprPtr r = findExprNodeFull(cp->value, path, line1, col1, kind);
        if (r) return r;
    }
    for (auto& t : prog.tests) {
        if (!t || !locInFile(t->loc, path)) continue;
        ExprPtr r = findExprInBlock(t->body, path, line1, col1, kind);
        if (r) return r;
    }
    return nullptr;
}

TypePtr findProbeReceiverType(const Program& prog, const std::string& path, int line1, int dotCol1) {
    ExprPtr field = findExprAtLoc(prog, path, line1, dotCol1, Expr::Kind::Field);
    if (!field || !field->a || !field->a->type) return nullptr;
    return field->a->type;
}

// ---------------------------------------------------------------------------
// Scope-aware local/pattern binding completion
// ---------------------------------------------------------------------------

struct ScopeWalker {
    const TokenIndex& ti;
    const TypeView& view;
    SrcPos cursor;
    std::vector<CompletionEntry>& out;
    int depth = 0;

    bool inExpr(const ExprPtr& e) const {
        if (!e) return false;
        return posInSpan(cursor, posOf(e->loc), exprEndPos(ti, e));
    }
    bool inBlock(const BlockPtr& b) const {
        if (!b) return false;
        return posInSpan(cursor, posOf(b->loc), blockEndPos(ti, b));
    }
    void addBinding(const std::string& name, const std::string& detail) {
        if (name.empty()) return;
        addUniqueEntry(out, name, 6, detail);
    }
    void addLet(const StmtPtr& s) {
        if (!s || s->name.empty()) return;
        std::string detail = s->resolved_type ? view.str(s->resolved_type) : "?";
        addBinding(s->name, detail);
    }
    void addPattern(const PatternPtr& p) {
        if (!p) return;
        if (p->kind == Pattern::Kind::Binding) {
            std::string detail = p->type ? view.str(p->type) : "?";
            addBinding(p->name, detail);
            return;
        }
        if (p->kind == Pattern::Kind::Struct && !p->struct_fields.empty()) {
            for (auto& f : p->struct_fields) addPattern(f.second);
            return;
        }
        for (auto& a : p->args) addPattern(a);
        if (p->kind == Pattern::Kind::Array && p->rest_has_binding && !p->rest_name.empty() &&
            p->rest_name != "_") {
            addBinding(p->rest_name, p->type ? view.str(p->type) : "Array<?>");
        }
    }
    void walkBlock(const BlockPtr& b) {
        if (!b || depth > 250) return;
        ++depth;
        bool done = false;
        for (auto& s : b->stmts) {
            if (!s) continue;
            SrcPos sstart = posOf(s->loc);
            if (posLT(cursor, sstart)) {
                done = true;
                break;
            }
            SrcPos send = stmtEndPos(ti, s);
            bool inside = posLE(cursor, send);
            if (s->kind == Stmt::Kind::Let || s->kind == Stmt::Kind::Var) {
                addLet(s);
                if (inside) {
                    if (s->expr && inExpr(s->expr)) walkExpr(s->expr);
                    done = true;
                    break;
                }
                continue;
            }
            if (inside) {
                walkStmt(s);
                done = true;
                break;
            }
        }
        if (!done && b->tail && inExpr(b->tail)) walkExpr(b->tail);
        --depth;
    }
    void walkStmt(const StmtPtr& s) {
        if (!s || depth > 250) return;
        switch (s->kind) {
            case Stmt::Kind::Let:
            case Stmt::Kind::Var:
                if (s->expr && inExpr(s->expr)) walkExpr(s->expr);
                break;
            case Stmt::Kind::Expr:
                if (s->expr && inExpr(s->expr)) walkExpr(s->expr);
                break;
            case Stmt::Kind::Assign:
                if (s->target && inExpr(s->target)) walkExpr(s->target);
                if (s->value && inExpr(s->value)) walkExpr(s->value);
                break;
            case Stmt::Kind::Return:
                if (s->expr && inExpr(s->expr)) walkExpr(s->expr);
                break;
            case Stmt::Kind::While:
                if (s->expr && inExpr(s->expr)) walkExpr(s->expr);
                else if (inBlock(s->block)) walkBlock(s->block);
                break;
            case Stmt::Kind::For:
                if (s->iter_expr && inExpr(s->iter_expr)) walkExpr(s->iter_expr);
                else if (inBlock(s->block)) {
                    std::string detail = s->iter_type ? view.str(s->iter_type) : "?";
                    addBinding(s->iter_name, detail);
                    walkBlock(s->block);
                }
                break;
            case Stmt::Kind::Loop:
            case Stmt::Kind::Block:
                if (inBlock(s->block)) walkBlock(s->block);
                break;
            default:
                break;
        }
    }
    void walkExpr(const ExprPtr& e) {
        if (!e || depth > 250) return;
        ++depth;
        switch (e->kind) {
            case Expr::Kind::Block:
                if (inBlock(e->block)) walkBlock(e->block);
                break;
            case Expr::Kind::If:
                if (e->a && inExpr(e->a)) walkExpr(e->a);
                else if (inBlock(e->block)) walkBlock(e->block);
                else if (e->c && inExpr(e->c)) walkExpr(e->c);
                break;
            case Expr::Kind::Match:
                walkMatch(e);
                break;
            case Expr::Kind::Lambda:
                if (inExpr(e->lambda_body) || inBlock(e->block)) {
                    for (size_t i = 0; i < e->lambda_params.size(); ++i) {
                        std::string detail = "?";
                        if (i < e->lambda_param_types.size() && e->lambda_param_types[i]) {
                            detail = view.str(e->lambda_param_types[i]);
                        } else if (e->lambda_params[i].type) {
                            detail = e->lambda_params[i].type->name;
                        }
                        addBinding(e->lambda_params[i].name, detail);
                    }
                    if (e->lambda_is_block && e->block) walkBlock(e->block);
                    else if (e->lambda_body) walkExpr(e->lambda_body);
                }
                break;
            default:
                if (e->a && inExpr(e->a)) walkExpr(e->a);
                if (e->b && inExpr(e->b)) walkExpr(e->b);
                if (e->c && inExpr(e->c)) walkExpr(e->c);
                for (auto& x : e->args) {
                    if (inExpr(x)) {
                        walkExpr(x);
                        break;
                    }
                }
                for (auto& pr : e->pairs) {
                    if (inExpr(pr.first)) walkExpr(pr.first);
                    else if (inExpr(pr.second)) walkExpr(pr.second);
                }
                for (auto& f : e->fields) {
                    if (inExpr(f.second)) walkExpr(f.second);
                }
                if (e->block && inBlock(e->block)) walkBlock(e->block);
                if (e->lambda_body && inExpr(e->lambda_body)) walkExpr(e->lambda_body);
                break;
        }
        --depth;
    }
    void walkMatch(const ExprPtr& e) {
        if (e->a && inExpr(e->a)) {
            walkExpr(e->a);
            return;
        }
        bool sugar = e->match_sugar != Expr::MatchSugar::None;
        SrcPos matchEnd = exprEndPos(ti, e);
        for (size_t i = 0; i < e->arms.size(); ++i) {
            const MatchArm& arm = e->arms[i];
            SrcPos astart = arm.pattern ? posOf(arm.pattern->loc) : posOf(e->loc);
            SrcPos aend = matchEnd;
            if (arm.synthetic) {
                astart = arm.body ? posOf(arm.body->loc) : matchEnd;
                aend = arm.body ? exprEndPos(ti, arm.body) : matchEnd;
            } else if (sugar) {
                aend = arm.body ? exprEndPos(ti, arm.body) : matchEnd;
            } else if (i + 1 < e->arms.size() && e->arms[i + 1].pattern &&
                       !e->arms[i + 1].synthetic) {
                aend = posOf(e->arms[i + 1].pattern->loc);
            }
            if (!posInSpan(cursor, astart, aend)) continue;
            if (arm.pattern) addPattern(arm.pattern);
            if (arm.guard && inExpr(arm.guard)) {
                walkExpr(arm.guard);
            } else if (arm.body && inExpr(arm.body)) {
                if (arm.body->kind == Expr::Kind::Block) walkBlock(arm.body->block);
                else walkExpr(arm.body);
            }
            break;
        }
    }
};

void collectVisibleLocals(const Analysis& a, const std::string& path, const std::string& text,
                          int curLine, int curCol, std::vector<CompletionEntry>& out) {
    if (!a.parsed) return;
    TokenIndex ti = buildTokenIndex(text, path);
    if (!ti.valid) return;
    TypeView view = TypeView::from(a);
    SrcPos cur{curLine, curCol};
    const Program& prog = a.prog;
    auto runBody = [&](const BlockPtr& body, const std::vector<Param>& params,
                       const std::vector<TypePtr>& resolvedParams) {
        if (!body) return;
        if (!posInSpan(cur, posOf(body->loc), blockEndPos(ti, body))) return;
        ScopeWalker w{ti, view, cur, out};
        for (size_t i = 0; i < params.size(); ++i) {
            const Param& p = params[i];
            std::string nm = p.is_self ? "self" : p.name;
            std::string detail = i < resolvedParams.size() && resolvedParams[i]
                                     ? view.str(resolvedParams[i])
                                     : "?";
            w.addBinding(nm, detail);
        }
        w.walkBlock(body);
    };
    for (auto& fp : prog.functions) {
        if (!fp || !locInFile(fp->loc, path)) continue;
        runBody(fp->body, fp->params, fp->resolved_params);
    }
    for (auto& ip : prog.impls) {
        if (!ip || !locInFile(ip->loc, path)) continue;
        for (auto& mp : ip->methods) {
            if (!mp || !locInFile(mp->loc, path)) continue;
            runBody(mp->body, mp->params, mp->resolved_params);
        }
    }
    for (auto& tp : prog.traits) {
        if (!tp || !locInFile(tp->loc, path)) continue;
        for (auto& mp : tp->methods) {
            if (!mp || !locInFile(mp->loc, path)) continue;
            runBody(mp->body, mp->params, mp->resolved_params);
        }
    }
    for (auto& t : prog.tests) {
        if (!t || !locInFile(t->loc, path)) continue;
        runBody(t->body, {}, {});
    }
}

Json handleCompletion(const Json& params, std::map<std::string, std::string>& docs) {
    std::string uri;
    if (auto td = jget(params, "textDocument")) uri = jstrOr(*td, "uri");
    auto pos = jget(params, "position");
    int line0 = pos ? static_cast<int>(jintOr(*pos, "line")) : 0;
    int ch0 = pos ? static_cast<int>(jintOr(*pos, "character")) : 0;
    std::string text = docTextFor(uri, docs);
    if (text.empty()) return jarr({});
    std::string path = normalizePath(uriToPath(uri));
    // Current line and identifier prefix before the cursor.
    size_t ls = lineStartOffset(text, line0);
    size_t le = text.find('\n', ls);
    if (le == std::string::npos) le = text.size();
    if (le > 0 && text[le - 1] == '\r') --le;
    std::string line = text.substr(ls, le - ls);
    int col = std::max(0, std::min(ch0, static_cast<int>(line.size())));
    int wstart = col;
    while (wstart > 0 && isWordChar(line[wstart - 1])) --wstart;
    std::string prefix = line.substr(wstart, col - wstart);
    size_t before = static_cast<size_t>(wstart);
    while (before > 0 && (line[before - 1] == ' ' || line[before - 1] == '\t')) --before;
    bool dotCtx = before > 0 && line[before - 1] == '.';
    bool pathCtx = before > 1 && line[before - 2] == ':' && line[before - 1] == ':';
    if (dotCtx) {
        int dotIndex = static_cast<int>(before) - 1;
        if (dotIndex > 0 && (line[dotIndex - 1] == '.' ||
                             (line[dotIndex - 1] >= '0' && line[dotIndex - 1] <= '9'))) {
            // `1.` is a float literal and `..` is a range, not member access.
            dotCtx = false;
        }
        for (int k = dotIndex + 1; k < wstart; ++k) {
            if (line[k] != ' ' && line[k] != '\t') dotCtx = false;
        }
    }
    if (pathCtx && col < static_cast<int>(line.size()) && line[col] == '<') pathCtx = false;
    std::vector<CompletionEntry> all;
    int repStart = wstart;
    int repEnd = col;
    bool handled = false;
    if (dotCtx) {
        int dotIndex = static_cast<int>(before) - 1;
        size_t dotOff = ls + static_cast<size_t>(dotIndex);
        if (dotOff < text.size() && text[dotOff] == '.') {
            std::string patched = text.substr(0, dotOff + 1) + "__lsp_probe__" +
                                  text.substr(ls + static_cast<size_t>(col));
            patched = closeUnbalancedBrackets(patched);
            auto pa = analyzeDocument(path, patched);
            if (pa->parsed) {
                TypePtr recv = findProbeReceiverType(pa->prog, path, line0 + 1, dotIndex + 1);
                if (recv) {
                    collectMemberItems(pa->prog, pa->sema.program ? &pa->sema : nullptr, recv, all);
                }
            }
        }
        handled = true;
    } else if (pathCtx) {
        size_t ccIdx = before - 2;
        size_t qs = ccIdx;
        while (qs > 0) {
            char c = line[qs - 1];
            if (isWordChar(c)) {
                --qs;
                continue;
            }
            if (c == ':' && qs >= 2 && line[qs - 2] == ':') {
                qs -= 2;
                continue;
            }
            break;
        }
        std::string compact;
        for (size_t i = qs; i < ccIdx; ++i) {
            if (line[i] != ' ' && line[i] != '\t') compact.push_back(line[i]);
        }
        size_t sep = compact.rfind("::");
        if (sep != std::string::npos) compact = compact.substr(sep + 2);
        std::string patched = text.substr(0, ls + ccIdx + 2) + "__lsp_probe__" +
                              text.substr(ls + static_cast<size_t>(col));
        patched = closeUnbalancedBrackets(patched);
        auto pa = analyzeDocument(path, patched);
        TokenIndex ti = buildTokenIndex(text, path);
        if (!compact.empty()) {
            collectPathItems(pa->prog, pa->sema.program ? &pa->sema : nullptr, compact, ti,
                             line0 + 1, ch0 + 1, all);
        }
        handled = true;
    }
    if (!handled) {
        FieldCompletionCtx fc =
            detectStructLiteralFieldCtx(text, path, line0, ch0, wstart, col, prefix);
        if (fc.ok) {
            auto a = analyzeDocument(path, text);
            if (!a->parsed) {
                std::string patched = text.substr(0, ls + static_cast<size_t>(wstart)) +
                                      "__lsp_probe__: 0" +
                                      text.substr(ls + static_cast<size_t>(col));
                patched = closeUnbalancedBrackets(patched);
                a = analyzeDocument(path, patched);
            }
            if (a->parsed) {
                TypeView view = TypeView::from(*a);
                std::string sname = resolveAliasNameString(fc.structName, a->prog);
                const StructDecl* sd = nullptr;
                for (auto& sp : a->prog.structs) {
                    if (sp->name == sname) {
                        sd = sp.get();
                        break;
                    }
                }
                if (sd) {
                    for (size_t i = 0; i < sd->fields.size(); ++i) {
                        bool used = false;
                        for (auto& u : fc.used) {
                            if (u == sd->fields[i].name) {
                                used = true;
                                break;
                            }
                        }
                        if (used) continue;
                        std::string ft = i < sd->resolved_field_types.size()
                                             ? view.str(sd->resolved_field_types[i])
                                             : "?";
                        addUniqueEntry(all, sd->fields[i].name, 5, ft);
                    }
                    handled = true;
                }
            }
        }
    }
    if (!handled) {
        // Locals/params/pattern bindings in scope, then top-level declarations
        // from all loaded files, builtins and keywords.
        auto a = analyzeDocument(path, text);
        std::string workText = text;
        if (!a->parsed) {
            std::string patched = text.substr(0, ls + static_cast<size_t>(wstart)) +
                                  "__lsp_probe__" +
                                  text.substr(ls + static_cast<size_t>(col));
            patched = closeUnbalancedBrackets(patched);
            auto healed = analyzeDocument(path, patched);
            if (!healed->parsed) {
                // A cursor sitting after whitespace following a complete
                // expression (`let z = v `) needs the probe on its own line.
                std::string alt = text.substr(0, ls + static_cast<size_t>(wstart)) +
                                  "\n__lsp_probe__" +
                                  text.substr(ls + static_cast<size_t>(col));
                alt = closeUnbalancedBrackets(alt);
                auto healed2 = analyzeDocument(path, alt);
                if (healed2->parsed) {
                    healed = healed2;
                    patched = alt;
                }
            }
            if (healed->parsed) {
                a = healed;
                workText = patched;
            }
        }
        const Program& prog = a->prog;
        TypeView view = TypeView::from(*a);
        collectVisibleLocals(*a, path, workText, line0 + 1, col + 1, all);
        for (auto& fp : prog.functions) {
            const FnDecl* fn = fp.get();
            if (!fn || fn->is_method) continue;
            if (fn->name.rfind("__", 0) == 0) continue;
            addUniqueEntry(all, fn->name, 3, fnSignature(fn, view));
        }
        for (auto& sp : prog.structs) {
            addUniqueEntry(all, sp->name, 22, "struct " + sp->name);
        }
        for (auto& ep : prog.enums) {
            addUniqueEntry(all, ep->name, 13, "enum " + ep->name);
        }
        for (auto& tp : prog.traits) {
            addUniqueEntry(all, tp->name, 8, "trait " + tp->name);
        }
        for (auto& cp : prog.consts) {
            addUniqueEntry(all, cp->name, 21,
                           "const " + cp->name + ": " +
                               (cp->resolved_type ? view.str(cp->resolved_type) : "?"));
        }
        for (auto& ap : prog.aliases) addUniqueEntry(all, ap->name, 25, "type " + ap->name);
        for (auto& kv : builtinTable()) addUniqueEntry(all, kv.first, 3, kv.second);
        static const char* kKeywords[] = {
            "fn", "let", "var", "if", "else", "while", "for", "in", "loop", "break",
            "continue", "return", "match", "struct", "enum", "impl", "trait", "import",
            "const", "type", "true", "false", "test", "extern", "self", "unsafe", "as", "mut",
        };
        for (const char* kw : kKeywords) addUniqueEntry(all, kw, 14, "keyword");
    }
    std::vector<Json> out;
    for (auto& e : all) {
        if (!prefix.empty() && e.label.compare(0, prefix.size(), prefix) != 0) continue;
        std::unordered_map<std::string, Json> m;
        m["label"] = jstr(e.label);
        m["kind"] = jint(e.kind);
        m["detail"] = jstr(e.detail);
        m["textEdit"] = jobj({{"range", makeRange(line0, repStart, repEnd)},
                              {"newText", jstr(e.label)}});
        out.push_back(Json::make_object(std::move(m)));
    }
    return jarrv(std::move(out));
}

struct RenameCtx {
    const std::string* text = nullptr;
    std::string path;
    std::map<long long, int> locBinding;  // (line,col) -> binding id
    std::vector<std::string> names;      // binding id -> name
};

struct RenameWalker {
    RenameCtx& ctx;
    std::vector<std::unordered_map<std::string, int>> scopes;

    void pushScope() { scopes.emplace_back(); }
    void popScope() { scopes.pop_back(); }
    int resolve(const std::string& n) const {
        for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
            auto f = it->find(n);
            if (f != it->end()) return f->second;
        }
        return -1;
    }
    int bindName(const std::string& n, const SourceLoc& loc) {
        int id = static_cast<int>(ctx.names.size());
        ctx.names.push_back(n);
        if (!scopes.empty()) scopes.back()[n] = id;
        SourceLoc nl = findNameLoc(loc, n, *ctx.text);
        if (!locInFile(nl, ctx.path)) nl.file = ctx.path;
        ctx.locBinding[keyOf(nl.line, nl.col)] = id;
        return id;
    }
    void recordIdent(const ExprPtr& e) {
        if (!e || e->kind != Expr::Kind::Ident) return;
        std::string n = e->ref_name.empty() ? e->str_value : e->ref_name;
        int id = resolve(n);
        if (id >= 0) {
            long long k = keyOf(e->loc.line, e->loc.col);
            if (!ctx.locBinding.count(k)) ctx.locBinding[k] = id;
        }
    }
    void walkPattern(const PatternPtr& p) {
        if (!p) return;
        if (p->kind == Pattern::Kind::Binding) {
            bindName(p->name, p->loc);
        } else if (p->kind == Pattern::Kind::Struct && !p->struct_fields.empty()) {
            for (auto& f : p->struct_fields) walkPattern(f.second);
        } else if (p->kind == Pattern::Kind::EnumVariant || p->kind == Pattern::Kind::Or ||
                   p->kind == Pattern::Kind::Struct || p->kind == Pattern::Kind::Array) {
            for (auto& a : p->args) walkPattern(a);
            if (p->kind == Pattern::Kind::Array && p->rest_has_binding &&
                !p->rest_name.empty() && p->rest_name != "_") {
                bindName(p->rest_name, p->loc);
            }
        }
    }
    void walkBlock(const BlockPtr& b, bool newScope = true) {
        if (!b) return;
        if (newScope) pushScope();
        for (auto& st : b->stmts) walkStmt(st);
        if (b->tail) walkExpr(b->tail);
        if (newScope) popScope();
    }
    void walkStmt(const StmtPtr& s) {
        if (!s) return;
        switch (s->kind) {
            case Stmt::Kind::Let:
            case Stmt::Kind::Var:
                walkExpr(s->expr);
                bindName(s->name, s->loc);
                break;
            case Stmt::Kind::Expr:
                walkExpr(s->expr);
                break;
            case Stmt::Kind::Assign:
                walkExpr(s->target);
                walkExpr(s->value);
                break;
            case Stmt::Kind::Return:
                walkExpr(s->expr);
                break;
            case Stmt::Kind::While:
                walkExpr(s->expr);
                walkBlock(s->block);
                break;
            case Stmt::Kind::For:
                walkExpr(s->iter_expr);
                pushScope();
                if (!s->iter_name.empty()) bindName(s->iter_name, s->loc);
                walkBlock(s->block, false);
                popScope();
                break;
            case Stmt::Kind::Loop:
            case Stmt::Kind::Block:
                walkBlock(s->block);
                break;
            default:
                break;
        }
    }
    void walkExpr(const ExprPtr& e) {
        if (!e) return;
        switch (e->kind) {
            case Expr::Kind::Ident:
                recordIdent(e);
                break;
            case Expr::Kind::Unary:
            case Expr::Kind::Cast:
            case Expr::Kind::Field:
            case Expr::Kind::Try:
                walkExpr(e->a);
                break;
            case Expr::Kind::Binary:
            case Expr::Kind::Assign:
            case Expr::Kind::Index:
            case Expr::Kind::Range:
                walkExpr(e->a);
                walkExpr(e->b);
                break;
            case Expr::Kind::Call:
                walkExpr(e->a);
                for (auto& arg : e->args) walkExpr(arg);
                break;
            case Expr::Kind::MethodCall:
                walkExpr(e->a);
                for (auto& arg : e->args) walkExpr(arg);
                break;
            case Expr::Kind::ArrayLit:
                for (auto& arg : e->args) walkExpr(arg);
                break;
            case Expr::Kind::MapLit:
                for (auto& pr : e->pairs) {
                    walkExpr(pr.first);
                    walkExpr(pr.second);
                }
                break;
            case Expr::Kind::Block:
                walkBlock(e->block);
                break;
            case Expr::Kind::If:
                walkExpr(e->a);
                walkBlock(e->block);
                walkExpr(e->c);
                break;
            case Expr::Kind::Lambda: {
                pushScope();
                for (auto& lp : e->lambda_params) {
                    SourceLoc ll = lp.loc;
                    if (!locInFile(ll, ctx.path)) ll.file = ctx.path;
                    bindName(lp.name, ll);
                }
                if (e->lambda_is_block && e->block) walkBlock(e->block, false);
                else walkExpr(e->lambda_body);
                popScope();
                break;
            }
            case Expr::Kind::Match:
                walkExpr(e->a);
                for (auto& arm : e->arms) {
                    pushScope();
                    walkPattern(arm.pattern);
                    if (arm.guard) walkExpr(arm.guard);
                    walkExpr(arm.body);
                    popScope();
                }
                break;
            case Expr::Kind::StructInit:
                for (auto& f : e->fields) walkExpr(f.second);
                break;
            default:
                break;
        }
    }
};

struct LocalIndex {
    std::map<long long, int> locBinding;
    std::vector<std::string> names;
    std::vector<std::vector<std::pair<int, int>>> positions;
    std::set<std::pair<int, int>> allPos;
};

// Sema injects clones of trait default methods into every implementing impl;
// those clones keep the trait declaration's source location and must not be
// treated as separate source bodies.
bool isInjectedDefaultMethod(const Program& prog, const FnDecl* m) {
    if (!m) return false;
    std::string file = normalizePath(m->loc.file);
    for (auto& tp : prog.traits) {
        if (!tp) continue;
        for (auto& tm : tp->methods) {
            if (!tm) continue;
            if (tm->loc.line == m->loc.line && tm->loc.col == m->loc.col &&
                normalizePath(tm->loc.file) == file) {
                return true;
            }
        }
    }
    return false;
}

void buildLocalIndexForFile(const Program& prog, const std::string& path, const std::string& text,
                            LocalIndex& out) {
    RenameCtx ctx;
    ctx.text = &text;
    ctx.path = path;
    RenameWalker w{ctx, {}};
    auto runBody = [&](const BlockPtr& body, const std::vector<Param>& params) {
        if (!body) return;
        w.scopes.clear();
        w.pushScope();
        for (auto& p : params) {
            if (p.is_self) continue;
            SourceLoc pl = p.loc;
            if (!locInFile(pl, path)) pl.file = path;
            w.bindName(p.name, pl);
        }
        w.walkBlock(body, true);
        w.popScope();
    };
    for (auto& fp : prog.functions) {
        if (!fp || !locInFile(fp->loc, path)) continue;
        runBody(fp->body, fp->params);
    }
    for (auto& ip : prog.impls) {
        if (!ip || !locInFile(ip->loc, path)) continue;
        for (auto& mp : ip->methods) {
            if (!mp || !locInFile(mp->loc, path)) continue;
            if (isInjectedDefaultMethod(prog, mp.get())) continue;
            runBody(mp->body, mp->params);
        }
    }
    for (auto& tp : prog.traits) {
        if (!tp || !locInFile(tp->loc, path)) continue;
        for (auto& mp : tp->methods) {
            if (!mp || !locInFile(mp->loc, path)) continue;
            runBody(mp->body, mp->params);
        }
    }
    for (auto& t : prog.tests) {
        if (!t || !locInFile(t->loc, path)) continue;
        runBody(t->body, {});
    }
    for (auto& cp : prog.consts) {
        if (!cp || !locInFile(cp->loc, path) || !cp->value) continue;
        w.scopes.clear();
        w.pushScope();
        w.walkExpr(cp->value);
        w.popScope();
    }
    out.locBinding = std::move(ctx.locBinding);
    out.names = std::move(ctx.names);
    out.positions.assign(out.names.size(), {});
    for (auto& kv : out.locBinding) {
        int line = static_cast<int>(kv.first >> 32);
        int col = static_cast<int>(static_cast<unsigned int>(kv.first & 0xffffffffu));
        if (kv.second >= 0 && kv.second < static_cast<int>(out.positions.size())) {
            out.positions[static_cast<size_t>(kv.second)].push_back({line, col});
        }
        out.allPos.insert({line, col});
    }
}

struct RefPos {
    std::string file;
    int line = 1;
    int col = 1;
};

struct ProjectIndex {
    std::map<std::string, std::string> texts;
    std::map<std::string, TokenIndex> tokens;
    std::map<std::string, LocalIndex> locals;
    std::map<std::string, std::set<long long>> declNames;
};

void collectLoadedFiles(const Program& prog, const std::string& currentPath,
                        std::set<std::string>& files) {
    files.insert(currentPath);
    auto add = [&](const SourceLoc& l) {
        if (l.file.empty()) return;
        std::string p = normalizePath(l.file);
        if (!p.empty()) files.insert(p);
    };
    for (auto& fp : prog.functions) {
        if (!fp) continue;
        add(fp->loc);
        for (auto& p : fp->params) add(p.loc);
    }
    for (auto& sp : prog.structs) {
        if (!sp) continue;
        add(sp->loc);
        for (auto& f : sp->fields) add(f.loc);
    }
    for (auto& ep : prog.enums) {
        if (!ep) continue;
        add(ep->loc);
        for (auto& v : ep->variants) add(v.loc);
    }
    for (auto& tp : prog.traits) {
        if (!tp) continue;
        add(tp->loc);
        for (auto& a : tp->assoc_types) add(a.loc);
        for (auto& m : tp->methods) {
            if (!m) continue;
            add(m->loc);
            for (auto& p : m->params) add(p.loc);
        }
    }
    for (auto& ip : prog.impls) {
        if (!ip) continue;
        add(ip->loc);
        for (auto& m : ip->methods) {
            if (!m) continue;
            add(m->loc);
            for (auto& p : m->params) add(p.loc);
        }
        for (auto& a : ip->assoc_types) add(a.loc);
    }
    for (auto& cp : prog.consts) if (cp) add(cp->loc);
    for (auto& ap : prog.aliases) if (ap) add(ap->loc);
    for (auto& t : prog.tests) if (t) add(t->loc);
}

void buildProjectIndex(const Analysis& a, const std::string& currentPath,
                       const std::string& currentText, ProjectIndex& idx) {
    const Program& prog = a.prog;
    std::set<std::string> files;
    collectLoadedFiles(prog, currentPath, files);
    for (auto& f : files) {
        if (f == currentPath) {
            idx.texts[f] = currentText;
            continue;
        }
        try {
            std::string t = readFileText(f);
            if (!t.empty() || true) idx.texts[f] = t;
        } catch (...) {
            // Unreadable dependency: skip it (cannot contribute references).
        }
    }
    for (auto& kv : idx.texts) {
        idx.tokens[kv.first] = buildTokenIndex(kv.second, kv.first);
        LocalIndex li;
        buildLocalIndexForFile(prog, kv.first, kv.second, li);
        idx.locals[kv.first] = std::move(li);
    }
    auto fileNameKey = [&](const std::string& file, const SourceLoc& loc,
                           const std::string& name) -> long long {
        std::string nf = normalizePath(file);
        auto tit = idx.texts.find(nf);
        if (tit == idx.texts.end()) return 0;
        SourceLoc nl = findNameLoc(loc, name, tit->second);
        return keyOf(nl.line, nl.col);
    };
    auto addName = [&](const std::string& file, const SourceLoc& loc, const std::string& name) {
        long long k = fileNameKey(file, loc, name);
        if (k) idx.declNames[normalizePath(file)].insert(k);
    };
    auto addAt = [&](const std::string& file, const SourceLoc& loc) {
        std::string nf = normalizePath(file);
        if (idx.texts.find(nf) == idx.texts.end()) return;
        idx.declNames[nf].insert(keyOf(loc.line, loc.col));
    };
    auto addTypeParams = [&](const std::string& file, const std::vector<TypeParamDecl>& tps) {
        for (auto& tp : tps) addAt(file, tp.loc);
    };
    auto addParams = [&](const std::string& file, const std::vector<Param>& params) {
        for (auto& p : params) addAt(file, p.loc);
    };
    for (auto& fp : prog.functions) {
        if (!fp) continue;
        std::string file = fp->loc.file;
        addName(file, fp->loc, fp->name);
        addTypeParams(file, fp->type_params);
        addParams(file, fp->params);
    }
    for (auto& sp : prog.structs) {
        if (!sp) continue;
        std::string file = sp->loc.file;
        addName(file, sp->loc, sp->name);
        addTypeParams(file, sp->type_params);
        for (auto& f : sp->fields) addAt(file, f.loc);
    }
    for (auto& ep : prog.enums) {
        if (!ep) continue;
        std::string file = ep->loc.file;
        addName(file, ep->loc, ep->name);
        addTypeParams(file, ep->type_params);
        for (auto& v : ep->variants) addAt(file, v.loc);
    }
    for (auto& tp : prog.traits) {
        if (!tp) continue;
        std::string file = tp->loc.file;
        addName(file, tp->loc, tp->name);
        for (auto& at : tp->assoc_types) addAt(file, at.loc);
        for (auto& m : tp->methods) {
            if (!m) continue;
            addName(file, m->loc, m->name);
            addTypeParams(file, m->type_params);
            addParams(file, m->params);
        }
    }
    for (auto& ip : prog.impls) {
        if (!ip) continue;
        std::string file = ip->loc.file;
        addTypeParams(file, ip->type_params);
        for (auto& at : ip->assoc_types) addAt(file, at.loc);
        for (auto& m : ip->methods) {
            if (!m) continue;
            addName(file, m->loc, m->name);
            addTypeParams(file, m->type_params);
            addParams(file, m->params);
        }
    }
    for (auto& cp : prog.consts) if (cp) addName(cp->loc.file, cp->loc, cp->name);
    for (auto& ap : prog.aliases) if (ap) addName(ap->loc.file, ap->loc, ap->name);
}

void collectTopLevelRefs(const ProjectIndex& idx, const std::string& name,
                         const std::map<std::string, std::set<long long>>& allowedDeclKeys,
                         std::vector<RefPos>& out) {
    for (auto& kv : idx.tokens) {
        const std::string& file = kv.first;
        const TokenIndex& ti = kv.second;
        if (!ti.valid) continue;
        const LocalIndex* li = nullptr;
        auto lit = idx.locals.find(file);
        if (lit != idx.locals.end()) li = &lit->second;
        const std::set<long long>* decls = nullptr;
        auto dit = idx.declNames.find(file);
        if (dit != idx.declNames.end()) decls = &dit->second;
        const std::set<long long>* allow = nullptr;
        auto ait = allowedDeclKeys.find(file);
        if (ait != allowedDeclKeys.end()) allow = &ait->second;
        for (int i = 0; i < ti.size(); ++i) {
            const Token& t = ti.toks[i];
            if (t.kind != TokKind::Ident || t.text != name) continue;
            long long k = keyOf(t.loc.line, t.loc.col);
            if (li && li->allPos.count({t.loc.line, t.loc.col})) continue;
            bool allowed = allow && allow->count(k);
            if (decls && decls->count(k) && !allowed) continue;
            if (!allowed && i > 0) {
                TokKind pk = ti.toks[i - 1].kind;
                if (pk == TokKind::Dot || pk == TokKind::ColonColon) continue;
            }
            if (i + 1 < ti.size() && ti.toks[i + 1].kind == TokKind::Colon) {
                if (i == 0 || ti.toks[i - 1].kind == TokKind::LBrace ||
                    ti.toks[i - 1].kind == TokKind::Comma) {
                    continue;
                }
            }
            out.push_back({file, t.loc.line, t.loc.col});
        }
    }
}

struct RenameError {
    int code = 0;
    std::string message;
};

struct RenamePlan {
    std::string name;
    std::vector<RefPos> refs;
};

struct RenameRequest {
    std::string path;
    std::string text;
    TokenHit hit;
};

bool isKeywordKind(TokKind k) {
    switch (k) {
        case TokKind::KwFn:
        case TokKind::KwLet:
        case TokKind::KwVar:
        case TokKind::KwIf:
        case TokKind::KwElse:
        case TokKind::KwWhile:
        case TokKind::KwFor:
        case TokKind::KwIn:
        case TokKind::KwLoop:
        case TokKind::KwBreak:
        case TokKind::KwContinue:
        case TokKind::KwReturn:
        case TokKind::KwMatch:
        case TokKind::KwStruct:
        case TokKind::KwEnum:
        case TokKind::KwImpl:
        case TokKind::KwTrait:
        case TokKind::KwImport:
        case TokKind::KwConst:
        case TokKind::KwType:
        case TokKind::KwTrue:
        case TokKind::KwFalse:
        case TokKind::KwExtern:
        case TokKind::KwTest:
            return true;
        default:
            return false;
    }
}

bool isKeywordName(const std::string& s) {
    static const std::unordered_set<std::string> kws = {
        "fn", "let", "var", "if", "else", "while", "for", "in", "loop", "break",
        "continue", "return", "match", "struct", "enum", "impl", "trait", "import",
        "const", "type", "true", "false", "test", "extern", "self", "unsafe", "as", "mut",
        "dyn", "where", "pub",
    };
    return kws.count(s) > 0;
}

bool isValidIdentifierName(const std::string& s) {
    if (s.empty()) return false;
    if (!((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= 'A' && s[0] <= 'Z') || s[0] == '_')) {
        return false;
    }
    for (char c : s) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_')) {
            return false;
        }
    }
    return true;
}

bool isBuiltinTypeName(const std::string& n) {
    static const std::unordered_set<std::string> names = {
        "Int", "Float", "Bool", "String", "Unit", "Never", "Array", "Map", "Option",
        "Result", "Channel", "JoinHandle", "Json", "Iterator", "IterPair", "Indexed",
        "ProcessOutput",
        "Box", "Mutex", "MutexGuard", "RwLock", "RwReadGuard", "RwWriteGuard", "Condvar",
        "Once", "Range", "Self",
        "AtomicBool", "AtomicU8", "AtomicU16", "AtomicU32", "AtomicU64", "AtomicUsize", "Ordering", "Set",
    };
    return names.count(n) > 0;
}

bool parseRenameRequest(const Json& params, std::map<std::string, std::string>& docs,
                        RenameRequest& req, RenameError& err) {
    std::string uri;
    if (auto td = jget(params, "textDocument")) uri = jstrOr(*td, "uri");
    auto pos = jget(params, "position");
    int line0 = pos ? static_cast<int>(jintOr(*pos, "line")) : 0;
    int ch0 = pos ? static_cast<int>(jintOr(*pos, "character")) : 0;
    std::string text = docTextFor(uri, docs);
    if (text.empty()) {
        err = {-32602, "no document text available for rename"};
        return false;
    }
    req.path = normalizePath(uriToPath(uri));
    req.text = text;
    req.hit = tokenAt(text, line0, ch0);
    if (!req.hit.found) {
        err = {-32602, "no symbol at position (place the cursor on an identifier)"};
        return false;
    }
    if (isKeywordKind(req.hit.kind) || req.hit.text == "unsafe" || req.hit.text == "as" ||
        req.hit.text == "mut" || req.hit.text == "dyn") {
        err = {-32602, "cannot rename keyword '" + req.hit.text + "'"};
        return false;
    }
    if (req.hit.kind != TokKind::Ident) {
        err = {-32602, "cannot rename '" + req.hit.text + "' (not an identifier)"};
        return false;
    }
    return true;
}

struct TopCand {
    enum class Kind { Function, Struct, Enum, Trait, Const, Alias };
    Kind kind = Kind::Function;
    SourceLoc loc;
    std::string name;
};

RenamePlan buildRenamePlan(const RenameRequest& req, std::map<std::string, std::string>& docs,
                           RenameError& err) {
    RenamePlan plan;
    plan.name = req.hit.text;
    auto a = analyzeDocument(req.path, req.text);
    const Program& prog = a->prog;
    if (a->parsed) {
        LocalIndex li;
        buildLocalIndexForFile(prog, req.path, req.text, li);
        auto lit = li.locBinding.find(keyOf(req.hit.line, req.hit.col));
        if (lit != li.locBinding.end()) {
            int id = lit->second;
            if (id >= 0 && id < static_cast<int>(li.positions.size())) {
                for (auto& p : li.positions[static_cast<size_t>(id)]) {
                    plan.refs.push_back({req.path, p.first, p.second});
                }
                return plan;
            }
        }
    }
    std::vector<TopCand> cands;
    for (auto& fp : prog.functions) {
        if (fp && !fp->is_method && fp->name == req.hit.text) {
            cands.push_back({TopCand::Kind::Function, fp->loc, fp->name});
        }
    }
    for (auto& sp : prog.structs) {
        if (sp && sp->name == req.hit.text) {
            cands.push_back({TopCand::Kind::Struct, sp->loc, sp->name});
        }
    }
    for (auto& ep : prog.enums) {
        if (ep && ep->name == req.hit.text) {
            cands.push_back({TopCand::Kind::Enum, ep->loc, ep->name});
        }
    }
    for (auto& tp : prog.traits) {
        if (tp && tp->name == req.hit.text) {
            cands.push_back({TopCand::Kind::Trait, tp->loc, tp->name});
        }
    }
    for (auto& cp : prog.consts) {
        if (cp && cp->name == req.hit.text) {
            cands.push_back({TopCand::Kind::Const, cp->loc, cp->name});
        }
    }
    for (auto& ap : prog.aliases) {
        if (ap && ap->name == req.hit.text) {
            cands.push_back({TopCand::Kind::Alias, ap->loc, ap->name});
        }
    }
    if (cands.empty()) {
        if (req.hit.text == "self") {
            err = {-32602, "cannot rename 'self'"};
            return plan;
        }
        if (builtinTable().count(req.hit.text)) {
            err = {-32602, "cannot rename builtin '" + req.hit.text + "'"};
            return plan;
        }
        if (isBuiltinTypeName(req.hit.text)) {
            err = {-32602, "cannot rename builtin type '" + req.hit.text + "'"};
            return plan;
        }
        TokenIndex ti = buildTokenIndex(req.text, req.path);
        if (ti.valid) {
            int idxTok = ti.findAt(req.hit.line, req.hit.col);
            if (idxTok > 0) {
                TokKind pk = ti.toks[idxTok - 1].kind;
                if (pk == TokKind::Dot) {
                    err = {-32602, "cannot rename field or method '" + req.hit.text +
                                       "' (only top-level symbols and local bindings are supported)"};
                    return plan;
                }
                if (pk == TokKind::ColonColon) {
                    err = {-32602, "cannot rename qualified name '" + req.hit.text + "'"};
                    return plan;
                }
                if (idxTok + 1 < ti.size() && ti.toks[idxTok + 1].kind == TokKind::Colon &&
                    (pk == TokKind::LBrace || pk == TokKind::Comma)) {
                    err = {-32602, "cannot rename field or variant '" + req.hit.text +
                                       "' (only top-level symbols and local bindings are supported)"};
                    return plan;
                }
            }
        }
        ProjectIndex idx;
        buildProjectIndex(*a, req.path, req.text, idx);
        auto dit = idx.declNames.find(req.path);
        if (dit != idx.declNames.end() &&
            dit->second.count(keyOf(req.hit.line, req.hit.col))) {
            err = {-32602, "cannot rename '" + req.hit.text +
                               "' here (only top-level declarations and local bindings are supported)"};
            return plan;
        }
        err = {-32602, "no renameable symbol at position"};
        return plan;
    }
    ProjectIndex idx;
    buildProjectIndex(*a, req.path, req.text, idx);
    auto declNameKey = [&](const TopCand& c) -> long long {
        std::string nf = normalizePath(c.loc.file);
        auto tit = idx.texts.find(nf);
        if (tit == idx.texts.end()) return 0;
        SourceLoc nl = findNameLoc(c.loc, c.name, tit->second);
        return keyOf(nl.line, nl.col);
    };
    bool haveHint = false;
    TopCand::Kind hint = TopCand::Kind::Function;
    ExprPtr idExpr = findExprAtLoc(prog, req.path, req.hit.line, req.hit.col, Expr::Kind::Ident);
    if (idExpr) {
        if (idExpr->ref_kind == RefKind::Function) {
            hint = TopCand::Kind::Function;
            haveHint = true;
        } else if (idExpr->ref_kind == RefKind::Const) {
            hint = TopCand::Kind::Const;
            haveHint = true;
        } else if (idExpr->ref_kind == RefKind::EnumCtor) {
            hint = TopCand::Kind::Enum;
            haveHint = true;
        }
    }
    std::vector<TopCand> matched;
    std::vector<std::vector<RefPos>> matchedRefs;
    for (auto& c : cands) {
        if (haveHint && c.kind != hint) continue;
        std::map<std::string, std::set<long long>> allow;
        std::string nf = normalizePath(c.loc.file);
        long long k = declNameKey(c);
        if (k) allow[nf].insert(k);
        std::vector<RefPos> refs;
        collectTopLevelRefs(idx, req.hit.text, allow, refs);
        bool hitFound = false;
        for (auto& r : refs) {
            if (normalizePath(r.file) == req.path && r.line == req.hit.line &&
                r.col == req.hit.col) {
                hitFound = true;
                break;
            }
        }
        if (hitFound) {
            matched.push_back(c);
            matchedRefs.push_back(std::move(refs));
        }
    }
    if (matched.empty()) {
        auto tit = idx.tokens.find(req.path);
        if (tit != idx.tokens.end() && tit->second.valid) {
            int idxTok = tit->second.findAt(req.hit.line, req.hit.col);
            if (idxTok > 0) {
                TokKind pk = tit->second.toks[idxTok - 1].kind;
                if (pk == TokKind::Dot) {
                    err = {-32602, "cannot rename field or method '" + req.hit.text +
                                       "' (only top-level symbols and local bindings are supported)"};
                    return plan;
                }
                if (pk == TokKind::ColonColon) {
                    err = {-32602, "cannot rename qualified name '" + req.hit.text + "'"};
                    return plan;
                }
            }
        }
        auto dit = idx.declNames.find(req.path);
        if (dit != idx.declNames.end() &&
            dit->second.count(keyOf(req.hit.line, req.hit.col))) {
            err = {-32602, "cannot rename '" + req.hit.text +
                               "' here (only top-level declarations and local bindings are supported)"};
            return plan;
        }
        err = {-32602, "no renameable symbol at position"};
        return plan;
    }
    if (matched.size() > 1) {
        err = {-32602, "ambiguous rename target '" + req.hit.text + "'"};
        return plan;
    }
    plan.refs = std::move(matchedRefs[0]);
    return plan;
}

Json handlePrepareRename(const Json& params, std::map<std::string, std::string>& docs,
                         RenameError& err) {
    RenameRequest req;
    if (!parseRenameRequest(params, docs, req, err)) return jnull();
    RenamePlan plan = buildRenamePlan(req, docs, err);
    if (err.code) return jnull();
    int c = req.hit.col - 1;
    return jobj({{"range", makeRange(req.hit.line - 1, c, c + req.hit.len)},
                 {"placeholder", jstr(plan.name)}});
}

Json handleRename(const Json& params, std::map<std::string, std::string>& docs,
                  RenameError& err) {
    RenameRequest req;
    if (!parseRenameRequest(params, docs, req, err)) return jnull();
    RenamePlan plan = buildRenamePlan(req, docs, err);
    if (err.code) return jnull();
    std::string newName = jstrOr(params, "newName");
    if (!isValidIdentifierName(newName)) {
        err = {-32602, "new name '" + newName + "' is not a valid identifier"};
        return jnull();
    }
    if (isKeywordName(newName)) {
        err = {-32602, "new name '" + newName + "' is a keyword"};
        return jnull();
    }
    std::map<std::string, std::vector<std::pair<int, int>>> byFile;
    for (auto& r : plan.refs) {
        byFile[normalizePath(r.file)].push_back({r.line, r.col});
    }
    std::unordered_map<std::string, Json> changesMap;
    for (auto& kv : byFile) {
        const std::string& file = kv.first;
        if (fs::path(file).extension() != ".hydro") continue;
        auto positions = kv.second;
        std::sort(positions.begin(), positions.end());
        positions.erase(std::unique(positions.begin(), positions.end()), positions.end());
        std::vector<Json> edits;
        for (auto& p : positions) {
            int c = p.second - 1;
            edits.push_back(jobj({{"range", makeRange(p.first - 1, c,
                                                       c + static_cast<int>(plan.name.size()))},
                                  {"newText", jstr(newName)}}));
        }
        changesMap[pathToUri(file)] = jarrv(std::move(edits));
    }
    if (changesMap.empty()) {
        err = {-32602, "no editable .hydro files for rename"};
        return jnull();
    }
    return jobj({{"changes", Json::make_object(std::move(changesMap))}});
}

Json makeSrcRange(const SrcPos& s, const SrcPos& e) {
    return jobj({{"start", makePos(s.line - 1, s.col - 1)},
                 {"end", makePos(e.line - 1, e.col - 1)}});
}

Json makeDocSymbol(const std::string& name, int kind, SrcPos rangeStart, SrcPos rangeEnd,
                   SrcPos selStart, SrcPos selEnd, const std::string& detail,
                   std::vector<Json> children) {
    if (posLT(selStart, rangeStart)) rangeStart = selStart;
    if (posLT(rangeEnd, selEnd)) rangeEnd = selEnd;
    std::unordered_map<std::string, Json> m;
    m["name"] = jstr(name);
    m["kind"] = jint(kind);
    m["range"] = makeSrcRange(rangeStart, rangeEnd);
    m["selectionRange"] = makeSrcRange(selStart, selEnd);
    if (!detail.empty()) m["detail"] = jstr(detail);
    if (!children.empty()) m["children"] = jarrv(std::move(children));
    return Json::make_object(std::move(m));
}

SrcPos lineEndPos(const TokenIndex& ti, int line, const SrcPos& fallback) {
    if (!ti.valid) return fallback;
    SrcPos best = fallback;
    int lo = 0;
    int hi = ti.size();
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (ti.toks[mid].loc.line < line) lo = mid + 1;
        else hi = mid;
    }
    for (int i = lo; i < ti.size() && ti.toks[i].loc.line == line; ++i) {
        SrcPos e = ti.end(i);
        if (posLT(best, e)) best = e;
    }
    return best;
}

SrcPos endBeforePos(const TokenIndex& ti, const SrcPos& boundary, const SrcPos& fallback) {
    if (!ti.valid) return fallback;
    int idx = ti.findAtOrAfter(boundary);
    if (idx <= 0) return fallback;
    SrcPos e = ti.end(idx - 1);
    if (posLT(e, fallback)) return fallback;
    return e;
}

int findBodyBrace(const TokenIndex& ti, const SrcPos& start) {
    if (!ti.valid) return -1;
    int idx = ti.findAtOrAfter(start);
    for (int j = idx; j < ti.size(); ++j) {
        TokKind k = ti.toks[j].kind;
        if (k == TokKind::LBrace) return j;
        if (k == TokKind::Semicolon) break;
    }
    return -1;
}

SrcPos bodyEndPos(const TokenIndex& ti, const SrcPos& start) {
    int b = findBodyBrace(ti, start);
    if (b < 0) return start;
    auto it = ti.closeOf.find(b);
    if (it == ti.closeOf.end()) return ti.size() > 0 ? ti.end(ti.size() - 1) : start;
    return ti.end(it->second);
}

SrcPos bodyCloseStart(const TokenIndex& ti, const SrcPos& start) {
    int b = findBodyBrace(ti, start);
    if (b < 0) return start;
    auto it = ti.closeOf.find(b);
    if (it == ti.closeOf.end()) return ti.size() > 0 ? ti.start(ti.size() - 1) : start;
    return ti.start(it->second);
}

std::string typeExprDisplay(const TypeExprPtr& te) {
    if (!te) return "";
    switch (te->kind) {
        case TypeExpr::Kind::Named:
        case TypeExpr::Kind::Dyn: {
            std::string s = te->name;
            if (!te->args.empty()) {
                s += "<";
                for (size_t i = 0; i < te->args.size(); ++i) {
                    if (i) s += ", ";
                    s += typeExprDisplay(te->args[i]);
                }
                s += ">";
            }
            return s;
        }
        case TypeExpr::Kind::Pointer:
            return std::string(te->name == "mut" ? "*mut " : "*const ") +
                   (te->args.empty() ? std::string("?") : typeExprDisplay(te->args[0]));
        case TypeExpr::Kind::Projection:
            if (te->qualified) {
                std::string s = "<" + (te->base ? typeExprDisplay(te->base) : std::string("?"));
                s += " as " + te->trait_name;
                if (!te->trait_args.empty()) {
                    s += "<";
                    for (size_t i = 0; i < te->trait_args.size(); ++i) {
                        if (i) s += ", ";
                        s += typeExprDisplay(te->trait_args[i]);
                    }
                    s += ">";
                }
                return s + ">::" + te->assoc_name;
            }
            return (te->base ? typeExprDisplay(te->base) + "::" : std::string()) + te->assoc_name;
        case TypeExpr::Kind::ImplTrait: {
            std::string s = "impl ";
            for (size_t i = 0; i < te->trait_bounds.size(); ++i) {
                if (i) s += " + ";
                s += traitBoundText(te->trait_bounds[i]);
            }
            return s;
        }
        case TypeExpr::Kind::ConstArg:
            return std::to_string(te->const_value);
        case TypeExpr::Kind::Function: {
            std::string s = "fn(";
            for (size_t i = 0; i < te->params.size(); ++i) {
                if (i) s += ", ";
                s += typeExprDisplay(te->params[i]);
            }
            s += ") -> " + typeExprDisplay(te->ret);
            return s;
        }
    }
    return te->name;
}

Json handleDocumentSymbol(const Json& params, std::map<std::string, std::string>& docs) {
    std::string uri;
    if (auto td = jget(params, "textDocument")) uri = jstrOr(*td, "uri");
    std::string text = docTextFor(uri, docs);
    if (text.empty()) return jarr({});
    std::string path = normalizePath(uriToPath(uri));
    auto a = analyzeDocument(path, text);
    const Program& prog = a->prog;
    TypeView view = TypeView::from(*a);
    TokenIndex ti = buildTokenIndex(text, path);
    auto namePos = [&](const SourceLoc& kwLoc, const std::string& name) {
        SourceLoc nl = findNameLoc(kwLoc, name, text);
        return SrcPos{nl.line, nl.col};
    };
    auto nameEnd = [&](const SrcPos& p, const std::string& name) {
        return SrcPos{p.line, p.col + std::max(1, static_cast<int>(name.size()))};
    };
    std::vector<std::pair<SrcPos, Json>> top;
    auto pushTop = [&](const SrcPos& start, Json sym) { top.push_back({start, std::move(sym)}); };
    auto fnSym = [&](const FnDecl* fn, const SrcPos& rangeEnd, int kind,
                     std::vector<Json> children) -> Json {
        SrcPos s = posOf(fn->loc);
        SrcPos ns = namePos(fn->loc, fn->name);
        SrcPos ne = nameEnd(ns, fn->name);
        SrcPos e = fn->body ? blockEndPos(ti, fn->body) : rangeEnd;
        return makeDocSymbol(fn->name, kind, s, e, ns, ne, fnSignature(fn, view),
                             std::move(children));
    };
    for (auto& fp : prog.functions) {
        const FnDecl* fn = fp.get();
        if (!fn || !locInFile(fn->loc, path) || fn->is_method) continue;
        SrcPos ns = namePos(fn->loc, fn->name);
        SrcPos fallback = lineEndPos(ti, ns.line, nameEnd(ns, fn->name));
        Json sym = fnSym(fn, fallback, 12, {});
        pushTop(posOf(fn->loc), std::move(sym));
    }
    for (auto& sp : prog.structs) {
        const StructDecl* sd = sp.get();
        if (!sd || !locInFile(sd->loc, path)) continue;
        SrcPos s = posOf(sd->loc);
        SrcPos e = bodyEndPos(ti, s);
        SrcPos close = bodyCloseStart(ti, s);
        SrcPos ns = namePos(sd->loc, sd->name);
        std::vector<Json> children;
        for (size_t i = 0; i < sd->fields.size(); ++i) {
            const StructField& f = sd->fields[i];
            SrcPos fs = posOf(f.loc);
            SrcPos boundary = i + 1 < sd->fields.size() ? posOf(sd->fields[i + 1].loc) : close;
            SrcPos fe = endBeforePos(ti, boundary, nameEnd(fs, f.name));
            std::string ft = i < sd->resolved_field_types.size()
                                 ? view.str(sd->resolved_field_types[i])
                                 : "?";
            children.push_back(makeDocSymbol(f.name, 8, fs, fe, fs, nameEnd(fs, f.name), ft,
                                             {}));
        }
        pushTop(s, makeDocSymbol(sd->name, 23, s, e, ns, nameEnd(ns, sd->name), "struct",
                                 std::move(children)));
    }
    for (auto& ep : prog.enums) {
        const EnumDecl* ed = ep.get();
        if (!ed || !locInFile(ed->loc, path)) continue;
        SrcPos s = posOf(ed->loc);
        SrcPos e = bodyEndPos(ti, s);
        SrcPos close = bodyCloseStart(ti, s);
        SrcPos ns = namePos(ed->loc, ed->name);
        std::vector<Json> children;
        for (size_t i = 0; i < ed->variants.size(); ++i) {
            const EnumVariant& v = ed->variants[i];
            SrcPos vs = posOf(v.loc);
            SrcPos boundary = i + 1 < ed->variants.size() ? posOf(ed->variants[i + 1].loc)
                                                          : close;
            SrcPos ve = endBeforePos(ti, boundary, nameEnd(vs, v.name));
            std::string detail = ed->name + "::" + v.name;
            if (!v.resolved_types.empty()) {
                detail += "(";
                for (size_t k = 0; k < v.resolved_types.size(); ++k) {
                    if (k) detail += ", ";
                    detail += view.str(v.resolved_types[k]);
                }
                detail += ")";
            }
            children.push_back(makeDocSymbol(v.name, 22, vs, ve, vs, nameEnd(vs, v.name),
                                             detail, {}));
        }
        pushTop(s, makeDocSymbol(ed->name, 10, s, e, ns, nameEnd(ns, ed->name), "enum",
                                 std::move(children)));
    }
    for (auto& tp : prog.traits) {
        const TraitDecl* tr = tp.get();
        if (!tr || !locInFile(tr->loc, path)) continue;
        SrcPos s = posOf(tr->loc);
        SrcPos e = bodyEndPos(ti, s);
        SrcPos close = bodyCloseStart(ti, s);
        SrcPos ns = namePos(tr->loc, tr->name);
        struct Member {
            SrcPos start;
            bool isMethod = false;
            size_t index = 0;
        };
        std::vector<Member> members;
        for (size_t i = 0; i < tr->assoc_types.size(); ++i) {
            members.push_back({posOf(tr->assoc_types[i].loc), false, i});
        }
        for (size_t i = 0; i < tr->methods.size(); ++i) {
            if (!tr->methods[i]) continue;
            members.push_back({posOf(tr->methods[i]->loc), true, i});
        }
        std::sort(members.begin(), members.end(), [](const Member& a, const Member& b) {
            return posLT(a.start, b.start);
        });
        std::vector<Json> children;
        for (size_t mi = 0; mi < members.size(); ++mi) {
            const Member& m = members[mi];
            SrcPos boundary = mi + 1 < members.size() ? members[mi + 1].start : close;
            if (m.isMethod) {
                const FnDecl* fn = tr->methods[m.index].get();
                SrcPos ns2 = namePos(fn->loc, fn->name);
                SrcPos ne2 = nameEnd(ns2, fn->name);
                SrcPos me = fn->body ? blockEndPos(ti, fn->body)
                                     : endBeforePos(ti, boundary, ne2);
                children.push_back(makeDocSymbol(fn->name, 6, posOf(fn->loc), me, ns2, ne2,
                                                 fnSignature(fn, view), {}));
            } else {
                const AssocTypeDecl& at = tr->assoc_types[m.index];
                SrcPos as = posOf(at.loc);
                SrcPos ae = endBeforePos(ti, boundary, nameEnd(as, at.name));
                std::string detail = "type " + at.name;
                if (!at.bounds.empty()) {
                    detail += ": ";
                    for (size_t bi = 0; bi < at.bounds.size(); ++bi) {
                        if (bi) detail += " + ";
                        detail += traitBoundText(at.bounds[bi]);
                    }
                }
                children.push_back(makeDocSymbol(at.name, 26, as, ae, as, nameEnd(as, at.name),
                                                 detail, {}));
            }
        }
        pushTop(s, makeDocSymbol(tr->name, 11, s, e, ns, nameEnd(ns, tr->name), "trait",
                                 std::move(children)));
    }
    for (auto& ip : prog.impls) {
        const ImplDecl* impl = ip.get();
        if (!impl || !locInFile(impl->loc, path)) continue;
        SrcPos s = posOf(impl->loc);
        SrcPos e = bodyEndPos(ti, s);
        SrcPos close = bodyCloseStart(ti, s);
        std::string target = impl->target ? impl->target->name : "";
        if (impl->target && impl->target->kind == TypeExpr::Kind::Named && !impl->target->args.empty()) {
            target = typeExprDisplay(impl->target);
        }
        std::string cname = impl->trait_name.empty()
                                ? ("impl " + target)
                                : ("impl " + impl->trait_name + " for " + target);
        SrcPos selStart = s;
        SrcPos selEnd = nameEnd(s, "impl");
        if (impl->target && impl->target->kind == TypeExpr::Kind::Named) {
            selStart = posOf(impl->target->loc);
            selEnd = nameEnd(selStart, impl->target->name);
        }
        struct Member {
            SrcPos start;
            bool isMethod = false;
            size_t index = 0;
        };
        std::vector<Member> members;
        for (size_t i = 0; i < impl->assoc_types.size(); ++i) {
            members.push_back({posOf(impl->assoc_types[i].loc), false, i});
        }
        for (size_t i = 0; i < impl->methods.size(); ++i) {
            const FnDecl* m = impl->methods[i].get();
            if (!m || !locInFile(m->loc, path)) continue;
            if (isInjectedDefaultMethod(prog, m)) continue;
            members.push_back({posOf(m->loc), true, i});
        }
        std::sort(members.begin(), members.end(), [](const Member& a, const Member& b) {
            return posLT(a.start, b.start);
        });
        std::vector<Json> children;
        for (size_t mi = 0; mi < members.size(); ++mi) {
            const Member& m = members[mi];
            SrcPos boundary = mi + 1 < members.size() ? members[mi + 1].start : close;
            if (m.isMethod) {
                const FnDecl* fn = impl->methods[m.index].get();
                SrcPos ns2 = namePos(fn->loc, fn->name);
                SrcPos ne2 = nameEnd(ns2, fn->name);
                SrcPos me = fn->body ? blockEndPos(ti, fn->body)
                                     : endBeforePos(ti, boundary, ne2);
                children.push_back(makeDocSymbol(fn->name, 6, posOf(fn->loc), me, ns2, ne2,
                                                 fnSignature(fn, view), {}));
            } else {
                const AssocTypeBinding& at = impl->assoc_types[m.index];
                SrcPos as = posOf(at.loc);
                SrcPos ae = endBeforePos(ti, boundary, nameEnd(as, at.name));
                std::string detail = "type " + at.name + " = " + typeExprDisplay(at.type);
                children.push_back(makeDocSymbol(at.name, 26, as, ae, as, nameEnd(as, at.name),
                                                 detail, {}));
            }
        }
        pushTop(s, makeDocSymbol(cname, 5, s, e, selStart, selEnd, "impl", std::move(children)));
    }
    for (auto& cp : prog.consts) {
        const ConstDecl* c = cp.get();
        if (!c || !locInFile(c->loc, path)) continue;
        SrcPos s = posOf(c->loc);
        SrcPos ns = namePos(c->loc, c->name);
        SrcPos ne = nameEnd(ns, c->name);
        SrcPos e = c->value ? exprEndPos(ti, c->value) : lineEndPos(ti, ns.line, ne);
        e = lineEndPos(ti, e.line, e);
        std::string detail = "const " + c->name + ": " +
                             (c->resolved_type ? view.str(c->resolved_type) : "?");
        pushTop(s, makeDocSymbol(c->name, 14, s, e, ns, ne, detail, {}));
    }
    for (auto& ap : prog.aliases) {
        const TypeAliasDecl* al = ap.get();
        if (!al || !locInFile(al->loc, path)) continue;
        SrcPos s = posOf(al->loc);
        SrcPos ns = namePos(al->loc, al->name);
        SrcPos ne = nameEnd(ns, al->name);
        SrcPos e = lineEndPos(ti, ns.line, ne);
        std::string detail = "type " + al->name + " = " + typeExprDisplay(al->target);
        pushTop(s, makeDocSymbol(al->name, 26, s, e, ns, ne, detail, {}));
    }
    for (auto& t : prog.tests) {
        const TestDecl* td = t.get();
        if (!td || !locInFile(td->loc, path)) continue;
        SrcPos s = posOf(td->loc);
        SrcPos e = blockEndPos(ti, td->body);
        SrcPos selS = s;
        SrcPos selE = nameEnd(s, "test");
        int tokIdx = ti.valid ? ti.findAt(s.line, s.col) : -1;
        if (tokIdx >= 0 && tokIdx + 1 < ti.size()) {
            selS = ti.start(tokIdx + 1);
            selE = ti.end(tokIdx + 1);
        }
        std::string name = td->name.empty() ? "test" : td->name;
        pushTop(s, makeDocSymbol(name, 12, s, e, selS, selE, "test", {}));
    }
    for (auto& imp : prog.imports) {
        if (!imp || !locInFile(imp->loc, path)) continue;
        SrcPos s = posOf(imp->loc);
        SrcPos e = lineEndPos(ti, s.line, nameEnd(s, "import"));
        SrcPos selS = s;
        SrcPos selE = nameEnd(s, "import");
        int tokIdx = ti.valid ? ti.findAt(s.line, s.col) : -1;
        if (tokIdx >= 0 && tokIdx + 1 < ti.size()) {
            selS = ti.start(tokIdx + 1);
            selE = ti.end(tokIdx + 1);
            if (posLT(e, selE)) e = selE;
        }
        std::string name = imp->path.empty() ? "import" : imp->path;
        pushTop(s, makeDocSymbol(name, 2, s, e, selS, selE, "import", {}));
    }
    std::stable_sort(top.begin(), top.end(),
                     [](const std::pair<SrcPos, Json>& a, const std::pair<SrcPos, Json>& b) {
                         return posLT(a.first, b.first);
                     });
    std::vector<Json> out;
    out.reserve(top.size());
    for (auto& t : top) out.push_back(std::move(t.second));
    return jarrv(std::move(out));
}

Json handleFormatting(const Json& params, std::map<std::string, std::string>& docs) {
    std::string uri;
    if (auto td = jget(params, "textDocument")) uri = jstrOr(*td, "uri");
    std::string text = docTextFor(uri, docs);
    if (text.empty()) return jarr({});
    std::string path = normalizePath(uriToPath(uri));
    std::string formatted;
    try {
        formatted = formatHydrogenSource(text, path);
    } catch (const CompileError&) {
        return jnull();
    } catch (const std::exception&) {
        return jnull();
    }
    if (formatted == text) return jarr({});
    int endLine = lineCountOf(text);
    int endChar = lastLineLength(text);
    return jarr({jobj({{"range", jobj({{"start", makePos(0, 0)}, {"end", makePos(endLine - 1, endChar)}})},
                       {"newText", jstr(formatted)}})});
}

// ---------------------------------------------------------------------------
// Diagnostics and message loop
// ---------------------------------------------------------------------------

void sendJson(const Json& msg) {
    std::string body = msg.to_string();
    std::cout << "Content-Length: " << body.size() << "\r\n\r\n" << body;
    std::cout.flush();
}

void sendResult(const Json& id, const Json& result) {
    sendJson(jobj({{"jsonrpc", jstr("2.0")}, {"id", id}, {"result", result}}));
}

void sendError(const Json& id, int code, const std::string& message) {
    sendJson(jobj({{"jsonrpc", jstr("2.0")},
                   {"id", id},
                   {"error", jobj({{"code", jint(code)}, {"message", jstr(message)}})}}));
}

void sendNotification(const std::string& method, const Json& params) {
    sendJson(jobj({{"jsonrpc", jstr("2.0")}, {"method", jstr(method)}, {"params", params}}));
}

Json errorDiagnostic(const Analysis& a, const std::string& fallbackUri) {
    std::string uri = a.errLoc.file.empty() ? fallbackUri : pathToUri(a.errLoc.file);
    (void)uri;
    int line = std::max(0, a.errLoc.line - 1);
    int col = std::max(0, a.errLoc.col - 1);
    return jobj({{"range", jobj({{"start", makePos(line, col)}, {"end", makePos(line, col + 1)}})},
                 {"severity", jint(1)},
                 {"source", jstr("hydrogen")},
                 {"message", jstr(a.errMsg)}});
}

void runDiagnostics(const std::string& path, const std::string& text,
                    std::map<std::string, std::string>& docs) {
    auto a = analyzeDocument(path, text);
    std::string docUri = pathToUri(path);
    if (a->ok) {
        sendNotification("textDocument/publishDiagnostics",
                         jobj({{"uri", jstr(docUri)}, {"diagnostics", jarr({})}}));
        return;
    }
    std::string errUri = a->errLoc.file.empty() ? docUri : pathToUri(a->errLoc.file);
    Json diag = errorDiagnostic(*a, docUri);
    sendNotification("textDocument/publishDiagnostics",
                     jobj({{"uri", jstr(errUri)}, {"diagnostics", jarr({diag})}}));
    if (errUri != docUri) {
        sendNotification("textDocument/publishDiagnostics",
                         jobj({{"uri", jstr(docUri)}, {"diagnostics", jarr({})}}));
    }
    (void)docs;
}

std::string readMessage() {
    std::string line;
    size_t contentLength = 0;
    bool sawHeader = false;
    bool badLength = false;
    constexpr size_t kMaxContentLength = 64u * 1024u * 1024u;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) {
            if (sawHeader) break;
            continue;
        }
        sawHeader = true;
        const std::string key = "Content-Length:";
        if (line.rfind(key, 0) == 0) {
            std::string val = line.substr(key.size());
            size_t b = 0, e = val.size();
            while (b < e && (val[b] == ' ' || val[b] == '\t')) ++b;
            while (e > b && (val[e - 1] == ' ' || val[e - 1] == '\t')) --e;
            if (b == e) { badLength = true; continue; }
            size_t n = 0;
            for (size_t i = b; i < e; ++i) {
                if (val[i] < '0' || val[i] > '9') { badLength = true; break; }
                if (n > (kMaxContentLength - (size_t)(val[i] - '0')) / 10) {
                    badLength = true;
                    break;
                }
                n = n * 10 + (size_t)(val[i] - '0');
            }
            if (!badLength) contentLength = n;
        }
    }
    if (badLength || contentLength == 0) return "";
    std::string body(contentLength, '\0');
    std::cin.read(body.data(), static_cast<std::streamsize>(contentLength));
    if (std::cin.gcount() < static_cast<std::streamsize>(contentLength)) {
        return "";
    }
    return body;
}

void handleDocumentOpenOrChange(const Json& params, std::map<std::string, std::string>& docs,
                                bool change) {
    auto td = jget(params, "textDocument");
    if (!td) return;
    std::string uri = jstrOr(*td, "uri");
    std::string path = normalizePath(uriToPath(uri));
    std::string text;
    if (change) {
        auto changes = jget(params, "contentChanges");
        if (changes) {
            auto arr = changes->as_array();
            if (arr.is_some()) {
                const auto& v = arr.unwrap();
                if (!v.empty()) text = jstrOr(v.back(), "text");
            }
        }
    } else {
        text = jstrOr(*td, "text");
    }
    docs[path] = text;
    runDiagnostics(path, text, docs);
}

}  // namespace

int runLspServer() {
    std::ios::sync_with_stdio(false);
    std::map<std::string, std::string> docs;
    bool shutdown = false;
    for (;;) {
        std::string body = readMessage();
        if (body.empty()) {
            if (std::cin.eof()) break;
            continue;
        }
        auto parsed = h::json_parse(body);
        if (!parsed.is_ok()) continue;
        Json msg = parsed.unwrap();
        std::string method = jstrOr(msg, "method");
        auto idOpt = jget(msg, "id");
        bool hasId = idOpt && !idOpt->is_null();
        Json id = hasId ? *idOpt : jnull();
        Json params;
        if (auto p = jget(msg, "params")) params = *p;
        else params = jnull();

        try {
        if (method == "initialize") {
            sendResult(id, jobj({
                {"capabilities", jobj({
                    {"textDocumentSync", jint(1)},
                    {"documentFormattingProvider", jbool(true)},
                    {"hoverProvider", jbool(true)},
                    {"definitionProvider", jbool(true)},
                    {"completionProvider", jobj({{"resolveProvider", jbool(false)},
                                                 {"triggerCharacters", jarr({jstr("."), jstr(":"), jstr("<")})}})},
                    {"documentSymbolProvider", jbool(true)},
                    {"renameProvider", jobj({{"prepareProvider", jbool(true)}})},
                })},
                {"serverInfo", jobj({{"name", jstr("hydrogen-lsp")}, {"version", jstr("1.4.26")}})},
            }));
        } else if (method == "shutdown") {
            shutdown = true;
            sendResult(id, jnull());
        } else if (method == "exit") {
            return shutdown ? 0 : 1;
        } else if (method == "textDocument/didOpen") {
            handleDocumentOpenOrChange(params, docs, false);
        } else if (method == "textDocument/didChange") {
            handleDocumentOpenOrChange(params, docs, true);
        } else if (method == "textDocument/didSave") {
            auto td = jget(params, "textDocument");
            if (td) {
                std::string uri = jstrOr(*td, "uri");
                std::string path = normalizePath(uriToPath(uri));
                std::string text = docTextFor(uri, docs);
                docs[path] = text;
                runDiagnostics(path, text, docs);
            }
        } else if (method == "textDocument/didClose") {
            auto td = jget(params, "textDocument");
            if (td) {
                std::string uri = jstrOr(*td, "uri");
                std::string path = normalizePath(uriToPath(uri));
                docs.erase(path);
                sendNotification("textDocument/publishDiagnostics",
                                 jobj({{"uri", jstr(pathToUri(path))}, {"diagnostics", jarr({})}}));
            }
        } else if (method == "textDocument/hover") {
            sendResult(id, handleHover(params, docs));
        } else if (method == "textDocument/definition") {
            sendResult(id, handleDefinition(params, docs));
        } else if (method == "textDocument/completion") {
            sendResult(id, handleCompletion(params, docs));
        } else if (method == "textDocument/documentSymbol") {
            sendResult(id, handleDocumentSymbol(params, docs));
        } else if (method == "textDocument/prepareRename") {
            RenameError err;
            Json result = handlePrepareRename(params, docs, err);
            if (err.code) sendError(id, err.code, err.message);
            else sendResult(id, result);
        } else if (method == "textDocument/rename") {
            RenameError err;
            Json result = handleRename(params, docs, err);
            if (err.code) sendError(id, err.code, err.message);
            else sendResult(id, result);
        } else if (method == "textDocument/formatting") {
            sendResult(id, handleFormatting(params, docs));
        } else if (method == "initialized" || method == "$/cancelRequest" ||
                   method == "workspace/didChangeConfiguration" ||
                   method == "textDocument/didChangeWatchedFiles") {
            // Notifications: nothing to do.
        } else if (hasId) {
            sendError(id, -32601, "method not found: " + method);
        }
        } catch (const std::exception& e) {
            if (hasId) sendError(id, -32603, std::string("internal error: ") + e.what());
        } catch (...) {
            if (hasId) sendError(id, -32603, "internal error");
        }
    }
    return 0;
}
