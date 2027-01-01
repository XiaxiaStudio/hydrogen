#include "fmt.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <string>
#include <vector>

#include "lexer.hpp"
#include "parser.hpp"

namespace {

struct Piece {
    bool isComment = false;
    bool block = false;
    TokKind kind = TokKind::Eof;
    std::string text;
    size_t offset = 0;
    int line = 1;
};

struct CommentInfo {
    size_t start = 0;
    size_t end = 0;
    int line = 1;
    int col = 1;
    bool block = false;
    std::string text;
};

bool isWordKind(TokKind k) {
    if (k == TokKind::Ident || k == TokKind::IntLit || k == TokKind::FloatLit ||
        k == TokKind::StringLit) {
        return true;
    }
    return static_cast<int>(k) >= static_cast<int>(TokKind::KwFn) &&
           static_cast<int>(k) <= static_cast<int>(TokKind::KwTest);
}

bool isOpenDelim(TokKind k) {
    return k == TokKind::LParen || k == TokKind::LBracket || k == TokKind::LBrace;
}

bool isBinaryOpKind(TokKind k) {
    switch (k) {
        case TokKind::Eq:
        case TokKind::Plus:
        case TokKind::Minus:
        case TokKind::Star:
        case TokKind::Slash:
        case TokKind::Percent:
        case TokKind::EqEq:
        case TokKind::BangEq:
        case TokKind::Lt:
        case TokKind::LtEq:
        case TokKind::Gt:
        case TokKind::GtEq:
        case TokKind::AmpAmp:
        case TokKind::PipePipe:
        case TokKind::Amp:
        case TokKind::Caret:
        case TokKind::LtLt:
        case TokKind::GtGt:
        case TokKind::PlusEq:
        case TokKind::MinusEq:
        case TokKind::StarEq:
        case TokKind::SlashEq:
        case TokKind::PercentEq:
        case TokKind::AmpEq:
        case TokKind::PipeEq:
        case TokKind::CaretEq:
        case TokKind::LtLtEq:
        case TokKind::GtGtEq:
        case TokKind::Arrow:
        case TokKind::FatArrow:
        case TokKind::DotDot:
        case TokKind::DotDotEq:
        case TokKind::Pipe:
            return true;
        default:
            return false;
    }
}

// Tokens after which a line break usually means the expression continues.
bool isContinuationTail(TokKind k, bool unary) {
    if (unary) return false;
    switch (k) {
        case TokKind::Plus:
        case TokKind::Minus:
        case TokKind::Star:
        case TokKind::Slash:
        case TokKind::Percent:
        case TokKind::Eq:
        case TokKind::EqEq:
        case TokKind::BangEq:
        case TokKind::Lt:
        case TokKind::LtEq:
        case TokKind::Gt:
        case TokKind::GtEq:
        case TokKind::AmpAmp:
        case TokKind::PipePipe:
        case TokKind::Amp:
        case TokKind::Caret:
        case TokKind::Pipe:
        case TokKind::LtLt:
        case TokKind::GtGt:
        case TokKind::PlusEq:
        case TokKind::MinusEq:
        case TokKind::StarEq:
        case TokKind::SlashEq:
        case TokKind::PercentEq:
        case TokKind::AmpEq:
        case TokKind::PipeEq:
        case TokKind::CaretEq:
        case TokKind::LtLtEq:
        case TokKind::GtGtEq:
        case TokKind::Arrow:
        case TokKind::FatArrow:
        case TokKind::Dot:
        case TokKind::DotDot:
        case TokKind::DotDotEq:
        case TokKind::Colon:
            return true;
        default:
            return false;
    }
}

bool isLineStarterContinuation(TokKind k) {
    switch (k) {
        case TokKind::Dot:
        case TokKind::Plus:
        case TokKind::Minus:
        case TokKind::Slash:
        case TokKind::Percent:
        case TokKind::EqEq:
        case TokKind::BangEq:
        case TokKind::Lt:
        case TokKind::LtEq:
        case TokKind::Gt:
        case TokKind::GtEq:
        case TokKind::AmpAmp:
        case TokKind::PipePipe:
        case TokKind::Amp:
        case TokKind::Caret:
        case TokKind::Pipe:
        case TokKind::LtLt:
        case TokKind::GtGt:
        case TokKind::DotDot:
        case TokKind::DotDotEq:
            return true;
        default:
            return false;
    }
}

// Can a `-`, `!`, or `~` at this position be unary?
bool unaryContext(bool hasPrev, TokKind prev, bool prevWasUnary) {
    if (!hasPrev) return true;
    if (prevWasUnary) return true;
    if (isOpenDelim(prev)) return true;
    if (prev == TokKind::Comma || prev == TokKind::Semicolon || prev == TokKind::Colon) return true;
    if (prev == TokKind::Arrow || prev == TokKind::FatArrow || prev == TokKind::Question) return true;
    if (isBinaryOpKind(prev) && prev != TokKind::Pipe) return true;
    switch (prev) {
        case TokKind::KwReturn:
        case TokKind::KwIn:
        case TokKind::KwIf:
        case TokKind::KwWhile:
        case TokKind::KwMatch:
        case TokKind::KwLet:
        case TokKind::KwVar:
        case TokKind::KwConst:
        case TokKind::KwElse:
            return true;
        default:
            return false;
    }
}

bool isGenericLt(const std::vector<TokKind>& kinds, size_t i) {
    if (kinds[i] != TokKind::Lt) return false;
    int depth = 1;
    int idents = 0;
    for (size_t j = i + 1; j < kinds.size(); ++j) {
        TokKind k = kinds[j];
        if (k == TokKind::Lt) {
            ++depth;
            continue;
        }
        if (k == TokKind::Gt) {
            --depth;
            if (depth == 0) return idents > 0;
            continue;
        }
        if (k == TokKind::GtGt) {
            depth -= 2;
            if (depth <= 0) return idents > 0;
            continue;
        }
        switch (k) {
            case TokKind::Ident:
            case TokKind::IntLit:
                ++idents;
                break;
            case TokKind::Comma:
            case TokKind::Colon:
            case TokKind::ColonColon:
            case TokKind::LParen:
            case TokKind::RParen:
            case TokKind::LBracket:
            case TokKind::RBracket:
            case TokKind::Arrow:
            case TokKind::KwFn:
            case TokKind::Star:
            case TokKind::KwConst:
                break;
            default:
                return false;
        }
        if (depth <= 0) return idents > 0;
    }
    return false;
}

struct Layout {
    std::vector<bool> spaceBefore;
    std::vector<bool> unary;
    std::vector<bool> genericLt;
    std::vector<bool> genericClose;
};

Layout computeLayout(const std::vector<TokKind>& kinds,
                     const std::vector<std::string>& texts) {
    size_t n = kinds.size();
    Layout out;
    out.spaceBefore.assign(n, false);
    out.unary.assign(n, false);
    out.genericLt.assign(n, false);
    out.genericClose.assign(n, false);

    for (size_t i = 0; i < n; ++i) {
        if (kinds[i] == TokKind::Lt && isGenericLt(kinds, i)) out.genericLt[i] = true;
    }

    int angle = 0;
    int closure = 0;  // 0 none, 1 params, 2 after closing pipe
    bool prevUnary = false;
    bool prevGenericOpen = false;
    bool prevClosureOpenPipe = false;
    bool prevClosureClosePipe = false;

    for (size_t i = 0; i < n; ++i) {
        TokKind k = kinds[i];
        bool hasPrev = i > 0;
        TokKind prev = hasPrev ? kinds[i - 1] : TokKind::Eof;
        bool space = false;
        bool unary = false;

        if (closure == 2 && k != TokKind::Pipe && k != TokKind::PipePipe) closure = 0;

        switch (k) {
            case TokKind::Comma:
            case TokKind::Semicolon:
            case TokKind::Colon:
            case TokKind::ColonColon:
            case TokKind::Dot:
            case TokKind::Question:
            case TokKind::RParen:
            case TokKind::RBracket:
            case TokKind::DotDot:
            case TokKind::DotDotEq:
                space = false;
                break;
            case TokKind::RBrace:
                space = hasPrev && prev != TokKind::LBrace;
                break;
            case TokKind::LParen:
                space = hasPrev && !(prev == TokKind::Ident || prev == TokKind::RParen ||
                                     prev == TokKind::RBracket || prev == TokKind::Question ||
                                     prev == TokKind::Gt || prev == TokKind::GtGt ||
                                     prevUnary || prevClosureOpenPipe || prevClosureClosePipe);
                break;
            case TokKind::LBracket:
                space = hasPrev && !(prev == TokKind::Ident || prev == TokKind::RParen ||
                                     prev == TokKind::RBracket || prev == TokKind::Question ||
                                     prev == TokKind::Hash || prevGenericOpen || prevUnary ||
                                     prevClosureOpenPipe || prevClosureClosePipe);
                break;
            case TokKind::Hash:
                space = hasPrev && prev != TokKind::LParen && prev != TokKind::LBracket;
                break;
            case TokKind::Star: {
                // `*const T` / `*mut T` (pointer type) is written without a
                // space after '*'; a leading '*' in expression position is a
                // raw-pointer dereference (unary); otherwise binary multiply.
                bool pointerStar =
                    i + 1 < n &&
                    (kinds[i + 1] == TokKind::KwConst ||
                     (kinds[i + 1] == TokKind::Ident && i + 1 < texts.size() &&
                      texts[i + 1] == "mut"));
                if (pointerStar) {
                    unary = true;
                    space = hasPrev && !(prev == TokKind::LParen || prev == TokKind::LBracket ||
                                         prev == TokKind::LBrace ||
                                         prev == TokKind::ColonColon ||
                                         (prev == TokKind::Lt && i > 0 && out.genericLt[i - 1]));
                } else if (unaryContext(hasPrev, prev, prevUnary)) {
                    unary = true;
                    space = hasPrev && !prevUnary && !prevGenericOpen && !prevClosureOpenPipe &&
                            !isOpenDelim(prev) && prev != TokKind::ColonColon &&
                            prev != TokKind::Colon;
                } else {
                    space = true;
                }
                break;
            }
            case TokKind::LBrace:
                if (!hasPrev) space = false;
                else if (prev == TokKind::LParen || prev == TokKind::LBracket ||
                         prev == TokKind::LBrace || prevUnary || prevClosureOpenPipe)
                    space = false;
                else
                    space = true;
                break;
            case TokKind::Pipe: {
                if (closure == 0) {
                    bool binary = hasPrev && !prevUnary &&
                                  (prev == TokKind::Ident || prev == TokKind::IntLit ||
                                   prev == TokKind::FloatLit || prev == TokKind::StringLit ||
                                   prev == TokKind::RParen || prev == TokKind::RBracket ||
                                   prev == TokKind::Question || prev == TokKind::KwTrue ||
                                   prev == TokKind::KwFalse);
                    if (binary) {
                        space = true;
                    } else {
                        closure = 1;
                        space = hasPrev && !(prev == TokKind::LParen || prev == TokKind::LBracket ||
                                             prev == TokKind::LBrace);
                    }
                } else if (closure == 1) {
                    closure = 2;
                    space = false;
                } else {
                    // closure == 2: this starts a new closure parameter list
                    closure = 1;
                    space = true;
                }
                break;
            }
            case TokKind::PipePipe: {
                bool binary = hasPrev && !prevUnary &&
                              (prev == TokKind::Ident || prev == TokKind::IntLit ||
                               prev == TokKind::FloatLit || prev == TokKind::StringLit ||
                               prev == TokKind::RParen || prev == TokKind::RBracket ||
                               prev == TokKind::Question || prev == TokKind::KwTrue ||
                               prev == TokKind::KwFalse);
                if (binary) {
                    space = true;
                } else {
                    space = hasPrev && !(prev == TokKind::LParen || prev == TokKind::LBracket ||
                                         prev == TokKind::LBrace);
                }
                break;
            }
            case TokKind::Lt: {
                if (out.genericLt[i]) {
                    space = hasPrev && !(prev == TokKind::Ident || prev == TokKind::Gt ||
                                         prev == TokKind::GtGt || prev == TokKind::ColonColon);
                    ++angle;
                } else {
                    space = true;
                }
                break;
            }
            case TokKind::Gt: {
                if (angle > 0) {
                    out.genericClose[i] = true;
                    --angle;
                    space = false;
                } else {
                    space = true;
                }
                break;
            }
            case TokKind::GtGt: {
                if (angle >= 2) {
                    out.genericClose[i] = true;
                    angle -= 2;
                    space = false;
                } else if (angle == 1) {
                    out.genericClose[i] = true;
                    angle = 0;
                    space = false;
                } else {
                    space = true;
                }
                break;
            }
            case TokKind::Bang:
            case TokKind::Tilde: {
                unary = true;
                space = hasPrev && !prevUnary && !prevGenericOpen && !prevClosureOpenPipe &&
                        !isOpenDelim(prev) && prev != TokKind::Comma && prev != TokKind::Colon &&
                        prev != TokKind::ColonColon;
                break;
            }
            case TokKind::Minus: {
                if (unaryContext(hasPrev, prev, prevUnary)) {
                    unary = true;
                    space = hasPrev && !prevUnary && !prevGenericOpen && !prevClosureOpenPipe &&
                            !isOpenDelim(prev) && prev != TokKind::ColonColon &&
                            prev != TokKind::Comma;
                } else {
                    space = true;
                }
                break;
            }
            default: {
                if (isWordKind(k)) {
                    if (!hasPrev) {
                        space = false;
                    } else if (prev == TokKind::LParen || prev == TokKind::LBracket ||
                               prev == TokKind::Dot || prev == TokKind::ColonColon ||
                               prev == TokKind::DotDot || prev == TokKind::DotDotEq ||
                               prev == TokKind::Bang || prev == TokKind::Tilde ||
                               prevGenericOpen || prevUnary || prevClosureOpenPipe) {
                        space = false;
                    } else if (prev == TokKind::Minus) {
                        space = !out.unary[i - 1];
                    } else {
                        space = true;
                    }
                } else {
                    space = hasPrev;
                }
                break;
            }
        }
        if (k == TokKind::RBrace || k == TokKind::RParen || k == TokKind::RBracket) {
            // keep angle stack consistent only across expressions; braces don't touch generics
        }
        out.spaceBefore[i] = space;
        out.unary[i] = unary;
        prevUnary = unary;
        prevGenericOpen = out.genericLt[i];
        prevClosureOpenPipe = (k == TokKind::Pipe && closure == 1) || false;
        prevClosureClosePipe = (k == TokKind::Pipe && closure == 2);
    }
    return out;
}

std::vector<CommentInfo> scanComments(const std::string& src) {
    std::vector<CommentInfo> comments;
    size_t i = 0;
    int line = 1;
    int col = 1;
    auto adv = [&]() {
        char c = src[i++];
        if (c == '\n') {
            ++line;
            col = 1;
        } else {
            ++col;
        }
        return c;
    };
    while (i < src.size()) {
        char c = src[i];
        if (c == '"') {
            adv();
            while (i < src.size()) {
                if (src[i] == '\\') {
                    adv();
                    if (i < src.size()) adv();
                    continue;
                }
                if (src[i] == '"') {
                    adv();
                    break;
                }
                if (src[i] == '\n') break;
                adv();
            }
            continue;
        }
        if (c == '/' && i + 1 < src.size() && src[i + 1] == '/') {
            CommentInfo ci;
            ci.start = i;
            ci.line = line;
            ci.col = col;
            ci.block = false;
            while (i < src.size() && src[i] != '\n') adv();
            ci.end = i;
            ci.text = src.substr(ci.start, ci.end - ci.start);
            comments.push_back(std::move(ci));
            continue;
        }
        if (c == '/' && i + 1 < src.size() && src[i + 1] == '*') {
            CommentInfo ci;
            ci.start = i;
            ci.line = line;
            ci.col = col;
            ci.block = true;
            adv();
            adv();
            int depth = 1;
            while (i < src.size() && depth > 0) {
                if (src[i] == '/' && i + 1 < src.size() && src[i + 1] == '*') {
                    adv();
                    adv();
                    ++depth;
                } else if (src[i] == '*' && i + 1 < src.size() && src[i + 1] == '/') {
                    adv();
                    adv();
                    --depth;
                } else {
                    adv();
                }
            }
            ci.end = i;
            ci.text = src.substr(ci.start, ci.end - ci.start);
            comments.push_back(std::move(ci));
            continue;
        }
        adv();
    }
    return comments;
}

size_t tokenEndOffset(size_t start, const Token& t, const std::string& src) {
    if (t.kind == TokKind::StringLit) {
        size_t i = start + 1;
        while (i < src.size()) {
            if (src[i] == '\\') {
                i += 2;
                continue;
            }
            if (src[i] == '"') {
                ++i;
                break;
            }
            ++i;
        }
        return std::min(i, src.size());
    }
    if (t.kind == TokKind::IntLit || t.kind == TokKind::FloatLit) {
        size_t i = start;
        while (i < src.size()) {
            char c = src[i];
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
                ++i;
                continue;
            }
            if (c == '.') {
                if (i + 1 < src.size() && std::isdigit(static_cast<unsigned char>(src[i + 1]))) {
                    ++i;
                    continue;
                }
                break;
            }
            if ((c == '+' || c == '-') && i > start &&
                (src[i - 1] == 'e' || src[i - 1] == 'E' || src[i - 1] == 'p' ||
                 src[i - 1] == 'P')) {
                ++i;
                continue;
            }
            break;
        }
        return i;
    }
    return std::min(start + t.text.size(), src.size());
}

