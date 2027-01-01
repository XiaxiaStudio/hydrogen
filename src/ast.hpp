#pragma once

#include "types.hpp"

struct Expr;
struct Stmt;
struct Block;
struct Pattern;
struct FnDecl;
struct StructDecl;
struct EnumDecl;
struct ImplDecl;
struct TraitDecl;
struct ConstDecl;
struct TypeAliasDecl;
struct ImportDecl;
struct TestDecl;

using ExprPtr = std::shared_ptr<Expr>;
using StmtPtr = std::shared_ptr<Stmt>;
using BlockPtr = std::shared_ptr<Block>;
using PatternPtr = std::shared_ptr<Pattern>;
using FnDeclPtr = std::shared_ptr<FnDecl>;
using StructDeclPtr = std::shared_ptr<StructDecl>;
using EnumDeclPtr = std::shared_ptr<EnumDecl>;
using ImplDeclPtr = std::shared_ptr<ImplDecl>;
using TraitDeclPtr = std::shared_ptr<TraitDecl>;
using ConstDeclPtr = std::shared_ptr<ConstDecl>;
using TypeAliasDeclPtr = std::shared_ptr<TypeAliasDecl>;
using ImportDeclPtr = std::shared_ptr<ImportDecl>;
using TestDeclPtr = std::shared_ptr<TestDecl>;

// ---------------------------------------------------------------------------
// Type syntax
// ---------------------------------------------------------------------------

struct TypeExpr;

// A trait bound with optional generic arguments: `Convert`, `Convert<Int>`.
// Type arguments are kept as syntax until Sema resolves them.
struct TraitBoundDecl {
    std::string name;
    std::vector<std::shared_ptr<TypeExpr>> args;
    SourceLoc loc;
};

struct TypeExpr {
    enum class Kind { Named, Function, Dyn, Projection, Pointer, ImplTrait, ConstArg };
    Kind kind = Kind::Named;
    SourceLoc loc;
    std::string name;
    // Kind::ConstArg: non-negative integer literal as a const generic argument.
    long long const_value = 0;
    // Pointer type syntax `*const T` / `*mut T`: `name` is "const" or "mut"
    // and args[0] is the pointee type.
    std::vector<std::shared_ptr<TypeExpr>> args;
    std::vector<std::shared_ptr<TypeExpr>> params;
    std::shared_ptr<TypeExpr> ret;
    // Associated type projection: `base::assoc_name`, optionally qualified as
    // `<base as trait_name>::assoc_name` (`qualified == true`).
    std::shared_ptr<TypeExpr> base;
    std::string assoc_name;
    std::string trait_name;
    bool qualified = false;
    // Qualified associated type projection trait arguments:
    // `<Base as Convert<Int>>::Item`.
    std::vector<std::shared_ptr<TypeExpr>> trait_args;
    // `impl Trait` (parameter position): trait bound names, desugared by the
    // parser into synthetic type parameters on the enclosing function.
    std::vector<TraitBoundDecl> trait_bounds;
};
using TypeExprPtr = std::shared_ptr<TypeExpr>;

struct TypeParamDecl {
    std::string name;
    std::vector<TraitBoundDecl> bounds;
    SourceLoc loc;
};

struct ConstParamDecl {
    std::string name;
    std::shared_ptr<TypeExpr> type_ann;
    SourceLoc loc;
};

// System hook attributes (`#[panic_handler]`, `#[global_allocator]`).
// Only top-level functions may carry them; every other item keeps the flags
// so Sema can report the misuse while the parser stays permissive (the
// formatter and LSP must still be able to process such declarations).
// `#[link_name = "symbol"]` (FFI symbol mapping). The parser is permissive:
// it records the attribute count and whether the argument was a single string
// literal even when malformed, so the formatter and LSP can still process the
// file; Sema validates placement, uniqueness, the literal argument and
// non-emptiness.
struct LinkNameAttr {
    int count = 0;             // number of #[link_name] attributes on the item
    bool hasValue = false;     // an `= ...` argument was present
    bool stringValue = false;  // the argument was a single string literal
    std::string value;         // the first string literal argument
    SourceLoc loc;             // location of the first attribute
};

struct HookAttrs {
    bool panicHandler = false;
    bool globalAllocator = false;
    SourceLoc loc;
    LinkNameAttr linkName;  // misplaced `#[link_name]` (Sema rejects)
};

struct Param {
    std::string name;
    TypeExprPtr type;
    SourceLoc loc;
    bool is_self = false;
};

