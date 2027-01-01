#pragma once

#include "common.hpp"

struct StructDecl;
struct EnumDecl;
struct TraitDecl;

struct Type;
using TypePtr = std::shared_ptr<Type>;

// A resolved trait reference: a trait declaration plus its generic type
// arguments (`Trait` or `Trait<Int, String>`). Used for type-parameter
// bounds, associated-type bounds, supertraits and resolved `dyn Trait<...>`
// types. Non-generic traits have an empty `args` vector.
struct TraitRef {
    TraitDecl* trait = nullptr;
    std::vector<TypePtr> args;
};

struct TypeVarInfo {
    TypePtr binding;
};

// A const generic argument value: either a concrete Int value or a reference
// to an enclosing const generic parameter (resolved at monomorphization).
struct ConstVal {
    bool is_param = false;
    int owner_id = -1;
    int index = -1;
    long long value = 0;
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
    // Builtin `Set<T>`: an insertion-ordered collection of unique elements
    // (runtime heap handle, see native_rt_map.hpp `h_rt_set_*`).
    Set,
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
    Pointer,
    // Builtin atomic handle types (`AtomicBool`, `AtomicU8`, ..., `AtomicUsize`)
    // and the memory-ordering scalar type (`Ordering`). Atomics are shared
    // heap handles like Mutex/Channel: copying one copies the pointer to an
    // 8-byte bump-allocated cell; `atomic_kind` selects the width/kind.
    Atomic,
    Ordering,
    Projection,
};

// Which builtin atomic type a `TypeKind::Atomic` type is. The cell is always
// 8 bytes / 8-byte aligned; the access width is 1 (Bool/U8), 2, 4, or 8 bytes.
enum class AtomicKind { Bool, U8, U16, U32, U64, Usize };

struct Type {
    TypeKind kind = TypeKind::Unit;

    // Struct / Enum / Trait object (Dyn)
    StructDecl* sdef = nullptr;
    EnumDecl* edef = nullptr;
    TraitDecl* tdef = nullptr;

    // Generic args for Struct/Enum, element for Array, key/value for Map,
    // parameter types for Function.
    std::vector<TypePtr> args;
    // Const generic arguments for Struct types (none for other kinds).
    std::vector<ConstVal> const_args;

    // Function return type
    TypePtr ret;

    // TypeParam
    int owner_id = -1;
    int index = -1;
    std::string name;
    std::vector<TraitRef> bounds;

    // TypeVar
    int var_id = -1;
    std::shared_ptr<TypeVarInfo> var;

    // Raw pointer (`*mut T` when isMut, else `*const T`); args[0] = pointee.
    bool isMut = false;

    // `-> impl Trait` return-position sugar: represented as a `dyn Trait`
    // object cell (single bound) and printed as `impl Trait`.
    bool impl_trait = false;

    // TypeKind::Atomic: selects AtomicBool/AtomicU8/.../AtomicUsize.
    AtomicKind atomic_kind = AtomicKind::U32;

    // Associated type projection `base::assoc_name` declared by trait `tdef`
    // (`assoc_index` is the declaration index inside `tdef->assoc_types`).
    // `bounds` holds the trait bounds declared on the associated type
    // (`type Item: Show;`). Normalization replaces concrete-base projections
    // with the associated type binding from the matching trait impl.
    TypePtr base;
    std::string assoc_name;
    int assoc_index = -1;
    // Trait type arguments for an associated type projection
    // (`<T as Container<Int>>::Item`, `T::Item` via `T: Container<Int>`).
    std::vector<TypePtr> trait_args;
    SourceLoc loc;
};

TypePtr makePrimType(TypeKind kind);
TypePtr makeArrayType(const TypePtr& elem);
TypePtr makeBoxType(const TypePtr& elem);
TypePtr makeMapType(const TypePtr& key, const TypePtr& value);
TypePtr makeSetType(const TypePtr& elem);
TypePtr makeFunctionType(const std::vector<TypePtr>& params, const TypePtr& ret);
TypePtr makeTypeVarType(int id);
TypePtr makeTypeParamType(int owner_id, int index, const std::string& name);
TypePtr makeStructType(StructDecl* def, const std::vector<TypePtr>& args = {});
TypePtr makeStructType(StructDecl* def, const std::vector<TypePtr>& args,
                       const std::vector<ConstVal>& constArgs);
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
TypePtr makeAtomicType(AtomicKind kind);
TypePtr makeOrderingType();
// Canonical name ("AtomicU32", "Ordering", ...) / inverse lookup (returns
// false when `name` is not a builtin atomic type name).
const char* atomicKindName(AtomicKind kind);
bool atomicKindFromName(const std::string& name, AtomicKind* out);
TypePtr makeIteratorType(const TypePtr& elem);
TypePtr makePointerType(const TypePtr& pointee, bool isMut);
TypePtr makeDynType(TraitDecl* trait, const std::vector<TypePtr>& args = {});
TypePtr makeProjectionType(const TypePtr& base, TraitDecl* trait,
                           const std::string& assocName, int assocIndex,
                           const std::vector<TraitRef>& bounds,
                           const SourceLoc& loc);
TypePtr makeProjectionType(const TypePtr& base, TraitDecl* trait,
                           const std::string& assocName, int assocIndex,
                           const std::vector<TraitRef>& bounds,
                           const SourceLoc& loc,
                           const std::vector<TypePtr>& traitArgs);
// Display helpers for resolved trait references and their generic arguments.
std::string traitRefToString(const TraitRef& ref);

TypePtr pruneType(const TypePtr& t);
bool containsUnboundTypeVar(const TypePtr& t);
bool typeHasTypeParam(const TypePtr& t);
std::string typeToString(const TypePtr& t);

long long typeParamKey(int owner_id, int index);
TypePtr substituteType(const TypePtr& t,
                       const std::unordered_map<long long, TypePtr>& subst,
                       const std::unordered_map<long long, ConstVal>* constSubst = nullptr);
long long constParamKey(int owner_id, int index);
bool constValEqual(const ConstVal& a, const ConstVal& b);
std::string constValToString(const ConstVal& v);

// ---------------------------------------------------------------------------
// Memory layout (size_of / align_of / offset_of)
// ---------------------------------------------------------------------------
// The layout model is the logical storage layout of H values:
//   Int/Float 8/8; Bool 1/1; Unit 0/1; String/Array/Box/Map/dyn/Iterator/
//   sync handles/Pointers/Functions 8/8; enums are 8-byte heap handles.
// A struct's layout depends on its repr attribute:
//   default    : fields are 8-byte value cells in declaration order
//                (offset i*8, size n*8, align 8) -- unchanged from before;
//   repr(C)    : declaration order with C-like alignment/padding (a Bool
//                field occupies 1 byte, every other field 8 bytes);
//   repr(packed): alignment 1, fields packed at their storage size;
//   repr(align(N)): raises the struct alignment (and size) to N.
struct StructLayout {
    long long size = 0;
    long long align = 1;
    std::vector<long long> offsets;
};

StructLayout computeStructLayout(const StructDecl* sd, const std::vector<TypePtr>& typeArgs);
// Return -1 when the type is not concrete / has no computable layout (type
// parameters, projections, Never, ...).
long long typeSizeOf(const TypePtr& t);
long long typeAlignOf(const TypePtr& t);
