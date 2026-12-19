#pragma once

#include "common.hpp"

struct StructDecl;
struct EnumDecl;
struct TraitDecl;

struct Type;
using TypePtr = std::shared_ptr<Type>;

struct TypeVarInfo {
    TypePtr binding;
};

enum class TypeKind {
    Int,
    Float,
    Bool,
    String,
    Unit,
    Never,
    Struct,
    Enum,
    Array,
    Box,
    Map,
    Function,
    TypeParam,
    TypeVar,
    Dyn,
    Range,
    Channel,
    JoinHandle,
    Json,
    Iterator,
    Mutex,
    MutexGuard,
    RwLock,
    RwReadGuard,
    RwWriteGuard,
    Condvar,
    Once,
    Projection,
};

struct Type {
    TypeKind kind = TypeKind::Unit;

    // Struct / Enum / Trait object (Dyn)
    StructDecl* sdef = nullptr;
    EnumDecl* edef = nullptr;
    TraitDecl* tdef = nullptr;

    // Generic args for Struct/Enum, element for Array, key/value for Map,
    // parameter types for Function.
    std::vector<TypePtr> args;

    // Function return type
    TypePtr ret;

    // TypeParam
    int owner_id = -1;
    int index = -1;
    std::string name;
    std::vector<TraitDecl*> bounds;

    // TypeVar
    int var_id = -1;
    std::shared_ptr<TypeVarInfo> var;

    // Associated type projection `base::assoc_name` declared by trait `tdef`
    // (`assoc_index` is the declaration index inside `tdef->assoc_types`).
    // `bounds` holds the trait bounds declared on the associated type
    // (`type Item: Show;`). Normalization replaces concrete-base projections
    // with the associated type binding from the matching trait impl.
    TypePtr base;
    std::string assoc_name;
    int assoc_index = -1;
    SourceLoc loc;
};

TypePtr makePrimType(TypeKind kind);
TypePtr makeArrayType(const TypePtr& elem);
TypePtr makeBoxType(const TypePtr& elem);
TypePtr makeMapType(const TypePtr& key, const TypePtr& value);
TypePtr makeFunctionType(const std::vector<TypePtr>& params, const TypePtr& ret);
TypePtr makeTypeVarType(int id);
TypePtr makeTypeParamType(int owner_id, int index, const std::string& name);
TypePtr makeStructType(StructDecl* def, const std::vector<TypePtr>& args = {});
TypePtr makeEnumType(EnumDecl* def, const std::vector<TypePtr>& args = {});
TypePtr makeRangeType();
TypePtr makeChannelType(const TypePtr& elem);
TypePtr makeJoinHandleType();
TypePtr makeMutexType(const TypePtr& elem);
TypePtr makeMutexGuardType(const TypePtr& elem);
TypePtr makeRwLockType(const TypePtr& elem);
TypePtr makeRwReadGuardType(const TypePtr& elem);
TypePtr makeRwWriteGuardType(const TypePtr& elem);
TypePtr makeCondvarType();
TypePtr makeOnceType();
TypePtr makeIteratorType(const TypePtr& elem);
TypePtr makeDynType(TraitDecl* trait);
TypePtr makeProjectionType(const TypePtr& base, TraitDecl* trait,
                           const std::string& assocName, int assocIndex,
                           const std::vector<TraitDecl*>& bounds,
                           const SourceLoc& loc);

TypePtr pruneType(const TypePtr& t);
bool containsUnboundTypeVar(const TypePtr& t);
bool typeHasTypeParam(const TypePtr& t);
std::string typeToString(const TypePtr& t);

long long typeParamKey(int owner_id, int index);
TypePtr substituteType(const TypePtr& t,
                       const std::unordered_map<long long, TypePtr>& subst);
