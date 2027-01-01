#include "x64_codegen.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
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
// Win64 (x86_64-windows FFI) argument registers: position p (0..3) uses
// RCX/RDX/R8/R9 for integer/pointer args or XMM0..XMM3 for Float args (the
// mapping is position-based, not independent counters). Every Windows FFI
// call also reserves the 32-byte shadow space at [RSP..RSP+31] with stack
// arguments starting at [RSP+32].
const int kWinIntArgRegs[4] = {RCX, RDX, R8, R9};
constexpr int kWinIntArgRegCount = 4;

// Guard against infinite type expansion from polymorphic recursion (e.g.
// `fn f<T>(x: T) { f([x]) }`): each instantiation wraps the type argument one
// level deeper. Real programs stay far below this bound. Mirrors the ARM64
// backend's limits so both backends reject the same runaway programs with a
// clear diagnostic instead of exhausting memory.
constexpr int kMaxInstantiationTypeDepth = 32;
constexpr size_t kMaxScheduledWork = 8192;

bool typeTooDeep(const TypePtr& t, int depth = 0) {
    if (!t) return false;
    if (depth >= kMaxInstantiationTypeDepth) return true;
    for (const auto& a : t->args) {
        if (typeTooDeep(a, depth + 1)) return true;
    }
    if (t->ret && typeTooDeep(t->ret, depth + 1)) return true;
    return false;
}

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

// Access width in bytes of an `Atomic*` cell. All atomic cells are the same
// 8-byte, 8-byte aligned bump-allocated handle; only the access width differs.
int atomicWidthBytes(AtomicKind kind) {
    switch (kind) {
        case AtomicKind::Bool:
        case AtomicKind::U8:
            return 1;
        case AtomicKind::U16:
            return 2;
        case AtomicKind::U32:
            return 4;
        case AtomicKind::U64:
        case AtomicKind::Usize:
            return 8;
    }
    return 8;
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
    // Code-generation target (Linux ELF64 by default; Windows PE64 when
    // --target=x86_64-windows).  Set by run() before any emission.
    X64Target target_ = X64Target::Linux;

    // FFI (extern "C") state, mirroring the ARM64 NativeCodegen.  ffiMode_ is
    // true iff the program declares at least one extern function; only then
    // are the FFI runtime helpers, globals and dynamic ELF tables emitted, so
    // programs without extern keep the byte-identical static ELF path.
    NativeFfiOptions ffi_;
    bool ffiMode_ = false;
    std::vector<std::string> ffiNeeded_;
    std::vector<std::string> ffiRunpaths_;
    std::vector<FfiImport> ffiImports_;
    std::unordered_map<std::string, size_t> ffiImportIndex_;
    std::unordered_map<std::string, CAbiRet> ffiAbiOverrides_;
    std::unordered_map<std::string, CFunctionProto> ffiProtos_;
    FfiLinkPlan ffiLinkPlan_;
    // x86_64-windows FFI: ordered DLL list (from --link / [ffi] libs plus the
    // default ucrtbase.dll) loaded by h_rt_ffi_init at startup.
    std::vector<std::string> winFfiDlls_;
    std::string emptyStrLabel_;  // cached H "" header label (CStr NULL return)
    // W5: true when the program declares externs from a platform-gated
    // ".windows.hydro" module (the pure-H Win32 gfx backend); the Win64 WndProc
    // thunk and its address helper are emitted only for those builds, so
    // every non-gfx PE stays byte-identical.
    bool winGfx_ = false;

    TypePtr retType_;
    std::string retLabel_;
    int slots_ = 0;

    // Per-concrete-type helper functions emitted after the user functions.
    // Clone helpers: RDI = value -> RAX = deep copy. Equality helpers:
    // RDI = a, RSI = b -> RAX = 0/1. Labels are generated in a private
    // namespace ("h_clone_T<n>" / "h_eq_T<n>") so they cannot collide with
    // user function labels ("h_fn_*") or runtime labels ("h_rt_*").
    std::unordered_map<std::string, std::string> cloneLabels_;
    std::unordered_map<std::string, std::string> eqLabels_;
    std::unordered_map<std::string, std::string> strLabels_;
    std::unordered_map<std::string, std::string> cmpLabels_;
    std::vector<std::pair<std::string, TypePtr>> cloneQueue_;
    std::vector<std::pair<std::string, TypePtr>> eqQueue_;
    std::vector<std::pair<std::string, TypePtr>> strQueue_;
    std::vector<std::pair<std::string, TypePtr>> cmpQueue_;
    std::unordered_map<std::string, std::string> constGlobals_;
    int nextHelperId_ = 0;
    // Hidden frame slot holding the current closure's environment pointer
    // (R10 at entry); -1 in ordinary functions.
    int envSlot_ = -1;

    // Deferred emission queue (functions, methods and lambda bodies). Generic
    // functions/methods are monomorphized per concrete type-argument set and
    // emitted on demand, exactly like the ARM64 backend's ensureFunction /
    // ensureMethod work queue. A queued task may schedule further
    // instantiations (generic calls inside generic bodies, lambdas inside
    // generic functions, ...) which are drained until no work remains.
    std::deque<std::function<void()>> work_;
    size_t scheduledWork_ = 0;
    std::unordered_map<std::string, std::string> fnLabels_;
    std::unordered_map<std::string, std::string> methodLabels_;
    // `dyn Trait` trait objects: shared helpers (clone/eq/str) are emitted on
    // demand after the per-type helpers; vtables store a unique type id per
    // concrete payload type and (for Float receivers) forwarding thunks.
    bool dynHelpersScheduled_ = false;
    std::unordered_map<std::string, uint64_t> dynTypeIds_;
    uint64_t nextDynTypeId_ = 1;
    std::unordered_map<std::string, std::string> dynThunkLabels_;
    // Type-parameter substitution for the function/method currently being
    // emitted: typeParamKey(owner_id, index) -> concrete type. concrete()
    // applies it before every layout/type query, mirroring ARM64's subst_.
    std::unordered_map<long long, TypePtr> subst_;
    std::unordered_map<long long, ConstVal> const_subst_;

    // A lambda body is emitted after the enclosing function: the closure
    // creation code runs inline, the body is queued as a work item (in the
    // same spirit as the ARM64 backend's deferred lambda work queue). The
    // task records the enclosing type-parameter substitution so a lambda
    // created inside a generic function/method is emitted with the concrete
    // types of that instantiation.
    struct LambdaTask {
        ExprPtr lambda;
        std::string label;
        std::vector<std::string> capNames;
        std::vector<TypePtr> capTypes;
        std::vector<TypePtr> paramTypes;
        TypePtr retType;
        std::unordered_map<long long, TypePtr> subst;
        std::unordered_map<long long, ConstVal> constSubst;
    };

    struct VarLoc {
        int slot = -1;
        TypePtr type;
        bool isEnv = false;  // captured by-value environment slot (read-only)
        int envIndex = -1;
    };
    struct PatternBinding {
        std::string name;
        int slot = -1;
        TypePtr type;
    };
    std::vector<std::unordered_map<std::string, VarLoc>> scopes_;
    struct LoopCtx {
        std::string breakLabel;
        std::string continueLabel;
    };
    std::vector<LoopCtx> loops_;

    Impl(Program& program, SemaResult& sema, NativeFfiOptions ffi)
        : prog_(program), sem_(sema), ffi_(std::move(ffi)) {}

    [[noreturn]] void unsupported(const SourceLoc& loc, const std::string& msg) const {
        throw NativeUnsupported(loc, msg);
    }

    // ------------------------------------------------------------------
    // Types
    // ------------------------------------------------------------------

    TypePtr concrete(const TypePtr& t) const {
        if (!t) return nullptr;
        // Substitute the type parameters of the generic function/method
        // currently being emitted (no-op for types that mention none), then
        // normalize associated type projections on now-concrete bases
        // (`T::Item` with T = Wrap) through the trait impl table, exactly
        // like the ARM64 backend's concrete().
        TypePtr out = (subst_.empty() && const_subst_.empty())
                          ? pruneType(t)
                          : pruneType(substituteType(t, subst_,
                                                      const_subst_.empty() ? nullptr : &const_subst_));
        return normalizeProjectionType(out, sem_);
    }

    bool isFloatType(const TypePtr& t) const {
        TypePtr c = concrete(t);
        return c && c->kind == TypeKind::Float;
    }

    bool isIntOrBool(const TypePtr& t) const {
        TypePtr c = concrete(t);
        return c && (c->kind == TypeKind::Int || c->kind == TypeKind::Bool);
    }

    // ------------------------------------------------------------------
    // Systems-programming slice helpers: raw pointers and struct layouts
    // ------------------------------------------------------------------

    // Struct layout for a concrete struct type (repr(C)/packed/align(N)
    // aware; default layout is i*8 offsets, n*8 size, 8-byte alignment).
    StructLayout layoutOfStruct(const TypePtr& structT) const {
        TypePtr t = concrete(structT);
        if (!t || t->kind != TypeKind::Struct || !t->sdef) return StructLayout{};
        return computeStructLayout(t->sdef, t->args);
    }

    long long fieldOffsetOf(const TypePtr& structT, int idx) const {
        StructLayout layout = layoutOfStruct(structT);
        if (idx >= 0 && idx < static_cast<int>(layout.offsets.size())) {
            return layout.offsets[static_cast<size_t>(idx)];
        }
        return 0;
    }

    // Storage width of a value of type `t` when addressed directly (raw
    // pointer dereference): Bool is one byte, Unit is zero-sized, every other
    // H value (Int/Float/String/handle/aggregate) occupies an 8-byte cell.
    int pointerValueWidth(const TypePtr& tIn) const {
        TypePtr t = concrete(tIn);
        if (!t || t->kind == TypeKind::Unit || t->kind == TypeKind::Never) return 0;
        if (t->kind == TypeKind::Bool) return 1;
        return 8;
    }

    // Load/store a struct field using the layout offset and the field's
    // storage width (Bool: byte load/store, Unit: zero-sized, else 8 bytes;
    // unaligned 8-byte x86 mov is used for repr(packed) fields).
    void emitLoadFieldBits(int baseReg, const TypePtr& structT, int idx,
                           const TypePtr& fieldTIn, int dstReg) {
        TypePtr ft = concrete(fieldTIn);
        long long off = fieldOffsetOf(structT, idx);
        if (off > 0x7FFFFFFFLL) {
            unsupported(SourceLoc{}, "struct field offset is too large for the x64 backend");
        }
        if (!ft || ft->kind == TypeKind::Unit || ft->kind == TypeKind::Never) {
            a_.movImm(dstReg, 0);
            return;
        }
        if (ft->kind == TypeKind::Bool) {
            a_.ldrb(dstReg, Mem::at(baseReg, static_cast<int32_t>(off)));
            return;
        }
        a_.mov(dstReg, Mem::at(baseReg, static_cast<int32_t>(off)));
    }

    void emitStoreFieldBits(int baseReg, const TypePtr& structT, int idx,
                            const TypePtr& fieldTIn, int srcReg) {
        TypePtr ft = concrete(fieldTIn);
        long long off = fieldOffsetOf(structT, idx);
        if (off > 0x7FFFFFFFLL) {
            unsupported(SourceLoc{}, "struct field offset is too large for the x64 backend");
        }
        if (!ft || ft->kind == TypeKind::Unit || ft->kind == TypeKind::Never) return;
        if (ft->kind == TypeKind::Bool) {
            a_.strb(srcReg, Mem::at(baseReg, static_cast<int32_t>(off)));
            return;
        }
        a_.mov(Mem::at(baseReg, static_cast<int32_t>(off)), srcReg);
    }

    // Add a non-negative byte offset to `reg` (the 32-bit immediate form is
    // sufficient for every addressable struct field; larger offsets are
    // rejected defensively).
    void emitAddOffset(int reg, long long off) {
        if (off == 0) return;
        if (off > 0 && off <= 0x7FFFFFFFLL) {
            a_.addImm(reg, static_cast<int32_t>(off));
            return;
        }
        unsupported(SourceLoc{}, "struct field offset is too large for the x64 backend");
    }

    // Load the value stored at the address in RAX through a raw pointer
    // (Bool: ldrb; Unit: 0; Float: bits then XMM0; everything else 8 bytes).
    void emitLoadThroughPtr(const TypePtr& pointeeIn) {
        TypePtr t = concrete(pointeeIn);
        if (!t || t->kind == TypeKind::Unit || t->kind == TypeKind::Never) {
            a_.movImm(RAX, 0);
            return;
        }
        if (t->kind == TypeKind::Bool) {
            a_.ldrb(RAX, Mem::at(RAX, 0));
            return;
        }
        a_.mov(RAX, Mem::at(RAX, 0));
        if (t->kind == TypeKind::Float) a_.movqToXmm(XMM0, RAX);
    }

    // Store `valReg` at the address in `addrReg` through a raw pointer.
    void emitStoreThroughPtr(int addrReg, const TypePtr& pointeeIn, int valReg) {
        TypePtr t = concrete(pointeeIn);
        if (!t || t->kind == TypeKind::Unit || t->kind == TypeKind::Never) return;
        if (t->kind == TypeKind::Bool) {
            a_.strb(valReg, Mem::at(addrReg, 0));
            return;
        }
        a_.mov(Mem::at(addrReg, 0), valReg);
    }

    // Compute the address of a place (local slot, struct field, array element
    // or `*p`) into RAX. Used by addr_of/addr_of_mut and by mutating builtin
    // methods on fields/elements.
    void emitPlaceAddr(const ExprPtr& target) {
        if (!target) unsupported(SourceLoc{}, "internal error: empty place expression");
        if (target->kind == Expr::Kind::Ident) {
            std::string name = target->ref_name.empty() ? target->str_value : target->ref_name;
            const VarLoc* v = lookupVar(name);
            if (!v) unsupported(target->loc, "address of unknown variable '" + name + "'");
            if (v->isEnv) {
                unsupported(target->loc, "cannot take the address of '" + name +
                                             "': it is captured by value in a closure");
            }
            a_.lea(RAX, slotMem(v->slot));
            return;
        }
        if (target->kind == Expr::Kind::Field) {
            TypePtr bt = concrete(target->a ? target->a->type : nullptr);
            if (!bt || bt->kind != TypeKind::Struct || !bt->sdef) {
                unsupported(target->loc,
                            "field address is only supported on struct values by the x64 backend yet");
            }
            int idx = -1;
            for (size_t i = 0; i < bt->sdef->fields.size(); ++i) {
                if (bt->sdef->fields[i].name == target->op) {
                    idx = static_cast<int>(i);
                    break;
                }
            }
            if (idx < 0) unsupported(target->loc, "unknown struct field '" + target->op + "'");
            evalExpr(target->a);
            emitAddOffset(RAX, fieldOffsetOf(bt, idx));
            return;
        }
        if (target->kind == Expr::Kind::Unary && target->op == "*") {
            // `*p` as a place: the address is the pointer value itself.
            evalExpr(target->a);
            return;
        }
        if (target->kind == Expr::Kind::Index) {
            TypePtr bt = concrete(target->a ? target->a->type : nullptr);
            if (!bt || bt->kind != TypeKind::Array) {
                unsupported(target->loc,
                            "indexed address is only supported for arrays by the x64 backend yet");
            }
            int arrSlot = allocSlot();
            evalExpr(target->a);
            a_.mov(slotMem(arrSlot), RAX);
            int idxSlot = allocSlot();
            evalExpr(target->b);
            a_.mov(slotMem(idxSlot), RAX);
            a_.mov(R8, slotMem(arrSlot));
            a_.mov(RCX, slotMem(idxSlot));
            a_.mov(RDX, Mem::at(R8, 0));
            a_.cmp(RCX, RDX);
            std::string ok = newLabel("place_idx_ok");
            a_.jcc(B, ok);
            a_.call("h_rt_panic_oob");
            a_.bind(ok);
            a_.lea(R9, Mem::at(R8, 16));
            a_.lea(RAX, Mem::indexed(R9, RCX, 8, 0));
            return;
        }
        unsupported(target->loc, "this place expression is not supported by the x64 backend yet");
    }

    // Value types supported by the x64 backend: Int, Float, Bool, String,
    // Unit, Never, Struct (of value types), Enum (of value payloads, including
    // Option/Result), Array/Map of value types, Box<T> (an 8-byte heap cell
    // holding a value of type T; recursive types through Box are finite),
    // `dyn Trait` trait objects (an 8-byte handle to a [vtable, payload] cell)
    // and, on x86-64 Linux, raw pointers (8-byte addresses), atomic handles
    // (8-byte shared heap pointers) and Ordering (8-byte Int scalar).
    // Generic type parameters must have been substituted with concrete
    // arguments by sema. `active` holds the struct/enum types currently being
    // checked so recursive types through Box terminate.
    void checkValueTypeRec(const TypePtr& tIn, const SourceLoc& loc,
                           const std::string& what, int depth,
                           std::unordered_set<std::string>& active) const {
        TypePtr t = concrete(tIn);
        if (!t) return;
        if (depth > 128) {
            unsupported(loc, what + ": type is nested too deeply for the x64 backend");
        }
        switch (t->kind) {
            case TypeKind::Int:
            case TypeKind::Float:
            case TypeKind::Bool:
            case TypeKind::String:
            case TypeKind::Unit:
            case TypeKind::Never:
            case TypeKind::Json:
                return;
            case TypeKind::Array:
                if (t->args.empty()) {
                    unsupported(loc, what + ": array element type is unknown");
                }
                checkValueTypeRec(t->args[0], loc, what, depth + 1, active);
                return;
            case TypeKind::Box:
                // Box<T> is an 8-byte heap cell holding a T payload. The
                // payload type is validated recursively (mirroring ARM64's
                // requireConcrete); cycles caused by recursive structs/enums
                // through Box are cut by `active` below.
                if (t->args.empty()) {
                    unsupported(loc, what + ": Box type is missing its payload type");
                }
                checkValueTypeRec(t->args[0], loc, what + " (Box payload)", depth + 1,
                                  active);
                return;
            case TypeKind::Dyn:
                // Trait objects are opaque 8-byte handles ([vtable, payload]);
                // the concrete payload type is validated at each coercion.
                return;
            case TypeKind::Pointer:
                // Raw pointers are 8-byte address values on both x86-64
                // targets (unsafe/volatile/layout slice, W5 enables the
                // slice for x86_64-windows as well).
                if (!t->args.empty()) {
                    checkValueTypeRec(t->args[0], loc, what + " (pointer pointee)", depth + 1,
                                      active);
                }
                return;
            case TypeKind::Atomic:
            case TypeKind::Ordering:
                // Atomic handles are shared 8-byte heap pointers and Ordering
                // is an 8-byte Int scalar (0..4) on the x86-64 Linux target.
                // The Windows target keeps the upfront whole-program reject.
                if (target_ == X64Target::Windows) {
                    unsupported(loc,
                                "atomic types/memory ordering are not supported by the "
                                "x86_64-windows target yet");
                }
                return;
            case TypeKind::Map: {
                // Map keys are restricted by sema to Int/Float/Bool/String;
                // values may be any value type (including nested maps).
                if (t->args.size() < 2) {
                    unsupported(loc, what + ": map type is missing type arguments");
                }
                checkValueTypeRec(t->args[0], loc, what + " (map key)", depth + 1, active);
                checkValueTypeRec(t->args[1], loc, what + " (map value)", depth + 1, active);
                return;
            }
            case TypeKind::Set: {
                // Set<T> elements may be any value type (including nested
                // sets/aggregates); equality and cloning are structural.
                if (t->args.empty()) {
                    unsupported(loc, what + ": set type is missing its element type");
                }
                checkValueTypeRec(t->args[0], loc, what + " (set element)", depth + 1, active);
                return;
            }
            case TypeKind::Channel: {
                // Channels are shared heap handles (an 8-byte pointer slot).
                // The element type must itself be a value type; Channel<T>
                // and JoinHandle are handles, never cloned.
                if (t->args.empty()) {
                    unsupported(loc, what + ": channel type is missing its element type");
                }
                checkValueTypeRec(t->args[0], loc, what + " (channel element)", depth + 1,
                                  active);
                return;
            }
            case TypeKind::JoinHandle:
                return;
            case TypeKind::Struct: {
                if (!t->sdef) {
                    unsupported(loc, what + ": struct type is unknown");
                }
                auto fields = structFieldTypes(t);
                if (fields.size() != t->sdef->fields.size()) {
                    unsupported(loc, what + ": struct '" + t->sdef->name +
                                         "' has unresolved fields");
                }
                std::string key = typeKey(t);
                if (!active.insert(key).second) return;  // recursive via Box
                for (size_t i = 0; i < fields.size(); ++i) {
                    checkValueTypeRec(fields[i], loc,
                                      what + " (field '" + t->sdef->fields[i].name +
                                          "' of struct '" + t->sdef->name + "')",
                                      depth + 1, active);
                }
                active.erase(key);
                return;
            }
            case TypeKind::Enum: {
                if (!t->edef) {
                    unsupported(loc, what + ": enum type is unknown");
                }
                std::string key = typeKey(t);
                if (!active.insert(key).second) return;  // recursive via Box
                for (size_t v = 0; v < t->edef->variants.size(); ++v) {
                    auto pts = variantPayloadTypes(t, static_cast<int>(v));
                    for (size_t i = 0; i < pts.size(); ++i) {
                        checkValueTypeRec(pts[i], loc,
                                          what + " (payload of variant '" +
                                              t->edef->variants[v].name + "' of enum '" +
                                              t->edef->name + "')",
                                          depth + 1, active);
                    }
                }
                active.erase(key);
                return;
            }
            case TypeKind::Function: {
                // Function values are closure pointers (see docs §12): a
                // pointer to [fn_ptr, capture_0, ...].  Parameter and return
                // types must themselves be value types.
                for (size_t i = 0; i < t->args.size(); ++i) {
                    checkValueTypeRec(t->args[i], loc,
                                      what + " (parameter " + std::to_string(i + 1) +
                                          " of function type)",
                                      depth + 1, active);
                }
                if (t->ret) {
                    checkValueTypeRec(t->ret, loc,
                                      what + " (return type of function type)", depth + 1,
                                      active);
                }
                return;
            }
            case TypeKind::TypeParam:
            case TypeKind::TypeVar:
                unsupported(loc, what + ": type parameter '" + t->name +
                                     "' was not resolved to a concrete type (unsupported "
                                     "generic instantiation)");
            case TypeKind::Iterator:
                if (t->args.empty()) {
                    unsupported(loc, what + ": iterator type is missing its element type");
                }
                checkValueTypeRec(t->args[0], loc, what + " (iterator element)", depth + 1,
                                  active);
                return;
            case TypeKind::Projection:
                unsupported(loc, what + ": unresolved associated type projection '" +
                                     typeToString(t) + "'");
            case TypeKind::Mutex:
            case TypeKind::MutexGuard:
            case TypeKind::RwLock:
            case TypeKind::RwReadGuard:
            case TypeKind::RwWriteGuard:
            case TypeKind::Condvar:
            case TypeKind::Once: {
                // Synchronization primitives are shared heap handles on the
                // Linux x86-64 target (an 8-byte pointer slot; guards are the
                // lock pointer itself), mirroring the ARM64 backend. The
                // payload type of Mutex<T>/RwLock<T> and the guards is
                // validated recursively; Condvar/Once have no payload. The
                // Windows target still rejects every sync type clearly.
                if (target_ == X64Target::Windows) {
                    unsupported(loc, what + ": type '" + typeToString(t) +
                                         "' is not supported by the x86_64-windows target yet");
                }
                if (t->kind == TypeKind::Condvar || t->kind == TypeKind::Once) return;
                if (t->args.empty()) {
                    unsupported(loc, what + ": lock type is missing its payload type");
                }
                checkValueTypeRec(t->args[0], loc, what + " (lock payload)", depth + 1,
                                  active);
                return;
            }
            default:
                unsupported(loc, what + ": values of type '" + typeToString(t) +
                                     "' are not supported by the x64 backend yet");
        }
    }

    void checkValueType(const TypePtr& tIn, const SourceLoc& loc,
                        const std::string& what, int depth) const {
        std::unordered_set<std::string> active;
        checkValueTypeRec(tIn, loc, what, depth, active);
    }

    void requireValueType(const TypePtr& tIn, const SourceLoc& loc,
                          const std::string& what) const {
        checkValueType(tIn, loc, what, 0);
    }

    // ------------------------------------------------------------------
    // Generic instantiation (monomorphization)
    // ------------------------------------------------------------------

    // Reject runaway type expansion from polymorphic recursion before it can
    // generate an unbounded number of instantiations (ARM64 parity).
    void checkInstantiationType(const TypePtr& t, const SourceLoc& loc, const char* what) {
        if (typeTooDeep(t)) {
            unsupported(loc, std::string(what) + " type is nested too deeply (limit " +
                                 std::to_string(kMaxInstantiationTypeDepth) +
                                 "); recursive polymorphic recursion is not supported");
        }
    }

    void pushWork(std::function<void()> fn) {
        if (scheduledWork_ >= kMaxScheduledWork) {
            throw NativeUnsupported(
                SourceLoc{},
                "too many generic/helper instantiations (limit " +
                    std::to_string(kMaxScheduledWork) +
                    "); recursive polymorphic recursion or excessive generic expansion is not "
                    "supported");
        }
        ++scheduledWork_;
        work_.push_back(std::move(fn));
    }

    // Monomorphized function label for `fn` specialized with `typeArgs`.
    // Non-generic functions keep their historical label; each generic
    // instantiation gets a fresh unique label (leading dot => cannot collide
    // with any user function's "h_fn_<name>" label).
    std::string ensureFunction(FnDecl* fn, const std::vector<TypePtr>& typeArgsIn,
                               const std::vector<long long>& constArgsIn = {}) {
        if (fn->is_extern) {
            unsupported(fn->loc, "extern \"C\" function '" + fn->name +
                                     "' cannot be used as a value by the x64 backend yet");
        }
        std::vector<TypePtr> typeArgs;
        for (auto& a : typeArgsIn) {
            TypePtr c = concrete(a);
            requireValueType(c, fn->loc, "type argument of '" + fn->name + "'");
            checkInstantiationType(c, fn->loc, "generic function instantiation");
            typeArgs.push_back(c);
        }
        if (fn->type_param_count != static_cast<int>(typeArgs.size())) {
            unsupported(fn->loc, "cannot instantiate function '" + fn->name + "' with " +
                                     std::to_string(typeArgs.size()) + " type argument(s)");
        }
        if (fn->const_params.size() != constArgsIn.size()) {
            unsupported(fn->loc, "cannot instantiate function '" + fn->name + "' with " +
                                     std::to_string(constArgsIn.size()) + " const argument(s)");
        }
        std::vector<long long> constArgs;
        for (long long v : constArgsIn) {
            if (v < 0) {
                unsupported(fn->loc, "negative const argument for function '" + fn->name + "'");
            }
            constArgs.push_back(v);
        }
        std::string key = "fn:" + fn->name + "|";
        for (auto& a : typeArgs) key += typeKey(a) + ",";
        for (long long v : constArgs) key += "c" + std::to_string(v) + ",";
        auto it = fnLabels_.find(key);
        if (it != fnLabels_.end()) return it->second;
        bool isMain = fn->name == "main" && typeArgs.empty() && constArgs.empty();
        std::string label;
        if (isMain) {
            label = "h_main";
        } else if (typeArgs.empty() && constArgs.empty()) {
            label = funcLabel(fn);
        } else {
            label = ".x64gfn_" + std::to_string(nextHelperId_++) + "_" + fn->name;
        }
        fnLabels_[key] = label;
        pushWork([this, fn, typeArgs, constArgs, label, isMain]() {
            emitFunction(fn, typeArgs, constArgs, label, isMain);
        });
        return label;
    }

    // Monomorphized method label for `impl->methods[methodIdx]`. `typeArgs`
    // are the impl's type arguments followed by the method's own type
    // arguments (the order sema stores in ref_type_args/method_type_args).
    std::string ensureMethod(ImplInfo* impl, int methodIdx,
                             const std::vector<TypePtr>& typeArgsIn,
                             const std::vector<long long>& constArgsIn = {}) {
        if (!impl || methodIdx < 0 || methodIdx >= static_cast<int>(impl->methods.size())) {
            unsupported(SourceLoc{}, "internal error: invalid method instantiation");
        }
        MethodInfo& m = impl->methods[methodIdx];
        std::vector<TypePtr> typeArgs;
        for (auto& a : typeArgsIn) {
            TypePtr c = concrete(a);
            requireValueType(c, m.decl->loc, "type argument of method '" + m.name + "'");
            checkInstantiationType(c, m.decl->loc, "generic method instantiation");
            typeArgs.push_back(c);
        }
        int expected = impl->type_param_count + static_cast<int>(m.method_type_params.size());
        if (static_cast<int>(typeArgs.size()) != expected) {
            unsupported(m.decl->loc, "cannot instantiate method '" + m.name + "' with " +
                                         std::to_string(typeArgs.size()) +
                                         " type argument(s)");
        }
        if (impl->const_param_count != static_cast<int>(constArgsIn.size())) {
            unsupported(m.decl->loc, "cannot instantiate method '" + m.name + "' with " +
                                         std::to_string(constArgsIn.size()) +
                                         " const argument(s)");
        }
        std::vector<long long> constArgs;
        for (long long v : constArgsIn) {
            if (v < 0) {
                unsupported(m.decl->loc, "negative const argument for method '" + m.name + "'");
            }
            constArgs.push_back(v);
        }
        std::string key = "m:" + std::to_string(impl->index) + ":" +
                          std::to_string(methodIdx) + "|";
        for (auto& a : typeArgs) key += typeKey(a) + ",";
        for (long long v : constArgs) key += "c" + std::to_string(v) + ",";
        auto it = methodLabels_.find(key);
        if (it != methodLabels_.end()) return it->second;
        std::string label = ".x64m_" + std::to_string(nextHelperId_++) + "_" +
                            std::to_string(impl->index) + "_" + m.name;
        methodLabels_[key] = label;
        pushWork([this, impl, methodIdx, typeArgs, constArgs, label]() {
            emitMethod(impl, methodIdx, typeArgs, constArgs, label);
        });
        return label;
    }

    // Find the trait impl that provides `methodName` of `traitName` for the
    // concrete receiver type, binding the impl's type parameters. Mirrors the
    // ARM64 backend's resolveTraitImpl (including the same match rules).
    ImplInfo* resolveTraitImpl(const TypePtr& recvTypeIn, const std::string& traitName,
                               const std::string& methodName,
                               std::vector<TypePtr>& implArgs,
                               const std::vector<TypePtr>& traitArgs = {}) const {
        TypePtr recv = concrete(recvTypeIn);
        if (!recv) return nullptr;
        for (ImplInfo* impl : sem_.trait_impls) {
            if (!impl->is_trait || !impl->trait || impl->trait->name != traitName) continue;
            if (!methodName.empty() && !impl->method_index.count(methodName)) continue;
            std::vector<TypePtr> binds(impl->type_param_count, nullptr);
            std::function<bool(const TypePtr&, const TypePtr&)> match =
                [&](const TypePtr& patIn, const TypePtr& conIn) -> bool {
                TypePtr pat = pruneType(patIn);
                TypePtr con = pruneType(conIn);
                if (!pat || !con) return false;
                if (pat->kind == TypeKind::TypeParam && pat->owner_id == impl->owner_id) {
                    if (pat->index < 0 || pat->index >= static_cast<int>(binds.size())) {
                        return false;
                    }
                    if (binds[pat->index]) {
                        return typeToString(binds[pat->index]) == typeToString(con);
                    }
                    binds[pat->index] = con;
                    return true;
                }
                if (pat->kind != con->kind) return false;
                switch (pat->kind) {
                    case TypeKind::Struct:
                        if (pat->sdef != con->sdef) return false;
                        break;
                    case TypeKind::Enum:
                        if (pat->edef != con->edef) return false;
                        break;
                    case TypeKind::Array:
                    case TypeKind::Box:
                    case TypeKind::Iterator:
                    case TypeKind::Set:
                    case TypeKind::Channel:
                    case TypeKind::Map:
                    case TypeKind::Function: {
                        if (pat->args.size() != con->args.size()) return false;
                        for (size_t i = 0; i < pat->args.size(); ++i) {
                            if (!match(pat->args[i], con->args[i])) return false;
                        }
                        if (pat->kind == TypeKind::Function && !match(pat->ret, con->ret)) {
                            return false;
                        }
                        return true;
                    }
                    default:
                        return true;
                }
                if (pat->args.size() != con->args.size()) return false;
                for (size_t i = 0; i < pat->args.size(); ++i) {
                    if (!match(pat->args[i], con->args[i])) return false;
                }
                return true;
            };
            if (!match(impl->target, recv)) continue;
            if (impl->trait_args.size() != traitArgs.size()) continue;
            bool traitArgsOk = true;
            for (size_t i = 0; i < traitArgs.size(); ++i) {
                if (!match(impl->trait_args[i], concrete(traitArgs[i]))) {
                    traitArgsOk = false;
                    break;
                }
            }
            if (!traitArgsOk) continue;
            bool ok = true;
            for (auto& b : binds) {
                if (!b) {
                    ok = false;
                    break;
                }
            }
            if (!ok) continue;
            implArgs = binds;
            return impl;
        }
        return nullptr;
    }

    // Concrete field types of a struct instantiation (type arguments
    // substituted), mirroring the ARM64 backend's layout helpers.
    std::vector<TypePtr> structFieldTypes(const TypePtr& structT) const {
        TypePtr t = concrete(structT);
        std::vector<TypePtr> out;
        if (!t || t->kind != TypeKind::Struct || !t->sdef) return out;
        StructDecl* sd = t->sdef;
        std::unordered_map<long long, TypePtr> sub;
        for (size_t i = 0; i < t->args.size(); ++i) {
            sub[typeParamKey(sd->owner_id, static_cast<int>(i))] = t->args[i];
        }
        std::unordered_map<long long, ConstVal> csub;
        for (size_t i = 0; i < t->const_args.size(); ++i) {
            csub[constParamKey(sd->owner_id, static_cast<int>(i))] = t->const_args[i];
        }
        for (auto& ft : sd->resolved_field_types) {
            out.push_back(pruneType(substituteType(ft, sub, csub.empty() ? nullptr : &csub)));
        }
        return out;
    }

    // Concrete payload types of enum variant `variantIdx`.
    std::vector<TypePtr> variantPayloadTypes(const TypePtr& enumT, int variantIdx) const {
        TypePtr t = concrete(enumT);
        std::vector<TypePtr> out;
        if (!t || t->kind != TypeKind::Enum || !t->edef) return out;
        EnumDecl* ed = t->edef;
        if (variantIdx < 0 || variantIdx >= static_cast<int>(ed->variants.size())) return out;
        std::unordered_map<long long, TypePtr> sub;
        for (size_t i = 0; i < t->args.size(); ++i) {
            sub[typeParamKey(ed->owner_id, static_cast<int>(i))] = t->args[i];
        }
        for (auto& ft : ed->variants[variantIdx].resolved_types) {
            out.push_back(pruneType(substituteType(ft, sub)));
        }
        return out;
    }

    // Number of payload slots in an enum value (max payload count over all
    // variants); Value layout: [0]=tag, [8+8*i]=payload slot i.
    int enumSlots(const TypePtr& enumT) const {
        TypePtr t = concrete(enumT);
        if (!t || t->kind != TypeKind::Enum || !t->edef) return 0;
        int n = 0;
        for (size_t i = 0; i < t->edef->variants.size(); ++i) {
            n = std::max(n, static_cast<int>(t->edef->variants[i].resolved_types.size()));
        }
        return n;
    }

    // Deep-copy requirement: Arrays, Structs, Enums, Maps, Sets, Box<T> cells,
    // `dyn Trait` trait objects and `Iterator<T>` state-machine nodes have H
    // value semantics; primitives (and Float bit patterns) are copied by
    // value. Iterator nodes carry their own specialized clone function.
    bool needsClone(const TypePtr& tIn) const {
        TypePtr t = concrete(tIn);
        if (!t) return false;
        return t->kind == TypeKind::Array || t->kind == TypeKind::Struct ||
               t->kind == TypeKind::Enum || t->kind == TypeKind::Map ||
               t->kind == TypeKind::Set ||
               t->kind == TypeKind::Box || t->kind == TypeKind::Dyn ||
               t->kind == TypeKind::Iterator;
    }

    // Canonical structural key for a concrete type (used to deduplicate
    // emitted helpers; pointer identity distinguishes distinct type decls).
    std::string typeKey(const TypePtr& tIn) const {
        TypePtr t = concrete(tIn);
        if (!t) return "z";
        switch (t->kind) {
            case TypeKind::Int: return "i";
            case TypeKind::Float: return "f";
            case TypeKind::Bool: return "b";
            case TypeKind::String: return "s";
            case TypeKind::Unit: return "u";
            case TypeKind::Never: return "n";
            case TypeKind::Json: return "j";
            case TypeKind::Array:
                return "a[" +
                       (t->args.empty() ? std::string("?") : typeKey(t->args[0])) + "]";
            case TypeKind::Box:
                return "B[" +
                       (t->args.empty() ? std::string("?") : typeKey(t->args[0])) + "]";
            case TypeKind::Dyn:
                return "d" +
                       std::to_string(reinterpret_cast<uintptr_t>(t->tdef));
            case TypeKind::Map:
                return "m[" +
                       (t->args.size() > 0 ? typeKey(t->args[0]) : std::string("?")) + "," +
                       (t->args.size() > 1 ? typeKey(t->args[1]) : std::string("?")) + "]";
            case TypeKind::Set:
                return "T[" +
                       (t->args.empty() ? std::string("?") : typeKey(t->args[0])) + "]";
            case TypeKind::Channel:
                return "c[" +
                       (t->args.empty() ? std::string("?") : typeKey(t->args[0])) + "]";
            case TypeKind::Iterator:
                return "t[" +
                       (t->args.empty() ? std::string("?") : typeKey(t->args[0])) + "]";
            case TypeKind::Projection:
                unsupported(SourceLoc{}, "unresolved associated type projection '" +
                                             typeToString(t) + "'");
            case TypeKind::JoinHandle: return "h";
            case TypeKind::Mutex:
                return "K[" +
                       (t->args.empty() ? std::string("?") : typeKey(t->args[0])) + "]";
            case TypeKind::MutexGuard:
                return "G[" +
                       (t->args.empty() ? std::string("?") : typeKey(t->args[0])) + "]";
            case TypeKind::RwLock:
                return "W[" +
                       (t->args.empty() ? std::string("?") : typeKey(t->args[0])) + "]";
            case TypeKind::RwReadGuard:
                return "R[" +
                       (t->args.empty() ? std::string("?") : typeKey(t->args[0])) + "]";
            case TypeKind::RwWriteGuard:
                return "Y[" +
                       (t->args.empty() ? std::string("?") : typeKey(t->args[0])) + "]";
            case TypeKind::Condvar: return "V";
            case TypeKind::Once: return "O";
            case TypeKind::Pointer:
                return std::string("P") + (t->isMut ? "m" : "c") +
                       (t->args.empty() ? std::string("z") : typeKey(t->args[0])) + "Z";
            case TypeKind::Atomic:
                switch (t->atomic_kind) {
                    case AtomicKind::Bool: return "Tb";
                    case AtomicKind::U8: return "Te";
                    case AtomicKind::U16: return "Th";
                    case AtomicKind::U32: return "Tw";
                    case AtomicKind::U64: return "Td";
                    case AtomicKind::Usize: return "Tz";
                }
                return "Tz";
            case TypeKind::Ordering: return "Q";
            case TypeKind::Struct: {
                std::string k = "S" +
                                std::to_string(reinterpret_cast<uintptr_t>(t->sdef)) + "<";
                for (auto& a : t->args) k += typeKey(a) + ",";
                for (auto& c : t->const_args) k += "c" + constValToString(c) + ",";
                return k + ">";
            }
            case TypeKind::Enum: {
                std::string k = "E" +
                                std::to_string(reinterpret_cast<uintptr_t>(t->edef)) + "<";
                for (auto& a : t->args) k += typeKey(a) + ",";
                return k + ">";
            }
            case TypeKind::Function: {
                std::string k = "F(";
                for (auto& a : t->args) k += typeKey(a) + ",";
                k += ")->" + typeKey(t->ret);
                return k;
            }
            default:
                return "x" + std::to_string(static_cast<int>(t->kind));
        }
    }

    std::string ensureCloneHelper(const TypePtr& tIn) {
        TypePtr t = concrete(tIn);
        if (!t || !needsClone(t)) return "";
        if (t->kind == TypeKind::Dyn) ensureDynHelpers();
        std::string key = typeKey(t);
        auto it = cloneLabels_.find(key);
        if (it != cloneLabels_.end()) return it->second;
        std::string label = "h_clone_T" + std::to_string(nextHelperId_++);
        cloneLabels_[key] = label;
        cloneQueue_.emplace_back(label, t);
        return label;
    }

    std::string ensureEqHelper(const TypePtr& tIn) {
        TypePtr t = concrete(tIn);
        if (!t) return "";
        if (t->kind == TypeKind::Dyn) ensureDynHelpers();
        std::string key = typeKey(t);
        auto it = eqLabels_.find(key);
        if (it != eqLabels_.end()) return it->second;
        std::string label = "h_eq_T" + std::to_string(nextHelperId_++);
        eqLabels_[key] = label;
        eqQueue_.emplace_back(label, t);
        return label;
    }

    std::string ensureStrHelper(const TypePtr& tIn) {
        TypePtr t = concrete(tIn);
        if (!t) return "";
        if (t->kind == TypeKind::Dyn) ensureDynHelpers();
        std::string key = typeKey(t);
        auto it = strLabels_.find(key);
        if (it != strLabels_.end()) return it->second;
        std::string label = "h_str_T" + std::to_string(nextHelperId_++);
        strLabels_[key] = label;
        strQueue_.emplace_back(label, t);
        return label;
    }

    std::string ensureCmpHelper(const TypePtr& tIn) {
        TypePtr t = concrete(tIn);
        if (!t) return "";
        std::string key = typeKey(t);
        auto it = cmpLabels_.find(key);
        if (it != cmpLabels_.end()) return it->second;
        std::string label = "h_cmp_T" + std::to_string(nextHelperId_++);
        cmpLabels_[key] = label;
        cmpQueue_.emplace_back(label, t);
        return label;
    }

    // Replace the aggregate value currently in RAX with a deep copy.
    void maybeCloneValue(const TypePtr& tIn) {
        TypePtr t = concrete(tIn);
        if (!t || !needsClone(t)) return;
        std::string label = ensureCloneHelper(t);
        a_.mov(RDI, RAX);
        a_.call(label);
    }

    // ------------------------------------------------------------------
    // `dyn Trait` trait object support (mirrors ARM64 native_codegen.cpp)
    // ------------------------------------------------------------------
    //
    // Representation (heap cells from h_rt_alloc, never freed):
    //   object: [0] = vtable pointer, [8] = payload (the normal 8-byte value
    //               representation of the concrete type; Float stored as bits)
    //   vtable: [0] = type id (unique per concrete payload type)
    //           [1] = clone thunk   (RDI = payload bits -> RAX = cloned bits)
    //           [2] = eq thunk      (RDI = a, RSI = b -> RAX = 0/1; 0 = none)
    //           [3] = str thunk     (RDI = payload bits -> RAX = String; 0 = none)
    //           [4 + i] = method i: own trait methods first, then supertraits
    // A vtable is built whenever a concrete value is coerced into a trait
    // object. Forwarding thunks are used only when the concrete receiver is
    // Float, whose method ABI passes `self` in XMM0 instead of an integer
    // register. The object cell is cloned by h_dyn_clone, which calls the
    // clone thunk to deep-clone the payload.
    // ------------------------------------------------------------------

    void ensureDynHelpers() {
        dynHelpersScheduled_ = true;
    }

    bool isDynPrintable(const TypePtr& tIn) const {
        std::unordered_set<std::string> active;
        std::function<bool(const TypePtr&, int)> check = [&](const TypePtr& tRaw,
                                                              int d) -> bool {
            if (d > 256) return false;
            TypePtr t = concrete(tRaw);
            if (!t) return false;
            switch (t->kind) {
                case TypeKind::Int:
                case TypeKind::Float:
                case TypeKind::Bool:
                case TypeKind::String:
                case TypeKind::Unit:
                case TypeKind::Json:
                case TypeKind::Dyn:
                    return true;
                case TypeKind::Function:
                    // Function values render as <unprintable> inside
                    // aggregates; a top-level function cannot implement a
                    // trait anyway.
                    return true;
                case TypeKind::Array:
                    return !t->args.empty() && check(t->args[0], d + 1);
                case TypeKind::Box:
                    return !t->args.empty() && check(t->args[0], d + 1);
                case TypeKind::Map:
                    return t->args.size() == 2 && check(t->args[0], d + 1) &&
                           check(t->args[1], d + 1);
                case TypeKind::Set:
                    return !t->args.empty() && check(t->args[0], d + 1);
                case TypeKind::Struct: {
                    if (!t->sdef) return false;
                    std::string key = typeKey(t);
                    if (active.count(key)) return true;
                    active.insert(key);
                    bool ok = true;
                    for (auto& ft : structFieldTypes(t)) {
                        if (!check(ft, d + 1)) {
                            ok = false;
                            break;
                        }
                    }
                    active.erase(key);
                    return ok;
                }
                case TypeKind::Enum: {
                    if (!t->edef) return false;
                    std::string key = typeKey(t);
                    if (active.count(key)) return true;
                    active.insert(key);
                    bool ok = true;
                    for (size_t v = 0; v < t->edef->variants.size() && ok; ++v) {
                        for (auto& pt : variantPayloadTypes(t, static_cast<int>(v))) {
                            if (!check(pt, d + 1)) {
                                ok = false;
                                break;
                            }
                        }
                    }
                    active.erase(key);
                    return ok;
                }
                default:
                    return false;
            }
        };
        return check(tIn, 0);
    }

    bool isDynComparable(const TypePtr& tIn) const {
        std::unordered_set<std::string> active;
        std::function<bool(const TypePtr&, int)> check = [&](const TypePtr& tRaw,
                                                              int d) -> bool {
            if (d > 256) return false;
            TypePtr t = concrete(tRaw);
            if (!t) return false;
            switch (t->kind) {
                case TypeKind::Int:
                case TypeKind::Float:
                case TypeKind::Bool:
                case TypeKind::String:
                case TypeKind::Unit:
                case TypeKind::Json:
                case TypeKind::Dyn:
                    return true;
                case TypeKind::Pointer:
                    // Raw pointers compare by address.
                    return true;
                case TypeKind::Array:
                case TypeKind::Box:
                    return !t->args.empty() && check(t->args[0], d + 1);
                case TypeKind::Map:
                    return t->args.size() == 2 && check(t->args[0], d + 1) &&
                           check(t->args[1], d + 1);
                case TypeKind::Set:
                    return !t->args.empty() && check(t->args[0], d + 1);
                case TypeKind::Struct: {
                    if (!t->sdef) return false;
                    std::string key = typeKey(t);
                    if (active.count(key)) return true;
                    active.insert(key);
                    bool ok = true;
                    for (auto& ft : structFieldTypes(t)) {
                        if (!check(ft, d + 1)) {
                            ok = false;
                            break;
                        }
                    }
                    active.erase(key);
                    return ok;
                }
                case TypeKind::Enum: {
                    if (!t->edef) return false;
                    std::string key = typeKey(t);
                    if (active.count(key)) return true;
                    active.insert(key);
                    bool ok = true;
                    for (size_t v = 0; v < t->edef->variants.size() && ok; ++v) {
                        for (auto& pt : variantPayloadTypes(t, static_cast<int>(v))) {
                            if (!check(pt, d + 1)) {
                                ok = false;
                                break;
                            }
                        }
                    }
                    active.erase(key);
                    return ok;
                }
                default:
                    return false;
            }
        };
        return check(tIn, 0);
    }

    uint64_t dynTypeIdFor(const TypePtr& tIn) {
        TypePtr t = concrete(tIn);
        std::string key = typeKey(t);
        auto it = dynTypeIds_.find(key);
        if (it != dynTypeIds_.end()) return it->second;
        uint64_t id = nextDynTypeId_++;
        dynTypeIds_[key] = id;
        return id;
    }

    std::string ensureDynMethodThunk(TraitDecl* owner, FnDecl* tm, const TypePtr& fromIn) {
        TypePtr from = concrete(fromIn);
        std::string key = "dynm:" + std::to_string(reinterpret_cast<uintptr_t>(owner)) + ":" +
                          (tm ? tm->name : std::string("?")) + ":" + typeKey(from);
        auto it = dynThunkLabels_.find(key);
        if (it != dynThunkLabels_.end()) return it->second;
        std::string label = ".x64dynm_" + std::to_string(nextHelperId_++);
        dynThunkLabels_[key] = label;
        pushWork([this, owner, tm, from, label]() {
            emitDynMethodThunk(owner, tm, from, label);
        });
        return label;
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

    // Captured variables are read-only views into the closure environment
    // block (R10 at entry, saved in envSlot_).  envIndex is the capture's
    // position in the environment (offset envIndex * 8 from the env pointer).
    void declareEnv(const std::string& name, int envIndex, const TypePtr& t) {
        if (scopes_.empty()) pushScope();
        VarLoc v;
        v.slot = -1;
        v.type = concrete(t);
        v.isEnv = true;
        v.envIndex = envIndex;
        scopes_.back()[name] = v;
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
        } else if (op == "%") {
            // IEEE fmod (exact, bit-level runtime helper).
            a_.movqFromXmm(RDI, XMM1);
            a_.movqFromXmm(RSI, XMM0);
            a_.call("h_rt_fmod");
            a_.movqToXmm(XMM0, RAX);
            return;
        } else {
            unsupported(loc, "Float operator '" + op + "' is not supported by the x64 backend yet");
        }
        a_.movsd(XMM0, XMM1);
    }

    // XMM0 = round-half-away-from-zero(x) (matches ARM64 frinta / round()).
    void emitFloatRound() {
        std::string done = newLabel("fround_done");
        a_.movsd(XMM1, XMM0);
        a_.roundsd(XMM1, XMM1, RoundMode::Trunc);  // t = trunc(x)
        a_.movsd(XMM2, XMM0);
        a_.subsd(XMM2, XMM1);  // f = x - t
        a_.movImm(R11, 0x7FFFFFFFFFFFFFFFULL);
        a_.movqToXmm(XMM3, R11);
        a_.andpd(XMM2, XMM3);  // |f|
        a_.movImm(R11, 0x3FE0000000000000ULL);
        a_.movqToXmm(XMM3, R11);  // 0.5
        a_.ucomisd(XMM2, XMM3);
        a_.jcc(B, done);  // |f| < 0.5 or unordered (NaN)
        a_.movqFromXmm(RAX, XMM0);
        a_.movImm(R8, 0x8000000000000000ULL);
        a_.and_(RAX, R8);
        a_.movImm(R8, 0x3FF0000000000000ULL);
        a_.or_(RAX, R8);
        a_.movqToXmm(XMM3, RAX);  // copysign(1.0, x)
        a_.addsd(XMM1, XMM3);
        a_.bind(done);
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
        if (e->coerce_from) {
            // Expected-type-driven coercion to a trait object: evaluate the
            // operand as its concrete source type, deep-clone a borrowed
            // payload so the trait object owns its value, then box it into a
            // [vtable, payload] cell. A fresh value is cloned too; this is
            // semantically a no-op but keeps ownership rules uniform.
            TypePtr savedType = e->type;
            TypePtr from = concrete(e->coerce_from);
            TypePtr savedFrom = e->coerce_from;
            if (!from) {
                unsupported(e->loc,
                            "internal error: trait-object coercion with an unresolved "
                            "source type");
            }
            e->type = from;
            e->coerce_from = nullptr;
            evalExpr(e);
            e->coerce_from = savedFrom;
            e->type = savedType;
            if (from->kind == TypeKind::Float) {
                a_.movqFromXmm(RAX, XMM0);
            } else if (from->kind == TypeKind::Unit || from->kind == TypeKind::Never) {
                a_.movImm(RAX, 0);
            }
            if (from->kind != TypeKind::Dyn && needsClone(from)) maybeCloneValue(from);
            emitDynBox(from, savedType);
            return;
        }
        evalExprCore(e);
    }

    void evalExprCore(const ExprPtr& e) {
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
            case Expr::Kind::Cast:
                // Supported casts are Int <-> raw pointer, raw pointer <->
                // raw pointer and Int <-> Int. Int and raw pointers both
                // occupy the full 64-bit RAX value, so every allowed cast is
                // bit-preserving (ARM64 parity: the native backend also just
                // evaluates the operand).
                evalExpr(e->a);
                {
                    TypePtr to = concrete(e->type);
                    if (!to || to->kind == TypeKind::Unit || to->kind == TypeKind::Never) {
                        a_.movImm(RAX, 0);
                    }
                }
                return;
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
                evalField(e);
                return;
            case Expr::Kind::MapLit:
                evalMapLit(e);
                return;
            case Expr::Kind::SetLit:
                evalSetLit(e);
                return;
            case Expr::Kind::StructInit:
                evalStructInit(e);
                return;
            case Expr::Kind::Lambda:
                evalLambda(e);
                return;
            case Expr::Kind::Match:
                evalMatch(e);
                return;
            case Expr::Kind::Try:
                evalTry(e);
                return;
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
                if (v->isEnv) {
                    // Captured by value: read the environment slot.
                    if (envSlot_ < 0) {
                        unsupported(e->loc, "internal error: captured variable '" + name +
                                                "' outside a closure");
                    }
                    a_.mov(R8, slotMem(envSlot_));
                    a_.mov(RAX, Mem::at(R8, static_cast<int32_t>(8 * v->envIndex)));
                    if (isFloatType(v->type)) a_.movqToXmm(XMM0, RAX);
                    return;
                }
                if (isFloatType(v->type)) {
                    a_.mov(R11, slotMem(v->slot));
                    a_.movqToXmm(XMM0, R11);
                } else {
                    a_.mov(RAX, slotMem(v->slot));
                }
                return;
            }
            case RefKind::ConstParam: {
                auto cit = const_subst_.find(
                    constParamKey(e->const_param_owner, e->const_param_index));
                if (cit == const_subst_.end()) {
                    unsupported(e->loc,
                                "internal error: unresolved const generic parameter '" + name + "'");
                }
                a_.movImm(RAX, static_cast<uint64_t>(cit->second.value));
                return;
            }
            case RefKind::BuiltinConst: {
                if (e->ref_name.rfind("Ordering::", 0) == 0) {
                    int ov = -1;
                    if (orderingConstantValue(e, &ov)) {
                        a_.movImm(RAX, static_cast<uint64_t>(ov));
                        return;
                    }
                    unsupported(e->loc, "internal error: unknown Ordering constant '" +
                                           e->ref_name + "'");
                }
                double pi = 3.14159265358979323846;
                uint64_t bits = 0;
                std::memcpy(&bits, &pi, 8);
                a_.movImm(R11, bits);
                a_.movqToXmm(XMM0, R11);
                return;
            }
            case RefKind::Const: {
                auto it = sem_.consts.find(name);
                if (it == sem_.consts.end()) {
                    unsupported(e->loc, "internal error: unknown constant '" + name + "'");
                }
                ConstDecl* c = it->second;
                TypePtr ct = concrete(c->resolved_type);
                requireValueType(ct, e->loc, "constant '" + name + "'");
                std::string gname;
                auto git = constGlobals_.find(name);
                if (git == constGlobals_.end()) {
                    gname = "h_const_" + name;
                    a_.addGlobal(gname, 0);
                    constGlobals_[name] = gname;
                } else {
                    gname = git->second;
                }
                // Lazy one-time initialization: the global holds a pointer to
                // an 8-byte heap cell once evaluated (matches ARM64).
                std::string have = newLabel("const_have");
                a_.movSymbol(R8, gname);
                a_.test(R8, R8);
                a_.jcc(NE, have);
                evalExpr(c->value);
                if (ct && ct->kind == TypeKind::Unit) a_.movImm(RAX, 0);
                int tmpSlot = allocSlot();
                storeResult(tmpSlot, ct);
                a_.movImm(RDI, 8);
                a_.call("h_rt_alloc");
                a_.mov(R8, slotMem(tmpSlot));
                a_.mov(Mem::at(RAX, 0), R8);
                a_.movSymbolStore(gname, RAX);
                a_.bind(have);
                a_.movSymbol(R8, gname);
                a_.mov(RAX, Mem::at(R8, 0));
                if (isFloatType(ct)) {
                    a_.movqToXmm(XMM0, RAX);
                }
                return;
            }
            case RefKind::Function:
            {
                // Named function used as a value: wrap its code address in an
                // 8-byte closure block [fn_ptr] (no captures).  Indirect calls
                // pass R10 = block + 8, which the named function ignores.
                auto it = sem_.functions.find(name);
                if (it == sem_.functions.end()) {
                    unsupported(e->loc, "internal error: unknown function '" + name + "'");
                }
                FnDecl* fn = it->second;
                if (fn->is_extern) {
                    unsupported(e->loc, "extern \"C\" function '" + name +
                                            "' as a value is not supported by the x64 backend yet");
                }
                std::vector<TypePtr> targs;
                for (auto& a : e->ref_type_args) targs.push_back(concrete(a));
                if (fn->type_param_count != static_cast<int>(targs.size())) {
                    unsupported(e->loc, "cannot infer type arguments for function '" + name +
                                            "' used as a value");
                }
                if (fn->is_method || fn->is_self_method) {
                    unsupported(e->loc, "method '" + name +
                                            "' used as a value is not supported by the x64 backend yet");
                }
                std::string flabel = ensureFunction(fn, targs);
                a_.movImm(RDI, 8);
                a_.call("h_rt_alloc");
                a_.movAbs(RCX, flabel);
                a_.mov(Mem::at(RAX, 0), RCX);
                return;
            }
            case RefKind::BuiltinFunc:
                unsupported(e->loc, "using function '" + name +
                                        "' as a value (function values/closures) is not supported by the "
                                        "x64 backend yet");
            case RefKind::EnumCtor: {
                TypePtr et = concrete(e->type);
                if (!et || et->kind != TypeKind::Enum || !et->edef) {
                    unsupported(e->loc, "internal error: enum constructor without enum type");
                }
                emitEnumCtor(et->edef, e->ref_variant, et, {}, e->loc);
                return;
            }
            case RefKind::StaticMethod:
                unsupported(e->loc, "static method '" + name +
                                        "' used as a value is not supported by the x64 backend yet");
            case RefKind::None:
                break;
        }
        unsupported(e->loc, "unsupported identifier '" + name + "'");
    }

    void evalUnary(const ExprPtr& e) {
        if (e->op == "*") {
            // Raw pointer dereference: read the pointee value from the
            // address in RAX. Aggregate reads yield the stored handle (a
            // borrowed view; owning positions deep-clone it, exactly like
            // other place reads).
            TypePtr pt = concrete(e->type);
            evalExpr(e->a);
            emitLoadThroughPtr(pt);
            return;
        }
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
        if (lt->kind == TypeKind::Pointer && rt->kind == TypeKind::Pointer) {
            // Raw pointers compare by address. Only `==` / `!=` are accepted
            // by Sema; ordering comparisons are rejected here defensively.
            if (op != "==" && op != "!=") {
                unsupported(e->loc, "ordering comparison on type '" + typeToString(lt) +
                                        "' is not supported by the x64 backend yet");
            }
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
        if ((lt->kind == TypeKind::Struct || lt->kind == TypeKind::Enum ||
             lt->kind == TypeKind::Array || lt->kind == TypeKind::Map ||
             lt->kind == TypeKind::Set ||
             lt->kind == TypeKind::Json || lt->kind == TypeKind::Box ||
             lt->kind == TypeKind::Dyn) &&
            lt->kind == rt->kind) {
            if (op != "==" && op != "!=") {
                unsupported(e->loc, "ordering comparison on type '" + typeToString(lt) +
                                        "' is not supported by the x64 backend yet");
            }
            requireValueType(lt, e->loc, "comparison");
            std::string eq = ensureEqHelper(lt);
            evalExpr(e->a);
            int slot = allocSlot();
            a_.mov(slotMem(slot), RAX);
            evalExpr(e->b);
            a_.mov(RSI, RAX);
            a_.mov(RDI, slotMem(slot));
            a_.call(eq);
            if (op == "!=") {
                a_.test(RAX, RAX);
                a_.setcc(E, RAX);
                a_.movzx8(RAX, RAX);
            }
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
            if (op == "+" || op == "-" || op == "*" || op == "/" || op == "%") {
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

    // Store a value at the address held in addrSlot. `tt` is the target type
    // and `widthBytes` the storage width at that address: 1 for a Bool
    // field/deref (byte store), 0 for a zero-sized Unit place (no store), 8
    // for array element slots and every other H value (Float bit patterns
    // are kept in slots).
    void emitAssignToAddress(const ExprPtr& e, const TypePtr& tt, int addrSlot,
                             int widthBytes) {
        const std::string& op = e->op;
        if (op == "=") {
            evalExpr(e->b);
            maybeCloneValue(tt);
            a_.mov(R8, slotMem(addrSlot));
            if (widthBytes == 0) {
                if (!tt || tt->kind == TypeKind::Unit || tt->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                return;
            }
            if (isFloatType(tt)) {
                a_.movqFromXmm(R11, XMM0);
                if (widthBytes == 1) a_.strb(R11, Mem::at(R8, 0));
                else a_.mov(Mem::at(R8, 0), R11);
            } else {
                if (!tt || tt->kind == TypeKind::Unit || tt->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                if (widthBytes == 1) a_.strb(RAX, Mem::at(R8, 0));
                else a_.mov(Mem::at(R8, 0), RAX);
            }
            return;
        }
        if (op.empty() || op.back() != '=') {
            unsupported(e->loc, "unsupported assignment operator '" + op + "'");
        }
        std::string base = op.substr(0, op.size() - 1);
        int lhsSlot = allocSlot();
        a_.mov(R8, slotMem(addrSlot));
        if (widthBytes == 1) {
            a_.ldrb(R11, Mem::at(R8, 0));
            a_.mov(slotMem(lhsSlot), R11);
        } else if (widthBytes == 0) {
            a_.movImm(R11, 0);
            a_.mov(slotMem(lhsSlot), R11);
        } else {
            a_.mov(R11, Mem::at(R8, 0));
            a_.mov(slotMem(lhsSlot), R11);
        }
        evalExpr(e->b);
        if (isFloatType(tt)) {
            a_.mov(R11, slotMem(lhsSlot));
            a_.movqToXmm(XMM1, R11);
            applyFloatBinary(base, e->loc);
            a_.movqFromXmm(R11, XMM0);
            a_.mov(R8, slotMem(addrSlot));
            if (widthBytes == 1) a_.strb(R11, Mem::at(R8, 0));
            else if (widthBytes > 0) a_.mov(Mem::at(R8, 0), R11);
        } else if (tt && tt->kind == TypeKind::String) {
            if (base != "+") {
                unsupported(e->loc, "String operator '" + base +
                                        "' is not supported by the x64 backend yet");
            }
            a_.mov(RSI, RAX);
            a_.mov(RDI, slotMem(lhsSlot));
            a_.call("h_rt_str_concat");
            a_.mov(R8, slotMem(addrSlot));
            if (widthBytes == 1) a_.strb(RAX, Mem::at(R8, 0));
            else if (widthBytes > 0) a_.mov(Mem::at(R8, 0), RAX);
        } else if (isIntOrBool(tt)) {
            a_.mov(RSI, RAX);
            a_.mov(RDI, slotMem(lhsSlot));
            applyIntBinary(base, e->loc);
            a_.mov(R8, slotMem(addrSlot));
            if (widthBytes == 1) a_.strb(RAX, Mem::at(R8, 0));
            else if (widthBytes > 0) a_.mov(Mem::at(R8, 0), RAX);
        } else {
            unsupported(e->loc, "compound assignment on type '" + typeToString(tt) +
                                    "' is not supported by the x64 backend yet");
        }
    }

    // Compute the address of a mutable place (local variable slot, struct
    // field, array element or `*p`) into RAX. Used by mutating builtin
    // methods such as Array.push on fields/elements.
    void emitLValueAddr(const ExprPtr& target) {
        if (!target) unsupported(SourceLoc{}, "internal error: empty assignment target");
        if (target->kind == Expr::Kind::Ident) {
            std::string name = target->ref_name.empty() ? target->str_value : target->ref_name;
            const VarLoc* v = lookupVar(name);
            if (!v) unsupported(target->loc, "assignment to unknown variable '" + name + "'");
            if (v->isEnv) {
                unsupported(target->loc, "cannot assign to '" + name +
                                             "': it is captured by value in a closure");
            }
            a_.lea(RAX, slotMem(v->slot));
            return;
        }
        if (target->kind == Expr::Kind::Field) {
            TypePtr bt = concrete(target->a ? target->a->type : nullptr);
            if (!bt || bt->kind != TypeKind::Struct || !bt->sdef) {
                unsupported(target->loc,
                            "field assignment is only supported on struct values by the x64 backend yet");
            }
            int idx = -1;
            for (size_t i = 0; i < bt->sdef->fields.size(); ++i) {
                if (bt->sdef->fields[i].name == target->op) {
                    idx = static_cast<int>(i);
                    break;
                }
            }
            if (idx < 0) unsupported(target->loc, "unknown struct field '" + target->op + "'");
            evalExpr(target->a);
            emitAddOffset(RAX, fieldOffsetOf(bt, idx));
            return;
        }
        if (target->kind == Expr::Kind::Unary && target->op == "*") {
            // `*p` as a mutable place: the address is the pointer value.
            evalExpr(target->a);
            return;
        }
        if (target->kind == Expr::Kind::Index) {
            TypePtr bt = concrete(target->a ? target->a->type : nullptr);
            if (!bt || bt->kind != TypeKind::Array) {
                unsupported(target->loc,
                            "indexed assignment is only supported for arrays by the x64 backend yet");
            }
            TypePtr et = concrete(bt->args.empty() ? nullptr : bt->args[0]);
            requireValueType(et, target->loc, "array element");
            evalExpr(target->a);
            int arrSlot = allocSlot();
            a_.mov(slotMem(arrSlot), RAX);
            evalExpr(target->b);
            int idxSlot = allocSlot();
            a_.mov(slotMem(idxSlot), RAX);
            a_.mov(R8, slotMem(arrSlot));
            a_.mov(RCX, slotMem(idxSlot));
            a_.mov(RDX, Mem::at(R8, 0));
            a_.cmp(RCX, RDX);
            std::string ok = newLabel("place_idx_ok");
            a_.jcc(B, ok);
            a_.call("h_rt_panic_oob");
            a_.bind(ok);
            a_.lea(R9, Mem::at(R8, 16));
            a_.lea(RAX, Mem::indexed(R9, RCX, 8, 0));
            return;
        }
        unsupported(target->loc, "this assignment target is not supported by the x64 backend yet");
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
            if (v->isEnv) {
                unsupported(e->loc, "cannot assign to '" + name +
                                        "': it is captured by value in a closure");
            }
            requireValueType(tt, e->loc, "variable '" + name + "'");
            if (op == "=") {
                evalExpr(e->b);
                maybeCloneValue(tt);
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
        if (target->kind == Expr::Kind::Field) {
            TypePtr bt = concrete(target->a ? target->a->type : nullptr);
            if (bt && bt->kind == TypeKind::Never) {
                evalExpr(target->a);
                a_.movImm(RAX, 0);
                return;
            }
            if (!bt || bt->kind != TypeKind::Struct || !bt->sdef) {
                unsupported(e->loc,
                            "field assignment is only supported on struct values by the x64 backend yet");
            }
            int idx = -1;
            for (size_t i = 0; i < bt->sdef->fields.size(); ++i) {
                if (bt->sdef->fields[i].name == target->op) {
                    idx = static_cast<int>(i);
                    break;
                }
            }
            if (idx < 0) unsupported(e->loc, "unknown struct field '" + target->op + "'");
            requireValueType(tt, e->loc, "struct field '" + target->op + "'");
            auto fields = structFieldTypes(bt);
            TypePtr ft = idx < static_cast<int>(fields.size()) ? concrete(fields[idx]) : tt;
            // Evaluate the base (which also resolves nested fields/indices)
            // once, then compute the field address from the repr layout.
            evalExpr(target->a);
            emitAddOffset(RAX, fieldOffsetOf(bt, idx));
            int addrSlot = allocSlot();
            a_.mov(slotMem(addrSlot), RAX);
            emitAssignToAddress(e, tt, addrSlot, pointerValueWidth(ft));
            a_.movImm(RAX, 0);
            return;
        }
        if (target->kind == Expr::Kind::Unary && target->op == "*") {
            // `*p = v`, `*p += v`, ...: the target address is the pointer
            // value; Bool writes one byte and Unit is a no-op.
            requireValueType(tt, e->loc, "pointer target");
            evalExpr(target->a);
            int addrSlot = allocSlot();
            a_.mov(slotMem(addrSlot), RAX);
            emitAssignToAddress(e, tt, addrSlot, pointerValueWidth(tt));
            a_.movImm(RAX, 0);
            return;
        }
        if (target->kind == Expr::Kind::Index) {
            TypePtr bt = concrete(target->a ? target->a->type : nullptr);
            if (bt && bt->kind == TypeKind::Never) {
                evalExpr(target->a);
                a_.movImm(RAX, 0);
                return;
            }
            if (bt && bt->kind == TypeKind::Map) {
                // Map index assignment has set semantics and is not a plain
                // slot store (mirrors ARM64): evaluate the map, then the key,
                // then (for "=") the value or (for compound ops) look up the
                // old value first (panicking "key not found" when absent) and
                // evaluate the right-hand side afterwards.
                if (bt->args.size() < 2) {
                    unsupported(e->loc, "internal error: map type is missing type arguments");
                }
                TypePtr kt = concrete(bt->args[0]);
                TypePtr vt = concrete(bt->args[1]);
                requireValueType(kt, e->loc, "map key");
                requireValueType(vt, e->loc, "map value");
                std::string eq = ensureEqHelper(kt);
                int mapSlot = allocSlot();
                evalExpr(target->a);
                a_.mov(slotMem(mapSlot), RAX);
                int keySlot = allocSlot();
                evalExpr(target->b);
                maybeCloneValue(kt);
                if (isFloatType(kt)) {
                    a_.movqFromXmm(R11, XMM0);
                    a_.mov(slotMem(keySlot), R11);
                } else {
                    if (!kt || kt->kind == TypeKind::Unit || kt->kind == TypeKind::Never) {
                        a_.movImm(RAX, 0);
                    }
                    a_.mov(slotMem(keySlot), RAX);
                }
                int valSlot = allocSlot();
                if (op == "=") {
                    evalExpr(e->b);
                    maybeCloneValue(vt);
                    if (isFloatType(vt)) {
                        a_.movqFromXmm(R11, XMM0);
                        a_.mov(slotMem(valSlot), R11);
                    } else {
                        if (!vt || vt->kind == TypeKind::Unit || vt->kind == TypeKind::Never) {
                            a_.movImm(RAX, 0);
                        }
                        a_.mov(slotMem(valSlot), RAX);
                    }
                } else {
                    if (op.empty() || op.back() != '=') {
                        unsupported(e->loc, "unsupported assignment operator '" + op + "'");
                    }
                    std::string bop = op.substr(0, op.size() - 1);
                    a_.mov(RDI, slotMem(mapSlot));
                    a_.mov(RSI, slotMem(keySlot));
                    a_.movAbs(RDX, eq);
                    a_.call("h_rt_map_get");
                    std::string found = newLabel("mapassign_found");
                    a_.test(RDX, RDX);
                    a_.jcc(NE, found);
                    loadStrChars(RDI, rt_.msgKeyNotFound);
                    a_.call("h_rt_panic");
                    a_.bind(found);
                    int oldSlot = allocSlot();
                    a_.mov(slotMem(oldSlot), RAX);  // raw bits (Float included)
                    evalExpr(e->b);
                    if (isFloatType(vt)) {
                        a_.mov(R11, slotMem(oldSlot));
                        a_.movqToXmm(XMM1, R11);
                        applyFloatBinary(bop, e->loc);
                        a_.movqFromXmm(R11, XMM0);
                        a_.mov(slotMem(valSlot), R11);
                    } else if (vt && vt->kind == TypeKind::String) {
                        if (bop != "+") {
                            unsupported(e->loc, "String operator '" + bop +
                                                    "' is not supported by the x64 backend yet");
                        }
                        a_.mov(RSI, RAX);
                        a_.mov(RDI, slotMem(oldSlot));
                        a_.call("h_rt_str_concat");
                        a_.mov(slotMem(valSlot), RAX);
                    } else if (isIntOrBool(vt)) {
                        a_.mov(RSI, RAX);
                        a_.mov(RDI, slotMem(oldSlot));
                        applyIntBinary(bop, e->loc);
                        a_.mov(slotMem(valSlot), RAX);
                    } else {
                        unsupported(e->loc, "compound assignment on type '" +
                                                typeToString(vt) +
                                                "' is not supported by the x64 backend yet");
                    }
                }
                a_.mov(RDI, slotMem(mapSlot));
                a_.mov(RSI, slotMem(keySlot));
                a_.mov(RDX, slotMem(valSlot));
                a_.movAbs(RCX, eq);
                a_.call("h_rt_map_set");
                a_.movImm(RAX, 0);
                return;
            }
            if (!bt || bt->kind != TypeKind::Array) {
                unsupported(e->loc, "indexed assignment is only supported for arrays by the x64 backend yet");
            }
            TypePtr et = concrete(bt->args.empty() ? nullptr : bt->args[0]);
            requireValueType(et, e->loc, "array element");
            requireValueType(tt, e->loc, "array element");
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
            // Array elements always occupy one full 8-byte slot on x64 (even
            // Bool/Unit elements; arrays are not bit-packed here).
            emitAssignToAddress(e, tt, addrSlot, 8);
            a_.movImm(RAX, 0);
            return;
        }
        unsupported(e->loc, "this assignment target is not supported by the x64 backend yet");
    }

    void evalIndex(const ExprPtr& e) {
        TypePtr bt = concrete(e->a ? e->a->type : nullptr);
        if (!bt) unsupported(e->loc, "internal error: unknown indexed base type");
        if (bt->kind == TypeKind::Never) {
            evalExpr(e->a);
            a_.movImm(RAX, 0);
            return;
        }
        if (bt->kind == TypeKind::String) {
            // ARM64 semantics: byte indexing; the result is a freshly
            // allocated 1-byte String. Negative and >= len indices panic
            // with "string index out of bounds".
            evalExpr(e->a);
            int strSlot = allocSlot();
            a_.mov(slotMem(strSlot), RAX);
            evalExpr(e->b);
            int idxSlot = allocSlot();
            a_.mov(slotMem(idxSlot), RAX);
            a_.mov(R8, slotMem(strSlot));
            a_.mov(RCX, slotMem(idxSlot));
            a_.mov(RDX, Mem::at(R8, -8));  // len
            a_.cmp(RCX, RDX);
            std::string ok = newLabel("stridx_ok");
            a_.jcc(B, ok);  // unsigned idx < len (negatives fail)
            loadStrChars(RDI, rt_.msgStrOob);
            a_.call("h_rt_panic");
            a_.bind(ok);
            a_.mov(R8, slotMem(strSlot));
            a_.mov(RCX, slotMem(idxSlot));
            a_.ldrb(RAX, Mem::indexed(R8, RCX, 1, 0));
            int byteSlot = allocSlot();
            a_.mov(slotMem(byteSlot), RAX);
            a_.movImm(RDI, 9);  // 8-byte length header + 1 byte
            a_.call("h_rt_alloc");
            a_.movImm(R8, 1);
            a_.mov(Mem::at(RAX, 0), R8);
            a_.mov(R9, slotMem(byteSlot));
            a_.strb(R9, Mem::at(RAX, 8));
            a_.addImm(RAX, 8);
            return;
        }
        if (bt->kind == TypeKind::Map) {
            // ARM64 semantics: map lookup; a missing key panics
            // "key not found".  The returned value is a read-only view; H
            // value semantics clone it at the owning positions (let/assign/
            // arguments/return/fields/elements).
            if (bt->args.size() < 2) {
                unsupported(e->loc, "internal error: map type is missing type arguments");
            }
            TypePtr kt = concrete(bt->args[0]);
            TypePtr vt = concrete(bt->args[1]);
            requireValueType(kt, e->loc, "map key");
            requireValueType(vt, e->loc, "map value");
            std::string eq = ensureEqHelper(kt);
            evalExpr(e->a);
            int mapSlot = allocSlot();
            a_.mov(slotMem(mapSlot), RAX);
            evalExpr(e->b);
            int keySlot = allocSlot();
            if (isFloatType(kt)) {
                a_.movqFromXmm(R11, XMM0);
                a_.mov(slotMem(keySlot), R11);
            } else {
                a_.mov(slotMem(keySlot), RAX);
            }
            a_.mov(RDI, slotMem(mapSlot));
            a_.mov(RSI, slotMem(keySlot));
            a_.movAbs(RDX, eq);
            a_.call("h_rt_map_get");
            std::string ok = newLabel("mapidx_ok");
            a_.test(RDX, RDX);
            a_.jcc(NE, ok);
            loadStrChars(RDI, rt_.msgKeyNotFound);
            a_.call("h_rt_panic");
            a_.bind(ok);
            if (isFloatType(vt)) a_.movqToXmm(XMM0, RAX);
            return;
        }
        if (bt->kind != TypeKind::Array) {
            unsupported(e->loc, "indexing is only supported on Array, String, and Map values by the x64 backend yet");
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

    // ------------------------------------------------------------------
    // Structs and enums (value aggregates)
    // ------------------------------------------------------------------

    // Field read: evaluate the struct expression (pointer in RAX), load the
    // field at its repr layout offset / storage width (Bool: byte, Unit: 0,
    // otherwise 8 bytes; Float bits move to XMM0).
    void evalField(const ExprPtr& e) {
        TypePtr bt = concrete(e->a ? e->a->type : nullptr);
        if (bt && bt->kind == TypeKind::Never) {
            evalExpr(e->a);
            a_.movImm(RAX, 0);
            return;
        }
        if (!bt || bt->kind != TypeKind::Struct || !bt->sdef) {
            unsupported(e->loc, "field access is only supported on struct values by the x64 backend yet");
        }
        int idx = -1;
        for (size_t i = 0; i < bt->sdef->fields.size(); ++i) {
            if (bt->sdef->fields[i].name == e->op) {
                idx = static_cast<int>(i);
                break;
            }
        }
        if (idx < 0) unsupported(e->loc, "unknown struct field '" + e->op + "'");
        TypePtr ft = concrete(e->type);
        requireValueType(ft, e->loc, "struct field '" + e->op + "'");
        evalExpr(e->a);
        emitLoadFieldBits(RAX, bt, idx, ft, RAX);
        if (isFloatType(ft)) a_.movqToXmm(XMM0, RAX);
    }

    void evalStructInit(const ExprPtr& e) {
        TypePtr st = concrete(e->type);
        if (!st || st->kind != TypeKind::Struct || !st->sdef) {
            unsupported(e->loc, "internal error: struct literal without struct type");
        }
        StructDecl* sd = st->sdef;
        auto fields = structFieldTypes(st);
        if (fields.size() != sd->fields.size()) {
            unsupported(e->loc, "struct '" + sd->name + "' has unresolved fields");
        }
        StructLayout layout = layoutOfStruct(st);
        if (fields.size() > 0x0FFFFFFFFFFFFFFFULL) {
            unsupported(e->loc, "struct '" + sd->name + "' is too large for the x64 backend");
        }
        // Eagerly validate every field type (even fields whose expression
        // diverges) so unsupported layouts fail at compile time.
        for (size_t i = 0; i < fields.size(); ++i) {
            requireValueType(fields[i], e->loc,
                             "struct field '" + sd->fields[i].name + "' of '" + sd->name + "'");
        }
        int ptrSlot = allocSlot();
        a_.movImm(RDI, static_cast<uint64_t>(layout.size));
        a_.call("h_rt_alloc");
        a_.mov(slotMem(ptrSlot), RAX);
        // Fields are evaluated in literal order; each value is cloned into
        // the freshly allocated struct (value semantics).
        for (auto& f : e->fields) {
            int idx = -1;
            for (size_t i = 0; i < sd->fields.size(); ++i) {
                if (sd->fields[i].name == f.first) {
                    idx = static_cast<int>(i);
                    break;
                }
            }
            if (idx < 0) unsupported(e->loc, "unknown struct field '" + f.first + "'");
            TypePtr ft = fields[static_cast<size_t>(idx)];
            evalExpr(f.second);
            maybeCloneValue(ft);
            a_.mov(R8, slotMem(ptrSlot));
            if (isFloatType(ft)) {
                a_.movqFromXmm(R11, XMM0);
                emitStoreFieldBits(R8, st, idx, ft, R11);
            } else {
                if (!ft || ft->kind == TypeKind::Unit || ft->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                emitStoreFieldBits(R8, st, idx, ft, RAX);
            }
        }
        a_.mov(RAX, slotMem(ptrSlot));
    }

    // Enum layout: [0]=variant index, [8+8*i]=payload slot i; the value is
    // allocated with 8 + 8*nslots bytes where nslots is the maximum payload
    // count over all variants.
    void emitEnumCtor(EnumDecl* edefIn, int vidx, const TypePtr& enumTypeIn,
                      const std::vector<ExprPtr>& args, const SourceLoc& loc) {
        TypePtr et = concrete(enumTypeIn);
        if (!et || et->kind != TypeKind::Enum || !et->edef) {
            unsupported(loc, "internal error: enum constructor without enum type");
        }
        EnumDecl* edef = et->edef;
        (void)edefIn;
        if (vidx < 0 || vidx >= static_cast<int>(edef->variants.size())) {
            unsupported(loc, "internal error: enum variant index out of range");
        }
        auto pts = variantPayloadTypes(et, vidx);
        if (pts.size() != args.size()) {
            unsupported(loc, "enum variant '" + edef->variants[vidx].name + "' expects " +
                                 std::to_string(pts.size()) + " payload value(s), got " +
                                 std::to_string(args.size()));
        }
        for (size_t i = 0; i < pts.size(); ++i) {
            requireValueType(pts[i], loc,
                             "enum payload '" + edef->variants[vidx].name + "' of '" +
                                 edef->name + "'");
        }
        int nslots = enumSlots(et);
        if (nslots < 0) {
            unsupported(loc, "enum '" + edef->name + "' is too large for the x64 backend");
        }
        size_t size = 8 + static_cast<size_t>(nslots) * 8;
        a_.movImm(RDI, size);
        a_.call("h_rt_alloc");
        int ptrSlot = allocSlot();
        a_.mov(slotMem(ptrSlot), RAX);
        a_.movImm(RAX, static_cast<uint64_t>(vidx));
        a_.mov(R8, slotMem(ptrSlot));
        a_.mov(Mem::at(R8, 0), RAX);
        for (size_t i = 0; i < args.size(); ++i) {
            TypePtr pt = pts[i];
            evalExpr(args[i]);
            maybeCloneValue(pt);
            if (isFloatType(pt)) {
                a_.movqFromXmm(R11, XMM0);
                a_.mov(R8, slotMem(ptrSlot));
                a_.mov(Mem::at(R8, static_cast<int32_t>(8 + 8 * i)), R11);
            } else {
                if (!pt || pt->kind == TypeKind::Unit || pt->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                a_.mov(R8, slotMem(ptrSlot));
                a_.mov(Mem::at(R8, static_cast<int32_t>(8 + 8 * i)), RAX);
            }
        }
        a_.mov(RAX, slotMem(ptrSlot));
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
            maybeCloneValue(et);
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

    // Map literal `Map { k: v, ... }`: allocate an empty map and insert each
    // pair with set semantics (duplicate keys keep the first stored key and
    // storage position while the value is replaced, matching ARM64).  Keys
    // and values are evaluated left-to-right, pair by pair, and aggregate
    // values are deep-cloned so the map owns its storage.
    void evalMapLit(const ExprPtr& e) {
        TypePtr mt = concrete(e->type);
        if (!mt || mt->kind != TypeKind::Map || mt->args.size() < 2) {
            unsupported(e->loc, "internal error: map literal is not a Map type");
        }
        TypePtr kt = concrete(mt->args[0]);
        TypePtr vt = concrete(mt->args[1]);
        requireValueType(kt, e->loc, "map key");
        requireValueType(vt, e->loc, "map value");
        std::string eq = ensureEqHelper(kt);
        a_.movImm(RDI, 0);
        a_.call("h_rt_map_new");
        int mapSlot = allocSlot();
        a_.mov(slotMem(mapSlot), RAX);
        int keySlot = allocSlot();
        for (auto& pr : e->pairs) {
            evalExpr(pr.first);
            maybeCloneValue(kt);
            if (isFloatType(kt)) {
                a_.movqFromXmm(R11, XMM0);
                a_.mov(slotMem(keySlot), R11);
            } else {
                if (!kt || kt->kind == TypeKind::Unit || kt->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                a_.mov(slotMem(keySlot), RAX);
            }
            evalExpr(pr.second);
            maybeCloneValue(vt);
            if (isFloatType(vt)) {
                a_.movqFromXmm(RDX, XMM0);
            } else {
                if (!vt || vt->kind == TypeKind::Unit || vt->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                a_.mov(RDX, RAX);
            }
            a_.mov(RDI, slotMem(mapSlot));
            a_.mov(RSI, slotMem(keySlot));
            a_.movAbs(RCX, eq);
            a_.call("h_rt_map_set");
        }
        a_.mov(RAX, slotMem(mapSlot));
    }

    // Set literal `Set { e1, e2, ... }`: allocate an empty Set and insert each
    // value with set semantics (duplicates are ignored, keeping the first
    // stored position). Arguments are evaluated left-to-right and aggregate
    // values are deep-cloned so the set owns its storage.
    void evalSetLit(const ExprPtr& e) {
        TypePtr st = concrete(e->type);
        if (!st || st->kind != TypeKind::Set || st->args.empty()) {
            unsupported(e->loc, "internal error: set literal is not a Set type");
        }
        TypePtr et = concrete(st->args[0]);
        requireValueType(et, e->loc, "Set element");
        std::string eq = ensureEqHelper(et);
        a_.movImm(RDI, 0);
        a_.call("h_rt_set_new");
        int setSlot = allocSlot();
        a_.mov(slotMem(setSlot), RAX);
        int elemSlot = allocSlot();
        for (auto& arg : e->args) {
            evalExpr(arg);
            maybeCloneValue(et);
            if (isFloatType(et)) {
                a_.movqFromXmm(R11, XMM0);
                a_.mov(slotMem(elemSlot), R11);
            } else {
                if (!et || et->kind == TypeKind::Unit || et->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                a_.mov(slotMem(elemSlot), RAX);
            }
            a_.mov(RDI, slotMem(setSlot));
            a_.mov(RSI, slotMem(elemSlot));
            a_.movAbs(RDX, eq);
            a_.call("h_rt_set_insert");
        }
        a_.mov(RAX, slotMem(setSlot));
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
    // Pattern matching
    // ------------------------------------------------------------------

    // Emit the test for pattern `p` against the value in stack slot `valSlot`
    // (of type valTIn). On mismatch jump to `failLabel`; on success append
    // any variable bindings (slot + type) to `bindings`. Enum variant
    // payloads are extracted into fresh frame slots and matched recursively,
    // so nested patterns work without extra heap allocation.
    // True when the pattern (or any nested pattern, including an array rest
    // binding) introduces at least one variable binding. Used by array
    // pattern lowering to decide whether an extracted element must be
    // deep-cloned before matching so bindings observe H value semantics.
    bool patternHasBindings(const PatternPtr& p) const {
        if (!p) return false;
        if (p->kind == Pattern::Kind::Binding) return true;
        if (p->kind == Pattern::Kind::Array && p->rest_has_binding &&
            p->rest_name != "_") {
            return true;
        }
        for (auto& a : p->args) {
            if (patternHasBindings(a)) return true;
        }
        for (auto& f : p->struct_fields) {
            if (patternHasBindings(f.second)) return true;
        }
        return false;
    }

    void emitPatternMatch(const PatternPtr& p, const TypePtr& valTIn, int valSlot,
                          const std::string& failLabel,
                          std::vector<PatternBinding>& bindings) {
        if (!p) return;
        TypePtr vt = concrete(valTIn);
        switch (p->kind) {
            case Pattern::Kind::Wildcard:
                return;
            case Pattern::Kind::Binding: {
                PatternBinding b;
                b.name = p->name;
                b.slot = valSlot;
                b.type = concrete(p->type);
                bindings.push_back(b);
                return;
            }
            case Pattern::Kind::Or: {
                // Alternatives are tried left-to-right; the first matching
                // alternative wins. Sema rejects bindings inside or-patterns,
                // so no per-alternative binding state is merged.
                if (p->args.empty()) return;
                std::string okLabel = newLabel("pat_or_ok");
                for (size_t i = 0; i + 1 < p->args.size(); ++i) {
                    std::string nextAlt = newLabel("pat_or_next");
                    emitPatternMatch(p->args[i], valTIn, valSlot, nextAlt, bindings);
                    a_.jmp(okLabel);
                    a_.bind(nextAlt);
                }
                emitPatternMatch(p->args.back(), valTIn, valSlot, failLabel, bindings);
                a_.bind(okLabel);
                return;
            }
            case Pattern::Kind::IntRange: {
                // Signed comparisons over the 64-bit Int domain: the value must
                // be >= lo (when bounded) and < hi / <= hi (when bounded).
                a_.mov(RAX, slotMem(valSlot));
                if (p->range_has_lo) {
                    a_.movImm(R11, static_cast<uint64_t>(p->range_lo));
                    a_.cmp(RAX, R11);
                    a_.jcc(L, failLabel);
                }
                if (p->range_has_hi) {
                    a_.movImm(R11, static_cast<uint64_t>(p->range_hi));
                    a_.cmp(RAX, R11);
                    a_.jcc(p->range_inclusive ? G : GE, failLabel);
                }
                return;
            }
            case Pattern::Kind::Struct: {
                TypePtr st = concrete(p->type);
                if (!st || st->kind != TypeKind::Struct || !st->sdef) {
                    unsupported(p->loc, "internal error: struct pattern without struct type");
                }
                auto fields = structFieldTypes(st);
                if (p->args.size() != fields.size()) {
                    unsupported(p->loc,
                                "internal error: struct pattern field count mismatch");
                }
                // The scrutinee slot holds a pointer to the struct value; field
                // i lives at its layout offset with its storage width.
                // Extract the field into a fresh frame slot (raw 64-bit bits,
                // same representation as enum payloads) and match the nested
                // pattern against it.
                for (size_t i = 0; i < p->args.size(); ++i) {
                    int subSlot = allocSlot();
                    a_.mov(R8, slotMem(valSlot));
                    emitLoadFieldBits(R8, st, static_cast<int>(i), fields[i], RAX);
                    a_.mov(slotMem(subSlot), RAX);
                    emitPatternMatch(p->args[i], fields[i], subSlot, failLabel, bindings);
                }
                return;
            }
            case Pattern::Kind::IntLit: {
                a_.mov(RAX, slotMem(valSlot));
                a_.movImm(R11, static_cast<uint64_t>(p->int_value));
                a_.cmp(RAX, R11);
                a_.jcc(NE, failLabel);
                return;
            }
            case Pattern::Kind::BoolLit: {
                a_.mov(RAX, slotMem(valSlot));
                a_.cmpImm(RAX, p->bool_value ? 1 : 0);
                a_.jcc(NE, failLabel);
                return;
            }
            case Pattern::Kind::StringLit: {
                a_.mov(RDI, slotMem(valSlot));
                loadStrValue(RSI, p->str_value);
                a_.call("h_rt_str_eq");
                a_.test(RAX, RAX);
                a_.jcc(E, failLabel);
                return;
            }
            case Pattern::Kind::EnumVariant: {
                TypePtr et = concrete(p->type);
                if (!et || et->kind != TypeKind::Enum || !et->edef) {
                    unsupported(p->loc, "internal error: enum pattern without enum type");
                }
                int vidx = p->variant_index;
                if (vidx < 0 || vidx >= static_cast<int>(et->edef->variants.size())) {
                    unsupported(p->loc, "internal error: invalid enum variant pattern");
                }
                auto pts = variantPayloadTypes(et, vidx);
                if (p->args.size() != pts.size()) {
                    unsupported(p->loc, "internal error: enum pattern payload count mismatch");
                }
                a_.mov(RAX, slotMem(valSlot));
                a_.mov(RAX, Mem::at(RAX, 0));
                a_.cmpImm(RAX, vidx);
                a_.jcc(NE, failLabel);
                for (size_t i = 0; i < p->args.size(); ++i) {
                    int subSlot = allocSlot();
                    a_.mov(R8, slotMem(valSlot));
                    a_.mov(RAX, Mem::at(R8, static_cast<int32_t>(8 + 8 * i)));
                    a_.mov(slotMem(subSlot), RAX);
                    emitPatternMatch(p->args[i], pts[i], subSlot, failLabel, bindings);
                }
                return;
            }
            case Pattern::Kind::Array: {
                // Array layout: [0] = len, [8] = cap, [16..] = 8-byte element
                // slots (x64 arrays store every element, including Bool, in a
                // uniform 8-byte slot). A fixed-length pattern checks len == n;
                // a rest pattern checks len >= prefix + suffix. Element
                // patterns are matched recursively; extracted elements are
                // deep-cloned before matching whenever the sub-pattern binds a
                // variable so bindings never alias the scrutinee.
                TypePtr at = concrete(p->type);
                if (!at || at->kind != TypeKind::Array || at->args.empty()) {
                    unsupported(p->loc, "internal error: array pattern without an Array type");
                }
                TypePtr elemT = concrete(at->args[0]);
                if (!elemT) {
                    unsupported(p->loc, "internal error: array pattern element type unknown");
                }
                const int total = static_cast<int>(p->args.size());
                int restPos = p->has_rest ? p->rest_pos : -1;
                const int prefix = p->has_rest ? restPos : total;
                const int suffix = p->has_rest ? total - restPos : 0;
                if (p->has_rest && (restPos < 0 || restPos > total)) {
                    unsupported(p->loc, "internal error: invalid array pattern rest position");
                }
                if (p->has_rest) {
                    if (prefix + suffix > 0) {
                        a_.mov(R8, slotMem(valSlot));
                        a_.mov(R9, Mem::at(R8, 0));  // len
                        a_.movImm(R11, static_cast<uint64_t>(prefix + suffix));
                        a_.cmp(R9, R11);
                        a_.jcc(B, failLabel);
                    }
                } else {
                    a_.mov(R8, slotMem(valSlot));
                    a_.mov(R9, Mem::at(R8, 0));  // len
                    a_.movImm(R11, static_cast<uint64_t>(total));
                    a_.cmp(R9, R11);
                    a_.jcc(NE, failLabel);
                }
                std::string elemClone = needsClone(elemT) ? ensureCloneHelper(elemT) : "";
                auto matchElemAt = [&](const PatternPtr& sub, int idxReg) {
                    int subSlot = allocSlot();
                    a_.mov(R8, slotMem(valSlot));
                    a_.mov(RAX, Mem::indexed(R8, idxReg, 8, 16));
                    if (!elemClone.empty() && patternHasBindings(sub)) {
                        a_.mov(RDI, RAX);
                        a_.call(elemClone);
                    }
                    a_.mov(slotMem(subSlot), RAX);
                    emitPatternMatch(sub, elemT, subSlot, failLabel, bindings);
                };
                // Prefix elements at fixed indices 0 .. prefix-1.
                for (int i = 0; i < prefix; ++i) {
                    a_.movImm(R10, static_cast<uint64_t>(i));
                    matchElemAt(p->args[static_cast<size_t>(i)], R10);
                }
                // Suffix elements at indices len-suffix .. len-1.
                for (int j = 0; j < suffix; ++j) {
                    a_.mov(R8, slotMem(valSlot));
                    a_.mov(R9, Mem::at(R8, 0));  // len
                    a_.movImm(R11, static_cast<uint64_t>(suffix - j));
                    a_.sub(R9, R11);
                    a_.mov(R10, R9);
                    matchElemAt(p->args[static_cast<size_t>(prefix + j)], R10);
                }
                // Optional rest binding: snapshot of the middle slice as a
                // fresh Array with deep-cloned elements.
                if (p->has_rest && p->rest_has_binding && !p->rest_name.empty() &&
                    p->rest_name != "_") {
                    int restSlot = allocSlot();
                    if (prefix == 0 && suffix == 0) {
                        a_.mov(RDI, slotMem(valSlot));
                        std::string cl = ensureCloneHelper(at);
                        a_.call(cl);
                        a_.mov(slotMem(restSlot), RAX);
                    } else {
                        int nSlot = allocSlot();
                        a_.mov(R8, slotMem(valSlot));
                        a_.mov(R9, Mem::at(R8, 0));  // len
                        a_.movImm(R11, static_cast<uint64_t>(prefix + suffix));
                        a_.sub(R9, R11);
                        a_.mov(slotMem(nSlot), R9);
                        a_.mov(RDI, slotMem(nSlot));
                        a_.call("h_rt_arr_new");  // allocates capacity n, len 0
                        a_.mov(slotMem(restSlot), RAX);
                        a_.mov(R8, slotMem(restSlot));
                        a_.mov(R9, slotMem(nSlot));
                        a_.mov(Mem::at(R8, 0), R9);  // len = n
                        int iSlot = allocSlot();
                        a_.movImm(RAX, 0);
                        a_.mov(slotMem(iSlot), RAX);
                        std::string loop = newLabel("pat_rest_loop");
                        std::string done = newLabel("pat_rest_done");
                        a_.bind(loop);
                        a_.mov(R9, slotMem(iSlot));
                        a_.mov(R10, slotMem(nSlot));
                        a_.cmp(R9, R10);
                        a_.jcc(AE, done);
                        a_.mov(R8, slotMem(valSlot));
                        a_.mov(R10, slotMem(iSlot));
                        if (prefix > 0) a_.addImm(R10, prefix);
                        a_.mov(RAX, Mem::indexed(R8, R10, 8, 16));
                        if (!elemClone.empty()) {
                            a_.mov(RDI, RAX);
                            a_.call(elemClone);
                        }
                        a_.mov(R8, slotMem(restSlot));
                        a_.mov(R10, slotMem(iSlot));
                        a_.mov(Mem::indexed(R8, R10, 8, 16), RAX);
                        a_.mov(R9, slotMem(iSlot));
                        a_.addImm(R9, 1);
                        a_.mov(slotMem(iSlot), R9);
                        a_.jmp(loop);
                        a_.bind(done);
                    }
                    PatternBinding b;
                    b.name = p->rest_name;
                    b.slot = restSlot;
                    b.type = at;
                    bindings.push_back(b);
                }
                return;
            }
        }
        unsupported(p->loc, "this pattern kind is not supported by the x64 backend yet");
    }

    void evalMatch(const ExprPtr& e) {
        TypePtr st = concrete(e->a ? e->a->type : nullptr);
        if (!st) unsupported(e->loc, "internal error: match without scrutinee type");
        if (st->kind == TypeKind::Never) {
            evalExpr(e->a);
            a_.movImm(RAX, 0);
            return;
        }
        requireValueType(st, e->loc, "match scrutinee");
        int scrutSlot = allocSlot();
        evalExpr(e->a);
        storeResult(scrutSlot, st);
        TypePtr rt = concrete(e->type);
        std::string endLabel = newLabel("match_end");
        for (auto& arm : e->arms) {
            std::string nextArm = newLabel("match_next");
            std::vector<PatternBinding> bindings;
            emitPatternMatch(arm.pattern, st, scrutSlot, nextArm, bindings);
            pushScope();
            for (auto& b : bindings) {
                declareLocal(b.name, b.slot, b.type);
            }
            if (arm.guard) {
                // Pattern matched: evaluate the guard once in the arm's
                // binding scope; a false guard falls through to the next arm.
                evalExpr(arm.guard);
                a_.test(RAX, RAX);
                a_.jcc(E, nextArm);
            }
            if (arm.body) {
                evalExpr(arm.body);
            } else {
                a_.movImm(RAX, 0);
            }
            popScope();
            a_.jmp(endLabel);
            a_.bind(nextArm);
        }
        // Sema proves exhaustiveness for the supported pattern language; this
        // runtime trap keeps an unmatched value from falling through if that
        // guarantee is ever weakened (e.g. by guards/or-patterns).
        loadStrChars(RDI, rt_.msgNonExhaustive);
        a_.call("h_rt_panic");
        a_.bind(endLabel);
        if (!rt || rt->kind == TypeKind::Unit || rt->kind == TypeKind::Never) {
            a_.movImm(RAX, 0);
        }
    }

    // `expr?`: `Some(v)`/`Ok(v)` yield the cloned payload; `None`/`Err(e)`
    // clone the failure value and jump to the enclosing function's return
    // label. Sema has already verified the enclosing return type.
    void evalTry(const ExprPtr& e) {
        TypePtr ot = concrete(e->a ? e->a->type : nullptr);
        if (ot && ot->kind == TypeKind::Never) {
            evalExpr(e->a);
            a_.movImm(RAX, 0);
            return;
        }
        if (!ot || ot->kind != TypeKind::Enum || !ot->edef ||
            (ot->edef != sem_.option_def && ot->edef != sem_.result_def)) {
            unsupported(e->loc, "'?' is only supported for Option and Result by the x64 backend");
        }
        requireValueType(ot, e->loc, "'?' operand");
        bool isOption = (ot->edef == sem_.option_def);
        TypePtr rt = concrete(retType_);
        if (!rt || rt->kind != TypeKind::Enum || !rt->edef ||
            (isOption ? rt->edef != sem_.option_def : rt->edef != sem_.result_def)) {
            unsupported(e->loc,
                        "'?' requires the enclosing function to return Option/Result in the x64 "
                        "backend");
        }
        if (retLabel_.empty()) {
            unsupported(e->loc, "'?' is only supported inside a function by the x64 backend");
        }
        TypePtr payloadT = concrete(e->type);
        evalExpr(e->a);
        int ptrSlot = allocSlot();
        a_.mov(slotMem(ptrSlot), RAX);
        std::string ok = newLabel("try_ok");
        a_.mov(R8, slotMem(ptrSlot));
        a_.mov(RAX, Mem::at(R8, 0));
        a_.test(RAX, RAX);
        a_.jcc(E, ok);
        // None / Err: clone the failure value (its layout matches the
        // enclosing Option/Result return value) and return it early.
        a_.mov(RDI, slotMem(ptrSlot));
        if (needsClone(ot)) {
            std::string cl = ensureCloneHelper(ot);
            a_.call(cl);
        } else {
            a_.mov(RAX, RDI);
        }
        a_.jmp(retLabel_);
        a_.bind(ok);
        a_.mov(R8, slotMem(ptrSlot));
        a_.mov(RAX, Mem::at(R8, 8));
        if (payloadT && needsClone(payloadT)) {
            std::string cl = ensureCloneHelper(payloadT);
            a_.mov(RDI, RAX);
            a_.call(cl);
        }
        if (isFloatType(payloadT)) a_.movqToXmm(XMM0, RAX);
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
            requireValueType(pt, loc, "argument");
            evalExpr(args[i]);
            int32_t off = static_cast<int32_t>(16 * (n - 1 - i));
            if (pt && pt->kind == TypeKind::Float) {
                a_.movqFromXmm(R11, XMM0);
                a_.mov(Mem::at(RSP, off), R11);
            } else {
                // H value semantics are enforced at the ownership boundaries
                // where a borrowed value could escape or be stored: `let`/
                // assignment, return, aggregate literals, closure captures
                // and mutating updates all deep-clone.  A call argument is
                // only read by the callee (parameters are immutable), so the
                // callee can share the pointer; cloning every aggregate
                // argument made recursive helpers over arrays O(n^2) in time
                // and memory (e.g. a 70k array passed down a recursion).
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

    // True when any argument expression has type Never (it diverges).
    bool anyArgNever(const std::vector<ExprPtr>& args) const {
        for (auto& a : args) {
            TypePtr t = concrete(a ? a->type : nullptr);
            if (t && t->kind == TypeKind::Never) return true;
        }
        return false;
    }

    // Call an instance method: the receiver is argument 0 (the method's
    // `self` parameter) and the explicit arguments follow in declaration
    // order. Evaluation order and staging follow the unified x64 ABI:
    // receiver first, then arguments left-to-right; aggregate arguments are
    // shared without a clone (parameters and self are immutable; ownership
    // clones happen where a value is stored/returned, see emitCallTo), then
    // the staged slots are loaded into RDI..R9 / XMM0..XMM7 and the method
    // label is called. `paramTypes` includes self at index 0.
    void emitCallWithReceiver(const std::string& label, const std::vector<TypePtr>& paramTypes,
                              const ExprPtr& recv, const std::vector<ExprPtr>& args,
                              const SourceLoc& loc) {
        if (paramTypes.empty() || args.size() + 1 != paramTypes.size()) {
            unsupported(recv ? recv->loc : loc,
                        "internal error: method call argument mismatch");
        }
        size_t n = paramTypes.size();
        if (n > 0x00FFFFFFu) unsupported(loc, "too many arguments for the x64 backend");
        std::vector<int> argSlots;
        argSlots.reserve(n);
        TypePtr selfT = concrete(paramTypes[0]);
        requireValueType(selfT, recv ? recv->loc : loc, "method receiver");
        int recvSlot = allocSlot();
        evalExpr(recv);
        if (!selfT || selfT->kind == TypeKind::Unit || selfT->kind == TypeKind::Never) {
            a_.movImm(RAX, 0);
        }
        storeResult(recvSlot, selfT);
        argSlots.push_back(recvSlot);
        for (size_t i = 0; i < args.size(); ++i) {
            TypePtr pt = concrete(paramTypes[i + 1]);
            requireValueType(pt, args[i] ? args[i]->loc : loc, "argument");
            int slot = allocSlot();
            evalExpr(args[i]);
            if (!pt || pt->kind == TypeKind::Unit || pt->kind == TypeKind::Never) {
                a_.movImm(RAX, 0);
            }
            storeResult(slot, pt);
            argSlots.push_back(slot);
        }
        int32_t stageBytes = static_cast<int32_t>(16 * n);
        a_.subImm(RSP, stageBytes);
        for (size_t i = 0; i < n; ++i) {
            int32_t off = static_cast<int32_t>(16 * (n - 1 - i));
            a_.mov(RAX, slotMem(argSlots[i]));
            a_.mov(Mem::at(RSP, off), RAX);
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
        a_.addImm(RSP, stageBytes);
    }

    // Emit a call through the closure pointer stored in frame slot clSlot.
    // paramTypes[i] corresponds to argSlots[i] (raw 8-byte frame slots, Float
    // bit patterns included).  Follows the x64 ABI: arguments are staged in
    // 16-byte slots at [RSP + 16*(n-1-i)] and the first 6 integer / 8 Float
    // arguments are loaded into registers; the closure environment pointer
    // (closure + 8) is passed in R10 and the code pointer is called via RAX.
    void emitClosureCallWithArgSlots(int clSlot, const std::vector<TypePtr>& paramTypes,
                                     const std::vector<int>& argSlots, const SourceLoc& loc) {
        if (paramTypes.size() != argSlots.size()) {
            unsupported(loc, "argument count mismatch");
        }
        size_t n = paramTypes.size();
        if (n > 0x00FFFFFFu) unsupported(loc, "too many arguments for the x64 backend");
        int32_t stageBytes = static_cast<int32_t>(16 * n);
        if (n > 0) a_.subImm(RSP, stageBytes);
        for (size_t i = 0; i < n; ++i) {
            TypePtr pt = concrete(paramTypes[i]);
            requireValueType(pt, loc, "closure argument");
            a_.mov(RAX, slotMem(argSlots[i]));
            // Parameters are read-only; escapes clone at their store/return
            // boundary (see emitCallTo for why argument clones are omitted).
            if (!pt || pt->kind == TypeKind::Unit || pt->kind == TypeKind::Never) {
                a_.movImm(RAX, 0);
            }
            int32_t off = static_cast<int32_t>(16 * (n - 1 - i));
            a_.mov(Mem::at(RSP, off), RAX);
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
                if (xi < kIntArgRegCount) a_.mov(kIntArgRegs[xi], Mem::at(RSP, off));
                ++xi;
            }
        }
        a_.mov(R11, slotMem(clSlot));
        a_.mov(RAX, Mem::at(R11, 0));  // fn_ptr
        a_.lea(R10, Mem::at(R11, 8));  // env_ptr = closure + 8
        a_.callReg(RAX);
        if (n > 0) a_.addImm(RSP, stageBytes);
    }

    // Call a closure/function value expression.  The callee is evaluated
    // first, then the arguments left-to-right; each argument is evaluated
    // once into a frame slot and shared without a clone (mirroring direct
    // calls; see emitCallTo).
    void evalClosureCall(const ExprPtr& callee, const std::vector<ExprPtr>& args,
                         const TypePtr& fnType, const SourceLoc& loc) {
        TypePtr ft = concrete(fnType);
        if (!ft || ft->kind != TypeKind::Function) {
            unsupported(loc, "call target is not a function value");
        }
        if (anyArgNever(args)) {
            if (callee && callee->kind != Expr::Kind::Ident) evalExpr(callee);
            for (auto& a : args) evalExpr(a);
            a_.movImm(RAX, 0);
            return;
        }
        if (ft->args.size() != args.size()) {
            unsupported(loc, "argument count mismatch");
        }
        int clSlot = allocSlot();
        evalExpr(callee);
        a_.mov(slotMem(clSlot), RAX);
        std::vector<int> argSlots;
        argSlots.reserve(args.size());
        for (size_t i = 0; i < args.size(); ++i) {
            TypePtr pt = concrete(ft->args[i]);
            requireValueType(pt, args[i] ? args[i]->loc : loc, "argument");
            evalExpr(args[i]);
            int s = allocSlot();
            storeResult(s, pt);
            argSlots.push_back(s);
        }
        emitClosureCallWithArgSlots(clSlot, ft->args, argSlots, loc);
        TypePtr rt = concrete(ft->ret);
        if (!rt || rt->kind == TypeKind::Unit || rt->kind == TypeKind::Never) {
            a_.movImm(RAX, 0);
        }
    }

    // Build a closure value for a lambda expression: allocate
    // [fn_ptr, capture_0, ..., capture_{k-1}], deep-cloning aggregate
    // captures (captures are read-only by value), and queue the body for
    // emission after the enclosing function.
    void evalLambda(const ExprPtr& e) {
        TypePtr fnT = concrete(e->type);
        if (!fnT || fnT->kind != TypeKind::Function) {
            unsupported(e->loc, "internal error: lambda without function type");
        }
        TypePtr retT = concrete(e->lambda_ret_type);
        std::vector<TypePtr> ptypes;
        for (auto& pt : e->lambda_param_types) ptypes.push_back(concrete(pt));
        if (ptypes.size() != e->lambda_params.size()) {
            unsupported(e->loc, "internal error: lambda parameter count mismatch");
        }
        requireValueType(retT, e->loc, "lambda return type");
        for (size_t i = 0; i < ptypes.size(); ++i) {
            requireValueType(ptypes[i], e->lambda_params[i].loc, "lambda parameter");
        }
        std::vector<std::string> capNames;
        std::vector<TypePtr> capTypes;
        std::vector<const VarLoc*> capLocs;
        for (const std::string& nm : e->lambda_captures) {
            const VarLoc* v = lookupVar(nm);
            if (!v) continue;  // own parameter/local of this lambda or nested-only binding
            capNames.push_back(nm);
            capTypes.push_back(concrete(v->type));
            capLocs.push_back(v);
        }
        size_t ncap = capNames.size();
        if (ncap > 0x0FFFFFFFFFFFFFFFULL) {
            unsupported(e->loc, "lambda captures too many variables for the x64 backend");
        }
        a_.movImm(RDI, static_cast<uint64_t>(8 + 8 * ncap));
        a_.call("h_rt_alloc");
        int clSlot = allocSlot();
        a_.mov(slotMem(clSlot), RAX);
        std::string lbl = newLabel("lambda");
        a_.mov(R11, slotMem(clSlot));
        a_.movAbs(RCX, lbl);
        a_.mov(Mem::at(R11, 0), RCX);  // fn_ptr
        for (size_t i = 0; i < ncap; ++i) {
            const VarLoc* v = capLocs[i];
            TypePtr ct = capTypes[i];
            if (v->isEnv) {
                if (envSlot_ < 0) {
                    unsupported(e->loc, "internal error: nested capture outside a closure");
                }
                a_.mov(R8, slotMem(envSlot_));
                a_.mov(RAX, Mem::at(R8, static_cast<int32_t>(8 * v->envIndex)));
            } else {
                a_.mov(RAX, slotMem(v->slot));
            }
            // Capture by value: aggregates are deep-cloned at creation time.
            maybeCloneValue(ct);
            a_.mov(R11, slotMem(clSlot));
            a_.mov(Mem::at(R11, static_cast<int32_t>(8 + 8 * i)), RAX);
        }
        a_.mov(RAX, slotMem(clSlot));
        LambdaTask task;
        task.lambda = e;
        task.label = lbl;
        task.capNames = std::move(capNames);
        task.capTypes = std::move(capTypes);
        task.paramTypes = std::move(ptypes);
        task.retType = retT;
        task.subst = subst_;
        task.constSubst = const_subst_;
        // The body is emitted later as an independent work item; it must see
        // the enclosing generic instantiation's substitution.
        pushWork([this, task = std::move(task)]() { emitLambdaBody(task); });
    }

    // ------------------------------------------------------------------
    // extern "C" (FFI) calls: System V AMD64 ABI
    // ------------------------------------------------------------------

    std::optional<CAbiRet> lookupEffectiveCAbi(const std::string& symbol) const {
        auto oit = ffiAbiOverrides_.find(symbol);
        if (oit != ffiAbiOverrides_.end()) return oit->second;
        auto pit = ffiProtos_.find(symbol);
        if (pit != ffiProtos_.end()) {
            if (auto inferred = inferAbiFromCProto(pit->second.ret)) return inferred;
        }
        return lookupBuiltinCAbi(symbol);
    }

    // Resolve the C-side return metadata for one extern declaration and
    // register its PLT import.  Mirrors NativeCodegen::ensureFfiImport
    // (priority: --ffi-abi override > parsed prototype > built-in table >
    // H-declared default) with the same diagnostics.
    FfiImport& ensureFfiImport(FnDecl* fn) {
        // #[link_name = "symbol"] maps the H name to the imported C symbol;
        // prototypes, ABI metadata tables/overrides and the ELF import all key
        // on that C symbol.
        const std::string symbol = fn->ffiSymbol();
        auto it = ffiImportIndex_.find(symbol);
        if (it != ffiImportIndex_.end()) return ffiImports_[it->second];

        TypePtr rt = pruneType(fn->resolved_ret);
        if (!rt) {
            unsupported(fn->loc, "internal error: extern function '" + fn->name + "' has no return type");
        }
        if (rt->kind != TypeKind::Int && rt->kind != TypeKind::Float && rt->kind != TypeKind::Bool &&
            rt->kind != TypeKind::String && rt->kind != TypeKind::Unit) {
            unsupported(fn->loc, "type '" + typeToString(rt) +
                                     "' is not supported as an extern function return type by the native backend");
        }

        std::optional<CAbiRet> table = lookupEffectiveCAbi(symbol);
        CAbiRet ret = CAbiRet::Raw;
        if (table) {
            ret = *table;
            bool ok = true;
            switch (rt->kind) {
                case TypeKind::Int:
                    ok = ret == CAbiRet::S32 || ret == CAbiRet::U32 || ret == CAbiRet::S64 ||
                         ret == CAbiRet::U64 || ret == CAbiRet::Bool || ret == CAbiRet::Raw;
                    break;
                case TypeKind::Float:
                    ok = ret == CAbiRet::F64;
                    break;
                case TypeKind::Bool:
                    ok = ret == CAbiRet::S32 || ret == CAbiRet::U32 || ret == CAbiRet::S64 ||
                         ret == CAbiRet::U64 || ret == CAbiRet::Bool || ret == CAbiRet::Raw;
                    break;
                case TypeKind::String:
                    ok = ret == CAbiRet::CStr;
                    break;
                case TypeKind::Unit:
                    ok = true;  // C++ wrapper ignores the C result; so do we
                    break;
                default:
                    ok = false;
                    break;
            }
            if (!ok) {
                unsupported(fn->loc,
                            "extern function '" + fn->name + "'" +
                                (fn->hasLinkName() ? " (link_name '" + fn->linkName.value + "')" : "") +
                                " has C ABI return metadata that conflicts with its Hydrogen return "
                                "type (use --ffi-abi name=kind to override)");
            }
        } else {
            switch (rt->kind) {
                case TypeKind::Int: ret = CAbiRet::Raw; break;
                case TypeKind::Float: ret = CAbiRet::F64; break;
                case TypeKind::Bool: ret = CAbiRet::Bool; break;
                case TypeKind::String: ret = CAbiRet::CStr; break;
                case TypeKind::Unit: ret = CAbiRet::Void; break;
                default: break;
            }
        }

        const bool windows = target_ == X64Target::Windows;
        if (windows && ffiAbiOverrides_.find(symbol) == ffiAbiOverrides_.end()) {
            // Windows is LLP64: C `long` is 32 bits, while the Linux headers
            // parsed on the build host and the shared built-in table describe
            // it as 64-bit. Sign-extend the 32-bit returns of the well-known
            // `long` functions so negative results are correct; other
            // long-returning C functions need `--ffi-abi name=s32`.
            if (symbol == "atol" || symbol == "labs" || symbol == "strtol") ret = CAbiRet::S32;
        }

        FfiImport imp;
        imp.symbol = symbol;
        imp.pltLabel = windows ? ffiWindowsSlotLabel(symbol) : ffiPltLabel(symbol);
        imp.ret = ret;
        for (const FfiImport& existing : ffiImports_) {
            if (existing.pltLabel == imp.pltLabel) {
                unsupported(fn->loc, "extern function '" + fn->name +
                                         "' has a PLT label collision with '" + existing.symbol + "'");
            }
        }
        size_t index = ffiImports_.size();
        ffiImportIndex_[symbol] = index;
        ffiImports_.push_back(imp);
        // Windows: the slot holds the function pointer resolved by
        // h_rt_ffi_init (GetProcAddress); call sites load it and call
        // indirectly. Linux: buildDynamicElf defines the PLT stub.
        if (windows) a_.addGlobal(imp.pltLabel, 0);
        return ffiImports_.back();
    }

    // Emit a call to a C function.  x86_64-linux (System V AMD64 ABI):
    //   * integer/pointer args: RDI, RSI, RDX, RCX, R8, R9 then the stack;
    //   * Float (C double) args: XMM0..XMM7 then the stack;
    //   * returns: RAX (integers/pointers) or XMM0 (double);
    //   * RSP must be 16-byte aligned at the call instruction.  Overflow
    //     arguments are placed in an 8-byte-slot stack area in source order
    //     ([RSP] = first stack argument); the area is padded to 16 bytes.
    // x86_64-windows (Win64 ABI, W4; Microsoft "x64 calling convention"):
    //   * argument positions 0..3 are passed in RCX/RDX/R8/R9 for
    //     integer/pointer/Bool/String args and in XMM0..XMM3 for Float (C
    //     double) args.  Unlike System V, the mapping is POSITION-BASED, not
    //     independent counters: argument p (0-based) uses GPR[p] or XMM[p];
    //     the other register file's slot p is ignored (e.g.
    //     `ldexp(double, int)` passes x in XMM0 and n in RDX, and
    //     `f(int, double, int)` uses RCX, XMM1, R8).
    //   * arguments at position >= 4 are passed on the stack in source order
    //     starting at [RSP+32] (one 8-byte slot each; Floats stored as
    //     doubles), after the 32-byte shadow space [RSP..RSP+31];
    //   * every call reserves the 32-byte shadow space even with <=4 args;
    //     the frame keeps RSP 16-byte aligned at the call;
    //   * the target is a function pointer in the data slot filled by
    //     h_rt_ffi_init, called through R11.
    // All arguments are evaluated left-to-right into 8-byte frame slots first
    // (String args become NUL-terminated copies, Float args keep their bit
    // pattern), then staged; on x86_64-linux h_rt_ffi_enter switches FS to
    // the glibc TCB saved at entry and h_rt_ffi_leave restores the H value
    // (0 on the main thread); Windows needs no FS bridge and calls the slot
    // pointer through R11.
    void emitExternCall(FnDecl* fn, const std::vector<TypePtr>& paramTypes,
                        const std::vector<ExprPtr>& args) {
        if (args.size() != paramTypes.size()) {
            unsupported(args.empty() ? fn->loc : args[0]->loc, "argument count mismatch");
        }
        if (target_ == X64Target::Windows && fn->ffiSymbol() == "h_win_wndproc_addr") {
            // W5 reserved runtime symbol: returns the address of the native
            // Win64 window-procedure thunk emitted by emitWinGfxRuntime().
            // It is not a DLL export and never enters the FFI import table.
            for (const ExprPtr& arg : args) evalExpr(arg);
            a_.call("h_win_wndproc_addr");
            return;
        }
        FfiImport& imp = ensureFfiImport(fn);

        std::vector<int> argSlots;
        argSlots.reserve(args.size());
        for (size_t i = 0; i < args.size(); ++i) {
            TypePtr pt = concrete(i < paramTypes.size() ? paramTypes[i] : nullptr);
            int slot = allocSlot();
            evalExpr(args[i]);
            if (pt && pt->kind == TypeKind::Float) {
                a_.movqFromXmm(RAX, XMM0);
            } else if (pt && pt->kind == TypeKind::String) {
                a_.mov(RDI, RAX);
                a_.call("h_rt_str_to_cstr");
            } else if (pt && (pt->kind == TypeKind::Unit || pt->kind == TypeKind::Never)) {
                a_.movImm(RAX, 0);
            }
            a_.mov(slotMem(slot), RAX);
            argSlots.push_back(slot);
        }

        // Assign register/stack slots in declaration order.  Integer and SSE
        // register files are counted independently.
        const bool windows = target_ == X64Target::Windows;
        struct RegArg {
            int reg;
            int slot;
            bool isFloat;
        };
        std::vector<RegArg> regArgs;
        std::vector<int> stackSlots;
        if (windows) {
            // Win64: position-based register selection at positions 0..3;
            // positions >= 4 go on the stack in source order.
            for (size_t p = 0; p < args.size(); ++p) {
                TypePtr pt = concrete(paramTypes[p]);
                const bool isFloat = pt && pt->kind == TypeKind::Float;
                if (p < kWinIntArgRegCount) {
                    if (isFloat) {
                        regArgs.push_back(
                            RegArg{static_cast<int>(XMM0) + static_cast<int>(p), argSlots[p], true});
                    } else {
                        regArgs.push_back(RegArg{kWinIntArgRegs[p], argSlots[p], false});
                    }
                } else {
                    stackSlots.push_back(argSlots[p]);
                }
            }
        } else {
            // System V AMD64: independent integer and SSE register counters.
            int xi = 0;
            int di = 0;
            for (size_t i = 0; i < args.size(); ++i) {
                TypePtr pt = concrete(paramTypes[i]);
                if (pt && pt->kind == TypeKind::Float) {
                    if (di < kFloatArgRegCount) {
                        regArgs.push_back(RegArg{static_cast<int>(XMM0) + di, argSlots[i], true});
                    } else {
                        stackSlots.push_back(argSlots[i]);
                    }
                    ++di;
                } else {
                    if (xi < kIntArgRegCount) {
                        regArgs.push_back(RegArg{kIntArgRegs[xi], argSlots[i], false});
                    } else {
                        stackSlots.push_back(argSlots[i]);
                    }
                    ++xi;
                }
            }
        }
        int32_t stackBytes = 0;
        int32_t stackBase = 0;
        if (windows) {
            // 32-byte shadow space + 8-byte stack slots in source order,
            // padded to 16 bytes (the frame is already 16-byte aligned, so
            // RSP%16==0 holds at the call instruction).
            stackBase = 32;
            stackBytes = 32 + static_cast<int32_t>(((stackSlots.size() * 8 + 15) / 16) * 16);
        } else if (!stackSlots.empty()) {
            stackBytes = static_cast<int32_t>(((stackSlots.size() * 8 + 15) / 16) * 16);
        }
        if (stackBytes) {
            a_.subImm(RSP, stackBytes);
            for (size_t k = 0; k < stackSlots.size(); ++k) {
                a_.mov(RAX, slotMem(stackSlots[k]));
                a_.mov(Mem::at(RSP, stackBase + static_cast<int32_t>(8 * k)), RAX);
            }
        }
        if (windows) {
            // Win64 call: load the argument registers, then call the resolved
            // function pointer through R11 (caller-saved, not an argument
            // register; Win64 guarantees RBX/RBP/RDI/RSI/R12-R15/XMM6-15 are
            // preserved by the callee, and H slots live in the RBP frame).
            for (const RegArg& r : regArgs) {
                if (r.isFloat) {
                    a_.movsd(r.reg, Mem::at(RBP, -8 * r.slot));
                } else {
                    a_.mov(r.reg, slotMem(r.slot));
                }
            }
            a_.movSymbol(R11, imp.pltLabel);
            a_.callReg(R11);
        } else {
            // Switch FS to the glibc TCB (clobbers caller-saved GPRs only, so
            // it must precede the argument register loads).
            a_.call("h_rt_ffi_enter");
            for (const RegArg& r : regArgs) {
                if (r.isFloat) {
                    a_.movsd(r.reg, Mem::at(RBP, -8 * r.slot));
                } else {
                    a_.mov(r.reg, slotMem(r.slot));
                }
            }
            a_.call(imp.pltLabel);
            // Restore the H FS state; preserves RAX and XMM0 (the C return value).
            a_.call("h_rt_ffi_leave");
        }
        if (stackBytes) a_.addImm(RSP, stackBytes);

        // Convert the C return value to the H representation (same rules as
        // the ARM64 backend).
        TypePtr rt = pruneType(fn->resolved_ret);
        if (!rt) unsupported(fn->loc, "internal error: extern function has no return type");
        switch (rt->kind) {
            case TypeKind::Int:
                if (imp.ret == CAbiRet::S32) {
                    a_.movsx32(RAX, RAX);  // sign-extend the C int result
                } else if (imp.ret == CAbiRet::U32 || imp.ret == CAbiRet::Bool) {
                    a_.mov32(RAX, RAX);    // zero-extend the low 32 bits
                }
                // S64/U64/Raw: already a 64-bit register value.
                break;
            case TypeKind::Bool: {
                if (cAbiIsWideInt(imp.ret)) {
                    a_.test(RAX, RAX);  // 64-bit long/size_t result
                } else {
                    a_.mov32(RAX, RAX);  // bool/int result: test the low 32 bits
                    a_.test(RAX, RAX);
                }
                a_.setcc(NE, RAX);
                a_.movzx8(RAX, RAX);
                break;
            }
            case TypeKind::Float:
                // C double is returned in XMM0, exactly where H expects a
                // Float result; the bit pattern is preserved.
                break;
            case TypeKind::String: {
                // C char*: NULL -> empty H String, otherwise copy the
                // NUL-terminated bytes via the runtime helper (matches the
                // ARM64 backend / C++ wrapper `r ? std::string(r) : std::string()`).
                if (emptyStrLabel_.empty()) emptyStrLabel_ = a_.addString("");
                std::string nonNull = newLabel("ffi_cstr");
                std::string done = newLabel("ffi_cstr_done");
                a_.test(RAX, RAX);
                a_.jcc(NE, nonNull);
                a_.leaSymbol(RAX, emptyStrLabel_);
                a_.addImm(RAX, 8);
                a_.jmp(done);
                a_.bind(nonNull);
                a_.mov(RDI, RAX);
                a_.call("h_rt_cstr_to_str");
                a_.bind(done);
                break;
            }
            case TypeKind::Unit:
                a_.movImm(RAX, 0);
                break;
            default:
                unsupported(fn->loc, "type '" + typeToString(rt) +
                                         "' is not supported as an extern function return type");
        }
    }

    void evalCall(const ExprPtr& e) {
        ExprPtr callee = e->a;
        if (!callee) unsupported(e->loc, "internal error: call without callee");
        // A diverging argument (or callee) makes the whole call Never: only
        // evaluate the subexpressions for their side effects. This also keeps
        // generic calls whose type arguments could not be inferred (because
        // sema saw a Never argument) from reaching monomorphization.
        if (anyArgNever(e->args)) {
            if (callee->kind != Expr::Kind::Ident) evalExpr(callee);
            for (auto& a : e->args) evalExpr(a);
            a_.movImm(RAX, 0);
            return;
        }
        TypePtr calleeT = concrete(callee->type);
        if (calleeT && calleeT->kind == TypeKind::Never) {
            evalExpr(callee);
            for (auto& a : e->args) evalExpr(a);
            a_.movImm(RAX, 0);
            return;
        }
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
                    // Direct extern "C" call: PLT/GOT import, String
                    // conversions and C ABI return handling.
                    std::vector<TypePtr> paramTypes;
                    paramTypes.reserve(fn->resolved_params.size());
                    for (auto& pt : fn->resolved_params) paramTypes.push_back(concrete(pt));
                    emitExternCall(fn, paramTypes, e->args);
                    return;
                }
                if (fn->is_method || fn->is_self_method) {
                    unsupported(e->loc, "method '" + name +
                                            "' used as a value is not supported by the x64 backend yet");
                }
                std::vector<TypePtr> typeArgs;
                for (auto& a : callee->ref_type_args) typeArgs.push_back(concrete(a));
                if (fn->type_param_count != static_cast<int>(typeArgs.size())) {
                    if (fn->type_param_count > 0 && typeArgs.empty()) {
                        unsupported(e->loc, "cannot infer type arguments for call to '" +
                                                fn->name + "'");
                    }
                    unsupported(e->loc, "cannot instantiate function '" + fn->name +
                                            "' with " + std::to_string(typeArgs.size()) +
                                            " type argument(s)");
                }
                std::vector<long long> constArgs;
                for (auto& cv : callee->ref_const_args) {
                    if (cv.is_param) {
                        auto cit = const_subst_.find(constParamKey(cv.owner_id, cv.index));
                        if (cit == const_subst_.end()) {
                            unsupported(e->loc,
                                        "internal error: unresolved const argument in call to '" +
                                            fn->name + "'");
                        }
                        constArgs.push_back(cit->second.value);
                    } else {
                        constArgs.push_back(cv.value);
                    }
                }
                if (fn->const_params.size() != constArgs.size()) {
                    unsupported(e->loc, "cannot infer const arguments for call to '" + fn->name + "'");
                }
                std::unordered_map<long long, TypePtr> fsub;
                for (size_t i = 0; i < typeArgs.size(); ++i) {
                    fsub[typeParamKey(fn->owner_id, static_cast<int>(i))] = typeArgs[i];
                }
                std::unordered_map<long long, ConstVal> fconstsub;
                for (size_t i = 0; i < constArgs.size(); ++i) {
                    ConstVal cv;
                    cv.value = constArgs[i];
                    fconstsub[constParamKey(fn->owner_id, static_cast<int>(i))] = cv;
                }
                std::vector<TypePtr> paramTypes;
                for (auto& pt : fn->resolved_params) {
                    paramTypes.push_back(concrete(pruneType(
                        substituteType(pt, fsub, fconstsub.empty() ? nullptr : &fconstsub))));
                }
                std::string label = ensureFunction(fn, typeArgs, constArgs);
                emitCallTo(label, paramTypes, e->args, e->loc);
                return;
            }
            if (callee->ref_kind == RefKind::EnumCtor) {
                TypePtr et = concrete(e->type);
                if (et && et->kind == TypeKind::Never) {
                    // A diverging payload argument: evaluate for side effects.
                    for (auto& a : e->args) evalExpr(a);
                    a_.movImm(RAX, 0);
                    return;
                }
                if (!et || et->kind != TypeKind::Enum || !et->edef) {
                    unsupported(e->loc, "internal error: enum constructor without enum type");
                }
                emitEnumCtor(et->edef, callee->ref_variant, et, e->args, e->loc);
                return;
            }
            if (callee->ref_kind == RefKind::StaticMethod) {
                if (callee->ref_impl < 0 ||
                    callee->ref_impl >= static_cast<int>(sem_.impls.size())) {
                    unsupported(e->loc, "internal error: invalid static method impl index");
                }
                ImplInfo* impl = sem_.impls[callee->ref_impl].get();
                auto mit = impl->method_index.find(callee->ref_name);
                if (mit == impl->method_index.end()) {
                    unsupported(e->loc,
                                "internal error: unknown static method '" + callee->ref_name + "'");
                }
                int methodIdx = static_cast<int>(mit->second);
                std::vector<TypePtr> typeArgs;
                for (auto& a : callee->ref_type_args) typeArgs.push_back(concrete(a));
                std::unordered_map<long long, TypePtr> msub;
                for (size_t i = 0; i < typeArgs.size(); ++i) {
                    msub[typeParamKey(impl->owner_id, static_cast<int>(i))] = typeArgs[i];
                }
                std::vector<long long> constArgs;
                std::unordered_map<long long, ConstVal> csub;
                for (auto& cv : callee->ref_const_args) {
                    ConstVal resolved;
                    if (cv.is_param) {
                        auto cit = const_subst_.find(constParamKey(cv.owner_id, cv.index));
                        if (cit == const_subst_.end()) {
                            unsupported(e->loc,
                                        "internal error: unresolved const argument for static "
                                        "method '" + callee->ref_name + "'");
                        }
                        resolved = cit->second;
                    } else {
                        resolved = cv;
                    }
                    constArgs.push_back(resolved.value);
                    ConstVal cvv;
                    cvv.value = resolved.value;
                    csub[constParamKey(impl->owner_id,
                                       static_cast<int>(constArgs.size() - 1))] = cvv;
                }
                MethodInfo& mi = impl->methods[methodIdx];
                std::vector<TypePtr> paramTypes;
                for (auto& pt : mi.decl->resolved_params) {
                    paramTypes.push_back(concrete(pruneType(
                        substituteType(pt, msub, csub.empty() ? nullptr : &csub))));
                }
                std::string label = ensureMethod(impl, methodIdx, typeArgs, constArgs);
                emitCallTo(label, paramTypes, e->args, e->loc);
                return;
            }
            // Local/Const/None: a call through a function-typed value.
            evalClosureCall(callee, e->args, callee->type, e->loc);
            return;
        }
        // Any other callee expression evaluates to a closure/function value.
        evalClosureCall(callee, e->args, callee->type, e->loc);
    }

    // Build an Option/Result value: 16-byte block [0]=tag (0 Some/Ok,
    // 1 None/Err), [8]=payload bits (0 when payloadSlot < 0).
    void emitMakeTagged(int tag, int payloadSlot) {
        a_.movImm(RDI, 16);
        a_.call("h_rt_alloc");
        a_.movImm(R8, tag);
        a_.mov(Mem::at(RAX, 0), R8);
        if (payloadSlot >= 0) {
            a_.mov(R9, slotMem(payloadSlot));
        } else {
            a_.movImm(R9, 0);
        }
        a_.mov(Mem::at(RAX, 8), R9);
    }

    // ------------------------------------------------------------------
    // Raw pointer methods (is_null/add/sub/offset/byte_add/byte_sub/
    // read/write/read_volatile/write_volatile)
    // ------------------------------------------------------------------
    void emitPointerMethod(const ExprPtr& e, const TypePtr& rt, const std::string& name) {
        auto need = [&](size_t n) {
            if (e->args.size() != n) {
                unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                        " argument(s), got " + std::to_string(e->args.size()));
            }
        };
        TypePtr pointee = rt->args.empty() ? nullptr : concrete(rt->args[0]);
        if (!pointee) unsupported(e->loc, "internal error: raw pointer without a pointee type");
        if (name == "is_null") {
            need(0);
            evalExpr(e->a);
            a_.test(RAX, RAX);
            a_.setcc(E, RAX);
            a_.movzx8(RAX, RAX);
            return;
        }
        if (name == "add" || name == "sub" || name == "offset" ||
            name == "byte_add" || name == "byte_sub") {
            need(1);
            long long scale = (name == "byte_add" || name == "byte_sub")
                                  ? 1
                                  : typeSizeOf(pointee);
            if (scale < 0) {
                unsupported(e->loc, "cannot compute pointer arithmetic scale for type '" +
                                        typeToString(pointee) + "'");
            }
            int ptrSlot = allocSlot();
            evalExpr(e->a);
            a_.mov(slotMem(ptrSlot), RAX);
            evalExpr(e->args[0]);
            if (scale == 0) {
                // Zero-sized pointee (Unit): pointer arithmetic is a no-op
                // (the address is unchanged) but the count is still evaluated.
                a_.mov(RAX, slotMem(ptrSlot));
                return;
            }
            if (scale > 1) {
                a_.movImm(R11, static_cast<uint64_t>(scale));
                a_.imul(RAX, R11);
            }
            a_.mov(R8, slotMem(ptrSlot));
            if (name == "sub" || name == "byte_sub") a_.sub(R8, RAX);
            else a_.add(R8, RAX);
            a_.mov(RAX, R8);
            return;
        }
        if (name == "read" || name == "read_volatile") {
            need(0);
            // Volatile reads lower to exactly one load instruction (no
            // compiler-side reordering or DCE in the x64 backend).
            evalExpr(e->a);
            emitLoadThroughPtr(pointee);
            // `read` yields an owned value: aggregate pointees are cloned.
            if (needsClone(pointee)) maybeCloneValue(pointee);
            return;
        }
        if (name == "write" || name == "write_volatile") {
            need(1);
            int addrSlot = allocSlot();
            evalExpr(e->a);
            a_.mov(slotMem(addrSlot), RAX);
            evalExpr(e->args[0]);
            maybeCloneValue(pointee);
            bool fp = isFloatType(pointee);
            if (fp) {
                a_.movqFromXmm(R11, XMM0);
            } else if (!pointee || pointee->kind == TypeKind::Unit ||
                       pointee->kind == TypeKind::Never) {
                a_.movImm(RAX, 0);
            }
            a_.mov(R8, slotMem(addrSlot));
            emitStoreThroughPtr(R8, pointee, fp ? R11 : RAX);
            a_.movImm(RAX, 0);  // Unit result
            return;
        }
        unsupported(e->loc,
                    "raw pointer method '" + name + "' is not supported by the x64 backend yet");
    }

    // ------------------------------------------------------------------
    // Atomic handle methods (AtomicBool / AtomicU8 / AtomicU16 / AtomicU32 /
    // AtomicU64 / AtomicUsize).
    //
    // Cells are 8-byte, 8-byte aligned bump-allocated handles (h_rt_alloc is
    // 16-byte aligned); copying the handle copies the pointer, so all copies
    // share the cell. Value arguments are truncated to the access width by
    // the narrow instructions; loads zero-extend (AtomicBool yields Bool 0/1).
    //
    // x86-64 instruction scheme (TSO):
    //   load  Relaxed/Acquire -> typed mov/movzx  (x86 loads are acquire)
    //         SeqCst           -> typed mov + mfence (conservative, mirrors
    //                             the ARM64 extra DMB after a SeqCst load)
    //   store Relaxed/Release -> typed mov        (x86 stores are release)
    //         SeqCst           -> typed mov + mfence
    //   swap                  -> xchg r/m<w>, r   (implicitly LOCKed, full
    //                             barrier, returns old value in r)
    //   fetch_add/sub         -> LOCK xadd r/m<w>, r (old value in r;
    //                             fetch_sub adds the negated operand mod 2^w)
    //   fetch_and/or/xor      -> LOCK cmpxchg loop returning the old value
    //   compare_exchange(_weak) -> single LOCK cmpxchg r/m<w>, r: expected in
    //                             AL/AX/EAX/RAX; success -> Result::Ok(old),
    //                             failure -> RAX = actual -> Result::Err(actual)
    // Every LOCKed x86 instruction is a full barrier and participates in the
    // global SeqCst order, so all orderings of an RMW/CAS run the same locked
    // sequence (Acquire/Release/Relaxed/AcqRel/SeqCst are all at least as
    // strong as required). Dynamic Ordering values are validated at runtime
    // with the same panic messages as the ARM64 backend.
    // ------------------------------------------------------------------
    void emitAtomicMethod(const ExprPtr& e, const TypePtr& rt, const std::string& name) {
        if (target_ == X64Target::Windows) {
            unsupported(e->loc, "atomic method '" + name + "' on '" + typeToString(rt) +
                                    "' is not supported by the x86_64-windows target yet");
        }
        const AtomicKind kind = rt->atomic_kind;
        const int width = atomicWidthBytes(kind);
        auto need = [&](size_t n) {
            if (e->args.size() != n) {
                unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                        " argument(s), got " + std::to_string(e->args.size()));
            }
        };
        auto evalSlot = [&](size_t i) -> int {
            int s = allocSlot();
            evalExpr(e->args[i]);
            a_.mov(slotMem(s), RAX);
            return s;
        };
        auto panicMsg = [&](const std::string& msg) {
            loadStrValue(RDI, msg);
            a_.call("h_rt_panic");
        };
        auto maskToWidth = [&](int reg) {
            if (width == 1) a_.movzx8(reg, reg);
            else if (width == 2) a_.movzx16(reg, reg);
            else if (width == 4) a_.mov32(reg, reg);
        };
        auto loadWidth = [&](int dst, int base, int32_t disp) {
            if (width == 1) a_.ldrb(dst, Mem::at(base, disp));
            else if (width == 2) a_.ldrh(dst, Mem::at(base, disp));
            else if (width == 4) a_.mov32(dst, Mem::at(base, disp));
            else a_.mov(dst, Mem::at(base, disp));
        };
        auto storeWidth = [&](int src, int base, int32_t disp) {
            if (width == 1) a_.strb(src, Mem::at(base, disp));
            else if (width == 2) a_.strh(src, Mem::at(base, disp));
            else if (width == 4) a_.mov32(Mem::at(base, disp), src);
            else a_.mov(Mem::at(base, disp), src);
        };
        auto xchgWidth = [&](int base, int reg) {
            if (width == 1) a_.xchg8(Mem::at(base, 0), reg);
            else if (width == 2) a_.xchg16(Mem::at(base, 0), reg);
            else if (width == 4) a_.xchg32(Mem::at(base, 0), reg);
            else a_.xchg(Mem::at(base, 0), reg);
        };
        auto xaddWidth = [&](int base, int reg) {
            if (width == 1) a_.xadd8(Mem::at(base, 0), reg);
            else if (width == 2) a_.xadd16(Mem::at(base, 0), reg);
            else if (width == 4) a_.xadd32(Mem::at(base, 0), reg);
            else a_.xadd64(Mem::at(base, 0), reg);
        };
        auto cmpxchgWidth = [&](int base, int reg) {
            if (width == 1) a_.cmpxchg8(Mem::at(base, 0), reg);
            else if (width == 2) a_.cmpxchg16(Mem::at(base, 0), reg);
            else if (width == 4) a_.cmpxchg32(Mem::at(base, 0), reg);
            else a_.cmpxchg(Mem::at(base, 0), reg);
        };

        // The receiver (the atomic handle) is always evaluated first.
        int hSlot = allocSlot();
        evalExpr(e->a);
        a_.mov(slotMem(hSlot), RAX);

        if (name == "load") {
            need(1);
            int oSlot = evalSlot(0);
            int ov = -1;
            if (orderingConstantValue(e->args[0], &ov)) {
                if (ov == kOrderingRelaxed || ov == kOrderingAcquire ||
                    ov == kOrderingSeqCst) {
                    a_.mov(R8, slotMem(hSlot));
                    loadWidth(RAX, R8, 0);
                    if (ov == kOrderingSeqCst) a_.mfence();
                    return;
                }
                unsupported(e->args[0]->loc, "invalid ordering for atomic load");
            }
            std::string bad = newLabel("atomic_ld_bad");
            std::string done = newLabel("atomic_ld_done");
            a_.mov(RCX, slotMem(oSlot));
            a_.cmpImm(RCX, 4);
            a_.jcc(A, bad);
            a_.testImm(RCX, 2);  // Release(2) / AcqRel(3) invalid for load
            a_.jcc(NE, bad);
            a_.mov(R8, slotMem(hSlot));
            loadWidth(RAX, R8, 0);
            a_.cmpImm(RCX, 4);
            a_.jcc(NE, done);
            a_.mfence();
            a_.jmp(done);
            a_.bind(bad);
            panicMsg("invalid ordering for atomic load (load allows Relaxed, Acquire, or SeqCst)");
            a_.bind(done);
            return;
        }

        if (name == "store") {
            need(2);
            int vSlot = evalSlot(0);
            int oSlot = evalSlot(1);
            int ov = -1;
            if (orderingConstantValue(e->args[1], &ov)) {
                if (ov == kOrderingRelaxed || ov == kOrderingRelease ||
                    ov == kOrderingSeqCst) {
                    a_.mov(R8, slotMem(hSlot));
                    a_.mov(RAX, slotMem(vSlot));
                    storeWidth(RAX, R8, 0);
                    if (ov == kOrderingSeqCst) a_.mfence();
                    a_.movImm(RAX, 0);
                    return;
                }
                unsupported(e->args[1]->loc, "invalid ordering for atomic store");
            }
            std::string bad = newLabel("atomic_st_bad");
            std::string done = newLabel("atomic_st_done");
            a_.mov(RCX, slotMem(oSlot));
            a_.cmpImm(RCX, 4);
            a_.jcc(A, bad);
            a_.testImm(RCX, 1);  // Acquire(1) / AcqRel(3) invalid for store
            a_.jcc(NE, bad);
            a_.mov(R8, slotMem(hSlot));
            a_.mov(RAX, slotMem(vSlot));
            storeWidth(RAX, R8, 0);
            a_.cmpImm(RCX, 4);
            a_.jcc(NE, done);
            a_.mfence();
            a_.jmp(done);
            a_.bind(bad);
            panicMsg("invalid ordering for atomic store (store allows Relaxed, Release, or SeqCst)");
            a_.bind(done);
            a_.movImm(RAX, 0);
            return;
        }

        if (name == "swap" || name == "fetch_add" || name == "fetch_sub" ||
            name == "fetch_and" || name == "fetch_or" || name == "fetch_xor") {
            need(2);
            int vSlot = evalSlot(0);
            int oSlot = evalSlot(1);
            int ov = -1;
            bool known = orderingConstantValue(e->args[1], &ov);
            if (known) {
                if (ov < 0 || ov > 4) {
                    unsupported(e->args[1]->loc, "invalid memory ordering value");
                }
                // Any ordering is satisfied by the LOCKed sequence below.
            } else {
                std::string ok = newLabel("atomic_rmw_ok");
                a_.mov(RCX, slotMem(oSlot));
                a_.cmpImm(RCX, 4);
                a_.jcc(BE, ok);  // unsigned <= 4
                panicMsg("invalid memory ordering value");
                a_.bind(ok);
            }
            if (name == "swap") {
                a_.mov(R8, slotMem(hSlot));
                a_.mov(RAX, slotMem(vSlot));
                maskToWidth(RAX);
                xchgWidth(R8, RAX);
                maskToWidth(RAX);
                return;
            }
            if (name == "fetch_add" || name == "fetch_sub") {
                a_.mov(R8, slotMem(hSlot));
                a_.mov(RAX, slotMem(vSlot));
                maskToWidth(RAX);
                if (name == "fetch_sub") {
                    a_.neg(RAX);
                    maskToWidth(RAX);
                }
                xaddWidth(R8, RAX);  // RAX = old value
                maskToWidth(RAX);
                return;
            }
            // fetch_and / fetch_or / fetch_xor: compare-exchange loop returning
            // the previous value.
            a_.mov(R8, slotMem(hSlot));
            a_.mov(RCX, slotMem(vSlot));
            maskToWidth(RCX);
            loadWidth(RAX, R8, 0);
            std::string loop = newLabel("atomic_fetch_loop");
            std::string done = newLabel("atomic_fetch_done");
            a_.bind(loop);
            a_.mov(RDX, RAX);
            if (name == "fetch_and") a_.and_(RDX, RCX);
            else if (name == "fetch_or") a_.or_(RDX, RCX);
            else a_.xor_(RDX, RCX);
            cmpxchgWidth(R8, RDX);
            a_.jcc(E, done);
            maskToWidth(RAX);  // zero-extend the actual value for 8/16-bit forms
            a_.jmp(loop);
            a_.bind(done);
            maskToWidth(RAX);
            return;
        }

        if (name == "compare_exchange" || name == "compare_exchange_weak") {
            need(4);
            int curSlot = evalSlot(0);
            int newSlot = evalSlot(1);
            int succSlot = evalSlot(2);
            int failSlot = evalSlot(3);
            int succOv = -1;
            int failOv = -1;
            bool succKnown = orderingConstantValue(e->args[2], &succOv);
            bool failKnown = orderingConstantValue(e->args[3], &failOv);
            if (!succKnown || !failKnown) {
                // Runtime validation of both orderings and the
                // success/failure combination (mirrors the ARM64 order and
                // panic strings). x86 LOCK CMPXCHG is already sequentially
                // consistent, so every valid ordering runs the same code.
                std::string badValue = newLabel("atomic_cas_badval");
                std::string badFailure = newLabel("atomic_cas_badfail");
                std::string badStrength = newLabel("atomic_cas_badstrength");
                std::string strSeq = newLabel("atomic_cas_strseq");
                std::string ordersOk = newLabel("atomic_cas_ordersok");
                std::string casGo = newLabel("atomic_cas_go");
                a_.mov(RAX, slotMem(succSlot));
                a_.cmpImm(RAX, 4);
                a_.jcc(A, badValue);
                a_.mov(RAX, slotMem(failSlot));
                a_.cmpImm(RAX, 4);
                a_.jcc(A, badValue);
                a_.testImm(RAX, 2);
                a_.jcc(NE, badFailure);
                a_.cmpImm(RAX, 1);  // fail == Acquire requires success != Relaxed
                a_.jcc(NE, strSeq);
                a_.mov(RCX, slotMem(succSlot));
                a_.test(RCX, RCX);
                a_.jcc(E, badStrength);
                a_.jmp(ordersOk);
                a_.bind(strSeq);
                a_.cmpImm(RAX, 4);  // fail == SeqCst requires success == SeqCst
                a_.jcc(NE, ordersOk);
                a_.mov(RCX, slotMem(succSlot));
                a_.cmpImm(RCX, 4);
                a_.jcc(NE, badStrength);
                a_.bind(ordersOk);
                a_.jmp(casGo);
                a_.bind(badValue);
                panicMsg("invalid memory ordering value");
                a_.bind(badFailure);
                panicMsg("invalid failure ordering for compare_exchange (failure must be "
                         "Relaxed, Acquire, or SeqCst)");
                a_.bind(badStrength);
                panicMsg("failure ordering cannot be stronger than success ordering");
                a_.bind(casGo);
            } else if (succOv < 0 || succOv > 4 || failOv < 0 || failOv > 4) {
                unsupported(e->loc, "invalid memory ordering value");
            }
            // Single atomic compare-exchange attempt. On failure RAX holds the
            // actual value (zero-extend 8/16-bit forms) and Result::Err is
            // built; on success RAX still holds the expected (= old) value
            // and Result::Ok is built.
            a_.mov(R8, slotMem(hSlot));
            a_.mov(RAX, slotMem(curSlot));
            maskToWidth(RAX);
            a_.mov(R9, slotMem(newSlot));
            maskToWidth(R9);
            cmpxchgWidth(R8, R9);
            std::string failL = newLabel("atomic_cas_fail");
            std::string doneL = newLabel("atomic_cas_done");
            a_.jcc(NE, failL);
            maskToWidth(RAX);
            {
                int valSlot = allocSlot();
                a_.mov(slotMem(valSlot), RAX);
                emitMakeTagged(0, valSlot);
            }
            a_.jmp(doneL);
            a_.bind(failL);
            maskToWidth(RAX);
            {
                int valSlot = allocSlot();
                a_.mov(slotMem(valSlot), RAX);
                emitMakeTagged(1, valSlot);
            }
            a_.bind(doneL);
            return;
        }

        unsupported(e->loc, typeToString(rt) + " has no method '" + name + "'");
    }

    // Synchronization primitive methods (Mutex/MutexGuard, RwLock and its
    // guards, Condvar, Once). Mirrors the ARM64 emitSyncMethod: handles and
    // guards are 8-byte pointers (a guard IS the lock pointer), payload
    // aggregates are deep-cloned on get/with and owned on set, Float payloads
    // travel as IEEE-754 bit patterns and Unit as 0.
    void emitSyncMethod(const ExprPtr& e, const TypePtr& rt, const std::string& name) {
        if (target_ == X64Target::Windows) {
            unsupported(e->loc, "sync primitive method '" + name + "' on '" +
                                    typeToString(rt) +
                                    "' is not supported by the x86_64-windows target yet");
        }
        auto need = [&](size_t n) {
            if (e->args.size() != n) {
                unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                        " argument(s), got " + std::to_string(e->args.size()));
            }
        };
        auto guardPayload = [&](const char* what) -> TypePtr {
            if (rt->args.empty()) {
                unsupported(e->loc, std::string("internal error: ") + what +
                                        " without a payload type");
            }
            TypePtr T = concrete(rt->args[0]);
            if (!T) {
                unsupported(e->loc, std::string("internal error: ") + what +
                                        " without a payload type");
            }
            requireValueType(T, e->loc, what);
            return T;
        };
        // Move the value currently in RAX (or XMM0 for Float) into the raw
        // 8-byte payload representation (Float bit pattern, Unit 0).
        auto resultToBits = [&](const TypePtr& T) {
            if (isFloatType(T)) {
                a_.movqFromXmm(RAX, XMM0);
            } else if (T && (T->kind == TypeKind::Unit || T->kind == TypeKind::Never)) {
                a_.movImm(RAX, 0);
            }
        };
        auto bitsToResult = [&](const TypePtr& T) {
            if (isFloatType(T)) a_.movqToXmm(XMM0, RAX);
        };
        // Build Option<Guard> from a 0/1 acquisition flag in RAX and the lock
        // handle stored in handleSlot.
        auto emitTryOption = [&](int handleSlot) {
            std::string noneL = newLabel("sync_try_none");
            std::string doneL = newLabel("sync_try_done");
            a_.test(RAX, RAX);
            a_.jcc(E, noneL);
            a_.mov(RDI, slotMem(handleSlot));
            a_.call("h_rt_option_some");
            a_.jmp(doneL);
            a_.bind(noneL);
            a_.call("h_rt_option_none");
            a_.bind(doneL);
        };

        if (rt->kind == TypeKind::Mutex) {
            TypePtr T = guardPayload("Mutex payload");
            if (name == "lock") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_mutex_lock");
                return;
            }
            if (name == "try_lock") {
                need(0);
                int mSlot = allocSlot();
                evalExpr(e->a);
                a_.mov(slotMem(mSlot), RAX);
                a_.mov(RDI, RAX);
                a_.call("h_rt_mutex_trylock");
                emitTryOption(mSlot);
                return;
            }
            if (name == "with") {
                need(1);
                // Scoped lock: lock, hand a deep clone of the payload to the
                // closure, store the closure result back into the payload,
                // unlock, then yield an owned copy of the new payload. There
                // is no unwinding: a panic inside the closure leaves the lock
                // held (documented, same as ARM64).
                int mSlot = allocSlot();
                evalExpr(e->a);
                a_.mov(slotMem(mSlot), RAX);
                int clSlot = allocSlot();
                evalExpr(e->args[0]);
                a_.mov(slotMem(clSlot), RAX);
                a_.mov(RDI, slotMem(mSlot));
                a_.call("h_rt_mutex_lock");
                int gSlot = allocSlot();
                a_.mov(slotMem(gSlot), RAX);
                int argSlot = allocSlot();
                a_.mov(R8, slotMem(gSlot));
                a_.mov(RAX, Mem::at(R8, 24));  // payload bits for every T
                maybeCloneValue(T);
                a_.mov(slotMem(argSlot), RAX);
                emitClosureCallWithArgSlots(clSlot, {T}, {argSlot}, e->loc);
                resultToBits(T);
                int resSlot = allocSlot();
                a_.mov(slotMem(resSlot), RAX);
                a_.mov(R8, slotMem(gSlot));
                a_.mov(R9, slotMem(resSlot));
                a_.mov(Mem::at(R8, 24), R9);
                int retSlot = allocSlot();
                a_.mov(RAX, slotMem(resSlot));
                maybeCloneValue(T);
                a_.mov(slotMem(retSlot), RAX);
                a_.mov(RDI, slotMem(gSlot));
                a_.call("h_rt_mutex_unlock");
                a_.mov(RAX, slotMem(retSlot));
                bitsToResult(T);
                return;
            }
            unsupported(e->loc, "Mutex has no method '" + name + "'");
        }

        if (rt->kind == TypeKind::MutexGuard) {
            TypePtr T = guardPayload("MutexGuard payload");
            if (name == "get") {
                need(0);
                evalExpr(e->a);
                a_.mov(RAX, Mem::at(RAX, 24));
                maybeCloneValue(T);
                bitsToResult(T);
                return;
            }
            if (name == "set") {
                need(1);
                int gSlot = allocSlot();
                evalExpr(e->a);
                a_.mov(slotMem(gSlot), RAX);
                evalExpr(e->args[0]);
                maybeCloneValue(T);
                resultToBits(T);
                a_.mov(R8, slotMem(gSlot));
                a_.mov(Mem::at(R8, 24), RAX);
                a_.movImm(RAX, 0);
                return;
            }
            if (name == "unlock") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_mutex_unlock");
                a_.movImm(RAX, 0);
                return;
            }
            unsupported(e->loc, "MutexGuard has no method '" + name + "'");
        }

        if (rt->kind == TypeKind::RwLock) {
            TypePtr T = guardPayload("RwLock payload");
            (void)T;
            if (name == "read" || name == "write") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call(name == "read" ? "h_rt_rwlock_read" : "h_rt_rwlock_write");
                return;
            }
            if (name == "try_read" || name == "try_write") {
                need(0);
                int mSlot = allocSlot();
                evalExpr(e->a);
                a_.mov(slotMem(mSlot), RAX);
                a_.mov(RDI, RAX);
                a_.call(name == "try_read" ? "h_rt_rwlock_try_read"
                                           : "h_rt_rwlock_try_write");
                emitTryOption(mSlot);
                return;
            }
            unsupported(e->loc, "RwLock has no method '" + name + "'");
        }

        if (rt->kind == TypeKind::RwReadGuard) {
            TypePtr T = guardPayload("RwReadGuard payload");
            if (name == "get") {
                need(0);
                evalExpr(e->a);
                a_.mov(RAX, Mem::at(RAX, 16));
                maybeCloneValue(T);
                bitsToResult(T);
                return;
            }
            if (name == "unlock") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_rwlock_read_unlock");
                a_.movImm(RAX, 0);
                return;
            }
            unsupported(e->loc, "RwReadGuard has no method '" + name + "'");
        }

        if (rt->kind == TypeKind::RwWriteGuard) {
            TypePtr T = guardPayload("RwWriteGuard payload");
            if (name == "get") {
                need(0);
                evalExpr(e->a);
                a_.mov(RAX, Mem::at(RAX, 16));
                maybeCloneValue(T);
                bitsToResult(T);
                return;
            }
            if (name == "set") {
                need(1);
                int gSlot = allocSlot();
                evalExpr(e->a);
                a_.mov(slotMem(gSlot), RAX);
                evalExpr(e->args[0]);
                maybeCloneValue(T);
                resultToBits(T);
                a_.mov(R8, slotMem(gSlot));
                a_.mov(Mem::at(R8, 16), RAX);
                a_.movImm(RAX, 0);
                return;
            }
            if (name == "unlock") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_rwlock_write_unlock");
                a_.movImm(RAX, 0);
                return;
            }
            unsupported(e->loc, "RwWriteGuard has no method '" + name + "'");
        }

        if (rt->kind == TypeKind::Condvar) {
            if (name == "wait") {
                need(1);
                int cvSlot = allocSlot();
                evalExpr(e->a);
                a_.mov(slotMem(cvSlot), RAX);
                int gSlot = allocSlot();
                evalExpr(e->args[0]);
                a_.mov(slotMem(gSlot), RAX);
                a_.mov(RDI, slotMem(cvSlot));
                a_.mov(RSI, slotMem(gSlot));
                a_.call("h_rt_condvar_wait");
                return;
            }
            if (name == "notify_one" || name == "notify_all") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call(name == "notify_one" ? "h_rt_condvar_notify_one"
                                              : "h_rt_condvar_notify_all");
                a_.movImm(RAX, 0);
                return;
            }
            unsupported(e->loc, "Condvar has no method '" + name + "'");
        }

        if (rt->kind == TypeKind::Once) {
            if (name == "call_once") {
                need(1);
                int oSlot = allocSlot();
                evalExpr(e->a);
                a_.mov(slotMem(oSlot), RAX);
                int clSlot = allocSlot();
                evalExpr(e->args[0]);
                a_.mov(slotMem(clSlot), RAX);
                a_.mov(RDI, slotMem(oSlot));
                a_.mov(RSI, slotMem(clSlot));
                a_.call("h_rt_once_call_once");
                a_.movImm(RAX, 0);
                return;
            }
            if (name == "is_done") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_once_is_done");
                return;
            }
            unsupported(e->loc, "Once has no method '" + name + "'");
        }

        unsupported(e->loc, "no builtin method '" + name + "' on type '" +
                                typeToString(rt) + "'");
    }

    // Built-in Option/Result methods: is_some/is_none/is_ok/is_err,
    // unwrap/unwrap_err, unwrap_or, expect, and the closure-taking
    // map/and_then/map_err (Option: map, and_then; Result: map, map_err).
    void emitOptionResultMethod(const ExprPtr& e, const TypePtr& rt, const std::string& name) {
        bool isResult = (rt->edef == sem_.result_def);
        auto need = [&](size_t n) {
            if (e->args.size() != n) {
                unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                        " argument(s), got " + std::to_string(e->args.size()));
            }
        };
        if (rt->args.empty() || (isResult && rt->args.size() < 2)) {
            unsupported(e->loc, "internal error: Option/Result type is missing type arguments");
        }
        TypePtr T = concrete(rt->args[0]);
        TypePtr ErrT = isResult ? concrete(rt->args[1]) : nullptr;
        requireValueType(rt, e->loc, "method receiver");
        if (name == "is_some" || name == "is_none" || name == "is_ok" || name == "is_err") {
            need(0);
            evalExpr(e->a);
            a_.mov(RAX, Mem::at(RAX, 0));
            a_.test(RAX, RAX);
            bool wantZero = (name == "is_some" || name == "is_ok");
            a_.setcc(wantZero ? E : NE, RAX);
            a_.movzx8(RAX, RAX);
            return;
        }
        if (name == "unwrap" || name == "unwrap_err") {
            need(0);
            if (name == "unwrap_err" && !isResult) {
                unsupported(e->loc, "unwrap_err() is only available on Result");
            }
            int ptrSlot = allocSlot();
            evalExpr(e->a);
            a_.mov(slotMem(ptrSlot), RAX);
            std::string ok = newLabel("unwrap_ok");
            a_.mov(R8, slotMem(ptrSlot));
            a_.mov(RAX, Mem::at(R8, 0));
            if (name == "unwrap") {
                a_.cmpImm(RAX, 0);
                a_.jcc(E, ok);
                loadStrChars(RDI, isResult ? rt_.msgUnwrapErr : rt_.msgUnwrapNone);
                a_.call("h_rt_panic");
            } else {
                a_.cmpImm(RAX, 1);
                a_.jcc(E, ok);
                loadStrChars(RDI, rt_.msgUnwrapErrOnOk);
                a_.call("h_rt_panic");
            }
            a_.bind(ok);
            a_.mov(R8, slotMem(ptrSlot));
            a_.mov(RAX, Mem::at(R8, 8));
            TypePtr payload = (name == "unwrap") ? T : ErrT;
            if (!payload) unsupported(e->loc, "internal error: missing Option/Result payload type");
            maybeCloneValue(payload);
            if (isFloatType(payload)) a_.movqToXmm(XMM0, RAX);
            return;
        }
        if (name == "unwrap_or") {
            need(1);
            int ptrSlot = allocSlot();
            evalExpr(e->a);
            a_.mov(slotMem(ptrSlot), RAX);
            int defSlot = allocSlot();
            // The default argument is evaluated eagerly (H semantics; matches
            // the ARM64 backend), and owned as a value.
            evalExpr(e->args[0]);
            maybeCloneValue(T);
            storeResult(defSlot, T);
            std::string someL = newLabel("unw_or_some");
            std::string doneL = newLabel("unw_or_done");
            a_.mov(R8, slotMem(ptrSlot));
            a_.mov(RAX, Mem::at(R8, 0));
            a_.test(RAX, RAX);
            a_.jcc(E, someL);
            a_.mov(RAX, slotMem(defSlot));
            a_.jmp(doneL);
            a_.bind(someL);
            a_.mov(R8, slotMem(ptrSlot));
            a_.mov(RAX, Mem::at(R8, 8));
            maybeCloneValue(T);
            a_.bind(doneL);
            if (isFloatType(T)) a_.movqToXmm(XMM0, RAX);
            return;
        }
        if (name == "expect") {
            need(1);
            int ptrSlot = allocSlot();
            evalExpr(e->a);
            a_.mov(slotMem(ptrSlot), RAX);
            int msgSlot = allocSlot();
            evalExpr(e->args[0]);
            a_.mov(slotMem(msgSlot), RAX);
            std::string ok = newLabel("expect_ok");
            a_.mov(R8, slotMem(ptrSlot));
            a_.mov(RAX, Mem::at(R8, 0));
            a_.test(RAX, RAX);
            a_.jcc(E, ok);
            a_.mov(RDI, slotMem(msgSlot));
            a_.call("h_rt_panic");
            a_.bind(ok);
            a_.mov(R8, slotMem(ptrSlot));
            a_.mov(RAX, Mem::at(R8, 8));
            maybeCloneValue(T);
            if (isFloatType(T)) a_.movqToXmm(XMM0, RAX);
            return;
        }
        if (name == "map" || name == "and_then" || name == "map_err") {
            need(1);
            bool isErrMap = (name == "map_err");
            if (isErrMap && !isResult) {
                unsupported(e->loc, "map_err() is only available on Result");
            }
            if (name == "and_then" && isResult) {
                unsupported(e->loc, "and_then() is only available on Option");
            }
            TypePtr resultEnum = concrete(e->type);
            if (!resultEnum || resultEnum->kind != TypeKind::Enum || !resultEnum->edef ||
                (isResult ? resultEnum->edef != sem_.result_def
                          : resultEnum->edef != sem_.option_def)) {
                unsupported(e->loc, "method '" + name +
                                        "' result type is not supported by the x64 backend yet");
            }
            TypePtr ft = concrete(e->args[0] ? e->args[0]->type : nullptr);
            if (!ft || ft->kind != TypeKind::Function) {
                unsupported(e->loc, "method '" + name + "' expects a function value");
            }
            TypePtr srcPayload = isErrMap ? ErrT : T;
            TypePtr dstPayload;
            if (name != "and_then") {
                if (resultEnum->args.empty() || (isErrMap && resultEnum->args.size() < 2)) {
                    unsupported(e->loc, "internal error: Option/Result type is missing type arguments");
                }
                dstPayload = isErrMap ? concrete(resultEnum->args[1])
                                      : concrete(resultEnum->args[0]);
            }
            requireValueType(srcPayload, e->loc, "closure argument");
            if (dstPayload) requireValueType(dstPayload, e->loc, "closure result");
            int ptrSlot = allocSlot();
            evalExpr(e->a);
            a_.mov(slotMem(ptrSlot), RAX);
            int clSlot = allocSlot();
            evalExpr(e->args[0]);
            a_.mov(slotMem(clSlot), RAX);
            std::string firstL = newLabel("optmap_first");
            std::string doneL = newLabel("optmap_done");
            a_.mov(R8, slotMem(ptrSlot));
            a_.mov(RAX, Mem::at(R8, 0));
            a_.test(RAX, RAX);
            a_.jcc(E, firstL);
            // tag 1: None (Option) / Err (Result)
            if (name == "and_then") {
                emitMakeTagged(1, -1);
            } else if (isErrMap) {
                // map_err on Err: call f(payload E), build Err(result)
                int eSlot = allocSlot();
                a_.mov(R8, slotMem(ptrSlot));
                a_.mov(RAX, Mem::at(R8, 8));
                a_.mov(slotMem(eSlot), RAX);
                emitClosureCallWithArgSlots(clSlot, {srcPayload}, {eSlot}, e->loc);
                int resSlot = allocSlot();
                storeResult(resSlot, dstPayload);
                emitMakeTagged(1, resSlot);
            } else if (isResult) {
                // Result.map on Err: propagate the cloned error payload.
                int eSlot = allocSlot();
                a_.mov(R8, slotMem(ptrSlot));
                a_.mov(RAX, Mem::at(R8, 8));
                maybeCloneValue(ErrT);
                a_.mov(slotMem(eSlot), RAX);
                emitMakeTagged(1, eSlot);
            } else {
                // Option.map on None.
                emitMakeTagged(1, -1);
            }
            a_.jmp(doneL);
            a_.bind(firstL);
            // tag 0: Some (Option) / Ok (Result)
            if (name == "and_then") {
                // f(payload) already returns an Option<U>; pass it through.
                int tSlot = allocSlot();
                a_.mov(R8, slotMem(ptrSlot));
                a_.mov(RAX, Mem::at(R8, 8));
                a_.mov(slotMem(tSlot), RAX);
                emitClosureCallWithArgSlots(clSlot, {srcPayload}, {tSlot}, e->loc);
            } else if (isErrMap) {
                // map_err on Ok: propagate the cloned Ok payload.
                int tSlot = allocSlot();
                a_.mov(R8, slotMem(ptrSlot));
                a_.mov(RAX, Mem::at(R8, 8));
                maybeCloneValue(T);
                a_.mov(slotMem(tSlot), RAX);
                emitMakeTagged(0, tSlot);
            } else {
                int srcSlot = allocSlot();
                a_.mov(R8, slotMem(ptrSlot));
                a_.mov(RAX, Mem::at(R8, 8));
                a_.mov(slotMem(srcSlot), RAX);
                emitClosureCallWithArgSlots(clSlot, {srcPayload}, {srcSlot}, e->loc);
                int resSlot = allocSlot();
                storeResult(resSlot, dstPayload);
                emitMakeTagged(0, resSlot);
            }
            a_.bind(doneL);
            return;
        }
        unsupported(e->loc, "method '" + name +
                                "' on Option/Result is not supported by the x64 backend yet");
    }

    // Array higher-order methods: map/filter/reduce/any/all/find.  The array
    // expression is evaluated once and its length snapshotted (like the ARM64
    // backend); the closure is evaluated once after the receiver; elements are
    // passed by value (aggregates cloned at the call boundary).  filter/find
    // clone retained elements into the result; reduce starts from an owned
    // copy of its initial accumulator.
    void emitArrayHof(const ExprPtr& e, const TypePtr& recvT, const std::string& name) {
        TypePtr T = concrete(recvT->args.empty() ? nullptr : recvT->args[0]);
        TypePtr resultT = concrete(e->type);
        if (!T) unsupported(e->loc, "internal error: array element type is unknown");
        requireValueType(T, e->loc, "array element");
        auto need = [&](size_t n) {
            if (e->args.size() != n) {
                unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                        " argument(s), got " + std::to_string(e->args.size()));
            }
        };
        int arrSlot = allocSlot();
        evalExpr(e->a);
        a_.mov(slotMem(arrSlot), RAX);
        int lenSlot = allocSlot();
        a_.mov(R8, slotMem(arrSlot));
        a_.mov(R9, Mem::at(R8, 0));
        a_.mov(slotMem(lenSlot), R9);
        int idxSlot = allocSlot();
        a_.movImm(RAX, 0);
        a_.mov(slotMem(idxSlot), RAX);
        int eSlot = allocSlot();
        int clSlot = allocSlot();
        auto loadElem = [&]() {
            a_.mov(R8, slotMem(arrSlot));
            a_.mov(R10, slotMem(idxSlot));
            a_.mov(RAX, Mem::indexed(R8, R10, 8, 16));
            a_.mov(slotMem(eSlot), RAX);
        };
        auto nextIter = [&]() {
            a_.mov(R9, slotMem(idxSlot));
            a_.inc(R9);
            a_.mov(slotMem(idxSlot), R9);
        };
        if (name == "map") {
            need(1);
            if (!resultT || resultT->kind != TypeKind::Array || resultT->args.empty()) {
                unsupported(e->loc, "map() result type is not supported by the x64 backend yet");
            }
            TypePtr U = concrete(resultT->args[0]);
            requireValueType(U, e->loc, "map result element");
            evalExpr(e->args[0]);
            a_.mov(slotMem(clSlot), RAX);
            int dstSlot = allocSlot();
            a_.mov(RDI, slotMem(lenSlot));
            a_.call("h_rt_arr_new");
            a_.mov(slotMem(dstSlot), RAX);
            a_.mov(R8, slotMem(dstSlot));
            a_.mov(R9, slotMem(lenSlot));
            a_.mov(Mem::at(R8, 0), R9);  // dst.len = snapshot length
            std::string loop = newLabel("arr_map");
            std::string done = newLabel("arr_map_done");
            a_.bind(loop);
            a_.mov(R9, slotMem(idxSlot));
            a_.mov(R10, slotMem(lenSlot));
            a_.cmp(R9, R10);
            a_.jcc(AE, done);
            loadElem();
            emitClosureCallWithArgSlots(clSlot, {T}, {eSlot}, e->loc);
            if (isFloatType(U)) {
                a_.movqFromXmm(R11, XMM0);
            } else {
                a_.mov(R11, RAX);
            }
            a_.mov(R8, slotMem(dstSlot));
            a_.mov(R10, slotMem(idxSlot));
            a_.mov(Mem::indexed(R8, R10, 8, 16), R11);
            nextIter();
            a_.jmp(loop);
            a_.bind(done);
            a_.mov(RAX, slotMem(dstSlot));
            return;
        }
        if (name == "filter") {
            need(1);
            evalExpr(e->args[0]);
            a_.mov(slotMem(clSlot), RAX);
            int dstSlot = allocSlot();
            a_.movImm(RDI, 0);
            a_.call("h_rt_arr_new");
            a_.mov(slotMem(dstSlot), RAX);
            std::string loop = newLabel("arr_filter");
            std::string skip = newLabel("arr_filter_skip");
            std::string done = newLabel("arr_filter_done");
            a_.bind(loop);
            a_.mov(R9, slotMem(idxSlot));
            a_.mov(R10, slotMem(lenSlot));
            a_.cmp(R9, R10);
            a_.jcc(AE, done);
            loadElem();
            emitClosureCallWithArgSlots(clSlot, {T}, {eSlot}, e->loc);
            a_.test(RAX, RAX);
            a_.jcc(E, skip);
            a_.mov(RAX, slotMem(eSlot));
            maybeCloneValue(T);
            a_.mov(RSI, RAX);
            a_.mov(RDI, slotMem(dstSlot));
            a_.call("h_rt_arr_push");
            a_.mov(slotMem(dstSlot), RAX);
            a_.bind(skip);
            nextIter();
            a_.jmp(loop);
            a_.bind(done);
            a_.mov(RAX, slotMem(dstSlot));
            return;
        }
        if (name == "reduce") {
            need(2);
            TypePtr U = resultT;
            if (!U || U->kind == TypeKind::Never) {
                unsupported(e->loc, "reduce() result type is not supported by the x64 backend yet");
            }
            requireValueType(U, e->loc, "reduce result");
            int accSlot = allocSlot();
            evalExpr(e->args[0]);
            maybeCloneValue(U);
            storeResult(accSlot, U);
            evalExpr(e->args[1]);
            a_.mov(slotMem(clSlot), RAX);
            std::string loop = newLabel("arr_reduce");
            std::string done = newLabel("arr_reduce_done");
            a_.bind(loop);
            a_.mov(R9, slotMem(idxSlot));
            a_.mov(R10, slotMem(lenSlot));
            a_.cmp(R9, R10);
            a_.jcc(AE, done);
            loadElem();
            emitClosureCallWithArgSlots(clSlot, {U, T}, {accSlot, eSlot}, e->loc);
            storeResult(accSlot, U);
            nextIter();
            a_.jmp(loop);
            a_.bind(done);
            if (isFloatType(U)) {
                a_.mov(R11, slotMem(accSlot));
                a_.movqToXmm(XMM0, R11);
            } else {
                a_.mov(RAX, slotMem(accSlot));
            }
            return;
        }
        if (name == "any" || name == "all") {
            need(1);
            evalExpr(e->args[0]);
            a_.mov(slotMem(clSlot), RAX);
            std::string loop = newLabel("arr_any");
            std::string trueL = newLabel("arr_any_true");
            std::string falseL = newLabel("arr_any_false");
            std::string done = newLabel("arr_any_done");
            a_.bind(loop);
            a_.mov(R9, slotMem(idxSlot));
            a_.mov(R10, slotMem(lenSlot));
            a_.cmp(R9, R10);
            a_.jcc(AE, name == "any" ? falseL : trueL);
            loadElem();
            emitClosureCallWithArgSlots(clSlot, {T}, {eSlot}, e->loc);
            a_.test(RAX, RAX);
            if (name == "any") {
                a_.jcc(NE, trueL);
            } else {
                a_.jcc(E, falseL);
            }
            nextIter();
            a_.jmp(loop);
            a_.bind(trueL);
            a_.movImm(RAX, 1);
            a_.jmp(done);
            a_.bind(falseL);
            a_.movImm(RAX, 0);
            a_.bind(done);
            return;
        }
        // find
        need(1);
        if (!resultT || resultT->kind != TypeKind::Enum || resultT->edef != sem_.option_def) {
            unsupported(e->loc, "find() result type is not supported by the x64 backend yet");
        }
        evalExpr(e->args[0]);
        a_.mov(slotMem(clSlot), RAX);
        int valSlot = allocSlot();
        std::string loop = newLabel("arr_find");
        std::string found = newLabel("arr_find_found");
        std::string notFound = newLabel("arr_find_none");
        std::string done = newLabel("arr_find_done");
        a_.bind(loop);
        a_.mov(R9, slotMem(idxSlot));
        a_.mov(R10, slotMem(lenSlot));
        a_.cmp(R9, R10);
        a_.jcc(AE, notFound);
        loadElem();
        emitClosureCallWithArgSlots(clSlot, {T}, {eSlot}, e->loc);
        a_.test(RAX, RAX);
        a_.jcc(NE, found);
        nextIter();
        a_.jmp(loop);
        a_.bind(found);
        a_.mov(RAX, slotMem(eSlot));
        maybeCloneValue(T);
        a_.mov(slotMem(valSlot), RAX);
        a_.mov(RDI, slotMem(valSlot));
        a_.call("h_rt_option_some");
        a_.jmp(done);
        a_.bind(notFound);
        a_.call("h_rt_option_none");
        a_.bind(done);
    }

    // Built-in Map methods: len, is_empty, insert, get, contains_key, remove,
    // clear, keys, values.  Semantics mirror ARM64: insert uses set semantics
    // (replaces the value, keeps the stored key slot and position); get
    // returns Option<V> with an aggregate payload deep-cloned; remove moves
    // ownership of the removed value into Some (no clone); keys/values return
    // fresh arrays (aggregate values cloned).
    void emitMapMethod(const ExprPtr& e, const TypePtr& rt, const std::string& name) {
        if (rt->args.size() < 2) {
            unsupported(e->loc, "internal error: map type is missing type arguments");
        }
        TypePtr K = concrete(rt->args[0]);
        TypePtr V = concrete(rt->args[1]);
        requireValueType(K, e->loc, "map key");
        requireValueType(V, e->loc, "map value");
        std::string eq = ensureEqHelper(K);
        auto need = [&](size_t n) {
            if (e->args.size() != n) {
                unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                        " argument(s), got " + std::to_string(e->args.size()));
            }
        };
        auto evalMap = [&]() -> int {
            int s = allocSlot();
            evalExpr(e->a);
            a_.mov(slotMem(s), RAX);
            return s;
        };
        auto evalKeySlot = [&](const ExprPtr& ke) -> int {
            int s = allocSlot();
            evalExpr(ke);
            maybeCloneValue(K);
            if (isFloatType(K)) {
                a_.movqFromXmm(R11, XMM0);
                a_.mov(slotMem(s), R11);
            } else {
                if (!K || K->kind == TypeKind::Unit || K->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                a_.mov(slotMem(s), RAX);
            }
            return s;
        };
        if (name == "len") {
            need(0);
            evalMap();
            a_.mov(RDI, RAX);
            a_.call("h_rt_map_len");
            return;
        }
        if (name == "is_empty") {
            need(0);
            evalMap();
            a_.mov(RDI, RAX);
            a_.call("h_rt_map_len");
            a_.test(RAX, RAX);
            a_.setcc(E, RAX);
            a_.movzx8(RAX, RAX);
            return;
        }
        if (name == "insert") {
            need(2);
            int mapSlot = evalMap();
            int keySlot = evalKeySlot(e->args[0]);
            evalExpr(e->args[1]);
            maybeCloneValue(V);
            int valSlot = allocSlot();
            if (isFloatType(V)) {
                a_.movqFromXmm(R11, XMM0);
                a_.mov(slotMem(valSlot), R11);
            } else {
                if (!V || V->kind == TypeKind::Unit || V->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                a_.mov(slotMem(valSlot), RAX);
            }
            a_.mov(RDI, slotMem(mapSlot));
            a_.mov(RSI, slotMem(keySlot));
            a_.mov(RDX, slotMem(valSlot));
            a_.movAbs(RCX, eq);
            a_.call("h_rt_map_set");
            a_.movImm(RAX, 0);
            return;
        }
        if (name == "contains_key") {
            need(1);
            int mapSlot = evalMap();
            int keySlot = evalKeySlot(e->args[0]);
            a_.mov(RDI, slotMem(mapSlot));
            a_.mov(RSI, slotMem(keySlot));
            a_.movAbs(RDX, eq);
            a_.call("h_rt_map_contains");
            return;
        }
        if (name == "clear") {
            need(0);
            evalMap();
            a_.mov(RDI, RAX);
            a_.call("h_rt_map_clear");
            a_.movImm(RAX, 0);
            return;
        }
        if (name == "keys" || name == "values") {
            need(0);
            int mapSlot = evalMap();
            TypePtr et = (name == "keys") ? K : V;
            std::string cl = needsClone(et) ? ensureCloneHelper(et) : "";
            a_.mov(RDI, slotMem(mapSlot));
            if (cl.empty()) {
                a_.movImm(RSI, 0);
            } else {
                a_.movAbs(RSI, cl);
            }
            a_.call(name == "keys" ? "h_rt_map_keys" : "h_rt_map_values");
            return;
        }
        if (name == "get") {
            need(1);
            int mapSlot = evalMap();
            int keySlot = evalKeySlot(e->args[0]);
            a_.mov(RDI, slotMem(mapSlot));
            a_.mov(RSI, slotMem(keySlot));
            a_.movAbs(RDX, eq);
            a_.call("h_rt_map_get");
            int valSlot = allocSlot();
            a_.mov(slotMem(valSlot), RAX);
            std::string foundL = newLabel("mapget_found");
            std::string doneL = newLabel("mapget_done");
            a_.test(RDX, RDX);
            a_.jcc(NE, foundL);
            emitMakeTagged(1, -1);
            a_.jmp(doneL);
            a_.bind(foundL);
            if (needsClone(V)) {
                a_.mov(RDI, slotMem(valSlot));
                std::string cl = ensureCloneHelper(V);
                a_.call(cl);
                a_.mov(slotMem(valSlot), RAX);
            }
            emitMakeTagged(0, valSlot);
            a_.bind(doneL);
            return;
        }
        if (name == "remove") {
            need(1);
            int mapSlot = evalMap();
            int keySlot = evalKeySlot(e->args[0]);
            a_.mov(RDI, slotMem(mapSlot));
            a_.mov(RSI, slotMem(keySlot));
            a_.movAbs(RDX, eq);
            a_.call("h_rt_map_remove");
            int valSlot = allocSlot();
            a_.mov(slotMem(valSlot), RAX);
            std::string foundL = newLabel("maprm_found");
            std::string doneL = newLabel("maprm_done");
            a_.test(RDX, RDX);
            a_.jcc(NE, foundL);
            emitMakeTagged(1, -1);
            a_.jmp(doneL);
            a_.bind(foundL);
            emitMakeTagged(0, valSlot);
            a_.bind(doneL);
            return;
        }
        if (name == "keys_iter" || name == "values_iter" || name == "iter" ||
            name == "into_iter") {
            need(0);
            int mapSlot = evalMap();
            // Map iterators are snapshots: h_rt_map_keys/values build fresh
            // arrays of deep-cloned keys/values, so later map mutations
            // cannot affect an iterator that was already created.
            auto mapArray = [&](bool keys) -> int {
                TypePtr et = keys ? K : V;
                std::string cl = needsClone(et) ? ensureCloneHelper(et) : "";
                a_.mov(RDI, slotMem(mapSlot));
                if (cl.empty()) {
                    a_.movImm(RSI, 0);
                } else {
                    a_.movAbs(RSI, cl);
                }
                a_.call(keys ? "h_rt_map_keys" : "h_rt_map_values");
                int arrSlot = allocSlot();
                a_.mov(slotMem(arrSlot), RAX);
                return arrSlot;
            };
            if (name == "keys_iter") {
                int arrSlot = mapArray(true);
                int node = emitMakeArrayIterNode(K, arrSlot);
                a_.mov(RAX, slotMem(node));
                return;
            }
            if (name == "values_iter") {
                int arrSlot = mapArray(false);
                int node = emitMakeArrayIterNode(V, arrSlot);
                a_.mov(RAX, slotMem(node));
                return;
            }
            int kArr = mapArray(true);
            int vArr = mapArray(false);
            int kNode = emitMakeArrayIterNode(K, kArr);
            int vNode = emitMakeArrayIterNode(V, vArr);
            TypePtr pairT = concrete(e->type)->args.empty()
                                ? nullptr
                                : concrete(concrete(e->type)->args[0]);
            if (!pairT) unsupported(e->loc, "internal error: map iter result type is unknown");
            requireValueType(pairT, e->loc, "map iterator element");
            IterSpec spec;
            spec.kind = IterSpec::Kind::Zip;
            spec.elem = pairT;
            spec.inner = K;
            spec.second = V;
            auto labels = ensureIterHelpers(spec);
            int node = allocIterNode(32, labels.first, labels.second);
            a_.mov(R8, slotMem(kNode));
            a_.mov(R9, slotMem(node));
            a_.mov(Mem::at(R9, 16), R8);
            a_.mov(R8, slotMem(vNode));
            a_.mov(Mem::at(R9, 24), R8);
            a_.mov(RAX, slotMem(node));
            return;
        }
        unsupported(e->loc, "Map method '" + name + "' is not supported by the x64 backend yet");
    }

    // Builtin Set<T> methods (mirrors ARM64 emitSetMethod). The element type
    // T drives equality and clone callbacks; insert/contains/remove evaluate
    // the receiver first, then the element (owned, aggregates deep-cloned).
    void emitSetMethod(const ExprPtr& e, const TypePtr& rt, const std::string& name) {
        if (rt->args.empty()) {
            unsupported(e->loc, "internal error: Set method without an element type");
        }
        TypePtr T = concrete(rt->args[0]);
        requireValueType(T, e->loc, "Set element");
        std::string eq = ensureEqHelper(T);
        std::string cl = needsClone(T) ? ensureCloneHelper(T) : "";
        auto need = [&](size_t n) {
            if (e->args.size() != n) {
                unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                        " argument(s), got " + std::to_string(e->args.size()));
            }
        };
        auto evalSet = [&]() -> int {
            int s = allocSlot();
            evalExpr(e->a);
            a_.mov(slotMem(s), RAX);
            return s;
        };
        auto evalElemSlot = [&](const ExprPtr& ve) -> int {
            int s = allocSlot();
            evalExpr(ve);
            maybeCloneValue(T);
            if (isFloatType(T)) {
                a_.movqFromXmm(R11, XMM0);
                a_.mov(slotMem(s), R11);
            } else {
                if (!T || T->kind == TypeKind::Unit || T->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                a_.mov(slotMem(s), RAX);
            }
            return s;
        };
        if (name == "len") {
            need(0);
            evalSet();
            a_.mov(RDI, RAX);
            a_.call("h_rt_set_len");
            return;
        }
        if (name == "is_empty") {
            need(0);
            evalSet();
            a_.mov(RDI, RAX);
            a_.call("h_rt_set_len");
            a_.test(RAX, RAX);
            a_.setcc(E, RAX);
            a_.movzx8(RAX, RAX);
            return;
        }
        if (name == "insert") {
            need(1);
            int setSlot = evalSet();
            int elemSlot = evalElemSlot(e->args[0]);
            a_.mov(RDI, slotMem(setSlot));
            a_.mov(RSI, slotMem(elemSlot));
            a_.movAbs(RDX, eq);
            a_.call("h_rt_set_insert");  // RAX = 1 when newly inserted
            return;
        }
        if (name == "contains") {
            need(1);
            int setSlot = evalSet();
            int elemSlot = evalElemSlot(e->args[0]);
            a_.mov(RDI, slotMem(setSlot));
            a_.mov(RSI, slotMem(elemSlot));
            a_.movAbs(RDX, eq);
            a_.call("h_rt_set_contains");
            return;
        }
        if (name == "remove") {
            need(1);
            int setSlot = evalSet();
            int elemSlot = evalElemSlot(e->args[0]);
            a_.mov(RDI, slotMem(setSlot));
            a_.mov(RSI, slotMem(elemSlot));
            a_.movAbs(RDX, eq);
            a_.call("h_rt_set_remove");  // RAX = 1 when removed
            return;
        }
        if (name == "clear") {
            need(0);
            evalSet();
            a_.mov(RDI, RAX);
            a_.call("h_rt_set_clear");
            a_.movImm(RAX, 0);
            return;
        }
        if (name == "values") {
            need(0);
            int setSlot = evalSet();
            a_.mov(RDI, slotMem(setSlot));
            if (cl.empty()) {
                a_.movImm(RSI, 0);
            } else {
                a_.movAbs(RSI, cl);
            }
            a_.call("h_rt_set_values");
            return;
        }
        if (name == "iter" || name == "into_iter") {
            need(0);
            int setSlot = evalSet();
            // Snapshot: values() deep-clones borrowed elements, so later set
            // mutations cannot affect an iterator that was already created.
            a_.mov(RDI, slotMem(setSlot));
            if (cl.empty()) {
                a_.movImm(RSI, 0);
            } else {
                a_.movAbs(RSI, cl);
            }
            a_.call("h_rt_set_values");
            int arrSlot = allocSlot();
            a_.mov(slotMem(arrSlot), RAX);
            int node = emitMakeArrayIterNode(T, arrSlot);
            a_.mov(RAX, slotMem(node));
            return;
        }
        unsupported(e->loc, "Set method '" + name + "' is not supported by the x64 backend yet");
    }

    // ------------------------------------------------------------------
    // Iterator protocol (`Iterator<T>`, adapters, consumers)
    // ------------------------------------------------------------------
    // Mirrors the ARM64 backend (native_codegen.cpp emitIteratorMethod and
    // helpers).  An iterator value is a pointer to a heap-allocated
    // state-machine node:
    //
    //   node[0]  next_fn(node = RDI)  -> RAX = element bits, RDX = has_value
    //   node[8]  clone_fn(node = RDI) -> RAX = deep copy of the node
    //   node[16..] kind-specific state; every field is an 8-byte H value slot
    //              (Float elements travel as raw IEEE-754 bit patterns).
    //
    // `next_fn` returns an owned element value: leaf iterators (array / map /
    // string / range) clone aggregates out of the state they keep, adapters
    // pass the value along or move it into the IterPair/Indexed struct they
    // build.  `clone_fn` deep-copies child iterators and owned arrays
    // (closures are immutable and shared).  Every node is therefore an
    // independent value, which is what gives iterator values H value
    // semantics on binding, copying, capture and storage in aggregates.
    struct IterSpec {
        enum class Kind { Array, Range, String, Map, Filter, FilterMap, Take, Skip, Zip, Enumerate, Chain };
        Kind kind = Kind::Array;
        TypePtr elem;    // yielded element type T
        TypePtr inner;   // array element / child element / map key
        TypePtr second;  // zip right element / map value
    };

    std::unordered_map<std::string, std::pair<std::string, std::string>> iterHelpers_;

    std::string iterSpecKey(const IterSpec& spec) const {
        std::string tag;
        switch (spec.kind) {
            case IterSpec::Kind::Array: tag = "A"; break;
            case IterSpec::Kind::Range: tag = "R"; break;
            case IterSpec::Kind::String: tag = "S"; break;
            case IterSpec::Kind::Map: tag = "M"; break;
            case IterSpec::Kind::Filter: tag = "F"; break;
            case IterSpec::Kind::FilterMap: tag = "FM"; break;
            case IterSpec::Kind::Take: tag = "T"; break;
            case IterSpec::Kind::Skip: tag = "K"; break;
            case IterSpec::Kind::Zip: tag = "Z"; break;
            case IterSpec::Kind::Enumerate: tag = "E"; break;
            case IterSpec::Kind::Chain: tag = "C"; break;
        }
        auto m = [&](const TypePtr& t) { return t ? typeKey(t) : std::string("z"); };
        return tag + "_" + m(spec.elem) + "_" + m(spec.inner) + "_" + m(spec.second);
    }

    std::pair<std::string, std::string> ensureIterHelpers(const IterSpec& specIn) {
        IterSpec spec = specIn;
        spec.elem = concrete(spec.elem);
        spec.inner = concrete(spec.inner);
        spec.second = concrete(spec.second);
        checkInstantiationType(spec.elem, SourceLoc{}, "iterator element");
        checkInstantiationType(spec.inner, SourceLoc{}, "iterator element");
        checkInstantiationType(spec.second, SourceLoc{}, "iterator element");
        std::string key = iterSpecKey(spec);
        auto it = iterHelpers_.find(key);
        if (it != iterHelpers_.end()) return it->second;
        int nextId = nextHelperId_++;
        int cloneId = nextHelperId_++;
        std::pair<std::string, std::string> labels{
            ".x64itn_" + std::to_string(nextId),
            ".x64itc_" + std::to_string(cloneId)};
        iterHelpers_[key] = labels;
        pushWork([this, spec, labels]() { emitIterNext(spec, labels.first); });
        pushWork([this, spec, labels]() { emitIterClone(spec, labels.second); });
        return labels;
    }

    int allocIterNode(size_t bytes, const std::string& nextLabel,
                      const std::string& cloneLabel) {
        a_.movImm(RDI, static_cast<uint64_t>(bytes));
        a_.call("h_rt_alloc");
        int slot = allocSlot();
        a_.mov(slotMem(slot), RAX);
        a_.movAbs(RCX, nextLabel);
        a_.mov(R8, slotMem(slot));
        a_.mov(Mem::at(R8, 0), RCX);
        a_.movAbs(RCX, cloneLabel);
        a_.mov(R8, slotMem(slot));
        a_.mov(Mem::at(R8, 8), RCX);
        return slot;
    }

    int emitMakeArrayIterNode(const TypePtr& elemT, int arrSlot) {
        TypePtr et = concrete(elemT);
        IterSpec spec;
        spec.kind = IterSpec::Kind::Array;
        spec.elem = et;
        spec.inner = et;
        auto labels = ensureIterHelpers(spec);
        int node = allocIterNode(32, labels.first, labels.second);
        a_.mov(R8, slotMem(arrSlot));
        a_.mov(R9, slotMem(node));
        a_.mov(Mem::at(R9, 16), R8);
        a_.movImm(R10, 0);
        a_.mov(Mem::at(R9, 24), R10);
        return node;
    }

    int emitMakeStringIterNode(int strSlot) {
        TypePtr st = makePrimType(TypeKind::String);
        IterSpec spec;
        spec.kind = IterSpec::Kind::String;
        spec.elem = st;
        spec.inner = st;
        auto labels = ensureIterHelpers(spec);
        int node = allocIterNode(40, labels.first, labels.second);
        a_.mov(R8, slotMem(strSlot));
        a_.mov(R9, slotMem(node));
        a_.mov(Mem::at(R9, 16), R8);
        a_.mov(R10, Mem::at(R8, -8));  // String length at [ptr - 8]
        a_.mov(Mem::at(R9, 24), R10);
        a_.movImm(R10, 0);
        a_.mov(Mem::at(R9, 32), R10);
        return node;
    }

    void emitRangeIter(const ExprPtr& e) {
        // `(lo..hi).iter()` / `(lo..=hi).iter()`: the Range expression itself
        // is never a first-class value; its bounds are evaluated left-to-right
        // and stored in a fresh RangeIter node.
        ExprPtr r = e->a;
        int startSlot = allocSlot();
        evalExpr(r->a);
        a_.mov(slotMem(startSlot), RAX);
        int endSlot = allocSlot();
        evalExpr(r->b);
        a_.mov(slotMem(endSlot), RAX);
        TypePtr it = makePrimType(TypeKind::Int);
        IterSpec spec;
        spec.kind = IterSpec::Kind::Range;
        spec.elem = it;
        spec.inner = it;
        auto labels = ensureIterHelpers(spec);
        int node = allocIterNode(48, labels.first, labels.second);
        a_.mov(R8, slotMem(startSlot));
        a_.mov(R9, slotMem(node));
        a_.mov(Mem::at(R9, 16), R8);
        a_.mov(R8, slotMem(endSlot));
        a_.mov(Mem::at(R9, 24), R8);
        a_.movImm(R10, r->inclusive ? 1 : 0);
        a_.mov(Mem::at(R9, 32), R10);
        a_.movImm(R10, 0);
        a_.mov(Mem::at(R9, 40), R10);
        a_.mov(RAX, slotMem(node));
    }

    // Call node->next_fn.  Returns the owned element bits in RAX and a has-
    // value flag (0/1) in RDX.
    void emitIterNextCall(int nodeSlot) {
        a_.mov(RDI, slotMem(nodeSlot));
        a_.mov(RAX, Mem::at(RDI, 0));
        a_.callReg(RAX);
    }

    // Build Option<T> from RAX = element bits and RDX = has_value.
    void emitOptionFromNextBits() {
        int valSlot = allocSlot();
        a_.mov(slotMem(valSlot), RAX);
        std::string noneL = newLabel("itopt_none");
        std::string doneL = newLabel("itopt_done");
        a_.test(RDX, RDX);
        a_.jcc(E, noneL);
        a_.mov(RDI, slotMem(valSlot));
        a_.call("h_rt_option_some");
        a_.jmp(doneL);
        a_.bind(noneL);
        a_.call("h_rt_option_none");
        a_.bind(doneL);
    }

    // Evaluate an expression as an owned value: places (and fresh values) are
    // deep-cloned via the type's helper.  For iterator values cloning a fresh
    // node is semantically equivalent (nodes carry no observable identity),
    // so the conservative clone matches ARM64's evalOwned snapshot rules.
    void evalOwnedValue(const ExprPtr& e, const TypePtr& t) {
        evalExpr(e);
        maybeCloneValue(t);
    }

    int emitIterCollectToArraySlot(int nodeSlot, const TypePtr& elemT) {
        (void)elemT;
        int arrSlot = allocSlot();
        a_.movImm(RDI, 0);
        a_.call("h_rt_arr_new");
        a_.mov(slotMem(arrSlot), RAX);
        std::string loop = newLabel("it_collect_loop");
        std::string done = newLabel("it_collect_done");
        a_.bind(loop);
        emitIterNextCall(nodeSlot);
        a_.test(RDX, RDX);
        a_.jcc(E, done);
        a_.mov(RSI, RAX);
        a_.mov(RDI, slotMem(arrSlot));
        a_.call("h_rt_arr_push");
        a_.mov(slotMem(arrSlot), RAX);
        a_.jmp(loop);
        a_.bind(done);
        return arrSlot;
    }

    void emitReverseArraySlot(int arrSlot, const TypePtr& elemT) {
        (void)elemT;
        int iSlot = allocSlot();
        int jSlot = allocSlot();
        a_.movImm(RAX, 0);
        a_.mov(slotMem(iSlot), RAX);
        a_.mov(R8, slotMem(arrSlot));
        a_.mov(R9, Mem::at(R8, 0));
        a_.dec(R9);
        a_.mov(slotMem(jSlot), R9);
        std::string loop = newLabel("it_rev_loop");
        std::string done = newLabel("it_rev_done");
        a_.bind(loop);
        a_.mov(R8, slotMem(iSlot));
        a_.mov(R9, slotMem(jSlot));
        a_.cmp(R8, R9);
        a_.jcc(GE, done);
        a_.mov(R10, slotMem(arrSlot));
        a_.mov(RAX, Mem::indexed(R10, R8, 8, 16));
        a_.mov(RDX, Mem::indexed(R10, R9, 8, 16));
        a_.mov(Mem::indexed(R10, R8, 8, 16), RDX);
        a_.mov(Mem::indexed(R10, R9, 8, 16), RAX);
        a_.mov(R8, slotMem(iSlot));
        a_.addImm(R8, 1);
        a_.mov(slotMem(iSlot), R8);
        a_.mov(R9, slotMem(jSlot));
        a_.subImm(R9, 1);
        a_.mov(slotMem(jSlot), R9);
        a_.jmp(loop);
        a_.bind(done);
    }

    void emitIterNext(const IterSpec& spec, const std::string& label) {
        int savedSlots = slots_;
        slots_ = 0;
        a_.bind(label);
        size_t frameAt = helperPrologue();
        int nodeSlot = allocSlot();
        a_.mov(slotMem(nodeSlot), RDI);
        std::string noneL = newLabel("itn_none");
        std::string doneL = newLabel("itn_done");
        auto callNode = [&](int ptrSlot) {
            a_.mov(RDI, slotMem(ptrSlot));
            a_.mov(RAX, Mem::at(RDI, 0));
            a_.callReg(RAX);
        };
        auto nodeField = [&](int off) -> int {
            int s = allocSlot();
            a_.mov(R8, slotMem(nodeSlot));
            a_.mov(RAX, Mem::at(R8, off));
            a_.mov(slotMem(s), RAX);
            return s;
        };
        auto finishYield = [&]() {
            a_.movImm(RDX, 1);
            a_.jmp(doneL);
        };
        switch (spec.kind) {
            case IterSpec::Kind::Array: {
                int arrSlot = nodeField(16);
                int idxSlot = nodeField(24);
                a_.mov(R8, slotMem(idxSlot));
                a_.mov(R9, slotMem(arrSlot));
                a_.mov(R9, Mem::at(R9, 0));
                a_.cmp(R8, R9);
                a_.jcc(GE, noneL);
                a_.mov(R8, slotMem(arrSlot));
                a_.mov(R9, slotMem(idxSlot));
                a_.mov(RAX, Mem::indexed(R8, R9, 8, 16));
                int valSlot = allocSlot();
                a_.mov(slotMem(valSlot), RAX);
                a_.mov(R8, slotMem(idxSlot));
                a_.addImm(R8, 1);
                a_.mov(R9, slotMem(nodeSlot));
                a_.mov(Mem::at(R9, 24), R8);
                a_.mov(RAX, slotMem(valSlot));
                if (spec.inner && needsClone(spec.inner)) maybeCloneValue(spec.inner);
                finishYield();
                break;
            }
            case IterSpec::Kind::Range: {
                int curSlot = nodeField(16);
                int endSlot = nodeField(24);
                int incSlot = nodeField(32);
                int doneSlot = nodeField(40);
                a_.mov(R8, slotMem(doneSlot));
                a_.test(R8, R8);
                a_.jcc(NE, noneL);
                std::string checkL = newLabel("itn_range_check");
                std::string yieldL = newLabel("itn_range_yield");
                a_.mov(R8, slotMem(incSlot));
                a_.test(R8, R8);
                a_.jcc(E, checkL);
                a_.mov(R8, slotMem(curSlot));
                a_.mov(R9, slotMem(endSlot));
                a_.cmp(R8, R9);
                a_.jcc(G, noneL);
                a_.jmp(yieldL);
                a_.bind(checkL);
                a_.mov(R8, slotMem(curSlot));
                a_.mov(R9, slotMem(endSlot));
                a_.cmp(R8, R9);
                a_.jcc(GE, noneL);
                a_.bind(yieldL);
                a_.mov(R8, slotMem(curSlot));
                a_.mov(R9, slotMem(endSlot));
                a_.mov(R10, slotMem(incSlot));
                a_.mov(R11, R8);
                a_.addImm(R11, 1);
                a_.mov(RCX, slotMem(nodeSlot));
                a_.mov(Mem::at(RCX, 16), R11);
                std::string skipDone = newLabel("itn_range_skip_done");
                a_.test(R10, R10);
                a_.jcc(E, skipDone);
                a_.cmp(R8, R9);
                a_.jcc(NE, skipDone);
                // Inclusive range reached its end (possibly INT64_MAX): stop
                // here so the counter can never wrap into a non-empty range.
                a_.movImm(R11, 1);
                a_.mov(Mem::at(RCX, 40), R11);
                a_.bind(skipDone);
                a_.mov(RAX, R8);
                finishYield();
                break;
            }
            case IterSpec::Kind::String: {
                int strSlot = nodeField(16);
                int lenSlot = nodeField(24);
                int idxSlot = nodeField(32);
                a_.mov(R8, slotMem(idxSlot));
                a_.mov(R9, slotMem(lenSlot));
                a_.cmp(R8, R9);
                a_.jcc(GE, noneL);
                a_.mov(R9, slotMem(strSlot));
                a_.mov(R10, slotMem(idxSlot));
                a_.ldrb(RAX, Mem::indexed(R9, R10, 1, 0));
                int byteSlot = allocSlot();
                a_.mov(slotMem(byteSlot), RAX);
                a_.mov(R8, slotMem(idxSlot));
                a_.addImm(R8, 1);
                a_.mov(R9, slotMem(nodeSlot));
                a_.mov(Mem::at(R9, 32), R8);
                a_.movImm(RDI, 9);
                a_.call("h_rt_alloc");
                a_.movImm(R8, 1);
                a_.mov(Mem::at(RAX, 0), R8);
                a_.mov(R9, slotMem(byteSlot));
                a_.strb(R9, Mem::at(RAX, 8));
                a_.addImm(RAX, 8);
                finishYield();
                break;
            }
            case IterSpec::Kind::Map: {
                int childSlot = nodeField(16);
                int clSlot = nodeField(24);
                callNode(childSlot);
                a_.test(RDX, RDX);
                a_.jcc(E, noneL);
                int argSlot = allocSlot();
                a_.mov(slotMem(argSlot), RAX);
                emitClosureCallWithArgSlots(clSlot, {spec.inner}, {argSlot}, SourceLoc{});
                if (isFloatType(spec.elem)) a_.movqFromXmm(RAX, XMM0);
                finishYield();
                break;
            }
            case IterSpec::Kind::Filter: {
                int childSlot = nodeField(16);
                int clSlot = nodeField(24);
                int argSlot = allocSlot();
                std::string loop = newLabel("itn_filt_loop");
                std::string found = newLabel("itn_filt_found");
                a_.bind(loop);
                callNode(childSlot);
                a_.test(RDX, RDX);
                a_.jcc(E, noneL);
                a_.mov(slotMem(argSlot), RAX);
                emitClosureCallWithArgSlots(clSlot, {spec.elem}, {argSlot}, SourceLoc{});
                a_.test(RAX, RAX);
                a_.jcc(NE, found);
                a_.jmp(loop);
                a_.bind(found);
                a_.mov(RAX, slotMem(argSlot));
                finishYield();
                break;
            }
            case IterSpec::Kind::FilterMap: {
                int childSlot = nodeField(16);
                int clSlot = nodeField(24);
                int argSlot = allocSlot();
                std::string loop = newLabel("itn_fmap_loop");
                a_.bind(loop);
                callNode(childSlot);
                a_.test(RDX, RDX);
                a_.jcc(E, noneL);
                a_.mov(slotMem(argSlot), RAX);
                emitClosureCallWithArgSlots(clSlot, {spec.inner}, {argSlot}, SourceLoc{});
                // Option<U>: tag 0 = Some(payload), tag 1 = None.
                a_.mov(R8, Mem::at(RAX, 0));
                a_.test(R8, R8);
                a_.jcc(NE, loop);
                a_.mov(RAX, Mem::at(RAX, 8));
                finishYield();
                break;
            }
            case IterSpec::Kind::Take: {
                int childSlot = nodeField(16);
                int remSlot = nodeField(24);
                a_.mov(R8, slotMem(remSlot));
                a_.cmpImm(R8, 0);
                a_.jcc(LE, noneL);
                callNode(childSlot);
                std::string exhausted = newLabel("itn_take_done");
                a_.test(RDX, RDX);
                a_.jcc(E, exhausted);
                a_.mov(R8, slotMem(remSlot));
                a_.subImm(R8, 1);
                a_.mov(R9, slotMem(nodeSlot));
                a_.mov(Mem::at(R9, 24), R8);
                finishYield();
                a_.bind(exhausted);
                a_.mov(R9, slotMem(nodeSlot));
                a_.movImm(R8, 0);
                a_.mov(Mem::at(R9, 24), R8);
                a_.movImm(RAX, 0);
                a_.movImm(RDX, 0);
                a_.jmp(doneL);
                break;
            }
            case IterSpec::Kind::Skip: {
                int childSlot = nodeField(16);
                int remSlot = nodeField(24);
                std::string loop = newLabel("itn_skip_loop");
                std::string takeL = newLabel("itn_skip_take");
                std::string childDone = newLabel("itn_skip_done");
                a_.bind(loop);
                a_.mov(R8, slotMem(remSlot));
                a_.cmpImm(R8, 0);
                a_.jcc(LE, takeL);
                callNode(childSlot);
                a_.test(RDX, RDX);
                a_.jcc(E, childDone);
                a_.mov(R8, slotMem(remSlot));
                a_.subImm(R8, 1);
                a_.mov(slotMem(remSlot), R8);
                a_.mov(R9, slotMem(nodeSlot));
                a_.mov(Mem::at(R9, 24), R8);
                a_.jmp(loop);
                a_.bind(childDone);
                a_.mov(R9, slotMem(nodeSlot));
                a_.movImm(R8, 0);
                a_.mov(Mem::at(R9, 24), R8);
                a_.movImm(RAX, 0);
                a_.movImm(RDX, 0);
                a_.jmp(doneL);
                a_.bind(takeL);
                callNode(childSlot);
                a_.test(RDX, RDX);
                a_.jcc(E, noneL);
                finishYield();
                break;
            }
            case IterSpec::Kind::Zip: {
                int leftSlot = nodeField(16);
                int rightSlot = nodeField(24);
                callNode(leftSlot);
                a_.test(RDX, RDX);
                a_.jcc(E, noneL);
                int leftVal = allocSlot();
                a_.mov(slotMem(leftVal), RAX);
                callNode(rightSlot);
                a_.test(RDX, RDX);
                a_.jcc(E, noneL);
                int rightVal = allocSlot();
                a_.mov(slotMem(rightVal), RAX);
                a_.movImm(RDI, 16);
                a_.call("h_rt_alloc");
                int pairSlot = allocSlot();
                a_.mov(slotMem(pairSlot), RAX);
                a_.mov(R8, slotMem(pairSlot));
                a_.mov(R9, slotMem(leftVal));
                a_.mov(Mem::at(R8, 0), R9);
                a_.mov(R9, slotMem(rightVal));
                a_.mov(Mem::at(R8, 8), R9);
                a_.mov(RAX, slotMem(pairSlot));
                finishYield();
                break;
            }
            case IterSpec::Kind::Enumerate: {
                int childSlot = nodeField(16);
                callNode(childSlot);
                a_.test(RDX, RDX);
                a_.jcc(E, noneL);
                int valSlot = allocSlot();
                a_.mov(slotMem(valSlot), RAX);
                a_.movImm(RDI, 16);
                a_.call("h_rt_alloc");
                int pairSlot = allocSlot();
                a_.mov(slotMem(pairSlot), RAX);
                a_.mov(R8, slotMem(nodeSlot));
                a_.mov(R9, Mem::at(R8, 24));
                a_.mov(R10, slotMem(pairSlot));
                a_.mov(Mem::at(R10, 0), R9);
                a_.mov(R9, slotMem(valSlot));
                a_.mov(Mem::at(R10, 8), R9);
                a_.mov(R9, Mem::at(R8, 24));
                a_.addImm(R9, 1);
                a_.mov(Mem::at(R8, 24), R9);
                a_.mov(RAX, slotMem(pairSlot));
                finishYield();
                break;
            }
            case IterSpec::Kind::Chain: {
                int firstSlot = nodeField(16);
                int secondSlot = nodeField(24);
                int stateSlot = nodeField(32);
                std::string secondL = newLabel("itn_chain_second");
                std::string hasL = newLabel("itn_chain_has");
                a_.mov(R8, slotMem(stateSlot));
                a_.test(R8, R8);
                a_.jcc(NE, secondL);
                callNode(firstSlot);
                a_.test(RDX, RDX);
                a_.jcc(NE, hasL);
                a_.mov(R8, slotMem(nodeSlot));
                a_.movImm(R9, 1);
                a_.mov(Mem::at(R8, 32), R9);
                a_.bind(secondL);
                callNode(secondSlot);
                a_.test(RDX, RDX);
                a_.jcc(E, noneL);
                a_.bind(hasL);
                finishYield();
                break;
            }
        }
        a_.bind(noneL);
        a_.movImm(RAX, 0);
        a_.movImm(RDX, 0);
        a_.bind(doneL);
        helperEpilogue(frameAt);
        slots_ = savedSlots;
    }

    void emitIterClone(const IterSpec& spec, const std::string& label) {
        int savedSlots = slots_;
        slots_ = 0;
        a_.bind(label);
        size_t frameAt = helperPrologue();
        int srcSlot = allocSlot();
        a_.mov(slotMem(srcSlot), RDI);
        size_t size = 32;
        if (spec.kind == IterSpec::Kind::Range) size = 48;
        else if (spec.kind == IterSpec::Kind::String || spec.kind == IterSpec::Kind::Chain) size = 40;
        a_.movImm(RDI, static_cast<uint64_t>(size));
        a_.call("h_rt_alloc");
        int dstSlot = allocSlot();
        a_.mov(slotMem(dstSlot), RAX);
        // Copy the header (next_fn / clone_fn pointers).
        a_.mov(R8, slotMem(srcSlot));
        a_.mov(R9, Mem::at(R8, 0));
        a_.mov(R10, slotMem(dstSlot));
        a_.mov(Mem::at(R10, 0), R9);
        a_.mov(R9, Mem::at(R8, 8));
        a_.mov(Mem::at(R10, 8), R9);
        auto copyWords = [&](int fromOff, int count) {
            for (int i = 0; i < count; ++i) {
                int off = fromOff + i * 8;
                a_.mov(R8, slotMem(srcSlot));
                a_.mov(R9, Mem::at(R8, off));
                a_.mov(R10, slotMem(dstSlot));
                a_.mov(Mem::at(R10, off), R9);
            }
        };
        auto cloneChildAt = [&](int off) {
            a_.mov(R8, slotMem(srcSlot));
            a_.mov(RDI, Mem::at(R8, off));
            a_.mov(RAX, Mem::at(RDI, 8));
            a_.callReg(RAX);
            a_.mov(R10, slotMem(dstSlot));
            a_.mov(Mem::at(R10, off), RAX);
        };
        switch (spec.kind) {
            case IterSpec::Kind::Array: {
                std::string cl = ensureCloneHelper(makeArrayType(spec.inner));
                a_.mov(R8, slotMem(srcSlot));
                a_.mov(RDI, Mem::at(R8, 16));
                a_.call(cl);
                a_.mov(R10, slotMem(dstSlot));
                a_.mov(Mem::at(R10, 16), RAX);
                copyWords(24, 1);
                break;
            }
            case IterSpec::Kind::Range:
                copyWords(16, 4);
                break;
            case IterSpec::Kind::String:
                copyWords(16, 3);
                break;
            case IterSpec::Kind::Map:
            case IterSpec::Kind::Filter:
            case IterSpec::Kind::FilterMap:
                cloneChildAt(16);
                copyWords(24, 1);
                break;
            case IterSpec::Kind::Take:
            case IterSpec::Kind::Skip:
                cloneChildAt(16);
                copyWords(24, 1);
                break;
            case IterSpec::Kind::Zip:
                cloneChildAt(16);
                cloneChildAt(24);
                break;
            case IterSpec::Kind::Enumerate:
                cloneChildAt(16);
                copyWords(24, 1);
                break;
            case IterSpec::Kind::Chain:
                cloneChildAt(16);
                cloneChildAt(24);
                copyWords(32, 1);
                break;
        }
        a_.mov(RAX, slotMem(dstSlot));
        helperEpilogue(frameAt);
        slots_ = savedSlots;
    }

    void emitIteratorMethod(const ExprPtr& e, const TypePtr& recvT, const std::string& name) {
        TypePtr T = recvT->args.empty() ? nullptr : concrete(recvT->args[0]);
        if (!T) unsupported(e->loc, "internal error: iterator without an element type");
        requireValueType(T, e->loc, "iterator element");
        auto need = [&](size_t n) {
            if (e->args.size() != n) {
                unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                        " argument(s), got " + std::to_string(e->args.size()));
            }
        };
        // Snapshot/move the receiver: places are deep-cloned (value
        // semantics), fresh iterator values are cloned too (a semantic no-op
        // that keeps the ownership rules uniform).
        auto evalRecvOwned = [&]() -> int {
            int s = allocSlot();
            evalOwnedValue(e->a, recvT);
            a_.mov(slotMem(s), RAX);
            return s;
        };
        auto evalClosureArg = [&](size_t i) -> int {
            int s = allocSlot();
            evalExpr(e->args[i]);
            a_.mov(slotMem(s), RAX);
            return s;
        };
        auto makeNode = [&](const IterSpec& spec, size_t bytes) -> int {
            auto labels = ensureIterHelpers(spec);
            return allocIterNode(bytes, labels.first, labels.second);
        };
        auto storeNodeField = [&](int nodeSlot, int off, int srcSlot) {
            a_.mov(R8, slotMem(srcSlot));
            a_.mov(R9, slotMem(nodeSlot));
            a_.mov(Mem::at(R9, off), R8);
        };

        if (name == "next") {
            need(0);
            // `next` advances the receiver in place; sema requires a mutable
            // place, so no snapshot clone is taken here.
            int nodeSlot = allocSlot();
            evalExpr(e->a);
            a_.mov(slotMem(nodeSlot), RAX);
            emitIterNextCall(nodeSlot);
            emitOptionFromNextBits();
            return;
        }
        if (name == "into_iter") {
            need(0);
            int nodeSlot = evalRecvOwned();
            a_.mov(RAX, slotMem(nodeSlot));
            return;
        }
        if (name == "collect") {
            need(0);
            int nodeSlot = evalRecvOwned();
            int arrSlot = emitIterCollectToArraySlot(nodeSlot, T);
            a_.mov(RAX, slotMem(arrSlot));
            return;
        }
        if (name == "count") {
            need(0);
            int nodeSlot = evalRecvOwned();
            int countSlot = allocSlot();
            a_.movImm(RAX, 0);
            a_.mov(slotMem(countSlot), RAX);
            std::string loop = newLabel("it_count_loop");
            std::string done = newLabel("it_count_done");
            a_.bind(loop);
            emitIterNextCall(nodeSlot);
            a_.test(RDX, RDX);
            a_.jcc(E, done);
            a_.mov(RAX, slotMem(countSlot));
            a_.addImm(RAX, 1);
            a_.mov(slotMem(countSlot), RAX);
            a_.jmp(loop);
            a_.bind(done);
            a_.mov(RAX, slotMem(countSlot));
            return;
        }
        if (name == "any" || name == "all") {
            need(1);
            int nodeSlot = evalRecvOwned();
            int clSlot = evalClosureArg(0);
            int valSlot = allocSlot();
            std::string loop = newLabel("it_any_loop");
            std::string verdict = newLabel("it_any_verdict");
            std::string exhausted = newLabel("it_any_done");
            std::string done = newLabel("it_any_out");
            a_.bind(loop);
            emitIterNextCall(nodeSlot);
            a_.test(RDX, RDX);
            a_.jcc(E, exhausted);
            a_.mov(slotMem(valSlot), RAX);
            emitClosureCallWithArgSlots(clSlot, {T}, {valSlot}, e->loc);
            a_.test(RAX, RAX);
            if (name == "any") {
                a_.jcc(NE, verdict);
            } else {
                a_.jcc(E, verdict);
            }
            a_.jmp(loop);
            a_.bind(verdict);
            a_.movImm(RAX, name == "any" ? 1 : 0);
            a_.jmp(done);
            a_.bind(exhausted);
            a_.movImm(RAX, name == "any" ? 0 : 1);
            a_.bind(done);
            return;
        }
        if (name == "find") {
            need(1);
            int nodeSlot = evalRecvOwned();
            int clSlot = evalClosureArg(0);
            int valSlot = allocSlot();
            std::string loop = newLabel("it_find_loop");
            std::string found = newLabel("it_find_found");
            std::string notFound = newLabel("it_find_none");
            std::string done = newLabel("it_find_done");
            a_.bind(loop);
            emitIterNextCall(nodeSlot);
            a_.test(RDX, RDX);
            a_.jcc(E, notFound);
            a_.mov(slotMem(valSlot), RAX);
            emitClosureCallWithArgSlots(clSlot, {T}, {valSlot}, e->loc);
            a_.test(RAX, RAX);
            a_.jcc(NE, found);
            a_.jmp(loop);
            a_.bind(found);
            a_.mov(RDI, slotMem(valSlot));
            a_.call("h_rt_option_some");
            a_.jmp(done);
            a_.bind(notFound);
            a_.call("h_rt_option_none");
            a_.bind(done);
            return;
        }
        if (name == "last") {
            need(0);
            int nodeSlot = evalRecvOwned();
            int lastSlot = allocSlot();
            int hasSlot = allocSlot();
            a_.movImm(RAX, 0);
            a_.mov(slotMem(lastSlot), RAX);
            a_.mov(slotMem(hasSlot), RAX);
            std::string loop = newLabel("it_last_loop");
            std::string done = newLabel("it_last_done");
            a_.bind(loop);
            emitIterNextCall(nodeSlot);
            a_.test(RDX, RDX);
            a_.jcc(E, done);
            a_.mov(slotMem(lastSlot), RAX);
            a_.movImm(R8, 1);
            a_.mov(slotMem(hasSlot), R8);
            a_.jmp(loop);
            a_.bind(done);
            std::string noneL = newLabel("it_last_none");
            std::string outL = newLabel("it_last_out");
            a_.mov(R8, slotMem(hasSlot));
            a_.test(R8, R8);
            a_.jcc(E, noneL);
            a_.mov(RDI, slotMem(lastSlot));
            a_.call("h_rt_option_some");
            a_.jmp(outL);
            a_.bind(noneL);
            a_.call("h_rt_option_none");
            a_.bind(outL);
            return;
        }
        if (name == "nth") {
            need(1);
            int nodeSlot = evalRecvOwned();
            int nSlot = allocSlot();
            evalExpr(e->args[0]);
            a_.mov(slotMem(nSlot), RAX);
            std::string noneL = newLabel("it_nth_none");
            std::string loop = newLabel("it_nth_loop");
            std::string finalL = newLabel("it_nth_final");
            std::string doneL = newLabel("it_nth_done");
            a_.mov(R8, slotMem(nSlot));
            a_.cmpImm(R8, 0);
            a_.jcc(L, noneL);
            int iSlot = allocSlot();
            a_.movImm(RAX, 0);
            a_.mov(slotMem(iSlot), RAX);
            a_.bind(loop);
            a_.mov(R8, slotMem(iSlot));
            a_.mov(R9, slotMem(nSlot));
            a_.cmp(R8, R9);
            a_.jcc(GE, finalL);
            emitIterNextCall(nodeSlot);
            a_.test(RDX, RDX);
            a_.jcc(E, noneL);
            a_.mov(R8, slotMem(iSlot));
            a_.addImm(R8, 1);
            a_.mov(slotMem(iSlot), R8);
            a_.jmp(loop);
            a_.bind(finalL);
            emitIterNextCall(nodeSlot);
            a_.test(RDX, RDX);
            a_.jcc(E, noneL);
            int valSlot = allocSlot();
            a_.mov(slotMem(valSlot), RAX);
            a_.mov(RDI, slotMem(valSlot));
            a_.call("h_rt_option_some");
            a_.jmp(doneL);
            a_.bind(noneL);
            a_.call("h_rt_option_none");
            a_.bind(doneL);
            return;
        }
        if (name == "fold" || name == "reduce") {
            need(2);
            TypePtr U = concrete(e->type);
            if (!U || U->kind == TypeKind::Never) {
                unsupported(e->loc, "iterator " + name +
                                        "() result type is not supported by the x64 backend yet");
            }
            requireValueType(U, e->loc, "iterator accumulator");
            int nodeSlot = evalRecvOwned();
            int accSlot = allocSlot();
            evalExpr(e->args[0]);
            maybeCloneValue(U);
            storeResult(accSlot, U);
            int clSlot = evalClosureArg(1);
            int valSlot = allocSlot();
            std::string loop = newLabel("it_fold_loop");
            std::string done = newLabel("it_fold_done");
            a_.bind(loop);
            emitIterNextCall(nodeSlot);
            a_.test(RDX, RDX);
            a_.jcc(E, done);
            a_.mov(slotMem(valSlot), RAX);
            emitClosureCallWithArgSlots(clSlot, {U, T}, {accSlot, valSlot}, e->loc);
            storeResult(accSlot, U);
            a_.jmp(loop);
            a_.bind(done);
            if (isFloatType(U)) {
                a_.mov(R11, slotMem(accSlot));
                a_.movqToXmm(XMM0, R11);
            } else {
                a_.mov(RAX, slotMem(accSlot));
            }
            return;
        }
        if (name == "map") {
            need(1);
            int nodeSlot = evalRecvOwned();
            int clSlot = evalClosureArg(0);
            TypePtr U = concrete(e->type)->args.empty() ? nullptr
                                                        : concrete(concrete(e->type)->args[0]);
            if (!U) unsupported(e->loc, "internal error: iterator map result type is unknown");
            requireValueType(U, e->loc, "iterator map result");
            IterSpec spec;
            spec.kind = IterSpec::Kind::Map;
            spec.elem = U;
            spec.inner = T;
            int node = makeNode(spec, 32);
            storeNodeField(node, 16, nodeSlot);
            storeNodeField(node, 24, clSlot);
            a_.mov(RAX, slotMem(node));
            return;
        }
        if (name == "filter") {
            need(1);
            int nodeSlot = evalRecvOwned();
            int clSlot = evalClosureArg(0);
            IterSpec spec;
            spec.kind = IterSpec::Kind::Filter;
            spec.elem = T;
            spec.inner = T;
            int node = makeNode(spec, 32);
            storeNodeField(node, 16, nodeSlot);
            storeNodeField(node, 24, clSlot);
            a_.mov(RAX, slotMem(node));
            return;
        }
        if (name == "filter_map") {
            need(1);
            int nodeSlot = evalRecvOwned();
            int clSlot = evalClosureArg(0);
            TypePtr U = concrete(e->type)->args.empty() ? nullptr
                                                        : concrete(concrete(e->type)->args[0]);
            if (!U) unsupported(e->loc, "internal error: iterator filter_map result type is unknown");
            requireValueType(U, e->loc, "iterator filter_map result");
            IterSpec spec;
            spec.kind = IterSpec::Kind::FilterMap;
            spec.elem = U;
            spec.inner = T;
            int node = makeNode(spec, 32);
            storeNodeField(node, 16, nodeSlot);
            storeNodeField(node, 24, clSlot);
            a_.mov(RAX, slotMem(node));
            return;
        }
        if (name == "take" || name == "skip") {
            need(1);
            int nodeSlot = evalRecvOwned();
            int nSlot = allocSlot();
            evalExpr(e->args[0]);
            a_.mov(slotMem(nSlot), RAX);
            IterSpec spec;
            spec.kind = name == "take" ? IterSpec::Kind::Take : IterSpec::Kind::Skip;
            spec.elem = T;
            spec.inner = T;
            int node = makeNode(spec, 32);
            storeNodeField(node, 16, nodeSlot);
            storeNodeField(node, 24, nSlot);
            a_.mov(RAX, slotMem(node));
            return;
        }
        if (name == "zip") {
            need(1);
            int leftSlot = evalRecvOwned();
            TypePtr otherT = concrete(e->args[0]->type);
            int rightSlot = allocSlot();
            evalOwnedValue(e->args[0], otherT);
            a_.mov(slotMem(rightSlot), RAX);
            TypePtr B = otherT && otherT->kind == TypeKind::Iterator && !otherT->args.empty()
                            ? concrete(otherT->args[0])
                            : nullptr;
            if (!B) unsupported(e->loc, "internal error: zip argument is not an iterator");
            TypePtr pairT = concrete(e->type)->args.empty()
                                ? nullptr
                                : concrete(concrete(e->type)->args[0]);
            if (!pairT) unsupported(e->loc, "internal error: zip result type is unknown");
            requireValueType(pairT, e->loc, "zip result");
            IterSpec spec;
            spec.kind = IterSpec::Kind::Zip;
            spec.elem = pairT;
            spec.inner = T;
            spec.second = B;
            int node = makeNode(spec, 32);
            storeNodeField(node, 16, leftSlot);
            storeNodeField(node, 24, rightSlot);
            a_.mov(RAX, slotMem(node));
            return;
        }
        if (name == "enumerate") {
            need(0);
            int childSlot = evalRecvOwned();
            TypePtr elemT = concrete(e->type)->args.empty()
                                ? nullptr
                                : concrete(concrete(e->type)->args[0]);
            if (!elemT) unsupported(e->loc, "internal error: enumerate result type is unknown");
            requireValueType(elemT, e->loc, "enumerate result");
            IterSpec spec;
            spec.kind = IterSpec::Kind::Enumerate;
            spec.elem = elemT;
            spec.inner = T;
            int node = makeNode(spec, 32);
            storeNodeField(node, 16, childSlot);
            a_.mov(R8, slotMem(node));
            a_.movImm(R9, 0);
            a_.mov(Mem::at(R8, 24), R9);
            a_.mov(RAX, slotMem(node));
            return;
        }
        if (name == "chain") {
            need(1);
            int firstSlot = evalRecvOwned();
            TypePtr otherT = concrete(e->args[0]->type);
            int secondSlot = allocSlot();
            evalOwnedValue(e->args[0], otherT);
            a_.mov(slotMem(secondSlot), RAX);
            IterSpec spec;
            spec.kind = IterSpec::Kind::Chain;
            spec.elem = T;
            spec.inner = T;
            int node = makeNode(spec, 40);
            storeNodeField(node, 16, firstSlot);
            storeNodeField(node, 24, secondSlot);
            a_.mov(R8, slotMem(node));
            a_.movImm(R9, 0);
            a_.mov(Mem::at(R8, 32), R9);
            a_.mov(RAX, slotMem(node));
            return;
        }
        if (name == "rev") {
            need(0);
            // `rev()` materializes the (finite) iterator into a fresh array
            // and returns an array iterator over the reversed elements.
            int nodeSlot = evalRecvOwned();
            int arrSlot = emitIterCollectToArraySlot(nodeSlot, T);
            emitReverseArraySlot(arrSlot, T);
            int node = emitMakeArrayIterNode(T, arrSlot);
            a_.mov(RAX, slotMem(node));
            return;
        }
        unsupported(e->loc, "Iterator method '" + name + "' is not supported by the x64 backend yet");
    }

    void evalMethodCall(const ExprPtr& e) {
        TypePtr rt = concrete(e->a ? e->a->type : nullptr);
        if (!rt) unsupported(e->loc, "internal error: unknown method receiver type");
        const std::string& name = e->op;
        // Never receiver or arguments: evaluate for side effects only. This
        // also covers generic methods whose type arguments were not inferred
        // because an argument diverged.
        if (rt->kind == TypeKind::Never || anyArgNever(e->args)) {
            evalExpr(e->a);
            for (auto& a : e->args) evalExpr(a);
            a_.movImm(RAX, 0);
            return;
        }
        if (rt->kind == TypeKind::Iterator) {
            emitIteratorMethod(e, rt, name);
            return;
        }
        if (rt->kind == TypeKind::Range) {
            if (name == "iter" || name == "into_iter") {
                emitRangeIter(e);
                return;
            }
            unsupported(e->loc, "Range has no method '" + name + "'");
        }
        if (rt->kind == TypeKind::Mutex || rt->kind == TypeKind::MutexGuard ||
            rt->kind == TypeKind::RwLock || rt->kind == TypeKind::RwReadGuard ||
            rt->kind == TypeKind::RwWriteGuard || rt->kind == TypeKind::Condvar ||
            rt->kind == TypeKind::Once) {
            // Synchronization primitive methods are supported on the Linux
            // target (dispatched in the builtin-method section below). The
            // Windows target keeps the clear target-specific diagnostic.
            if (target_ == X64Target::Windows) {
                unsupported(e->loc, "sync primitive method '" + name + "' on '" +
                                        typeToString(rt) +
                                        "' is not supported by the x86_64-windows target yet");
            }
        }
        if (e->method_kind == MethodKind::Inherent) {
            if (e->method_impl < 0 || e->method_impl >= static_cast<int>(sem_.impls.size())) {
                unsupported(e->loc, "internal error: invalid method impl index");
            }
            ImplInfo* impl = sem_.impls[e->method_impl].get();
            auto mit = impl->method_index.find(name);
            if (mit == impl->method_index.end()) {
                unsupported(e->loc, "internal error: unknown method '" + name + "'");
            }
            int mIdx = static_cast<int>(mit->second);
            std::vector<TypePtr> typeArgs;
            for (auto& a : e->method_type_args) typeArgs.push_back(concrete(a));
            std::unordered_map<long long, TypePtr> msub;
            for (size_t i = 0; i < typeArgs.size(); ++i) {
                msub[typeParamKey(impl->owner_id, static_cast<int>(i))] = typeArgs[i];
            }
            std::vector<long long> constArgs;
            std::unordered_map<long long, ConstVal> csub;
            for (auto& cv : e->method_const_args) {
                ConstVal resolved;
                if (cv.is_param) {
                    auto cit = const_subst_.find(constParamKey(cv.owner_id, cv.index));
                    if (cit == const_subst_.end()) {
                        unsupported(e->loc,
                                    "internal error: unresolved const argument for method '" +
                                        name + "'");
                    }
                    resolved = cit->second;
                } else {
                    resolved = cv;
                }
                constArgs.push_back(resolved.value);
                ConstVal cvv;
                cvv.value = resolved.value;
                csub[constParamKey(impl->owner_id,
                                   static_cast<int>(constArgs.size() - 1))] = cvv;
            }
            MethodInfo& mi = impl->methods[mIdx];
            std::vector<TypePtr> paramTypes;
            for (auto& pt : mi.decl->resolved_params) {
                paramTypes.push_back(concrete(pruneType(
                    substituteType(pt, msub, csub.empty() ? nullptr : &csub))));
            }
            std::string label = ensureMethod(impl, mIdx, typeArgs, constArgs);
            emitCallWithReceiver(label, paramTypes, e->a, e->args, e->loc);
            return;
        }
        if (e->method_kind == MethodKind::Trait) {
            if (rt->kind == TypeKind::Dyn) {
                // Dynamic dispatch through the trait object's vtable.
                emitDynMethodCall(e, rt, name);
                return;
            }
            std::vector<TypePtr> implArgs;
            std::vector<TypePtr> traitArgs;
            for (const TypePtr& a : e->method_trait_args) traitArgs.push_back(concrete(a));
            ImplInfo* impl =
                resolveTraitImpl(rt, e->method_trait, name, implArgs, traitArgs);
            if (!impl) {
                unsupported(e->loc, "no implementation of trait '" + e->method_trait +
                                        "' for type '" + typeToString(rt) + "'");
            }
            auto mit = impl->method_index.find(name);
            if (mit == impl->method_index.end()) {
                unsupported(e->loc, "internal error: trait impl lacks method '" + name + "'");
            }
            int mIdx = static_cast<int>(mit->second);
            MethodInfo& mi = impl->methods[mIdx];
            // Static dispatch with monomorphization keyed by the impl's type
            // arguments followed by the method's own type arguments (mirrors
            // ARM64's generic trait method support).
            std::vector<TypePtr> typeArgs = implArgs;
            if (e->method_type_args.size() != mi.method_type_params.size()) {
                unsupported(e->loc, "internal error: trait method '" + name +
                                        "' type arguments do not match its declaration");
            }
            for (auto& a : e->method_type_args) typeArgs.push_back(concrete(a));
            std::unordered_map<long long, TypePtr> msub;
            for (size_t i = 0; i < typeArgs.size(); ++i) {
                msub[typeParamKey(impl->owner_id, static_cast<int>(i))] = typeArgs[i];
            }
            std::vector<TypePtr> paramTypes;
            for (auto& pt : mi.decl->resolved_params) {
                paramTypes.push_back(concrete(pruneType(substituteType(pt, msub))));
            }
            std::string label = ensureMethod(impl, mIdx, typeArgs);
            emitCallWithReceiver(label, paramTypes, e->a, e->args, e->loc);
            return;
        }
        if (e->method_kind == MethodKind::FieldFunction) {
            // Calling a function-typed struct field: `holder.f(args)`.  The
            // receiver is evaluated once, the closure pointer loaded from the
            // field slot, then the arguments are evaluated left-to-right.
            if (!rt->sdef) {
                unsupported(e->loc, "field function call requires a struct receiver");
            }
            int idx = -1;
            for (size_t i = 0; i < rt->sdef->fields.size(); ++i) {
                if (rt->sdef->fields[i].name == name) {
                    idx = static_cast<int>(i);
                    break;
                }
            }
            if (idx < 0) unsupported(e->loc, "unknown field '" + name + "'");
            auto fields = structFieldTypes(rt);
            TypePtr ft = idx < static_cast<int>(fields.size()) ? concrete(fields[idx]) : nullptr;
            if (!ft || ft->kind != TypeKind::Function) {
                unsupported(e->loc, "field '" + name + "' is not a function");
            }
            requireValueType(ft, e->loc, "function field '" + name + "'");
            if (ft->args.size() != e->args.size()) {
                unsupported(e->loc, "function field '" + name + "' expects " +
                                        std::to_string(ft->args.size()) + " argument(s), got " +
                                        std::to_string(e->args.size()));
            }
            int clSlot = allocSlot();
            evalExpr(e->a);
            emitLoadFieldBits(RAX, rt, idx, ft, RAX);
            a_.mov(slotMem(clSlot), RAX);
            std::vector<int> argSlots;
            argSlots.reserve(e->args.size());
            for (size_t i = 0; i < e->args.size(); ++i) {
                TypePtr pt = concrete(ft->args[i]);
                requireValueType(pt, e->args[i] ? e->args[i]->loc : e->loc, "argument");
                evalExpr(e->args[i]);
                int s = allocSlot();
                storeResult(s, pt);
                argSlots.push_back(s);
            }
            emitClosureCallWithArgSlots(clSlot, ft->args, argSlots, e->loc);
            TypePtr rt2 = concrete(ft->ret);
            if (!rt2 || rt2->kind == TypeKind::Unit || rt2->kind == TypeKind::Never) {
                a_.movImm(RAX, 0);
            }
            return;
        }
        if (e->method_kind != MethodKind::Builtin) {
            unsupported(e->loc, "method '" + name + "' is not supported by the x64 backend yet");
        }
        auto need = [&](size_t n) {
            if (e->args.size() != n) {
                unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                        " argument(s), got " + std::to_string(e->args.size()));
            }
        };
        if (rt->kind == TypeKind::Mutex || rt->kind == TypeKind::MutexGuard ||
            rt->kind == TypeKind::RwLock || rt->kind == TypeKind::RwReadGuard ||
            rt->kind == TypeKind::RwWriteGuard || rt->kind == TypeKind::Condvar ||
            rt->kind == TypeKind::Once) {
            emitSyncMethod(e, rt, name);
            return;
        }
        if (rt->kind == TypeKind::Pointer) {
            emitPointerMethod(e, rt, name);
            return;
        }
        if (rt->kind == TypeKind::Atomic) {
            emitAtomicMethod(e, rt, name);
            return;
        }
        if (rt->kind == TypeKind::Box) {
            TypePtr elem = rt->args.empty() ? nullptr : concrete(rt->args[0]);
            if (!elem) unsupported(e->loc, "internal error: Box without a payload type");
            requireValueType(elem, e->loc, "Box payload");
            if (name == "get") {
                need(0);
                // Value semantics: return a deep clone of the payload.
                evalExpr(e->a);
                a_.mov(RAX, Mem::at(RAX, 0));
                maybeCloneValue(elem);
                if (isFloatType(elem)) a_.movqToXmm(XMM0, RAX);
                return;
            }
            if (name == "set") {
                // Replace the payload with an owned (deep-cloned) value.
                need(1);
                int cellSlot = allocSlot();
                evalExpr(e->a);
                a_.mov(slotMem(cellSlot), RAX);
                evalExpr(e->args[0]);
                maybeCloneValue(elem);
                if (isFloatType(elem)) {
                    a_.movqFromXmm(R11, XMM0);
                    a_.mov(RAX, R11);
                } else if (!elem || elem->kind == TypeKind::Unit ||
                           elem->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                a_.mov(R8, slotMem(cellSlot));
                a_.mov(Mem::at(R8, 0), RAX);
                a_.movImm(RAX, 0);  // Unit result
                return;
            }
            unsupported(e->loc, "Box has no method '" + name + "'");
        }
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
            if (name == "trim" || name == "to_upper" || name == "to_lower") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call(name == "trim" ? "h_rt_str_trim"
                                       : (name == "to_upper" ? "h_rt_str_to_upper"
                                                             : "h_rt_str_to_lower"));
                return;
            }
            if (name == "contains" || name == "starts_with" || name == "ends_with") {
                need(1);
                evalExpr(e->a);
                int strSlot = allocSlot();
                a_.mov(slotMem(strSlot), RAX);
                evalExpr(e->args[0]);
                a_.mov(RSI, RAX);
                a_.mov(RDI, slotMem(strSlot));
                a_.call(name == "contains" ? "h_rt_str_contains"
                                           : (name == "starts_with" ? "h_rt_str_starts_with"
                                                                    : "h_rt_str_ends_with"));
                return;
            }
            if (name == "split") {
                need(1);
                evalExpr(e->a);
                int strSlot = allocSlot();
                a_.mov(slotMem(strSlot), RAX);
                evalExpr(e->args[0]);
                a_.mov(RSI, RAX);
                a_.mov(RDI, slotMem(strSlot));
                a_.call("h_rt_str_split");
                return;
            }
            if (name == "chars") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_str_chars");
                return;
            }
            if (name == "replace") {
                need(2);
                evalExpr(e->a);
                int strSlot = allocSlot();
                a_.mov(slotMem(strSlot), RAX);
                evalExpr(e->args[0]);
                int fromSlot = allocSlot();
                a_.mov(slotMem(fromSlot), RAX);
                evalExpr(e->args[1]);
                a_.mov(RDX, RAX);
                a_.mov(RSI, slotMem(fromSlot));
                a_.mov(RDI, slotMem(strSlot));
                a_.call("h_rt_str_replace");
                return;
            }
            if (name == "repeat") {
                need(1);
                evalExpr(e->a);
                int strSlot = allocSlot();
                a_.mov(slotMem(strSlot), RAX);
                evalExpr(e->args[0]);
                a_.mov(RSI, RAX);
                a_.mov(RDI, slotMem(strSlot));
                a_.call("h_rt_str_repeat");
                return;
            }
            if (name == "parse_int") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_str_parse_int_opt");
                return;
            }
            if (name == "parse_float") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_str_parse_float");
                return;
            }
            if (name == "iter" || name == "into_iter") {
                need(0);
                int strSlot = allocSlot();
                evalExpr(e->a);
                a_.mov(slotMem(strSlot), RAX);
                int node = emitMakeStringIterNode(strSlot);
                a_.mov(RAX, slotMem(node));
                return;
            }
            unsupported(e->loc, "String method '" + name + "' is not supported by the x64 backend yet");
        }
        if (rt->kind == TypeKind::Channel) {
            TypePtr elemT = rt->args.empty() ? nullptr : concrete(rt->args[0]);
            if (name == "send" || name == "try_send") {
                need(1);
                // Evaluation order: receiver, then value.  The runtime clones
                // aggregate elements outside the channel lock via clone_fn
                // (RDX = 0 for primitives/strings/handles).
                int chSlot = allocSlot();
                evalExpr(e->a);
                a_.mov(slotMem(chSlot), RAX);
                evalExpr(e->args[0]);
                int valSlot = allocSlot();
                storeResult(valSlot, elemT);
                if (elemT && needsClone(elemT)) {
                    std::string cl = ensureCloneHelper(elemT);
                    a_.movAbs(RDX, cl);
                } else {
                    a_.movImm(RDX, 0);
                }
                a_.mov(RSI, slotMem(valSlot));
                a_.mov(RDI, slotMem(chSlot));
                a_.call(name == "send" ? "h_rt_channel_send" : "h_rt_channel_try_send");
                if (name == "send") a_.movImm(RAX, 0);  // Unit result
                return;
            }
            if (name == "recv") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_channel_recv");
                if (elemT && isFloatType(elemT)) a_.movqToXmm(XMM0, RAX);
                return;
            }
            if (name == "try_recv") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_channel_try_recv");
                return;
            }
            if (name == "close" || name == "is_closed" || name == "is_empty" ||
                name == "len") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call(name == "close"            ? "h_rt_channel_close"
                        : name == "is_closed"      ? "h_rt_channel_is_closed"
                        : name == "is_empty"       ? "h_rt_channel_is_empty"
                                                   : "h_rt_channel_len");
                if (name == "close") a_.movImm(RAX, 0);  // Unit result
                return;
            }
            unsupported(e->loc, "Channel method '" + name +
                                    "' is not supported by the x64 backend yet");
        }
        if (rt->kind == TypeKind::JoinHandle) {
            if (name == "join") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_thread_join");
                return;
            }
            unsupported(e->loc, "JoinHandle method '" + name +
                                    "' is not supported by the x64 backend yet");
        }
        if (rt->kind == TypeKind::Array) {
            TypePtr et = concrete(rt->args.empty() ? nullptr : rt->args[0]);
            auto evalElemIntoSlot = [&](const ExprPtr& arg, int slot) {
                requireValueType(et, arg ? arg->loc : e->loc, "array element");
                evalExpr(arg);
                maybeCloneValue(et);
                if (isFloatType(et)) {
                    a_.movqFromXmm(R11, XMM0);
                    a_.mov(slotMem(slot), R11);
                } else {
                    if (!et || et->kind == TypeKind::Unit || et->kind == TypeKind::Never) {
                        a_.movImm(RAX, 0);
                    }
                    a_.mov(slotMem(slot), RAX);
                }
            };
            // Mutating receivers (`push`, `insert`): the receiver is either a
            // mutable place (local slot, struct field, array element) or a
            // map index `map[key]`.  A map index has no addressable value
            // slot: the array pointer is read from the map, mutated, and
            // written back through h_rt_map_set because a growth may move
            // the array.  beginMut() evaluates the receiver and returns a
            // slot holding the current array pointer; commitArr(arrSlot)
            // writes a possibly moved pointer back and refreshes the slot.
            bool mapRecv = false;
            int mapSlot = -1;
            int keySlot = -1;
            int addrSlot = -1;
            std::string mapEq;
            auto beginMut = [&]() -> int {
                mapRecv = false;
                mapSlot = keySlot = addrSlot = -1;
                mapEq.clear();
                if (e->a && e->a->kind == Expr::Kind::Index) {
                    TypePtr bt = concrete(e->a->a ? e->a->a->type : nullptr);
                    if (bt && bt->kind == TypeKind::Map) {
                        if (bt->args.size() < 2) {
                            unsupported(e->loc,
                                        "internal error: map type is missing type arguments");
                        }
                        TypePtr kt = concrete(bt->args[0]);
                        requireValueType(kt, e->loc, "map key");
                        mapRecv = true;
                        mapEq = ensureEqHelper(kt);
                        mapSlot = allocSlot();
                        evalExpr(e->a->a);
                        a_.mov(slotMem(mapSlot), RAX);
                        keySlot = allocSlot();
                        evalExpr(e->a->b);
                        maybeCloneValue(kt);
                        if (isFloatType(kt)) {
                            a_.movqFromXmm(R11, XMM0);
                            a_.mov(slotMem(keySlot), R11);
                        } else {
                            if (!kt || kt->kind == TypeKind::Unit ||
                                kt->kind == TypeKind::Never) {
                                a_.movImm(RAX, 0);
                            }
                            a_.mov(slotMem(keySlot), RAX);
                        }
                        int arrSlot = allocSlot();
                        a_.mov(RDI, slotMem(mapSlot));
                        a_.mov(RSI, slotMem(keySlot));
                        a_.movAbs(RDX, mapEq);
                        a_.call("h_rt_map_get");
                        std::string ok = newLabel("mutmap_ok");
                        a_.test(RDX, RDX);
                        a_.jcc(NE, ok);
                        loadStrChars(RDI, rt_.msgKeyNotFound);
                        a_.call("h_rt_panic");
                        a_.bind(ok);
                        a_.mov(slotMem(arrSlot), RAX);
                        return arrSlot;
                    }
                }
                addrSlot = allocSlot();
                emitLValueAddr(e->a);
                a_.mov(slotMem(addrSlot), RAX);
                int arrSlot = allocSlot();
                a_.mov(R8, slotMem(addrSlot));
                a_.mov(RAX, Mem::at(R8, 0));
                a_.mov(slotMem(arrSlot), RAX);
                return arrSlot;
            };
            auto commitArr = [&](int arrSlot) {
                a_.mov(slotMem(arrSlot), RAX);
                if (mapRecv) {
                    a_.mov(RDX, RAX);
                    a_.mov(RDI, slotMem(mapSlot));
                    a_.mov(RSI, slotMem(keySlot));
                    a_.movAbs(RCX, mapEq);
                    a_.call("h_rt_map_set");
                } else {
                    a_.mov(R8, slotMem(addrSlot));
                    a_.mov(Mem::at(R8, 0), RAX);
                }
            };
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
                if (!e->a) unsupported(e->loc, "Array.push() without a receiver");
                requireValueType(et, e->loc, "array element");
                // Receiver place is evaluated once; growth may replace the
                // array pointer, so the new pointer is written back to the
                // variable/field/element slot (or the map entry).
                int arrSlot = beginMut();
                evalExpr(e->args[0]);
                maybeCloneValue(et);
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
                a_.mov(RDI, slotMem(arrSlot));
                a_.mov(RSI, slotMem(valSlot));
                a_.call("h_rt_arr_push");
                commitArr(arrSlot);
                a_.movImm(RAX, 0);              // Unit result
                return;
            }
            if (name == "contains") {
                need(1);
                requireValueType(et, e->loc, "array element");
                std::string eq = ensureEqHelper(et);
                evalExpr(e->a);
                int arrSlot = allocSlot();
                a_.mov(slotMem(arrSlot), RAX);
                int valSlot = allocSlot();
                evalElemIntoSlot(e->args[0], valSlot);
                int idxSlot = allocSlot();
                a_.movImm(RAX, 0);
                a_.mov(slotMem(idxSlot), RAX);
                std::string loop = newLabel("contains_loop");
                std::string found = newLabel("contains_found");
                std::string done = newLabel("contains_done");
                std::string out = newLabel("contains_out");
                a_.bind(loop);
                a_.mov(R9, slotMem(idxSlot));
                a_.mov(R8, slotMem(arrSlot));
                a_.mov(R10, Mem::at(R8, 0));
                a_.cmp(R9, R10);
                a_.jcc(AE, done);
                a_.mov(RDI, Mem::indexed(R8, R9, 8, 16));
                a_.mov(RSI, slotMem(valSlot));
                a_.call(eq);
                a_.test(RAX, RAX);
                a_.jcc(NE, found);
                a_.mov(R9, slotMem(idxSlot));
                a_.inc(R9);
                a_.mov(slotMem(idxSlot), R9);
                a_.jmp(loop);
                a_.bind(found);
                a_.movImm(RAX, 1);
                a_.jmp(out);
                a_.bind(done);
                a_.movImm(RAX, 0);
                a_.bind(out);
                return;
            }
            if (name == "first" || name == "last") {
                need(0);
                evalExpr(e->a);
                int arrSlot = allocSlot();
                a_.mov(slotMem(arrSlot), RAX);
                std::string emptyL = newLabel("fl_empty");
                std::string doneL = newLabel("fl_done");
                a_.mov(R8, slotMem(arrSlot));
                a_.mov(R9, Mem::at(R8, 0));
                a_.test(R9, R9);
                a_.jcc(E, emptyL);
                if (name == "last") {
                    a_.dec(R9);
                } else {
                    a_.movImm(R9, 0);
                }
                a_.mov(RAX, Mem::indexed(R8, R9, 8, 16));
                maybeCloneValue(et);
                if (!et || et->kind == TypeKind::Unit || et->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                // Element is loaded from memory as raw 8-byte bits (including
                // Float bit patterns), so pass RAX directly; XMM0 is stale.
                a_.mov(RDI, RAX);
                a_.call("h_rt_option_some");
                a_.jmp(doneL);
                a_.bind(emptyL);
                a_.call("h_rt_option_none");
                a_.bind(doneL);
                return;
            }
            if (name == "pop") {
                need(0);
                evalExpr(e->a);
                int arrSlot = allocSlot();
                a_.mov(slotMem(arrSlot), RAX);
                std::string emptyL = newLabel("pop_empty");
                std::string doneL = newLabel("pop_done");
                a_.mov(R8, slotMem(arrSlot));
                a_.mov(R9, Mem::at(R8, 0));
                a_.test(R9, R9);
                a_.jcc(E, emptyL);
                a_.dec(R9);
                a_.mov(Mem::at(R8, 0), R9);
                a_.mov(RAX, Mem::indexed(R8, R9, 8, 16));
                maybeCloneValue(et);
                if (!et || et->kind == TypeKind::Unit || et->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                // Raw element bits (including Float bit patterns) live in RAX.
                a_.mov(RDI, RAX);
                a_.call("h_rt_option_some");
                a_.jmp(doneL);
                a_.bind(emptyL);
                a_.call("h_rt_option_none");
                a_.bind(doneL);
                return;
            }
            if (name == "clear") {
                need(0);
                evalExpr(e->a);
                a_.movImm(R8, 0);
                a_.mov(Mem::at(RAX, 0), R8);
                a_.movImm(RAX, 0);
                return;
            }
            if (name == "reverse") {
                need(0);
                evalExpr(e->a);
                int arrSlot = allocSlot();
                a_.mov(slotMem(arrSlot), RAX);
                int iSlot = allocSlot();
                int jSlot = allocSlot();
                a_.movImm(RAX, 0);
                a_.mov(slotMem(iSlot), RAX);
                a_.mov(R8, slotMem(arrSlot));
                a_.mov(R9, Mem::at(R8, 0));
                a_.dec(R9);
                a_.mov(slotMem(jSlot), R9);
                std::string loop = newLabel("rev_loop");
                std::string done = newLabel("rev_done");
                a_.bind(loop);
                a_.mov(R9, slotMem(iSlot));
                a_.mov(R10, slotMem(jSlot));
                a_.cmp(R9, R10);
                a_.jcc(GE, done);
                a_.mov(R8, slotMem(arrSlot));
                a_.lea(R11, Mem::at(R8, 16));
                a_.lea(RAX, Mem::indexed(R11, R9, 8, 0));
                a_.lea(RCX, Mem::indexed(R11, R10, 8, 0));
                a_.mov(RDX, Mem::at(RAX, 0));
                a_.mov(RSI, Mem::at(RCX, 0));
                a_.mov(Mem::at(RAX, 0), RSI);
                a_.mov(Mem::at(RCX, 0), RDX);
                a_.mov(R9, slotMem(iSlot));
                a_.inc(R9);
                a_.mov(slotMem(iSlot), R9);
                a_.mov(R10, slotMem(jSlot));
                a_.dec(R10);
                a_.mov(slotMem(jSlot), R10);
                a_.jmp(loop);
                a_.bind(done);
                a_.movImm(RAX, 0);
                return;
            }
            if (name == "slice") {
                need(2);
                evalExpr(e->a);
                int arrSlot = allocSlot();
                a_.mov(slotMem(arrSlot), RAX);
                evalExpr(e->args[0]);
                int startSlot = allocSlot();
                a_.mov(slotMem(startSlot), RAX);
                evalExpr(e->args[1]);
                int endSlot = allocSlot();
                a_.mov(slotMem(endSlot), RAX);
                std::string sOk = newLabel("aslice_sok");
                std::string eOk = newLabel("aslice_eok");
                std::string eMax = newLabel("aslice_emax");
                std::string sClamp = newLabel("aslice_sclamp");
                a_.mov(R8, slotMem(startSlot));
                a_.test(R8, R8);
                a_.jcc(NS, sOk);
                a_.movImm(R8, 0);
                a_.mov(slotMem(startSlot), R8);
                a_.bind(sOk);
                a_.mov(R8, slotMem(endSlot));
                a_.test(R8, R8);
                a_.jcc(NS, eOk);
                a_.movImm(R8, 0);
                a_.mov(slotMem(endSlot), R8);
                a_.bind(eOk);
                a_.mov(R8, slotMem(endSlot));
                a_.mov(R9, slotMem(arrSlot));
                a_.mov(R10, Mem::at(R9, 0));
                a_.cmp(R8, R10);
                a_.jcc(LE, eMax);
                a_.mov(slotMem(endSlot), R10);
                a_.bind(eMax);
                a_.mov(R8, slotMem(startSlot));
                a_.mov(R9, slotMem(endSlot));
                a_.cmp(R8, R9);
                a_.jcc(LE, sClamp);
                a_.mov(slotMem(startSlot), R9);
                a_.bind(sClamp);
                int nSlot = allocSlot();
                a_.mov(R8, slotMem(endSlot));
                a_.mov(R9, slotMem(startSlot));
                a_.sub(R8, R9);
                a_.mov(slotMem(nSlot), R8);
                a_.mov(RDI, R8);
                a_.call("h_rt_arr_new");
                int dstSlot = allocSlot();
                a_.mov(slotMem(dstSlot), RAX);
                a_.mov(R9, slotMem(nSlot));
                a_.mov(Mem::at(RAX, 0), R9);
                int idxSlot = allocSlot();
                a_.movImm(RAX, 0);
                a_.mov(slotMem(idxSlot), RAX);
                std::string loop = newLabel("aslice_loop");
                std::string done = newLabel("aslice_done");
                a_.bind(loop);
                a_.mov(R9, slotMem(idxSlot));
                a_.mov(R10, slotMem(nSlot));
                a_.cmp(R9, R10);
                a_.jcc(AE, done);
                a_.mov(R8, slotMem(arrSlot));
                a_.mov(R10, slotMem(startSlot));
                a_.mov(R11, slotMem(idxSlot));
                a_.add(R10, R11);
                a_.mov(RAX, Mem::indexed(R8, R10, 8, 16));
                maybeCloneValue(et);
                a_.mov(R8, slotMem(dstSlot));
                a_.mov(R10, slotMem(idxSlot));
                a_.mov(Mem::indexed(R8, R10, 8, 16), RAX);
                a_.mov(R9, slotMem(idxSlot));
                a_.inc(R9);
                a_.mov(slotMem(idxSlot), R9);
                a_.jmp(loop);
                a_.bind(done);
                a_.mov(RAX, slotMem(dstSlot));
                return;
            }
            if (name == "insert") {
                need(2);
                if (!e->a) unsupported(e->loc, "Array.insert() without a receiver");
                evalExpr(e->args[0]);
                int idxSlot = allocSlot();
                a_.mov(slotMem(idxSlot), RAX);
                int valSlot = allocSlot();
                evalElemIntoSlot(e->args[1], valSlot);
                int arrSlot = beginMut();
                std::string ok0 = newLabel("ins_ok0");
                std::string ok1 = newLabel("ins_ok1");
                std::string panicL = newLabel("ins_panic");
                a_.mov(R9, slotMem(arrSlot));  // arr
                a_.mov(R10, slotMem(idxSlot));
                a_.test(R10, R10);
                a_.jcc(NS, ok0);
                a_.jmp(panicL);
                a_.bind(ok0);
                a_.mov(R11, Mem::at(R9, 0));
                a_.cmp(R10, R11);
                a_.jcc(LE, ok1);
                a_.jmp(panicL);
                a_.bind(ok1);
                a_.mov(RDI, R9);
                a_.xor_(RSI, RSI);
                a_.call("h_rt_arr_push");
                commitArr(arrSlot);
                int lenSlot = allocSlot();
                a_.mov(R8, slotMem(arrSlot));
                a_.mov(R9, Mem::at(R8, 0));
                a_.mov(slotMem(lenSlot), R9);
                a_.mov(R10, R9);
                a_.dec(R10);  // j = newlen - 1
                std::string loop = newLabel("ins_shift");
                std::string done = newLabel("ins_shift_done");
                a_.bind(loop);
                a_.mov(R11, slotMem(idxSlot));
                a_.cmp(R10, R11);
                a_.jcc(LE, done);
                a_.mov(R8, slotMem(arrSlot));
                a_.mov(R9, R10);
                a_.dec(R9);
                a_.mov(RSI, Mem::indexed(R8, R9, 8, 16));
                a_.mov(Mem::indexed(R8, R10, 8, 16), RSI);
                a_.dec(R10);
                a_.jmp(loop);
                a_.bind(done);
                a_.mov(R8, slotMem(arrSlot));
                a_.mov(R9, slotMem(idxSlot));
                a_.mov(R10, slotMem(valSlot));
                a_.mov(Mem::indexed(R8, R9, 8, 16), R10);
                a_.movImm(RAX, 0);
                a_.jmp(ok1 + "_done");
                a_.bind(panicL);
                loadStrChars(RDI, rt_.msgInsertOob);
                a_.call("h_rt_panic");
                a_.bind(ok1 + "_done");
                return;
            }
            if (name == "remove") {
                need(1);
                evalExpr(e->args[0]);
                int idxSlot = allocSlot();
                a_.mov(slotMem(idxSlot), RAX);
                evalExpr(e->a);
                int arrSlot = allocSlot();
                a_.mov(slotMem(arrSlot), RAX);
                std::string ok0 = newLabel("rm_ok0");
                std::string ok1 = newLabel("rm_ok1");
                std::string panicL = newLabel("rm_panic");
                a_.mov(R8, slotMem(arrSlot));
                a_.mov(R9, slotMem(idxSlot));
                a_.test(R9, R9);
                a_.jcc(NS, ok0);
                a_.jmp(panicL);
                a_.bind(ok0);
                a_.mov(R10, Mem::at(R8, 0));
                a_.cmp(R9, R10);
                a_.jcc(L, ok1);
                a_.jmp(panicL);
                a_.bind(ok1);
                int valSlot = allocSlot();
                a_.mov(R11, Mem::indexed(R8, R9, 8, 16));
                a_.mov(slotMem(valSlot), R11);
                std::string loop = newLabel("rm_shift");
                std::string done = newLabel("rm_shift_done");
                a_.bind(loop);
                a_.mov(R10, Mem::at(R8, 0));
                a_.mov(RCX, R9);
                a_.inc(RCX);
                a_.cmp(RCX, R10);
                a_.jcc(GE, done);
                a_.mov(RDX, Mem::indexed(R8, RCX, 8, 16));
                a_.mov(Mem::indexed(R8, R9, 8, 16), RDX);
                a_.inc(R9);
                a_.jmp(loop);
                a_.bind(done);
                a_.mov(R10, Mem::at(R8, 0));
                a_.dec(R10);
                a_.mov(Mem::at(R8, 0), R10);
                a_.mov(RAX, slotMem(valSlot));
                if (isFloatType(et)) {
                    a_.movqToXmm(XMM0, RAX);
                }
                a_.jmp(ok1 + "_done");
                a_.bind(panicL);
                loadStrChars(RDI, rt_.msgRemoveOob);
                a_.call("h_rt_panic");
                a_.bind(ok1 + "_done");
                return;
            }
            if (name == "sort") {
                need(0);
                if (!et || (et->kind != TypeKind::Int && et->kind != TypeKind::Float &&
                            et->kind != TypeKind::String && et->kind != TypeKind::Bool)) {
                    unsupported(e->loc, "sort() only supports Int, Float, or String elements");
                }
                evalExpr(e->a);
                std::string cmp = ensureCmpHelper(et);
                a_.mov(RDI, RAX);
                a_.movAbs(RSI, cmp);
                a_.call("h_rt_arr_sort");
                a_.movImm(RAX, 0);
                return;
            }
            if (name == "join") {
                need(1);
                evalExpr(e->a);
                int arrSlot = allocSlot();
                a_.mov(slotMem(arrSlot), RAX);
                evalExpr(e->args[0]);
                int sepSlot = allocSlot();
                a_.mov(slotMem(sepSlot), RAX);
                int accSlot = allocSlot();
                loadStrValue(RAX, "");
                a_.mov(slotMem(accSlot), RAX);
                int lenSlot = allocSlot();
                a_.mov(R8, slotMem(arrSlot));
                a_.mov(R9, Mem::at(R8, 0));
                a_.mov(slotMem(lenSlot), R9);
                int idxSlot = allocSlot();
                a_.movImm(RAX, 0);
                a_.mov(slotMem(idxSlot), RAX);
                std::string loop = newLabel("join_loop");
                std::string done = newLabel("join_done");
                std::string nocomma = newLabel("join_nocomma");
                a_.bind(loop);
                a_.mov(R9, slotMem(idxSlot));
                a_.mov(R10, slotMem(lenSlot));
                a_.cmp(R9, R10);
                a_.jcc(AE, done);
                a_.test(R9, R9);
                a_.jcc(E, nocomma);
                a_.mov(RDI, slotMem(accSlot));
                a_.mov(RSI, slotMem(sepSlot));
                a_.call("h_rt_str_concat");
                a_.mov(slotMem(accSlot), RAX);
                a_.bind(nocomma);
                a_.mov(R8, slotMem(arrSlot));
                a_.mov(R9, slotMem(idxSlot));
                a_.mov(RSI, Mem::indexed(R8, R9, 8, 16));
                a_.mov(RDI, slotMem(accSlot));
                a_.call("h_rt_str_concat");
                a_.mov(slotMem(accSlot), RAX);
                a_.mov(R9, slotMem(idxSlot));
                a_.inc(R9);
                a_.mov(slotMem(idxSlot), R9);
                a_.jmp(loop);
                a_.bind(done);
                a_.mov(RAX, slotMem(accSlot));
                return;
            }
            if (name == "iter" || name == "into_iter") {
                need(0);
                requireValueType(et, e->loc, "array element");
                int arrSlot = allocSlot();
                evalOwnedValue(e->a, rt);  // snapshot the array (value semantics)
                a_.mov(slotMem(arrSlot), RAX);
                int node = emitMakeArrayIterNode(et, arrSlot);
                a_.mov(RAX, slotMem(node));
                return;
            }
            if (name == "map" || name == "filter" || name == "reduce" || name == "any" ||
                name == "all" || name == "find") {
                emitArrayHof(e, rt, name);
                return;
            }
            unsupported(e->loc, "Array method '" + name + "' is not supported by the x64 backend yet");
        }
        if (rt->kind == TypeKind::Map) {
            emitMapMethod(e, rt, name);
            return;
        }
        if (rt->kind == TypeKind::Set) {
            emitSetMethod(e, rt, name);
            return;
        }
        if (rt->kind == TypeKind::Enum && rt->edef &&
            (rt->edef == sem_.option_def || rt->edef == sem_.result_def)) {
            emitOptionResultMethod(e, rt, name);
            return;
        }
        if (rt->kind == TypeKind::Int) {
            if (name == "abs") {
                need(0);
                evalExpr(e->a);
                std::string done = newLabel("iabs_m_done");
                a_.test(RAX, RAX);
                a_.jcc(NS, done);
                a_.neg(RAX);
                a_.bind(done);
                return;
            }
            if (name == "to_float") {
                need(0);
                evalExpr(e->a);
                a_.cvtsi2sd(XMM0, RAX);
                return;
            }
            if (name == "to_string") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_i64_to_str");
                return;
            }
        }
        if (rt->kind == TypeKind::Float) {
            if (name == "abs" || name == "sqrt" || name == "floor" || name == "ceil" ||
                name == "round" || name == "sin" || name == "cos" || name == "tan" ||
                name == "log" || name == "exp") {
                need(0);
                evalExpr(e->a);
                if (name == "abs") {
                    a_.movImm(R11, 0x7FFFFFFFFFFFFFFFULL);
                    a_.movqToXmm(XMM1, R11);
                    a_.andpd(XMM0, XMM1);
                } else if (name == "sqrt") {
                    a_.sqrtsd(XMM0, XMM0);
                } else if (name == "floor") {
                    a_.roundsd(XMM0, XMM0, RoundMode::Floor);
                } else if (name == "ceil") {
                    a_.roundsd(XMM0, XMM0, RoundMode::Ceil);
                } else if (name == "round") {
                    emitFloatRound();
                } else {
                    a_.movqFromXmm(RDI, XMM0);
                    a_.call("h_rt_" + name);
                    a_.movqToXmm(XMM0, RAX);
                }
                return;
            }
            if (name == "pow") {
                need(1);
                TypePtr at = concrete(e->args[0] ? e->args[0]->type : nullptr);
                if (!at || at->kind != TypeKind::Float) {
                    unsupported(e->loc, "pow() expects Float");
                }
                evalExpr(e->a);
                int baseSlot = allocSlot();
                a_.movqFromXmm(R11, XMM0);
                a_.mov(slotMem(baseSlot), R11);
                evalExpr(e->args[0]);
                a_.movqFromXmm(RSI, XMM0);
                a_.mov(RDI, slotMem(baseSlot));
                a_.call("h_rt_pow");
                a_.movqToXmm(XMM0, RAX);
                return;
            }
            if (name == "to_int") {
                need(0);
                evalExpr(e->a);
                emitFloatToIntChecked(e->loc);
                return;
            }
            if (name == "to_string") {
                need(0);
                evalExpr(e->a);
                a_.movqFromXmm(RDI, XMM0);
                a_.call("h_rt_float_to_str");
                return;
            }
        }
        if (rt->kind == TypeKind::Bool) {
            if (name == "to_string") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_bool_to_str");
                return;
            }
            if (name == "to_int") {
                need(0);
                evalExpr(e->a);
                return;
            }
        }
        if (rt->kind == TypeKind::Json) {
            // Json methods mirror ARM64 emitJsonMethod: predicates/accessors
            // and to_string/to_pretty take no arguments; len takes none; get
            // (key) and at (index) pass the receiver + argument to the runtime.
            if (name == "is_null" || name == "is_bool" || name == "is_int" ||
                name == "is_float" || name == "is_string" || name == "is_array" ||
                name == "is_object" || name == "as_bool" || name == "as_int" ||
                name == "as_float" || name == "as_string" || name == "as_array" ||
                name == "as_object") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_json_" + name);
                return;
            }
            if (name == "to_string") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_json_to_string");
                return;
            }
            if (name == "to_pretty") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_json_to_pretty");
                return;
            }
            if (name == "len") {
                need(0);
                evalExpr(e->a);
                a_.mov(RDI, RAX);
                a_.call("h_rt_json_len");
                return;
            }
            if (name == "get" || name == "at") {
                need(1);
                int recvSlot = allocSlot();
                evalExpr(e->a);
                a_.mov(slotMem(recvSlot), RAX);
                evalExpr(e->args[0]);
                a_.mov(RSI, RAX);
                a_.mov(RDI, slotMem(recvSlot));
                a_.call(name == "get" ? "h_rt_json_get" : "h_rt_json_at");
                return;
            }
            unsupported(e->loc, "Json method '" + name +
                                    "' is not supported by the x64 backend yet");
        }
        unsupported(e->loc, "method '" + name + "' on type '" + typeToString(rt) +
                                "' is not supported by the x64 backend yet");
    }

    // Convert the value currently in RAX (or XMM0 for Float) into a String
    // pointer in RAX.  Supports every value type (Float via the runtime
    // "%.15g" formatter; aggregates via per-type h_str_T<n> helpers emitted
    // by emitStrHelper).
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
            case TypeKind::Float: {
                a_.movqFromXmm(R11, XMM0);
                a_.mov(RDI, R11);
                a_.call("h_rt_float_to_str");
                return;
            }
            case TypeKind::Json:
                a_.mov(RDI, RAX);
                a_.call("h_rt_json_stringify");
                return;
            case TypeKind::Function:
                // Matches ARM64: `str` of a function value (only reachable
                // through `str()`/dynamic formatting on a generic or
                // function-typed value; direct print is rejected by sema)
                // renders as "<unprintable>".
                loadStrValue(RAX, "<unprintable>");
                return;
            case TypeKind::Dyn:
                // Trait objects format through the vtable's str thunk
                // (<unprintable> when the payload has no str thunk).
                a_.mov(RDI, RAX);
                a_.call("h_dyn_str");
                return;
            case TypeKind::Array:
            case TypeKind::Struct:
            case TypeKind::Enum:
            case TypeKind::Map:
            case TypeKind::Set:
            case TypeKind::Box: {
                requireValueType(t, loc, "formatting");
                std::string sl = ensureStrHelper(t);
                a_.mov(RDI, RAX);
                a_.call(sl);
                return;
            }
            default:
                unsupported(loc, "formatting values of type '" + typeToString(t) +
                                     "' is not supported by the x64 backend yet");
        }
    }

    // Evaluate `arg` and convert its value to a String pointer in RAX.
    void evalToStr(const ExprPtr& arg) {
        TypePtr t = concrete(arg ? arg->type : nullptr);
        requireValueType(t, arg ? arg->loc : SourceLoc{}, "formatting");
        evalExpr(arg);
        emitValueToStr(t, arg ? arg->loc : SourceLoc{});
    }

    // Build an Array<String> on the heap from the String pointers held in
    // argSlots (in left-to-right argument order). Returns the frame slot that
    // holds the array pointer.
    int buildFormatArgArray(const std::vector<int>& argSlots) {
        size_t n = argSlots.size();
        a_.movImm(RDI, static_cast<uint64_t>(n));
        a_.call("h_rt_arr_new");
        int arrSlot = allocSlot();
        a_.mov(slotMem(arrSlot), RAX);
        a_.movImm(R8, static_cast<uint64_t>(n));
        a_.mov(Mem::at(RAX, 0), R8);  // len = n
        for (size_t k = 0; k < n; ++k) {
            a_.mov(R8, slotMem(arrSlot));
            a_.mov(R9, slotMem(argSlots[k]));
            a_.mov(Mem::at(R8, static_cast<int32_t>(16 + 8 * k)), R9);
        }
        return arrSlot;
    }

    // RDI = String pointer: write it to stdout or stderr (fd 2).
    void emitWriteString(bool toStderr) {
        a_.call(toStderr ? "h_rt_print_err_str" : "h_rt_print_str");
    }

    // Evaluate and convert arguments 1..n-1 of `e` left-to-right into String
    // pointers stored in fresh frame slots.
    std::vector<int> evalFormatArgs(const ExprPtr& e) {
        std::vector<int> argSlots;
        for (size_t k = 1; k < e->args.size(); ++k) {
            evalToStr(e->args[k]);
            int slot = allocSlot();
            a_.mov(slotMem(slot), RAX);
            argSlots.push_back(slot);
        }
        return argSlots;
    }

    // Evaluate arguments 1..n-1 of `e` left-to-right, storing their raw
    // values (Float bit patterns included; no conversion and no cloning) in
    // fresh frame slots.  Literal-format print/println/format convert these
    // slots after all arguments have been evaluated, matching the ARM64
    // backend's observable behaviour when an array argument is mutated by a
    // later argument (e.g. println("{} {}", a, a.pop())).
    std::vector<int> evalRawFormatArgs(const ExprPtr& e) {
        std::vector<int> argSlots;
        for (size_t k = 1; k < e->args.size(); ++k) {
            evalExpr(e->args[k]);
            TypePtr t = concrete(e->args[k]->type);
            int slot = allocSlot();
            if (t && t->kind == TypeKind::Float) {
                a_.movqFromXmm(R11, XMM0);
                a_.mov(slotMem(slot), R11);
            } else if (!t || t->kind == TypeKind::Unit || t->kind == TypeKind::Never) {
                a_.movImm(RAX, 0);
                a_.mov(slotMem(slot), RAX);
            } else {
                a_.mov(slotMem(slot), RAX);
            }
            argSlots.push_back(slot);
        }
        return argSlots;
    }

    // Load a raw value previously stored by evalRawFormatArgs and convert it
    // to a String pointer in RAX.
    void emitRawArgToStr(int slot, const TypePtr& tIn, const SourceLoc& loc) {
        TypePtr t = concrete(tIn);
        if (t && t->kind == TypeKind::Float) {
            a_.mov(R11, slotMem(slot));
            a_.movqToXmm(XMM0, R11);
            emitValueToStr(t, loc);
        } else if (!t || t->kind == TypeKind::Unit || t->kind == TypeKind::Never) {
            a_.movImm(RAX, 0);
            emitValueToStr(t, loc);
        } else {
            a_.mov(RAX, slotMem(slot));
            emitValueToStr(t, loc);
        }
    }

    // Dynamic format string (non-literal fmt): evaluate the format expression
    // first, then every argument left-to-right, and let the runtime parser
    // h_rt_format_args produce the final String in RAX ({{ / }} / {} plus
    // ARM64's unmatched-brace and argument-count panic diagnostics).
    void evalDynamicFormatCall(const ExprPtr& e) {
        TypePtr t0 = concrete(e->args[0]->type);
        if (!t0 || t0->kind != TypeKind::String) {
            unsupported(e->loc, "format string must be a String");
        }
        evalExpr(e->args[0]);
        int fmtSlot = allocSlot();
        a_.mov(slotMem(fmtSlot), RAX);
        std::vector<int> argSlots = evalFormatArgs(e);
        int arrSlot = buildFormatArgArray(argSlots);
        a_.mov(RDI, slotMem(fmtSlot));
        a_.mov(RSI, slotMem(arrSlot));
        a_.call("h_rt_format_args");
    }

    void evalPrintLike(const ExprPtr& e, bool newline, bool toStderr) {
        auto emitNewline = [&]() {
            if (newline) {
                loadStrChars(RDI, rt_.newline);
                emitWriteString(toStderr);
            }
            a_.movImm(RAX, 0);
        };
        if (e->args.empty()) {
            emitNewline();
            return;
        }
        if (e->args.size() >= 2) {
            if (e->args[0]->kind == Expr::Kind::StringLit) {
                // Literal format: evaluate every argument left-to-right into
                // raw slots first, then convert and write (matches ARM64).
                std::vector<int> argSlots = evalRawFormatArgs(e);
                std::string ferr =
                    validateFormatLiteral(e->args[0]->str_value, e->args.size() - 1);
                if (!ferr.empty()) unsupported(e->args[0]->loc, "invalid format string: " + ferr);
                auto pieces = parseFormatPieces(e->args[0]->str_value);
                for (auto& p : pieces) {
                    if (p.isArg) {
                        if (p.argIndex < 0 || static_cast<size_t>(p.argIndex) >= argSlots.size()) {
                            unsupported(e->loc, "format string argument index out of range");
                        }
                        size_t idx = static_cast<size_t>(p.argIndex);
                        emitRawArgToStr(argSlots[idx], e->args[idx + 1]->type,
                                        e->args[idx + 1]->loc);
                        a_.mov(RDI, RAX);
                    } else {
                        if (p.text.empty()) continue;
                        loadStrValue(RDI, p.text);
                    }
                    emitWriteString(toStderr);
                }
                emitNewline();
                return;
            }
            // Dynamic format string: evaluated and parsed at run time.
            evalDynamicFormatCall(e);
            a_.mov(RDI, RAX);
            emitWriteString(toStderr);
            emitNewline();
            return;
        }
        // Single argument: print the value itself (no placeholder handling,
        // even when the value is a String containing braces).
        evalToStr(e->args[0]);
        a_.mov(RDI, RAX);
        emitWriteString(toStderr);
        emitNewline();
    }

    void evalFormat(const ExprPtr& e) {
        if (e->args.empty()) unsupported(e->loc, "format() expects at least one argument");
        if (e->args[0]->kind != Expr::Kind::StringLit) {
            TypePtr t0 = concrete(e->args[0]->type);
            if (!t0 || t0->kind != TypeKind::String) {
                unsupported(e->loc, "format() requires a String format argument");
            }
            if (e->args.size() == 1) {
                evalExpr(e->args[0]);
                return;
            }
            evalDynamicFormatCall(e);
            return;
        }
        std::vector<int> argSlots = evalRawFormatArgs(e);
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
                size_t idx = static_cast<size_t>(p.argIndex);
                emitRawArgToStr(argSlots[idx], e->args[idx + 1]->type, e->args[idx + 1]->loc);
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
        if (t->kind == TypeKind::String) {
            evalExpr(arg);
            int strSlot = allocSlot();
            a_.mov(slotMem(strSlot), RAX);
            a_.mov(RDI, RAX);
            a_.call("h_rt_str_parse_float");  // RAX = Option<Float> ptr
            std::string ok = newLabel("str2flt_ok");
            a_.mov(R8, Mem::at(RAX, 0));
            a_.test(R8, R8);
            a_.jcc(E, ok);
            // panic: invalid Float string: "<s>"
            loadStrChars(RDI, rt_.invalidFloatPrefix);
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
            a_.mov(R8, Mem::at(RAX, 8));
            a_.movqToXmm(XMM0, R8);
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
        if (name == "size_of" || name == "align_of" || name == "offset_of") {
            // Compile-time layout constants computed by Sema (int_value),
            // including generic instantiations; emit as an Int immediate.
            a_.movImm(RAX, static_cast<uint64_t>(e->int_value));
            return;
        }
        if (name == "addr_of" || name == "addr_of_mut") {
            need(1);
            ExprPtr place = e->args[0];
            if (place && place->kind == Expr::Kind::Unary && place->op == "*") {
                // `addr_of(*p)` is the pointer value itself.
                evalExpr(place->a);
            } else {
                emitPlaceAddr(place);
            }
            return;
        }
        if (name == "raw_alloc" || name == "raw_alloc_keepgc") {
            if (target_ == X64Target::Windows) {
                unsupported(e->loc,
                            "raw_alloc/raw_free are not supported by the x86_64-windows target yet");
            }
            need(1);
            evalExpr(e->args[0]);
            a_.mov(RDI, RAX);
            a_.call(name == "raw_alloc" ? "h_rt_raw_alloc" : "h_rt_raw_alloc_keepgc");
            return;
        }
        if (name == "raw_free") {
            if (target_ == X64Target::Windows) {
                unsupported(e->loc,
                            "raw_alloc/raw_free are not supported by the x86_64-windows target yet");
            }
            need(2);
            int ptrSlot = allocSlot();
            evalExpr(e->args[0]);
            a_.mov(slotMem(ptrSlot), RAX);
            evalExpr(e->args[1]);
            a_.mov(RSI, RAX);
            a_.mov(RDI, slotMem(ptrSlot));
            a_.call("h_rt_raw_free");
            a_.movImm(RAX, 0);
            return;
        }
        if (name == "fence" || name == "compiler_fence") {
            need(1);
            int ov = -1;
            bool known = orderingConstantValue(e->args[0], &ov);
            if (name == "compiler_fence") {
                // The x64 backend emits memory accesses in source order and
                // performs no cross-statement reordering/dead-store
                // elimination, so no machine instruction is needed. A dynamic
                // argument is still evaluated.
                if (!known) evalExpr(e->args[0]);
                a_.movImm(RAX, 0);
                return;
            }
            if (known) {
                // Relaxed: no-op; Acquire: lfence; Release: sfence;
                // AcqRel/SeqCst: full mfence.
                if (ov == kOrderingAcquire) a_.lfence();
                else if (ov == kOrderingRelease) a_.sfence();
                else if (ov == kOrderingAcqRel || ov == kOrderingSeqCst) a_.mfence();
                a_.movImm(RAX, 0);
                return;
            }
            evalExpr(e->args[0]);
            std::string done = newLabel("fence_done");
            std::string acq = newLabel("fence_acq");
            std::string rel = newLabel("fence_rel");
            a_.test(RAX, RAX);
            a_.jcc(E, done);
            a_.cmpImm(RAX, static_cast<int32_t>(kOrderingAcquire));
            a_.jcc(E, acq);
            a_.cmpImm(RAX, static_cast<int32_t>(kOrderingRelease));
            a_.jcc(E, rel);
            a_.mfence();
            a_.jmp(done);
            a_.bind(acq);
            a_.lfence();
            a_.jmp(done);
            a_.bind(rel);
            a_.sfence();
            a_.bind(done);
            a_.movImm(RAX, 0);
            return;
        }
        {
            // Atomic*::new(v): allocate an 8-byte (16-byte aligned from the
            // bump allocator) cell and store the initial value with a plain
            // narrow store, truncating to the atomic width.
            AtomicKind ak = AtomicKind::U32;
            if (name.size() > 5 && name.compare(name.size() - 5, 5, "::new") == 0 &&
                atomicKindFromName(name.substr(0, name.size() - 5), &ak)) {
                if (target_ == X64Target::Windows) {
                    unsupported(e->loc,
                                "atomic types/memory ordering are not supported by the "
                                "x86_64-windows target yet");
                }
                need(1);
                int valSlot = allocSlot();
                evalExpr(e->args[0]);
                a_.mov(slotMem(valSlot), RAX);
                a_.movImm(RDI, 8);
                a_.call("h_rt_alloc");
                a_.mov(R8, slotMem(valSlot));
                int w = atomicWidthBytes(ak);
                if (w == 1) a_.strb(R8, Mem::at(RAX, 0));
                else if (w == 2) a_.strh(R8, Mem::at(RAX, 0));
                else if (w == 4) a_.mov32(Mem::at(RAX, 0), R8);
                else a_.mov(Mem::at(RAX, 0), R8);
                return;
            }
        }
        if (name == "Mutex::new" || name == "RwLock::new" ||
            name == "Condvar::new" || name == "Once::new") {
            // Synchronization primitive constructors. The Windows target
            // keeps the clear target-specific diagnostic; the Linux target
            // allocates the same heap cells as the ARM64 runtime and stores
            // the owned payload (borrowed aggregates deep-cloned, Float bit
            // patterns, Unit 0).
            if (target_ == X64Target::Windows) {
                unsupported(e->loc,
                            "sync primitives (Mutex/RwLock/Condvar/Once) are not supported by "
                            "the x86_64-windows target yet");
            }
            if (name == "Condvar::new") {
                need(0);
                a_.call("h_rt_condvar_new");
                return;
            }
            if (name == "Once::new") {
                need(0);
                a_.call("h_rt_once_new");
                return;
            }
            need(1);
            bool isMutex = name == "Mutex::new";
            TypePtr mt = concrete(e->type);
            TypePtr elem = mt && ((isMutex && mt->kind == TypeKind::Mutex) ||
                                  (!isMutex && mt->kind == TypeKind::RwLock)) &&
                                   !mt->args.empty()
                               ? concrete(mt->args[0])
                               : nullptr;
            if (!elem) {
                unsupported(e->loc, "internal error: " + name + " without a lock type");
            }
            requireValueType(elem, e->loc, "lock payload");
            evalExpr(e->args[0]);
            maybeCloneValue(elem);
            if (isFloatType(elem)) {
                a_.movqFromXmm(RDI, XMM0);
            } else {
                if (elem->kind == TypeKind::Unit || elem->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                a_.mov(RDI, RAX);
            }
            a_.call(isMutex ? "h_rt_mutex_new" : "h_rt_rwlock_new");
            return;
        }
        if (name == "Set::new") {
            need(0);
            TypePtr st = concrete(e->type);
            if (!st || st->kind != TypeKind::Set || st->args.empty()) {
                unsupported(e->loc, "internal error: Set::new without a Set type");
            }
            TypePtr et = concrete(st->args[0]);
            requireValueType(et, e->loc, "Set element");
            a_.movImm(RDI, 0);
            a_.call("h_rt_set_new");
            return;
        }
        if (name == "Map::new") {
            need(0);
            TypePtr mt = concrete(e->type);
            if (!mt || mt->kind != TypeKind::Map || mt->args.size() < 2) {
                unsupported(e->loc, "internal error: Map::new without a Map type");
            }
            TypePtr kt = concrete(mt->args[0]);
            TypePtr vt = concrete(mt->args[1]);
            requireValueType(kt, e->loc, "map key");
            requireValueType(vt, e->loc, "map value");
            a_.movImm(RDI, 0);
            a_.call("h_rt_map_new");
            return;
        }
        if (name == "Box::new") {
            // Built-in Box<T>: an 8-byte heap cell holding the payload slot.
            // The payload is stored owned: borrowed arguments are deep-cloned
            // so the cell never aliases another Box's storage.
            need(1);
            TypePtr bt = concrete(e->type);
            TypePtr elem =
                bt && bt->kind == TypeKind::Box && !bt->args.empty() ? concrete(bt->args[0])
                                                                     : nullptr;
            if (!elem) unsupported(e->loc, "internal error: Box::new without a Box type");
            requireValueType(elem, e->loc, "Box payload");
            int payloadSlot = allocSlot();
            evalExpr(e->args[0]);
            maybeCloneValue(elem);
            if (isFloatType(elem)) {
                a_.movqFromXmm(R11, XMM0);
                a_.mov(slotMem(payloadSlot), R11);
            } else {
                if (elem->kind == TypeKind::Unit || elem->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                a_.mov(slotMem(payloadSlot), RAX);
            }
            a_.movImm(RDI, 8);
            a_.call("h_rt_alloc");
            a_.mov(R8, slotMem(payloadSlot));
            a_.mov(Mem::at(RAX, 0), R8);
            return;
        }
        if (name == "print" || name == "println") {
            evalPrintLike(e, name == "println", false);
            return;
        }
        if (name == "eprintln") {
            evalPrintLike(e, true, true);
            return;
        }
        if (name == "format") {
            evalFormat(e);
            return;
        }
        if (name == "args") {
            need(0);
            a_.call("h_rt_build_args");
            return;
        }
        if (name == "env") {
            need(1);
            evalExpr(e->args[0]);
            a_.mov(RDI, RAX);
            a_.call("h_rt_env");
            return;
        }
        if (name == "read_line") {
            need(0);
            a_.call("h_rt_read_line");
            return;
        }
        if (name == "read_file") {
            need(1);
            evalExpr(e->args[0]);
            a_.mov(RDI, RAX);
            a_.call("h_rt_read_file");
            return;
        }
        if (name == "write_file") {
            need(2);
            evalExpr(e->args[0]);
            int pathSlot = allocSlot();
            a_.mov(slotMem(pathSlot), RAX);
            evalExpr(e->args[1]);
            a_.mov(RSI, RAX);
            a_.mov(RDI, slotMem(pathSlot));
            a_.call("h_rt_write_file");
            return;
        }
        if (name == "now_ms") {
            need(0);
            a_.call("h_rt_now_ms");
            return;
        }
        if (name == "monotonic_ms") {
            need(0);
            a_.call("h_rt_monotonic_ms");
            return;
        }
        if (name == "sleep_ms") {
            need(1);
            evalExpr(e->args[0]);
            a_.mov(RDI, RAX);
            a_.call("h_rt_sleep_ms");
            a_.movImm(RAX, 0);
            return;
        }
        if (name == "exec") {
            need(2);
            evalExpr(e->args[0]);
            int cmdSlot = allocSlot();
            a_.mov(slotMem(cmdSlot), RAX);
            evalExpr(e->args[1]);
            a_.mov(RSI, RAX);
            a_.mov(RDI, slotMem(cmdSlot));
            a_.call("h_rt_exec");
            return;
        }
        if (name == "host_target") {
            need(0);
            loadStrValue(RAX, target_ == X64Target::Windows ? "x86_64-windows"
                                                             : "x86_64-linux");
            return;
        }
        {
            // Host OS builtins implemented by the Linux runtime only; the
            // Windows target reports a clear compile-time diagnostic.
            static const char* const kHostBuiltins[] = {
                "read_dir", "is_file", "is_dir", "create_dir_all", "remove_dir_all",
                "cwd", "canonical_path", "self_exe_path", "read_stdin", "run_inherit",
                "capture_process", "chmod", "temp_dir", "process_id", "remove_file",
                "create_dir",
            };
            bool isHostBuiltin = false;
            for (const char* n : kHostBuiltins) {
                if (name == n) { isHostBuiltin = true; break; }
            }
            if (isHostBuiltin && target_ == X64Target::Windows) {
                unsupported(e->loc, "builtin '" + name +
                                        "' is not supported by the x86_64-windows target yet "
                                        "(implemented on aarch64-linux and x86_64-linux)");
            }
            if (isHostBuiltin) {
                if (name == "read_dir") {
                    need(1); evalExpr(e->args[0]); a_.mov(RDI, RAX);
                    a_.call("h_rt_read_dir"); return;
                }
                if (name == "is_file") {
                    need(1); evalExpr(e->args[0]); a_.mov(RDI, RAX);
                    a_.call("h_rt_is_file"); return;
                }
                if (name == "is_dir") {
                    need(1); evalExpr(e->args[0]); a_.mov(RDI, RAX);
                    a_.call("h_rt_is_dir"); return;
                }
                if (name == "create_dir_all") {
                    need(1); evalExpr(e->args[0]); a_.mov(RDI, RAX);
                    a_.call("h_rt_create_dir_all"); return;
                }
                if (name == "remove_dir_all") {
                    need(1); evalExpr(e->args[0]); a_.mov(RDI, RAX);
                    a_.call("h_rt_remove_dir_all"); return;
                }
                if (name == "cwd") {
                    need(0); a_.call("h_rt_cwd"); return;
                }
                if (name == "canonical_path") {
                    need(1); evalExpr(e->args[0]); a_.mov(RDI, RAX);
                    a_.call("h_rt_canonical_path"); return;
                }
                if (name == "self_exe_path") {
                    need(0); a_.call("h_rt_self_exe_path"); return;
                }
                if (name == "read_stdin") {
                    need(1); evalExpr(e->args[0]); a_.mov(RDI, RAX);
                    a_.call("h_rt_read_stdin"); return;
                }
                if (name == "run_inherit") {
                    need(2);
                    evalExpr(e->args[0]);
                    int cmdSlot = allocSlot();
                    a_.mov(slotMem(cmdSlot), RAX);
                    evalExpr(e->args[1]);
                    a_.mov(RSI, RAX);
                    a_.mov(RDI, slotMem(cmdSlot));
                    a_.call("h_rt_run_inherit");
                    return;
                }
                if (name == "capture_process") {
                    need(5);
                    evalExpr(e->args[0]);
                    int cmdSlot = allocSlot();
                    a_.mov(slotMem(cmdSlot), RAX);
                    evalExpr(e->args[1]);
                    int argsSlot = allocSlot();
                    a_.mov(slotMem(argsSlot), RAX);
                    evalExpr(e->args[2]);
                    int cwdSlot = allocSlot();
                    a_.mov(slotMem(cwdSlot), RAX);
                    evalExpr(e->args[3]);
                    int stdinSlot = allocSlot();
                    a_.mov(slotMem(stdinSlot), RAX);
                    evalExpr(e->args[4]);
                    a_.mov(R8, RAX);
                    a_.mov(RDI, slotMem(cmdSlot));
                    a_.mov(RSI, slotMem(argsSlot));
                    a_.mov(RDX, slotMem(cwdSlot));
                    a_.mov(RCX, slotMem(stdinSlot));
                    a_.call("h_rt_capture_process");
                    return;
                }
                if (name == "chmod") {
                    need(2);
                    evalExpr(e->args[0]);
                    int pathSlot = allocSlot();
                    a_.mov(slotMem(pathSlot), RAX);
                    evalExpr(e->args[1]);
                    a_.mov(RSI, RAX);
                    a_.mov(RDI, slotMem(pathSlot));
                    a_.call("h_rt_chmod");
                    return;
                }
                if (name == "temp_dir") {
                    need(0); a_.call("h_rt_temp_dir"); return;
                }
                if (name == "process_id") {
                    need(0); a_.call("h_rt_process_id"); return;
                }
                if (name == "remove_file") {
                    need(1); evalExpr(e->args[0]); a_.mov(RDI, RAX);
                    a_.call("h_rt_remove_file"); return;
                }
                if (name == "create_dir") {
                    need(1); evalExpr(e->args[0]); a_.mov(RDI, RAX);
                    a_.call("h_rt_create_dir"); return;
                }
            }
        }
        if (name == "clock") {
            need(0);
            a_.call("h_rt_clock");
            a_.movqToXmm(XMM0, RAX);
            return;
        }
        if (name == "json_parse") {
            need(1);
            evalExpr(e->args[0]);
            a_.mov(RDI, RAX);
            a_.call("h_rt_json_parse");
            return;
        }
        if (name == "json_stringify" || name == "json_stringify_pretty") {
            need(1);
            evalExpr(e->args[0]);
            a_.mov(RDI, RAX);
            a_.call(name == "json_stringify" ? "h_rt_json_stringify"
                                             : "h_rt_json_stringify_pretty");
            return;
        }
        if (name == "json_null") {
            need(0);
            a_.call("h_rt_json_null");
            return;
        }
        if (name == "json_float") {
            need(1);
            evalExpr(e->args[0]);
            a_.movqFromXmm(RDI, XMM0);
            a_.call("h_rt_json_float");
            return;
        }
        if (name == "json_bool" || name == "json_int" || name == "json_string" ||
            name == "json_array" || name == "json_object") {
            need(1);
            evalExpr(e->args[0]);
            a_.mov(RDI, RAX);
            a_.call("h_rt_json_" + name.substr(5));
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
            if (at && at->kind == TypeKind::Map) {
                a_.mov(RDI, RAX);
                a_.call("h_rt_map_len");
                return;
            }
            if (at && at->kind == TypeKind::Set) {
                a_.mov(RDI, RAX);
                a_.call("h_rt_set_len");
                return;
            }
            unsupported(e->loc, "len() is only supported for arrays, strings, maps, and sets by the x64 backend yet");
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
            TypePtr resT = concrete(e->type);
            TypePtr vt = (resT && resT->kind == TypeKind::Array && !resT->args.empty())
                             ? concrete(resT->args[0])
                             : concrete(e->args[0]->type);
            requireValueType(vt, e->loc, "filled_array element");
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
            if (!needsClone(vt)) {
                a_.mov(RSI, RAX);
                a_.mov(RDI, slotMem(valSlot));
                a_.call("h_rt_arr_filled");
                return;
            }
            // Aggregate elements: every slot gets its own deep copy. The
            // count is checked before allocating (negative count panics with
            // the same message as the runtime helper).
            int cntSlot = allocSlot();
            a_.mov(slotMem(cntSlot), RAX);
            std::string nonneg = newLabel("fill_nonneg");
            a_.test(RAX, RAX);
            a_.jcc(NS, nonneg);
            loadStrChars(RDI, rt_.msgFilled);
            a_.call("h_rt_panic");
            a_.bind(nonneg);
            a_.mov(RDI, slotMem(cntSlot));
            a_.call("h_rt_arr_new");
            int arrSlot = allocSlot();
            a_.mov(slotMem(arrSlot), RAX);
            a_.mov(R8, slotMem(arrSlot));
            a_.mov(R9, slotMem(cntSlot));
            a_.mov(Mem::at(R8, 0), R9);  // len = count
            int idxSlot = allocSlot();
            a_.movImm(RAX, 0);
            a_.mov(slotMem(idxSlot), RAX);
            std::string loop = newLabel("fill_loop");
            std::string done = newLabel("fill_done");
            std::string cl = ensureCloneHelper(vt);
            a_.bind(loop);
            a_.mov(R9, slotMem(idxSlot));
            a_.mov(R10, slotMem(cntSlot));
            a_.cmp(R9, R10);
            a_.jcc(AE, done);
            a_.mov(RDI, slotMem(valSlot));
            a_.call(cl);
            a_.mov(R8, slotMem(arrSlot));
            a_.mov(R10, slotMem(idxSlot));
            a_.mov(Mem::indexed(R8, R10, 8, 16), RAX);
            a_.mov(R9, slotMem(idxSlot));
            a_.addImm(R9, 1);
            a_.mov(slotMem(idxSlot), R9);
            a_.jmp(loop);
            a_.bind(done);
            a_.mov(RAX, slotMem(arrSlot));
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
                std::string chooseA = newLabel("mm_a");
                std::string endLabel = newLabel("mm_end");
                // H semantics: min(a, b) = a < b ? a : b and
                // max(a, b) = a > b ? a : b (NaN comparisons are false, so
                // an unordered pair selects the second operand b). The
                // "above" condition (CF=0 && ZF=0) is false for unordered
                // ucomisd results, so compare in the direction that makes
                // the select condition exactly the ordered comparison:
                if (name == "min") {
                    a_.ucomisd(XMM0, XMM1);   // b > a  <=>  a < b (ordered)
                    a_.jcc(A, chooseA);
                } else {
                    a_.ucomisd(XMM1, XMM0);   // a > b (ordered)
                    a_.jcc(A, chooseA);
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
        if (name == "sqrt" || name == "floor" || name == "ceil" || name == "round") {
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
            } else if (name == "ceil") {
                a_.roundsd(XMM0, XMM0, RoundMode::Ceil);
            } else {
                emitFloatRound();
            }
            return;
        }
        if (name == "sin" || name == "cos" || name == "tan" || name == "log" || name == "exp") {
            need(1);
            TypePtr t = concrete(e->args[0]->type);
            if (!t || t->kind != TypeKind::Float) {
                unsupported(e->loc, name + "() expects Float");
            }
            evalExpr(e->args[0]);
            a_.movqFromXmm(RDI, XMM0);
            a_.call("h_rt_" + name);
            a_.movqToXmm(XMM0, RAX);
            return;
        }
        if (name == "pow") {
            need(2);
            TypePtr t0 = concrete(e->args[0]->type);
            TypePtr t1 = concrete(e->args[1]->type);
            if (!t0 || t0->kind != TypeKind::Float || !t1 || t1->kind != TypeKind::Float) {
                unsupported(e->loc, "pow() expects Float arguments");
            }
            evalExpr(e->args[0]);
            int baseSlot = allocSlot();
            a_.movqFromXmm(R11, XMM0);
            a_.mov(slotMem(baseSlot), R11);
            evalExpr(e->args[1]);
            a_.movqFromXmm(RSI, XMM0);
            a_.mov(RDI, slotMem(baseSlot));
            a_.call("h_rt_pow");
            a_.movqToXmm(XMM0, RAX);
            return;
        }
        if (name == "spawn") {
            need(1);
            // The argument is a zero-argument closure: a pointer to
            // [code_ptr, captures...] (see evalLambda).  The runtime starts a
            // thread that invokes the closure with R10 = closure + 8.
            evalExpr(e->args[0]);
            a_.mov(RDI, RAX);
            a_.call("h_rt_thread_spawn");
            return;
        }
        if (name == "__join_capture") {
            need(1);
            evalExpr(e->args[0]);
            a_.mov(RDI, RAX);
            a_.call("h_rt_thread_join_capture");
            int errSlot = allocSlot();
            a_.mov(slotMem(errSlot), RAX);
            std::string someLbl = newLabel("jc_some");
            std::string doneLbl = newLabel("jc_done");
            a_.test(RAX, RAX);
            a_.jcc(NE, someLbl);
            emitMakeTagged(1, -1);
            a_.jmp(doneLbl);
            a_.bind(someLbl);
            emitMakeTagged(0, errSlot);
            a_.bind(doneLbl);
            return;
        }
        if (name == "channel") {
            if (e->args.size() == 1) {
                // channel<T>(capacity): the runtime validates capacity > 0.
                evalExpr(e->args[0]);
                a_.mov(RDI, RAX);
                a_.call("h_rt_channel_new_cap");
                return;
            }
            need(0);
            a_.call("h_rt_channel_new");
            return;
        }
        if (name == "tcp_listen" || name == "tcp_accept" || name == "tcp_read" ||
            name == "tcp_write" || name == "tcp_close" || name == "tcp_connect") {
            // Shared calling logic on both targets: Linux calls the syscall
            // runtime, Windows calls the Winsock 2 runtime (W3).
            if (name == "tcp_listen") {
                need(1);
                evalExpr(e->args[0]);
                a_.mov(RDI, RAX);
                a_.call("h_rt_tcp_listen");
                return;
            }
            if (name == "tcp_accept") {
                need(1);
                evalExpr(e->args[0]);
                a_.mov(RDI, RAX);
                a_.call("h_rt_tcp_accept");
                return;
            }
            if (name == "tcp_close") {
                need(1);
                evalExpr(e->args[0]);
                a_.mov(RDI, RAX);
                a_.call("h_rt_tcp_close");
                return;
            }
            if (name == "tcp_read" || name == "tcp_write" || name == "tcp_connect") {
                need(2);
                int firstSlot = allocSlot();
                evalExpr(e->args[0]);
                a_.mov(slotMem(firstSlot), RAX);
                evalExpr(e->args[1]);
                a_.mov(RSI, RAX);
                a_.mov(RDI, slotMem(firstSlot));
                if (name == "tcp_read") {
                    a_.call("h_rt_tcp_read");
                } else if (name == "tcp_write") {
                    a_.call("h_rt_tcp_write");
                } else {
                    a_.call("h_rt_tcp_connect");
                }
                return;
            }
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
        if (s->iter_expr && s->iter_expr->kind == Expr::Kind::Range) {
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
            return;
        }
        TypePtr it = concrete(s->iter_expr ? s->iter_expr->type : nullptr);
        if (!it) unsupported(s->loc, "cannot determine for-loop iterable type");
        if (it->kind == TypeKind::Array) {
            // ARM64 semantics: the array expression is evaluated once; each
            // iteration reloads the length from the array header (the root is
            // protected against mutation by sema) and reads the element slot.
            // Aggregate elements follow H value semantics because the loop
            // variable is immutable and every owning transfer clones.
            if (it->args.empty()) {
                unsupported(s->loc, "for loop over an array with unknown element type");
            }
            TypePtr elemT = s->iter_type ? concrete(s->iter_type) : concrete(it->args[0]);
            if (!elemT) elemT = concrete(it->args[0]);
            if (!elemT) unsupported(s->loc, "for loop element type is unknown");
            requireValueType(elemT, s->loc, "for-loop element");
            evalExpr(s->iter_expr);
            int arrSlot = allocSlot();
            a_.mov(slotMem(arrSlot), RAX);
            int idxSlot = allocSlot();
            a_.movImm(RAX, 0);
            a_.mov(slotMem(idxSlot), RAX);
            int varSlot = allocSlot();
            pushScope();
            declareLocal(s->iter_name, varSlot, elemT);
            std::string head = newLabel("forarr_head");
            std::string inc = newLabel("forarr_inc");
            std::string end = newLabel("forarr_end");
            a_.bind(head);
            a_.mov(R8, slotMem(arrSlot));
            a_.mov(R9, slotMem(idxSlot));
            a_.mov(R10, Mem::at(R8, 0));  // len
            a_.cmp(R9, R10);
            a_.jcc(AE, end);
            a_.mov(RAX, Mem::indexed(R8, R9, 8, 16));
            a_.mov(slotMem(varSlot), RAX);  // raw bits (Float/aggregate/primitive)
            loops_.push_back(LoopCtx{end, inc});
            genBlock(s->block);
            loops_.pop_back();
            a_.bind(inc);
            a_.mov(RAX, slotMem(idxSlot));
            a_.addImm(RAX, 1);
            a_.mov(slotMem(idxSlot), RAX);
            a_.jmp(head);
            a_.bind(end);
            a_.movImm(RAX, 0);
            popScope();
            return;
        }
        if (it->kind == TypeKind::String) {
            // ARM64 semantics: the string expression is evaluated once and
            // its length snapshotted at loop start; each iteration yields a
            // freshly allocated 1-byte String holding the next UTF-8 byte.
            evalExpr(s->iter_expr);
            int strSlot = allocSlot();
            a_.mov(slotMem(strSlot), RAX);
            int lenSlot = allocSlot();
            a_.mov(R8, slotMem(strSlot));
            a_.mov(R9, Mem::at(R8, -8));
            a_.mov(slotMem(lenSlot), R9);
            int idxSlot = allocSlot();
            a_.movImm(RAX, 0);
            a_.mov(slotMem(idxSlot), RAX);
            int varSlot = allocSlot();
            int byteSlot = allocSlot();
            pushScope();
            declareLocal(s->iter_name, varSlot, makePrimType(TypeKind::String));
            std::string head = newLabel("forstr_head");
            std::string inc = newLabel("forstr_inc");
            std::string end = newLabel("forstr_end");
            a_.bind(head);
            a_.mov(R9, slotMem(idxSlot));
            a_.mov(R10, slotMem(lenSlot));
            a_.cmp(R9, R10);
            a_.jcc(AE, end);
            a_.mov(R8, slotMem(strSlot));
            a_.mov(R9, slotMem(idxSlot));
            a_.ldrb(RAX, Mem::indexed(R8, R9, 1, 0));
            a_.mov(slotMem(byteSlot), RAX);
            a_.movImm(RDI, 9);  // 8-byte length header + 1 byte
            a_.call("h_rt_alloc");
            a_.movImm(R8, 1);
            a_.mov(Mem::at(RAX, 0), R8);
            a_.mov(R9, slotMem(byteSlot));
            a_.strb(R9, Mem::at(RAX, 8));
            a_.addImm(RAX, 8);
            a_.mov(slotMem(varSlot), RAX);
            loops_.push_back(LoopCtx{end, inc});
            genBlock(s->block);
            loops_.pop_back();
            a_.bind(inc);
            a_.mov(RAX, slotMem(idxSlot));
            a_.addImm(RAX, 1);
            a_.mov(slotMem(idxSlot), RAX);
            a_.jmp(head);
            a_.bind(end);
            a_.movImm(RAX, 0);
            popScope();
            return;
        }
        if (it->kind == TypeKind::Iterator) {
            // The iterable is evaluated once into a loop-local iterator value
            // (deep-cloned for places, so iterating a variable snapshots it)
            // and each iteration calls the node's next_fn. `break`/`continue`
            // jump to the same labels as the other for forms.
            TypePtr elemT = s->iter_type ? concrete(s->iter_type) : nullptr;
            if (!elemT) unsupported(s->loc, "for loop element type is unknown");
            requireValueType(elemT, s->loc, "for-loop element");
            evalOwnedValue(s->iter_expr, it);
            int iterSlot = allocSlot();
            a_.mov(slotMem(iterSlot), RAX);
            int varSlot = allocSlot();
            pushScope();
            declareLocal(s->iter_name, varSlot, elemT);
            std::string head = newLabel("forit_head");
            std::string inc = newLabel("forit_inc");
            std::string end = newLabel("forit_end");
            a_.bind(head);
            emitIterNextCall(iterSlot);
            a_.test(RDX, RDX);
            a_.jcc(E, end);
            a_.mov(slotMem(varSlot), RAX);
            loops_.push_back(LoopCtx{end, inc});
            genBlock(s->block);
            loops_.pop_back();
            a_.bind(inc);
            a_.jmp(head);
            a_.bind(end);
            a_.movImm(RAX, 0);
            popScope();
            return;
        }
        unsupported(s->loc, "for loops over type '" + typeToString(it) +
                                "' are not supported by the x64 backend yet");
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
                    maybeCloneValue(vt);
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
                    maybeCloneValue(retType_);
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
    // Per-type clone/equality helper emission
    // ------------------------------------------------------------------

    size_t helperPrologue() {
        a_.push(RBP);
        a_.mov(RBP, RSP);
        return a_.emitFrameSubPlaceholder();
    }

    void helperEpilogue(size_t frameAt) {
        a_.mov(RSP, RBP);
        a_.pop(RBP);
        a_.ret();
        long long frame = (static_cast<long long>(slots_) * 8 + 15) / 16 * 16;
        if (frame > 0x7FFFFFF0LL) {
            unsupported(SourceLoc{}, "x64 helper uses too many temporaries");
        }
        a_.patchFrameSub(frameAt, static_cast<uint32_t>(frame));
    }

    // h_clone_T<n>(RDI = value) -> RAX = deep value copy. Arrays are rebuilt
    // with h_rt_arr_new (overflow-checked) and each element cloned; structs
    // are allocated with 8*fields bytes and each field cloned; enums with
    // 8 + 8*nslots bytes, copying the tag and deep-cloning the active
    // variant's payload slots. Primitive/Float slots are copied bitwise.
    void emitCloneHelper(const TypePtr& tIn, const std::string& label) {
        TypePtr t = concrete(tIn);
        a_.bind(label);
        if (!t || !needsClone(t)) {
            a_.ret();
            return;
        }
        if (t->kind == TypeKind::Dyn) {
            ensureDynHelpers();
            a_.jmp("h_dyn_clone");
            return;
        }
        if (t->kind == TypeKind::Iterator) {
            // Iterator<T> values are heap state-machine nodes whose header
            // stores a specialized clone function (node[8]); cloning deep-
            // copies the node, its child iterators and any array it owns
            // (closures are immutable and shared). Copying an iterator value
            // therefore never shares mutable state.
            a_.mov(RAX, Mem::at(RDI, 8));
            a_.callReg(RAX);
            a_.ret();
            return;
        }
        int savedSlots = slots_;
        slots_ = 0;
        size_t frameAt = helperPrologue();
        int srcSlot = allocSlot();
        a_.mov(slotMem(srcSlot), RDI);
        if (t->kind == TypeKind::Array) {
            TypePtr elem = concrete(t->args.empty() ? nullptr : t->args[0]);
            std::string elemClone = elem ? ensureCloneHelper(elem) : "";
            int lenSlot = allocSlot();
            a_.mov(R8, slotMem(srcSlot));
            a_.mov(R9, Mem::at(R8, 0));
            a_.mov(slotMem(lenSlot), R9);
            a_.mov(RDI, R9);
            a_.call("h_rt_arr_new");
            int dstSlot = allocSlot();
            a_.mov(slotMem(dstSlot), RAX);
            a_.mov(R8, slotMem(dstSlot));
            a_.mov(R9, slotMem(lenSlot));
            a_.mov(Mem::at(R8, 0), R9);  // dst.len = len
            int idxSlot = allocSlot();
            a_.movImm(RAX, 0);
            a_.mov(slotMem(idxSlot), RAX);
            std::string loop = newLabel("arrclone_loop");
            std::string done = newLabel("arrclone_done");
            a_.bind(loop);
            a_.mov(R9, slotMem(idxSlot));
            a_.mov(R10, slotMem(lenSlot));
            a_.cmp(R9, R10);
            a_.jcc(AE, done);
            a_.mov(R8, slotMem(srcSlot));
            a_.mov(R10, slotMem(idxSlot));
            a_.mov(RAX, Mem::indexed(R8, R10, 8, 16));
            if (!elemClone.empty()) {
                a_.mov(RDI, RAX);
                a_.call(elemClone);
            }
            a_.mov(R8, slotMem(dstSlot));
            a_.mov(R10, slotMem(idxSlot));
            a_.mov(Mem::indexed(R8, R10, 8, 16), RAX);
            a_.mov(R9, slotMem(idxSlot));
            a_.addImm(R9, 1);
            a_.mov(slotMem(idxSlot), R9);
            a_.jmp(loop);
            a_.bind(done);
            a_.mov(RAX, slotMem(dstSlot));
        } else if (t->kind == TypeKind::Struct) {
            auto fields = structFieldTypes(t);
            StructLayout layout = layoutOfStruct(t);
            if (fields.size() > 0x0FFFFFFFFFFFFFFFULL) {
                unsupported(SourceLoc{}, "struct is too large for the x64 backend");
            }
            std::vector<std::string> clones;
            for (auto& ft : fields) {
                clones.push_back(needsClone(ft) ? ensureCloneHelper(ft) : "");
            }
            a_.movImm(RDI, static_cast<uint64_t>(layout.size));
            a_.call("h_rt_alloc");
            int dstSlot = allocSlot();
            a_.mov(slotMem(dstSlot), RAX);
            for (size_t i = 0; i < fields.size(); ++i) {
                a_.mov(R8, slotMem(srcSlot));
                if (clones[i].empty()) {
                    emitLoadFieldBits(R8, t, static_cast<int>(i), fields[i], RAX);
                } else {
                    emitLoadFieldBits(R8, t, static_cast<int>(i), fields[i], RDI);
                    a_.call(clones[i]);
                }
                a_.mov(R8, slotMem(dstSlot));
                emitStoreFieldBits(R8, t, static_cast<int>(i), fields[i], RAX);
            }
            a_.mov(RAX, slotMem(dstSlot));
        } else if (t->kind == TypeKind::Map) {
            // Deep copy through h_rt_map_clone: the runtime creates a fresh
            // map and appends each entry, cloning aggregate values with the
            // per-type clone helper; keys are hashable primitives.
            TypePtr kt = concrete(t->args.size() > 0 ? t->args[0] : nullptr);
            TypePtr vt = concrete(t->args.size() > 1 ? t->args[1] : nullptr);
            std::string eq = kt ? ensureEqHelper(kt) : "";
            std::string ck = (kt && needsClone(kt)) ? ensureCloneHelper(kt) : "";
            std::string cv = (vt && needsClone(vt)) ? ensureCloneHelper(vt) : "";
            a_.mov(RDI, slotMem(srcSlot));
            if (!eq.empty()) {
                a_.movAbs(RSI, eq);
            } else {
                a_.movImm(RSI, 0);
            }
            if (!ck.empty()) {
                a_.movAbs(RDX, ck);
            } else {
                a_.movImm(RDX, 0);
            }
            if (!cv.empty()) {
                a_.movAbs(RCX, cv);
            } else {
                a_.movImm(RCX, 0);
            }
            a_.call("h_rt_map_clone");
        } else if (t->kind == TypeKind::Set) {
            // Deep copy through h_rt_set_clone: fresh set with capacity len;
            // aggregate elements are cloned with their per-type helper.
            TypePtr elem = concrete(t->args.empty() ? nullptr : t->args[0]);
            std::string cl = (elem && needsClone(elem)) ? ensureCloneHelper(elem) : "";
            a_.mov(RDI, slotMem(srcSlot));
            if (cl.empty()) {
                a_.movImm(RSI, 0);
            } else {
                a_.movAbs(RSI, cl);
            }
            a_.call("h_rt_set_clone");
        } else if (t->kind == TypeKind::Box) {
            // Box<T>: one fresh 8-byte cell holding a deep clone of the
            // payload slot. Scalar payloads are copied; heap aggregates are
            // cloned with their own helper.
            TypePtr elem = concrete(t->args.empty() ? nullptr : t->args[0]);
            std::string elemClone =
                (elem && needsClone(elem)) ? ensureCloneHelper(elem) : "";
            int dstSlot = allocSlot();
            a_.movImm(RDI, 8);
            a_.call("h_rt_alloc");
            a_.mov(slotMem(dstSlot), RAX);
            a_.mov(R8, slotMem(srcSlot));
            a_.mov(RDI, Mem::at(R8, 0));
            if (!elemClone.empty()) {
                a_.call(elemClone);
            } else {
                a_.mov(RAX, RDI);
            }
            a_.mov(R8, slotMem(dstSlot));
            a_.mov(Mem::at(R8, 0), RAX);
            a_.mov(RAX, slotMem(dstSlot));
        } else {
            // Enum
            int nslots = enumSlots(t);
            if (nslots < 0) {
                unsupported(SourceLoc{}, "enum is too large for the x64 backend");
            }
            size_t size = 8 + static_cast<size_t>(nslots) * 8;
            a_.movImm(RDI, size);
            a_.call("h_rt_alloc");
            int dstSlot = allocSlot();
            a_.mov(slotMem(dstSlot), RAX);
            a_.mov(R8, slotMem(srcSlot));
            a_.mov(R9, Mem::at(R8, 0));
            a_.mov(R10, slotMem(dstSlot));
            a_.mov(Mem::at(R10, 0), R9);  // tag
            struct VariantCloneInfo {
                int variant = 0;
                std::vector<std::pair<size_t, std::string>> payloads;
            };
            std::vector<VariantCloneInfo> vinfos;
            for (size_t v = 0; v < t->edef->variants.size(); ++v) {
                auto pts = variantPayloadTypes(t, static_cast<int>(v));
                if (pts.empty()) continue;
                VariantCloneInfo info;
                info.variant = static_cast<int>(v);
                for (size_t i = 0; i < pts.size(); ++i) {
                    // Every payload slot of the active variant is copied;
                    // aggregate payloads are replaced by their deep clone.
                    info.payloads.emplace_back(
                        i, needsClone(pts[i]) ? ensureCloneHelper(pts[i]) : std::string());
                }
                vinfos.push_back(std::move(info));
            }
            if (!vinfos.empty()) {
                std::string done = newLabel("enumclone_done");
                for (auto& info : vinfos) {
                    std::string next = newLabel("enumclone_next");
                    a_.mov(R8, slotMem(srcSlot));
                    a_.mov(R9, Mem::at(R8, 0));
                    a_.cmpImm(R9, info.variant);
                    a_.jcc(NE, next);
                    for (auto& p : info.payloads) {
                        int32_t off = static_cast<int32_t>(8 + 8 * p.first);
                        if (p.second.empty()) {
                            a_.mov(R8, slotMem(srcSlot));
                            a_.mov(RAX, Mem::at(R8, off));
                        } else {
                            a_.mov(R8, slotMem(srcSlot));
                            a_.mov(RDI, Mem::at(R8, off));
                            a_.call(p.second);
                        }
                        a_.mov(R8, slotMem(dstSlot));
                        a_.mov(Mem::at(R8, off), RAX);
                    }
                    a_.jmp(done);
                    a_.bind(next);
                }
                a_.bind(done);
            }
            a_.mov(RAX, slotMem(dstSlot));
        }
        helperEpilogue(frameAt);
        slots_ = savedSlots;
    }

    // h_eq_T<n>(RDI = a, RSI = b) -> RAX = 0/1. Float equality is ordered
    // (NaN != NaN); aggregates compare structurally (tag + active payload for
    // enums, field-by-field for structs, element-by-element for arrays).
    void emitEqHelper(const TypePtr& tIn, const std::string& label) {
        TypePtr t = concrete(tIn);
        a_.bind(label);
        if (!t) {
            a_.movImm(RAX, 0);
            a_.ret();
            return;
        }
        if (t->kind == TypeKind::Dyn) {
            ensureDynHelpers();
            a_.jmp("h_dyn_eq");
            return;
        }
        if (t->kind == TypeKind::Int || t->kind == TypeKind::Bool ||
            t->kind == TypeKind::Pointer) {
            a_.cmp(RDI, RSI);
            a_.setcc(E, RAX);
            a_.movzx8(RAX, RAX);
            a_.ret();
            return;
        }
        if (t->kind == TypeKind::String) {
            a_.jmp("h_rt_str_eq");
            return;
        }
        if (t->kind == TypeKind::Float) {
            a_.movqToXmm(XMM0, RDI);
            a_.movqToXmm(XMM1, RSI);
            a_.ucomisd(XMM0, XMM1);
            a_.setcc(E, RAX);
            a_.movzx8(RAX, RAX);
            a_.setcc(NP, R11);
            a_.movzx8(R11, R11);
            a_.and_(RAX, R11);
            a_.ret();
            return;
        }
        if (t->kind == TypeKind::Unit) {
            a_.movImm(RAX, 1);
            a_.ret();
            return;
        }
        if (t->kind == TypeKind::Json) {
            a_.jmp("h_rt_json_eq");
            return;
        }
        if (t->kind == TypeKind::Function) {
            unsupported(SourceLoc{}, "equality for type '" + typeToString(t) +
                                         "' is not supported by the x64 backend yet");
        }
        if (t->kind != TypeKind::Array && t->kind != TypeKind::Struct &&
            t->kind != TypeKind::Enum && t->kind != TypeKind::Map &&
            t->kind != TypeKind::Set &&
            t->kind != TypeKind::Box) {
            unsupported(SourceLoc{}, "equality for type '" + typeToString(t) +
                                         "' is not supported by the x64 backend yet");
        }
        int savedSlots = slots_;
        slots_ = 0;
        size_t frameAt = helperPrologue();
        int aSlot = allocSlot();
        a_.mov(slotMem(aSlot), RDI);
        int bSlot = allocSlot();
        a_.mov(slotMem(bSlot), RSI);
        std::string trueLabel = newLabel("eq_true");
        std::string falseLabel = newLabel("eq_false");
        std::string endLabel = newLabel("eq_end");
        if (t->kind == TypeKind::Map) {
            // Order-independent map equality (mirrors ARM64): same length,
            // every key of a exists in b with an equal value (keys are unique
            // in a, so the lengths plus every membership check are enough).
            TypePtr kt = concrete(t->args.size() > 0 ? t->args[0] : nullptr);
            TypePtr vt = concrete(t->args.size() > 1 ? t->args[1] : nullptr);
            std::string eqKey = kt ? ensureEqHelper(kt) : "";
            std::string eqVal = vt ? ensureEqHelper(vt) : "";
            int lenSlot = allocSlot();
            a_.mov(R8, slotMem(aSlot));
            a_.mov(R9, Mem::at(R8, 0));
            a_.mov(slotMem(lenSlot), R9);
            a_.mov(R10, slotMem(bSlot));
            a_.mov(R11, Mem::at(R10, 0));
            a_.cmp(R9, R11);
            a_.jcc(NE, falseLabel);
            int keysSlot = allocSlot();
            a_.mov(RDI, slotMem(aSlot));
            a_.movImm(RSI, 0);
            a_.call("h_rt_map_keys");
            a_.mov(slotMem(keysSlot), RAX);
            int keySlot = allocSlot();
            int valBSlot = allocSlot();
            int idxSlot = allocSlot();
            a_.movImm(RAX, 0);
            a_.mov(slotMem(idxSlot), RAX);
            std::string loop = newLabel("eq_map");
            a_.bind(loop);
            a_.mov(R9, slotMem(idxSlot));
            a_.mov(R10, slotMem(lenSlot));
            a_.cmp(R9, R10);
            a_.jcc(AE, trueLabel);
            a_.mov(R8, slotMem(keysSlot));
            a_.mov(R10, slotMem(idxSlot));
            a_.mov(RAX, Mem::indexed(R8, R10, 8, 16));
            a_.mov(slotMem(keySlot), RAX);
            // Look up the key in b.
            a_.mov(RDI, slotMem(bSlot));
            a_.mov(RSI, slotMem(keySlot));
            a_.movAbs(RDX, eqKey);
            a_.call("h_rt_map_get");
            a_.test(RDX, RDX);
            a_.jcc(E, falseLabel);
            a_.mov(slotMem(valBSlot), RAX);
            // Look up the same key in a and compare the two values.
            a_.mov(RDI, slotMem(aSlot));
            a_.mov(RSI, slotMem(keySlot));
            a_.movAbs(RDX, eqKey);
            a_.call("h_rt_map_get");
            a_.mov(RDI, RAX);
            a_.mov(RSI, slotMem(valBSlot));
            a_.call(eqVal);
            a_.test(RAX, RAX);
            a_.jcc(E, falseLabel);
            a_.mov(R9, slotMem(idxSlot));
            a_.inc(R9);
            a_.mov(slotMem(idxSlot), R9);
            a_.jmp(loop);
        } else if (t->kind == TypeKind::Set) {
            // Order-independent set equality (mirrors ARM64): same length,
            // every element of a is contained in b (elements are unique in a,
            // so the lengths plus every membership check are enough).
            TypePtr et = concrete(t->args.empty() ? nullptr : t->args[0]);
            if (!et) {
                unsupported(SourceLoc{}, "equality for Set without an element type");
            }
            std::string eqElem = ensureEqHelper(et);
            int lenSlot = allocSlot();
            a_.mov(R8, slotMem(aSlot));
            a_.mov(R9, Mem::at(R8, 0));
            a_.mov(slotMem(lenSlot), R9);
            a_.mov(R10, slotMem(bSlot));
            a_.mov(R11, Mem::at(R10, 0));
            a_.cmp(R9, R11);
            a_.jcc(NE, falseLabel);
            int valsSlot = allocSlot();
            a_.mov(RDI, slotMem(aSlot));
            a_.movImm(RSI, 0);
            a_.call("h_rt_set_values");
            a_.mov(slotMem(valsSlot), RAX);
            int elemSlot = allocSlot();
            int idxSlot = allocSlot();
            a_.movImm(RAX, 0);
            a_.mov(slotMem(idxSlot), RAX);
            std::string loop = newLabel("eq_set");
            a_.bind(loop);
            a_.mov(R9, slotMem(idxSlot));
            a_.mov(R10, slotMem(lenSlot));
            a_.cmp(R9, R10);
            a_.jcc(AE, trueLabel);
            a_.mov(R8, slotMem(valsSlot));
            a_.mov(R10, slotMem(idxSlot));
            a_.mov(RAX, Mem::indexed(R8, R10, 8, 16));
            a_.mov(slotMem(elemSlot), RAX);
            a_.mov(RDI, slotMem(bSlot));
            a_.mov(RSI, slotMem(elemSlot));
            a_.movAbs(RDX, eqElem);
            a_.call("h_rt_set_contains");
            a_.test(RAX, RAX);
            a_.jcc(E, falseLabel);
            a_.mov(R9, slotMem(idxSlot));
            a_.inc(R9);
            a_.mov(slotMem(idxSlot), R9);
            a_.jmp(loop);
        } else if (t->kind == TypeKind::Array) {
            TypePtr elem = concrete(t->args.empty() ? nullptr : t->args[0]);
            std::string elemEq = ensureEqHelper(elem);
            int lenSlot = allocSlot();
            a_.mov(R8, slotMem(aSlot));
            a_.mov(R9, Mem::at(R8, 0));
            a_.mov(slotMem(lenSlot), R9);
            a_.mov(R10, slotMem(bSlot));
            a_.mov(R11, Mem::at(R10, 0));
            a_.cmp(R9, R11);
            a_.jcc(NE, falseLabel);
            int idxSlot = allocSlot();
            a_.movImm(RAX, 0);
            a_.mov(slotMem(idxSlot), RAX);
            std::string loop = newLabel("eqarr_loop");
            a_.bind(loop);
            a_.mov(R9, slotMem(idxSlot));
            a_.mov(R10, slotMem(lenSlot));
            a_.cmp(R9, R10);
            a_.jcc(AE, trueLabel);
            a_.mov(R8, slotMem(aSlot));
            a_.mov(R10, slotMem(idxSlot));
            a_.mov(RDI, Mem::indexed(R8, R10, 8, 16));
            a_.mov(R8, slotMem(bSlot));
            a_.mov(R10, slotMem(idxSlot));
            a_.mov(RSI, Mem::indexed(R8, R10, 8, 16));
            a_.call(elemEq);
            a_.test(RAX, RAX);
            a_.jcc(E, falseLabel);
            a_.mov(R9, slotMem(idxSlot));
            a_.addImm(R9, 1);
            a_.mov(slotMem(idxSlot), R9);
            a_.jmp(loop);
        } else if (t->kind == TypeKind::Struct) {
            auto fields = structFieldTypes(t);
            for (size_t i = 0; i < fields.size(); ++i) {
                std::string feq = ensureEqHelper(fields[i]);
                a_.mov(R8, slotMem(aSlot));
                emitLoadFieldBits(R8, t, static_cast<int>(i), fields[i], RDI);
                a_.mov(R8, slotMem(bSlot));
                emitLoadFieldBits(R8, t, static_cast<int>(i), fields[i], RSI);
                a_.call(feq);
                a_.test(RAX, RAX);
                a_.jcc(E, falseLabel);
            }
            a_.jmp(trueLabel);
        } else if (t->kind == TypeKind::Box) {
            // Structural equality on the payload stored in each cell.
            TypePtr elem = concrete(t->args.empty() ? nullptr : t->args[0]);
            std::string elemEq = ensureEqHelper(elem);
            a_.mov(R8, slotMem(aSlot));
            a_.mov(RDI, Mem::at(R8, 0));
            a_.mov(R8, slotMem(bSlot));
            a_.mov(RSI, Mem::at(R8, 0));
            a_.call(elemEq);
            a_.test(RAX, RAX);
            a_.jcc(E, falseLabel);
            a_.jmp(trueLabel);
        } else {
            // Enum: tags must match, then compare the active variant payload.
            a_.mov(R8, slotMem(aSlot));
            a_.mov(R9, Mem::at(R8, 0));
            a_.mov(R10, slotMem(bSlot));
            a_.mov(R11, Mem::at(R10, 0));
            a_.cmp(R9, R11);
            a_.jcc(NE, falseLabel);
            for (size_t v = 0; v < t->edef->variants.size(); ++v) {
                auto pts = variantPayloadTypes(t, static_cast<int>(v));
                if (pts.empty()) continue;
                std::string next = newLabel("eqenum_next");
                a_.mov(R8, slotMem(aSlot));
                a_.mov(R9, Mem::at(R8, 0));
                a_.cmpImm(R9, static_cast<int32_t>(v));
                a_.jcc(NE, next);
                for (size_t i = 0; i < pts.size(); ++i) {
                    std::string feq = ensureEqHelper(pts[i]);
                    int32_t off = static_cast<int32_t>(8 + 8 * i);
                    a_.mov(R8, slotMem(aSlot));
                    a_.mov(RDI, Mem::at(R8, off));
                    a_.mov(R8, slotMem(bSlot));
                    a_.mov(RSI, Mem::at(R8, off));
                    a_.call(feq);
                    a_.test(RAX, RAX);
                    a_.jcc(E, falseLabel);
                }
                a_.jmp(trueLabel);
                a_.bind(next);
            }
            a_.jmp(trueLabel);
        }
        a_.bind(trueLabel);
        a_.movImm(RAX, 1);
        a_.jmp(endLabel);
        a_.bind(falseLabel);
        a_.movImm(RAX, 0);
        a_.bind(endLabel);
        helperEpilogue(frameAt);
        slots_ = savedSlots;
    }

    void emitPendingHelpers() {
        for (size_t i = 0; i < cloneQueue_.size(); ++i) {
            TypePtr t = cloneQueue_[i].second;
            std::string label = cloneQueue_[i].first;
            emitCloneHelper(t, label);
        }
        for (size_t i = 0; i < eqQueue_.size(); ++i) {
            TypePtr t = eqQueue_[i].second;
            std::string label = eqQueue_[i].first;
            emitEqHelper(t, label);
        }
        for (size_t i = 0; i < strQueue_.size(); ++i) {
            TypePtr t = strQueue_[i].second;
            std::string label = strQueue_[i].first;
            emitStrHelper(t, label);
        }
        for (size_t i = 0; i < cmpQueue_.size(); ++i) {
            TypePtr t = cmpQueue_[i].second;
            std::string label = cmpQueue_[i].first;
            emitCmpHelper(t, label);
        }
        // Trait-object helpers are emitted last so any queued clone/eq/str
        // helper requested while emitting them (none today) would still be
        // visited; they are only emitted when a dyn type was actually used.
        if (dynHelpersScheduled_) emitDynHelpers();
    }

    // Shared `dyn Trait` helpers (mirror ARM64 emitDynHelpers):
    //   h_dyn_identity(RDI = payload bits) -> RAX = payload bits
    //   h_dyn_clone(RDI = object) -> RAX = fresh object with cloned payload
    //   h_dyn_eq(RDI = a, RSI = b) -> RAX = 0/1 (panics on same-type payloads
    //       without an equality thunk)
    //   h_dyn_str(RDI = object) -> RAX = String (<unprintable> without thunk)
    void emitDynHelpers() {
        int savedSlots = slots_;
        slots_ = 0;

        // Identity "clone" for payload types that need no deep copy (Int,
        // Bool, Float bits, String, Unit, closures).
        a_.bind("h_dyn_identity");
        a_.mov(RAX, RDI);
        a_.ret();

        // h_dyn_clone: call vtable[1] (clone thunk) on the payload, then
        // allocate a fresh [vtable, cloned payload] cell.
        {
            slots_ = 0;
            a_.bind("h_dyn_clone");
            size_t frameAt = helperPrologue();
            int srcSlot = allocSlot();
            a_.mov(slotMem(srcSlot), RDI);
            int vtSlot = allocSlot();
            a_.mov(R8, slotMem(srcSlot));
            a_.mov(R9, Mem::at(R8, 0));
            a_.mov(slotMem(vtSlot), R9);
            int payloadSlot = allocSlot();
            a_.mov(R8, slotMem(srcSlot));
            a_.mov(RAX, Mem::at(R8, 8));
            a_.mov(slotMem(payloadSlot), RAX);
            int newPayloadSlot = allocSlot();
            a_.mov(R8, slotMem(vtSlot));
            a_.mov(R11, Mem::at(R8, 8));  // clone thunk
            a_.mov(RDI, slotMem(payloadSlot));
            a_.callReg(R11);
            a_.mov(slotMem(newPayloadSlot), RAX);
            a_.movImm(RDI, 16);
            a_.call("h_rt_alloc");
            int dstSlot = allocSlot();
            a_.mov(slotMem(dstSlot), RAX);
            a_.mov(R8, slotMem(dstSlot));
            a_.mov(R9, slotMem(vtSlot));
            a_.mov(Mem::at(R8, 0), R9);
            a_.mov(R9, slotMem(newPayloadSlot));
            a_.mov(Mem::at(R8, 8), R9);
            a_.mov(RAX, slotMem(dstSlot));
            helperEpilogue(frameAt);
        }

        // h_dyn_eq: objects of different concrete types are never equal;
        // same-type payloads without an eq thunk cause a controlled panic.
        {
            slots_ = 0;
            a_.bind("h_dyn_eq");
            size_t frameAt = helperPrologue();
            int aSlot = allocSlot();
            a_.mov(slotMem(aSlot), RDI);
            int bSlot = allocSlot();
            a_.mov(slotMem(bSlot), RSI);
            int vtASlot = allocSlot();
            int vtBSlot = allocSlot();
            a_.mov(R8, slotMem(aSlot));
            a_.mov(R9, Mem::at(R8, 0));
            a_.mov(slotMem(vtASlot), R9);
            a_.mov(R8, slotMem(bSlot));
            a_.mov(R9, Mem::at(R8, 0));
            a_.mov(slotMem(vtBSlot), R9);
            std::string same = newLabel("dyn_eq_same");
            std::string endL = newLabel("dyn_eq_end");
            a_.mov(R8, slotMem(vtASlot));
            a_.mov(R9, Mem::at(R8, 0));
            a_.mov(R8, slotMem(vtBSlot));
            a_.mov(R10, Mem::at(R8, 0));
            a_.cmp(R9, R10);
            a_.jcc(E, same);
            a_.movImm(RAX, 0);
            a_.jmp(endL);
            a_.bind(same);
            a_.mov(R8, slotMem(vtASlot));
            a_.mov(R11, Mem::at(R8, 16));  // eq thunk
            a_.test(R11, R11);
            std::string hasFn = newLabel("dyn_eq_hasfn");
            a_.jcc(NE, hasFn);
            loadStrValue(RDI,
                         "cannot compare trait objects: concrete payload type is not "
                         "equality-comparable");
            a_.call("h_rt_panic");
            a_.movImm(RAX, 0);
            a_.jmp(endL);
            a_.bind(hasFn);
            int fnSlot = allocSlot();
            a_.mov(slotMem(fnSlot), R11);
            a_.mov(R8, slotMem(aSlot));
            a_.mov(RDI, Mem::at(R8, 8));
            a_.mov(R8, slotMem(bSlot));
            a_.mov(RSI, Mem::at(R8, 8));
            a_.mov(R11, slotMem(fnSlot));
            a_.callReg(R11);
            a_.bind(endL);
            helperEpilogue(frameAt);
        }

        // h_dyn_str: payloads without a str thunk render as "<unprintable>".
        {
            slots_ = 0;
            a_.bind("h_dyn_str");
            size_t frameAt = helperPrologue();
            int objSlot = allocSlot();
            a_.mov(slotMem(objSlot), RDI);
            int fnSlot = allocSlot();
            a_.mov(R8, slotMem(objSlot));
            a_.mov(R9, Mem::at(R8, 0));
            a_.mov(R10, Mem::at(R9, 24));  // str thunk
            a_.mov(slotMem(fnSlot), R10);
            std::string hasFn = newLabel("dyn_str_hasfn");
            std::string endL = newLabel("dyn_str_end");
            a_.test(R10, R10);
            a_.jcc(NE, hasFn);
            loadStrValue(RAX, "<unprintable>");
            a_.jmp(endL);
            a_.bind(hasFn);
            a_.mov(R8, slotMem(objSlot));
            a_.mov(RDI, Mem::at(R8, 8));
            a_.mov(R11, slotMem(fnSlot));
            a_.callReg(R11);
            a_.bind(endL);
            helperEpilogue(frameAt);
        }
        slots_ = savedSlots;
    }

    int emitBuildDynVtable(const TypePtr& from, TraitDecl* tr) {
        requireValueType(from, SourceLoc{}, "trait-object payload");
        std::vector<TypePtr> implArgs;
        std::string anyMethod = tr->methods.empty() ? std::string() : tr->methods[0]->name;
        ImplInfo* impl = resolveTraitImpl(from, tr->name, anyMethod, implArgs);
        if (!impl) {
            unsupported(SourceLoc{}, "no implementation of trait '" + tr->name +
                                         "' for type '" + typeToString(from) + "'");
        }
        ensureDynHelpers();
        std::vector<DynTraitMethod> flat = flattenTraitMethods(tr);
        std::vector<TraitDecl*> ancestors = traitAncestors(tr);
        size_t nslots = 4 + flat.size() + ancestors.size();
        int vtSlot = allocSlot();
        a_.movImm(RDI, static_cast<uint64_t>(nslots * 8));
        a_.call("h_rt_alloc");
        a_.mov(slotMem(vtSlot), RAX);
        // [0] type id
        a_.mov(R8, slotMem(vtSlot));
        a_.movImm(RAX, dynTypeIdFor(from));
        a_.mov(Mem::at(R8, 0), RAX);
        // [1] clone thunk
        {
            std::string cloneLbl = needsClone(from) ? ensureCloneHelper(from)
                                                    : std::string("h_dyn_identity");
            a_.mov(R8, slotMem(vtSlot));
            a_.movAbs(RAX, cloneLbl);
            a_.mov(Mem::at(R8, 8), RAX);
        }
        // [2] equality thunk (0 when the payload is not equality-comparable)
        a_.mov(R8, slotMem(vtSlot));
        if (isDynComparable(from)) {
            std::string eqLbl = ensureEqHelper(from);
            a_.movAbs(RAX, eqLbl);
        } else {
            a_.movImm(RAX, 0);
        }
        a_.mov(Mem::at(R8, 16), RAX);
        // [3] str thunk (0 when the payload is not printable)
        a_.mov(R8, slotMem(vtSlot));
        if (isDynPrintable(from)) {
            std::string strLbl = ensureStrHelper(from);
            a_.movAbs(RAX, strLbl);
        } else {
            a_.movImm(RAX, 0);
        }
        a_.mov(Mem::at(R8, 24), RAX);
        // [4 + i] methods: own trait methods first, then inherited supertrait
        // methods (see flattenTraitMethods).
        for (size_t i = 0; i < flat.size(); ++i) {
            TraitDecl* owner = flat[i].trait;
            FnDecl* tm = flat[i].decl;
            std::vector<TypePtr> slotImplArgs;
            ImplInfo* slotImpl = impl;
            if (owner != tr) {
                slotImpl = resolveTraitImpl(from, owner->name, tm->name, slotImplArgs);
                if (!slotImpl) {
                    unsupported(SourceLoc{}, "internal error: no implementation of trait '" +
                                                 owner->name + "' for type '" +
                                                 typeToString(from) + "'");
                }
            } else {
                slotImplArgs = implArgs;
            }
            auto mit = slotImpl->method_index.find(tm->name);
            if (mit == slotImpl->method_index.end()) {
                unsupported(SourceLoc{}, "internal error: trait impl for '" + owner->name +
                                             "' lacks method '" + tm->name + "'");
            }
            int mIdx = static_cast<int>(mit->second);
            std::string mlbl;
            if (from->kind == TypeKind::Float) {
                mlbl = ensureDynMethodThunk(owner, tm, from);
            } else {
                mlbl = ensureMethod(slotImpl, mIdx, slotImplArgs);
            }
            a_.mov(R8, slotMem(vtSlot));
            a_.movAbs(RAX, mlbl);
            a_.mov(Mem::at(R8, static_cast<int32_t>((4 + i) * 8)), RAX);
        }
        // [4 + flat.size() + i] = vtable pointer for ancestor i.
        for (size_t i = 0; i < ancestors.size(); ++i) {
            int ancSlot = emitBuildDynVtable(from, ancestors[i]);
            a_.mov(R8, slotMem(vtSlot));
            a_.mov(R9, slotMem(ancSlot));
            a_.mov(Mem::at(R8, static_cast<int32_t>((4 + flat.size() + i) * 8)), R9);
        }
        return vtSlot;
    }

    // Build a trait-object cell from a concrete payload whose 8-byte
    // representation is in RAX (Float payload bits already moved from XMM0).
    void emitDynBox(const TypePtr& fromIn, const TypePtr& dynTIn) {
        TypePtr from = concrete(fromIn);
        TypePtr dynT = concrete(dynTIn);
        if (!dynT || dynT->kind != TypeKind::Dyn || !dynT->tdef) {
            unsupported(SourceLoc{},
                        "internal error: trait-object coercion without a target trait");
        }
        if (!from) {
            unsupported(SourceLoc{},
                        "internal error: trait-object coercion without a source type");
        }
        if (from->kind == TypeKind::Dyn) {
            if (from->tdef == dynT->tdef) return;  // pass-through: already an object
            TraitDecl* src = from->tdef;
            TraitDecl* dst = dynT->tdef;
            std::vector<TraitDecl*> ancestors = traitAncestors(src);
            int aw = -1;
            for (size_t i = 0; i < ancestors.size(); ++i) {
                if (ancestors[i] == dst) { aw = static_cast<int>(i); break; }
            }
            if (aw < 0) {
                unsupported(SourceLoc{}, "cannot coerce trait object '" + typeToString(from) +
                                             "' to '" + typeToString(dynT) + "'");
            }
            int objSlot = allocSlot();
            a_.mov(slotMem(objSlot), RAX);
            int vtSlot = allocSlot();
            a_.mov(R8, slotMem(objSlot));
            a_.mov(R9, Mem::at(R8, 0));
            size_t off = (4 + flattenTraitMethods(src).size() + static_cast<size_t>(aw)) * 8;
            a_.mov(R10, Mem::at(R9, static_cast<int32_t>(off)));
            a_.mov(slotMem(vtSlot), R10);
            int payloadSlot = allocSlot();
            a_.mov(R8, slotMem(objSlot));
            a_.mov(R9, Mem::at(R8, 8));
            a_.mov(slotMem(payloadSlot), R9);
            a_.movImm(RDI, 16);
            a_.call("h_rt_alloc");
            a_.mov(slotMem(objSlot), RAX);
            a_.mov(R8, slotMem(objSlot));
            a_.mov(R9, slotMem(vtSlot));
            a_.mov(Mem::at(R8, 0), R9);
            a_.mov(R9, slotMem(payloadSlot));
            a_.mov(Mem::at(R8, 8), R9);
            a_.mov(RAX, slotMem(objSlot));
            return;
        }
        TraitDecl* tr = dynT->tdef;
        requireValueType(from, SourceLoc{}, "trait-object payload");
        ensureDynHelpers();
        int payloadSlot = allocSlot();
        a_.mov(slotMem(payloadSlot), RAX);
        int vtSlot = emitBuildDynVtable(from, tr);
        int objSlot = allocSlot();
        a_.movImm(RDI, 16);
        a_.call("h_rt_alloc");
        a_.mov(slotMem(objSlot), RAX);
        a_.mov(R8, slotMem(objSlot));
        a_.mov(R9, slotMem(vtSlot));
        a_.mov(Mem::at(R8, 0), R9);
        a_.mov(R9, slotMem(payloadSlot));
        a_.mov(Mem::at(R8, 8), R9);
        a_.mov(RAX, slotMem(objSlot));
    }

    // Forwarding thunk for Float receivers: the trait-object call site passes
    // the payload bits in an integer register (self is a non-Float dyn slot),
    // while the concrete impl method expects `self` in XMM0 and shifts later
    // Float arguments accordingly. Re-stage the parameters and call the method.
    void emitDynMethodThunk(TraitDecl* owner, FnDecl* tm, const TypePtr& fromIn,
                            const std::string& label) {
        int savedSlots = slots_;
        auto savedSubst = std::move(subst_);
        subst_.clear();
        if (!owner || !tm) {
            unsupported(SourceLoc{}, "internal error: invalid trait method thunk");
        }
        TypePtr from = concrete(fromIn);
        std::vector<TypePtr> implArgs;
        ImplInfo* impl = resolveTraitImpl(from, owner->name, tm->name, implArgs);
        if (!impl) {
            unsupported(SourceLoc{}, "internal error: no implementation of trait '" +
                                         owner->name + "' for type '" + typeToString(from) +
                                         "'");
        }
        auto mit = impl->method_index.find(tm->name);
        if (mit == impl->method_index.end()) {
            unsupported(SourceLoc{}, "internal error: trait impl for '" + owner->name +
                                         "' lacks method '" + tm->name + "'");
        }
        int mIdx = static_cast<int>(mit->second);
        std::string concreteLabel = ensureMethod(impl, mIdx, implArgs);
        MethodInfo& cm = impl->methods[mIdx];
        std::unordered_map<long long, TypePtr> csub;
        for (size_t i = 0; i < implArgs.size(); ++i) {
            csub[typeParamKey(impl->owner_id, static_cast<int>(i))] = implArgs[i];
        }
        std::vector<TypePtr> incoming;
        std::vector<TypePtr> outgoing;
        incoming.push_back(makeDynType(owner));
        outgoing.push_back(from);
        for (size_t i = 1; i < cm.decl->resolved_params.size(); ++i) {
            TypePtr pt =
                concrete(pruneType(substituteType(cm.decl->resolved_params[i], csub)));
            incoming.push_back(pt);
            outgoing.push_back(pt);
        }
        slots_ = 0;
        scopes_.clear();
        loops_.clear();
        envSlot_ = -1;
        a_.bind(label);
        a_.push(RBP);
        a_.mov(RBP, RSP);
        size_t frameAt = a_.emitFrameSubPlaceholder();
        std::vector<int> pslots;
        int xi = 0;
        int di = 0;
        for (size_t i = 0; i < incoming.size(); ++i) {
            TypePtr pt = concrete(incoming[i]);
            int sl = allocSlot();
            pslots.push_back(sl);
            if (pt && pt->kind == TypeKind::Float) {
                if (di < kFloatArgRegCount) {
                    a_.movqFromXmm(RAX, static_cast<int>(XMM0) + di);
                } else {
                    int32_t off =
                        static_cast<int32_t>(16 + 16 * (incoming.size() - 1 - i));
                    a_.mov(RAX, Mem::at(RBP, off));
                }
                a_.mov(slotMem(sl), RAX);
                ++di;
            } else {
                if (xi < kIntArgRegCount) {
                    a_.mov(slotMem(sl), kIntArgRegs[xi]);
                } else {
                    int32_t off =
                        static_cast<int32_t>(16 + 16 * (incoming.size() - 1 - i));
                    a_.mov(RAX, Mem::at(RBP, off));
                    a_.mov(slotMem(sl), RAX);
                }
                ++xi;
            }
        }
        int32_t stageBytes = static_cast<int32_t>(16 * outgoing.size());
        a_.subImm(RSP, stageBytes);
        for (size_t i = 0; i < outgoing.size(); ++i) {
            a_.mov(RAX, slotMem(pslots[i]));
            a_.mov(Mem::at(RSP, static_cast<int32_t>(16 * (outgoing.size() - 1 - i))),
                   RAX);
        }
        xi = 0;
        di = 0;
        for (size_t i = 0; i < outgoing.size(); ++i) {
            TypePtr pt = concrete(outgoing[i]);
            int32_t off = static_cast<int32_t>(16 * (outgoing.size() - 1 - i));
            if (pt && pt->kind == TypeKind::Float) {
                if (di < kFloatArgRegCount) {
                    a_.movsd(static_cast<int>(XMM0) + di, Mem::at(RSP, off));
                }
                ++di;
            } else {
                if (xi < kIntArgRegCount) a_.mov(kIntArgRegs[xi], Mem::at(RSP, off));
                ++xi;
            }
        }
        a_.call(concreteLabel);
        a_.addImm(RSP, stageBytes);
        a_.mov(RSP, RBP);
        a_.pop(RBP);
        a_.ret();
        long long frame = (static_cast<long long>(slots_) * 8 + 15) / 16 * 16;
        if (frame > 0x7FFFFFF0LL) {
            unsupported(SourceLoc{}, "x64 helper uses too many temporaries");
        }
        a_.patchFrameSub(frameAt, static_cast<uint32_t>(frame));
        slots_ = savedSlots;
        subst_ = std::move(savedSubst);
        scopes_.clear();
    }

    // Dynamic dispatch: evaluate the trait object, stage its payload bits as
    // the first argument followed by the explicit arguments (same staging
    // layout as emitCallTo), load vtable[4 + slot] and call it.
    void emitDynMethodCall(const ExprPtr& e, const TypePtr& rtIn,
                           const std::string& name) {
        TypePtr rt = concrete(rtIn);
        if (!rt || rt->kind != TypeKind::Dyn || !rt->tdef) {
            unsupported(e->loc, "internal error: trait-object method call without a trait");
        }
        TraitDecl* tr = rt->tdef;
        int slot = -1;
        FnDecl* tm = nullptr;
        TraitDecl* owner = nullptr;
        std::vector<DynTraitMethod> flat = flattenTraitMethods(tr);
        for (size_t i = 0; i < flat.size(); ++i) {
            if (flat[i].decl->name == name) {
                slot = static_cast<int>(i);
                tm = flat[i].decl;
                owner = flat[i].trait;
                break;
            }
        }
        if (slot < 0 || !tm) {
            unsupported(e->loc, "internal error: trait '" + tr->name +
                                    "' has no method '" + name + "'");
        }
        std::unordered_map<long long, TypePtr> sub;
        sub[typeParamKey(owner->owner_id, 0)] = rt;
        std::vector<TypePtr> paramTypes;
        paramTypes.push_back(rt);  // receiver payload (non-Float slot)
        for (size_t i = 1; i < tm->resolved_params.size(); ++i) {
            paramTypes.push_back(
                concrete(pruneType(substituteType(tm->resolved_params[i], sub))));
        }
        if (e->args.size() + 1 != paramTypes.size()) {
            unsupported(e->loc, "internal error: method argument mismatch for '" + name +
                                    "'");
        }
        int objSlot = allocSlot();
        evalExpr(e->a);
        a_.mov(slotMem(objSlot), RAX);
        std::vector<int> argSlots;
        argSlots.push_back(-1);  // payload slot filled below
        for (size_t i = 0; i < e->args.size(); ++i) {
            TypePtr pt = paramTypes[i + 1];
            requireValueType(pt, e->args[i] ? e->args[i]->loc : e->loc, "argument");
            evalExpr(e->args[i]);
            int s = allocSlot();
            if (pt && pt->kind == TypeKind::Float) {
                a_.movqFromXmm(R11, XMM0);
                a_.mov(slotMem(s), R11);
            } else {
                if (!pt || pt->kind == TypeKind::Unit || pt->kind == TypeKind::Never) {
                    a_.movImm(RAX, 0);
                }
                a_.mov(slotMem(s), RAX);
            }
            argSlots.push_back(s);
        }
        int payloadSlot = allocSlot();
        int fnSlot = allocSlot();
        a_.mov(R8, slotMem(objSlot));
        a_.mov(R9, Mem::at(R8, 0));   // vtable
        a_.mov(R10, Mem::at(R8, 8));  // payload bits
        a_.mov(slotMem(payloadSlot), R10);
        a_.mov(R11, Mem::at(R9, static_cast<int32_t>((4 + slot) * 8)));
        a_.mov(slotMem(fnSlot), R11);
        argSlots[0] = payloadSlot;
        size_t n = paramTypes.size();
        int32_t stageBytes = static_cast<int32_t>(16 * n);
        a_.subImm(RSP, stageBytes);
        for (size_t i = 0; i < n; ++i) {
            a_.mov(RAX, slotMem(argSlots[i]));
            a_.mov(Mem::at(RSP, static_cast<int32_t>(16 * (n - 1 - i))), RAX);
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
                if (xi < kIntArgRegCount) a_.mov(kIntArgRegs[xi], Mem::at(RSP, off));
                ++xi;
            }
        }
        a_.mov(RAX, slotMem(fnSlot));
        a_.callReg(RAX);
        a_.addImm(RSP, stageBytes);
        TypePtr ret = concrete(e->type);
        if (!ret || ret->kind == TypeKind::Unit || ret->kind == TypeKind::Never) {
            a_.movImm(RAX, 0);
        }
    }

    // h_str_T<n>(RDI = value) -> RAX = formatted String.  Mirrors the ARM64
    // emitStrHelper layout: arrays "[a, b]", structs "Name { f: v, ... }",
    // enums "Variant" / "Variant(p, ...)" (so Option::Some(7) -> "Some(7)",
    // Option::None -> "None", Result::Ok(x) -> "Ok(x)").
    void emitStrHelper(const TypePtr& tIn, const std::string& label) {
        TypePtr t = concrete(tIn);
        a_.bind(label);
        if (!t) {
            loadStrValue(RAX, "");
            a_.ret();
            return;
        }
        if (t->kind == TypeKind::Dyn) {
            ensureDynHelpers();
            a_.jmp("h_dyn_str");
            return;
        }
        if (t->kind == TypeKind::Int) {
            a_.jmp("h_rt_i64_to_str");
            return;
        }
        if (t->kind == TypeKind::Float) {
            // RDI already holds the Float bit pattern.
            a_.jmp("h_rt_float_to_str");
            return;
        }
        if (t->kind == TypeKind::Bool) {
            a_.jmp("h_rt_bool_to_str");
            return;
        }
        if (t->kind == TypeKind::String) {
            a_.mov(RAX, RDI);
            a_.ret();
            return;
        }
        if (t->kind == TypeKind::Unit) {
            loadStrValue(RAX, "()");
            a_.ret();
            return;
        }
        if (t->kind == TypeKind::Never) {
            a_.movImm(RAX, 0);
            a_.ret();
            return;
        }
        if (t->kind == TypeKind::Json) {
            // JSON aggregates format as their compact JSON encoding
            // (matches ARM64 emitStrHelper: tail-call h_rt_json_stringify).
            a_.jmp("h_rt_json_stringify");
            return;
        }
        if (t->kind == TypeKind::Function) {
            // Mirrors the ARM64 backend: function values format as
            // "<unprintable>" when nested in a printable aggregate.
            loadStrValue(RAX, "<unprintable>");
            a_.ret();
            return;
        }
        if (t->kind != TypeKind::Array && t->kind != TypeKind::Struct &&
            t->kind != TypeKind::Enum && t->kind != TypeKind::Map &&
            t->kind != TypeKind::Set &&
            t->kind != TypeKind::Box) {
            // Same diagnostic as the ARM64 backend for values that can reach
            // an aggregate formatter but have no printable representation
            // (e.g. an Iterator/Channel field inside a struct or array, which
            // sema's top-level printability check does not recurse into).
            unsupported(SourceLoc{}, "cannot format a value of type '" + typeToString(t) + "'");
        }
        int savedSlots = slots_;
        slots_ = 0;
        size_t frameAt = helperPrologue();
        int vSlot = allocSlot();
        a_.mov(slotMem(vSlot), RDI);
        int accSlot = allocSlot();
        auto setAcc = [&](const std::string& s) {
            loadStrValue(RAX, s);
            a_.mov(slotMem(accSlot), RAX);
        };
        auto appendConst = [&](const std::string& s) {
            if (s.empty()) return;
            loadStrValue(RSI, s);
            a_.mov(RDI, slotMem(accSlot));
            a_.call("h_rt_str_concat");
            a_.mov(slotMem(accSlot), RAX);
        };
        auto appendValueSlot = [&](int srcSlot, const TypePtr& ftIn) {
            TypePtr c = concrete(ftIn);
            if (!c || c->kind == TypeKind::Never) {
                loadStrValue(RAX, "()");
            } else if (c->kind == TypeKind::Int) {
                a_.mov(RDI, slotMem(srcSlot));
                a_.call("h_rt_i64_to_str");
            } else if (c->kind == TypeKind::Bool) {
                a_.mov(RDI, slotMem(srcSlot));
                a_.call("h_rt_bool_to_str");
            } else if (c->kind == TypeKind::String) {
                a_.mov(RAX, slotMem(srcSlot));
            } else if (c->kind == TypeKind::Unit) {
                loadStrValue(RAX, "()");
            } else if (c->kind == TypeKind::Float) {
                a_.mov(RDI, slotMem(srcSlot));
                a_.call("h_rt_float_to_str");
            } else {
                requireValueType(c, SourceLoc{}, "formatting");
                std::string sl = ensureStrHelper(c);
                a_.mov(RDI, slotMem(srcSlot));
                a_.call(sl);
            }
            a_.mov(RSI, RAX);
            a_.mov(RDI, slotMem(accSlot));
            a_.call("h_rt_str_concat");
            a_.mov(slotMem(accSlot), RAX);
        };

        if (t->kind == TypeKind::Array) {
            TypePtr elem = concrete(t->args.empty() ? nullptr : t->args[0]);
            setAcc("[");
            int lenSlot = allocSlot();
            a_.mov(R8, slotMem(vSlot));
            a_.mov(R9, Mem::at(R8, 0));
            a_.mov(slotMem(lenSlot), R9);
            int idxSlot = allocSlot();
            a_.movImm(RAX, 0);
            a_.mov(slotMem(idxSlot), RAX);
            int eSlot = allocSlot();
            std::string loop = newLabel("str_arr");
            std::string done = newLabel("str_arr_done");
            std::string nocomma = newLabel("str_arr_nocomma");
            a_.bind(loop);
            a_.mov(R9, slotMem(idxSlot));
            a_.mov(R10, slotMem(lenSlot));
            a_.cmp(R9, R10);
            a_.jcc(AE, done);
            a_.test(R9, R9);
            a_.jcc(E, nocomma);
            appendConst(", ");
            a_.bind(nocomma);
            a_.mov(R8, slotMem(vSlot));
            a_.mov(R10, slotMem(idxSlot));
            a_.mov(RAX, Mem::indexed(R8, R10, 8, 16));
            a_.mov(slotMem(eSlot), RAX);
            appendValueSlot(eSlot, elem);
            a_.mov(R9, slotMem(idxSlot));
            a_.inc(R9);
            a_.mov(slotMem(idxSlot), R9);
            a_.jmp(loop);
            a_.bind(done);
            appendConst("]");
            a_.mov(RAX, slotMem(accSlot));
        } else if (t->kind == TypeKind::Struct) {
            auto fields = structFieldTypes(t);
            const std::string sname = t->sdef ? t->sdef->name : std::string("?");
            if (fields.empty()) {
                setAcc(sname + " {}");
            } else {
                setAcc(sname + " {");
                for (size_t i = 0; i < fields.size(); ++i) {
                    appendConst(i == 0 ? " " : ", ");
                    if (t->sdef && i < t->sdef->fields.size()) {
                        appendConst(t->sdef->fields[i].name + ": ");
                    }
                    int fs = allocSlot();
                    a_.mov(R8, slotMem(vSlot));
                    emitLoadFieldBits(R8, t, static_cast<int>(i), fields[i], RAX);
                    a_.mov(slotMem(fs), RAX);
                    appendValueSlot(fs, fields[i]);
                }
                appendConst(" }");
            }
            a_.mov(RAX, slotMem(accSlot));
        } else if (t->kind == TypeKind::Enum) {
            std::string done = newLabel("str_enum_done");
            if (t->edef) {
                for (size_t v = 0; v < t->edef->variants.size(); ++v) {
                    std::string next = newLabel("str_enum_next");
                    a_.mov(R8, slotMem(vSlot));
                    a_.mov(R9, Mem::at(R8, 0));
                    a_.cmpImm(R9, static_cast<int32_t>(v));
                    a_.jcc(NE, next);
                    auto pts = variantPayloadTypes(t, static_cast<int>(v));
                    const std::string& vname = t->edef->variants[v].name;
                    if (pts.empty()) {
                        setAcc(vname);
                        a_.jmp(done);
                    } else {
                        setAcc(vname + "(");
                        for (size_t i = 0; i < pts.size(); ++i) {
                            if (i) appendConst(", ");
                            int ps = allocSlot();
                            a_.mov(R8, slotMem(vSlot));
                            a_.mov(R9, Mem::at(R8, static_cast<int32_t>(8 + 8 * i)));
                            a_.mov(slotMem(ps), R9);
                            appendValueSlot(ps, pts[i]);
                        }
                        appendConst(")");
                        a_.jmp(done);
                    }
                    a_.bind(next);
                }
            }
            setAcc("?");
            a_.bind(done);
            a_.mov(RAX, slotMem(accSlot));
        } else if (t->kind == TypeKind::Map) {
            // Map formatting (mirrors ARM64): "{k: v, ...}" in current
            // storage order; keys/values are converted recursively.
            TypePtr kt = concrete(t->args.size() > 0 ? t->args[0] : nullptr);
            TypePtr vt = concrete(t->args.size() > 1 ? t->args[1] : nullptr);
            setAcc("{");
            int keysSlot = allocSlot();
            a_.mov(RDI, slotMem(vSlot));
            a_.movImm(RSI, 0);
            a_.call("h_rt_map_keys");
            a_.mov(slotMem(keysSlot), RAX);
            int valsSlot = allocSlot();
            a_.mov(RDI, slotMem(vSlot));
            a_.movImm(RSI, 0);
            a_.call("h_rt_map_values");
            a_.mov(slotMem(valsSlot), RAX);
            int lenSlot = allocSlot();
            a_.mov(R8, slotMem(keysSlot));
            a_.mov(R9, Mem::at(R8, 0));
            a_.mov(slotMem(lenSlot), R9);
            int idxSlot = allocSlot();
            a_.movImm(RAX, 0);
            a_.mov(slotMem(idxSlot), RAX);
            std::string loop = newLabel("str_map");
            std::string done = newLabel("str_map_done");
            std::string nocomma = newLabel("str_map_nocomma");
            a_.bind(loop);
            a_.mov(R9, slotMem(idxSlot));
            a_.mov(R10, slotMem(lenSlot));
            a_.cmp(R9, R10);
            a_.jcc(AE, done);
            a_.test(R9, R9);
            a_.jcc(E, nocomma);
            appendConst(", ");
            a_.bind(nocomma);
            int ks = allocSlot();
            a_.mov(R8, slotMem(keysSlot));
            a_.mov(R10, slotMem(idxSlot));
            a_.mov(RAX, Mem::indexed(R8, R10, 8, 16));
            a_.mov(slotMem(ks), RAX);
            appendValueSlot(ks, kt);
            appendConst(": ");
            int vs = allocSlot();
            a_.mov(R8, slotMem(valsSlot));
            a_.mov(R10, slotMem(idxSlot));
            a_.mov(RAX, Mem::indexed(R8, R10, 8, 16));
            a_.mov(slotMem(vs), RAX);
            appendValueSlot(vs, vt);
            a_.mov(R9, slotMem(idxSlot));
            a_.inc(R9);
            a_.mov(slotMem(idxSlot), R9);
            a_.jmp(loop);
            a_.bind(done);
            appendConst("}");
            a_.mov(RAX, slotMem(accSlot));
        } else if (t->kind == TypeKind::Set) {
            // Set formatting (mirrors ARM64): "Set([e1, e2, ...])" in
            // insertion order; elements are converted recursively.
            TypePtr et = concrete(t->args.empty() ? nullptr : t->args[0]);
            if (!et) {
                unsupported(SourceLoc{}, "cannot format a Set without an element type");
            }
            setAcc("Set([");
            int valsSlot = allocSlot();
            a_.mov(RDI, slotMem(vSlot));
            a_.movImm(RSI, 0);
            a_.call("h_rt_set_values");
            a_.mov(slotMem(valsSlot), RAX);
            int lenSlot = allocSlot();
            a_.mov(R8, slotMem(valsSlot));
            a_.mov(R9, Mem::at(R8, 0));
            a_.mov(slotMem(lenSlot), R9);
            int idxSlot = allocSlot();
            a_.movImm(RAX, 0);
            a_.mov(slotMem(idxSlot), RAX);
            int eSlot = allocSlot();
            std::string loop = newLabel("str_set");
            std::string done = newLabel("str_set_done");
            std::string nocomma = newLabel("str_set_nocomma");
            a_.bind(loop);
            a_.mov(R9, slotMem(idxSlot));
            a_.mov(R10, slotMem(lenSlot));
            a_.cmp(R9, R10);
            a_.jcc(AE, done);
            a_.test(R9, R9);
            a_.jcc(E, nocomma);
            appendConst(", ");
            a_.bind(nocomma);
            a_.mov(R8, slotMem(valsSlot));
            a_.mov(R10, slotMem(idxSlot));
            a_.mov(RAX, Mem::indexed(R8, R10, 8, 16));
            a_.mov(slotMem(eSlot), RAX);
            appendValueSlot(eSlot, et);
            a_.mov(R9, slotMem(idxSlot));
            a_.inc(R9);
            a_.mov(slotMem(idxSlot), R9);
            a_.jmp(loop);
            a_.bind(done);
            appendConst("])");
            a_.mov(RAX, slotMem(accSlot));
        } else if (t->kind == TypeKind::Box) {
            // Canonical form: Box(<payload>).
            TypePtr elem = concrete(t->args.empty() ? nullptr : t->args[0]);
            setAcc("Box(");
            int ps = allocSlot();
            a_.mov(R8, slotMem(vSlot));
            a_.mov(R9, Mem::at(R8, 0));
            a_.mov(slotMem(ps), R9);
            appendValueSlot(ps, elem);
            appendConst(")");
            a_.mov(RAX, slotMem(accSlot));
        } else {
            loadStrValue(RAX, "");
        }
        helperEpilogue(frameAt);
        slots_ = savedSlots;
    }

    // h_cmp_T<n>(RDI = a, RSI = b) -> RAX = -1/0/1.  Int/Bool signed order,
    // Float ordered comparison (unordered yields 0), String byte order.
    void emitCmpHelper(const TypePtr& tIn, const std::string& label) {
        TypePtr t = concrete(tIn);
        a_.bind(label);
        if (!t) {
            a_.movImm(RAX, 0);
            a_.ret();
            return;
        }
        if (t->kind == TypeKind::Int || t->kind == TypeKind::Bool) {
            a_.cmp(RDI, RSI);
            a_.setcc(G, RAX);
            a_.setcc(L, R11);
            a_.movzx8(RAX, RAX);
            a_.movzx8(R11, R11);
            a_.sub(RAX, R11);
            a_.ret();
            return;
        }
        if (t->kind == TypeKind::Float) {
            a_.movqToXmm(XMM0, RDI);
            a_.movqToXmm(XMM1, RSI);
            a_.ucomisd(XMM0, XMM1);
            a_.setcc(NP, RAX);
            a_.movzx8(RAX, RAX);
            a_.setcc(A, R11);
            a_.setcc(B, RDX);
            a_.movzx8(R11, R11);
            a_.movzx8(RDX, RDX);
            a_.sub(R11, RDX);
            a_.test(RAX, RAX);
            std::string unordered = newLabel("cmp_unordered");
            std::string done = newLabel("cmp_done");
            a_.jcc(E, unordered);
            a_.mov(RAX, R11);
            a_.jmp(done);
            a_.bind(unordered);
            a_.movImm(RAX, 0);
            a_.bind(done);
            a_.ret();
            return;
        }
        if (t->kind == TypeKind::String) {
            a_.jmp("h_rt_str_cmp");
            return;
        }
        if (t->kind == TypeKind::Unit || t->kind == TypeKind::Never) {
            a_.movImm(RAX, 0);
            a_.ret();
            return;
        }
        unsupported(SourceLoc{}, "sort() only supports Int, Float, or String elements");
    }

    // ------------------------------------------------------------------
    // Functions
    // ------------------------------------------------------------------

    // Emit a deferred lambda body.  Closure entry: R10 holds the environment
    // pointer (closure + 8); it is saved in a hidden frame slot.  Captures are
    // read-only environment slots; parameters follow the ordinary H calling
    // convention.  The body's return value is deep-cloned when it is an
    // aggregate (value semantics), exactly like a named function.
    void emitLambdaBody(const LambdaTask& task) {
        const ExprPtr& e = task.lambda;
        // Lambdas created inside a generic function/method carry the
        // enclosing substitution so their body's type-parameter references
        // resolve to the same concrete types.
        auto savedSubst = std::move(subst_);
        subst_ = task.subst;
        auto savedConstSubst = std::move(const_subst_);
        const_subst_ = task.constSubst;
        TypePtr rt = concrete(task.retType);
        if (!rt) rt = makePrimType(TypeKind::Unit);

        // Save the enclosing emission state (normally top-level at this point).
        int savedSlots = slots_;
        int savedEnvSlot = envSlot_;
        std::string savedRetLabel = retLabel_;
        TypePtr savedRetType = retType_;
        auto savedScopes = std::move(scopes_);
        auto savedLoops = std::move(loops_);
        scopes_.clear();
        loops_.clear();
        slots_ = 0;
        envSlot_ = -1;
        retType_ = rt;
        retLabel_ = newLabel("lret");

        a_.bind(task.label);
        a_.push(RBP);
        a_.mov(RBP, RSP);
        size_t frameAt = a_.emitFrameSubPlaceholder();

        pushScope();
        envSlot_ = allocSlot();
        a_.mov(slotMem(envSlot_), R10);
        for (size_t i = 0; i < task.capNames.size(); ++i) {
            declareEnv(task.capNames[i], static_cast<int>(i), task.capTypes[i]);
        }
        size_t n = task.paramTypes.size();
        int xi = 0;
        int di = 0;
        for (size_t i = 0; i < n; ++i) {
            TypePtr pt = concrete(task.paramTypes[i]);
            requireValueType(pt, e->loc, "lambda parameter");
            int slot = allocSlot();
            declareLocal(e->lambda_params[i].name, slot, pt);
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
        if (e->lambda_is_block) {
            genBlock(e->block);
            if (e->block && e->block->tail) maybeCloneValue(rt);
        } else {
            evalExpr(e->lambda_body);
            maybeCloneValue(rt);
        }
        if (rt->kind == TypeKind::Unit) a_.movImm(RAX, 0);
        a_.bind(retLabel_);
        a_.mov(RSP, RBP);
        a_.pop(RBP);
        a_.ret();
        long long frame = (static_cast<long long>(slots_) * 8 + 15) / 16 * 16;
        if (frame > 0x7FFFFFF0LL) {
            unsupported(e->loc, "lambda uses too many local variables for the x64 backend");
        }
        a_.patchFrameSub(frameAt, static_cast<uint32_t>(frame));
        popScope();

        scopes_ = std::move(savedScopes);
        loops_ = std::move(savedLoops);
        slots_ = savedSlots;
        envSlot_ = savedEnvSlot;
        retLabel_ = savedRetLabel;
        retType_ = savedRetType;
        subst_ = std::move(savedSubst);
        const_subst_ = std::move(savedConstSubst);
    }

    // Emit one concrete instantiation of `fn` (a top-level function or a
    // method) with the current substitution active. `label` is the code
    // symbol; callers bind type arguments into subst_ beforehand.
    void emitFunctionBody(FnDecl* fn, const std::string& label) {
        if (fn->is_extern) {
            // Direct calls go through evalCall -> emitExternCall; an extern
            // declaration has no Hydrogen body to emit.
            unsupported(fn->loc, "internal error: extern function '" + fn->name +
                                     "' has no Hydrogen body");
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
        envSlot_ = -1;

        a_.bind(label);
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
        if (fn->body && fn->body->tail) maybeCloneValue(rt);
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

    // Monomorphized top-level function: `typeArgs` specialize fn->type_params.
    void emitFunction(FnDecl* fn, const std::vector<TypePtr>& typeArgs,
                      const std::vector<long long>& constArgs,
                      const std::string& label, bool isMain) {
        (void)isMain;
        subst_.clear();
        const_subst_.clear();
        for (size_t i = 0; i < typeArgs.size() && i < fn->type_params.size(); ++i) {
            subst_[typeParamKey(fn->owner_id, static_cast<int>(i))] = concrete(typeArgs[i]);
        }
        for (size_t i = 0; i < constArgs.size() && i < fn->const_params.size(); ++i) {
            ConstVal cv;
            cv.value = constArgs[i];
            const_subst_[constParamKey(fn->owner_id, static_cast<int>(i))] = cv;
        }
        emitFunctionBody(fn, label);
        subst_.clear();
        const_subst_.clear();
    }

    // Monomorphized method: `typeArgs` are the impl's type arguments followed
    // by the method's own type parameters (indices are contiguous in the
    // impl's owner namespace, matching sema's method_type_args order).
    void emitMethod(ImplInfo* impl, int methodIdx, const std::vector<TypePtr>& typeArgs,
                    const std::vector<long long>& constArgs, const std::string& label) {
        MethodInfo& m = impl->methods[methodIdx];
        FnDecl* fn = m.decl;
        subst_.clear();
        const_subst_.clear();
        for (int i = 0; i < impl->type_param_count && i < static_cast<int>(typeArgs.size());
             ++i) {
            subst_[typeParamKey(impl->owner_id, i)] = concrete(typeArgs[i]);
        }
        for (size_t j = 0; j < m.method_type_params.size(); ++j) {
            int idx = impl->type_param_count + static_cast<int>(j);
            if (idx < static_cast<int>(typeArgs.size())) {
                subst_[typeParamKey(impl->owner_id, idx)] = concrete(typeArgs[idx]);
            }
        }
        for (int i = 0; i < impl->const_param_count && i < static_cast<int>(constArgs.size()); ++i) {
            ConstVal cv;
            cv.value = constArgs[i];
            const_subst_[constParamKey(impl->owner_id, i)] = cv;
        }
        emitFunctionBody(fn, label);
        subst_.clear();
        const_subst_.clear();
    }

    // ------------------------------------------------------------------
    // Test mode (`hydrogen test`, mirrors native_codegen.cpp emitTestMain /
    // emitTestFunction): each test body becomes a zero-argument function
    // `h_test_<index>` run on a spawned worker thread; the worker's panic is
    // captured by join_capture and reported as FAILED, so the runner keeps
    // going.  h_main is the test runner and returns 0 when all tests passed,
    // 1 otherwise (the CLI maps a non-zero process exit to a failed file).
    // ------------------------------------------------------------------

    // Write static text to fd (1 = stdout, 2 = stderr) via h_rt_write.
    void emitTestWriteStatic(int fd, const std::string& text) {
        std::string lbl = a_.addString(text);
        loadStrChars(RSI, lbl);
        a_.movImm(RDX, static_cast<uint64_t>(text.size()));
        a_.movImm(RDI, static_cast<uint64_t>(fd));
        a_.call("h_rt_write");
    }

    void emitTestFunction(TestDecl* t, const std::string& label) {
        retType_ = makePrimType(TypeKind::Unit);
        retLabel_ = newLabel("tret");
        scopes_.clear();
        loops_.clear();
        slots_ = 0;
        envSlot_ = -1;
        a_.bind(label);
        a_.push(RBP);
        a_.mov(RBP, RSP);
        size_t frameAt = a_.emitFrameSubPlaceholder();
        pushScope();
        genBlock(t->body);
        a_.movImm(RAX, 0);  // Unit result
        a_.bind(retLabel_);
        a_.mov(RSP, RBP);
        a_.pop(RBP);
        a_.ret();
        long long frame = (static_cast<long long>(slots_) * 8 + 15) / 16 * 16;
        if (frame > 0x7FFFFFF0LL) {
            unsupported(t->loc, "test '" + t->name + "' uses too many local variables for the x64 backend");
        }
        a_.patchFrameSub(frameAt, static_cast<uint32_t>(frame));
        popScope();
        scopes_.clear();
        loops_.clear();
        retType_ = nullptr;
        retLabel_.clear();
    }

    void emitTestMain() {
        retType_ = makePrimType(TypeKind::Int);
        retLabel_ = newLabel("testmain_ret");
        scopes_.clear();
        loops_.clear();
        slots_ = 0;
        envSlot_ = -1;
        a_.bind("h_main");
        a_.push(RBP);
        a_.mov(RBP, RSP);
        size_t frameAt = a_.emitFrameSubPlaceholder();
        int passedSlot = allocSlot();
        int failedSlot = allocSlot();
        int closureSlot = allocSlot();
        int errSlot = allocSlot();
        a_.movImm(RAX, 0);
        a_.mov(slotMem(passedSlot), RAX);
        a_.mov(slotMem(failedSlot), RAX);
        if (sem_.tests.empty()) {
            emitTestWriteStatic(1, "no tests found\n");
        } else {
            for (TestDecl* t : sem_.tests) {
                std::string okL = newLabel("test_ok");
                std::string nextL = newLabel("test_next");
                // Closure block: [0] = h_test_<index>.
                a_.movImm(RDI, 8);
                a_.call("h_rt_alloc");
                a_.mov(slotMem(closureSlot), RAX);
                a_.mov(R11, slotMem(closureSlot));
                a_.movAbs(RCX, "h_test_" + std::to_string(t->index));
                a_.mov(Mem::at(R11, 0), RCX);
                // Run the test on a worker thread and wait for its panic.
                a_.mov(RDI, slotMem(closureSlot));
                a_.call("h_rt_thread_spawn");
                a_.mov(RDI, RAX);
                a_.call("h_rt_thread_join_capture");
                a_.test(RAX, RAX);
                a_.jcc(E, okL);
                a_.mov(slotMem(errSlot), RAX);
                emitTestWriteStatic(2, "test " + t->name + " ... FAILED: ");
                a_.mov(RSI, slotMem(errSlot));
                a_.mov(RDX, Mem::at(RSI, -8));
                a_.movImm(RDI, 2);
                a_.call("h_rt_write");
                emitTestWriteStatic(2, "\n");
                a_.mov(RAX, slotMem(failedSlot));
                a_.addImm(RAX, 1);
                a_.mov(slotMem(failedSlot), RAX);
                a_.jmp(nextL);
                a_.bind(okL);
                emitTestWriteStatic(1, "test " + t->name + " ... ok\n");
                a_.mov(RAX, slotMem(passedSlot));
                a_.addImm(RAX, 1);
                a_.mov(slotMem(passedSlot), RAX);
                a_.bind(nextL);
            }
            a_.mov(RDI, slotMem(passedSlot));
            a_.call("h_rt_i64_to_str");
            a_.mov(RDI, RAX);
            a_.call("h_rt_print_str");
            emitTestWriteStatic(1, " passed, ");
            a_.mov(RDI, slotMem(failedSlot));
            a_.call("h_rt_i64_to_str");
            a_.mov(RDI, RAX);
            a_.call("h_rt_print_str");
            emitTestWriteStatic(1, " failed\n");
        }
        // Exit code: 1 when any test failed, 0 otherwise.
        a_.mov(RAX, slotMem(failedSlot));
        a_.test(RAX, RAX);
        a_.setcc(NE, RAX);
        a_.movzx8(RAX, RAX);
        a_.bind(retLabel_);
        a_.mov(RSP, RBP);
        a_.pop(RBP);
        a_.ret();
        long long frame = (static_cast<long long>(slots_) * 8 + 15) / 16 * 16;
        if (frame > 0x7FFFFFF0LL) {
            unsupported(SourceLoc{}, "test runner uses too many local variables for the x64 backend");
        }
        a_.patchFrameSub(frameAt, static_cast<uint32_t>(frame));
        scopes_.clear();
        loops_.clear();
        retType_ = nullptr;
        retLabel_.clear();
    }

    // ------------------------------------------------------------------
    // Entry point
    // ------------------------------------------------------------------

    // x86_64-windows FFI startup resolver (W4): every imported function is
    // resolved dynamically through KERNEL32 before h_main runs:
    //   * for each linked DLL (in order): GetModuleHandleW, falling back to
    //     LoadLibraryW (and recording that we own a reference for the
    //     failure cleanup);
    //   * for each import symbol: GetProcAddress on the DLLs in order; the
    //     first non-NULL pointer is stored in the symbol's data slot
    //     (h_ffi_slot_<symbol>, added by ensureFfiImport);
    //   * a missing DLL or symbol calls FreeLibrary for any DLLs loaded by
    //     this init and then h_rt_panic with a deterministic message
    //     ("FFI: failed to load library '<dll>'" /
    //      "FFI: symbol '<sym>' not found in linked DLLs (<dlls>)"), which
    //     prints "panic: <msg>" to stderr and exits with code 101.
    // The PE entry point h_win_ffi_entry reserves 0x28 bytes of stack (8 for
    // entry alignment + 32 shadow), calls h_rt_ffi_init and jumps to h_entry.
    // h_rt_ffi_init uses `sub rsp,0x28` (entry RSP%16==8 -> 0 before every
    // Win64 call; shadow space [rsp..rsp+0x1f]); only caller-saved registers
    // and globals are used, so no H/Win64 callee-saved register is touched.
    // ------------------------------------------------------------------
    // W5: Windows gfx runtime (Win64 WndProc thunk)
    // ------------------------------------------------------------------
    // H's extern "C" FFI has no callback support, so the window procedure is
    // emitted here as native Win64 code instead of being written in H.  The
    // pure-H backend obtains its address through the reserved runtime symbol
    // `h_win_wndproc_addr()` (declared in stdlib/gfx/win32_ffi.windows.hydro and
    // compiled directly to a call of the helper below by emitExternCall).
    // Messages handled here:
    //   WM_CLOSE (0x10)      -> DestroyWindow(hwnd); return 0
    //                           (DestroyWindow synchronously sends WM_DESTROY)
    //   WM_DESTROY (0x02)    -> PostQuitMessage(0); return 0
    //   WM_ERASEBKGND (0x14) -> return 1 (the H loop repaints via BitBlt)
    //   anything else        -> DefWindowProcW(hwnd, msg, wparam, lparam)
    // All three User32 entry points are resolved through the normal W4 FFI
    // slots (added to ffiImports_ by ensureWinGfxImport), so the PE import
    // table is unchanged; only the FFI data slots and .data strings grow, and
    // only for gfx builds (externs from a ".windows.hydro" module).
    void ensureWinGfxImport(const std::string& symbol, CAbiRet ret) {
        if (ffiImportIndex_.count(symbol)) return;
        FfiImport imp;
        imp.symbol = symbol;
        imp.pltLabel = ffiWindowsSlotLabel(symbol);
        imp.ret = ret;
        size_t index = ffiImports_.size();
        ffiImportIndex_[symbol] = index;
        ffiImports_.push_back(imp);
        a_.addGlobal(imp.pltLabel, 0);
    }

    // The thunk follows the Win64 ABI: RCX=hwnd, RDX=msg, R8=wParam,
    // R9=lParam, result in RAX; entry RSP%16==8, `sub rsp,0x28` gives the
    // 32-byte shadow space plus 16-byte call alignment for the slot calls.
    void emitWinGfxRuntime() {
        ensureWinGfxImport("DefWindowProcW", CAbiRet::Raw);
        ensureWinGfxImport("DestroyWindow", CAbiRet::Raw);
        ensureWinGfxImport("PostQuitMessage", CAbiRet::Void);
        const std::string closeL = a_.newLabel("win_wndproc_close");
        const std::string destroyL = a_.newLabel("win_wndproc_destroy");
        const std::string eraseL = a_.newLabel("win_wndproc_erase");
        a_.bind("h_win_wndproc");
        a_.subImm(RSP, 0x28);
        // The message is a 32-bit UINT (only EDX is defined by the Win64 ABI);
        // compare the low 32 bits via R10 (caller-saved, not an argument
        // register) so the argument registers stay intact for DefWindowProcW.
        a_.mov32(R10, RDX);
        a_.cmpImm(R10, 0x0010);  // WM_CLOSE
        a_.jcc(E, closeL);
        a_.cmpImm(R10, 0x0002);  // WM_DESTROY
        a_.jcc(E, destroyL);
        a_.cmpImm(R10, 0x0014);  // WM_ERASEBKGND
        a_.jcc(E, eraseL);
        // DefWindowProcW(hwnd, msg, wparam, lparam): arguments already in place.
        a_.movSymbol(R11, ffiWindowsSlotLabel("DefWindowProcW"));
        a_.callReg(R11);
        a_.addImm(RSP, 0x28);
        a_.ret();
        a_.bind(closeL);
        // DestroyWindow(hwnd): RCX still holds hwnd.
        a_.movSymbol(R11, ffiWindowsSlotLabel("DestroyWindow"));
        a_.callReg(R11);
        a_.movImm(RAX, 0);
        a_.addImm(RSP, 0x28);
        a_.ret();
        a_.bind(destroyL);
        a_.movImm(RCX, 0);
        a_.movSymbol(R11, ffiWindowsSlotLabel("PostQuitMessage"));
        a_.callReg(R11);
        a_.movImm(RAX, 0);
        a_.addImm(RSP, 0x28);
        a_.ret();
        a_.bind(eraseL);
        a_.movImm(RAX, 1);
        a_.addImm(RSP, 0x28);
        a_.ret();
        // Address helper: h_win_wndproc_addr() -> RAX = &h_win_wndproc.
        a_.bind("h_win_wndproc_addr");
        a_.leaSymbol(RAX, "h_win_wndproc");
        a_.ret();
    }

    void emitWinFfiInit() {
        std::vector<std::string> dllWideLabels;
        for (size_t i = 0; i < winFfiDlls_.size(); ++i) {
            // UTF-16LE NUL-terminated DLL name for LoadLibraryW/GetModuleHandleW.
            std::string wide;
            for (char c : winFfiDlls_[i]) {
                wide.push_back(c);
                wide.push_back('\0');
            }
            wide.push_back('\0');
            wide.push_back('\0');
            dllWideLabels.push_back(a_.addBytes(wide));
            a_.addGlobal("h_ffi_win_dll_" + std::to_string(i), 0);
            a_.addGlobal("h_ffi_win_loaded_" + std::to_string(i), 0);
        }
        a_.addGlobal("h_ffi_win_fail_msg", 0);
        std::vector<std::string> symLabels;
        for (const FfiImport& imp : ffiImports_) {
            symLabels.push_back(a_.addBytes(imp.symbol + std::string(1, '\0')));
        }
        std::string dllList;
        for (size_t i = 0; i < winFfiDlls_.size(); ++i) {
            if (i) dllList += ", ";
            dllList += winFfiDlls_[i];
        }
        std::vector<std::string> failLoadMsg;
        for (const std::string& dll : winFfiDlls_) {
            failLoadMsg.push_back(a_.addString("FFI: failed to load library '" + dll + "'"));
        }
        std::vector<std::string> failSymMsg;
        for (const FfiImport& imp : ffiImports_) {
            failSymMsg.push_back(a_.addString("FFI: symbol '" + imp.symbol +
                                              "' not found in linked DLLs (" + dllList + ")"));
        }
        std::vector<std::string> loadFailLabels;
        for (size_t i = 0; i < winFfiDlls_.size(); ++i) {
            loadFailLabels.push_back(a_.newLabel("ffi_win_load_fail"));
        }
        std::string failCommon = a_.newLabel("ffi_win_fail");
        a_.bind("h_rt_ffi_init");
        a_.subImm(RSP, 0x28);
        // Phase 1: module handles for every linked DLL.
        for (size_t i = 0; i < winFfiDlls_.size(); ++i) {
            const std::string idx = std::to_string(i);
            const std::string haveHandle = a_.newLabel("ffi_win_have_handle");
            const std::string storeHandle = a_.newLabel("ffi_win_store_handle");
            a_.leaSymbol(RCX, dllWideLabels[i]);
            a_.call("__imp_GetModuleHandleW");
            a_.test(RAX, RAX);
            a_.jcc(NE, haveHandle);
            a_.leaSymbol(RCX, dllWideLabels[i]);
            a_.call("__imp_LoadLibraryW");
            a_.test(RAX, RAX);
            a_.jcc(E, loadFailLabels[i]);
            a_.mov(R8, RAX);  // preserve the handle across the flag store
            a_.movImm(RAX, 1);
            a_.movSymbolStore("h_ffi_win_loaded_" + idx, RAX);
            a_.mov(RAX, R8);
            a_.jmp(storeHandle);
            a_.bind(haveHandle);
            a_.movImm(R8, 0);
            a_.movSymbolStore("h_ffi_win_loaded_" + idx, R8);
            a_.bind(storeHandle);
            a_.movSymbolStore("h_ffi_win_dll_" + idx, RAX);
        }
        // Phase 2: resolve every imported symbol, searching the DLLs in order.
        for (size_t j = 0; j < ffiImports_.size(); ++j) {
            const std::string found = a_.newLabel("ffi_win_found");
            for (size_t i = 0; i < winFfiDlls_.size(); ++i) {
                a_.movSymbol(RCX, "h_ffi_win_dll_" + std::to_string(i));
                a_.leaSymbol(RDX, symLabels[j]);
                a_.call("__imp_GetProcAddress");
                a_.test(RAX, RAX);
                a_.jcc(NE, found);
            }
            a_.leaSymbol(RDI, failSymMsg[j]);
            a_.addImm(RDI, 8);  // H String data pointer (length at [label])
            a_.movSymbolStore("h_ffi_win_fail_msg", RDI);
            a_.jmp(failCommon);
            a_.bind(found);
            a_.movSymbolStore(ffiImports_[j].pltLabel, RAX);
        }
        a_.addImm(RSP, 0x28);
        a_.ret();
        // Failure paths: remember the message, release any DLLs this call
        // loaded via LoadLibraryW (GetModuleHandleW handles are not owned),
        // then panic.
        for (size_t i = 0; i < winFfiDlls_.size(); ++i) {
            a_.bind(loadFailLabels[i]);
            a_.leaSymbol(RDI, failLoadMsg[i]);
            a_.addImm(RDI, 8);
            a_.movSymbolStore("h_ffi_win_fail_msg", RDI);
            a_.jmp(failCommon);
        }
        a_.bind(failCommon);
        for (size_t i = 0; i < winFfiDlls_.size(); ++i) {
            const std::string skip = a_.newLabel("ffi_win_free_skip");
            a_.movSymbol(RAX, "h_ffi_win_loaded_" + std::to_string(i));
            a_.test(RAX, RAX);
            a_.jcc(E, skip);
            a_.movSymbol(RCX, "h_ffi_win_dll_" + std::to_string(i));
            a_.call("__imp_FreeLibrary");
            a_.bind(skip);
        }
        a_.movSymbol(RDI, "h_ffi_win_fail_msg");
        a_.call("h_rt_panic");
        a_.ud2();
        // PE entry: call the resolver, then enter h_entry (which aligns RSP
        // and calls h_main). Entry RSP%16==8; sub 0x28 -> 0 before the call.
        a_.bind("h_win_ffi_entry");
        a_.subImm(RSP, 0x28);
        a_.call("h_rt_ffi_init");
        a_.addImm(RSP, 0x28);
        a_.jmp("h_entry");
    }

    // FFI-only runtime helpers (emitted only when the program declares at
    // least one extern "C" function, so the static ELF path is untouched):
    //   h_rt_str_to_cstr(RDI = H String) -> RAX = NUL-terminated copy
    //   x86_64-linux only:
    //     h_rt_ffi_enter()  : save FS base, switch FS to the glibc TCB
    //     h_rt_ffi_leave()  : restore FS base (preserves RAX/XMM0)
    //     h_ffi_entry       : dynamic-ELF entry; captures the ld.so TCB, then
    //                         jumps to _start (which clears FS for the H runtime)
    //   x86_64-windows only:
    //     h_rt_ffi_init     : resolve DLLs/symbols through KERNEL32 (W4)
    //     h_win_ffi_entry   : PE entry wrapper (init, then h_entry)
    void emitFfiRuntime() {
        // h_rt_str_to_cstr: H strings keep their length at [ptr-8] and are not
        // guaranteed NUL-terminated (concat/slice allocate len+8 bytes), so
        // copy len bytes to a fresh bump-allocated buffer and append NUL.  A
        // null H pointer behaves like the empty string.  The copy is owned by
        // the H heap (C must not free it).
        {
            a_.bind("h_rt_str_to_cstr");
            a_.push(RBP);
            a_.mov(RBP, RSP);
            a_.subImm(RSP, 32);  // stack stays 16-byte aligned
            // [rbp-8]=src, [rbp-16]=len, [rbp-24]=dst, [rbp-32]=i
            a_.mov(Mem::at(RBP, -8), RDI);
            a_.movImm(RAX, 0);
            a_.mov(Mem::at(RBP, -16), RAX);
            std::string haveLen = newLabel("ffi_cstr_len");
            a_.test(RDI, RDI);
            a_.jcc(E, haveLen);
            a_.mov(RAX, Mem::at(RDI, -8));
            a_.mov(Mem::at(RBP, -16), RAX);
            a_.bind(haveLen);
            a_.mov(RDI, Mem::at(RBP, -16));
            a_.addImm(RDI, 1);
            a_.call("h_rt_alloc");
            a_.mov(Mem::at(RBP, -24), RAX);
            a_.movImm(RAX, 0);
            a_.mov(Mem::at(RBP, -32), RAX);
            std::string loop = newLabel("ffi_cstr_loop");
            std::string done = newLabel("ffi_cstr_done");
            a_.bind(loop);
            a_.mov(R8, Mem::at(RBP, -32));
            a_.mov(R9, Mem::at(RBP, -16));
            a_.cmp(R8, R9);
            a_.jcc(AE, done);
            a_.mov(R9, Mem::at(RBP, -8));
            a_.ldrb(R10, Mem::indexed(R9, R8, 1, 0));
            a_.mov(R9, Mem::at(RBP, -24));
            a_.strb(R10, Mem::indexed(R9, R8, 1, 0));
            a_.inc(R8);
            a_.mov(Mem::at(RBP, -32), R8);
            a_.jmp(loop);
            a_.bind(done);
            a_.mov(R9, Mem::at(RBP, -24));
            a_.mov(R8, Mem::at(RBP, -16));
            a_.movImm(R10, 0);
            a_.strb(R10, Mem::indexed(R9, R8, 1, 0));
            a_.mov(RAX, Mem::at(RBP, -24));
            a_.mov(RSP, RBP);
            a_.pop(RBP);
            a_.ret();
        }
        if (target_ == X64Target::Windows) {
            // Windows needs no FS-base bridge: the H runtime keeps its thread
            // identity in a TLS slot (TlsGetValue) and the C runtime owns the
            // TEB.  Only the DLL/symbol resolver is emitted.
            emitWinFfiInit();
            return;
        }
        // h_rt_ffi_enter: read the current FS base (the H thread state: 0 on
        // the main thread) into h_ffi_prev_state, then install the glibc TCB
        // captured by h_ffi_entry.  arch_prctl(158) / ARCH_GET_FS=0x1003 /
        // ARCH_SET_FS=0x1002; only caller-saved GPRs are clobbered, so the
        // call site runs this before loading the argument registers.
        {
            a_.bind("h_rt_ffi_enter");
            a_.movImm(RDI, 0x1003);
            a_.leaSymbol(RSI, "h_ffi_prev_state");
            a_.movImm(RAX, 158);
            a_.syscall();
            a_.movImm(RDI, 0x1002);
            a_.movSymbol(RSI, "h_ffi_tcb");
            a_.movImm(RAX, 158);
            a_.syscall();
            a_.ret();
        }
        // h_rt_ffi_leave: restore the H FS base saved by h_rt_ffi_enter.  The
        // C return value in RAX is preserved (syscall clobbers only RCX/R11,
        // and RAX is parked in R10 around the ARCH_SET_FS call); XMM0 is
        // untouched.
        {
            a_.bind("h_rt_ffi_leave");
            a_.mov(R10, RAX);
            a_.movImm(RDI, 0x1002);
            a_.movSymbol(RSI, "h_ffi_prev_state");
            a_.movImm(RAX, 158);
            a_.syscall();
            a_.mov(RAX, R10);
            a_.ret();
        }
        // Dynamic-ELF entry point: ld.so installed the glibc TCB in FS before
        // jumping here.  Save it in h_ffi_tcb, then enter the normal _start,
        // which clears FS to 0 so the H runtime still recognises the main
        // thread (h_rt_panic / thread state checks).
        {
            a_.bind("h_ffi_entry");
            a_.movImm(RDI, 0x1003);
            a_.leaSymbol(RSI, "h_ffi_tcb");
            a_.movImm(RAX, 158);
            a_.syscall();
            a_.jmp("_start");
        }
    }

    // ------------------------------------------------------------------
    // Systems-programming slice (unsafe blocks/functions, raw pointers,
    // volatile accesses, layout queries, repr attributes) is implemented for
    // x86-64 Linux; the x86-64 Windows target still rejects it. Scan the
    // resolved program up front and reject it with one clear diagnostic
    // before any code emission (no output binary).
    // ------------------------------------------------------------------
    bool typeMentionsSystems(const TypePtr& tIn, int depth = 0) const {
        if (depth > 128) return false;
        TypePtr t = pruneType(tIn);
        if (!t) return false;
        if (t->kind == TypeKind::Pointer) return true;
        for (auto& a : t->args) {
            if (typeMentionsSystems(a, depth + 1)) return true;
        }
        if (t->kind == TypeKind::Function && typeMentionsSystems(t->ret, depth + 1)) {
            return true;
        }
        return false;
    }

    bool exprMentionsSystems(const ExprPtr& e, int depth = 0) const {
        if (!e || depth > 256) return false;
        if (e->kind == Expr::Kind::Cast || e->is_unsafe) return true;
        if (!e->call_type_args.empty()) {
            // Explicit type arguments are only used by the layout builtins
            // (systems slice) and by Set::new::<T>() (rejected separately as
            // an unsupported collection), so do not misclassify the latter.
            bool isSetNew = e->kind == Expr::Kind::Call && e->a &&
                            e->a->kind == Expr::Kind::Ident && e->a->str_value == "Set::new";
            if (!isSetNew) return true;
        }
        if (e->type && typeMentionsSystems(e->type)) return true;
        if (e->kind == Expr::Kind::Call && e->a && e->a->kind == Expr::Kind::Ident) {
            const std::string& n = e->a->str_value;
            if (n == "addr_of" || n == "addr_of_mut" || n == "size_of" ||
                n == "align_of" || n == "offset_of") {
                return true;
            }
        }
        if (exprMentionsSystems(e->a, depth + 1) || exprMentionsSystems(e->b, depth + 1) ||
            exprMentionsSystems(e->c, depth + 1)) {
            return true;
        }
        for (auto& a : e->args) {
            if (exprMentionsSystems(a, depth + 1)) return true;
        }
        for (auto& kv : e->pairs) {
            if (exprMentionsSystems(kv.first, depth + 1) ||
                exprMentionsSystems(kv.second, depth + 1)) {
                return true;
            }
        }
        for (auto& f : e->fields) {
            if (exprMentionsSystems(f.second, depth + 1)) return true;
        }
        for (auto& arm : e->arms) {
            if (exprMentionsSystems(arm.guard, depth + 1) ||
                exprMentionsSystems(arm.body, depth + 1)) {
                return true;
            }
        }
        if (blockMentionsSystems(e->block, depth + 1)) return true;
        return exprMentionsSystems(e->lambda_body, depth + 1);
    }

    bool blockMentionsSystems(const BlockPtr& b, int depth = 0) const {
        if (!b || depth > 256) return false;
        for (auto& s : b->stmts) {
            if (!s) continue;
            if (s->resolved_type && typeMentionsSystems(s->resolved_type)) return true;
            if (s->iter_type && typeMentionsSystems(s->iter_type)) return true;
            if (exprMentionsSystems(s->expr, depth + 1) ||
                exprMentionsSystems(s->target, depth + 1) ||
                exprMentionsSystems(s->value, depth + 1) ||
                exprMentionsSystems(s->iter_expr, depth + 1)) {
                return true;
            }
            if (blockMentionsSystems(s->block, depth + 1)) return true;
        }
        return exprMentionsSystems(b->tail, depth + 1);
    }

    // ------------------------------------------------------------------
    // Array patterns and the builtin `Set<T>` collection are ARM64-only
    // (like the atomics/systems slices). Scan the resolved program up front
    // so any use -- including unreachable declarations -- rejects the whole
    // program with one clear diagnostic before code emission. Kept
    // self-contained so it can be dropped once x64 implements the features.
    // ------------------------------------------------------------------
    bool typeMentionsSet(const TypePtr& tIn, int depth = 0) const {
        if (depth > 128) return false;
        TypePtr t = pruneType(tIn);
        if (!t) return false;
        if (t->kind == TypeKind::Set) return true;
        for (auto& a : t->args) {
            if (typeMentionsSet(a, depth + 1)) return true;
        }
        if (t->kind == TypeKind::Function && typeMentionsSet(t->ret, depth + 1)) {
            return true;
        }
        return false;
    }

    bool patternMentionsArray(const PatternPtr& p, int depth = 0) const {
        if (!p || depth > 128) return false;
        if (p->kind == Pattern::Kind::Array) return true;
        for (auto& a : p->args) {
            if (patternMentionsArray(a, depth + 1)) return true;
        }
        for (auto& f : p->struct_fields) {
            if (patternMentionsArray(f.second, depth + 1)) return true;
        }
        return false;
    }

    bool exprMentionsArrayPatterns(const ExprPtr& e, int depth = 0) const {
        if (!e || depth > 256) return false;
        for (auto& arm : e->arms) {
            if (patternMentionsArray(arm.pattern, 0)) return true;
            if (exprMentionsArrayPatterns(arm.guard, depth + 1) ||
                exprMentionsArrayPatterns(arm.body, depth + 1)) {
                return true;
            }
        }
        if (exprMentionsArrayPatterns(e->a, depth + 1) ||
            exprMentionsArrayPatterns(e->b, depth + 1) ||
            exprMentionsArrayPatterns(e->c, depth + 1)) {
            return true;
        }
        for (auto& a : e->args) {
            if (exprMentionsArrayPatterns(a, depth + 1)) return true;
        }
        for (auto& kv : e->pairs) {
            if (exprMentionsArrayPatterns(kv.first, depth + 1) ||
                exprMentionsArrayPatterns(kv.second, depth + 1)) {
                return true;
            }
        }
        for (auto& f : e->fields) {
            if (exprMentionsArrayPatterns(f.second, depth + 1)) return true;
        }
        if (blockMentionsArrayPatterns(e->block, depth + 1)) return true;
        return exprMentionsArrayPatterns(e->lambda_body, depth + 1);
    }

    bool stmtMentionsArrayPatterns(const StmtPtr& s, int depth) const {
        if (!s || depth > 256) return false;
        if (exprMentionsArrayPatterns(s->expr, depth + 1) ||
            exprMentionsArrayPatterns(s->target, depth + 1) ||
            exprMentionsArrayPatterns(s->value, depth + 1) ||
            exprMentionsArrayPatterns(s->iter_expr, depth + 1)) {
            return true;
        }
        return blockMentionsArrayPatterns(s->block, depth + 1);
    }

    bool blockMentionsArrayPatterns(const BlockPtr& b, int depth = 0) const {
        if (!b || depth > 256) return false;
        for (auto& s : b->stmts) {
            if (stmtMentionsArrayPatterns(s, depth)) return true;
        }
        return exprMentionsArrayPatterns(b->tail, depth + 1);
    }

    bool exprMentionsSet(const ExprPtr& e, int depth = 0) const {
        if (!e || depth > 256) return false;
        if (typeMentionsSet(e->type)) return true;
        if (e->kind == Expr::Kind::SetLit) return true;
        if (e->kind == Expr::Kind::Call && e->a && e->a->kind == Expr::Kind::Ident &&
            e->a->ref_kind == RefKind::BuiltinFunc && e->a->ref_name == "Set::new") {
            return true;
        }
        if (exprMentionsSet(e->a, depth + 1) || exprMentionsSet(e->b, depth + 1) ||
            exprMentionsSet(e->c, depth + 1)) {
            return true;
        }
        for (auto& a : e->args) {
            if (exprMentionsSet(a, depth + 1)) return true;
        }
        for (auto& kv : e->pairs) {
            if (exprMentionsSet(kv.first, depth + 1) ||
                exprMentionsSet(kv.second, depth + 1)) {
                return true;
            }
        }
        for (auto& f : e->fields) {
            if (exprMentionsSet(f.second, depth + 1)) return true;
        }
        for (auto& arm : e->arms) {
            if (exprMentionsSet(arm.guard, depth + 1) ||
                exprMentionsSet(arm.body, depth + 1)) {
                return true;
            }
        }
        if (blockMentionsSet(e->block, depth + 1)) return true;
        return exprMentionsSet(e->lambda_body, depth + 1);
    }

    bool stmtMentionsSet(const StmtPtr& s, int depth) const {
        if (!s || depth > 256) return false;
        if ((s->resolved_type && typeMentionsSet(s->resolved_type)) ||
            (s->iter_type && typeMentionsSet(s->iter_type))) {
            return true;
        }
        if (exprMentionsSet(s->expr, depth + 1) || exprMentionsSet(s->target, depth + 1) ||
            exprMentionsSet(s->value, depth + 1) || exprMentionsSet(s->iter_expr, depth + 1)) {
            return true;
        }
        return blockMentionsSet(s->block, depth + 1);
    }

    bool blockMentionsSet(const BlockPtr& b, int depth = 0) const {
        if (!b || depth > 256) return false;
        for (auto& s : b->stmts) {
            if (stmtMentionsSet(s, depth)) return true;
        }
        return exprMentionsSet(b->tail, depth + 1);
    }

    void rejectArrayPatternsAndSet() const {
        const std::string target = target_ == X64Target::Windows ? "x86_64-windows target"
                                                                 : "x64 backend";
        const std::string arrayMsg = "array patterns are not supported by the " + target + " yet";
        const std::string setMsg = "Set<T> is not supported by the " + target + " yet";
        // 1) Array patterns anywhere in executable bodies / test blocks / const
        //    initializers.
        auto checkFnArray = [&](FnDecl* fp) {
            if (!fp) return;
            if (blockMentionsArrayPatterns(fp->body, 0)) unsupported(fp->loc, arrayMsg);
        };
        for (auto& tp : prog_.traits) {
            for (auto& mp : tp->methods) checkFnArray(mp.get());
        }
        for (auto& ip : prog_.impls) {
            for (auto& mp : ip->methods) checkFnArray(mp.get());
        }
        for (auto& cp : prog_.consts) {
            if (exprMentionsArrayPatterns(cp->value, 0)) unsupported(cp->loc, arrayMsg);
        }
        for (auto& tp : prog_.tests) {
            if (blockMentionsArrayPatterns(tp->body, 0)) unsupported(tp->loc, arrayMsg);
        }
        for (FnDecl* fn : sem_.top_functions) checkFnArray(fn);
        // 2) Set<T> in declared types, expressions, literals or constructors.
        auto checkFnSet = [&](FnDecl* fp) {
            if (!fp) return;
            for (auto& pt : fp->resolved_params) {
                if (typeMentionsSet(pt)) unsupported(fp->loc, setMsg);
            }
            if (typeMentionsSet(fp->resolved_ret)) unsupported(fp->loc, setMsg);
            if (blockMentionsSet(fp->body, 0)) unsupported(fp->loc, setMsg);
        };
        for (auto& sp : prog_.structs) {
            for (auto& ft : sp->resolved_field_types) {
                if (typeMentionsSet(ft)) unsupported(sp->loc, setMsg);
            }
        }
        for (auto& ep : prog_.enums) {
            for (auto& v : ep->variants) {
                for (auto& pt : v.resolved_types) {
                    if (typeMentionsSet(pt)) unsupported(ep->loc, setMsg);
                }
            }
        }
        for (auto& tp : prog_.traits) {
            for (auto& mp : tp->methods) checkFnSet(mp.get());
        }
        for (auto& ip : prog_.impls) {
            for (auto& mp : ip->methods) checkFnSet(mp.get());
        }
        for (auto& cp : prog_.consts) {
            if (typeMentionsSet(cp->resolved_type) || exprMentionsSet(cp->value, 0)) {
                unsupported(cp->loc, setMsg);
            }
        }
        for (auto& ap : prog_.aliases) {
            if (typeMentionsSet(ap->resolved_type)) unsupported(ap->loc, setMsg);
        }
        for (auto& tp : prog_.tests) {
            if (blockMentionsSet(tp->body, 0)) unsupported(tp->loc, setMsg);
        }
        for (FnDecl* fn : sem_.top_functions) checkFnSet(fn);
    }

    void rejectSystemsConstructs() const {
        const std::string target = target_ == X64Target::Windows ? "x86_64-windows target"
                                                                 : "x64 backend";
        const std::string msg =
            "unsafe blocks/functions, raw pointers, volatile access, layout queries, "
            "and repr attributes are not supported by the " + target + " yet";
        auto checkFn = [&](FnDecl* fp) {
            if (!fp) return;
            if (fp->is_unsafe) unsupported(fp->loc, msg);
            for (auto& pt : fp->resolved_params) {
                if (typeMentionsSystems(pt)) unsupported(fp->loc, msg);
            }
            if (typeMentionsSystems(fp->resolved_ret)) unsupported(fp->loc, msg);
            if (blockMentionsSystems(fp->body)) unsupported(fp->loc, msg);
        };
        for (auto& sp : prog_.structs) {
            if (sp->reprC || sp->reprPacked || sp->reprAlign > 0) {
                unsupported(sp->loc, msg);
            }
            for (auto& ft : sp->resolved_field_types) {
                if (typeMentionsSystems(ft)) unsupported(sp->loc, msg);
            }
        }
        for (auto& ep : prog_.enums) {
            if (ep->reprC || ep->reprPacked || ep->reprAlign > 0) {
                unsupported(ep->loc, msg);
            }
            for (auto& v : ep->variants) {
                for (auto& pt : v.resolved_types) {
                    if (typeMentionsSystems(pt)) unsupported(ep->loc, msg);
                }
            }
        }
        for (auto& tp : prog_.traits) {
            for (auto& mp : tp->methods) checkFn(mp.get());
        }
        for (auto& ip : prog_.impls) {
            for (auto& mp : ip->methods) checkFn(mp.get());
        }
        for (auto& cp : prog_.consts) {
            if (typeMentionsSystems(cp->resolved_type) ||
                exprMentionsSystems(cp->value)) {
                unsupported(cp->loc, msg);
            }
        }
        for (auto& ap : prog_.aliases) {
            if (typeMentionsSystems(ap->resolved_type)) unsupported(ap->loc, msg);
        }
        for (auto& tp : prog_.tests) {
            if (blockMentionsSystems(tp->body)) unsupported(tp->loc, msg);
        }
        for (FnDecl* fn : sem_.top_functions) checkFn(fn);
    }

    // ------------------------------------------------------------------
    // Atomic types, `Ordering` values, and the fence/compiler_fence builtins
    // are implemented for x86-64 Linux; the x86-64 Windows target still
    // rejects them. Scan the resolved program up front and reject it with one
    // clear diagnostic before any code emission (no output binary).
    // ------------------------------------------------------------------
    bool typeMentionsAtomics(const TypePtr& tIn, int depth = 0) const {
        if (depth > 128) return false;
        TypePtr t = pruneType(tIn);
        if (!t) return false;
        if (t->kind == TypeKind::Atomic || t->kind == TypeKind::Ordering) return true;
        for (auto& a : t->args) {
            if (typeMentionsAtomics(a, depth + 1)) return true;
        }
        if (t->kind == TypeKind::Function && typeMentionsAtomics(t->ret, depth + 1)) {
            return true;
        }
        return false;
    }

    bool exprMentionsAtomics(const ExprPtr& e, int depth = 0) const {
        if (!e || depth > 256) return false;
        if (typeMentionsAtomics(e->type)) return true;
        if (e->a && typeMentionsAtomics(e->a->type)) return true;
        if (e->b && typeMentionsAtomics(e->b->type)) return true;
        if (e->c && typeMentionsAtomics(e->c->type)) return true;
        if (e->kind == Expr::Kind::Ident) {
            const std::string& n = e->str_value;
            if (n.rfind("Ordering::", 0) == 0) return true;
        }
        if (e->kind == Expr::Kind::Call && e->a && e->a->kind == Expr::Kind::Ident) {
            const std::string& n = e->a->str_value;
            if (n == "fence" || n == "compiler_fence") return true;
            // `AtomicU32::new` style constructors (also caught via e->type).
            if (e->a->ref_kind == RefKind::BuiltinFunc) {
                const std::string& rn = e->a->ref_name;
                AtomicKind ak = AtomicKind::U32;
                if (rn.size() > 5 && rn.compare(rn.size() - 5, 5, "::new") == 0 &&
                    atomicKindFromName(rn.substr(0, rn.size() - 5), &ak)) {
                    return true;
                }
            }
        }
        if (exprMentionsAtomics(e->a, depth + 1) ||
            exprMentionsAtomics(e->b, depth + 1) ||
            exprMentionsAtomics(e->c, depth + 1)) {
            return true;
        }
        for (auto& a : e->args) {
            if (exprMentionsAtomics(a, depth + 1)) return true;
        }
        for (auto& kv : e->pairs) {
            if (exprMentionsAtomics(kv.first, depth + 1) ||
                exprMentionsAtomics(kv.second, depth + 1)) {
                return true;
            }
        }
        for (auto& f : e->fields) {
            if (exprMentionsAtomics(f.second, depth + 1)) return true;
        }
        for (auto& arm : e->arms) {
            if (exprMentionsAtomics(arm.guard, depth + 1) ||
                exprMentionsAtomics(arm.body, depth + 1)) {
                return true;
            }
        }
        if (blockMentionsAtomics(e->block, depth + 1)) return true;
        return exprMentionsAtomics(e->lambda_body, depth + 1);
    }

    bool blockMentionsAtomics(const BlockPtr& b, int depth = 0) const {
        if (!b || depth > 256) return false;
        for (auto& s : b->stmts) {
            if (!s) continue;
            if (s->resolved_type && typeMentionsAtomics(s->resolved_type)) return true;
            if (s->iter_type && typeMentionsAtomics(s->iter_type)) return true;
            if (exprMentionsAtomics(s->expr, depth + 1) ||
                exprMentionsAtomics(s->target, depth + 1) ||
                exprMentionsAtomics(s->value, depth + 1) ||
                exprMentionsAtomics(s->iter_expr, depth + 1)) {
                return true;
            }
            if (blockMentionsAtomics(s->block, depth + 1)) return true;
        }
        return exprMentionsAtomics(b->tail, depth + 1);
    }

    void rejectAtomicConstructs() const {
        const std::string target = target_ == X64Target::Windows ? "x86_64-windows target"
                                                                 : "x64 backend";
        const std::string msg =
            "atomic types/memory ordering are not supported by the " + target + " yet";
        auto checkFn = [&](FnDecl* fp) {
            if (!fp) return;
            for (auto& pt : fp->resolved_params) {
                if (typeMentionsAtomics(pt)) unsupported(fp->loc, msg);
            }
            if (typeMentionsAtomics(fp->resolved_ret)) unsupported(fp->loc, msg);
            if (blockMentionsAtomics(fp->body)) unsupported(fp->loc, msg);
        };
        for (auto& sp : prog_.structs) {
            for (auto& ft : sp->resolved_field_types) {
                if (typeMentionsAtomics(ft)) unsupported(sp->loc, msg);
            }
        }
        for (auto& ep : prog_.enums) {
            for (auto& v : ep->variants) {
                for (auto& pt : v.resolved_types) {
                    if (typeMentionsAtomics(pt)) unsupported(ep->loc, msg);
                }
            }
        }
        for (auto& tp : prog_.traits) {
            for (auto& mp : tp->methods) checkFn(mp.get());
        }
        for (auto& ip : prog_.impls) {
            for (auto& mp : ip->methods) checkFn(mp.get());
        }
        for (auto& cp : prog_.consts) {
            if (typeMentionsAtomics(cp->resolved_type) ||
                exprMentionsAtomics(cp->value)) {
                unsupported(cp->loc, msg);
            }
        }
        for (auto& ap : prog_.aliases) {
            if (typeMentionsAtomics(ap->resolved_type)) unsupported(ap->loc, msg);
        }
        for (auto& tp : prog_.tests) {
            if (blockMentionsAtomics(tp->body)) unsupported(tp->loc, msg);
        }
        for (FnDecl* fn : sem_.top_functions) checkFn(fn);
    }

    // ------------------------------------------------------------------
    // no_std-style system hooks (SPEC §14.7: #[panic_handler],
    // #[global_allocator] factory + Allocator impl, raw_alloc/raw_free) are
    // implemented on ARM64 only. Both x86-64 targets reject the whole program
    // up front with one clear diagnostic before any code emission (no output
    // binary).
    // ------------------------------------------------------------------
    bool exprMentionsRawAlloc(const ExprPtr& e, int depth = 0) const {
        if (!e || depth > 256) return false;
        if (e->kind == Expr::Kind::Call && e->a && e->a->kind == Expr::Kind::Ident) {
            const std::string& n = e->a->str_value.empty() ? e->a->ref_name : e->a->str_value;
            if (n == "raw_alloc" || n == "raw_alloc_keepgc" || n == "raw_free") return true;
        }
        if (exprMentionsRawAlloc(e->a, depth + 1) || exprMentionsRawAlloc(e->b, depth + 1) ||
            exprMentionsRawAlloc(e->c, depth + 1)) {
            return true;
        }
        for (auto& a : e->args) {
            if (exprMentionsRawAlloc(a, depth + 1)) return true;
        }
        for (auto& kv : e->pairs) {
            if (exprMentionsRawAlloc(kv.first, depth + 1) ||
                exprMentionsRawAlloc(kv.second, depth + 1)) {
                return true;
            }
        }
        for (auto& f : e->fields) {
            if (exprMentionsRawAlloc(f.second, depth + 1)) return true;
        }
        for (auto& arm : e->arms) {
            if (exprMentionsRawAlloc(arm.guard, depth + 1) ||
                exprMentionsRawAlloc(arm.body, depth + 1)) {
                return true;
            }
        }
        if (blockMentionsRawAlloc(e->block, depth + 1)) return true;
        return exprMentionsRawAlloc(e->lambda_body, depth + 1);
    }

    bool blockMentionsRawAlloc(const BlockPtr& b, int depth = 0) const {
        if (!b || depth > 256) return false;
        for (auto& s : b->stmts) {
            if (!s) continue;
            if (exprMentionsRawAlloc(s->expr, depth + 1) ||
                exprMentionsRawAlloc(s->target, depth + 1) ||
                exprMentionsRawAlloc(s->value, depth + 1) ||
                exprMentionsRawAlloc(s->iter_expr, depth + 1)) {
                return true;
            }
            if (blockMentionsRawAlloc(s->block, depth + 1)) return true;
        }
        return exprMentionsRawAlloc(b->tail, depth + 1);
    }

    void rejectSystemHooks() const {
        const std::string target = target_ == X64Target::Windows ? "x86_64-windows target"
                                                                 : "x64 backend";
        const std::string msg =
            "no_std-style system hooks (panic handler, global allocator, raw_alloc/raw_free) "
            "are not supported by the " + target + " yet";
        auto checkFn = [&](FnDecl* fp) {
            if (!fp) return;
            if (fp->attrPanicHandler || fp->attrGlobalAllocator) unsupported(fp->loc, msg);
            if (blockMentionsRawAlloc(fp->body)) unsupported(fp->loc, msg);
        };
        for (auto& tp : prog_.traits) {
            for (auto& mp : tp->methods) checkFn(mp.get());
        }
        for (auto& ip : prog_.impls) {
            for (auto& mp : ip->methods) checkFn(mp.get());
        }
        for (auto& cp : prog_.consts) {
            if (exprMentionsRawAlloc(cp->value)) unsupported(cp->loc, msg);
        }
        for (auto& tp : prog_.tests) {
            if (blockMentionsRawAlloc(tp->body)) unsupported(tp->loc, msg);
        }
        for (FnDecl* fn : sem_.top_functions) checkFn(fn);
    }

    std::vector<uint8_t> run(bool testMode, X64Target target) {
        target_ = target;
        const bool windows = target_ == X64Target::Windows;
        // Array patterns, Set<T> and the no_std-style system hooks (SPEC
        // §14.7) are implemented for x86-64 Linux. The x86_64-windows target
        // keeps the clear upfront whole-program rejects before any code
        // emission (no output binary).
        if (windows) {
            rejectArrayPatternsAndSet();
            rejectSystemHooks();
        }
        // W5: the unsafe/raw-pointer/volatile/layout/repr slice is enabled
        // for x86_64-windows as well (same x86-64 code paths as Linux; used
        // by the pure-H Win32 gfx backend).  Atomic types/memory ordering
        // stay rejected up front; sync primitives / array patterns / Set<T> /
        // no_std-style hooks keep their rejects above and below.
        if (windows) {
            rejectAtomicConstructs();
        }
        // Synchronization primitives are supported on the x86-64 Linux
        // target (with the same layouts/ABIs as ARM64). The Windows target
        // keeps rejecting them: scan resolved top-level signatures/fields/
        // constants up front so even unreachable declarations reject cleanly
        // before any code emission; the codegen type checks below also reject
        // any value use (with the per-type message).
        if (windows) {
            std::function<bool(const TypePtr&, int)> mentionsSync =
                [&](const TypePtr& tIn, int depth) -> bool {
                if (depth > 128) return false;
                TypePtr t = pruneType(tIn);
                if (!t) return false;
                switch (t->kind) {
                    case TypeKind::Mutex:
                    case TypeKind::MutexGuard:
                    case TypeKind::RwLock:
                    case TypeKind::RwReadGuard:
                    case TypeKind::RwWriteGuard:
                    case TypeKind::Condvar:
                    case TypeKind::Once:
                        return true;
                    default:
                        break;
                }
                for (auto& a : t->args) {
                    if (mentionsSync(a, depth + 1)) return true;
                }
                if (t->kind == TypeKind::Function && mentionsSync(t->ret, depth + 1)) return true;
                return false;
            };
            const std::string syncTarget = windows ? "x86_64-windows target" : "x64 backend";
            const std::string syncMsg =
                "sync primitives (Mutex/RwLock/Condvar/Once) are not supported by the " +
                syncTarget + " yet";
            for (FnDecl* fn : sem_.top_functions) {
                for (auto& pt : fn->resolved_params) {
                    if (mentionsSync(pt, 0)) unsupported(fn->loc, syncMsg);
                }
                if (mentionsSync(fn->resolved_ret, 0)) unsupported(fn->loc, syncMsg);
            }
            for (auto& sp : prog_.structs) {
                for (auto& ft : sp->resolved_field_types) {
                    if (mentionsSync(ft, 0)) unsupported(sp->loc, syncMsg);
                }
            }
            for (auto& ep : prog_.enums) {
                for (auto& v : ep->variants) {
                    for (auto& pt : v.resolved_types) {
                        if (mentionsSync(pt, 0)) unsupported(ep->loc, syncMsg);
                    }
                }
            }
            for (auto& cp : prog_.consts) {
                if (mentionsSync(cp->resolved_type, 0)) unsupported(cp->loc, syncMsg);
            }
        }
        // FFI mode is chosen solely by the presence of extern "C" declarations.
        // Programs without externs keep the exact static ELF path (buildElf at
        // the end) and emit no FFI runtime helpers, globals or dynamic tables.
        // W5: the Windows gfx runtime (WndProc thunk) is emitted only when the
        // program declares externs from a platform-gated ".windows.hydro" module
        // (the pure-H Win32 backend); all other PEs are byte-identical.
        winGfx_ = false;
        if (windows) {
            for (FnDecl* fn : sem_.top_functions) {
                if (!fn->is_extern) continue;
                const std::string& file = fn->loc.file;
                size_t slash = file.find_last_of("/\\");
                std::string base = slash == std::string::npos ? file : file.substr(slash + 1);
                if (base.size() >= 14 &&
                    base.compare(base.size() - 14, 14, ".windows.hydro") == 0) {
                    winGfx_ = true;
                    break;
                }
            }
        }
        FnDecl* firstExtern = nullptr;
        for (FnDecl* fn : sem_.top_functions) {
            if (fn->is_extern) {
                firstExtern = fn;
                break;
            }
        }
        if (firstExtern) {
            // Explicit ABI strings are validated against the target before any
            // FFI metadata/header setup. "C" and "sysv" are the same System V
            // AMD64 ABI on x86_64-linux ("aapcs64"/"win64" are rejected);
            // on x86_64-windows "C" is the Win64 ABI ("win64" is accepted as
            // an alias by the backend, though Sema currently rejects it
            // globally; "sysv"/"aapcs64" are rejected).
            const std::string abiTarget = windows ? "x86_64-windows" : "x86_64-linux";
            for (FnDecl* fn : sem_.top_functions) {
                if (!fn->is_extern) continue;
                std::string abiProblem = externAbiTargetProblem(fn->extern_abi, abiTarget);
                if (!abiProblem.empty()) unsupported(fn->loc, abiProblem);
            }
            if (ffi_.includes.empty()) {
                // Same requirement/message as the ARM64 native backend.
                unsupported(firstExtern->loc,
                            "extern function '" + firstExtern->name +
                                "' requires at least one header (use --include <header> or [ffi] "
                                "includes in hydrogen.toml)");
            }
            std::string err;
            if (!parseFfiAbiOverrides(ffi_.abiOverrides, ffiAbiOverrides_, err)) {
                unsupported(firstExtern->loc, "native FFI: " + err);
            }
            // Parse the requested headers (best effort) and keep the first
            // prototype per function name; prototypes drive ABI inference and
            // signature validation (shared native_ffi code).
            HeaderParseOutcome headers = parseFfiHeaders(ffi_.includes, ffi_.searchPaths);
            ffiProtos_.clear();
            for (CFunctionProto& proto : headers.prototypes) {
                ffiProtos_.emplace(proto.name, std::move(proto));
            }
            // Validate every extern declaration that has a parsed prototype;
            // mismatches are user errors (CompileError, like ARM64).
            for (FnDecl* fn : sem_.top_functions) {
                if (!fn->is_extern) continue;
                auto pit = ffiProtos_.find(fn->ffiSymbol());
                if (pit == ffiProtos_.end()) continue;
                if (windows && pit->second.variadic) {
                    // Win64 varargs need a register-save area and a va_list
                    // ABI; not implemented. Reject with a clear diagnostic
                    // instead of emitting a call that would drop the
                    // variadic arguments.
                    throw CompileError(
                        fn->loc,
                        ffiExternDescription(fn->name, fn->linkNameForDisplay()) +
                            ": variadic C functions are not supported by the x86_64-windows "
                            "target yet (declare a fixed-argument prototype or wrap the call "
                            "in a C helper)");
                }
                std::vector<FfiHType> hparams;
                for (const TypePtr& ptIn : fn->resolved_params) {
                    TypePtr pt = pruneType(ptIn);
                    FfiHType ht = FfiHType::Unit;
                    if (pt) {
                        switch (pt->kind) {
                            case TypeKind::Int: ht = FfiHType::Int; break;
                            case TypeKind::Float: ht = FfiHType::Float; break;
                            case TypeKind::Bool: ht = FfiHType::Bool; break;
                            case TypeKind::String: ht = FfiHType::String; break;
                            case TypeKind::Unit: ht = FfiHType::Unit; break;
                            default: ht = FfiHType::Unit; break;
                        }
                    }
                    hparams.push_back(ht);
                }
                TypePtr rt = pruneType(fn->resolved_ret);
                FfiHType hret = FfiHType::Unit;
                if (rt) {
                    switch (rt->kind) {
                        case TypeKind::Int: hret = FfiHType::Int; break;
                        case TypeKind::Float: hret = FfiHType::Float; break;
                        case TypeKind::Bool: hret = FfiHType::Bool; break;
                        case TypeKind::String: hret = FfiHType::String; break;
                        case TypeKind::Unit: hret = FfiHType::Unit; break;
                        default: hret = FfiHType::Unit; break;
                    }
                }
                std::string problem = checkFfiSignature(hparams, hret, pit->second);
                if (!problem.empty()) {
                    throw CompileError(
                        fn->loc,
                        ffiExternDescription(fn->name, fn->linkNameForDisplay()) + ": " + problem);
                }
            }
            if (windows) {
                // x86_64-windows: --link values map to DLL names loaded at
                // run time. The build host (usually Linux) cannot inspect
                // Windows DLL exports, so no compile-time symbol validation
                // is done; unresolved DLLs/symbols panic at startup with a
                // deterministic message (see emitWinFfiInit).
                WindowsFfiLinkPlan plan;
                if (!resolveWindowsFfiLibraries(ffi_.libs, plan, err)) {
                    unsupported(firstExtern->loc, "native FFI: " + err);
                }
                winFfiDlls_ = plan.dlls;
            } else {
                // Resolve --link / [ffi] libs: locate user DSOs, read DT_SONAME and
                // build DT_NEEDED + DT_RUNPATH.  Unlocatable -l<name> values and
                // static archives are reported as unsupported (same messages as
                // ARM64: "native FFI: ...").
                if (!resolveFfiLibraries(ffi_.libs, ffi_.searchPaths, ffiLinkPlan_, err)) {
                    unsupported(firstExtern->loc, "native FFI: " + err);
                }
                ffiNeeded_ = ffiLinkPlan_.needed;
                ffiRunpaths_ = ffiLinkPlan_.runpaths;
                // Globals used by the FFI FS-base bridge (see emitExternCall and
                // the h_ffi_entry wrapper): ld.so's glibc TCB for the main thread,
                // and the H thread state saved around each C call.
                a_.addGlobal("h_ffi_tcb", 0);
                a_.addGlobal("h_ffi_prev_state", 0);
            }
            ffiMode_ = true;
        }
        auto mainIt = sem_.functions.find("main");
        if (!testMode && mainIt == sem_.functions.end()) {
            unsupported(SourceLoc{}, "no main function found (add 'fn main() { ... }')");
        }
        // The Windows target resolves absolute addresses (movAbs) with
        // RIP-relative lea so the PE image needs no DIR64 relocations.
        if (windows) a_.setRipRelativeAbs(true);
        // Compile-time system hooks (SPEC §14.7): `#[panic_handler]` and the
        // `#[global_allocator]` factory plus its `Allocator` impl methods.
        // They are registered by sema; emit them and their labels even though
        // no H code calls them, and pass the labels to the runtime so
        // h_rt_panic and h_rt_alloc/h_rt_realloc dispatch to them statically.
        X64RuntimeHooks hooks;
        if (!windows) {
            if (FnDecl* ph = sem_.panic_handler) {
                hooks.panicHandler = ensureFunction(ph, {});
            }
            if (sem_.global_allocator_factory) {
                if (!sem_.global_allocator_impl) {
                    unsupported(sem_.global_allocator_factory->loc,
                                "internal error: global allocator has no Allocator impl");
                }
                ImplInfo* allocImpl = sem_.global_allocator_impl;
                auto allocIt = allocImpl->method_index.find("alloc");
                auto deallocIt = allocImpl->method_index.find("dealloc");
                if (allocIt == allocImpl->method_index.end() ||
                    deallocIt == allocImpl->method_index.end()) {
                    unsupported(sem_.global_allocator_factory->loc,
                                "internal error: global allocator impl is missing alloc/dealloc");
                }
                hooks.allocatorFactory = ensureFunction(sem_.global_allocator_factory, {});
                hooks.allocatorAlloc =
                    ensureMethod(allocImpl, static_cast<int>(allocIt->second), {});
                hooks.allocatorDealloc =
                    ensureMethod(allocImpl, static_cast<int>(deallocIt->second), {});
                hooks.customAllocator = true;
            }
        }
        emitX64Runtime(a_, rt_, target_, hooks);
        // Emit every non-generic top-level function eagerly (historical
        // behaviour, so unsupported constructs in unreachable functions are
        // still diagnosed). Generic functions and methods are emitted on
        // demand from ensureFunction/ensureMethod, once per concrete
        // type-argument set.  extern "C" declarations have no H body and are
        // only reached through evalCall -> emitExternCall.
        if (!testMode) {
            for (FnDecl* fn : sem_.top_functions) {
                if (fn->type_param_count != 0 || !fn->type_params.empty() ||
                    !fn->const_params.empty())
                    continue;
                if (fn->is_extern) continue;
                ensureFunction(fn, {});
            }
        }
        if (testMode) {
            for (TestDecl* t : sem_.tests) {
                std::string label = "h_test_" + std::to_string(t->index);
                pushWork([this, t, label]() { emitTestFunction(t, label); });
            }
            emitTestMain();
        } else {
            ensureFunction(mainIt->second, {});
        }
        // Drain all queued function/method/lambda work. Tasks may enqueue
        // further instantiations (generic calls inside generic bodies,
        // lambdas, ...) which are processed until the queue is empty.
        while (!work_.empty()) {
            std::function<void()> task = std::move(work_.front());
            work_.pop_front();
            task();
        }
        subst_.clear();
        emitPendingHelpers();
        if (windows && winGfx_) emitWinGfxRuntime();
        if (ffiMode_) emitFfiRuntime();
        emitX64Start(a_, target_, hooks);
        if (windows) {
            // Import table: exactly the KERNEL32/SHELL32 entry points used by
            // the Windows runtime (W0 write/exit/alloc + W1 args/stdin/env/
            // files/clocks/exec + W2 threads/TLS/SRW/condition variables +
            // W3 Winsock TCP/DNS/IPv6); FFI (W4) builds additionally import
            // the four KERNEL32 dynamic-loader entry points used by
            // h_rt_ffi_init (GetModuleHandleW, LoadLibraryW, GetProcAddress,
            // FreeLibrary); they are emitted only when the program declares
            // extern "C" functions, so non-FFI PE output/import tables are
            // unchanged; no CRT, TEB or GS access.
            std::vector<std::string> kernel32 = {
                "ExitProcess", "WriteFile", "GetStdHandle", "VirtualAlloc",
                "VirtualFree",
                "ReadFile", "CreateFileW", "CloseHandle", "GetFileAttributesW",
                "GetCommandLineW", "LocalFree", "WideCharToMultiByte",
                "MultiByteToWideChar", "GetEnvironmentVariableW",
                "GetSystemTimeAsFileTime", "QueryPerformanceCounter",
                "QueryPerformanceFrequency", "Sleep", "CreateProcessW",
                "CreatePipe", "SetHandleInformation", "DuplicateHandle",
                "GetCurrentProcess", "WaitForSingleObject", "GetExitCodeProcess",
                "CreateThread", "ExitThread", "TlsAlloc", "TlsSetValue",
                "TlsGetValue", "AcquireSRWLockExclusive",
                "ReleaseSRWLockExclusive", "WakeAllConditionVariable",
                "SleepConditionVariableSRW"};
            if (ffiMode_) {
                kernel32.push_back("GetModuleHandleW");
                kernel32.push_back("LoadLibraryW");
                kernel32.push_back("GetProcAddress");
                kernel32.push_back("FreeLibrary");
            }
            std::vector<pe64::ImportLibrary> imports = {
                {"KERNEL32.dll", kernel32},
                {"SHELL32.dll", {"CommandLineToArgvW"}},
                {"WS2_32.dll",
                 {"WSAStartup", "socket", "bind", "listen", "accept", "recv",
                  "send", "closesocket", "connect", "getaddrinfo",
                  "freeaddrinfo", "WSAGetLastError"}},
            };
            pe64::Options options;
            // Non-FFI builds keep h_entry as the PE entry; FFI builds enter
            // through h_win_ffi_entry, which resolves the DLL imports before
            // jumping to h_entry.
            auto img = a_.buildPe64(ffiMode_ ? "h_win_ffi_entry" : "h_entry", imports, options);
            return img.bytes;
        }
        if (ffiMode_) {
            // Compile-time DSO symbol validation: every imported symbol must be
            // defined (global/weak) in a located linked library or its
            // dependency closure (including libc/libm).  Skipped when a linked
            // library could not be located/parsed, so we never reject a
            // program that ld.so can still resolve via LD_LIBRARY_PATH.
            std::vector<std::string> symbols;
            symbols.reserve(ffiImports_.size());
            for (const FfiImport& imp : ffiImports_) symbols.push_back(imp.symbol);
            std::string missing, searched;
            if (!validateFfiSymbols(symbols, ffiLinkPlan_, missing, searched)) {
                SourceLoc loc{};
                std::string hname = missing;
                std::string linkName;
                for (FnDecl* fn : sem_.top_functions) {
                    if (fn->is_extern && fn->ffiSymbol() == missing) {
                        loc = fn->loc;
                        hname = fn->name;
                        linkName = fn->linkNameForDisplay();
                        break;
                    }
                }
                throw CompileError(loc, ffiExternDescription(hname, linkName) +
                                        " is not defined by the linked libraries (searched: " +
                                        searched + ")");
            }
            x64::Asm::DynamicElfOptions opts;
            opts.imports.reserve(ffiImports_.size());
            for (const FfiImport& imp : ffiImports_) {
                x64::Asm::DynamicImport di;
                di.symbol = imp.symbol;
                di.pltLabel = imp.pltLabel;
                opts.imports.push_back(std::move(di));
            }
            opts.needed = ffiNeeded_;
            opts.runpaths = ffiRunpaths_;
            auto img = a_.buildDynamicElf("h_ffi_entry", opts);
            return img.bytes;
        }
        auto img = a_.buildElf("_start");
        return img.bytes;
    }
};

// ---------------------------------------------------------------------------
// Public interface
// ---------------------------------------------------------------------------

X64Codegen::X64Codegen(Program& program, SemaResult& sema, NativeFfiOptions ffi)
    : impl_(std::make_unique<Impl>(program, sema, std::move(ffi))) {}

X64Codegen::~X64Codegen() = default;

std::vector<uint8_t> X64Codegen::generate(bool testMode, X64Target target) {
    return impl_->run(testMode, target);
}
