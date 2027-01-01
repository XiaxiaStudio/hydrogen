#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ast.hpp"
#include "arm64.hpp"
#include "native_ffi.hpp"
#include "sema.hpp"

// Thrown by the native backend when the program uses a feature it does not
// support yet. `auto` mode catches this and falls back to the C++ backend.
struct NativeUnsupported : std::runtime_error {
    SourceLoc loc;
    NativeUnsupported(const SourceLoc& l, const std::string& msg)
        : std::runtime_error(msg), loc(l) {}
};

// Compile a type-checked program to a Linux AArch64 ELF executable. Programs
// without extern "C" declarations use the static, self-contained ELF path
// (two PT_LOAD segments, syscall-only runtime, no libc). Programs with extern
// declarations additionally emit GOT/PLT entries and a dynamically linked ELF
// (PT_INTERP + PT_DYNAMIC + eager R_AARCH64_JUMP_SLOT relocations, resolved by
// the system dynamic linker) so libc/libm/C++ shared libraries can be called;
// see docs/FFI_DESIGN.md. The backend still never invokes a C/C++ compiler,
// assembler, or linker; it emits machine code and ELF images directly.
//
// Value representation (uniform 8-byte slots unless noted):
//   Int/Bool: raw 64-bit value
//   Float:    IEEE-754 double bit pattern (in D registers while evaluating;
//             stored as bits in slots / aggregates)
//   String:   pointer to immutable UTF-8 bytes; length at [ptr-8]
//   Array<T>: heap pointer: [0]=len, [8]=cap, [16..]=8-byte element slots
//             (Array<Bool> is bit-packed instead: [0]=len, [8]=cap in
//             elements, [16..]=64-bit words with element i at word i>>6 /
//             bit i&63; see native_runtime.cpp h_rt_barr_*)
//   Struct:   heap pointer: [i*8]=field i (all fields are 8-byte slots)
//   Enum:     heap pointer: [0]=variant index, [8+i*8]=payload slot i
//   Map:      heap pointer (runtime-owned layout, see native_rt_map.hpp)
//   Set:      heap pointer (runtime-owned layout, see native_rt_map.hpp)
//   Box<T>:   heap pointer to a single 8-byte payload slot (the normal value
//             representation of T); Box values are deep-cloned on every copy
//             (new cell + cloned payload), and Box::new/get/set are emitted
//             inline using h_rt_alloc and the normal clone/eq/str helpers.
//   Closure:  heap pointer: [0]=code pointer, [8+i*8]=captured slot i
//             called with arguments per the normal convention and x8 = env
//             pointer (closure pointer + 8) for the hidden environment.
//   Unit:     x0 = 0
//
// Calling convention (H-to-H calls: functions, methods, closures, lambdas):
//   the first 8 non-Float arguments are passed in x0..x7 and the first 8
//   Float arguments in d0..d7 (in declaration order per category); return
//   value in x0, or d0 for Float. Any argument beyond the 8th of its category
//   is passed on the caller's stack: the caller evaluates all arguments
//   left-to-right and stages every argument in a 16-byte slot, so argument i
//   of n sits at [caller SP + 16*(n-1-i)] (parameter index includes `self` for
//   methods). The callee saves x29/x30 with `stp x29, x30, [sp, #-16]!`,
//   sets x29 = sp, then reads excess arguments at
//   [x29 + 16 + 16*(n-1-i)] (i.e. [entry SP + 16*(n-1-i)]). The caller
//   releases the whole staging area after the call returns. Generated code
//   may clobber x0-x18 and x30 (saved via the standard frame) and uses SP
//   within its frame; x19-x28 are never touched by generated code, so they
//   stay preserved for callers/runtime helpers. Closure calls additionally
//   pass x8 = closure environment pointer. C `extern "C"` calls keep the C
//   ABI and its own (register-only) argument limit.
//
// Ownership / value semantics:
//   Heap aggregates (Array, Struct, Enum, Map) are copied on binding,
//   assignment, return, storage into aggregates, closure capture and builtin
//   collection insertion when the source expression denotes an existing
//   place (variable/field/index/const/call-free composite). Fresh values
//   (literals, constructors, calls, methods) are moved. Function parameters
//   and `self` are passed by reference but never mutated (H params are
//   immutable); every storage/return path clones borrowed aggregates.
class NativeCodegen {
public:
    NativeCodegen(Program& program, SemaResult& sema, NativeFfiOptions ffi = {});
    ~NativeCodegen();
    // `debug` enables DWARF debug information (.symtab/.debug_info/.debug_line)
    // for the static AArch64 ELF path; it never changes emitted instructions
    // or layout. Test mode and the dynamic FFI ELF path emit no debug info.
    std::vector<uint8_t> generate(bool testMode = false, bool debug = false);

private:
    struct VarLoc {
        int slot = -1;
        bool isEnv = false;
        int envIndex = -1;
        TypePtr type;
        bool mutableVar = false;
    };
    struct LoopCtx {
        std::string breakLabel;
        std::string continueLabel;
    };
    struct BindInfo {
        std::string name;
        int slot = -1;
        TypePtr type;
    };
    // Description of one concrete iterator state-machine node, used to emit
    // its specialized next/clone helper functions. See the iterator protocol
    // section in docs/SPEC.md and the comment above emitIterNext().
    struct IterSpec {
        enum class Kind { Array, Range, String, Map, Filter, FilterMap, Take, Skip, Zip, Enumerate, Chain };
        Kind kind = Kind::Array;
        TypePtr elem;    // yielded element type T
        TypePtr inner;   // array element / child element / zip left / map key
        TypePtr second;  // map result element / zip right / map value
    };
    struct Runtime;

