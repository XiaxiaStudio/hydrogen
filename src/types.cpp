#include "types.hpp"
#include "ast.hpp"

static TypePtr primSingleton(TypeKind kind) {
    static TypePtr intT = [] { auto t = std::make_shared<Type>(); t->kind = TypeKind::Int; return t; }();
    static TypePtr floatT = [] { auto t = std::make_shared<Type>(); t->kind = TypeKind::Float; return t; }();
    static TypePtr boolT = [] { auto t = std::make_shared<Type>(); t->kind = TypeKind::Bool; return t; }();
    static TypePtr stringT = [] { auto t = std::make_shared<Type>(); t->kind = TypeKind::String; return t; }();
    static TypePtr unitT = [] { auto t = std::make_shared<Type>(); t->kind = TypeKind::Unit; return t; }();
    static TypePtr neverT = [] { auto t = std::make_shared<Type>(); t->kind = TypeKind::Never; return t; }();
    static TypePtr rangeT = [] { auto t = std::make_shared<Type>(); t->kind = TypeKind::Range; return t; }();
    static TypePtr joinT = [] { auto t = std::make_shared<Type>(); t->kind = TypeKind::JoinHandle; return t; }();
    static TypePtr jsonT = [] { auto t = std::make_shared<Type>(); t->kind = TypeKind::Json; return t; }();
    static TypePtr condvarT = [] { auto t = std::make_shared<Type>(); t->kind = TypeKind::Condvar; return t; }();
    static TypePtr onceT = [] { auto t = std::make_shared<Type>(); t->kind = TypeKind::Once; return t; }();
    switch (kind) {
        case TypeKind::Int: return intT;
        case TypeKind::Float: return floatT;
        case TypeKind::Bool: return boolT;
        case TypeKind::String: return stringT;
        case TypeKind::Unit: return unitT;
        case TypeKind::Never: return neverT;
        case TypeKind::Range: return rangeT;
        case TypeKind::JoinHandle: return joinT;
        case TypeKind::Json: return jsonT;
        case TypeKind::Condvar: return condvarT;
        case TypeKind::Once: return onceT;
        default: break;
    }
    auto t = std::make_shared<Type>();
    t->kind = kind;
    return t;
}

TypePtr makePrimType(TypeKind kind) { return primSingleton(kind); }

TypePtr makeArrayType(const TypePtr& elem) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Array;
    t->args = {elem};
    return t;
}

TypePtr makeBoxType(const TypePtr& elem) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Box;
    t->args = {elem};
    return t;
}

TypePtr makeMapType(const TypePtr& key, const TypePtr& value) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Map;
    t->args = {key, value};
    return t;
}

TypePtr makeSetType(const TypePtr& elem) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Set;
    t->args = {elem};
    return t;
}

TypePtr makeFunctionType(const std::vector<TypePtr>& params, const TypePtr& ret) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Function;
    t->args = params;
    t->ret = ret;
    return t;
}

TypePtr makeTypeVarType(int id) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::TypeVar;
    t->var_id = id;
    t->var = std::make_shared<TypeVarInfo>();
    return t;
}

TypePtr makeTypeParamType(int owner_id, int index, const std::string& name) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::TypeParam;
    t->owner_id = owner_id;
    t->index = index;
    t->name = name;
    return t;
}

TypePtr makeStructType(StructDecl* def, const std::vector<TypePtr>& args) {
    return makeStructType(def, args, {});
}

TypePtr makeStructType(StructDecl* def, const std::vector<TypePtr>& args,
                       const std::vector<ConstVal>& constArgs) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Struct;
    t->sdef = def;
    t->args = args;
    t->const_args = constArgs;
    return t;
}

TypePtr makeEnumType(EnumDecl* def, const std::vector<TypePtr>& args) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Enum;
    t->edef = def;
    t->args = args;
    return t;
}

TypePtr makeRangeType() { return primSingleton(TypeKind::Range); }

TypePtr makeChannelType(const TypePtr& elem) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Channel;
    t->args = {elem};
    return t;
}

