#pragma once

#include "ast.hpp"

struct VarInfo {
    TypePtr type;
    bool mutable_ = false;
    int lambda_depth = 0;
    SourceLoc loc;
};

struct MethodInfo {
    FnDecl* decl = nullptr;
    std::string name;
    bool has_self = false;
    std::vector<Param> params;       // includes self first when has_self
    std::vector<TypePtr> param_types;
    TypePtr self_type;
    TypePtr ret_type;
    bool is_trait_method = false;
    TraitDecl* trait = nullptr;
    std::vector<TypePtr> method_type_params;
};

struct ImplInfo {
    ImplDecl* decl = nullptr;
    int index = -1;
    StructDecl* sdef = nullptr;
    EnumDecl* edef = nullptr;
    TypePtr target;
    bool is_trait = false;
    TraitDecl* trait = nullptr;
    // Resolved generic trait arguments from `impl Convert<Int> for Foo`
    // (empty for non-generic traits and inherent impls). May reference this
    // impl's type parameters.
    std::vector<TypePtr> trait_args;
    int owner_id = -1;
    int type_param_count = 0;
    int const_param_count = 0;
    std::vector<TypePtr> type_params;
    std::vector<MethodInfo> methods;
    std::unordered_map<std::string, size_t> method_index;
    // Associated type bindings of a trait impl (`type Item = Int;`): resolved
    // binding types keyed by associated type name, plus the source order/loc
    // for deterministic diagnostics.
    std::unordered_map<std::string, TypePtr> assoc_bindings;
    std::unordered_map<std::string, SourceLoc> assoc_binding_locs;
    std::vector<std::string> assoc_binding_order;
};

struct SemaResult {
    Program* program = nullptr;
    std::vector<EnumDeclPtr> owned_enums;
    std::vector<StructDeclPtr> owned_structs;
    EnumDecl* option_def = nullptr;
    EnumDecl* result_def = nullptr;
    // Built-in generic structs produced by iterator adapters:
    //   IterPair<A, B> { first: A, second: B }   (zip)
    //   Indexed<T> { index: Int, value: T }      (enumerate)
    StructDecl* iter_pair_def = nullptr;
    StructDecl* indexed_def = nullptr;
    // Built-in `ProcessOutput` struct returned by `capture_process`:
    //   ProcessOutput { exit_code: Int, stdout: String, stderr: String,
    //                   timed_out: Bool }
    // (fields in this exact declaration order; see registerBuiltinEnums).
    StructDecl* process_output_def = nullptr;

    std::unordered_map<std::string, FnDecl*> functions;
    std::unordered_map<std::string, StructDecl*> structs;
    std::unordered_map<std::string, EnumDecl*> enums;
    std::unordered_map<std::string, TraitDecl*> traits;
    std::unordered_map<std::string, ConstDecl*> consts;
    std::unordered_map<std::string, TypePtr> aliases;

    std::vector<std::unique_ptr<ImplInfo>> impls;
    std::unordered_map<StructDecl*, std::vector<ImplInfo*>> struct_impls;
    std::unordered_map<EnumDecl*, std::vector<ImplInfo*>> enum_impls;
    std::vector<ImplInfo*> trait_impls;

    std::vector<FnDecl*> top_functions;
    std::vector<ConstDecl*> const_order;
    std::vector<TestDecl*> tests;

    // System hooks (SPEC §14.7). Filled by validateSystemHooks() once all
    // signatures and trait impls are final; the native backend emits these
    // functions even though no H code calls them.
    //   panic_handler            `#[panic_handler] fn(String) -> Never`
    //   global_allocator_factory `#[global_allocator] fn() -> T` (T: Allocator)
    //   global_allocator_impl    the `impl Allocator for T` used by the factory
    FnDecl* panic_handler = nullptr;
    FnDecl* global_allocator_factory = nullptr;
    ImplInfo* global_allocator_impl = nullptr;
    // Owns the builtin `Allocator` trait declaration (registered in
    // res_.traits so `impl Allocator for T` resolves like any trait impl).
    TraitDeclPtr allocator_trait;
};

// Deferred trait-bound check for generic struct/enum instantiations. Type
// resolution happens before impls are registered, so checks run once every
// impl is known (finalizeTypesAndImpls).
struct DeferredTypeBoundCheck {
    const std::vector<TypeParamDecl>* params = nullptr;
    std::vector<TypePtr> args;
    SourceLoc loc;
};