    Program& prog_;
    SemaResult& sem_;
    a64::Asm asm_;
    std::unique_ptr<Runtime> rt_;

    // FFI (extern "C") state. `ffiMode_` is true iff the program declares at
    // least one extern function; only then is the dynamic ELF path used and
    // only then is h_rt_str_to_cstr emitted. `ffiImports_` is populated lazily
    // by emitExternCall for reachable extern calls (in GOT/PLT slot order).
    NativeFfiOptions ffi_;
    bool ffiMode_ = false;
    // True while generating a `-g` static-ELF build: enables source-line marks
    // and function ranges recorded in `asm_` (metadata only, no code changes).
    bool debugInfo_ = false;
    void markLoc(const SourceLoc& loc);
    // Record a completed function's symbol/range in the assembler's debug
    // metadata (no-op unless debugInfo_ is set).
    void recordDebugFunction(const std::string& name, const std::string& label, size_t start,
                             const SourceLoc& loc);
    std::vector<std::string> ffiNeeded_;
    std::vector<std::string> ffiRunpaths_;
    std::vector<FfiImport> ffiImports_;
    std::unordered_map<std::string, size_t> ffiImportIndex_;
    std::unordered_map<std::string, CAbiRet> ffiAbiOverrides_;
    // Parsed C header prototypes (name -> prototype), filled once in
    // generate() when FFI mode is active. Used for prototype validation and
    // ABI inference (precedence: explicit override > header > built-in table
    // > default from the H declaration).
    std::unordered_map<std::string, CFunctionProto> ffiProtos_;
    // Link plan (DT_NEEDED, DT_RUNPATH, located DSO symbol sources) used for
    // compile-time symbol validation.
    FfiLinkPlan ffiLinkPlan_;
    std::optional<CAbiRet> lookupEffectiveCAbi(const std::string& symbol) const;

    // Lazy emission bookkeeping.
    std::deque<std::function<void()>> work_;
    size_t scheduledWork_ = 0;
    void pushWork(std::function<void()> fn);
    void checkInstantiationType(const TypePtr& t, const SourceLoc& loc, const char* what);
    std::unordered_map<std::string, std::string> fnLabels_;
    std::unordered_map<std::string, std::string> methodLabels_;
    std::unordered_map<std::string, std::string> constLabels_;
    std::unordered_map<std::string, std::string> constGlobals_;
    std::unordered_map<std::string, std::string> helperLabels_;
    bool copyBlockHelperScheduled_ = false;
    // `dyn Trait` trait objects: shared runtime helpers (clone/eq/str) are
    // emitted once on first use; each coercion site builds a vtable for its
    // concrete payload type. Type ids make equality work across separately
    // built vtables of the same concrete type.
    bool dynHelpersScheduled_ = false;
    std::unordered_map<std::string, uint64_t> dynTypeIds_;
    uint64_t nextDynTypeId_ = 1;