TypePtr makeJoinHandleType() { return primSingleton(TypeKind::JoinHandle); }

TypePtr makeMutexType(const TypePtr& elem) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Mutex;
    t->args = {elem};
    return t;
}

TypePtr makeMutexGuardType(const TypePtr& elem) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::MutexGuard;
    t->args = {elem};
    return t;
}

TypePtr makeRwLockType(const TypePtr& elem) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::RwLock;
    t->args = {elem};
    return t;
}

TypePtr makeRwReadGuardType(const TypePtr& elem) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::RwReadGuard;
    t->args = {elem};
    return t;
}

TypePtr makeRwWriteGuardType(const TypePtr& elem) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::RwWriteGuard;
    t->args = {elem};
    return t;
}

TypePtr makeCondvarType() { return primSingleton(TypeKind::Condvar); }
TypePtr makeOnceType() { return primSingleton(TypeKind::Once); }

const char* atomicKindName(AtomicKind kind) {
    switch (kind) {
        case AtomicKind::Bool: return "AtomicBool";
        case AtomicKind::U8: return "AtomicU8";
        case AtomicKind::U16: return "AtomicU16";
        case AtomicKind::U32: return "AtomicU32";
        case AtomicKind::U64: return "AtomicU64";
        case AtomicKind::Usize: return "AtomicUsize";
    }
    return "AtomicU32";
}

bool atomicKindFromName(const std::string& name, AtomicKind* out) {
    static const struct {
        const char* name;
        AtomicKind kind;
    } table[] = {
        {"AtomicBool", AtomicKind::Bool},   {"AtomicU8", AtomicKind::U8},
        {"AtomicU16", AtomicKind::U16},     {"AtomicU32", AtomicKind::U32},
        {"AtomicU64", AtomicKind::U64},     {"AtomicUsize", AtomicKind::Usize},
    };
    for (const auto& entry : table) {
        if (name == entry.name) {
            if (out) *out = entry.kind;
            return true;
        }
    }
    return false;
}

TypePtr makeAtomicType(AtomicKind kind) {
    static TypePtr boolT = [] {
        auto t = std::make_shared<Type>();
        t->kind = TypeKind::Atomic;
        t->atomic_kind = AtomicKind::Bool;
        return t;
    }();
    static TypePtr u8T = [] {
        auto t = std::make_shared<Type>();
        t->kind = TypeKind::Atomic;
        t->atomic_kind = AtomicKind::U8;
        return t;
    }();
    static TypePtr u16T = [] {
        auto t = std::make_shared<Type>();
        t->kind = TypeKind::Atomic;
        t->atomic_kind = AtomicKind::U16;
        return t;
    }();
    static TypePtr u32T = [] {
        auto t = std::make_shared<Type>();
        t->kind = TypeKind::Atomic;
        t->atomic_kind = AtomicKind::U32;
        return t;
    }();
    static TypePtr u64T = [] {
        auto t = std::make_shared<Type>();
        t->kind = TypeKind::Atomic;
        t->atomic_kind = AtomicKind::U64;
        return t;
    }();
    static TypePtr usizeT = [] {
        auto t = std::make_shared<Type>();
        t->kind = TypeKind::Atomic;
        t->atomic_kind = AtomicKind::Usize;
        return t;
    }();
    switch (kind) {
        case AtomicKind::Bool: return boolT;
        case AtomicKind::U8: return u8T;
        case AtomicKind::U16: return u16T;
        case AtomicKind::U32: return u32T;
        case AtomicKind::U64: return u64T;
        case AtomicKind::Usize: return usizeT;
    }
    return u32T;
}

TypePtr makeOrderingType() {
    static TypePtr orderingT = [] {
        auto t = std::make_shared<Type>();
        t->kind = TypeKind::Ordering;
        return t;
    }();
    return orderingT;
}

TypePtr makeIteratorType(const TypePtr& elem) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Iterator;
    t->args = {elem};
    return t;
}

TypePtr makePointerType(const TypePtr& pointee, bool isMut) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Pointer;
    t->isMut = isMut;
    t->args = {pointee};
    return t;
}