// Memory ordering values (`Ordering::Relaxed` = 0, Acquire = 1, Release = 2,
// AcqRel = 3, SeqCst = 4). The numeric encoding is what the native codegen
// tests at runtime: bit 0 = acquire, bit 1 = release, value 4 = SeqCst.
inline constexpr int kOrderingRelaxed = 0;
inline constexpr int kOrderingAcquire = 1;
inline constexpr int kOrderingRelease = 2;
inline constexpr int kOrderingAcqRel = 3;
inline constexpr int kOrderingSeqCst = 4;

// If `e` is an `Ordering::...` constant expression (already checked by sema),
// returns true and stores 0..4 in *out. Dynamic expressions return false.
bool orderingConstantValue(const ExprPtr& e, int* out);
// "Relaxed" / "Acquire" / "Release" / "AcqRel" / "SeqCst" (or "?").
const char* orderingValueName(int value);

class Sema {
public:
    explicit Sema(Program& program);
    SemaResult run();

private:
    Program& prog_;
    SemaResult res_;
    int next_owner_id_ = 1;
    int next_var_id_ = 1;
    int sema_depth_ = 0;
    static constexpr int kMaxSemaDepth = 512;

    struct DepthGuard {
        Sema& s;
        DepthGuard(Sema& sema, const SourceLoc& loc) : s(sema) {
            if (++s.sema_depth_ > kMaxSemaDepth) {
                s.fail(loc, "code is nested too deeply (limit 512)");
            }
        }
        ~DepthGuard() { --s.sema_depth_; }
        DepthGuard(const DepthGuard&) = delete;
        DepthGuard& operator=(const DepthGuard&) = delete;
    };

    // Semantic state
    std::unordered_map<std::string, TypeAliasDecl*> alias_decls_;
    std::unordered_map<std::string, int> alias_state_;
    std::unordered_map<ConstDecl*, int> const_state_;
    std::vector<std::unordered_map<std::string, VarInfo>> scopes_;
    std::unordered_map<std::string, TypePtr> current_type_params_;
    std::unordered_map<std::string, ConstVal> current_const_params_;
    TypePtr current_ret_;
    int current_lambda_depth_ = 0;
    int loop_depth_ = 0;
    // > 0 while checking the body of an `unsafe fn` or an `unsafe { ... }`
    // block. Raw pointer dereference / pointer arithmetic / volatile accesses
    // and calls to unsafe functions are only allowed in unsafe context.
    int unsafe_depth_ = 0;
    bool allow_return_ = false;
    std::vector<std::unordered_set<std::string>*> active_lambda_captures_;
    std::vector<std::string> protected_iter_roots_;
    TypePtr iterPairType(const TypePtr& a, const TypePtr& b) const;
    TypePtr indexedType(const TypePtr& t) const;
    // `dyn Trait` uses seen before the trait's methods were resolved (struct/
    // enum fields, aliases); object-safety is validated once registerTraits
    // has resolved every trait signature.
    std::vector<std::pair<TraitDecl*, SourceLoc>> pendingDynChecks_;
    bool traitsResolved_ = false;
    // Set after registerImpls + finalizeTypesAndImpls: all concrete associated
    // type projections in stored signatures have been normalized, so type
    // expressions resolved from now on (bodies, local annotations) can be
    // normalized and diagnosed immediately.
    bool typesFinalized_ = false;
    // Cycle-detection stack for projection normalization (impl#assoc keys).
    std::vector<std::string> normalizeStack_;
    // Trait whose impl/default body is currently being resolved/checked; used
    // to bind unqualified `Self::Assoc` projections to that trait even when
    // the concrete impl target implements several traits declaring the same
    // associated type name.
    TraitDecl* current_trait_ctx_ = nullptr;
    // Generic trait arguments of the impl currently being resolved
    // (`impl Convert<Int> for Foo` => [Int]); used to bind `Self::Assoc`
    // projections in generic trait impls.
    std::vector<TypePtr> current_trait_args_;

    // Builtins
    std::unordered_set<std::string> builtin_funcs_;
    void initBuiltins();
    void registerBuiltinEnums();
    // `async fn` support: inject the Task prelude and lower async free
    // functions to regular functions returning Task<T>.
    void injectTaskPrelude();
    void lowerAsyncFunctions();