std::string rtrim(const std::string& s) {
    size_t e = s.size();
    while (e > 0 && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r')) --e;
    return s.substr(0, e);
}

}  // namespace

std::string formatHydrogenSource(const std::string& source, const std::string& filename) {
    // Validate syntax first.
    Lexer lexer(source, filename);
    std::vector<Token> tokens = lexer.tokenize();
    {
        Parser parser(tokens, filename);
        parser.parseProgram();
    }

    // Line start offsets.
    std::vector<size_t> lineStarts;
    lineStarts.push_back(0);
    for (size_t i = 0; i < source.size(); ++i) {
        if (source[i] == '\n') lineStarts.push_back(i + 1);
    }
    auto offsetOf = [&](const SourceLoc& loc) -> size_t {
        if (loc.line < 1 || loc.line > static_cast<int>(lineStarts.size())) return 0;
        return lineStarts[static_cast<size_t>(loc.line - 1)] + static_cast<size_t>(std::max(0, loc.col - 1));
    };

    std::vector<Piece> pieces;
    size_t cursor = 0;
    for (const Token& t : tokens) {
        size_t start = offsetOf(t.loc);
        if (start < cursor) start = cursor;
        size_t end = tokenEndOffset(start, t, source);
        if (end < start) end = start;
        Piece p;
        p.isComment = false;
        p.kind = t.kind;
        p.text = source.substr(start, end - start);
        p.offset = start;
        p.line = t.loc.line;
        pieces.push_back(std::move(p));
        cursor = end;
    }
    for (const CommentInfo& c : scanComments(source)) {
        Piece p;
        p.isComment = true;
        p.block = c.block;
        p.text = c.text;
        p.offset = c.start;
        p.line = c.line;
        pieces.push_back(std::move(p));
    }
    std::sort(pieces.begin(), pieces.end(),
              [](const Piece& a, const Piece& b) { return a.offset < b.offset; });

    int lineCount = static_cast<int>(lineStarts.size());
    // If the last line is empty (file ends with newline), lineCount counts it.
    std::vector<std::vector<Piece>> lines(static_cast<size_t>(lineCount) + 2);
    for (auto& p : pieces) {
        int l = p.line;
        if (l < 1) l = 1;
        if (l > lineCount + 1) l = lineCount + 1;
        lines[static_cast<size_t>(l)].push_back(p);
    }

    std::ostringstream out;
    int brace = 0;
    int paren = 0;
    bool havePrevLine = false;
    bool blankPending = false;
    bool prevEndsCont = false;
    TokKind prevLastKind = TokKind::Eof;
    bool prevLastUnary = false;
    int skipUntil = 0;

    for (int l = 1; l <= lineCount; ++l) {
        if (l <= skipUntil) {
            if (!(l == skipUntil && !lines[static_cast<size_t>(l)].empty())) continue;
        }
        auto& items = lines[static_cast<size_t>(l)];
        if (items.empty()) {
            blankPending = true;
            continue;
        }

        // Build token sequence and generic layout for this line.
        std::vector<TokKind> kinds;
        std::vector<size_t> itemTokIdx(items.size(), 0);
        for (size_t i = 0; i < items.size(); ++i) {
            if (!items[i].isComment) {
                itemTokIdx[i] = kinds.size();
                kinds.push_back(items[i].kind);
            }
        }
        std::vector<std::string> texts;
        for (size_t i = 0; i < items.size(); ++i) {
            if (!items[i].isComment) texts.push_back(items[i].text);
        }
        Layout layout = computeLayout(kinds, texts);

        int indent = brace + (paren > 0 ? 1 : 0);
        bool curStartsCont = false;
        if (!kinds.empty()) {
            TokKind fk = kinds.front();
            if (fk == TokKind::RBrace || fk == TokKind::RParen || fk == TokKind::RBracket) {
                indent = std::max(0, indent - 1);
            }
            if (isLineStarterContinuation(fk)) curStartsCont = true;
        }
        if (paren == 0 && (prevEndsCont || curStartsCont)) indent += 1;
        if (indent < 0) indent = 0;

        if (blankPending && havePrevLine) out << "\n";
        blankPending = false;

        std::string lineText;
        bool any = false;
        for (size_t i = 0; i < items.size(); ++i) {
            const Piece& p = items[i];
            if (p.isComment) {
                if (p.block && p.text.find('\n') != std::string::npos) {
                    // Multi-line block comment: first line inline, rest raw.
                    std::vector<std::string> parts;
                    std::string cur;
                    for (char c : p.text) {
                        if (c == '\n') {
                            parts.push_back(cur);
                            cur.clear();
                        } else {
                            cur += c;
                        }
                    }
                    parts.push_back(cur);
                    if (any) lineText += " ";
                    lineText += rtrim(parts[0]);
                    for (size_t k = 1; k < parts.size(); ++k) {
                        lineText += "\n";
                        lineText += rtrim(parts[k]);
                    }
                    skipUntil = l + static_cast<int>(parts.size()) - 1;
                    any = true;
                } else {
                    if (any) lineText += " ";
                    lineText += p.text;
                    any = true;
                }
            } else {
                size_t ti = itemTokIdx[i];
                if (any && layout.spaceBefore[ti]) lineText += " ";
                lineText += p.text;
                any = true;
            }
        }

        out << std::string(static_cast<size_t>(indent) * 4, ' ') << lineText << "\n";
        havePrevLine = true;

        // Update depth counters and continuation state.
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].isComment) continue;
            TokKind k = items[i].kind;
            if (k == TokKind::LBrace) ++brace;
            else if (k == TokKind::RBrace) brace = std::max(0, brace - 1);
            else if (k == TokKind::LParen || k == TokKind::LBracket) ++paren;
            else if (k == TokKind::RParen || k == TokKind::RBracket) paren = std::max(0, paren - 1);
        }
        if (!kinds.empty()) {
            size_t last = kinds.size() - 1;
            prevEndsCont = isContinuationTail(kinds[last], layout.unary[last]);
            prevLastKind = kinds[last];
            prevLastUnary = layout.unary[last];
        } else {
            prevEndsCont = false;
        }
        (void)prevLastKind;
        (void)prevLastUnary;
    }

    std::string result = out.str();
    // Collapse trailing blank lines to a single newline.
    while (result.size() >= 2 && result[result.size() - 1] == '\n' &&
           result[result.size() - 2] == '\n') {
        result.pop_back();
    }
    if (result.empty()) return result;
    if (result.back() != '\n') result += "\n";
    return result;
}
