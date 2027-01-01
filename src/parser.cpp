#include "parser.hpp"

#include <algorithm>
#include <cstdlib>
#include <functional>

Parser::Parser(std::vector<Token> tokens, std::string file)
    : toks_(std::move(tokens)), file_(std::move(file)) {}

const Token& Parser::peek(size_t off) const {
    size_t i = pos_ + off;
    if (i >= toks_.size()) return toks_.back();
    return toks_[i];
}

const Token& Parser::advance() {
    const Token& t = peek();
    last_line_ = t.loc.line;
    if (pos_ + 1 < toks_.size()) ++pos_;
    return t;
}

bool Parser::atLineEnd() const {
    return check(TokKind::RBrace) || check(TokKind::Eof) || peek().loc.line != last_line_;
}

bool Parser::exprContinue() const {
    return expr_nesting_ > 0 || peek().loc.line == last_line_;
}

bool Parser::check(TokKind kind) const { return peek().kind == kind; }

bool Parser::checkIdent(const std::string& name) const {
    return peek().kind == TokKind::Ident && peek().text == name;
}

bool Parser::match(TokKind kind) {
    if (check(kind)) {
        advance();
        return true;
    }
    return false;
}

[[noreturn]] void Parser::error(const Token& tok, const std::string& msg) const {
    throw CompileError(tok.loc, msg);
}

[[noreturn]] void Parser::errorHere(const std::string& msg) const {
    throw CompileError(peek().loc, msg);
}

const Token& Parser::expect(TokKind kind, const std::string& what) {
    if (!check(kind)) {
        std::string expected = what.empty() ? tokenKindName(kind) : what;
        errorHere("expected " + expected + ", found " + tokenKindName(peek().kind) +
                  (peek().kind == TokKind::Ident ? " '" + peek().text + "'" : ""));
    }
    return advance();
}

const Token& Parser::expectIdent(const std::string& what) {
    return expect(TokKind::Ident, what);
}

static std::shared_ptr<Expr> newExpr(Expr::Kind kind, const SourceLoc& loc) {
    auto e = std::make_shared<Expr>();
    e->kind = kind;
    e->loc = loc;
    return e;
}

static std::shared_ptr<Stmt> newStmt(Stmt::Kind kind, const SourceLoc& loc) {
    auto s = std::make_shared<Stmt>();
    s->kind = kind;
    s->loc = loc;
    return s;
}

static TypeExprPtr newTypeExpr(const SourceLoc& loc) {
    auto t = std::make_shared<TypeExpr>();
    t->loc = loc;
    return t;
}

// Synthetic `_` pattern used by the `if let` / `while let` desugaring.
static PatternPtr newWildcardPattern(const SourceLoc& loc) {
    auto p = std::make_shared<Pattern>();
    p->kind = Pattern::Kind::Wildcard;
    p->loc = loc;
    return p;
}

// Block expression wrapper (`{ ... }`) around an already-parsed block.
static ExprPtr newBlockExpr(const BlockPtr& block, const SourceLoc& loc) {
    auto e = std::make_shared<Expr>();
    e->kind = Expr::Kind::Block;
    e->loc = loc;
    e->block = block;
    return e;
}

bool Parser::consumeTypeLt() {
    if (check(TokKind::Lt)) {
        advance();
        return true;
    }
    if (check(TokKind::LtLt)) {
        // Split "<<" into one consumed '<' and one remaining '<' (e.g.
        // `Option<<T as Trait>::Item>`).
        Token& t = toks_[pos_];
        t.kind = TokKind::Lt;
        t.text = "<";
        t.loc.col += 1;
        return true;
    }
    return false;
}

bool Parser::consumeTypeGt() {
    if (check(TokKind::Gt)) {
        advance();
        return true;
    }
    if (check(TokKind::GtGt)) {
        // Split ">>" into one consumed '>' and one remaining '>'.
        Token& t = toks_[pos_];
        t.kind = TokKind::Gt;
        t.text = ">";
        t.loc.col += 1;
        return true;
    }
    return false;
}

TypeExprPtr Parser::parseType() {
    NestGuard ng(*this);
    // `impl Trait` in parameter position; desugared by parseFnDecl into a
    // synthetic type parameter. Rejected elsewhere by Sema.
    if (check(TokKind::KwImpl)) {
        const Token& kw = advance();
        auto t = newTypeExpr(kw.loc);
        t->kind = TypeExpr::Kind::ImplTrait;
        while (true) {
            t->trait_bounds.push_back(parseTraitBound("trait name"));
            if (!match(TokKind::Plus)) break;
        }
        return t;
    }
    // Raw pointer type: `*const T` / `*mut T`.
    if (check(TokKind::Star)) {
        const Token& star = advance();
        bool isMut = false;
        if (match(TokKind::KwConst)) {
            isMut = false;
        } else if (checkIdent("mut")) {
            advance();
            isMut = true;
        } else {
            errorHere("expected 'const' or 'mut' after '*' in a raw pointer type");
        }
        auto pointee = parseType();
        auto t = newTypeExpr(star.loc);
        t->kind = TypeExpr::Kind::Pointer;
        t->name = isMut ? "mut" : "const";
        t->args.push_back(pointee);
        return t;
    }
    bool fnPrefix = match(TokKind::KwFn);
    if (fnPrefix || check(TokKind::LParen)) {
        SourceLoc loc = peek().loc;
        expect(TokKind::LParen);
        std::vector<TypeExprPtr> params;
        if (!check(TokKind::RParen)) {
            while (true) {
                params.push_back(parseType());
                if (match(TokKind::Comma)) {
                    if (check(TokKind::RParen)) break;
                    continue;
                }
                break;
            }
        }
        expect(TokKind::RParen);
        expect(TokKind::Arrow, "'->' in function type");
        auto ret = parseType();
        auto t = newTypeExpr(loc);
        t->kind = TypeExpr::Kind::Function;
        t->params = std::move(params);
        t->ret = std::move(ret);
        return t;
    }
    // Qualified associated type projection: `<Base as Trait>::Item[...]`.
    if (check(TokKind::Lt)) {
        advance();
        auto base = parseType();
        if (!checkIdent("as")) {
            errorHere("expected 'as' in qualified associated type projection");
        }
        advance();
        const Token& traitName = expectIdent("trait name");
        std::vector<TypeExprPtr> traitArgs;
        if (consumeTypeLt()) {
            if (check(TokKind::Gt) || check(TokKind::GtGt)) {
                errorHere("expected type argument");
            }
            while (true) {
                traitArgs.push_back(parseType());
                if (match(TokKind::Comma)) continue;
                break;
            }
            if (!consumeTypeGt()) {
                errorHere("expected '>' to close trait type arguments");
            }
        }
        if (!consumeTypeGt()) {
            errorHere("expected '>' after trait name in qualified associated type projection");
        }
        expect(TokKind::ColonColon, "'::' after qualified trait name");
        const Token& assoc = expectIdent("associated type name");
        auto proj = newTypeExpr(assoc.loc);
        proj->kind = TypeExpr::Kind::Projection;
        proj->base = base;
        proj->qualified = true;
        proj->trait_name = traitName.text;
        proj->trait_args = std::move(traitArgs);
        proj->assoc_name = assoc.text;
        proj->name = assoc.text;
        TypeExprPtr cur = proj;
        while (match(TokKind::ColonColon)) {
            const Token& next = expectIdent("associated type name");
            auto nested = newTypeExpr(next.loc);
            nested->kind = TypeExpr::Kind::Projection;
            nested->base = cur;
            nested->assoc_name = next.text;
            nested->name = next.text;
            cur = nested;
        }
        return cur;
    }
    const Token& id = expectIdent("type name");
    auto t = newTypeExpr(id.loc);
    t->kind = TypeExpr::Kind::Named;
    t->name = id.text;
    // `dyn Trait` trait-object type. `dyn` is contextual: if no trait name
    // follows, `dyn` is still parsed as an ordinary named type (so existing
    // programs that declare a type named `dyn` keep working).
    if (id.text == "dyn" && check(TokKind::Ident)) {
        const Token& traitName = advance();
        t->kind = TypeExpr::Kind::Dyn;
        t->name = traitName.text;
        if (consumeTypeLt()) {
            if (check(TokKind::Gt) || check(TokKind::GtGt)) {
                errorHere("expected type argument");
            }
            while (true) {
                t->args.push_back(parseType());
                if (match(TokKind::Comma)) continue;
                break;
            }
            if (!consumeTypeGt()) errorHere("expected '>' to close trait type arguments");
        }
        return t;
    }
    if (consumeTypeLt()) {
        if (check(TokKind::Gt) || check(TokKind::GtGt)) {
            errorHere("expected type argument");
        }
        while (true) {
            t->args.push_back(parseGenericArg());
            if (match(TokKind::Comma)) continue;
            break;
        }
        if (!consumeTypeGt()) errorHere("expected '>' to close type arguments");
    }
    // Unqualified associated type projection: `Type::Item[...]` (for example
    // `Self::Item` or `T::Item`), with optional further nesting.
    if (match(TokKind::ColonColon)) {
        const Token& assoc = expectIdent("associated type name");
        auto proj = newTypeExpr(assoc.loc);
        proj->kind = TypeExpr::Kind::Projection;
        proj->base = t;
        proj->assoc_name = assoc.text;
        proj->name = assoc.text;
        TypeExprPtr cur = proj;
        while (match(TokKind::ColonColon)) {
            const Token& next = expectIdent("associated type name");
            auto nested = newTypeExpr(next.loc);
            nested->kind = TypeExpr::Kind::Projection;
            nested->base = cur;
            nested->assoc_name = next.text;
            nested->name = next.text;
            cur = nested;
        }
        return cur;
    }
    return t;
}