TypePtr makeDynType(TraitDecl* trait, const std::vector<TypePtr>& args) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Dyn;
    t->tdef = trait;
    t->args = args;
    return t;
}

TypePtr makeProjectionType(const TypePtr& base, TraitDecl* trait,
                           const std::string& assocName, int assocIndex,
                           const std::vector<TraitRef>& bounds,
                           const SourceLoc& loc) {
    return makeProjectionType(base, trait, assocName, assocIndex, bounds, loc, {});
}

TypePtr makeProjectionType(const TypePtr& base, TraitDecl* trait,
                           const std::string& assocName, int assocIndex,
                           const std::vector<TraitRef>& bounds,
                           const SourceLoc& loc,
                           const std::vector<TypePtr>& traitArgs) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Projection;
    t->base = base;
    t->tdef = trait;
    t->assoc_name = assocName;
    t->assoc_index = assocIndex;
    t->bounds = bounds;
    t->trait_args = traitArgs;
    t->loc = loc;
    return t;
}

std::string traitRefToString(const TraitRef& ref) {
    std::string out = ref.trait ? ref.trait->name : std::string("<trait>");
    if (!ref.args.empty()) {
        out += "<";
        for (size_t i = 0; i < ref.args.size(); ++i) {
            if (i) out += ", ";
            out += typeToString(ref.args[i]);
        }
        out += ">";
    }
    return out;
}

TypePtr pruneType(const TypePtr& t) {
    if (!t) return t;
    TypePtr cur = t;
    int guard = 0;
    while (cur && cur->kind == TypeKind::TypeVar && cur->var && cur->var->binding) {
        cur = cur->var->binding;
        if (++guard > 10000) break;
    }
    return cur;
}

bool containsUnboundTypeVar(const TypePtr& tIn) {
    TypePtr t = pruneType(tIn);
    if (!t) return false;
    if (t->kind == TypeKind::TypeVar) return true;
    if (t->kind == TypeKind::Array || t->kind == TypeKind::Box || t->kind == TypeKind::Map ||
        t->kind == TypeKind::Set ||
        t->kind == TypeKind::Channel || t->kind == TypeKind::Iterator ||
        t->kind == TypeKind::Mutex || t->kind == TypeKind::MutexGuard ||
        t->kind == TypeKind::RwLock || t->kind == TypeKind::RwReadGuard ||
        t->kind == TypeKind::RwWriteGuard || t->kind == TypeKind::Pointer ||
        t->kind == TypeKind::Struct || t->kind == TypeKind::Enum) {
        for (auto& a : t->args) if (containsUnboundTypeVar(a)) return true;
    }
    if (t->kind == TypeKind::Function) {
        for (auto& a : t->args) if (containsUnboundTypeVar(a)) return true;
        if (containsUnboundTypeVar(t->ret)) return true;
    }
    if (t->kind == TypeKind::Projection && containsUnboundTypeVar(t->base)) return true;
    if (t->kind == TypeKind::Dyn) {
        for (auto& a : t->args) if (containsUnboundTypeVar(a)) return true;
    }
    return false;
}

bool typeHasTypeParam(const TypePtr& tIn) {
    TypePtr t = pruneType(tIn);
    if (!t) return false;
    if (t->kind == TypeKind::TypeParam) return true;
    if (t->kind == TypeKind::Array || t->kind == TypeKind::Box || t->kind == TypeKind::Map ||
        t->kind == TypeKind::Set ||
        t->kind == TypeKind::Channel || t->kind == TypeKind::Iterator ||
        t->kind == TypeKind::Mutex || t->kind == TypeKind::MutexGuard ||
        t->kind == TypeKind::RwLock || t->kind == TypeKind::RwReadGuard ||
        t->kind == TypeKind::RwWriteGuard || t->kind == TypeKind::Pointer ||
        t->kind == TypeKind::Struct || t->kind == TypeKind::Enum) {
        for (auto& a : t->args) if (typeHasTypeParam(a)) return true;
        if (t->kind == TypeKind::Struct) {
            for (auto& c : t->const_args) {
                if (c.is_param) return true;
            }
        }
    }
    if (t->kind == TypeKind::Function) {
        for (auto& a : t->args) if (typeHasTypeParam(a)) return true;
        if (typeHasTypeParam(t->ret)) return true;
    }
    if (t->kind == TypeKind::Projection && typeHasTypeParam(t->base)) return true;
    if (t->kind == TypeKind::Dyn) {
        for (auto& a : t->args) if (typeHasTypeParam(a)) return true;
    }
    return false;
}

