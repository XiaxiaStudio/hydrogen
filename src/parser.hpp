#pragma once

#include "ast.hpp"
#include "lexer.hpp"

class Parser {
public:
    Parser(std::vector<Token> tokens, std::string file);
    Program parseProgram();

private:
    std::vector<Token> toks_;
    size_t pos_ = 0;
    std::string file_;
    bool allow_struct_lit_ = true;
    int last_line_ = 0;
    int expr_nesting_ = 0;
    int nest_depth_ = 0;
    // > 0 while parsing the body of an `async fn` (allows `.await`).
    int async_depth_ = 0;
    static constexpr int kMaxNestDepth = 256;

    struct NestGuard {
        Parser& p;
        explicit NestGuard(Parser& parser) : p(parser) {
            if (++p.nest_depth_ > kMaxNestDepth) {
                p.error(p.peek(), "code is nested too deeply (limit 256)");
            }
        }
        ~NestGuard() { --p.nest_depth_; }
        NestGuard(const NestGuard&) = delete;
        NestGuard& operator=(const NestGuard&) = delete;
    };

    const Token& peek(size_t off = 0) const;
    const Token& advance();
    bool atLineEnd() const;
    bool exprContinue() const;
    bool check(TokKind kind) const;
    bool checkIdent(const std::string& name) const;
    bool match(TokKind kind);
    const Token& expect(TokKind kind, const std::string& what = "");
    const Token& expectIdent(const std::string& what = "identifier");
    [[noreturn]] void error(const Token& tok, const std::string& msg) const;
    [[noreturn]] void errorHere(const std::string& msg) const;

    // Type level
    TypeExprPtr parseType();
    TypeExprPtr parseGenericArg();
    bool consumeTypeGt();
    bool consumeTypeLt();
    // `Trait` or `Trait<Arg, ...>` in a bound position (generic parameters,
    // where clauses, supertraits, impl headers, `impl Trait`).
    TraitBoundDecl parseTraitBound(const std::string& what);
    void parseGenericParams(std::vector<TypeParamDecl>& typeParams,
                            std::vector<ConstParamDecl>& constParams);
    std::vector<Param> parseParams();
    // `where T: Trait + Other, U: Trait` after a declaration header. Bounds
    // are merged into the matching type parameter declarations as a
    // desugaring of the existing inline-bound representation.
    void parseWhereClause(std::vector<TypeParamDecl>& params);
    void desugarImplTraitParams(FnDecl* fn);

    // Items
    struct ItemAttrs {
        bool any = false;
        bool c = false;
        bool packed = false;
        int align = 0;
        SourceLoc loc;
        // `#[repr(...)]` attribute location (first one seen).
        SourceLoc reprLoc;
        // `#[panic_handler]` / `#[global_allocator]` hooks (SPEC §14.7).
        bool panicHandler = false;
        bool globalAllocator = false;
        SourceLoc panicLoc;
        SourceLoc globalLoc;
        // `#[link_name = "symbol"]` FFI attribute (validated by Sema).
        LinkNameAttr linkName;
    };
    ItemAttrs parseAttributes();
    void parseItem(Program& prog);
    ImportDeclPtr parseImport();
    FnDeclPtr parseFnDecl(bool require_body);
    FnDeclPtr parseExternFnDecl();
    StructDeclPtr parseStructDecl();
    EnumDeclPtr parseEnumDecl();
    ImplDeclPtr parseImplDecl();
    TraitDeclPtr parseTraitDecl();
    ConstDeclPtr parseConstDecl();
    TypeAliasDeclPtr parseTypeAliasDecl();
    TestDeclPtr parseTestDecl();

    // Blocks and statements
    BlockPtr parseBlock();
    StmtPtr parseLetStmt(bool is_var);
    StmtPtr parseReturnStmt();
    StmtPtr parseBreakStmt();
    StmtPtr parseContinueStmt();
    StmtPtr parseWhileStmt();
    StmtPtr parseForStmt();
    StmtPtr parseLoopStmt();

    // Expressions
    ExprPtr parseExpr();
    ExprPtr parseExprNoStruct();
    ExprPtr parseExprAllowStruct();
    ExprPtr parseAssignment();
    ExprPtr parseRange();
    ExprPtr parseOr();
    ExprPtr parseAnd();
    ExprPtr parseEquality();
    ExprPtr parseComparison();
    ExprPtr parseBitOr();
    ExprPtr parseBitXor();
    ExprPtr parseBitAnd();
    ExprPtr parseShift();
    ExprPtr parseAdd();
    ExprPtr parseMul();
    ExprPtr parseCast();
    ExprPtr parseUnary();
    ExprPtr parsePostfix();
    ExprPtr parsePrimary();
    ExprPtr parseIfExpr();
    ExprPtr parseIfLetExpr(const Token& kw);
    ExprPtr parseMatchExpr();
    ExprPtr parseLambda();
    std::vector<ExprPtr> parseArgList();
    PatternPtr parsePattern();
    PatternPtr parsePatternAtom();
    StmtPtr parseWhileLetStmt(const Token& kw);

    static bool isBlockLike(const ExprPtr& e);
    static bool isAssignOp(TokKind kind);
    static std::string assignOpText(TokKind kind);
    static bool isBinaryOp(TokKind kind);
};