TypeExprPtr Parser::parseGenericArg() {
    if (check(TokKind::IntLit)) {
        const Token& t = advance();
        auto e = newTypeExpr(t.loc);
        e->kind = TypeExpr::Kind::ConstArg;
        e->const_value = t.int_value;
        return e;
    }
    return parseType();
}

TraitBoundDecl Parser::parseTraitBound(const std::string& what) {
    const Token& name = expectIdent(what);
    TraitBoundDecl b;
    b.name = name.text;
    b.loc = name.loc;
    if (consumeTypeLt()) {
        if (check(TokKind::Gt) || check(TokKind::GtGt)) {
            errorHere("expected type argument");
        }
        while (true) {
            b.args.push_back(parseType());
            if (match(TokKind::Comma)) continue;
            break;
        }
        if (!consumeTypeGt()) errorHere("expected '>' to close trait type arguments");
    }
    return b;
}

void Parser::parseGenericParams(std::vector<TypeParamDecl>& out,
                                std::vector<ConstParamDecl>& constOut) {
    if (!match(TokKind::Lt)) return;
    if (check(TokKind::Gt) || check(TokKind::GtGt)) errorHere("expected type parameter");
    bool seenConst = false;
    while (true) {
        if (check(TokKind::KwConst)) {
            const Token& kw = advance();
            const Token& name = expectIdent("const parameter name");
            expect(TokKind::Colon, "':' after const parameter name");
            TypeExprPtr ty = parseType();
            ConstParamDecl c;
            c.name = name.text;
            c.loc = kw.loc;
            c.type_ann = std::move(ty);
            constOut.push_back(std::move(c));
            seenConst = true;
            if (match(TokKind::Comma)) {
                if (check(TokKind::Gt) || check(TokKind::GtGt)) break;
                continue;
            }
            break;
        }
        if (seenConst) errorHere("type parameter cannot follow const generic parameter");
        const Token& name = expectIdent("type parameter name");
        TypeParamDecl p;
        p.name = name.text;
        p.loc = name.loc;
        if (match(TokKind::Colon)) {
            while (true) {
                p.bounds.push_back(parseTraitBound("trait name"));
                if (!match(TokKind::Plus)) break;
            }
        }
        out.push_back(std::move(p));
        if (match(TokKind::Comma)) {
            if (check(TokKind::Gt) || check(TokKind::GtGt)) break;
            continue;
        }
        break;
    }
    if (!consumeTypeGt()) errorHere("expected '>' to close type parameters");
}

void Parser::parseWhereClause(std::vector<TypeParamDecl>& params) {
    if (!checkIdent("where")) return;
    advance(); // `where` (contextual keyword, not a reserved word)
    if (!check(TokKind::Ident)) {
        errorHere("expected type parameter name in where clause");
    }
    while (true) {
        const Token& name = expectIdent("type parameter name in where clause");
        expect(TokKind::Colon, "':' after type parameter in where clause");
        std::vector<TraitBoundDecl> bounds;
        while (true) {
            bounds.push_back(parseTraitBound("trait name in where clause"));
            if (!match(TokKind::Plus)) break;
        }
        TypeParamDecl* target = nullptr;
        for (auto& p : params) {
            if (p.name == name.text) {
                target = &p;
                break;
            }
        }
        if (!target) {
            error(name, "unknown type parameter '" + name.text + "' in where clause");
        }
        auto sameBound = [](const TraitBoundDecl& a, const TraitBoundDecl& b) {
            if (a.name != b.name || a.args.size() != b.args.size()) return false;
            std::function<bool(const TypeExprPtr&, const TypeExprPtr&)> sameExpr =
                [&](const TypeExprPtr& x, const TypeExprPtr& y) -> bool {
                if (!x || !y) return x == y;
                if (x->kind != y->kind || x->name != y->name ||
                    x->args.size() != y->args.size()) {
                    return false;
                }
                for (size_t i = 0; i < x->args.size(); ++i) {
                    if (!sameExpr(x->args[i], y->args[i])) return false;
                }
                return true;
            };
            for (size_t i = 0; i < a.args.size(); ++i) {
                if (!sameExpr(a.args[i], b.args[i])) return false;
            }
            return true;
        };
        for (const TraitBoundDecl& bound : bounds) {
            bool present = false;
            for (const TraitBoundDecl& existing : target->bounds) {
                if (sameBound(existing, bound)) {
                    present = true;
                    break;
                }
            }
            if (!present) {
                target->bounds.push_back(bound);
            }
        }
        if (!match(TokKind::Comma)) break;
        if (check(TokKind::LBrace) || check(TokKind::Semicolon) || check(TokKind::Eof)) break;
    }
}

std::vector<Param> Parser::parseParams() {
    std::vector<Param> params;
    expect(TokKind::LParen);
    if (!check(TokKind::RParen)) {
        while (true) {
            if (checkIdent("var")) advance();
            const Token& name = expectIdent("parameter name");
            Param p;
            p.name = name.text;
            p.loc = name.loc;
            if (name.text == "self" && !check(TokKind::Colon)) {
                p.is_self = true;
                p.type = nullptr;
            } else {
                expect(TokKind::Colon, "':' after parameter name");
                p.type = parseType();
            }
            params.push_back(std::move(p));
            if (match(TokKind::Comma)) {
                if (check(TokKind::RParen)) break;
                continue;
            }
            break;
        }
    }
    expect(TokKind::RParen);
    return params;
}

Parser::ItemAttrs Parser::parseAttributes() {
    ItemAttrs attrs;
    while (check(TokKind::Hash)) {
        const Token& hash = advance();
        attrs.any = true;
        attrs.loc = hash.loc;
        expect(TokKind::LBracket, "'[' after '#'");
        const Token& name = expectIdent("attribute name");
        if (name.text == "panic_handler" || name.text == "global_allocator") {
            // Argument-less system-hook attributes (SPEC §14.7). They are
            // accepted syntactically on any top-level item; parseItem reports
            // "only supported on top-level functions" for the wrong item so
            // the formatter and LSP can still parse such declarations.
            if (check(TokKind::LParen)) {
                errorHere("attribute '#[" + name.text + "]' takes no arguments");
            }
            expect(TokKind::RBracket, "']' to close attribute");
            if (name.text == "panic_handler") {
                if (attrs.panicHandler) error(name, "duplicate '#[panic_handler]' attribute");
                attrs.panicHandler = true;
                attrs.panicLoc = hash.loc;
            } else {
                if (attrs.globalAllocator) {
                    error(name, "duplicate '#[global_allocator]' attribute");
                }
                attrs.globalAllocator = true;
                attrs.globalLoc = hash.loc;
            }
            continue;
        }
        if (name.text == "link_name") {
            // `#[link_name = "symbol"]` (FFI symbol mapping). Parsed
            // permissively: a missing/non-string argument, a trailing
            // expression, empty strings and duplicates are recorded for Sema
            // to diagnose so the formatter and LSP can still process the file.
            LinkNameAttr& ln = attrs.linkName;
            if (ln.count == 0) ln.loc = hash.loc;
            ++ln.count;
            const bool first = ln.count == 1;
            auto skipToBracket = [&]() {
                int depth = 0;
                while (!check(TokKind::Eof)) {
                    if (check(TokKind::RBracket) && depth == 0) break;
                    if (check(TokKind::LParen) || check(TokKind::LBracket) ||
                        check(TokKind::LBrace)) {
                        ++depth;
                    } else if (check(TokKind::RParen) || check(TokKind::RBracket) ||
                               check(TokKind::RBrace)) {
                        if (depth > 0) --depth;
                    }
                    advance();
                }
            };
            if (match(TokKind::Eq)) {
                if (check(TokKind::StringLit)) {
                    const Token& sym = advance();
                    if (first) {
                        ln.hasValue = true;
                        ln.stringValue = true;
                        ln.value = sym.text;
                    }
                    if (!check(TokKind::RBracket)) {
                        // e.g. `#[link_name = "a" + "b"]`: not a single literal.
                        if (first) {
                            ln.stringValue = false;
                            ln.value.clear();
                        }
                        skipToBracket();
                    }
                } else if (!check(TokKind::RBracket)) {
                    if (first) {
                        ln.hasValue = true;
                        ln.stringValue = false;
                    }
                    skipToBracket();
                }
            } else if (!check(TokKind::RBracket)) {
                // e.g. `#[link_name("x")]` (no '=').
                if (first) {
                    ln.hasValue = true;
                    ln.stringValue = false;
                }
                skipToBracket();
            }
            expect(TokKind::RBracket, "']' to close #[link_name] attribute");
            continue;
        }
        if (name.text != "repr") {
            error(name, "unknown attribute '" + name.text +
                            "' (supported: #[repr(...)], #[link_name = \"...\"], "
                            "#[panic_handler], #[global_allocator])");
        }
        if (attrs.reprLoc.line == 0) attrs.reprLoc = hash.loc;
        expect(TokKind::LParen, "'(' after 'repr'");
        if (check(TokKind::RParen)) {
            errorHere("expected a repr hint such as 'C', 'packed', or 'align(N)'");
        }
        while (true) {
            const Token& hint = expectIdent("repr hint");
            if (hint.text == "C") {
                if (attrs.c) error(hint, "duplicate representation hint 'C'");
                attrs.c = true;
            } else if (hint.text == "packed") {
                if (check(TokKind::LParen)) {
                    errorHere("repr(packed(N)) is not supported; use 'repr(packed)'");
                }
                if (attrs.packed) error(hint, "duplicate representation hint 'packed'");
                attrs.packed = true;
            } else if (hint.text == "align") {
                if (!check(TokKind::LParen)) {
                    errorHere("expected '(' after 'align' in repr attribute");
                }
                advance();
                if (!check(TokKind::IntLit)) {
                    errorHere("expected an integer alignment in repr(align(N))");
                }
                const Token& num = advance();
                long long v = num.int_value;
                if (v <= 0 || (v & (v - 1)) != 0 || v > 4096) {
                    error(num, "repr(align(N)) requires a positive power-of-two alignment "
                               "(1, 2, 4, ... up to 4096)");
                }
                expect(TokKind::RParen, "')' after alignment in repr(align(N))");
                if (attrs.align != 0) error(hint, "duplicate 'align' repr hint");
                attrs.align = static_cast<int>(v);
            } else {
                error(hint, "unknown repr hint '" + hint.text +
                                "' (expected 'C', 'packed', or 'align(N)')");
            }
            if (match(TokKind::Comma)) continue;
            break;
        }
        expect(TokKind::RParen, "')' to close #[repr(...)]");
        expect(TokKind::RBracket, "']' to close attribute");
        // Conflicting / nonsensical combinations are diagnosed by Sema so the
        // formatter and LSP can still parse such declarations.
    }
    return attrs;
}

