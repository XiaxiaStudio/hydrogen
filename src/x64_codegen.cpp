#include "x64_codegen.hpp"

#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "native_codegen.hpp"  // NativeUnsupported
#include "x64.hpp"
#include "x64_runtime.hpp"

namespace {

using namespace x64;

const int kIntArgRegs[6] = {RDI, RSI, RDX, RCX, R8, R9};
constexpr int kIntArgRegCount = 6;
constexpr int kFloatArgRegCount = 8;

struct FmtPiece {
    bool isArg = false;
    std::string text;
    int argIndex = -1;
};

// Mirrors the ARM64 backend's compile-time format literal validation. Sema
// already validates literal formats; this is a defensive second check used to
// pick the panic message when the format was accepted through some other path.
std::string validateFormatLiteral(const std::string& fmt, size_t nargs) {
    size_t argi = 0;
    for (size_t i = 0; i < fmt.size(); ++i) {
        char c = fmt[i];
        if (c == '{') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '{') {
                ++i;
            } else if (i + 1 < fmt.size() && fmt[i + 1] == '}') {
                if (argi >= nargs) return "not enough arguments for format string";
                ++argi;
                ++i;
            } else {
                return "invalid format string: unmatched '{'";
            }
        } else if (c == '}') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '}') {
                ++i;
            } else {
                return "invalid format string: unmatched '}'";
            }
        }
    }
    if (argi != nargs) return "too many arguments for format string";
    return "";
}

std::vector<FmtPiece> parseFormatPieces(const std::string& fmt) {
    std::vector<FmtPiece> out;
    std::string cur;
    int argi = 0;
    auto flush = [&]() {
        if (!cur.empty()) {
            FmtPiece p;
            p.text = cur;
            out.push_back(p);
            cur.clear();
        }
    };
    for (size_t i = 0; i < fmt.size(); ++i) {
        char c = fmt[i];
        if (c == '{') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '{') {
                cur += '{';
                ++i;
            } else if (i + 1 < fmt.size() && fmt[i + 1] == '}') {
                flush();
                FmtPiece p;
                p.isArg = true;
                p.argIndex = argi++;
                out.push_back(p);
                ++i;
            } else {
                cur += c;
            }
        } else if (c == '}') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '}') {
                cur += '}';
                ++i;
            } else {
                cur += c;
            }
        } else {
            cur += c;
        }
    }
    flush();
    return out;
}

Cond condForComparison(const std::string& op) {
    if (op == "==") return E;
    if (op == "!=") return NE;
    if (op == "<") return L;
    if (op == "<=") return LE;
    if (op == ">") return G;
    return GE;
}

}  // namespace

// ---------------------------------------------------------------------------
// Implementation state
// ---------------------------------------------------------------------------

struct X64Codegen::Impl {
    Program& prog_;
    SemaResult& sem_;
    x64::Asm a_;
    X64RuntimeData rt_;

    TypePtr retType_;
    std::string retLabel_;
    int slots_ = 0;

    struct VarLoc {
        int slot = -1;
        TypePtr type;
    };
    std::vector<std::unordered_map<std::string, VarLoc>> scopes_;
    struct LoopCtx {
        std::string breakLabel;
        std::string continueLabel;
    };
    std::vector<LoopCtx> loops_;

    Impl(Program& program, SemaResult& sema) : prog_(program), sem_(sema) {}

    [[noreturn]] void unsupported(const SourceLoc& loc, const std::string& msg) const {
        throw NativeUnsupported(loc, msg);
    }

    // ------------------------------------------------------------------
    // Types
    // ------------------------------------------------------------------

    TypePtr concrete(const TypePtr& t) const {
        if (!t) return nullptr;
        return pruneType(t);
    }

    bool isFloatType(const TypePtr& t) const {
        TypePtr c = concrete(t);
        return c && c->kind == TypeKind::Float;
    }

    bool isIntOrBool(const TypePtr& t) const {
        TypePtr c = concrete(t);
        return c && (c->kind == TypeKind::Int || c->kind == TypeKind::Bool);
    }

    // MVP values: Int, Float, Bool, String, Unit, and Arrays of those (nested
    // arrays are representable with the uniform 8-byte element slot layout).
    void requireValueType(const TypePtr& tIn, const SourceLoc& loc,
                          const std::string& what) const {
        TypePtr t = concrete(tIn);
        if (!t) return;
        switch (t->kind) {
            case TypeKind::Int:
            case TypeKind::Float:
            case TypeKind::Bool:
            case TypeKind::String:
            case TypeKind::Unit:
            case TypeKind::Never:
                return;
            case TypeKind::Array:
                if (t->args.empty()) {
                    unsupported(loc, what + ": array element type is unknown");
                }
                {
                    TypePtr elem = concrete(t->args[0]);
                    bool ok = elem && (elem->kind == TypeKind::Int ||
                                       elem->kind == TypeKind::Float ||
                                       elem->kind == TypeKind::Bool ||
                                       elem->kind == TypeKind::String);
                    if (!ok) {
                        unsupported(loc, what + ": array element type '" +
                                             typeToString(elem ? elem : t->args[0]) +
                                             "' is not supported by the x64 backend yet "
                                             "(Int, Float, Bool, String only)");
                    }
                }
                return;
            case TypeKind::TypeParam:
            case TypeKind::TypeVar:
                unsupported(loc, what + ": generics are not supported by the x64 backend yet");
            default:
                unsupported(loc, what + ": values of type '" + typeToString(t) +
                                     "' are not supported by the x64 backend yet");
        }
    }

    // ------------------------------------------------------------------
    // Frame slots and scopes
    // ------------------------------------------------------------------

    std::string newLabel(const std::string& prefix = "L") { return a_.newLabel(prefix); }

    int allocSlot() { return ++slots_; }

    Mem slotMem(int slot) const { return Mem::at(RBP, -8 * slot); }

    void storeResult(int slot, const TypePtr& t) {
        if (isFloatType(t)) {
            a_.movqFromXmm(R11, XMM0);
            a_.mov(slotMem(slot), R11);
        } else {
            a_.mov(slotMem(slot), RAX);
        }
    }

    void pushScope() { scopes_.emplace_back(); }

    void popScope() {
        if (!scopes_.empty()) scopes_.pop_back();
    }

    void declareLocal(const std::string& name, int slot, const TypePtr& t) {
        if (scopes_.empty()) pushScope();
        scopes_.back()[name] = VarLoc{slot, concrete(t)};
    }

