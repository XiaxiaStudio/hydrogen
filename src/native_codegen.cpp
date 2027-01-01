#include "native_codegen.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <sstream>

#include "native_rt_float.hpp"
#include "native_rt_map.hpp"
#include "native_rt_io.hpp"
#include "native_rt_json.hpp"
#include "native_rt_net.hpp"
#include "native_rt_math.hpp"
#include "native_rt_ffi.hpp"
#include "native_rt_thread.hpp"
#include "native_rt_str.hpp"
#include "native_runtime.hpp"

using namespace a64;

struct NativeCodegen::Runtime {
    NativeRuntime r;
};

namespace {

std::string mangleName(const std::string& name) {
    std::string out;
    for (char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') out += c;
        else out += '_';
    }
    return out;
}

// Guard against infinite type expansion from polymorphic recursion (e.g.
// `fn f<T>(x: T) { f([x]) }`): each instantiation wraps the type argument one
// level deeper. Real programs stay far below this bound.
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

std::string compoundBaseOp(const std::string& op) {
    return op.substr(0, op.size() - 1);
}

}  // namespace

// ---------------------------------------------------------------------------
// Atomic access width / instruction helpers (AArch64, LSE-free)
//
// Atomic cells are 8-byte bump-allocated handles (8-byte aligned), so the
// naturally aligned byte/halfword/word/doubleword accesses below are valid.
// The per-ordering instruction selection is shared by the constructor path
// (plain narrow store) and emitAtomicMethod:
//   Relaxed load/store     plain LDR*/STR* (zero-extending narrow loads)
//   Acquire load           LDAR/LDARB/LDARH
//   Release store          STLR/STLRB/STLRH
//   RMW load-exclusive     LDAXR* when acquire is requested, else LDXR*
//   RMW store-exclusive    STLXR* when release is requested, else STXR*
//   SeqCst                 DMB ISH before/after RMW, after load, after store
// ---------------------------------------------------------------------------
namespace {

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

void emitAtomicPlainLoad(Asm& a, int rt, int rn, int width) {
    if (width == 1) a.ldrb(rt, rn, 0);
    else if (width == 2) a.ldrh(rt, rn, 0);
    else if (width == 4) a.ldrW(rt, rn, 0);
    else a.ldr(rt, rn, 0);
}

void emitAtomicPlainStore(Asm& a, int rt, int rn, int width) {
    if (width == 1) a.strb(rt, rn, 0);
    else if (width == 2) a.strh(rt, rn, 0);
    else if (width == 4) a.strW(rt, rn, 0);
    else a.str(rt, rn, 0);
}

void emitAtomicAcquireLoad(Asm& a, int rt, int rn, int width) {
    if (width == 1) a.ldarb(rt, rn);
    else if (width == 2) a.ldarh(rt, rn);
    else if (width == 4) a.ldarW(rt, rn);
    else a.ldar(rt, rn);
}

void emitAtomicReleaseStore(Asm& a, int rt, int rn, int width) {
    if (width == 1) a.stlrb(rt, rn);
    else if (width == 2) a.stlrh(rt, rn);
    else if (width == 4) a.stlrW(rt, rn);
    else a.stlr(rt, rn);
}

void emitAtomicLoadExclusive(Asm& a, int rt, int rn, int width, bool acquire) {
    if (width == 1) {
        if (acquire) a.ldaxrb(rt, rn);
        else a.ldxrb(rt, rn);
    } else if (width == 2) {
        if (acquire) a.ldaxrh(rt, rn);
        else a.ldxrh(rt, rn);
    } else if (width == 4) {
        if (acquire) a.ldaxrW(rt, rn);
        else a.ldxrW(rt, rn);
    } else {
        if (acquire) a.ldaxr(rt, rn);
        else a.ldxr(rt, rn);
    }
}

void emitAtomicStoreExclusive(Asm& a, int rs, int rt, int rn, int width, bool release) {
    if (width == 1) {
        if (release) a.stlxrb(rs, rt, rn);
        else a.stxrb(rs, rt, rn);
    } else if (width == 2) {
        if (release) a.stlxrh(rs, rt, rn);
        else a.stxrh(rs, rt, rn);
    } else if (width == 4) {
        if (release) a.stlxrW(rs, rt, rn);
        else a.stxrW(rs, rt, rn);
    } else {
        if (release) a.stlxr(rs, rt, rn);
        else a.stxr(rs, rt, rn);
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Construction and diagnostics
// ---------------------------------------------------------------------------

NativeCodegen::NativeCodegen(Program& program, SemaResult& sema, NativeFfiOptions ffi)
    : prog_(program), sem_(sema), rt_(std::make_unique<Runtime>()), ffi_(std::move(ffi)) {}

NativeCodegen::~NativeCodegen() = default;

void NativeCodegen::unsupported(const SourceLoc& loc, const std::string& msg) const {
    throw NativeUnsupported(loc, msg);
}

std::string NativeCodegen::newLabel(const std::string& prefix) {
    return asm_.newLabel(prefix);
}

// ---------------------------------------------------------------------------
// Types and instantiation
// ---------------------------------------------------------------------------

TypePtr NativeCodegen::concrete(const TypePtr& t) const {
    if (!t) return nullptr;
    TypePtr out = (subst_.empty() && const_subst_.empty())
                      ? pruneType(t)
                      : pruneType(substituteType(t, subst_,
                                                  const_subst_.empty() ? nullptr : &const_subst_));
    // Monomorphized signatures may expose associated type projections on a
    // now-concrete base (`T::Item` with T = Wrap); normalize through the
    // trait impl table before any layout/mangling decision.
    return normalizeProjectionType(out, sem_);
}

bool NativeCodegen::isFloatT(const TypePtr& t) const {
    TypePtr c = concrete(t);
    return c && c->kind == TypeKind::Float;
}

bool NativeCodegen::isBoolElem(const TypePtr& elemType) const {
    TypePtr c = concrete(elemType);
    return c && c->kind == TypeKind::Bool;
}

bool NativeCodegen::needsClone(const TypePtr& tIn) const {
    TypePtr t = concrete(tIn);
    if (!t) return false;
    switch (t->kind) {
        case TypeKind::Array:
        case TypeKind::Struct:
        case TypeKind::Enum:
        case TypeKind::Map:
        case TypeKind::Set:
        case TypeKind::Box:
        case TypeKind::Dyn:
        case TypeKind::Iterator:
            return true;
        default:
            return false;
    }
}

// Trait-object payload capabilities. Mirrors Sema::isPrintableType /
// Sema::isEqualityComparable for the concrete payload type after substitution.
// Unlike Sema's top-level check (which only accepts aggregate payloads), this
// inspects aggregate fields so that a payload whose string helper could not
// be emitted (e.g. a struct holding a Channel) is reported as unprintable via
// the vtable (<unprintable>) instead of failing code generation.
bool NativeCodegen::isDynPrintable(const TypePtr& tIn) const {
    // Recursive types through Box<T> (e.g. a linked-list struct that
    // implements a trait) make this traversal cyclic; re-entry is treated as
    // printable (the cycle closes through Box) and a depth bound guards
    // polymorphic recursion.
    std::unordered_set<std::string> active;
    std::function<bool(const TypePtr&, int)> check = [&](const TypePtr& tRaw, int d) -> bool {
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
            // Function values render as <unprintable> inside aggregates; a
            // top-level function cannot implement a trait anyway.
            case TypeKind::Function:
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
                std::string key = typeToString(t);
                if (active.count(key)) return true;
                active.insert(key);
                bool ok = true;
                for (auto& ft : structFieldTypes(t)) {
                    if (!check(ft, d + 1)) { ok = false; break; }
                }
                active.erase(key);
                return ok;
            }
            case TypeKind::Enum: {
                if (!t->edef) return false;
                std::string key = typeToString(t);
                if (active.count(key)) return true;
                active.insert(key);
                bool ok = true;
                for (size_t v = 0; v < t->edef->variants.size() && ok; ++v) {
                    for (auto& pt : variantPayloadTypes(t, static_cast<int>(v))) {
                        if (!check(pt, d + 1)) { ok = false; break; }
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

bool NativeCodegen::isDynComparable(const TypePtr& tIn, int depth) const {
    std::unordered_set<std::string> active;
    std::function<bool(const TypePtr&, int)> check = [&](const TypePtr& tRaw, int d) -> bool {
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
                std::string key = typeToString(t);
                if (active.count(key)) return true;
                active.insert(key);
                bool ok = true;
                for (auto& ft : structFieldTypes(t)) {
                    if (!check(ft, d + 1)) { ok = false; break; }
                }
                active.erase(key);
                return ok;
            }
            case TypeKind::Enum: {
                if (!t->edef) return false;
                std::string key = typeToString(t);
                if (active.count(key)) return true;
                active.insert(key);
                bool ok = true;
                for (size_t v = 0; v < t->edef->variants.size() && ok; ++v) {
                    for (auto& pt : variantPayloadTypes(t, static_cast<int>(v))) {
                        if (!check(pt, d + 1)) { ok = false; break; }
                    }
                }
                active.erase(key);
                return ok;
            }
            default:
                return false;
        }
    };
    return check(tIn, depth);
}

uint64_t NativeCodegen::dynTypeIdFor(const TypePtr& t) {
    std::string key = mangleType(t);
    auto it = dynTypeIds_.find(key);
    if (it != dynTypeIds_.end()) return it->second;
    uint64_t id = nextDynTypeId_++;
    dynTypeIds_[key] = id;
    return id;
}

void NativeCodegen::requireConcrete(const TypePtr& tIn, const SourceLoc& loc,
                                    const std::string& what) const {
    TypePtr t = concrete(tIn);
    if (!t) return;
    if (t->kind == TypeKind::Projection) {
        unsupported(loc, what + ": unresolved associated type projection '" +
                             typeToString(t) + "'");
    }
    if (t->kind == TypeKind::TypeParam || t->kind == TypeKind::TypeVar) {
        unsupported(loc, what + ": unresolved type parameter '" + typeToString(t) + "'");
    }
    if (t->kind == TypeKind::Array && !t->args.empty()) {
        requireConcrete(t->args[0], loc, what);
    } else if (t->kind == TypeKind::Box && !t->args.empty()) {
        requireConcrete(t->args[0], loc, what);
    } else if (t->kind == TypeKind::Channel && !t->args.empty()) {
        requireConcrete(t->args[0], loc, what);
    } else if (t->kind == TypeKind::Iterator && !t->args.empty()) {
        requireConcrete(t->args[0], loc, what);
    } else if ((t->kind == TypeKind::Mutex || t->kind == TypeKind::MutexGuard ||
                t->kind == TypeKind::RwLock || t->kind == TypeKind::RwReadGuard ||
                t->kind == TypeKind::RwWriteGuard) && !t->args.empty()) {
        requireConcrete(t->args[0], loc, what);
    } else if (t->kind == TypeKind::Pointer && !t->args.empty()) {
        requireConcrete(t->args[0], loc, what);
    } else if (t->kind == TypeKind::Map && t->args.size() == 2) {
        requireConcrete(t->args[0], loc, what);
        requireConcrete(t->args[1], loc, what);
    } else if (t->kind == TypeKind::Set && !t->args.empty()) {
        requireConcrete(t->args[0], loc, what);
    } else if (t->kind == TypeKind::Struct || t->kind == TypeKind::Enum) {
        for (auto& a : t->args) requireConcrete(a, loc, what);
    }
}

std::string NativeCodegen::mangleType(const TypePtr& tIn) const {
    TypePtr t = concrete(tIn);
    if (!t) return "z";
    switch (t->kind) {
        case TypeKind::Int: return "i";
        case TypeKind::Float: return "f";
        case TypeKind::Bool: return "b";
        case TypeKind::String: return "s";
        case TypeKind::Unit: return "u";
        case TypeKind::Never: return "n";
        case TypeKind::Range: return "r";
        case TypeKind::Json: return "j";
        case TypeKind::Array:
            return "A" + (t->args.empty() ? std::string("z") : mangleType(t->args[0])) + "Z";
        case TypeKind::Box:
            return "B" + (t->args.empty() ? std::string("z") : mangleType(t->args[0])) + "Z";
        case TypeKind::Map:
            return "M" + (t->args.size() == 2 ? mangleType(t->args[0]) + mangleType(t->args[1])
                                              : std::string("z")) + "Z";
        case TypeKind::Set:
            return "T" + (t->args.empty() ? std::string("z") : mangleType(t->args[0])) + "Z";
        case TypeKind::Struct: {
            StructDecl* sd = t->sdef;
            std::string s = "S" + std::to_string(sd ? sd->name.size() : 0) + "_" +
                            (sd ? sd->name : std::string("?"));
            for (auto& a : t->args) s += mangleType(a);
            for (auto& c : t->const_args) s += "C" + constValToString(c) + "Z";
            return s + "Z";
        }
        case TypeKind::Enum: {
            EnumDecl* ed = t->edef;
            std::string s = "E" + std::to_string(ed ? ed->name.size() : 0) + "_" +
                            (ed ? ed->name : std::string("?"));
            for (auto& a : t->args) s += mangleType(a);
            return s + "Z";
        }
        case TypeKind::Function: {
            std::string s = "F" + std::to_string(t->args.size()) + "_";
            for (auto& a : t->args) s += mangleType(a);
            s += "R" + mangleType(t->ret);
            return s + "Z";
        }
        case TypeKind::Channel:
            return "C" + (t->args.empty() ? std::string("z") : mangleType(t->args[0])) + "Z";
        case TypeKind::Iterator:
            return "I" + (t->args.empty() ? std::string("z") : mangleType(t->args[0])) + "Z";
        case TypeKind::Mutex:
            return "K" + (t->args.empty() ? std::string("z") : mangleType(t->args[0])) + "Z";
        case TypeKind::MutexGuard:
            return "G" + (t->args.empty() ? std::string("z") : mangleType(t->args[0])) + "Z";
        case TypeKind::RwLock:
            return "W" + (t->args.empty() ? std::string("z") : mangleType(t->args[0])) + "Z";
        case TypeKind::RwReadGuard:
            return "R" + (t->args.empty() ? std::string("z") : mangleType(t->args[0])) + "Z";
        case TypeKind::RwWriteGuard:
            return "Y" + (t->args.empty() ? std::string("z") : mangleType(t->args[0])) + "Z";
        case TypeKind::Condvar: return "V";
        case TypeKind::Once: return "O";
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
        case TypeKind::Dyn: {
            TraitDecl* tr = t->tdef;
            return "D" + std::to_string(tr ? tr->name.size() : 0) + "_" +
                   (tr ? tr->name : std::string("?")) + "Z";
        }
        case TypeKind::JoinHandle: return "H";
        case TypeKind::Pointer:
            return std::string("P") + (t->isMut ? "m" : "c") +
                   (t->args.empty() ? std::string("z") : mangleType(t->args[0])) + "Z";
        case TypeKind::Projection:
            unsupported(SourceLoc{}, "native backend: unresolved associated type projection '" +
                                         typeToString(t) + "' in type mangling");
        case TypeKind::TypeParam:
        case TypeKind::TypeVar:
            unsupported(SourceLoc{}, "native backend: unresolved type parameter '" +
                                         typeToString(t) + "' in type mangling");
    }
    return "z";
}

std::vector<TypePtr> NativeCodegen::structFieldTypes(const TypePtr& structT) const {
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

std::vector<TypePtr> NativeCodegen::variantPayloadTypes(const TypePtr& enumT,
                                                        int variantIdx) const {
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

int NativeCodegen::enumSlots(const TypePtr& enumT) const {
    TypePtr t = concrete(enumT);
    if (!t || t->kind != TypeKind::Enum || !t->edef) return 0;
    int n = 0;
    for (size_t i = 0; i < t->edef->variants.size(); ++i) {
        n = std::max(n, static_cast<int>(t->edef->variants[i].resolved_types.size()));
    }
    return n;
}

ImplInfo* NativeCodegen::resolveTraitImpl(const TypePtr& recvTypeIn,
                                          const std::string& traitName,
                                          const std::string& methodName,
                                          std::vector<TypePtr>& implArgs,
                                          const std::vector<TypePtr>& traitArgs) const {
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
                if (pat->index < 0 || pat->index >= static_cast<int>(binds.size())) return false;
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
                case TypeKind::Map:
                case TypeKind::Function: {
                    if (pat->args.size() != con->args.size()) return false;
                    for (size_t i = 0; i < pat->args.size(); ++i) {
                        if (!match(pat->args[i], con->args[i])) return false;
                    }
                    if (pat->kind == TypeKind::Function && !match(pat->ret, con->ret)) return false;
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
        // Generic trait arguments: the impl's declared trait arguments must
        // match the requested instantiation (`T: Convert<Int>` /
        // `Convert::<Int>` call site).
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
            if (!b) { ok = false; break; }
        }
        if (!ok) continue;
        implArgs = binds;
        return impl;
    }
    return nullptr;
}

ImplInfo* NativeCodegen::resolveTraitImplType(const TypePtr& recvTypeIn,
                                              const std::string& traitName,
                                              std::vector<TypePtr>& implArgs) const {
    return resolveTraitImpl(recvTypeIn, traitName, std::string(), implArgs);
}

void NativeCodegen::pushWork(std::function<void()> fn) {
    if (scheduledWork_ >= kMaxScheduledWork) {
        throw NativeUnsupported(SourceLoc{},
            "too many generic/helper instantiations (limit " + std::to_string(kMaxScheduledWork) +
            "); recursive polymorphic recursion or excessive generic expansion is not supported");
    }
    ++scheduledWork_;
    work_.push_back(std::move(fn));
}

// ---- Debug information helpers (metadata only; never emit code) -----------

void NativeCodegen::markLoc(const SourceLoc& loc) {
    if (!debugInfo_ || loc.file.empty() || loc.line <= 0) return;
    asm_.markLine(loc.file, loc.line, loc.col);
}

void NativeCodegen::recordDebugFunction(const std::string& name, const std::string& label,
                                        size_t start, const SourceLoc& loc) {
    if (!debugInfo_) return;
    size_t end = asm_.code.size() * 4;
    if (end <= start) return;
    asm_.recordDebugFunction(name, label, start, end - start, loc.file, loc.line, loc.col);
}

void NativeCodegen::checkInstantiationType(const TypePtr& t, const SourceLoc& loc, const char* what) {
    if (typeTooDeep(t)) {
        unsupported(loc, std::string(what) +
                             " type is nested too deeply (limit " +
                             std::to_string(kMaxInstantiationTypeDepth) +
                             "); recursive polymorphic recursion is not supported");
    }
}

std::string NativeCodegen::ensureFunction(FnDecl* fn, const std::vector<TypePtr>& typeArgsIn,
                                           const std::vector<long long>& constArgsIn) {
    if (fn->is_extern) {
        // Direct calls are intercepted by evalCall -> emitExternCall. Reaching
        // here means the extern function was used as a first-class value; that
        // is not supported natively yet (auto mode falls back to C++).
        unsupported(fn->loc, "extern \"C\" function '" + fn->name +
                                 "' cannot be used as a value by the native backend yet");
    }
    std::vector<TypePtr> typeArgs;
    for (auto& a : typeArgsIn) {
        TypePtr c = concrete(a);
        requireConcrete(c, fn->loc, "type argument of '" + fn->name + "'");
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
    for (auto& a : typeArgs) checkInstantiationType(a, fn->loc, "generic function instantiation");
    std::string key = "fn:" + fn->name + "|";
    for (auto& a : typeArgs) key += mangleType(a) + ",";
    for (long long v : constArgs) key += "c" + std::to_string(v) + ",";
    auto it = fnLabels_.find(key);
    if (it != fnLabels_.end()) return it->second;
    bool isMain = fn->name == "main" && typeArgs.empty() && constArgs.empty();
    std::string label;
    if (isMain) label = "h_main";
    else {
        label = "h_fn_" + mangleName(fn->name);
        for (auto& a : typeArgs) label += "__" + mangleType(a);
        for (long long v : constArgs) label += "__c" + std::to_string(v);
    }
    fnLabels_[key] = label;
    pushWork([this, fn, typeArgs, constArgs, label, isMain]() {
        emitFunction(fn, typeArgs, constArgs, label, isMain);
    });
    return label;
}

std::string NativeCodegen::ensureMethod(ImplInfo* impl, int methodIdx,
                                        const std::vector<TypePtr>& typeArgsIn,
                                        const std::vector<long long>& constArgsIn) {
    if (!impl || methodIdx < 0 || methodIdx >= static_cast<int>(impl->methods.size())) {
        unsupported(SourceLoc{}, "internal error: invalid method instantiation");
    }
    MethodInfo& m = impl->methods[methodIdx];
    std::vector<TypePtr> typeArgs;
    for (auto& a : typeArgsIn) {
        TypePtr c = concrete(a);
        requireConcrete(c, m.decl->loc, "type argument of method '" + m.name + "'");
        typeArgs.push_back(c);
    }
    int expected = impl->type_param_count + static_cast<int>(m.method_type_params.size());
    if (static_cast<int>(typeArgs.size()) != expected) {
        unsupported(m.decl->loc, "cannot instantiate method '" + m.name + "' with " +
                                     std::to_string(typeArgs.size()) + " type argument(s)");
    }
    if (impl->const_param_count != static_cast<int>(constArgsIn.size())) {
        unsupported(m.decl->loc, "cannot instantiate method '" + m.name + "' with " +
                                     std::to_string(constArgsIn.size()) + " const argument(s)");
    }
    std::vector<long long> constArgs;
    for (long long v : constArgsIn) {
        if (v < 0) {
            unsupported(m.decl->loc, "negative const argument for method '" + m.name + "'");
        }
        constArgs.push_back(v);
    }
    for (auto& a : typeArgs) checkInstantiationType(a, m.decl->loc, "generic method instantiation");
    std::string key = "m:" + std::to_string(impl->index) + ":" + std::to_string(methodIdx) + "|";
    for (auto& a : typeArgs) key += mangleType(a) + ",";
    for (long long v : constArgs) key += "c" + std::to_string(v) + ",";
    auto it = methodLabels_.find(key);
    if (it != methodLabels_.end()) return it->second;
    std::string label = "h_m_" + std::to_string(impl->index) + "_" + mangleName(m.name);
    for (auto& a : typeArgs) label += "__" + mangleType(a);
    for (long long v : constArgs) label += "__c" + std::to_string(v);
    methodLabels_[key] = label;
    pushWork([this, impl, methodIdx, typeArgs, constArgs, label]() {
        emitMethod(impl, methodIdx, typeArgs, constArgs, label);
    });
    return label;
}

std::string NativeCodegen::ensureConst(ConstDecl* c) {
    auto it = constLabels_.find(c->name);
    if (it != constLabels_.end()) return it->second;
    std::string label = "h_const_" + mangleName(c->name);
    constLabels_[c->name] = label;
    pushWork([this, c, label]() { emitConstFn(c, label); });
    return label;
}

std::string NativeCodegen::ensureCloneHelper(const TypePtr& tIn) {
    TypePtr t = concrete(tIn);
    if (!t) return "";
    checkInstantiationType(t, SourceLoc{}, "ensureCloneHelper");
    if (!needsClone(t)) return "";
    if (t->kind == TypeKind::Dyn) ensureDynHelpers();
    std::string key = "clone:" + mangleType(t);
    auto it = helperLabels_.find(key);
    if (it != helperLabels_.end()) return it->second;
    std::string label = "h_clone_" + mangleType(t);
    helperLabels_[key] = label;
    pushWork([this, t, label]() { emitCloneHelper(t, label); });
    return label;
}

std::string NativeCodegen::iterSpecKey(const IterSpec& spec) const {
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
    auto m = [&](const TypePtr& t) { return t ? mangleType(t) : std::string("z"); };
    return tag + "_" + m(spec.elem) + "_" + m(spec.inner) + "_" + m(spec.second);
}

std::string NativeCodegen::ensureIterHelper(const IterSpec& spec, bool clone) {
    std::string key = std::string(clone ? "itc:" : "itn:") + iterSpecKey(spec);
    auto it = helperLabels_.find(key);
    if (it != helperLabels_.end()) return it->second;
    std::string label = std::string(clone ? "h_itc_" : "h_itn_") + iterSpecKey(spec);
    helperLabels_[key] = label;
    if (clone) pushWork([this, spec, label]() { emitIterClone(spec, label); });
    else pushWork([this, spec, label]() { emitIterNext(spec, label); });
    return label;
}

std::pair<std::string, std::string> NativeCodegen::ensureIterHelpers(const IterSpec& spec) {
    if (spec.elem) checkInstantiationType(spec.elem, SourceLoc{}, "iterator element");
    if (spec.inner) checkInstantiationType(spec.inner, SourceLoc{}, "iterator element");
    if (spec.second) checkInstantiationType(spec.second, SourceLoc{}, "iterator element");
    return {ensureIterHelper(spec, false), ensureIterHelper(spec, true)};
}

std::string NativeCodegen::ensureEqHelper(const TypePtr& tIn) {
    TypePtr t = concrete(tIn);
    if (!t) return "";
    checkInstantiationType(t, SourceLoc{}, "ensureEqHelper");
    if (t->kind == TypeKind::Atomic || t->kind == TypeKind::Ordering) {
        unsupported(SourceLoc{},
                    "equality for type '" + typeToString(t) + "' is not supported");
    }
    if (t->kind == TypeKind::Dyn) ensureDynHelpers();
    std::string key = "eq:" + mangleType(t);
    auto it = helperLabels_.find(key);
    if (it != helperLabels_.end()) return it->second;
    std::string label = "h_eq_" + mangleType(t);
    helperLabels_[key] = label;
    pushWork([this, t, label]() { emitEqHelper(t, label); });
    return label;
}

std::string NativeCodegen::ensureStrHelper(const TypePtr& tIn) {
    TypePtr t = concrete(tIn);
    if (!t) return "";
    checkInstantiationType(t, SourceLoc{}, "ensureStrHelper");
    if (t->kind == TypeKind::Never) return "";
    if (t->kind == TypeKind::Atomic || t->kind == TypeKind::Ordering) {
        unsupported(SourceLoc{},
                    "cannot format a value of type '" + typeToString(t) + "'");
    }
    if (t->kind == TypeKind::Dyn) ensureDynHelpers();
    std::string key = "str:" + mangleType(t);
    auto it = helperLabels_.find(key);
    if (it != helperLabels_.end()) return it->second;
    std::string label = "h_str_" + mangleType(t);
    helperLabels_[key] = label;
    pushWork([this, t, label]() { emitStrHelper(t, label); });
    return label;
}

std::string NativeCodegen::ensureCmpHelper(const TypePtr& tIn) {
    TypePtr t = concrete(tIn);
    if (!t) return "";
    checkInstantiationType(t, SourceLoc{}, "ensureCmpHelper");
    std::string key = "cmp:" + mangleType(t);
    auto it = helperLabels_.find(key);
    if (it != helperLabels_.end()) return it->second;
    std::string label = "h_cmp_" + mangleType(t);
    helperLabels_[key] = label;
    pushWork([this, t, label]() { emitCmpHelper(t, label); });
    return label;
}

std::string NativeCodegen::strOfTypeLabel(const TypePtr& t) {
    std::string l = ensureStrHelper(t);
    if (l.empty()) unsupported(SourceLoc{}, "cannot format a value of type '" +
                                               typeToString(concrete(t)) + "'");
    return l;
}

std::string NativeCodegen::ensureCopyBlockHelper() {
    if (!copyBlockHelperScheduled_) {
        copyBlockHelperScheduled_ = true;
        pushWork([this]() { emitCopyBlockHelper(); });
    }
    return "h_copy_block";
}

void NativeCodegen::ensureMain() {
    auto it = sem_.functions.find("main");
    if (it == sem_.functions.end()) {
        unsupported(SourceLoc{}, "no main function found (add 'fn main() { ... }')");
    }
    ensureFunction(it->second, {});
}

// ---------------------------------------------------------------------------
// Frame, locals, and small machine-code utilities
// ---------------------------------------------------------------------------

int NativeCodegen::allocSlot() { return ++slots_; }

void NativeCodegen::pushScope() { scopes_.emplace_back(); }
void NativeCodegen::popScope() {
    if (!scopes_.empty()) scopes_.pop_back();
}

bool NativeCodegen::isScalarLocalType(const TypePtr& t) const {
    TypePtr c = concrete(t);
    if (!c) return false;
    switch (c->kind) {
        case TypeKind::Int:
        case TypeKind::Bool:
        case TypeKind::Float:
        case TypeKind::String:
        case TypeKind::Pointer:
            return true;
        default:
            return false;
    }
}

bool NativeCodegen::isPointerLocalType(const TypePtr& t) const {
    TypePtr c = concrete(t);
    if (!c) return false;
    return c->kind == TypeKind::Array || c->kind == TypeKind::Map ||
           c->kind == TypeKind::Set;
}

// Visit every block that appears inside an expression (if/else arms, block
// expressions, match arm bodies, nested sub-expressions).  Locals declared in
// those blocks are still promoted to registers by declareLocal, so the
// register-plan counters must see them; missing them under-counted the plan
// and caused later locals (e.g. a range `for` iterator) to silently stay in
// memory instead of a register.  Lambda bodies are skipped: they are emitted
// as separate functions with their own register plan.
template <typename Fn>
void walkExprBlocks(const ExprPtr& e, const Fn& visitBlock) {
    if (!e) return;
    switch (e->kind) {
        case Expr::Kind::Block:
            if (e->block) {
                visitBlock(e->block);
                walkExprBlocks(e->block->tail, visitBlock);
            }
            break;
        case Expr::Kind::If:
            walkExprBlocks(e->a, visitBlock);
            if (e->block) visitBlock(e->block);
            walkExprBlocks(e->c, visitBlock);
            break;
        case Expr::Kind::Match:
            walkExprBlocks(e->a, visitBlock);
            for (auto& arm : e->arms) walkExprBlocks(arm.body, visitBlock);
            break;
        case Expr::Kind::Lambda:
            break;  // separate function, separate plan
        case Expr::Kind::Call:
        case Expr::Kind::MethodCall:
        case Expr::Kind::Unary:
        case Expr::Kind::Cast:
        case Expr::Kind::Binary:
        case Expr::Kind::Assign:
        case Expr::Kind::Index:
        case Expr::Kind::Field:
        case Expr::Kind::Try:
        case Expr::Kind::Range:
            walkExprBlocks(e->a, visitBlock);
            walkExprBlocks(e->b, visitBlock);
            for (auto& a : e->args) walkExprBlocks(a, visitBlock);
            break;
        case Expr::Kind::ArrayLit:
            for (auto& a : e->args) walkExprBlocks(a, visitBlock);
            break;
        case Expr::Kind::MapLit:
            for (auto& kv : e->pairs) {
                walkExprBlocks(kv.first, visitBlock);
                walkExprBlocks(kv.second, visitBlock);
            }
            break;
        case Expr::Kind::SetLit:
            for (auto& a : e->args) walkExprBlocks(a, visitBlock);
            break;
        case Expr::Kind::StructInit:
            for (auto& f : e->fields) walkExprBlocks(f.second, visitBlock);
            break;
        default:
            break;
    }
}

// True when an expression tree mentions `addr_of(x)` / `addr_of_mut(x)`.
// Functions that take addresses of locals cannot keep those locals in
// callee-saved registers (the address must be a real stack slot), so the
// register-promotion plan is disabled for the whole function.
static bool exprUsesAddrOf(const ExprPtr& e);
static bool blockUsesAddrOf(const BlockPtr& b) {
    if (!b) return false;
    for (auto& s : b->stmts) {
        if (!s) continue;
        if (exprUsesAddrOf(s->expr) || exprUsesAddrOf(s->target) ||
            exprUsesAddrOf(s->value) || exprUsesAddrOf(s->iter_expr) ||
            blockUsesAddrOf(s->block)) {
            return true;
        }
    }
    return exprUsesAddrOf(b->tail);
}
static bool exprUsesAddrOf(const ExprPtr& e) {
    if (!e) return false;
    if (e->kind == Expr::Kind::Call && e->a && e->a->kind == Expr::Kind::Ident &&
        (e->a->str_value == "addr_of" || e->a->str_value == "addr_of_mut")) {
        return true;
    }
    if (exprUsesAddrOf(e->a) || exprUsesAddrOf(e->b) || exprUsesAddrOf(e->c)) return true;
    for (auto& a : e->args) {
        if (exprUsesAddrOf(a)) return true;
    }
    for (auto& kv : e->pairs) {
        if (exprUsesAddrOf(kv.first) || exprUsesAddrOf(kv.second)) return true;
    }
    for (auto& f : e->fields) {
        if (exprUsesAddrOf(f.second)) return true;
    }
    for (auto& arm : e->arms) {
        if (exprUsesAddrOf(arm.guard) || exprUsesAddrOf(arm.body)) return true;
    }
    if (blockUsesAddrOf(e->block)) return true;
    return exprUsesAddrOf(e->lambda_body);
}

int NativeCodegen::countPointerLocals(const BlockPtr& b) const {
    if (!b) return 0;
    int n = 0;
    for (auto& s : b->stmts) {
        if (!s) continue;
        switch (s->kind) {
            case Stmt::Kind::Let:
            case Stmt::Kind::Var:
                if (isPointerLocalType(s->resolved_type)) ++n;
                break;
            case Stmt::Kind::While:
            case Stmt::Kind::Loop:
            case Stmt::Kind::Block:
                n += countPointerLocals(s->block);
                break;
            case Stmt::Kind::For: {
                if (isPointerLocalType(s->iter_type)) ++n;
                n += countPointerLocals(s->block);
                break;
            }
            case Stmt::Kind::Expr:
                walkExprBlocks(s->expr, [&](const BlockPtr& blk) { n += countPointerLocals(blk); });
                break;
            default:
                break;
        }
    }
    return n;
}

int NativeCodegen::countScalarLocals(const BlockPtr& b) const {
    if (!b) return 0;
    int n = 0;
    for (auto& s : b->stmts) {
        if (!s) continue;
        switch (s->kind) {
            case Stmt::Kind::Let:
            case Stmt::Kind::Var:
                if (isScalarLocalType(s->resolved_type)) ++n;
                break;
            case Stmt::Kind::While:
            case Stmt::Kind::Loop:
            case Stmt::Kind::Block:
                n += countScalarLocals(s->block);
                break;
            case Stmt::Kind::For: {
                TypePtr it = concrete(s->iter_expr ? s->iter_expr->type : nullptr);
                bool scalar = false;
                if (it && (it->kind == TypeKind::Range || it->kind == TypeKind::String)) {
                    scalar = true;
                } else if (isScalarLocalType(s->iter_type)) {
                    scalar = true;
                }
                if (scalar) ++n;
                n += countScalarLocals(s->block);
                break;
            }
            case Stmt::Kind::Expr:
                walkExprBlocks(s->expr, [&](const BlockPtr& blk) { n += countScalarLocals(blk); });
                break;
            default:
                break;
        }
    }
    return n;
}

void NativeCodegen::declareLocal(const std::string& name, int slot, const TypePtr& type,
                                 bool allowPromote) {
    if (scopes_.empty()) pushScope();
    VarLoc v;
    v.slot = slot;
    v.isEnv = false;
    v.type = concrete(type);
    bool numeric = allowPromote && promoteEnabled_ && isScalarLocalType(v.type);
    bool pointer = allowPromote && promoteEnabled_ && isPointerLocalType(v.type) &&
                   ptrPromoteBudget_ > 0;
    if ((numeric || pointer) && !slotReg_.count(slot) && !regPool_.empty()) {
        int r = regPool_.front();
        regPool_.erase(regPool_.begin());
        slotReg_[slot] = r;
        if (pointer && !numeric) --ptrPromoteBudget_;
    }
    scopes_.back()[name] = v;
}

void NativeCodegen::declareEnv(const std::string& name, int envIndex, const TypePtr& type) {
    if (scopes_.empty()) pushScope();
    VarLoc v;
    v.slot = -1;
    v.isEnv = true;
    v.envIndex = envIndex;
    v.type = concrete(type);
    scopes_.back()[name] = v;
}

const NativeCodegen::VarLoc* NativeCodegen::lookupVar(const std::string& name) const {
    for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
        auto f = it->find(name);
        if (f != it->end()) return &f->second;
    }
    return nullptr;
}

void NativeCodegen::loadCallerStackArgBits(int dstReg, size_t paramIndex, size_t paramCount) {
    // The caller stages all n arguments in 16-byte slots in declaration order
    // (left-to-right evaluation, SP decremented per argument), so argument i
    // is at [entry SP + 16*(n-1-i)]. The callee's frame pointer is entry
    // SP - 16 (stp x29, x30, [sp, #-16]!), hence the +16 below.
    uint32_t off = static_cast<uint32_t>(16 + 16 * (paramCount - 1 - paramIndex));
    if (off <= 32760) {
        asm_.ldr(dstReg, X29, off);
    } else {
        int scratch = (dstReg == X16) ? X17 : X16;
        asm_.movImm(scratch, off);
        asm_.add(scratch, X29, scratch);
        asm_.ldr(dstReg, scratch, 0);
    }
}

void NativeCodegen::storeParamFromCall(const TypePtr& pt, int slot, size_t paramIndex,
                                       size_t paramCount, int& xi, int& di) {
    if (isFloatT(pt)) {
        if (di < 8) {
            asm_.fmovXD(X16, D0 + di);
            stLocal(X16, slot);
        } else {
            loadCallerStackArgBits(X16, paramIndex, paramCount);
            stLocal(X16, slot);
        }
        ++di;
    } else {
        if (xi < 8) {
            stLocal(X0 + xi, slot);
        } else {
            loadCallerStackArgBits(X16, paramIndex, paramCount);
            stLocal(X16, slot);
        }
        ++xi;
    }
}

void NativeCodegen::stLocal(int reg, int slot) {
    auto it = slotReg_.find(slot);
    if (it != slotReg_.end()) {
        if (it->second != reg) asm_.mov(it->second, reg);
        return;
    }
    int off = slot * 8;
    if (off <= 256) {
        asm_.stur(reg, X29, -off);
    } else {
        int tmp = (reg == X16) ? X17 : X16;
        asm_.subi(tmp, X29, static_cast<uint32_t>(off));
        asm_.str(reg, tmp, 0);
    }
}

void NativeCodegen::ldLocal(int reg, int slot) {
    auto it = slotReg_.find(slot);
    if (it != slotReg_.end()) {
        if (it->second != reg) asm_.mov(reg, it->second);
        return;
    }
    int off = slot * 8;
    if (off <= 256) {
        asm_.ldur(reg, X29, -off);
    } else {
        // Compute the address in the destination register itself. The old
        // code used X16 as an address scratch, which silently clobbered a
        // live value held in X16 by callers (e.g. the LHS of a fast integer
        // arithmetic op/comparison when both operands were stack locals
        // beyond the 256-byte LDUR range).
        asm_.subi(reg, X29, static_cast<uint32_t>(off));
        asm_.ldr(reg, reg, 0);
    }
}

void NativeCodegen::emitFrameAddr(int dstReg, int slot) {
    int off = slot * 8;
    if (off == 0) {
        asm_.addi(dstReg, X29, 0);
    } else {
        asm_.subi(dstReg, X29, static_cast<uint32_t>(off));
    }
}

void NativeCodegen::loadSlotBits(int slot, const TypePtr& t, int reg) {
    (void)t;
    ldLocal(reg, slot);
}

void NativeCodegen::loadSlotToResult(int slot, const TypePtr& t) {
    if (isFloatT(t)) {
        ldLocal(X16, slot);
        asm_.fmovDX(D0, X16);
    } else {
        ldLocal(X0, slot);
    }
}

void NativeCodegen::storeResultToSlot(int slot, const TypePtr& t) {
    if (isFloatT(t)) {
        asm_.fmovXD(X16, D0);
        stLocal(X16, slot);
    } else {
        stLocal(X0, slot);
    }
}

void NativeCodegen::pushX(int reg) {
    asm_.subi(SP, SP, 16);
    asm_.str(reg, SP, 0);
}

void NativeCodegen::popX(int reg) {
    asm_.ldr(reg, SP, 0);
    asm_.addi(SP, SP, 16);
}

void NativeCodegen::loadStringPtr(int reg, const std::string& value) {
    std::string lbl = asm_.addString(value);
    asm_.movAbs(reg, lbl);
    asm_.addi(reg, reg, 8);
}

void NativeCodegen::panicString(const std::string& msg) {
    loadStringPtr(X0, msg);
    asm_.bl("h_rt_panic");
}

void NativeCodegen::emitMul8(int dst, int src) {
    asm_.mov(dst, src);
    asm_.add(dst, dst, dst);
    asm_.add(dst, dst, dst);
    asm_.add(dst, dst, dst);
}

void NativeCodegen::emitLoadElem(int arrReg, int idxReg, int dstReg, const TypePtr& elemType) {
    if (isBoolElem(elemType)) {
        // Bit-packed Bool array: element i = word i>>6, bit i&63 (LSB-first)
        // in the inline payload at [arr+16]. Clobbers only X16/X17; dstReg
        // may alias arrReg or idxReg (both are consumed before dst is written).
        asm_.movImm(X16, 6);
        asm_.lsrv(X16, idxReg, X16);
        asm_.addi(X16, X16, 2);  // word selector: [arr + (word + 2)*8]
        asm_.movImm(X17, 63);
        asm_.and_(X17, idxReg, X17);
        asm_.ldrReg(dstReg, arrReg, X16);
        asm_.lsrv(dstReg, dstReg, X17);
        asm_.movImm(X16, 1);
        asm_.and_(dstReg, dstReg, X16);
        return;
    }
    asm_.addi(X16, arrReg, 16);
    asm_.ldrReg(dstReg, X16, idxReg);
}

void NativeCodegen::emitStoreBoolConst(int arrReg, int idxReg, bool value) {
    // Specialised bit-packed store for a compile-time Bool constant. The
    // general emitStoreElem canonicalises any non-zero value with cmp/csel and
    // recomputes the word selector for the store; with a known true/false we
    // can keep the word selector live in X16 and emit a single and/orr. This
    // is the hot path of bit-array heavy loops (e.g. the sieve marking loop).
    // Preserves arrReg/idxReg/valReg; clobbers only X16-X18.
    asm_.movImm(X16, 6);
    asm_.lsrv(X16, idxReg, X16);
    asm_.addi(X16, X16, 2);         // word selector: [arr + (word + 2)*8]
    asm_.movImm(X17, 63);
    asm_.and_(X17, idxReg, X17);    // bit index
    asm_.movImm(X18, 1);
    asm_.lslv(X18, X18, X17);       // mask = 1 << bit
    asm_.ldrReg(X17, arrReg, X16);  // old word
    if (value) {
        asm_.orr(X17, X17, X18);    // set bit
    } else {
        asm_.mvn(X18, X18);
        asm_.and_(X17, X17, X18);   // clear bit
    }
    asm_.strReg(X17, arrReg, X16);
}

void NativeCodegen::emitStoreElem(int arrReg, int idxReg, int valReg, const TypePtr& elemType) {
    if (isBoolElem(elemType)) {
        // Bit-packed Bool array store, canonicalising any non-zero value to
        // bit 1. Preserves arrReg/idxReg/valReg; clobbers only X16-X18.
        asm_.movImm(X16, 6);
        asm_.lsrv(X16, idxReg, X16);
        asm_.addi(X16, X16, 2);
        asm_.ldrReg(X18, arrReg, X16);  // old word
        asm_.movImm(X16, 63);
        asm_.and_(X17, idxReg, X16);    // bit index
        asm_.movImm(X16, 1);
        asm_.lslv(X16, X16, X17);       // mask = 1 << bit
        asm_.mvn(X17, X16);
        asm_.and_(X18, X18, X17);       // clear target bit
        asm_.cmpi(valReg, 0);
        asm_.csel(X17, X16, XZR, NE);   // mask if true, else 0
        asm_.orr(X18, X18, X17);
        asm_.movImm(X16, 6);
        asm_.lsrv(X16, idxReg, X16);
        asm_.addi(X16, X16, 2);
        asm_.strReg(X18, arrReg, X16);
        return;
    }
    asm_.addi(X16, arrReg, 16);
    asm_.strReg(valReg, X16, idxReg);
}

void NativeCodegen::emitArrayNew(const TypePtr& elemType) {
    asm_.bl(isBoolElem(elemType) ? "h_rt_barr_new" : "h_rt_arr_new");
}

void NativeCodegen::emitArrayPush(const TypePtr& elemType) {
    asm_.bl(isBoolElem(elemType) ? "h_rt_barr_push" : "h_rt_arr_push");
}

void NativeCodegen::emitArrayFilled(const TypePtr& elemType) {
    asm_.bl(isBoolElem(elemType) ? "h_rt_barr_filled" : "h_rt_arr_filled");
}

void NativeCodegen::emitBoolArrayFromSlots() {
    asm_.bl("h_rt_barr_from_slots");
}

bool NativeCodegen::tryLoadLocalDirect(const ExprPtr& e, int dstReg) {
    if (!e || e->kind != Expr::Kind::Ident || e->ref_kind != RefKind::Local) return false;
    const VarLoc* v = lookupVar(e->ref_name.empty() ? e->str_value : e->ref_name);
    if (!v || v->isEnv) return false;
    ldLocal(dstReg, v->slot);
    return true;
}

int NativeCodegen::emitSimpleValueToReg(const ExprPtr& e, int scratchReg) {
    if (e && e->kind == Expr::Kind::Ident && e->ref_kind == RefKind::Local) {
        const VarLoc* v = lookupVar(e->ref_name.empty() ? e->str_value : e->ref_name);
        if (v && !v->isEnv) {
            auto it = slotReg_.find(v->slot);
            if (it != slotReg_.end()) return it->second;
            ldLocal(scratchReg, v->slot);
            return scratchReg;
        }
    }
    if (e && e->kind == Expr::Kind::BoolLit) {
        asm_.movz(scratchReg, e->bool_value ? 1 : 0);
        return scratchReg;
    }
    if (e && e->kind == Expr::Kind::IntLit) {
        asm_.movImm(scratchReg, static_cast<uint64_t>(e->int_value));
        return scratchReg;
    }
    evalExpr(e);
    if (scratchReg != X0) asm_.mov(scratchReg, X0);
    return scratchReg;
}

void NativeCodegen::emitCloneValue(const TypePtr& t) {
    std::string l = ensureCloneHelper(t);
    if (!l.empty()) asm_.bl(l);
}

void NativeCodegen::emitToStrBits(const TypePtr& t) {
    TypePtr c = concrete(t);
    if (!c || c->kind == TypeKind::Never) {
        asm_.movz(X0, 0);
        return;
    }
    if (c->kind == TypeKind::Channel || c->kind == TypeKind::JoinHandle ||
        c->kind == TypeKind::Range || c->kind == TypeKind::Iterator) {
        unsupported(SourceLoc{}, "cannot format a value of type '" + typeToString(c) + "'");
    }
    std::string l = ensureStrHelper(c);
    if (l.empty()) {
        unsupported(SourceLoc{}, "cannot format a value of type '" + typeToString(c) + "'");
    }
    asm_.bl(l);
}

void NativeCodegen::evalToStrBits(const ExprPtr& e) {
    evalExpr(e);
    TypePtr c = concrete(e ? e->type : nullptr);
    if (!c) return;
    if (c->kind == TypeKind::Never) return;
    if (c->kind == TypeKind::Float) asm_.fmovXD(X0, D0);
    else if (c->kind == TypeKind::Unit) asm_.movz(X0, 0);
    emitToStrBits(c);
}

// Width-aware field access. `off` is a byte offset inside a struct object;
// 8-byte loads/stores may be unaligned for repr(packed) fields, so fall back
// to computing the address when the offset is not a legal scaled offset.
void NativeCodegen::emitLoadBitsAt(int baseReg, long long off, int widthBytes, int dstReg) {
    auto scratchFor = [&]() {
        if (baseReg != X16 && dstReg != X16) return X16;
        if (baseReg != X17 && dstReg != X17) return X17;
        if (baseReg != X18 && dstReg != X18) return X18;
        return X15;
    };
    if (widthBytes == 1 && off >= 0 && off <= 4095) {
        asm_.ldrb(dstReg, baseReg, static_cast<uint32_t>(off));
        return;
    }
    if (widthBytes == 8 && off >= 0 && off % 8 == 0 && off <= 32760) {
        asm_.ldr(dstReg, baseReg, static_cast<uint32_t>(off));
        return;
    }
    int tmp = scratchFor();
    if (off == 0) {
        if (tmp != baseReg) asm_.mov(tmp, baseReg);
    } else if (off > 0 && off <= 4095) {
        asm_.addi(tmp, baseReg, static_cast<uint32_t>(off));
    } else {
        asm_.movImm(tmp, static_cast<uint64_t>(off));
        asm_.add(tmp, baseReg, tmp);
    }
    if (widthBytes == 1) asm_.ldrb(dstReg, tmp, 0);
    else asm_.ldr(dstReg, tmp, 0);
}

void NativeCodegen::emitStoreBitsAt(int baseReg, long long off, int widthBytes, int srcReg) {
    auto scratchFor = [&]() {
        if (baseReg != X16 && srcReg != X16) return X16;
        if (baseReg != X17 && srcReg != X17) return X17;
        if (baseReg != X18 && srcReg != X18) return X18;
        return X15;
    };
    if (widthBytes == 1 && off >= 0 && off <= 4095) {
        asm_.strb(srcReg, baseReg, static_cast<uint32_t>(off));
        return;
    }
    if (widthBytes == 8 && off >= 0 && off % 8 == 0 && off <= 32760) {
        asm_.str(srcReg, baseReg, static_cast<uint32_t>(off));
        return;
    }
    int tmp = scratchFor();
    if (off == 0) {
        if (tmp != baseReg) asm_.mov(tmp, baseReg);
    } else if (off > 0 && off <= 4095) {
        asm_.addi(tmp, baseReg, static_cast<uint32_t>(off));
    } else {
        asm_.movImm(tmp, static_cast<uint64_t>(off));
        asm_.add(tmp, baseReg, tmp);
    }
    if (widthBytes == 1) asm_.strb(srcReg, tmp, 0);
    else asm_.str(srcReg, tmp, 0);
}

void NativeCodegen::emitLoadField(int baseReg, const TypePtr& structT, int idx,
                                  const TypePtr& fieldT, int dstReg) {
    TypePtr st = concrete(structT);
    TypePtr ft = concrete(fieldT);
    long long off = 0;
    if (st && st->kind == TypeKind::Struct && st->sdef) {
        StructLayout layout = computeStructLayout(st->sdef, st->args);
        if (idx >= 0 && idx < static_cast<int>(layout.offsets.size())) {
            off = layout.offsets[static_cast<size_t>(idx)];
        }
    }
    if (ft && ft->kind == TypeKind::Unit) {
        asm_.movz(dstReg, 0);
        return;
    }
    bool isByte = ft && ft->kind == TypeKind::Bool;
    emitLoadBitsAt(baseReg, off, isByte ? 1 : 8, dstReg);
}

void NativeCodegen::emitStoreField(int baseReg, const TypePtr& structT, int idx,
                                   const TypePtr& fieldT, int srcReg) {
    TypePtr st = concrete(structT);
    TypePtr ft = concrete(fieldT);
    if (ft && ft->kind == TypeKind::Unit) return;
    long long off = 0;
    if (st && st->kind == TypeKind::Struct && st->sdef) {
        StructLayout layout = computeStructLayout(st->sdef, st->args);
        if (idx >= 0 && idx < static_cast<int>(layout.offsets.size())) {
            off = layout.offsets[static_cast<size_t>(idx)];
        }
    }
    bool isByte = ft && ft->kind == TypeKind::Bool;
    emitStoreBitsAt(baseReg, off, isByte ? 1 : 8, srcReg);
}

void NativeCodegen::emitLoadPtrValue(const TypePtr& pointeeIn) {
    TypePtr t = concrete(pointeeIn);
    if (!t || t->kind == TypeKind::Unit) {
        asm_.movz(X0, 0);
        return;
    }
    if (t->kind == TypeKind::Bool) {
        asm_.ldrb(X0, X0, 0);
        return;
    }
    if (t->kind == TypeKind::Float) {
        asm_.ldr(X16, X0, 0);
        asm_.fmovDX(D0, X16);
        return;
    }
    asm_.ldr(X0, X0, 0);
}

void NativeCodegen::emitStorePtrValue(int addrReg, const TypePtr& pointeeIn, int valReg) {
    TypePtr t = concrete(pointeeIn);
    if (!t || t->kind == TypeKind::Unit) return;
    if (t->kind == TypeKind::Bool) {
        asm_.strb(valReg, addrReg, 0);
        return;
    }
    asm_.str(valReg, addrReg, 0);
}

void NativeCodegen::emitPlaceAddr(const ExprPtr& e) {
    if (!e) unsupported(SourceLoc{}, "internal error: empty assignment target");
    if (e->kind == Expr::Kind::Ident) {
        const VarLoc* v = lookupVar(e->ref_name.empty() ? e->str_value : e->ref_name);
        if (!v || v->isEnv) {
            unsupported(e->loc, "cannot assign to '" + e->str_value +
                                    "': only local variables are assignable");
        }
        if (slotReg_.count(v->slot)) {
            unsupported(e->loc, "cannot take the address of a register-resident local");
        }
        emitFrameAddr(X0, v->slot);
        return;
    }
    if (e->kind == Expr::Kind::Field) {
        TypePtr bt = concrete(e->a->type);
        if (!bt || bt->kind != TypeKind::Struct || !bt->sdef) {
            unsupported(e->loc, "field assignment requires a struct value");
        }
        int idx = -1;
        for (size_t i = 0; i < bt->sdef->fields.size(); ++i) {
            if (bt->sdef->fields[i].name == e->op) { idx = static_cast<int>(i); break; }
        }
        if (idx < 0) unsupported(e->loc, "unknown struct field '" + e->op + "'");
        evalExpr(e->a);
        {
            StructLayout layout = computeStructLayout(bt->sdef, bt->args);
            long long off = idx >= 0 && idx < static_cast<int>(layout.offsets.size())
                                ? layout.offsets[static_cast<size_t>(idx)]
                                : 0;
            if (off != 0) {
                if (off > 0 && off <= 4095) {
                    asm_.addi(X0, X0, static_cast<uint32_t>(off));
                } else {
                    asm_.movImm(X16, static_cast<uint64_t>(off));
                    asm_.add(X0, X0, X16);
                }
            }
        }
        return;
    }
    if (e->kind == Expr::Kind::Unary && e->op == "*") {
        // `*p` as a place: the address is the pointer value itself.
        evalExpr(e->a);
        return;
    }
    if (e->kind == Expr::Kind::Index) {
        TypePtr bt = concrete(e->a->type);
        if (!bt || bt->kind != TypeKind::Array) {
            unsupported(e->loc, "indexed assignment is only supported for arrays here");
        }
        TypePtr elemT = bt->args.empty() ? nullptr : concrete(bt->args[0]);
        evalExpr(e->a);
        pushX(X0);
        evalExpr(e->b);
        popX(X1);  // array ptr in X1, index in X0
        std::string ok = newLabel("place_idx_ok");
        asm_.ldr(X2, X1, 0);
        asm_.cmp(X0, X2);
        asm_.bcond(CC, ok);
        panicString("array index out of bounds");
        asm_.bind(ok);
        if (isBoolElem(elemT)) {
            // Bit-packed Bool elements are not addressable byte slots;
            // evalAssign handles every Bool element store explicitly above
            // and no mutating array method can have a Bool receiver.
            unsupported(e->loc, "cannot take the address of a Bool array element");
        }
        emitMul8(X2, X0);
        asm_.addi(X0, X1, 16);
        asm_.add(X0, X0, X2);
        return;
    }
    unsupported(e->loc, "this assignment target is not supported by the native backend yet");
}

// ---------------------------------------------------------------------------
// Helper emission: copy, clone, equality, string conversion
// ---------------------------------------------------------------------------

size_t NativeCodegen::helperPrologue() {
    fn_ = nullptr;
    ret_ = nullptr;
    isMain_ = false;
    envSlot_ = -1;
    scopes_.clear();
    loops_.clear();
    slots_ = 0;
    subst_.clear();
    pushScope();
    asm_.stpPre(X29, X30, SP, -16);
    asm_.addi(X29, SP, 0);
    return asm_.emitFrameSubPlaceholder();
}

void NativeCodegen::helperEpilogue(size_t frameAt) {
    asm_.addi(SP, X29, 0);
    asm_.ldpPost(X29, X30, SP, 16);
    asm_.ret();
    long long frame = (static_cast<long long>(slots_) * 8 + 15) / 16 * 16;
    if (frame > 4080) {
        unsupported(SourceLoc{}, "native backend helper has too many temporaries");
    }
    asm_.patchFrameSub(frameAt, static_cast<uint32_t>(frame));
}

void NativeCodegen::emitCopyBlockHelper() {
    asm_.bind("h_copy_block");
    size_t frameAt = helperPrologue();
    int srcSlot = allocSlot();
    stLocal(X0, srcSlot);
    int sizeSlot = allocSlot();
    stLocal(X1, sizeSlot);
    ldLocal(X0, sizeSlot);
    asm_.bl("h_rt_alloc");
    int dstSlot = allocSlot();
    stLocal(X0, dstSlot);
    int idxSlot = allocSlot();
    asm_.movz(X0, 0);
    stLocal(X0, idxSlot);
    std::string loop = newLabel("copy_loop");
    std::string done = newLabel("copy_done");
    asm_.bind(loop);
    ldLocal(X1, idxSlot);
    ldLocal(X2, sizeSlot);
    asm_.cmp(X1, X2);
    asm_.bcond(GE, done);
    ldLocal(X3, srcSlot);
    asm_.add(X3, X3, X1);
    asm_.ldrb(X4, X3, 0);
    ldLocal(X5, dstSlot);
    asm_.add(X5, X5, X1);
    asm_.strb(X4, X5, 0);
    ldLocal(X1, idxSlot);
    asm_.addi(X1, X1, 1);
    stLocal(X1, idxSlot);
    asm_.b(loop);
    asm_.bind(done);
    ldLocal(X0, dstSlot);
    helperEpilogue(frameAt);
}

void NativeCodegen::emitCloneHelper(const TypePtr& tIn, const std::string& label) {
    TypePtr t = concrete(tIn);
    asm_.bind(label);
    if (t && t->kind == TypeKind::Dyn) {
        asm_.b("h_dyn_clone");
        return;
    }
    if (!t || !needsClone(t)) {
        asm_.ret();
        return;
    }
    size_t frameAt = helperPrologue();
    int srcSlot = allocSlot();
    stLocal(X0, srcSlot);

    if (t->kind == TypeKind::Array) {
        TypePtr elem = t->args.empty() ? nullptr : t->args[0];
        std::string elemClone = needsClone(elem) ? ensureCloneHelper(elem) : "";
        int lenSlot = allocSlot();
        ldLocal(X1, srcSlot);
        asm_.ldr(X2, X1, 0);
        stLocal(X2, lenSlot);
        asm_.mov(X0, X2);
        emitArrayNew(elem);
        int dstSlot = allocSlot();
        stLocal(X0, dstSlot);
        ldLocal(X1, lenSlot);
        ldLocal(X2, dstSlot);
        asm_.str(X1, X2, 0);
        int idxSlot = allocSlot();
        asm_.movz(X0, 0);
        stLocal(X0, idxSlot);
        std::string loop = newLabel("clone_arr");
        std::string done = newLabel("clone_arr_done");
        asm_.bind(loop);
        ldLocal(X1, idxSlot);
        ldLocal(X2, lenSlot);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, done);
        ldLocal(X3, srcSlot);
        emitLoadElem(X3, X1, X0, elem);
        if (!elemClone.empty()) asm_.bl(elemClone);
        ldLocal(X4, idxSlot);
        ldLocal(X5, dstSlot);
        emitStoreElem(X5, X4, X0, elem);
        ldLocal(X4, idxSlot);
        asm_.addi(X4, X4, 1);
        stLocal(X4, idxSlot);
        asm_.b(loop);
        asm_.bind(done);
        ldLocal(X0, dstSlot);
        helperEpilogue(frameAt);
        return;
    }

    if (t->kind == TypeKind::Struct) {
        auto fields = structFieldTypes(t);
        StructLayout layout = computeStructLayout(t->sdef, t->args);
        std::vector<std::string> clones;
        bool deep = false;
        for (auto& f : fields) {
            clones.push_back(needsClone(f) ? ensureCloneHelper(f) : "");
            if (!clones.back().empty()) deep = true;
        }
        if (!deep) {
            ldLocal(X0, srcSlot);
            asm_.movImm(X1, static_cast<uint64_t>(layout.size));
            asm_.bl(ensureCopyBlockHelper());
            helperEpilogue(frameAt);
            return;
        }
        int dstSlot = allocSlot();
        asm_.movImm(X0, static_cast<uint64_t>(layout.size));
        asm_.bl("h_rt_alloc");
        stLocal(X0, dstSlot);
        for (size_t i = 0; i < fields.size(); ++i) {
            ldLocal(X1, srcSlot);
            emitLoadField(X1, t, static_cast<int>(i), fields[i], X0);
            if (!clones[i].empty()) asm_.bl(clones[i]);
            ldLocal(X1, dstSlot);
            emitStoreField(X1, t, static_cast<int>(i), fields[i], X0);
        }
        ldLocal(X0, dstSlot);
        helperEpilogue(frameAt);
        return;
    }

    if (t->kind == TypeKind::Enum) {
        int nslots = enumSlots(t);
        size_t size = 8 + static_cast<size_t>(nslots) * 8;
        std::vector<std::vector<std::string>> pclone;
        bool deep = false;
        for (size_t v = 0; v < t->edef->variants.size(); ++v) {
            auto pts = variantPayloadTypes(t, static_cast<int>(v));
            std::vector<std::string> cs;
            for (auto& pt : pts) {
                cs.push_back(needsClone(pt) ? ensureCloneHelper(pt) : "");
                if (!cs.back().empty()) deep = true;
            }
            pclone.push_back(cs);
        }
        int dstSlot = allocSlot();
        ldLocal(X0, srcSlot);
        asm_.movImm(X1, size);
        asm_.bl(ensureCopyBlockHelper());
        stLocal(X0, dstSlot);
        if (deep) {
            for (size_t v = 0; v < pclone.size(); ++v) {
                bool any = false;
                for (auto& c : pclone[v]) if (!c.empty()) any = true;
                if (!any) continue;
                std::string next = newLabel("clone_enum_next");
                ldLocal(X1, srcSlot);
                asm_.ldr(X2, X1, 0);
                asm_.cmpi(X2, static_cast<uint32_t>(v));
                asm_.bcond(NE, next);
                for (size_t i = 0; i < pclone[v].size(); ++i) {
                    if (pclone[v][i].empty()) continue;
                    ldLocal(X1, srcSlot);
                    asm_.ldr(X0, X1, static_cast<uint32_t>(8 + i * 8));
                    asm_.bl(pclone[v][i]);
                    ldLocal(X1, dstSlot);
                    asm_.str(X0, X1, static_cast<uint32_t>(8 + i * 8));
                }
                asm_.bind(next);
            }
        }
        ldLocal(X0, dstSlot);
        helperEpilogue(frameAt);
        return;
    }

    if (t->kind == TypeKind::Map) {
        std::string eq = ensureEqHelper(t->args[0]);
        std::string ck = needsClone(t->args[0]) ? ensureCloneHelper(t->args[0]) : "";
        std::string cv = needsClone(t->args[1]) ? ensureCloneHelper(t->args[1]) : "";
        ldLocal(X0, srcSlot);
        asm_.movAbs(X1, eq);
        if (!ck.empty()) asm_.movAbs(X2, ck); else asm_.movz(X2, 0);
        if (!cv.empty()) asm_.movAbs(X3, cv); else asm_.movz(X3, 0);
        asm_.bl("h_rt_map_clone");
        helperEpilogue(frameAt);
        return;
    }

    if (t->kind == TypeKind::Set) {
        TypePtr elem = t->args.empty() ? nullptr : concrete(t->args[0]);
        std::string cl = (elem && needsClone(elem)) ? ensureCloneHelper(elem) : "";
        ldLocal(X0, srcSlot);
        if (!cl.empty()) asm_.movAbs(X1, cl); else asm_.movz(X1, 0);
        asm_.bl("h_rt_set_clone");
        helperEpilogue(frameAt);
        return;
    }

    if (t->kind == TypeKind::Box) {
        // Box<T>: one fresh 8-byte cell holding a deep clone of the payload
        // slot. Scalar payloads are copied; heap aggregates are cloned with
        // their own helper (jumping to the normal conventions).
        TypePtr elem = t->args.empty() ? nullptr : concrete(t->args[0]);
        std::string elemClone = needsClone(elem) ? ensureCloneHelper(elem) : "";
        int dstSlot = allocSlot();
        asm_.movImm(X0, 8);
        asm_.bl("h_rt_alloc");
        stLocal(X0, dstSlot);
        ldLocal(X1, srcSlot);
        asm_.ldr(X0, X1, 0);
        if (!elemClone.empty()) asm_.bl(elemClone);
        ldLocal(X1, dstSlot);
        asm_.str(X0, X1, 0);
        ldLocal(X0, dstSlot);
        helperEpilogue(frameAt);
        return;
    }

    if (t->kind == TypeKind::Iterator) {
        // Iterator<T> values are heap state-machine nodes whose header stores
        // a specialized clone function (node[8]); cloning deep-copies the
        // node, its child iterators and any array it owns (closures are
        // immutable and shared). Copying an iterator value therefore never
        // shares mutable state.
        ldLocal(X1, srcSlot);
        asm_.ldr(X9, X1, 8);
        asm_.mov(X0, X1);
        asm_.blr(X9);
        helperEpilogue(frameAt);
        return;
    }

    ldLocal(X0, srcSlot);
    helperEpilogue(frameAt);
}

void NativeCodegen::emitEqHelper(const TypePtr& tIn, const std::string& label) {
    TypePtr t = concrete(tIn);
    if (t && t->kind == TypeKind::Json) {
        asm_.bind(label);
        asm_.b("h_rt_json_eq");
        return;
    }
    asm_.bind(label);
    if (!t) {
        asm_.movz(X0, 0);
        asm_.ret();
        return;
    }
    if (t->kind == TypeKind::Dyn) {
        asm_.b("h_dyn_eq");
        return;
    }
    if (t->kind == TypeKind::Int || t->kind == TypeKind::Bool ||
        t->kind == TypeKind::Pointer) {
        asm_.cmp(X0, X1);
        asm_.cset(X0, EQ);
        asm_.ret();
        return;
    }
    if (t->kind == TypeKind::String) {
        asm_.b("h_rt_str_eq");
        return;
    }
    if (t->kind == TypeKind::Float) {
        asm_.fmovDX(D0, X0);
        asm_.fmovDX(D1, X1);
        asm_.fcmp(D0, D1);
        asm_.cset(X0, EQ);
        asm_.ret();
        return;
    }
    if (t->kind == TypeKind::Unit) {
        asm_.movz(X0, 1);
        asm_.ret();
        return;
    }
    if (t->kind == TypeKind::Function || t->kind == TypeKind::Never ||
        t->kind == TypeKind::Json || t->kind == TypeKind::Channel ||
        t->kind == TypeKind::JoinHandle) {
        unsupported(SourceLoc{}, "equality for type '" + typeToString(t) +
                                     "' is not supported by the native backend yet");
    }
    size_t frameAt = helperPrologue();
    int aSlot = allocSlot();
    stLocal(X0, aSlot);
    int bSlot = allocSlot();
    stLocal(X1, bSlot);
    std::string trueLabel = newLabel("eq_true");
    std::string falseLabel = newLabel("eq_false");
    std::string endLabel = newLabel("eq_end");

    auto finishBool = [&]() {
        asm_.bind(trueLabel);
        asm_.movz(X0, 1);
        asm_.b(endLabel);
        asm_.bind(falseLabel);
        asm_.movz(X0, 0);
        asm_.bind(endLabel);
        helperEpilogue(frameAt);
    };

    if (t->kind == TypeKind::Array) {
        TypePtr elem = t->args.empty() ? nullptr : t->args[0];
        std::string elemEq = ensureEqHelper(elem);
        // length check
        ldLocal(X1, aSlot);
        asm_.ldr(X2, X1, 0);
        ldLocal(X3, bSlot);
        asm_.ldr(X4, X3, 0);
        asm_.cmp(X2, X4);
        asm_.bcond(NE, falseLabel);
        int idxSlot = allocSlot();
        asm_.movz(X0, 0);
        stLocal(X0, idxSlot);
        std::string loop = newLabel("eq_arr");
        asm_.bind(loop);
        ldLocal(X1, idxSlot);
        ldLocal(X2, aSlot);
        asm_.ldr(X2, X2, 0);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, trueLabel);
        ldLocal(X3, aSlot);
        emitLoadElem(X3, X1, X0, elem);
        ldLocal(X3, bSlot);
        emitLoadElem(X3, X1, X1, elem);
        asm_.bl(elemEq);
        asm_.cbz(X0, falseLabel);
        ldLocal(X1, idxSlot);
        asm_.addi(X1, X1, 1);
        stLocal(X1, idxSlot);
        asm_.b(loop);
    } else if (t->kind == TypeKind::Struct) {
        auto fields = structFieldTypes(t);
        for (size_t i = 0; i < fields.size(); ++i) {
            std::string feq = ensureEqHelper(fields[i]);
            ldLocal(X1, aSlot);
            emitLoadField(X1, t, static_cast<int>(i), fields[i], X0);
            ldLocal(X1, bSlot);
            emitLoadField(X1, t, static_cast<int>(i), fields[i], X1);
            asm_.bl(feq);
            asm_.cbz(X0, falseLabel);
        }
        asm_.b(trueLabel);
    } else if (t->kind == TypeKind::Enum) {
        ldLocal(X1, aSlot);
        asm_.ldr(X2, X1, 0);
        ldLocal(X3, bSlot);
        asm_.ldr(X4, X3, 0);
        asm_.cmp(X2, X4);
        asm_.bcond(NE, falseLabel);
        for (size_t v = 0; v < t->edef->variants.size(); ++v) {
            auto pts = variantPayloadTypes(t, static_cast<int>(v));
            if (pts.empty()) continue;
            std::string next = newLabel("eq_enum_next");
            ldLocal(X1, aSlot);
            asm_.ldr(X2, X1, 0);
            asm_.cmpi(X2, static_cast<uint32_t>(v));
            asm_.bcond(NE, next);
            for (size_t i = 0; i < pts.size(); ++i) {
                std::string feq = ensureEqHelper(pts[i]);
                ldLocal(X1, aSlot);
                asm_.ldr(X0, X1, static_cast<uint32_t>(8 + i * 8));
                ldLocal(X1, bSlot);
                asm_.ldr(X1, X1, static_cast<uint32_t>(8 + i * 8));
                asm_.bl(feq);
                asm_.cbz(X0, falseLabel);
            }
            asm_.b(trueLabel);
            asm_.bind(next);
        }
        asm_.b(trueLabel);
    } else if (t->kind == TypeKind::Map) {
        TypePtr kt = concrete(t->args[0]);
        TypePtr vt = concrete(t->args[1]);
        std::string eqKey = ensureEqHelper(kt);
        std::string eqVal = ensureEqHelper(vt);
        // length compare
        ldLocal(X0, aSlot);
        asm_.bl("h_rt_map_len");
        int lenASlot = allocSlot();
        stLocal(X0, lenASlot);
        ldLocal(X0, bSlot);
        asm_.bl("h_rt_map_len");
        ldLocal(X1, lenASlot);
        asm_.cmp(X0, X1);
        asm_.bcond(NE, falseLabel);
        // keys of a
        ldLocal(X0, aSlot);
        asm_.movz(X1, 0);
        asm_.bl("h_rt_map_keys");
        if (isBoolElem(kt)) emitBoolArrayFromSlots();
        int keysSlot = allocSlot();
        stLocal(X0, keysSlot);
        int keySlot = allocSlot();
        int valBSlot = allocSlot();
        int idxSlot = allocSlot();
        asm_.movz(X0, 0);
        stLocal(X0, idxSlot);
        std::string loop = newLabel("eq_map");
        asm_.bind(loop);
        ldLocal(X1, idxSlot);
        ldLocal(X2, lenASlot);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, trueLabel);
        ldLocal(X3, keysSlot);
        emitLoadElem(X3, X1, X0, kt);
        stLocal(X0, keySlot);
        // get from b
        ldLocal(X0, bSlot);
        ldLocal(X1, keySlot);
        asm_.movAbs(X2, eqKey);
        asm_.bl("h_rt_map_get");
        asm_.cbz(X1, falseLabel);
        stLocal(X0, valBSlot);
        // get from a
        ldLocal(X0, aSlot);
        ldLocal(X1, keySlot);
        asm_.movAbs(X2, eqKey);
        asm_.bl("h_rt_map_get");
        ldLocal(X1, valBSlot);
        asm_.bl(eqVal);
        asm_.cbz(X0, falseLabel);
        ldLocal(X1, idxSlot);
        asm_.addi(X1, X1, 1);
        stLocal(X1, idxSlot);
        asm_.b(loop);
    } else if (t->kind == TypeKind::Set) {
        TypePtr et = t->args.empty() ? nullptr : concrete(t->args[0]);
        if (!et) {
            unsupported(SourceLoc{}, "equality for Set without an element type");
        }
        std::string eqElem = ensureEqHelper(et);
        // Length compare first.
        ldLocal(X0, aSlot);
        asm_.bl("h_rt_set_len");
        int lenASlot = allocSlot();
        stLocal(X0, lenASlot);
        ldLocal(X0, bSlot);
        asm_.bl("h_rt_set_len");
        ldLocal(X1, lenASlot);
        asm_.cmp(X0, X1);
        asm_.bcond(NE, falseLabel);
        // Elements of a in insertion order; every one must be in b.
        ldLocal(X0, aSlot);
        asm_.movz(X1, 0);
        asm_.bl("h_rt_set_values");
        if (isBoolElem(et)) emitBoolArrayFromSlots();
        int valsSlot = allocSlot();
        stLocal(X0, valsSlot);
        int idxSlot = allocSlot();
        asm_.movz(X0, 0);
        stLocal(X0, idxSlot);
        int elemSlot = allocSlot();
        std::string loop = newLabel("eq_set");
        asm_.bind(loop);
        ldLocal(X1, idxSlot);
        ldLocal(X2, lenASlot);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, trueLabel);
        ldLocal(X3, valsSlot);
        emitLoadElem(X3, X1, X0, et);
        stLocal(X0, elemSlot);
        ldLocal(X0, bSlot);
        ldLocal(X1, elemSlot);
        asm_.movAbs(X2, eqElem);
        asm_.bl("h_rt_set_contains");
        asm_.cbz(X0, falseLabel);
        ldLocal(X1, idxSlot);
        asm_.addi(X1, X1, 1);
        stLocal(X1, idxSlot);
        asm_.b(loop);
    } else if (t->kind == TypeKind::Box) {
        // Structural equality on the payload stored in each cell.
        TypePtr elem = t->args.empty() ? nullptr : concrete(t->args[0]);
        std::string elemEq = ensureEqHelper(elem);
        ldLocal(X1, aSlot);
        asm_.ldr(X0, X1, 0);
        ldLocal(X1, bSlot);
        asm_.ldr(X1, X1, 0);
        asm_.bl(elemEq);
        asm_.cbz(X0, falseLabel);
        asm_.b(trueLabel);
    } else {
        unsupported(SourceLoc{}, "equality for type '" + typeToString(t) +
                                     "' is not supported by the native backend yet");
    }
    finishBool();
}

std::string NativeCodegen::ensureFmodHelper() {
    auto it = helperLabels_.find("fmod");
    if (it != helperLabels_.end()) return it->second;
    std::string label = "h_fmod";
    helperLabels_["fmod"] = label;
    pushWork([this, label]() { emitFmodHelper(label); });
    return label;
}

std::string NativeCodegen::ensureFormatHelper() {
    auto it = helperLabels_.find("fmtargs");
    if (it != helperLabels_.end()) return it->second;
    std::string label = "h_rt_format_args";
    helperLabels_["fmtargs"] = label;
    pushWork([this, label]() { emitFormatHelper(label); });
    return label;
}

void NativeCodegen::emitFormatHelper(const std::string& label) {
    // h_rt_format_args(x0 = fmt String, x1 = Array<String> args) -> String
    // Runtime counterpart of h::format for non-literal format strings.
    asm_.bind(label);
    size_t frameAt = helperPrologue();
    int fmtSlot = allocSlot();
    stLocal(X0, fmtSlot);
    int argsSlot = allocSlot();
    stLocal(X1, argsSlot);
    int lenSlot = allocSlot();
    ldLocal(X0, fmtSlot);
    asm_.ldur(X1, X0, -8);
    stLocal(X1, lenSlot);
    int iSlot = allocSlot();
    asm_.movz(X0, 0);
    stLocal(X0, iSlot);
    int argiSlot = allocSlot();
    stLocal(X0, argiSlot);
    int accSlot = allocSlot();
    loadStringPtr(X0, "");
    stLocal(X0, accSlot);
    int jSlot = allocSlot();
    auto concatToAcc = [&]() {
        asm_.mov(X1, X0);
        ldLocal(X0, accSlot);
        asm_.bl("h_rt_str_concat");
        stLocal(X0, accSlot);
    };
    std::string loop = newLabel("fmt_loop");
    std::string openB = newLabel("fmt_open");
    std::string closeB = newLabel("fmt_close");
    std::string litScan = newLabel("fmt_litscan");
    std::string litDone = newLabel("fmt_litdone");
    std::string done = newLabel("fmt_done");
    std::string openLit = newLabel("fmt_openlit");
    std::string closeLit = newLabel("fmt_closelit");
    std::string argOk = newLabel("fmt_argok");
    std::string unmatchedOpen = newLabel("fmt_uopen");
    std::string unmatchedClose = newLabel("fmt_ucls");
    std::string notEnough = newLabel("fmt_notenough");
    std::string tooMany = newLabel("fmt_toomany");

    asm_.bind(loop);
    ldLocal(X1, iSlot);
    ldLocal(X2, lenSlot);
    asm_.cmp(X1, X2);
    asm_.bcond(GE, done);
    ldLocal(X0, fmtSlot);
    asm_.add(X0, X0, X1);
    asm_.ldrb(X4, X0, 0);
    asm_.cmpi(X4, 123);
    asm_.bcond(EQ, openB);
    asm_.cmpi(X4, 125);
    asm_.bcond(EQ, closeB);
    // Literal run until '{' or '}' or end.
    ldLocal(X1, iSlot);
    stLocal(X1, jSlot);
    asm_.bind(litScan);
    ldLocal(X1, jSlot);
    ldLocal(X2, lenSlot);
    asm_.cmp(X1, X2);
    asm_.bcond(GE, litDone);
    ldLocal(X0, fmtSlot);
    asm_.add(X0, X0, X1);
    asm_.ldrb(X4, X0, 0);
    asm_.cmpi(X4, 123);
    asm_.bcond(EQ, litDone);
    asm_.cmpi(X4, 125);
    asm_.bcond(EQ, litDone);
    asm_.addi(X1, X1, 1);
    stLocal(X1, jSlot);
    asm_.b(litScan);
    asm_.bind(litDone);
    ldLocal(X1, iSlot);
    ldLocal(X2, jSlot);
    asm_.cmp(X1, X2);
    asm_.bcond(GE, loop);
    ldLocal(X0, fmtSlot);
    ldLocal(X1, iSlot);
    ldLocal(X2, jSlot);
    asm_.bl("h_rt_str_slice");
    concatToAcc();
    ldLocal(X1, jSlot);
    stLocal(X1, iSlot);
    asm_.b(loop);

    asm_.bind(openB);
    ldLocal(X1, iSlot);
    asm_.addi(X1, X1, 1);
    stLocal(X1, jSlot);
    ldLocal(X2, lenSlot);
    asm_.cmp(X1, X2);
    asm_.bcond(GE, unmatchedOpen);
    ldLocal(X0, fmtSlot);
    asm_.add(X0, X0, X1);
    asm_.ldrb(X4, X0, 0);
    asm_.cmpi(X4, 123);
    asm_.bcond(EQ, openLit);
    asm_.cmpi(X4, 125);
    asm_.bcond(NE, unmatchedOpen);
    // Placeholder {}: substitute args[argi].
    ldLocal(X1, argiSlot);
    ldLocal(X2, argsSlot);
    asm_.ldr(X2, X2, 0);
    asm_.cmp(X1, X2);
    asm_.bcond(LT, argOk);
    asm_.b(notEnough);
    asm_.bind(argOk);
    ldLocal(X2, argsSlot);
    asm_.addi(X2, X2, 16);
    asm_.movImm(X3, 8);
    asm_.mul(X3, X1, X3);
    asm_.add(X2, X2, X3);
    asm_.ldr(X0, X2, 0);
    concatToAcc();
    ldLocal(X1, argiSlot);
    asm_.addi(X1, X1, 1);
    stLocal(X1, argiSlot);
    ldLocal(X1, iSlot);
    asm_.addi(X1, X1, 2);
    stLocal(X1, iSlot);
    asm_.b(loop);

    asm_.bind(openLit);
    ldLocal(X0, fmtSlot);
    ldLocal(X1, jSlot);
    asm_.addi(X2, X1, 1);
    asm_.bl("h_rt_str_slice");
    concatToAcc();
    ldLocal(X1, jSlot);
    asm_.addi(X1, X1, 1);
    stLocal(X1, iSlot);
    asm_.b(loop);

    asm_.bind(closeB);
    ldLocal(X1, iSlot);
    asm_.addi(X1, X1, 1);
    stLocal(X1, jSlot);
    ldLocal(X2, lenSlot);
    asm_.cmp(X1, X2);
    asm_.bcond(GE, unmatchedClose);
    ldLocal(X0, fmtSlot);
    asm_.add(X0, X0, X1);
    asm_.ldrb(X4, X0, 0);
    asm_.cmpi(X4, 125);
    asm_.bcond(NE, unmatchedClose);
    asm_.bind(closeLit);
    ldLocal(X0, fmtSlot);
    ldLocal(X1, jSlot);
    asm_.addi(X2, X1, 1);
    asm_.bl("h_rt_str_slice");
    concatToAcc();
    ldLocal(X1, jSlot);
    asm_.addi(X1, X1, 1);
    stLocal(X1, iSlot);
    asm_.b(loop);

    asm_.bind(done);
    ldLocal(X1, argiSlot);
    ldLocal(X2, argsSlot);
    asm_.ldr(X2, X2, 0);
    asm_.cmp(X1, X2);
    asm_.bcond(NE, tooMany);
    ldLocal(X0, accSlot);
    helperEpilogue(frameAt);

    // Error paths (panic never returns).
    asm_.bind(notEnough);
    panicString("not enough arguments for format string");
    asm_.bind(tooMany);
    panicString("too many arguments for format string");
    asm_.bind(unmatchedOpen);
    panicString("invalid format string: unmatched '{'");
    asm_.bind(unmatchedClose);
    panicString("invalid format string: unmatched '}'");
}

void NativeCodegen::emitFmodHelper(const std::string& label) {
    // h_fmod(x0 = a bits, x1 = b bits) -> x0 = fmod(a, b) bits (IEEE 754).
    // Exact residual loop using fused multiply-subtract; preserves the sign
    // of a, including -0.0, and returns NaN for zero divisor / NaN / inf.
    std::string nanL = newLabel("fmod_nan");
    std::string retA = newLabel("fmod_reta");
    std::string loop = newLabel("fmod_loop");
    std::string addY = newLabel("fmod_addy");
    std::string noAdd = newLabel("fmod_noadd");
    std::string done = newLabel("fmod_done");
    std::string posL = newLabel("fmod_pos");
    asm_.bind(label);
    asm_.fmovDX(D0, X0);  // a
    asm_.fmovDX(D1, X1);  // b
    asm_.fcmp(D0, D0);
    asm_.bcond(VS, nanL);
    asm_.fcmp(D1, D1);
    asm_.bcond(VS, nanL);
    asm_.fabs(D2, D0);  // x = |a|
    asm_.fabs(D3, D1);  // y = |b|
    asm_.movz(X2, 0);
    asm_.fmovDX(D4, X2);  // 0.0
    asm_.fcmp(D3, D4);
    asm_.bcond(EQ, nanL);  // b == 0
    asm_.fcmp(D3, D2);
    asm_.bcond(GT, retA);  // |b| > |a| -> a
    asm_.fcmp(D2, D3);
    asm_.bcond(MI, retA);  // |a| < |b| -> a
    // x == inf (b finite nonzero already ensured) -> NaN
    asm_.movImm(X3, 0x7ff0000000000000ULL);
    asm_.fmovDX(D6, X3);
    asm_.fcmp(D2, D6);
    asm_.bcond(EQ, nanL);
    asm_.bind(loop);
    asm_.fdiv(D4, D2, D3);       // x / y
    asm_.frintz(D4, D4);         // q = trunc(x / y)
    asm_.fmsub(D5, D4, D3, D2);  // r = x - q*y  (exact-ish residual)
    asm_.movz(X2, 0);
    asm_.fmovDX(D7, X2);
    asm_.fcmp(D5, D7);
    asm_.bcond(MI, addY);
    asm_.b(noAdd);
    asm_.bind(addY);
    asm_.fadd(D5, D5, D3);
    asm_.bind(noAdd);
    asm_.fcmp(D5, D3);
    asm_.bcond(LT, done);
    asm_.fmovXD(X16, D5);
    asm_.fmovDX(D2, X16);
    asm_.b(loop);
    asm_.bind(done);
    // Apply the sign of a (including -0.0).
    asm_.fmovXD(X3, D0);
    asm_.movImm(X4, 0x8000000000000000ULL);
    asm_.and_(X3, X3, X4);
    asm_.cbz(X3, posL);
    asm_.fneg(D5, D5);
    asm_.bind(posL);
    asm_.fmovXD(X0, D5);
    asm_.ret();
    asm_.bind(retA);
    asm_.fmovXD(X0, D0);
    asm_.ret();
    asm_.bind(nanL);
    asm_.movImm(X0, 0x7ff8000000000000ULL);
    asm_.ret();
}

void NativeCodegen::emitCmpHelper(const TypePtr& tIn, const std::string& label) {
    TypePtr t = concrete(tIn);
    asm_.bind(label);
    if (!t) {
        asm_.movz(X0, 0);
        asm_.ret();
        return;
    }
    if (t->kind == TypeKind::Int) {
        // Returns -1/0/1 for a < b / a == b / a > b.
        asm_.cmp(X0, X1);
        asm_.cset(X2, GT);
        asm_.cset(X3, LT);
        asm_.sub(X0, X2, X3);
        asm_.ret();
        return;
    }
    if (t->kind == TypeKind::Float) {
        asm_.fmovDX(D0, X0);
        asm_.fmovDX(D1, X1);
        asm_.fcmp(D0, D1);
        asm_.cset(X2, GT);
        asm_.cset(X3, MI);
        asm_.sub(X0, X2, X3);
        asm_.ret();
        return;
    }
    if (t->kind == TypeKind::String) {
        asm_.b("h_rt_str_cmp");
        return;
    }
    unsupported(SourceLoc{}, "comparator helper for type '" + typeToString(t) +
                                 "' is not supported by the native backend");
}

void NativeCodegen::emitStrHelper(const TypePtr& tIn, const std::string& label) {
    TypePtr t = concrete(tIn);
    asm_.bind(label);
    if (!t) {
        loadStringPtr(X0, "");
        asm_.ret();
        return;
    }
    if (t->kind == TypeKind::Dyn) {
        asm_.b("h_dyn_str");
        return;
    }
    if (t->kind == TypeKind::Int) {
        asm_.b("h_rt_i64_to_str");
        return;
    }
    if (t->kind == TypeKind::Float) {
        asm_.fmovDX(D0, X0);
        asm_.b("h_rt_float_to_str");
        return;
    }
    if (t->kind == TypeKind::Bool) {
        asm_.b("h_rt_bool_to_str");
        return;
    }
    if (t->kind == TypeKind::String) {
        asm_.ret();
        return;
    }
    if (t->kind == TypeKind::Unit) {
        loadStringPtr(X0, "()");
        asm_.ret();
        return;
    }
    if (t->kind == TypeKind::Function) {
        loadStringPtr(X0, "<unprintable>");
        asm_.ret();
        return;
    }
    if (t->kind == TypeKind::Never) {
        asm_.movz(X0, 0);
        asm_.ret();
        return;
    }
    if (t->kind == TypeKind::Json) {
        asm_.b("h_rt_json_stringify");
        return;
    }
    if (t->kind != TypeKind::Array && t->kind != TypeKind::Struct &&
        t->kind != TypeKind::Enum && t->kind != TypeKind::Map &&
        t->kind != TypeKind::Set && t->kind != TypeKind::Box) {
        unsupported(SourceLoc{}, "cannot format a value of type '" + typeToString(t) + "'");
    }

    size_t frameAt = helperPrologue();
    int vSlot = allocSlot();
    stLocal(X0, vSlot);
    int accSlot = allocSlot();

    auto setAcc = [&](const std::string& s) {
        loadStringPtr(X0, s);
        stLocal(X0, accSlot);
    };
    auto appendConst = [&](const std::string& s) {
        if (s.empty()) return;
        ldLocal(X0, accSlot);
        loadStringPtr(X1, s);
        asm_.bl("h_rt_str_concat");
        stLocal(X0, accSlot);
    };
    auto loadAt = [&](int byteOff) -> int {
        int s = allocSlot();
        ldLocal(X1, vSlot);
        asm_.ldr(X0, X1, static_cast<uint32_t>(byteOff));
        stLocal(X0, s);
        return s;
    };
    auto appendValueSlot = [&](int srcSlot, const TypePtr& ft) {
        std::string sl = ensureStrHelper(ft);
        ldLocal(X0, srcSlot);
        if (sl.empty()) {
            // Never has no string helper (e.g. Array<Never> produced by
            // `a.map(|x| panic(...))`): the element can never be observed at
            // runtime, but the helper still has to assemble. Print a
            // placeholder instead of branching to an empty symbol if this
            // impossible path were ever reached.
            loadStringPtr(X0, "<never>");
        } else {
            asm_.bl(sl);
        }
        asm_.mov(X1, X0);
        ldLocal(X0, accSlot);
        asm_.bl("h_rt_str_concat");
        stLocal(X0, accSlot);
    };

    if (t->kind == TypeKind::Array) {
        TypePtr elem = t->args.empty() ? nullptr : t->args[0];
        elem = concrete(elem);
        setAcc("[");
        int lenSlot = allocSlot();
        ldLocal(X1, vSlot);
        asm_.ldr(X0, X1, 0);
        stLocal(X0, lenSlot);
        int idxSlot = allocSlot();
        asm_.movz(X0, 0);
        stLocal(X0, idxSlot);
        std::string loop = newLabel("str_arr");
        std::string done = newLabel("str_arr_done");
        std::string nocomma = newLabel("str_arr_nocomma");
        asm_.bind(loop);
        ldLocal(X1, idxSlot);
        ldLocal(X2, lenSlot);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, done);
        ldLocal(X1, idxSlot);
        asm_.cbz(X1, nocomma);
        appendConst(", ");
        asm_.bind(nocomma);
        int eSlot = allocSlot();
        ldLocal(X1, vSlot);
        ldLocal(X2, idxSlot);
        emitLoadElem(X1, X2, X0, elem);
        stLocal(X0, eSlot);
        appendValueSlot(eSlot, elem);
        ldLocal(X4, idxSlot);
        asm_.addi(X4, X4, 1);
        stLocal(X4, idxSlot);
        asm_.b(loop);
        asm_.bind(done);
        appendConst("]");
        ldLocal(X0, accSlot);
        helperEpilogue(frameAt);
        return;
    }

    if (t->kind == TypeKind::Struct) {
        auto fields = structFieldTypes(t);
        const std::string& sname = t->sdef->name;
        if (fields.empty()) {
            setAcc(sname + " {}");
            ldLocal(X0, accSlot);
            helperEpilogue(frameAt);
            return;
        }
        setAcc(sname + " {");
        for (size_t i = 0; i < fields.size(); ++i) {
            appendConst(std::string(i == 0 ? " " : ", ") + t->sdef->fields[i].name + ": ");
            int fs = allocSlot();
            ldLocal(X1, vSlot);
            emitLoadField(X1, t, static_cast<int>(i), fields[i], X0);
            stLocal(X0, fs);
            appendValueSlot(fs, fields[i]);
        }
        appendConst(" }");
        ldLocal(X0, accSlot);
        helperEpilogue(frameAt);
        return;
    }

    if (t->kind == TypeKind::Enum) {
        std::string done = newLabel("str_enum_done");
        for (size_t v = 0; v < t->edef->variants.size(); ++v) {
            std::string next = newLabel("str_enum_next");
            ldLocal(X1, vSlot);
            asm_.ldr(X2, X1, 0);
            asm_.cmpi(X2, static_cast<uint32_t>(v));
            asm_.bcond(NE, next);
            auto pts = variantPayloadTypes(t, static_cast<int>(v));
            const std::string& vname = t->edef->variants[v].name;
            if (pts.empty()) {
                setAcc(vname);
                asm_.b(done);
            } else {
                setAcc(vname + "(");
                for (size_t i = 0; i < pts.size(); ++i) {
                    if (i) appendConst(", ");
                    int ps = loadAt(static_cast<int>(8 + i * 8));
                    appendValueSlot(ps, pts[i]);
                }
                appendConst(")");
                asm_.b(done);
            }
            asm_.bind(next);
        }
        setAcc("?");
        asm_.bind(done);
        ldLocal(X0, accSlot);
        helperEpilogue(frameAt);
        return;
    }

    if (t->kind == TypeKind::Map) {
        TypePtr kt = concrete(t->args[0]), vt = concrete(t->args[1]);
        setAcc("{");
        int keysSlot = allocSlot();
        ldLocal(X0, vSlot);
        asm_.movz(X1, 0);
        asm_.bl("h_rt_map_keys");
        if (isBoolElem(kt)) emitBoolArrayFromSlots();
        stLocal(X0, keysSlot);
        int valsSlot = allocSlot();
        ldLocal(X0, vSlot);
        asm_.movz(X1, 0);
        asm_.bl("h_rt_map_values");
        if (isBoolElem(vt)) emitBoolArrayFromSlots();
        stLocal(X0, valsSlot);
        int lenSlot = allocSlot();
        ldLocal(X1, keysSlot);
        asm_.ldr(X0, X1, 0);
        stLocal(X0, lenSlot);
        int idxSlot = allocSlot();
        asm_.movz(X0, 0);
        stLocal(X0, idxSlot);
        std::string loop = newLabel("str_map");
        std::string done = newLabel("str_map_done");
        std::string nocomma = newLabel("str_map_nocomma");
        asm_.bind(loop);
        ldLocal(X1, idxSlot);
        ldLocal(X2, lenSlot);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, done);
        ldLocal(X1, idxSlot);
        asm_.cbz(X1, nocomma);
        appendConst(", ");
        asm_.bind(nocomma);
        int ks = allocSlot();
        ldLocal(X1, keysSlot);
        ldLocal(X2, idxSlot);
        emitLoadElem(X1, X2, X0, kt);
        stLocal(X0, ks);
        appendValueSlot(ks, kt);
        appendConst(": ");
        int vs = allocSlot();
        ldLocal(X1, valsSlot);
        ldLocal(X2, idxSlot);
        emitLoadElem(X1, X2, X0, vt);
        stLocal(X0, vs);
        appendValueSlot(vs, vt);
        ldLocal(X4, idxSlot);
        asm_.addi(X4, X4, 1);
        stLocal(X4, idxSlot);
        asm_.b(loop);
        asm_.bind(done);
        appendConst("}");
        ldLocal(X0, accSlot);
        helperEpilogue(frameAt);
        return;
    }

    if (t->kind == TypeKind::Set) {
        TypePtr et = t->args.empty() ? nullptr : concrete(t->args[0]);
        if (!et) unsupported(SourceLoc{}, "cannot format a Set without an element type");
        setAcc("Set([");
        int valsSlot = allocSlot();
        ldLocal(X0, vSlot);
        asm_.movz(X1, 0);
        asm_.bl("h_rt_set_values");
        if (isBoolElem(et)) emitBoolArrayFromSlots();
        stLocal(X0, valsSlot);
        int lenSlot = allocSlot();
        ldLocal(X1, valsSlot);
        asm_.ldr(X0, X1, 0);
        stLocal(X0, lenSlot);
        int idxSlot = allocSlot();
        asm_.movz(X0, 0);
        stLocal(X0, idxSlot);
        std::string loop = newLabel("str_set");
        std::string done = newLabel("str_set_done");
        std::string nocomma = newLabel("str_set_nocomma");
        asm_.bind(loop);
        ldLocal(X1, idxSlot);
        ldLocal(X2, lenSlot);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, done);
        ldLocal(X1, idxSlot);
        asm_.cbz(X1, nocomma);
        appendConst(", ");
        asm_.bind(nocomma);
        int eSlot = allocSlot();
        ldLocal(X1, valsSlot);
        ldLocal(X2, idxSlot);
        emitLoadElem(X1, X2, X0, et);
        stLocal(X0, eSlot);
        appendValueSlot(eSlot, et);
        ldLocal(X4, idxSlot);
        asm_.addi(X4, X4, 1);
        stLocal(X4, idxSlot);
        asm_.b(loop);
        asm_.bind(done);
        appendConst("])");
        ldLocal(X0, accSlot);
        helperEpilogue(frameAt);
        return;
    }

    if (t->kind == TypeKind::Box) {
        // Canonical form: Box(<payload>).
        TypePtr elem = t->args.empty() ? nullptr : concrete(t->args[0]);
        setAcc("Box(");
        int ps = loadAt(0);
        appendValueSlot(ps, elem);
        appendConst(")");
        ldLocal(X0, accSlot);
        helperEpilogue(frameAt);
        return;
    }

    loadStringPtr(X0, "");
    helperEpilogue(frameAt);
}

// ---------------------------------------------------------------------------
// `dyn Trait` trait objects
//
// Representation (heap cells from h_rt_alloc, never freed):
//   object: [0] = vtable pointer, [8] = payload (the normal 8-byte value
//               representation of the concrete type; Float stored as bits)
//   vtable: [0] = type id (unique per concrete payload type)
//           [1] = clone thunk   (x0 = payload bits -> x0 = cloned payload bits)
//           [2] = eq thunk      (x0 = a, x1 = b -> x0 = Bool; 0 = not comparable)
//           [3] = str thunk     (x0 = payload bits -> x0 = String; 0 = unprintable)
//           [4 + i] = method i: own trait methods first, then supertraits
// A vtable is built whenever a concrete value is coerced into a trait object;
// method thunks are the concrete impl method labels (a forwarding thunk is
// used only when the concrete receiver is Float, whose ABI passes `self` in
// D0 rather than X0).  The trait-object cell itself is cloned by
// h_dyn_clone, which calls vtable[1] to deep-clone the payload.
// ---------------------------------------------------------------------------

void NativeCodegen::ensureDynHelpers() {
    if (dynHelpersScheduled_) return;
    dynHelpersScheduled_ = true;
    pushWork([this]() { emitDynHelpers(); });
}

void NativeCodegen::emitDynHelpers() {
    // Identity "clone" for payload types that need no deep copy (Int, Bool,
    // Float bits, String, Unit, closures).
    asm_.bind("h_dyn_identity");
    asm_.ret();

    // h_dyn_clone(x0 = object) -> x0 = fresh object with a deep-cloned payload.
    asm_.bind("h_dyn_clone");
    {
        size_t frameAt = helperPrologue();
        int srcSlot = allocSlot();
        stLocal(X0, srcSlot);
        int vtSlot = allocSlot();
        ldLocal(X1, srcSlot);
        asm_.ldr(X2, X1, 0);
        stLocal(X2, vtSlot);
        int payloadSlot = allocSlot();
        ldLocal(X1, srcSlot);
        asm_.ldr(X0, X1, 8);
        stLocal(X0, payloadSlot);
        int fnSlot = allocSlot();
        ldLocal(X1, vtSlot);
        asm_.ldr(X1, X1, 8);  // clone thunk
        stLocal(X1, fnSlot);
        ldLocal(X0, payloadSlot);
        ldLocal(X16, fnSlot);
        asm_.blr(X16);
        int newPayloadSlot = allocSlot();
        stLocal(X0, newPayloadSlot);
        asm_.movImm(X0, 16);
        asm_.bl("h_rt_alloc");
        int dstSlot = allocSlot();
        stLocal(X0, dstSlot);
        ldLocal(X1, dstSlot);
        ldLocal(X2, vtSlot);
        asm_.str(X2, X1, 0);
        ldLocal(X2, newPayloadSlot);
        asm_.str(X2, X1, 8);
        ldLocal(X0, dstSlot);
        helperEpilogue(frameAt);
    }

    // h_dyn_eq(x0 = a, x1 = b) -> Bool.  Objects of different concrete types
    // are never equal; same-type payloads without an eq thunk cause a
    // controlled runtime panic instead of an arbitrary result.
    asm_.bind("h_dyn_eq");
    {
        size_t frameAt = helperPrologue();
        int aSlot = allocSlot();
        stLocal(X0, aSlot);
        int bSlot = allocSlot();
        stLocal(X1, bSlot);
        int vtASlot = allocSlot();
        int vtBSlot = allocSlot();
        ldLocal(X1, aSlot);
        asm_.ldr(X2, X1, 0);
        stLocal(X2, vtASlot);
        ldLocal(X1, bSlot);
        asm_.ldr(X2, X1, 0);
        stLocal(X2, vtBSlot);
        std::string same = newLabel("dyn_eq_same");
        std::string endL = newLabel("dyn_eq_end");
        ldLocal(X1, vtASlot);
        asm_.ldr(X2, X1, 0);
        ldLocal(X3, vtBSlot);
        asm_.ldr(X4, X3, 0);
        asm_.cmp(X2, X4);
        asm_.bcond(EQ, same);
        asm_.movz(X0, 0);
        asm_.b(endL);
        asm_.bind(same);
        int fnSlot = allocSlot();
        ldLocal(X1, vtASlot);
        asm_.ldr(X1, X1, 16);  // eq thunk
        std::string hasFn = newLabel("dyn_eq_hasfn");
        asm_.cbnz(X1, hasFn);
        loadStringPtr(X0, "cannot compare trait objects: concrete payload type is not "
                          "equality-comparable");
        asm_.bl("h_rt_panic");
        asm_.movz(X0, 0);
        asm_.b(endL);
        asm_.bind(hasFn);
        stLocal(X1, fnSlot);
        ldLocal(X1, aSlot);
        asm_.ldr(X0, X1, 8);
        ldLocal(X1, bSlot);
        asm_.ldr(X1, X1, 8);
        ldLocal(X16, fnSlot);
        asm_.blr(X16);
        asm_.bind(endL);
        helperEpilogue(frameAt);
    }

    // h_dyn_str(x0 = object) -> String.  Payloads without a str thunk render
    // as the literal "<unprintable>".
    asm_.bind("h_dyn_str");
    {
        size_t frameAt = helperPrologue();
        int objSlot = allocSlot();
        stLocal(X0, objSlot);
        int fnSlot = allocSlot();
        ldLocal(X1, objSlot);
        asm_.ldr(X2, X1, 0);
        asm_.ldr(X2, X2, 24);  // str thunk
        stLocal(X2, fnSlot);
        std::string hasFn = newLabel("dyn_str_hasfn");
        std::string endL = newLabel("dyn_str_end");
        asm_.cbnz(X2, hasFn);
        loadStringPtr(X0, "<unprintable>");
        asm_.b(endL);
        asm_.bind(hasFn);
        ldLocal(X1, objSlot);
        asm_.ldr(X0, X1, 8);
        ldLocal(X16, fnSlot);
        asm_.blr(X16);
        asm_.bind(endL);
        helperEpilogue(frameAt);
    }
}

std::string NativeCodegen::ensureDynMethodThunk(TraitDecl* owner, FnDecl* tm,
                                               const TypePtr& fromIn) {
    TypePtr from = concrete(fromIn);
    std::string ownerName = owner ? owner->name : std::string("?");
    std::string methodName = tm ? tm->name : std::string("?");
    std::string key = "dynm:" + ownerName + ":" + methodName + ":" + mangleType(from);
    auto it = helperLabels_.find(key);
    if (it != helperLabels_.end()) return it->second;
    std::string label = "h_dynm_" + mangleName(ownerName) + "_" + mangleName(methodName) +
                        "_" + mangleType(from);
    helperLabels_[key] = label;
    pushWork([this, owner, tm, from, label]() { emitDynMethodThunk(owner, tm, from, label); });
    return label;
}

// Forwarding thunk used when the concrete receiver is Float: the trait call
// site passes the payload in X0 (the trait object ABI treats `self` as a
// non-Float slot), while the concrete method expects `self` in D0.  The thunk
// receives the parameters in trait-object ABI order, re-stages them, and calls
// the concrete method with its own parameter types.
void NativeCodegen::emitDynMethodThunk(TraitDecl* owner, FnDecl* tm, const TypePtr& fromIn,
                                       const std::string& label) {
    if (!owner || !tm) {
        unsupported(SourceLoc{}, "internal error: invalid trait method thunk");
    }
    TypePtr from = concrete(fromIn);
    std::vector<TypePtr> implArgs;
    ImplInfo* impl = resolveTraitImplType(from, owner->name, implArgs);
    if (!impl) {
        unsupported(SourceLoc{}, "internal error: no implementation of trait '" + owner->name +
                                     "' for type '" + typeToString(from) + "'");
    }
    auto mit = impl->method_index.find(tm->name);
    if (mit == impl->method_index.end()) {
        unsupported(SourceLoc{}, "internal error: trait impl for '" + owner->name +
                                     "' lacks method '" + tm->name + "'");
    }
    int mIdx = static_cast<int>(mit->second);
    std::string concreteLabel = ensureMethod(impl, mIdx, implArgs);
    std::unordered_map<long long, TypePtr> sub;
    sub[typeParamKey(owner->owner_id, 0)] = makeDynType(owner);
    std::vector<std::string> names;
    std::vector<TypePtr> traitParamTypes;
    std::vector<TypePtr> concreteParamTypes;
    names.push_back("self");
    traitParamTypes.push_back(makeDynType(owner));
    concreteParamTypes.push_back(from);
    for (size_t i = 1; i < tm->resolved_params.size(); ++i) {
        TypePtr pt = concrete(pruneType(substituteType(tm->resolved_params[i], sub)));
        names.push_back("p" + std::to_string(i));
        traitParamTypes.push_back(pt);
        concreteParamTypes.push_back(pt);
    }
    fn_ = nullptr;
    ret_ = nullptr;
    isMain_ = false;
    envSlot_ = -1;
    subst_.clear();
    asm_.bind(label);
    size_t frameAt = emitPrologueAndParams(names, traitParamTypes);
    for (size_t i = 0; i < names.size(); ++i) {
        const VarLoc* v = lookupVar(names[i]);
        if (!v) unsupported(SourceLoc{}, "internal error: trait method thunk parameter");
        ldLocal(X16, v->slot);
        pushX(X16);
    }
    loadCallRegs(concreteParamTypes);
    asm_.bl(concreteLabel);
    asm_.addi(SP, SP, static_cast<uint32_t>(16 * names.size()));
    helperEpilogue(frameAt);
}

int NativeCodegen::emitBuildDynVtable(const TypePtr& from, TraitDecl* tr) {
    requireConcrete(from, SourceLoc{}, "trait-object payload");
    std::vector<TypePtr> implArgs;
    ImplInfo* impl = resolveTraitImplType(from, tr->name, implArgs);
    if (!impl) {
        unsupported(SourceLoc{}, "no implementation of trait '" + tr->name + "' for type '" +
                                     typeToString(from) + "'");
    }
    ensureDynHelpers();
    std::vector<DynTraitMethod> flat = flattenTraitMethods(tr);
    std::vector<TraitDecl*> ancestors = traitAncestors(tr);
    size_t nslots = 4 + flat.size() + ancestors.size();
    int vtSlot = allocSlot();
    asm_.movImm(X0, static_cast<uint64_t>(nslots * 8));
    asm_.bl("h_rt_alloc");
    stLocal(X0, vtSlot);
    // [0] type id
    ldLocal(X1, vtSlot);
    asm_.movImm(X0, dynTypeIdFor(from));
    asm_.str(X0, X1, 0);
    // [1] clone thunk
    {
        std::string cloneLbl =
            needsClone(from) ? ensureCloneHelper(from) : std::string("h_dyn_identity");
        ldLocal(X1, vtSlot);
        asm_.movAbs(X0, cloneLbl);
        asm_.str(X0, X1, 8);
    }
    // [2] equality thunk (null when the payload is not equality-comparable)
    ldLocal(X1, vtSlot);
    if (isDynComparable(from)) {
        std::string eqLbl = ensureEqHelper(from);
        asm_.movAbs(X0, eqLbl);
    } else {
        asm_.movz(X0, 0);
    }
    asm_.str(X0, X1, 16);
    // [3] str thunk (null when the payload is not printable)
    ldLocal(X1, vtSlot);
    if (isDynPrintable(from)) {
        std::string strLbl = ensureStrHelper(from);
        asm_.movAbs(X0, strLbl);
    } else {
        asm_.movz(X0, 0);
    }
    asm_.str(X0, X1, 24);
    // [4 + i] methods: own trait methods first, then inherited supertrait
    // methods (see flattenTraitMethods).
    for (size_t i = 0; i < flat.size(); ++i) {
        TraitDecl* owner = flat[i].trait;
        FnDecl* tm = flat[i].decl;
        std::vector<TypePtr> slotImplArgs;
        ImplInfo* slotImpl = impl;
        if (owner != tr) {
            slotImpl = resolveTraitImplType(from, owner->name, slotImplArgs);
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
        ldLocal(X1, vtSlot);
        asm_.movAbs(X0, mlbl);
        asm_.str(X0, X1, static_cast<uint32_t>((4 + i) * 8));
    }
    // [4 + flat.size() + i] = vtable pointer for ancestor i, enabling
    // `dyn Sub -> dyn Super` upcasts.
    for (size_t i = 0; i < ancestors.size(); ++i) {
        int ancSlot = emitBuildDynVtable(from, ancestors[i]);
        ldLocal(X1, vtSlot);
        ldLocal(X0, ancSlot);
        asm_.str(X0, X1, static_cast<uint32_t>((4 + flat.size() + i) * 8));
    }
    return vtSlot;
}

void NativeCodegen::emitDynBox(const TypePtr& fromIn, const TypePtr& dynTIn) {
    TypePtr from = concrete(fromIn);
    TypePtr dynT = concrete(dynTIn);
    if (!dynT || dynT->kind != TypeKind::Dyn || !dynT->tdef) {
        unsupported(SourceLoc{}, "internal error: trait-object coercion without a target trait");
    }
    if (!from) {
        unsupported(SourceLoc{}, "internal error: trait-object coercion without a source type");
    }
    if (from->kind == TypeKind::Dyn) {
        if (from->tdef == dynT->tdef) return;  // generic pass-through: already an object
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
        stLocal(X0, objSlot);
        int vtSlot = allocSlot();
        ldLocal(X1, objSlot);
        asm_.ldr(X2, X1, 0);
        size_t off = (4 + flattenTraitMethods(src).size() + static_cast<size_t>(aw)) * 8;
        asm_.ldr(X2, X2, static_cast<uint32_t>(off));
        stLocal(X2, vtSlot);
        int payloadSlot = allocSlot();
        ldLocal(X1, objSlot);
        asm_.ldr(X2, X1, 8);
        stLocal(X2, payloadSlot);
        asm_.movImm(X0, 16);
        asm_.bl("h_rt_alloc");
        stLocal(X0, objSlot);
        ldLocal(X1, objSlot);
        ldLocal(X2, vtSlot);
        asm_.str(X2, X1, 0);
        ldLocal(X2, payloadSlot);
        asm_.str(X2, X1, 8);
        ldLocal(X0, objSlot);
        return;
    }
    TraitDecl* tr = dynT->tdef;
    requireConcrete(from, SourceLoc{}, "trait-object payload");
    ensureDynHelpers();
    int payloadSlot = allocSlot();
    if (from->kind == TypeKind::Float) {
        asm_.fmovXD(X16, D0);
        stLocal(X16, payloadSlot);
    } else {
        if (from->kind == TypeKind::Unit) asm_.movz(X0, 0);
        stLocal(X0, payloadSlot);
    }
    int vtSlot = emitBuildDynVtable(from, tr);
    int objSlot = allocSlot();
    asm_.movImm(X0, 16);
    asm_.bl("h_rt_alloc");
    stLocal(X0, objSlot);
    ldLocal(X1, objSlot);
    ldLocal(X2, vtSlot);
    asm_.str(X2, X1, 0);
    ldLocal(X2, payloadSlot);
    asm_.str(X2, X1, 8);
    ldLocal(X0, objSlot);
}

void NativeCodegen::emitDynMethodCall(const ExprPtr& e, const TypePtr& rtIn,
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
        unsupported(e->loc, "internal error: trait '" + tr->name + "' has no method '" + name +
                                "'");
    }
    std::unordered_map<long long, TypePtr> sub;
    sub[typeParamKey(owner->owner_id, 0)] = rt;
    std::vector<TypePtr> paramTypes;
    paramTypes.push_back(rt);  // receiver payload (passed as a non-Float slot)
    for (size_t i = 1; i < tm->resolved_params.size(); ++i) {
        paramTypes.push_back(
            concrete(pruneType(substituteType(tm->resolved_params[i], sub))));
    }
    if (e->args.size() + 1 != paramTypes.size()) {
        unsupported(e->loc, "internal error: method argument mismatch for '" + name + "'");
    }
    int objSlot = allocSlot();
    evalExpr(e->a);
    stLocal(X0, objSlot);
    std::vector<int> argSlots;
    for (size_t i = 0; i < e->args.size(); ++i) {
        TypePtr pt = paramTypes[i + 1];
        int s = allocSlot();
        evalExpr(e->args[i]);
        if (pt && pt->kind == TypeKind::Float) {
            asm_.fmovXD(X16, D0);
            stLocal(X16, s);
        } else if (pt && (pt->kind == TypeKind::Unit || pt->kind == TypeKind::Never)) {
            asm_.movz(X0, 0);
            stLocal(X0, s);
        } else {
            stLocal(X0, s);
        }
        argSlots.push_back(s);
    }
    int payloadSlot = allocSlot();
    int fnSlot = allocSlot();
    ldLocal(X1, objSlot);
    asm_.ldr(X2, X1, 0);  // vtable
    asm_.ldr(X0, X1, 8);  // payload bits
    stLocal(X0, payloadSlot);
    asm_.ldr(X2, X2, static_cast<uint32_t>((4 + slot) * 8));  // method thunk
    stLocal(X2, fnSlot);
    ldLocal(X0, payloadSlot);
    pushX(X0);
    for (int s : argSlots) {
        ldLocal(X0, s);
        pushX(X0);
    }
    loadCallRegs(paramTypes);
    ldLocal(X17, fnSlot);
    asm_.blr(X17);
    asm_.addi(SP, SP, static_cast<uint32_t>(16 * paramTypes.size()));
}

// ---------------------------------------------------------------------------
// Function / method / lambda / const emission
// ---------------------------------------------------------------------------

size_t NativeCodegen::emitPrologueAndParams(const std::vector<std::string>& paramNames,
                                            const std::vector<TypePtr>& paramTypes) {
    scopes_.clear();
    loops_.clear();
    slots_ = 0;
    envSlot_ = -1;
    slotReg_.clear();
    savedRegs_.clear();
    regPool_.clear();
    promoteEnabled_ = false;
    if (fn_) {
        static const int kRegs[] = {19, 20, 21, 22, 23, 24, 25, 26, 27, 28};
        int numericPlan = 0, pointerPlan = 0;
        for (auto& pt : paramTypes) {
            if (isScalarLocalType(pt)) ++numericPlan;
            else if (isPointerLocalType(pt)) ++pointerPlan;
        }
        numericPlan += countScalarLocals(fn_->body);
        pointerPlan += countPointerLocals(fn_->body);
        if (blockUsesAddrOf(fn_->body)) {
            // Taking the address of a local requires it to live in its stack
            // slot, so skip register promotion for this function entirely.
            numericPlan = 0;
            pointerPlan = 0;
        }
        int ptrBudget = 0;
        if (numericPlan <= 10 && pointerPlan > 0) {
            ptrBudget = std::min(pointerPlan, 10 - numericPlan);
        }
        int plan = std::min(10, numericPlan) + ptrBudget;
        ptrPromoteBudget_ = ptrBudget;
        for (int i = 0; i < plan; ++i) regPool_.push_back(kRegs[i]);
        promoteEnabled_ = plan > 0;
        asm_.stpPre(X29, X30, SP, -16);
        asm_.addi(X29, SP, 0);
        size_t frameAt = asm_.emitFrameSubPlaceholder();
        for (int i = 0; i < plan; ++i) {
            int saveSlot = allocSlot();
            savedRegs_.push_back({saveSlot, kRegs[i]});
            stLocal(kRegs[i], saveSlot);
        }
        int xi = 0, di = 0;
        for (size_t i = 0; i < paramNames.size(); ++i) {
            TypePtr pt = concrete(paramTypes[i]);
            requireConcrete(pt, SourceLoc{}, "parameter '" + paramNames[i] + "'");
            int slot = allocSlot();
            declareLocal(paramNames[i], slot, pt);
            storeParamFromCall(pt, slot, i, paramNames.size(), xi, di);
        }
        return frameAt;
    }
    pushScope();
    asm_.stpPre(X29, X30, SP, -16);
    asm_.addi(X29, SP, 0);
    size_t frameAt = asm_.emitFrameSubPlaceholder();
    int xi = 0, di = 0;
    for (size_t i = 0; i < paramNames.size(); ++i) {
        TypePtr pt = concrete(paramTypes[i]);
        requireConcrete(pt, SourceLoc{}, "parameter '" + paramNames[i] + "'");
        int slot = allocSlot();
        declareLocal(paramNames[i], slot, pt);
        storeParamFromCall(pt, slot, i, paramNames.size(), xi, di);
    }
    return frameAt;
}

void NativeCodegen::finishFunction(size_t frameAt, bool mainUnitZero, const TypePtr& ret) {
    TypePtr rt = concrete(ret);
    (void)mainUnitZero;
    if (!rt || rt->kind == TypeKind::Unit) asm_.movz(X0, 0);
    asm_.bind(retLabel_);
    for (auto& sr : savedRegs_) {
        ldLocal(sr.second, sr.first);
    }
    savedRegs_.clear();
    slotReg_.clear();
    regPool_.clear();
    promoteEnabled_ = false;
    ptrPromoteBudget_ = 0;
    asm_.addi(SP, X29, 0);
    asm_.ldpPost(X29, X30, SP, 16);
    asm_.ret();
    long long frame = (static_cast<long long>(slots_) * 8 + 15) / 16 * 16;
    if (frame > 4080) {
        unsupported(fn_ ? fn_->loc : SourceLoc{},
                    "function has too many local variables for the native backend (frame > 4080 "
                    "bytes)");
    }
    asm_.patchFrameSub(frameAt, static_cast<uint32_t>(frame));
}

void NativeCodegen::emitFunction(FnDecl* fn, const std::vector<TypePtr>& typeArgs,
                                 const std::vector<long long>& constArgs,
                                 const std::string& label, bool isMain) {
    fn_ = fn;
    isMain_ = isMain;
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
    ret_ = concrete(fn->resolved_ret);
    requireConcrete(ret_, fn->loc, "return type of '" + fn->name + "'");
    retLabel_ = newLabel("ret");
    size_t dbgStart = asm_.code.size() * 4;
    asm_.bind(label);
    markLoc(fn->loc);
    std::vector<std::string> names;
    std::vector<TypePtr> ptypes;
    for (size_t i = 0; i < fn->params.size(); ++i) {
        names.push_back(fn->params[i].is_self ? "self" : fn->params[i].name);
        TypePtr pt = i < fn->resolved_params.size() ? concrete(fn->resolved_params[i]) : nullptr;
        requireConcrete(pt, fn->params[i].loc,
                        "parameter '" + fn->params[i].name + "' of '" + fn->name + "'");
        ptypes.push_back(pt);
    }
    // Shrink-wrap simple base cases of self-recursive functions: when the
    // body is a tail `if cond { simple_base } else { ...self-recursive... }`
    // with an Int/Bool-only condition and result, check the base case using
    // the raw argument registers and return without building a frame. This
    // removes prologue/epilogue and callee-saved spills from the base-case
    // calls (e.g. fib/factorial) while keeping the general path unchanged.
    bool shrinkWrapped = false;
    // The shrink-wrap fast path reads parameters straight from x0..x7 and
    // assumes parameter i lives in Xi, so it only applies when every
    // parameter is register-passed (at most 8 integer-category parameters).
    bool allIntBoolParams = !ptypes.empty() && ptypes.size() <= 8;
    for (auto& pt : ptypes) {
        TypePtr c = concrete(pt);
        if (!c || !(c->kind == TypeKind::Int || c->kind == TypeKind::Bool)) {
            allIntBoolParams = false;
            break;
        }
    }
    ExprPtr ifExpr;
    if (allIntBoolParams && fn->body && fn->body->stmts.empty() && fn->body->tail &&
        fn->body->tail->kind == Expr::Kind::If && fn->body->tail->c) {
        ifExpr = fn->body->tail;
        TypePtr rt = concrete(ret_);
        if (rt && (rt->kind == TypeKind::Int || rt->kind == TypeKind::Bool) &&
            ifExpr->block && ifExpr->block->stmts.empty() && ifExpr->block->tail) {
            auto paramIndex = [&](const ExprPtr& x) -> int {
                if (!x || x->kind != Expr::Kind::Ident) return -1;
                const std::string& nm = x->ref_name.empty() ? x->str_value : x->ref_name;
                for (size_t i = 0; i < names.size(); ++i) {
                    if (names[i] == nm) return static_cast<int>(i);
                }
                return -1;
            };
            auto isSimpleBase = [&](const ExprPtr& x) -> bool {
                if (!x) return false;
                if (x->kind == Expr::Kind::IntLit || x->kind == Expr::Kind::BoolLit) return true;
                return paramIndex(x) >= 0;
            };
            ExprPtr base = ifExpr->block->tail;
            auto containsSelfCall = [&](auto&& self, const ExprPtr& x) -> bool {
                if (!x) return false;
                if (x->kind == Expr::Kind::Call && x->a && x->a->kind == Expr::Kind::Ident) {
                    const std::string& nm = x->a->ref_name.empty() ? x->a->str_value : x->a->ref_name;
                    if (nm == fn->name) return true;
                }
                if (self(self, x->a) || self(self, x->b) || self(self, x->c)) return true;
                for (auto& arg : x->args) if (self(self, arg)) return true;
                for (auto& pr : x->pairs)
                    if (self(self, pr.first) || self(self, pr.second)) return true;
                for (auto& f : x->fields) if (self(self, f.second)) return true;
                if (x->block) {
                    for (auto& st : x->block->stmts) {
                        if (st && (self(self, st->expr) || self(self, st->target) || self(self, st->value)))
                            return true;
                        if (st && st->block) {
                            for (auto& st2 : st->block->stmts)
                                (void)st2;
                        }
                    }
                    if (self(self, x->block->tail)) return true;
                }
                return false;
            };
            // Identify a pure comparison condition over parameters and literals.
            auto paramOrLitReg = [&](const ExprPtr& x, int& reg, bool& isLit, int64_t& lit,
                                     bool& isParam, int& pidx) -> bool {
                if (!x) return false;
                if (x->kind == Expr::Kind::IntLit) {
                    isLit = true; lit = x->int_value; isParam = false; reg = -1; pidx = -1;
                    return true;
                }
                if (x->kind == Expr::Kind::Ident) {
                    int pi = paramIndex(x);
                    if (pi < 0) return false;
                    isParam = true; pidx = pi; reg = pi; isLit = false; lit = 0;
                    return true;
                }
                return false;
            };
            bool condOk = false;
            Cond normCond = EQ;
            if (ifExpr->a && ifExpr->a->kind == Expr::Kind::Binary && containsSelfCall(containsSelfCall, ifExpr->c)) {
                const std::string& op = ifExpr->a->op;
                if (op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" || op == ">=") {
                    bool lIsLit = false, lIsParam = false, rIsLit = false, rIsParam = false;
                    int lReg = -1, rReg = -1, lPidx = -1, rPidx = -1;
                    int64_t lLit = 0, rLit = 0;
                    if (paramOrLitReg(ifExpr->a->a, lReg, lIsLit, lLit, lIsParam, lPidx) &&
                        paramOrLitReg(ifExpr->a->b, rReg, rIsLit, rLit, rIsParam, rPidx) &&
                        (lIsParam || rIsParam)) {
                        Cond cond = EQ;
                        if (op == "==") cond = EQ;
                        else if (op == "!=") cond = NE;
                        else if (op == "<") cond = LT;
                        else if (op == "<=") cond = LE;
                        else if (op == ">") cond = GT;
                        else if (op == ">=") cond = GE;
                        // normalize to param OP literal/param
                        if (lIsLit && rIsParam) {
                            std::swap(lIsLit, rIsLit);
                            std::swap(lReg, rReg);
                            std::swap(lLit, rLit);
                            std::swap(lPidx, rPidx);
                            std::swap(lIsParam, rIsParam);
                            if (cond == LT) cond = GT;
                            else if (cond == LE) cond = GE;
                            else if (cond == GT) cond = LT;
                            else if (cond == GE) cond = LE;
                        }
                        if (lIsParam) {
                            if (rIsParam) {
                                asm_.cmp(lPidx, rPidx);
                            } else {
                                if (rLit >= 0 && rLit <= 4095) {
                                    asm_.cmpi(lPidx, static_cast<uint32_t>(rLit));
                                } else {
                                    asm_.movImm(X16, static_cast<uint64_t>(rLit));
                                    asm_.cmp(lPidx, X16);
                                }
                            }
                            condOk = true;
                            normCond = cond;
                        }
                    }
                }
                if (condOk && isSimpleBase(base)) {
                    std::string slow = newLabel("shrink_slow");
                    // Branch to the slow path when the condition is false.
                    Cond cinv = a64::invertCond(normCond);
                    asm_.bcond(cinv, slow);
                    if (base->kind == Expr::Kind::Ident) {
                        int pi = paramIndex(base);
                        if (pi > 0) asm_.mov(X0, pi);
                    } else if (base->kind == Expr::Kind::IntLit) {
                        asm_.movImm(X0, static_cast<uint64_t>(base->int_value));
                    } else {
                        asm_.movz(X0, base->bool_value ? 1 : 0);
                    }
                    asm_.ret();
                    asm_.bind(slow);
                    shrinkWrapped = true;
                }
            }
        }
    }
    size_t frameAt = emitPrologueAndParams(names, ptypes);
    if (shrinkWrapped) {
        evalExpr(ifExpr->c);
    } else {
        evalBlock(fn->body);
        if (fn->body && fn->body->tail) {
            TypePtr tt = concrete(fn->body->tail->type);
            if (needsClone(ret_) && tt && tt->kind != TypeKind::Never &&
                !isFreshExpr(fn->body->tail)) {
                emitCloneValue(ret_);
            }
        }
    }
    finishFunction(frameAt, isMain, ret_);
    recordDebugFunction(fn->name, label, dbgStart, fn->loc);
    fn_ = nullptr;
    subst_.clear();
}

void NativeCodegen::emitTestFunction(TestDecl* t, const std::string& label) {
    fn_ = nullptr;
    isMain_ = false;
    subst_.clear();
    ret_ = makePrimType(TypeKind::Unit);
    retLabel_ = newLabel("ret");
    asm_.bind(label);
    size_t frameAt = emitPrologueAndParams({}, {});
    evalBlock(t->body);
    finishFunction(frameAt, false, ret_);
    fn_ = nullptr;
    subst_.clear();
}

void NativeCodegen::emitTestWriteStatic(int fd, const std::string& text) {
    loadStringPtr(X1, text);
    asm_.ldur(X2, X1, -8);
    asm_.movz(X0, fd);
    asm_.bl("h_rt_write");
}

void NativeCodegen::emitTestMain() {
    // `hydrogen test` works without a user `main`; h_main is the test runner.
    // Each test runs in a worker thread (using the native thread runtime) so a
    // panic can be captured per test and reported as FAILED without killing
    // the runner.  Output format mirrors the C++ reference test harness.
    fn_ = nullptr;
    isMain_ = false;
    subst_.clear();
    ret_ = makePrimType(TypeKind::Int);
    retLabel_ = newLabel("testmain_ret");
    asm_.bind("h_main");
    size_t frameAt = emitPrologueAndParams({}, {});
    int passedSlot = allocSlot();
    int failedSlot = allocSlot();
    int closureSlot = allocSlot();
    int errSlot = allocSlot();
    asm_.movz(X0, 0);
    stLocal(X0, passedSlot);
    stLocal(X0, failedSlot);
    if (sem_.tests.empty()) {
        loadStringPtr(X0, "no tests found\n");
        asm_.bl("h_rt_print_str");
    } else {
        for (TestDecl* t : sem_.tests) {
            std::string okL = newLabel("test_ok");
            std::string nextL = newLabel("test_next");
            asm_.movImm(X0, 8);
            asm_.bl("h_rt_alloc");
            stLocal(X0, closureSlot);
            ldLocal(X1, closureSlot);
            asm_.movAbs(X2, "h_test_" + std::to_string(t->index));
            asm_.str(X2, X1, 0);
            ldLocal(X0, closureSlot);
            asm_.bl("h_rt_thread_spawn");
            asm_.bl("h_rt_thread_join_capture");
            asm_.cbz(X0, okL);
            stLocal(X0, errSlot);
            emitTestWriteStatic(2, "test " + t->name + " ... FAILED: ");
            ldLocal(X1, errSlot);
            asm_.ldur(X2, X1, -8);
            asm_.movz(X0, 2);
            asm_.bl("h_rt_write");
            emitTestWriteStatic(2, "\n");
            ldLocal(X0, failedSlot);
            asm_.addi(X0, X0, 1);
            stLocal(X0, failedSlot);
            asm_.b(nextL);
            asm_.bind(okL);
            emitTestWriteStatic(1, "test " + t->name + " ... ok\n");
            ldLocal(X0, passedSlot);
            asm_.addi(X0, X0, 1);
            stLocal(X0, passedSlot);
            asm_.bind(nextL);
        }
        ldLocal(X0, passedSlot);
        asm_.bl("h_rt_i64_to_str");
        asm_.bl("h_rt_print_str");
        emitTestWriteStatic(1, " passed, ");
        ldLocal(X0, failedSlot);
        asm_.bl("h_rt_i64_to_str");
        asm_.bl("h_rt_print_str");
        emitTestWriteStatic(1, " failed\n");
    }
    ldLocal(X0, failedSlot);
    asm_.cmpi(X0, 0);
    asm_.cset(X0, NE);
    finishFunction(frameAt, false, ret_);
    fn_ = nullptr;
    subst_.clear();
}

void NativeCodegen::emitMethod(ImplInfo* impl, int methodIdx,
                               const std::vector<TypePtr>& typeArgs,
                               const std::vector<long long>& constArgs,
                               const std::string& label) {
    MethodInfo& m = impl->methods[methodIdx];
    FnDecl* fn = m.decl;
    fn_ = fn;
    isMain_ = false;
    subst_.clear();
    const_subst_.clear();
    for (int i = 0; i < impl->type_param_count; ++i) {
        subst_[typeParamKey(impl->owner_id, i)] = concrete(typeArgs[i]);
    }
    for (size_t j = 0; j < m.method_type_params.size(); ++j) {
        int idx = impl->type_param_count + static_cast<int>(j);
        subst_[typeParamKey(impl->owner_id, idx)] = concrete(typeArgs[idx]);
    }
    for (int i = 0; i < impl->const_param_count && i < static_cast<int>(constArgs.size()); ++i) {
        ConstVal cv;
        cv.value = constArgs[i];
        const_subst_[constParamKey(impl->owner_id, i)] = cv;
    }
    ret_ = concrete(fn->resolved_ret);
    requireConcrete(ret_, fn->loc, "return type of method '" + m.name + "'");
    retLabel_ = newLabel("ret");
    size_t dbgStart = asm_.code.size() * 4;
    asm_.bind(label);
    markLoc(fn->loc);
    std::vector<std::string> names;
    std::vector<TypePtr> ptypes;
    for (size_t i = 0; i < fn->params.size(); ++i) {
        names.push_back(fn->params[i].is_self ? "self" : fn->params[i].name);
        TypePtr pt = i < fn->resolved_params.size() ? concrete(fn->resolved_params[i]) : nullptr;
        requireConcrete(pt, fn->params[i].loc,
                        "parameter '" + fn->params[i].name + "' of method '" + m.name + "'");
        ptypes.push_back(pt);
    }
    size_t frameAt = emitPrologueAndParams(names, ptypes);
    evalBlock(fn->body);
    if (fn->body && fn->body->tail) {
        TypePtr tt = concrete(fn->body->tail->type);
        if (needsClone(ret_) && tt && tt->kind != TypeKind::Never &&
            !isFreshExpr(fn->body->tail)) {
            emitCloneValue(ret_);
        }
    }
    finishFunction(frameAt, false, ret_);
    std::string dbgName = m.name;
    if (impl->sdef) dbgName = impl->sdef->name + "::" + m.name;
    else if (impl->edef) dbgName = impl->edef->name + "::" + m.name;
    recordDebugFunction(dbgName, label, dbgStart, fn->loc);
    fn_ = nullptr;
    subst_.clear();
    const_subst_.clear();
}

void NativeCodegen::emitConstAccess(ConstDecl* c) {
    TypePtr ct = concrete(c->resolved_type);
    std::string gname;
    auto git = constGlobals_.find(c->name);
    if (git == constGlobals_.end()) {
        gname = "g_const_" + mangleName(c->name);
        asm_.addGlobal(gname, 0);
        constGlobals_[c->name] = gname;
    } else {
        gname = git->second;
    }
    std::string have = newLabel("const_have");
    asm_.movAbs(X16, gname);
    asm_.ldr(X17, X16, 0);
    asm_.cbnz(X17, have);
    // First use: evaluate the initializer once, spill its 8-byte raw value to
    // a heap cell, and publish that cell through the global pointer.
    int tmp = allocSlot();
    evalExpr(c->value);
    if (isFloatT(ct)) {
        asm_.fmovXD(X16, D0);
        stLocal(X16, tmp);
    } else if (ct && ct->kind == TypeKind::Unit) {
        asm_.movz(X0, 0);
        stLocal(X0, tmp);
    } else {
        stLocal(X0, tmp);
    }
    asm_.movz(X0, 8);
    asm_.bl("h_rt_alloc");
    ldLocal(X16, tmp);
    asm_.str(X16, X0, 0);
    asm_.movAbs(X16, gname);
    asm_.str(X0, X16, 0);
    asm_.b(have);
    asm_.bind(have);
    asm_.movAbs(X16, gname);
    asm_.ldr(X17, X16, 0);
    asm_.ldr(X0, X17, 0);
    if (isFloatT(ct)) asm_.fmovDX(D0, X0);
}

void NativeCodegen::emitConstFn(ConstDecl* c, const std::string& label) {
    fn_ = nullptr;
    isMain_ = false;
    subst_.clear();
    ret_ = concrete(c->resolved_type);
    requireConcrete(ret_, c->loc, "constant '" + c->name + "'");
    retLabel_ = newLabel("cret");
    size_t dbgStart = asm_.code.size() * 4;
    asm_.bind(label);
    markLoc(c->loc);
    scopes_.clear();
    loops_.clear();
    slots_ = 0;
    envSlot_ = -1;
    pushScope();
    asm_.stpPre(X29, X30, SP, -16);
    asm_.addi(X29, SP, 0);
    size_t frameAt = asm_.emitFrameSubPlaceholder();
    evalExpr(c->value);
    finishFunction(frameAt, false, ret_);
    recordDebugFunction(c->name, label, dbgStart, c->loc);
    subst_.clear();
}

void NativeCodegen::emitLambdaBody(const ExprPtr& lambda,
                                   const std::vector<TypePtr>& paramTypes,
                                   const TypePtr& ret,
                                   const std::vector<std::string>& captureNames,
                                   const std::vector<TypePtr>& captureTypes,
                                   const std::string& label,
                                   const std::unordered_map<long long, TypePtr>& subst,
                                   const std::unordered_map<long long, ConstVal>& constSubst) {
    fn_ = nullptr;
    isMain_ = false;
    subst_ = subst;
    const_subst_ = constSubst;
    ret_ = concrete(ret);
    requireConcrete(ret_, lambda->loc, "lambda return type");
    retLabel_ = newLabel("lret");
    size_t dbgStart = asm_.code.size() * 4;
    asm_.bind(label);
    markLoc(lambda->loc);
    scopes_.clear();
    loops_.clear();
    slots_ = 0;
    envSlot_ = -1;
    slotReg_.clear();
    savedRegs_.clear();
    regPool_.clear();
    promoteEnabled_ = false;
    pushScope();
    asm_.stpPre(X29, X30, SP, -16);
    asm_.addi(X29, SP, 0);
    size_t frameAt = asm_.emitFrameSubPlaceholder();
    envSlot_ = allocSlot();
    stLocal(X8, envSlot_);
    for (size_t i = 0; i < captureNames.size(); ++i) {
        declareEnv(captureNames[i], static_cast<int>(i), concrete(captureTypes[i]));
    }
    int xi = 0, di = 0;
    for (size_t i = 0; i < paramTypes.size(); ++i) {
        TypePtr pt = concrete(paramTypes[i]);
        requireConcrete(pt, lambda->loc, "lambda parameter");
        int slot = allocSlot();
        declareLocal(lambda->lambda_params[i].name, slot, pt);
        storeParamFromCall(pt, slot, i, paramTypes.size(), xi, di);
    }
    if (lambda->lambda_is_block) {
        evalBlock(lambda->block);
        if (lambda->block && lambda->block->tail) {
            TypePtr tt = concrete(lambda->block->tail->type);
            if (needsClone(ret_) && tt && tt->kind != TypeKind::Never &&
                !isFreshExpr(lambda->block->tail)) {
                emitCloneValue(ret_);
            }
        }
    } else {
        evalOwned(lambda->lambda_body, ret_);
    }
    finishFunction(frameAt, false, ret_);
    recordDebugFunction(label, label, dbgStart, lambda->loc);
    subst_.clear();
    const_subst_.clear();
}

// ---------------------------------------------------------------------------
// Statements and control flow
// ---------------------------------------------------------------------------

void NativeCodegen::genStmt(const StmtPtr& s) {
    if (!s) return;
    markLoc(s->loc);
    switch (s->kind) {
        case Stmt::Kind::Let:
        case Stmt::Kind::Var: {
            TypePtr vt = concrete(s->resolved_type);
            requireConcrete(vt, s->loc, "variable '" + s->name + "'");
            evalOwned(s->expr, vt);
            int slot = allocSlot();
            bool ptrLocal = isPointerLocalType(vt);
            bool canPromote = promoteEnabled_ && !regPool_.empty() &&
                              (isScalarLocalType(vt) || (ptrLocal && ptrPromoteBudget_ > 0));
            int r = canPromote ? regPool_.front() : -1;
            if (r >= 0 && ptrLocal && !isScalarLocalType(vt)) --ptrPromoteBudget_;
            if (r >= 0) {
                // Move the fresh value into the promoted register before
                // declareLocal consumes it from the pool.
                if (isFloatT(vt)) {
                    asm_.fmovXD(X16, D0);
                    asm_.mov(r, X16);
                } else {
                    asm_.mov(r, X0);
                }
                regPool_.erase(regPool_.begin());
                slotReg_[slot] = r;
            } else {
                storeResultToSlot(slot, vt);
            }
            declareLocal(s->name, slot, vt);
            if (s->kind == Stmt::Kind::Var) scopes_.back()[s->name].mutableVar = true;
            break;
        }
        case Stmt::Kind::Expr:
            if (s->expr && s->expr->kind == Expr::Kind::Assign) {
                discardResult_ = true;
                evalExpr(s->expr);
                discardResult_ = false;
            } else {
                evalExpr(s->expr);
            }
            break;
        case Stmt::Kind::Assign:
            unsupported(s->loc, "internal assignment form is not supported by the native backend");
            break;
        case Stmt::Kind::Return: {
            if (s->expr) {
                evalOwned(s->expr, ret_);
            } else if (!ret_ || ret_->kind == TypeKind::Unit) {
                asm_.movz(X0, 0);
            }
            asm_.b(retLabel_);
            break;
        }
        case Stmt::Kind::Break: {
            if (loops_.empty()) unsupported(s->loc, "break outside loop");
            asm_.b(loops_.back().breakLabel);
            break;
        }
        case Stmt::Kind::Continue: {
            if (loops_.empty()) unsupported(s->loc, "continue outside loop");
            asm_.b(loops_.back().continueLabel);
            break;
        }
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
            evalBlock(s->block);
            break;
    }
}

void NativeCodegen::genBlock(const BlockPtr& b) {
    if (!b) return;
    pushScope();
    for (auto& s : b->stmts) genStmt(s);
    if (b->tail) {
        bool disc = silentBlock_ && silentRoot_ == b.get() && b->tail->kind == Expr::Kind::Assign;
        if (disc) discardResult_ = true;
        evalExpr(b->tail);
        if (disc) discardResult_ = false;
    } else if (!silentBlock_) {
        asm_.movz(X0, 0);
    }
    popScope();
}

void NativeCodegen::evalBlock(const BlockPtr& b) { genBlock(b); }

void NativeCodegen::emitLoopBody(const BlockPtr& b) {
    bool old = silentBlock_;
    const Block* oldRoot = silentRoot_;
    silentBlock_ = true;
    silentRoot_ = b.get();
    genBlock(b);
    silentRoot_ = oldRoot;
    silentBlock_ = old;
}

void NativeCodegen::evalWhile(const StmtPtr& s) {
    if (tryEmitClosedFormWhile(s)) return;
    emitWhileGeneric(s);
}

void NativeCodegen::emitWhileGeneric(const StmtPtr& s) {
    // Loop inversion: test once before entering, then test at the bottom.
    // This saves one unconditional branch per iteration while preserving
    // condition side effects/short-circuiting and break/continue semantics
    // (continue jumps to the bottom condition test).
    std::string head = newLabel("while_body");
    std::string bottom = newLabel("while_cond");
    std::string end = newLabel("endwhile");
    if (!emitCondBranch(s->expr, end, false)) {
        evalExpr(s->expr);
        asm_.cbz(X0, end);
    }
    asm_.bind(head);
    loops_.push_back({end, bottom});
    emitLoopBody(s->block);
    loops_.pop_back();
    asm_.bind(bottom);
    markLoc(s->loc);
    if (!emitCondBranch(s->expr, head, true)) {
        evalExpr(s->expr);
        asm_.cbnz(X0, head);
    }
    asm_.bind(end);
}

// Closed-form reduction of simple counting/summation loops:
//   while i <= N { s += i; i += 1 }   (or i < N)
// where N is immutable and the body only updates s and i. Computes the
// wrapped sum in O(1) using exact modulo-2^64 arithmetic (matching Int wrap
// semantics), and falls back to the generic loop for the one case where the
// induction variable would wrap (inclusive bound == INT64_MAX).
bool NativeCodegen::tryEmitClosedFormWhile(const StmtPtr& s) {
    if (!s || !s->expr || !s->block) return false;
    ExprPtr cond = s->expr;
    if (cond->kind != Expr::Kind::Binary) return false;
    if (cond->op != "<=" && cond->op != "<") return false;
    bool inclusive = cond->op == "<=";
    auto identName = [](const ExprPtr& x) -> std::string {
        if (!x || x->kind != Expr::Kind::Ident) return "";
        return x->ref_name.empty() ? x->str_value : x->ref_name;
    };
    std::string iName = identName(cond->a);
    if (iName.empty()) return false;
    // bound: immutable local or Int literal
    bool boundLit = false;
    int64_t boundVal = 0;
    std::string nName;
    if (cond->b && cond->b->kind == Expr::Kind::IntLit) {
        boundLit = true;
        boundVal = cond->b->int_value;
    } else {
        nName = identName(cond->b);
        if (nName.empty()) return false;
    }
    // body must be exactly two assignments: s += i; i += 1
    std::vector<ExprPtr> seq;
    for (auto& st : s->block->stmts) {
        if (!st || st->kind != Stmt::Kind::Expr || !st->expr) return false;
        seq.push_back(st->expr);
    }
    if (s->block->tail) seq.push_back(s->block->tail);
    if (seq.size() != 2) return false;
    if (seq[0]->kind != Expr::Kind::Assign || seq[1]->kind != Expr::Kind::Assign) return false;
    std::string sName = identName(seq[0]->a);
    if (sName.empty()) return false;
    auto isIdent = [&](const ExprPtr& x, const std::string& nm) {
        return identName(x) == nm;
    };
    auto isPlusPair = [&](const ExprPtr& x, const std::string& an, const std::string& bn) {
        if (!x || x->kind != Expr::Kind::Binary || x->op != "+") return false;
        return (isIdent(x->a, an) && isIdent(x->b, bn)) ||
               (isIdent(x->a, bn) && isIdent(x->b, an));
    };
    auto isPlusIdentLit1 = [&](const ExprPtr& x, const std::string& nm) {
        if (!x || x->kind != Expr::Kind::Binary || x->op != "+") return false;
        auto litOne = [](const ExprPtr& y) {
            return y && y->kind == Expr::Kind::IntLit && y->int_value == 1;
        };
        return (isIdent(x->a, nm) && litOne(x->b)) || (litOne(x->a) && isIdent(x->b, nm));
    };
    // first assignment: s += i  or  s = s + i
    bool firstOk = false;
    if (seq[0]->op == "+=" && isIdent(seq[0]->b, iName)) firstOk = true;
    else if (seq[0]->op == "=" && isPlusPair(seq[0]->b, sName, iName)) firstOk = true;
    if (!firstOk) return false;
    // second assignment: i += 1 or i = i + 1
    if (!isIdent(seq[1]->a, iName)) return false;
    bool secondOk = false;
    if (seq[1]->op == "+=" && seq[1]->b && seq[1]->b->kind == Expr::Kind::IntLit &&
        seq[1]->b->int_value == 1) {
        secondOk = true;
    } else if (seq[1]->op == "=" && isPlusIdentLit1(seq[1]->b, iName)) {
        secondOk = true;
    }
    if (!secondOk) return false;
    if (sName == iName || sName == nName || iName == nName) return false;
    const VarLoc* sv = lookupVar(sName);
    const VarLoc* iv = lookupVar(iName);
    const VarLoc* nv = boundLit ? nullptr : lookupVar(nName);
    if (!sv || !iv || sv->isEnv || iv->isEnv) return false;
    TypePtr st = concrete(sv->type), it = concrete(iv->type);
    if (!st || st->kind != TypeKind::Int || !it || it->kind != TypeKind::Int) return false;
    if (!boundLit) {
        if (!nv || nv->isEnv || nv->mutableVar) return false;
        TypePtr nt = concrete(nv->type);
        if (!nt || nt->kind != TypeKind::Int) return false;
    }
    // Emit O(1) closed form with runtime guards and a generic slow path for
    // the wrap case (inclusive bound == INT64_MAX). Scratch: x0..x6.
    std::string end = newLabel("cfs_end");
    std::string slow = newLabel("cfs_slow");
    std::string even = newLabel("cfs_even");
    std::string tdone = newLabel("cfs_tdone");
    if (boundLit) asm_.movImm(X1, static_cast<uint64_t>(boundVal));
    else ldLocal(X1, nv->slot);
    ldLocal(X0, iv->slot);
    asm_.cmp(X0, X1);
    asm_.bcond(inclusive ? GT : GE, end);
    if (inclusive) {
        asm_.movImm(X2, 0x7fffffffffffffffULL);
        asm_.cmp(X1, X2);
        asm_.bcond(EQ, slow);
    }
    // count in X2: (N - i) [+1 for inclusive]
    asm_.sub(X2, X1, X0);
    if (inclusive) asm_.addi(X2, X2, 1);
    // term1 = count * i in X3
    asm_.mul(X3, X2, X0);
    // term2 = count*(count-1)/2 mod 2^64 in X4 (divide an even factor first)
    asm_.movz(X4, 1);
    asm_.and_(X5, X2, X4);
    asm_.cbz(X5, even);
    asm_.subi(X6, X2, 1);
    asm_.lsrv(X6, X6, X4);   // (count - 1) >> 1
    asm_.mul(X4, X2, X6);
    asm_.b(tdone);
    asm_.bind(even);
    asm_.lsrv(X5, X2, X4);   // count >> 1
    asm_.subi(X6, X2, 1);
    asm_.mul(X4, X5, X6);
    asm_.bind(tdone);
    ldLocal(X5, sv->slot);
    asm_.add(X4, X3, X4);
    asm_.add(X4, X4, X5);
    stLocal(X4, sv->slot);
    if (inclusive) {
        asm_.addi(X0, X1, 1);
        stLocal(X0, iv->slot);
    } else {
        stLocal(X1, iv->slot);
    }
    asm_.b(end);
    asm_.bind(slow);
    emitWhileGeneric(s);
    asm_.bind(end);
    return true;
}

void NativeCodegen::evalLoop(const StmtPtr& s) {
    std::string head = newLabel("loop");
    std::string end = newLabel("endloop");
    asm_.bind(head);
    loops_.push_back({end, head});
    emitLoopBody(s->block);
    loops_.pop_back();
    asm_.b(head);
    asm_.bind(end);
}

void NativeCodegen::evalFor(const StmtPtr& s) {
    pushScope();
    if (s->iter_expr && s->iter_expr->kind == Expr::Kind::Range) {
        ExprPtr re = s->iter_expr;
        int iSlot = allocSlot();
        declareLocal(s->iter_name, iSlot, makePrimType(TypeKind::Int));
        evalExpr(re->a);
        stLocal(X0, iSlot);
        // Optimized path: loop variable and an immutable local/literal bound
        // live in registers. The iterator is immutable (sema enforces), so
        // the bound need not be copied and the loop can be rotated.
        int iReg = -1;
        auto itI = slotReg_.find(iSlot);
        if (itI != slotReg_.end()) iReg = itI->second;
        int endReg = -1;
        bool endSmallImm = false;
        int64_t endImmVal = 0;
        if (re->b && re->b->kind == Expr::Kind::IntLit && re->b->int_value >= 0 &&
            re->b->int_value <= 4095) {
            endSmallImm = true;
            endImmVal = re->b->int_value;
        } else if (re->b && re->b->kind == Expr::Kind::Ident) {
            const VarLoc* ev = lookupVar(re->b->ref_name.empty() ? re->b->str_value : re->b->ref_name);
            if (ev && !ev->isEnv && !ev->mutableVar) {
                TypePtr et = concrete(ev->type);
                if (et && et->kind == TypeKind::Int) {
                    auto itE = slotReg_.find(ev->slot);
                    if (itE != slotReg_.end()) endReg = itE->second;
                }
            }
        }
        std::string head = newLabel("for");
        std::string inc = newLabel("forinc");
        std::string end = newLabel("endfor");
        if (iReg >= 0 && (endReg >= 0 || endSmallImm)) {
            auto cmpBranch = [&](a64::Cond c, const std::string& target) {
                if (endReg >= 0) {
                    asm_.cmp(iReg, endReg);
                } else {
                    asm_.cmpi(iReg, static_cast<uint32_t>(endImmVal));
                }
                asm_.bcond(c, target);
            };
            // guard: exit immediately when the range is empty
            cmpBranch(re->inclusive ? GT : GE, end);
            asm_.bind(head);
            loops_.push_back({end, inc});
            emitLoopBody(s->block);
            loops_.pop_back();
            asm_.bind(inc);
            markLoc(s->loc);
            if (re->inclusive) {
                // Avoid overflowing at INT64_MAX: stop when i == end.
                cmpBranch(EQ, end);
                asm_.addi(iReg, iReg, 1);
                asm_.b(head);
            } else {
                asm_.addi(iReg, iReg, 1);
                cmpBranch(LT, head);
            }
            asm_.bind(end);
        } else {
            int endSlot = allocSlot();
            evalExpr(re->b);
            stLocal(X0, endSlot);
            ldLocal(X0, iSlot);
            ldLocal(X1, endSlot);
            asm_.cmp(X0, X1);
            asm_.bcond(re->inclusive ? GT : GE, end);
            asm_.bind(head);
            loops_.push_back({end, inc});
            emitLoopBody(s->block);
            loops_.pop_back();
            asm_.bind(inc);
            markLoc(s->loc);
            if (re->inclusive) {
                ldLocal(X0, iSlot);
                ldLocal(X1, endSlot);
                asm_.cmp(X0, X1);
                asm_.bcond(EQ, end);
            }
            ldLocal(X0, iSlot);
            asm_.addi(X0, X0, 1);
            stLocal(X0, iSlot);
            if (re->inclusive) {
                asm_.b(head);
            } else {
                ldLocal(X0, iSlot);
                ldLocal(X1, endSlot);
                asm_.cmp(X0, X1);
                asm_.bcond(LT, head);
            }
            asm_.bind(end);
        }
    } else {
        TypePtr it = concrete(s->iter_expr ? s->iter_expr->type : nullptr);
        if (!it) unsupported(s->loc, "cannot determine for-loop iterable type");
        if (it->kind == TypeKind::Array) {
            TypePtr elemT = concrete(s->iter_type);
            requireConcrete(elemT, s->loc, "for-loop element");
            evalExpr(s->iter_expr);
            int arrSlot = allocSlot();
            stLocal(X0, arrSlot);
            int idxSlot = allocSlot();
            asm_.movz(X0, 0);
            stLocal(X0, idxSlot);
            int varSlot = allocSlot();
            declareLocal(s->iter_name, varSlot, elemT);
            std::string head = newLabel("forarr");
            std::string inc = newLabel("forarrinc");
            std::string end = newLabel("endforarr");
            asm_.bind(head);
            ldLocal(X0, idxSlot);
            ldLocal(X1, arrSlot);
            asm_.ldr(X2, X1, 0);
            asm_.cmp(X0, X2);
            asm_.bcond(GE, end);
            emitLoadElem(X1, X0, X2, elemT);
            stLocal(X2, varSlot);
            loops_.push_back({end, inc});
            emitLoopBody(s->block);
            loops_.pop_back();
            asm_.bind(inc);
            markLoc(s->loc);
            ldLocal(X0, idxSlot);
            asm_.addi(X0, X0, 1);
            stLocal(X0, idxSlot);
            asm_.b(head);
            asm_.bind(end);
            asm_.movz(X0, 0);
        } else if (it->kind == TypeKind::String) {
            evalExpr(s->iter_expr);
            int strSlot = allocSlot();
            stLocal(X0, strSlot);
            int lenSlot = allocSlot();
            asm_.ldur(X1, X0, -8);
            stLocal(X1, lenSlot);
            int idxSlot = allocSlot();
            asm_.movz(X0, 0);
            stLocal(X0, idxSlot);
            int varSlot = allocSlot();
            declareLocal(s->iter_name, varSlot, makePrimType(TypeKind::String));
            int byteSlot = allocSlot();
            std::string head = newLabel("forstr");
            std::string inc = newLabel("forstrinc");
            std::string end = newLabel("endforstr");
            asm_.bind(head);
            ldLocal(X0, idxSlot);
            ldLocal(X1, lenSlot);
            asm_.cmp(X0, X1);
            asm_.bcond(GE, end);
            ldLocal(X1, strSlot);
            asm_.add(X1, X1, X0);
            asm_.ldrb(X2, X1, 0);
            stLocal(X2, byteSlot);
            asm_.movz(X0, 9);
            asm_.bl("h_rt_alloc");
            asm_.movz(X1, 1);
            asm_.str(X1, X0, 0);
            ldLocal(X1, byteSlot);
            asm_.strb(X1, X0, 8);
            asm_.addi(X0, X0, 8);
            stLocal(X0, varSlot);
            loops_.push_back({end, inc});
            emitLoopBody(s->block);
            loops_.pop_back();
            asm_.bind(inc);
            markLoc(s->loc);
            ldLocal(X0, idxSlot);
            asm_.addi(X0, X0, 1);
            stLocal(X0, idxSlot);
            asm_.b(head);
            asm_.bind(end);
            asm_.movz(X0, 0);
        } else if (it->kind == TypeKind::Iterator) {
            // The iterable is evaluated once into a loop-local iterator value
            // (places are deep-cloned, fresh iterator values moved) and each
            // iteration calls the node's next_fn. `break`/`continue` jump to
            // the same labels as the other for forms.
            TypePtr elemT = concrete(s->iter_type);
            requireConcrete(elemT, s->loc, "for-loop element");
            evalOwned(s->iter_expr, it);
            int iterSlot = allocSlot();
            stLocal(X0, iterSlot);
            int varSlot = allocSlot();
            declareLocal(s->iter_name, varSlot, elemT);
            std::string head = newLabel("forit");
            std::string inc = newLabel("foritinc");
            std::string end = newLabel("endforit");
            asm_.bind(head);
            emitIterNextCall(iterSlot);
            asm_.cbz(X1, end);
            stLocal(X0, varSlot);
            loops_.push_back({end, inc});
            emitLoopBody(s->block);
            loops_.pop_back();
            asm_.bind(inc);
            markLoc(s->loc);
            asm_.b(head);
            asm_.bind(end);
            asm_.movz(X0, 0);
        } else {
            unsupported(s->loc, "for loops over type '" + typeToString(it) +
                                    "' are not supported by the native backend yet");
        }
    }
    popScope();
}

void NativeCodegen::emitStringAt(const ExprPtr& base, const ExprPtr& idxExpr) {
    evalExpr(base);
    pushX(X0);
    evalExpr(idxExpr);
    popX(X1);  // X0=idx, X1=str ptr
    std::string ok = newLabel("stridx_ok");
    asm_.ldur(X2, X1, -8);
    asm_.cmp(X0, X2);
    asm_.bcond(CC, ok);
    panicString("string index out of bounds");
    asm_.bind(ok);
    asm_.add(X1, X1, X0);
    asm_.ldrb(X2, X1, 0);
    pushX(X2);
    asm_.movz(X0, 9);
    asm_.bl("h_rt_alloc");
    asm_.movz(X1, 1);
    asm_.str(X1, X0, 0);
    popX(X2);
    asm_.strb(X2, X0, 8);
    asm_.addi(X0, X0, 8);
}

// ---------------------------------------------------------------------------
// Expressions
// ---------------------------------------------------------------------------

bool NativeCodegen::isFreshExpr(const ExprPtr& e) const {
    if (!e) return true;
    // A coerced trait object is a freshly allocated cell whose payload was
    // already cloned (when the source was a borrowed place) by evalExpr.
    if (e->coerce_from) return true;
    switch (e->kind) {
        case Expr::Kind::IntLit:
        case Expr::Kind::FloatLit:
        case Expr::Kind::BoolLit:
        case Expr::Kind::StringLit:
        case Expr::Kind::ArrayLit:
        case Expr::Kind::MapLit:
        case Expr::Kind::SetLit:
        case Expr::Kind::Lambda:
        case Expr::Kind::StructInit:
        case Expr::Kind::Call:
        case Expr::Kind::MethodCall:
        case Expr::Kind::Cast:
        case Expr::Kind::Binary:
        case Expr::Kind::Assign:
        case Expr::Kind::Try:
        case Expr::Kind::Range:
            return true;
        case Expr::Kind::Unary:
            // A dereference of a raw pointer borrows the pointee memory, so
            // aggregate values must be cloned by evalOwned like other places.
            if (e->op == "*") return !needsClone(e->type);
            return true;
        case Expr::Kind::Ident:
            return e->ref_kind == RefKind::EnumCtor || e->ref_kind == RefKind::BuiltinConst;
        case Expr::Kind::Block:
            return e->block && e->block->tail ? isFreshExpr(e->block->tail) : true;
        case Expr::Kind::Index:
            return concrete(e->type) && concrete(e->type)->kind == TypeKind::String;
        case Expr::Kind::Field:
        case Expr::Kind::If:
        case Expr::Kind::Match:
        default:
            return false;
    }
}

void NativeCodegen::evalOwned(const ExprPtr& e, const TypePtr& t) {
    evalExpr(e);
    TypePtr ct = concrete(t);
    if (!ct || !needsClone(ct)) return;
    TypePtr et = e ? concrete(e->type) : nullptr;
    if (et && et->kind == TypeKind::Never) return;
    if (!isFreshExpr(e)) emitCloneValue(ct);
}

void NativeCodegen::evalExpr(const ExprPtr& e) {
    if (!e) return;
    markLoc(e->loc);
    if (e->coerce_from) {
        // Evaluate the operand as its concrete source type, deep-clone a
        // borrowed payload so the trait object owns its value, then box it.
        TypePtr savedType = e->type;
        TypePtr from = concrete(e->coerce_from);
        TypePtr savedFrom = e->coerce_from;
        if (!from) {
            unsupported(e->loc, "internal error: trait-object coercion with an unresolved "
                                "source type");
        }
        e->type = from;
        e->coerce_from = nullptr;
        bool fresh = isFreshExpr(e);
        evalExprCore(e);
        e->coerce_from = savedFrom;
        e->type = savedType;
        if (from->kind != TypeKind::Dyn && needsClone(from) && !fresh) {
            emitCloneValue(from);
        }
        emitDynBox(from, savedType);
        return;
    }
    evalExprCore(e);
}

void NativeCodegen::evalExprCore(const ExprPtr& e) {
    if (!e) return;
    switch (e->kind) {
        case Expr::Kind::IntLit:
            asm_.movImm(X0, static_cast<uint64_t>(e->int_value));
            break;
        case Expr::Kind::FloatLit: {
            uint64_t bits = 0;
            std::memcpy(&bits, &e->float_value, 8);
            asm_.movImm(X0, bits);
            asm_.fmovDX(D0, X0);
            break;
        }
        case Expr::Kind::BoolLit:
            asm_.movz(X0, e->bool_value ? 1 : 0);
            break;
        case Expr::Kind::StringLit:
            loadStringPtr(X0, e->str_value);
            break;
        case Expr::Kind::Ident: {
            switch (e->ref_kind) {
                case RefKind::Local: {
                    const VarLoc* v = lookupVar(e->ref_name.empty() ? e->str_value : e->ref_name);
                    if (!v) {
                        unsupported(e->loc, "internal error: unknown local '" +
                                                (e->ref_name.empty() ? e->str_value : e->ref_name) +
                                                "'");
                    }
                    bool isFloat = isFloatT(e->type);
                    if (v->isEnv) {
                        ldLocal(X0, envSlot_);
                        asm_.ldr(X0, X0, static_cast<uint32_t>(v->envIndex * 8));
                        if (isFloat) asm_.fmovDX(D0, X0);
                    } else {
                        loadSlotToResult(v->slot, e->type);
                    }
                    break;
                }
                case RefKind::Const: {
                    auto it = sem_.consts.find(e->ref_name);
                    if (it == sem_.consts.end()) {
                        unsupported(e->loc, "internal error: unknown constant '" + e->ref_name + "'");
                    }
                    emitConstAccess(it->second);
                    break;
                }
                case RefKind::ConstParam: {
                    auto cit = const_subst_.find(
                        constParamKey(e->const_param_owner, e->const_param_index));
                    if (cit == const_subst_.end()) {
                        unsupported(e->loc,
                                    "internal error: unresolved const generic parameter '" +
                                        (e->ref_name.empty() ? e->str_value : e->ref_name) + "'");
                    }
                    asm_.movImm(X0, static_cast<uint64_t>(cit->second.value));
                    break;
                }
                case RefKind::BuiltinConst: {
                    if (e->ref_name.rfind("Ordering::", 0) == 0) {
                        int ov = -1;
                        if (orderingConstantValue(e, &ov)) {
                            asm_.movImm(X0, static_cast<uint64_t>(ov));
                            break;
                        }
                        unsupported(e->loc, "internal error: unknown Ordering constant '" +
                                                e->ref_name + "'");
                    }
                    double pi = 3.14159265358979323846;
                    uint64_t bits = 0;
                    std::memcpy(&bits, &pi, 8);
                    asm_.movImm(X0, bits);
                    asm_.fmovDX(D0, X0);
                    break;
                }
                case RefKind::EnumCtor: {
                    TypePtr et = concrete(e->type);
                    if (!et || et->kind != TypeKind::Enum || !et->edef) {
                        unsupported(e->loc, "internal error: enum constructor without enum type");
                    }
                    emitEnumCtor(et->edef, e->ref_variant, et, {}, e->loc);
                    break;
                }
                case RefKind::Function: {
                    auto it = sem_.functions.find(e->ref_name.empty() ? e->str_value : e->ref_name);
                    if (it == sem_.functions.end()) {
                        unsupported(e->loc, "internal error: unknown function '" + e->str_value + "'");
                    }
                    FnDecl* fn = it->second;
                    std::vector<TypePtr> targs;
                    for (auto& a : e->ref_type_args) targs.push_back(concrete(a));
                    std::string flabel = ensureFunction(fn, targs);
                    int slot = allocSlot();
                    asm_.movImm(X0, 8);
                    asm_.bl("h_rt_alloc");
                    asm_.movAbs(X1, flabel);
                    asm_.str(X1, X0, 0);
                    stLocal(X0, slot);
                    ldLocal(X0, slot);
                    break;
                }
                default:
                    unsupported(e->loc, "this identifier use is not supported by the native backend: '" +
                                            e->str_value + "'");
            }
            break;
        }
        case Expr::Kind::Unary:
            evalUnary(e);
            break;
        case Expr::Kind::Binary:
            evalBinary(e);
            break;
        case Expr::Kind::Cast:
            evalExpr(e->a);
            break;
        case Expr::Kind::Assign:
            evalAssign(e);
            break;
        case Expr::Kind::Call:
            evalCall(e);
            break;
        case Expr::Kind::MethodCall:
            evalMethodCall(e);
            break;
        case Expr::Kind::Field: {
            TypePtr bt = concrete(e->a->type);
            if (!bt || bt->kind != TypeKind::Struct || !bt->sdef) {
                unsupported(e->loc, "field access is only supported on struct values");
            }
            int idx = -1;
            for (size_t i = 0; i < bt->sdef->fields.size(); ++i) {
                if (bt->sdef->fields[i].name == e->op) { idx = static_cast<int>(i); break; }
            }
            if (idx < 0) unsupported(e->loc, "unknown struct field '" + e->op + "'");
            evalExpr(e->a);
            emitLoadField(X0, bt, idx, e->type, X0);
            if (isFloatT(e->type)) asm_.fmovDX(D0, X0);
            break;
        }
        case Expr::Kind::Index:
            evalIndex(e);
            break;
        case Expr::Kind::ArrayLit:
            evalArrayLit(e);
            break;
        case Expr::Kind::MapLit:
            evalMapLit(e);
            break;
        case Expr::Kind::SetLit:
            evalSetLit(e);
            break;
        case Expr::Kind::Block:
            evalBlock(e->block);
            break;
        case Expr::Kind::If:
            evalIf(e);
            break;
        case Expr::Kind::Lambda:
            evalLambda(e);
            break;
        case Expr::Kind::Match:
            evalMatch(e);
            break;
        case Expr::Kind::Range:
            unsupported(e->loc, "range expressions are only supported directly in for loops");
            break;
        case Expr::Kind::Try:
            evalTry(e);
            break;
        case Expr::Kind::StructInit:
            evalStructInit(e);
            break;
    }
}

// ---------------------------------------------------------------------------
// Operators and assignment
// ---------------------------------------------------------------------------

void NativeCodegen::evalUnary(const ExprPtr& e) {
    if (e->op == "*") {
        evalExpr(e->a);
        TypePtr pt = concrete(e->type);
        emitLoadPtrValue(pt);
        return;
    }
    TypePtr ot = concrete(e->a->type);
    evalExpr(e->a);
    if (!ot || ot->kind == TypeKind::Never) {
        asm_.movz(X0, 0);
        return;
    }
    if (e->op == "-") {
        if (ot->kind == TypeKind::Float) asm_.fneg(D0, D0);
        else asm_.neg(X0, X0);
    } else if (e->op == "!") {
        asm_.cmpi(X0, 0);
        asm_.cset(X0, EQ);
    } else if (e->op == "~") {
        asm_.mvn(X0, X0);
    } else {
        unsupported(e->loc, "unary operator '" + e->op + "' is not supported by the native backend");
    }
}

void NativeCodegen::applyBinaryOp(const std::string& op, const TypePtr& operandType) {
    TypePtr t = concrete(operandType);
    if (t && t->kind == TypeKind::Float) {
        if (op == "+") asm_.fadd(D0, D1, D0);
        else if (op == "-") asm_.fsub(D0, D1, D0);
        else if (op == "*") asm_.fmul(D0, D1, D0);
        else if (op == "/") asm_.fdiv(D0, D1, D0);
        else if (op == "%") {
            std::string fl = ensureFmodHelper();
            asm_.fmovXD(X0, D1);
            asm_.fmovXD(X1, D0);
            asm_.bl(fl);
            asm_.fmovDX(D0, X0);
        } else {
            unsupported(SourceLoc{}, "float operator '" + op + "' is not supported by the native backend");
        }
        return;
    }
    if (t && t->kind == TypeKind::String) {
        if (op == "+") {
            asm_.mov(X2, X0);
            asm_.mov(X0, X1);
            asm_.mov(X1, X2);
            asm_.bl("h_rt_str_concat");
        } else {
            unsupported(SourceLoc{}, "string operator '" + op + "' is not supported by the native backend");
        }
        return;
    }
    // Int operations: lhs in X1, rhs in X0, result in X0.
    if (op == "+") asm_.add(X0, X1, X0);
    else if (op == "-") asm_.sub(X0, X1, X0);
    else if (op == "*") asm_.mul(X0, X1, X0);
    else if (op == "/") {
        std::string ok = newLabel("divok");
        asm_.cbnz(X0, ok);
        panicString("division by zero");
        asm_.bind(ok);
        asm_.sdiv(X0, X1, X0);
    } else if (op == "%") {
        std::string ok = newLabel("modok");
        asm_.cbnz(X0, ok);
        panicString("modulo by zero");
        asm_.bind(ok);
        asm_.sdiv(X16, X1, X0);
        asm_.msub(X0, X16, X0, X1);
    } else if (op == "&") asm_.and_(X0, X1, X0);
    else if (op == "|") asm_.orr(X0, X1, X0);
    else if (op == "^") asm_.eor(X0, X1, X0);
    else if (op == "<<" || op == ">>") {
        std::string ok = newLabel("shiftok");
        asm_.cmpi(X0, 64);
        asm_.bcond(CC, ok);
        panicString("shift count out of range (expected 0..63)");
        asm_.bind(ok);
        if (op == "<<") asm_.lslv(X0, X1, X0);
        else asm_.asrv(X0, X1, X0);
    } else {
        unsupported(SourceLoc{}, "operator '" + op + "' is not supported by the native backend");
    }
}

// Fast paths for comparisons/arithmetic on scalar locals that were promoted
// to callee-saved registers, plus small intra-block condition fusion.

namespace {
struct FastIntOpnd {
    int kind = -1;  // 0 = promoted reg, 1 = stack slot, 2 = immediate
    int reg = -1;
    int slot = -1;
    int64_t imm = 0;
};

bool fastOpCond(const std::string& op, a64::Cond& out) {
    if (op == "==") { out = a64::EQ; return true; }
    if (op == "!=") { out = a64::NE; return true; }
    if (op == "<") { out = a64::LT; return true; }
    if (op == "<=") { out = a64::LE; return true; }
    if (op == ">") { out = a64::GT; return true; }
    if (op == ">=") { out = a64::GE; return true; }
    return false;
}

}  // namespace

bool NativeCodegen::emitFastIntCompare(const ExprPtr& e, const std::string& op) {
    a64::Cond cond;
    if (!fastOpCond(op, cond)) return false;
    TypePtr lt = concrete(e->a ? e->a->type : nullptr);
    TypePtr rt = concrete(e->b ? e->b->type : nullptr);
    if (!lt || !rt) return false;
    if (!(lt->kind == TypeKind::Int || lt->kind == TypeKind::Bool)) return false;
    if (!(rt->kind == TypeKind::Int || rt->kind == TypeKind::Bool)) return false;
    auto get = [&](const ExprPtr& x, FastIntOpnd& o) -> bool {
        if (!x) return false;
        if (x->kind == Expr::Kind::IntLit) {
            o.kind = 2; o.imm = x->int_value; return true;
        }
        if (x->kind == Expr::Kind::BoolLit) {
            o.kind = 2; o.imm = x->bool_value ? 1 : 0; return true;
        }
        if (x->kind == Expr::Kind::Ident) {
            const VarLoc* v = lookupVar(x->ref_name.empty() ? x->str_value : x->ref_name);
            if (!v || v->isEnv) return false;
            TypePtr vt = concrete(v->type);
            if (!vt || !(vt->kind == TypeKind::Int || vt->kind == TypeKind::Bool)) return false;
            auto it = slotReg_.find(v->slot);
            if (it != slotReg_.end()) {
                o.kind = 0; o.reg = it->second;
            } else {
                o.kind = 1; o.slot = v->slot;
            }
            return true;
        }
        return false;
    };
    FastIntOpnd L, R;
    if (!get(e->a, L) || !get(e->b, R)) return false;
    auto materialize = [&](const FastIntOpnd& o, int tmp) -> int {
        if (o.kind == 0) return o.reg;
        if (o.kind == 1) {
            ldLocal(tmp, o.slot);
            return tmp;
        }
        if (o.kind == 2) {
            if (o.imm >= 0 && o.imm <= 4095 && tmp != X16) {
                asm_.movImm(tmp, static_cast<uint64_t>(o.imm));
            } else {
                asm_.movImm(tmp, static_cast<uint64_t>(o.imm));
            }
            return tmp;
        }
        return tmp;
    };
    // Fast compare with immediate RHS.
    if (L.kind == 0 && R.kind == 2 && R.imm >= 0 && R.imm <= 4095) {
        asm_.cmpi(L.reg, static_cast<uint32_t>(R.imm));
        asm_.cset(X0, cond);
        return true;
    }
    int lr = materialize(L, X16);
    int rr;
    if (R.kind == 0) rr = R.reg;
    else if (R.kind == 1) { ldLocal(X17, R.slot); rr = X17; }
    else { asm_.movImm(X17, static_cast<uint64_t>(R.imm)); rr = X17; }
    asm_.cmp(lr, rr);
    asm_.cset(X0, cond);
    return true;
}

bool NativeCodegen::emitFastIntArith(const ExprPtr& e, const std::string& op) {
    if (!(op == "+" || op == "-" || op == "*" || op == "&" || op == "|" || op == "^")) {
        return false;
    }
    TypePtr lt = concrete(e->a ? e->a->type : nullptr);
    TypePtr rt = concrete(e->b ? e->b->type : nullptr);
    if (!lt || !rt || lt->kind != TypeKind::Int || rt->kind != TypeKind::Int) return false;
    auto get = [&](const ExprPtr& x, FastIntOpnd& o) -> bool {
        if (!x) return false;
        if (x->kind == Expr::Kind::IntLit) {
            o.kind = 2; o.imm = x->int_value; return true;
        }
        if (x->kind == Expr::Kind::Ident) {
            const VarLoc* v = lookupVar(x->ref_name.empty() ? x->str_value : x->ref_name);
            if (!v || v->isEnv) return false;
            TypePtr vt = concrete(v->type);
            if (!vt || vt->kind != TypeKind::Int) return false;
            auto it = slotReg_.find(v->slot);
            if (it != slotReg_.end()) {
                o.kind = 0; o.reg = it->second;
            } else {
                o.kind = 1; o.slot = v->slot;
            }
            return true;
        }
        return false;
    };
    FastIntOpnd L, R;
    if (!get(e->a, L) || !get(e->b, R)) return false;
    auto loadL = [&]() -> int {
        if (L.kind == 0) return L.reg;
        if (L.kind == 1) { ldLocal(X16, L.slot); return X16; }
        asm_.movImm(X16, static_cast<uint64_t>(L.imm));
        return X16;
    };
    // Add/sub with immediate RHS can use a single addi/subi.
    if ((op == "+" || op == "-") && R.kind == 2) {
        int64_t v = R.imm;
        int lr = loadL();
        if (op == "-") v = -v;
        if (v >= 0 && v <= 4095) {
            asm_.addi(X0, lr, static_cast<uint32_t>(v));
            return true;
        }
        if (v < 0 && v >= -4095) {
            asm_.subi(X0, lr, static_cast<uint32_t>(-v));
            return true;
        }
        // Large immediate (or any value outside the 12-bit addi/subi range):
        // load the ORIGINAL RHS and apply the operator.  (Negating the RHS here
        // and still emitting `sub` would compute lr + R.imm: a silent wrong
        // answer for `x - 4096` etc.)
        asm_.movImm(X17, static_cast<uint64_t>(R.imm));
        if (op == "+") asm_.add(X0, lr, X17);
        else asm_.sub(X0, lr, X17);
        return true;
    }
    int lr = loadL();
    int rr;
    if (R.kind == 0) rr = R.reg;
    else if (R.kind == 1) { ldLocal(X17, R.slot); rr = X17; }
    else { asm_.movImm(X17, static_cast<uint64_t>(R.imm)); rr = X17; }
    if (op == "+") asm_.add(X0, lr, rr);
    else if (op == "-") asm_.sub(X0, lr, rr);
    else if (op == "*") asm_.mul(X0, lr, rr);
    else if (op == "&") asm_.and_(X0, lr, rr);
    else if (op == "|") asm_.orr(X0, lr, rr);
    else asm_.eor(X0, lr, rr);
    return true;
}

bool NativeCodegen::emitFastIntCompoundAssign(const VarLoc* v, const ExprPtr& rhs,
                                              const std::string& op) {
    if (!v || v->isEnv || !promoteEnabled_) return false;
    auto itL = slotReg_.find(v->slot);
    if (itL == slotReg_.end()) return false;
    TypePtr vt = concrete(v->type);
    if (!vt || vt->kind != TypeKind::Int) return false;
    if (!rhs) return false;
    FastIntOpnd R;
    if (rhs->kind == Expr::Kind::IntLit) {
        R.kind = 2; R.imm = rhs->int_value;
    } else if (rhs->kind == Expr::Kind::Ident) {
        const VarLoc* rv = lookupVar(rhs->ref_name.empty() ? rhs->str_value : rhs->ref_name);
        if (!rv || rv->isEnv) return false;
        TypePtr rt = concrete(rv->type);
        if (!rt || rt->kind != TypeKind::Int) return false;
        auto itR = slotReg_.find(rv->slot);
        if (itR != slotReg_.end()) { R.kind = 0; R.reg = itR->second; }
        else { R.kind = 1; R.slot = rv->slot; }
    } else {
        return false;
    }
    int lr = itL->second;
    auto loadR = [&]() -> int {
        if (R.kind == 0) return R.reg;
        if (R.kind == 1) { ldLocal(X16, R.slot); return X16; }
        asm_.movImm(X16, static_cast<uint64_t>(R.imm));
        return X16;
    };
    if (op == "+=" || op == "-=") {
        if (R.kind == 2) {
            int64_t val = (op == "+=") ? R.imm : -R.imm;
            if (val >= 0 && val <= 4095) {
                asm_.addi(lr, lr, static_cast<uint32_t>(val));
                return true;
            }
            if (val < 0 && val >= -4095) {
                asm_.subi(lr, lr, static_cast<uint32_t>(-val));
                return true;
            }
            // Same rule as the binary path: load the original RHS, not `val`
            // (negating it here and then subtracting would add R.imm).
            asm_.movImm(X16, static_cast<uint64_t>(R.imm));
            if (op == "+=") asm_.add(lr, lr, X16);
            else asm_.sub(lr, lr, X16);
            return true;
        }
        int rr = loadR();
        if (op == "+=") asm_.add(lr, lr, rr);
        else asm_.sub(lr, lr, rr);
        return true;
    }
    if (op == "*=" || op == "&=" || op == "|=" || op == "^=") {
        int rr = loadR();
        if (op == "*=") asm_.mul(lr, lr, rr);
        else if (op == "&=") asm_.and_(lr, lr, rr);
        else if (op == "|=") asm_.orr(lr, lr, rr);
        else asm_.eor(lr, lr, rr);
        return true;
    }
    if (op == "/=" || op == "%=") {
        int rr = loadR();
        std::string ok = newLabel(op == "/=" ? "divok" : "modok");
        asm_.cbnz(rr, ok);
        panicString(op == "/=" ? "division by zero" : "modulo by zero");
        asm_.bind(ok);
        if (op == "/=") {
            asm_.sdiv(lr, lr, rr);
        } else {
            asm_.sdiv(X17, lr, rr);
            asm_.msub(lr, X17, rr, lr);
        }
        return true;
    }
    if (op == "<<=" || op == ">>=") {
        int rr = loadR();
        std::string ok = newLabel("shiftok");
        asm_.cmpi(rr, 64);
        asm_.bcond(a64::CC, ok);
        panicString("shift count out of range (expected 0..63)");
        asm_.bind(ok);
        if (op == "<<=") asm_.lslv(lr, lr, rr);
        else asm_.asrv(lr, lr, rr);
        return true;
    }
    return false;
}

bool NativeCodegen::emitCondBranch(const ExprPtr& e, const std::string& label,
                                   bool jumpIfTrue) {
    if (!e) return false;
    if (e->kind == Expr::Kind::Unary && e->op == "!") {
        return emitCondBranch(e->a, label, !jumpIfTrue);
    }
    if (e->kind == Expr::Kind::Binary && (e->op == "&&" || e->op == "||")) {
        bool shortCircuit = (e->op == "&&" && !jumpIfTrue) || (e->op == "||" && jumpIfTrue);
        if (shortCircuit && canFuseCond(e->a) && canFuseCond(e->b)) {
            if (!emitCondBranch(e->a, label, jumpIfTrue)) return false;
            if (!emitCondBranch(e->b, label, jumpIfTrue)) return false;
            return true;
        }
        return false;
    }
    if (e->kind == Expr::Kind::BoolLit || e->kind == Expr::Kind::IntLit) {
        int64_t v = e->kind == Expr::Kind::BoolLit ? (e->bool_value ? 1 : 0) : e->int_value;
        bool take = (v != 0) == jumpIfTrue;
        if (take) asm_.b(label);
        return true;
    }
    if (e->kind == Expr::Kind::Ident) {
        const VarLoc* v = lookupVar(e->ref_name.empty() ? e->str_value : e->ref_name);
        if (!v || v->isEnv) return false;
        TypePtr vt = concrete(v->type);
        if (!vt || !(vt->kind == TypeKind::Int || vt->kind == TypeKind::Bool)) return false;
        auto it = slotReg_.find(v->slot);
        int r;
        if (it != slotReg_.end()) r = it->second;
        else { ldLocal(X16, v->slot); r = X16; }
        if (jumpIfTrue) asm_.cbnz(r, label);
        else asm_.cbz(r, label);
        return true;
    }
    if (e->kind == Expr::Kind::Binary) {
        a64::Cond cond;
        if (!fastOpCond(e->op, cond)) return false;
        TypePtr lt = concrete(e->a ? e->a->type : nullptr);
        TypePtr rt = concrete(e->b ? e->b->type : nullptr);
        if (!lt || !rt) return false;
        if (!(lt->kind == TypeKind::Int || lt->kind == TypeKind::Bool)) return false;
        if (!(rt->kind == TypeKind::Int || rt->kind == TypeKind::Bool)) return false;
        auto get = [&](const ExprPtr& x, FastIntOpnd& o) -> bool {
            if (!x) return false;
            if (x->kind == Expr::Kind::IntLit) { o.kind = 2; o.imm = x->int_value; return true; }
            if (x->kind == Expr::Kind::BoolLit) { o.kind = 2; o.imm = x->bool_value ? 1 : 0; return true; }
            if (x->kind == Expr::Kind::Ident) {
                const VarLoc* v = lookupVar(x->ref_name.empty() ? x->str_value : x->ref_name);
                if (!v || v->isEnv) return false;
                TypePtr vt = concrete(v->type);
                if (!vt || !(vt->kind == TypeKind::Int || vt->kind == TypeKind::Bool)) return false;
                auto it = slotReg_.find(v->slot);
                if (it != slotReg_.end()) { o.kind = 0; o.reg = it->second; }
                else { o.kind = 1; o.slot = v->slot; }
                return true;
            }
            return false;
        };
        FastIntOpnd L, R;
        if (!get(e->a, L) || !get(e->b, R)) return false;
        a64::Cond br = jumpIfTrue ? cond : a64::invertCond(cond);
        if (L.kind == 0 && R.kind == 2 && R.imm >= 0 && R.imm <= 4095) {
            asm_.cmpi(L.reg, static_cast<uint32_t>(R.imm));
            asm_.bcond(br, label);
            return true;
        }
        int lr;
        if (L.kind == 0) lr = L.reg;
        else if (L.kind == 1) { ldLocal(X16, L.slot); lr = X16; }
        else { asm_.movImm(X16, static_cast<uint64_t>(L.imm)); lr = X16; }
        int rr;
        if (R.kind == 0) rr = R.reg;
        else if (R.kind == 1) { ldLocal(X17, R.slot); rr = X17; }
        else { asm_.movImm(X17, static_cast<uint64_t>(R.imm)); rr = X17; }
        asm_.cmp(lr, rr);
        asm_.bcond(br, label);
        return true;
    }
    if (e->kind == Expr::Kind::Binary) {
        a64::Cond cond;
        if (!fastOpCond(e->op, cond)) return false;
        TypePtr lt = concrete(e->a ? e->a->type : nullptr);
        TypePtr rt = concrete(e->b ? e->b->type : nullptr);
        if (!lt || !rt) return false;
        if (!(lt->kind == TypeKind::Int || lt->kind == TypeKind::Bool)) return false;
        if (!(rt->kind == TypeKind::Int || rt->kind == TypeKind::Bool)) return false;
        int lhsSlot = allocSlot();
        evalExpr(e->a);
        stLocal(X0, lhsSlot);
        evalExpr(e->b);
        asm_.mov(X1, X0);
        ldLocal(X0, lhsSlot);
        asm_.cmp(X0, X1);
        a64::Cond br = jumpIfTrue ? cond : a64::invertCond(cond);
        asm_.bcond(br, label);
        return true;
    }
    return false;
}

bool NativeCodegen::canFuseCond(const ExprPtr& e) const {
    if (!e) return false;
    if (e->kind == Expr::Kind::Unary && e->op == "!") return canFuseCond(e->a);
    if (e->kind == Expr::Kind::BoolLit || e->kind == Expr::Kind::IntLit) return true;
    if (e->kind == Expr::Kind::Ident) {
        const VarLoc* v = lookupVar(e->ref_name.empty() ? e->str_value : e->ref_name);
        if (!v || v->isEnv) return false;
        TypePtr vt = concrete(v->type);
        return vt && (vt->kind == TypeKind::Int || vt->kind == TypeKind::Bool);
    }
    if (e->kind == Expr::Kind::Binary) {
        a64::Cond c;
        if (!fastOpCond(e->op, c)) return false;
        TypePtr lt = concrete(e->a ? e->a->type : nullptr);
        TypePtr rt = concrete(e->b ? e->b->type : nullptr);
        if (!lt || !rt || !(lt->kind == TypeKind::Int || lt->kind == TypeKind::Bool) ||
            !(rt->kind == TypeKind::Int || rt->kind == TypeKind::Bool)) {
            return false;
        }
        // Must mirror emitCondBranch's fast binary path exactly: it only
        // emits a branch when BOTH operands are literals or simple local
        // identifiers.  Compound comparison operands (e.g. (1+1==3)) fall
        // back to general evaluation, so && / || must not be marked fuseable
        // (doing so previously skipped the whole condition and miscompiled
        // short-circuiting conditions).
        auto simpleOperand = [&](const ExprPtr& x) -> bool {
            if (!x) return false;
            if (x->kind == Expr::Kind::IntLit || x->kind == Expr::Kind::BoolLit) return true;
            if (x->kind == Expr::Kind::Ident) {
                const VarLoc* v = lookupVar(x->ref_name.empty() ? x->str_value : x->ref_name);
                if (!v || v->isEnv) return false;
                TypePtr vt = concrete(v->type);
                return vt && (vt->kind == TypeKind::Int || vt->kind == TypeKind::Bool);
            }
            return false;
        };
        return simpleOperand(e->a) && simpleOperand(e->b);
    }
    return false;
}

bool NativeCodegen::isSimpleOperand(const ExprPtr& e) const {
    if (!e) return false;
    switch (e->kind) {
        case Expr::Kind::IntLit:
        case Expr::Kind::FloatLit:
        case Expr::Kind::BoolLit:
        case Expr::Kind::StringLit:
            return true;
        case Expr::Kind::Ident:
            return e->ref_kind == RefKind::Local || e->ref_kind == RefKind::BuiltinConst;
        case Expr::Kind::Unary:
            return isSimpleOperand(e->a);
        default:
            return false;
    }
}

void NativeCodegen::evalBinary(const ExprPtr& e) {
    const std::string& op = e->op;
    if (op == "&&" || op == "||") {
        if (op == "&&") {
            std::string falseL = newLabel("and_false");
            std::string endL = newLabel("and_end");
            evalExpr(e->a);
            asm_.cbz(X0, falseL);
            evalExpr(e->b);
            asm_.cbz(X0, falseL);
            asm_.movz(X0, 1);
            asm_.b(endL);
            asm_.bind(falseL);
            asm_.movz(X0, 0);
            asm_.bind(endL);
        } else {
            std::string trueL = newLabel("or_true");
            std::string endL = newLabel("or_end");
            evalExpr(e->a);
            asm_.cbnz(X0, trueL);
            evalExpr(e->b);
            asm_.cbnz(X0, trueL);
            asm_.movz(X0, 0);
            asm_.b(endL);
            asm_.bind(trueL);
            asm_.movz(X0, 1);
            asm_.bind(endL);
        }
        return;
    }

    TypePtr lt = concrete(e->a->type);
    TypePtr rt = concrete(e->b->type);
    TypePtr resT = concrete(e->type);
    bool isCmp = (op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" || op == ">=");

    if (!lt || !rt || lt->kind == TypeKind::Never || rt->kind == TypeKind::Never ||
        !resT || resT->kind == TypeKind::Never) {
        // Evaluate operands in order for side effects; a diverging operand stops
        // execution before the other is reached at run time.
        evalExpr(e->a);
        pushX(X0);
        evalExpr(e->b);
        pushX(X0);
        popX(X1);
        popX(X1);
        asm_.movz(X0, 0);
        return;
    }

    bool rhsSimple = isSimpleOperand(e->b);

    if (isCmp && (lt->kind == TypeKind::Int || lt->kind == TypeKind::Bool) &&
        (rt->kind == TypeKind::Int || rt->kind == TypeKind::Bool)) {
        if (emitFastIntCompare(e, op)) return;
    }
    if (!isCmp && lt->kind == TypeKind::Int && rt->kind == TypeKind::Int) {
        if (emitFastIntArith(e, op)) return;
    }

    if (isCmp && lt->kind == TypeKind::String) {
        Cond cond = EQ;
        if (op == "==") cond = EQ;
        else if (op == "!=") cond = NE;
        else if (op == "<") cond = LT;
        else if (op == "<=") cond = LE;
        else if (op == ">") cond = GT;
        else if (op == ">=") cond = GE;
        evalExpr(e->a);
        if (rhsSimple) {
            asm_.mov(X1, X0);
            evalExpr(e->b);
            asm_.mov(X2, X0);
            asm_.mov(X0, X1);
            asm_.mov(X1, X2);
        } else {
            int lhsTmp = allocSlot();
            stLocal(X0, lhsTmp);
            evalExpr(e->b);
            asm_.mov(X1, X0);
            ldLocal(X0, lhsTmp);
        }
        asm_.bl("h_rt_str_cmp");
        asm_.cmpi(X0, 0);
        asm_.cset(X0, cond);
        return;
    }

    if (isCmp && lt->kind == TypeKind::Float) {
        Cond cond = EQ;
        if (op == "==") cond = EQ;
        else if (op == "!=") cond = NE;
        else if (op == "<") cond = MI;
        else if (op == "<=") cond = LS;
        else if (op == ">") cond = GT;
        else if (op == ">=") cond = GE;
        evalExpr(e->a);
        if (rhsSimple) {
            asm_.fmovXD(X1, D0);
            evalExpr(e->b);
            asm_.fmovDX(D1, X1);
        } else {
            int lhsTmp = allocSlot();
            asm_.fmovXD(X16, D0);
            stLocal(X16, lhsTmp);
            evalExpr(e->b);
            ldLocal(X1, lhsTmp);
            asm_.fmovDX(D1, X1);
        }
        asm_.fcmp(D1, D0);
        asm_.cset(X0, cond);
        return;
    }

    if (isCmp && (lt->kind == TypeKind::Array || lt->kind == TypeKind::Struct ||
                  lt->kind == TypeKind::Enum || lt->kind == TypeKind::Map ||
                  lt->kind == TypeKind::Set ||
                  lt->kind == TypeKind::Box || lt->kind == TypeKind::Unit ||
                  lt->kind == TypeKind::Json || lt->kind == TypeKind::Dyn)) {
        if (op != "==" && op != "!=") {
            unsupported(e->loc, "ordering comparison on type '" + typeToString(lt) +
                                    "' is not supported by the native backend");
        }
        std::string eq = ensureEqHelper(lt);
        evalExpr(e->a);
        if (rhsSimple) {
            asm_.mov(X1, X0);
            evalExpr(e->b);
            asm_.mov(X2, X0);
            asm_.mov(X0, X1);
            asm_.mov(X1, X2);
        } else {
            pushX(X0);
            evalExpr(e->b);
            asm_.mov(X1, X0);
            popX(X0);
        }
        asm_.bl(eq);
        if (op == "!=") {
            asm_.cmpi(X0, 0);
            asm_.cset(X0, EQ);
        }
        return;
    }

    if (lt->kind == TypeKind::Float) {
        evalExpr(e->a);
        if (rhsSimple) {
            asm_.fmovXD(X1, D0);
            evalExpr(e->b);
            asm_.fmovDX(D1, X1);
        } else {
            asm_.fmovXD(X16, D0);
            pushX(X16);
            evalExpr(e->b);
            popX(X1);
            asm_.fmovDX(D1, X1);
        }
        applyBinaryOp(op, lt);
        return;
    }

    if (rhsSimple) {
        evalExpr(e->a);
        asm_.mov(X1, X0);
        evalExpr(e->b);
        if (isCmp) {
            Cond cond = EQ;
            if (op == "==") cond = EQ;
            else if (op == "!=") cond = NE;
            else if (op == "<") cond = LT;
            else if (op == "<=") cond = LE;
            else if (op == ">") cond = GT;
            else if (op == ">=") cond = GE;
            asm_.cmp(X1, X0);
            asm_.cset(X0, cond);
            return;
        }
        applyBinaryOp(op, lt);
        return;
    }

    {
        int lhsTmp = allocSlot();
        evalExpr(e->a);
        stLocal(X0, lhsTmp);
        evalExpr(e->b);
        ldLocal(X1, lhsTmp);
    }
    if (isCmp) {
        Cond cond = EQ;
        if (op == "==") cond = EQ;
        else if (op == "!=") cond = NE;
        else if (op == "<") cond = LT;
        else if (op == "<=") cond = LE;
        else if (op == ">") cond = GT;
        else if (op == ">=") cond = GE;
        asm_.cmp(X1, X0);
        asm_.cset(X0, cond);
        return;
    }
    applyBinaryOp(op, lt);
}

void NativeCodegen::evalAssign(const ExprPtr& e) {
    ExprPtr target = e->a;
    const std::string& op = e->op;
    TypePtr tt = concrete(target->type);
    requireConcrete(tt, target->loc, "assignment target");
    bool discard = discardResult_;
    discardResult_ = false;
    auto doneUnit = [&]() {
        if (!discard) asm_.movz(X0, 0);
    };

    // Map index assignment has set semantics, not a simple slot store.
    if (target->kind == Expr::Kind::Index) {
        TypePtr bt = concrete(target->a->type);
        if (bt && bt->kind == TypeKind::Map) {
            TypePtr kt = concrete(bt->args[0]);
            TypePtr vt = concrete(bt->args[1]);
            std::string eq = ensureEqHelper(kt);
            int mapSlot = allocSlot();
            evalExpr(target->a);
            stLocal(X0, mapSlot);
            int keySlot = allocSlot();
            evalOwned(target->b, kt);
            if (isFloatT(kt)) {
                asm_.fmovXD(X16, D0);
                stLocal(X16, keySlot);
            } else {
                stLocal(X0, keySlot);
            }
            int valSlot = allocSlot();
            if (op == "=") {
                evalOwned(e->b, vt);
                if (isFloatT(vt)) {
                    asm_.fmovXD(X16, D0);
                    stLocal(X16, valSlot);
                } else {
                    stLocal(X0, valSlot);
                }
            } else {
                std::string bop = compoundBaseOp(op);
                ldLocal(X0, mapSlot);
                ldLocal(X1, keySlot);
                asm_.movAbs(X2, eq);
                asm_.bl("h_rt_map_get");
                std::string found = newLabel("mapassign_found");
                asm_.cbnz(X1, found);
                panicString("key not found");
                asm_.bind(found);
                if (isFloatT(vt)) {
                    pushX(X0);
                    evalExpr(e->b);
                    popX(X1);
                    asm_.fmovDX(D1, X1);
                    applyBinaryOp(bop, vt);
                    asm_.fmovXD(X16, D0);
                    stLocal(X16, valSlot);
                } else {
                    pushX(X0);
                    evalExpr(e->b);
                    popX(X1);
                    applyBinaryOp(bop, vt);
                    stLocal(X0, valSlot);
                }
            }
            ldLocal(X0, mapSlot);
            ldLocal(X1, keySlot);
            ldLocal(X2, valSlot);
            asm_.movAbs(X3, eq);
            asm_.bl("h_rt_map_set");
            doneUnit();
            return;
        }
    }

    // Fast path: direct local variable assignment.
    if (target->kind == Expr::Kind::Ident) {
        const VarLoc* v = lookupVar(target->ref_name.empty() ? target->str_value
                                                             : target->ref_name);
        if (v && !v->isEnv) {
            int slot = v->slot;
            if (op == "=") {
                evalOwned(e->b, tt);
                storeResultToSlot(slot, tt);
                doneUnit();
                return;
            }
            if (tt && tt->kind == TypeKind::Int &&
                emitFastIntCompoundAssign(v, e->b, op)) {
                doneUnit();
                return;
            }
            std::string bop = compoundBaseOp(op);
            bool rhsSimple = isSimpleOperand(e->b);
            if (isFloatT(tt)) {
                ldLocal(X16, slot);
                if (rhsSimple) {
                    asm_.fmovDX(D1, X16);
                    evalExpr(e->b);
                } else {
                    int lhsTmp = allocSlot();
                    stLocal(X16, lhsTmp);
                    evalExpr(e->b);
                    ldLocal(X1, lhsTmp);
                    asm_.fmovDX(D1, X1);
                }
                applyBinaryOp(bop, tt);
                asm_.fmovXD(X16, D0);
                stLocal(X16, slot);
            } else {
                if (rhsSimple) {
                    ldLocal(X1, slot);
                    evalExpr(e->b);
                } else {
                    ldLocal(X1, slot);
                    int lhsTmp = allocSlot();
                    stLocal(X1, lhsTmp);
                    evalExpr(e->b);
                    ldLocal(X1, lhsTmp);
                }
                applyBinaryOp(bop, tt);
                stLocal(X0, slot);
            }
            doneUnit();
            return;
        }
    }
    // Fast path: array element assignment with simple index and RHS (scalars/strings).
    if (target->kind == Expr::Kind::Index) {
        TypePtr bt = concrete(target->a->type);
        // Bit-packed Bool array element store fast path: bounds failure
        // branches straight to the cold panic helper, promoted index/value
        // registers are used directly, and the bit is written with the same
        // bit-helper semantics as the general path (any non-zero -> true).
        if (bt && bt->kind == TypeKind::Array && !bt->args.empty() &&
            isBoolElem(bt->args[0]) && op == "=" && isSimpleOperand(target->b) &&
            isSimpleOperand(e->b)) {
            TypePtr et = bt->args[0];
            if (!tryLoadLocalDirect(target->a, X1)) {
                evalExpr(target->a);
                asm_.mov(X1, X0);
            }
            int idxReg = emitSimpleValueToReg(target->b, X0);
            asm_.ldr(X2, X1, 0);
            asm_.cmp(idxReg, X2);
            asm_.bcond(CS, "h_rt_panic_oob");
            bool valueDone = false;
            int valReg = X0;
            if (e->b->kind == Expr::Kind::BoolLit) {
                // Known true/false: emit the specialised constant store and
                // skip the canonicalisation/word re-index of the general path.
                emitStoreBoolConst(X1, idxReg, e->b->bool_value);
                doneUnit();
                return;
            } else if (e->b->kind == Expr::Kind::Ident &&
                       e->b->ref_kind == RefKind::Local) {
                const VarLoc* vv = lookupVar(e->b->ref_name.empty() ? e->b->str_value
                                                                    : e->b->ref_name);
                if (vv && !vv->isEnv) {
                    auto it = slotReg_.find(vv->slot);
                    if (it != slotReg_.end()) {
                        valReg = it->second;
                        valueDone = true;
                    }
                }
            }
            if (!valueDone) {
                // Evaluating any non-trivial RHS may clobber X0/X1, so keep
                // the already-evaluated base and index in frame slots first.
                int arrSave = allocSlot();
                stLocal(X1, arrSave);
                int idxSave = allocSlot();
                stLocal(idxReg, idxSave);
                evalExpr(e->b);
                ldLocal(X1, arrSave);
                ldLocal(X2, idxSave);
                emitStoreElem(X1, X2, X0, et);
            } else {
                emitStoreElem(X1, idxReg, valReg, et);
            }
            doneUnit();
            return;
        }
        // General Bool array element store (non-simple index/RHS, or a
        // compound assignment if one ever becomes well-typed): evaluate the
        // base and index once, bounds-check, then load/store the bit through
        // the bit helpers so evaluation order matches other element targets.
        if (bt && bt->kind == TypeKind::Array && !bt->args.empty() &&
            isBoolElem(bt->args[0])) {
            TypePtr et = bt->args[0];
            int arrSlot = allocSlot();
            evalExpr(target->a);
            stLocal(X0, arrSlot);
            int idxSlot = allocSlot();
            evalExpr(target->b);
            stLocal(X0, idxSlot);
            std::string ok = newLabel("assign_bidx_ok");
            ldLocal(X1, arrSlot);
            ldLocal(X2, idxSlot);
            asm_.ldr(X3, X1, 0);
            asm_.cmp(X2, X3);
            asm_.bcond(CC, ok);
            panicString("array index out of bounds");
            asm_.bind(ok);
            if (op == "=") {
                evalOwned(e->b, tt);
                ldLocal(X1, arrSlot);
                ldLocal(X2, idxSlot);
                emitStoreElem(X1, X2, X0, et);
            } else {
                std::string bop = compoundBaseOp(op);
                ldLocal(X1, arrSlot);
                ldLocal(X2, idxSlot);
                emitLoadElem(X1, X2, X0, et);
                pushX(X0);
                evalExpr(e->b);
                popX(X1);
                applyBinaryOp(bop, tt);
                ldLocal(X1, arrSlot);
                ldLocal(X2, idxSlot);
                emitStoreElem(X1, X2, X0, et);
            }
            doneUnit();
            return;
        }
        if (bt && bt->kind == TypeKind::Array && isSimpleOperand(target->b) &&
            isSimpleOperand(e->b) && !needsClone(tt)) {
            evalExpr(target->a);
            asm_.mov(X1, X0);
            evalExpr(target->b);
            asm_.ldr(X2, X1, 0);
            asm_.cmp(X0, X2);
            std::string ok = newLabel("assign_idx_ok");
            asm_.bcond(CC, ok);
            panicString("array index out of bounds");
            asm_.bind(ok);
            if (tt && tt->kind == TypeKind::String) {
                int addrTmp = allocSlot();
                emitMul8(X2, X0);
                asm_.addi(X3, X1, 16);
                asm_.add(X2, X3, X2);
                stLocal(X2, addrTmp);
                if (op == "=") {
                    evalExpr(e->b);
                    ldLocal(X1, addrTmp);
                    asm_.str(X0, X1, 0);
                } else {
                    std::string bop = compoundBaseOp(op);
                    asm_.ldr(X1, X2, 0);
                    evalExpr(e->b);
                    applyBinaryOp(bop, tt);
                    ldLocal(X2, addrTmp);
                    asm_.str(X0, X2, 0);
                }
                doneUnit();
                return;
            }
            // Keep base (X3 = arr + 16) and index (X2) in registers; the
            // simple RHS evaluation only clobbers X0/X16.
            asm_.mov(X2, X0);
            asm_.addi(X3, X1, 16);
            if (op == "=") {
                evalExpr(e->b);
                if (isFloatT(tt)) {
                    asm_.fmovXD(X16, D0);
                    asm_.strReg(X16, X3, X2);
                } else {
                    asm_.strReg(X0, X3, X2);
                }
            } else {
                std::string bop = compoundBaseOp(op);
                if (isFloatT(tt)) {
                    asm_.ldrReg(X16, X3, X2);
                    asm_.fmovDX(D1, X16);
                    evalExpr(e->b);
                    applyBinaryOp(bop, tt);
                    asm_.fmovXD(X16, D0);
                    asm_.strReg(X16, X3, X2);
                } else {
                    asm_.ldrReg(X1, X3, X2);
                    evalExpr(e->b);
                    applyBinaryOp(bop, tt);
                    asm_.strReg(X0, X3, X2);
                }
            }
            doneUnit();
            return;
        }
    }
    int addrSlot = allocSlot();
    emitPlaceAddr(target);
    stLocal(X0, addrSlot);
    if (op == "=") {
        evalOwned(e->b, tt);
        ldLocal(X1, addrSlot);
        if (tt && tt->kind == TypeKind::Unit) {
            // Unit-typed struct fields are zero-sized; a generic array element
            // still occupies an 8-byte slot, so store the zero value there.
            if (target->kind == Expr::Kind::Index) asm_.str(X0, X1, 0);
        } else if (isFloatT(tt)) {
            asm_.fmovXD(X16, D0);
            emitStorePtrValue(X1, tt, X16);
        } else {
            emitStorePtrValue(X1, tt, X0);
        }
    } else {
        std::string bop = compoundBaseOp(op);
        ldLocal(X1, addrSlot);
        if (isFloatT(tt)) {
            asm_.ldr(X16, X1, 0);
            pushX(X16);
            evalExpr(e->b);
            popX(X1);
            asm_.fmovDX(D1, X1);
            applyBinaryOp(bop, tt);
        } else {
            asm_.ldr(X0, X1, 0);
            pushX(X0);
            evalExpr(e->b);
            popX(X1);
            applyBinaryOp(bop, tt);
        }
        ldLocal(X1, addrSlot);
        if (isFloatT(tt)) {
            asm_.fmovXD(X16, D0);
            asm_.str(X16, X1, 0);
        } else {
            asm_.str(X0, X1, 0);
        }
    }
    doneUnit();
}

void NativeCodegen::evalIndex(const ExprPtr& e) {
    TypePtr bt = concrete(e->a->type);
    if (!bt) unsupported(e->loc, "internal error: unknown indexed base type");
    if (bt->kind == TypeKind::String) {
        emitStringAt(e->a, e->b);
        return;
    }
    if (bt->kind == TypeKind::Array) {
        TypePtr et = concrete(bt->args[0]);
        requireConcrete(et, e->loc, "array element");
        if (isBoolElem(et)) {
            // Bit-packed Bool array read fast path: bounds check branches
            // directly to the out-of-line panic helper, promoted locals are
            // used without round-tripping through X0, then the element bit is
            // extracted from its 64-bit word.
            int idxReg = X0;
            if (isSimpleOperand(e->b)) {
                if (!tryLoadLocalDirect(e->a, X1)) {
                    evalExpr(e->a);
                    asm_.mov(X1, X0);
                }
                idxReg = emitSimpleValueToReg(e->b, X0);
            } else {
                evalExpr(e->a);
                pushX(X0);
                evalExpr(e->b);
                popX(X1);
                idxReg = X0;
            }
            asm_.ldr(X2, X1, 0);
            asm_.cmp(idxReg, X2);
            asm_.bcond(CS, "h_rt_panic_oob");
            emitLoadElem(X1, idxReg, X0, et);
            return;
        }
        if (isSimpleOperand(e->b)) {
            evalExpr(e->a);
            asm_.mov(X1, X0);
            evalExpr(e->b);
            asm_.ldr(X2, X1, 0);
            asm_.cmp(X0, X2);
            std::string okf = newLabel("idxokf");
            asm_.bcond(CC, okf);
            panicString("array index out of bounds");
            asm_.bind(okf);
            asm_.addi(X16, X1, 16);
            asm_.ldrReg(X0, X16, X0);
            if (isFloatT(et)) asm_.fmovDX(D0, X0);
            return;
        }
        evalExpr(e->a);
        pushX(X0);
        evalExpr(e->b);
        popX(X1);  // arr in X1, idx in X0
        std::string ok = newLabel("idxok");
        asm_.ldr(X2, X1, 0);
        asm_.cmp(X0, X2);
        asm_.bcond(CC, ok);
        panicString("array index out of bounds");
        asm_.bind(ok);
        emitLoadElem(X1, X0, X0, et);
        if (isFloatT(et)) asm_.fmovDX(D0, X0);
        return;
    }
    if (bt->kind == TypeKind::Map) {
        TypePtr kt = concrete(bt->args[0]);
        TypePtr vt = concrete(bt->args[1]);
        std::string eq = ensureEqHelper(kt);
        evalExpr(e->a);
        pushX(X0);
        evalExpr(e->b);
        asm_.mov(X1, X0);
        popX(X0);
        asm_.movAbs(X2, eq);
        asm_.bl("h_rt_map_get");
        std::string ok = newLabel("mapidx_ok");
        asm_.cbnz(X1, ok);
        panicString("key not found");
        asm_.bind(ok);
        if (isFloatT(vt)) asm_.fmovDX(D0, X0);
        return;
    }
    unsupported(e->loc, "indexing is only supported on Array, String, and Map");
}

void NativeCodegen::evalArrayLit(const ExprPtr& e) {
    TypePtr at = concrete(e->type);
    if (!at || at->kind != TypeKind::Array) {
        unsupported(e->loc, "internal error: array literal is not an Array type");
    }
    TypePtr et = concrete(at->args[0]);
    requireConcrete(et, e->loc, "array element");
    size_t n = e->args.size();
    asm_.movImm(X0, n);
    emitArrayNew(et);
    int arrSlot = allocSlot();
    stLocal(X0, arrSlot);
    ldLocal(X1, arrSlot);
    asm_.movImm(X0, n);
    asm_.str(X0, X1, 0);
    for (size_t i = 0; i < n; ++i) {
        evalOwned(e->args[i], et);
        ldLocal(X1, arrSlot);
        if (isBoolElem(et)) {
            // Bit-packed Bool array literal: store bit i in the zeroed words.
            asm_.movImm(X2, static_cast<uint64_t>(i));
            emitStoreElem(X1, X2, X0, et);
            continue;
        }
        uint32_t off = static_cast<uint32_t>(16 + i * 8);
        asm_.movImm(X16, off);
        asm_.add(X1, X1, X16);
        if (isFloatT(et)) {
            asm_.fmovXD(X16, D0);
            asm_.str(X16, X1, 0);
        } else {
            asm_.str(X0, X1, 0);
        }
    }
    ldLocal(X0, arrSlot);
}

void NativeCodegen::evalMapLit(const ExprPtr& e) {
    TypePtr mt = concrete(e->type);
    if (!mt || mt->kind != TypeKind::Map) {
        unsupported(e->loc, "internal error: map literal is not a Map type");
    }
    TypePtr kt = concrete(mt->args[0]);
    TypePtr vt = concrete(mt->args[1]);
    requireConcrete(kt, e->loc, "map key");
    requireConcrete(vt, e->loc, "map value");
    std::string eq = ensureEqHelper(kt);
    asm_.movz(X0, 0);
    asm_.bl("h_rt_map_new");
    int mapSlot = allocSlot();
    stLocal(X0, mapSlot);
    int keySlot = allocSlot();
    for (auto& pr : e->pairs) {
        evalOwned(pr.first, kt);
        if (isFloatT(kt)) {
            asm_.fmovXD(X16, D0);
            stLocal(X16, keySlot);
        } else {
            stLocal(X0, keySlot);
        }
        evalOwned(pr.second, vt);
        if (isFloatT(vt)) {
            asm_.fmovXD(X16, D0);
            asm_.mov(X2, X16);
        } else {
            asm_.mov(X2, X0);
        }
        ldLocal(X0, mapSlot);
        ldLocal(X1, keySlot);
        asm_.movAbs(X3, eq);
        asm_.bl("h_rt_map_set");
    }
    ldLocal(X0, mapSlot);
}

void NativeCodegen::evalSetLit(const ExprPtr& e) {
    TypePtr st = concrete(e->type);
    if (!st || st->kind != TypeKind::Set || st->args.empty()) {
        unsupported(e->loc, "internal error: set literal is not a Set type");
    }
    TypePtr et = concrete(st->args[0]);
    requireConcrete(et, e->loc, "Set element");
    std::string eq = ensureEqHelper(et);
    asm_.movz(X0, 0);
    asm_.bl("h_rt_set_new");
    int setSlot = allocSlot();
    stLocal(X0, setSlot);
    int elemSlot = allocSlot();
    for (auto& arg : e->args) {
        // Borrowed arguments (variables/places) are deep cloned; fresh values
        // are moved, matching Map literal / insert value semantics.
        evalOwned(arg, et);
        if (isFloatT(et)) {
            asm_.fmovXD(X16, D0);
            stLocal(X16, elemSlot);
        } else {
            if (et->kind == TypeKind::Unit) asm_.movz(X0, 0);
            stLocal(X0, elemSlot);
        }
        ldLocal(X0, setSlot);
        ldLocal(X1, elemSlot);
        asm_.movAbs(X2, eq);
        asm_.bl("h_rt_set_insert");
    }
    ldLocal(X0, setSlot);
}

void NativeCodegen::evalIf(const ExprPtr& e) {
    TypePtr ct = concrete(e->a->type);
    if (ct && ct->kind == TypeKind::Never) {
        evalExpr(e->a);
        asm_.movz(X0, 0);
        return;
    }
    TypePtr rt = concrete(e->type);
    bool unit = !rt || rt->kind == TypeKind::Unit;
    std::string elseLabel = newLabel("else");
    std::string endLabel = newLabel("endif");
    if (e->c) {
        if (!emitCondBranch(e->a, elseLabel, false)) {
            evalExpr(e->a);
            asm_.cbz(X0, elseLabel);
        }
        evalBlock(e->block);
        if (unit) asm_.movz(X0, 0);
        asm_.b(endLabel);
        asm_.bind(elseLabel);
        evalExpr(e->c);
        if (unit) asm_.movz(X0, 0);
        asm_.bind(endLabel);
    } else {
        if (!emitCondBranch(e->a, endLabel, false)) {
            evalExpr(e->a);
            asm_.cbz(X0, endLabel);
        }
        evalBlock(e->block);
        asm_.bind(endLabel);
        if (unit) asm_.movz(X0, 0);
    }
}

void NativeCodegen::evalStructInit(const ExprPtr& e) {
    TypePtr st = concrete(e->type);
    if (!st || st->kind != TypeKind::Struct || !st->sdef) {
        unsupported(e->loc, "internal error: struct literal without struct type");
    }
    StructDecl* sd = st->sdef;
    auto fields = structFieldTypes(st);
    StructLayout layout = computeStructLayout(sd, st->args);
    int ptrSlot = allocSlot();
    asm_.movImm(X0, static_cast<uint64_t>(layout.size));
    asm_.bl("h_rt_alloc");
    stLocal(X0, ptrSlot);
    for (auto& f : e->fields) {
        int idx = -1;
        for (size_t i = 0; i < sd->fields.size(); ++i) {
            if (sd->fields[i].name == f.first) { idx = static_cast<int>(i); break; }
        }
        if (idx < 0) unsupported(e->loc, "unknown struct field '" + f.first + "'");
        TypePtr ft = fields[idx];
        evalOwned(f.second, ft);
        ldLocal(X1, ptrSlot);
        if (isFloatT(ft)) {
            asm_.fmovXD(X16, D0);
            emitStoreField(X1, st, idx, ft, X16);
        } else {
            emitStoreField(X1, st, idx, ft, X0);
        }
    }
    ldLocal(X0, ptrSlot);
}

void NativeCodegen::emitEnumCtor(EnumDecl* edef, int vidx, const TypePtr& enumTypeIn,
                                 const std::vector<ExprPtr>& args, const SourceLoc& loc) {
    TypePtr et = concrete(enumTypeIn);
    if (!et || et->kind != TypeKind::Enum || !et->edef) {
        unsupported(loc, "internal error: enum constructor without enum type");
    }
    edef = et->edef;
    if (vidx < 0 || vidx >= static_cast<int>(edef->variants.size())) {
        unsupported(loc, "internal error: enum variant index out of range");
    }
    auto pts = variantPayloadTypes(et, vidx);
    if (pts.size() != args.size()) {
        unsupported(loc, "enum variant '" + edef->variants[vidx].name + "' expects " +
                             std::to_string(pts.size()) + " payload value(s)");
    }
    int nslots = enumSlots(et);
    size_t size = 8 + static_cast<size_t>(nslots) * 8;
    asm_.movImm(X0, size);
    asm_.bl("h_rt_alloc");
    int ptrSlot = allocSlot();
    stLocal(X0, ptrSlot);
    ldLocal(X1, ptrSlot);
    asm_.movImm(X0, static_cast<uint64_t>(vidx));
    asm_.str(X0, X1, 0);
    for (size_t i = 0; i < args.size(); ++i) {
        evalOwned(args[i], pts[i]);
        ldLocal(X1, ptrSlot);
        uint32_t off = static_cast<uint32_t>(8 + i * 8);
        if (isFloatT(pts[i])) {
            asm_.fmovXD(X16, D0);
            asm_.str(X16, X1, off);
        } else {
            asm_.str(X0, X1, off);
        }
    }
    ldLocal(X0, ptrSlot);
}

void NativeCodegen::evalLambda(const ExprPtr& e) {
    TypePtr fnT = concrete(e->type);
    if (!fnT || fnT->kind != TypeKind::Function) {
        unsupported(e->loc, "internal error: lambda without function type");
    }
    TypePtr retT = concrete(e->lambda_ret_type);
    std::vector<TypePtr> ptypes;
    for (auto& pt : e->lambda_param_types) ptypes.push_back(concrete(pt));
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
    int closureSlot = allocSlot();
    asm_.movImm(X0, static_cast<uint64_t>(8 + capNames.size() * 8));
    asm_.bl("h_rt_alloc");
    stLocal(X0, closureSlot);
    std::string lbl = newLabel("lambda");
    ldLocal(X1, closureSlot);
    asm_.movAbs(X2, lbl);
    asm_.str(X2, X1, 0);
    for (size_t i = 0; i < capNames.size(); ++i) {
        const VarLoc* v = capLocs[i];
        TypePtr ct = capTypes[i];
        if (v->isEnv) {
            ldLocal(X0, envSlot_);
            asm_.ldr(X0, X0, static_cast<uint32_t>(v->envIndex * 8));
        } else {
            ldLocal(X0, v->slot);
        }
        if (needsClone(ct)) emitCloneValue(ct);
        ldLocal(X1, closureSlot);
        asm_.str(X0, X1, static_cast<uint32_t>(8 + i * 8));
    }
    ldLocal(X0, closureSlot);
    auto substCopy = subst_;
    auto constSubstCopy = const_subst_;
    pushWork([this, e, ptypes, retT, capNames, capTypes, lbl, substCopy, constSubstCopy]() {
        emitLambdaBody(e, ptypes, retT, capNames, capTypes, lbl, substCopy, constSubstCopy);
    });
}

// True when the pattern (or any nested pattern, including an array rest
// binding) introduces at least one variable binding. Used by array pattern
// lowering to decide whether the extracted element must be deep-cloned before
// matching so bindings observe H value semantics.
static bool patternHasBindings(const PatternPtr& p) {
    if (!p) return false;
    if (p->kind == Pattern::Kind::Binding) return true;
    if (p->kind == Pattern::Kind::Array && p->rest_has_binding && p->rest_name != "_") {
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

void NativeCodegen::emitPatternMatch(const PatternPtr& p, const TypePtr& valTIn, int valSlot,
                                     const std::string& failLabel,
                                     std::vector<BindInfo>& bindings) {
    if (!p) return;
    TypePtr vt = concrete(valTIn);
    switch (p->kind) {
        case Pattern::Kind::Wildcard:
            return;
        case Pattern::Kind::Binding: {
            BindInfo b;
            b.name = p->name;
            b.slot = valSlot;
            b.type = concrete(p->type);
            bindings.push_back(b);
            return;
        }
        case Pattern::Kind::IntLit:
            ldLocal(X0, valSlot);
            asm_.movImm(X1, static_cast<uint64_t>(p->int_value));
            asm_.cmp(X0, X1);
            asm_.bcond(NE, failLabel);
            return;
        case Pattern::Kind::BoolLit:
            ldLocal(X0, valSlot);
            asm_.cmpi(X0, p->bool_value ? 1 : 0);
            asm_.bcond(NE, failLabel);
            return;
        case Pattern::Kind::StringLit:
            ldLocal(X0, valSlot);
            loadStringPtr(X1, p->str_value);
            asm_.bl("h_rt_str_eq");
            asm_.cbz(X0, failLabel);
            return;
        case Pattern::Kind::IntRange: {
            // Signed comparisons over the 64-bit Int domain: the value must be
            // >= lo (when bounded) and < hi / <= hi (when bounded).
            ldLocal(X0, valSlot);
            if (p->range_has_lo) {
                asm_.movImm(X1, static_cast<uint64_t>(p->range_lo));
                asm_.cmp(X0, X1);
                asm_.bcond(LT, failLabel);
            }
            if (p->range_has_hi) {
                asm_.movImm(X1, static_cast<uint64_t>(p->range_hi));
                asm_.cmp(X0, X1);
                asm_.bcond(p->range_inclusive ? GT : GE, failLabel);
            }
            return;
        }
        case Pattern::Kind::Or: {
            // Alternatives are tried left-to-right; the first matching
            // alternative wins. Or-patterns cannot bind (checked by Sema), so
            // there is no per-alternative binding state to merge.
            if (p->args.empty()) return;
            std::string okLabel = newLabel("pat_or_ok");
            for (size_t i = 0; i + 1 < p->args.size(); ++i) {
                std::string nextAlt = newLabel("pat_or_next");
                emitPatternMatch(p->args[i], valTIn, valSlot, nextAlt, bindings);
                asm_.b(okLabel);
                asm_.bind(nextAlt);
            }
            emitPatternMatch(p->args.back(), valTIn, valSlot, failLabel, bindings);
            asm_.bind(okLabel);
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
            ldLocal(X0, valSlot);
            asm_.ldr(X1, X0, 0);
            asm_.cmpi(X1, static_cast<uint32_t>(vidx));
            asm_.bcond(NE, failLabel);
            auto pts = variantPayloadTypes(et, vidx);
            for (size_t i = 0; i < p->args.size(); ++i) {
                int subSlot = allocSlot();
                ldLocal(X1, valSlot);
                asm_.ldr(X0, X1, static_cast<uint32_t>(8 + i * 8));
                stLocal(X0, subSlot);
                TypePtr subT = i < pts.size() ? pts[i] : nullptr;
                emitPatternMatch(p->args[i], subT, subSlot, failLabel, bindings);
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
                unsupported(p->loc, "internal error: struct pattern field count mismatch");
            }
            // The scrutinee slot holds a pointer to the struct value; field i
            // lives at byte offset i*8. Extract the field into a fresh frame
            // slot (raw 64-bit bits, same representation as enum payloads) and
            // match the nested pattern against it.
            for (size_t i = 0; i < p->args.size(); ++i) {
                int subSlot = allocSlot();
                ldLocal(X1, valSlot);
                emitLoadField(X1, st, static_cast<int>(i), fields[i], X0);
                stLocal(X0, subSlot);
                emitPatternMatch(p->args[i], fields[i], subSlot, failLabel, bindings);
            }
            return;
        }
        case Pattern::Kind::Array: {
            // Array layout: [0] = len, [8] = cap, [16..] = 8-byte element slots
            // (Array<Bool> is bit-packed; emitLoadElem/emitStoreElem hide the
            // difference). A fixed-length pattern checks len == n; a rest
            // pattern checks len >= prefix + suffix. Element patterns are
            // matched recursively; extracted elements are deep-cloned before
            // matching whenever the sub-pattern binds a variable so bindings
            // never alias the scrutinee (value semantics, no consumption).
            TypePtr at = concrete(p->type);
            if (!at || at->kind != TypeKind::Array || at->args.empty()) {
                unsupported(p->loc, "internal error: array pattern without an Array type");
            }
            TypePtr elemT = concrete(at->args[0]);
            if (!elemT) unsupported(p->loc, "internal error: array pattern element type unknown");
            const int total = static_cast<int>(p->args.size());
            int restPos = p->has_rest ? p->rest_pos : -1;
            const int prefix = p->has_rest ? restPos : total;
            const int suffix = p->has_rest ? total - restPos : 0;
            if (p->has_rest && (restPos < 0 || restPos > total)) {
                unsupported(p->loc, "internal error: invalid array pattern rest position");
            }
            if (p->has_rest) {
                if (prefix + suffix > 0) {
                    ldLocal(X0, valSlot);
                    asm_.ldr(X1, X0, 0);  // len
                    asm_.movImm(X2, static_cast<uint64_t>(prefix + suffix));
                    asm_.cmp(X1, X2);
                    asm_.bcond(LT, failLabel);
                }
            } else {
                ldLocal(X0, valSlot);
                asm_.ldr(X1, X0, 0);  // len
                asm_.movImm(X2, static_cast<uint64_t>(total));
                asm_.cmp(X1, X2);
                asm_.bcond(NE, failLabel);
            }
            auto matchElemAt = [&](const PatternPtr& sub, int indexReg) {
                int subSlot = allocSlot();
                ldLocal(X0, valSlot);
                emitLoadElem(X0, indexReg, X0, elemT);
                if (needsClone(elemT) && patternHasBindings(sub)) {
                    emitCloneValue(elemT);
                }
                stLocal(X0, subSlot);
                emitPatternMatch(sub, elemT, subSlot, failLabel, bindings);
            };
            // Prefix elements at fixed indices 0 .. prefix-1.
            for (int i = 0; i < prefix; ++i) {
                if (i == 0) asm_.movz(X2, 0);
                else asm_.movImm(X2, static_cast<uint64_t>(i));
                matchElemAt(p->args[static_cast<size_t>(i)], X2);
            }
            // Suffix elements at indices len-suffix .. len-1.
            for (int j = 0; j < suffix; ++j) {
                ldLocal(X0, valSlot);
                asm_.ldr(X2, X0, 0);  // len
                asm_.movImm(X3, static_cast<uint64_t>(suffix - j));
                asm_.sub(X2, X2, X3);
                matchElemAt(p->args[static_cast<size_t>(prefix + j)], X2);
            }
            // Optional rest binding: snapshot of the middle slice as a fresh
            // Array with deep-cloned elements.
            if (p->has_rest && p->rest_has_binding && !p->rest_name.empty() &&
                p->rest_name != "_") {
                int restSlot = allocSlot();
                if (prefix == 0 && suffix == 0) {
                    ldLocal(X0, valSlot);
                    emitCloneValue(at);
                    stLocal(X0, restSlot);
                } else {
                    int nSlot = allocSlot();
                    ldLocal(X0, valSlot);
                    asm_.ldr(X0, X0, 0);
                    if (prefix + suffix > 0) {
                        asm_.movImm(X1, static_cast<uint64_t>(prefix + suffix));
                        asm_.sub(X0, X0, X1);
                    }
                    stLocal(X0, nSlot);
                    ldLocal(X0, nSlot);
                    emitArrayNew(elemT);  // allocates capacity n
                    stLocal(X0, restSlot);
                    ldLocal(X1, restSlot);
                    ldLocal(X2, nSlot);
                    asm_.str(X2, X1, 0);  // len = n
                    int iSlot = allocSlot();
                    asm_.movz(X0, 0);
                    stLocal(X0, iSlot);
                    std::string loop = newLabel("pat_rest_loop");
                    std::string done = newLabel("pat_rest_done");
                    asm_.bind(loop);
                    ldLocal(X1, iSlot);
                    ldLocal(X2, nSlot);
                    asm_.cmp(X1, X2);
                    asm_.bcond(GE, done);
                    ldLocal(X2, iSlot);
                    if (prefix > 0) {
                        asm_.movImm(X3, static_cast<uint64_t>(prefix));
                        asm_.add(X2, X2, X3);
                    }
                    ldLocal(X0, valSlot);
                    emitLoadElem(X0, X2, X0, elemT);
                    if (needsClone(elemT)) emitCloneValue(elemT);
                    ldLocal(X3, iSlot);
                    ldLocal(X4, restSlot);
                    emitStoreElem(X4, X3, X0, elemT);
                    ldLocal(X4, iSlot);
                    asm_.addi(X4, X4, 1);
                    stLocal(X4, iSlot);
                    asm_.b(loop);
                    asm_.bind(done);
                }
                BindInfo b;
                b.name = p->rest_name;
                b.slot = restSlot;
                b.type = at;
                bindings.push_back(b);
            }
            return;
        }
    }
}

void NativeCodegen::evalMatch(const ExprPtr& e) {
    TypePtr st = concrete(e->a->type);
    if (!st) unsupported(e->loc, "internal error: match without scrutinee type");
    int scrutSlot = allocSlot();
    evalExpr(e->a);
    storeResultToSlot(scrutSlot, st);
    TypePtr rt = concrete(e->type);
    std::string endLabel = newLabel("match_end");
    for (auto& arm : e->arms) {
        std::string nextArm = newLabel("match_next");
        std::vector<BindInfo> bindings;
        emitPatternMatch(arm.pattern, st, scrutSlot, nextArm, bindings);
        pushScope();
        for (auto& b : bindings) declareLocal(b.name, b.slot, b.type, false);
        if (arm.guard) {
            // The guard runs only after the pattern matched, with the arm's
            // bindings in scope. A false guard falls through to the next arm.
            evalExpr(arm.guard);
            asm_.cbz(X0, nextArm);
        }
        evalExpr(arm.body);
        popScope();
        asm_.b(endLabel);
        asm_.bind(nextArm);
    }
    panicString("non-exhaustive match");
    asm_.bind(endLabel);
    if (!rt || rt->kind == TypeKind::Unit) asm_.movz(X0, 0);
}

void NativeCodegen::evalTry(const ExprPtr& e) {
    TypePtr ot = concrete(e->a->type);
    if (!ot || ot->kind == TypeKind::Never) {
        evalExpr(e->a);
        asm_.movz(X0, 0);
        return;
    }
    bool isOpt = ot->edef && ot->edef == sem_.option_def;
    bool isRes = ot->edef && ot->edef == sem_.result_def;
    if (!isOpt && !isRes) {
        unsupported(e->loc, "'?' is only supported for Option and Result by the native backend");
    }
    TypePtr payloadT = concrete(e->type);
    evalExpr(e->a);
    int ptrSlot = allocSlot();
    stLocal(X0, ptrSlot);
    std::string ok = newLabel("try_ok");
    asm_.ldr(X1, X0, 0);
    asm_.cmpi(X1, 0);
    asm_.bcond(EQ, ok);
    // Propagate the failure value (None / Err) to the enclosing return type.
    ldLocal(X0, ptrSlot);
    emitCloneValue(ot);
    asm_.b(retLabel_);
    asm_.bind(ok);
    ldLocal(X0, ptrSlot);
    asm_.ldr(X0, X0, 8);
    if (needsClone(payloadT)) emitCloneValue(payloadT);
    if (isFloatT(payloadT)) asm_.fmovDX(D0, X0);
}

// ---------------------------------------------------------------------------
// Calls
// ---------------------------------------------------------------------------

void NativeCodegen::emitArgSetup(const std::vector<TypePtr>& paramTypes,
                                 const std::vector<ExprPtr>& args) {
    if (args.size() != paramTypes.size()) {
        unsupported(args.empty() ? SourceLoc{} : args[0]->loc, "argument count mismatch");
    }
    std::vector<TypePtr> ptypes;
    ptypes.reserve(paramTypes.size());
    for (auto& ptIn : paramTypes) {
        TypePtr pt = concrete(ptIn);
        ptypes.push_back(pt);
    }
    // H calling convention: arguments are evaluated left-to-right and every
    // argument is staged in a 16-byte slot on the caller's stack, with earlier
    // arguments deeper, so argument i of n lives at [SP + 16*(n-1-i)]. The
    // first 8 of each category are then loaded into registers by loadCallRegs;
    // any excess arguments stay in their staging slots for the callee to read
    // relative to x29 (see loadCallerStackArgBits).
    for (size_t i = 0; i < args.size(); ++i) {
        TypePtr pt = i < ptypes.size() ? ptypes[i] : concrete(paramTypes[i]);
        if (pt && (pt->kind == TypeKind::Json || pt->kind == TypeKind::Channel ||
                   pt->kind == TypeKind::JoinHandle)) {
            requireConcrete(pt, args[i]->loc, "call argument");
        }
        if (pt && pt->kind == TypeKind::Float) {
            evalExpr(args[i]);
            asm_.fmovXD(X16, D0);
            pushX(X16);
        } else {
            evalExpr(args[i]);
            if (pt && (pt->kind == TypeKind::Unit || pt->kind == TypeKind::Never)) {
                asm_.movz(X0, 0);
            }
            pushX(X0);
        }
    }
}

void NativeCodegen::loadCallRegs(const std::vector<TypePtr>& paramTypes) {
    size_t n = paramTypes.size();
    int ri = 0, rdi = 0;
    for (size_t i = 0; i < n; ++i) {
        TypePtr pt = concrete(paramTypes[i]);
        size_t off = 16 * (n - 1 - i);
        if (pt && pt->kind == TypeKind::Float) {
            // Arguments beyond the 8th Float stay on the stack for the callee.
            if (rdi < 8) {
                asm_.ldr(X16, SP, static_cast<uint32_t>(off));
                asm_.fmovDX(D0 + rdi, X16);
            }
            ++rdi;
        } else {
            // Arguments beyond the 8th integer/pointer stay on the stack for
            // the callee.
            if (ri < 8) {
                asm_.ldr(X0 + ri, SP, static_cast<uint32_t>(off));
            }
            ++ri;
        }
    }
}

void NativeCodegen::emitCallLabel(const std::string& label,
                                  const std::vector<TypePtr>& paramTypes,
                                  const std::vector<ExprPtr>& args) {
    if (args.empty()) {
        asm_.bl(label);
        return;
    }
    if (args.size() == 1 && paramTypes.size() == 1) {
        TypePtr pt = concrete(paramTypes[0]);
        evalExpr(args[0]);
        if (pt && (pt->kind == TypeKind::Unit || pt->kind == TypeKind::Never)) {
            asm_.movz(X0, 0);
        }
        asm_.bl(label);
        return;
    }
    // Leaf-argument fast path: load simple arguments directly into the
    // argument registers without pushing them onto the stack first.
    bool leafOk = true;
    int xi = 0, di = 0;
    for (size_t i = 0; i < args.size() && leafOk; ++i) {
        TypePtr pt = concrete(i < paramTypes.size() ? paramTypes[i] : nullptr);
        if (!pt || pt->kind == TypeKind::Unit || pt->kind == TypeKind::Never) {
            leafOk = false;
            break;
        }
        ExprPtr a = args[i];
        if (!a) { leafOk = false; break; }
        if (pt->kind == TypeKind::Float) {
            if (di >= 8) { leafOk = false; break; }
            ++di;
            if (a->kind == Expr::Kind::FloatLit) continue;
            if (a->kind == Expr::Kind::Ident &&
                a->ref_kind == RefKind::Local) {
                const VarLoc* v = lookupVar(a->ref_name.empty() ? a->str_value : a->ref_name);
                if (v && !v->isEnv) continue;
            }
            leafOk = false;
        } else {
            if (xi >= 8) { leafOk = false; break; }
            ++xi;
            if (a->kind == Expr::Kind::IntLit || a->kind == Expr::Kind::BoolLit ||
                a->kind == Expr::Kind::StringLit) continue;
            if (a->kind == Expr::Kind::Ident && a->ref_kind == RefKind::Local) {
                const VarLoc* v = lookupVar(a->ref_name.empty() ? a->str_value : a->ref_name);
                if (v && !v->isEnv) continue;
            }
            leafOk = false;
        }
    }
    if (leafOk) {
        int xr = 0, dr = 0;
        for (size_t i = 0; i < args.size(); ++i) {
            TypePtr pt = concrete(paramTypes[i]);
            ExprPtr a = args[i];
            if (pt->kind == TypeKind::Float) {
                if (a->kind == Expr::Kind::FloatLit) {
                    uint64_t bits = 0;
                    std::memcpy(&bits, &a->float_value, 8);
                    asm_.movImm(X16, bits);
                } else {
                    const VarLoc* v = lookupVar(a->ref_name.empty() ? a->str_value : a->ref_name);
                    auto it = slotReg_.find(v->slot);
                    if (it != slotReg_.end()) {
                        if (it->second != X16) asm_.mov(X16, it->second);
                    } else {
                        ldLocal(X16, v->slot);
                    }
                }
                asm_.fmovDX(D0 + dr, X16);
                ++dr;
            } else if (a->kind == Expr::Kind::IntLit) {
                asm_.movImm(X0 + xr, static_cast<uint64_t>(a->int_value));
                ++xr;
            } else if (a->kind == Expr::Kind::BoolLit) {
                asm_.movImm(X0 + xr, a->bool_value ? 1 : 0);
                ++xr;
            } else if (a->kind == Expr::Kind::StringLit) {
                loadStringPtr(X0 + xr, a->str_value);
                ++xr;
            } else {
                const VarLoc* v = lookupVar(a->ref_name.empty() ? a->str_value : a->ref_name);
                auto it = slotReg_.find(v->slot);
                if (it != slotReg_.end()) {
                    if (it->second != X0 + xr) asm_.mov(X0 + xr, it->second);
                } else {
                    ldLocal(X0 + xr, v->slot);
                }
                ++xr;
            }
        }
        asm_.bl(label);
        return;
    }
    emitArgSetup(paramTypes, args);
    loadCallRegs(paramTypes);
    asm_.bl(label);
    if (!args.empty()) asm_.addi(SP, SP, static_cast<uint32_t>(16 * args.size()));
}

// ---------------------------------------------------------------------------
// extern "C" (FFI) calls
// ---------------------------------------------------------------------------

std::optional<CAbiRet> NativeCodegen::lookupEffectiveCAbi(const std::string& symbol) const {
    auto oit = ffiAbiOverrides_.find(symbol);
    if (oit != ffiAbiOverrides_.end()) return oit->second;
    auto pit = ffiProtos_.find(symbol);
    if (pit != ffiProtos_.end()) {
        if (auto inferred = inferAbiFromCProto(pit->second.ret)) return inferred;
    }
    return lookupBuiltinCAbi(symbol);
}

FfiImport& NativeCodegen::ensureFfiImport(FnDecl* fn) {
    // #[link_name = "symbol"] maps the H name to the imported C symbol;
    // prototypes, ABI metadata tables/overrides and the ELF import all key on
    // that C symbol.
    const std::string symbol = fn->ffiSymbol();
    auto it = ffiImportIndex_.find(symbol);
    if (it != ffiImportIndex_.end()) return ffiImports_[it->second];

    TypePtr rt = pruneType(fn->resolved_ret);
    if (!rt) unsupported(fn->loc, "internal error: extern function '" + fn->name + "' has no return type");
    if (rt->kind != TypeKind::Int && rt->kind != TypeKind::Float && rt->kind != TypeKind::Bool &&
        rt->kind != TypeKind::String && rt->kind != TypeKind::Unit) {
        unsupported(fn->loc, "type '" + typeToString(rt) +
                                 "' is not supported as an extern function return type by the native backend");
    }

    // C-side return metadata: --ffi-abi override first, then a prototype
    // parsed from --include/[ffi] includes, then the built-in libc/libm table.
    // If the symbol is unregistered, the H return type picks the default:
    // Int -> Raw (64-bit register value), Float -> double, Bool -> bool/int
    // normalisation, String -> char*, Unit -> void.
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

    FfiImport imp;
    imp.symbol = symbol;
    imp.pltLabel = ffiPltLabel(symbol);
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
    return ffiImports_.back();
}

void NativeCodegen::emitExternCall(FnDecl* fn, const std::vector<TypePtr>& paramTypes,
                                   const std::vector<ExprPtr>& args) {
    if (args.size() != paramTypes.size()) {
        unsupported(args.empty() ? fn->loc : args[0]->loc, "argument count mismatch");
    }
    FfiImport& imp = ensureFfiImport(fn);

    int xi = 0, di = 0;
    for (const TypePtr& ptIn : paramTypes) {
        TypePtr pt = concrete(ptIn);
        if (!pt) continue;
        if (pt->kind == TypeKind::Float) ++di;
        else ++xi;
    }
    if (xi > 8 || di > 8) {
        unsupported(args.empty() ? fn->loc : args[0]->loc,
                    "calls with more than 8 integer/pointer or 8 Float arguments are not "
                    "supported by the native backend yet");
    }

    // Evaluate arguments left-to-right and push 16-byte slots (same convention
    // as emitArgSetup, so SP stays 16-byte aligned at the call). A String
    // argument is converted to a fresh NUL-terminated copy after evaluation;
    // arguments already pushed live on the stack and are unaffected by the
    // helper call (which preserves x19-x28).
    for (size_t i = 0; i < args.size(); ++i) {
        TypePtr pt = concrete(i < paramTypes.size() ? paramTypes[i] : nullptr);
        if (pt && pt->kind == TypeKind::Float) {
            evalExpr(args[i]);
            asm_.fmovXD(X16, D0);
            pushX(X16);
        } else if (pt && pt->kind == TypeKind::String) {
            evalExpr(args[i]);
            asm_.bl("h_rt_str_to_cstr");
            pushX(X0);
        } else {
            evalExpr(args[i]);
            if (pt && (pt->kind == TypeKind::Unit || pt->kind == TypeKind::Never)) {
                asm_.movz(X0, 0);
            }
            pushX(X0);
        }
    }
    // The native thread runtime uses TPIDR_EL0 to hold its per-thread state
    // (0 on the main thread) and emitNativeStart clears it at _start, which
    // would clobber the glibc TCB that ld.so installed for the main thread.
    // FFI mode saves the TCB in h_ffi_tcb (see the h_ffi_entry wrapper in
    // generate()). Around each C call we temporarily switch TPIDR_EL0 to the
    // glibc TCB so libc/libstdc++ TLS/errno accesses work, then restore the
    // H thread state (0 on the main thread) so h_rt_panic and the H thread
    // runtime keep seeing the value they expect. FFI calls are only supported
    // on the main thread; spawned H threads have no glibc TLS.
    if (!args.empty()) loadCallRegs(paramTypes);
    asm_.mrsTpidrEl0(X16);
    asm_.movAbs(X17, "h_ffi_prev_state");
    asm_.str(X16, X17, 0);
    asm_.movAbs(X17, "h_ffi_tcb");
    asm_.ldr(X16, X17, 0);
    asm_.msrTpidrEl0(X16);
    asm_.bl(imp.pltLabel);
    asm_.movAbs(X17, "h_ffi_prev_state");
    asm_.ldr(X16, X17, 0);
    asm_.msrTpidrEl0(X16);
    if (!args.empty()) asm_.addi(SP, SP, static_cast<uint32_t>(16 * args.size()));

    // Convert the C return value to the H representation.
    TypePtr rt = pruneType(fn->resolved_ret);
    if (!rt) unsupported(fn->loc, "internal error: extern function has no return type");
    switch (rt->kind) {
        case TypeKind::Int:
            if (imp.ret == CAbiRet::S32) asm_.sxtw(X0, X0);
            else if (imp.ret == CAbiRet::U32 || imp.ret == CAbiRet::Bool) asm_.zeroExtendW(X0, X0);
            // S64/U64/Raw: the value is already a 64-bit register value.
            break;
        case TypeKind::Bool: {
            if (cAbiIsWideInt(imp.ret)) asm_.cmp(X0, XZR);  // 64-bit long/size_t result
            else asm_.cmpZeroW(X0);                         // bool/int result (low 32 bits)
            asm_.cset(X0, NE);
            break;
        }
        case TypeKind::Float:
            // C double is returned in d0, which is exactly where H expects a
            // Float result; the bit pattern is preserved.
            break;
        case TypeKind::String: {
            // C char*: NULL -> empty H String, otherwise copy the NUL-terminated
            // bytes via the existing runtime helper (matches the C++ wrapper's
            // `r ? std::string(r) : std::string()`).
            std::string nonNull = newLabel("ffi_cstr");
            std::string done = newLabel("ffi_cstr_done");
            asm_.cbnz(X0, nonNull);
            asm_.movAbs(X0, rt_->r.emptyStr);
            asm_.addi(X0, X0, 8);
            asm_.b(done);
            asm_.bind(nonNull);
            asm_.bl("h_rt_cstr_to_str");
            asm_.bind(done);
            break;
        }
        case TypeKind::Unit:
            asm_.movz(X0, 0);
            break;
        default:
            unsupported(fn->loc, "type '" + typeToString(rt) +
                                     "' is not supported as an extern function return type");
    }
}

void NativeCodegen::emitCallWithReceiver(const std::string& label,
                                         const std::vector<TypePtr>& paramTypes,
                                         const ExprPtr& recv,
                                         const std::vector<ExprPtr>& args) {
    if (paramTypes.empty() || args.size() + 1 != paramTypes.size()) {
        unsupported(recv ? recv->loc : SourceLoc{}, "internal error: method call argument mismatch");
    }
    // Receiver first, then arguments left-to-right. Evaluate into frame slots,
    // then stage receiver + arguments in declaration order (receiver first) so
    // the stack layout matches the unified H convention: param j of n sits at
    // [SP + 16*(n-1-j)]. Excess parameters remain staged for the callee.
    TypePtr selfT = concrete(paramTypes[0]);
    int recvSlot = allocSlot();
    evalExpr(recv);
    if (selfT && selfT->kind == TypeKind::Float) {
        asm_.fmovXD(X16, D0);
        stLocal(X16, recvSlot);
    } else {
        stLocal(X0, recvSlot);
    }
    std::vector<int> argSlots;
    argSlots.reserve(args.size());
    for (size_t i = 0; i < args.size(); ++i) {
        TypePtr pt = concrete(paramTypes[i + 1]);
        int slot = allocSlot();
        evalExpr(args[i]);
        if (pt && pt->kind == TypeKind::Float) {
            asm_.fmovXD(X16, D0);
            stLocal(X16, slot);
        } else if (pt && (pt->kind == TypeKind::Unit || pt->kind == TypeKind::Never)) {
            asm_.movz(X0, 0);
            stLocal(X0, slot);
        } else {
            stLocal(X0, slot);
        }
        argSlots.push_back(slot);
    }
    ldLocal(X0, recvSlot);
    pushX(X0);
    for (size_t k = 0; k < args.size(); ++k) {
        ldLocal(X0, argSlots[k]);
        pushX(X0);
    }
    loadCallRegs(paramTypes);
    asm_.bl(label);
    asm_.addi(SP, SP, static_cast<uint32_t>(16 * paramTypes.size()));
}

void NativeCodegen::emitClosureCallSlot(int closureSlot,
                                        const std::vector<TypePtr>& paramTypes,
                                        const std::vector<int>& argSlots) {
    if (argSlots.size() != paramTypes.size()) {
        unsupported(SourceLoc{}, "internal error: closure call argument mismatch");
    }
    int xi = 0, di = 0;
    for (size_t i = 0; i < paramTypes.size(); ++i) {
        TypePtr pt = concrete(paramTypes[i]);
        requireConcrete(pt, SourceLoc{}, "closure argument");
        if (pt && pt->kind == TypeKind::Float) {
            if (di >= 8) unsupported(SourceLoc{}, "more than 8 Float closure arguments");
            ldLocal(X16, argSlots[i]);
            asm_.fmovDX(D0 + di, X16);
            ++di;
        } else {
            if (xi >= 8) unsupported(SourceLoc{}, "more than 8 closure arguments");
            ldLocal(X0 + xi, argSlots[i]);
            ++xi;
        }
    }
    ldLocal(X9, closureSlot);
    asm_.ldr(X16, X9, 0);
    asm_.addi(X8, X9, 8);
    asm_.blr(X16);
}

void NativeCodegen::emitMakeOptResult(const TypePtr& enumT, bool firstTag, int payloadSlot) {
    (void)enumT;
    asm_.movImm(X0, 16);
    asm_.bl("h_rt_alloc");
    int ptrSlot = allocSlot();
    stLocal(X0, ptrSlot);
    ldLocal(X1, ptrSlot);
    asm_.movImm(X0, firstTag ? 0 : 1);
    asm_.str(X0, X1, 0);
    ldLocal(X1, ptrSlot);
    if (payloadSlot >= 0) {
        ldLocal(X0, payloadSlot);
    } else {
        asm_.movz(X0, 0);
    }
    asm_.str(X0, X1, 8);
    ldLocal(X0, ptrSlot);
}

void NativeCodegen::evalClosureCall(const ExprPtr& callee, const std::vector<ExprPtr>& args,
                                    const TypePtr& fnType) {
    TypePtr ft = concrete(fnType);
    if (!ft || ft->kind != TypeKind::Function) {
        unsupported(callee ? callee->loc : SourceLoc{}, "call target is not a function value");
    }
    if (callee && concrete(callee->type) && concrete(callee->type)->kind == TypeKind::Never) {
        evalExpr(callee);
        asm_.movz(X0, 0);
        return;
    }
    int clSlot = allocSlot();
    evalExpr(callee);
    stLocal(X0, clSlot);
    emitArgSetup(ft->args, args);
    loadCallRegs(ft->args);
    ldLocal(X9, clSlot);
    asm_.ldr(X16, X9, 0);
    asm_.addi(X8, X9, 8);
    asm_.blr(X16);
    if (!args.empty()) asm_.addi(SP, SP, static_cast<uint32_t>(16 * args.size()));
}

namespace {
bool argHasNever(const std::vector<ExprPtr>& args) {
    for (auto& a : args) {
        TypePtr t = pruneType(a ? a->type : nullptr);
        if (t && t->kind == TypeKind::Never) return true;
    }
    return false;
}
}  // namespace

void NativeCodegen::evalCall(const ExprPtr& e) {
    ExprPtr callee = e->a;
    if (!callee) unsupported(e->loc, "internal error: call without callee");
    bool anyNever = argHasNever(e->args);
    if (anyNever) {
        if (callee->kind != Expr::Kind::Ident) evalExpr(callee);
        for (auto& a : e->args) evalExpr(a);
        asm_.movz(X0, 0);
        return;
    }
    if (concrete(callee->type) && concrete(callee->type)->kind == TypeKind::Never) {
        evalExpr(callee);
        for (auto& a : e->args) evalExpr(a);
        asm_.movz(X0, 0);
        return;
    }
    if (callee->kind == Expr::Kind::Ident) {
        if (callee->ref_kind == RefKind::EnumCtor) {
            TypePtr et = concrete(e->type);
            if (!et || et->kind != TypeKind::Enum || !et->edef) {
                unsupported(e->loc, "internal error: enum constructor without enum type");
            }
            emitEnumCtor(et->edef, callee->ref_variant, et, e->args, e->loc);
            return;
        }
        if (callee->ref_kind == RefKind::BuiltinFunc) {
            if (callee->ref_name == "Box::new") {
                // Box<T> is an 8-byte heap cell holding the payload slot.
                // The payload is stored owned: borrowed arguments are deep
                // cloned (evalOwned), fresh values are moved.
                TypePtr bt = concrete(e->type);
                TypePtr elem = bt && bt->kind == TypeKind::Box && !bt->args.empty()
                                   ? concrete(bt->args[0]) : nullptr;
                if (!elem) unsupported(e->loc, "internal error: Box::new without a Box type");
                requireConcrete(elem, e->loc, "Box payload");
                int payloadSlot = allocSlot();
                evalOwned(e->args[0], elem);
                if (isFloatT(elem)) {
                    asm_.fmovXD(X16, D0);
                    stLocal(X16, payloadSlot);
                } else {
                    if (elem->kind == TypeKind::Unit) asm_.movz(X0, 0);
                    stLocal(X0, payloadSlot);
                }
                asm_.movImm(X0, 8);
                asm_.bl("h_rt_alloc");
                ldLocal(X1, payloadSlot);
                asm_.str(X1, X0, 0);
                return;
            }
            if (callee->ref_name == "Set::new") {
                TypePtr st = concrete(e->type);
                if (!st || st->kind != TypeKind::Set || st->args.empty()) {
                    unsupported(e->loc, "internal error: Set::new without a Set type");
                }
                requireConcrete(concrete(st->args[0]), e->loc, "Set element");
                asm_.movz(X0, 0);
                asm_.bl("h_rt_set_new");
                return;
            }
            if (callee->ref_name == "Map::new") {
                TypePtr mt = concrete(e->type);
                if (!mt || mt->kind != TypeKind::Map || mt->args.size() < 2) {
                    unsupported(e->loc, "internal error: Map::new without a Map type");
                }
                TypePtr kt = concrete(mt->args[0]);
                TypePtr vt = concrete(mt->args[1]);
                requireConcrete(kt, e->loc, "map key");
                requireConcrete(vt, e->loc, "map value");
                asm_.movz(X0, 0);
                asm_.bl("h_rt_map_new");
                return;
            }
            if (callee->ref_name == "Mutex::new" || callee->ref_name == "RwLock::new") {
                TypePtr mt = concrete(e->type);
                bool isMutex = callee->ref_name == "Mutex::new";
                TypePtr elem = mt && ((isMutex && mt->kind == TypeKind::Mutex) ||
                                      (!isMutex && mt->kind == TypeKind::RwLock)) &&
                                       !mt->args.empty()
                                   ? concrete(mt->args[0]) : nullptr;
                if (!elem) unsupported(e->loc, "internal error: " + callee->ref_name +
                                                    " without a lock type");
                requireConcrete(elem, e->loc, "lock payload");
                // Store the payload owned: borrowed arguments are deep cloned,
                // fresh values are moved (same rule as Box::new).
                evalOwned(e->args[0], elem);
                if (isFloatT(elem)) asm_.fmovXD(X0, D0);
                else if (elem->kind == TypeKind::Unit) asm_.movz(X0, 0);
                asm_.bl(isMutex ? "h_rt_mutex_new" : "h_rt_rwlock_new");
                return;
            }
            if (callee->ref_name == "Condvar::new") {
                asm_.bl("h_rt_condvar_new");
                return;
            }
            if (callee->ref_name == "Once::new") {
                asm_.bl("h_rt_once_new");
                return;
            }
            {
                AtomicKind ak = AtomicKind::U32;
                const std::string& rn = callee->ref_name;
                if (rn.size() > 5 && rn.compare(rn.size() - 5, 5, "::new") == 0 &&
                    atomicKindFromName(rn.substr(0, rn.size() - 5), &ak)) {
                    // Atomic*::new(v): allocate an 8-byte (8-byte aligned)
                    // cell and store the initial value with a plain narrow
                    // store (the value is truncated to the atomic's width).
                    int valSlot = allocSlot();
                    evalExpr(e->args[0]);
                    stLocal(X0, valSlot);
                    asm_.movImm(X0, 8);
                    asm_.bl("h_rt_alloc");
                    ldLocal(X1, valSlot);
                    emitAtomicPlainStore(asm_, X1, X0, atomicWidthBytes(ak));
                    return;
                }
            }
            evalBuiltinCall(callee->ref_name, e);
            return;
        }
        if (callee->ref_kind == RefKind::Function) {
            auto it = sem_.functions.find(callee->ref_name.empty() ? callee->str_value
                                                                   : callee->ref_name);
            if (it == sem_.functions.end()) {
                unsupported(e->loc, "internal error: unknown function '" + callee->str_value + "'");
            }
            FnDecl* fn = it->second;
            if (fn->is_extern) {
                // extern "C" call: PLT/GOT import, String conversions and C ABI
                // return handling live in emitExternCall.
                std::vector<TypePtr> paramTypes;
                for (auto& pt : fn->resolved_params) paramTypes.push_back(concrete(pt));
                emitExternCall(fn, paramTypes, e->args);
                return;
            }
            std::vector<TypePtr> typeArgs;
            for (auto& a : callee->ref_type_args) typeArgs.push_back(concrete(a));
            if (fn->type_param_count != static_cast<int>(typeArgs.size())) {
                if (fn->type_param_count > 0 && typeArgs.empty()) {
                    unsupported(e->loc, "cannot infer type arguments for call to '" + fn->name + "'");
                }
            }
            std::vector<long long> constArgs;
            for (auto& cv : callee->ref_const_args) {
                if (cv.is_param) {
                    auto cit = const_subst_.find(constParamKey(cv.owner_id, cv.index));
                    if (cit == const_subst_.end()) {
                        unsupported(e->loc, "internal error: unresolved const argument in call to '" +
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
            emitCallLabel(label, paramTypes, e->args);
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
                unsupported(e->loc, "internal error: unknown static method '" + callee->ref_name + "'");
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
                                    "internal error: unresolved const argument for static method '" +
                                        callee->ref_name + "'");
                    }
                    resolved = cit->second;
                } else {
                    resolved = cv;
                }
                constArgs.push_back(resolved.value);
                ConstVal cvv;
                cvv.value = resolved.value;
                csub[constParamKey(impl->owner_id, static_cast<int>(constArgs.size() - 1))] = cvv;
            }
            MethodInfo& mi = impl->methods[methodIdx];
            std::vector<TypePtr> paramTypes;
            for (auto& pt : mi.decl->resolved_params) {
                paramTypes.push_back(concrete(pruneType(
                    substituteType(pt, msub, csub.empty() ? nullptr : &csub))));
            }
            std::string label = ensureMethod(impl, methodIdx, typeArgs, constArgs);
            emitCallLabel(label, paramTypes, e->args);
            return;
        }
        if (callee->ref_kind == RefKind::Local || callee->ref_kind == RefKind::Const) {
            evalClosureCall(callee, e->args, callee->type);
            return;
        }
        if (callee->ref_kind == RefKind::None) {
            evalClosureCall(callee, e->args, callee->type);
            return;
        }
        unsupported(e->loc, "this call form is not supported by the native backend yet");
    }
    evalClosureCall(callee, e->args, callee->type);
}

// ---------------------------------------------------------------------------
// Conversions, print/format, numeric helpers
// ---------------------------------------------------------------------------

void NativeCodegen::emitFloatToIntChecked() {
    std::string nonfinite = newLabel("fti_nonfinite");
    std::string range = newLabel("fti_range");
    std::string done = newLabel("fti_done");
    asm_.fcmp(D0, D0);
    asm_.bcond(NE, nonfinite);
    asm_.movImm(X16, 0x7FF0000000000000ULL);
    asm_.fmovDX(D1, X16);
    asm_.fabs(D2, D0);
    asm_.fcmp(D2, D1);
    asm_.bcond(GE, nonfinite);
    asm_.movImm(X16, 0x43E0000000000000ULL);  // 2^63
    asm_.fmovDX(D1, X16);
    asm_.fcmp(D0, D1);
    asm_.bcond(GE, range);
    asm_.movImm(X16, 0xC3E0000000000000ULL);  // -2^63
    asm_.fmovDX(D1, X16);
    asm_.fcmp(D0, D1);
    asm_.bcond(LT, range);
    asm_.fcvtzs(X0, D0);
    asm_.b(done);
    asm_.bind(nonfinite);
    panicString("cannot convert non-finite Float to Int");
    asm_.bind(range);
    panicString("Float value is out of Int range");
    asm_.bind(done);
}

void NativeCodegen::emitPow() {
    // Input: D1 = base, D0 = exponent. Output: D0 = result.
    asm_.fcvtzs(X2, D0);
    asm_.scvtf(D2, X2);
    asm_.fcmp(D0, D2);
    std::string sqrtPath = newLabel("pow_sqrt");
    std::string intPath = newLabel("pow_int");
    std::string endPath = newLabel("pow_end");
    std::string posPath = newLabel("pow_pos");
    std::string loopLabel = newLabel("pow_loop");
    std::string nomul = newLabel("pow_nomul");
    std::string doneLabel = newLabel("pow_done");
    std::string finishLabel = newLabel("pow_finish");
    asm_.bcond(EQ, intPath);
    // exponent not integral: support 0.5 via sqrt, otherwise panic
    asm_.fmovXD(X3, D0);
    asm_.movImm(X4, 0x3FE0000000000000ULL);  // 0.5
    asm_.cmp(X3, X4);
    asm_.bcond(EQ, sqrtPath);
    panicString("pow: only integer and 0.5 exponents are supported by the native backend");
    asm_.bind(sqrtPath);
    asm_.fsqrt(D0, D1);
    asm_.b(endPath);
    asm_.bind(intPath);
    asm_.movImm(X4, 0x3FF0000000000000ULL);  // 1.0
    asm_.fmovDX(D3, X4);
    asm_.movz(X3, 0);  // negative-exponent flag
    asm_.cmpi(X2, 0);
    asm_.bcond(GE, posPath);
    asm_.neg(X2, X2);
    asm_.movz(X3, 1);
    asm_.bind(posPath);
    asm_.movz(X6, 1);
    asm_.bind(loopLabel);
    asm_.cbz(X2, doneLabel);
    asm_.and_(X5, X2, X6);
    asm_.cbz(X5, nomul);
    asm_.fmul(D3, D3, D1);
    asm_.bind(nomul);
    asm_.fmul(D1, D1, D1);
    asm_.lsrv(X2, X2, X6);
    asm_.b(loopLabel);
    asm_.bind(doneLabel);
    asm_.cbz(X3, finishLabel);
    asm_.movImm(X4, 0x3FF0000000000000ULL);  // 1.0
    asm_.fmovDX(D4, X4);
    asm_.fdiv(D0, D4, D3);
    asm_.b(endPath);
    asm_.bind(finishLabel);
    asm_.fmovXD(X4, D3);
    asm_.fmovDX(D0, X4);
    asm_.bind(endPath);
}

void NativeCodegen::emitConversion(const TypePtr& fromIn, const ExprPtr& arg,
                                   const std::string& kind) {
    TypePtr from = concrete(fromIn);
    if (kind == "str") {
        evalToStrBits(arg);
        return;
    }
    if (!from || from->kind == TypeKind::Never) {
        evalExpr(arg);
        if (kind == "float") asm_.movImm(X0, 0);
        else asm_.movz(X0, 0);
        return;
    }
    if (kind == "int") {
        if (from->kind == TypeKind::Int || from->kind == TypeKind::Bool) {
            evalExpr(arg);
            return;
        }
        if (from->kind == TypeKind::Float) {
            evalExpr(arg);
            emitFloatToIntChecked();
            return;
        }
        if (from->kind == TypeKind::String) {
            int strSlot = allocSlot();
            evalExpr(arg);
            stLocal(X0, strSlot);
            ldLocal(X0, strSlot);
            asm_.bl("h_rt_str_parse_int");
            std::string ok = newLabel("str2int_ok");
            std::string done = newLabel("str2int_done");
            asm_.ldr(X1, X0, 0);
            asm_.cmpi(X1, 0);
            asm_.bcond(EQ, ok);
            loadStringPtr(X0, "invalid Int string: \"");
            ldLocal(X1, strSlot);
            asm_.bl("h_rt_str_concat");
            int accSlot = allocSlot();
            stLocal(X0, accSlot);
            ldLocal(X0, accSlot);
            loadStringPtr(X1, "\"");
            asm_.bl("h_rt_str_concat");
            asm_.bl("h_rt_panic");
            asm_.bind(ok);
            asm_.ldr(X0, X0, 8);
            asm_.b(done);
            asm_.bind(done);
            return;
        }
        unsupported(arg->loc, "int() of type '" + typeToString(from) +
                                  "' is not supported by the native backend yet");
    }
    if (kind == "float") {
        if (from->kind == TypeKind::Float) {
            evalExpr(arg);
            return;
        }
        if (from->kind == TypeKind::Int) {
            evalExpr(arg);
            asm_.scvtf(D0, X0);
            return;
        }
        if (from->kind == TypeKind::String) {
            int strSlot = allocSlot();
            evalExpr(arg);
            stLocal(X0, strSlot);
            ldLocal(X0, strSlot);
            asm_.bl("h_rt_str_parse_float");
            std::string ok = newLabel("str2flt_ok");
            std::string done = newLabel("str2flt_done");
            asm_.ldr(X1, X0, 0);
            asm_.cmpi(X1, 0);
            asm_.bcond(EQ, ok);
            loadStringPtr(X0, "invalid Float string: \"");
            ldLocal(X1, strSlot);
            asm_.bl("h_rt_str_concat");
            int accSlot = allocSlot();
            stLocal(X0, accSlot);
            ldLocal(X0, accSlot);
            loadStringPtr(X1, "\"");
            asm_.bl("h_rt_str_concat");
            asm_.bl("h_rt_panic");
            asm_.bind(ok);
            asm_.ldr(X0, X0, 8);
            asm_.fmovDX(D0, X0);
            asm_.bind(done);
            return;
        }
        unsupported(arg->loc, "float() of type '" + typeToString(from) +
                                  "' is not supported by the native backend yet");
    }
    unsupported(arg->loc, "conversion '" + kind + "' is not supported by the native backend yet");
}

void NativeCodegen::emitStrFromSlot(int slot, const TypePtr& t) {
    TypePtr c = concrete(t);
    if (!c || c->kind == TypeKind::Never) {
        asm_.movz(X0, 0);
        return;
    }
    if (c->kind == TypeKind::Unit) {
        loadStringPtr(X0, "()");
        return;
    }
    ldLocal(X0, slot);
    emitToStrBits(c);
}

void NativeCodegen::emitDynamicFormat(const ExprPtr& e) {
    // Dynamic format string: fmt is any String expression, followed by
    // arguments converted to Strings. Evaluated left-to-right.
    TypePtr t0 = concrete(e->args[0]->type);
    if (!t0 || t0->kind != TypeKind::String) {
        unsupported(e->loc, "format string must be a String");
    }
    int fmtSlot = allocSlot();
    evalExpr(e->args[0]);
    stLocal(X0, fmtSlot);
    std::vector<int> argSlots;
    for (size_t k = 1; k < e->args.size(); ++k) {
        int slot = allocSlot();
        evalToStrBits(e->args[k]);
        stLocal(X0, slot);
        argSlots.push_back(slot);
    }
    size_t n = argSlots.size();
    int arrSlot = allocSlot();
    asm_.movImm(X0, static_cast<uint64_t>(n));
    asm_.bl("h_rt_arr_new");
    stLocal(X0, arrSlot);
    ldLocal(X1, arrSlot);
    asm_.movImm(X0, static_cast<uint64_t>(n));
    asm_.str(X0, X1, 0);
    for (size_t k = 0; k < n; ++k) {
        ldLocal(X0, argSlots[k]);
        ldLocal(X1, arrSlot);
        asm_.str(X0, X1, static_cast<uint32_t>(16 + 8 * k));
    }
    ldLocal(X0, fmtSlot);
    ldLocal(X1, arrSlot);
    asm_.bl(ensureFormatHelper());
}

void NativeCodegen::emitPrintLike(const ExprPtr& e, bool newline, bool toStderr) {
    auto emitStr = [&]() {
        if (!toStderr) {
            asm_.bl("h_rt_print_str");
            return;
        }
        // x0 = String ptr; write to fd 2 via h_rt_write(fd, buf, len).
        asm_.mov(X1, X0);
        asm_.ldur(X2, X1, -8);
        asm_.movz(X0, 2);
        asm_.bl("h_rt_write");
    };
    auto nl = [&]() {
        if (newline) {
            loadStringPtr(X0, "\n");
            emitStr();
        }
        asm_.movz(X0, 0);
    };
    if (e->args.empty()) {
        nl();
        return;
    }
    if (e->args[0]->kind == Expr::Kind::StringLit) {
        auto pieces = parseFormatPieces(e->args[0]->str_value);
        std::vector<int> slots(e->args.size(), -1);
        for (size_t k = 1; k < e->args.size(); ++k) {
            int slot = allocSlot();
            evalExpr(e->args[k]);
            TypePtr ct = concrete(e->args[k]->type);
            if (ct && ct->kind == TypeKind::Float) {
                asm_.fmovXD(X16, D0);
                stLocal(X16, slot);
            } else if (ct && ct->kind == TypeKind::Unit) {
                asm_.movz(X0, 0);
                stLocal(X0, slot);
            } else {
                stLocal(X0, slot);
            }
            slots[k] = slot;
        }
        std::string ferr = validateFormatLiteral(e->args[0]->str_value, e->args.size() - 1);
        if (!ferr.empty()) {
            panicString(ferr);
            return;
        }
        for (auto& p : pieces) {
            if (!p.isArg) {
                if (!p.text.empty()) {
                    loadStringPtr(X0, p.text);
                    emitStr();
                }
                continue;
            }
            size_t ai = static_cast<size_t>(p.argIndex) + 1;
            if (ai >= e->args.size()) {
                panicString("not enough arguments for format string");
                continue;
            }
            TypePtr ct = concrete(e->args[ai]->type);
            if (!ct || ct->kind == TypeKind::Never) continue;
            emitStrFromSlot(slots[ai], ct);
            emitStr();
        }
        nl();
        return;
    }
    if (e->args.size() == 1) {
        evalToStrBits(e->args[0]);
        emitStr();
        nl();
        return;
    }
    emitDynamicFormat(e);
    emitStr();
    nl();
    return;
}

void NativeCodegen::emitFormat(const ExprPtr& e) {
    if (e->args.empty()) {
        unsupported(e->loc, "format() expects at least one argument");
    }
    if (e->args[0]->kind != Expr::Kind::StringLit) {
        if (e->args.size() == 1) {
            TypePtr c0 = concrete(e->args[0]->type);
            if (c0 && c0->kind == TypeKind::String) {
                evalExpr(e->args[0]);
                return;
            }
            unsupported(e->loc, "format() requires a String format argument");
        }
        emitDynamicFormat(e);
        return;
    }
    auto pieces = parseFormatPieces(e->args[0]->str_value);
    std::vector<int> slots(e->args.size(), -1);
    for (size_t k = 1; k < e->args.size(); ++k) {
        int slot = allocSlot();
        evalExpr(e->args[k]);
        TypePtr ct = concrete(e->args[k]->type);
        if (ct && ct->kind == TypeKind::Float) {
            asm_.fmovXD(X16, D0);
            stLocal(X16, slot);
        } else if (ct && ct->kind == TypeKind::Unit) {
            asm_.movz(X0, 0);
            stLocal(X0, slot);
        } else {
            stLocal(X0, slot);
        }
        slots[k] = slot;
    }
    std::string ferr = validateFormatLiteral(e->args[0]->str_value, e->args.size() - 1);
    if (!ferr.empty()) {
        panicString(ferr);
        return;
    }
    int accSlot = allocSlot();
    loadStringPtr(X0, "");
    stLocal(X0, accSlot);
    for (auto& p : pieces) {
        if (!p.isArg) {
            if (p.text.empty()) continue;
            loadStringPtr(X1, p.text);
        } else {
            size_t ai = static_cast<size_t>(p.argIndex) + 1;
            if (ai >= e->args.size()) {
                panicString("not enough arguments for format string");
                continue;
            }
            TypePtr ct = concrete(e->args[ai]->type);
            if (ct && ct->kind == TypeKind::Never) continue;
            emitStrFromSlot(slots[ai], ct);
            asm_.mov(X1, X0);
        }
        ldLocal(X0, accSlot);
        asm_.bl("h_rt_str_concat");
        stLocal(X0, accSlot);
    }
    ldLocal(X0, accSlot);
}

// ---------------------------------------------------------------------------
// Builtin function calls
// ---------------------------------------------------------------------------

void NativeCodegen::evalBuiltinCall(const std::string& name, const ExprPtr& e) {
    auto need = [&](size_t n) {
        if (e->args.size() != n) {
            unsupported(e->loc, "builtin '" + name + "' expects " + std::to_string(n) +
                                    " argument(s), got " + std::to_string(e->args.size()));
        }
    };
    if (name == "fence" || name == "compiler_fence") {
        need(1);
        int ov = -1;
        bool known = orderingConstantValue(e->args[0], &ov);
        if (name == "compiler_fence") {
            // Compiler-only barrier: the native backend emits memory accesses
            // in source order and performs no cross-statement reordering or
            // dead-store elimination, so no machine instruction is required.
            // The argument is still evaluated when it is a dynamic expression.
            if (!known) evalExpr(e->args[0]);
            asm_.movz(X0, 0);
            return;
        }
        if (known) {
            // Relaxed: no instruction. Acquire: DMB ISHLD; Release: DMB ISHST;
            // AcqRel/SeqCst: full DMB ISH.
            if (ov == kOrderingAcquire) asm_.dmbIshld();
            else if (ov == kOrderingRelease) asm_.dmbIshst();
            else if (ov == kOrderingAcqRel || ov == kOrderingSeqCst) asm_.dmbIsh();
            asm_.movz(X0, 0);
            return;
        }
        evalExpr(e->args[0]);
        std::string done = newLabel("fence_done");
        std::string acq = newLabel("fence_acq");
        std::string rel = newLabel("fence_rel");
        asm_.cbz(X0, done);
        asm_.cmpi(X0, static_cast<uint32_t>(kOrderingAcquire));
        asm_.bcond(EQ, acq);
        asm_.cmpi(X0, static_cast<uint32_t>(kOrderingRelease));
        asm_.bcond(EQ, rel);
        asm_.dmbIsh();
        asm_.b(done);
        asm_.bind(acq);
        asm_.dmbIshld();
        asm_.b(done);
        asm_.bind(rel);
        asm_.dmbIshst();
        asm_.bind(done);
        asm_.movz(X0, 0);
        return;
    }
    if (name == "size_of" || name == "align_of" || name == "offset_of") {
        // Compile-time layout constants computed by Sema (stored in int_value).
        asm_.movImm(X0, static_cast<uint64_t>(e->int_value));
        return;
    }
    if (name == "raw_alloc" || name == "raw_alloc_keepgc") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl(name == "raw_alloc" ? "h_rt_raw_alloc" : "h_rt_raw_alloc_keepgc");
        return;
    }
    if (name == "raw_free") {
        need(2);
        evalExpr(e->args[0]);
        pushX(X0);
        evalExpr(e->args[1]);
        asm_.mov(X1, X0);
        popX(X0);
        asm_.bl("h_rt_raw_free");
        asm_.movz(X0, 0);
        return;
    }
    if (name == "addr_of" || name == "addr_of_mut") {
        need(1);
        ExprPtr place = e->args[0];
        if (place->kind == Expr::Kind::Unary && place->op == "*") {
            evalExpr(place->a);
        } else {
            emitPlaceAddr(place);
        }
        return;
    }
    if (name == "print" || name == "println") {
        emitPrintLike(e, name == "println");
        return;
    }
    if (name == "eprintln") {
        emitPrintLike(e, true, true);
        return;
    }
    if (name == "format") {
        emitFormat(e);
        return;
    }
    if (name == "len") {
        need(1);
        TypePtr at = concrete(e->args[0]->type);
        evalExpr(e->args[0]);
        if (!at) return;
        if (at->kind == TypeKind::Array) asm_.ldr(X0, X0, 0);
        else if (at->kind == TypeKind::String) asm_.ldur(X0, X0, -8);
        else if (at->kind == TypeKind::Map) asm_.bl("h_rt_map_len");
        else if (at->kind == TypeKind::Set) asm_.bl("h_rt_set_len");
        else if (at->kind == TypeKind::Never) asm_.movz(X0, 0);
        else unsupported(e->loc, "len() is only supported for arrays, strings, and maps by the "
                                 "native backend yet");
        return;
    }
    if (name == "str" || name == "int" || name == "float") {
        need(1);
        emitConversion(e->args[0]->type, e->args[0], name);
        return;
    }
    if (name == "abs") {
        need(1);
        TypePtr t = concrete(e->args[0]->type);
        evalExpr(e->args[0]);
        if (t && t->kind == TypeKind::Float) {
            asm_.fabs(D0, D0);
        } else if (t && t->kind == TypeKind::Int) {
            std::string done = newLabel("iabs_done");
            asm_.cmpi(X0, 0);
            asm_.bcond(GE, done);
            asm_.neg(X0, X0);
            asm_.bind(done);
        } else if (t && t->kind == TypeKind::Never) {
            asm_.movz(X0, 0);
        } else {
            unsupported(e->loc, "abs() expects Int or Float");
        }
        return;
    }
    if (name == "min" || name == "max") {
        need(2);
        TypePtr t = concrete(e->args[0]->type);
        if (t && t->kind == TypeKind::Float) {
            evalExpr(e->args[0]);
            asm_.fmovXD(X16, D0);
            pushX(X16);
            evalExpr(e->args[1]);
            popX(X1);
            asm_.fmovDX(D1, X1);  // a in D1, b in D0
            asm_.fcmp(D1, D0);
            asm_.fmovXD(X2, D1);
            asm_.fmovXD(X3, D0);
            asm_.csel(X4, X2, X3, name == "min" ? MI : GT);
            asm_.fmovDX(D0, X4);
        } else if (t && t->kind == TypeKind::Int) {
            evalExpr(e->args[0]);
            pushX(X0);
            evalExpr(e->args[1]);
            popX(X1);
            asm_.cmp(X1, X0);
            asm_.csel(X0, X1, X0, name == "min" ? LT : GT);
        } else if (t && t->kind == TypeKind::Never) {
            evalExpr(e->args[0]);
            evalExpr(e->args[1]);
            asm_.movz(X0, 0);
        } else {
            unsupported(e->loc, "min()/max() expect Int or Float");
        }
        return;
    }
    if (name == "pow") {
        need(2);
        evalExpr(e->args[0]);
        asm_.fmovXD(X16, D0);
        pushX(X16);
        evalExpr(e->args[1]);
        asm_.fmovXD(X1, D0);
        popX(X0);
        asm_.bl("h_rt_pow");
        asm_.fmovDX(D0, X0);
        return;
    }
    if (name == "sqrt" || name == "floor" || name == "ceil" || name == "round") {
        need(1);
        evalExpr(e->args[0]);
        if (name == "sqrt") asm_.fsqrt(D0, D0);
        else if (name == "floor") asm_.frintm(D0, D0);
        else if (name == "ceil") asm_.frintp(D0, D0);
        else asm_.frinta(D0, D0);
        return;
    }
    if (name == "sin" || name == "cos" || name == "tan" || name == "log" || name == "exp") {
        need(1);
        evalExpr(e->args[0]);
        asm_.fmovXD(X0, D0);
        asm_.bl("h_rt_" + name);
        asm_.fmovDX(D0, X0);
        return;
    }
    if (name == "panic") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_panic");
        return;
    }
    if (name == "exit") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_exit");
        return;
    }
    if (name == "assert") {
        if (e->args.size() != 1 && e->args.size() != 2) {
            unsupported(e->loc, "assert() expects 1 or 2 arguments");
        }
        evalExpr(e->args[0]);
        std::string ok = newLabel("assert_ok");
        asm_.cbnz(X0, ok);
        if (e->args.size() == 2) {
            evalExpr(e->args[1]);
        } else {
            asm_.movz(X0, 0);
        }
        asm_.bl("h_rt_assert_fail");
        asm_.bind(ok);
        asm_.movz(X0, 0);
        return;
    }
    if (name == "args") {
        need(0);
        asm_.bl("h_rt_build_args");
        return;
    }
    if (name == "env") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_env");
        return;
    }
    if (name == "read_line") {
        need(0);
        asm_.bl("h_rt_read_line");
        return;
    }
    if (name == "read_file") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_read_file");
        return;
    }
    if (name == "write_file") {
        need(2);
        int pathSlot = allocSlot();
        evalExpr(e->args[0]);
        stLocal(X0, pathSlot);
        evalExpr(e->args[1]);
        asm_.mov(X1, X0);
        ldLocal(X0, pathSlot);
        asm_.bl("h_rt_write_file");
        return;
    }
    if (name == "now_ms") {
        need(0);
        asm_.bl("h_rt_now_ms");
        return;
    }
    if (name == "monotonic_ms") {
        need(0);
        asm_.bl("h_rt_monotonic_ms");
        return;
    }
    if (name == "sleep_ms") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_sleep_ms");
        asm_.movz(X0, 0);
        return;
    }
    if (name == "exec") {
        need(2);
        int cmdSlot = allocSlot();
        evalExpr(e->args[0]);
        stLocal(X0, cmdSlot);
        evalExpr(e->args[1]);
        asm_.mov(X1, X0);
        ldLocal(X0, cmdSlot);
        asm_.bl("h_rt_exec");
        return;
    }
    if (name == "read_dir") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_read_dir");
        return;
    }
    if (name == "is_file") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_is_file");
        return;
    }
    if (name == "is_dir") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_is_dir");
        return;
    }
    if (name == "create_dir_all") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_create_dir_all");
        return;
    }
    if (name == "remove_dir_all") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_remove_dir_all");
        return;
    }
    if (name == "cwd") {
        need(0);
        asm_.bl("h_rt_cwd");
        return;
    }
    if (name == "canonical_path") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_canonical_path");
        return;
    }
    if (name == "self_exe_path") {
        need(0);
        asm_.bl("h_rt_self_exe_path");
        return;
    }
    if (name == "host_target") {
        need(0);
        loadStringPtr(X0, "aarch64-linux");
        return;
    }
    if (name == "read_stdin") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_read_stdin");
        return;
    }
    if (name == "run_inherit") {
        need(2);
        int cmdSlot = allocSlot();
        evalExpr(e->args[0]);
        stLocal(X0, cmdSlot);
        evalExpr(e->args[1]);
        asm_.mov(X1, X0);
        ldLocal(X0, cmdSlot);
        asm_.bl("h_rt_run_inherit");
        return;
    }
    if (name == "capture_process") {
        need(5);
        int cmdSlot = allocSlot();
        int argsSlot = allocSlot();
        int cwdSlot = allocSlot();
        int stdinSlot = allocSlot();
        evalExpr(e->args[0]);
        stLocal(X0, cmdSlot);
        evalExpr(e->args[1]);
        stLocal(X0, argsSlot);
        evalExpr(e->args[2]);
        stLocal(X0, cwdSlot);
        evalExpr(e->args[3]);
        stLocal(X0, stdinSlot);
        evalExpr(e->args[4]);
        asm_.mov(X4, X0);
        ldLocal(X0, cmdSlot);
        ldLocal(X1, argsSlot);
        ldLocal(X2, cwdSlot);
        ldLocal(X3, stdinSlot);
        asm_.bl("h_rt_capture_process");
        return;
    }
    if (name == "chmod") {
        need(2);
        int pathSlot = allocSlot();
        evalExpr(e->args[0]);
        stLocal(X0, pathSlot);
        evalExpr(e->args[1]);
        asm_.mov(X1, X0);
        ldLocal(X0, pathSlot);
        asm_.bl("h_rt_chmod");
        return;
    }
    if (name == "temp_dir") {
        need(0);
        asm_.bl("h_rt_temp_dir");
        return;
    }
    if (name == "process_id") {
        need(0);
        asm_.bl("h_rt_process_id");
        return;
    }
    if (name == "remove_file") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_remove_file");
        return;
    }
    if (name == "create_dir") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_create_dir");
        return;
    }
    if (name == "clock") {
        need(0);
        asm_.bl("h_rt_clock");
        asm_.fmovDX(D0, X0);
        return;
    }
    if (name == "json_parse") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_json_parse");
        return;
    }
    if (name == "json_stringify") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_json_stringify");
        return;
    }
    if (name == "json_stringify_pretty") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_json_stringify_pretty");
        return;
    }
    if (name == "json_null") {
        need(0);
        asm_.bl("h_rt_json_null");
        return;
    }
    if (name == "json_bool" || name == "json_int" || name == "json_string" ||
        name == "json_array" || name == "json_object") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_json_" + name.substr(5));
        return;
    }
    if (name == "json_float") {
        need(1);
        evalExpr(e->args[0]);
        asm_.fmovXD(X0, D0);
        asm_.bl("h_rt_json_float");
        return;
    }
    if (name == "tcp_listen") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_tcp_listen");
        return;
    }
    if (name == "tcp_accept") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_tcp_accept");
        return;
    }
    if (name == "tcp_read") {
        need(2);
        int fdSlot = allocSlot();
        evalExpr(e->args[0]);
        stLocal(X0, fdSlot);
        evalExpr(e->args[1]);
        asm_.mov(X1, X0);
        ldLocal(X0, fdSlot);
        asm_.bl("h_rt_tcp_read");
        return;
    }
    if (name == "tcp_write") {
        need(2);
        int fdSlot = allocSlot();
        evalExpr(e->args[0]);
        stLocal(X0, fdSlot);
        evalExpr(e->args[1]);
        asm_.mov(X1, X0);
        ldLocal(X0, fdSlot);
        asm_.bl("h_rt_tcp_write");
        return;
    }
    if (name == "tcp_close") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_tcp_close");
        return;
    }
    if (name == "tcp_connect") {
        need(2);
        int hostSlot = allocSlot();
        evalExpr(e->args[0]);
        stLocal(X0, hostSlot);
        evalExpr(e->args[1]);
        asm_.mov(X1, X0);
        ldLocal(X0, hostSlot);
        asm_.bl("h_rt_tcp_connect");
        return;
    }
    if (name == "spawn") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_thread_spawn");
        return;
    }
    if (name == "__join_capture") {
        need(1);
        evalExpr(e->args[0]);
        asm_.bl("h_rt_thread_join_capture");
        int errSlot = allocSlot();
        int hasSlot = allocSlot();
        stLocal(X0, errSlot);
        asm_.cmpi(X0, 0);
        asm_.cset(X1, NE);
        stLocal(X1, hasSlot);
        emitOptionFromSlots(concrete(e->type), hasSlot, errSlot);
        return;
    }
    if (name == "channel") {
        // channel<T>() = unbounded; channel<T>(capacity) = bounded when the
        // runtime Int capacity is > 0 (h_rt_channel_new_cap validates it).
        if (e->args.size() == 1) {
            evalExpr(e->args[0]);
            asm_.bl("h_rt_channel_new_cap");
            return;
        }
        need(0);
        asm_.bl("h_rt_channel_new");
        return;
    }
    if (name == "filled_array") {
        need(2);
        TypePtr t = concrete(e->type);
        if (!t || t->kind != TypeKind::Array) {
            unsupported(e->loc, "internal error: filled_array is not an array");
        }
        TypePtr elem = concrete(t->args[0]);
        requireConcrete(elem, e->loc, "filled_array element");
        if (needsClone(elem)) {
            int valSlot = allocSlot();
            evalOwned(e->args[0], elem);
            storeResultToSlot(valSlot, elem);
            evalExpr(e->args[1]);
            int nSlot = allocSlot();
            stLocal(X0, nSlot);
            std::string ok = newLabel("fill_ok");
            ldLocal(X1, nSlot);
            asm_.cmpi(X1, 0);
            asm_.bcond(GE, ok);
            panicString("filled_array count must be non-negative");
            asm_.bind(ok);
            ldLocal(X0, nSlot);
            emitArrayNew(elem);
            int arrSlot = allocSlot();
            stLocal(X0, arrSlot);
            ldLocal(X1, arrSlot);
            ldLocal(X0, nSlot);
            asm_.str(X0, X1, 0);
            int idxSlot = allocSlot();
            asm_.movz(X0, 0);
            stLocal(X0, idxSlot);
            std::string loop = newLabel("fill_loop");
            std::string done = newLabel("fill_done");
            asm_.bind(loop);
            ldLocal(X1, idxSlot);
            ldLocal(X2, nSlot);
            asm_.cmp(X1, X2);
            asm_.bcond(GE, done);
            ldLocal(X0, valSlot);
            emitCloneValue(elem);
            ldLocal(X1, arrSlot);
            ldLocal(X2, idxSlot);
            emitStoreElem(X1, X2, X0, elem);
            ldLocal(X1, idxSlot);
            asm_.addi(X1, X1, 1);
            stLocal(X1, idxSlot);
            asm_.b(loop);
            asm_.bind(done);
            ldLocal(X0, arrSlot);
        } else {
            evalExpr(e->args[0]);
            if (isFloatT(elem)) {
                asm_.fmovXD(X16, D0);
                pushX(X16);
            } else {
                pushX(X0);
            }
            evalExpr(e->args[1]);
            asm_.mov(X1, X0);
            popX(X0);
            emitArrayFilled(elem);
        }
        return;
    }
    unsupported(e->loc, "builtin '" + name + "' is not supported by the native backend yet");
}

// ---------------------------------------------------------------------------
// Builtin methods: String, Map, Option/Result, primitives
// ---------------------------------------------------------------------------

void NativeCodegen::emitStringMethod(const ExprPtr& e, const TypePtr& recvT,
                                     const std::string& name) {
    (void)recvT;
    auto need = [&](size_t n) {
        if (e->args.size() != n) {
            unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                    " argument(s), got " + std::to_string(e->args.size()));
        }
    };
    auto evalRecv = [&]() { evalExpr(e->a); };
    if (name == "len") {
        need(0);
        evalRecv();
        asm_.bl("h_rt_str_len");
        return;
    }
    if (name == "is_empty") {
        need(0);
        evalRecv();
        asm_.bl("h_rt_str_len");
        asm_.cmpi(X0, 0);
        asm_.cset(X0, EQ);
        return;
    }
    if (name == "trim" || name == "to_upper" || name == "to_lower" || name == "chars") {
        need(0);
        evalRecv();
        if (name == "trim") asm_.bl("h_rt_str_trim");
        else if (name == "to_upper") asm_.bl("h_rt_str_to_upper");
        else if (name == "to_lower") asm_.bl("h_rt_str_to_lower");
        else asm_.bl("h_rt_str_chars");
        return;
    }
    if (name == "split") {
        need(1);
        evalRecv();
        pushX(X0);
        evalExpr(e->args[0]);
        asm_.mov(X1, X0);
        popX(X0);
        asm_.bl("h_rt_str_split");
        return;
    }
    if (name == "contains" || name == "starts_with" || name == "ends_with") {
        need(1);
        evalRecv();
        pushX(X0);
        evalExpr(e->args[0]);
        asm_.mov(X1, X0);
        popX(X0);
        if (name == "contains") asm_.bl("h_rt_str_contains");
        else if (name == "starts_with") asm_.bl("h_rt_str_starts_with");
        else asm_.bl("h_rt_str_ends_with");
        return;
    }
    if (name == "replace") {
        need(2);
        evalRecv();
        pushX(X0);
        evalExpr(e->args[0]);
        pushX(X0);
        evalExpr(e->args[1]);
        asm_.mov(X2, X0);
        popX(X1);
        popX(X0);
        asm_.bl("h_rt_str_replace");
        return;
    }
    if (name == "repeat") {
        need(1);
        evalRecv();
        pushX(X0);
        evalExpr(e->args[0]);
        asm_.mov(X1, X0);
        popX(X0);
        asm_.bl("h_rt_str_repeat");
        return;
    }
    if (name == "parse_int") {
        need(0);
        evalRecv();
        asm_.bl("h_rt_str_parse_int");
        return;
    }
    if (name == "parse_float") {
        need(0);
        evalRecv();
        asm_.bl("h_rt_str_parse_float");
        return;
    }
    if (name == "slice") {
        need(2);
        evalRecv();
        pushX(X0);
        evalExpr(e->args[0]);
        pushX(X0);
        evalExpr(e->args[1]);
        asm_.mov(X2, X0);
        popX(X1);
        popX(X0);
        asm_.bl("h_rt_str_slice");
        return;
    }
    if (name == "iter" || name == "into_iter") {
        need(0);
        int strSlot = allocSlot();
        evalExpr(e->a);
        stLocal(X0, strSlot);
        int node = emitMakeStringIterNode(strSlot);
        ldLocal(X0, node);
        return;
    }
    unsupported(e->loc, "String method '" + name + "' is not supported by the native backend yet");
}

void NativeCodegen::emitMapMethod(const ExprPtr& e, const TypePtr& recvT, const std::string& name) {
    TypePtr K = concrete(recvT->args[0]);
    TypePtr V = concrete(recvT->args[1]);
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
        stLocal(X0, s);
        return s;
    };
    auto evalKeySlot = [&](const ExprPtr& ke) -> int {
        int s = allocSlot();
        evalOwned(ke, K);
        if (isFloatT(K)) {
            asm_.fmovXD(X16, D0);
            stLocal(X16, s);
        } else {
            stLocal(X0, s);
        }
        return s;
    };
    if (name == "len") {
        need(0);
        evalMap();
        asm_.bl("h_rt_map_len");
        return;
    }
    if (name == "is_empty") {
        need(0);
        evalMap();
        asm_.bl("h_rt_map_len");
        asm_.cmpi(X0, 0);
        asm_.cset(X0, EQ);
        return;
    }
    if (name == "insert") {
        need(2);
        int mapSlot = evalMap();
        int keySlot = evalKeySlot(e->args[0]);
        evalOwned(e->args[1], V);
        if (isFloatT(V)) {
            asm_.fmovXD(X16, D0);
            asm_.mov(X2, X16);
        } else {
            asm_.mov(X2, X0);
        }
        ldLocal(X0, mapSlot);
        ldLocal(X1, keySlot);
        asm_.movAbs(X3, eq);
        asm_.bl("h_rt_map_set");
        asm_.movz(X0, 0);
        return;
    }
    if (name == "contains_key") {
        need(1);
        int mapSlot = evalMap();
        int keySlot = evalKeySlot(e->args[0]);
        ldLocal(X0, mapSlot);
        ldLocal(X1, keySlot);
        asm_.movAbs(X2, eq);
        asm_.bl("h_rt_map_contains");
        return;
    }
    if (name == "clear") {
        need(0);
        evalMap();
        asm_.bl("h_rt_map_clear");
        asm_.movz(X0, 0);
        return;
    }
    if (name == "keys" || name == "values") {
        need(0);
        int mapSlot = evalMap();
        TypePtr et = name == "keys" ? K : V;
        std::string cl = needsClone(et) ? ensureCloneHelper(et) : "";
        ldLocal(X0, mapSlot);
        if (cl.empty()) asm_.movz(X1, 0);
        else asm_.movAbs(X1, cl);
        asm_.bl(name == "keys" ? "h_rt_map_keys" : "h_rt_map_values");
        if (isBoolElem(et)) emitBoolArrayFromSlots();
        return;
    }
    if (name == "get") {
        need(1);
        int mapSlot = evalMap();
        int keySlot = evalKeySlot(e->args[0]);
        ldLocal(X0, mapSlot);
        ldLocal(X1, keySlot);
        asm_.movAbs(X2, eq);
        asm_.bl("h_rt_map_get");
        int valSlot = allocSlot();
        stLocal(X0, valSlot);
        std::string foundL = newLabel("mapget_found");
        std::string doneL = newLabel("mapget_done");
        asm_.cbnz(X1, foundL);
        emitMakeOptResult(concrete(e->type), false, -1);
        asm_.b(doneL);
        asm_.bind(foundL);
        if (needsClone(V)) {
            ldLocal(X0, valSlot);
            emitCloneValue(V);
            stLocal(X0, valSlot);
        }
        emitMakeOptResult(concrete(e->type), true, valSlot);
        asm_.bind(doneL);
        return;
    }
    if (name == "remove") {
        need(1);
        int mapSlot = evalMap();
        int keySlot = evalKeySlot(e->args[0]);
        ldLocal(X0, mapSlot);
        ldLocal(X1, keySlot);
        asm_.movAbs(X2, eq);
        asm_.bl("h_rt_map_remove");
        int valSlot = allocSlot();
        stLocal(X0, valSlot);
        std::string foundL = newLabel("maprm_found");
        std::string doneL = newLabel("maprm_done");
        asm_.cbnz(X1, foundL);
        emitMakeOptResult(concrete(e->type), false, -1);
        asm_.b(doneL);
        asm_.bind(foundL);
        emitMakeOptResult(concrete(e->type), true, valSlot);
        asm_.bind(doneL);
        return;
    }
    if (name == "keys_iter" || name == "values_iter" || name == "iter" ||
        name == "into_iter") {
        need(0);
        int mapSlot = allocSlot();
        evalExpr(e->a);
        stLocal(X0, mapSlot);
        // Map iterators are snapshots: the runtime helpers build fresh arrays
        // of deep-cloned keys/values, so later map mutations cannot affect an
        // iterator that was already created.
        auto mapArray = [&](bool keys) -> int {
            TypePtr et = keys ? K : V;
            std::string cl = needsClone(et) ? ensureCloneHelper(et) : "";
            ldLocal(X0, mapSlot);
            if (cl.empty()) asm_.movz(X1, 0);
            else asm_.movAbs(X1, cl);
            asm_.bl(keys ? "h_rt_map_keys" : "h_rt_map_values");
            if (isBoolElem(et)) emitBoolArrayFromSlots();
            int s = allocSlot();
            stLocal(X0, s);
            return s;
        };
        if (name == "keys_iter") {
            int arrSlot = mapArray(true);
            int node = emitMakeArrayIterNode(K, arrSlot);
            ldLocal(X0, node);
            return;
        }
        if (name == "values_iter") {
            int arrSlot = mapArray(false);
            int node = emitMakeArrayIterNode(V, arrSlot);
            ldLocal(X0, node);
            return;
        }
        int kArr = mapArray(true);
        int vArr = mapArray(false);
        int kNode = emitMakeArrayIterNode(K, kArr);
        int vNode = emitMakeArrayIterNode(V, vArr);
        TypePtr pairT = concrete(e->type)->args[0];
        IterSpec spec;
        spec.kind = IterSpec::Kind::Zip;
        spec.elem = pairT;
        spec.inner = K;
        spec.second = V;
        auto labels = ensureIterHelpers(spec);
        int node = allocIterNode(32, labels.first, labels.second);
        ldLocal(X1, kNode);
        ldLocal(X2, node);
        asm_.str(X1, X2, 16);
        ldLocal(X1, vNode);
        asm_.str(X1, X2, 24);
        ldLocal(X0, node);
        return;
    }
    unsupported(e->loc, "Map method '" + name + "' is not supported by the native backend yet");
}

void NativeCodegen::emitSetMethod(const ExprPtr& e, const TypePtr& recvT, const std::string& name) {
    if (recvT->args.empty()) {
        unsupported(e->loc, "internal error: Set method without an element type");
    }
    TypePtr T = concrete(recvT->args[0]);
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
        stLocal(X0, s);
        return s;
    };
    auto evalElemSlot = [&](const ExprPtr& ve) -> int {
        int s = allocSlot();
        evalOwned(ve, T);
        if (isFloatT(T)) {
            asm_.fmovXD(X16, D0);
            stLocal(X16, s);
        } else {
            if (T->kind == TypeKind::Unit) asm_.movz(X0, 0);
            stLocal(X0, s);
        }
        return s;
    };
    if (name == "len") {
        need(0);
        evalSet();
        asm_.bl("h_rt_set_len");
        return;
    }
    if (name == "is_empty") {
        need(0);
        evalSet();
        asm_.bl("h_rt_set_len");
        asm_.cmpi(X0, 0);
        asm_.cset(X0, EQ);
        return;
    }
    if (name == "insert") {
        need(1);
        int setSlot = evalSet();
        int elemSlot = evalElemSlot(e->args[0]);
        ldLocal(X0, setSlot);
        ldLocal(X1, elemSlot);
        asm_.movAbs(X2, eq);
        asm_.bl("h_rt_set_insert");  // x0 = 1 when newly inserted
        return;
    }
    if (name == "contains") {
        need(1);
        int setSlot = evalSet();
        int elemSlot = evalElemSlot(e->args[0]);
        ldLocal(X0, setSlot);
        ldLocal(X1, elemSlot);
        asm_.movAbs(X2, eq);
        asm_.bl("h_rt_set_contains");
        return;
    }
    if (name == "remove") {
        need(1);
        int setSlot = evalSet();
        int elemSlot = evalElemSlot(e->args[0]);
        ldLocal(X0, setSlot);
        ldLocal(X1, elemSlot);
        asm_.movAbs(X2, eq);
        asm_.bl("h_rt_set_remove");  // x0 = 1 when removed
        return;
    }
    if (name == "clear") {
        need(0);
        evalSet();
        asm_.bl("h_rt_set_clear");
        asm_.movz(X0, 0);
        return;
    }
    if (name == "values") {
        need(0);
        int setSlot = evalSet();
        ldLocal(X0, setSlot);
        if (!cl.empty()) asm_.movAbs(X1, cl); else asm_.movz(X1, 0);
        asm_.bl("h_rt_set_values");
        if (isBoolElem(T)) emitBoolArrayFromSlots();
        return;
    }
    if (name == "iter" || name == "into_iter") {
        need(0);
        int setSlot = evalSet();
        // Snapshot: values() deep-clones borrowed elements, so later set
        // mutations cannot affect an iterator that was already created.
        ldLocal(X0, setSlot);
        if (!cl.empty()) asm_.movAbs(X1, cl); else asm_.movz(X1, 0);
        asm_.bl("h_rt_set_values");
        if (isBoolElem(T)) emitBoolArrayFromSlots();
        int arrSlot = allocSlot();
        stLocal(X0, arrSlot);
        int node = emitMakeArrayIterNode(T, arrSlot);
        ldLocal(X0, node);
        return;
    }
    unsupported(e->loc, "Set method '" + name + "' is not supported by the native backend yet");
}

void NativeCodegen::emitOptionResultMethod(const ExprPtr& e, const TypePtr& recvT,
                                           const std::string& name, bool isResult) {
    TypePtr T = concrete(recvT->args[0]);
    TypePtr E;
    if (isResult) E = concrete(recvT->args[1]);
    auto need = [&](size_t n) {
        if (e->args.size() != n) {
            unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                    " argument(s), got " + std::to_string(e->args.size()));
        }
    };
    if (name == "is_some" || name == "is_none" || name == "is_ok" || name == "is_err") {
        need(0);
        evalExpr(e->a);
        asm_.ldr(X0, X0, 0);
        asm_.cmpi(X0, 0);
        bool wantZero = (name == "is_some" || name == "is_ok");
        asm_.cset(X0, wantZero ? EQ : NE);
        return;
    }
    if (name == "unwrap" || name == "unwrap_err") {
        need(0);
        int ptrSlot = allocSlot();
        evalExpr(e->a);
        stLocal(X0, ptrSlot);
        std::string ok = newLabel("unwrap_ok");
        asm_.ldr(X1, X0, 0);
        if (name == "unwrap") {
            asm_.cmpi(X1, 0);
            asm_.bcond(EQ, ok);
            panicString(isResult ? "unwrap() called on Err" : "unwrap() called on None");
        } else {
            asm_.cmpi(X1, 1);
            asm_.bcond(EQ, ok);
            panicString("unwrap_err() called on Ok");
        }
        asm_.bind(ok);
        ldLocal(X0, ptrSlot);
        asm_.ldr(X0, X0, 8);
        TypePtr payload = name == "unwrap" ? T : E;
        if (needsClone(payload)) emitCloneValue(payload);
        if (isFloatT(payload)) asm_.fmovDX(D0, X0);
        return;
    }
    if (name == "unwrap_or") {
        need(1);
        int ptrSlot = allocSlot();
        evalExpr(e->a);
        stLocal(X0, ptrSlot);
        int defSlot = allocSlot();
        evalOwned(e->args[0], T);
        if (isFloatT(T)) {
            asm_.fmovXD(X16, D0);
            stLocal(X16, defSlot);
        } else {
            stLocal(X0, defSlot);
        }
        std::string someL = newLabel("unw_or_some");
        std::string doneL = newLabel("unw_or_done");
        ldLocal(X0, ptrSlot);
        asm_.ldr(X1, X0, 0);
        asm_.cmpi(X1, 0);
        asm_.bcond(EQ, someL);
        ldLocal(X0, defSlot);
        if (isFloatT(T)) asm_.fmovDX(D0, X0);
        asm_.b(doneL);
        asm_.bind(someL);
        ldLocal(X0, ptrSlot);
        asm_.ldr(X0, X0, 8);
        if (needsClone(T)) emitCloneValue(T);
        if (isFloatT(T)) asm_.fmovDX(D0, X0);
        asm_.bind(doneL);
        return;
    }
    if (name == "expect") {
        need(1);
        int ptrSlot = allocSlot();
        evalExpr(e->a);
        stLocal(X0, ptrSlot);
        int msgSlot = allocSlot();
        evalExpr(e->args[0]);
        stLocal(X0, msgSlot);
        std::string ok = newLabel("expect_ok");
        ldLocal(X0, ptrSlot);
        asm_.ldr(X1, X0, 0);
        asm_.cmpi(X1, 0);
        asm_.bcond(EQ, ok);
        ldLocal(X0, msgSlot);
        asm_.bl("h_rt_panic");
        asm_.bind(ok);
        ldLocal(X0, ptrSlot);
        asm_.ldr(X0, X0, 8);
        if (needsClone(T)) emitCloneValue(T);
        if (isFloatT(T)) asm_.fmovDX(D0, X0);
        return;
    }
    if (name == "map" || name == "and_then" || name == "map_err") {
        need(1);
        bool isErrMap = (name == "map_err");
        TypePtr srcPayload = isErrMap ? E : T;
        TypePtr resultEnum = concrete(e->type);
        TypePtr dstPayload = resultEnum->args[0];
        if (name == "map" && isResult) dstPayload = resultEnum->args[0];
        if (isErrMap) dstPayload = resultEnum->args[1];
        int ptrSlot = allocSlot();
        evalExpr(e->a);
        stLocal(X0, ptrSlot);
        int clSlot = allocSlot();
        evalExpr(e->args[0]);
        stLocal(X0, clSlot);
        std::string firstL = newLabel("optmap_first");
        std::string secondL = newLabel("optmap_second");
        std::string doneL = newLabel("optmap_done");
        ldLocal(X0, ptrSlot);
        asm_.ldr(X1, X0, 0);
        asm_.cmpi(X1, 0);
        asm_.bcond(EQ, firstL);
        // tag 1: None for Option, Err for Result
        if (name == "and_then") {
            emitMakeOptResult(resultEnum, false, -1);
            asm_.b(doneL);
        } else if (isErrMap) {
            // map_err on Err: call f(payload E), build Err(result)
            int eSlot = allocSlot();
            ldLocal(X0, ptrSlot);
            asm_.ldr(X0, X0, 8);
            stLocal(X0, eSlot);
            emitClosureCallSlot(clSlot, {E}, {eSlot});
            int resSlot = allocSlot();
            if (isFloatT(dstPayload)) {
                asm_.fmovXD(X16, D0);
                stLocal(X16, resSlot);
            } else {
                stLocal(X0, resSlot);
            }
            emitMakeOptResult(resultEnum, false, resSlot);
            asm_.b(doneL);
        } else {
            // Option.map on None; Result.map on Err: propagate payload (cloned if needed)
            int eSlot = allocSlot();
            ldLocal(X0, ptrSlot);
            asm_.ldr(X0, X0, 8);
            if (isResult && needsClone(E)) emitCloneValue(E);
            stLocal(X0, eSlot);
            emitMakeOptResult(resultEnum, false, eSlot);
            asm_.b(doneL);
        }
        asm_.bind(firstL);
        // tag 0: Some / Ok
        if (name == "and_then") {
            int tSlot = allocSlot();
            ldLocal(X0, ptrSlot);
            asm_.ldr(X0, X0, 8);
            stLocal(X0, tSlot);
            emitClosureCallSlot(clSlot, {T}, {tSlot});
            asm_.b(doneL);
        } else if (isErrMap) {
            // map_err on Ok: propagate Ok payload cloned if needed
            int tSlot = allocSlot();
            ldLocal(X0, ptrSlot);
            asm_.ldr(X0, X0, 8);
            if (needsClone(T)) emitCloneValue(T);
            stLocal(X0, tSlot);
            emitMakeOptResult(resultEnum, true, tSlot);
            asm_.b(doneL);
        } else {
            int srcSlot = allocSlot();
            ldLocal(X0, ptrSlot);
            asm_.ldr(X0, X0, 8);
            stLocal(X0, srcSlot);
            emitClosureCallSlot(clSlot, {T}, {srcSlot});
            int resSlot = allocSlot();
            if (isFloatT(dstPayload)) {
                asm_.fmovXD(X16, D0);
                stLocal(X16, resSlot);
            } else {
                stLocal(X0, resSlot);
            }
            emitMakeOptResult(resultEnum, true, resSlot);
            asm_.b(doneL);
        }
        asm_.bind(doneL);
        return;
    }
    unsupported(e->loc, "method '" + name + "' on Option/Result is not supported by the native "
                        "backend yet");
}

void NativeCodegen::emitJsonMethod(const ExprPtr& e, const std::string& name) {
    auto need = [&](size_t n) {
        if (e->args.size() != n) {
            unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                    " argument(s), got " + std::to_string(e->args.size()));
        }
    };
    if (name == "is_null" || name == "is_bool" || name == "is_int" || name == "is_float" ||
        name == "is_string" || name == "is_array" || name == "is_object" ||
        name == "as_bool" || name == "as_int" || name == "as_float" || name == "as_string" ||
        name == "as_array" || name == "as_object") {
        need(0);
        evalExpr(e->a);
        asm_.bl("h_rt_json_" + name);
        return;
    }
    if (name == "to_string") {
        need(0);
        evalExpr(e->a);
        asm_.bl("h_rt_json_to_string");
        return;
    }
    if (name == "to_pretty") {
        need(0);
        evalExpr(e->a);
        asm_.bl("h_rt_json_to_pretty");
        return;
    }
    if (name == "len") {
        need(0);
        evalExpr(e->a);
        asm_.bl("h_rt_json_len");
        return;
    }
    if (name == "get" || name == "at") {
        need(1);
        int recvSlot = allocSlot();
        evalExpr(e->a);
        stLocal(X0, recvSlot);
        evalExpr(e->args[0]);
        asm_.mov(X1, X0);
        ldLocal(X0, recvSlot);
        asm_.bl(name == "get" ? "h_rt_json_get" : "h_rt_json_at");
        return;
    }
    unsupported(e->loc, "Json method '" + name + "' is not supported by the native backend yet");
}

// ---------------------------------------------------------------------------
// Atomic handle methods (AtomicBool / AtomicU8 / AtomicU16 / AtomicU32 /
// AtomicU64 / AtomicUsize).
//
// An atomic value is an 8-byte heap pointer (bump-allocated, 8-byte aligned,
// never freed). Copying the handle copies the pointer, so all copies share the
// same cell. Value arguments are truncated to the atomic's width by the narrow
// store instructions; loads zero-extend to Int (AtomicBool yields Bool 0/1).
//
// Ordering scheme (AArch64, LSE-free, passed by memory order):
//   load  Relaxed -> LDR*, Acquire -> LDAR*, SeqCst -> LDAR* + DMB ISH
//   store Relaxed -> STR*, Release -> STLR*, SeqCst -> STLR* + DMB ISH
//   swap/fetch_*: LDXR*/STXR* exclusive loop; LDXR* is replaced by LDAXR*
//         when the ordering has acquire semantics and STXR* by STLXR* when it
//         has release semantics; SeqCst adds DMB ISH before and after the loop.
//   compare_exchange(_weak): LDAXR*/LDXR* load part (acquire if success or
//         failure requires it), STLXR*/STXR* store part (release if success
//         requires it), CLREX on the mismatch path; SeqCst adds DMB ISH before
//         the loop and after the successful store / failed load.
// Dynamic orderings (variables/constants, not direct Ordering::X arguments)
// are validated at runtime and dispatched to the same instruction sequences
// (RMW uses the acquire+release exclusive pair, with conditional DMB ISH for
// SeqCst). Runtime panics: "invalid ordering for atomic load (load allows
// Relaxed, Acquire, or SeqCst)", "... atomic store ...", "invalid failure
// ordering for compare_exchange (failure must be Relaxed, Acquire, or
// SeqCst)", "failure ordering cannot be stronger than success ordering",
// "invalid memory ordering value".
// ---------------------------------------------------------------------------
void NativeCodegen::emitAtomicMethod(const ExprPtr& e, const TypePtr& rt,
                                     const std::string& name) {
    const AtomicKind kind = rt->atomic_kind;
    const int width = atomicWidthBytes(kind);
    const bool isBool = kind == AtomicKind::Bool;
    auto need = [&](size_t n) {
        if (e->args.size() != n) {
            unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                    " argument(s), got " + std::to_string(e->args.size()));
        }
    };
    auto evalSlot = [&](size_t i) -> int {
        int s = allocSlot();
        evalExpr(e->args[i]);
        stLocal(X0, s);
        return s;
    };
    // Build a Result<T, T> handle: tag 0 = Ok, tag 1 = Err; payload at +8.
    auto emitResultHandle = [&](uint64_t tag, int valReg) {
        int valSlot = allocSlot();
        stLocal(valReg, valSlot);
        asm_.movImm(X0, 16);
        asm_.bl("h_rt_alloc");
        int ptrSlot = allocSlot();
        stLocal(X0, ptrSlot);
        ldLocal(X2, valSlot);
        ldLocal(X3, ptrSlot);
        asm_.movImm(X1, tag);
        asm_.str(X1, X3, 0);
        asm_.str(X2, X3, 8);
        asm_.mov(X0, X3);
    };

    // Receiver is always evaluated first.
    int hSlot = allocSlot();
    evalExpr(e->a);
    stLocal(X0, hSlot);

    if (name == "load") {
        need(1);
        int oSlot = evalSlot(0);
        ldLocal(X0, hSlot);
        int ov = -1;
        if (orderingConstantValue(e->args[0], &ov)) {
            if (ov == kOrderingRelaxed) {
                emitAtomicPlainLoad(asm_, X1, X0, width);
            } else if (ov == kOrderingAcquire) {
                emitAtomicAcquireLoad(asm_, X1, X0, width);
            } else if (ov == kOrderingSeqCst) {
                emitAtomicAcquireLoad(asm_, X1, X0, width);
                asm_.dmbIsh();
            } else {
                unsupported(e->args[0]->loc, "invalid ordering for atomic load");
            }
            asm_.mov(X0, X1);
            return;
        }
        ldLocal(X2, oSlot);
        std::string bad = newLabel("atomic_ld_bad");
        std::string after = newLabel("atomic_ld_after");
        std::string relaxedL = newLabel("atomic_ld_relaxed");
        std::string doneL = newLabel("atomic_ld_done");
        asm_.cmpi(X2, 4);
        asm_.bcond(HI, bad);
        asm_.movz(X3, 2);
        asm_.and_(X3, X2, X3);
        asm_.cbnz(X3, bad);
        asm_.cbz(X2, relaxedL);
        emitAtomicAcquireLoad(asm_, X1, X0, width);
        asm_.cmpi(X2, 4);
        asm_.bcond(NE, doneL);
        asm_.dmbIsh();
        asm_.b(doneL);
        asm_.bind(relaxedL);
        emitAtomicPlainLoad(asm_, X1, X0, width);
        asm_.bind(doneL);
        asm_.mov(X0, X1);
        asm_.b(after);
        asm_.bind(bad);
        panicString("invalid ordering for atomic load (load allows Relaxed, Acquire, or SeqCst)");
        asm_.bind(after);
        return;
    }

    if (name == "store") {
        need(2);
        int vSlot = evalSlot(0);
        int oSlot = evalSlot(1);
        ldLocal(X0, hSlot);
        ldLocal(X1, vSlot);
        int ov = -1;
        if (orderingConstantValue(e->args[1], &ov)) {
            if (ov == kOrderingRelaxed) {
                emitAtomicPlainStore(asm_, X1, X0, width);
            } else if (ov == kOrderingRelease) {
                emitAtomicReleaseStore(asm_, X1, X0, width);
            } else if (ov == kOrderingSeqCst) {
                emitAtomicReleaseStore(asm_, X1, X0, width);
                asm_.dmbIsh();
            } else {
                unsupported(e->args[1]->loc, "invalid ordering for atomic store");
            }
            asm_.movz(X0, 0);
            return;
        }
        ldLocal(X2, oSlot);
        std::string bad = newLabel("atomic_st_bad");
        std::string after = newLabel("atomic_st_after");
        std::string relaxedL = newLabel("atomic_st_relaxed");
        std::string doneL = newLabel("atomic_st_done");
        asm_.cmpi(X2, 4);
        asm_.bcond(HI, bad);
        asm_.movz(X3, 1);
        asm_.and_(X3, X2, X3);
        asm_.cbnz(X3, bad);
        asm_.cbz(X2, relaxedL);
        emitAtomicReleaseStore(asm_, X1, X0, width);
        asm_.cmpi(X2, 4);
        asm_.bcond(NE, doneL);
        asm_.dmbIsh();
        asm_.b(doneL);
        asm_.bind(relaxedL);
        emitAtomicPlainStore(asm_, X1, X0, width);
        asm_.bind(doneL);
        asm_.movz(X0, 0);
        asm_.b(after);
        asm_.bind(bad);
        panicString("invalid ordering for atomic store (store allows Relaxed, Release, or SeqCst)");
        asm_.bind(after);
        return;
    }

    if (name == "swap" || name == "fetch_add" || name == "fetch_sub" ||
        name == "fetch_and" || name == "fetch_or" || name == "fetch_xor") {
        need(2);
        int vSlot = evalSlot(0);
        int oSlot = evalSlot(1);
        int ov = -1;
        bool known = orderingConstantValue(e->args[1], &ov);
        ldLocal(X0, hSlot);
        ldLocal(X4, vSlot);
        auto computeNew = [&](int newReg) {
            if (name == "swap") asm_.mov(newReg, X4);
            else if (name == "fetch_add") asm_.add(newReg, X2, X4);
            else if (name == "fetch_sub") asm_.sub(newReg, X2, X4);
            else if (name == "fetch_and") asm_.and_(newReg, X2, X4);
            else if (name == "fetch_or") asm_.orr(newReg, X2, X4);
            else asm_.eor(newReg, X2, X4);
        };
        if (known) {
            bool acq = ov == kOrderingAcquire || ov == kOrderingAcqRel ||
                       ov == kOrderingSeqCst;
            bool rel = ov == kOrderingRelease || ov == kOrderingAcqRel ||
                       ov == kOrderingSeqCst;
            bool seq = ov == kOrderingSeqCst;
            if (ov < 0 || ov > 4) unsupported(e->args[1]->loc, "invalid memory ordering value");
            if (seq) asm_.dmbIsh();
            std::string loop = newLabel("atomic_rmw");
            asm_.bind(loop);
            emitAtomicLoadExclusive(asm_, X2, X0, width, acq);
            computeNew(X1);
            emitAtomicStoreExclusive(asm_, X3, X1, X0, width, rel);
            asm_.cbnz(X3, loop);
            if (seq) asm_.dmbIsh();
            asm_.mov(X0, X2);
            return;
        }
        ldLocal(X5, oSlot);
        std::string bad = newLabel("atomic_rmw_bad");
        std::string after = newLabel("atomic_rmw_after");
        std::string noPre = newLabel("atomic_rmw_nopre");
        std::string noPost = newLabel("atomic_rmw_nopost");
        std::string loop = newLabel("atomic_rmw");
        asm_.cmpi(X5, 4);
        asm_.bcond(HI, bad);
        asm_.cmpi(X5, 4);
        asm_.bcond(NE, noPre);
        asm_.dmbIsh();
        asm_.bind(noPre);
        asm_.bind(loop);
        emitAtomicLoadExclusive(asm_, X2, X0, width, true);
        computeNew(X1);
        emitAtomicStoreExclusive(asm_, X3, X1, X0, width, true);
        asm_.cbnz(X3, loop);
        asm_.cmpi(X5, 4);
        asm_.bcond(NE, noPost);
        asm_.dmbIsh();
        asm_.bind(noPost);
        asm_.mov(X0, X2);
        asm_.b(after);
        asm_.bind(bad);
        panicString("invalid memory ordering value");
        asm_.bind(after);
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
        auto maskExpected = [&]() {
            if (isBool || width >= 8) return;
            uint64_t mask = width == 1 ? 0xFFULL : (width == 2 ? 0xFFFFULL : 0xFFFFFFFFULL);
            asm_.movImm(X6, mask);
            asm_.and_(X5, X5, X6);
        };
        if (succKnown && failKnown) {
            bool succAcq = succOv == kOrderingAcquire || succOv == kOrderingAcqRel ||
                           succOv == kOrderingSeqCst;
            bool succRel = succOv == kOrderingRelease || succOv == kOrderingAcqRel ||
                           succOv == kOrderingSeqCst;
            bool failAcq = failOv == kOrderingAcquire || failOv == kOrderingSeqCst;
            bool seq = succOv == kOrderingSeqCst || failOv == kOrderingSeqCst;
            bool loadAcq = succAcq || failAcq;
            bool storeRel = succRel;
            ldLocal(X0, hSlot);
            ldLocal(X4, newSlot);
            ldLocal(X5, curSlot);
            maskExpected();
            if (seq) asm_.dmbIsh();
            std::string loop = newLabel("atomic_cas");
            std::string mismatch = newLabel("atomic_cas_mismatch");
            std::string after = newLabel("atomic_cas_after");
            asm_.bind(loop);
            emitAtomicLoadExclusive(asm_, X2, X0, width, loadAcq);
            asm_.cmp(X2, X5);
            asm_.bcond(NE, mismatch);
            emitAtomicStoreExclusive(asm_, X3, X4, X0, width, storeRel);
            asm_.cbnz(X3, loop);
            if (seq) asm_.dmbIsh();
            emitResultHandle(0, X2);
            asm_.b(after);
            asm_.bind(mismatch);
            asm_.clrex();
            if (seq) asm_.dmbIsh();
            emitResultHandle(1, X2);
            asm_.bind(after);
            return;
        }
        // Dynamic ordering path: validate both orderings and the
        // success/failure combination at runtime, then use the
        // acquire+release exclusive pair with conditional SeqCst barriers.
        ldLocal(X5, succSlot);  // success ordering
        ldLocal(X6, failSlot);  // failure ordering
        std::string badValue = newLabel("atomic_cas_badval");
        std::string badFailure = newLabel("atomic_cas_badfail");
        std::string badStrength = newLabel("atomic_cas_badstrength");
        std::string after = newLabel("atomic_cas_after");
        std::string setSeq = newLabel("atomic_cas_setseq");
        std::string seqReady = newLabel("atomic_cas_seqready");
        std::string noPre = newLabel("atomic_cas_nopre");
        std::string noPostS = newLabel("atomic_cas_noposts");
        std::string noPostF = newLabel("atomic_cas_nopostf");
        std::string loop = newLabel("atomic_cas");
        std::string mismatch = newLabel("atomic_cas_mismatch");
        std::string strSeq = newLabel("atomic_cas_strseq");
        std::string ordersOk = newLabel("atomic_cas_ordersok");
        asm_.cmpi(X5, 4);
        asm_.bcond(HI, badValue);
        asm_.cmpi(X6, 4);
        asm_.bcond(HI, badValue);
        asm_.movz(X7, 2);
        asm_.and_(X7, X6, X7);
        asm_.cbnz(X7, badFailure);
        asm_.cmpi(X6, 1);
        asm_.bcond(NE, strSeq);
        asm_.cbz(X5, badStrength);
        asm_.bind(strSeq);
        asm_.cmpi(X6, 4);
        asm_.bcond(NE, ordersOk);
        asm_.cmpi(X5, 4);
        asm_.bcond(NE, badStrength);
        asm_.bind(ordersOk);
        asm_.movz(X7, 0);
        asm_.cmpi(X5, 4);
        asm_.bcond(EQ, setSeq);
        asm_.cmpi(X6, 4);
        asm_.bcond(NE, seqReady);
        asm_.bind(setSeq);
        asm_.movz(X7, 1);
        asm_.bind(seqReady);
        asm_.cbz(X7, noPre);
        asm_.dmbIsh();
        asm_.bind(noPre);
        ldLocal(X0, hSlot);
        ldLocal(X4, newSlot);
        ldLocal(X5, curSlot);
        maskExpected();
        asm_.bind(loop);
        emitAtomicLoadExclusive(asm_, X2, X0, width, true);
        asm_.cmp(X2, X5);
        asm_.bcond(NE, mismatch);
        emitAtomicStoreExclusive(asm_, X3, X4, X0, width, true);
        asm_.cbnz(X3, loop);
        asm_.cbz(X7, noPostS);
        asm_.dmbIsh();
        asm_.bind(noPostS);
        emitResultHandle(0, X2);
        asm_.b(after);
        asm_.bind(mismatch);
        asm_.clrex();
        asm_.cbz(X7, noPostF);
        asm_.dmbIsh();
        asm_.bind(noPostF);
        emitResultHandle(1, X2);
        asm_.b(after);
        asm_.bind(badValue);
        panicString("invalid memory ordering value");
        asm_.bind(badFailure);
        panicString("invalid failure ordering for compare_exchange (failure must be Relaxed, "
                    "Acquire, or SeqCst)");
        asm_.bind(badStrength);
        panicString("failure ordering cannot be stronger than success ordering");
        asm_.bind(after);
        return;
    }

    unsupported(e->loc, typeToString(rt) + " has no method '" + name + "'");
}

void NativeCodegen::emitSyncMethod(const ExprPtr& e, const TypePtr& rt,
                                   const std::string& name) {
    auto guardPayload = [&](const char* what) -> TypePtr {
        if (rt->args.empty()) unsupported(e->loc, std::string("internal error: ") + what +
                                                      " without a payload type");
        TypePtr T = concrete(rt->args[0]);
        requireConcrete(T, e->loc, what);
        return T;
    };
    // Convert the value in X0 (or D0 for Float) to its payload bit pattern.
    auto resultToBits = [&](const TypePtr& T) {
        if (isFloatT(T)) asm_.fmovXD(X0, D0);
        else if (T->kind == TypeKind::Unit) asm_.movz(X0, 0);
    };
    auto bitsToResult = [&](const TypePtr& T) {
        if (isFloatT(T)) asm_.fmovDX(D0, X0);
    };

    if (rt->kind == TypeKind::Mutex) {
        TypePtr T = guardPayload("Mutex payload");
        if (name == "lock") {
            evalExpr(e->a);
            asm_.bl("h_rt_mutex_lock");
            return;
        }
        if (name == "try_lock") {
            int mSlot = allocSlot();
            evalExpr(e->a);
            stLocal(X0, mSlot);
            asm_.bl("h_rt_mutex_trylock");
            int hasSlot = allocSlot();
            stLocal(X0, hasSlot);
            int valSlot = allocSlot();
            std::string noneL = newLabel("mtx_try_none");
            asm_.movz(X0, 0);
            ldLocal(X1, hasSlot);
            asm_.cbz(X1, noneL);
            ldLocal(X0, mSlot);
            asm_.bind(noneL);
            stLocal(X0, valSlot);
            emitOptionFromSlots(concrete(e->type), hasSlot, valSlot);
            return;
        }
        if (name == "with") {
            // Scoped lock: lock, pass a clone of the payload to the closure,
            // store the closure result back into the payload, unlock, yield
            // an owned copy of the new payload. There is no unwinding: a
            // panic inside the closure leaves the lock held (documented).
            int mSlot = allocSlot();
            evalExpr(e->a);
            stLocal(X0, mSlot);
            int clSlot = allocSlot();
            evalExpr(e->args[0]);
            stLocal(X0, clSlot);
            ldLocal(X0, mSlot);
            asm_.bl("h_rt_mutex_lock");
            int gSlot = allocSlot();
            stLocal(X0, gSlot);
            int argSlot = allocSlot();
            ldLocal(X1, gSlot);
            asm_.ldr(X0, X1, H_MTX_VALUE);  // X0 holds the payload bits for every T
            if (needsClone(T)) emitCloneValue(T);
            stLocal(X0, argSlot);
            emitClosureCallSlot(clSlot, {T}, {argSlot});
            resultToBits(T);
            int resSlot = allocSlot();
            stLocal(X0, resSlot);
            ldLocal(X1, gSlot);
            ldLocal(X0, resSlot);
            asm_.str(X0, X1, H_MTX_VALUE);
            int retSlot = allocSlot();
            ldLocal(X0, resSlot);
            if (needsClone(T)) emitCloneValue(T);
            stLocal(X0, retSlot);
            ldLocal(X0, gSlot);
            asm_.bl("h_rt_mutex_unlock");
            ldLocal(X0, retSlot);
            bitsToResult(T);
            return;
        }
        unsupported(e->loc, "Mutex has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::MutexGuard) {
        TypePtr T = guardPayload("MutexGuard payload");
        if (name == "get") {
            evalExpr(e->a);
            asm_.ldr(X0, X0, H_MTX_VALUE);
            if (needsClone(T)) emitCloneValue(T);
            bitsToResult(T);
            return;
        }
        if (name == "set") {
            int gSlot = allocSlot();
            evalExpr(e->a);
            stLocal(X0, gSlot);
            evalOwned(e->args[0], T);
            resultToBits(T);
            ldLocal(X1, gSlot);
            asm_.str(X0, X1, H_MTX_VALUE);
            asm_.movz(X0, 0);
            return;
        }
        if (name == "unlock") {
            evalExpr(e->a);
            asm_.bl("h_rt_mutex_unlock");
            return;
        }
        unsupported(e->loc, "MutexGuard has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::RwLock) {
        TypePtr T = guardPayload("RwLock payload");
        if (name == "read") {
            evalExpr(e->a);
            asm_.bl("h_rt_rwlock_read");
            return;
        }
        if (name == "write") {
            evalExpr(e->a);
            asm_.bl("h_rt_rwlock_write");
            return;
        }
        if (name == "try_read" || name == "try_write") {
            int mSlot = allocSlot();
            evalExpr(e->a);
            stLocal(X0, mSlot);
            asm_.bl(name == "try_read" ? "h_rt_rwlock_try_read" : "h_rt_rwlock_try_write");
            int hasSlot = allocSlot();
            stLocal(X0, hasSlot);
            int valSlot = allocSlot();
            std::string noneL = newLabel("rw_try_none");
            asm_.movz(X0, 0);
            ldLocal(X1, hasSlot);
            asm_.cbz(X1, noneL);
            ldLocal(X0, mSlot);
            asm_.bind(noneL);
            stLocal(X0, valSlot);
            emitOptionFromSlots(concrete(e->type), hasSlot, valSlot);
            return;
        }
        unsupported(e->loc, "RwLock has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::RwReadGuard) {
        TypePtr T = guardPayload("RwReadGuard payload");
        if (name == "get") {
            evalExpr(e->a);
            asm_.ldr(X0, X0, H_RW_VALUE);
            if (needsClone(T)) emitCloneValue(T);
            bitsToResult(T);
            return;
        }
        if (name == "unlock") {
            evalExpr(e->a);
            asm_.bl("h_rt_rwlock_read_unlock");
            return;
        }
        unsupported(e->loc, "RwReadGuard has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::RwWriteGuard) {
        TypePtr T = guardPayload("RwWriteGuard payload");
        if (name == "get") {
            evalExpr(e->a);
            asm_.ldr(X0, X0, H_RW_VALUE);
            if (needsClone(T)) emitCloneValue(T);
            bitsToResult(T);
            return;
        }
        if (name == "set") {
            int gSlot = allocSlot();
            evalExpr(e->a);
            stLocal(X0, gSlot);
            evalOwned(e->args[0], T);
            resultToBits(T);
            ldLocal(X1, gSlot);
            asm_.str(X0, X1, H_RW_VALUE);
            asm_.movz(X0, 0);
            return;
        }
        if (name == "unlock") {
            evalExpr(e->a);
            asm_.bl("h_rt_rwlock_write_unlock");
            return;
        }
        unsupported(e->loc, "RwWriteGuard has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Condvar) {
        if (name == "wait") {
            int cvSlot = allocSlot();
            evalExpr(e->a);
            stLocal(X0, cvSlot);
            int gSlot = allocSlot();
            evalExpr(e->args[0]);
            stLocal(X0, gSlot);
            ldLocal(X0, cvSlot);
            ldLocal(X1, gSlot);
            asm_.bl("h_rt_condvar_wait");
            return;
        }
        if (name == "notify_one") {
            evalExpr(e->a);
            asm_.bl("h_rt_condvar_notify_one");
            return;
        }
        if (name == "notify_all") {
            evalExpr(e->a);
            asm_.bl("h_rt_condvar_notify_all");
            return;
        }
        unsupported(e->loc, "Condvar has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Once) {
        if (name == "call_once") {
            int oSlot = allocSlot();
            evalExpr(e->a);
            stLocal(X0, oSlot);
            int clSlot = allocSlot();
            evalExpr(e->args[0]);
            stLocal(X0, clSlot);
            ldLocal(X0, oSlot);
            ldLocal(X1, clSlot);
            asm_.bl("h_rt_once_call_once");
            return;
        }
        if (name == "is_done") {
            evalExpr(e->a);
            asm_.bl("h_rt_once_is_done");
            return;
        }
        unsupported(e->loc, "Once has no method '" + name + "'");
    }

    unsupported(e->loc, "no builtin method '" + name + "' on type '" + typeToString(rt) + "'");
}

void NativeCodegen::evalMethodCall(const ExprPtr& e) {
    ExprPtr recv = e->a;
    TypePtr rt = concrete(recv->type);
    const std::string& name = e->op;
    if (!rt || rt->kind == TypeKind::Never || argHasNever(e->args)) {
        evalExpr(recv);
        for (auto& a : e->args) evalExpr(a);
        asm_.movz(X0, 0);
        return;
    }
    if (e->method_kind == MethodKind::Builtin) {
        if (rt->kind == TypeKind::Pointer) {
            TypePtr pointee = rt->args.empty() ? nullptr : concrete(rt->args[0]);
            if (!pointee) {
                unsupported(e->loc, "internal error: raw pointer without a pointee type");
            }
            if (name == "is_null") {
                evalExpr(recv);
                asm_.cmpi(X0, 0);
                asm_.cset(X0, EQ);
                return;
            }
            if (name == "add" || name == "sub" || name == "offset" ||
                name == "byte_add" || name == "byte_sub") {
                long long scale = (name == "byte_add" || name == "byte_sub")
                                      ? 1
                                      : typeSizeOf(pointee);
                if (scale < 0) {
                    unsupported(e->loc, "cannot compute pointer arithmetic scale for type '" +
                                            typeToString(pointee) + "'");
                }
                evalExpr(recv);
                pushX(X0);
                evalExpr(e->args[0]);
                popX(X1);  // X1 = pointer, X0 = count
                if (scale == 0) {
                    // Zero-sized pointee (`Unit`): pointer arithmetic is a
                    // no-op (the address is unchanged).
                    asm_.mov(X0, X1);
                    return;
                }
                if (scale > 1) {
                    asm_.movImm(X2, static_cast<uint64_t>(scale));
                    asm_.mul(X0, X0, X2);
                }
                if (name == "sub" || name == "byte_sub") asm_.sub(X0, X1, X0);
                else asm_.add(X0, X1, X0);
                return;
            }
            if (name == "read" || name == "read_volatile") {
                // Volatile reads lower to exactly one ldr/ldrb with no
                // compiler-side reordering or DCE (the native backend never
                // optimises memory accesses away).
                evalExpr(recv);
                emitLoadPtrValue(pointee);
                if (needsClone(pointee)) emitCloneValue(pointee);
                return;
            }
            if (name == "write" || name == "write_volatile") {
                int addrSlot = allocSlot();
                evalExpr(recv);
                stLocal(X0, addrSlot);
                evalOwned(e->args[0], pointee);
                int valReg = X0;
                if (isFloatT(pointee)) {
                    asm_.fmovXD(X16, D0);
                    valReg = X16;
                }
                ldLocal(X1, addrSlot);
                emitStorePtrValue(X1, pointee, valReg);
                asm_.movz(X0, 0);
                return;
            }
            unsupported(e->loc, "raw pointer method '" + name +
                                    "' is not supported by the native backend yet");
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
        if (rt->kind == TypeKind::Box) {
            TypePtr elem = rt->args.empty() ? nullptr : concrete(rt->args[0]);
            if (!elem) unsupported(e->loc, "internal error: Box without a payload type");
            if (name == "get") {
                // Value semantics: return a deep clone of the payload.
                evalExpr(recv);
                asm_.ldr(X0, X0, 0);
                if (needsClone(elem)) emitCloneValue(elem);
                if (isFloatT(elem)) asm_.fmovDX(D0, X0);
                return;
            }
            if (name == "set") {
                // Replace the payload with an owned (deep-cloned) value.
                int cellSlot = allocSlot();
                evalExpr(recv);
                stLocal(X0, cellSlot);
                evalOwned(e->args[0], elem);
                if (isFloatT(elem)) {
                    asm_.fmovXD(X16, D0);
                    asm_.mov(X0, X16);
                } else if (elem->kind == TypeKind::Unit) {
                    asm_.movz(X0, 0);
                }
                ldLocal(X1, cellSlot);
                asm_.str(X0, X1, 0);
                asm_.movz(X0, 0);
                return;
            }
            unsupported(e->loc, "Box has no method '" + name + "'");
        }
        if (rt->kind == TypeKind::Channel) {
            TypePtr elemT = rt->args.empty() ? nullptr : concrete(rt->args[0]);
            if (name == "send" || name == "try_send") {
                int chSlot = allocSlot();
                evalExpr(recv);
                stLocal(X0, chSlot);
                evalExpr(e->args[0]);
                if (elemT && isFloatT(elemT)) asm_.fmovXD(X1, D0);
                else asm_.mov(X1, X0);
                if (elemT && needsClone(elemT)) {
                    std::string cl = ensureCloneHelper(elemT);
                    asm_.movAbs(X2, cl);
                } else {
                    asm_.movz(X2, 0);
                }
                ldLocal(X0, chSlot);
                asm_.bl(name == "send" ? "h_rt_channel_send" : "h_rt_channel_try_send");
                // send returns Unit (0); try_send returns Bool (0/1) in X0.
                if (name == "send") asm_.movz(X0, 0);
                return;
            }
            if (name == "recv") {
                evalExpr(recv);
                asm_.bl("h_rt_channel_recv");
                if (elemT && isFloatT(elemT)) asm_.fmovDX(D0, X0);
                return;
            }
            if (name == "try_recv") {
                evalExpr(recv);
                asm_.bl("h_rt_channel_try_recv");
                return;
            }
            if (name == "close") {
                evalExpr(recv);
                asm_.bl("h_rt_channel_close");
                return;
            }
            if (name == "is_closed") {
                evalExpr(recv);
                asm_.bl("h_rt_channel_is_closed");
                return;
            }
            if (name == "is_empty") {
                evalExpr(recv);
                asm_.bl("h_rt_channel_is_empty");
                return;
            }
            if (name == "len") {
                evalExpr(recv);
                asm_.bl("h_rt_channel_len");
                return;
            }
            unsupported(e->loc, "Channel has no method '" + name + "'");
        }
        if (rt->kind == TypeKind::JoinHandle) {
            if (name == "join") {
                evalExpr(recv);
                asm_.bl("h_rt_thread_join");
                return;
            }
            unsupported(e->loc, "JoinHandle has no method '" + name + "'");
        }
        if (rt->kind == TypeKind::Atomic) {
            emitAtomicMethod(e, rt, name);
            return;
        }
        if (rt->kind == TypeKind::Mutex || rt->kind == TypeKind::MutexGuard ||
            rt->kind == TypeKind::RwLock || rt->kind == TypeKind::RwReadGuard ||
            rt->kind == TypeKind::RwWriteGuard || rt->kind == TypeKind::Condvar ||
            rt->kind == TypeKind::Once) {
            emitSyncMethod(e, rt, name);
            return;
        }
        if (rt->kind == TypeKind::Array) {
            emitArrayMethod(e, rt, name);
            return;
        }
        if (rt->kind == TypeKind::String) {
            emitStringMethod(e, rt, name);
            return;
        }
        if (rt->kind == TypeKind::Map) {
            emitMapMethod(e, rt, name);
            return;
        }
        if (rt->kind == TypeKind::Set) {
            emitSetMethod(e, rt, name);
            return;
        }
        if (rt->edef && rt->edef == sem_.option_def) {
            emitOptionResultMethod(e, rt, name, false);
            return;
        }
        if (rt->edef && rt->edef == sem_.result_def) {
            emitOptionResultMethod(e, rt, name, true);
            return;
        }
        if (rt->kind == TypeKind::Int) {
            if (name == "abs") {
                evalExpr(recv);
                std::string done = newLabel("iabs_done");
                asm_.cmpi(X0, 0);
                asm_.bcond(GE, done);
                asm_.neg(X0, X0);
                asm_.bind(done);
                return;
            }
            if (name == "to_float") {
                evalExpr(recv);
                asm_.scvtf(D0, X0);
                return;
            }
            if (name == "to_string") {
                evalExpr(recv);
                asm_.bl("h_rt_i64_to_str");
                return;
            }
        }
        if (rt->kind == TypeKind::Float) {
            if (name == "abs" || name == "sqrt" || name == "floor" || name == "ceil" ||
                name == "round") {
                evalExpr(recv);
                if (name == "abs") asm_.fabs(D0, D0);
                else if (name == "sqrt") asm_.fsqrt(D0, D0);
                else if (name == "floor") asm_.frintm(D0, D0);
                else if (name == "ceil") asm_.frintp(D0, D0);
                else asm_.frinta(D0, D0);
                return;
            }
            if (name == "pow") {
                evalExpr(recv);
                asm_.fmovXD(X16, D0);
                pushX(X16);
                evalExpr(e->args[0]);
                asm_.fmovXD(X1, D0);
                popX(X0);
                asm_.bl("h_rt_pow");
                asm_.fmovDX(D0, X0);
                return;
            }
            if (name == "sin" || name == "cos" || name == "tan" || name == "log" ||
                name == "exp") {
                evalExpr(recv);
                asm_.fmovXD(X0, D0);
                asm_.bl("h_rt_" + name);
                asm_.fmovDX(D0, X0);
                return;
            }
            if (name == "to_int") {
                evalExpr(recv);
                emitFloatToIntChecked();
                return;
            }
            if (name == "to_string") {
                evalExpr(recv);
                asm_.fmovXD(X0, D0);
                asm_.bl("h_rt_float_to_str");
                return;
            }
        }
        if (rt->kind == TypeKind::Bool) {
            if (name == "to_string") {
                evalExpr(recv);
                asm_.bl("h_rt_bool_to_str");
                return;
            }
            if (name == "to_int") {
                evalExpr(recv);
                return;
            }
        }
        if (rt->kind == TypeKind::Json) {
            emitJsonMethod(e, name);
            return;
        }
        unsupported(e->loc, "method '" + name + "' on type '" + typeToString(rt) +
                                "' is not supported by the native backend yet");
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
                    unsupported(e->loc, "internal error: unresolved const argument for method '" +
                                            name + "'");
                }
                resolved = cit->second;
            } else {
                resolved = cv;
            }
            constArgs.push_back(resolved.value);
            ConstVal cvv;
            cvv.value = resolved.value;
            csub[constParamKey(impl->owner_id, static_cast<int>(constArgs.size() - 1))] = cvv;
        }
        MethodInfo& mi = impl->methods[mIdx];
        std::vector<TypePtr> paramTypes;
        for (auto& pt : mi.decl->resolved_params) {
            paramTypes.push_back(concrete(pruneType(
                substituteType(pt, msub, csub.empty() ? nullptr : &csub))));
        }
        std::string label = ensureMethod(impl, mIdx, typeArgs, constArgs);
        emitCallWithReceiver(label, paramTypes, recv, e->args);
        return;
    }
    if (e->method_kind == MethodKind::Trait) {
        if (rt && rt->kind == TypeKind::Dyn) {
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
        emitCallWithReceiver(label, paramTypes, recv, e->args);
        return;
    }
    if (e->method_kind == MethodKind::FieldFunction) {
        if (!rt->sdef) unsupported(e->loc, "field function call requires a struct receiver");
        int idx = -1;
        for (size_t i = 0; i < rt->sdef->fields.size(); ++i) {
            if (rt->sdef->fields[i].name == name) { idx = static_cast<int>(i); break; }
        }
        if (idx < 0) unsupported(e->loc, "unknown field '" + name + "'");
        auto fields = structFieldTypes(rt);
        TypePtr ft = fields[idx];
        if (!ft || ft->kind != TypeKind::Function) {
            unsupported(e->loc, "field '" + name + "' is not a function");
        }
        int clSlot = allocSlot();
        evalExpr(recv);
        emitLoadField(X0, rt, idx, ft, X0);
        stLocal(X0, clSlot);
        emitArgSetup(ft->args, e->args);
        loadCallRegs(ft->args);
        ldLocal(X9, clSlot);
        asm_.ldr(X16, X9, 0);
        asm_.addi(X8, X9, 8);
        asm_.blr(X16);
        if (!e->args.empty()) asm_.addi(SP, SP, static_cast<uint32_t>(16 * e->args.size()));
        return;
    }
    unsupported(e->loc, "method call form '" + name + "' is not supported by the native backend yet");
}

// ---------------------------------------------------------------------------
// Builtin methods: Array
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Iterator protocol (`Iterator<T>`, adapters, consumers)
// ---------------------------------------------------------------------------
//
// An iterator value is a pointer to a heap-allocated state-machine node:
//
//   node[0]  next_fn(node = x0)  -> x0 = element bits, x1 = has_value (0/1)
//   node[8]  clone_fn(node = x0) -> x0 = deep copy of the node
//   node[16..] kind-specific state (child iterator nodes, closures, array
//              pointers, counters); every field is an 8-byte H value slot, so
//              Float elements travel as raw IEEE-754 bit patterns.
//
// `next_fn` returns an owned element value: leaf iterators (array/map/string)
// clone aggregates out of the state they keep, and adapters pass that value
// along or move it into the IterPair/Indexed struct they build. `clone_fn`
// deep-copies child iterators and owned arrays; captured closures are
// immutable and copied as pointers. Every node is therefore an independent
// value, which is what makes copying an iterator follow H value semantics.

void NativeCodegen::emitIterNext(const IterSpec& spec, const std::string& label) {
    asm_.bind(label);
    size_t frameAt = helperPrologue();
    int nodeSlot = allocSlot();
    stLocal(X0, nodeSlot);
    std::string noneL = newLabel("itn_none");
    std::string doneL = newLabel("itn_done");
    auto callNode = [&](int ptrSlot) {
        ldLocal(X0, ptrSlot);
        asm_.ldr(X9, X0, 0);
        asm_.blr(X9);
    };
    auto nodeField = [&](int off) -> int {
        int s = allocSlot();
        ldLocal(X1, nodeSlot);
        asm_.ldr(X0, X1, static_cast<uint32_t>(off));
        stLocal(X0, s);
        return s;
    };
    auto finishYield = [&]() {
        asm_.movz(X1, 1);
        asm_.b(doneL);
    };
    switch (spec.kind) {
        case IterSpec::Kind::Array: {
            int arrSlot = nodeField(16);
            int idxSlot = nodeField(24);
            ldLocal(X1, idxSlot);
            ldLocal(X2, arrSlot);
            asm_.ldr(X2, X2, 0);
            asm_.cmp(X1, X2);
            asm_.bcond(GE, noneL);
            ldLocal(X0, arrSlot);
            ldLocal(X1, idxSlot);
            emitLoadElem(X0, X1, X2, spec.inner);
            ldLocal(X1, idxSlot);
            asm_.addi(X1, X1, 1);
            ldLocal(X3, nodeSlot);
            asm_.str(X1, X3, 24);
            asm_.mov(X0, X2);
            if (spec.inner && needsClone(spec.inner)) emitCloneValue(spec.inner);
            finishYield();
            break;
        }
        case IterSpec::Kind::Range: {
            int curSlot = nodeField(16);
            int endSlot = nodeField(24);
            int incSlot = nodeField(32);
            {
                int doneSlot = nodeField(40);
                ldLocal(X0, doneSlot);
                asm_.cbnz(X0, noneL);
            }
            std::string checkL = newLabel("itn_range_check");
            std::string yieldL = newLabel("itn_range_yield");
            ldLocal(X4, incSlot);
            asm_.cbz(X4, checkL);
            ldLocal(X2, curSlot);
            ldLocal(X3, endSlot);
            asm_.cmp(X2, X3);
            asm_.bcond(GT, noneL);
            asm_.b(yieldL);
            asm_.bind(checkL);
            ldLocal(X2, curSlot);
            ldLocal(X3, endSlot);
            asm_.cmp(X2, X3);
            asm_.bcond(GE, noneL);
            asm_.bind(yieldL);
            ldLocal(X2, curSlot);
            ldLocal(X3, endSlot);
            ldLocal(X4, incSlot);
            asm_.addi(X5, X2, 1);
            ldLocal(X6, nodeSlot);
            asm_.str(X5, X6, 16);
            std::string skipDone = newLabel("itn_range_skip_done");
            asm_.cbz(X4, skipDone);
            asm_.cmp(X2, X3);
            asm_.bcond(NE, skipDone);
            // Inclusive range reached end (possibly INT64_MAX): stop here so
            // the counter can never wrap around into a non-empty range.
            asm_.movImm(X5, 1);
            asm_.str(X5, X6, 40);
            asm_.bind(skipDone);
            asm_.mov(X0, X2);
            finishYield();
            break;
        }
        case IterSpec::Kind::String: {
            int strSlot = nodeField(16);
            int lenSlot = nodeField(24);
            int idxSlot = nodeField(32);
            ldLocal(X2, idxSlot);
            ldLocal(X3, lenSlot);
            asm_.cmp(X2, X3);
            asm_.bcond(GE, noneL);
            ldLocal(X1, strSlot);
            asm_.add(X1, X1, X2);
            asm_.ldrb(X2, X1, 0);
            int byteSlot = allocSlot();
            stLocal(X2, byteSlot);
            ldLocal(X1, nodeSlot);
            asm_.ldr(X2, X1, 32);
            asm_.addi(X2, X2, 1);
            asm_.str(X2, X1, 32);
            asm_.movImm(X0, 9);
            asm_.bl("h_rt_alloc");
            asm_.movImm(X1, 1);
            asm_.str(X1, X0, 0);
            ldLocal(X2, byteSlot);
            asm_.strb(X2, X0, 8);
            asm_.addi(X0, X0, 8);
            finishYield();
            break;
        }
        case IterSpec::Kind::Map: {
            int childSlot = nodeField(16);
            int clSlot = nodeField(24);
            callNode(childSlot);
            asm_.cbz(X1, noneL);
            int argSlot = allocSlot();
            stLocal(X0, argSlot);
            emitClosureCallSlot(clSlot, {spec.inner}, {argSlot});
            if (isFloatT(spec.elem)) asm_.fmovXD(X0, D0);
            finishYield();
            break;
        }
        case IterSpec::Kind::Filter: {
            int childSlot = nodeField(16);
            int clSlot = nodeField(24);
            int argSlot = allocSlot();
            std::string loop = newLabel("itn_filt_loop");
            std::string found = newLabel("itn_filt_found");
            asm_.bind(loop);
            callNode(childSlot);
            asm_.cbz(X1, noneL);
            stLocal(X0, argSlot);
            emitClosureCallSlot(clSlot, {spec.elem}, {argSlot});
            asm_.cbnz(X0, found);
            asm_.b(loop);
            asm_.bind(found);
            ldLocal(X0, argSlot);
            finishYield();
            break;
        }
        case IterSpec::Kind::FilterMap: {
            int childSlot = nodeField(16);
            int clSlot = nodeField(24);
            int argSlot = allocSlot();
            std::string loop = newLabel("itn_fmap_loop");
            asm_.bind(loop);
            callNode(childSlot);
            asm_.cbz(X1, noneL);
            stLocal(X0, argSlot);
            emitClosureCallSlot(clSlot, {spec.inner}, {argSlot});
            // Option<U>: tag 0 = Some(payload), tag 1 = None.
            asm_.ldr(X1, X0, 0);
            asm_.cbnz(X1, loop);
            asm_.ldr(X2, X0, 8);
            asm_.mov(X0, X2);
            finishYield();
            break;
        }
        case IterSpec::Kind::Take: {
            int childSlot = nodeField(16);
            int remSlot = nodeField(24);
            ldLocal(X2, remSlot);
            asm_.cmpi(X2, 0);
            asm_.bcond(LE, noneL);
            callNode(childSlot);
            std::string exhausted = newLabel("itn_take_done");
            asm_.cbz(X1, exhausted);
            ldLocal(X2, remSlot);
            asm_.subi(X2, X2, 1);
            ldLocal(X3, nodeSlot);
            asm_.str(X2, X3, 24);
            finishYield();
            asm_.bind(exhausted);
            ldLocal(X2, nodeSlot);
            asm_.movz(X3, 0);
            asm_.str(X3, X2, 24);
            asm_.movz(X0, 0);
            asm_.movz(X1, 0);
            asm_.b(doneL);
            break;
        }
        case IterSpec::Kind::Skip: {
            int childSlot = nodeField(16);
            int remSlot = nodeField(24);
            std::string loop = newLabel("itn_skip_loop");
            std::string takeL = newLabel("itn_skip_take");
            std::string childDone = newLabel("itn_skip_done");
            asm_.bind(loop);
            ldLocal(X2, remSlot);
            asm_.cmpi(X2, 0);
            asm_.bcond(LE, takeL);
            callNode(childSlot);
            asm_.cbz(X1, childDone);
            ldLocal(X2, remSlot);
            asm_.subi(X2, X2, 1);
            stLocal(X2, remSlot);
            ldLocal(X3, nodeSlot);
            asm_.str(X2, X3, 24);
            asm_.b(loop);
            asm_.bind(childDone);
            ldLocal(X3, nodeSlot);
            asm_.movz(X2, 0);
            asm_.str(X2, X3, 24);
            asm_.movz(X0, 0);
            asm_.movz(X1, 0);
            asm_.b(doneL);
            asm_.bind(takeL);
            callNode(childSlot);
            asm_.cbz(X1, noneL);
            finishYield();
            break;
        }
        case IterSpec::Kind::Zip: {
            int leftSlot = nodeField(16);
            int rightSlot = nodeField(24);
            callNode(leftSlot);
            asm_.cbz(X1, noneL);
            int leftVal = allocSlot();
            stLocal(X0, leftVal);
            callNode(rightSlot);
            asm_.cbz(X1, noneL);
            int rightVal = allocSlot();
            stLocal(X0, rightVal);
            int pairSlot = allocSlot();
            asm_.movImm(X0, 16);
            asm_.bl("h_rt_alloc");
            stLocal(X0, pairSlot);
            ldLocal(X1, leftVal);
            asm_.str(X1, X0, 0);
            ldLocal(X1, rightVal);
            asm_.str(X1, X0, 8);
            ldLocal(X0, pairSlot);
            finishYield();
            break;
        }
        case IterSpec::Kind::Enumerate: {
            int childSlot = nodeField(16);
            callNode(childSlot);
            asm_.cbz(X1, noneL);
            int valSlot = allocSlot();
            stLocal(X0, valSlot);
            int pairSlot = allocSlot();
            asm_.movImm(X0, 16);
            asm_.bl("h_rt_alloc");
            stLocal(X0, pairSlot);
            ldLocal(X1, nodeSlot);
            asm_.ldr(X2, X1, 24);  // current index
            ldLocal(X0, pairSlot);
            asm_.str(X2, X0, 0);
            ldLocal(X2, valSlot);
            asm_.str(X2, X0, 8);
            ldLocal(X1, nodeSlot);
            asm_.ldr(X2, X1, 24);
            asm_.addi(X2, X2, 1);
            asm_.str(X2, X1, 24);
            ldLocal(X0, pairSlot);
            finishYield();
            break;
        }
        case IterSpec::Kind::Chain: {
            int firstSlot = nodeField(16);
            int secondSlot = nodeField(24);
            int stateSlot = nodeField(32);
            std::string secondL = newLabel("itn_chain_second");
            std::string hasL = newLabel("itn_chain_has");
            ldLocal(X2, stateSlot);
            asm_.cbnz(X2, secondL);
            callNode(firstSlot);
            asm_.cbnz(X1, hasL);
            ldLocal(X3, nodeSlot);
            asm_.movImm(X4, 1);
            asm_.str(X4, X3, 32);
            asm_.bind(secondL);
            callNode(secondSlot);
            asm_.cbz(X1, noneL);
            asm_.bind(hasL);
            finishYield();
            break;
        }
    }
    asm_.bind(noneL);
    asm_.movz(X0, 0);
    asm_.movz(X1, 0);
    asm_.bind(doneL);
    helperEpilogue(frameAt);
}

void NativeCodegen::emitIterClone(const IterSpec& spec, const std::string& label) {
    asm_.bind(label);
    size_t frameAt = helperPrologue();
    int srcSlot = allocSlot();
    stLocal(X0, srcSlot);
    size_t size = 32;
    if (spec.kind == IterSpec::Kind::Range) size = 48;
    else if (spec.kind == IterSpec::Kind::String || spec.kind == IterSpec::Kind::Chain) size = 40;
    int dstSlot = allocSlot();
    asm_.movImm(X0, size);
    asm_.bl("h_rt_alloc");
    stLocal(X0, dstSlot);
    // Copy the header (next_fn / clone_fn pointers).
    ldLocal(X1, srcSlot);
    asm_.ldr(X0, X1, 0);
    ldLocal(X2, dstSlot);
    asm_.str(X0, X2, 0);
    ldLocal(X1, srcSlot);
    asm_.ldr(X0, X1, 8);
    ldLocal(X2, dstSlot);
    asm_.str(X0, X2, 8);
    auto copyWords = [&](int fromOff, int count) {
        for (int i = 0; i < count; ++i) {
            ldLocal(X1, srcSlot);
            asm_.ldr(X0, X1, static_cast<uint32_t>(fromOff + i * 8));
            ldLocal(X2, dstSlot);
            asm_.str(X0, X2, static_cast<uint32_t>(fromOff + i * 8));
        }
    };
    auto cloneChildAt = [&](int off) {
        ldLocal(X1, srcSlot);
        asm_.ldr(X0, X1, static_cast<uint32_t>(off));
        asm_.ldr(X9, X0, 8);
        asm_.blr(X9);
        ldLocal(X2, dstSlot);
        asm_.str(X0, X2, static_cast<uint32_t>(off));
    };
    switch (spec.kind) {
        case IterSpec::Kind::Array: {
            ldLocal(X1, srcSlot);
            asm_.ldr(X0, X1, 16);
            emitCloneValue(makeArrayType(spec.inner));
            ldLocal(X2, dstSlot);
            asm_.str(X0, X2, 16);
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
    ldLocal(X0, dstSlot);
    helperEpilogue(frameAt);
}

int NativeCodegen::allocIterNode(size_t bytes, const std::string& nextLabel,
                                 const std::string& cloneLabel) {
    asm_.movImm(X0, bytes);
    asm_.bl("h_rt_alloc");
    int slot = allocSlot();
    stLocal(X0, slot);
    asm_.movAbs(X1, nextLabel);
    asm_.str(X1, X0, 0);
    asm_.movAbs(X1, cloneLabel);
    asm_.str(X1, X0, 8);
    return slot;
}

int NativeCodegen::emitMakeArrayIterNode(const TypePtr& elemT, int arrSlot) {
    IterSpec spec;
    spec.kind = IterSpec::Kind::Array;
    spec.elem = elemT;
    spec.inner = elemT;
    auto labels = ensureIterHelpers(spec);
    int node = allocIterNode(32, labels.first, labels.second);
    ldLocal(X1, arrSlot);
    ldLocal(X2, node);
    asm_.str(X1, X2, 16);
    asm_.movz(X1, 0);
    asm_.str(X1, X2, 24);
    return node;
}

int NativeCodegen::emitMakeStringIterNode(int strSlot) {
    IterSpec spec;
    spec.kind = IterSpec::Kind::String;
    spec.elem = makePrimType(TypeKind::String);
    spec.inner = spec.elem;
    auto labels = ensureIterHelpers(spec);
    int node = allocIterNode(40, labels.first, labels.second);
    ldLocal(X1, strSlot);
    ldLocal(X2, node);
    asm_.str(X1, X2, 16);
    ldLocal(X0, strSlot);
    asm_.ldur(X1, X0, -8);  // String length header sits at [ptr - 8]
    asm_.str(X1, X2, 24);
    asm_.movz(X1, 0);
    asm_.str(X1, X2, 32);
    return node;
}

void NativeCodegen::emitIterNextCall(int nodeSlot) {
    ldLocal(X0, nodeSlot);
    asm_.ldr(X9, X0, 0);
    asm_.blr(X9);
}

void NativeCodegen::emitOptionFromSlots(const TypePtr& optT, int hasSlot, int valSlot) {
    (void)optT;
    asm_.movImm(X0, 16);
    asm_.bl("h_rt_alloc");
    int optSlot = allocSlot();
    stLocal(X0, optSlot);
    ldLocal(X2, hasSlot);
    asm_.cmpi(X2, 0);
    asm_.cset(X2, EQ);  // tag 1 = None, tag 0 = Some
    ldLocal(X3, optSlot);
    asm_.str(X2, X3, 0);
    ldLocal(X2, valSlot);
    asm_.str(X2, X3, 8);
    ldLocal(X0, optSlot);
}

int NativeCodegen::emitIterCollectToArraySlot(int nodeSlot, const TypePtr& elemT) {
    int arrSlot = allocSlot();
    asm_.movz(X0, 0);
    emitArrayNew(elemT);
    stLocal(X0, arrSlot);
    std::string loop = newLabel("it_collect_loop");
    std::string done = newLabel("it_collect_done");
    asm_.bind(loop);
    emitIterNextCall(nodeSlot);
    asm_.cbz(X1, done);
    asm_.mov(X1, X0);
    ldLocal(X0, arrSlot);
    emitArrayPush(elemT);
    stLocal(X0, arrSlot);
    asm_.b(loop);
    asm_.bind(done);
    return arrSlot;
}

void NativeCodegen::emitReverseArraySlot(int arrSlot, const TypePtr& elemT) {
    int iSlot = allocSlot();
    int jSlot = allocSlot();
    int tmpSlot = allocSlot();
    asm_.movz(X0, 0);
    stLocal(X0, iSlot);
    ldLocal(X1, arrSlot);
    asm_.ldr(X0, X1, 0);
    asm_.subi(X0, X0, 1);
    stLocal(X0, jSlot);
    std::string loop = newLabel("it_rev_loop");
    std::string done = newLabel("it_rev_done");
    asm_.bind(loop);
    ldLocal(X1, iSlot);
    ldLocal(X2, jSlot);
    asm_.cmp(X1, X2);
    asm_.bcond(GE, done);
    ldLocal(X0, arrSlot);
    ldLocal(X1, iSlot);
    emitLoadElem(X0, X1, X2, elemT);
    stLocal(X2, tmpSlot);
    ldLocal(X0, arrSlot);
    ldLocal(X1, jSlot);
    emitLoadElem(X0, X1, X2, elemT);
    ldLocal(X3, arrSlot);
    ldLocal(X4, iSlot);
    emitStoreElem(X3, X4, X2, elemT);
    ldLocal(X3, arrSlot);
    ldLocal(X4, jSlot);
    ldLocal(X2, tmpSlot);
    emitStoreElem(X3, X4, X2, elemT);
    ldLocal(X1, iSlot);
    asm_.addi(X1, X1, 1);
    stLocal(X1, iSlot);
    ldLocal(X1, jSlot);
    asm_.subi(X1, X1, 1);
    stLocal(X1, jSlot);
    asm_.b(loop);
    asm_.bind(done);
}

void NativeCodegen::emitRangeIter(const ExprPtr& e) {
    // `(lo..hi).iter()` / `(lo..=hi).iter()`: the Range expression itself is
    // never a first-class value; its bounds are evaluated left-to-right and
    // stored in a fresh RangeIter node.
    ExprPtr r = e->a;
    int startSlot = allocSlot();
    evalExpr(r->a);
    stLocal(X0, startSlot);
    int endSlot = allocSlot();
    evalExpr(r->b);
    stLocal(X0, endSlot);
    IterSpec spec;
    spec.kind = IterSpec::Kind::Range;
    spec.elem = makePrimType(TypeKind::Int);
    spec.inner = spec.elem;
    auto labels = ensureIterHelpers(spec);
    int node = allocIterNode(48, labels.first, labels.second);
    ldLocal(X1, startSlot);
    ldLocal(X2, node);
    asm_.str(X1, X2, 16);
    ldLocal(X1, endSlot);
    asm_.str(X1, X2, 24);
    asm_.movImm(X1, r->inclusive ? 1 : 0);
    asm_.str(X1, X2, 32);
    asm_.movz(X1, 0);
    asm_.str(X1, X2, 40);
    ldLocal(X0, node);
}

void NativeCodegen::emitIteratorMethod(const ExprPtr& e, const TypePtr& recvT,
                                       const std::string& name) {
    TypePtr T = recvT->args.empty() ? nullptr : concrete(recvT->args[0]);
    if (!T) unsupported(e->loc, "internal error: iterator without an element type");
    requireConcrete(T, e->loc, "iterator element");
    auto need = [&](size_t n) {
        if (e->args.size() != n) {
            unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                    " argument(s), got " + std::to_string(e->args.size()));
        }
    };
    // Snapshot/move the receiver: places are deep-cloned (value semantics),
    // fresh iterator values (calls, `next`, adapters) are moved.
    auto evalRecvOwned = [&]() -> int {
        int s = allocSlot();
        evalOwned(e->a, recvT);
        stLocal(X0, s);
        return s;
    };
    auto evalClosureArg = [&](size_t i) -> int {
        int s = allocSlot();
        evalExpr(e->args[i]);
        stLocal(X0, s);
        return s;
    };
    auto makeNode = [&](const IterSpec& spec, size_t bytes) -> int {
        auto labels = ensureIterHelpers(spec);
        return allocIterNode(bytes, labels.first, labels.second);
    };
    auto storeNodeField = [&](int nodeSlot, int off, int srcSlot) {
        ldLocal(X1, srcSlot);
        ldLocal(X2, nodeSlot);
        asm_.str(X1, X2, static_cast<uint32_t>(off));
    };

    if (name == "next") {
        need(0);
        // `next` advances the receiver in place; sema requires a mutable place.
        int nodeSlot = allocSlot();
        evalExpr(e->a);
        stLocal(X0, nodeSlot);
        emitIterNextCall(nodeSlot);
        int valSlot = allocSlot();
        int hasSlot = allocSlot();
        stLocal(X0, valSlot);
        stLocal(X1, hasSlot);
        emitOptionFromSlots(concrete(e->type), hasSlot, valSlot);
        return;
    }
    if (name == "into_iter") {
        need(0);
        evalOwned(e->a, recvT);
        return;
    }
    if (name == "collect") {
        need(0);
        int nodeSlot = evalRecvOwned();
        int arrSlot = emitIterCollectToArraySlot(nodeSlot, T);
        ldLocal(X0, arrSlot);
        return;
    }
    if (name == "count") {
        need(0);
        int nodeSlot = evalRecvOwned();
        int countSlot = allocSlot();
        asm_.movz(X0, 0);
        stLocal(X0, countSlot);
        std::string loop = newLabel("it_count_loop");
        std::string done = newLabel("it_count_done");
        asm_.bind(loop);
        emitIterNextCall(nodeSlot);
        asm_.cbz(X1, done);
        ldLocal(X0, countSlot);
        asm_.addi(X0, X0, 1);
        stLocal(X0, countSlot);
        asm_.b(loop);
        asm_.bind(done);
        ldLocal(X0, countSlot);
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
        asm_.bind(loop);
        emitIterNextCall(nodeSlot);
        asm_.cbz(X1, exhausted);
        stLocal(X0, valSlot);
        emitClosureCallSlot(clSlot, {T}, {valSlot});
        if (name == "any") asm_.cbnz(X0, verdict);
        else asm_.cbz(X0, verdict);
        asm_.b(loop);
        asm_.bind(verdict);
        asm_.movz(X0, name == "any" ? 1 : 0);
        asm_.b(done);
        asm_.bind(exhausted);
        asm_.movz(X0, name == "any" ? 0 : 1);
        asm_.bind(done);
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
        asm_.bind(loop);
        emitIterNextCall(nodeSlot);
        asm_.cbz(X1, notFound);
        stLocal(X0, valSlot);
        emitClosureCallSlot(clSlot, {T}, {valSlot});
        asm_.cbnz(X0, found);
        asm_.b(loop);
        asm_.bind(found);
        emitMakeOptResult(concrete(e->type), true, valSlot);
        asm_.b(done);
        asm_.bind(notFound);
        emitMakeOptResult(concrete(e->type), false, -1);
        asm_.bind(done);
        return;
    }
    if (name == "last") {
        need(0);
        int nodeSlot = evalRecvOwned();
        int lastSlot = allocSlot();
        int hasSlot = allocSlot();
        asm_.movz(X0, 0);
        stLocal(X0, lastSlot);
        stLocal(X0, hasSlot);
        std::string loop = newLabel("it_last_loop");
        std::string done = newLabel("it_last_done");
        asm_.bind(loop);
        emitIterNextCall(nodeSlot);
        asm_.cbz(X1, done);
        stLocal(X0, lastSlot);
        asm_.movImm(X0, 1);
        stLocal(X0, hasSlot);
        asm_.b(loop);
        asm_.bind(done);
        emitOptionFromSlots(concrete(e->type), hasSlot, lastSlot);
        return;
    }
    if (name == "nth") {
        need(1);
        int nodeSlot = evalRecvOwned();
        int nSlot = allocSlot();
        evalExpr(e->args[0]);
        stLocal(X0, nSlot);
        std::string noneL = newLabel("it_nth_none");
        std::string loop = newLabel("it_nth_loop");
        std::string finalL = newLabel("it_nth_final");
        std::string doneL = newLabel("it_nth_done");
        ldLocal(X1, nSlot);
        asm_.cmpi(X1, 0);
        asm_.bcond(LT, noneL);
        int iSlot = allocSlot();
        asm_.movz(X0, 0);
        stLocal(X0, iSlot);
        asm_.bind(loop);
        ldLocal(X1, iSlot);
        ldLocal(X2, nSlot);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, finalL);
        emitIterNextCall(nodeSlot);
        asm_.cbz(X1, noneL);
        ldLocal(X1, iSlot);
        asm_.addi(X1, X1, 1);
        stLocal(X1, iSlot);
        asm_.b(loop);
        asm_.bind(finalL);
        emitIterNextCall(nodeSlot);
        asm_.cbz(X1, noneL);
        int valSlot = allocSlot();
        stLocal(X0, valSlot);
        emitMakeOptResult(concrete(e->type), true, valSlot);
        asm_.b(doneL);
        asm_.bind(noneL);
        emitMakeOptResult(concrete(e->type), false, -1);
        asm_.bind(doneL);
        return;
    }
    if (name == "fold" || name == "reduce") {
        need(2);
        TypePtr U = concrete(e->type);
        int nodeSlot = evalRecvOwned();
        int accSlot = allocSlot();
        evalOwned(e->args[0], U);
        if (isFloatT(U)) {
            asm_.fmovXD(X16, D0);
            stLocal(X16, accSlot);
        } else {
            stLocal(X0, accSlot);
        }
        int clSlot = evalClosureArg(1);
        int valSlot = allocSlot();
        std::string loop = newLabel("it_fold_loop");
        std::string done = newLabel("it_fold_done");
        asm_.bind(loop);
        emitIterNextCall(nodeSlot);
        asm_.cbz(X1, done);
        stLocal(X0, valSlot);
        emitClosureCallSlot(clSlot, {U, T}, {accSlot, valSlot});
        if (isFloatT(U)) {
            asm_.fmovXD(X16, D0);
            stLocal(X16, accSlot);
        } else {
            stLocal(X0, accSlot);
        }
        asm_.b(loop);
        asm_.bind(done);
        ldLocal(X0, accSlot);
        if (isFloatT(U)) asm_.fmovDX(D0, X0);
        return;
    }
    if (name == "map") {
        need(1);
        int nodeSlot = evalRecvOwned();
        int clSlot = evalClosureArg(0);
        TypePtr U = concrete(e->type)->args[0];
        requireConcrete(U, e->loc, "iterator map result");
        IterSpec spec;
        spec.kind = IterSpec::Kind::Map;
        spec.elem = U;
        spec.inner = T;
        int node = makeNode(spec, 32);
        storeNodeField(node, 16, nodeSlot);
        storeNodeField(node, 24, clSlot);
        ldLocal(X0, node);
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
        ldLocal(X0, node);
        return;
    }
    if (name == "filter_map") {
        need(1);
        int nodeSlot = evalRecvOwned();
        int clSlot = evalClosureArg(0);
        TypePtr U = concrete(e->type)->args[0];
        requireConcrete(U, e->loc, "iterator filter_map result");
        IterSpec spec;
        spec.kind = IterSpec::Kind::FilterMap;
        spec.elem = U;
        spec.inner = T;
        int node = makeNode(spec, 32);
        storeNodeField(node, 16, nodeSlot);
        storeNodeField(node, 24, clSlot);
        ldLocal(X0, node);
        return;
    }
    if (name == "take" || name == "skip") {
        need(1);
        int nodeSlot = evalRecvOwned();
        int nSlot = allocSlot();
        evalExpr(e->args[0]);
        stLocal(X0, nSlot);
        IterSpec spec;
        spec.kind = name == "take" ? IterSpec::Kind::Take : IterSpec::Kind::Skip;
        spec.elem = T;
        spec.inner = T;
        int node = makeNode(spec, 32);
        storeNodeField(node, 16, nodeSlot);
        storeNodeField(node, 24, nSlot);
        ldLocal(X0, node);
        return;
    }
    if (name == "zip") {
        need(1);
        int leftSlot = evalRecvOwned();
        TypePtr otherT = concrete(e->args[0]->type);
        int rightSlot = allocSlot();
        evalOwned(e->args[0], otherT);
        stLocal(X0, rightSlot);
        TypePtr B = otherT->args.empty() ? nullptr : concrete(otherT->args[0]);
        if (!B) unsupported(e->loc, "internal error: zip argument is not an iterator");
        TypePtr pairT = concrete(e->type)->args[0];
        IterSpec spec;
        spec.kind = IterSpec::Kind::Zip;
        spec.elem = pairT;
        spec.inner = T;
        spec.second = B;
        int node = makeNode(spec, 32);
        storeNodeField(node, 16, leftSlot);
        storeNodeField(node, 24, rightSlot);
        ldLocal(X0, node);
        return;
    }
    if (name == "enumerate") {
        need(0);
        int childSlot = evalRecvOwned();
        TypePtr elemT = concrete(e->type)->args[0];
        IterSpec spec;
        spec.kind = IterSpec::Kind::Enumerate;
        spec.elem = elemT;
        spec.inner = T;
        int node = makeNode(spec, 32);
        storeNodeField(node, 16, childSlot);
        ldLocal(X1, node);
        asm_.movz(X2, 0);
        asm_.str(X2, X1, 24);
        ldLocal(X0, node);
        return;
    }
    if (name == "chain") {
        need(1);
        int firstSlot = evalRecvOwned();
        TypePtr otherT = concrete(e->args[0]->type);
        int secondSlot = allocSlot();
        evalOwned(e->args[0], otherT);
        stLocal(X0, secondSlot);
        IterSpec spec;
        spec.kind = IterSpec::Kind::Chain;
        spec.elem = T;
        spec.inner = T;
        int node = makeNode(spec, 40);
        storeNodeField(node, 16, firstSlot);
        storeNodeField(node, 24, secondSlot);
        ldLocal(X1, node);
        asm_.movz(X2, 0);
        asm_.str(X2, X1, 32);
        ldLocal(X0, node);
        return;
    }
    if (name == "rev") {
        need(0);
        // `rev()` materializes the (finite) iterator into a fresh array and
        // returns an array iterator over the reversed elements.
        int nodeSlot = evalRecvOwned();
        int arrSlot = emitIterCollectToArraySlot(nodeSlot, T);
        emitReverseArraySlot(arrSlot, T);
        int node = emitMakeArrayIterNode(T, arrSlot);
        ldLocal(X0, node);
        return;
    }
    unsupported(e->loc, "Iterator method '" + name + "' is not supported by the native backend yet");
}

void NativeCodegen::emitArrayMapFilterReduce(const ExprPtr& e, const TypePtr& recvT,
                                             const std::string& name) {
    TypePtr T = concrete(recvT->args[0]);
    TypePtr resultT = concrete(e->type);
    auto need = [&](size_t n) {
        if (e->args.size() != n) {
            unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                    " argument(s), got " + std::to_string(e->args.size()));
        }
    };
    int arrSlot = allocSlot();
    evalExpr(e->a);
    stLocal(X0, arrSlot);
    int lenSlot = allocSlot();
    ldLocal(X1, arrSlot);
    asm_.ldr(X0, X1, 0);
    stLocal(X0, lenSlot);
    int idxSlot = allocSlot();
    asm_.movz(X0, 0);
    stLocal(X0, idxSlot);
    int eSlot = allocSlot();
    int clSlot = allocSlot();
    TypePtr payloadT = T;
    if (name == "map") {
        need(1);
        payloadT = concrete(resultT->args[0]);
        evalExpr(e->args[0]);
        stLocal(X0, clSlot);
        int dstSlot = allocSlot();
        ldLocal(X0, lenSlot);
        emitArrayNew(payloadT);
        stLocal(X0, dstSlot);
        ldLocal(X1, dstSlot);
        ldLocal(X0, lenSlot);
        asm_.str(X0, X1, 0);
        std::string loop = newLabel("arr_map");
        std::string done = newLabel("arr_map_done");
        asm_.bind(loop);
        ldLocal(X1, idxSlot);
        ldLocal(X2, lenSlot);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, done);
        ldLocal(X0, arrSlot);
        ldLocal(X1, idxSlot);
        emitLoadElem(X0, X1, X2, T);
        stLocal(X2, eSlot);
        emitClosureCallSlot(clSlot, {T}, {eSlot});
        ldLocal(X1, dstSlot);
        ldLocal(X2, idxSlot);
        if (isFloatT(payloadT)) {
            asm_.fmovXD(X3, D0);
            emitStoreElem(X1, X2, X3, payloadT);
        } else {
            emitStoreElem(X1, X2, X0, payloadT);
        }
        ldLocal(X1, idxSlot);
        asm_.addi(X1, X1, 1);
        stLocal(X1, idxSlot);
        asm_.b(loop);
        asm_.bind(done);
        ldLocal(X0, dstSlot);
        return;
    }
    if (name == "filter") {
        need(1);
        evalExpr(e->args[0]);
        stLocal(X0, clSlot);
        int dstSlot = allocSlot();
        asm_.movz(X0, 0);
        emitArrayNew(T);
        stLocal(X0, dstSlot);
        std::string loop = newLabel("arr_filter");
        std::string skip = newLabel("arr_filter_skip");
        std::string done = newLabel("arr_filter_done");
        asm_.bind(loop);
        ldLocal(X1, idxSlot);
        ldLocal(X2, lenSlot);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, done);
        ldLocal(X0, arrSlot);
        ldLocal(X1, idxSlot);
        emitLoadElem(X0, X1, X2, T);
        stLocal(X2, eSlot);
        emitClosureCallSlot(clSlot, {T}, {eSlot});
        asm_.cbz(X0, skip);
        ldLocal(X0, eSlot);
        if (needsClone(T)) emitCloneValue(T);
        asm_.mov(X1, X0);
        ldLocal(X0, dstSlot);
        emitArrayPush(T);
        stLocal(X0, dstSlot);
        asm_.bind(skip);
        ldLocal(X1, idxSlot);
        asm_.addi(X1, X1, 1);
        stLocal(X1, idxSlot);
        asm_.b(loop);
        asm_.bind(done);
        ldLocal(X0, dstSlot);
        return;
    }
    if (name == "reduce") {
        need(2);
        TypePtr U = resultT;
        int accSlot = allocSlot();
        evalOwned(e->args[0], U);
        if (isFloatT(U)) {
            asm_.fmovXD(X16, D0);
            stLocal(X16, accSlot);
        } else {
            stLocal(X0, accSlot);
        }
        evalExpr(e->args[1]);
        stLocal(X0, clSlot);
        std::string loop = newLabel("arr_reduce");
        std::string done = newLabel("arr_reduce_done");
        asm_.bind(loop);
        ldLocal(X1, idxSlot);
        ldLocal(X2, lenSlot);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, done);
        ldLocal(X0, arrSlot);
        ldLocal(X1, idxSlot);
        emitLoadElem(X0, X1, X2, T);
        stLocal(X2, eSlot);
        emitClosureCallSlot(clSlot, {U, T}, {accSlot, eSlot});
        if (isFloatT(U)) {
            asm_.fmovXD(X16, D0);
            stLocal(X16, accSlot);
        } else {
            stLocal(X0, accSlot);
        }
        ldLocal(X1, idxSlot);
        asm_.addi(X1, X1, 1);
        stLocal(X1, idxSlot);
        asm_.b(loop);
        asm_.bind(done);
        ldLocal(X0, accSlot);
        if (isFloatT(U)) asm_.fmovDX(D0, X0);
        return;
    }
    if (name == "any" || name == "all") {
        need(1);
        evalExpr(e->args[0]);
        stLocal(X0, clSlot);
        std::string loop = newLabel("arr_any");
        std::string trueL = newLabel("arr_any_true");
        std::string falseL = newLabel("arr_any_false");
        std::string done = newLabel("arr_any_done");
        asm_.bind(loop);
        ldLocal(X1, idxSlot);
        ldLocal(X2, lenSlot);
        asm_.cmp(X1, X2);
        if (name == "any") asm_.bcond(GE, falseL);
        else asm_.bcond(GE, trueL);
        ldLocal(X0, arrSlot);
        ldLocal(X1, idxSlot);
        emitLoadElem(X0, X1, X2, T);
        stLocal(X2, eSlot);
        emitClosureCallSlot(clSlot, {T}, {eSlot});
        if (name == "any") asm_.cbnz(X0, trueL);
        else asm_.cbz(X0, falseL);
        ldLocal(X1, idxSlot);
        asm_.addi(X1, X1, 1);
        stLocal(X1, idxSlot);
        asm_.b(loop);
        asm_.bind(trueL);
        asm_.movz(X0, 1);
        asm_.b(done);
        asm_.bind(falseL);
        asm_.movz(X0, 0);
        asm_.bind(done);
        return;
    }
    if (name == "find") {
        need(1);
        evalExpr(e->args[0]);
        stLocal(X0, clSlot);
        int valSlot = allocSlot();
        std::string loop = newLabel("arr_find");
        std::string found = newLabel("arr_find_found");
        std::string notFound = newLabel("arr_find_none");
        std::string done = newLabel("arr_find_done");
        asm_.bind(loop);
        ldLocal(X1, idxSlot);
        ldLocal(X2, lenSlot);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, notFound);
        ldLocal(X0, arrSlot);
        ldLocal(X1, idxSlot);
        emitLoadElem(X0, X1, X2, T);
        stLocal(X2, eSlot);
        emitClosureCallSlot(clSlot, {T}, {eSlot});
        asm_.cbnz(X0, found);
        ldLocal(X1, idxSlot);
        asm_.addi(X1, X1, 1);
        stLocal(X1, idxSlot);
        asm_.b(loop);
        asm_.bind(found);
        ldLocal(X0, eSlot);
        if (needsClone(T)) emitCloneValue(T);
        stLocal(X0, valSlot);
        emitMakeOptResult(resultT, true, valSlot);
        asm_.b(done);
        asm_.bind(notFound);
        emitMakeOptResult(resultT, false, -1);
        asm_.bind(done);
        return;
    }
    unsupported(e->loc, "Array method '" + name + "' is not supported by the native backend yet");
}

void NativeCodegen::emitArrayMethod(const ExprPtr& e, const TypePtr& recvT,
                                    const std::string& name) {
    TypePtr T = concrete(recvT->args[0]);
    requireConcrete(T, e->loc, "array element");
    auto need = [&](size_t n) {
        if (e->args.size() != n) {
            unsupported(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                                    " argument(s), got " + std::to_string(e->args.size()));
        }
    };
    auto evalRecv = [&]() -> int {
        int s = allocSlot();
        evalExpr(e->a);
        stLocal(X0, s);
        return s;
    };
    auto evalElemToSlot = [&](const ExprPtr& arg, const TypePtr& et, int slot) {
        evalOwned(arg, et);
        if (isFloatT(et)) {
            asm_.fmovXD(X16, D0);
            stLocal(X16, slot);
        } else {
            stLocal(X0, slot);
        }
    };
    bool mapRecv = false;
    int mapSlot = -1, keySlot = -1, addrSlot = -1, directSlot = -1;
    std::string mapEq;
    // Prepares a mutable array receiver. Returns a slot holding the current
    // array pointer. For `map[key].push(...)` style receivers, the mutation is
    // written back with h_rt_map_set by commitArr().
    auto beginMut = [&]() -> int {
        mapRecv = false;
        mapSlot = keySlot = addrSlot = directSlot = -1;
        mapEq.clear();
        if (e->a->kind == Expr::Kind::Ident) {
            const VarLoc* v = lookupVar(e->a->ref_name.empty() ? e->a->str_value
                                                               : e->a->ref_name);
            if (v && !v->isEnv) {
                directSlot = v->slot;
                int as = allocSlot();
                ldLocal(X0, directSlot);
                stLocal(X0, as);
                return as;
            }
        }
        if (e->a->kind == Expr::Kind::Index) {
            TypePtr bt = concrete(e->a->a->type);
            if (bt && bt->kind == TypeKind::Map) {
                mapRecv = true;
                TypePtr kt = concrete(bt->args[0]);
                mapEq = ensureEqHelper(kt);
                mapSlot = allocSlot();
                evalExpr(e->a->a);
                stLocal(X0, mapSlot);
                keySlot = allocSlot();
                evalOwned(e->a->b, kt);
                if (isFloatT(kt)) {
                    asm_.fmovXD(X16, D0);
                    stLocal(X16, keySlot);
                } else {
                    stLocal(X0, keySlot);
                }
                int as = allocSlot();
                ldLocal(X0, mapSlot);
                ldLocal(X1, keySlot);
                asm_.movAbs(X2, mapEq);
                asm_.bl("h_rt_map_get");
                std::string ok = newLabel("mutmap_ok");
                asm_.cbnz(X1, ok);
                panicString("key not found");
                asm_.bind(ok);
                stLocal(X0, as);
                return as;
            }
        }
        addrSlot = allocSlot();
        emitPlaceAddr(e->a);
        stLocal(X0, addrSlot);
        int as = allocSlot();
        ldLocal(X0, addrSlot);
        asm_.ldr(X0, X0, 0);
        stLocal(X0, as);
        return as;
    };
    auto commitArr = [&](int arrSlot) {
        if (mapRecv) {
            stLocal(X0, arrSlot);
            ldLocal(X0, mapSlot);
            ldLocal(X1, keySlot);
            ldLocal(X2, arrSlot);
            asm_.movAbs(X3, mapEq);
            asm_.bl("h_rt_map_set");
        } else if (directSlot >= 0) {
            stLocal(X0, directSlot);
        } else {
            ldLocal(X1, addrSlot);
            asm_.str(X0, X1, 0);
        }
    };
    auto loadArrSlot = [&](int arrSlot) {
        ldLocal(X0, arrSlot);
    };

    if (name == "len") {
        need(0);
        int s = evalRecv();
        ldLocal(X0, s);
        asm_.ldr(X0, X0, 0);
        return;
    }
    if (name == "is_empty") {
        need(0);
        int s = evalRecv();
        ldLocal(X0, s);
        asm_.ldr(X0, X0, 0);
        asm_.cmpi(X0, 0);
        asm_.cset(X0, EQ);
        return;
    }
    if (name == "push") {
        need(1);
        if (e->a->kind == Expr::Kind::Ident) {
            const VarLoc* v = lookupVar(e->a->ref_name.empty() ? e->a->str_value
                                                               : e->a->ref_name);
            if (v && !v->isEnv) {
                evalOwned(e->args[0], T);
                if (isFloatT(T)) {
                    asm_.fmovXD(X1, D0);
                } else {
                    asm_.mov(X1, X0);
                }
                // Inline the common len < cap case; fall back to the runtime
                // (which grows/reallocates and returns the new array pointer).
                ldLocal(X2, v->slot);
                asm_.ldr(X0, X2, 0);   // len
                asm_.ldr(X16, X2, 8);  // cap
                asm_.cmp(X0, X16);
                std::string slow = newLabel("push_slow");
                std::string done = newLabel("push_done");
                asm_.bcond(GE, slow);
                if (isBoolElem(T)) {
                    // Bit-packed Bool push: write the bit at index len.
                    emitStoreElem(X2, X0, X1, T);
                } else {
                    asm_.addi(X17, X2, 16);
                    asm_.strReg(X1, X17, X0);
                }
                asm_.addi(X0, X0, 1);
                asm_.str(X0, X2, 0);
                asm_.b(done);
                asm_.bind(slow);
                ldLocal(X0, v->slot);
                emitArrayPush(T);
                stLocal(X0, v->slot);
                asm_.bind(done);
                asm_.movz(X0, 0);
                return;
            }
        }
        int arrSlot = beginMut();
        evalOwned(e->args[0], T);
        if (isFloatT(T)) {
            asm_.fmovXD(X16, D0);
            asm_.mov(X1, X16);
        } else {
            asm_.mov(X1, X0);
        }
        loadArrSlot(arrSlot);
        emitArrayPush(T);
        commitArr(arrSlot);
        asm_.movz(X0, 0);
        return;
    }
    if (name == "pop") {
        need(0);
        int arrSlot = beginMut();
        int valSlot = allocSlot();
        std::string emptyL = newLabel("pop_empty");
        std::string doneL = newLabel("pop_done");
        ldLocal(X1, arrSlot);
        asm_.ldr(X2, X1, 0);
        asm_.cbz(X2, emptyL);
        asm_.subi(X2, X2, 1);
        asm_.str(X2, X1, 0);
        ldLocal(X0, arrSlot);
        asm_.mov(X1, X2);
        emitLoadElem(X0, X1, X2, T);
        stLocal(X2, valSlot);
        ldLocal(X0, arrSlot);
        commitArr(arrSlot);
        emitMakeOptResult(concrete(e->type), true, valSlot);
        asm_.b(doneL);
        asm_.bind(emptyL);
        ldLocal(X0, arrSlot);
        commitArr(arrSlot);
        emitMakeOptResult(concrete(e->type), false, -1);
        asm_.bind(doneL);
        return;
    }
    if (name == "insert") {
        need(2);
        int idxSlot = allocSlot();
        evalExpr(e->args[0]);
        stLocal(X0, idxSlot);
        int valSlot = allocSlot();
        evalElemToSlot(e->args[1], T, valSlot);
        int arrSlot = beginMut();
        std::string ok0 = newLabel("ins_ok0");
        ldLocal(X1, idxSlot);
        asm_.cmpi(X1, 0);
        asm_.bcond(GE, ok0);
        panicString("insert index out of bounds");
        asm_.bind(ok0);
        std::string ok1 = newLabel("ins_ok1");
        ldLocal(X1, idxSlot);
        ldLocal(X0, arrSlot);
        asm_.ldr(X2, X0, 0);
        asm_.cmp(X1, X2);
        asm_.bcond(LE, ok1);
        panicString("insert index out of bounds");
        asm_.bind(ok1);
        // grow by one
        ldLocal(X0, arrSlot);
        asm_.movz(X1, 0);
        emitArrayPush(T);
        stLocal(X0, arrSlot);
        // j = old len = new len - 1
        int jSlot = allocSlot();
        ldLocal(X0, arrSlot);
        asm_.ldr(X1, X0, 0);
        asm_.subi(X1, X1, 1);
        stLocal(X1, jSlot);
        std::string loop = newLabel("ins_shift");
        std::string done = newLabel("ins_shift_done");
        asm_.bind(loop);
        ldLocal(X1, jSlot);
        ldLocal(X2, idxSlot);
        asm_.cmp(X1, X2);
        asm_.bcond(LE, done);
        ldLocal(X0, arrSlot);
        ldLocal(X1, jSlot);
        asm_.subi(X1, X1, 1);
        emitLoadElem(X0, X1, X2, T);
        ldLocal(X0, arrSlot);
        ldLocal(X1, jSlot);
        emitStoreElem(X0, X1, X2, T);
        ldLocal(X1, jSlot);
        asm_.subi(X1, X1, 1);
        stLocal(X1, jSlot);
        asm_.b(loop);
        asm_.bind(done);
        ldLocal(X0, arrSlot);
        ldLocal(X1, idxSlot);
        ldLocal(X2, valSlot);
        emitStoreElem(X0, X1, X2, T);
        ldLocal(X0, arrSlot);
        commitArr(arrSlot);
        asm_.movz(X0, 0);
        return;
    }
    if (name == "remove") {
        need(1);
        int idxSlot = allocSlot();
        evalExpr(e->args[0]);
        stLocal(X0, idxSlot);
        int arrSlot = beginMut();
        std::string ok0 = newLabel("rm_ok0");
        ldLocal(X1, idxSlot);
        asm_.cmpi(X1, 0);
        asm_.bcond(GE, ok0);
        panicString("remove index out of bounds");
        asm_.bind(ok0);
        std::string ok1 = newLabel("rm_ok1");
        ldLocal(X1, idxSlot);
        ldLocal(X0, arrSlot);
        asm_.ldr(X2, X0, 0);
        asm_.cmp(X1, X2);
        asm_.bcond(LT, ok1);
        panicString("remove index out of bounds");
        asm_.bind(ok1);
        int valSlot = allocSlot();
        ldLocal(X0, arrSlot);
        ldLocal(X1, idxSlot);
        emitLoadElem(X0, X1, X2, T);
        stLocal(X2, valSlot);
        int lenSlot = allocSlot();
        ldLocal(X0, arrSlot);
        asm_.ldr(X1, X0, 0);
        stLocal(X1, lenSlot);
        int jSlot = allocSlot();
        ldLocal(X1, idxSlot);
        asm_.addi(X1, X1, 1);
        stLocal(X1, jSlot);
        std::string loop = newLabel("rm_shift");
        std::string done = newLabel("rm_shift_done");
        asm_.bind(loop);
        ldLocal(X1, jSlot);
        ldLocal(X2, lenSlot);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, done);
        ldLocal(X0, arrSlot);
        ldLocal(X1, jSlot);
        emitLoadElem(X0, X1, X2, T);
        ldLocal(X0, arrSlot);
        ldLocal(X1, jSlot);
        asm_.subi(X1, X1, 1);
        emitStoreElem(X0, X1, X2, T);
        ldLocal(X1, jSlot);
        asm_.addi(X1, X1, 1);
        stLocal(X1, jSlot);
        asm_.b(loop);
        asm_.bind(done);
        ldLocal(X0, arrSlot);
        ldLocal(X1, lenSlot);
        asm_.subi(X1, X1, 1);
        asm_.str(X1, X0, 0);
        ldLocal(X0, arrSlot);
        commitArr(arrSlot);
        ldLocal(X0, valSlot);
        if (isFloatT(T)) asm_.fmovDX(D0, X0);
        return;
    }
    if (name == "clear") {
        need(0);
        int arrSlot = beginMut();
        ldLocal(X0, arrSlot);
        asm_.movz(X1, 0);
        asm_.str(X1, X0, 0);
        ldLocal(X0, arrSlot);
        commitArr(arrSlot);
        asm_.movz(X0, 0);
        return;
    }
    if (name == "reverse") {
        need(0);
        int arrSlot = beginMut();
        int iSlot = allocSlot();
        int jSlot = allocSlot();
        asm_.movz(X0, 0);
        stLocal(X0, iSlot);
        ldLocal(X0, arrSlot);
        asm_.ldr(X1, X0, 0);
        asm_.subi(X1, X1, 1);
        stLocal(X1, jSlot);
        std::string loop = newLabel("rev_loop");
        std::string done = newLabel("rev_done");
        asm_.bind(loop);
        ldLocal(X1, iSlot);
        ldLocal(X2, jSlot);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, done);
        ldLocal(X0, arrSlot);
        emitLoadElem(X0, X1, X2, T);
        ldLocal(X3, arrSlot);
        ldLocal(X4, jSlot);
        emitLoadElem(X3, X4, X5, T);
        ldLocal(X0, arrSlot);
        ldLocal(X1, iSlot);
        emitStoreElem(X0, X1, X5, T);
        ldLocal(X0, arrSlot);
        ldLocal(X1, jSlot);
        emitStoreElem(X0, X1, X2, T);
        ldLocal(X1, iSlot);
        asm_.addi(X1, X1, 1);
        stLocal(X1, iSlot);
        ldLocal(X1, jSlot);
        asm_.subi(X1, X1, 1);
        stLocal(X1, jSlot);
        asm_.b(loop);
        asm_.bind(done);
        ldLocal(X0, arrSlot);
        commitArr(arrSlot);
        asm_.movz(X0, 0);
        return;
    }
    if (name == "sort") {
        need(0);
        if (!T || (T->kind != TypeKind::Int && T->kind != TypeKind::Float &&
                   T->kind != TypeKind::String && T->kind != TypeKind::Bool)) {
            unsupported(e->loc, "sort() only supports Int, Float, or String elements");
        }
        int arrSlot = beginMut();
        if (T->kind == TypeKind::Int) {
            ldLocal(X0, arrSlot);
            asm_.bl("h_rt_arr_sort_int");
            ldLocal(X0, arrSlot);
            commitArr(arrSlot);
            asm_.movz(X0, 0);
            return;
        }
        if (T->kind == TypeKind::Bool) {
            ldLocal(X0, arrSlot);
            asm_.bl("h_rt_barr_sort");
            ldLocal(X0, arrSlot);
            commitArr(arrSlot);
            asm_.movz(X0, 0);
            return;
        }
        std::string cmp = ensureCmpHelper(T);
        ldLocal(X0, arrSlot);
        asm_.movAbs(X1, cmp);
        asm_.bl("h_rt_arr_sort");
        ldLocal(X0, arrSlot);
        commitArr(arrSlot);
        asm_.movz(X0, 0);
        return;
    }
    if (name == "contains") {
        need(1);
        int arrSlot = evalRecv();
        int argSlot = allocSlot();
        evalElemToSlot(e->args[0], T, argSlot);
        std::string eq = ensureEqHelper(T);
        int idxSlot = allocSlot();
        asm_.movz(X0, 0);
        stLocal(X0, idxSlot);
        std::string loop = newLabel("contains_loop");
        std::string found = newLabel("contains_found");
        std::string done = newLabel("contains_done");
        asm_.bind(loop);
        ldLocal(X1, idxSlot);
        ldLocal(X2, arrSlot);
        asm_.ldr(X2, X2, 0);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, done);
        ldLocal(X0, arrSlot);
        emitLoadElem(X0, X1, X0, T);
        ldLocal(X1, argSlot);
        asm_.bl(eq);
        asm_.cbnz(X0, found);
        ldLocal(X1, idxSlot);
        asm_.addi(X1, X1, 1);
        stLocal(X1, idxSlot);
        asm_.b(loop);
        asm_.bind(found);
        asm_.movz(X0, 1);
        std::string out = newLabel("contains_out");
        asm_.b(out);
        asm_.bind(done);
        asm_.movz(X0, 0);
        asm_.bind(out);
        return;
    }
    if (name == "first" || name == "last") {
        need(0);
        int arrSlot = evalRecv();
        int valSlot = allocSlot();
        int lenSlot = allocSlot();
        ldLocal(X0, arrSlot);
        asm_.ldr(X1, X0, 0);
        stLocal(X1, lenSlot);
        std::string emptyL = newLabel("first_empty");
        std::string doneL = newLabel("first_done");
        asm_.cbz(X1, emptyL);
        int idxSlot = allocSlot();
        if (name == "first") {
            asm_.movz(X0, 0);
            stLocal(X0, idxSlot);
        } else {
            asm_.subi(X1, X1, 1);
            stLocal(X1, idxSlot);
        }
        ldLocal(X0, arrSlot);
        ldLocal(X1, idxSlot);
        emitLoadElem(X0, X1, X2, T);
        stLocal(X2, valSlot);
        if (needsClone(T)) {
            ldLocal(X0, valSlot);
            emitCloneValue(T);
            stLocal(X0, valSlot);
        }
        emitMakeOptResult(concrete(e->type), true, valSlot);
        asm_.b(doneL);
        asm_.bind(emptyL);
        emitMakeOptResult(concrete(e->type), false, -1);
        asm_.bind(doneL);
        return;
    }
    if (name == "slice") {
        need(2);
        int arrSlot = evalRecv();
        int startSlot = allocSlot();
        evalExpr(e->args[0]);
        stLocal(X0, startSlot);
        int endSlot = allocSlot();
        evalExpr(e->args[1]);
        stLocal(X0, endSlot);
        // clamp
        std::string sOk = newLabel("slice_sok");
        ldLocal(X0, startSlot);
        asm_.cmpi(X0, 0);
        asm_.bcond(GE, sOk);
        asm_.movz(X0, 0);
        stLocal(X0, startSlot);
        asm_.bind(sOk);
        std::string eOk = newLabel("slice_eok");
        ldLocal(X0, endSlot);
        asm_.cmpi(X0, 0);
        asm_.bcond(GE, eOk);
        asm_.movz(X0, 0);
        stLocal(X0, endSlot);
        asm_.bind(eOk);
        std::string eOk2 = newLabel("slice_eok2");
        ldLocal(X0, endSlot);
        ldLocal(X1, arrSlot);
        asm_.ldr(X2, X1, 0);
        asm_.cmp(X0, X2);
        asm_.bcond(LE, eOk2);
        asm_.mov(X0, X2);
        stLocal(X0, endSlot);
        asm_.bind(eOk2);
        std::string sOk2 = newLabel("slice_sok2");
        ldLocal(X0, startSlot);
        ldLocal(X1, endSlot);
        asm_.cmp(X0, X1);
        asm_.bcond(LE, sOk2);
        asm_.mov(X0, X1);
        stLocal(X0, startSlot);
        asm_.bind(sOk2);
        int nSlot = allocSlot();
        ldLocal(X0, endSlot);
        ldLocal(X1, startSlot);
        asm_.sub(X0, X0, X1);
        stLocal(X0, nSlot);
        int dstSlot = allocSlot();
        emitArrayNew(T);
        stLocal(X0, dstSlot);
        ldLocal(X1, dstSlot);
        ldLocal(X0, nSlot);
        asm_.str(X0, X1, 0);
        int idxSlot = allocSlot();
        asm_.movz(X0, 0);
        stLocal(X0, idxSlot);
        std::string loop = newLabel("slice_loop");
        std::string done = newLabel("slice_done");
        asm_.bind(loop);
        ldLocal(X1, idxSlot);
        ldLocal(X2, nSlot);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, done);
        ldLocal(X0, arrSlot);
        ldLocal(X2, startSlot);
        asm_.add(X1, X1, X2);
        emitLoadElem(X0, X1, X0, T);
        if (needsClone(T)) emitCloneValue(T);
        ldLocal(X1, dstSlot);
        ldLocal(X2, idxSlot);
        emitStoreElem(X1, X2, X0, T);
        ldLocal(X1, idxSlot);
        asm_.addi(X1, X1, 1);
        stLocal(X1, idxSlot);
        asm_.b(loop);
        asm_.bind(done);
        ldLocal(X0, dstSlot);
        return;
    }
    if (name == "join") {
        need(1);
        int arrSlot = evalRecv();
        int sepSlot = allocSlot();
        evalExpr(e->args[0]);
        stLocal(X0, sepSlot);
        int accSlot = allocSlot();
        loadStringPtr(X0, "");
        stLocal(X0, accSlot);
        int lenSlot = allocSlot();
        ldLocal(X0, arrSlot);
        asm_.ldr(X1, X0, 0);
        stLocal(X1, lenSlot);
        int idxSlot = allocSlot();
        asm_.movz(X0, 0);
        stLocal(X0, idxSlot);
        std::string loop = newLabel("join_loop");
        std::string done = newLabel("join_done");
        std::string nocomma = newLabel("join_nocomma");
        asm_.bind(loop);
        ldLocal(X1, idxSlot);
        ldLocal(X2, lenSlot);
        asm_.cmp(X1, X2);
        asm_.bcond(GE, done);
        ldLocal(X1, idxSlot);
        asm_.cbz(X1, nocomma);
        ldLocal(X0, accSlot);
        ldLocal(X1, sepSlot);
        asm_.bl("h_rt_str_concat");
        stLocal(X0, accSlot);
        asm_.bind(nocomma);
        ldLocal(X0, arrSlot);
        ldLocal(X1, idxSlot);
        emitLoadElem(X0, X1, X2, T);
        asm_.mov(X1, X2);
        ldLocal(X0, accSlot);
        asm_.bl("h_rt_str_concat");
        stLocal(X0, accSlot);
        ldLocal(X1, idxSlot);
        asm_.addi(X1, X1, 1);
        stLocal(X1, idxSlot);
        asm_.b(loop);
        asm_.bind(done);
        ldLocal(X0, accSlot);
        return;
    }
    if (name == "iter" || name == "into_iter") {
        need(0);
        int arrSlot = allocSlot();
        evalOwned(e->a, recvT);  // snapshot the array (value semantics)
        stLocal(X0, arrSlot);
        int node = emitMakeArrayIterNode(T, arrSlot);
        ldLocal(X0, node);
        return;
    }
    if (name == "map" || name == "filter" || name == "reduce" || name == "any" ||
        name == "all" || name == "find") {
        emitArrayMapFilterReduce(e, recvT, name);
        return;
    }
    unsupported(e->loc, "Array method '" + name + "' is not supported by the native backend yet");
}

// ---------------------------------------------------------------------------
// Program entry
// ---------------------------------------------------------------------------

std::vector<uint8_t> NativeCodegen::generate(bool testMode, bool debug) {
    // FFI mode is chosen solely by the presence of extern "C" declarations.
    // Programs without externs keep the exact static ELF path (buildElf below)
    // and emit no FFI runtime helpers or dynamic tables.
    FnDecl* firstExtern = nullptr;
    for (FnDecl* fn : sem_.top_functions) {
        if (fn->is_extern) {
            firstExtern = fn;
            break;
        }
    }
    // `-g`/`--debug` DWARF info is emitted only for the static AArch64 ELF
    // path (no test mode, no dynamic FFI ELF). Enabling it only records
    // source-line marks and function ranges; generated code is unchanged.
    debugInfo_ = debug && !testMode && !firstExtern;
    if (debugInfo_) {
        asm_.debugInfo = true;
        if (!prog_.files.empty()) {
            asm_.debugMainFile = prog_.files[0];
            size_t slash = asm_.debugMainFile.rfind('/');
            asm_.debugCompDir = slash == std::string::npos
                                    ? std::string(".")
                                    : (slash == 0 ? std::string("/")
                                                  : asm_.debugMainFile.substr(0, slash));
            asm_.debugFileIndex(asm_.debugMainFile);
        }
    }
    if (firstExtern) {
        // Explicit ABI strings are validated against the target before any FFI
        // metadata/header setup. "C" and "aapcs64" are the same AAPCS64 ABI on
        // aarch64-linux; "sysv"/"win64" are rejected with a clear diagnostic.
        for (FnDecl* fn : sem_.top_functions) {
            if (!fn->is_extern) continue;
            std::string abiProblem = externAbiTargetProblem(fn->extern_abi, "aarch64-linux");
            if (!abiProblem.empty()) unsupported(fn->loc, abiProblem);
        }
        if (ffi_.includes.empty()) {
            // Same requirement/message as the C++ reference backend (Codegen).
            unsupported(firstExtern->loc,
                        "extern function '" + firstExtern->name +
                            "' requires at least one header (use --include <header> or [ffi] "
                            "includes in hydrogen.toml)");
        }
        std::string err;
        if (!parseFfiAbiOverrides(ffi_.abiOverrides, ffiAbiOverrides_, err)) {
            unsupported(firstExtern->loc, "native FFI: " + err);
        }
        // Parse the requested headers (best effort: missing headers and
        // unsupported declarations are ignored) and keep the first prototype
        // per function name. Prototypes drive ABI inference and signature
        // validation; anything not understood falls back to the built-in
        // table / --ffi-abi / default raw.
        HeaderParseOutcome headers = parseFfiHeaders(ffi_.includes, ffi_.searchPaths);
        ffiProtos_.clear();
        for (CFunctionProto& proto : headers.prototypes) {
            ffiProtos_.emplace(proto.name, std::move(proto));
        }
        // Validate every extern "C" declaration that has a parsed prototype.
        // Mismatches are user errors (CompileError) with the H location and
        // the header prototype/location.
        for (FnDecl* fn : sem_.top_functions) {
            if (!fn->is_extern) continue;
            auto pit = ffiProtos_.find(fn->ffiSymbol());
            if (pit == ffiProtos_.end()) continue;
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
        // Resolve --link / [ffi] libs: locate user DSOs, read DT_SONAME and
        // build DT_NEEDED + DT_RUNPATH. Invalid/unlocatable -l<name> values
        // and static archives are reported as unsupported (auto can still try
        // the C++ backend). Unlocatable bare .so names keep legacy behaviour.
        if (!resolveFfiLibraries(ffi_.libs, ffi_.searchPaths, ffiLinkPlan_, err)) {
            unsupported(firstExtern->loc, "native FFI: " + err);
        }
        ffiNeeded_ = ffiLinkPlan_.needed;
        ffiRunpaths_ = ffiLinkPlan_.runpaths;
        // Globals used by the FFI TLS bridge (see emitExternCall and the
        // h_ffi_entry wrapper below): ld.so's glibc TCB for the main thread,
        // and the H thread state saved around each C call.
        asm_.addGlobal("h_ffi_tcb", 0);
        asm_.addGlobal("h_ffi_prev_state", 0);
        ffiMode_ = true;
    }
    // Compile-time system hooks (SPEC §14.7): `#[panic_handler]` and the
    // `#[global_allocator]` factory plus its `Allocator` impl methods. They
    // are registered by sema; emit them and their labels even though no H code
    // calls them, and pass the labels to the runtime so h_rt_panic and
    // h_rt_alloc/h_rt_realloc dispatch to them statically.
    NativeRuntimeHooks hooks;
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
        hooks.allocatorAlloc = ensureMethod(allocImpl, static_cast<int>(allocIt->second), {});
        hooks.allocatorDealloc =
            ensureMethod(allocImpl, static_cast<int>(deallocIt->second), {});
        hooks.customAllocator = true;
    }
    rt_->r = emitNativeRuntime(asm_, hooks);
    emitNativeStrRuntime(asm_);
    emitNativeFloatRuntime(asm_);
    emitNativeMapRuntime(asm_);
    emitNativeSetRuntime(asm_);
    emitNativeIoRuntime(asm_);
    emitNativeJsonRuntime(asm_);
    emitNativeTcpRuntime(asm_);
    emitNativeMathRuntime(asm_);
    emitNativeThreadRuntime(asm_);
    // FFI-only helper: h_rt_str_to_cstr. Emitted only when the program has
    // extern declarations so static binaries' code/data remain unchanged.
    if (ffiMode_) emitNativeFfiRuntime(asm_);
    if (testMode) {
        if (sem_.tests.empty()) {
            // Still emit the runner: it prints "no tests found" and exits 0.
            emitTestMain();
        } else {
            for (TestDecl* t : sem_.tests) {
                std::string label = "h_test_" + std::to_string(t->index);
                pushWork([this, t, label]() { emitTestFunction(t, label); });
            }
            emitTestMain();
        }
    } else {
        ensureMain();
    }
    while (!work_.empty()) {
        auto task = std::move(work_.front());
        work_.pop_front();
        task();
    }
    emitNativeStart(asm_, hooks);
    if (ffiMode_) {
        // emitNativeStart clears TPIDR_EL0 (the native thread runtime's
        // per-thread state pointer) at `_start`, but ld.so installed the
        // glibc TCB there before jumping to the entry point. Capture the TCB
        // in h_ffi_tcb first, then enter the normal `_start`. emitExternCall
        // switches TPIDR_EL0 to the TCB only for the duration of a C call.
        asm_.bind("h_ffi_entry");
        asm_.mrsTpidrEl0(X9);
        asm_.movAbs(X10, "h_ffi_tcb");
        asm_.str(X9, X10, 0);
        asm_.b("_start");

        a64::Asm::DynamicElfOptions opts;
        opts.imports.reserve(ffiImports_.size());
        for (const FfiImport& imp : ffiImports_) {
            a64::Asm::DynamicImport di;
            di.symbol = imp.symbol;
            di.pltLabel = imp.pltLabel;
            opts.imports.push_back(std::move(di));
        }
        opts.needed = ffiNeeded_;
        opts.runpaths = ffiRunpaths_;
        // Compile-time DSO symbol validation: every imported symbol must be
        // defined (global/weak) in a located linked library or its dependency
        // closure (including libc/libm). Skipped when a linked library could
        // not be located/parsed, so we never reject a program that ld.so can
        // still resolve via LD_LIBRARY_PATH.
        {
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
        }
        auto img = asm_.buildDynamicElf("h_ffi_entry", opts);
        return img.bytes;
    }
    auto img = asm_.buildElf("_start");
    return img.bytes;
}