void Parser::parseItem(Program& prog) {
    if (checkIdent("pub")) {
        advance();
    }
    ItemAttrs attrs = parseAttributes();
    auto hasRepr = [&]() { return attrs.c || attrs.packed || attrs.align > 0; };
    auto rejectRepr = [&]() {
        if (hasRepr()) {
            errorHere("attribute '#[repr(...)]' is only supported on struct and enum "
                      "declarations");
        }
    };
    // System-hook attributes are recorded on every item kind; Sema reports
    // "only supported on top-level functions" for the wrong item (keeping the
    // parser permissive for the formatter and LSP).
    HookAttrs hooks;
    hooks.panicHandler = attrs.panicHandler;
    hooks.globalAllocator = attrs.globalAllocator;
    hooks.loc = attrs.panicHandler ? attrs.panicLoc : attrs.globalLoc;
    hooks.linkName = attrs.linkName;
    auto attachFnAttrs = [&](const FnDeclPtr& fn) {
        rejectRepr();
        fn->attrPanicHandler = attrs.panicHandler;
        fn->attrGlobalAllocator = attrs.globalAllocator;
        fn->attrLoc = hooks.loc;
        fn->linkName = attrs.linkName;
    };
    if (checkIdent("async") && peek(1).kind == TokKind::KwFn) {
        auto fn = parseFnDecl(true);
        attachFnAttrs(fn);
        prog.functions.push_back(fn);
        return;
    }
    if (checkIdent("unsafe")) {
        bool asyncNext = peek(1).kind == TokKind::Ident && peek(1).text == "async" &&
                         peek(2).kind == TokKind::KwFn;
        if (peek(1).kind != TokKind::KwFn && !asyncNext) {
            errorHere("expected 'fn' after 'unsafe' at top level "
                      "(unsafe blocks are expressions: 'unsafe { ... }'; "
                      "async functions are written 'async fn' or 'unsafe async fn')");
        }
        auto fn = parseFnDecl(true);
        attachFnAttrs(fn);
        prog.functions.push_back(fn);
        return;
    }
    switch (peek().kind) {
        case TokKind::KwImport:
            rejectRepr();
            {
                auto d = parseImport();
                d->hooks = hooks;
                prog.imports.push_back(d);
            }
            break;
        case TokKind::KwFn: {
            auto fn = parseFnDecl(true);
            attachFnAttrs(fn);
            prog.functions.push_back(fn);
            break;
        }
        case TokKind::KwExtern:
            rejectRepr();
            {
                auto fn = parseExternFnDecl();
                attachFnAttrs(fn);
                prog.functions.push_back(fn);
            }
            break;
        case TokKind::KwStruct: {
            auto d = parseStructDecl();
            d->reprC = attrs.c;
            d->reprPacked = attrs.packed;
            d->reprAlign = attrs.align;
            d->hooks = hooks;
            prog.structs.push_back(d);
            break;
        }
        case TokKind::KwEnum: {
            auto d = parseEnumDecl();
            d->reprC = attrs.c;
            d->reprPacked = attrs.packed;
            d->reprAlign = attrs.align;
            d->hooks = hooks;
            prog.enums.push_back(d);
            break;
        }
        case TokKind::KwImpl:
            rejectRepr();
            {
                auto d = parseImplDecl();
                d->hooks = hooks;
                prog.impls.push_back(d);
            }
            break;
        case TokKind::KwTrait:
            rejectRepr();
            {
                auto d = parseTraitDecl();
                d->hooks = hooks;
                prog.traits.push_back(d);
            }
            break;
        case TokKind::KwConst:
            rejectRepr();
            {
                auto d = parseConstDecl();
                d->hooks = hooks;
                prog.consts.push_back(d);
            }
            break;
        case TokKind::KwType:
            rejectRepr();
            {
                auto d = parseTypeAliasDecl();
                d->hooks = hooks;
                prog.aliases.push_back(d);
            }
            break;
        case TokKind::KwTest:
            rejectRepr();
            {
                auto d = parseTestDecl();
                d->hooks = hooks;
                prog.tests.push_back(d);
            }
            break;
        case TokKind::Semicolon:
            rejectRepr();
            if (attrs.any) {
                errorHere("attribute is not attached to a declaration");
            }
            advance();
            break;
        default:
            errorHere("expected top-level declaration, found " + tokenKindName(peek().kind) +
                      (peek().kind == TokKind::Ident ? " '" + peek().text + "'" : ""));
    }
}

Program Parser::parseProgram() {
    Program prog;
    while (!check(TokKind::Eof)) {
        parseItem(prog);
    }
    return prog;
}

ImportDeclPtr Parser::parseImport() {
    const Token& kw = expect(TokKind::KwImport);
    auto d = std::make_shared<ImportDecl>();
    d->loc = kw.loc;
    if (check(TokKind::StringLit)) {
        d->path = advance().text;
    } else if (check(TokKind::Ident)) {
        d->path = advance().text;
    } else {
        errorHere("expected import path string or identifier");
    }
    match(TokKind::Semicolon);
    return d;
}

FnDeclPtr Parser::parseFnDecl(bool require_body) {
    bool isUnsafe = false;
    if (checkIdent("unsafe")) {
        advance();
        isUnsafe = true;
    }
    bool isAsync = false;
    if (checkIdent("async") && peek(1).kind == TokKind::KwFn) {
        advance();
        isAsync = true;
    }
    const Token& kw = expect(TokKind::KwFn);
    const Token& name = expectIdent("function name");
    auto fn = std::make_shared<FnDecl>();
    fn->name = name.text;
    fn->loc = kw.loc;
    fn->is_unsafe = isUnsafe;
    fn->is_async = isAsync;
    parseGenericParams(fn->type_params, fn->const_params);
    fn->params = parseParams();
    desugarImplTraitParams(fn.get());
    if (match(TokKind::Arrow)) {
        fn->ret_type = parseType();
    }
    parseWhereClause(fn->type_params);
    if (isAsync) ++async_depth_;
    if (require_body) {
        fn->body = parseBlock();
    } else {
        if (check(TokKind::LBrace)) {
            // Trait methods may provide a default implementation body.
            fn->body = parseBlock();
        } else if (!match(TokKind::Semicolon) && !atLineEnd()) {
            errorHere("expected ';' or a newline after trait method signature");
        }
    }
    if (isAsync) --async_depth_;
    return fn;
}

void Parser::desugarImplTraitParams(FnDecl* fn) {
    std::unordered_set<std::string> names;
    for (auto& tp : fn->type_params) names.insert(tp.name);
    int index = 0;
    for (auto& p : fn->params) {
        if (!p.type || p.type->kind != TypeExpr::Kind::ImplTrait) continue;
        std::string name;
        do {
            name = "__impl" + std::to_string(index++);
        } while (names.count(name));
        names.insert(name);
        TypeParamDecl tp;
        tp.name = name;
        tp.bounds = p.type->trait_bounds;
        tp.loc = p.type->loc;
        fn->type_params.push_back(tp);
        auto named = newTypeExpr(p.type->loc);
        named->kind = TypeExpr::Kind::Named;
        named->name = name;
        p.type = named;
    }
}