    const VarLoc* lookupVar(const std::string& name) const {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
            auto f = it->find(name);
            if (f != it->end()) return &f->second;
        }
        return nullptr;
    }

    // ------------------------------------------------------------------
    // Static strings and panic helpers
    // ------------------------------------------------------------------

    // `label` is an H string header label; load the character pointer.
    void loadStrChars(int reg, const std::string& label) {
        a_.leaSymbol(reg, label);
        a_.addImm(reg, 8);
    }

    // Add a fresh static H string for `text` and load its character pointer.
    void loadStrValue(int reg, const std::string& text) {
        std::string label = a_.addString(text);
        loadStrChars(reg, label);
    }

    // Arrays have value semantics in H. Store contexts (let/var binding,
    // assignment, return, array element storage) copy the array; the
    // currently evaluated value is in RAX and is replaced by a fresh copy.
    void maybeCloneOwnedArray(const TypePtr& tIn) {
        TypePtr t = concrete(tIn);
        if (!t || t->kind != TypeKind::Array) return;
        a_.mov(RDI, RAX);
        a_.call("h_rt_arr_clone");
    }

    void panicWithLabel(const SourceLoc& loc, const std::string& msgLabel) {
        (void)loc;
        loadStrChars(RDI, msgLabel);
        a_.call("h_rt_panic");
    }

    // ------------------------------------------------------------------
    // Operator application (input/output register conventions)
    // ------------------------------------------------------------------

    // Int: RDI = lhs, RSI = rhs -> RAX. Also used for Bool bit operations.
    void applyIntBinary(const std::string& op, const SourceLoc& loc) {
        if (op == "+") {
            a_.mov(RAX, RDI);
            a_.add(RAX, RSI);
            return;
        }
        if (op == "-") {
            a_.mov(RAX, RDI);
            a_.sub(RAX, RSI);
            return;
        }
        if (op == "*") {
            a_.mov(RAX, RDI);
            a_.imul(RAX, RSI);
            return;
        }
        if (op == "&") {
            a_.mov(RAX, RDI);
            a_.and_(RAX, RSI);
            return;
        }
        if (op == "|") {
            a_.mov(RAX, RDI);
            a_.or_(RAX, RSI);
            return;
        }
        if (op == "^") {
            a_.mov(RAX, RDI);
            a_.xor_(RAX, RSI);
            return;
        }
        if (op == "/" || op == "%") {
            std::string nonzero = newLabel("div_nz");
            std::string regular = newLabel("div_reg");
            std::string done = newLabel("div_done");
            a_.test(RSI, RSI);
            a_.jcc(NE, nonzero);
            loadStrChars(RDI, op == "/" ? rt_.msgDivZero : rt_.msgModZero);
            a_.call("h_rt_panic");
            a_.bind(nonzero);
            // INT64_MIN / -1 (and %) is the only idiv overflow; AArch64 sdiv
            // wraps the quotient to INT64_MIN and the remainder is 0.
            a_.cmpImm(RSI, -1);
            a_.jcc(NE, regular);
            a_.movImm(RAX, 0x8000000000000000ULL);
            a_.cmp(RDI, RAX);
            a_.jcc(NE, regular);
            if (op == "/") {
                a_.mov(RAX, RDI);
            } else {
                a_.movImm(RAX, 0);
            }
            a_.jmp(done);
            a_.bind(regular);
            a_.mov(RAX, RDI);
            a_.cqo();
            a_.idiv(RSI);
            if (op == "%") a_.mov(RAX, RDX);
            a_.bind(done);
            return;
        }
        if (op == "<<" || op == ">>") {
            std::string ok = newLabel("shift_ok");
            a_.cmpImm(RSI, 64);
            a_.jcc(B, ok);  // unsigned count < 64
            loadStrChars(RDI, rt_.msgShiftRange);
            a_.call("h_rt_panic");
            a_.bind(ok);
            a_.mov(RCX, RSI);
            a_.mov(RAX, RDI);
            if (op == "<<") {
                a_.shlCl(RAX);
            } else {
                a_.sarCl(RAX);
            }
            return;
        }
        unsupported(loc, "operator '" + op + "' is not supported by the x64 backend yet");
    }

    // Float: XMM1 = lhs, XMM0 = rhs -> XMM0.
    void applyFloatBinary(const std::string& op, const SourceLoc& loc) {
        if (op == "+") {
            a_.addsd(XMM1, XMM0);
        } else if (op == "-") {
            a_.subsd(XMM1, XMM0);
        } else if (op == "*") {
            a_.mulsd(XMM1, XMM0);
        } else if (op == "/") {
            a_.divsd(XMM1, XMM0);
        } else {
            unsupported(loc, "Float operator '" + op + "' is not supported by the x64 backend yet");
        }
        a_.movsd(XMM0, XMM1);
    }

    // ------------------------------------------------------------------
    // Expressions
    // ------------------------------------------------------------------

    void evalExpr(const ExprPtr& e) {
        if (!e) {
            a_.movImm(RAX, 0);
            return;
        }
        switch (e->kind) {
            case Expr::Kind::IntLit:
                a_.movImm(RAX, static_cast<uint64_t>(e->int_value));
                return;
            case Expr::Kind::FloatLit: {
                uint64_t bits = 0;
                std::memcpy(&bits, &e->float_value, 8);
                a_.movImm(R11, bits);
                a_.movqToXmm(XMM0, R11);
                return;
            }
            case Expr::Kind::BoolLit:
                a_.movImm(RAX, e->bool_value ? 1 : 0);
                return;
            case Expr::Kind::StringLit:
                loadStrValue(RAX, e->str_value);
                return;
            case Expr::Kind::Ident:
                evalIdent(e);
                return;
            case Expr::Kind::Unary:
                evalUnary(e);
                return;
            case Expr::Kind::Binary:
                evalBinary(e);
                return;
            case Expr::Kind::Assign:
                evalAssign(e);
                return;
            case Expr::Kind::Call:
                evalCall(e);
                return;
            case Expr::Kind::MethodCall:
                evalMethodCall(e);
                return;
            case Expr::Kind::Index:
                evalIndex(e);
                return;
            case Expr::Kind::ArrayLit:
                evalArrayLit(e);
                return;
            case Expr::Kind::Block:
                genBlock(e->block);
                return;
            case Expr::Kind::If:
                evalIf(e);
                return;
            case Expr::Kind::Range:
                unsupported(e->loc, "range expressions are only supported directly in for loops");
            case Expr::Kind::Field:
                unsupported(e->loc, "struct fields are not supported by the x64 backend yet");
            case Expr::Kind::MapLit:
                unsupported(e->loc, "Map values are not supported by the x64 backend yet");
            case Expr::Kind::StructInit:
                unsupported(e->loc, "struct literals are not supported by the x64 backend yet");
            case Expr::Kind::Lambda:
                unsupported(e->loc, "closures/lambdas are not supported by the x64 backend yet");
            case Expr::Kind::Match:
                unsupported(e->loc, "match expressions are not supported by the x64 backend yet");
            case Expr::Kind::Try:
                unsupported(e->loc, "the '?' operator (Option/Result) is not supported by the x64 backend yet");
        }
        unsupported(e->loc, "unsupported expression kind");
    }

    void evalIdent(const ExprPtr& e) {
        std::string name = e->ref_name.empty() ? e->str_value : e->ref_name;
        switch (e->ref_kind) {
            case RefKind::Local: {
                const VarLoc* v = lookupVar(name);
                if (!v) {
                    unsupported(e->loc, "internal error: unknown local variable '" + name + "'");
                }
                if (isFloatType(v->type)) {
                    a_.mov(R11, slotMem(v->slot));
                    a_.movqToXmm(XMM0, R11);
                } else {
                    a_.mov(RAX, slotMem(v->slot));
                }
                return;
            }
            case RefKind::BuiltinConst: {
                double pi = 3.14159265358979323846;
                uint64_t bits = 0;
                std::memcpy(&bits, &pi, 8);
                a_.movImm(R11, bits);
                a_.movqToXmm(XMM0, R11);
                return;
            }
            case RefKind::Const:
                unsupported(e->loc, "constants are not supported by the x64 backend yet ('" + name + "')");
            case RefKind::Function:
            case RefKind::BuiltinFunc:
                unsupported(e->loc, "using function '" + name +
                                        "' as a value (function values/closures) is not supported by the "
                                        "x64 backend yet");
            case RefKind::EnumCtor:
                unsupported(e->loc, "enums/Option/Result are not supported by the x64 backend yet");
            case RefKind::StaticMethod:
                unsupported(e->loc, "static methods are not supported by the x64 backend yet");
            case RefKind::None:
                break;
        }
        unsupported(e->loc, "unsupported identifier '" + name + "'");
    }

    void evalUnary(const ExprPtr& e) {
        TypePtr ot = concrete(e->a ? e->a->type : nullptr);
        const std::string& op = e->op;
        if (op == "+") {
            evalExpr(e->a);
            return;
        }
        if (op != "-" && op != "!" && op != "~") {
            unsupported(e->loc, "unary operator '" + op + "' is not supported by the x64 backend yet");
        }
        if (ot && ot->kind == TypeKind::Never) {
            evalExpr(e->a);
            a_.movImm(RAX, 0);
            return;
        }
        if (op == "-" && ot && ot->kind == TypeKind::Float) {
            evalExpr(e->a);
            a_.movImm(R11, 0x8000000000000000ULL);
            a_.movqToXmm(XMM1, R11);
            a_.xorpd(XMM0, XMM1);
            return;
        }
        evalExpr(e->a);
        if (op == "-") {
            if (ot && ot->kind == TypeKind::Int) {
                a_.neg(RAX);
                return;
            }
            unsupported(e->loc, "unary '-' on type '" + typeToString(ot) +
                                    "' is not supported by the x64 backend yet");
        }
        if (op == "!") {
            if (ot && (ot->kind == TypeKind::Bool || ot->kind == TypeKind::Int)) {
                a_.test(RAX, RAX);
                a_.setcc(E, RAX);
                a_.movzx8(RAX, RAX);
                return;
            }
            unsupported(e->loc, "unary '!' on type '" + typeToString(ot) +
                                    "' is not supported by the x64 backend yet");
        }
        // op == "~"
        if (ot && ot->kind == TypeKind::Int) {
            a_.not_(RAX);
            return;
        }
        unsupported(e->loc, "unary '~' on type '" + typeToString(ot) +
                                "' is not supported by the x64 backend yet");
    }

    void evalCompare(const ExprPtr& e, const std::string& op, const TypePtr& lt,
                     const TypePtr& rt) {
        if (isIntOrBool(lt) && isIntOrBool(rt)) {
            evalExpr(e->a);
            int slot = allocSlot();
            a_.mov(slotMem(slot), RAX);
            evalExpr(e->b);
            a_.mov(RSI, RAX);
            a_.mov(RDI, slotMem(slot));
            a_.cmp(RDI, RSI);
            a_.setcc(condForComparison(op), RAX);
            a_.movzx8(RAX, RAX);
            return;
        }
        if (lt->kind == TypeKind::Float && rt->kind == TypeKind::Float) {
            evalExpr(e->a);
            int slot = allocSlot();
            a_.movqFromXmm(R11, XMM0);
            a_.mov(slotMem(slot), R11);
            evalExpr(e->b);  // XMM0 = rhs
            a_.mov(R11, slotMem(slot));
            a_.movqToXmm(XMM1, R11);  // XMM1 = lhs
            if (op == "==" || op == "!=") {
                // Ordered equality: == is E && NP, != is NE || P (NaN != x).
                a_.ucomisd(XMM1, XMM0);
                a_.setcc(op == "==" ? E : NE, RAX);
                a_.movzx8(RAX, RAX);
                a_.setcc(op == "==" ? NP : P, R11);
                a_.movzx8(R11, R11);
                if (op == "==") {
                    a_.and_(RAX, R11);
                } else {
                    a_.or_(RAX, R11);
                }
                return;
            }
            if (op == "<") {
                a_.ucomisd(XMM0, XMM1);  // rhs > lhs
                a_.setcc(A, RAX);
            } else if (op == "<=") {
                a_.ucomisd(XMM0, XMM1);  // rhs >= lhs
                a_.setcc(AE, RAX);
            } else if (op == ">") {
                a_.ucomisd(XMM1, XMM0);
                a_.setcc(A, RAX);
            } else {  // >=
                a_.ucomisd(XMM1, XMM0);
                a_.setcc(AE, RAX);
            }
            a_.movzx8(RAX, RAX);
            return;
        }
        if (lt->kind == TypeKind::String && rt->kind == TypeKind::String) {
            evalExpr(e->a);
            int slot = allocSlot();
            a_.mov(slotMem(slot), RAX);
            evalExpr(e->b);
            a_.mov(RSI, RAX);
            a_.mov(RDI, slotMem(slot));
            a_.call("h_rt_str_cmp");
            a_.cmpImm(RAX, 0);
            a_.setcc(condForComparison(op), RAX);
            a_.movzx8(RAX, RAX);
            return;
        }
        if (lt->kind == TypeKind::Unit && rt->kind == TypeKind::Unit) {
            evalExpr(e->a);
            evalExpr(e->b);
            a_.movImm(RAX, op == "==" ? 1 : 0);
            return;
        }
        unsupported(e->loc, "comparison '" + op + "' on types '" + typeToString(lt) + "' and '" +
                                typeToString(rt) + "' is not supported by the x64 backend yet");
    }

    void evalBinary(const ExprPtr& e) {
        const std::string& op = e->op;
        if (op == "&&" || op == "||") {
            std::string shortLabel = newLabel("logic_short");
            std::string endLabel = newLabel("logic_end");
            if (op == "&&") {
                evalExpr(e->a);
                a_.test(RAX, RAX);
                a_.jcc(E, shortLabel);
                evalExpr(e->b);
                a_.test(RAX, RAX);
                a_.jcc(E, shortLabel);
                a_.movImm(RAX, 1);
                a_.jmp(endLabel);
                a_.bind(shortLabel);
                a_.movImm(RAX, 0);
                a_.bind(endLabel);
            } else {
                evalExpr(e->a);
                a_.test(RAX, RAX);
                a_.jcc(NE, shortLabel);
                evalExpr(e->b);
                a_.test(RAX, RAX);
                a_.jcc(NE, shortLabel);
                a_.movImm(RAX, 0);
                a_.jmp(endLabel);
                a_.bind(shortLabel);
                a_.movImm(RAX, 1);
                a_.bind(endLabel);
            }
            return;
        }
        TypePtr lt = concrete(e->a ? e->a->type : nullptr);
        TypePtr rt = concrete(e->b ? e->b->type : nullptr);
        TypePtr resT = concrete(e->type);
        bool isCmp = (op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" ||
                      op == ">=");
        if (!lt || !rt || lt->kind == TypeKind::Never || rt->kind == TypeKind::Never || !resT ||
            resT->kind == TypeKind::Never) {
            // Evaluate operands for side effects; a diverging operand stops
            // execution before the other is reached at run time.
            evalExpr(e->a);
            evalExpr(e->b);
            a_.movImm(RAX, 0);
            return;
        }
        if (isCmp) {
            evalCompare(e, op, lt, rt);
            return;
        }
        if (lt->kind == TypeKind::Float && rt->kind == TypeKind::Float) {
            if (op == "+" || op == "-" || op == "*" || op == "/") {
                evalExpr(e->a);
                int slot = allocSlot();
                a_.movqFromXmm(R11, XMM0);
                a_.mov(slotMem(slot), R11);
                evalExpr(e->b);  // XMM0 = rhs
                a_.mov(R11, slotMem(slot));
                a_.movqToXmm(XMM1, R11);  // lhs
                applyFloatBinary(op, e->loc);
                return;
            }
            unsupported(e->loc, "Float operator '" + op + "' is not supported by the x64 backend yet");
        }
        if (lt->kind == TypeKind::String && rt->kind == TypeKind::String) {
            if (op == "+") {
                evalExpr(e->a);
                int slot = allocSlot();
                a_.mov(slotMem(slot), RAX);
                evalExpr(e->b);
                a_.mov(RSI, RAX);
                a_.mov(RDI, slotMem(slot));
                a_.call("h_rt_str_concat");
                return;
            }
            unsupported(e->loc, "String operator '" + op + "' is not supported by the x64 backend yet");
        }
        if (isIntOrBool(lt) && isIntOrBool(rt)) {
            evalExpr(e->a);
            int slot = allocSlot();
            a_.mov(slotMem(slot), RAX);
            evalExpr(e->b);
            a_.mov(RSI, RAX);
            a_.mov(RDI, slotMem(slot));
            applyIntBinary(op, e->loc);
            return;
        }
        unsupported(e->loc, "operator '" + op + "' on types '" + typeToString(lt) + "' and '" +
                                typeToString(rt) + "' is not supported by the x64 backend yet");
    }

    void evalAssign(const ExprPtr& e) {
        ExprPtr target = e->a;
        const std::string& op = e->op;
        if (!target) unsupported(e->loc, "assignment without a target");
        TypePtr tt = concrete(target->type);
        if (target->kind == Expr::Kind::Ident) {
            std::string name = target->ref_name.empty() ? target->str_value : target->ref_name;
            const VarLoc* v = lookupVar(name);
            if (!v) unsupported(e->loc, "assignment to unknown variable '" + name + "'");
            if (op == "=") {
                evalExpr(e->b);
                maybeCloneOwnedArray(tt);
                if (tt && tt->kind == TypeKind::Never) a_.movImm(RAX, 0);
                storeResult(v->slot, tt);
            } else {
                if (op.empty() || op.back() != '=') {
                    unsupported(e->loc, "unsupported assignment operator '" + op + "'");
                }
                std::string base = op.substr(0, op.size() - 1);
                evalExpr(e->b);
                int rhsSlot = allocSlot();
                if (isFloatType(tt)) {
                    a_.movqFromXmm(R11, XMM0);
                    a_.mov(slotMem(rhsSlot), R11);
                    a_.mov(R11, slotMem(v->slot));
                    a_.movqToXmm(XMM1, R11);
                    a_.mov(R11, slotMem(rhsSlot));
                    a_.movqToXmm(XMM0, R11);
                    applyFloatBinary(base, e->loc);
                    a_.movqFromXmm(R11, XMM0);
                    a_.mov(slotMem(v->slot), R11);
                } else if (tt && tt->kind == TypeKind::String) {
                    if (base != "+") {
                        unsupported(e->loc, "String operator '" + base + "' is not supported by the x64 backend yet");
                    }
                    a_.mov(slotMem(rhsSlot), RAX);
                    a_.mov(RDI, slotMem(v->slot));
                    a_.mov(RSI, slotMem(rhsSlot));
                    a_.call("h_rt_str_concat");
                    a_.mov(slotMem(v->slot), RAX);
                } else if (isIntOrBool(tt)) {
                    a_.mov(slotMem(rhsSlot), RAX);
                    a_.mov(RDI, slotMem(v->slot));
                    a_.mov(RSI, slotMem(rhsSlot));
                    applyIntBinary(base, e->loc);
                    a_.mov(slotMem(v->slot), RAX);
                } else {
                    unsupported(e->loc, "compound assignment on type '" + typeToString(tt) +
                                            "' is not supported by the x64 backend yet");
                }
            }
            a_.movImm(RAX, 0);
            return;
        }
        if (target->kind == Expr::Kind::Index) {
            TypePtr bt = concrete(target->a ? target->a->type : nullptr);
            if (!bt || bt->kind != TypeKind::Array) {
                unsupported(e->loc, "indexed assignment is only supported for arrays by the x64 backend yet");
            }
            TypePtr et = concrete(bt->args.empty() ? nullptr : bt->args[0]);
            requireValueType(et, e->loc, "array element");
            evalExpr(target->a);
            int arrSlot = allocSlot();
            a_.mov(slotMem(arrSlot), RAX);
            evalExpr(target->b);
            int idxSlot = allocSlot();
            a_.mov(slotMem(idxSlot), RAX);
            // bounds check + element address = arr + 16 + idx*8
            a_.mov(R8, slotMem(arrSlot));
            a_.mov(RCX, slotMem(idxSlot));
            a_.mov(RDX, Mem::at(R8, 0));
            a_.cmp(RCX, RDX);
            std::string ok = newLabel("assign_idx_ok");
            a_.jcc(B, ok);  // unsigned idx < len (negatives fail)
            a_.call("h_rt_panic_oob");
            a_.bind(ok);
            a_.lea(R9, Mem::at(R8, 16));
            a_.lea(R10, Mem::indexed(R9, RCX, 8, 0));
            int addrSlot = allocSlot();
            a_.mov(slotMem(addrSlot), R10);
            if (op == "=") {
                evalExpr(e->b);
                maybeCloneOwnedArray(tt);
                a_.mov(R8, slotMem(addrSlot));
                if (isFloatType(et)) {
                    a_.movqFromXmm(R11, XMM0);
                    a_.mov(Mem::at(R8, 0), R11);
                } else {
                    if (!et || et->kind == TypeKind::Unit || et->kind == TypeKind::Never) {
                        a_.movImm(RAX, 0);
                    }
                    a_.mov(Mem::at(R8, 0), RAX);
                }
            } else {
                if (op.empty() || op.back() != '=') {
                    unsupported(e->loc, "unsupported assignment operator '" + op + "'");
                }
                std::string base = op.substr(0, op.size() - 1);
                int lhsSlot = allocSlot();
                a_.mov(R8, slotMem(addrSlot));
                a_.mov(R11, Mem::at(R8, 0));
                a_.mov(slotMem(lhsSlot), R11);
                evalExpr(e->b);
                if (isFloatType(et)) {
                    a_.mov(R11, slotMem(lhsSlot));
                    a_.movqToXmm(XMM1, R11);
                    applyFloatBinary(base, e->loc);
                    a_.movqFromXmm(R11, XMM0);
                    a_.mov(R8, slotMem(addrSlot));
                    a_.mov(Mem::at(R8, 0), R11);
                } else if (et && et->kind == TypeKind::String) {
                    if (base != "+") {
                        unsupported(e->loc, "String operator '" + base + "' is not supported by the x64 backend yet");
                    }
                    a_.mov(RSI, RAX);
                    a_.mov(RDI, slotMem(lhsSlot));
                    a_.call("h_rt_str_concat");
                    a_.mov(R8, slotMem(addrSlot));
                    a_.mov(Mem::at(R8, 0), RAX);
                } else if (et && (et->kind == TypeKind::Int || et->kind == TypeKind::Bool)) {
                    a_.mov(RSI, RAX);
                    a_.mov(RDI, slotMem(lhsSlot));
                    applyIntBinary(base, e->loc);
                    a_.mov(R8, slotMem(addrSlot));
                    a_.mov(Mem::at(R8, 0), RAX);
                } else {
                    unsupported(e->loc, "compound assignment on type '" + typeToString(et) +
                                            "' is not supported by the x64 backend yet");
                }
            }
            a_.movImm(RAX, 0);
            return;
        }
        unsupported(e->loc, "this assignment target is not supported by the x64 backend yet");
    }

    void evalIndex(const ExprPtr& e) {
        TypePtr bt = concrete(e->a ? e->a->type : nullptr);
        if (!bt) unsupported(e->loc, "internal error: unknown indexed base type");
        if (bt->kind == TypeKind::String) {
            unsupported(e->loc, "String indexing is not supported by the x64 backend yet");
        }
        if (bt->kind != TypeKind::Array) {
            unsupported(e->loc, "indexing is only supported on Array and String values by the x64 backend yet");
        }
        TypePtr et = concrete(bt->args.empty() ? nullptr : bt->args[0]);
        requireValueType(et, e->loc, "array element");
        evalExpr(e->a);
        int arrSlot = allocSlot();
        a_.mov(slotMem(arrSlot), RAX);
        evalExpr(e->b);
        int idxSlot = allocSlot();
        a_.mov(slotMem(idxSlot), RAX);
        a_.mov(R8, slotMem(arrSlot));
        a_.mov(RCX, slotMem(idxSlot));
        a_.mov(RDX, Mem::at(R8, 0));
        a_.cmp(RCX, RDX);
        std::string ok = newLabel("idx_ok");
        a_.jcc(B, ok);  // unsigned idx < len
        a_.call("h_rt_panic_oob");
        a_.bind(ok);
        a_.lea(R9, Mem::at(R8, 16));
        a_.mov(RAX, Mem::indexed(R9, RCX, 8, 0));
        if (isFloatType(et)) a_.movqToXmm(XMM0, RAX);
    }

    void evalArrayLit(const ExprPtr& e) {
        TypePtr at = concrete(e->type);
        if (!at || at->kind != TypeKind::Array) {
            unsupported(e->loc, "internal error: array literal is not an Array type");
        }
        TypePtr et = concrete(at->args.empty() ? nullptr : at->args[0]);
        requireValueType(et, e->loc, "array element");
        size_t n = e->args.size();
        a_.movImm(RDI, static_cast<uint64_t>(n));
        a_.call("h_rt_arr_new");
        int arrSlot = allocSlot();
        a_.mov(slotMem(arrSlot), RAX);
        a_.movImm(RDX, static_cast<uint64_t>(n));
        a_.mov(Mem::at(RAX, 0), RDX);  // len = n
        for (size_t i = 0; i < n; ++i) {
            evalExpr(e->args[i]);
            maybeCloneOwnedArray(et);
            a_.mov(R8, slotMem(arrSlot));
            if (isFloatType(et)) {
                a_.movqFromXmm(RDX, XMM0);
            } else {
                if (et && (et->kind == TypeKind::Unit || et->kind == TypeKind::Never)) {
                    a_.movImm(RAX, 0);
                }
                a_.mov(RDX, RAX);
            }
            a_.mov(Mem::at(R8, static_cast<int32_t>(16 + 8 * i)), RDX);
        }
        a_.mov(RAX, slotMem(arrSlot));
    }

    void evalIf(const ExprPtr& e) {
        TypePtr ct = concrete(e->a ? e->a->type : nullptr);
        if (ct && ct->kind == TypeKind::Never) {
            evalExpr(e->a);
            a_.movImm(RAX, 0);
            return;
        }
        TypePtr rt = concrete(e->type);
        bool unit = !rt || rt->kind == TypeKind::Unit;
        std::string elseLabel = newLabel("else");
        std::string endLabel = newLabel("endif");
        evalExpr(e->a);
        a_.test(RAX, RAX);
        if (e->c) {
            a_.jcc(E, elseLabel);
            genBlock(e->block);
            a_.jmp(endLabel);
            a_.bind(elseLabel);
            evalExpr(e->c);
            a_.bind(endLabel);
        } else {
            a_.jcc(E, endLabel);
            genBlock(e->block);
            a_.bind(endLabel);
        }
        if (unit) a_.movImm(RAX, 0);
    }

    // ------------------------------------------------------------------
    // Calls and builtins
    // ------------------------------------------------------------------

    std::string funcLabel(const FnDecl* fn) const {
        if (fn->name == "main") return "h_main";
        return "h_fn_" + fn->name;
    }

    void emitCallTo(const std::string& label, const std::vector<TypePtr>& paramTypes,
                    const std::vector<ExprPtr>& args, const SourceLoc& loc) {
        if (paramTypes.size() != args.size()) {
            unsupported(loc, "argument count mismatch");
        }
        size_t n = args.size();
        if (n > 0x00FFFFFFu) unsupported(loc, "too many arguments for the x64 backend");
        int32_t stageBytes = static_cast<int32_t>(16 * n);
        if (n > 0) a_.subImm(RSP, stageBytes);
        for (size_t i = 0; i < n; ++i) {
            TypePtr pt = concrete(paramTypes[i]);
            evalExpr(args[i]);
            int32_t off = static_cast<int32_t>(16 * (n - 1 - i));
            if (pt && pt->kind == TypeKind::Float) {
                a_.movqFromXmm(R11, XMM0);
                a_.mov(Mem::at(RSP, off), R11);
            } else {
                if (!pt || pt->kind == TypeKind::Unit || pt->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                a_.mov(Mem::at(RSP, off), RAX);
            }
        }
        int xi = 0;
        int di = 0;
        for (size_t i = 0; i < n; ++i) {
            TypePtr pt = concrete(paramTypes[i]);
            int32_t off = static_cast<int32_t>(16 * (n - 1 - i));
            if (pt && pt->kind == TypeKind::Float) {
                if (di < kFloatArgRegCount) {
                    a_.movsd(static_cast<int>(XMM0) + di, Mem::at(RSP, off));
                }
                ++di;
            } else {
                if (xi < kIntArgRegCount) {
                    a_.mov(kIntArgRegs[xi], Mem::at(RSP, off));
                }
                ++xi;
            }
        }
        a_.call(label);
        if (n > 0) a_.addImm(RSP, stageBytes);
    }

    void evalCall(const ExprPtr& e) {
        ExprPtr callee = e->a;
        if (!callee) unsupported(e->loc, "internal error: call without callee");
        if (callee->kind == Expr::Kind::Ident) {
            std::string name = callee->ref_name.empty() ? callee->str_value : callee->ref_name;
            if (callee->ref_kind == RefKind::BuiltinFunc) {
                evalBuiltinCall(name, e);
                return;
            }
            if (callee->ref_kind == RefKind::Function) {
                auto it = sem_.functions.find(name);
                if (it == sem_.functions.end()) {
                    unsupported(e->loc, "internal error: unknown function '" + name + "'");
                }
                FnDecl* fn = it->second;
                if (fn->is_extern) {
                    unsupported(e->loc, "extern \"C\" function '" + name +
                                            "' is not supported by the x64 backend yet");
                }
                if (fn->type_param_count != 0 || !callee->ref_type_args.empty()) {
                    unsupported(e->loc, "generic function '" + name +
                                            "' is not supported by the x64 backend yet");
                }
                if (fn->is_method || fn->is_self_method) {
                    unsupported(e->loc, "methods are not supported by the x64 backend yet");
                }
                std::vector<TypePtr> paramTypes;
                for (auto& pt : fn->resolved_params) paramTypes.push_back(concrete(pt));
                emitCallTo(funcLabel(fn), paramTypes, e->args, e->loc);
                return;
            }
            if (callee->ref_kind == RefKind::EnumCtor) {
                unsupported(e->loc, "enums/Option/Result are not supported by the x64 backend yet");
            }
            if (callee->ref_kind == RefKind::StaticMethod) {
                unsupported(e->loc, "static methods are not supported by the x64 backend yet");
            }
            unsupported(e->loc, "this call form is not supported by the x64 backend yet");
        }
        unsupported(e->loc, "calling function values/closures is not supported by the x64 backend yet");
    }

    void evalMethodCall(const ExprPtr& e) {
        TypePtr rt = concrete(e->a ? e->a->type : nullptr);
        if (!rt) unsupported(e->loc, "internal error: unknown method receiver type");
        const std::string& name = e->op;
        if (e->method_kind != MethodKind::Builtin) {
            unsupported(e->loc, "method '" + name + "' is not supported by the x64 backend yet");
        }
        auto need = [&](size_t n) {
            if (e->args.size() != n) {
                unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                        " argument(s), got " + std::to_string(e->args.size()));
            }
        };
        if (rt->kind == TypeKind::String) {
            if (name == "len") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_str_len");
                return;
            }
            if (name == "is_empty") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_str_len");
                a_.test(RAX, RAX);
                a_.setcc(E, RAX);
                a_.movzx8(RAX, RAX);
                return;
            }
            if (name == "slice") {
                need(2);
                evalExpr(e->a);
                int strSlot = allocSlot();
                a_.mov(slotMem(strSlot), RAX);
                evalExpr(e->args[0]);
                int startSlot = allocSlot();
                a_.mov(slotMem(startSlot), RAX);
                evalExpr(e->args[1]);
                a_.mov(RDX, RAX);
                a_.mov(RSI, slotMem(startSlot));
                a_.mov(RDI, slotMem(strSlot));
                a_.call("h_rt_str_slice");
                return;
            }
            unsupported(e->loc, "String method '" + name + "' is not supported by the x64 backend yet");
        }
        if (rt->kind == TypeKind::Array) {
            TypePtr et = concrete(rt->args.empty() ? nullptr : rt->args[0]);
            if (name == "len") {
                need(0);
                evalExpr(e->a);
                a_.mov(RAX, Mem::at(RAX, 0));
                return;
            }
            if (name == "is_empty") {
                need(0);
                evalExpr(e->a);
                a_.mov(RAX, Mem::at(RAX, 0));
                a_.test(RAX, RAX);
                a_.setcc(E, RAX);
                a_.movzx8(RAX, RAX);
                return;
            }
            if (name == "push") {
                need(1);
                if (!e->a || e->a->kind != Expr::Kind::Ident) {
                    unsupported(e->loc, "Array.push() is only supported on local variables by the x64 backend yet");
                }
                std::string recvName = e->a->ref_name.empty() ? e->a->str_value : e->a->ref_name;
                const VarLoc* v = lookupVar(recvName);
                if (!v) unsupported(e->loc, "Array.push() on unknown variable '" + recvName + "'");
                evalExpr(e->args[0]);
                maybeCloneOwnedArray(et);
                int valSlot = allocSlot();
                if (isFloatType(et)) {
                    a_.movqFromXmm(R11, XMM0);
                    a_.mov(slotMem(valSlot), R11);
                } else {
                    if (et && (et->kind == TypeKind::Unit || et->kind == TypeKind::Never)) {
                        a_.movImm(RAX, 0);
                    }
                    a_.mov(slotMem(valSlot), RAX);
                }
                a_.mov(RDI, slotMem(v->slot));
                a_.mov(RSI, slotMem(valSlot));
                a_.call("h_rt_arr_push");
                a_.mov(slotMem(v->slot), RAX);  // growth may move the array
                a_.movImm(RAX, 0);              // Unit result
                return;
            }
            unsupported(e->loc, "Array method '" + name + "' is not supported by the x64 backend yet");
        }
        unsupported(e->loc, "method '" + name + "' on type '" + typeToString(rt) +
                                "' is not supported by the x64 backend yet");
    }

    // Convert the value currently in RAX (or XMM0 for Float, which is
    // rejected) into a String pointer in RAX.
    void emitValueToStr(const TypePtr& tIn, const SourceLoc& loc) {
        TypePtr t = concrete(tIn);
        if (!t) {
            loadStrChars(RAX, rt_.strUnit);
            return;
        }
        switch (t->kind) {
            case TypeKind::Int:
                a_.mov(RDI, RAX);
                a_.call("h_rt_i64_to_str");
                return;
            case TypeKind::Bool:
                a_.mov(RDI, RAX);
                a_.call("h_rt_bool_to_str");
                return;
            case TypeKind::String:
                return;
            case TypeKind::Unit:
            case TypeKind::Never:
                loadStrChars(RAX, rt_.strUnit);
                return;
            case TypeKind::Float:
                unsupported(loc, "Float formatting is not supported by the x64 backend yet");
            default:
                unsupported(loc, "formatting values of type '" + typeToString(t) +
                                     "' is not supported by the x64 backend yet");
        }
    }

    // Evaluate `arg` and convert its value to a String pointer in RAX.
    void evalToStr(const ExprPtr& arg) {
        TypePtr t = concrete(arg ? arg->type : nullptr);
        if (t && t->kind == TypeKind::Float) {
            unsupported(arg->loc, "Float formatting is not supported by the x64 backend yet");
        }
        if (t && !(t->kind == TypeKind::Int || t->kind == TypeKind::Bool ||
                   t->kind == TypeKind::String || t->kind == TypeKind::Unit ||
                   t->kind == TypeKind::Never)) {
            unsupported(arg->loc, "formatting values of type '" + typeToString(t) +
                                      "' is not supported by the x64 backend yet");
        }
        evalExpr(arg);
        emitValueToStr(t, arg->loc);
    }

    void evalPrintLike(const ExprPtr& e, bool newline) {
        auto emitNewline = [&]() {
            if (newline) {
                loadStrChars(RDI, rt_.newline);
                a_.call("h_rt_print_str");
            }
            a_.movImm(RAX, 0);
        };
        if (e->args.empty()) {
            emitNewline();
            return;
        }
        if (e->args.size() >= 2) {
            if (e->args[0]->kind != Expr::Kind::StringLit) {
                unsupported(e->loc, "dynamic format strings are not supported by the x64 backend yet");
            }
            // Evaluate and convert every argument left-to-right before writing.
            std::vector<int> argSlots;
            for (size_t k = 1; k < e->args.size(); ++k) {
                evalToStr(e->args[k]);
                int slot = allocSlot();
                a_.mov(slotMem(slot), RAX);
                argSlots.push_back(slot);
            }
            std::string ferr = validateFormatLiteral(e->args[0]->str_value, e->args.size() - 1);
            if (!ferr.empty()) unsupported(e->args[0]->loc, "invalid format string: " + ferr);
            auto pieces = parseFormatPieces(e->args[0]->str_value);
            for (auto& p : pieces) {
                if (p.isArg) {
                    if (p.argIndex < 0 || static_cast<size_t>(p.argIndex) >= argSlots.size()) {
                        unsupported(e->loc, "format string argument index out of range");
                    }
                    a_.mov(RDI, slotMem(argSlots[static_cast<size_t>(p.argIndex)]));
                } else {
                    if (p.text.empty()) continue;
                    loadStrValue(RDI, p.text);
                }
                a_.call("h_rt_print_str");
            }
            emitNewline();
            return;
        }
        // Single argument: print the value itself (no placeholder handling).
        evalToStr(e->args[0]);
        a_.mov(RDI, RAX);
        a_.call("h_rt_print_str");
        emitNewline();
    }

    void evalFormat(const ExprPtr& e) {
        if (e->args.empty()) unsupported(e->loc, "format() expects at least one argument");
        if (e->args[0]->kind != Expr::Kind::StringLit) {
            TypePtr t0 = concrete(e->args[0]->type);
            if (e->args.size() == 1 && t0 && t0->kind == TypeKind::String) {
                evalExpr(e->args[0]);
                return;
            }
            unsupported(e->loc, "dynamic format strings are not supported by the x64 backend yet");
        }
        std::vector<int> argSlots;
        for (size_t k = 1; k < e->args.size(); ++k) {
            evalToStr(e->args[k]);
            int slot = allocSlot();
            a_.mov(slotMem(slot), RAX);
            argSlots.push_back(slot);
        }
        std::string ferr = validateFormatLiteral(e->args[0]->str_value, e->args.size() - 1);
        if (!ferr.empty()) unsupported(e->args[0]->loc, "invalid format string: " + ferr);
        auto pieces = parseFormatPieces(e->args[0]->str_value);
        int accSlot = allocSlot();
        loadStrValue(RAX, "");
        a_.mov(slotMem(accSlot), RAX);
        for (auto& p : pieces) {
            if (p.isArg) {
                if (p.argIndex < 0 || static_cast<size_t>(p.argIndex) >= argSlots.size()) {
                    unsupported(e->loc, "format string argument index out of range");
                }
                a_.mov(RAX, slotMem(argSlots[static_cast<size_t>(p.argIndex)]));
            } else {
                if (p.text.empty()) continue;
                loadStrValue(RAX, p.text);
            }
            a_.mov(RSI, RAX);
            a_.mov(RDI, slotMem(accSlot));
            a_.call("h_rt_str_concat");
            a_.mov(slotMem(accSlot), RAX);
        }
        a_.mov(RAX, slotMem(accSlot));
    }

    void emitFloatToIntChecked(const SourceLoc& loc) {
        std::string nonFinite = newLabel("fti_nonfinite");
        std::string range = newLabel("fti_range");
        std::string done = newLabel("fti_done");
        a_.ucomisd(XMM0, XMM0);
        a_.jcc(P, nonFinite);  // NaN
        a_.movImm(R11, 0x43E0000000000000ULL);  // 2^63
        a_.movqToXmm(XMM1, R11);
        a_.ucomisd(XMM0, XMM1);
        a_.jcc(AE, range);  // x >= 2^63 (or unordered, handled above)
        a_.movImm(R11, 0xC3E0000000000000ULL);  // -2^63
        a_.movqToXmm(XMM1, R11);
        a_.ucomisd(XMM0, XMM1);
        a_.jcc(B, range);  // x < -2^63
        a_.cvttsd2si(RAX, XMM0);
        a_.jmp(done);
        a_.bind(nonFinite);
        loadStrChars(RDI, rt_.msgNonFiniteFloat);
        a_.call("h_rt_panic");
        a_.bind(range);
        loadStrChars(RDI, rt_.msgFloatRange);
        a_.call("h_rt_panic");
        a_.bind(done);
    }

    void emitToInt(const ExprPtr& arg, const SourceLoc& loc) {
        TypePtr t = concrete(arg ? arg->type : nullptr);
        if (!t || t->kind == TypeKind::Never) {
            evalExpr(arg);
            a_.movImm(RAX, 0);
            return;
        }
        if (t->kind == TypeKind::Int || t->kind == TypeKind::Bool) {
            evalExpr(arg);
            return;
        }
        if (t->kind == TypeKind::Float) {
            evalExpr(arg);
            emitFloatToIntChecked(arg->loc);
            return;
        }
        if (t->kind == TypeKind::String) {
            evalExpr(arg);
            int strSlot = allocSlot();
            a_.mov(slotMem(strSlot), RAX);
            a_.mov(RDI, RAX);
            a_.call("h_rt_str_parse_int");  // RAX = value, RDX = 0 ok / 1 invalid
            std::string ok = newLabel("str2int_ok");
            a_.test(RDX, RDX);
            a_.jcc(E, ok);
            // panic: invalid Int string: "<s>"
            loadStrChars(RDI, rt_.invalidIntPrefix);
            a_.mov(RSI, slotMem(strSlot));
            a_.call("h_rt_str_concat");
            int accSlot = allocSlot();
            a_.mov(slotMem(accSlot), RAX);
            loadStrChars(RSI, rt_.quote);
            a_.mov(RDI, slotMem(accSlot));
            a_.call("h_rt_str_concat");
            a_.mov(RDI, RAX);
            a_.call("h_rt_panic");
            a_.bind(ok);
            return;
        }
        unsupported(arg->loc, "int() of type '" + typeToString(t) +
                                                    "' is not supported by the x64 backend yet");
    }

    void emitToFloat(const ExprPtr& arg, const SourceLoc& loc) {
        TypePtr t = concrete(arg ? arg->type : nullptr);
        if (!t || t->kind == TypeKind::Never) {
            evalExpr(arg);
            a_.movImm(R11, 0);
            a_.movqToXmm(XMM0, R11);
            return;
        }
        if (t->kind == TypeKind::Float) {
            evalExpr(arg);
            return;
        }
        if (t->kind == TypeKind::Int) {
            evalExpr(arg);
            a_.cvtsi2sd(XMM0, RAX);
            return;
        }
        unsupported(arg->loc, "float() of type '" + typeToString(t) +
                                                    "' is not supported by the x64 backend yet");
    }

    void evalBuiltinCall(const std::string& name, const ExprPtr& e) {
        auto need = [&](size_t n) {
            if (e->args.size() != n) {
                unsupported(e->loc, "builtin '" + name + "' expects " + std::to_string(n) +
                                        " argument(s), got " + std::to_string(e->args.size()));
            }
        };
        if (name == "print" || name == "println") {
            evalPrintLike(e, name == "println");
            return;
        }
        if (name == "format") {
            evalFormat(e);
            return;
        }
        if (name == "len") {
            need(1);
            TypePtr at = concrete(e->args[0]->type);
            evalExpr(e->args[0]);
            if (at && at->kind == TypeKind::String) {
                a_.mov(RDI, RAX);
                a_.call("h_rt_str_len");
                return;
            }
            if (at && at->kind == TypeKind::Array) {
                a_.mov(RAX, Mem::at(RAX, 0));
                return;
            }
            unsupported(e->loc, "len() is only supported for arrays and strings by the x64 backend yet");
        }
        if (name == "str") {
            need(1);
            evalToStr(e->args[0]);
            return;
        }
        if (name == "int") {
            need(1);
            emitToInt(e->args[0], e->loc);
            return;
        }
        if (name == "float") {
            need(1);
            emitToFloat(e->args[0], e->loc);
            return;
        }
        if (name == "panic") {
            need(1);
            evalExpr(e->args[0]);
            a_.mov(RDI, RAX);
            a_.call("h_rt_panic");
            a_.movImm(RAX, 0);
            return;
        }
        if (name == "exit") {
            need(1);
            evalExpr(e->args[0]);
            a_.mov(RDI, RAX);
            a_.call("h_rt_exit");
            a_.movImm(RAX, 0);
            return;
        }
        if (name == "assert") {
            if (e->args.size() != 1 && e->args.size() != 2) {
                unsupported(e->loc, "assert() expects 1 or 2 arguments");
            }
            evalExpr(e->args[0]);
            std::string ok = newLabel("assert_ok");
            a_.test(RAX, RAX);
            a_.jcc(NE, ok);
            if (e->args.size() == 2) {
                evalExpr(e->args[1]);
                a_.mov(RDI, RAX);
            } else {
                a_.movImm(RDI, 0);
            }
            a_.call("h_rt_assert_fail");
            a_.bind(ok);
            a_.movImm(RAX, 0);
            return;
        }
        if (name == "filled_array") {
            need(2);
            TypePtr vt = concrete(e->args[0]->type);
            evalExpr(e->args[0]);
            int valSlot = allocSlot();
            if (vt && vt->kind == TypeKind::Float) {
                a_.movqFromXmm(R11, XMM0);
                a_.mov(slotMem(valSlot), R11);
            } else {
                if (!vt || vt->kind == TypeKind::Unit || vt->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                a_.mov(slotMem(valSlot), RAX);
            }
            evalExpr(e->args[1]);
            a_.mov(RSI, RAX);
            a_.mov(RDI, slotMem(valSlot));
            a_.call("h_rt_arr_filled");
            return;
        }
        if (name == "abs") {
            need(1);
            TypePtr t = concrete(e->args[0]->type);
            if (t && t->kind == TypeKind::Float) {
                evalExpr(e->args[0]);
                a_.movImm(R11, 0x7FFFFFFFFFFFFFFFULL);
                a_.movqToXmm(XMM1, R11);
                a_.andpd(XMM0, XMM1);
                return;
            }
            if (t && t->kind == TypeKind::Int) {
                evalExpr(e->args[0]);
                std::string done = newLabel("iabs_done");
                a_.test(RAX, RAX);
                a_.jcc(NS, done);
                a_.neg(RAX);
                a_.bind(done);
                return;
            }
            if (t && t->kind == TypeKind::Never) {
                evalExpr(e->args[0]);
                a_.movImm(RAX, 0);
                return;
            }
            unsupported(e->loc, "abs() expects Int or Float");
        }
        if (name == "min" || name == "max") {
            need(2);
            TypePtr t = concrete(e->args[0]->type);
            if (t && t->kind == TypeKind::Float) {
                evalExpr(e->args[0]);
                int slot = allocSlot();
                a_.movqFromXmm(R11, XMM0);
                a_.mov(slotMem(slot), R11);
                evalExpr(e->args[1]);  // XMM0 = b
                a_.mov(R11, slotMem(slot));
                a_.movqToXmm(XMM1, R11);  // XMM1 = a
                a_.ucomisd(XMM1, XMM0);
                std::string chooseA = newLabel("mm_a");
                std::string endLabel = newLabel("mm_end");
                if (name == "min") {
                    a_.jcc(B, chooseA);  // a < b
                } else {
                    a_.jcc(A, chooseA);  // a > b
                }
                a_.jmp(endLabel);
                a_.bind(chooseA);
                a_.movsd(XMM0, XMM1);
                a_.bind(endLabel);
                return;
            }
            if (t && t->kind == TypeKind::Int) {
                evalExpr(e->args[0]);
                int slot = allocSlot();
                a_.mov(slotMem(slot), RAX);
                evalExpr(e->args[1]);
                a_.mov(RSI, RAX);
                a_.mov(RDI, slotMem(slot));
                a_.cmp(RDI, RSI);
                a_.mov(RAX, RDI);
                if (name == "min") {
                    a_.cmov(G, RAX, RSI);  // a > b -> b
                } else {
                    a_.cmov(L, RAX, RSI);  // a < b -> b
                }
                return;
            }
            if (t && t->kind == TypeKind::Never) {
                evalExpr(e->args[0]);
                evalExpr(e->args[1]);
                a_.movImm(RAX, 0);
                return;
            }
            unsupported(e->loc, "min()/max() expect Int or Float");
        }
        if (name == "sqrt" || name == "floor" || name == "ceil") {
            need(1);
            TypePtr t = concrete(e->args[0]->type);
            if (!t || t->kind != TypeKind::Float) {
                unsupported(e->loc, name + "() expects Float");
            }
            evalExpr(e->args[0]);
            if (name == "sqrt") {
                a_.sqrtsd(XMM0, XMM0);
            } else if (name == "floor") {
                a_.roundsd(XMM0, XMM0, RoundMode::Floor);
            } else {
                a_.roundsd(XMM0, XMM0, RoundMode::Ceil);
            }
            return;
        }
        unsupported(e->loc, "builtin '" + name + "' is not supported by the x64 backend yet");
    }

    // ------------------------------------------------------------------
    // Statements
    // ------------------------------------------------------------------

    void evalWhile(const StmtPtr& s) {
        std::string head = newLabel("while_head");
        std::string end = newLabel("while_end");
        a_.bind(head);
        evalExpr(s->expr);
        a_.test(RAX, RAX);
        a_.jcc(E, end);
        loops_.push_back(LoopCtx{end, head});
        genBlock(s->block);
        loops_.pop_back();
        a_.jmp(head);
        a_.bind(end);
        a_.movImm(RAX, 0);
    }

    void evalLoop(const StmtPtr& s) {
        std::string head = newLabel("loop_head");
        std::string end = newLabel("loop_end");
        a_.bind(head);
        loops_.push_back(LoopCtx{end, head});
        genBlock(s->block);
        loops_.pop_back();
        a_.jmp(head);
        a_.bind(end);
        a_.movImm(RAX, 0);
    }

    void evalFor(const StmtPtr& s) {
        if (!s->iter_expr || s->iter_expr->kind != Expr::Kind::Range) {
            unsupported(s->loc, "for loops over strings or arrays are not supported by the x64 backend yet");
        }
        ExprPtr range = s->iter_expr;
        int iSlot = allocSlot();
        int endSlot = allocSlot();
        // Sema evaluates the range bounds before bringing the iterator into scope.
        evalExpr(range->a);
        a_.mov(slotMem(iSlot), RAX);
        evalExpr(range->b);
        a_.mov(slotMem(endSlot), RAX);
        pushScope();
        declareLocal(s->iter_name, iSlot, makePrimType(TypeKind::Int));
        std::string head = newLabel("for_head");
        std::string inc = newLabel("for_inc");
        std::string end = newLabel("for_end");
        // guard: exit immediately when the range is empty
        a_.mov(RDI, slotMem(iSlot));
        a_.mov(RSI, slotMem(endSlot));
        a_.cmp(RDI, RSI);
        a_.jcc(range->inclusive ? G : GE, end);
        a_.bind(head);
        loops_.push_back(LoopCtx{end, inc});
        genBlock(s->block);
        loops_.pop_back();
        a_.bind(inc);
        if (range->inclusive) {
            // Avoid overflowing at INT64_MAX: stop when i == end.
            a_.mov(RDI, slotMem(iSlot));
            a_.mov(RSI, slotMem(endSlot));
            a_.cmp(RDI, RSI);
            a_.jcc(E, end);
        }
        a_.mov(RAX, slotMem(iSlot));
        a_.addImm(RAX, 1);
        a_.mov(slotMem(iSlot), RAX);
        if (range->inclusive) {
            a_.jmp(head);
        } else {
            a_.mov(RDI, slotMem(iSlot));
            a_.mov(RSI, slotMem(endSlot));
            a_.cmp(RDI, RSI);
            a_.jcc(L, head);
        }
        a_.bind(end);
        a_.movImm(RAX, 0);
        popScope();
    }

    void genStmt(const StmtPtr& s) {
        if (!s) return;
        switch (s->kind) {
            case Stmt::Kind::Let:
            case Stmt::Kind::Var: {
                TypePtr vt = concrete(s->resolved_type);
                requireValueType(vt, s->loc, "variable '" + s->name + "'");
                if (s->expr) {
                    evalExpr(s->expr);
                    maybeCloneOwnedArray(vt);
                } else if (isFloatType(vt)) {
                    a_.movImm(R11, 0);
                    a_.movqToXmm(XMM0, R11);
                } else {
                    a_.movImm(RAX, 0);
                }
                int slot = allocSlot();
                storeResult(slot, vt);
                declareLocal(s->name, slot, vt);
                break;
            }
            case Stmt::Kind::Expr:
                if (s->expr) evalExpr(s->expr);
                break;
            case Stmt::Kind::Assign:
                unsupported(s->loc, "internal assignment form is not supported by the x64 backend");
            case Stmt::Kind::Return: {
                if (s->expr) {
                    evalExpr(s->expr);
                    maybeCloneOwnedArray(retType_);
                    if (retType_ && retType_->kind == TypeKind::Never) a_.movImm(RAX, 0);
                } else if (isFloatType(retType_)) {
                    a_.movImm(R11, 0);
                    a_.movqToXmm(XMM0, R11);
                } else {
                    a_.movImm(RAX, 0);
                }
                a_.jmp(retLabel_);
                break;
            }
            case Stmt::Kind::Break:
                if (loops_.empty()) unsupported(s->loc, "break outside loop");
                a_.jmp(loops_.back().breakLabel);
                break;
            case Stmt::Kind::Continue:
                if (loops_.empty()) unsupported(s->loc, "continue outside loop");
                a_.jmp(loops_.back().continueLabel);
                break;
            case Stmt::Kind::While:
                evalWhile(s);
                break;
            case Stmt::Kind::For:
                evalFor(s);
                break;
            case Stmt::Kind::Loop:
                evalLoop(s);
                break;
            case Stmt::Kind::Block:
                genBlock(s->block);
                break;
        }
    }

    void genBlock(const BlockPtr& b) {
        if (!b) {
            a_.movImm(RAX, 0);
            return;
        }
        pushScope();
        for (auto& s : b->stmts) genStmt(s);
        if (b->tail) {
            evalExpr(b->tail);
        } else {
            a_.movImm(RAX, 0);
        }
        popScope();
    }

    // ------------------------------------------------------------------
    // Functions
    // ------------------------------------------------------------------

    void emitFunction(FnDecl* fn) {
        if (fn->is_extern) {
            unsupported(fn->loc, "extern \"C\" functions / FFI are not supported by the x64 backend yet");
        }
        if (fn->type_param_count != 0 || !fn->type_params.empty()) {
            unsupported(fn->loc, "generic function '" + fn->name +
                                    "' is not supported by the x64 backend yet");
        }
        if (fn->is_method || fn->is_self_method) {
            unsupported(fn->loc, "methods are not supported by the x64 backend yet");
        }
        if (!fn->body) {
            unsupported(fn->loc, "function '" + fn->name + "' has no body");
        }
        TypePtr rt = concrete(fn->resolved_ret);
        if (!rt) rt = makePrimType(TypeKind::Unit);
        requireValueType(rt, fn->loc, "return type of '" + fn->name + "'");
        size_t n = fn->params.size();
        if (fn->resolved_params.size() != n) {
            unsupported(fn->loc, "parameter count mismatch for function '" + fn->name + "'");
        }
        if (n > 0x00FFFFFFu) unsupported(fn->loc, "too many parameters for the x64 backend");

        retType_ = rt;
        retLabel_ = newLabel("ret");
        scopes_.clear();
        loops_.clear();
        slots_ = 0;

        a_.bind(funcLabel(fn));
        // Standard prologue: entry RSP%16 == 8, after push rbp RSP%16 == 0,
        // and `sub rsp, frame` (frame a multiple of 16) keeps it aligned.
        a_.push(RBP);
        a_.mov(RBP, RSP);
        size_t frameAt = a_.emitFrameSubPlaceholder();

        pushScope();
        int xi = 0;
        int di = 0;
        for (size_t i = 0; i < n; ++i) {
            TypePtr pt = concrete(fn->resolved_params[i]);
            requireValueType(pt, fn->params[i].loc, "parameter '" + fn->params[i].name + "'");
            std::string pname = fn->params[i].is_self ? "self" : fn->params[i].name;
            int slot = allocSlot();
            declareLocal(pname, slot, pt);
            if (pt && pt->kind == TypeKind::Float) {
                if (di < kFloatArgRegCount) {
                    a_.movqFromXmm(RAX, static_cast<int>(XMM0) + di);
                } else {
                    int32_t off = static_cast<int32_t>(16 + 16 * (n - 1 - i));
                    a_.mov(RAX, Mem::at(RBP, off));
                }
                a_.mov(slotMem(slot), RAX);
                ++di;
            } else {
                if (xi < kIntArgRegCount) {
                    a_.mov(slotMem(slot), kIntArgRegs[xi]);
                } else {
                    int32_t off = static_cast<int32_t>(16 + 16 * (n - 1 - i));
                    a_.mov(RAX, Mem::at(RBP, off));
                    a_.mov(slotMem(slot), RAX);
                }
                ++xi;
            }
        }

        genBlock(fn->body);
        if (fn->body && fn->body->tail) maybeCloneOwnedArray(rt);
        if (rt->kind == TypeKind::Unit) a_.movImm(RAX, 0);
        a_.bind(retLabel_);
        a_.mov(RSP, RBP);
        a_.pop(RBP);
        a_.ret();

        long long frame = (static_cast<long long>(slots_) * 8 + 15) / 16 * 16;
        if (frame > 0x7FFFFFF0LL) {
            unsupported(fn->loc, "function '" + fn->name +
                                     "' uses too many local variables for the x64 backend");
        }
        a_.patchFrameSub(frameAt, static_cast<uint32_t>(frame));

        popScope();
        scopes_.clear();
        loops_.clear();
        retType_ = nullptr;
        retLabel_.clear();
    }

    // ------------------------------------------------------------------
    // Entry point
    // ------------------------------------------------------------------

    std::vector<uint8_t> run(bool testMode) {
        if (testMode) {
            unsupported(SourceLoc{}, "test mode is not supported by the x64 backend yet");
        }
        for (FnDecl* fn : sem_.top_functions) {
            if (fn->is_extern) {
                unsupported(fn->loc, "extern \"C\" functions / FFI are not supported by the x64 backend yet");
            }
        }
        auto mainIt = sem_.functions.find("main");
        if (mainIt == sem_.functions.end()) {
            unsupported(SourceLoc{}, "no main function found (add 'fn main() { ... }')");
        }
        for (FnDecl* fn : sem_.top_functions) {
            if (fn->is_method || fn->is_self_method) {
                unsupported(fn->loc, "methods are not supported by the x64 backend yet");
            }
        }
        emitX64Runtime(a_, rt_);
        for (FnDecl* fn : sem_.top_functions) {
            emitFunction(fn);
        }
        emitX64Start(a_);
        auto img = a_.buildElf("_start");
        return img.bytes;
    }
};

// ---------------------------------------------------------------------------
// Public interface
// ---------------------------------------------------------------------------

X64Codegen::X64Codegen(Program& program, SemaResult& sema)
    : impl_(std::make_unique<Impl>(program, sema)) {}

X64Codegen::~X64Codegen() = default;

std::vector<uint8_t> X64Codegen::generate(bool testMode) { return impl_->run(testMode); }