struct LambdaParam {
    std::string name;
    TypeExprPtr type;
    SourceLoc loc;
};

// ---------------------------------------------------------------------------
// Patterns
// ---------------------------------------------------------------------------

struct Pattern {
    enum class Kind {
        Wildcard,
        Binding,
        IntLit,
        BoolLit,
        StringLit,
        EnumVariant,
        Or,
        IntRange,
        Struct,
        Array,
    };
    Kind kind = Kind::Wildcard;
    SourceLoc loc;

    std::string name;   // Binding name or literal text
    int64_t int_value = 0;
    bool bool_value = false;
    std::string str_value;

    // Integer range pattern (`lo..hi`, `lo..=hi`, `..hi`, `..=hi`, `lo..`).
    // Bounds are signed Int literals; a missing bound means that side of the
    // Int domain is open. `range_inclusive` applies to the upper bound.
    // `range_lo_is_int` / `range_hi_is_int` are false when the parser saw a
    // non-integer bound (identifier, string, bool, float); Sema rejects those
    // with "range pattern bounds must be integer literals" so the source still
    // parses for the formatter and LSP.
    bool range_has_lo = true;
    bool range_has_hi = true;
    bool range_inclusive = false;
    bool range_lo_is_int = true;
    bool range_hi_is_int = true;
    int64_t range_lo = 0;
    int64_t range_hi = 0;

    // Enum variant pattern: path is "Enum::Variant" (or "Variant").
    std::string path;
    // Enum variant arguments, or alternatives for an `Or` pattern
    // (`pattern | pattern`). Or-pattern arguments are never bindings.
    // For a `Struct` pattern this holds the field patterns in declaration
    // order once Sema has resolved them (omitted fields are wildcards).
    std::vector<PatternPtr> args;
    bool has_parens = false;

    // Struct pattern (`Point { x, y: pattern, .. }`), source form. Sema checks
    // the names (unknown/duplicate/missing) and fills `args` above.
    std::vector<std::pair<std::string, PatternPtr>> struct_fields;
    bool has_rest = false;

    // Array pattern (`[p1, p2, ..rest]`): `args` holds the element patterns
    // (prefix followed by suffix, excluding the rest element). `has_rest` is
    // also used here: the optional `..` may appear at any position;
    // `rest_pos` is the number of element patterns before it (so prefix =
    // rest_pos, suffix = args.size() - rest_pos). `rest_has_binding` is true
    // for `..name` (rest_name holds the name; "_" means ignore) and false for
    // a bare `..`. For non-rest array patterns rest_pos stays -1.
    int rest_pos = -1;
    bool rest_has_binding = false;
    std::string rest_name;
    // Set when the parser saw more than one `..` in an array pattern; Sema
    // reports the diagnostic so the source still parses (formatter/LSP).
    bool rest_duplicate = false;

    // Filled by semantic analysis.
    EnumDecl* enum_def = nullptr;
    int variant_index = -1;
    std::vector<TypePtr> binding_types;
    TypePtr type;
};

// ---------------------------------------------------------------------------
// Expressions
// ---------------------------------------------------------------------------

enum class RefKind {
    None,
    Local,
    Const,
    ConstParam,
    Function,
    BuiltinFunc,
    BuiltinConst,
    EnumCtor,
    StaticMethod,
};

enum class MethodKind {
    None,
    Inherent,
    Trait,
    Builtin,
    FieldFunction,
};

struct MatchArm {
    PatternPtr pattern;
    // Optional guard (`pattern if guard => body`), evaluated only after the
    // pattern matches. Must have type Bool (or Never).
    ExprPtr guard;
    ExprPtr body;
    SourceLoc loc;
    // True for the implicit wildcard arm that `if let` / `while let` lower to
    // (the `_ => else` / `_ => break` arm). Sema skips unreachable-arm
    // diagnostics for it: an irrefutable user pattern legitimately shadows it.
    bool synthetic = false;
};

struct Expr {
    enum class Kind {
        IntLit,
        FloatLit,
        BoolLit,
        StringLit,
        Ident,
        Unary,
        Binary,
        Cast,
        Assign,
        Call,
        MethodCall,
        Field,
        Index,
        ArrayLit,
        MapLit,
        SetLit,
        Block,
        If,
        Lambda,
        Match,
        Range,
        Try,
        StructInit,
    };

    Kind kind = Kind::IntLit;
    SourceLoc loc;