    // Per-function / per-helper state.
    const FnDecl* fn_ = nullptr;
    TypePtr ret_;
    std::string retLabel_;
    bool isMain_ = false;
    int slots_ = 0;
    int envSlot_ = -1;
    std::vector<std::unordered_map<std::string, VarLoc>> scopes_;
    std::vector<LoopCtx> loops_;
    std::unordered_map<long long, TypePtr> subst_;
    std::unordered_map<long long, ConstVal> const_subst_;
    // True while evaluating a top-level assignment expression statement whose
    // Unit result is discarded (avoids a dead `movz x0, 0` per loop iteration).
    bool discardResult_ = false;
    bool silentBlock_ = false;
    const Block* silentRoot_ = nullptr;

    // Lightweight callee-saved register promotion for scalar locals.
    // The thread runtime identifies the current thread via TPIDR_EL0, so
    // X19-X28 are all available as general callee-saved registers here.
    bool promoteEnabled_ = false;
    int ptrPromoteBudget_ = 0;
    std::vector<int> regPool_;
    std::unordered_map<int, int> slotReg_;
    std::vector<std::pair<int, int>> savedRegs_;
    bool isScalarLocalType(const TypePtr& t) const;
    bool isPointerLocalType(const TypePtr& t) const;
    int countPointerLocals(const BlockPtr& b) const;
    int countScalarLocals(const BlockPtr& b) const;

    // Fast paths for promoted locals / simple operands.
    bool emitCondBranch(const ExprPtr& e, const std::string& label, bool jumpIfTrue);
    bool canFuseCond(const ExprPtr& e) const;
    bool emitFastIntCompare(const ExprPtr& e, const std::string& op);
    bool emitFastIntArith(const ExprPtr& e, const std::string& op);
    bool emitFastIntCompoundAssign(const VarLoc* v, const ExprPtr& rhs, const std::string& op);

    [[noreturn]] void unsupported(const SourceLoc& loc, const std::string& msg) const;

    // Test-mode helpers (`hydrogen test --backend=native`).
    void emitTestFunction(TestDecl* t, const std::string& label);
    void emitTestMain();
    void emitTestWriteStatic(int fd, const std::string& text);
    void emitLoopBody(const BlockPtr& b);

    // ------------------------------------------------------------------
    // Types and instantiation
    // ------------------------------------------------------------------
    TypePtr concrete(const TypePtr& t) const;
    bool isFloatT(const TypePtr& t) const;
    // True iff the (concrete) element type is Bool. Array<Bool> uses the
    // bit-packed representation (`h_rt_barr_*` helpers, 64-bit payload words
    // with one bit per element) instead of the default 8-byte element slots.
    bool isBoolElem(const TypePtr& elemType) const;
    bool needsClone(const TypePtr& t) const;
    // Payload capabilities recorded in trait-object vtables: a null eq/str
    // thunk means the payload is not equality-comparable / not printable.
    bool isDynComparable(const TypePtr& t, int depth = 0) const;
    bool isDynPrintable(const TypePtr& t) const;
    uint64_t dynTypeIdFor(const TypePtr& t);
    std::string mangleType(const TypePtr& tIn) const;
    std::vector<TypePtr> structFieldTypes(const TypePtr& structT) const;
    std::vector<TypePtr> variantPayloadTypes(const TypePtr& enumT, int variantIdx) const;
    int enumSlots(const TypePtr& enumT) const;
    void requireConcrete(const TypePtr& t, const SourceLoc& loc, const std::string& what) const;
    ImplInfo* resolveTraitImpl(const TypePtr& recvType, const std::string& traitName,
                               const std::string& methodName,
                               std::vector<TypePtr>& implArgs,
                               const std::vector<TypePtr>& traitArgs = {}) const;
    // Same trait-impl lookup without requiring a specific method (used when
    // building a trait object's vtable, including for method-less traits).
    ImplInfo* resolveTraitImplType(const TypePtr& recvType, const std::string& traitName,
                                   std::vector<TypePtr>& implArgs) const;

