#pragma once

#include "common.hpp"

enum class TokKind {
    Eof,
    Ident,
    IntLit,
    FloatLit,
    StringLit,

    // Keywords
    KwFn,
    KwLet,
    KwVar,
    KwIf,
    KwElse,
    KwWhile,
    KwFor,
    KwIn,
    KwLoop,
    KwBreak,
    KwContinue,
    KwReturn,
    KwMatch,
    KwStruct,
    KwEnum,
    KwImpl,
    KwTrait,
    KwImport,
    KwConst,
    KwType,
    KwTrue,
    KwFalse,
    KwExtern,
    KwTest,

    // Punctuation and operators
    LParen,
    RParen,
    LBrace,
    RBrace,
    LBracket,
    RBracket,
    Comma,
    Semicolon,
    Colon,
    ColonColon,
    Dot,
    DotDot,
    DotDotEq,
    FatArrow,
    Arrow,
    Eq,
    Plus,
    Minus,
    Star,
    Slash,
    Percent,
    EqEq,
    BangEq,
    Lt,
    LtEq,
    Gt,
    GtEq,
    AmpAmp,
    PipePipe,
    Bang,
    Amp,
    Pipe,
    Caret,
    Tilde,
    LtLt,
    GtGt,
    PlusEq,
    MinusEq,
    StarEq,
    SlashEq,
    PercentEq,
    AmpEq,
    PipeEq,
    CaretEq,
    LtLtEq,
    GtGtEq,
    Question,
    Hash,
};

struct Token {
    TokKind kind = TokKind::Eof;
    std::string text;
    SourceLoc loc;
    int64_t int_value = 0;
    double float_value = 0.0;
};

std::string tokenKindName(TokKind kind);

class Lexer {
public:
    Lexer(std::string source, std::string file);
    std::vector<Token> tokenize();

private:
    std::string src_;
    std::string file_;
    size_t pos_ = 0;
    int line_ = 1;
    int col_ = 1;

    bool eof() const { return pos_ >= src_.size(); }
    char peek(size_t offset = 0) const;
    char advance();
    SourceLoc here() const { return SourceLoc{file_, line_, col_}; }
    void skipWhitespaceAndComments();
    Token lexNumber();
    Token lexString();
    Token lexIdentOrKeyword();
    [[noreturn]] void error(const SourceLoc& loc, const std::string& msg) const;
};