static std::string typeArgsToString(const std::vector<TypePtr>& args) {
    std::ostringstream ss;
    ss << "<";
    for (size_t i = 0; i < args.size(); ++i) {
        if (i) ss << ", ";
        ss << typeToString(args[i]);
    }
    ss << ">";
    return ss.str();
}

std::string typeToString(const TypePtr& tIn) {
    TypePtr t = pruneType(tIn);
    if (!t) return "<unknown>";
    switch (t->kind) {
        case TypeKind::Int: return "Int";
        case TypeKind::Float: return "Float";
        case TypeKind::Bool: return "Bool";
        case TypeKind::String: return "String";
        case TypeKind::Unit: return "Unit";
        case TypeKind::Never: return "Never";
        case TypeKind::Range: return "Range";
        case TypeKind::JoinHandle: return "JoinHandle";
        case TypeKind::Mutex: return "Mutex" + typeArgsToString(t->args);
        case TypeKind::MutexGuard: return "MutexGuard" + typeArgsToString(t->args);
        case TypeKind::RwLock: return "RwLock" + typeArgsToString(t->args);
        case TypeKind::RwReadGuard: return "RwReadGuard" + typeArgsToString(t->args);
        case TypeKind::RwWriteGuard: return "RwWriteGuard" + typeArgsToString(t->args);
        case TypeKind::Condvar: return "Condvar";
        case TypeKind::Once: return "Once";
        case TypeKind::Atomic: return atomicKindName(t->atomic_kind);
        case TypeKind::Ordering: return "Ordering";
        case TypeKind::Json: return "Json";
        case TypeKind::Dyn:
        {
            std::string base = (t->impl_trait && t->tdef) ? "impl " : "dyn ";
            std::string name = t->tdef ? t->tdef->name : std::string("<trait>");
            if (!t->args.empty()) name += typeArgsToString(t->args);
            return base + name;
        }
        case TypeKind::Projection: {
            std::string b = t->base ? typeToString(t->base) : std::string("<unknown>");
            return b + "::" + t->assoc_name;
        }
        case TypeKind::Channel: return "Channel" + typeArgsToString(t->args);
        case TypeKind::Iterator: return "Iterator" + typeArgsToString(t->args);
        case TypeKind::Pointer:
            return std::string(t->isMut ? "*mut " : "*const ") +
                   (t->args.empty() ? std::string("<unknown>") : typeToString(t->args[0]));
        case TypeKind::Array: return "Array" + typeArgsToString(t->args);
        case TypeKind::Box: return "Box" + typeArgsToString(t->args);
        case TypeKind::Map: return "Map" + typeArgsToString(t->args);
        case TypeKind::Set: return "Set" + typeArgsToString(t->args);
        case TypeKind::Struct:
        {
            std::string out = t->sdef ? t->sdef->name : "<struct>";
            if (!t->args.empty() || !t->const_args.empty()) {
                out += "<";
                bool first = true;
                for (auto& a : t->args) {
                    if (!first) out += ", ";
                    first = false;
                    out += typeToString(a);
                }
                for (auto& c : t->const_args) {
                    if (!first) out += ", ";
                    first = false;
                    out += constValToString(c);
                }
                out += ">";
            }
            return out;
        }
        case TypeKind::Enum:
            return (t->edef ? t->edef->name : "<enum>") +
                   (t->args.empty() ? "" : typeArgsToString(t->args));
        case TypeKind::TypeParam: return t->name.empty() ? ("T" + std::to_string(t->index)) : t->name;
        case TypeKind::TypeVar: return "_" + std::to_string(t->var_id);
        case TypeKind::Function: {
            std::ostringstream ss;
            ss << "fn(";
            for (size_t i = 0; i < t->args.size(); ++i) {
                if (i) ss << ", ";
                ss << typeToString(t->args[i]);
            }
            ss << ") -> " << typeToString(t->ret);
            return ss.str();
        }
    }
    return "<unknown>";
}