    std::string ensureFunction(FnDecl* fn, const std::vector<TypePtr>& typeArgs,
                               const std::vector<long long>& constArgs = {});
    std::string ensureMethod(ImplInfo* impl, int methodIdx, const std::vector<TypePtr>& typeArgs,
                             const std::vector<long long>& constArgs = {});
    std::string ensureConst(ConstDecl* c);
    std::string ensureCloneHelper(const TypePtr& t);
    std::string ensureIterHelper(const IterSpec& spec, bool clone);
    std::pair<std::string, std::string> ensureIterHelpers(const IterSpec& spec);
    std::string iterSpecKey(const IterSpec& spec) const;
    void emitIterNext(const IterSpec& spec, const std::string& label);
    void emitIterClone(const IterSpec& spec, const std::string& label);
    std::string ensureEqHelper(const TypePtr& t);
    std::string ensureStrHelper(const TypePtr& t);
    std::string ensureCmpHelper(const TypePtr& t);
    std::string ensureFmodHelper();
    std::string ensureFormatHelper();
    std::string ensureCopyBlockHelper();
    void ensureMain();
    void ensureDynHelpers();
    void emitDynHelpers();
    // Wrap the value of `from` currently in X0 (or D0 for Float) into a fresh
    // trait-object cell for `dynT`; from == dynT is a no-op pass-through.
    void emitDynBox(const TypePtr& from, const TypePtr& dynT);
    void emitDynMethodCall(const ExprPtr& e, const TypePtr& rt, const std::string& name);
    int emitBuildDynVtable(const TypePtr& from, TraitDecl* tr);
    std::string ensureDynMethodThunk(TraitDecl* owner, FnDecl* tm, const TypePtr& from);
    void emitDynMethodThunk(TraitDecl* owner, FnDecl* tm, const TypePtr& from,
                            const std::string& label);

    // ------------------------------------------------------------------
    // Frame, locals, and small machine-code utilities
    // ------------------------------------------------------------------
    std::string newLabel(const std::string& prefix = "L");
    int allocSlot();
    void pushScope();
    void popScope();
    void declareLocal(const std::string& name, int slot, const TypePtr& type,
                      bool allowPromote = true);
    void declareEnv(const std::string& name, int envIndex, const TypePtr& type);
    const VarLoc* lookupVar(const std::string& name) const;
    void stLocal(int reg, int slot);
    void ldLocal(int reg, int slot);
    void loadSlotBits(int slot, const TypePtr& t, int reg);
    void loadSlotToResult(int slot, const TypePtr& t);
    void storeResultToSlot(int slot, const TypePtr& t);
    void pushX(int reg);
    void popX(int reg);
    void loadStringPtr(int reg, const std::string& value);
    void panicString(const std::string& msg);
    void emitMul8(int dst, int src);
    // Element accesses are element-type aware: Bool arrays load/store one bit
    // at word idx>>6 / bit idx&63 in the inline words at arr+16 (canonical
    // 0/1 values); all other element types use 8-byte slots at data + idx*8.
    void emitLoadElem(int arrReg, int idxReg, int dstReg, const TypePtr& elemType);
    void emitStoreElem(int arrReg, int idxReg, int valReg, const TypePtr& elemType);
    // Bit-packed Bool array store of a compile-time constant (arrReg/idxReg preserved;
    // clobbers only X16-X18). Avoids the general canonicalisation and re-indexing.
    void emitStoreBoolConst(int arrReg, int idxReg, bool value);
    // Bool-array fast-path helpers: tryLoadLocalDirect loads a non-env local
    // into dstReg without going through X0; emitSimpleValueToReg returns a
    // register holding a simple operand (promoted local reg, literal, or
    // scratch after evaluation).
    bool tryLoadLocalDirect(const ExprPtr& e, int dstReg);
    int emitSimpleValueToReg(const ExprPtr& e, int scratchReg);
    // Array allocation / growth / fill dispatch on the element representation:
    //   emitArrayNew(elem):    x0 = capacity -> x0 = fresh array (h_rt_[b]arr_new)
    //   emitArrayPush(elem):   x0 = arr, x1 = value -> x0 = arr (h_rt_[b]arr_push)
    //   emitArrayFilled(elem): x0 = value, x1 = count -> x0 = arr (h_rt_[b]arr_filled)
    void emitArrayNew(const TypePtr& elemType);
    void emitArrayPush(const TypePtr& elemType);
    void emitArrayFilled(const TypePtr& elemType);
    // Converts an ordinary 8-byte-slot array into a bit-packed Bool array
    // (h_rt_barr_from_slots; used for Map<Bool, _>.keys()/values() results
    // produced by the runtime map helpers; non-zero slots become true).
    void emitBoolArrayFromSlots();
    void emitFrameAddr(int dstReg, int slot);
    void emitPlaceAddr(const ExprPtr& e);
    // Struct layout helpers (repr-aware): default structs keep 8-byte field
    // slots; repr(C)/repr(packed)/repr(align(N)) structs use computeStructLayout
    // offsets with 1-byte Bool fields and 8-byte cells for everything else.
    void emitLoadBitsAt(int baseReg, long long off, int widthBytes, int dstReg);
    void emitStoreBitsAt(int baseReg, long long off, int widthBytes, int srcReg);
    void emitLoadField(int baseReg, const TypePtr& structT, int idx, const TypePtr& fieldT,
                       int dstReg);
    void emitStoreField(int baseReg, const TypePtr& structT, int idx, const TypePtr& fieldT,
                        int srcReg);
    // Raw pointer dereference helpers: load/store the value of `pointee` at
    // the address in X0 / addrReg (1 byte for Bool, 8 bytes otherwise).
    void emitLoadPtrValue(const TypePtr& pointee);
    void emitStorePtrValue(int addrReg, const TypePtr& pointee, int valReg);
    void emitCloneValue(const TypePtr& t);
    void emitToStrBits(const TypePtr& t);
    void evalToStrBits(const ExprPtr& e);
    std::string strOfTypeLabel(const TypePtr& t);