FnDeclPtr Parser::parseExternFnDecl() {
    const Token& kw = expect(TokKind::KwExtern);
    if (!check(TokKind::StringLit)) errorHere("expected ABI string after 'extern'");
    std::string abi = advance().text;
    // Known ABI names and target applicability are validated by Sema (and the
    // backend for per-target rules); the parser accepts any string literal so
    // diagnostics have a source location and fmt/LSP can still parse the file.
    expect(TokKind::KwFn);
    const Token& name = expectIdent("function name");
    auto fn = std::make_shared<FnDecl>();
    fn->name = name.text;
    fn->loc = kw.loc;
    fn->is_extern = true;
    fn->extern_abi = abi;
    parseGenericParams(fn->type_params, fn->const_params);
    fn->params = parseParams();
    if (match(TokKind::Arrow)) fn->ret_type = parseType();
    parseWhereClause(fn->type_params);
    if (check(TokKind::LBrace)) {
        // Parsed permissively; Sema rejects extern declarations with a body.
        fn->body = parseBlock();
    }
    if (!match(TokKind::Semicolon) && !atLineEnd()) {
        errorHere("expected ';' or a newline after extern function declaration");
    }
    return fn;
}

StructDeclPtr Parser::parseStructDecl() {
    const Token& kw = expect(TokKind::KwStruct);
    const Token& name = expectIdent("struct name");
    auto d = std::make_shared<StructDecl>();
    d->name = name.text;
    d->loc = kw.loc;
    parseGenericParams(d->type_params, d->const_params);
    parseWhereClause(d->type_params);
    expect(TokKind::LBrace, "'{' after struct name");
    while (!check(TokKind::RBrace) && !check(TokKind::Eof)) {
        const Token& fname = expectIdent("field name");
        expect(TokKind::Colon, "':' after field name");
        StructField f;
        f.name = fname.text;
        f.loc = fname.loc;
        f.type = parseType();
        d->fields.push_back(std::move(f));
        if (!match(TokKind::Comma)) break;
    }
    expect(TokKind::RBrace, "'}' after struct fields");
    return d;
}

EnumDeclPtr Parser::parseEnumDecl() {
    const Token& kw = expect(TokKind::KwEnum);
    const Token& name = expectIdent("enum name");
    auto d = std::make_shared<EnumDecl>();
    d->name = name.text;
    d->loc = kw.loc;
    parseGenericParams(d->type_params, d->const_params);
    parseWhereClause(d->type_params);
    expect(TokKind::LBrace, "'{' after enum name");
    while (!check(TokKind::RBrace) && !check(TokKind::Eof)) {
        const Token& vname = expectIdent("variant name");
        EnumVariant v;
        v.name = vname.text;
        v.loc = vname.loc;
        if (match(TokKind::LParen)) {
            if (!check(TokKind::RParen)) {
                while (true) {
                    v.field_types.push_back(parseType());
                    if (match(TokKind::Comma)) {
                        if (check(TokKind::RParen)) break;
                        continue;
                    }
                    break;
                }
            }
            expect(TokKind::RParen);
        }
        d->variants.push_back(std::move(v));
        if (!match(TokKind::Comma)) break;
    }
    expect(TokKind::RBrace, "'}' after enum variants");
    return d;
}

ImplDeclPtr Parser::parseImplDecl() {
    const Token& kw = expect(TokKind::KwImpl);
    auto d = std::make_shared<ImplDecl>();
    d->loc = kw.loc;
    parseGenericParams(d->type_params, d->const_params);
    TypeExprPtr first = parseType();
    if (match(TokKind::KwFor)) {
        if (first->kind != TypeExpr::Kind::Named) {
            error(kw, "expected a trait name before 'for' in impl");
        }
        d->trait_name = first->name;
        d->trait_args = first->args;
        d->target = parseType();
    } else {
        d->target = first;
    }
    parseWhereClause(d->type_params);
    expect(TokKind::LBrace, "'{' after impl header");
    while (!check(TokKind::RBrace) && !check(TokKind::Eof)) {
        if (check(TokKind::Semicolon)) { advance(); continue; }
        if (check(TokKind::KwType)) {
            advance();
            const Token& name = expectIdent("associated type name");
            AssocTypeBinding b;
            b.name = name.text;
            b.loc = name.loc;
            expect(TokKind::Eq, "'=' in associated type binding");
            b.type = parseType();
            if (!match(TokKind::Semicolon) && !atLineEnd()) {
                errorHere("expected ';' or a newline after associated type binding");
            }
            d->assoc_types.push_back(std::move(b));
            continue;
        }
        d->methods.push_back(parseFnDecl(true));
    }
    expect(TokKind::RBrace, "'}' after impl methods");
    return d;
}

TraitDeclPtr Parser::parseTraitDecl() {
    const Token& kw = expect(TokKind::KwTrait);
    const Token& name = expectIdent("trait name");
    auto d = std::make_shared<TraitDecl>();
    d->name = name.text;
    d->loc = kw.loc;
    parseGenericParams(d->type_params, d->const_params);
    if (match(TokKind::Colon)) {
        while (true) {
            d->supertraits.push_back(parseTraitBound("supertrait name"));
            if (!match(TokKind::Plus)) break;
        }
    }
    expect(TokKind::LBrace, "'{' after trait name");
    while (!check(TokKind::RBrace) && !check(TokKind::Eof)) {
        if (check(TokKind::Semicolon)) { advance(); continue; }
        if (check(TokKind::KwType)) {
            advance();
            const Token& name = expectIdent("associated type name");
            AssocTypeDecl a;
            a.name = name.text;
            a.loc = name.loc;
            if (match(TokKind::Colon)) {
                while (true) {
                    a.bounds.push_back(parseTraitBound("trait name"));
                    if (!match(TokKind::Plus)) break;
                }
            }
            if (match(TokKind::Eq)) {
                a.default_type = parseType();
            }
            if (!match(TokKind::Semicolon) && !atLineEnd()) {
                errorHere("expected ';' or a newline after associated type declaration");
            }
            d->assoc_types.push_back(std::move(a));
            continue;
        }
        d->methods.push_back(parseFnDecl(false));
    }
    expect(TokKind::RBrace, "'}' after trait methods");
    return d;
}

ConstDeclPtr Parser::parseConstDecl() {
    const Token& kw = expect(TokKind::KwConst);
    const Token& name = expectIdent("constant name");
    auto d = std::make_shared<ConstDecl>();
    d->name = name.text;
    d->loc = kw.loc;
    if (match(TokKind::Colon)) d->type_ann = parseType();
    expect(TokKind::Eq, "'=' in const declaration");
    d->value = parseExpr();
    if (!match(TokKind::Semicolon) && !atLineEnd()) {
        errorHere("expected ';' or a newline after const declaration");
    }
    return d;
}

TypeAliasDeclPtr Parser::parseTypeAliasDecl() {
    const Token& kw = expect(TokKind::KwType);
    const Token& name = expectIdent("type alias name");
    auto d = std::make_shared<TypeAliasDecl>();
    d->name = name.text;
    d->loc = kw.loc;
    if (check(TokKind::Lt)) {
        errorHere("generic type aliases are not supported yet");
    }
    expect(TokKind::Eq, "'=' in type alias");
    d->target = parseType();
    if (!match(TokKind::Semicolon) && !atLineEnd()) {
        errorHere("expected ';' or a newline after type alias");
    }
    return d;
}

TestDeclPtr Parser::parseTestDecl() {
    const Token& kw = expect(TokKind::KwTest);
    auto d = std::make_shared<TestDecl>();
    d->loc = kw.loc;
    if (!check(TokKind::StringLit)) errorHere("expected test name string");
    d->name = advance().text;
    d->body = parseBlock();
    return d;
}

BlockPtr Parser::parseBlock() {
    NestGuard ng(*this);
    const Token& open = expect(TokKind::LBrace);
    auto b = std::make_shared<Block>();
    b->loc = open.loc;
    while (!check(TokKind::RBrace) && !check(TokKind::Eof)) {
        if (match(TokKind::Semicolon)) continue;
        if (check(TokKind::KwLet)) {
            b->stmts.push_back(parseLetStmt(false));
            continue;
        }
        if (check(TokKind::KwVar)) {
            b->stmts.push_back(parseLetStmt(true));
            continue;
        }
        if (check(TokKind::KwReturn)) {
            b->stmts.push_back(parseReturnStmt());
            continue;
        }
        if (check(TokKind::KwBreak)) {
            b->stmts.push_back(parseBreakStmt());
            continue;
        }
        if (check(TokKind::KwContinue)) {
            b->stmts.push_back(parseContinueStmt());
            continue;
        }
        if (check(TokKind::KwWhile)) {
            b->stmts.push_back(parseWhileStmt());
            match(TokKind::Semicolon);
            continue;
        }
        if (check(TokKind::KwFor)) {
            b->stmts.push_back(parseForStmt());
            match(TokKind::Semicolon);
            continue;
        }
        if (check(TokKind::KwLoop)) {
            b->stmts.push_back(parseLoopStmt());
            match(TokKind::Semicolon);
            continue;
        }

        ExprPtr e = parseExpr();
        if (match(TokKind::Semicolon)) {
            auto s = newStmt(Stmt::Kind::Expr, e->loc);
            s->expr = e;
            b->stmts.push_back(s);
            continue;
        }
        if (check(TokKind::RBrace)) {
            b->tail = e;
            break;
        }
        if (isBlockLike(e)) {
            auto s = newStmt(Stmt::Kind::Expr, e->loc);
            s->expr = e;
            b->stmts.push_back(s);
            continue;
        }
        if (atLineEnd()) {
            auto s = newStmt(Stmt::Kind::Expr, e->loc);
            s->expr = e;
            b->stmts.push_back(s);
            continue;
        }
        errorHere("expected ';' after expression");
    }
    expect(TokKind::RBrace, "'}'");
    return b;
}