    // Parser desugaring origin for Match nodes: `if let` lowers to
    // `match scrutinee { pat => then, _ => else }` and `while let` lowers to
    // `loop { match scrutinee { pat => body, _ => break } }`. Sema uses this
    // only to mirror `if`/`while` typing and diagnostics; codegen ignores it.
    enum class MatchSugar { None, IfLet, IfLetNoElse, WhileLet };
    MatchSugar match_sugar = MatchSugar::None;

    int64_t int_value = 0;
    double float_value = 0.0;
    bool bool_value = false;
    std::string str_value;

    std::string op;  // operator, field name, method name, ident path, type name

    ExprPtr a;
    ExprPtr b;
    ExprPtr c;  // else branch for If

    // `unsafe { ... }` block expression: the block is evaluated in unsafe
    // context (raw pointer dereference, pointer arithmetic, volatile access).
    bool is_unsafe = false;
    // `expr as Type` cast target (only integer <-> raw pointer and pointer
    // <-> pointer casts are allowed; see semantics in docs/SPEC.md).
    TypeExprPtr cast_type;
    // Explicit type arguments from turbofish syntax (`size_of::<T>()`); only
    // valid on the layout builtins size_of/align_of/offset_of.
    std::vector<TypeExprPtr> call_type_args;

    std::vector<ExprPtr> args;
    std::vector<std::pair<ExprPtr, ExprPtr>> pairs;  // map literal
    std::vector<std::pair<std::string, ExprPtr>> fields;  // struct literal
    std::vector<MatchArm> arms;
    std::vector<LambdaParam> lambda_params;

    BlockPtr block;       // block expression / if-then / lambda block body
    ExprPtr lambda_body;  // lambda expression body (when block == nullptr)
    bool lambda_is_block = false;
    TypeExprPtr lambda_ret;
    bool inclusive = false;  // range

    // Filled by semantic analysis.
    TypePtr type;
    std::vector<TypePtr> lambda_param_types;
    TypePtr lambda_ret_type;
    std::vector<std::string> lambda_captures;

    RefKind ref_kind = RefKind::None;
    std::string ref_name;
    int ref_impl = -1;
    int ref_variant = -1;
    std::vector<TypePtr> ref_type_args;
    std::vector<ConstVal> ref_const_args;

    MethodKind method_kind = MethodKind::None;
    int method_impl = -1;
    std::string method_trait;
    // Resolved generic arguments of the trait that supplies a statically
    // dispatched trait method (`T: Convert<Int>` => [Int]).
    std::vector<TypePtr> method_trait_args;
    std::string method_builtin;
    std::vector<TypePtr> method_type_args;
    std::vector<ConstVal> method_const_args;
    int const_param_owner = -1;
    int const_param_index = -1;
    bool method_mutating = false;
    // Set by Sema when this expression is coerced from a concrete type (or a
    // type parameter) to a `dyn Trait` trait object. The expression's `type`
    // is the target `dyn Trait`; codegen evaluates the operand as
    // `coerce_from` and then builds the trait-object cell.
    TypePtr coerce_from;
};

// ---------------------------------------------------------------------------
// Statements and blocks
// ---------------------------------------------------------------------------

struct Stmt {
    enum class Kind {
        Let,
        Var,
        Expr,
        Assign,
        Return,
        Break,
        Continue,
        While,
        For,
        Loop,
        Block,
    };

    Kind kind = Kind::Expr;
    SourceLoc loc;

    std::string name;
    TypeExprPtr type_ann;
    ExprPtr expr;     // initializer, return value, condition, expression
    ExprPtr target;   // assignment target
    ExprPtr value;    // assignment value
    std::string op;   // assignment operator
    BlockPtr block;   // loop / while / for / block body
    std::string iter_name;
    ExprPtr iter_expr;

    // Filled by semantic analysis.
    TypePtr resolved_type;
    TypePtr iter_type;  // element type for For
};
using StmtPtr = std::shared_ptr<Stmt>;

struct Block {
    SourceLoc loc;
    std::vector<StmtPtr> stmts;
    ExprPtr tail;
    TypePtr type;
};

// ---------------------------------------------------------------------------
// Declarations
// ---------------------------------------------------------------------------