    // ------------------------------------------------------------------
    // Helpers and functions emission
    // ------------------------------------------------------------------
    size_t helperPrologue();
    void helperEpilogue(size_t frameAt);
    void emitCopyBlockHelper();
    void emitCloneHelper(const TypePtr& t, const std::string& label);
    void emitEqHelper(const TypePtr& t, const std::string& label);
    void emitStrHelper(const TypePtr& t, const std::string& label);
    void emitCmpHelper(const TypePtr& t, const std::string& label);
    void emitFmodHelper(const std::string& label);
    void emitFormatHelper(const std::string& label);
    void emitDynamicFormat(const ExprPtr& e);
    void emitFunction(FnDecl* fn, const std::vector<TypePtr>& typeArgs,
                      const std::vector<long long>& constArgs, const std::string& label,
                      bool isMain);
    void emitMethod(ImplInfo* impl, int methodIdx, const std::vector<TypePtr>& typeArgs,
                    const std::vector<long long>& constArgs, const std::string& label);
    size_t emitPrologueAndParams(const std::vector<std::string>& paramNames,
                                 const std::vector<TypePtr>& paramTypes);
    void finishFunction(size_t frameAt, bool mainUnitZero, const TypePtr& ret);
    void emitLambdaBody(const ExprPtr& lambda, const std::vector<TypePtr>& paramTypes,
                        const TypePtr& ret, const std::vector<std::string>& captureNames,
                        const std::vector<TypePtr>& captureTypes, const std::string& label,
                        const std::unordered_map<long long, TypePtr>& subst,
                        const std::unordered_map<long long, ConstVal>& constSubst);
    void emitConstFn(ConstDecl* c, const std::string& label);
    void emitConstAccess(ConstDecl* c);

    // ------------------------------------------------------------------
    // Statements and expressions
    // ------------------------------------------------------------------
    bool isFreshExpr(const ExprPtr& e) const;
    bool isSimpleOperand(const ExprPtr& e) const;
    void evalOwned(const ExprPtr& e, const TypePtr& t);
    void evalExpr(const ExprPtr& e);
    void evalExprCore(const ExprPtr& e);
    void evalUnary(const ExprPtr& e);
    void evalBinary(const ExprPtr& e);
    void applyBinaryOp(const std::string& op, const TypePtr& operandType);
    void evalAssign(const ExprPtr& e);
    void evalIndex(const ExprPtr& e);
    void evalArrayLit(const ExprPtr& e);
    void evalMapLit(const ExprPtr& e);
    void evalSetLit(const ExprPtr& e);
    void evalIf(const ExprPtr& e);
    void evalBlock(const BlockPtr& b);
    void evalWhile(const StmtPtr& s);
    void emitWhileGeneric(const StmtPtr& s);
    bool tryEmitClosedFormWhile(const StmtPtr& s);
    void evalFor(const StmtPtr& s);
    void evalLoop(const StmtPtr& s);
    void evalLambda(const ExprPtr& e);
    void evalMatch(const ExprPtr& e);
    void evalTry(const ExprPtr& e);
    void evalStructInit(const ExprPtr& e);
    void emitEnumCtor(EnumDecl* edef, int vidx, const TypePtr& enumType,
                      const std::vector<ExprPtr>& args, const SourceLoc& loc);
    void emitPatternMatch(const PatternPtr& p, const TypePtr& valT, int valSlot,
                          const std::string& failLabel, std::vector<BindInfo>& bindings);
    void genStmt(const StmtPtr& s);
    void genBlock(const BlockPtr& b);
    void emitStringAt(const ExprPtr& base, const ExprPtr& idxExpr);

