#include "lexer.hpp"

#include <cctype>
#include <cstdlib>
#include <cstring>

std::string tokenKindName(TokKind kind) {
    switch (kind) {
        case TokKind::Eof: return "end of file";
        case TokKind::Ident: return "identifier";
        case TokKind::IntLit: return "integer literal";
        case TokKind::FloatLit: return "float literal";
        case TokKind::StringLit: return "string literal";
        case TokKind::KwFn: return "'fn'";
        case TokKind::KwLet: return "'let'";
        case TokKind::KwVar: return "'var'";
        case TokKind::KwIf: return "'if'";
        case TokKind::KwElse: return "'else'";
        case TokKind::KwWhile: return "'while'";
        case TokKind::KwFor: return "'for'";
        case TokKind::KwIn: return "'in'";
        case TokKind::KwLoop: return "'loop'";
        case TokKind::KwBreak: return "'break'";
        case TokKind::KwContinue: return "'continue'";
        case TokKind::KwReturn: return "'return'";
        case TokKind::KwMatch: return "'match'";
        case TokKind::KwStruct: return "'struct'";
        case TokKind::KwEnum: return "'enum'";
        case TokKind::KwImpl: return "'impl'";
        case TokKind::KwTrait: return "'trait'";
        case TokKind::KwImport: return "'import'";
        case TokKind::KwConst: return "'const'";
        case TokKind::KwType: return "'type'";
        case TokKind::KwTrue: return "'true'";
        case TokKind::KwFalse: return "'false'";
        case TokKind::KwExtern: return "'extern'";
        case TokKind::KwTest: return "'test'";
        case TokKind::LParen: return "'('";
        case TokKind::RParen: return "')'";
        case TokKind::LBrace: return "'{'";
        case TokKind::RBrace: return "'}'";
        case TokKind::LBracket: return "'['";
        case TokKind::RBracket: return "']'";
        case TokKind::Comma: return "','";
        case TokKind::Semicolon: return "';'";
        case TokKind::Colon: return "':'";
        case TokKind::ColonColon: return "'::'";
        case TokKind::Dot: return "'.'";
        case TokKind::DotDot: return "'..'";
        case TokKind::DotDotEq: return "'..='";
        case TokKind::FatArrow: return "'=>'";
        case TokKind::Arrow: return "'->'";
        case TokKind::Eq: return "'='";
        case TokKind::Plus: return "'+'";
        case TokKind::Minus: return "'-'";
        case TokKind::Star: return "'*'";
        case TokKind::Slash: return "'/'";
        case TokKind::Percent: return "'%'";
        case TokKind::EqEq: return "'=='";
        case TokKind::BangEq: return "'!='";
        case TokKind::Lt: return "'<'";
        case TokKind::LtEq: return "'<='";
        case TokKind::Gt: return "'>'";
        case TokKind::GtEq: return "'>='";
        case TokKind::AmpAmp: return "'&&'";
        case TokKind::PipePipe: return "'||'";
        case TokKind::Bang: return "'!'";
        case TokKind::Amp: return "'&'";
        case TokKind::Pipe: return "'|'";
        case TokKind::Caret: return "'^'";
        case TokKind::Tilde: return "'~'";
        case TokKind::LtLt: return "'<<'";
        case TokKind::GtGt: return "'>>'";
        case TokKind::PlusEq: return "'+='";
        case TokKind::MinusEq: return "'-='";
        case TokKind::StarEq: return "'*='";
        case TokKind::SlashEq: return "'/='";
        case TokKind::PercentEq: return "'%='";
        case TokKind::AmpEq: return "'&='";
        case TokKind::PipeEq: return "'|='";
        case TokKind::CaretEq: return "'^='";
        case TokKind::LtLtEq: return "'<<='";
        case TokKind::GtGtEq: return "'>>='";
        case TokKind::Question: return "'?'";
        case TokKind::Hash: return "'#'";
    }
    return "token";
}

Lexer::Lexer(std::string source, std::string file)
    : src_(std::move(source)), file_(std::move(file)) {}