long long typeParamKey(int owner_id, int index) {
    return (static_cast<long long>(owner_id) << 32) ^ static_cast<unsigned int>(index);
}

TypePtr substituteType(const TypePtr& tIn, const std::unordered_map<long long, TypePtr>& subst,
                       const std::unordered_map<long long, ConstVal>* constSubst) {
    TypePtr t = pruneType(tIn);
    if (!t) return t;
    switch (t->kind) {
        case TypeKind::TypeParam: {
            auto it = subst.find(typeParamKey(t->owner_id, t->index));
            if (it != subst.end()) return it->second;
            return t;
        }
        case TypeKind::Struct: {
            if (t->args.empty() && t->const_args.empty()) return t;
            std::vector<TypePtr> args;
            args.reserve(t->args.size());
            for (auto& a : t->args) args.push_back(substituteType(a, subst, constSubst));
            std::vector<ConstVal> cargs;
            cargs.reserve(t->const_args.size());
            for (auto& c : t->const_args) {
                if (c.is_param && constSubst) {
                    auto it = constSubst->find(constParamKey(c.owner_id, c.index));
                    if (it != constSubst->end()) {
                        cargs.push_back(it->second);
                        continue;
                    }
                }
                cargs.push_back(c);
            }
            return makeStructType(t->sdef, args, cargs);
        }
        case TypeKind::Enum: {
            if (t->args.empty()) return t;
            std::vector<TypePtr> args;
            args.reserve(t->args.size());
            for (auto& a : t->args) args.push_back(substituteType(a, subst));
            return makeEnumType(t->edef, args);
        }
        case TypeKind::Array:
            return makeArrayType(substituteType(t->args[0], subst));
        case TypeKind::Box:
            return makeBoxType(substituteType(t->args[0], subst));
        case TypeKind::Channel:
            return makeChannelType(substituteType(t->args[0], subst));
        case TypeKind::Mutex:
            return makeMutexType(substituteType(t->args[0], subst));
        case TypeKind::MutexGuard:
            return makeMutexGuardType(substituteType(t->args[0], subst));
        case TypeKind::RwLock:
            return makeRwLockType(substituteType(t->args[0], subst));
        case TypeKind::RwReadGuard:
            return makeRwReadGuardType(substituteType(t->args[0], subst));
        case TypeKind::RwWriteGuard:
            return makeRwWriteGuardType(substituteType(t->args[0], subst));
        case TypeKind::Iterator:
            return makeIteratorType(substituteType(t->args[0], subst));
        case TypeKind::Pointer:
            return makePointerType(substituteType(t->args.empty() ? nullptr : t->args[0], subst),
                                   t->isMut);
        case TypeKind::Map:
            return makeMapType(substituteType(t->args[0], subst),
                               substituteType(t->args[1], subst));
        case TypeKind::Set:
            if (t->args.empty()) return t;
            return makeSetType(substituteType(t->args[0], subst));
        case TypeKind::Function: {
            std::vector<TypePtr> ps;
            for (auto& a : t->args) ps.push_back(substituteType(a, subst));
            return makeFunctionType(ps, substituteType(t->ret, subst));
        }
        case TypeKind::Projection: {
            TypePtr base = substituteType(t->base, subst);
            std::vector<TypePtr> traitArgs;
            bool argsChanged = false;
            for (auto& a : t->trait_args) {
                TypePtr na = substituteType(a, subst);
                if (na != a) argsChanged = true;
                traitArgs.push_back(na);
            }
            if (base == t->base && !argsChanged) return t;
            return makeProjectionType(base, t->tdef, t->assoc_name, t->assoc_index,
                                      t->bounds, t->loc, traitArgs);
        }
        case TypeKind::Dyn: {
            if (t->args.empty()) return t;
            std::vector<TypePtr> args;
            args.reserve(t->args.size());
            for (auto& a : t->args) args.push_back(substituteType(a, subst));
            TypePtr out = makeDynType(t->tdef, args);
            out->impl_trait = t->impl_trait;
            return out;
        }
        default:
            return t;
    }
}