    // ------------------------------------------------------------------
    // Calls and builtins
    // ------------------------------------------------------------------
    void evalCall(const ExprPtr& e);
    void evalBuiltinCall(const std::string& name, const ExprPtr& e);
    void evalMethodCall(const ExprPtr& e);
    void evalClosureCall(const ExprPtr& callee, const std::vector<ExprPtr>& args,
                         const TypePtr& fnType);
    void emitArgSetup(const std::vector<TypePtr>& paramTypes, const std::vector<ExprPtr>& args);
    void loadCallRegs(const std::vector<TypePtr>& paramTypes);
    // Callee-side helpers for the stack-passed excess arguments described in
    // the calling-convention comment: `storeParamFromCall` stores parameter
    // `paramIndex` of `paramCount` from its argument register or from the
    // caller's staging slot into a local frame slot.
    void loadCallerStackArgBits(int dstReg, size_t paramIndex, size_t paramCount);
    void storeParamFromCall(const TypePtr& pt, int slot, size_t paramIndex, size_t paramCount,
                            int& xi, int& di);
    void emitCallLabel(const std::string& label, const std::vector<TypePtr>& paramTypes,
                       const std::vector<ExprPtr>& args);
    // FFI (extern "C"): registers the import (ABI table/overrides + PLT label),
    // evaluates arguments with H String -> NUL-terminated C string conversion,
    // calls the PLT stub and converts the C return value back to the H
    // representation. Only reachable extern calls register imports.
    FfiImport& ensureFfiImport(FnDecl* fn);
    void emitExternCall(FnDecl* fn, const std::vector<TypePtr>& paramTypes,
                        const std::vector<ExprPtr>& args);
    void emitCallWithReceiver(const std::string& label, const std::vector<TypePtr>& paramTypes,
                              const ExprPtr& recv, const std::vector<ExprPtr>& args);
    void emitClosureCallSlot(int closureSlot, const std::vector<TypePtr>& paramTypes,
                             const std::vector<int>& argSlots);
    void emitMakeOptResult(const TypePtr& enumT, bool firstTag, int payloadSlot);
    void emitPow();
    void emitFloatToIntChecked();
    void emitPrintLike(const ExprPtr& e, bool newline, bool toStderr = false);
    void emitFormat(const ExprPtr& e);
    void emitStrFromSlot(int slot, const TypePtr& t);
    void emitConversion(const TypePtr& from, const ExprPtr& arg, const std::string& kind);
    void emitArrayMethod(const ExprPtr& e, const TypePtr& recvType, const std::string& name);
    void emitIteratorMethod(const ExprPtr& e, const TypePtr& recvType, const std::string& name);
    void emitRangeIter(const ExprPtr& e);
    int allocIterNode(size_t bytes, const std::string& nextLabel, const std::string& cloneLabel);
    int emitMakeArrayIterNode(const TypePtr& elemT, int arrSlot);
    int emitMakeStringIterNode(int strSlot);
    int emitIterCollectToArraySlot(int nodeSlot, const TypePtr& elemT);
    void emitReverseArraySlot(int arrSlot, const TypePtr& elemT);
    void emitIterNextCall(int nodeSlot);
    void emitOptionFromSlots(const TypePtr& optT, int hasSlot, int valSlot);
    void emitStringMethod(const ExprPtr& e, const TypePtr& recvType, const std::string& name);
    void emitMapMethod(const ExprPtr& e, const TypePtr& recvType, const std::string& name);
    void emitSetMethod(const ExprPtr& e, const TypePtr& recvType, const std::string& name);
    void emitOptionResultMethod(const ExprPtr& e, const TypePtr& recvType, const std::string& name,
                                bool isResult);
    void emitArrayMapFilterReduce(const ExprPtr& e, const TypePtr& recvType,
                                  const std::string& name);
    void emitJsonMethod(const ExprPtr& e, const std::string& name);
    void emitSyncMethod(const ExprPtr& e, const TypePtr& rt, const std::string& name);
    void emitAtomicMethod(const ExprPtr& e, const TypePtr& rt, const std::string& name);
};
