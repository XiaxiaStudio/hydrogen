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
    if (raw.extension().empty()) raw += ".hy";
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
    const std::string* text = nullptr;
};

long long keyOf(int line, int col) {
    return (static_cast<long long>(line) << 32) | static_cast<unsigned int>(col);
}

std::string typeParamsText(const std::vector<TypeParamDecl>& tps) {
    if (tps.empty()) return "";
    std::string s = "<";
    for (size_t i = 0; i < tps.size(); ++i) {
        if (i) s += ", ";
        s += tps[i].name;
        for (auto& b : tps[i].bounds) s += ": " + b;
    }
    s += ">";
    return s;
}

std::string fnSignature(const FnDecl* fn) {
    std::string s = "fn " + fn->name + typeParamsText(fn->type_params) + "(";
    for (size_t i = 0; i < fn->params.size(); ++i) {
        if (i) s += ", ";
        const Param& p = fn->params[i];
        if (p.is_self) {
            s += "self";
            continue;
        }
        s += p.name + ": ";
        if (i < fn->resolved_params.size()) s += typeToString(fn->resolved_params[i]);
        else s += "?";
    }
    s += ")";
    if (fn->resolved_ret) {
        TypePtr rt = pruneType(fn->resolved_ret);
        if (rt && rt->kind != TypeKind::Unit) s += " -> " + typeToString(rt);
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
        std::string ts = p->type ? typeToString(p->type) : "?";
        ctx.declHover[keyOf(p->loc.line, p->loc.col)] = p->name + ": " + ts;
        ctx.declDefs[p->name].push_back(p->loc);
    }
    for (auto& a : p->args) addPatternHover(a, ctx);
}