StmtPtr Parser::parseLetStmt(bool is_var) {
    const Token& kw = advance();
    const Token& name = expectIdent("variable name");
    auto s = newStmt(is_var ? Stmt::Kind::Var : Stmt::Kind::Let, kw.loc);
    s->name = name.text;
    if (match(TokKind::Colon)) s->type_ann = parseType();
    expect(TokKind::Eq, "'=' in variable declaration");
    s->expr = parseExpr();
    if (!match(TokKind::Semicolon) && !atLineEnd()) {
        errorHere("expected ';' or a newline after variable declaration");
    }
    return s;
}

StmtPtr Parser::parseReturnStmt() {
    const Token& kw = advance();
    auto s = newStmt(Stmt::Kind::Return, kw.loc);
    if (!check(TokKind::Semicolon) && !check(TokKind::RBrace) && peek().loc.line == kw.loc.line) {
        s->expr = parseExpr();
    }
    if (!match(TokKind::Semicolon) && !atLineEnd()) {
        errorHere("expected ';' or a newline after return statement");
    }
    return s;
}

StmtPtr Parser::parseBreakStmt() {
    const Token& kw = advance();
    auto s = newStmt(Stmt::Kind::Break, kw.loc);
    if (!match(TokKind::Semicolon) && !atLineEnd()) {
        errorHere("expected ';' or a newline after break");
    }
    return s;
}

StmtPtr Parser::parseContinueStmt() {
    const Token& kw = advance();
    auto s = newStmt(Stmt::Kind::Continue, kw.loc);
    if (!match(TokKind::Semicolon) && !atLineEnd()) {
        errorHere("expected ';' or a newline after continue");
    }
    return s;
}

StmtPtr Parser::parseWhileStmt() {
    const Token& kw = advance();
    if (check(TokKind::KwLet)) return parseWhileLetStmt(kw);
    auto s = newStmt(Stmt::Kind::While, kw.loc);
    s->expr = parseExprNoStruct();
    s->block = parseBlock();
    return s;
}

// `while let pattern = expr { body }` desugars to
//
//     loop {
//         match expr {
//             pattern => body,
//             _ => break,
//         }
//     }
//
// so the scrutinee is evaluated once per iteration, `break` in the body exits
// the loop, `continue` re-evaluates the scrutinee, and `return` unwinds to the
// enclosing function. The synthetic wildcard arm is marked `synthetic` so
// sema does not report it as unreachable when the user pattern is irrefutable.
StmtPtr Parser::parseWhileLetStmt(const Token& kw) {
    advance();  // 'let'
    PatternPtr pat = parsePattern();
    if (check(TokKind::KwIf)) {
        errorHere("match guards are not supported in 'while let'; use a loop and match instead");
    }
    expect(TokKind::Eq, "'=' after 'while let' pattern");
    ExprPtr scrutinee = parseExprNoStruct();
    if (check(TokKind::KwIf)) {
        errorHere("match guards are not supported in 'while let'; use a loop and match instead");
    }
    BlockPtr body = parseBlock();

    auto m = newExpr(Expr::Kind::Match, kw.loc);
    m->a = scrutinee;
    m->match_sugar = Expr::MatchSugar::WhileLet;
    MatchArm bodyArm;
    bodyArm.loc = pat->loc;
    bodyArm.pattern = pat;
    bodyArm.body = newBlockExpr(body, body->loc);
    m->arms.push_back(std::move(bodyArm));

    auto exitBlock = std::make_shared<Block>();
    exitBlock->loc = kw.loc;
    exitBlock->stmts.push_back(newStmt(Stmt::Kind::Break, kw.loc));
    MatchArm exitArm;
    exitArm.loc = kw.loc;
    exitArm.synthetic = true;
    exitArm.pattern = newWildcardPattern(kw.loc);
    exitArm.body = newBlockExpr(exitBlock, kw.loc);
    m->arms.push_back(std::move(exitArm));

    auto loop = newStmt(Stmt::Kind::Loop, kw.loc);
    auto loopBlock = std::make_shared<Block>();
    loopBlock->loc = kw.loc;
    auto matchStmt = newStmt(Stmt::Kind::Expr, kw.loc);
    matchStmt->expr = m;
    loopBlock->stmts.push_back(matchStmt);
    loop->block = loopBlock;
    return loop;
}

StmtPtr Parser::parseForStmt() {
    const Token& kw = advance();
    const Token& name = expectIdent("loop variable name");
    expect(TokKind::KwIn, "'in' in for loop");
    auto s = newStmt(Stmt::Kind::For, kw.loc);
    s->iter_name = name.text;
    s->iter_expr = parseExprNoStruct();
    s->block = parseBlock();
    return s;
}

StmtPtr Parser::parseLoopStmt() {
    const Token& kw = advance();
    auto s = newStmt(Stmt::Kind::Loop, kw.loc);
    s->block = parseBlock();
    return s;
}

bool Parser::isAssignOp(TokKind kind) {
    switch (kind) {
        case TokKind::Eq: case TokKind::PlusEq: case TokKind::MinusEq:
        case TokKind::StarEq: case TokKind::SlashEq: case TokKind::PercentEq:
        case TokKind::AmpEq: case TokKind::PipeEq: case TokKind::CaretEq:
        case TokKind::LtLtEq: case TokKind::GtGtEq:
            return true;
        default:
            return false;
    }
}

std::string Parser::assignOpText(TokKind kind) {
    switch (kind) {
        case TokKind::Eq: return "=";
        case TokKind::PlusEq: return "+=";
        case TokKind::MinusEq: return "-=";
        case TokKind::StarEq: return "*=";
        case TokKind::SlashEq: return "/=";
        case TokKind::PercentEq: return "%=";
        case TokKind::AmpEq: return "&=";
        case TokKind::PipeEq: return "|=";
        case TokKind::CaretEq: return "^=";
        case TokKind::LtLtEq: return "<<=";
        case TokKind::GtGtEq: return ">>=";
        default: return "=";
    }
}

bool Parser::isBlockLike(const ExprPtr& e) {
    if (!e) return false;
    return e->kind == Expr::Kind::Block || e->kind == Expr::Kind::If ||
           e->kind == Expr::Kind::Match;
}

ExprPtr Parser::parseExpr() { return parseAssignment(); }

ExprPtr Parser::parseExprNoStruct() {
    bool saved = allow_struct_lit_;
    allow_struct_lit_ = false;
    ExprPtr e = parseExpr();
    allow_struct_lit_ = saved;
    return e;
}

ExprPtr Parser::parseExprAllowStruct() {
    bool saved = allow_struct_lit_;
    allow_struct_lit_ = true;
    ExprPtr e = parseExpr();
    allow_struct_lit_ = saved;
    return e;
}

ExprPtr Parser::parseAssignment() {
    NestGuard ng(*this);
    ExprPtr left = parseRange();
    if (exprContinue() && isAssignOp(peek().kind)) {
        const Token& op = advance();
        ExprPtr right = parseAssignment();
        auto e = newExpr(Expr::Kind::Assign, op.loc);
        e->a = left;
        e->b = right;
        e->op = assignOpText(op.kind);
        return e;
    }
    return left;
}

ExprPtr Parser::parseRange() {
    ExprPtr left = parseOr();
    if (exprContinue() && (check(TokKind::DotDot) || check(TokKind::DotDotEq))) {
        const Token& op = advance();
        auto e = newExpr(Expr::Kind::Range, op.loc);
        e->a = left;
        e->b = parseOr();
        e->inclusive = op.kind == TokKind::DotDotEq;
        return e;
    }
    return left;
}

ExprPtr Parser::parseOr() {
    ExprPtr left = parseAnd();
    while (exprContinue() && check(TokKind::PipePipe)) {
        const Token& op = advance();
        auto e = newExpr(Expr::Kind::Binary, op.loc);
        e->op = op.text;
        e->a = left;
        e->b = parseAnd();
        left = e;
    }
    return left;
}

ExprPtr Parser::parseAnd() {
    ExprPtr left = parseEquality();
    while (exprContinue() && check(TokKind::AmpAmp)) {
        const Token& op = advance();
        auto e = newExpr(Expr::Kind::Binary, op.loc);
        e->op = op.text;
        e->a = left;
        e->b = parseEquality();
        left = e;
    }
    return left;
}

ExprPtr Parser::parseEquality() {
    ExprPtr left = parseComparison();
    while (exprContinue() && (check(TokKind::EqEq) || check(TokKind::BangEq))) {
        const Token& op = advance();
        auto e = newExpr(Expr::Kind::Binary, op.loc);
        e->op = op.text;
        e->a = left;
        e->b = parseComparison();
        left = e;
    }
    return left;
}

ExprPtr Parser::parseComparison() {
    ExprPtr left = parseBitOr();
    while (exprContinue() && (check(TokKind::Lt) || check(TokKind::LtEq) ||
                              check(TokKind::Gt) || check(TokKind::GtEq))) {
        const Token& op = advance();
        auto e = newExpr(Expr::Kind::Binary, op.loc);
        e->op = op.text;
        e->a = left;
        e->b = parseBitOr();
        left = e;
    }
    return left;
}

ExprPtr Parser::parseBitOr() {
    ExprPtr left = parseBitXor();
    while (exprContinue() && check(TokKind::Pipe)) {
        const Token& op = advance();
        auto e = newExpr(Expr::Kind::Binary, op.loc);
        e->op = op.text;
        e->a = left;
        e->b = parseBitXor();
        left = e;
    }
    return left;
}

