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
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Struct;
    t->sdef = def;
    t->args = args;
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

TypePtr makeIteratorType(const TypePtr& elem) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Iterator;
    t->args = {elem};
    return t;
}

TypePtr makeDynType(TraitDecl* trait) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Dyn;
    t->tdef = trait;
    return t;
}

TypePtr makeProjectionType(const TypePtr& base, TraitDecl* trait,
                           const std::string& assocName, int assocIndex,
                           const std::vector<TraitDecl*>& bounds,
                           const SourceLoc& loc) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Projection;
    t->base = base;
    t->tdef = trait;
    t->assoc_name = assocName;
    t->assoc_index = assocIndex;
    t->bounds = bounds;
    t->loc = loc;
    return t;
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
        t->kind == TypeKind::Channel || t->kind == TypeKind::Iterator ||
        t->kind == TypeKind::Mutex || t->kind == TypeKind::MutexGuard ||
        t->kind == TypeKind::RwLock || t->kind == TypeKind::RwReadGuard ||
        t->kind == TypeKind::RwWriteGuard ||
        t->kind == TypeKind::Struct || t->kind == TypeKind::Enum) {
        for (auto& a : t->args) if (containsUnboundTypeVar(a)) return true;
    }
    if (t->kind == TypeKind::Function) {
        for (auto& a : t->args) if (containsUnboundTypeVar(a)) return true;
        if (containsUnboundTypeVar(t->ret)) return true;
    }
    if (t->kind == TypeKind::Projection && containsUnboundTypeVar(t->base)) return true;
    return false;
}

bool typeHasTypeParam(const TypePtr& tIn) {
    TypePtr t = pruneType(tIn);
    if (!t) return false;
    if (t->kind == TypeKind::TypeParam) return true;
    if (t->kind == TypeKind::Array || t->kind == TypeKind::Box || t->kind == TypeKind::Map ||
        t->kind == TypeKind::Channel || t->kind == TypeKind::Iterator ||
        t->kind == TypeKind::Mutex || t->kind == TypeKind::MutexGuard ||
        t->kind == TypeKind::RwLock || t->kind == TypeKind::RwReadGuard ||
        t->kind == TypeKind::RwWriteGuard ||
        t->kind == TypeKind::Struct || t->kind == TypeKind::Enum) {
        for (auto& a : t->args) if (typeHasTypeParam(a)) return true;
    }
    if (t->kind == TypeKind::Function) {
        for (auto& a : t->args) if (typeHasTypeParam(a)) return true;
        if (typeHasTypeParam(t->ret)) return true;
    }
    if (t->kind == TypeKind::Projection && typeHasTypeParam(t->base)) return true;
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
        case TypeKind::Json: return "Json";
        case TypeKind::Dyn: return "dyn " + (t->tdef ? t->tdef->name : std::string("<trait>"));
        case TypeKind::Projection: {
            std::string b = t->base ? typeToString(t->base) : std::string("<unknown>");
            return b + "::" + t->assoc_name;
        }
        case TypeKind::Channel: return "Channel" + typeArgsToString(t->args);
        case TypeKind::Iterator: return "Iterator" + typeArgsToString(t->args);
        case TypeKind::Array: return "Array" + typeArgsToString(t->args);
        case TypeKind::Box: return "Box" + typeArgsToString(t->args);
        case TypeKind::Map: return "Map" + typeArgsToString(t->args);
        case TypeKind::Struct:
            return (t->sdef ? t->sdef->name : "<struct>") +
                   (t->args.empty() ? "" : typeArgsToString(t->args));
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

TypePtr substituteType(const TypePtr& tIn, const std::unordered_map<long long, TypePtr>& subst) {
    TypePtr t = pruneType(tIn);
    if (!t) return t;
    switch (t->kind) {
        case TypeKind::TypeParam: {
            auto it = subst.find(typeParamKey(t->owner_id, t->index));
            if (it != subst.end()) return it->second;
            return t;
        }
        case TypeKind::Struct: {
            if (t->args.empty()) return t;
            std::vector<TypePtr> args;
            args.reserve(t->args.size());
            for (auto& a : t->args) args.push_back(substituteType(a, subst));
            return makeStructType(t->sdef, args);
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
        case TypeKind::Map:
            return makeMapType(substituteType(t->args[0], subst),
                               substituteType(t->args[1], subst));
        case TypeKind::Function: {
            std::vector<TypePtr> ps;
            for (auto& a : t->args) ps.push_back(substituteType(a, subst));
            return makeFunctionType(ps, substituteType(t->ret, subst));
        }
        case TypeKind::Projection: {
            TypePtr base = substituteType(t->base, subst);
            if (base == t->base) return t;
            return makeProjectionType(base, t->tdef, t->assoc_name, t->assoc_index,
                                      t->bounds, t->loc);
        }
        default:
            return t;
    }
}