struct FnDecl {
    std::string name;
    SourceLoc loc;
    std::vector<TypeParamDecl> type_params;
    std::vector<ConstParamDecl> const_params;
    std::vector<Param> params;
    TypeExprPtr ret_type;  // nullptr means Unit
    BlockPtr body;         // nullptr for trait method signatures
    bool is_unsafe = false;
    // `async fn` (parser flag; Sema lowers free async functions to regular
    // functions returning Task<T> and keeps is_async for tooling).
    bool is_async = false;
    // Original declared return type of an async function (before lowering).
    TypeExprPtr async_ret_type;
    // System hook attributes (SPEC §14.7):
    //   `#[panic_handler]`      -> must be `fn(String) -> Never`
    //   `#[global_allocator]`   -> allocator factory `fn() -> T`, T: Allocator
    // `attrLoc` is the location of the attribute (for diagnostics).
    bool attrPanicHandler = false;
    bool attrGlobalAllocator = false;
    SourceLoc attrLoc;
    // `#[link_name = "symbol"]` mapping for extern declarations (validated by
    // Sema; see LinkNameAttr).
    LinkNameAttr linkName;

    // True when this extern declaration has a valid `#[link_name = "..."]`
    // mapping to a non-empty C symbol.
    bool hasLinkName() const {
        return linkName.count == 1 && linkName.stringValue && !linkName.value.empty();
    }
    // C symbol imported for an extern declaration: the `#[link_name]` mapping
    // when present, otherwise the H function name. Prototype/ABI metadata
    // lookups and the dynamic ELF import use this symbol.
    std::string ffiSymbol() const { return hasLinkName() ? linkName.value : name; }
    // The mapped symbol for diagnostics (empty when there is no mapping).
    std::string linkNameForDisplay() const { return hasLinkName() ? linkName.value : std::string(); }

    // Filled by semantic analysis.
    int owner_id = -1;
    int type_param_count = 0;
    std::vector<TypePtr> resolved_params;
    TypePtr resolved_ret;
    std::vector<TypePtr> resolved_type_params;
    bool is_method = false;
    bool is_self_method = false;
    bool is_extern = false;
    std::string extern_abi;
    // True for the per-impl clone of a trait default method. Trait type
    // parameter names in the cloned signature refer to the trait's own
    // parameters (mapped to the impl's trait arguments during resolution),
    // even when the impl declares a type parameter with the same name.
    bool is_default_clone = false;
};

struct StructField {
    std::string name;
    TypeExprPtr type;
    SourceLoc loc;
};

struct StructDecl {
    std::string name;
    SourceLoc loc;
    std::vector<TypeParamDecl> type_params;
    std::vector<ConstParamDecl> const_params;
    std::vector<StructField> fields;
    // `#[repr(C)]`, `#[repr(packed)]`, `#[repr(align(N))]` attributes.
    bool reprC = false;
    bool reprPacked = false;
    int reprAlign = 0;
    HookAttrs hooks;  // misplaced system-hook attributes (Sema rejects)

    int owner_id = -1;
    int type_param_count = 0;
    std::vector<TypePtr> resolved_field_types;
};

struct EnumVariant {
    std::string name;
    SourceLoc loc;
    std::vector<TypeExprPtr> field_types;
    std::vector<TypePtr> resolved_types;
};

struct EnumDecl {
    std::string name;
    SourceLoc loc;
    std::vector<TypeParamDecl> type_params;
    std::vector<ConstParamDecl> const_params;
    std::vector<EnumVariant> variants;
    bool builtin = false;
    // Parsed `#[repr(...)]` hints; rejected for enums by Sema (clear
    // "only supported on structs" diagnostic).
    bool reprC = false;
    bool reprPacked = false;
    int reprAlign = 0;
    HookAttrs hooks;  // misplaced system-hook attributes (Sema rejects)

    int owner_id = -1;
    int type_param_count = 0;
};

// `type Item;` / `type Item: Show + Debug;` inside a trait declaration.
struct AssocTypeDecl {
    std::string name;
    std::vector<TraitBoundDecl> bounds;
    // `type Item = Int;` default type in a trait declaration (optional).
    TypeExprPtr default_type;
    SourceLoc loc;  // name token location
    std::vector<TraitRef> resolved_bounds;
};

// `type Item = Int;` inside a trait impl.
struct AssocTypeBinding {
    std::string name;
    TypeExprPtr type;
    SourceLoc loc;  // name token location
};

struct TraitDecl {
    std::string name;
    SourceLoc loc;
    // Generic trait parameters: `trait Convert<T> { ... }`. The abstract
    // `Self` type is always index 0 of `owner_id`; trait type parameters are
    // indices 1..N. `resolved_type_params` is filled by Sema.
    std::vector<TypeParamDecl> type_params;
    std::vector<ConstParamDecl> const_params;
    std::vector<TypePtr> resolved_type_params;
    // `trait Sub: Super + Other { ... }` (static supertraits; resolved by
    // Sema after all traits are registered).
    std::vector<TraitBoundDecl> supertraits;
    std::vector<TraitRef> resolved_supertraits;
    std::vector<AssocTypeDecl> assoc_types;
    std::vector<FnDeclPtr> methods;
    HookAttrs hooks;  // misplaced system-hook attributes (Sema rejects)