char Lexer::peek(size_t offset) const {
    size_t i = pos_ + offset;
    return i < src_.size() ? src_[i] : '\0';
}

char Lexer::advance() {
    if (eof()) return '\0';
    char c = src_[pos_++];
    if (c == '\n') {
        ++line_;
        col_ = 1;
    } else {
        ++col_;
    }
    return c;
}

[[noreturn]] void Lexer::error(const SourceLoc& loc, const std::string& msg) const {
    throw CompileError(loc, msg);
}

void Lexer::skipWhitespaceAndComments() {
    for (;;) {
        while (!eof() && std::isspace(static_cast<unsigned char>(peek()))) advance();
        if (peek() == '/' && peek(1) == '/') {
            while (!eof() && peek() != '\n') advance();
            continue;
        }
        if (peek() == '/' && peek(1) == '*') {
            SourceLoc start = here();
            advance();
            advance();
            int depth = 1;
            while (!eof() && depth > 0) {
                if (peek() == '/' && peek(1) == '*') {
                    advance(); advance(); ++depth;
                } else if (peek() == '*' && peek(1) == '/') {
                    advance(); advance(); --depth;
                } else {
                    advance();
                }
            }
            if (depth > 0) error(start, "unterminated block comment");
            continue;
        }
        break;
    }
}

static int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void appendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

Token Lexer::lexString() {
    SourceLoc loc = here();
    advance();  // opening quote
    std::string out;
    while (!eof() && peek() != '"') {
        char c = advance();
        if (c == '\n') error(loc, "unterminated string literal");
        if (c != '\\') {
            out.push_back(c);
            continue;
        }
        if (eof()) error(loc, "unterminated string escape");
        char e = advance();
        switch (e) {
            case 'n': out.push_back('\n'); break;
            case 't': out.push_back('\t'); break;
            case 'r': out.push_back('\r'); break;
            case '0': out.push_back('\0'); break;
            case '\\': out.push_back('\\'); break;
            case '"': out.push_back('"'); break;
            case '\'': out.push_back('\''); break;
            case 'x': {
                int h1 = hexVal(peek());
                int h2 = hexVal(peek(1));
                if (h1 < 0 || h2 < 0) error(here(), "invalid \\x escape in string");
                advance(); advance();
                out.push_back(static_cast<char>((h1 << 4) | h2));
                break;
            }
            case 'u': {
                if (peek() != '{') error(here(), "expected '{' after \\u");
                advance();
                uint32_t cp = 0;
                int digits = 0;
                while (!eof() && peek() != '}') {
                    int h = hexVal(peek());
                    if (h < 0) error(here(), "invalid \\u escape in string");
                    cp = cp * 16 + static_cast<uint32_t>(h);
                    ++digits;
                    if (digits > 6) error(here(), "\\u escape too long");
                    advance();
                }
                if (eof() || peek() != '}' || digits == 0) error(here(), "invalid \\u escape in string");
                advance();
                appendUtf8(out, cp);
                break;
            }
            default:
                error(here(), std::string("unknown escape sequence \\") + e);
        }
    }
    if (eof()) error(loc, "unterminated string literal");
    advance();  // closing quote
    Token t;
    t.kind = TokKind::StringLit;
    t.text = out;
    t.loc = loc;
    return t;
}