ExprPtr Parser::parseBitXor() {
    ExprPtr left = parseBitAnd();
    while (exprContinue() && check(TokKind::Caret)) {
        const Token& op = advance();
        auto e = newExpr(Expr::Kind::Binary, op.loc);
        e->op = op.text;
        e->a = left;
        e->b = parseBitAnd();
        left = e;
    }
    return left;
}

ExprPtr Parser::parseBitAnd() {
    ExprPtr left = parseShift();
    while (exprContinue() && check(TokKind::Amp)) {
        const Token& op = advance();
        auto e = newExpr(Expr::Kind::Binary, op.loc);
        e->op = op.text;
        e->a = left;
        e->b = parseShift();
        left = e;
    }
    return left;
}

ExprPtr Parser::parseShift() {
    ExprPtr left = parseAdd();
    while (exprContinue() && (check(TokKind::LtLt) || check(TokKind::GtGt))) {
        const Token& op = advance();
        auto e = newExpr(Expr::Kind::Binary, op.loc);
        e->op = op.text;
        e->a = left;
        e->b = parseAdd();
        left = e;
    }
    return left;
}

ExprPtr Parser::parseAdd() {
    ExprPtr left = parseMul();
    while (exprContinue() && (check(TokKind::Plus) || check(TokKind::Minus))) {
        const Token& op = advance();
        auto e = newExpr(Expr::Kind::Binary, op.loc);
        e->op = op.text;
        e->a = left;
        e->b = parseMul();
        left = e;
    }
    return left;
}

ExprPtr Parser::parseMul() {
    ExprPtr left = parseCast();
    while (exprContinue() &&
           (check(TokKind::Star) || check(TokKind::Slash) || check(TokKind::Percent))) {
        const Token& op = advance();
        auto e = newExpr(Expr::Kind::Binary, op.loc);
        e->op = op.text;
        e->a = left;
        e->b = parseCast();
        left = e;
    }
    return left;
}

ExprPtr Parser::parseCast() {
    ExprPtr e = parseUnary();
    while (checkIdent("as")) {
        const Token& asTok = advance();
        auto cast = newExpr(Expr::Kind::Cast, asTok.loc);
        cast->a = e;
        cast->cast_type = parseType();
        e = cast;
    }
    return e;
}

ExprPtr Parser::parseUnary() {
    NestGuard ng(*this);
    if (check(TokKind::Minus) || check(TokKind::Bang) || check(TokKind::Tilde) ||
        check(TokKind::Star)) {
        const Token& op = advance();
        auto e = newExpr(Expr::Kind::Unary, op.loc);
        e->op = op.text;
        e->a = parseUnary();
        return e;
    }
    return parsePostfix();
}

std::vector<ExprPtr> Parser::parseArgList() {
    expect(TokKind::LParen);
    bool saved = allow_struct_lit_;
    allow_struct_lit_ = true;
    ++expr_nesting_;
    std::vector<ExprPtr> args;
    if (!check(TokKind::RParen)) {
        while (true) {
            args.push_back(parseExpr());
            if (match(TokKind::Comma)) {
                if (check(TokKind::RParen)) break;
                continue;
            }
            break;
        }
    }
    --expr_nesting_;
    allow_struct_lit_ = saved;
    expect(TokKind::RParen);
    return args;
}

ExprPtr Parser::parsePostfix() {
    ExprPtr e = parsePrimary();
    for (;;) {
        if (!exprContinue()) break;
        if (check(TokKind::LParen)) {
            const Token& open = peek();
            auto call = newExpr(Expr::Kind::Call, open.loc);
            call->a = e;
            call->args = parseArgList();
            e = call;
        } else if (check(TokKind::Dot)) {
            const Token& dot = advance();
            const Token& name = expectIdent("field or method name");
            if (name.text == "await" && async_depth_ > 0 &&
                !(exprContinue() && check(TokKind::LParen))) {
                // `.await` is lowered to a call to the internal await helper
                // with the enclosing async function's cancel channel. Only
                // treated as await while parsing an async function body;
                // outside it remains ordinary field/method syntax for 1.x
                // compatibility.
                auto call = newExpr(Expr::Kind::Call, dot.loc);
                auto callee = newExpr(Expr::Kind::Ident, dot.loc);
                callee->str_value = "__await_check";
                call->a = callee;
                call->args.push_back(e);
                auto cancel = newExpr(Expr::Kind::Ident, dot.loc);
                cancel->str_value = "__cancel";
                call->args.push_back(cancel);
                e = call;
            } else if (exprContinue() && check(TokKind::LParen)) {
                auto call = newExpr(Expr::Kind::MethodCall, dot.loc);
                call->a = e;
                call->op = name.text;
                call->args = parseArgList();
                e = call;
            } else {
                auto field = newExpr(Expr::Kind::Field, dot.loc);
                field->a = e;
                field->op = name.text;
                e = field;
            }
        } else if (check(TokKind::LBracket)) {
            const Token& open = advance();
            auto idx = newExpr(Expr::Kind::Index, open.loc);
            idx->a = e;
            ++expr_nesting_;
            idx->b = parseExprAllowStruct();
            --expr_nesting_;
            expect(TokKind::RBracket);
            e = idx;
        } else if (check(TokKind::Question)) {
            const Token& q = advance();
            auto t = newExpr(Expr::Kind::Try, q.loc);
            t->a = e;
            e = t;
        } else {
            break;
        }
    }
    return e;
}

ExprPtr Parser::parsePrimary() {
    const Token& tok = peek();
    switch (tok.kind) {
        case TokKind::IntLit: {
            advance();
            auto e = newExpr(Expr::Kind::IntLit, tok.loc);
            e->int_value = tok.int_value;
            e->str_value = tok.text;
            return e;
        }
        case TokKind::FloatLit: {
            advance();
            auto e = newExpr(Expr::Kind::FloatLit, tok.loc);
            e->float_value = tok.float_value;
            e->str_value = tok.text;
            return e;
        }
        case TokKind::StringLit: {
            advance();
            auto e = newExpr(Expr::Kind::StringLit, tok.loc);
            e->str_value = tok.text;
            return e;
        }
        case TokKind::KwTrue:
        case TokKind::KwFalse: {
            advance();
            auto e = newExpr(Expr::Kind::BoolLit, tok.loc);
            e->bool_value = tok.kind == TokKind::KwTrue;
            return e;
        }
        case TokKind::Ident: {
            // `unsafe { ... }` block expression (contextual keyword).
            if (checkIdent("unsafe") && peek(1).kind == TokKind::LBrace) {
                const Token& kw = advance();
                auto e = newExpr(Expr::Kind::Block, kw.loc);
                e->is_unsafe = true;
                e->block = parseBlock();
                return e;
            }
            SourceLoc loc = tok.loc;
            std::string path = advance().text;
            while (check(TokKind::ColonColon) && peek(1).kind != TokKind::Lt) {
                advance();
                const Token& part = expectIdent("name after '::'");
                path += "::" + part.text;
            }
            // Explicit type arguments (turbofish): `size_of::<T>()`.
            if (check(TokKind::ColonColon) && peek(1).kind == TokKind::Lt) {
                advance();  // '::'
                if (!consumeTypeLt()) errorHere("expected '<' after '::'");
                if (check(TokKind::Gt) || check(TokKind::GtGt)) {
                    errorHere("expected type argument");
                }
                std::vector<TypeExprPtr> typeArgs;
                while (true) {
                    typeArgs.push_back(parseGenericArg());
                    if (match(TokKind::Comma)) continue;
                    break;
                }
                if (!consumeTypeGt()) errorHere("expected '>' to close type arguments");
                // Type-prefixed form: `Enum::<T>::Variant`, `Set::<T>::new`.
                if (match(TokKind::ColonColon)) {
                    const Token& part = expectIdent("name after '::'");
                    path += "::" + part.text;
                }
                auto call = newExpr(Expr::Kind::Call, loc);
                auto callee = newExpr(Expr::Kind::Ident, loc);
                callee->str_value = path;
                call->a = callee;
                call->call_type_args = std::move(typeArgs);
                // `Enum::Variant::<T>` (unit variant) omits the argument list;
                // path-qualified names are the only no-paren turbofish form.
                if (check(TokKind::LParen)) {
                    call->args = parseArgList();
                } else if (path.find("::") == std::string::npos) {
                    errorHere("expected '(' after explicit type arguments");
                }
                return call;
            }
            if (allow_struct_lit_ && check(TokKind::LBrace)) {
                if (path == "Map") {
                    const Token& open = advance();
                    auto e = newExpr(Expr::Kind::MapLit, open.loc);
                    ++expr_nesting_;
                    while (!check(TokKind::RBrace) && !check(TokKind::Eof)) {
                        ExprPtr key = parseExprAllowStruct();
                        expect(TokKind::Colon, "':' in map literal");
                        ExprPtr value = parseExprAllowStruct();
                        e->pairs.emplace_back(key, value);
                        if (!match(TokKind::Comma)) break;
                    }
                    --expr_nesting_;
                    expect(TokKind::RBrace, "'}' after map literal");
                    return e;
                }
                if (path == "Set") {
                    const Token& open = advance();
                    auto e = newExpr(Expr::Kind::SetLit, open.loc);
                    ++expr_nesting_;
                    while (!check(TokKind::RBrace) && !check(TokKind::Eof)) {
                        e->args.push_back(parseExprAllowStruct());
                        if (!match(TokKind::Comma)) break;
                    }
                    --expr_nesting_;
                    expect(TokKind::RBrace, "'}' after set literal");
                    return e;
                }
                const Token& open = advance();
                auto e = newExpr(Expr::Kind::StructInit, open.loc);
                e->op = path;
                ++expr_nesting_;
                while (!check(TokKind::RBrace) && !check(TokKind::Eof)) {
                    const Token& fname = expectIdent("field name");
                    expect(TokKind::Colon, "':' in struct literal");
                    ExprPtr value = parseExprAllowStruct();
                    e->fields.emplace_back(fname.text, value);
                    if (!match(TokKind::Comma)) break;
                }
                --expr_nesting_;
                expect(TokKind::RBrace, "'}' after struct literal");
                return e;
            }
            auto e = newExpr(Expr::Kind::Ident, loc);
            e->str_value = path;
            return e;
        }
        case TokKind::LParen: {
            advance();
            bool saved = allow_struct_lit_;
            allow_struct_lit_ = true;
            ++expr_nesting_;
            ExprPtr inner = parseExpr();
            --expr_nesting_;
            allow_struct_lit_ = saved;
            expect(TokKind::RParen);
            return inner;
        }
        case TokKind::LBracket: {
            const Token& open = advance();
            auto e = newExpr(Expr::Kind::ArrayLit, open.loc);
            bool saved = allow_struct_lit_;
            allow_struct_lit_ = true;
            ++expr_nesting_;
            if (!check(TokKind::RBracket)) {
                while (true) {
                    e->args.push_back(parseExpr());
                    if (match(TokKind::Comma)) {
                        if (check(TokKind::RBracket)) break;
                        continue;
                    }
                    break;
                }
            }
            --expr_nesting_;
            allow_struct_lit_ = saved;
            expect(TokKind::RBracket);
            return e;
        }
        case TokKind::LBrace: {
            auto e = newExpr(Expr::Kind::Block, tok.loc);
            e->block = parseBlock();
            return e;
        }
        case TokKind::KwIf:
            return parseIfExpr();
        case TokKind::KwMatch:
            return parseMatchExpr();
        case TokKind::Pipe:
        case TokKind::PipePipe:
            return parseLambda();
        default:
            errorHere("expected expression, found " + tokenKindName(tok.kind) +
                      (tok.kind == TokKind::Ident ? " '" + tok.text + "'" : ""));
    }
}