void addBlockHover(const BlockPtr& b, HoverCtx& ctx, const std::string& text) {
    if (!b) return;
    for (auto& s : b->stmts) {
        if (!s) continue;
        switch (s->kind) {
            case Stmt::Kind::Let:
            case Stmt::Kind::Var: {
                SourceLoc nameLoc = findNameLoc(s->loc, s->name, text);
                std::string ts = s->resolved_type ? typeToString(s->resolved_type) : "?";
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
                    ctx.declDefs[s->iter_name].push_back(findNameLoc(s->loc, s->iter_name, text));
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

void addExprTypes(const ExprPtr& e, HoverCtx& ctx) {
    if (!e) return;
    if (e->type) {
        std::string ts = typeToString(e->type);
        if (e->kind == Expr::Kind::Ident && !e->str_value.empty()) ts = e->str_value + ": " + ts;
        ctx.exprTypes[keyOf(e->loc.line, e->loc.col)] = ts;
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
                    ctx.declHover[key] = "trait " + tp->name + ": " + fnSignature(mp.get());
                }
                if (!ctx.callDefs.count(key)) ctx.callDefs[key] = ml;
            }
            break;
        }
    }
    if (e->kind == Expr::Kind::MethodCall && e->a && e->a->type) {
        TypePtr rt = pruneType(e->a->type);
        std::string hov = iteratorMethodHover(e->op, rt);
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
    for (auto& fp : prog.functions) {
        const FnDecl* fn = fp.get();
        SourceLoc nameLoc = findNameLoc(fn->loc, fn->name, text);
        ctx.declHover[keyOf(nameLoc.line, nameLoc.col)] = fnSignature(fn);
        ctx.declDefs[fn->name].push_back(nameLoc);
        for (size_t i = 0; i < fn->params.size(); ++i) {
            const Param& p = fn->params[i];
            if (i < fn->resolved_params.size()) {
                std::string nm = p.is_self ? "self" : p.name;
                ctx.declHover[keyOf(p.loc.line, p.loc.col)] =
                    nm + ": " + typeToString(fn->resolved_params[i]);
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
                    hov += " = " + typeToString(bit->second);
                }
            }
            ctx.declHover[keyOf(ab.loc.line, ab.loc.col)] = hov;
            ctx.declDefs[ab.name].push_back(ab.loc);
        }
        for (auto& mp : impl->methods) {
            const FnDecl* m = mp.get();
            SourceLoc nameLoc = findNameLoc(m->loc, m->name, text);
            ctx.declHover[keyOf(nameLoc.line, nameLoc.col)] = fnSignature(m);
            ctx.declDefs[m->name].push_back(nameLoc);
            for (size_t i = 0; i < m->params.size(); ++i) {
                const Param& p = m->params[i];
                if (i < m->resolved_params.size()) {
                    std::string nm = p.is_self ? "self" : p.name;
                    ctx.declHover[keyOf(p.loc.line, p.loc.col)] =
                        nm + ": " + typeToString(m->resolved_params[i]);
                    ctx.declDefs[nm].push_back(p.loc);
                }
            }
            addBlockHover(m->body, ctx, text);
        }
    }
    for (auto& tp : prog.traits) {
        const TraitDecl* t = tp.get();
        SourceLoc nameLoc = findNameLoc(t->loc, t->name, text);
        std::string sig = "trait " + t->name + " { ";
        bool firstMember = true;
        for (auto& a : t->assoc_types) {
            if (!firstMember) sig += "; ";
            firstMember = false;
            sig += "type " + a.name;
            if (!a.resolved_bounds.empty()) {
                sig += ": ";
                for (size_t bi = 0; bi < a.resolved_bounds.size(); ++bi) {
                    if (bi) sig += " + ";
                    sig += a.resolved_bounds[bi] ? a.resolved_bounds[bi]->name
                                                  : std::string("?");
                }
            }
            std::string ahov = "associated type " + a.name + " (trait " + t->name + ")";
            if (!a.resolved_bounds.empty()) {
                ahov += ": ";
                for (size_t bi = 0; bi < a.resolved_bounds.size(); ++bi) {
                    if (bi) ahov += " + ";
                    ahov += a.resolved_bounds[bi] ? a.resolved_bounds[bi]->name
                                                   : std::string("?");
                }
            }
            ctx.declHover[keyOf(a.loc.line, a.loc.col)] = ahov;
            ctx.declDefs[a.name].push_back(a.loc);
            if (!ctx.assocHover.count(a.name)) ctx.assocHover[a.name] = ahov;
        }
        for (size_t i = 0; i < t->methods.size(); ++i) {
            if (!firstMember) sig += "; ";
            firstMember = false;
            sig += fnSignature(t->methods[i].get());
        }
        sig += " }";
        ctx.declHover[keyOf(nameLoc.line, nameLoc.col)] = sig;
        ctx.declDefs[t->name].push_back(nameLoc);
        for (auto& mp : t->methods) {
            const FnDecl* m = mp.get();
            SourceLoc ml = findNameLoc(m->loc, m->name, text);
            ctx.declHover[keyOf(ml.line, ml.col)] = fnSignature(m);
            ctx.declDefs[m->name].push_back(ml);
            for (size_t i = 0; i < m->params.size(); ++i) {
                const Param& p = m->params[i];
                if (i < m->resolved_params.size()) {
                    std::string nm = p.is_self ? "self" : p.name;
                    ctx.declHover[keyOf(p.loc.line, p.loc.col)] =
                        nm + ": " + typeToString(m->resolved_params[i]);
                    ctx.declDefs[nm].push_back(p.loc);
                }
            }
            addBlockHover(m->body, ctx, text);
        }
    }
    for (auto& sp : prog.structs) {
        const StructDecl* s = sp.get();
        SourceLoc nameLoc = findNameLoc(s->loc, s->name, text);
        std::string sig = "struct " + s->name + typeParamsText(s->type_params) + " {";
        for (size_t i = 0; i < s->fields.size(); ++i) {
            sig += (i ? ", " : " ");
            sig += s->fields[i].name + ": ";
            if (i < s->resolved_field_types.size()) sig += typeToString(s->resolved_field_types[i]);
            else sig += "?";
        }
        if (!s->fields.empty()) sig += " ";
        sig += "}";
        ctx.declHover[keyOf(nameLoc.line, nameLoc.col)] = sig;
        ctx.declDefs[s->name].push_back(nameLoc);
        for (size_t i = 0; i < s->fields.size(); ++i) {
            const StructField& f = s->fields[i];
            std::string ft = i < s->resolved_field_types.size() ? typeToString(s->resolved_field_types[i]) : "?";
            ctx.declHover[keyOf(f.loc.line, f.loc.col)] = f.name + ": " + ft;
            ctx.declDefs[f.name].push_back(f.loc);
        }
    }
    for (auto& ep : prog.enums) {
        const EnumDecl* e = ep.get();
        SourceLoc nameLoc = findNameLoc(e->loc, e->name, text);
        std::string sig = "enum " + e->name + typeParamsText(e->type_params) + " {";
        for (size_t i = 0; i < e->variants.size(); ++i) {
            const EnumVariant& v = e->variants[i];
            sig += (i ? ", " : " ") + v.name;
            if (!v.resolved_types.empty()) {
                sig += "(";
                for (size_t k = 0; k < v.resolved_types.size(); ++k) {
                    if (k) sig += ", ";
                    sig += typeToString(v.resolved_types[k]);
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
                    vsig += typeToString(v.resolved_types[k]);
                }
                vsig += ")";
            }
            ctx.declHover[keyOf(v.loc.line, v.loc.col)] = vsig;
        }
    }
    for (auto& cp : prog.consts) {
        const ConstDecl* c = cp.get();
        SourceLoc nameLoc = findNameLoc(c->loc, c->name, text);
        std::string ts = c->resolved_type ? typeToString(c->resolved_type) : "?";
        ctx.declHover[keyOf(nameLoc.line, nameLoc.col)] = "const " + c->name + ": " + ts;
        ctx.declDefs[c->name].push_back(nameLoc);
        addExprTypes(c->value, ctx);
    }
    for (auto& ap : prog.aliases) {
        const TypeAliasDecl* al = ap.get();
        SourceLoc nameLoc = findNameLoc(al->loc, al->name, text);
        std::string ts = al->resolved_type ? typeToString(al->resolved_type) : "?";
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

bool locLE(const SourceLoc& l, int line1, int col1) {
    return l.line < line1 || (l.line == line1 && l.col <= col1);
}

void collectLocalCompletions(const BlockPtr& b, int curLine, int curCol,
                             const std::string& path, const std::string& text,
                             std::vector<CompletionEntry>& out) {
    if (!b) return;
    for (auto& st : b->stmts) {
        if (!st) continue;
        if (st->kind == Stmt::Kind::Let || st->kind == Stmt::Kind::Var) {
            SourceLoc nl = findNameLoc(st->loc, st->name, text);
            if (!locInFile(nl, path)) nl.file = path;
            if (locLE(nl, curLine, curCol)) {
                out.push_back({st->name, 6,
                               st->resolved_type ? typeToString(st->resolved_type) : "?"});
            }
        } else if (st->kind == Stmt::Kind::For && !st->iter_name.empty()) {
            SourceLoc nl = findNameLoc(st->loc, st->iter_name, text);
            if (!locInFile(nl, path)) nl.file = path;
            if (locLE(nl, curLine, curCol)) {
                out.push_back({st->iter_name, 6,
                               st->iter_type ? typeToString(st->iter_type) : "?"});
            }
        }
        collectLocalCompletions(st->block, curLine, curCol, path, text, out);
    }
    collectLocalCompletions(b->tail ? nullptr : nullptr, curLine, curCol, path, text, out);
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
    size_t ls = 0;
    int lineIdx = 0;
    for (size_t i = 0; i < text.size() && lineIdx < line0; ++i) {
        if (text[i] == '\n') {
            ++lineIdx;
            ls = i + 1;
        }
    }
    size_t le = text.find('\n', ls);
    if (le == std::string::npos) le = text.size();
    if (le > 0 && text[le - 1] == '\r') --le;
    std::string line = text.substr(ls, le - ls);
    int col = std::max(0, std::min(ch0, static_cast<int>(line.size())));
    auto isWord = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_';
    };
    int wstart = col;
    while (wstart > 0 && isWord(line[wstart - 1])) --wstart;
    std::string prefix = line.substr(wstart, col - wstart);
    size_t before = wstart;
    while (before > 0 && (line[before - 1] == ' ' || line[before - 1] == '\t')) --before;
    bool dotCtx = before > 0 && line[before - 1] == '.';
    bool pathCtx = before > 1 && line[before - 2] == ':' && line[before - 1] == ':';
    auto a = analyzeDocument(path, text);
    std::vector<CompletionEntry> all;
    auto addLocal = [&](const std::string& label, int kind, const std::string& detail) {
        for (auto& e : all)
            if (e.label == label) return;
        all.push_back({label, kind, detail});
    };
    auto addUnique = [&](const std::string& label, int kind, const std::string& detail) {
        for (auto& e : all)
            if (e.label == label) return;
        all.push_back({label, kind, detail});
    };
    const Program& prog = a->prog;
    if (dotCtx || pathCtx) {
        // Method / field / variant completion after '.' or '::'.
        for (auto& fp : prog.functions) {
            const FnDecl* fn = fp.get();
            if (fn->is_method || pathCtx) {
                if (fn->is_method || dotCtx || pathCtx)
                    addLocal(fn->name, 2, fnSignature(fn));
            }
        }
        for (auto& ip : prog.impls) {
            for (auto& mp : ip->methods) {
                const FnDecl* fn = mp.get();
                addLocal(fn->name, 2, fnSignature(fn));
            }
        }
        for (auto& tp : prog.traits) {
            for (auto& mp : tp->methods) {
                const FnDecl* fn = mp.get();
                addLocal(fn->name, 2, fnSignature(fn));
            }
        }
        for (auto& sp : prog.structs) {
            for (auto& f : sp->fields) addLocal(f.name, 5, typeToString(TypePtr{}));
        }
        for (auto& ep : prog.enums) {
            for (auto& v : ep->variants) addLocal(v.name, 20, "variant of " + ep->name);
        }
    } else {
        // Locals (and parameters) in the enclosing function, declared before cursor.
        const FnDecl* enclosing = nullptr;
        for (auto& fp : prog.functions) {
            const FnDecl* fn = fp.get();
            if (!locInFile(fn->loc, path)) continue;
            if (locLE(fn->loc, line0 + 1, ch0 + 1)) {
                if (!enclosing || fn->loc.line > enclosing->loc.line ||
                    (fn->loc.line == enclosing->loc.line && fn->loc.col > enclosing->loc.col)) {
                    enclosing = fn;
                }
            }
        }
        if (enclosing) {
            for (size_t i = 0; i < enclosing->params.size(); ++i) {
                const Param& pa = enclosing->params[i];
                addLocal(pa.is_self ? "self" : pa.name, 6,
                         i < enclosing->resolved_params.size()
                             ? typeToString(enclosing->resolved_params[i])
                             : "?");
            }
            collectLocalCompletions(enclosing->body, line0 + 1, ch0 + 1, path, text, all);
        }
        // Top-level declarations from all loaded files (imports included).
        for (auto& fp : prog.functions) {
            const FnDecl* fn = fp.get();
            if (fn->is_method) continue;
            addUnique(fn->name, 3, fnSignature(fn));
        }
        for (auto& sp : prog.structs) addUnique(sp->name, 22, "struct " + sp->name);
        for (auto& ep : prog.enums) addUnique(ep->name, 13, "enum " + ep->name);
        for (auto& tp : prog.traits) addUnique(tp->name, 8, "trait " + tp->name);
        for (auto& cp : prog.consts) {
            addUnique(cp->name, 21,
                      "const " + cp->name + ": " +
                          (cp->resolved_type ? typeToString(cp->resolved_type) : "?"));
        }
        for (auto& ap : prog.aliases) addUnique(ap->name, 25, "type " + ap->name);
        for (auto& kv : builtinTable()) addUnique(kv.first, 3, kv.second);
        static const char* kKeywords[] = {
            "fn", "let", "var", "if", "else", "while", "for", "in", "loop", "break",
            "continue", "return", "match", "struct", "enum", "impl", "trait", "import",
            "const", "type", "true", "false", "test", "extern", "self", "unsafe", "as", "mut",
        };
        for (const char* kw : kKeywords) addUnique(kw, 14, "keyword");
    }
    std::vector<Json> out;
    for (auto& e : all) {
        if (!prefix.empty() && e.label.compare(0, prefix.size(), prefix) != 0) continue;
        out.push_back(jobj({{"label", jstr(e.label)},
                            {"kind", jint(e.kind)},
                            {"detail", jstr(e.detail)}}));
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
        } else if (p->kind == Pattern::Kind::EnumVariant ||
                   p->kind == Pattern::Kind::Or ||
                   p->kind == Pattern::Kind::Struct) {
            // Struct patterns are normalised by Sema so `args` holds one
            // pattern per field; shorthand/id field bindings live there.
            for (auto& a : p->args) walkPattern(a);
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

struct RenameTarget {
    bool found = false;
    int binding = -1;
    std::string name;
    std::vector<std::pair<int, int>> positions;  // line, col (1-based)
};

RenameTarget findRenameTarget(std::map<std::string, std::string>& docs, const Json& params) {
    RenameTarget out;
    std::string uri;
    if (auto td = jget(params, "textDocument")) uri = jstrOr(*td, "uri");
    auto pos = jget(params, "position");
    int line0 = pos ? static_cast<int>(jintOr(*pos, "line")) : 0;
    int ch0 = pos ? static_cast<int>(jintOr(*pos, "character")) : 0;
    std::string text = docTextFor(uri, docs);
    if (text.empty()) return out;
    TokenHit hit = tokenAt(text, line0, ch0);
    if (!hit.found || hit.kind != TokKind::Ident) return out;
    std::string path = normalizePath(uriToPath(uri));
    auto a = analyzeDocument(path, text);
    const Program& prog = a->prog;
    const FnDecl* enclosing = nullptr;
    for (auto& fp : prog.functions) {
        const FnDecl* fn = fp.get();
        if (!locInFile(fn->loc, path)) continue;
        if (locLE(fn->loc, line0 + 1, ch0 + 1)) {
            if (!enclosing || fn->loc.line > enclosing->loc.line ||
                (fn->loc.line == enclosing->loc.line && fn->loc.col > enclosing->loc.col)) {
                enclosing = fn;
            }
        }
    }
    if (!enclosing) return out;
    RenameCtx ctx;
    ctx.text = &text;
    ctx.path = path;
    RenameWalker w{ctx, {}};
    w.pushScope();
    for (auto& p : enclosing->params) {
        if (p.is_self) continue;
        SourceLoc pl = p.loc;
        if (!locInFile(pl, path)) pl.file = path;
        w.bindName(p.name, pl);
    }
    w.walkBlock(enclosing->body, true);
    w.popScope();
    auto it = ctx.locBinding.find(keyOf(hit.line, hit.col));
    if (it == ctx.locBinding.end()) return out;
    int id = it->second;
    out.found = true;
    out.binding = id;
    out.name = ctx.names[id];
    for (auto& kv : ctx.locBinding) {
        if (kv.second != id) continue;
        int line = static_cast<int>(kv.first >> 32);
        int col = static_cast<int>(static_cast<unsigned int>(kv.first & 0xffffffffu));
        out.positions.push_back({line, col});
    }
    return out;
}

Json handlePrepareRename(const Json& params, std::map<std::string, std::string>& docs) {
    RenameTarget t = findRenameTarget(docs, params);
    if (!t.found || t.positions.empty()) return jnull();
    std::string uri;
    if (auto td = jget(params, "textDocument")) uri = jstrOr(*td, "uri");
    // Pick the edit range at the requested token itself.
    auto pos = jget(params, "position");
    int line = pos ? static_cast<int>(jintOr(*pos, "line")) + 1 : 1;
    int col = pos ? static_cast<int>(jintOr(*pos, "character")) + 1 : 1;
    std::pair<int, int> best = t.positions.front();
    int bestDist = 1 << 30;
    for (auto& p : t.positions) {
        int d = std::abs(p.first - line) * 10000 + std::abs(p.second - col);
        if (d < bestDist) { bestDist = d; best = p; }
    }
    (void)uri;
    return jobj({{"range", makeRange(best.first - 1, best.second - 1,
                                     best.second - 1 + static_cast<int>(t.name.size()))},
                 {"placeholder", jstr(t.name)}});
}

Json handleRename(const Json& params, std::map<std::string, std::string>& docs) {
    RenameTarget t = findRenameTarget(docs, params);
    if (!t.found) return jnull();
    std::string newName = jstrOr(params, "newName");
    if (newName.empty()) return jnull();
    if (!((newName[0] >= 'a' && newName[0] <= 'z') || (newName[0] >= 'A' && newName[0] <= 'Z') ||
          newName[0] == '_')) {
        return jnull();
    }
    for (char c : newName) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
            return jnull();
    }
    std::string uri;
    if (auto td = jget(params, "textDocument")) uri = jstrOr(*td, "uri");
    std::string path = normalizePath(uriToPath(uri));
    // Deterministic order: ascending line/col.
    std::sort(t.positions.begin(), t.positions.end());
    std::vector<Json> edits;
    for (auto& p : t.positions) {
        int c = p.second - 1;
        edits.push_back(jobj({{"range", makeRange(p.first - 1, c, c + static_cast<int>(t.name.size()))},
                              {"newText", jstr(newName)}}));
    }
    return jobj({{"changes", jobj({{pathToUri(path), jarrv(std::move(edits))}})}});
}

Json handleDocumentSymbol(const Json& params, std::map<std::string, std::string>& docs) {
    std::string uri;
    if (auto td = jget(params, "textDocument")) uri = jstrOr(*td, "uri");
    std::string text = docTextFor(uri, docs);
    if (text.empty()) return jarr({});
    std::string path = normalizePath(uriToPath(uri));
    auto a = analyzeDocument(path, text);
    const Program& prog = a->prog;
    auto sym = [&](const std::string& name, int kind, const SourceLoc& loc,
                   const std::string& container) {
        int c = std::max(0, loc.col - 1);
        Json location = jobj({{"uri", jstr(pathToUri(loc.file.empty() ? path : loc.file))},
                              {"range", makeRange(std::max(0, loc.line - 1), c,
                                                  c + static_cast<int>(name.size()))}});
        if (!container.empty()) {
            return jobj({{"name", jstr(name)}, {"kind", jint(kind)},
                         {"location", location}, {"containerName", jstr(container)}});
        }
        return jobj({{"name", jstr(name)}, {"kind", jint(kind)}, {"location", location}});
    };
    std::vector<Json> out;
    for (auto& fp : prog.functions) {
        const FnDecl* fn = fp.get();
        if (!locInFile(fn->loc, path) || fn->is_method) continue;
        out.push_back(sym(fn->name, 12, fn->loc, ""));
    }
    for (auto& sp : prog.structs) {
        if (!locInFile(sp->loc, path)) continue;
        out.push_back(sym(sp->name, 23, sp->loc, ""));
        for (auto& f : sp->fields) {
            SourceLoc fl = findNameLoc(sp->loc, f.name, text);
            out.push_back(sym(f.name, 8, fl, sp->name));
        }
    }
    for (auto& ep : prog.enums) {
        if (!locInFile(ep->loc, path)) continue;
        out.push_back(sym(ep->name, 10, ep->loc, ""));
        for (auto& v : ep->variants) out.push_back(sym(v.name, 22, v.loc, ep->name));
    }
    for (auto& tp : prog.traits) {
        if (!locInFile(tp->loc, path)) continue;
        out.push_back(sym(tp->name, 11, tp->loc, ""));
        for (auto& mp : tp->methods) out.push_back(sym(mp->name, 6, mp->loc, tp->name));
    }
    for (auto& ip : prog.impls) {
        for (auto& mp : ip->methods) {
            if (locInFile(mp->loc, path) && !mp->is_method) {
                // inherent/static methods declared in an impl block
            }
            if (locInFile(mp->loc, path)) {
                out.push_back(sym(mp->name, 6, mp->loc,
                                  ip->trait_name.empty() ? "impl" : ip->trait_name));
            }
        }
    }
    for (auto& cp : prog.consts) {
        if (locInFile(cp->loc, path)) out.push_back(sym(cp->name, 14, cp->loc, ""));
    }
    for (auto& ap : prog.aliases) {
        if (locInFile(ap->loc, path)) out.push_back(sym(ap->name, 26, ap->loc, ""));
    }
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
                {"serverInfo", jobj({{"name", jstr("hydrogen-lsp")}, {"version", jstr("0.5.0-dev")}})},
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
            sendResult(id, handlePrepareRename(params, docs));
        } else if (method == "textDocument/rename") {
            sendResult(id, handleRename(params, docs));
        } else if (method == "textDocument/formatting") {
            sendResult(id, handleFormatting(params, docs));
        } else if (method == "initialized" || method == "$/cancelRequest" ||
                   method == "workspace/didChangeConfiguration" ||
                   method == "textDocument/didChangeWatchedFiles") {
            // Notifications: nothing to do.
        } else if (hasId) {
            sendError(id, -32601, "method not found: " + method);
        }
    }
    return 0;
}