Token Lexer::lexNumber() {
    SourceLoc loc = here();
    std::string raw;
    bool isFloat = false;
    int base = 10;

    if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'X' || peek(1) == 'b' ||
                          peek(1) == 'B' || peek(1) == 'o' || peek(1) == 'O')) {
        char c = peek(1);
        base = (c == 'x' || c == 'X') ? 16 : (c == 'b' || c == 'B') ? 2 : 8;
        raw += advance();
        raw += advance();
        int digits = 0;
        while (!eof()) {
            char ch = peek();
            bool ok = false;
            if (base == 16) ok = std::isxdigit(static_cast<unsigned char>(ch)) != 0;
            else if (base == 2) ok = (ch == '0' || ch == '1');
            else ok = (ch >= '0' && ch <= '7');
            if (ch == '_') { raw += advance(); continue; }
            if (!ok) break;
            raw += advance();
            ++digits;
        }
        if (digits == 0) error(loc, "invalid integer literal");
    } else {
        while (!eof() && (std::isdigit(static_cast<unsigned char>(peek())) || peek() == '_')) {
            raw += advance();
        }
        if (peek() == '.' && peek(1) != '.' && std::isdigit(static_cast<unsigned char>(peek(1)))) {
            isFloat = true;
            raw += advance();
            while (!eof() && (std::isdigit(static_cast<unsigned char>(peek())) || peek() == '_')) {
                raw += advance();
            }
        }
        if (peek() == 'e' || peek() == 'E') {
            isFloat = true;
            raw += advance();
            if (peek() == '+' || peek() == '-') raw += advance();
            int digits = 0;
            while (!eof() && (std::isdigit(static_cast<unsigned char>(peek())) || peek() == '_')) {
                raw += advance();
                ++digits;
            }
            if (digits == 0) error(loc, "invalid exponent in float literal");
        }
    }

    std::string clean;
    for (char c : raw) if (c != '_') clean.push_back(c);
    Token t;
    t.loc = loc;
    if (isFloat) {
        t.kind = TokKind::FloatLit;
        t.text = clean;
        try {
            t.float_value = std::stod(clean);
        } catch (...) {
            error(loc, "float literal out of range: " + raw);
        }
    } else {
        t.kind = TokKind::IntLit;
        t.text = clean;
        try {
            if (base == 10) t.int_value = static_cast<int64_t>(std::stoll(clean));
            else t.int_value = static_cast<int64_t>(std::stoull(clean.substr(2), nullptr, base));
        } catch (...) {
            error(loc, "integer literal out of range: " + raw);
        }
    }
    return t;
}

Token Lexer::lexIdentOrKeyword() {
    SourceLoc loc = here();
    std::string s;
    while (!eof()) {
        char c = peek();
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') s += advance();
        else break;
    }
    static const std::unordered_map<std::string, TokKind> kws = {
        {"fn", TokKind::KwFn}, {"let", TokKind::KwLet}, {"var", TokKind::KwVar},
        {"if", TokKind::KwIf}, {"else", TokKind::KwElse}, {"while", TokKind::KwWhile},
        {"for", TokKind::KwFor}, {"in", TokKind::KwIn}, {"loop", TokKind::KwLoop},
        {"break", TokKind::KwBreak}, {"continue", TokKind::KwContinue},
        {"return", TokKind::KwReturn}, {"match", TokKind::KwMatch},
        {"struct", TokKind::KwStruct}, {"enum", TokKind::KwEnum},
        {"impl", TokKind::KwImpl}, {"trait", TokKind::KwTrait},
        {"import", TokKind::KwImport}, {"const", TokKind::KwConst},
        {"type", TokKind::KwType}, {"true", TokKind::KwTrue},
        {"false", TokKind::KwFalse}, {"test", TokKind::KwTest},
        {"extern", TokKind::KwExtern},
    };
    Token t;
    t.loc = loc;
    t.text = s;
    auto it = kws.find(s);
    t.kind = it == kws.end() ? TokKind::Ident : it->second;
    return t;
}