long long constParamKey(int owner_id, int index) {
    return (static_cast<long long>(owner_id) << 32) ^ static_cast<unsigned int>(index);
}

bool constValEqual(const ConstVal& a, const ConstVal& b) {
    if (a.is_param != b.is_param) return false;
    if (a.is_param) return a.owner_id == b.owner_id && a.index == b.index;
    return a.value == b.value;
}

std::string constValToString(const ConstVal& v) {
    if (v.is_param) return "C" + std::to_string(v.owner_id) + "_" + std::to_string(v.index);
    return std::to_string(v.value);
}

// ---------------------------------------------------------------------------
// Memory layout (size_of / align_of / offset_of)
// ---------------------------------------------------------------------------

namespace {

long long layoutAlignUp(long long v, long long a) {
    if (a <= 1) return v;
    long long r = v % a;
    return r == 0 ? v : v + (a - r);
}

std::vector<TypePtr> concreteStructFieldTypes(const StructDecl* sd,
                                              const std::vector<TypePtr>& typeArgs) {
    std::vector<TypePtr> out;
    if (!sd) return out;
    std::unordered_map<long long, TypePtr> sub;
    for (size_t i = 0; i < typeArgs.size() && i < sd->type_params.size(); ++i) {
        sub[typeParamKey(sd->owner_id, static_cast<int>(i))] = typeArgs[i];
    }
    for (auto& ft : sd->resolved_field_types) {
        out.push_back(pruneType(substituteType(ft, sub)));
    }
    return out;
}

// Storage size/alignment of one struct field in the C/packed layout model.
// Bool occupies a single byte; Unit is zero-sized; every other H value
// (including strings, pointers, aggregates and handles) is one 8-byte cell.
long long fieldStorageSize(const TypePtr& tIn) {
    TypePtr t = pruneType(tIn);
    if (!t) return 8;
    if (t->kind == TypeKind::Bool) return 1;
    if (t->kind == TypeKind::Unit) return 0;
    return 8;
}

long long fieldStorageAlign(const TypePtr& tIn) {
    TypePtr t = pruneType(tIn);
    if (!t) return 8;
    if (t->kind == TypeKind::Bool || t->kind == TypeKind::Unit) return 1;
    return 8;
}

bool hasUnresolvedLayout(const TypePtr& tIn, int depth = 0) {
    if (depth > 64) return true;
    TypePtr t = pruneType(tIn);
    if (!t) return true;
    switch (t->kind) {
        case TypeKind::TypeParam:
        case TypeKind::TypeVar:
        case TypeKind::Projection:
        case TypeKind::Never:
        case TypeKind::Range:
            return true;
        case TypeKind::Struct:
        case TypeKind::Enum: {
            for (auto& a : t->args) {
                if (hasUnresolvedLayout(a, depth + 1)) return true;
            }
            return false;
        }
        default:
            for (auto& a : t->args) {
                if (hasUnresolvedLayout(a, depth + 1)) return true;
            }
            if (t->kind == TypeKind::Function && t->ret &&
                hasUnresolvedLayout(t->ret, depth + 1)) {
                return true;
            }
            return false;
    }
}

}  // namespace