    int owner_id = -1;
};

// One dynamic-dispatch slot: the trait that declares the method (which may be
// a supertrait) and the method declaration itself.
struct DynTraitMethod {
    TraitDecl* trait = nullptr;
    FnDecl* decl = nullptr;
};

inline void flattenTraitMethodsInto(TraitDecl* tr, std::vector<DynTraitMethod>& out,
                                    std::vector<TraitDecl*>& seen) {
    if (!tr) return;
    for (TraitDecl* s : seen) {
        if (s == tr) return;
    }
    seen.push_back(tr);
    // Own methods first, then supertraits (depth-first). This preserves the
    // existing vtable slots for a trait while making inherited methods
    // dispatchable on `dyn Sub`.
    for (auto& m : tr->methods) out.push_back(DynTraitMethod{tr, m.get()});
    for (const TraitRef& sup : tr->resolved_supertraits) {
        flattenTraitMethodsInto(sup.trait, out, seen);
    }
}

inline std::vector<DynTraitMethod> flattenTraitMethods(TraitDecl* tr) {
    std::vector<DynTraitMethod> out;
    std::vector<TraitDecl*> seen;
    flattenTraitMethodsInto(tr, out, seen);
    return out;
}

inline void collectTraitAncestorsInto(TraitDecl* tr, std::vector<TraitDecl*>& out,
                                      std::vector<TraitDecl*>& seen) {
    if (!tr) return;
    for (const TraitRef& ref : tr->resolved_supertraits) {
        TraitDecl* sup = ref.trait;
        if (!sup) continue;
        bool already = false;
        for (TraitDecl* s : seen) {
            if (s == sup) { already = true; break; }
        }
        if (already) continue;
        seen.push_back(sup);
        out.push_back(sup);
        collectTraitAncestorsInto(sup, out, seen);
    }
}

inline std::vector<TraitDecl*> traitAncestors(TraitDecl* tr) {
    std::vector<TraitDecl*> out;
    std::vector<TraitDecl*> seen;
    if (tr) seen.push_back(tr);
    collectTraitAncestorsInto(tr, out, seen);
    return out;
}

inline bool traitIsAncestor(TraitDecl* sub, TraitDecl* anc) {
    if (!sub || !anc) return false;
    for (TraitDecl* t : traitAncestors(sub)) {
        if (t == anc) return true;
    }
    return false;
}

struct ImplDecl {
    SourceLoc loc;
    std::vector<TypeParamDecl> type_params;
    std::vector<ConstParamDecl> const_params;
    TypeExprPtr target;
    std::string trait_name;  // empty for inherent impl
    // `impl Convert<Int> for Foo`: generic trait arguments (empty for an
    // inherent impl or a non-generic trait).
    std::vector<TypeExprPtr> trait_args;
    std::vector<AssocTypeBinding> assoc_types;
    std::vector<FnDeclPtr> methods;
    HookAttrs hooks;  // misplaced system-hook attributes (Sema rejects)
};

struct ConstDecl {
    std::string name;
    SourceLoc loc;
    TypeExprPtr type_ann;
    ExprPtr value;
    TypePtr resolved_type;
    HookAttrs hooks;  // misplaced system-hook attributes (Sema rejects)
};

struct TypeAliasDecl {
    std::string name;
    SourceLoc loc;
    TypeExprPtr target;
    TypePtr resolved_type;
    HookAttrs hooks;  // misplaced system-hook attributes (Sema rejects)
};

struct ImportDecl {
    std::string path;
    SourceLoc loc;
    HookAttrs hooks;  // misplaced system-hook attributes (Sema rejects)
};

struct TestDecl {
    std::string name;
    SourceLoc loc;
    BlockPtr body;
    int index = -1;
    HookAttrs hooks;  // misplaced system-hook attributes (Sema rejects)
};

struct Program {
    std::vector<StructDeclPtr> structs;
    std::vector<EnumDeclPtr> enums;
    std::vector<TraitDeclPtr> traits;
    std::vector<FnDeclPtr> functions;
    std::vector<ImplDeclPtr> impls;
    std::vector<ConstDeclPtr> consts;
    std::vector<TypeAliasDeclPtr> aliases;
    std::vector<ImportDeclPtr> imports;
    std::vector<TestDeclPtr> tests;
    std::vector<std::string> files;
};