std::vector<Token> Lexer::tokenize() {
    std::vector<Token> out;
    for (;;) {
        skipWhitespaceAndComments();
        if (eof()) break;
        SourceLoc loc = here();
        char c = peek();
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            out.push_back(lexIdentOrKeyword());
            continue;
        }
        if (std::isdigit(static_cast<unsigned char>(c))) {
            out.push_back(lexNumber());
            continue;
        }
        if (c == '"') {
            out.push_back(lexString());
            continue;
        }

        auto emit = [&](TokKind kind, const std::string& text, int n) {
            for (int i = 0; i < n; ++i) advance();
            Token t;
            t.kind = kind;
            t.text = text;
            t.loc = loc;
            out.push_back(t);
        };

        switch (c) {
            case '(': emit(TokKind::LParen, "(", 1); break;
            case ')': emit(TokKind::RParen, ")", 1); break;
            case '{': emit(TokKind::LBrace, "{", 1); break;
            case '}': emit(TokKind::RBrace, "}", 1); break;
            case '[': emit(TokKind::LBracket, "[", 1); break;
            case ']': emit(TokKind::RBracket, "]", 1); break;
            case ',': emit(TokKind::Comma, ",", 1); break;
            case ';': emit(TokKind::Semicolon, ";", 1); break;
            case '?': emit(TokKind::Question, "?", 1); break;
            case '#': emit(TokKind::Hash, "#", 1); break;
            case '~': emit(TokKind::Tilde, "~", 1); break;
            case ':':
                if (peek(1) == ':') emit(TokKind::ColonColon, "::", 2);
                else emit(TokKind::Colon, ":", 1);
                break;
            case '.':
                if (peek(1) == '.' && peek(2) == '=') emit(TokKind::DotDotEq, "..=", 3);
                else if (peek(1) == '.') emit(TokKind::DotDot, "..", 2);
                else emit(TokKind::Dot, ".", 1);
                break;
            case '=':
                if (peek(1) == '=') emit(TokKind::EqEq, "==", 2);
                else if (peek(1) == '>') emit(TokKind::FatArrow, "=>", 2);
                else emit(TokKind::Eq, "=", 1);
                break;
            case '!':
                if (peek(1) == '=') emit(TokKind::BangEq, "!=", 2);
                else emit(TokKind::Bang, "!", 1);
                break;
            case '<':
                if (peek(1) == '<' && peek(2) == '=') emit(TokKind::LtLtEq, "<<=", 3);
                else if (peek(1) == '<') emit(TokKind::LtLt, "<<", 2);
                else if (peek(1) == '=') emit(TokKind::LtEq, "<=", 2);
                else emit(TokKind::Lt, "<", 1);
                break;
            case '>':
                if (peek(1) == '>' && peek(2) == '=') emit(TokKind::GtGtEq, ">>=", 3);
                else if (peek(1) == '>') emit(TokKind::GtGt, ">>", 2);
                else if (peek(1) == '=') emit(TokKind::GtEq, ">=", 2);
                else emit(TokKind::Gt, ">", 1);
                break;
            case '+':
                if (peek(1) == '=') emit(TokKind::PlusEq, "+=", 2);
                else emit(TokKind::Plus, "+", 1);
                break;
            case '-':
                if (peek(1) == '=') emit(TokKind::MinusEq, "-=", 2);
                else if (peek(1) == '>') emit(TokKind::Arrow, "->", 2);
                else emit(TokKind::Minus, "-", 1);
                break;
            case '*':
                if (peek(1) == '=') emit(TokKind::StarEq, "*=", 2);
                else emit(TokKind::Star, "*", 1);
                break;
            case '/':
                if (peek(1) == '=') emit(TokKind::SlashEq, "/=", 2);
                else emit(TokKind::Slash, "/", 1);
                break;
            case '%':
                if (peek(1) == '=') emit(TokKind::PercentEq, "%=", 2);
                else emit(TokKind::Percent, "%", 1);
                break;
            case '&':
                if (peek(1) == '&') emit(TokKind::AmpAmp, "&&", 2);
                else if (peek(1) == '=') emit(TokKind::AmpEq, "&=", 2);
                else emit(TokKind::Amp, "&", 1);
                break;
            case '|':
                if (peek(1) == '|') emit(TokKind::PipePipe, "||", 2);
                else if (peek(1) == '=') emit(TokKind::PipeEq, "|=", 2);
                else emit(TokKind::Pipe, "|", 1);
                break;
            case '^':
                if (peek(1) == '=') emit(TokKind::CaretEq, "^=", 2);
                else emit(TokKind::Caret, "^", 1);
                break;
            default:
                error(loc, std::string("unexpected character '") + c + "'");
        }
    }
    Token eofTok;
    eofTok.kind = TokKind::Eof;
    eofTok.loc = here();
    out.push_back(eofTok);
    return out;
}