    // Utilities
    [[noreturn]] void fail(const SourceLoc& loc, const std::string& msg) const;
    void requireUnsafe(const SourceLoc& loc, const std::string& what) const;
    int freshOwnerId() { return next_owner_id_++; }
    TypePtr freshTypeVar() { return makeTypeVarType(next_var_id_++); }

    // Type resolution
    // Resolve a return type: accepts `impl Trait` (single bound) by lowering it
    // to a `dyn Trait` object with the `impl_trait` marker for display.
    TypePtr resolveReturnTypeExpr(const TypeExprPtr& te,
                                  const std::unordered_map<std::string, TypePtr>& tparams,
                                  const SourceLoc& loc);
    TypePtr resolveTypeExpr(const TypeExprPtr& te,
                            const std::unordered_map<std::string, TypePtr>& tparams,
                            bool allow_never = false);
    TypePtr resolveAlias(const std::string& name, const SourceLoc& loc);
    ConstVal resolveConstArgExpr(const TypeExprPtr& te, const std::string& paramName,
                                 const SourceLoc& loc);
    bool tryEvalIntConstExpr(const ExprPtr& e, long long& out,
                             std::unordered_set<std::string>& visiting);
    bool tryEvalNamedConst(const std::string& name, long long& out,
                           std::unordered_set<std::string>& visiting);
    void validateConstParams(const std::vector<ConstParamDecl>& cps,
                             const std::vector<TypeParamDecl>& tps, int owner_id,
                             const std::string& context);
    TypePtr resolveTypeName(const std::string& name, const SourceLoc& loc,
                            const std::unordered_map<std::string, TypePtr>& tparams,
                            bool allow_never);
    void checkTypeArity(const std::string& name, size_t got, size_t want,
                        const SourceLoc& loc) const;
    bool isHashableType(const TypePtr& t);
    // True when `t` can be a `Set<T>` element: values that support structural
    // equality and deep cloning (scalars, String, Json, pointers, dyn Trait,
    // and aggregates built from such values). Function/Iterator/Channel/
    // synchronization/atomic handles and Never/Range are rejected.
    bool isSetElementType(const TypePtr& t);
    bool isPrintableType(const TypePtr& t);
    bool isEqualityComparable(const TypePtr& t);
    bool isOrderable(const TypePtr& t);

    // Type relations
    bool unify(const TypePtr& a, const TypePtr& b);
    void requireAssignable(const TypePtr& expected, const TypePtr& actual,
                           const SourceLoc& loc, const std::string& what);
    TypePtr joinTypes(const TypePtr& a, const TypePtr& b, const SourceLoc& loc);
    void requireResolved(const TypePtr& t, const SourceLoc& loc,
                         const std::string& context);
    TypePtr substituteTypeWithMap(const TypePtr& t,
                                  const std::unordered_map<long long, TypePtr>& subst) const;
    bool matchTypePattern(const TypePtr& pattern, const TypePtr& concrete,
                          std::unordered_map<long long, TypePtr>& binds,
                          std::unordered_map<long long, ConstVal>* constBinds = nullptr);