ExprPtr Parser::parseIfExpr() {
    NestGuard ng(*this);
    const Token& kw = expect(TokKind::KwIf);
    if (check(TokKind::KwLet)) return parseIfLetExpr(kw);
    auto e = newExpr(Expr::Kind::If, kw.loc);
    e->a = parseExprNoStruct();
    e->block = parseBlock();
    if (match(TokKind::KwElse)) {
        if (check(TokKind::KwIf)) {
            e->c = parseIfExpr();
        } else {
            const Token& brace = peek();
            auto b = newExpr(Expr::Kind::Block, brace.loc);
            b->block = parseBlock();
            e->c = b;
        }
    }
    return e;
}

// `if let pattern = expr { then } [else { else }]` (with `else if` /
// `else if let` chains allowed) desugars to
//
//     match expr {
//         pattern => then,
//         _ => else,        // or an empty block (Unit) when there is no else
//     }
//
// Bindings live in the pattern arm only, so the else branch cannot see them;
// the scrutinee is evaluated exactly once; the pattern grammar, type checks,
// exhaustiveness, guards rejection and diagnostics are those of `match`.
ExprPtr Parser::parseIfLetExpr(const Token& kw) {
    advance();  // 'let'
    PatternPtr pat = parsePattern();
    if (check(TokKind::KwIf)) {
        errorHere("match guards are not supported in 'if let'; use a match expression instead");
    }
    expect(TokKind::Eq, "'=' after 'if let' pattern");
    ExprPtr scrutinee = parseExprNoStruct();
    if (check(TokKind::KwIf)) {
        errorHere("match guards are not supported in 'if let'; use a match expression instead");
    }
    BlockPtr thenBlock = parseBlock();

    auto m = newExpr(Expr::Kind::Match, kw.loc);
    m->a = scrutinee;
    MatchArm thenArm;
    thenArm.loc = pat->loc;
    thenArm.pattern = pat;
    thenArm.body = newBlockExpr(thenBlock, thenBlock->loc);
    m->arms.push_back(std::move(thenArm));

    ExprPtr elseBody;
    if (match(TokKind::KwElse)) {
        m->match_sugar = Expr::MatchSugar::IfLet;
        if (check(TokKind::KwIf)) {
            elseBody = parseIfExpr();
        } else {
            const Token& brace = peek();
            auto b = newExpr(Expr::Kind::Block, brace.loc);
            b->block = parseBlock();
            elseBody = b;
        }
    } else {
        m->match_sugar = Expr::MatchSugar::IfLetNoElse;
        auto empty = std::make_shared<Block>();
        empty->loc = kw.loc;
        elseBody = newBlockExpr(empty, kw.loc);
    }
    MatchArm elseArm;
    elseArm.loc = kw.loc;
    elseArm.synthetic = true;
    elseArm.pattern = newWildcardPattern(kw.loc);
    elseArm.body = elseBody;
    m->arms.push_back(std::move(elseArm));
    return m;
}

ExprPtr Parser::parseMatchExpr() {
    NestGuard ng(*this);
    const Token& kw = expect(TokKind::KwMatch);
    auto e = newExpr(Expr::Kind::Match, kw.loc);
    e->a = parseExprNoStruct();
    expect(TokKind::LBrace, "'{' after match value");
    while (!check(TokKind::RBrace) && !check(TokKind::Eof)) {
        MatchArm arm;
        arm.loc = peek().loc;
        arm.pattern = parsePattern();
        if (match(TokKind::KwIf)) {
            int savedNesting = expr_nesting_;
            expr_nesting_ = 0;
            arm.guard = parseExprAllowStruct();
            expr_nesting_ = savedNesting;
        }
        expect(TokKind::FatArrow,
               arm.guard ? "'=>' after match guard" : "'=>' after pattern");
        int savedNesting = expr_nesting_;
        expr_nesting_ = 0;
        arm.body = parseExprAllowStruct();
        expr_nesting_ = savedNesting;
        e->arms.push_back(arm);
        if (match(TokKind::Comma)) continue;
        if (check(TokKind::RBrace)) break;
        if (isBlockLike(arm.body)) continue;
        if (atLineEnd()) continue;
        errorHere("expected ',' or '}' after match arm");
    }
    expect(TokKind::RBrace, "'}' after match arms");
    return e;
}

ExprPtr Parser::parseLambda() {
    const Token& start = peek();
    auto e = newExpr(Expr::Kind::Lambda, start.loc);
    if (match(TokKind::PipePipe)) {
        // zero parameters
    } else {
        expect(TokKind::Pipe);
        if (!check(TokKind::Pipe)) {
            while (true) {
                const Token& name = expectIdent("lambda parameter name");
                LambdaParam p;
                p.name = name.text;
                p.loc = name.loc;
                if (match(TokKind::Colon)) p.type = parseType();
                e->lambda_params.push_back(std::move(p));
                if (match(TokKind::Comma)) continue;
                break;
            }
        }
        expect(TokKind::Pipe, "'|' after lambda parameters");
    }
    if (match(TokKind::Arrow)) e->lambda_ret = parseType();
    if (check(TokKind::LBrace)) {
        e->lambda_is_block = true;
        e->block = parseBlock();
    } else {
        e->lambda_is_block = false;
        bool saved = allow_struct_lit_;
        allow_struct_lit_ = true;
        e->lambda_body = parseExpr();
        allow_struct_lit_ = saved;
    }
    return e;
}

PatternPtr Parser::parsePattern() {
    NestGuard ng(*this);
    PatternPtr first = parsePatternAtom();
    if (!check(TokKind::Pipe)) return first;
    auto p = std::make_shared<Pattern>();
    p->kind = Pattern::Kind::Or;
    p->loc = first->loc;
    p->args.push_back(first);
    while (match(TokKind::Pipe)) {
        p->args.push_back(parsePatternAtom());
    }
    return p;
}