StructLayout computeStructLayout(const StructDecl* sd, const std::vector<TypePtr>& typeArgs) {
    StructLayout out;
    if (!sd) return out;
    auto fields = concreteStructFieldTypes(sd, typeArgs);
    size_t n = fields.size();
    out.offsets.assign(n, 0);
    if (!sd->reprC && !sd->reprPacked) {
        // Default H layout: every field is one 8-byte value cell, slot i at
        // byte offset i*8. Existing programs are unaffected.
        long long align = n > 0 ? 8 : 1;
        if (sd->reprAlign > align) align = sd->reprAlign;
        out.align = align;
        for (size_t i = 0; i < n; ++i) out.offsets[i] = static_cast<long long>(i) * 8;
        out.size = layoutAlignUp(static_cast<long long>(n) * 8, out.align);
        return out;
    }
    if (sd->reprPacked) {
        long long cur = 0;
        for (size_t i = 0; i < n; ++i) {
            out.offsets[i] = cur;
            cur += fieldStorageSize(fields[i]);
        }
        out.align = 1;
        out.size = cur;
        return out;
    }
    // repr(C): declaration order with C-like alignment and padding.
    long long cur = 0;
    long long maxAlign = 1;
    for (size_t i = 0; i < n; ++i) {
        long long sz = fieldStorageSize(fields[i]);
        long long al = fieldStorageAlign(fields[i]);
        cur = layoutAlignUp(cur, al);
        out.offsets[i] = cur;
        cur += sz;
        if (al > maxAlign) maxAlign = al;
    }
    long long align = maxAlign;
    if (sd->reprAlign > align) align = sd->reprAlign;
    if (align < 1) align = 1;
    out.align = align;
    out.size = layoutAlignUp(cur, align);
    return out;
}

long long typeSizeOf(const TypePtr& tIn) {
    TypePtr t = pruneType(tIn);
    if (!t) return -1;
    if (hasUnresolvedLayout(t)) return -1;
    switch (t->kind) {
        case TypeKind::Int:
        case TypeKind::Float:
            return 8;
        case TypeKind::Bool:
            return 1;
        case TypeKind::Unit:
            return 0;
        case TypeKind::String:
        case TypeKind::Array:
        case TypeKind::Box:
        case TypeKind::Map:
        case TypeKind::Set:
        case TypeKind::Function:
        case TypeKind::Dyn:
        case TypeKind::Channel:
        case TypeKind::JoinHandle:
        case TypeKind::Json:
        case TypeKind::Iterator:
        case TypeKind::Mutex:
        case TypeKind::MutexGuard:
        case TypeKind::RwLock:
        case TypeKind::RwReadGuard:
        case TypeKind::RwWriteGuard:
        case TypeKind::Condvar:
        case TypeKind::Once:
        case TypeKind::Atomic:
        case TypeKind::Ordering:
        case TypeKind::Pointer:
        case TypeKind::Enum:
            return 8;
        case TypeKind::Struct:
            if (!t->sdef) return -1;
            return computeStructLayout(t->sdef, t->args).size;
        default:
            return -1;
    }
}

long long typeAlignOf(const TypePtr& tIn) {
    TypePtr t = pruneType(tIn);
    if (!t) return -1;
    if (hasUnresolvedLayout(t)) return -1;
    switch (t->kind) {
        case TypeKind::Int:
        case TypeKind::Float:
            return 8;
        case TypeKind::Bool:
        case TypeKind::Unit:
            return 1;
        case TypeKind::Struct:
            if (!t->sdef) return -1;
            return computeStructLayout(t->sdef, t->args).align;
        case TypeKind::String:
        case TypeKind::Array:
        case TypeKind::Box:
        case TypeKind::Map:
        case TypeKind::Set:
        case TypeKind::Function:
        case TypeKind::Dyn:
        case TypeKind::Channel:
        case TypeKind::JoinHandle:
        case TypeKind::Json:
        case TypeKind::Iterator:
        case TypeKind::Mutex:
        case TypeKind::MutexGuard:
        case TypeKind::RwLock:
        case TypeKind::RwReadGuard:
        case TypeKind::RwWriteGuard:
        case TypeKind::Condvar:
        case TypeKind::Once:
        case TypeKind::Atomic:
        case TypeKind::Ordering:
        case TypeKind::Pointer:
        case TypeKind::Enum:
            return 8;
        default:
            return -1;
    }
}