    // Generic trait references (`Trait`, `Trait<Int>`).
    // Resolve a bound declaration (name + syntax type arguments) in `tparams`,
    // validate the trait exists and the argument count matches the trait's
    // declared generic parameters. `unknownContext` is appended to the
    // "unknown trait 'X'" diagnostic (e.g. "in bound of type parameter 'T'").
    TraitRef resolveTraitRef(const std::string& name,
                             const std::vector<TypeExprPtr>& argExprs,
                             const std::unordered_map<std::string, TypePtr>& tparams,
                             const SourceLoc& loc,
                             const std::string& unknownContext = "");
    std::vector<TraitRef> resolveTraitBounds(
        const std::vector<TraitBoundDecl>& bounds,
        const std::unordered_map<std::string, TypePtr>& tparams,
        const std::string& unknownContext = "");
    // Substitute a trait's own parameters (Self at index 0 and generic
    // parameters at 1..N) inside a trait reference.
    TraitRef substituteTraitRef(const TraitRef& ref, TraitDecl* owner,
                                const std::vector<TypePtr>& args,
                                const TypePtr& selfType);
    std::vector<TraitRef> substituteTraitRefs(const std::vector<TraitRef>& refs,
                                              TraitDecl* owner,
                                              const std::vector<TypePtr>& args,
                                              const TypePtr& selfType);
    // True when the concrete type argument `arg` satisfies the declared
    // bounds of `trait`'s generic parameter `index` (0-based over type_params).
    void checkTraitArgBounds(TraitDecl* trait, const std::vector<TypePtr>& args,
                             const SourceLoc& loc, const std::string& what);
    // Rewrite the generic arguments of a resolved trait reference with a
    // type-parameter substitution map.
    TraitRef substTraitRefArgs(const TraitRef& ref,
                               const std::unordered_map<long long, TypePtr>& subst);
    // True when `concrete` implements the given trait instantiation.
    bool typeImplementsTrait(const TypePtr& concrete, const TraitRef& ref);
    bool typeImplementsTrait(const TypePtr& concrete, TraitDecl* trait);
    // True when two trait argument lists are equal (normalized structural
    // equality, no inference). Used for bound de-duplication and impl lookup.
    bool traitArgsEqual(const std::vector<TypePtr>& a, const std::vector<TypePtr>& b);

    // Associated types
    AssocTypeDecl* findAssocType(TraitDecl* trait, const std::string& name,
                                 int* indexOut = nullptr) const;
    TypePtr resolveProjectionType(const TypeExprPtr& te,
                                  const std::unordered_map<std::string, TypePtr>& tparams);
    TypePtr normalizeType(const TypePtr& t, bool diagnose,
                          const SourceLoc& fallbackLoc = {}, int depth = 0);
    TypePtr normalizeProjection(const TypePtr& t, bool diagnose, int depth);
    void finalizeTypesAndImpls();
    void checkImplTraitMethodSignatures(ImplInfo* info);

    // Registration passes
    void registerBuiltinTraits();
    void preregisterTraitNames();
    void registerTypes();
    void registerAliases();
    void resolveTypeDefinitions();
    void validateSetElementTypes();
    void registerTraits();
    // Add a trait bound plus all of its (transitive) supertraits, avoiding
    // duplicates.
    void addTraitToBounds(std::vector<TraitRef>& bounds, const TraitRef& ref,
                          const TypePtr& selfType);
    void addTraitToTypeBounds(const TypePtr& type, const TraitRef& ref,
                              const TypePtr& selfType = nullptr);
    void deferTypeBoundCheck(const std::vector<TypeParamDecl>& params,
                             const std::vector<TypePtr>& args, const SourceLoc& loc);
    void checkTypeParamBoundsNow(const std::vector<TypeParamDecl>& params,
                                 const std::vector<TypePtr>& args, const SourceLoc& loc);
    void flushDeferredTypeBounds();
    std::vector<DeferredTypeBoundCheck> deferredTypeBoundChecks_;
    void registerFunctions();
    void registerConsts();
    void registerImpls();
    void validateSystemHooks();
    void checkRecursiveTypes();
    void checkAllConsts();
    void checkAllBodies();
    void checkAllTests();

    // Declarations
    void resolveStructFields(StructDecl* d);
    void resolveEnumFields(EnumDecl* d);
    void registerTrait(TraitDecl* t);
    void resolveFunctionSignature(FnDecl* fn, const std::string& what);
    void registerImpl(ImplDecl* d);
    void checkFunctionBody(FnDecl* fn, ImplInfo* impl, MethodInfo* method);
    void checkConst(ConstDecl* c);
    TypePtr instantiateFunction(FnDecl* fn, const std::vector<TypePtr>& args,
                                const SourceLoc& loc);
    void checkTraitBounds(const std::vector<TypePtr>& typeParams,
                          const std::vector<TypePtr>& typeArgs,
                          const SourceLoc& loc);
    void checkObjectSafety(TraitDecl* trait, const SourceLoc& loc);
    ImplInfo* findTraitImplForMethod(const TypePtr& receiver, const std::string& method,
                                     TraitDecl** outTrait, const SourceLoc& loc,
                                     const TypePtr& expected = nullptr);

    // Scopes
    void pushScope();
    void popScope();
    void declareVar(const std::string& name, const VarInfo& info, const SourceLoc& loc);
    VarInfo* lookupVar(const std::string& name);
    const VarInfo* lookupVar(const std::string& name) const;