PatternPtr Parser::parsePatternAtom() {
    const Token& tok = peek();
    auto p = std::make_shared<Pattern>();
    p->loc = tok.loc;
    // Array pattern `[p1, p2, ..rest]` / `[p1, .., pn]` / `[..]`. The optional
    // rest element `..` may appear at most once and anywhere in the list;
    // `..name` binds the remaining slice as an Array snapshot, a bare `..`
    // ignores it. `..hi` / `..=hi` / `lo..hi` stay range patterns (the rest
    // form is recognised only when `..` is followed by `,`, `]`, or by an
    // identifier that is directly followed by `,`/`]`).
    if (tok.kind == TokKind::LBracket) {
        advance();
        p->kind = Pattern::Kind::Array;
        if (!check(TokKind::RBracket)) {
            while (true) {
                bool restHere = false;
                if (check(TokKind::DotDot)) {
                    TokKind next = peek(1).kind;
                    TokKind next2 = peek(2).kind;
                    if (next == TokKind::Comma || next == TokKind::RBracket) {
                        restHere = true;
                    } else if (next == TokKind::Ident &&
                               (next2 == TokKind::Comma || next2 == TokKind::RBracket)) {
                        restHere = true;
                    }
                }
                if (restHere) {
                    const Token& dots = advance();
                    (void)dots;
                    if (p->has_rest) {
                        // Keep parsing so the formatter/LSP still see a valid
                        // source file; Sema reports the duplicate-rest error.
                        p->rest_duplicate = true;
                        if (peek().kind == TokKind::Ident) advance();
                    } else {
                        p->has_rest = true;
                        p->rest_pos = static_cast<int>(p->args.size());
                        if (peek().kind == TokKind::Ident) {
                            const Token& rname = advance();
                            p->rest_has_binding = true;
                            p->rest_name = rname.text;
                        }
                    }
                } else {
                    p->args.push_back(parsePattern());
                }
                if (match(TokKind::Comma)) {
                    if (check(TokKind::RBracket)) break;
                    continue;
                }
                break;
            }
        }
        expect(TokKind::RBracket, "']' after array pattern elements");
        return p;
    }
    // Integer literal (optionally negated) at the current position.
    auto startsIntLiteral = [this]() {
        return check(TokKind::IntLit) ||
               (check(TokKind::Minus) && peek(1).kind == TokKind::IntLit);
    };
    auto takeIntLiteral = [this]() {
        bool negative = match(TokKind::Minus);
        const Token& num = advance();
        return negative ? -num.int_value : num.int_value;
    };
    // A range bound must be an integer literal. Other simple bound tokens are
    // still consumed and flagged non-integer so Sema can report the dedicated
    // "range pattern bounds must be integer literals" diagnostic; this keeps
    // the source syntactically valid for the formatter and LSP.
    auto startsBound = [this]() {
        return check(TokKind::IntLit) || check(TokKind::Ident) ||
               check(TokKind::StringLit) || check(TokKind::FloatLit) ||
               check(TokKind::KwTrue) || check(TokKind::KwFalse) ||
               (check(TokKind::Minus) && peek(1).kind == TokKind::IntLit);
    };
    auto takeBound = [&](int64_t& value, bool& isInt) {
        if (startsIntLiteral()) {
            value = takeIntLiteral();
            isInt = true;
            return;
        }
        isInt = false;
        if (check(TokKind::Ident)) {
            advance();
            while (match(TokKind::ColonColon)) {
                expectIdent("path segment after '::'");
            }
            return;
        }
        // String/bool/float literal used as a range bound: consume it; Sema
        // reports the bounds diagnostic.
        advance();
    };
    auto errorRangeBounds = [this]() {
        errorHere("range pattern bounds must be integer literals");
    };
    // Tokens that may legitimately follow a pattern atom; used to tell an
    // open-ended high range (`lo..`) from a malformed non-literal upper bound
    // (`lo..name`).
    auto atPatternEnd = [this]() {
        switch (peek().kind) {
            case TokKind::FatArrow:
            case TokKind::KwIf:
            case TokKind::Comma:
            case TokKind::RParen:
            case TokKind::Pipe:
            case TokKind::RBrace:
            case TokKind::Eq:
                return true;
            default:
                return false;
        }
    };
    // Parse the optional upper bound after '..' / '..='. Returns with
    // `range_has_hi = false` for an open-ended `lo..`; a missing bound after
    // `..=` is a syntax error.
    auto finishUpperBound = [&](bool inclusive) {
        if (startsBound()) {
            p->range_has_hi = true;
            takeBound(p->range_hi, p->range_hi_is_int);
        } else {
            if (inclusive) {
                errorHere("expected an integer literal after '..=' in a range pattern");
            }
            if (!atPatternEnd()) errorRangeBounds();
            p->range_has_hi = false;
        }
    };
    // Open-ended low range: `..hi` / `..=hi`. A bare `..` is only meaningful
    // as the rest pattern inside a struct pattern, which handles it directly.
    if (tok.kind == TokKind::DotDot || tok.kind == TokKind::DotDotEq) {
        bool inclusive = tok.kind == TokKind::DotDotEq;
        advance();  // consume '..' / '..='
        if (!startsBound()) {
            if (inclusive) {
                errorHere("expected an integer literal after '..=' in a range pattern");
            }
            if (atPatternEnd()) errorHere("expected pattern");
            errorRangeBounds();
        }
        p->kind = Pattern::Kind::IntRange;
        p->range_has_lo = false;
        p->range_lo_is_int = true;
        p->range_inclusive = inclusive;
        p->range_has_hi = true;
        takeBound(p->range_hi, p->range_hi_is_int);
        return p;
    }
    if (tok.kind == TokKind::Ident && tok.text == "_") {
        advance();
        p->kind = Pattern::Kind::Wildcard;
        return p;
    }
    if (tok.kind == TokKind::KwTrue || tok.kind == TokKind::KwFalse) {
        advance();
        if (check(TokKind::DotDot) || check(TokKind::DotDotEq)) {
            bool inclusive = check(TokKind::DotDotEq);
            advance();
            p->kind = Pattern::Kind::IntRange;
            p->range_has_lo = true;
            p->range_lo_is_int = false;
            p->range_inclusive = inclusive;
            p->range_has_hi = true;
            finishUpperBound(inclusive);
            return p;
        }
        p->kind = Pattern::Kind::BoolLit;
        p->bool_value = tok.kind == TokKind::KwTrue;
        return p;
    }
    if (startsIntLiteral()) {
        int64_t lo = takeIntLiteral();
        if (check(TokKind::DotDot) || check(TokKind::DotDotEq)) {
            bool inclusive = check(TokKind::DotDotEq);
            advance();
            p->kind = Pattern::Kind::IntRange;
            p->range_has_lo = true;
            p->range_lo_is_int = true;
            p->range_lo = lo;
            p->range_inclusive = inclusive;
            p->range_has_hi = true;
            finishUpperBound(inclusive);
            return p;
        }
        p->kind = Pattern::Kind::IntLit;
        p->int_value = lo;
        return p;
    }
    if (tok.kind == TokKind::StringLit) {
        advance();
        if (check(TokKind::DotDot) || check(TokKind::DotDotEq)) {
            bool inclusive = check(TokKind::DotDotEq);
            advance();
            p->kind = Pattern::Kind::IntRange;
            p->range_has_lo = true;
            p->range_lo_is_int = false;
            p->range_inclusive = inclusive;
            p->range_has_hi = true;
            finishUpperBound(inclusive);
            return p;
        }
        p->kind = Pattern::Kind::StringLit;
        p->str_value = tok.text;
        return p;
    }
    if (tok.kind == TokKind::Ident) {
        std::string path = advance().text;
        while (match(TokKind::ColonColon)) {
            path += "::" + expectIdent("variant name after '::'").text;
        }
        p->path = path;
        p->name = path;
        // Struct pattern: a plain (unqualified) type name followed by `{`.
        // `Enum::Variant` paths and parenthesized variants never take braces.
        if (path.find("::") == std::string::npos && check(TokKind::LBrace)) {
            advance();  // '{'
            p->kind = Pattern::Kind::Struct;
            while (!check(TokKind::RBrace) && !check(TokKind::Eof)) {
                if (check(TokKind::DotDot)) {
                    advance();
                    p->has_rest = true;
                    match(TokKind::Comma);  // optional trailing comma after '..'
                    if (!check(TokKind::RBrace)) {
                        errorHere("rest pattern '..' must be the last field in a struct pattern");
                    }
                    break;
                }
                if (check(TokKind::DotDotEq)) {
                    errorHere("expected a struct field name before '..='; write 'field: ..=hi'");
                }
                const Token& fname = expectIdent("struct field name");
                if (fname.text == "_") {
                    error(fname, "struct pattern fields need a name; use 'field: _'");
                }
                PatternPtr sub;
                if (match(TokKind::Colon)) {
                    sub = parsePattern();
                } else {
                    sub = std::make_shared<Pattern>();
                    sub->kind = Pattern::Kind::Binding;
                    sub->name = fname.text;
                    sub->loc = fname.loc;
                }
                p->struct_fields.push_back({fname.text, sub});
                if (match(TokKind::Comma)) {
                    if (check(TokKind::RBrace)) break;
                    continue;
                }
                break;
            }
            expect(TokKind::RBrace, "'}' after struct pattern fields");
            return p;
        }
        // Identifier as a range low bound: parsed as a non-integer range so
        // Sema reports the bounds diagnostic instead of a syntax error.
        if (check(TokKind::DotDot) || check(TokKind::DotDotEq)) {
            bool inclusive = check(TokKind::DotDotEq);
            advance();
            p->kind = Pattern::Kind::IntRange;
            p->range_has_lo = true;
            p->range_lo_is_int = false;
            p->range_inclusive = inclusive;
            p->range_has_hi = true;
            finishUpperBound(inclusive);
            return p;
        }
        if (match(TokKind::LParen)) {
            p->has_parens = true;
            if (!check(TokKind::RParen)) {
                while (true) {
                    p->args.push_back(parsePattern());
                    if (match(TokKind::Comma)) {
                        if (check(TokKind::RParen)) break;
                        continue;
                    }
                    break;
                }
            }
            expect(TokKind::RParen);
        }
        bool qualified = path.find("::") != std::string::npos;
        if (qualified || p->has_parens) p->kind = Pattern::Kind::EnumVariant;
        else p->kind = Pattern::Kind::Binding;
        if (check(TokKind::DotDot) || check(TokKind::DotDotEq)) errorRangeBounds();
        return p;
    }
    errorHere("expected pattern");
}