    // Statements / expressions
    void checkBlock(const BlockPtr& b, const TypePtr& expected, bool pushScope);
    void checkStmt(const StmtPtr& s);
    TypePtr checkExpr(const ExprPtr& e, const TypePtr& expected = nullptr);
    void checkPattern(const PatternPtr& p, const TypePtr& scrutinee,
                      std::unordered_set<std::string>& bindingNames);
    TypePtr checkIf(const ExprPtr& e, const TypePtr& expected);
    TypePtr checkMatch(const ExprPtr& e, const TypePtr& expected);
    bool patternsCover(const std::vector<TypePtr>& types,
                       const std::vector<std::vector<PatternPtr>>& rows,
                       const SourceLoc& loc, int& budget) const;
    TypePtr checkLambda(const ExprPtr& e, const TypePtr& expected);
    TypePtr checkCall(const ExprPtr& e, const TypePtr& expected);
    TypePtr checkMethodCall(const ExprPtr& e, const TypePtr& expected);
    TypePtr checkBuiltinCall(const ExprPtr& e, const std::string& name, const TypePtr& expected);
    TypePtr checkBuiltinMethod(const ExprPtr& e, const TypePtr& receiverType,
                               const std::string& name, const TypePtr& expected);
    TypePtr checkStaticMethodCall(const ExprPtr& e, const std::string& typeName,
                                  const std::string& methodName, const TypePtr& expected,
                                  const std::vector<TypePtr>* prefixArgs = nullptr,
                                  const std::vector<ConstVal>* prefixConstArgs = nullptr);
    // `Set::new()` / `Set::new::<T>()`: empty set; T comes from the explicit
    // type argument or from the expected `Set<T>` type.
    TypePtr checkSetNewCall(const ExprPtr& e, const TypePtr& expected);
    TypePtr checkMapNewCall(const ExprPtr& e, const TypePtr& expected);
    TypePtr checkEnumConstructor(const ExprPtr& e, EnumDecl* edef, const std::string& variantName,
                                 bool isCall, const TypePtr& expected,
                                 const TypePtr& fixedEnumType = nullptr,
                                 const std::vector<TypePtr>* explicitArgs = nullptr);
    TypePtr checkIdent(const ExprPtr& e, const TypePtr& expected);
    TypePtr checkAssign(const ExprPtr& e, const TypePtr& expected);
    TypePtr checkBinary(const ExprPtr& e, const TypePtr& expected);
    TypePtr checkUnary(const ExprPtr& e, const TypePtr& expected);
    TypePtr checkTry(const ExprPtr& e, const TypePtr& expected);

    bool isMutablePlace(const ExprPtr& e, const SourceLoc& loc, const std::string& what);
    void checkAssignTarget(const ExprPtr& target, const SourceLoc& loc);
    bool isLValueKind(const ExprPtr& e) const;

    bool blockAlwaysExits(const BlockPtr& b) const;
    bool stmtAlwaysExits(const StmtPtr& s) const;
    bool loopHasBreakAtThisLevel(const BlockPtr& b) const;
    bool exprContainsBreakAtThisLevel(const ExprPtr& e) const;
    bool stmtContainsBreakAtThisLevel(const StmtPtr& s) const;

    std::string pathBasename(const std::string& path) const;
    TypePtr enumTypeFromDef(EnumDecl* edef, const std::vector<TypePtr>& args) const;
    bool isBuiltinEnum(const EnumDecl* edef, const char* name) const;
    TypePtr makeFreshEnumInstance(EnumDecl* edef, std::unordered_map<long long, TypePtr>& subst);
    void bindEnumFresh(EnumDecl* edef, std::unordered_map<long long, TypePtr>& subst,
                       std::vector<TypePtr>& argsOut);
    bool isOptionType(const TypePtr& t) const;
    bool isResultType(const TypePtr& t) const;
};

// Normalize concrete associated type projections in `t` using the trait impl
// table in `res`. Used by the native backend after substituting generic type
// arguments in monomorphized signatures. Symbolic projections on type
// parameters are left untouched (and later rejected as non-concrete).
TypePtr normalizeProjectionType(const TypePtr& t, const SemaResult& res);
