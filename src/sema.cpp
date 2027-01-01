#include "sema.hpp"

#include "parser.hpp"

#include <functional>
#include <limits>
#include <set>

// Generic trait argument-count diagnostic: singular for one expected argument
// (`trait 'Convert' expects 1 type argument, got 0`), plural otherwise.
static std::string traitArityMessage(const std::string& name, size_t want, size_t got) {
    return "trait '" + name + "' expects " + std::to_string(want) + " type argument" +
           (want == 1 ? "" : "s") + ", got " + std::to_string(got);
}

// ---------------------------------------------------------------------------
// Construction and builtins
// ---------------------------------------------------------------------------

Sema::Sema(Program& program) : prog_(program) { res_.program = &program; }

void Sema::initBuiltins() {
    builtin_funcs_ = {
        "print", "println", "eprintln", "format", "panic", "assert", "len",
        "str", "int", "float", "abs", "min", "max", "sqrt", "pow", "floor",
        "ceil", "round", "sin", "cos", "tan", "log", "exp", "args", "env",
        "read_line", "read_file", "write_file", "exit", "clock",
        "filled_array", "spawn", "channel", "__join_capture",
        "now_ms", "monotonic_ms", "sleep_ms", "exec",
        "read_dir", "is_file", "is_dir", "create_dir_all", "remove_dir_all",
        "cwd", "canonical_path", "self_exe_path", "host_target", "read_stdin",
        "run_inherit", "capture_process",
        "chmod", "temp_dir", "process_id", "remove_file", "create_dir",
        "tcp_listen", "tcp_accept", "tcp_read", "tcp_write", "tcp_close", "tcp_connect",
        "json_parse", "json_stringify", "json_stringify_pretty", "json_null", "json_bool",
        "json_int", "json_float", "json_string", "json_array", "json_object",
        "addr_of", "addr_of_mut", "size_of", "align_of", "offset_of",
        "fence", "compiler_fence",
        "raw_alloc", "raw_alloc_keepgc", "raw_free",
    };
}

const char* orderingValueName(int value) {
    switch (value) {
        case kOrderingRelaxed: return "Relaxed";
        case kOrderingAcquire: return "Acquire";
        case kOrderingRelease: return "Release";
        case kOrderingAcqRel: return "AcqRel";
        case kOrderingSeqCst: return "SeqCst";
        default: return "?";
    }
}

// True when `t` is an Atomic* handle or contains one (Array/Box/Map/Option/
// struct/...). Used to reject `const` items holding atomic handles: there is
// no static/const atomic initialization (the cell must be created at runtime
// with `Atomic*::new`), and the lazy global-constant initializer is not
// synchronized across threads.
static bool typeContainsAtomic(const TypePtr& tIn, int depth = 0) {
    if (depth > 128) return false;
    TypePtr t = pruneType(tIn);
    if (!t) return false;
    if (t->kind == TypeKind::Atomic) return true;
    for (const auto& a : t->args) {
        if (typeContainsAtomic(a, depth + 1)) return true;
    }
    if (t->kind == TypeKind::Function && typeContainsAtomic(t->ret, depth + 1)) return true;
    return false;
}

bool orderingConstantValue(const ExprPtr& e, int* out) {
    if (!e || e->kind != Expr::Kind::Ident || e->ref_kind != RefKind::BuiltinConst) {
        return false;
    }
    const std::string& n = e->ref_name.empty() ? e->str_value : e->ref_name;
    static const struct {
        const char* name;
        int value;
    } table[] = {
        {"Ordering::Relaxed", kOrderingRelaxed},
        {"Ordering::Acquire", kOrderingAcquire},
        {"Ordering::Release", kOrderingRelease},
        {"Ordering::AcqRel", kOrderingAcqRel},
        {"Ordering::SeqCst", kOrderingSeqCst},
    };
    for (const auto& entry : table) {
        if (n == entry.name) {
            if (out) *out = entry.value;
            return true;
        }
    }
    return false;
}

[[noreturn]] void Sema::fail(const SourceLoc& loc, const std::string& msg) const {
    throw CompileError(loc, msg);
}

void Sema::requireUnsafe(const SourceLoc& loc, const std::string& what) const {
    if (unsafe_depth_ <= 0) {
        fail(loc, what + " is unsafe and requires an unsafe block or unsafe fn");
    }
}

static bool checkFormatLiteral(const std::string& fmt, size_t argCount, std::string& err) {
    size_t placeholders = 0;
    for (size_t i = 0; i < fmt.size(); ++i) {
        char c = fmt[i];
        if (c == '{') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '{') {
                ++i;
            } else if (i + 1 < fmt.size() && fmt[i + 1] == '}') {
                ++placeholders;
                ++i;
            } else {
                err = "invalid format string: unmatched '{'";
                return false;
            }
        } else if (c == '}') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '}') {
                ++i;
            } else {
                err = "invalid format string: unmatched '}'";
                return false;
            }
        }
    }
    if (placeholders != argCount) {
        err = "format string expects " + std::to_string(placeholders) + " argument(s), got " +
              std::to_string(argCount);
        return false;
    }
    return true;
}

static bool isReservedTypeName(const std::string& name) {
    static const std::unordered_set<std::string> reserved = {
        "Int", "Float", "Bool", "String", "Unit", "Never",
        "Array", "Map", "Set", "Option", "Result", "Channel", "JoinHandle", "Json",
        "Iterator", "IterPair", "Indexed",
        "Mutex", "MutexGuard", "RwLock", "RwReadGuard", "RwWriteGuard",
        "Condvar", "Once",
        "AtomicBool", "AtomicU8", "AtomicU16", "AtomicU32", "AtomicU64",
        "AtomicUsize", "Ordering",
        "Allocator",
        "ProcessOutput",
        "Self",
    };
    return reserved.count(name) != 0;
}

// ---------------------------------------------------------------------------
// Deep cloning of default trait method bodies.
//
// A default method declared in a trait is cloned for every trait impl that
// does not override it, so that semantic analysis can re-check the body with
// `Self` and the impl's generic parameters substituted. Only syntactic fields
// are copied; semantic annotations (resolved types, refs, method kinds) start
// empty and are filled during the normal impl-method checking pass.
// ---------------------------------------------------------------------------

static PatternPtr clonePatternNode(const PatternPtr& p);
static ExprPtr cloneExprNode(const ExprPtr& e);
static StmtPtr cloneStmtNode(const StmtPtr& s);
static BlockPtr cloneBlockNode(const BlockPtr& b);

static PatternPtr clonePatternNode(const PatternPtr& p) {
    if (!p) return nullptr;
    auto n = std::make_shared<Pattern>();
    n->kind = p->kind;
    n->loc = p->loc;
    n->name = p->name;
    n->int_value = p->int_value;
    n->bool_value = p->bool_value;
    n->str_value = p->str_value;
    n->path = p->path;
    n->has_parens = p->has_parens;
    n->has_rest = p->has_rest;
    n->rest_pos = p->rest_pos;
    n->rest_has_binding = p->rest_has_binding;
    n->rest_name = p->rest_name;
    n->rest_duplicate = p->rest_duplicate;
    for (auto& f : p->struct_fields) n->struct_fields.push_back({f.first, clonePatternNode(f.second)});
    for (auto& a : p->args) n->args.push_back(clonePatternNode(a));
    return n;
}

static ExprPtr cloneExprNode(const ExprPtr& e) {
    if (!e) return nullptr;
    auto n = std::make_shared<Expr>();
    n->kind = e->kind;
    n->loc = e->loc;
    n->int_value = e->int_value;
    n->float_value = e->float_value;
    n->bool_value = e->bool_value;
    n->str_value = e->str_value;
    n->op = e->op;
    n->a = cloneExprNode(e->a);
    n->b = cloneExprNode(e->b);
    n->c = cloneExprNode(e->c);
    n->is_unsafe = e->is_unsafe;
    n->cast_type = e->cast_type;
    for (auto& ta : e->call_type_args) n->call_type_args.push_back(ta);
    for (auto& a : e->args) n->args.push_back(cloneExprNode(a));
    for (auto& pr : e->pairs) {
        n->pairs.push_back({cloneExprNode(pr.first), cloneExprNode(pr.second)});
    }
    for (auto& f : e->fields) {
        n->fields.push_back({f.first, cloneExprNode(f.second)});
    }
    for (auto& arm : e->arms) {
        MatchArm na;
        na.pattern = clonePatternNode(arm.pattern);
        na.guard = cloneExprNode(arm.guard);
        na.body = cloneExprNode(arm.body);
        na.loc = arm.loc;
        n->arms.push_back(std::move(na));
    }
    n->lambda_params = e->lambda_params;
    n->block = cloneBlockNode(e->block);
    n->lambda_body = cloneExprNode(e->lambda_body);
    n->lambda_is_block = e->lambda_is_block;
    n->lambda_ret = e->lambda_ret;
    n->inclusive = e->inclusive;
    return n;
}

static StmtPtr cloneStmtNode(const StmtPtr& s) {
    if (!s) return nullptr;
    auto n = std::make_shared<Stmt>();
    n->kind = s->kind;
    n->loc = s->loc;
    n->name = s->name;
    n->type_ann = s->type_ann;
    n->expr = cloneExprNode(s->expr);
    n->target = cloneExprNode(s->target);
    n->value = cloneExprNode(s->value);
    n->op = s->op;
    n->block = cloneBlockNode(s->block);
    n->iter_name = s->iter_name;
    n->iter_expr = cloneExprNode(s->iter_expr);
    return n;
}

static BlockPtr cloneBlockNode(const BlockPtr& b) {
    if (!b) return nullptr;
    auto n = std::make_shared<Block>();
    n->loc = b->loc;
    for (auto& s : b->stmts) n->stmts.push_back(cloneStmtNode(s));
    n->tail = cloneExprNode(b->tail);
    return n;
}

static FnDeclPtr cloneTraitDefaultMethod(const FnDeclPtr& src) {
    auto fn = std::make_shared<FnDecl>();
    fn->name = src->name;
    fn->loc = src->loc;
    fn->type_params = src->type_params;
    fn->params = src->params;
    fn->ret_type = src->ret_type;
    fn->body = cloneBlockNode(src->body);
    fn->is_unsafe = src->is_unsafe;
    fn->is_default_clone = true;
    return fn;
}

void Sema::registerBuiltinEnums() {
    auto makeVariant = [](const std::string& name) {
        EnumVariant v;
        v.name = name;
        return v;
    };

    auto option = std::make_shared<EnumDecl>();
    option->name = "Option";
    option->builtin = true;
    option->owner_id = freshOwnerId();
    option->type_param_count = 1;
    option->type_params.push_back(TypeParamDecl{"T", {}, SourceLoc{}});
    {
        auto some = makeVariant("Some");
        some.resolved_types = {makeTypeParamType(option->owner_id, 0, "T")};
        option->variants.push_back(some);
        option->variants.push_back(makeVariant("None"));
    }
    res_.option_def = option.get();
    res_.enums[option->name] = option.get();
    res_.owned_enums.push_back(option);

    auto result = std::make_shared<EnumDecl>();
    result->name = "Result";
    result->builtin = true;
    result->owner_id = freshOwnerId();
    result->type_param_count = 2;
    result->type_params.push_back(TypeParamDecl{"T", {}, SourceLoc{}});
    result->type_params.push_back(TypeParamDecl{"E", {}, SourceLoc{}});
    {
        auto ok = makeVariant("Ok");
        ok.resolved_types = {makeTypeParamType(result->owner_id, 0, "T")};
        result->variants.push_back(ok);
        auto err = makeVariant("Err");
        err.resolved_types = {makeTypeParamType(result->owner_id, 1, "E")};
        result->variants.push_back(err);
    }
    res_.result_def = result.get();
    res_.enums[result->name] = result.get();
    res_.owned_enums.push_back(result);

    // Built-in generic structs for iterator adapters (prelude types; the names
    // are reserved so user declarations cannot shadow them). They behave like
    // ordinary structs everywhere else (field access, patterns, clone/equality/
    // formatting helpers, generic inference).
    auto pair = std::make_shared<StructDecl>();
    pair->name = "IterPair";
    pair->owner_id = freshOwnerId();
    pair->type_params.push_back(TypeParamDecl{"A", {}, SourceLoc{}});
    pair->type_params.push_back(TypeParamDecl{"B", {}, SourceLoc{}});
    pair->type_param_count = 2;
    pair->fields.push_back(StructField{"first", nullptr, SourceLoc{}});
    pair->fields.push_back(StructField{"second", nullptr, SourceLoc{}});
    pair->resolved_field_types = {makeTypeParamType(pair->owner_id, 0, "A"),
                                  makeTypeParamType(pair->owner_id, 1, "B")};
    res_.iter_pair_def = pair.get();
    res_.structs[pair->name] = pair.get();
    res_.owned_structs.push_back(pair);

    auto indexed = std::make_shared<StructDecl>();
    indexed->name = "Indexed";
    indexed->owner_id = freshOwnerId();
    indexed->type_params.push_back(TypeParamDecl{"T", {}, SourceLoc{}});
    indexed->type_param_count = 1;
    indexed->fields.push_back(StructField{"index", nullptr, SourceLoc{}});
    indexed->fields.push_back(StructField{"value", nullptr, SourceLoc{}});
    indexed->resolved_field_types = {makePrimType(TypeKind::Int),
                                     makeTypeParamType(indexed->owner_id, 0, "T")};
    res_.indexed_def = indexed.get();
    res_.structs[indexed->name] = indexed.get();
    res_.owned_structs.push_back(indexed);

    // Built-in `ProcessOutput` struct returned by `capture_process`:
    //   ProcessOutput { exit_code: Int, stdout: String, stderr: String,
    //                   timed_out: Bool }
    // Field order is part of the runtime layout ([0]=exit_code, [8]=stdout,
    // [16]=stderr, [24]=timed_out byte) emitted by h_rt_capture_process.
    auto processOutput = std::make_shared<StructDecl>();
    processOutput->name = "ProcessOutput";
    processOutput->owner_id = freshOwnerId();
    processOutput->fields.push_back(StructField{"exit_code", nullptr, SourceLoc{}});
    processOutput->fields.push_back(StructField{"stdout", nullptr, SourceLoc{}});
    processOutput->fields.push_back(StructField{"stderr", nullptr, SourceLoc{}});
    processOutput->fields.push_back(StructField{"timed_out", nullptr, SourceLoc{}});
    processOutput->resolved_field_types = {
        makePrimType(TypeKind::Int), makePrimType(TypeKind::String),
        makePrimType(TypeKind::String), makePrimType(TypeKind::Bool)};
    res_.process_output_def = processOutput.get();
    res_.structs[processOutput->name] = processOutput.get();
    res_.owned_structs.push_back(processOutput);
}

SemaResult Sema::run() {
    initBuiltins();
    registerBuiltinEnums();
    registerBuiltinTraits();
    preregisterTraitNames();
    injectTaskPrelude();
    lowerAsyncFunctions();
    registerTypes();
    resolveTypeDefinitions();
    validateSetElementTypes();
    registerTraits();
    registerFunctions();
    registerConsts();
    registerImpls();
    finalizeTypesAndImpls();
    validateSystemHooks();
    checkRecursiveTypes();
    checkAllConsts();
    checkAllBodies();
    flushDeferredTypeBounds();
    return std::move(res_);
}


// ---------------------------------------------------------------------------
// async/await: Task prelude and async function lowering
// ---------------------------------------------------------------------------

static TypeExprPtr makeNamedTypeExpr(const std::string& name, const SourceLoc& loc,
                                     std::vector<TypeExprPtr> args = {}) {
    auto t = std::make_shared<TypeExpr>();
    t->kind = TypeExpr::Kind::Named;
    t->name = name;
    t->loc = loc;
    t->args = std::move(args);
    return t;
}

static ExprPtr makeGeneratedExpr(Expr::Kind kind, const SourceLoc& loc) {
    auto e = std::make_shared<Expr>();
    e->kind = kind;
    e->loc = loc;
    return e;
}

static ExprPtr makeGeneratedIdent(const std::string& name, const SourceLoc& loc) {
    auto e = makeGeneratedExpr(Expr::Kind::Ident, loc);
    e->str_value = name;
    return e;
}

// Embedded prelude implementing Task<T>, spawn/await helpers and the minimal
// structured-concurrency combinators on top of the existing thread/Channel
// runtime plus the internal __join_capture builtin. All prelude functions are
// generic, so programs that do not use async emit no prelude functions.
static const char* kTaskPrelude = R"HYDRO(struct Task<T> {
    __result: Channel<Result<T, String>>,
    __cancel: Channel<Bool>,
    __handle: JoinHandle
}

struct TaskResult<T> {
    index: Int,
    result: Result<T, String>
}

fn __task_spawn<T>(f: fn(Channel<Bool>) -> T) -> Task<T> {
    let results: Channel<Result<T, String>> = channel()
    let cancel: Channel<Bool> = channel(1)
    let handle = spawn(|| {
        if cancel.len() > 0 {
            panic("task cancelled")
        }
        let value = f(cancel)
        results.send(Result::Ok(value))
    })
    spawn(|| {
        match __join_capture(handle) {
            Option::Some(msg) => {
                results.send(Result::Err(msg))
            }
            Option::None => {}
        }
    })
    Task { __result: results, __cancel: cancel, __handle: handle }
}

fn __wait_result<T>(task: Task<T>) -> Result<T, String> {
    loop {
        match task.__result.try_recv() {
            Option::Some(r) => {
                return r
            }
            Option::None => {}
        }
        sleep_ms(1)
    }
}

fn __await_check<T>(task: Task<T>, cancel: Channel<Bool>) -> T {
    loop {
        if cancel.len() > 0 {
            task.cancel()
            panic("task cancelled")
        }
        match task.__result.try_recv() {
            Option::Some(r) => {
                match r {
                    Result::Ok(value) => {
                        return value
                    }
                    Result::Err(msg) => {
                        panic(msg)
                    }
                }
            }
            Option::None => {}
        }
        sleep_ms(1)
    }
}

fn block_on<T>(task: Task<T>) -> T {
    match __wait_result(task) {
        Result::Ok(value) => value,
        Result::Err(msg) => panic(msg),
    }
}

fn join_all<T>(tasks: Array<Task<T>>) -> Array<Result<T, String>> {
    var out: Array<Result<T, String>> = []
    var i = 0
    while i < tasks.len() {
        out.push(__wait_result(tasks[i]))
        i = i + 1
    }
    out
}

fn select<T>(tasks: Array<Task<T>>) -> Option<TaskResult<T>> {
    if tasks.is_empty() {
        return Option::None
    }
    loop {
        var i = 0
        while i < tasks.len() {
            match tasks[i].__result.try_recv() {
                Option::Some(r) => {
                    return Option::Some(TaskResult { index: i, result: r })
                }
                Option::None => {}
            }
            i = i + 1
        }
        sleep_ms(1)
    }
}

impl<T> Task<T> {
    fn cancel(self) {
        let sent = self.__cancel.try_send(true)
    }

    fn timeout(self, ms: Int) -> Option<T> {
        let deadline = monotonic_ms() + ms
        loop {
            match self.__result.try_recv() {
                Option::Some(r) => {
                    match r {
                        Result::Ok(value) => {
                            return Option::Some(value)
                        }
                        Result::Err(msg) => {
                            panic(msg)
                        }
                    }
                }
                Option::None => {}
            }
            if ms > 0 && monotonic_ms() >= deadline {
                self.__cancel.try_send(true)
                return Option::None
            }
            sleep_ms(1)
        }
    }
}
)HYDRO";

void Sema::injectTaskPrelude() {
    for (auto& f : prog_.functions) {
        if (f && f->name == "__task_spawn" && f->loc.file == "<task-prelude>") return;
    }
    Lexer lexer(kTaskPrelude, "<task-prelude>");
    std::vector<Token> tokens = lexer.tokenize();
    Parser parser(tokens, "<task-prelude>");
    Program prelude = parser.parseProgram();
    // Append the prelude after user declarations so user bodies keep their
    // historic checking order (and stable type-variable numbering in
    // diagnostics). Exact-name collisions with prelude symbols are reported
    // at the prelude declaration.
    for (auto& s : prelude.structs) prog_.structs.push_back(s);
    for (auto& im : prelude.impls) prog_.impls.push_back(im);
    for (auto& f : prelude.functions) prog_.functions.push_back(f);
}

void Sema::lowerAsyncFunctions() {
    for (auto& fp : prog_.functions) {
        FnDecl* fn = fp.get();
        if (!fn || !fn->is_async || fn->async_ret_type) continue;
        if (fn->name == "main") fail(fn->loc, "main() cannot be async");
        if (fn->is_extern) fail(fn->loc, "async functions cannot be extern");
        if (!fn->body) fail(fn->loc, "async function '" + fn->name + "' needs a body");
        TypeExprPtr ret = fn->ret_type;
        if (!ret) ret = makeNamedTypeExpr("Unit", fn->loc);

        auto lam = makeGeneratedExpr(Expr::Kind::Lambda, fn->loc);
        LambdaParam lp;
        lp.name = "__cancel";
        lp.loc = fn->loc;
        lp.type = makeNamedTypeExpr("Channel", fn->loc,
                                    {makeNamedTypeExpr("Bool", fn->loc)});
        lam->lambda_params.push_back(lp);
        lam->lambda_ret = ret;
        lam->lambda_is_block = true;
        lam->block = fn->body;

        auto callee = makeGeneratedIdent("__task_spawn", fn->loc);
        auto call = makeGeneratedExpr(Expr::Kind::Call, fn->loc);
        call->a = callee;
        call->call_type_args.push_back(ret);
        call->args.push_back(lam);
        auto outer = std::make_shared<Block>();
        outer->loc = fn->loc;
        outer->tail = call;

        fn->async_ret_type = ret;
        fn->ret_type = makeNamedTypeExpr("Task", fn->loc, {ret});
        fn->body = outer;
    }
}

// ---------------------------------------------------------------------------
// Type helpers
// ---------------------------------------------------------------------------

void Sema::checkTypeArity(const std::string& name, size_t got, size_t want,
                          const SourceLoc& loc) const {
    if (got != want) {
        fail(loc, "type '" + name + "' expects " + std::to_string(want) +
                      " type argument(s), got " + std::to_string(got));
    }
}

void Sema::validateConstParams(const std::vector<ConstParamDecl>& cps,
                               const std::vector<TypeParamDecl>& tps, int owner_id,
                               const std::string& context) {
    (void)owner_id;
    std::unordered_set<std::string> names;
    for (auto& tp : tps) names.insert(tp.name);
    for (auto& cp : cps) {
        bool isInt = cp.type_ann && cp.type_ann->kind == TypeExpr::Kind::Named &&
                     cp.type_ann->name == "Int" && cp.type_ann->args.empty();
        if (!isInt) {
            fail(cp.loc, "const generic parameter '" + cp.name + "' must have type Int");
        }
        if (isReservedTypeName(cp.name)) {
            fail(cp.loc, "const parameter name '" + cp.name + "' is reserved");
        }
        if (!names.insert(cp.name).second) {
            fail(cp.loc, "duplicate generic parameter '" + cp.name + "' in " + context);
        }
    }
}

bool Sema::tryEvalNamedConst(const std::string& name, long long& out,
                             std::unordered_set<std::string>& visiting) {
    for (auto& cp : prog_.consts) {
        if (cp->name != name) continue;
        if (!cp->type_ann || cp->type_ann->kind != TypeExpr::Kind::Named ||
            cp->type_ann->name != "Int" || !cp->type_ann->args.empty()) {
            return false;
        }
        if (!visiting.insert(name).second) return false;
        bool ok = tryEvalIntConstExpr(cp->value, out, visiting);
        visiting.erase(name);
        return ok;
    }
    return false;
}

bool Sema::tryEvalIntConstExpr(const ExprPtr& e, long long& out,
                               std::unordered_set<std::string>& visiting) {
    if (!e) return false;
    switch (e->kind) {
        case Expr::Kind::IntLit:
            out = e->int_value;
            return true;
        case Expr::Kind::Ident:
            return tryEvalNamedConst(e->str_value, out, visiting);
        case Expr::Kind::Unary: {
            long long v = 0;
            if (!tryEvalIntConstExpr(e->a, v, visiting)) return false;
            if (e->op == "-") { out = -v; return true; }
            if (e->op == "+") { out = v; return true; }
            if (e->op == "!") { out = ~v; return true; }
            return false;
        }
        case Expr::Kind::Binary: {
            long long l = 0, r = 0;
            if (!tryEvalIntConstExpr(e->a, l, visiting) ||
                !tryEvalIntConstExpr(e->b, r, visiting)) {
                return false;
            }
            if (e->op == "+") { out = l + r; return true; }
            if (e->op == "-") { out = l - r; return true; }
            if (e->op == "*") { out = l * r; return true; }
            if (e->op == "/") {
                if (r == 0) return false;
                out = l / r;
                return true;
            }
            if (e->op == "%") {
                if (r == 0) return false;
                out = l % r;
                return true;
            }
            if (e->op == "<<") {
                if (r < 0 || r >= 64) return false;
                out = static_cast<long long>(static_cast<unsigned long long>(l) << r);
                return true;
            }
            if (e->op == ">>") {
                if (r < 0 || r >= 64) return false;
                out = l >> r;
                return true;
            }
            if (e->op == "&") { out = l & r; return true; }
            if (e->op == "|") { out = l | r; return true; }
            if (e->op == "^") { out = l ^ r; return true; }
            return false;
        }
        default:
            return false;
    }
}

ConstVal Sema::resolveConstArgExpr(const TypeExprPtr& te, const std::string& paramName,
                                   const SourceLoc& loc) {
    ConstVal cv;
    if (te && te->kind == TypeExpr::Kind::ConstArg) {
        cv.value = te->const_value;
    } else if (te && te->kind == TypeExpr::Kind::Named && te->args.empty()) {
        auto pit = current_const_params_.find(te->name);
        if (pit != current_const_params_.end()) return pit->second;
        long long val = 0;
        std::unordered_set<std::string> visiting;
        if (tryEvalNamedConst(te->name, val, visiting)) {
            cv.value = val;
        } else {
            fail(loc, "const argument for parameter '" + paramName +
                          "' must be a non-negative integer literal or integer constant");
        }
    } else {
        fail(loc, "const argument for parameter '" + paramName +
                      "' must be a non-negative integer literal or integer constant");
    }
    if (cv.value < 0) {
        fail(loc, "const argument for parameter '" + paramName +
                      "' must be a non-negative integer literal or integer constant");
    }
    return cv;
}

bool Sema::isBuiltinEnum(const EnumDecl* edef, const char* name) const {
    return edef && edef->builtin && edef->name == name;
}

bool Sema::isOptionType(const TypePtr& tIn) const {
    TypePtr t = pruneType(tIn);
    return t && t->kind == TypeKind::Enum && isBuiltinEnum(t->edef, "Option");
}

bool Sema::isResultType(const TypePtr& tIn) const {
    TypePtr t = pruneType(tIn);
    return t && t->kind == TypeKind::Enum && isBuiltinEnum(t->edef, "Result");
}

TypePtr Sema::enumTypeFromDef(EnumDecl* edef, const std::vector<TypePtr>& args) const {
    return makeEnumType(edef, args);
}

TypePtr Sema::iterPairType(const TypePtr& a, const TypePtr& b) const {
    return makeStructType(res_.iter_pair_def, {a, b});
}

TypePtr Sema::indexedType(const TypePtr& t) const {
    return makeStructType(res_.indexed_def, {t});
}

bool Sema::isHashableType(const TypePtr& tIn) {
    TypePtr t = pruneType(normalizeType(tIn, false, {}));
    if (!t) return false;
    switch (t->kind) {
        case TypeKind::Int:
        case TypeKind::Float:
        case TypeKind::Bool:
        case TypeKind::String:
        case TypeKind::TypeParam:
        case TypeKind::Projection:
            return true;
        default:
            return false;
    }
}

bool Sema::isSetElementType(const TypePtr& tIn) {
    // Recursive types through Box<T> make this traversal cyclic; re-entry is
    // treated as allowed (the cycle closes through Box). The depth bound
    // covers polymorphic recursion.
    std::unordered_set<std::string> active;
    std::function<bool(const TypePtr&, int)> check = [&](const TypePtr& tRaw, int depth) -> bool {
        if (depth > 256) return false;
        TypePtr t = pruneType(tRaw);
        if (!t) return false;
        switch (t->kind) {
            case TypeKind::Int:
            case TypeKind::Float:
            case TypeKind::Bool:
            case TypeKind::String:
            case TypeKind::Unit:
            case TypeKind::Json:
            case TypeKind::Dyn:
            case TypeKind::Pointer:
            case TypeKind::TypeParam:
            case TypeKind::Projection:
                return true;
            case TypeKind::Array:
            case TypeKind::Box:
            case TypeKind::Set:
                return !t->args.empty() && check(t->args[0], depth + 1);
            case TypeKind::Map:
                return t->args.size() == 2 && check(t->args[0], depth + 1) &&
                       check(t->args[1], depth + 1);
            case TypeKind::Struct: {
                if (!t->sdef) return false;
                // Fields may not be resolved yet while type definitions are
                // being resolved (forward references); defer in that case.
                if (t->sdef->resolved_field_types.size() != t->sdef->fields.size()) {
                    return true;
                }
                std::string key = typeToString(t);
                if (active.count(key)) return true;
                active.insert(key);
                std::unordered_map<long long, TypePtr> subst;
                for (size_t i = 0; i < t->args.size(); ++i) {
                    subst[typeParamKey(t->sdef->owner_id, static_cast<int>(i))] = t->args[i];
                }
                bool ok = true;
                for (auto& ft : t->sdef->resolved_field_types) {
                    if (!check(substituteType(ft, subst), depth + 1)) { ok = false; break; }
                }
                active.erase(key);
                return ok;
            }
            case TypeKind::Enum: {
                if (!t->edef) return false;
                bool unresolved = false;
                if (!t->edef->builtin) {
                    for (auto& v : t->edef->variants) {
                        if (v.resolved_types.size() != v.field_types.size()) unresolved = true;
                    }
                }
                if (unresolved) return true;
                std::string key = typeToString(t);
                if (active.count(key)) return true;
                active.insert(key);
                std::unordered_map<long long, TypePtr> subst;
                for (size_t i = 0; i < t->args.size() && i < t->edef->type_params.size(); ++i) {
                    subst[typeParamKey(t->edef->owner_id, static_cast<int>(i))] = t->args[i];
                }
                bool ok = true;
                for (auto& v : t->edef->variants) {
                    for (auto& ft : v.resolved_types) {
                        if (!check(substituteType(ft, subst), depth + 1)) { ok = false; break; }
                    }
                    if (!ok) break;
                }
                active.erase(key);
                return ok;
            }
            default:
                // Function, Iterator, Channel, JoinHandle, Mutex/RwLock/guard,
                // Condvar, Once, Atomic, Ordering, Never, Range.
                return false;
        }
    };
    return check(tIn, 0);
}

bool Sema::isPrintableType(const TypePtr& tIn) {
    TypePtr t = pruneType(normalizeType(tIn, false, {}));
    if (!t) return false;
    if (t->kind == TypeKind::Box) {
        return !t->args.empty() && isPrintableType(t->args[0]);
    }
    if (t->kind == TypeKind::Set) {
        return !t->args.empty() && isPrintableType(t->args[0]);
    }
    if (t->kind == TypeKind::Function || t->kind == TypeKind::Range ||
        t->kind == TypeKind::Never || t->kind == TypeKind::TypeVar ||
        t->kind == TypeKind::Channel || t->kind == TypeKind::JoinHandle ||
        t->kind == TypeKind::Iterator || t->kind == TypeKind::Mutex ||
        t->kind == TypeKind::MutexGuard || t->kind == TypeKind::RwLock ||
        t->kind == TypeKind::RwReadGuard || t->kind == TypeKind::RwWriteGuard ||
        t->kind == TypeKind::Condvar || t->kind == TypeKind::Once ||
        t->kind == TypeKind::Pointer || t->kind == TypeKind::Atomic ||
        t->kind == TypeKind::Ordering) {
        return false;
    }
    return true;
}

bool Sema::isEqualityComparable(const TypePtr& tIn) {
    // Recursive types (through Box<T>) make this traversal cyclic: e.g.
    // `struct Node { next: Option<Box<Node>> }`. Track the struct/enum
    // instantiations currently being checked and treat a re-entry as
    // comparable (the cycle is only reachable through Box, so the comparison
    // itself is well-founded on finite values). The depth guard covers
    // polymorphic recursion through Box (e.g. Box<W<Array<T>>>) where every
    // unrolling is a new type; those are conservatively rejected.
    std::unordered_set<std::string> active;
    std::function<bool(const TypePtr&, int)> check = [&](const TypePtr& tIn, int depth) -> bool {
        if (depth > 256) return false;
        TypePtr t = pruneType(normalizeType(tIn, false, {}));
        if (!t) return false;
        switch (t->kind) {
            case TypeKind::Int:
            case TypeKind::Float:
            case TypeKind::Bool:
            case TypeKind::String:
            case TypeKind::Unit:
            case TypeKind::Json:
            case TypeKind::Dyn:
                // `dyn Trait`: the vtable carries an equality thunk when the
                // concrete payload is equality-comparable. Comparing two trait
                // objects with the same concrete type whose payload is not
                // comparable raises a controlled runtime panic.
                return true;
            case TypeKind::Pointer:
                // Raw pointers compare by address (`==` / `!=` only).
                return true;
            case TypeKind::Array:
                return check(t->args[0], depth + 1);
            case TypeKind::Box:
                return check(t->args[0], depth + 1);
            case TypeKind::Map:
                return check(t->args[0], depth + 1) && check(t->args[1], depth + 1);
            case TypeKind::Set:
                return !t->args.empty() && check(t->args[0], depth + 1);
            case TypeKind::Struct: {
                if (!t->sdef) return false;
                std::string key = typeToString(t);
                if (active.count(key)) return true;
                active.insert(key);
                std::unordered_map<long long, TypePtr> subst;
                for (size_t i = 0; i < t->args.size(); ++i) {
                    subst[typeParamKey(t->sdef->owner_id, static_cast<int>(i))] = t->args[i];
                }
                bool ok = true;
                for (auto& ft : t->sdef->resolved_field_types) {
                    if (!check(substituteType(ft, subst), depth + 1)) { ok = false; break; }
                }
                active.erase(key);
                return ok;
            }
            case TypeKind::Enum: {
                if (!t->edef) return false;
                std::string key = typeToString(t);
                if (active.count(key)) return true;
                active.insert(key);
                std::unordered_map<long long, TypePtr> subst;
                for (size_t i = 0; i < t->args.size(); ++i) {
                    subst[typeParamKey(t->edef->owner_id, static_cast<int>(i))] = t->args[i];
                }
                bool ok = true;
                for (auto& v : t->edef->variants) {
                    for (auto& ft : v.resolved_types) {
                        if (!check(substituteType(ft, subst), depth + 1)) { ok = false; break; }
                    }
                    if (!ok) break;
                }
                active.erase(key);
                return ok;
            }
            case TypeKind::TypeParam:
                return false;
            default:
                return false;
        }
    };
    return check(tIn, 0);
}

bool Sema::isOrderable(const TypePtr& tIn) {
    TypePtr t = pruneType(normalizeType(tIn, false, {}));
    if (!t) return false;
    return t->kind == TypeKind::Int || t->kind == TypeKind::Float ||
           t->kind == TypeKind::String;
}

// ---------------------------------------------------------------------------
// Associated types
// ---------------------------------------------------------------------------

AssocTypeDecl* Sema::findAssocType(TraitDecl* trait, const std::string& name,
                                   int* indexOut) const {
    if (!trait) return nullptr;
    for (size_t i = 0; i < trait->assoc_types.size(); ++i) {
        if (trait->assoc_types[i].name == name) {
            if (indexOut) *indexOut = static_cast<int>(i);
            return &trait->assoc_types[i];
        }
    }
    return nullptr;
}

// Structural match of a trait impl target pattern against a concrete type.
// Type parameters owned by the impl bind into `binds`; type parameters from
// any other owner must match exactly.
static bool matchImplTarget(const TypePtr& patternIn, const TypePtr& concreteIn,
                            int ownerId, std::unordered_map<long long, TypePtr>& binds,
                            int depth = 0) {
    if (depth > 64) return false;
    TypePtr pattern = pruneType(patternIn);
    TypePtr concrete = pruneType(concreteIn);
    if (!pattern || !concrete) return false;
    if (pattern->kind == TypeKind::TypeParam) {
        if (pattern->owner_id == ownerId) {
            long long key = typeParamKey(pattern->owner_id, pattern->index);
            auto it = binds.find(key);
            if (it != binds.end()) return typeToString(it->second) == typeToString(concrete);
            binds[key] = concrete;
            return true;
        }
        return concrete->kind == TypeKind::TypeParam &&
               concrete->owner_id == pattern->owner_id &&
               concrete->index == pattern->index;
    }
    if (pattern->kind != concrete->kind) return false;
    switch (pattern->kind) {
        case TypeKind::Struct:
            if (pattern->sdef != concrete->sdef) return false;
            break;
        case TypeKind::Enum:
            if (pattern->edef != concrete->edef) return false;
            break;
        case TypeKind::Dyn:
            if (pattern->tdef != concrete->tdef) return false;
            if (pattern->args.size() != concrete->args.size()) return false;
            for (size_t i = 0; i < pattern->args.size(); ++i) {
                if (!matchImplTarget(pattern->args[i], concrete->args[i], ownerId, binds,
                                     depth + 1)) {
                    return false;
                }
            }
            return true;
        case TypeKind::Atomic:
            return pattern->atomic_kind == concrete->atomic_kind;
        case TypeKind::Ordering:
            return true;
        case TypeKind::Projection:
            if (pattern->tdef != concrete->tdef ||
                pattern->assoc_name != concrete->assoc_name) {
                return false;
            }
            return matchImplTarget(pattern->base, concrete->base, ownerId, binds, depth + 1);
        default:
            break;
    }
    if (pattern->args.size() != concrete->args.size()) return false;
    for (size_t i = 0; i < pattern->args.size(); ++i) {
        if (!matchImplTarget(pattern->args[i], concrete->args[i], ownerId, binds,
                             depth + 1)) {
            return false;
        }
    }
    if (pattern->kind == TypeKind::Function) {
        return matchImplTarget(pattern->ret, concrete->ret, ownerId, binds, depth + 1);
    }
    return true;
}

// Match a trait impl's declared generic trait arguments against a requested
// trait instantiation, binding impl-owned type parameters that appear only in
// the trait arguments (`impl<T> Convert<T> for Foo`).
static bool matchImplTraitArgs(ImplInfo* impl, const std::vector<TypePtr>& wanted,
                               std::unordered_map<long long, TypePtr>& binds) {
    if (!impl || impl->trait_args.size() != wanted.size()) return false;
    for (size_t i = 0; i < wanted.size(); ++i) {
        if (!matchImplTarget(impl->trait_args[i], wanted[i], impl->owner_id, binds)) {
            return false;
        }
    }
    return true;
}

// Substitute a trait's own parameters (Self at index 0, generic parameters at
// 1..N) inside a list of bound references.
static std::vector<TraitRef> substBoundList(const std::vector<TraitRef>& in,
                                            TraitDecl* trait,
                                            const std::vector<TypePtr>& traitArgs,
                                            const TypePtr& selfType) {
    if (!trait) return in;
    std::unordered_map<long long, TypePtr> subst;
    if (selfType) subst[typeParamKey(trait->owner_id, 0)] = selfType;
    for (size_t i = 0; i < traitArgs.size() && i < trait->type_params.size(); ++i) {
        subst[typeParamKey(trait->owner_id, static_cast<int>(i) + 1)] = traitArgs[i];
    }
    if (subst.empty()) return in;
    std::vector<TraitRef> out;
    out.reserve(in.size());
    for (const TraitRef& ref : in) {
        TraitRef nr;
        nr.trait = ref.trait;
        for (const TypePtr& a : ref.args) nr.args.push_back(substituteType(a, subst));
        out.push_back(std::move(nr));
    }
    return out;
}

static bool traitArgListsEqual(const std::vector<TypePtr>& a,
                               const std::vector<TypePtr>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (typeToString(a[i]) != typeToString(b[i])) return false;
    }
    return true;
}

// Recursively normalize associated type projections. Concrete-base
// projections (`Wrap::Item`, `Boxed<Int>::Item`) are replaced by the binding
// from the matching trait impl (substituted with the impl's type arguments).
// Projections on type parameters stay symbolic; nested projections on
// symbolic projections stay symbolic. On failure `errOut` is set and the
// original projection is returned.
static TypePtr normalizeTypeCore(const TypePtr& tIn, const SemaResult& res,
                                 std::vector<std::string>& stack, int depth,
                                 std::string& errOut, SourceLoc& errLoc) {
    TypePtr t = pruneType(tIn);
    if (!t) return t;
    if (depth > 128) {
        if (errOut.empty()) {
            errOut = "type normalization is nested too deeply (limit 128)";
            errLoc = t->loc;
        }
        return t;
    }
    auto setErr = [&](const std::string& msg, const SourceLoc& loc) {
        if (errOut.empty()) {
            errOut = msg;
            errLoc = loc;
        }
    };
    switch (t->kind) {
        case TypeKind::Array:
        case TypeKind::Box:
        case TypeKind::Set:
        case TypeKind::Channel:
        case TypeKind::Iterator:
        case TypeKind::Mutex:
        case TypeKind::MutexGuard:
        case TypeKind::RwLock:
        case TypeKind::RwReadGuard:
        case TypeKind::RwWriteGuard: {
            if (t->args.empty()) return t;
            TypePtr na = normalizeTypeCore(t->args[0], res, stack, depth + 1, errOut, errLoc);
            if (na == t->args[0]) return t;
            if (t->kind == TypeKind::Array) return makeArrayType(na);
            if (t->kind == TypeKind::Box) return makeBoxType(na);
            if (t->kind == TypeKind::Set) return makeSetType(na);
            if (t->kind == TypeKind::Channel) return makeChannelType(na);
            if (t->kind == TypeKind::Iterator) return makeIteratorType(na);
            if (t->kind == TypeKind::Mutex) return makeMutexType(na);
            if (t->kind == TypeKind::MutexGuard) return makeMutexGuardType(na);
            if (t->kind == TypeKind::RwLock) return makeRwLockType(na);
            if (t->kind == TypeKind::RwReadGuard) return makeRwReadGuardType(na);
            return makeRwWriteGuardType(na);
        }
        case TypeKind::Map: {
            if (t->args.size() != 2) return t;
            TypePtr nk = normalizeTypeCore(t->args[0], res, stack, depth + 1, errOut, errLoc);
            TypePtr nv = normalizeTypeCore(t->args[1], res, stack, depth + 1, errOut, errLoc);
            if (nk == t->args[0] && nv == t->args[1]) return t;
            return makeMapType(nk, nv);
        }
        case TypeKind::Struct:
        case TypeKind::Enum: {
            bool changed = false;
            std::vector<TypePtr> args;
            args.reserve(t->args.size());
            for (auto& a : t->args) {
                TypePtr na = normalizeTypeCore(a, res, stack, depth + 1, errOut, errLoc);
                if (na != a) changed = true;
                args.push_back(na);
            }
            if (!changed) return t;
            return t->kind == TypeKind::Struct ? makeStructType(t->sdef, args, t->const_args)
                                               : makeEnumType(t->edef, args);
        }
        case TypeKind::Function: {
            bool changed = false;
            std::vector<TypePtr> ps;
            ps.reserve(t->args.size());
            for (auto& a : t->args) {
                TypePtr na = normalizeTypeCore(a, res, stack, depth + 1, errOut, errLoc);
                if (na != a) changed = true;
                ps.push_back(na);
            }
            TypePtr nr = normalizeTypeCore(t->ret, res, stack, depth + 1, errOut, errLoc);
            if (nr != t->ret) changed = true;
            if (!changed) return t;
            return makeFunctionType(ps, nr);
        }
        case TypeKind::Projection:
            break;
        default:
            return t;
    }

    SourceLoc loc = t->loc;
    TypePtr base = normalizeTypeCore(t->base, res, stack, depth + 1, errOut, errLoc);
    if (!errOut.empty()) return t;
    TraitDecl* tdef = t->tdef;
    const std::string assoc = t->assoc_name;
    int assocIndex = t->assoc_index;
    std::vector<TraitRef> bounds = t->bounds;
    auto assocDeclFor = [&](TraitDecl* tr, int* idxOut) -> AssocTypeDecl* {
        if (!tr) return nullptr;
        for (size_t i = 0; i < tr->assoc_types.size(); ++i) {
            if (tr->assoc_types[i].name == assoc) {
                if (idxOut) *idxOut = static_cast<int>(i);
                return &tr->assoc_types[i];
            }
        }
        return nullptr;
    };
    if (base->kind == TypeKind::TypeVar) {
        return makeProjectionType(base, tdef, assoc, assocIndex, bounds, loc,
                                  t->trait_args);
    }
    if (base->kind == TypeKind::Dyn) {
        setErr("associated type projection '" + typeToString(base) + "::" + assoc +
                   "' is not allowed on a trait object",
               loc);
        return t;
    }
    if (base->kind == TypeKind::Projection) {
        // `T::Item::Sub`: stays symbolic until the base normalizes.
        if (!tdef) {
            std::vector<TraitRef> candidates;
            TraitRef foundRef;
            int foundIdx = -1;
            for (const TraitRef& b : base->bounds) {
                int idx = -1;
                if (assocDeclFor(b.trait, &idx)) {
                    bool duplicate = false;
                    for (const TraitRef& c : candidates) {
                        if (c.trait == b.trait && traitArgListsEqual(c.args, b.args)) {
                            duplicate = true;
                            break;
                        }
                    }
                    if (!duplicate) candidates.push_back(b);
                    if (!foundRef.trait) {
                        foundRef = b;
                        foundIdx = idx;
                    }
                }
            }
            if (candidates.empty()) {
                setErr("associated type '" + typeToString(base) +
                           "' has no trait bound that declares associated type '" + assoc + "'",
                       loc);
                return t;
            }
            if (candidates.size() > 1) {
                setErr("ambiguous associated type '" + assoc + "' on type '" +
                           typeToString(base) + "' (declared by traits '" +
                           traitRefToString(candidates[0]) + "' and '" +
                           traitRefToString(candidates[1]) + "')",
                       loc);
                return t;
            }
            tdef = foundRef.trait;
            assocIndex = foundIdx;
            bounds = substBoundList(foundRef.trait->assoc_types[foundIdx].resolved_bounds,
                                    foundRef.trait, foundRef.args, base);
            return makeProjectionType(base, tdef, assoc, assocIndex, bounds, loc,
                                      foundRef.args);
        }
        TraitRef matched;
        bool bounded = false;
        for (const TraitRef& b : base->bounds) {
            if (b.trait != tdef) continue;
            if (!t->trait_args.empty() || tdef->type_params.empty()) {
                if (traitArgListsEqual(b.args, t->trait_args)) {
                    matched = b;
                    bounded = true;
                    break;
                }
            } else if (!bounded) {
                matched = b;
                bounded = true;
            }
        }
        if (!bounded) {
            setErr("type '" + typeToString(base) + "' is not bounded by trait '" +
                       tdef->name + "' required by associated type projection '" +
                       typeToString(base) + "::" + assoc + "'",
                   loc);
            return t;
        }
        int idx = -1;
        AssocTypeDecl* ad = assocDeclFor(tdef, &idx);
        if (!ad) {
            setErr("trait '" + tdef->name + "' has no associated type '" + assoc + "'", loc);
            return t;
        }
        assocIndex = idx;
        bounds = substBoundList(ad->resolved_bounds, tdef, matched.args, base);
        return makeProjectionType(base, tdef, assoc, assocIndex, bounds, loc,
                                  matched.args);
    }
    if (base->kind == TypeKind::TypeParam) {
        if (!tdef) {
            std::vector<TraitRef> candidates;
            TraitRef foundRef;
            int foundIdx = -1;
            for (const TraitRef& b : base->bounds) {
                int idx = -1;
                if (assocDeclFor(b.trait, &idx)) {
                    bool duplicate = false;
                    for (const TraitRef& c : candidates) {
                        if (c.trait == b.trait && traitArgListsEqual(c.args, b.args)) {
                            duplicate = true;
                            break;
                        }
                    }
                    if (!duplicate) candidates.push_back(b);
                    if (!foundRef.trait) {
                        foundRef = b;
                        foundIdx = idx;
                    }
                }
            }
            if (candidates.empty()) {
                setErr("type parameter '" + base->name +
                           "' has no trait bound declaring associated type '" + assoc + "'",
                       loc);
                return t;
            }
            if (candidates.size() > 1) {
                setErr("ambiguous associated type '" + assoc + "' for type parameter '" +
                           base->name + "' (declared by traits '" +
                           traitRefToString(candidates[0]) + "' and '" +
                           traitRefToString(candidates[1]) + "')",
                       loc);
                return t;
            }
            tdef = foundRef.trait;
            assocIndex = foundIdx;
            bounds = substBoundList(foundRef.trait->assoc_types[foundIdx].resolved_bounds,
                                    foundRef.trait, foundRef.args, base);
            return makeProjectionType(base, tdef, assoc, assocIndex, bounds, loc,
                                      foundRef.args);
        }
        TraitRef matched;
        bool bounded = false;
        for (const TraitRef& b : base->bounds) {
            if (b.trait != tdef) continue;
            if (!t->trait_args.empty() || tdef->type_params.empty()) {
                if (traitArgListsEqual(b.args, t->trait_args)) {
                    matched = b;
                    bounded = true;
                    break;
                }
            } else if (!bounded) {
                matched = b;
                bounded = true;
            }
        }
        if (!bounded) {
            setErr("type parameter '" + base->name + "' does not have trait bound '" +
                       tdef->name + "' required by associated type projection '" +
                       typeToString(base) + "::" + assoc + "'",
                   loc);
            return t;
        }
        int idx = -1;
        AssocTypeDecl* ad = assocDeclFor(tdef, &idx);
        if (!ad) {
            setErr("trait '" + tdef->name + "' has no associated type '" + assoc + "'", loc);
            return t;
        }
        assocIndex = idx;
        bounds = substBoundList(ad->resolved_bounds, tdef, matched.args, base);
        return makeProjectionType(base, tdef, assoc, assocIndex, bounds, loc,
                                  matched.args);
    }

    // Concrete base: locate the trait impl providing the associated type.
    bool wantSpecified = tdef && (tdef->type_params.empty() || !t->trait_args.empty());
    struct ProjectionCandidate {
        ImplInfo* impl = nullptr;
        std::unordered_map<long long, TypePtr> binds;
    };
    std::vector<ProjectionCandidate> candidates;
    for (ImplInfo* impl : res.trait_impls) {
        if (!impl->is_trait || !impl->trait) continue;
        if (tdef) {
            if (impl->trait != tdef) continue;
        } else {
            int idx = -1;
            if (!assocDeclFor(impl->trait, &idx)) continue;
        }
        std::unordered_map<long long, TypePtr> trial;
        if (!matchImplTarget(impl->target, base, impl->owner_id, trial)) continue;
        if (wantSpecified && !matchImplTraitArgs(impl, t->trait_args, trial)) continue;
        ProjectionCandidate cand;
        cand.impl = impl;
        cand.binds = std::move(trial);
        candidates.push_back(std::move(cand));
    }
    if (candidates.empty()) {
        if (tdef) {
            std::string disp = tdef->name;
            if (!t->trait_args.empty()) {
                disp += "<";
                for (size_t i = 0; i < t->trait_args.size(); ++i) {
                    if (i) disp += ", ";
                    disp += typeToString(t->trait_args[i]);
                }
                disp += ">";
            }
            setErr("type '" + typeToString(base) + "' does not implement trait '" + disp +
                       "' required by associated type projection '" + typeToString(base) +
                       "::" + assoc + "'",
                   loc);
        } else {
            setErr("no associated type '" + assoc + "' for type '" + typeToString(base) +
                       "' (no implemented trait declares it)",
                   loc);
        }
        return t;
    }
    if (candidates.size() > 1) {
        std::string names;
        for (size_t i = 0; i < candidates.size(); ++i) {
            if (i) names += ", ";
            ImplInfo* impl = candidates[i].impl;
            std::vector<TypePtr> targs;
            for (const TypePtr& a : impl->trait_args) {
                targs.push_back(substituteType(a, candidates[i].binds));
            }
            names += "'" + traitRefToString(TraitRef{impl->trait, targs}) + "'";
        }
        setErr("ambiguous associated type '" + assoc + "' for type '" +
                   typeToString(base) + "' (declared by traits " + names +
                   "); use '<" + typeToString(base) + " as Trait>::" + assoc + "'",
               loc);
        return t;
    }
    ImplInfo* foundImpl = candidates[0].impl;
    std::unordered_map<long long, TypePtr>& binds = candidates[0].binds;
    tdef = foundImpl->trait;
    int foundIdx = -1;
    AssocTypeDecl* foundAd = assocDeclFor(tdef, &foundIdx);
    if (!foundAd) {
        setErr("trait '" + tdef->name + "' has no associated type '" + assoc + "'", loc);
        return t;
    }
    assocIndex = foundIdx;
    std::vector<TypePtr> implTraitArgs;
    for (const TypePtr& a : foundImpl->trait_args) {
        implTraitArgs.push_back(substituteType(a, binds));
    }
    bounds = substBoundList(foundAd->resolved_bounds, tdef, implTraitArgs, base);
    TypePtr proj = makeProjectionType(base, tdef, assoc, assocIndex, bounds, loc,
                                      implTraitArgs);
    auto bit = foundImpl->assoc_bindings.find(assoc);
    if (bit == foundImpl->assoc_bindings.end()) {
        setErr("trait impl for '" + tdef->name + "' for type '" + typeToString(base) +
                   "' does not define associated type '" + assoc + "'",
               loc);
        return t;
    }
    for (auto& tp : foundImpl->type_params) {
        if (!binds.count(typeParamKey(tp->owner_id, tp->index))) {
            setErr("cannot resolve type parameters for associated type '" + assoc +
                       "' of trait '" + tdef->name + "'",
                   loc);
            return t;
        }
    }
    std::string key = "impl:" +
                      std::to_string(reinterpret_cast<uintptr_t>(foundImpl)) + ":" +
                      assoc;
    if (std::find(stack.begin(), stack.end(), key) != stack.end()) {
        setErr("recursive associated type '" + assoc + "' of trait '" + tdef->name +
                   "' for type '" + typeToString(base) + "'",
               loc);
        return t;
    }
    stack.push_back(key);
    TypePtr assigned = substituteType(bit->second, binds);
    TypePtr out = normalizeTypeCore(assigned, res, stack, depth + 1, errOut, errLoc);
    stack.pop_back();
    if (!errOut.empty()) return t;
    return out;
}

static bool typeContainsProjection(const TypePtr& tIn, int depth = 0) {
    if (depth > 128) return false;
    TypePtr t = pruneType(tIn);
    if (!t) return false;
    if (t->kind == TypeKind::Projection) return true;
    if (t->kind == TypeKind::Function) {
        if (typeContainsProjection(t->ret, depth + 1)) return true;
    }
    for (auto& a : t->args) {
        if (typeContainsProjection(a, depth + 1)) return true;
    }
    return false;
}

TypePtr normalizeProjectionType(const TypePtr& t, const SemaResult& res) {
    if (!typeContainsProjection(t)) return pruneType(t);
    std::vector<std::string> stack;
    std::string err;
    SourceLoc loc;
    return normalizeTypeCore(t, res, stack, 0, err, loc);
}

TypePtr Sema::normalizeType(const TypePtr& t, bool diagnose,
                            const SourceLoc& fallbackLoc, int depth) {
    (void)depth;
    std::string err;
    SourceLoc errLoc;
    normalizeStack_.clear();
    TypePtr out = normalizeTypeCore(t, res_, normalizeStack_, 0, err, errLoc);
    if (!err.empty()) {
        if (diagnose) {
            fail(errLoc.file.empty() ? fallbackLoc : errLoc, err);
        }
        return t;
    }
    return out;
}

TypePtr Sema::normalizeProjection(const TypePtr& t, bool diagnose, int depth) {
    SourceLoc fallback = t ? t->loc : SourceLoc{};
    return normalizeType(t, diagnose, fallback, depth);
}

// ---------------------------------------------------------------------------
// Type resolution
// ---------------------------------------------------------------------------

TypePtr Sema::resolveAlias(const std::string& name, const SourceLoc& loc) {
    auto it = alias_decls_.find(name);
    if (it == alias_decls_.end()) return nullptr;
    TypeAliasDecl* d = it->second;
    int& state = alias_state_[name];
    if (state == 2) return res_.aliases[name];
    if (state == 1) fail(loc, "recursive type alias involving '" + name + "'");
    state = 1;
    std::unordered_map<std::string, TypePtr> empty;
    TypePtr t = resolveTypeExpr(d->target, empty, false);
    d->resolved_type = t;
    res_.aliases[name] = t;
    state = 2;
    return t;
}

TypePtr Sema::resolveTypeName(const std::string& name, const SourceLoc& loc,
                              const std::unordered_map<std::string, TypePtr>& tparams,
                              bool allow_never) {
    auto pit = tparams.find(name);
    if (pit != tparams.end()) return pit->second;
    if (name == "Int") return makePrimType(TypeKind::Int);
    if (name == "Float") return makePrimType(TypeKind::Float);
    if (name == "Bool") return makePrimType(TypeKind::Bool);
    if (name == "String") return makePrimType(TypeKind::String);
    if (name == "Json") return makePrimType(TypeKind::Json);
    if (name == "Unit") return makePrimType(TypeKind::Unit);
    if (name == "Never") {
        if (!allow_never) fail(loc, "type 'Never' is only allowed as a return type");
        return makePrimType(TypeKind::Never);
    }
    if (name == "Iterator") {
        fail(loc, "type 'Iterator' expects 1 type argument, got 0");
    }
    auto sit = res_.structs.find(name);
    if (sit != res_.structs.end()) return makeStructType(sit->second, {});
    auto eit = res_.enums.find(name);
    if (eit != res_.enums.end()) return makeEnumType(eit->second, {});
    if (alias_decls_.count(name)) return resolveAlias(name, loc);
    if (res_.traits.count(name)) {
        fail(loc, "trait '" + name + "' cannot be used as a type; use 'dyn " + name + "'");
    }
    fail(loc, "unknown type '" + name + "'");
}

// ---------------------------------------------------------------------------
// Generic trait references
// ---------------------------------------------------------------------------

bool Sema::traitArgsEqual(const std::vector<TypePtr>& a, const std::vector<TypePtr>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        TypePtr x = pruneType(normalizeType(a[i], false, {}));
        TypePtr y = pruneType(normalizeType(b[i], false, {}));
        if (!unify(x, y)) return false;
    }
    return true;
}

TraitRef Sema::resolveTraitRef(const std::string& name,
                               const std::vector<TypeExprPtr>& argExprs,
                               const std::unordered_map<std::string, TypePtr>& tparams,
                               const SourceLoc& loc,
                               const std::string& unknownContext) {
    auto it = res_.traits.find(name);
    if (it == res_.traits.end()) {
        fail(loc, "unknown trait '" + name + "'" +
                      (unknownContext.empty() ? std::string() : " " + unknownContext));
    }
    TraitDecl* tr = it->second;
    std::vector<TypePtr> args;
    args.reserve(argExprs.size());
    for (const TypeExprPtr& ae : argExprs) {
        args.push_back(resolveTypeExpr(ae, tparams, false));
    }
    if (args.size() != tr->type_params.size()) {
        fail(loc, traitArityMessage(name, tr->type_params.size(), args.size()));
    }
    return TraitRef{tr, std::move(args)};
}

std::vector<TraitRef> Sema::resolveTraitBounds(
    const std::vector<TraitBoundDecl>& bounds,
    const std::unordered_map<std::string, TypePtr>& tparams,
    const std::string& unknownContext) {
    std::vector<TraitRef> out;
    out.reserve(bounds.size());
    for (const TraitBoundDecl& b : bounds) {
        out.push_back(resolveTraitRef(b.name, b.args, tparams, b.loc, unknownContext));
    }
    return out;
}

TraitRef Sema::substituteTraitRef(const TraitRef& ref, TraitDecl* owner,
                                  const std::vector<TypePtr>& args,
                                  const TypePtr& selfType) {
    if (!ref.trait || !owner) return ref;
    std::unordered_map<long long, TypePtr> subst;
    if (selfType) subst[typeParamKey(owner->owner_id, 0)] = selfType;
    for (size_t i = 0; i < args.size() && i < owner->type_params.size(); ++i) {
        subst[typeParamKey(owner->owner_id, static_cast<int>(i) + 1)] = args[i];
    }
    return substTraitRefArgs(ref, subst);
}

std::vector<TraitRef> Sema::substituteTraitRefs(const std::vector<TraitRef>& refs,
                                                TraitDecl* owner,
                                                const std::vector<TypePtr>& args,
                                                const TypePtr& selfType) {
    std::vector<TraitRef> out;
    out.reserve(refs.size());
    for (const TraitRef& ref : refs) {
        out.push_back(substituteTraitRef(ref, owner, args, selfType));
    }
    return out;
}

TraitRef Sema::substTraitRefArgs(const TraitRef& ref,
                                 const std::unordered_map<long long, TypePtr>& subst) {
    if (subst.empty()) return ref;
    TraitRef out;
    out.trait = ref.trait;
    out.args.reserve(ref.args.size());
    for (const TypePtr& a : ref.args) out.args.push_back(substituteType(a, subst));
    return out;
}

void Sema::addTraitToBounds(std::vector<TraitRef>& bounds, const TraitRef& ref,
                            const TypePtr& selfType) {
    if (!ref.trait) return;
    for (const TraitRef& existing : bounds) {
        if (existing.trait == ref.trait && traitArgsEqual(existing.args, ref.args)) return;
    }
    bounds.push_back(ref);
    for (const TraitRef& sup : ref.trait->resolved_supertraits) {
        TraitRef expanded = substituteTraitRef(sup, ref.trait, ref.args, selfType);
        addTraitToBounds(bounds, expanded, selfType);
    }
}

void Sema::addTraitToTypeBounds(const TypePtr& type, const TraitRef& ref,
                                const TypePtr& selfType) {
    addTraitToBounds(type->bounds, ref, selfType ? selfType : type);
}

void Sema::checkTraitArgBounds(TraitDecl* trait, const std::vector<TypePtr>& args,
                               const SourceLoc& loc, const std::string& what) {
    if (!trait) return;
    for (size_t i = 0; i < trait->type_params.size() && i < args.size(); ++i) {
        if (i >= trait->resolved_type_params.size()) break;
        const TypePtr& pt = trait->resolved_type_params[i];
        TypePtr actual = pruneType(args[i]);
        for (const TraitRef& rawBound : pt->bounds) {
            TraitRef want = substituteTraitRef(rawBound, trait, args, nullptr);
            if (!typeImplementsTrait(actual, want)) {
                fail(loc, "type '" + typeToString(actual) +
                              "' does not implement trait '" + traitRefToString(want) +
                              "' required by trait '" + trait->name + "' type parameter '" +
                              trait->type_params[i].name + "'" +
                              (what.empty() ? std::string() : " " + what));
            }
        }
    }
}

TypePtr Sema::resolveProjectionType(
    const TypeExprPtr& te, const std::unordered_map<std::string, TypePtr>& tparams) {
    TypePtr base = pruneType(resolveTypeExpr(te->base, tparams, false));
    if (!base) fail(te->loc, "unknown base type in associated type projection");
    if (base->kind == TypeKind::Dyn) {
        fail(te->loc, "associated type projection '" + te->assoc_name +
                          "' is not allowed on trait object '" + typeToString(base) + "'");
    }
    const std::string& assoc = te->assoc_name;
    TraitDecl* chosen = nullptr;
    int chosenIdx = -1;
    TraitRef chosenRef;
    // Resolve `<Base as Trait<Args>>::Assoc` trait arguments first.
    std::vector<TypePtr> qualifiedArgs;
    if (te->qualified) {
        auto tit = res_.traits.find(te->trait_name);
        if (tit == res_.traits.end()) {
            fail(te->loc, "unknown trait '" + te->trait_name +
                              "' in associated type projection");
        }
        for (const TypeExprPtr& ae : te->trait_args) {
            qualifiedArgs.push_back(resolveTypeExpr(ae, tparams, false));
        }
        if (qualifiedArgs.size() != tit->second->type_params.size()) {
            fail(te->loc,
                 traitArityMessage(te->trait_name, tit->second->type_params.size(),
                                   qualifiedArgs.size()));
        }
    }
    if (!te->qualified && current_trait_ctx_ && te->base &&
        te->base->kind == TypeExpr::Kind::Named && te->base->name == "Self") {
        // `Self::Item` inside a trait impl or default method always refers to
        // the associated type of the trait being implemented, even if the
        // target type also implements other traits with the same name.
        chosen = current_trait_ctx_;
        if (!findAssocType(chosen, assoc, &chosenIdx)) {
            fail(te->loc, "trait '" + chosen->name + "' has no associated type '" + assoc + "'");
        }
        chosenRef.trait = chosen;
        bool foundRef = false;
        for (const TraitRef& b : base->bounds) {
            if (b.trait == chosen) {
                chosenRef = b;
                foundRef = true;
                break;
            }
        }
        if (!foundRef) {
            if (!current_trait_args_.empty()) {
                chosenRef = TraitRef{chosen, current_trait_args_};
            } else {
                std::vector<TypePtr> selfArgs;
                for (const TypePtr& tp : chosen->resolved_type_params) {
                    selfArgs.push_back(tp);
                }
                chosenRef = TraitRef{chosen, selfArgs};
            }
        }
    } else if (te->qualified) {
        chosen = res_.traits[te->trait_name];
        if (!findAssocType(chosen, assoc, &chosenIdx)) {
            fail(te->loc, "trait '" + chosen->name + "' has no associated type '" + assoc + "'");
        }
        chosenRef = TraitRef{chosen, qualifiedArgs};
        if (base->kind == TypeKind::TypeParam || base->kind == TypeKind::Projection) {
            bool bounded = false;
            for (const TraitRef& b : base->bounds) {
                if (b.trait == chosen && traitArgsEqual(b.args, qualifiedArgs)) {
                    bounded = true;
                    chosenRef = b;
                    break;
                }
            }
            if (!bounded) {
                std::string what = base->kind == TypeKind::TypeParam
                                       ? ("type parameter '" + base->name + "'")
                                       : ("type '" + typeToString(base) + "'");
                fail(te->loc, what + " is not bounded by trait '" + chosen->name +
                                  "' required for projection '<" + typeToString(base) +
                                  " as " + chosen->name + ">::" + assoc + "'");
            }
        }
    } else if (base->kind == TypeKind::TypeParam ||
               base->kind == TypeKind::Projection) {
        std::vector<TraitRef> candidates;
        for (const TraitRef& b : base->bounds) {
            int idx = -1;
            if (findAssocType(b.trait, assoc, &idx)) {
                bool duplicate = false;
                for (const TraitRef& c : candidates) {
                    if (c.trait == b.trait && traitArgsEqual(c.args, b.args)) {
                        duplicate = true;
                        break;
                    }
                }
                if (!duplicate) candidates.push_back(b);
                if (!chosen) {
                    chosen = b.trait;
                    chosenRef = b;
                    chosenIdx = idx;
                }
            }
        }
        if (candidates.empty()) {
            if (base->kind == TypeKind::TypeParam) {
                fail(te->loc, "type parameter '" + base->name +
                                  "' has no trait bound declaring associated type '" + assoc +
                                  "' (add a trait bound that declares it)");
            }
            fail(te->loc, "type '" + typeToString(base) +
                              "' has no trait bound declaring associated type '" + assoc +
                              "'");
        }
        if (candidates.size() > 1) {
            std::string what = base->kind == TypeKind::TypeParam
                                   ? ("type parameter '" + base->name + "'")
                                   : ("type '" + typeToString(base) + "'");
            fail(te->loc, "ambiguous associated type '" + assoc + "' for " + what +
                              " (declared by traits '" +
                              traitRefToString(candidates[0]) + "' and '" +
                              traitRefToString(candidates[1]) + "'); use '<" +
                              typeToString(base) +
                              " as Trait>::" + assoc + "'");
        }
    }
    AssocTypeDecl* ad = chosen ? findAssocType(chosen, assoc, &chosenIdx) : nullptr;
    std::vector<TraitRef> bounds;
    if (ad) bounds = ad->resolved_bounds;
    if (chosen && chosenRef.trait == chosen) {
        // Bind the declaring trait's `Self` and generic parameters inside the
        // associated type's own bounds (`type Item: Convert<T>`).
        bounds = substituteTraitRefs(bounds, chosen, chosenRef.args, base);
    }
    TypePtr proj = makeProjectionType(base, chosen, assoc, chosenIdx, bounds, te->loc,
                                      chosenRef.trait ? chosenRef.args
                                                      : std::vector<TypePtr>{});
    if (typesFinalized_) {
        return normalizeType(proj, true, te->loc);
    }
    return proj;
}

TypePtr Sema::resolveReturnTypeExpr(const TypeExprPtr& te,
                                   const std::unordered_map<std::string, TypePtr>& tparams,
                                   const SourceLoc& loc) {
    if (!te) return makePrimType(TypeKind::Unit);
    if (te->kind != TypeExpr::Kind::ImplTrait) return resolveTypeExpr(te, tparams, true);
    if (te->trait_bounds.empty()) {
        fail(te->loc, "impl Trait requires a trait bound");
    }
    if (te->trait_bounds.size() != 1) {
        fail(te->loc, "impl Trait return position supports a single trait bound");
    }
    const TraitBoundDecl& tb = te->trait_bounds[0];
    TraitRef ref = resolveTraitRef(tb.name, tb.args, tparams, te->loc,
                                   "in 'impl " + tb.name + "'");
    if (!traitsResolved_) {
        pendingDynChecks_.push_back({ref.trait, te->loc});
    } else {
        checkObjectSafety(ref.trait, te->loc);
    }
    TypePtr t = makeDynType(ref.trait, ref.args);
    t->impl_trait = true;
    return t;
}

TypePtr Sema::resolveTypeExpr(const TypeExprPtr& te,
                              const std::unordered_map<std::string, TypePtr>& tparams,
                              bool allow_never) {
    DepthGuard dg(*this, te->loc);
    if (!te) return makePrimType(TypeKind::Unit);
    if (te->kind == TypeExpr::Kind::ConstArg) {
        fail(te->loc, "const argument '" + std::to_string(te->const_value) +
                          "' is only allowed as a const generic argument");
    }
    if (te->kind == TypeExpr::Kind::ImplTrait) {
        fail(te->loc, "impl Trait is only supported in function parameter and return position");
    }
    if (te->kind == TypeExpr::Kind::Function) {
        std::vector<TypePtr> ps;
        for (auto& p : te->params) ps.push_back(resolveTypeExpr(p, tparams, false));
        TypePtr r = resolveTypeExpr(te->ret, tparams, true);
        return makeFunctionType(ps, r);
    }
    if (te->kind == TypeExpr::Kind::Pointer) {
        if (te->args.size() != 1) fail(te->loc, "raw pointer type expects a pointee type");
        TypePtr pointee = resolveTypeExpr(te->args[0], tparams, false);
        return makePointerType(pointee, te->name == "mut");
    }
    if (te->kind == TypeExpr::Kind::Projection) {
        return resolveProjectionType(te, tparams);
    }
    if (te->kind == TypeExpr::Kind::Dyn) {
        auto tit = res_.traits.find(te->name);
        if (tit == res_.traits.end()) {
            fail(te->loc, "unknown trait '" + te->name + "' in 'dyn " + te->name + "'");
        }
        // `dyn Trait<Args>`: validate the argument count up front; generic
        // traits are then rejected by the object-safety check.
        std::vector<TypePtr> dynArgs;
        for (const TypeExprPtr& ae : te->args) {
            dynArgs.push_back(resolveTypeExpr(ae, tparams, false));
        }
        if (dynArgs.size() != tit->second->type_params.size()) {
            fail(te->loc,
                 traitArityMessage(te->name, tit->second->type_params.size(),
                                   dynArgs.size()));
        }
        if (!traitsResolved_) {
            pendingDynChecks_.push_back({tit->second, te->loc});
        } else {
            checkObjectSafety(tit->second, te->loc);
        }
        return makeDynType(tit->second, dynArgs);
    }
    const std::string& name = te->name;
    auto pit = tparams.find(name);
    if (pit != tparams.end()) {
        if (!te->args.empty()) fail(te->loc, "type parameter '" + name + "' cannot take type arguments");
        return pit->second;
    }
    if (name == "Array") {
        if (te->args.size() != 1) {
            fail(te->loc, "type 'Array' expects 1 type argument, got " +
                              std::to_string(te->args.size()));
        }
        return makeArrayType(resolveTypeExpr(te->args[0], tparams, false));
    }
    // Built-in Box<T> is a prelude-like type: a user-declared struct, enum or
    // alias named `Box` shadows it for the whole program (this keeps existing
    // programs that define their own `struct Box<T>` working unchanged).
    if (name == "Box" && !res_.structs.count("Box") && !res_.enums.count("Box") &&
        !alias_decls_.count("Box")) {
        if (te->args.size() != 1) {
            fail(te->loc, "type 'Box' expects 1 type argument, got " +
                              std::to_string(te->args.size()));
        }
        return makeBoxType(resolveTypeExpr(te->args[0], tparams, false));
    }
    if (name == "Channel") {
        if (te->args.size() != 1) {
            fail(te->loc, "type 'Channel' expects 1 type argument, got " +
                              std::to_string(te->args.size()));
        }
        return makeChannelType(resolveTypeExpr(te->args[0], tparams, false));
    }
    if (name == "Iterator") {
        if (te->args.size() != 1) {
            fail(te->loc, "type 'Iterator' expects 1 type argument, got " +
                              std::to_string(te->args.size()));
        }
        return makeIteratorType(resolveTypeExpr(te->args[0], tparams, false));
    }
    if (name == "JoinHandle") {
        if (!te->args.empty()) fail(te->loc, "type 'JoinHandle' takes no type arguments");
        return makeJoinHandleType();
    }
    if (name == "Mutex" || name == "MutexGuard" || name == "RwLock" ||
        name == "RwReadGuard" || name == "RwWriteGuard") {
        if (te->args.size() != 1) {
            fail(te->loc, "type '" + name + "' expects 1 type argument, got " +
                              std::to_string(te->args.size()));
        }
        TypePtr inner = resolveTypeExpr(te->args[0], tparams, false);
        if (name == "Mutex") return makeMutexType(inner);
        if (name == "MutexGuard") return makeMutexGuardType(inner);
        if (name == "RwLock") return makeRwLockType(inner);
        if (name == "RwReadGuard") return makeRwReadGuardType(inner);
        return makeRwWriteGuardType(inner);
    }
    if (name == "Condvar") {
        if (!te->args.empty()) fail(te->loc, "type 'Condvar' takes no type arguments");
        return makeCondvarType();
    }
    if (name == "Once") {
        if (!te->args.empty()) fail(te->loc, "type 'Once' takes no type arguments");
        return makeOnceType();
    }
    {
        AtomicKind ak = AtomicKind::U32;
        if (atomicKindFromName(name, &ak)) {
            if (!te->args.empty()) {
                fail(te->loc, "type '" + name + "' takes no type arguments");
            }
            return makeAtomicType(ak);
        }
    }
    if (name == "Ordering") {
        if (!te->args.empty()) fail(te->loc, "type 'Ordering' takes no type arguments");
        return makeOrderingType();
    }
    if (name == "Map") {
        if (te->args.size() != 2) {
            fail(te->loc, "type 'Map' expects 2 type arguments, got " +
                              std::to_string(te->args.size()));
        }
        TypePtr k = resolveTypeExpr(te->args[0], tparams, false);
        TypePtr v = resolveTypeExpr(te->args[1], tparams, false);
        if (!isHashableType(k)) {
            fail(te->loc, "map key type must be Int, Float, Bool, or String (got " +
                              typeToString(k) + ")");
        }
        return makeMapType(k, v);
    }
    if (name == "Set") {
        if (te->args.size() != 1) {
            fail(te->loc, "type 'Set' expects 1 type argument, got " +
                              std::to_string(te->args.size()));
        }
        TypePtr elem = resolveTypeExpr(te->args[0], tparams, false);
        if (!isSetElementType(elem)) {
            fail(te->loc, "Set element type must be equality-comparable and cloneable (got " +
                              typeToString(elem) + ")");
        }
        return makeSetType(elem);
    }
    if (name == "Int" || name == "Float" || name == "Bool" || name == "String" ||
        name == "Unit" || name == "Never" || name == "Json") {
        if (!te->args.empty()) fail(te->loc, "type '" + name + "' takes no type arguments");
        return resolveTypeName(name, te->loc, tparams, allow_never);
    }
    auto sit = res_.structs.find(name);
    if (sit != res_.structs.end()) {
        StructDecl* sdef = sit->second;
        size_t nt = sdef->type_params.size();
        size_t nc = sdef->const_params.size();
        if (nc == 0) {
            checkTypeArity(name, te->args.size(), nt, te->loc);
        } else if (te->args.size() != nt + nc) {
            fail(te->loc, "type '" + name + "' expects " + std::to_string(nt) +
                              " type argument(s) and " + std::to_string(nc) +
                              " const argument(s), got " + std::to_string(te->args.size()));
        }
        std::vector<TypePtr> args;
        for (size_t i = 0; i < nt; ++i) {
            args.push_back(resolveTypeExpr(te->args[i], tparams, false));
        }
        std::vector<ConstVal> cargs;
        for (size_t i = 0; i < nc; ++i) {
            cargs.push_back(resolveConstArgExpr(te->args[nt + i],
                                                sdef->const_params[i].name, te->loc));
        }
        deferTypeBoundCheck(sdef->type_params, args, te->loc);
        return makeStructType(sdef, args, cargs);
    }
    auto eit = res_.enums.find(name);
    if (eit != res_.enums.end()) {
        checkTypeArity(name, te->args.size(), eit->second->type_params.size(), te->loc);
        std::vector<TypePtr> args;
        for (auto& a : te->args) args.push_back(resolveTypeExpr(a, tparams, false));
        deferTypeBoundCheck(eit->second->type_params, args, te->loc);
        return makeEnumType(eit->second, args);
    }
    if (alias_decls_.count(name)) {
        if (!te->args.empty()) fail(te->loc, "type alias '" + name + "' cannot take type arguments");
        return resolveAlias(name, te->loc);
    }
    if (res_.traits.count(name)) {
        fail(te->loc, "trait '" + name + "' cannot be used as a type; use 'dyn " + name + "'");
    }
    fail(te->loc, "unknown type '" + name + "'");
}

// ---------------------------------------------------------------------------
// Type relations
// ---------------------------------------------------------------------------

static bool typeVarOccurs(int id, const TypePtr& tIn) {
    TypePtr t = pruneType(tIn);
    if (!t) return false;
    if (t->kind == TypeKind::TypeVar) return t->var_id == id;
    if (t->kind == TypeKind::Projection) return typeVarOccurs(id, t->base);
    for (auto& a : t->args) if (typeVarOccurs(id, a)) return true;
    if (t->kind == TypeKind::Function && typeVarOccurs(id, t->ret)) return true;
    return false;
}

bool Sema::unify(const TypePtr& aIn, const TypePtr& bIn) {
    TypePtr a = pruneType(normalizeType(aIn, false, {}));
    TypePtr b = pruneType(normalizeType(bIn, false, {}));
    if (!a || !b) return false;
    if (a == b) return true;
    if (a->kind == TypeKind::TypeVar) {
        if (b->kind == TypeKind::TypeVar && a->var_id == b->var_id) return true;
        if (typeVarOccurs(a->var_id, b)) return false;
        a->var->binding = b;
        return true;
    }
    if (b->kind == TypeKind::TypeVar) {
        if (typeVarOccurs(b->var_id, a)) return false;
        b->var->binding = a;
        return true;
    }
    if (a->kind != b->kind) return false;
    switch (a->kind) {
        case TypeKind::Int:
        case TypeKind::Float:
        case TypeKind::Bool:
        case TypeKind::String:
        case TypeKind::Unit:
        case TypeKind::Never:
        case TypeKind::Json:
        case TypeKind::Range:
            return true;
        case TypeKind::Struct:
            if (a->sdef != b->sdef) return false;
            break;
        case TypeKind::Enum:
            if (a->edef != b->edef) return false;
            break;
        case TypeKind::TypeParam:
            return a->owner_id == b->owner_id && a->index == b->index;
        case TypeKind::Dyn:
            return a->tdef == b->tdef;
        case TypeKind::Projection:
            if (a->tdef != b->tdef || a->assoc_name != b->assoc_name) return false;
            return unify(a->base, b->base);
        case TypeKind::Array:
            if (a->args.size() != 1 || b->args.size() != 1) return false;
            return unify(a->args[0], b->args[0]);
        case TypeKind::Pointer:
            if (a->args.size() != 1 || b->args.size() != 1) return false;
            if (a->isMut != b->isMut) return false;
            return unify(a->args[0], b->args[0]);
        case TypeKind::Box:
            if (a->args.size() != 1 || b->args.size() != 1) return false;
            return unify(a->args[0], b->args[0]);
        case TypeKind::Channel:
            if (a->args.size() != 1 || b->args.size() != 1) return false;
            return unify(a->args[0], b->args[0]);
        case TypeKind::Iterator:
            if (a->args.size() != 1 || b->args.size() != 1) return false;
            return unify(a->args[0], b->args[0]);
        case TypeKind::JoinHandle:
        case TypeKind::Condvar:
        case TypeKind::Once:
            return true;
        case TypeKind::Atomic:
            return a->atomic_kind == b->atomic_kind;
        case TypeKind::Ordering:
            return true;
        case TypeKind::Mutex:
        case TypeKind::MutexGuard:
        case TypeKind::RwLock:
        case TypeKind::RwReadGuard:
        case TypeKind::RwWriteGuard:
            if (a->args.size() != 1 || b->args.size() != 1) return false;
            return unify(a->args[0], b->args[0]);
        case TypeKind::Map:
            if (a->args.size() != 2 || b->args.size() != 2) return false;
            return unify(a->args[0], b->args[0]) && unify(a->args[1], b->args[1]);
        case TypeKind::Set:
            if (a->args.size() != 1 || b->args.size() != 1) return false;
            return unify(a->args[0], b->args[0]);
        case TypeKind::Function: {
            if (a->args.size() != b->args.size()) return false;
            for (size_t i = 0; i < a->args.size(); ++i) {
                if (!unify(a->args[i], b->args[i])) return false;
            }
            return unify(a->ret, b->ret);
        }
        case TypeKind::TypeVar:
            return false;
    }
    if (a->kind == TypeKind::Struct || a->kind == TypeKind::Enum) {
        if (a->args.size() != b->args.size()) return false;
        for (size_t i = 0; i < a->args.size(); ++i) {
            if (!unify(a->args[i], b->args[i])) return false;
        }
        if (a->kind == TypeKind::Struct) {
            if (a->const_args.size() != b->const_args.size()) return false;
            for (size_t i = 0; i < a->const_args.size(); ++i) {
                if (!constValEqual(a->const_args[i], b->const_args[i])) return false;
            }
        }
        return true;
    }
    return true;
}

void Sema::requireAssignable(const TypePtr& expectedIn, const TypePtr& actualIn,
                             const SourceLoc& loc, const std::string& what) {
    TypePtr expected = pruneType(expectedIn);
    TypePtr actual = pruneType(actualIn);
    if (actual && actual->kind == TypeKind::Never) return;
    if (!unify(expected, actual)) {
        fail(loc, "type mismatch" + (what.empty() ? "" : " in " + what) +
                      ": expected " + typeToString(expected) + ", found " +
                      typeToString(actual));
    }
}

TypePtr Sema::joinTypes(const TypePtr& aIn, const TypePtr& bIn, const SourceLoc& loc) {
    TypePtr a = pruneType(aIn);
    TypePtr b = pruneType(bIn);
    if (a->kind == TypeKind::Never) return b;
    if (b->kind == TypeKind::Never) return a;
    if (!unify(a, b)) {
        fail(loc, "incompatible branch types: " + typeToString(a) + " and " +
                      typeToString(b));
    }
    return pruneType(a);
}

void Sema::requireResolved(const TypePtr& t, const SourceLoc& loc,
                           const std::string& context) {
    if (containsUnboundTypeVar(t)) {
        fail(loc, "cannot infer type" + (context.empty() ? "" : " for " + context));
    }
}

bool Sema::matchTypePattern(const TypePtr& patternIn, const TypePtr& concreteIn,
                            std::unordered_map<long long, TypePtr>& binds,
                            std::unordered_map<long long, ConstVal>* constBinds) {
    TypePtr pattern = pruneType(patternIn);
    TypePtr concrete = pruneType(concreteIn);
    if (!pattern || !concrete) return false;
    if (pattern->kind == TypeKind::TypeParam) {
        long long key = typeParamKey(pattern->owner_id, pattern->index);
        auto it = binds.find(key);
        if (it != binds.end()) return unify(it->second, concrete);
        binds[key] = concrete;
        return true;
    }
    if (pattern->kind == TypeKind::TypeVar) return unify(pattern, concrete);
    if (pattern->kind != concrete->kind) return false;
    switch (pattern->kind) {
        case TypeKind::Struct:
            if (pattern->sdef != concrete->sdef) return false;
            break;
        case TypeKind::Enum:
            if (pattern->edef != concrete->edef) return false;
            break;
        case TypeKind::Atomic:
            if (pattern->atomic_kind != concrete->atomic_kind) return false;
            break;
        case TypeKind::Array:
        case TypeKind::Box:
        case TypeKind::Map:
        case TypeKind::Set:
        case TypeKind::Pointer:
        case TypeKind::Channel:
        case TypeKind::Iterator:
        case TypeKind::Mutex:
        case TypeKind::MutexGuard:
        case TypeKind::RwLock:
        case TypeKind::RwReadGuard:
        case TypeKind::RwWriteGuard:
        case TypeKind::Function:
            break;
        case TypeKind::TypeParam:
            return false;
        case TypeKind::Dyn:
            if (pattern->tdef != concrete->tdef) return false;
            if (pattern->args.size() != concrete->args.size()) return false;
            for (size_t i = 0; i < pattern->args.size(); ++i) {
                if (!matchTypePattern(pattern->args[i], concrete->args[i], binds, constBinds)) {
                    return false;
                }
            }
            return true;
        case TypeKind::Projection:
            if (pattern->tdef != concrete->tdef ||
                pattern->assoc_name != concrete->assoc_name) {
                return false;
            }
            return matchTypePattern(pattern->base, concrete->base, binds, constBinds);
        default:
            return true;
    }
    if (pattern->args.size() != concrete->args.size()) return false;
    for (size_t i = 0; i < pattern->args.size(); ++i) {
        if (!matchTypePattern(pattern->args[i], concrete->args[i], binds, constBinds)) return false;
    }
    if (pattern->kind == TypeKind::Struct) {
        if (pattern->const_args.size() != concrete->const_args.size()) return false;
        for (size_t i = 0; i < pattern->const_args.size(); ++i) {
            const ConstVal& pc = pattern->const_args[i];
            const ConstVal& cc = concrete->const_args[i];
            if (pc.is_param) {
                if (!constBinds) {
                    if (!constValEqual(pc, cc)) return false;
                    continue;
                }
                long long key = constParamKey(pc.owner_id, pc.index);
                auto it = constBinds->find(key);
                if (it != constBinds->end()) {
                    if (!constValEqual(it->second, cc)) return false;
                } else {
                    (*constBinds)[key] = cc;
                }
            } else if (!constValEqual(pc, cc)) {
                return false;
            }
        }
    }
    if (pattern->kind == TypeKind::Function) {
        return matchTypePattern(pattern->ret, concrete->ret, binds, constBinds);
    }
    return true;
}

// True when `t` mentions the trait's abstract `Self` type (type parameter
// index 0 of the trait's owner id) anywhere in its structure.
static bool typeMentionsSelf(const TypePtr& tIn, TraitDecl* trait) {
    TypePtr t = pruneType(tIn);
    if (!t) return false;
    if (t->kind == TypeKind::TypeParam) {
        return t->owner_id == trait->owner_id && t->index == 0;
    }
    if (t->kind == TypeKind::Projection) return typeMentionsSelf(t->base, trait);
    for (auto& a : t->args) {
        if (typeMentionsSelf(a, trait)) return true;
    }
    if (t->kind == TypeKind::Function && typeMentionsSelf(t->ret, trait)) return true;
    return false;
}

// Object-safety checks performed when `dyn Trait` is named. The trait
// declaration itself is validated in registerTraits (no generic methods, every
// method takes self); here we additionally reject methods whose parameter or
// return types depend on Self, because a vtable slot cannot be specialized per
// concrete type at the call site.
void Sema::checkObjectSafety(TraitDecl* trait, const SourceLoc& loc) {
    if (!trait) return;
    // Generic traits (`trait Convert<T>`) are frozen as static-dispatch only:
    // a `dyn Convert<Int>` object would need a different vtable ABI per
    // instantiation. Reject them explicitly (see docs/SPEC_2.0_DELTA.md §8).
    if (!trait->type_params.empty()) {
        fail(loc, "trait '" + trait->name +
                      "' is not object safe: generic traits cannot be used as trait objects; "
                      "use a generic type parameter with a trait bound instead");
    }
    // A subtrait object must also satisfy the object-safety rules of every
    // supertrait: its method set and Self-dependent signatures are part of the
    // inherited contract even when dynamic calls only dispatch Sub's methods.
    for (const TraitRef& sref : trait->resolved_supertraits) {
        if (!sref.args.empty() || (sref.trait && !sref.trait->type_params.empty())) {
            fail(loc, "trait '" + trait->name +
                          "' is not object safe: generic supertrait '" +
                          traitRefToString(sref) +
                          "' cannot be used in a trait object; use a generic type parameter "
                          "with a trait bound instead");
        }
        checkObjectSafety(sref.trait, loc);
    }
    if (!trait->assoc_types.empty()) {
        fail(loc, "trait '" + trait->name + "' is not object safe: trait declares associated "
                  "type '" + trait->assoc_types[0].name + "'; associated types are not "
                  "supported in trait objects");
    }
    for (auto& mp : trait->methods) {
        FnDecl* m = mp.get();
        if (!m->type_params.empty()) {
            fail(loc, "trait '" + trait->name + "' is not object safe: method '" + m->name +
                          "' is generic; a trait object cannot dispatch to a generic method");
        }
        if (m->resolved_params.empty()) {
            fail(loc, "trait '" + trait->name + "' is not object safe: method '" + m->name +
                          "' is an associated function without self");
        }
        for (size_t i = 1; i < m->resolved_params.size(); ++i) {
            if (typeMentionsSelf(m->resolved_params[i], trait)) {
                fail(loc, "trait '" + trait->name + "' is not object safe: method '" +
                              m->name + "' parameter " + std::to_string(i + 1) +
                              " uses Self; only the self receiver may be Self");
            }
        }
        if (typeMentionsSelf(m->resolved_ret, trait)) {
            fail(loc, "trait '" + trait->name + "' is not object safe: method '" + m->name +
                          "' returns Self (or a type mentioning Self); a trait object cannot "
                          "dispatch to a method whose result type depends on the concrete type");
        }
    }
}

bool Sema::typeImplementsTrait(const TypePtr& concreteIn, TraitDecl* trait) {
    return typeImplementsTrait(concreteIn, TraitRef{trait, {}});
}

bool Sema::typeImplementsTrait(const TypePtr& concreteIn, const TraitRef& ref) {
    TraitDecl* trait = ref.trait;
    if (!trait) return false;
    TypePtr concrete = pruneType(concreteIn);
    if (!concrete) return false;
    if (concrete->kind == TypeKind::Projection) {
        concrete = pruneType(normalizeType(concrete, false, {}));
    }
    if (concrete->kind == TypeKind::Dyn) {
        // A trait object `dyn Trait` implements Trait dynamically, so generic
        // functions bounded by Trait can be instantiated with a trait object.
        if (concrete->tdef == trait && traitArgsEqual(concrete->args, ref.args)) {
            return true;
        }
        std::vector<TraitRef> supers;
        addTraitToBounds(supers, TraitRef{concrete->tdef, concrete->args}, concrete);
        for (const TraitRef& s : supers) {
            if (s.trait == trait && traitArgsEqual(s.args, ref.args)) return true;
        }
        return false;
    }
    if (concrete->kind == TypeKind::TypeParam ||
        concrete->kind == TypeKind::Projection) {
        for (const TraitRef& b : concrete->bounds) {
            if (b.trait == trait && traitArgsEqual(b.args, ref.args)) return true;
        }
        return false;
    }
    for (ImplInfo* impl : res_.trait_impls) {
        if (impl->trait != trait) continue;
        std::unordered_map<long long, TypePtr> binds;
        if (!matchTypePattern(impl->target, concrete, binds)) continue;
        // The impl's trait arguments must match the requested instantiation.
        if (impl->trait_args.size() != ref.args.size()) continue;
        bool traitArgsOk = true;
        for (size_t i = 0; i < impl->trait_args.size(); ++i) {
            TypePtr implArg = pruneType(substituteType(impl->trait_args[i], binds));
            if (!traitArgsEqual({implArg}, {ref.args[i]})) {
                traitArgsOk = false;
                break;
            }
        }
        if (!traitArgsOk) continue;
        bool boundsOk = true;
        for (auto& tp : impl->type_params) {
            auto bit = binds.find(typeParamKey(tp->owner_id, tp->index));
            if (bit == binds.end()) continue;
            TypePtr actual = pruneType(bit->second);
            for (const TraitRef& bound : tp->bounds) {
                if (!typeImplementsTrait(actual, bound)) {
                    boundsOk = false;
                    break;
                }
            }
            if (!boundsOk) break;
        }
        if (boundsOk) return true;
    }
    return false;
}

void Sema::deferTypeBoundCheck(const std::vector<TypeParamDecl>& params,
                               const std::vector<TypePtr>& args, const SourceLoc& loc) {
    bool anyBound = false;
    for (const auto& tp : params) anyBound = anyBound || !tp.bounds.empty();
    if (!anyBound) return;
    deferredTypeBoundChecks_.push_back(DeferredTypeBoundCheck{&params, args, loc});
}

void Sema::checkTypeParamBoundsNow(const std::vector<TypeParamDecl>& params,
                                   const std::vector<TypePtr>& args, const SourceLoc& loc) {
    std::vector<TypePtr> tps;
    std::unordered_map<std::string, TypePtr> scope;
    for (size_t i = 0; i < params.size(); ++i) {
        const TypeParamDecl& tp = params[i];
        TypePtr pt = makeTypeParamType(-1, static_cast<int>(i), tp.name);
        tps.push_back(pt);
        scope[tp.name] = pt;
    }
    for (size_t i = 0; i < params.size(); ++i) {
        const TypeParamDecl& tp = params[i];
        TypePtr pt = tps[i];
        for (const TraitBoundDecl& b : tp.bounds) {
            TraitRef ref = resolveTraitRef(b.name, b.args, scope,
                                           b.loc.file.empty() ? loc : b.loc,
                                           "in bound of type parameter '" + tp.name + "'");
            addTraitToTypeBounds(pt, ref);
        }
    }
    checkTraitBounds(tps, args, loc);
}

void Sema::flushDeferredTypeBounds() {
    for (auto& chk : deferredTypeBoundChecks_) {
        checkTypeParamBoundsNow(*chk.params, chk.args, chk.loc);
    }
    deferredTypeBoundChecks_.clear();
}

void Sema::checkTraitBounds(const std::vector<TypePtr>& typeParams,
                            const std::vector<TypePtr>& typeArgs,
                            const SourceLoc& loc) {
    // Substitute sibling type parameters inside the declared bounds so that
    // generic bounds such as `T: Convert<U>` are checked against the actual
    // type arguments at this call site.
    std::unordered_map<long long, TypePtr> subst;
    for (size_t i = 0; i < typeParams.size() && i < typeArgs.size(); ++i) {
        TypePtr tp = pruneType(typeParams[i]);
        if (tp->kind != TypeKind::TypeParam) continue;
        subst[typeParamKey(tp->owner_id, tp->index)] = typeArgs[i];
    }
    for (size_t i = 0; i < typeParams.size() && i < typeArgs.size(); ++i) {
        TypePtr tp = pruneType(typeParams[i]);
        TypePtr actual = pruneType(typeArgs[i]);
        if (actual->kind == TypeKind::TypeVar) {
            fail(loc, "cannot infer type parameter '" + tp->name + "'");
        }
        for (const TraitRef& rawBound : tp->bounds) {
            TraitRef bound = substTraitRefArgs(rawBound, subst);
            if (!typeImplementsTrait(actual, bound)) {
                fail(loc, "type '" + typeToString(actual) + "' does not implement trait '" +
                              traitRefToString(bound) + "' required by '" + tp->name + "'");
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Registration
// ---------------------------------------------------------------------------

void Sema::registerBuiltinTraits() {
    // Builtin `Allocator`: the global-allocator hook interface (SPEC §14.7).
    //
    //   trait Allocator {
    //       fn alloc(self, size: Int) -> *mut Bool
    //       fn dealloc(self, ptr: *mut Bool, size: Int)
    //   }
    //
    // H has no statics or mutable globals, so the runtime cannot own a global
    // allocator instance by itself. A `#[global_allocator]` factory function
    // constructs the allocator value at startup; the runtime keeps its 8-byte
    // value and passes it as `self` to these methods. `*mut Bool` is H's
    // 1-byte raw memory pointer (`ldrb`/`strb`); H has no `U8` type.
    // The runtime composes realloc as alloc-new + copy + dealloc-old, so the
    // hook interface needs only alloc/dealloc (see SPEC §14.7).
    auto tr = std::make_shared<TraitDecl>();
    tr->name = "Allocator";
    tr->loc = SourceLoc{};
    tr->owner_id = freshOwnerId();
    TypePtr selfType = makeTypeParamType(tr->owner_id, 0, "Self");
    selfType->bounds.push_back(TraitRef{tr.get(), {}});
    TypePtr bytePtr = makePointerType(makePrimType(TypeKind::Bool), true);
    auto addMethod = [&](const char* name, const std::vector<std::string>& paramNames,
                         const std::vector<TypePtr>& paramTypes, const TypePtr& ret) {
        auto fn = std::make_shared<FnDecl>();
        fn->name = name;
        fn->loc = SourceLoc{};
        fn->owner_id = tr->owner_id;
        fn->is_method = true;
        fn->is_self_method = true;
        fn->resolved_params = paramTypes;
        fn->resolved_ret = ret;
        for (size_t i = 0; i < paramNames.size(); ++i) {
            Param p;
            p.name = paramNames[i];
            p.is_self = i == 0;
            fn->params.push_back(std::move(p));
        }
        tr->methods.push_back(std::move(fn));
    };
    addMethod("alloc", {"self", "size"},
              {selfType, makePrimType(TypeKind::Int)}, bytePtr);
    addMethod("dealloc", {"self", "ptr", "size"},
              {selfType, bytePtr, makePrimType(TypeKind::Int)},
              makePrimType(TypeKind::Unit));
    res_.allocator_trait = tr;
    res_.traits[tr->name] = tr.get();
}

void Sema::preregisterTraitNames() {
    // Traits are named types too: reserve their names before struct/enum/alias
    // registration so fields and aliases may mention `dyn Trait` regardless of
    // declaration order, and so duplicate type names are diagnosed uniformly.
    for (auto& tp : prog_.traits) {
        TraitDecl* t = tp.get();
        if (isReservedTypeName(t->name)) {
            fail(t->loc, "trait name '" + t->name + "' is reserved");
        }
        if (res_.traits.count(t->name)) {
            fail(t->loc, "duplicate type name '" + t->name + "'");
        }
        res_.traits[t->name] = t;
    }
}

void Sema::registerTypes() {
    for (auto& sp : prog_.structs) {
        StructDecl* d = sp.get();
        if (d->reprC && d->reprPacked) {
            fail(d->loc, "conflicting representation hints: 'C' and 'packed'");
        }
        if (d->reprPacked && d->reprAlign > 0) {
            fail(d->loc, "conflicting representation hints: 'packed' and 'align'");
        }
        if (d->reprAlign > 0 && (d->reprAlign & (d->reprAlign - 1)) != 0) {
            fail(d->loc, "repr(align(N)) requires a positive power-of-two alignment");
        }
        if (isReservedTypeName(d->name)) {
            fail(d->loc, "type name '" + d->name + "' is reserved");
        }
        if (res_.structs.count(d->name) || res_.enums.count(d->name) ||
            alias_decls_.count(d->name) || res_.traits.count(d->name)) {
            fail(d->loc, "duplicate type name '" + d->name + "'");
        }
        std::unordered_set<std::string> tpNames;
        for (auto& tp : d->type_params) {
            if (isReservedTypeName(tp.name)) {
                fail(tp.loc, "type parameter name '" + tp.name + "' is reserved");
            }
            if (!tpNames.insert(tp.name).second) {
                fail(tp.loc, "duplicate type parameter '" + tp.name + "'");
            }
        }
        validateConstParams(d->const_params, d->type_params, 0, "struct '" + d->name + "'");
        d->owner_id = freshOwnerId();
        d->type_param_count = static_cast<int>(d->type_params.size());
        res_.structs[d->name] = d;
    }
    for (auto& ep : prog_.enums) {
        EnumDecl* d = ep.get();
        if (d->reprC || d->reprPacked || d->reprAlign > 0) {
            fail(d->loc, "repr attributes are only supported on structs (not enums)");
        }
        if (isReservedTypeName(d->name)) {
            fail(d->loc, "type name '" + d->name + "' is reserved");
        }
        if (res_.structs.count(d->name) || res_.enums.count(d->name) ||
            alias_decls_.count(d->name) || res_.traits.count(d->name)) {
            fail(d->loc, "duplicate type name '" + d->name + "'");
        }
        if (d->variants.empty()) fail(d->loc, "enum '" + d->name + "' must have at least one variant");
        if (!d->const_params.empty()) {
            fail(d->loc, "const generic parameters are only supported on structs, functions, "
                         "methods and impl blocks");
        }
        std::unordered_set<std::string> tpNames;
        for (auto& tp : d->type_params) {
            if (isReservedTypeName(tp.name)) {
                fail(tp.loc, "type parameter name '" + tp.name + "' is reserved");
            }
            if (!tpNames.insert(tp.name).second) {
                fail(tp.loc, "duplicate type parameter '" + tp.name + "'");
            }
        }
        std::unordered_set<std::string> variantNames;
        for (auto& v : d->variants) {
            if (!variantNames.insert(v.name).second) {
                fail(v.loc, "duplicate enum variant '" + v.name + "'");
            }
        }
        d->owner_id = freshOwnerId();
        d->type_param_count = static_cast<int>(d->type_params.size());
        res_.enums[d->name] = d;
    }
    for (auto& ap : prog_.aliases) {
        TypeAliasDecl* d = ap.get();
        if (isReservedTypeName(d->name)) {
            fail(d->loc, "type alias name '" + d->name + "' is reserved");
        }
        if (res_.structs.count(d->name) || res_.enums.count(d->name) ||
            alias_decls_.count(d->name) || res_.traits.count(d->name)) {
            fail(d->loc, "duplicate type name '" + d->name + "'");
        }
        alias_decls_[d->name] = d;
        alias_state_[d->name] = 0;
    }
}

void Sema::registerAliases() {
    // Aliases are resolved lazily by resolveAlias.
}

void Sema::resolveStructFields(StructDecl* d) {
    std::unordered_map<std::string, TypePtr> scope;
    for (size_t i = 0; i < d->type_params.size(); ++i) {
        scope[d->type_params[i].name] = makeTypeParamType(d->owner_id, static_cast<int>(i),
                                                          d->type_params[i].name);
    }
    auto savedConst = current_const_params_;
    current_const_params_.clear();
    for (size_t i = 0; i < d->const_params.size(); ++i) {
        ConstVal cv;
        cv.is_param = true;
        cv.owner_id = d->owner_id;
        cv.index = static_cast<int>(i);
        current_const_params_[d->const_params[i].name] = cv;
    }
    std::unordered_set<std::string> names;
    for (auto& f : d->fields) {
        if (!names.insert(f.name).second) {
            fail(f.loc, "duplicate field '" + f.name + "' in struct '" + d->name + "'");
        }
        d->resolved_field_types.push_back(resolveTypeExpr(f.type, scope, false));
    }
    current_const_params_ = savedConst;
}

void Sema::resolveEnumFields(EnumDecl* d) {
    std::unordered_map<std::string, TypePtr> scope;
    for (size_t i = 0; i < d->type_params.size(); ++i) {
        scope[d->type_params[i].name] = makeTypeParamType(d->owner_id, static_cast<int>(i),
                                                          d->type_params[i].name);
    }
    for (auto& v : d->variants) {
        for (auto& ft : v.field_types) {
            v.resolved_types.push_back(resolveTypeExpr(ft, scope, false));
        }
    }
}

void Sema::resolveTypeDefinitions() {
    for (auto& sp : prog_.structs) resolveStructFields(sp.get());
    for (auto& ep : prog_.enums) resolveEnumFields(ep.get());
    // Resolve every alias eagerly so recursive aliases are diagnosed even when
    // they are never referenced.
    for (auto& ap : prog_.aliases) resolveAlias(ap->name, ap->loc);
}

// Forward references between type declarations can make a `Set<T>` field's
// element type look unresolved while that declaration is being resolved.
// Once every struct/enum field and alias has been resolved, re-validate every
// `Set<T>` that appears in the declared types so unsupported elements
// (functions, iterators, sync/atomic handles, uncomparable aggregates, ...)
// are always rejected at compile time with a clear diagnostic.
void Sema::validateSetElementTypes() {
    std::function<void(const TypePtr&, const SourceLoc&, const std::string&, int)> checkType =
        [&](const TypePtr& tIn, const SourceLoc& loc, const std::string& what, int depth) {
            if (depth > 128) return;
            TypePtr t = pruneType(tIn);
            if (!t) return;
            if (t->kind == TypeKind::Set && !t->args.empty()) {
                if (!isSetElementType(t->args[0])) {
                    fail(loc, "Set element type must be equality-comparable and cloneable (got " +
                                  typeToString(t->args[0]) + ") in " + what);
                }
            }
            for (auto& a : t->args) checkType(a, loc, what, depth + 1);
            if (t->kind == TypeKind::Function && t->ret) checkType(t->ret, loc, what, depth + 1);
        };
    for (auto& sp : prog_.structs) {
        for (auto& ft : sp->resolved_field_types) {
            checkType(ft, sp->loc, "struct '" + sp->name + "'", 0);
        }
    }
    for (auto& ep : prog_.enums) {
        for (auto& v : ep->variants) {
            for (auto& ft : v.resolved_types) {
                checkType(ft, ep->loc, "enum '" + ep->name + "'", 0);
            }
        }
    }
    for (auto& ap : prog_.aliases) {
        if (ap->resolved_type) {
            checkType(ap->resolved_type, ap->loc, "type alias '" + ap->name + "'", 0);
        }
    }
}

void Sema::checkRecursiveTypes() {
    // Collect all type definitions that participate in value containment.
    std::unordered_map<void*, int> state;
    std::function<void(void*, std::vector<void*>&)> visit;
    std::function<void(const TypePtr&, std::vector<void*>&)> collect;

    collect = [&](const TypePtr& tIn, std::vector<void*>& out) {
        TypePtr t = pruneType(tIn);
        if (!t) return;
        // Box<T> is a heap indirection: it breaks value containment, so a type
        // that only reaches itself through Box<T> has a finite layout and is
        // allowed (e.g. `struct Node { next: Option<Box<Node>> }`). Iterator<T>
        // is likewise an opaque heap state-machine pointer whose layout does
        // not contain T, so it does not contribute to value containment either.
        // Everything else (direct fields, enum payloads, arrays, maps,
        // Option/Result without Box, builtin IterPair/Indexed, aliases to
        // those) still counts as by-value containment and is rejected below.
        if (t->kind == TypeKind::Box || t->kind == TypeKind::Iterator ||
            t->kind == TypeKind::Mutex || t->kind == TypeKind::MutexGuard ||
            t->kind == TypeKind::RwLock || t->kind == TypeKind::RwReadGuard ||
            t->kind == TypeKind::RwWriteGuard || t->kind == TypeKind::Condvar ||
            t->kind == TypeKind::Once || t->kind == TypeKind::Pointer ||
            t->kind == TypeKind::Atomic) {
            return;
        }
        if (t->kind == TypeKind::Projection) {
            collect(t->base, out);
            return;
        }
        if (t->kind == TypeKind::Struct) {
            if (t->sdef) out.push_back(t->sdef);
        } else if (t->kind == TypeKind::Enum) {
            if (t->edef && !t->edef->builtin) out.push_back(t->edef);
        }
        for (auto& a : t->args) collect(a, out);
        if (t->kind == TypeKind::Function) collect(t->ret, out);
    };

    visit = [&](void* node, std::vector<void*>& stack) {
        int& st = state[node];
        if (st == 1) {
            SourceLoc loc;
            for (auto& sp : prog_.structs) if ((void*)sp.get() == node) loc = sp->loc;
            for (auto& ep : prog_.enums) if ((void*)ep.get() == node) loc = ep->loc;
            fail(loc, "recursive value type is not supported (break the cycle with Box<T>)");
        }
        if (st == 2) return;
        st = 1;
        std::vector<void*> deps;
        for (auto& sp : prog_.structs) {
            if ((void*)sp.get() == node) {
                for (auto& ft : sp->resolved_field_types) collect(ft, deps);
            }
        }
        for (auto& sp : res_.owned_structs) {
            if ((void*)sp.get() == node) {
                for (auto& ft : sp->resolved_field_types) collect(ft, deps);
            }
        }
        for (auto& ep : prog_.enums) {
            if ((void*)ep.get() == node) {
                for (auto& v : ep->variants)
                    for (auto& ft : v.resolved_types) collect(ft, deps);
            }
        }
        for (void* d : deps) {
            if (state[d] == 1) {
                SourceLoc loc;
                for (auto& sp : prog_.structs) if ((void*)sp.get() == node) loc = sp->loc;
                for (auto& ep : prog_.enums) if ((void*)ep.get() == node) loc = ep->loc;
                fail(loc, "recursive value type is not supported (break the cycle with Box<T>)");
            }
            if (state[d] == 0) visit(d, stack);
        }
        st = 2;
        stack.push_back(node);
    };

    std::vector<void*> order;
    for (auto& sp : prog_.structs) if (!state[(void*)sp.get()]) visit(sp.get(), order);
    for (auto& sp : res_.owned_structs) if (!state[(void*)sp.get()]) visit(sp.get(), order);
    for (auto& ep : prog_.enums) if (!state[(void*)ep.get()]) visit(ep.get(), order);
}

void Sema::registerTraits() {
    // Pass 1: register every trait's owner id and associated type declarations
    // (including bound traits) so method signatures in any trait can refer to
    // projections declared by any other trait.
    for (auto& tp : prog_.traits) {
        TraitDecl* t = tp.get();
        if (res_.structs.count(t->name) || res_.enums.count(t->name) ||
            alias_decls_.count(t->name)) {
            fail(t->loc, "duplicate type name '" + t->name + "'");
        }
        t->owner_id = freshOwnerId();
        if (!t->const_params.empty()) {
            fail(t->loc, "const generic parameters are only supported on structs, functions, "
                         "methods and impl blocks");
        }
        // Resolve generic trait parameters. `Self` is index 0 of the trait's
        // owner id; generic parameters are indices 1..N.
        TypePtr selfType = makeTypeParamType(t->owner_id, 0, "Self");
        std::unordered_map<std::string, TypePtr> traitScope;
        traitScope["Self"] = selfType;
        std::unordered_set<std::string> traitParamNames;
        traitParamNames.insert("Self");
        for (size_t i = 0; i < t->type_params.size(); ++i) {
            const TypeParamDecl& gtp = t->type_params[i];
            if (isReservedTypeName(gtp.name)) {
                fail(gtp.loc, "type parameter name '" + gtp.name + "' is reserved");
            }
            if (!traitParamNames.insert(gtp.name).second) {
                fail(gtp.loc, "duplicate type parameter '" + gtp.name + "'");
            }
            TypePtr pt = makeTypeParamType(t->owner_id, 1 + static_cast<int>(i), gtp.name);
            t->resolved_type_params.push_back(pt);
            traitScope[gtp.name] = pt;
        }
        for (size_t i = 0; i < t->type_params.size(); ++i) {
            const TypeParamDecl& gtp = t->type_params[i];
            TypePtr pt = t->resolved_type_params[i];
            for (const TraitBoundDecl& b : gtp.bounds) {
                TraitRef ref = resolveTraitRef(
                    b.name, b.args, traitScope, b.loc,
                    "in bound of type parameter '" + gtp.name + "'");
                addTraitToTypeBounds(pt, ref);
            }
        }
        std::unordered_set<std::string> assocNames;
        for (auto& a : t->assoc_types) {
            if (!assocNames.insert(a.name).second) {
                fail(a.loc, "duplicate associated type '" + a.name + "' in trait '" +
                                t->name + "'");
            }
            for (const TraitBoundDecl& b : a.bounds) {
                TraitRef ref = resolveTraitRef(
                    b.name, b.args, traitScope, b.loc,
                    "in bound of associated type '" + a.name + "'");
                addTraitToBounds(a.resolved_bounds, ref, selfType);
            }
        }
        res_.traits[t->name] = t;
    }
    // Resolve supertraits after all trait names are known, then reject cycles.
    for (auto& tp : prog_.traits) {
        TraitDecl* t = tp.get();
        TypePtr selfType = makeTypeParamType(t->owner_id, 0, "Self");
        std::unordered_map<std::string, TypePtr> traitScope;
        traitScope["Self"] = selfType;
        for (size_t i = 0; i < t->type_params.size() &&
                           i < t->resolved_type_params.size(); ++i) {
            traitScope[t->type_params[i].name] = t->resolved_type_params[i];
        }
        for (const TraitBoundDecl& sb : t->supertraits) {
            auto it = res_.traits.find(sb.name);
            if (it == res_.traits.end()) {
                fail(t->loc, "unknown supertrait '" + sb.name + "' of trait '" + t->name + "'");
            }
            TraitRef ref = resolveTraitRef(sb.name, sb.args, traitScope, sb.loc);
            bool duplicate = false;
            for (const TraitRef& existing : t->resolved_supertraits) {
                if (existing.trait == ref.trait && traitArgsEqual(existing.args, ref.args)) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate) t->resolved_supertraits.push_back(ref);
        }
    }
    {
        std::unordered_map<TraitDecl*, int> state;  // 0 unvisited, 1 visiting, 2 done
        std::function<void(TraitDecl*)> visit = [&](TraitDecl* t) {
            state[t] = 1;
            for (const TraitRef& sref : t->resolved_supertraits) {
                TraitDecl* sup = sref.trait;
                if (state[sup] == 1) {
                    fail(sup->loc, "cyclic supertrait relationship involving trait '" +
                                       sup->name + "'");
                }
                if (state[sup] == 0) visit(sup);
            }
            state[t] = 2;
        };
        for (auto& tp : prog_.traits) {
            if (state[tp.get()] == 0) visit(tp.get());
        }
    }
    // Pass 2: resolve method signatures, including method-level generic
    // parameters (`fn map<U: Show>(...)`) and `Self::Assoc` projections.
    for (auto& tp : prog_.traits) {
        TraitDecl* t = tp.get();
        TypePtr selfType = makeTypeParamType(t->owner_id, 0, "Self");
        // `Self` is known to implement its own trait; this lets default method
        // bodies call other methods of the same trait on `self`.
        std::vector<TypePtr> selfTraitArgs;
        for (const TypePtr& pt : t->resolved_type_params) selfTraitArgs.push_back(pt);
        addTraitToTypeBounds(selfType, TraitRef{t, selfTraitArgs}, selfType);
            std::unordered_map<std::string, TypePtr> tscope;
            tscope["Self"] = selfType;
            for (size_t i = 0; i < t->type_params.size() &&
                               i < t->resolved_type_params.size(); ++i) {
                tscope[t->type_params[i].name] = t->resolved_type_params[i];
            }
            for (auto& a : t->assoc_types) {
                if (a.default_type) {
                    // Validate the default in the trait's own scope. The impl
                    // resolves the raw expression again with `Self` bound to
                    // its concrete target type.
                    (void)resolveTypeExpr(a.default_type, tscope, false);
                }
            }
        std::unordered_set<std::string> methodNames;
        for (auto& mp : t->methods) {
            FnDecl* m = mp.get();
            if (m->is_async) {
                fail(m->loc, "async methods are not supported yet; use an async free function");
            }
            if (!m->const_params.empty()) {
                fail(m->loc, "const generic parameters are not supported on trait methods");
            }
            if (!methodNames.insert(m->name).second) {
                fail(m->loc, "duplicate method '" + m->name + "' in trait '" + t->name + "'");
            }
            if (m->params.empty() || !m->params[0].is_self) {
                fail(m->loc, "trait method '" + m->name + "' must take self as its first parameter");
            }
            std::unordered_map<std::string, TypePtr> mscope = tscope;
            std::unordered_set<std::string> tpNames;
            tpNames.insert("Self");
            for (const auto& gtp : t->type_params) tpNames.insert(gtp.name);
            std::vector<TypePtr> methodTps;
            for (size_t ti = 0; ti < m->type_params.size(); ++ti) {
                const TypeParamDecl& mtp = m->type_params[ti];
                if (isReservedTypeName(mtp.name)) {
                    fail(mtp.loc, "type parameter name '" + mtp.name + "' is reserved");
                }
                if (!tpNames.insert(mtp.name).second) {
                    fail(mtp.loc, "duplicate type parameter '" + mtp.name + "'");
                }
                TypePtr pt = makeTypeParamType(
                    t->owner_id,
                    1 + static_cast<int>(t->type_params.size()) + static_cast<int>(ti),
                    mtp.name);
                for (const TraitBoundDecl& b : mtp.bounds) {
                    TraitRef ref = resolveTraitRef(b.name, b.args, tscope, b.loc);
                    addTraitToTypeBounds(pt, ref);
                }
                methodTps.push_back(pt);
                mscope[mtp.name] = pt;
            }
            std::unordered_set<std::string> paramNames;
            std::vector<TypePtr> pts;
            for (size_t i = 0; i < m->params.size(); ++i) {
                const Param& p = m->params[i];
                if (i == 0) {
                    if (!p.is_self) fail(p.loc, "expected self as first parameter");
                    pts.push_back(selfType);
                } else {
                    if (p.is_self) fail(p.loc, "self must be the first parameter");
                    if (!p.type) fail(p.loc, "parameter '" + p.name + "' needs a type annotation");
                    pts.push_back(resolveTypeExpr(p.type, mscope, false));
                }
                if (!paramNames.insert(p.name).second) {
                    fail(p.loc, "duplicate parameter '" + p.name + "'");
                }
            }
            m->resolved_params = pts;
            m->resolved_ret = m->ret_type ? resolveReturnTypeExpr(m->ret_type, mscope, m->ret_type->loc)
                                          : makePrimType(TypeKind::Unit);
            m->is_method = true;
            m->is_self_method = true;
            m->owner_id = t->owner_id;
            m->resolved_type_params = methodTps;
            m->type_param_count = static_cast<int>(methodTps.size());
        }
    }
    // All trait signatures are now resolved; validate every earlier `dyn
    // Trait` mention (struct/enum fields, aliases, trait method signatures).
    traitsResolved_ = true;
    auto pending = std::move(pendingDynChecks_);
    pendingDynChecks_.clear();
    for (auto& pc : pending) checkObjectSafety(pc.first, pc.second);
}

void Sema::resolveFunctionSignature(FnDecl* fn, const std::string& what) {
    std::unordered_map<std::string, TypePtr> scope;
    std::unordered_set<std::string> tpNames;
    std::vector<TypePtr> tps;
    for (size_t i = 0; i < fn->type_params.size(); ++i) {
        const TypeParamDecl& tp = fn->type_params[i];
        if (isReservedTypeName(tp.name)) {
            fail(tp.loc, "type parameter name '" + tp.name + "' is reserved");
        }
        if (!tpNames.insert(tp.name).second) {
            fail(tp.loc, "duplicate type parameter '" + tp.name + "'");
        }
        TypePtr pt = makeTypeParamType(fn->owner_id, static_cast<int>(i), tp.name);
        fn->resolved_type_params.push_back(pt);
        tps.push_back(pt);
        scope[tp.name] = pt;
    }
    validateConstParams(fn->const_params, fn->type_params, fn->owner_id,
                        "function '" + fn->name + "'");
    auto savedConst = current_const_params_;
    current_const_params_.clear();
    for (size_t i = 0; i < fn->const_params.size(); ++i) {
        ConstVal cv;
        cv.is_param = true;
        cv.owner_id = fn->owner_id;
        cv.index = static_cast<int>(i);
        current_const_params_[fn->const_params[i].name] = cv;
    }
    for (size_t i = 0; i < fn->type_params.size(); ++i) {
        const TypeParamDecl& tp = fn->type_params[i];
        for (const TraitBoundDecl& b : tp.bounds) {
            TraitRef ref = resolveTraitRef(b.name, b.args, scope,
                                           b.loc.file.empty() ? tp.loc : b.loc);
            addTraitToTypeBounds(tps[i], ref);
        }
    }
    std::unordered_set<std::string> paramNames;
    for (const Param& p : fn->params) {
        if (p.is_self) fail(p.loc, "self is only allowed in methods");
        if (!p.type) fail(p.loc, "parameter '" + p.name + "' needs a type annotation");
        if (!paramNames.insert(p.name).second) {
            fail(p.loc, "duplicate parameter '" + p.name + "'");
        }
        fn->resolved_params.push_back(resolveTypeExpr(p.type, scope, false));
    }
    for (auto& cp : fn->const_params) {
        if (paramNames.count(cp.name)) {
            fail(cp.loc, "const generic parameter '" + cp.name +
                             "' conflicts with a function parameter of the same name");
        }
    }
    fn->resolved_ret = fn->ret_type ? resolveReturnTypeExpr(fn->ret_type, scope, fn->ret_type->loc)
                                    : makePrimType(TypeKind::Unit);
    current_const_params_ = savedConst;
    fn->type_param_count = static_cast<int>(fn->type_params.size());
    if (fn->name == "main") {
        if (!fn->params.empty()) fail(fn->loc, "main() cannot take parameters");
        if (!fn->type_params.empty() || !fn->const_params.empty())
            fail(fn->loc, "main() cannot be generic");
        TypePtr r = pruneType(fn->resolved_ret);
        if (r->kind != TypeKind::Unit && r->kind != TypeKind::Int) {
            fail(fn->loc, "main() must return Unit or Int");
        }
    }
    (void)what;
}

void Sema::registerFunctions() {
    for (auto& fp : prog_.functions) {
        FnDecl* fn = fp.get();
        if ((builtin_funcs_.count(fn->name) && !fn->is_extern) || fn->name == "PI") {
            fail(fn->loc, "cannot redefine builtin '" + fn->name + "'");
        }
        if (res_.functions.count(fn->name)) {
            fail(fn->loc, "duplicate function '" + fn->name + "'");
        }
        fn->owner_id = freshOwnerId();
        resolveFunctionSignature(fn, "function '" + fn->name + "'");
        // `#[link_name = "symbol"]` (FFI symbol mapping): only on extern
        // declarations, at most once, with a single non-empty string literal.
        // Target-independent validation lives here; the backend validates the
        // referenced C symbol and ABI against the selected target.
        if (fn->linkName.count > 0) {
            if (!fn->is_extern) {
                fail(fn->linkName.loc,
                     "attribute '#[link_name]' is only supported on extern functions");
            }
            if (fn->linkName.count > 1) {
                fail(fn->linkName.loc, "duplicate '#[link_name]' attribute");
            }
            if (!fn->linkName.stringValue) {
                fail(fn->linkName.loc,
                     "attribute '#[link_name]' requires a string literal argument: "
                     "#[link_name = \"symbol\"]");
            }
            if (fn->linkName.value.empty()) {
                fail(fn->linkName.loc, "#[link_name] symbol must not be empty");
            }
        }
        if (fn->is_extern) {
            if (fn->name == "main") fail(fn->loc, "main() cannot be declared extern");
            if (!fn->type_params.empty() || !fn->const_params.empty())
                fail(fn->loc, "extern functions cannot be generic");
            if (fn->body) fail(fn->loc, "extern functions cannot have a body");
            // Explicit ABI strings: known names are validated here; whether an
            // ABI applies to the selected target is diagnosed by the backend
            // (the front end does not know the target, so `check` accepts
            // target-specific ABIs and cross-compilation works).
            if (fn->extern_abi != "C" && fn->extern_abi != "aapcs64" &&
                fn->extern_abi != "sysv" && fn->extern_abi != "win64") {
                fail(fn->loc, "unknown extern ABI '" + fn->extern_abi +
                                  "' (supported: \"C\", \"aapcs64\", \"sysv\", \"win64\")");
            }
            // Win64 is not available on any current target: Linux targets use
            // AAPCS64/SysV and x86_64-windows FFI is not implemented yet.
            if (fn->extern_abi == "win64") {
                fail(fn->loc,
                     "extern \"win64\" ABI is not supported yet: FFI is not supported by the "
                     "x86_64-windows target yet, and the Linux targets support \"C\"/\"aapcs64\" "
                     "(aarch64-linux) or \"C\"/\"sysv\" (x86_64-linux)");
            }
            for (auto& pt : fn->resolved_params) {
                TypePtr t = pruneType(pt);
                if (t->kind != TypeKind::Int && t->kind != TypeKind::Float &&
                    t->kind != TypeKind::Bool && t->kind != TypeKind::String) {
                    fail(fn->loc, "type '" + typeToString(t) +
                                      "' is not supported in extern function parameters "
                                      "(supported: Int, Float, Bool, String)");
                }
            }
            TypePtr rt = pruneType(fn->resolved_ret);
            if (rt->kind != TypeKind::Int && rt->kind != TypeKind::Float &&
                rt->kind != TypeKind::Bool && rt->kind != TypeKind::String &&
                rt->kind != TypeKind::Unit) {
                fail(fn->loc, "type '" + typeToString(rt) +
                                  "' is not supported as an extern function return type "
                                  "(supported: Int, Float, Bool, String, Unit)");
            }
        }
        res_.functions[fn->name] = fn;
        res_.top_functions.push_back(fn);
    }
}

void Sema::registerConsts() {
    for (auto& cp : prog_.consts) {
        ConstDecl* c = cp.get();
        if (builtin_funcs_.count(c->name) || c->name == "PI") {
            fail(c->loc, "cannot redefine builtin '" + c->name + "'");
        }
        if (res_.functions.count(c->name) || res_.consts.count(c->name)) {
            fail(c->loc, "duplicate value name '" + c->name + "'");
        }
        if (c->type_ann) {
            std::unordered_map<std::string, TypePtr> empty;
            c->resolved_type = resolveTypeExpr(c->type_ann, empty, false);
        }
        res_.consts[c->name] = c;
        const_state_[c] = 0;
    }
}

void Sema::registerImpls() {
    for (auto& ip : prog_.impls) {
        ImplDecl* d = ip.get();
        TraitDecl* savedTraitCtx = current_trait_ctx_;
        auto savedTraitArgs = current_trait_args_;
        auto savedConstParams = current_const_params_;
        auto info = std::make_unique<ImplInfo>();
        info->decl = d;
        info->owner_id = freshOwnerId();
        info->type_param_count = static_cast<int>(d->type_params.size());
        info->const_param_count = static_cast<int>(d->const_params.size());
        validateConstParams(d->const_params, d->type_params, info->owner_id,
                            "impl block");
        if (!d->const_params.empty() && !d->trait_name.empty()) {
            fail(d->loc, "const generic parameters are not supported on trait impls");
        }
        current_const_params_.clear();
        for (size_t i = 0; i < d->const_params.size(); ++i) {
            ConstVal cv;
            cv.is_param = true;
            cv.owner_id = info->owner_id;
            cv.index = static_cast<int>(i);
            current_const_params_[d->const_params[i].name] = cv;
        }

        std::unordered_map<std::string, TypePtr> tscope;
        std::unordered_set<std::string> tpNames;
        for (size_t i = 0; i < d->type_params.size(); ++i) {
            const TypeParamDecl& tp = d->type_params[i];
            if (isReservedTypeName(tp.name)) {
                fail(tp.loc, "type parameter name '" + tp.name + "' is reserved");
            }
            if (!tpNames.insert(tp.name).second) {
                fail(tp.loc, "duplicate type parameter '" + tp.name + "'");
            }
            TypePtr pt = makeTypeParamType(info->owner_id, static_cast<int>(i), tp.name);
            info->type_params.push_back(pt);
            tscope[tp.name] = pt;
        }
        for (size_t i = 0; i < d->type_params.size(); ++i) {
            const TypeParamDecl& tp = d->type_params[i];
            for (const TraitBoundDecl& b : tp.bounds) {
                TraitRef ref = resolveTraitRef(b.name, b.args, tscope,
                                               b.loc.file.empty() ? tp.loc : b.loc);
                addTraitToTypeBounds(info->type_params[i], ref);
            }
        }

        TypePtr target = resolveTypeExpr(d->target, tscope, false);
        for (size_t i = 0; i < d->const_params.size(); ++i) {
            bool used = false;
            if (target && target->kind == TypeKind::Struct) {
                for (auto& c : target->const_args) {
                    if (c.is_param && c.owner_id == info->owner_id &&
                        c.index == static_cast<int>(i)) {
                        used = true;
                        break;
                    }
                }
            }
            if (!used) {
                fail(d->const_params[i].loc, "const generic parameter '" +
                                                 d->const_params[i].name +
                                                 "' is not used in the impl target");
            }
        }
        info->target = target;
        if (target->kind == TypeKind::Struct) info->sdef = target->sdef;
        else if (target->kind == TypeKind::Enum) info->edef = target->edef;

        if (!d->trait_name.empty()) {
            auto tit = res_.traits.find(d->trait_name);
            if (tit == res_.traits.end()) fail(d->loc, "unknown trait '" + d->trait_name + "'");
            info->is_trait = true;
            info->trait = tit->second;
            current_trait_ctx_ = info->trait;
            // Resolve generic trait arguments (`impl Convert<Int> for Foo`).
            info->trait_args = resolveTraitRef(d->trait_name, d->trait_args, tscope,
                                               d->loc)
                                   .args;
            current_trait_args_ = info->trait_args;
            bool supported = false;
            if (info->sdef) supported = true;
            if (info->edef) {
                if (info->edef->builtin) {
                    fail(d->loc, "cannot implement traits for builtin type '" + info->edef->name + "'");
                }
                supported = true;
            }
            if (!info->sdef && !info->edef) {
                TypePtr t = pruneType(target);
                if (t->kind == TypeKind::Atomic || t->kind == TypeKind::Ordering) {
                    fail(d->loc, "cannot implement traits for builtin type '" +
                                     typeToString(t) + "'");
                }
                if (t->kind == TypeKind::Int || t->kind == TypeKind::Float ||
                    t->kind == TypeKind::Bool || t->kind == TypeKind::String ||
                    t->kind == TypeKind::Box) {
                    supported = true;
                }
            }
            if (!supported) {
                fail(d->loc, "trait impl target must be a struct, enum, or primitive type");
            }
            // Two impls of the same trait may coexist for the same target
            // type when their trait arguments are disjoint (for example
            // `impl Convert<Int> for Foo` and `impl Convert<String> for Foo`).
            // Reject impls whose target patterns and trait arguments overlap;
            // impl type parameters are treated as wildcards (conservative).
            auto patternOverlap = [](auto&& self, const TypePtr& aIn, const TypePtr& bIn,
                                     int ownerA, int ownerB) -> bool {
                TypePtr a = pruneType(aIn);
                TypePtr b = pruneType(bIn);
                if (!a || !b) return false;
                auto isVar = [&](const TypePtr& t) {
                    return t->kind == TypeKind::TypeParam &&
                           (t->owner_id == ownerA || t->owner_id == ownerB);
                };
                if (isVar(a) || isVar(b)) return true;
                if (a->kind != b->kind) return false;
                switch (a->kind) {
                    case TypeKind::Struct:
                        if (a->sdef != b->sdef) return false;
                        break;
                    case TypeKind::Enum:
                        if (a->edef != b->edef) return false;
                        break;
                    case TypeKind::Dyn:
                        if (a->tdef != b->tdef) return false;
                        break;
                    case TypeKind::Projection:
                        if (a->tdef != b->tdef || a->assoc_name != b->assoc_name) {
                            return false;
                        }
                        if (!self(self, a->base, b->base, ownerA, ownerB)) return false;
                        break;
                    case TypeKind::Atomic:
                        if (a->atomic_kind != b->atomic_kind) return false;
                        break;
                    default:
                        break;
                }
                if (a->args.size() != b->args.size()) return false;
                for (size_t i = 0; i < a->args.size(); ++i) {
                    if (!self(self, a->args[i], b->args[i], ownerA, ownerB)) return false;
                }
                if (a->kind == TypeKind::Function) {
                    if (!self(self, a->ret, b->ret, ownerA, ownerB)) return false;
                }
                return true;
            };
            for (ImplInfo* existing : res_.trait_impls) {
                if (existing->trait != info->trait) continue;
                if (!patternOverlap(patternOverlap, existing->target, target,
                                    existing->owner_id, info->owner_id)) {
                    continue;
                }
                bool traitOverlap = existing->trait_args.size() == info->trait_args.size();
                for (size_t i = 0; traitOverlap && i < info->trait_args.size(); ++i) {
                    if (!patternOverlap(patternOverlap, existing->trait_args[i],
                                        info->trait_args[i], existing->owner_id,
                                        info->owner_id)) {
                        traitOverlap = false;
                    }
                }
                if (!traitOverlap) continue;
                std::string traitDisplay = d->trait_name;
                if (!info->trait_args.empty()) {
                    traitDisplay += "<";
                    for (size_t i = 0; i < info->trait_args.size(); ++i) {
                        if (i) traitDisplay += ", ";
                        traitDisplay += typeToString(info->trait_args[i]);
                    }
                    traitDisplay += ">";
                }
                if (info->sdef) {
                    fail(d->loc, "trait '" + traitDisplay +
                                     "' is already implemented for '" + info->sdef->name +
                                     "'");
                }
                if (info->edef) {
                    fail(d->loc, "trait '" + traitDisplay +
                                     "' is already implemented for '" + info->edef->name +
                                     "'");
                }
                fail(d->loc, "trait '" + traitDisplay +
                                 "' is already implemented for this type");
            }
            // Associated type bindings: resolve names and types now; type
            // normalization and bound checks happen in finalizeTypesAndImpls
            // once every impl is registered.
            for (auto& b : d->assoc_types) {
                if (info->assoc_bindings.count(b.name)) {
                    fail(b.loc, "duplicate associated type '" + b.name +
                                    "' in impl of trait '" + info->trait->name + "'");
                }
                if (!findAssocType(info->trait, b.name)) {
                    fail(b.loc, "trait '" + info->trait->name + "' has no associated type '" +
                                    b.name + "'");
                }
                std::unordered_map<std::string, TypePtr> bscope = tscope;
                bscope["Self"] = target;
                for (size_t j = 0; j < info->trait->type_params.size() &&
                                   j < info->trait_args.size(); ++j) {
                    const std::string& pname = info->trait->type_params[j].name;
                    if (!bscope.count(pname)) bscope[pname] = info->trait_args[j];
                }
                info->assoc_bindings[b.name] = resolveTypeExpr(b.type, bscope, false);
                info->assoc_binding_locs[b.name] = b.loc;
                info->assoc_binding_order.push_back(b.name);
            }
            // Trait declarations may provide default associated types; an
            // impl that omits a binding inherits the default expression with
            // `Self` bound to the impl target.
            for (auto& a : info->trait->assoc_types) {
                if (info->assoc_bindings.count(a.name)) continue;
                if (!a.default_type) continue;
                std::unordered_map<std::string, TypePtr> defaultScope = tscope;
                defaultScope["Self"] = target;
                for (size_t j = 0; j < info->trait->type_params.size() &&
                                   j < info->trait_args.size(); ++j) {
                    defaultScope[info->trait->type_params[j].name] = info->trait_args[j];
                }
                info->assoc_bindings[a.name] =
                    resolveTypeExpr(a.default_type, defaultScope, false);
                info->assoc_binding_locs[a.name] = a.loc;
                info->assoc_binding_order.push_back(a.name);
            }
            for (auto& a : info->trait->assoc_types) {
                if (!info->assoc_bindings.count(a.name)) {
                    fail(d->loc, "trait impl for '" + info->trait->name +
                                     "' is missing associated type '" + a.name + "'");
                }
            }
        } else {
            current_trait_ctx_ = nullptr;
            current_trait_args_.clear();
            if (!d->assoc_types.empty()) {
                fail(d->assoc_types[0].loc,
                     "associated types are only allowed in trait impls");
            }
            if (!info->sdef && !info->edef) {
                fail(d->loc, "inherent impl target must be a struct or enum type");
            }
            if (info->edef && info->edef->builtin) {
                fail(d->loc, "cannot add inherent methods to builtin type '" + info->edef->name + "'");
            }
        }
        // Trait default methods: any trait method with a body that this impl
        // does not override is injected as an implicit impl method. The body is
        // deep-cloned so each impl gets its own copy checked and emitted with
        // `Self` and impl generics substituted for that target type.
        if (info->is_trait && info->trait) {
            std::unordered_set<std::string> provided;
            for (auto& mp : d->methods) provided.insert(mp->name);
            for (auto& tmp : info->trait->methods) {
                if (!tmp->body) continue;
                if (provided.count(tmp->name)) continue;
                d->methods.push_back(cloneTraitDefaultMethod(tmp));
            }
        }

        // Every impl type parameter must occur in the target type or in the
        // generic trait arguments (`impl<T> Convert<T> for Foo`).
        std::function<bool(const TypePtr&, int, int)> usesParam;
        usesParam = [&](const TypePtr& tIn, int owner, int index) -> bool {
            TypePtr t = pruneType(tIn);
            if (!t) return false;
            if (t->kind == TypeKind::TypeParam) return t->owner_id == owner && t->index == index;
            for (auto& a : t->args) if (usesParam(a, owner, index)) return true;
            if (t->kind == TypeKind::Function && usesParam(t->ret, owner, index)) return true;
            return false;
        };
        for (size_t i = 0; i < info->type_params.size(); ++i) {
            bool used = usesParam(target, info->owner_id, static_cast<int>(i));
            for (size_t j = 0; !used && j < info->trait_args.size(); ++j) {
                if (usesParam(info->trait_args[j], info->owner_id, static_cast<int>(i))) {
                    used = true;
                }
            }
            if (!used) {
                fail(d->type_params[i].loc,
                     "impl type parameter '" + d->type_params[i].name +
                         "' is not used in the impl target type");
            }
        }

        // Collect existing inherent methods for duplicate checking.
        std::vector<ImplInfo*> existingInherent;
        if (info->sdef) {
            auto it = res_.struct_impls.find(info->sdef);
            if (it != res_.struct_impls.end()) existingInherent = it->second;
        } else if (info->edef) {
            auto it = res_.enum_impls.find(info->edef);
            if (it != res_.enum_impls.end()) existingInherent = it->second;
        }

        auto methodExists = [&](const std::string& name) -> bool {
            for (ImplInfo* e : existingInherent) {
                if (e->method_index.count(name)) return true;
            }
            for (auto& m : info->methods) if (m.name == name) return true;
            return false;
        };

        info->methods.reserve(d->methods.size());
        for (auto& mp : d->methods) {
            FnDecl* m = mp.get();
            if (m->is_async) {
                fail(m->loc, "async methods are not supported yet; use an async free function");
            }
            if (!m->const_params.empty()) {
                fail(m->loc, "const generic parameters on methods are not supported yet");
            }
            MethodInfo mi;
            mi.decl = m;
            mi.name = m->name;
            mi.trait = info->is_trait ? info->trait : nullptr;
            mi.is_trait_method = info->is_trait;
            std::unordered_map<std::string, TypePtr> mscope = tscope;
            if (info->is_trait) {
                mscope["Self"] = target;
                // Trait type parameter names map to the impl's trait
                // arguments. Cloned default methods always resolve names in
                // the trait's scope (trait parameters win over an impl type
                // parameter with the same name); user-written methods let
                // impl type parameters shadow them.
                for (size_t j = 0; j < info->trait->type_params.size() &&
                                   j < info->trait_args.size(); ++j) {
                    const std::string& pname = info->trait->type_params[j].name;
                    if (m->is_default_clone || !mscope.count(pname)) {
                        mscope[pname] = info->trait_args[j];
                    }
                }
            }
            std::unordered_set<std::string> mtypeNames;
            for (auto& tp : d->type_params) mtypeNames.insert(tp.name);
            for (size_t ti = 0; ti < m->type_params.size(); ++ti) {
                const TypeParamDecl& tp = m->type_params[ti];
                if (isReservedTypeName(tp.name)) {
                    fail(tp.loc, "type parameter name '" + tp.name + "' is reserved");
                }
                if (!mtypeNames.insert(tp.name).second) {
                    fail(tp.loc, "duplicate type parameter '" + tp.name + "'");
                }
                TypePtr pt = makeTypeParamType(info->owner_id,
                                               info->type_param_count + static_cast<int>(ti),
                                               tp.name);
                for (const TraitBoundDecl& b : tp.bounds) {
                    TraitRef ref = resolveTraitRef(b.name, b.args, mscope,
                                                   b.loc.file.empty() ? tp.loc : b.loc);
                    addTraitToTypeBounds(pt, ref);
                }
                mi.method_type_params.push_back(pt);
                mscope[tp.name] = pt;
            }
            if (m->params.empty()) {
                if (info->is_trait) fail(m->loc, "trait method '" + m->name + "' must take self");
            }
            std::unordered_set<std::string> paramNames;
            bool first = true;
            for (const Param& p : m->params) {
                if (p.is_self) {
                    if (!first) fail(p.loc, "self must be the first parameter");
                    if (!info->sdef && !info->edef) {
                        // self on a primitive trait impl is fine; type is target.
                    }
                    mi.has_self = true;
                    mi.self_type = target;
                    mi.params.push_back(p);
                    mi.param_types.push_back(target);
                } else {
                    if (p.name == "self") fail(p.loc, "self must be written without a type annotation");
                    if (!p.type) fail(p.loc, "parameter '" + p.name + "' needs a type annotation");
                    if (first && info->is_trait) {
                        fail(m->loc, "trait method '" + m->name + "' must take self as its first parameter");
                    }
                    mi.params.push_back(p);
                    mi.param_types.push_back(resolveTypeExpr(p.type, mscope, false));
                }
                if (!paramNames.insert(p.name).second) {
                    fail(p.loc, "duplicate parameter '" + p.name + "'");
                }
                first = false;
            }
            for (auto& cp : d->const_params) {
                if (paramNames.count(cp.name)) {
                    fail(cp.loc, "const generic parameter '" + cp.name +
                                     "' conflicts with a method parameter of the same name");
                }
            }
            if (info->is_trait && !mi.has_self) {
                fail(m->loc, "trait method '" + m->name + "' must take self");
            }
            mi.ret_type = m->ret_type ? resolveReturnTypeExpr(m->ret_type, mscope, m->ret_type->loc)
                                      : makePrimType(TypeKind::Unit);
            m->resolved_params = mi.param_types;
            m->resolved_ret = mi.ret_type;
            m->resolved_type_params = mi.method_type_params;
            m->is_method = true;
            m->is_self_method = mi.has_self;
            m->owner_id = info->owner_id;
            m->type_param_count = static_cast<int>(mi.method_type_params.size());

            if (!info->is_trait) {
                if (methodExists(m->name)) {
                    fail(m->loc, "duplicate method '" + m->name + "' for type '" +
                                     (info->sdef ? info->sdef->name : info->edef->name) + "'");
                }
                if (!mi.has_self && info->edef) {
                    for (auto& v : info->edef->variants) {
                        if (v.name == m->name) {
                            fail(m->loc, "static method '" + m->name +
                                             "' conflicts with enum variant '" + v.name + "'");
                        }
                    }
                }
            } else {
                for (auto& existing : info->methods) {
                    if (existing.name == m->name) {
                        fail(m->loc, "duplicate method '" + m->name + "' in trait impl");
                    }
                }
                bool inTrait = false;
                for (auto& tm : info->trait->methods) {
                    if (tm->name == m->name) { inTrait = true; break; }
                }
                if (!inTrait) {
                    fail(m->loc, "method '" + m->name + "' is not part of trait '" +
                                     info->trait->name + "'");
                }
            }
            info->methods.push_back(std::move(mi));
        }

        // For trait impls, verify every trait method is implemented. Signature
        // matching (with associated type normalization and method-level type
        // parameters) is performed in finalizeTypesAndImpls.
        if (info->is_trait) {
            for (auto& tm : info->trait->methods) {
                MethodInfo* found = nullptr;
                for (auto& m : info->methods) {
                    if (m.name == tm->name) { found = &m; break; }
                }
                if (!found) {
                    if (tm->body) {
                        // Default methods are injected above, so this should be
                        // unreachable.
                        fail(d->loc, "internal error: default trait method '" + tm->name +
                                         "' was not injected");
                    }
                    fail(d->loc, "trait impl for '" + info->trait->name +
                                     "' is missing method '" + tm->name + "'");
                }
            }
        }

        for (size_t i = 0; i < info->methods.size(); ++i) {
            info->method_index[info->methods[i].name] = i;
        }

        ImplInfo* raw = info.get();
        raw->index = static_cast<int>(res_.impls.size());
        res_.impls.push_back(std::move(info));
        if (!raw->is_trait) {
            if (raw->sdef) res_.struct_impls[raw->sdef].push_back(raw);
            if (raw->edef) res_.enum_impls[raw->edef].push_back(raw);
        } else {
            res_.trait_impls.push_back(raw);
        }
        current_trait_ctx_ = savedTraitCtx;
        current_trait_args_ = savedTraitArgs;
        current_const_params_ = savedConstParams;
    }
}

// Verify every trait impl method against the trait declaration after all
// associated type projections have been normalized. Method-level generic
// parameters are matched positionally and associated type projections on
// `Self` normalize through the impl's bindings.
void Sema::checkImplTraitMethodSignatures(ImplInfo* info) {
    if (!info || !info->is_trait || !info->trait) return;
    TraitDecl* tr = info->trait;
    for (auto& tm : tr->methods) {
        MethodInfo* found = nullptr;
        for (auto& m : info->methods) {
            if (m.name == tm->name) {
                found = &m;
                break;
            }
        }
        if (!found) {
            fail(info->decl->loc, "trait impl for '" + tr->name +
                                      "' is missing method '" + tm->name + "'");
        }
        FnDecl* md = found->decl;
        if (tm->resolved_params.size() != found->param_types.size()) {
            fail(md->loc, "method '" + tm->name +
                              "' has wrong number of parameters for trait '" + tr->name + "'");
        }
        if (tm->resolved_type_params.size() != found->method_type_params.size()) {
            fail(md->loc, "method '" + tm->name +
                              "' has wrong number of type parameters for trait '" +
                              tr->name + "'");
        }
        std::unordered_map<long long, TypePtr> subst;
        subst[typeParamKey(tr->owner_id, 0)] = info->target;
        for (size_t j = 0; j < tr->type_params.size() && j < info->trait_args.size(); ++j) {
            subst[typeParamKey(tr->owner_id, 1 + static_cast<int>(j))] =
                info->trait_args[j];
        }
        for (size_t j = 0; j < tm->resolved_type_params.size(); ++j) {
            subst[typeParamKey(tr->owner_id,
                               1 + static_cast<int>(tr->type_params.size()) +
                                   static_cast<int>(j))] =
                found->method_type_params[j];
        }
        for (size_t j = 0; j < tm->resolved_type_params.size(); ++j) {
            TypePtr ttp = tm->resolved_type_params[j];
            TypePtr itp = found->method_type_params[j];
            for (const TraitRef& rawBound : ttp->bounds) {
                TraitRef expectedBound = substTraitRefArgs(rawBound, subst);
                if (!typeImplementsTrait(itp, expectedBound)) {
                    fail(md->loc, "method '" + tm->name + "' type parameter '" + itp->name +
                                      "' is missing trait bound '" +
                                      traitRefToString(expectedBound) + "' from trait '" +
                                      tr->name + "'");
                }
            }
        }
        for (size_t i = 0; i < tm->resolved_params.size(); ++i) {
            TypePtr expected = substituteType(tm->resolved_params[i], subst);
            expected = normalizeType(expected, true, md->loc);
            if (!unify(expected, found->param_types[i])) {
                fail(md->loc, "method '" + tm->name + "' parameter " +
                                  std::to_string(i + 1) +
                                  " does not match trait signature");
            }
        }
        TypePtr expectedRet = substituteType(tm->resolved_ret, subst);
        expectedRet = normalizeType(expectedRet, true, md->loc);
        if (!unify(expectedRet, found->ret_type)) {
            fail(md->loc, "method '" + tm->name +
                              "' return type does not match trait signature");
        }
    }
}

void Sema::finalizeTypesAndImpls() {
    // 0. Validate declared generic type-parameter bounds and deferred
    // instantiation checks (struct/enum bounds need all impls registered).
    for (auto& sp : prog_.structs) {
        for (auto& tp : sp->type_params) {
            for (const TraitBoundDecl& b : tp.bounds) {
                auto it = res_.traits.find(b.name);
                if (it == res_.traits.end()) {
                    fail(tp.loc, "unknown trait '" + b.name +
                                     "' in bound of type parameter '" + tp.name + "'");
                }
                if (b.args.size() != it->second->type_params.size()) {
                    fail(b.loc.file.empty() ? tp.loc : b.loc,
                         traitArityMessage(b.name, it->second->type_params.size(),
                                           b.args.size()));
                }
            }
        }
    }
    for (auto& ep : prog_.enums) {
        for (auto& tp : ep->type_params) {
            for (const TraitBoundDecl& b : tp.bounds) {
                auto it = res_.traits.find(b.name);
                if (it == res_.traits.end()) {
                    fail(tp.loc, "unknown trait '" + b.name +
                                     "' in bound of type parameter '" + tp.name + "'");
                }
                if (b.args.size() != it->second->type_params.size()) {
                    fail(b.loc.file.empty() ? tp.loc : b.loc,
                         traitArityMessage(b.name, it->second->type_params.size(),
                                           b.args.size()));
                }
            }
        }
    }
    flushDeferredTypeBounds();
    // 0b. Impl generic trait arguments must satisfy the trait's declared
    // parameter bounds (`trait Convert<T: Show>`).
    for (auto& ip : res_.impls) {
        ImplInfo* info = ip.get();
        if (!info->is_trait || !info->trait) continue;
        checkTraitArgBounds(info->trait, info->trait_args, info->decl->loc,
                            "in impl of trait '" + info->trait->name + "'");
    }
    // 1. Normalize associated type bindings (with cycle detection).
    for (auto& ip : res_.impls) {
        ImplInfo* info = ip.get();
        if (!info->is_trait) continue;
        for (const std::string& name : info->assoc_binding_order) {
            auto it = info->assoc_bindings.find(name);
            if (it == info->assoc_bindings.end()) continue;
            SourceLoc loc = info->decl->loc;
            auto lit = info->assoc_binding_locs.find(name);
            if (lit != info->assoc_binding_locs.end()) loc = lit->second;
            it->second = normalizeType(it->second, true, loc);
        }
    }
    // 2. Check associated type bounds (`type Item: Show;`) against the
    // assigned type; all impls are registered so trait matching sees them.
    for (auto& ip : res_.impls) {
        ImplInfo* info = ip.get();
        if (!info->is_trait || !info->trait) continue;
        for (auto& a : info->trait->assoc_types) {
            auto bit = info->assoc_bindings.find(a.name);
            if (bit == info->assoc_bindings.end()) continue;
            SourceLoc loc = info->decl->loc;
            auto lit = info->assoc_binding_locs.find(a.name);
            if (lit != info->assoc_binding_locs.end()) loc = lit->second;
            for (const TraitRef& rawBound : a.resolved_bounds) {
                TraitRef b = substituteTraitRef(rawBound, info->trait, info->trait_args,
                                                 info->target);
                if (!typeImplementsTrait(bit->second, b)) {
                    fail(loc, "type '" + typeToString(bit->second) +
                                  "' does not implement trait '" +
                                  traitRefToString(b) +
                                  "' required by associated type '" + a.name + "' of trait '" +
                                  info->trait->name + "'");
                }
            }
        }
    }
    // 2b. Every impl of a subtrait requires the target to implement each
    // (transitive) supertrait as well. All impls are registered by now.
    for (auto& ip : res_.impls) {
        ImplInfo* info = ip.get();
        if (!info->is_trait || !info->trait) continue;
        for (const TraitRef& rawSup : info->trait->resolved_supertraits) {
            TraitRef sup = substituteTraitRef(rawSup, info->trait, info->trait_args,
                                               info->target);
            if (!typeImplementsTrait(info->target, sup)) {
                fail(info->decl->loc, "impl of trait '" + info->trait->name + "' for type '" +
                                          typeToString(info->target) +
                                          "' requires trait '" + traitRefToString(sup) +
                                          "' to be implemented too");
            }
        }
    }
    // 3. Normalize every stored type produced before all impls were known.
    for (auto& ap : prog_.aliases) {
        ap->resolved_type = normalizeType(ap->resolved_type, true, ap->loc);
        res_.aliases[ap->name] = ap->resolved_type;
    }
    for (auto& sp : prog_.structs) {
        for (auto& ft : sp->resolved_field_types) {
            ft = normalizeType(ft, true, sp->loc);
        }
    }
    for (auto& ep : prog_.enums) {
        for (auto& v : ep->variants) {
            for (auto& ft : v.resolved_types) {
                ft = normalizeType(ft, true, ep->loc);
            }
        }
    }
    for (auto& tp : prog_.traits) {
        for (auto& mp : tp->methods) {
            for (auto& pt : mp->resolved_params) {
                pt = normalizeType(pt, true, mp->loc);
            }
            mp->resolved_ret = normalizeType(mp->resolved_ret, true, mp->loc);
        }
    }
    for (auto& fp : prog_.functions) {
        for (auto& pt : fp->resolved_params) {
            pt = normalizeType(pt, true, fp->loc);
        }
        fp->resolved_ret = normalizeType(fp->resolved_ret, true, fp->loc);
    }
    for (auto& cp : prog_.consts) {
        if (cp->resolved_type) {
            cp->resolved_type = normalizeType(cp->resolved_type, true, cp->loc);
        }
    }
    for (auto& ip : res_.impls) {
        ImplInfo* info = ip.get();
        info->target = normalizeType(info->target, true, info->decl->loc);
        for (auto& m : info->methods) {
            for (auto& pt : m.param_types) {
                pt = normalizeType(pt, true, m.decl->loc);
            }
            m.ret_type = normalizeType(m.ret_type, true, m.decl->loc);
            m.decl->resolved_params = m.param_types;
            m.decl->resolved_ret = m.ret_type;
        }
    }
    typesFinalized_ = true;
    // 4. Trait impl method signature matching (needs normalized projections).
    for (auto& ip : res_.impls) {
        checkImplTraitMethodSignatures(ip.get());
    }
}

void Sema::validateSystemHooks() {
    // `#[panic_handler]` and `#[global_allocator]` (SPEC §14.7). Both are
    // registered statically at compile time; the native backend emits the
    // handler/factory and the allocator methods even though no H code calls
    // them, so there is no runtime installation step and no bootstrap
    // ordering problem. This pass runs after every signature and trait impl
    // has been resolved so diagnostics can name the offending function and
    // the exact expected shape.
    auto rejectMisplaced = [&](const HookAttrs& h) {
        if (h.panicHandler) {
            fail(h.loc, "attribute '#[panic_handler]' is only supported on top-level functions");
        }
        if (h.globalAllocator) {
            fail(h.loc, "attribute '#[global_allocator]' is only supported on top-level functions");
        }
        if (h.linkName.count > 0) {
            fail(h.linkName.loc,
                 "attribute '#[link_name]' is only supported on extern functions");
        }
    };
    for (auto& sp : prog_.structs) rejectMisplaced(sp->hooks);
    for (auto& ep : prog_.enums) rejectMisplaced(ep->hooks);
    for (auto& tp : prog_.traits) rejectMisplaced(tp->hooks);
    for (auto& ip : prog_.impls) rejectMisplaced(ip->hooks);
    for (auto& cp : prog_.consts) rejectMisplaced(cp->hooks);
    for (auto& ap : prog_.aliases) rejectMisplaced(ap->hooks);
    for (auto& ip : prog_.imports) rejectMisplaced(ip->hooks);
    for (auto& tp : prog_.tests) rejectMisplaced(tp->hooks);
    FnDecl* panicFn = nullptr;
    FnDecl* factoryFn = nullptr;
    for (FnDecl* fn : res_.top_functions) {
        if (fn->attrPanicHandler) {
            if (panicFn) {
                fail(fn->attrLoc, "duplicate #[panic_handler] attribute (first handler is '" +
                                      panicFn->name + "')");
            }
            if (fn->is_extern || !fn->type_params.empty() ||
                fn->resolved_params.size() != 1 ||
                pruneType(fn->resolved_params[0])->kind != TypeKind::String) {
                fail(fn->attrLoc, "panic handler '" + fn->name +
                                      "' must have signature 'fn(String) -> Never'");
            }
            if (pruneType(fn->resolved_ret)->kind != TypeKind::Never) {
                fail(fn->attrLoc, "panic handler '" + fn->name + "' must return Never");
            }
            panicFn = fn;
        }
        if (fn->attrGlobalAllocator) {
            if (factoryFn) {
                fail(fn->attrLoc, "duplicate #[global_allocator] attribute (first factory is '" +
                                      factoryFn->name + "')");
            }
            if (fn->is_extern || !fn->type_params.empty() || !fn->resolved_params.empty()) {
                fail(fn->attrLoc, "global allocator function '" + fn->name +
                                      "' must take no parameters and be non-generic");
            }
            factoryFn = fn;
        }
    }
    if (factoryFn) {
        TypePtr ret = pruneType(factoryFn->resolved_ret);
        bool allowed = false;
        if (ret) {
            switch (ret->kind) {
                case TypeKind::Struct:
                case TypeKind::Enum:
                case TypeKind::Int:
                case TypeKind::Bool:
                case TypeKind::String:
                case TypeKind::Box:
                    allowed = true;
                    break;
                default:
                    break;
            }
        }
        ImplInfo* found = nullptr;
        if (allowed) {
            for (ImplInfo* impl : res_.trait_impls) {
                if (!impl->trait || impl->trait != res_.allocator_trait.get()) continue;
                std::unordered_map<long long, TypePtr> binds;
                if (matchTypePattern(impl->target, ret, binds)) {
                    found = impl;
                    break;
                }
            }
        }
        if (!found) {
            fail(factoryFn->attrLoc,
                 "global allocator function '" + factoryFn->name +
                     "' must return a concrete non-Float type that implements the builtin "
                     "'Allocator' trait");
        }
        if (found->type_param_count != 0 || !found->decl->type_params.empty()) {
            fail(factoryFn->attrLoc, "global allocator impl for type '" + typeToString(ret) +
                                         "' must not be generic");
        }
        res_.global_allocator_factory = factoryFn;
        res_.global_allocator_impl = found;
    }
    res_.panic_handler = panicFn;
}

// ---------------------------------------------------------------------------
// Scopes, constants, function bodies
// ---------------------------------------------------------------------------

void Sema::pushScope() { scopes_.emplace_back(); }

void Sema::popScope() {
    if (!scopes_.empty()) scopes_.pop_back();
}

void Sema::declareVar(const std::string& name, const VarInfo& info, const SourceLoc& loc) {
    if (scopes_.empty()) pushScope();
    auto& scope = scopes_.back();
    if (scope.count(name)) {
        fail(loc, "variable '" + name + "' is already declared in this scope");
    }
    scope[name] = info;
}

VarInfo* Sema::lookupVar(const std::string& name) {
    for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
        auto f = it->find(name);
        if (f != it->end()) return &f->second;
    }
    return nullptr;
}

const VarInfo* Sema::lookupVar(const std::string& name) const {
    for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
        auto f = it->find(name);
        if (f != it->end()) return &f->second;
    }
    return nullptr;
}

void Sema::checkConst(ConstDecl* c) {
    int& state = const_state_[c];
    if (state == 2) return;
    if (state == 1) fail(c->loc, "cyclic constant definition involving '" + c->name + "'");
    state = 1;

    TypePtr savedRet = current_ret_;
    auto savedTypeParams = current_type_params_;
    int savedLambdaDepth = current_lambda_depth_;
    int savedLoopDepth = loop_depth_;
    int savedUnsafeDepth = unsafe_depth_;
    bool savedAllowReturn = allow_return_;

    current_ret_ = makePrimType(TypeKind::Unit);
    current_type_params_.clear();
    current_lambda_depth_ = 0;
    loop_depth_ = 0;
    unsafe_depth_ = 0;
    allow_return_ = false;

    TypePtr expected = c->resolved_type;
    TypePtr actual = checkExpr(c->value, expected);
    if (expected) {
        requireAssignable(expected, actual, c->loc, "constant initializer");
        c->resolved_type = pruneType(expected);
    } else {
        TypePtr t = pruneType(actual);
        if (t->kind == TypeKind::Range) fail(c->loc, "constant cannot have Range type");
        if (t->kind == TypeKind::Never) {
            fail(c->loc, "constant initializer must not have type Never");
        }
        requireResolved(t, c->loc, "constant '" + c->name + "'");
        c->resolved_type = t;
    }
    if (typeContainsAtomic(c->resolved_type)) {
        fail(c->loc, "constant '" + c->name +
                         "' cannot have a type containing an atomic (create Atomic* values at "
                         "runtime with Atomic*::new; const Ordering values are allowed)");
    }

    current_ret_ = savedRet;
    current_type_params_ = savedTypeParams;
    current_lambda_depth_ = savedLambdaDepth;
    loop_depth_ = savedLoopDepth;
    unsafe_depth_ = savedUnsafeDepth;
    allow_return_ = savedAllowReturn;

    state = 2;
    res_.const_order.push_back(c);
}

void Sema::checkAllConsts() {
    for (auto& cp : prog_.consts) checkConst(cp.get());
}

void Sema::checkFunctionBody(FnDecl* fn, ImplInfo* impl, MethodInfo* method) {
    TypePtr savedRet = current_ret_;
    auto savedTypeParams = current_type_params_;
    int savedLambdaDepth = current_lambda_depth_;
    int savedLoopDepth = loop_depth_;
    int savedUnsafeDepth = unsafe_depth_;
    bool savedAllowReturn = allow_return_;
    TraitDecl* savedTraitCtx = current_trait_ctx_;
    auto savedTraitArgs = current_trait_args_;
    auto savedConstParams = current_const_params_;

    current_ret_ = method ? method->ret_type : fn->resolved_ret;
    current_lambda_depth_ = 0;
    loop_depth_ = 0;
    unsafe_depth_ = (fn && fn->is_unsafe) ? 1 : 0;
    allow_return_ = true;
    current_type_params_.clear();
    current_const_params_.clear();

    if (impl) {
        current_trait_ctx_ = impl->is_trait ? impl->trait : nullptr;
        current_trait_args_ = impl->is_trait ? impl->trait_args : std::vector<TypePtr>{};
        for (size_t i = 0; i < impl->type_params.size(); ++i) {
            current_type_params_[impl->decl->type_params[i].name] = impl->type_params[i];
        }
        for (size_t i = 0; i < impl->decl->const_params.size(); ++i) {
            ConstVal cv;
            cv.is_param = true;
            cv.owner_id = impl->owner_id;
            cv.index = static_cast<int>(i);
            current_const_params_[impl->decl->const_params[i].name] = cv;
        }
        if (method) {
            if (impl->is_trait) {
                current_type_params_["Self"] = impl->target;
                // Trait type parameter names are visible in the bodies of
                // trait default methods (cloned for this impl), bound to the
                // impl's trait arguments.
                if (impl->trait) {
                    for (size_t j = 0; j < impl->trait->type_params.size() &&
                                       j < impl->trait_args.size(); ++j) {
                        const std::string& pname = impl->trait->type_params[j].name;
                        if (method->decl->is_default_clone ||
                            !current_type_params_.count(pname)) {
                            current_type_params_[pname] = impl->trait_args[j];
                        }
                    }
                }
            }
            for (size_t i = 0; i < method->method_type_params.size(); ++i) {
                current_type_params_[method->decl->type_params[i].name] =
                    method->method_type_params[i];
            }
        }
    } else if (method && method->is_trait_method && method->trait) {
        // Standalone check of a trait default method body: `Self` is the
        // trait's own abstract Self type.
        current_trait_ctx_ = method->trait;
        current_trait_args_ = method->trait->resolved_type_params;
        for (size_t i = 0; i < method->trait->type_params.size() &&
                           i < method->trait->resolved_type_params.size(); ++i) {
            current_type_params_[method->trait->type_params[i].name] =
                method->trait->resolved_type_params[i];
        }
        if (!method->param_types.empty()) {
            current_type_params_["Self"] = method->param_types[0];
        }
        for (size_t i = 0; i < method->method_type_params.size() &&
                           i < method->decl->type_params.size();
             ++i) {
            current_type_params_[method->decl->type_params[i].name] =
                method->method_type_params[i];
        }
    } else {
        current_trait_ctx_ = nullptr;
        current_trait_args_.clear();
        for (size_t i = 0; i < fn->resolved_type_params.size(); ++i) {
            current_type_params_[fn->type_params[i].name] = fn->resolved_type_params[i];
        }
        for (size_t i = 0; i < fn->const_params.size(); ++i) {
            ConstVal cv;
            cv.is_param = true;
            cv.owner_id = fn->owner_id;
            cv.index = static_cast<int>(i);
            current_const_params_[fn->const_params[i].name] = cv;
        }
    }

    pushScope();
    if (method) {
        for (size_t i = 0; i < method->params.size(); ++i) {
            VarInfo vi;
            vi.type = method->param_types[i];
            vi.mutable_ = false;
            vi.lambda_depth = 0;
            vi.loc = method->params[i].loc;
            declareVar(method->params[i].name, vi, method->params[i].loc);
        }
    } else {
        for (size_t i = 0; i < fn->params.size(); ++i) {
            VarInfo vi;
            vi.type = fn->resolved_params[i];
            vi.mutable_ = false;
            vi.lambda_depth = 0;
            vi.loc = fn->params[i].loc;
            declareVar(fn->params[i].name, vi, fn->params[i].loc);
        }
    }

    checkBlock(fn->body, current_ret_, false);
    TypePtr bodyType = pruneType(fn->body->type);
    if (pruneType(current_ret_)->kind == TypeKind::Never) {
        if (bodyType->kind != TypeKind::Never) {
            fail(fn->loc, "function '" + fn->name + "' is declared Never and must diverge");
        }
    } else if (bodyType->kind != TypeKind::Never) {
        requireAssignable(current_ret_, bodyType, fn->loc, "function body");
    }
    popScope();

    current_ret_ = savedRet;
    current_type_params_ = savedTypeParams;
    current_lambda_depth_ = savedLambdaDepth;
    loop_depth_ = savedLoopDepth;
    unsafe_depth_ = savedUnsafeDepth;
    allow_return_ = savedAllowReturn;
    current_trait_ctx_ = savedTraitCtx;
    current_trait_args_ = savedTraitArgs;
    current_const_params_ = savedConstParams;
}

void Sema::checkAllBodies() {
    for (FnDecl* fn : res_.top_functions) {
        if (fn->is_extern) continue;
        checkFunctionBody(fn, nullptr, nullptr);
    }
    // Check trait default method bodies once against the trait's abstract Self
    // type. This catches errors even for traits without impls and prevents
    // default bodies from depending on concrete impl details (e.g. fields or
    // inherent methods of the implementing type).
    for (auto& tp : prog_.traits) {
        TraitDecl* t = tp.get();
        for (auto& mp : t->methods) {
            FnDecl* m = mp.get();
            if (!m->body) continue;
            MethodInfo tmp;
            tmp.decl = m;
            tmp.name = m->name;
            tmp.has_self = !m->params.empty() && m->params[0].is_self;
            tmp.params = m->params;
            tmp.param_types = m->resolved_params;
            tmp.self_type = m->resolved_params.empty() ? nullptr : m->resolved_params[0];
            tmp.ret_type = m->resolved_ret;
            tmp.is_trait_method = true;
            tmp.trait = t;
            tmp.method_type_params = m->resolved_type_params;
            checkFunctionBody(m, nullptr, &tmp);
        }
    }
    for (auto& ip : res_.impls) {
        ImplInfo* impl = ip.get();
        for (auto& m : impl->methods) {
            checkFunctionBody(m.decl, impl, &m);
        }
    }
    for (auto& tp : prog_.tests) {
        TestDecl* t = tp.get();
        t->index = static_cast<int>(res_.tests.size());
        res_.tests.push_back(t);
        TypePtr savedRet = current_ret_;
        auto savedTypeParams = current_type_params_;
        int savedLambdaDepth = current_lambda_depth_;
        int savedLoopDepth = loop_depth_;
        bool savedAllowReturn = allow_return_;

        current_ret_ = makePrimType(TypeKind::Unit);
        current_type_params_.clear();
        current_lambda_depth_ = 0;
        loop_depth_ = 0;
        allow_return_ = true;
        pushScope();
        checkBlock(t->body, current_ret_, false);
        TypePtr bt = pruneType(t->body->type);
        if (bt->kind != TypeKind::Never) {
            requireAssignable(current_ret_, bt, t->loc, "test body");
        }
        popScope();

        current_ret_ = savedRet;
        current_type_params_ = savedTypeParams;
        current_lambda_depth_ = savedLambdaDepth;
        loop_depth_ = savedLoopDepth;
        allow_return_ = savedAllowReturn;
    }
}

// ---------------------------------------------------------------------------
// Blocks, statements, exit analysis
// ---------------------------------------------------------------------------

bool Sema::stmtAlwaysExits(const StmtPtr& s) const {
    switch (s->kind) {
        case Stmt::Kind::Return:
        case Stmt::Kind::Break:
        case Stmt::Kind::Continue:
            return true;
        case Stmt::Kind::Expr:
            return s->expr && pruneType(s->expr->type)->kind == TypeKind::Never;
        case Stmt::Kind::Block:
            return s->block && pruneType(s->block->type)->kind == TypeKind::Never;
        case Stmt::Kind::Loop:
            return s->resolved_type && pruneType(s->resolved_type)->kind == TypeKind::Never;
        default:
            return false;
    }
}

bool Sema::blockAlwaysExits(const BlockPtr& b) const {
    if (!b || b->tail || b->stmts.empty()) return false;
    return stmtAlwaysExits(b->stmts.back());
}

bool Sema::exprContainsBreakAtThisLevel(const ExprPtr& e) const {
    if (!e) return false;
    switch (e->kind) {
        case Expr::Kind::Lambda:
            return false;
        case Expr::Kind::Block:
            if (e->block) {
                for (auto& s : e->block->stmts) if (stmtContainsBreakAtThisLevel(s)) return true;
                if (e->block->tail) return exprContainsBreakAtThisLevel(e->block->tail);
            }
            return false;
        case Expr::Kind::If:
            if (exprContainsBreakAtThisLevel(e->a)) return true;
            if (e->block) {
                for (auto& s : e->block->stmts) if (stmtContainsBreakAtThisLevel(s)) return true;
                if (e->block->tail) return exprContainsBreakAtThisLevel(e->block->tail);
            }
            return exprContainsBreakAtThisLevel(e->c);
        case Expr::Kind::Match:
            if (exprContainsBreakAtThisLevel(e->a)) return true;
            for (auto& arm : e->arms) {
                if (arm.guard && exprContainsBreakAtThisLevel(arm.guard)) return true;
                if (exprContainsBreakAtThisLevel(arm.body)) return true;
            }
            return false;
        case Expr::Kind::Range:
            return exprContainsBreakAtThisLevel(e->a) || exprContainsBreakAtThisLevel(e->b);
        default:
            break;
    }
    if (exprContainsBreakAtThisLevel(e->a)) return true;
    if (exprContainsBreakAtThisLevel(e->b)) return true;
    if (exprContainsBreakAtThisLevel(e->c)) return true;
    for (auto& a : e->args) if (exprContainsBreakAtThisLevel(a)) return true;
    for (auto& p : e->pairs) {
        if (exprContainsBreakAtThisLevel(p.first) || exprContainsBreakAtThisLevel(p.second)) return true;
    }
    for (auto& f : e->fields) if (exprContainsBreakAtThisLevel(f.second)) return true;
    return false;
}

bool Sema::stmtContainsBreakAtThisLevel(const StmtPtr& s) const {
    if (!s) return false;
    switch (s->kind) {
        case Stmt::Kind::Break:
            return true;
        case Stmt::Kind::Continue:
        case Stmt::Kind::Return:
            return false;
        case Stmt::Kind::While:
        case Stmt::Kind::Loop:
            // Breaks in the condition/header target the outer loop; breaks in the
            // body target the nested loop.
            return exprContainsBreakAtThisLevel(s->expr);
        case Stmt::Kind::For:
            return exprContainsBreakAtThisLevel(s->iter_expr);
        case Stmt::Kind::Block:
            if (s->block) {
                for (auto& st : s->block->stmts) if (stmtContainsBreakAtThisLevel(st)) return true;
                if (s->block->tail) return exprContainsBreakAtThisLevel(s->block->tail);
            }
            return false;
        default:
            break;
    }
    if (exprContainsBreakAtThisLevel(s->expr)) return true;
    if (exprContainsBreakAtThisLevel(s->target)) return true;
    if (exprContainsBreakAtThisLevel(s->value)) return true;
    if (exprContainsBreakAtThisLevel(s->iter_expr)) return true;
    return false;
}

bool Sema::loopHasBreakAtThisLevel(const BlockPtr& b) const {
    if (!b) return false;
    for (auto& s : b->stmts) if (stmtContainsBreakAtThisLevel(s)) return true;
    if (b->tail) return exprContainsBreakAtThisLevel(b->tail);
    return false;
}

void Sema::checkBlock(const BlockPtr& b, const TypePtr& expected, bool pushScope) {
    DepthGuard dg(*this, b->loc);
    if (!b) return;
    if (pushScope) this->pushScope();
    for (auto& s : b->stmts) checkStmt(s);
    TypePtr result;
    if (b->tail) {
        result = checkExpr(b->tail, expected);
    } else {
        result = blockAlwaysExits(b) ? makePrimType(TypeKind::Never)
                                     : makePrimType(TypeKind::Unit);
    }
    b->type = pruneType(result);
    if (pushScope) this->popScope();
}

void Sema::checkStmt(const StmtPtr& s) {
    DepthGuard dg(*this, s->loc);
    switch (s->kind) {
        case Stmt::Kind::Let:
        case Stmt::Kind::Var: {
            TypePtr ann;
            if (s->type_ann) {
                ann = resolveTypeExpr(s->type_ann, current_type_params_, false);
            }
            TypePtr actual = checkExpr(s->expr, ann);
            TypePtr varType;
            if (ann) {
                requireAssignable(ann, actual, s->loc, "variable initializer");
                varType = pruneType(ann);
            } else {
                varType = pruneType(actual);
                if (varType->kind == TypeKind::Range) {
                    fail(s->loc, "variable cannot have Range type");
                }
                requireResolved(varType, s->loc, "variable '" + s->name + "'");
            }
            s->resolved_type = varType;
            VarInfo vi;
            vi.type = varType;
            vi.mutable_ = (s->kind == Stmt::Kind::Var);
            vi.lambda_depth = current_lambda_depth_;
            vi.loc = s->loc;
            declareVar(s->name, vi, s->loc);
            break;
        }
        case Stmt::Kind::Expr: {
            TypePtr t = checkExpr(s->expr);
            if (pruneType(t)->kind != TypeKind::Never) {
                requireResolved(t, s->loc, "expression");
            }
            break;
        }
        case Stmt::Kind::Assign: {
            // Assignments are represented as Expr::Assign; this form is unused.
            break;
        }
        case Stmt::Kind::Return: {
            if (!allow_return_) fail(s->loc, "return is only allowed inside a function");
            if (!s->expr) {
                if (pruneType(current_ret_)->kind != TypeKind::Unit) {
                    fail(s->loc, "return value expected (function returns " +
                                     typeToString(current_ret_) + ")");
                }
            } else {
                TypePtr t = checkExpr(s->expr, current_ret_);
                if (pruneType(current_ret_)->kind == TypeKind::Never) {
                    if (pruneType(t)->kind != TypeKind::Never) {
                        fail(s->loc, "function declared Never must not return a value");
                    }
                } else if (pruneType(t)->kind != TypeKind::Never) {
                    requireAssignable(current_ret_, t, s->loc, "return statement");
                }
            }
            break;
        }
        case Stmt::Kind::Break:
            if (loop_depth_ <= 0) fail(s->loc, "break is only allowed inside a loop");
            break;
        case Stmt::Kind::Continue:
            if (loop_depth_ <= 0) fail(s->loc, "continue is only allowed inside a loop");
            break;
        case Stmt::Kind::While: {
            TypePtr c = checkExpr(s->expr, makePrimType(TypeKind::Bool));
            if (pruneType(c)->kind == TypeKind::Never) {
                fail(s->loc, "while condition cannot have type Never");
            }
            ++loop_depth_;
            checkBlock(s->block, makePrimType(TypeKind::Unit), true);
            --loop_depth_;
            s->resolved_type = makePrimType(TypeKind::Unit);
            break;
        }
        case Stmt::Kind::For: {
            TypePtr elem;
            if (s->iter_expr && s->iter_expr->kind == Expr::Kind::Range) {
                TypePtr st = checkExpr(s->iter_expr->a, makePrimType(TypeKind::Int));
                TypePtr en = checkExpr(s->iter_expr->b, makePrimType(TypeKind::Int));
                if (pruneType(st)->kind == TypeKind::Never || pruneType(en)->kind == TypeKind::Never) {
                    fail(s->loc, "range bounds cannot have type Never");
                }
                elem = makePrimType(TypeKind::Int);
            } else {
                TypePtr it = pruneType(checkExpr(s->iter_expr));
                if (it->kind == TypeKind::Never) fail(s->loc, "for iterable cannot have type Never");
                if (it->kind == TypeKind::Array) elem = it->args[0];
                else if (it->kind == TypeKind::String) elem = makePrimType(TypeKind::String);
                else if (it->kind == TypeKind::Iterator && !it->args.empty()) elem = it->args[0];
                else if (it->kind == TypeKind::Range) {
                    fail(s->loc, "range expressions are only allowed directly in for loops");
                } else {
                    fail(s->loc, "for loop expects an Array, String, or range (or an Iterator), "
                                 "found " + typeToString(it));
                }
            }
            s->iter_type = elem;
            std::string protectedRoot;
            TypePtr iterableT = s->iter_expr ? pruneType(s->iter_expr->type) : nullptr;
            bool snapshotIter = iterableT && iterableT->kind == TypeKind::Iterator;
            if (!(s->iter_expr && s->iter_expr->kind == Expr::Kind::Range) && !snapshotIter) {
                ExprPtr p = s->iter_expr;
                while (p && (p->kind == Expr::Kind::Field || p->kind == Expr::Kind::Index)) {
                    p = p->a;
                }
                if (p && p->kind == Expr::Kind::Ident) protectedRoot = p->str_value;
            }
            pushScope();
            VarInfo vi;
            vi.type = elem;
            vi.mutable_ = false;
            vi.lambda_depth = current_lambda_depth_;
            vi.loc = s->loc;
            declareVar(s->iter_name, vi, s->loc);
            ++loop_depth_;
            if (!protectedRoot.empty()) protected_iter_roots_.push_back(protectedRoot);
            checkBlock(s->block, makePrimType(TypeKind::Unit), true);
            if (!protectedRoot.empty()) protected_iter_roots_.pop_back();
            --loop_depth_;
            popScope();
            s->resolved_type = makePrimType(TypeKind::Unit);
            break;
        }
        case Stmt::Kind::Loop: {
            ++loop_depth_;
            checkBlock(s->block, makePrimType(TypeKind::Unit), true);
            --loop_depth_;
            s->resolved_type = loopHasBreakAtThisLevel(s->block)
                                   ? makePrimType(TypeKind::Unit)
                                   : makePrimType(TypeKind::Never);
            break;
        }
        case Stmt::Kind::Block:
            checkBlock(s->block, makePrimType(TypeKind::Unit), true);
            s->resolved_type = s->block->type;
            break;
    }
}

// ---------------------------------------------------------------------------
// Expressions
// ---------------------------------------------------------------------------

TypePtr Sema::checkExpr(const ExprPtr& e, const TypePtr& expected) {
    DepthGuard dg(*this, e->loc);
    TypePtr t;
    switch (e->kind) {
        case Expr::Kind::IntLit:
            t = makePrimType(TypeKind::Int);
            break;
        case Expr::Kind::FloatLit:
            t = makePrimType(TypeKind::Float);
            break;
        case Expr::Kind::BoolLit:
            t = makePrimType(TypeKind::Bool);
            break;
        case Expr::Kind::StringLit:
            t = makePrimType(TypeKind::String);
            break;
        case Expr::Kind::Ident:
            t = checkIdent(e, expected);
            break;
        case Expr::Kind::Unary:
            t = checkUnary(e, expected);
            break;
        case Expr::Kind::Binary:
            t = checkBinary(e, expected);
            break;
        case Expr::Kind::Cast: {
            TypePtr from = pruneType(checkExpr(e->a));
            TypePtr to = pruneType(resolveTypeExpr(e->cast_type, current_type_params_, false));
            if (from->kind == TypeKind::Never) {
                t = makePrimType(TypeKind::Never);
                break;
            }
            bool fromPtr = from->kind == TypeKind::Pointer;
            bool toPtr = to->kind == TypeKind::Pointer;
            bool ok = false;
            if (from->kind == TypeKind::Int && (toPtr || to->kind == TypeKind::Int)) ok = true;
            else if (fromPtr && (to->kind == TypeKind::Int || toPtr)) ok = true;
            if (!ok) {
                fail(e->loc, "cannot cast '" + typeToString(from) + "' to '" +
                                 typeToString(to) +
                                 "' (supported casts: integer <-> raw pointer, "
                                 "raw pointer <-> raw pointer, Int <-> Int)");
            }
            t = to;
            break;
        }
        case Expr::Kind::Assign:
            t = checkAssign(e, expected);
            break;
        case Expr::Kind::Call:
            t = checkCall(e, expected);
            break;
        case Expr::Kind::MethodCall:
            t = checkMethodCall(e, expected);
            break;
        case Expr::Kind::Field: {
            TypePtr rt = pruneType(checkExpr(e->a));
            if (rt->kind == TypeKind::Never) {
                t = makePrimType(TypeKind::Never);
                break;
            }
            if (rt->kind == TypeKind::TypeVar) {
                fail(e->loc, "cannot access field '" + e->op + "' on a value with an unknown type");
            }
            if (rt->kind != TypeKind::Struct || !rt->sdef) {
                fail(e->loc, "field access '" + e->op + "' requires a struct value, found " +
                                 typeToString(rt));
            }
            if (rt->sdef->name == "Task" && e->op == "await") {
                fail(e->loc, "'.await' is only allowed inside async functions");
            }
            int idx = -1;
            for (size_t i = 0; i < rt->sdef->fields.size(); ++i) {
                if (rt->sdef->fields[i].name == e->op) { idx = static_cast<int>(i); break; }
            }
            if (idx < 0) {
                fail(e->loc, "struct '" + rt->sdef->name + "' has no field '" + e->op + "'");
            }
            std::unordered_map<long long, TypePtr> subst;
            for (size_t i = 0; i < rt->args.size(); ++i) {
                subst[typeParamKey(rt->sdef->owner_id, static_cast<int>(i))] = rt->args[i];
            }
            t = substituteType(rt->sdef->resolved_field_types[idx], subst);
            break;
        }
        case Expr::Kind::Index: {
            TypePtr rt = pruneType(checkExpr(e->a));
            if (rt->kind == TypeKind::Never) {
                t = makePrimType(TypeKind::Never);
                break;
            }
            TypePtr it = pruneType(checkExpr(e->b));
            if (it->kind == TypeKind::Never) {
                t = makePrimType(TypeKind::Never);
                break;
            }
            if (rt->kind == TypeKind::Array) {
                if (!unify(it, makePrimType(TypeKind::Int))) {
                    fail(e->loc, "array index must be Int, found " + typeToString(it));
                }
                t = rt->args[0];
            } else if (rt->kind == TypeKind::String) {
                if (!unify(it, makePrimType(TypeKind::Int))) {
                    fail(e->loc, "string index must be Int, found " + typeToString(it));
                }
                t = makePrimType(TypeKind::String);
            } else if (rt->kind == TypeKind::Map) {
                if (!unify(it, rt->args[0])) {
                    fail(e->loc, "map key must be " + typeToString(rt->args[0]) + ", found " +
                                     typeToString(it));
                }
                t = rt->args[1];
            } else {
                fail(e->loc, "indexing requires an Array, String, or Map, found " +
                                 typeToString(rt));
            }
            break;
        }
        case Expr::Kind::ArrayLit: {
            TypePtr elemExpected;
            TypePtr ex = expected ? pruneType(expected) : nullptr;
            if (ex && ex->kind == TypeKind::Array) elemExpected = ex->args[0];
            TypePtr elemType;
            bool allNever = true;
            for (auto& arg : e->args) {
                TypePtr curExpected = elemExpected ? elemExpected : elemType;
                TypePtr at = pruneType(checkExpr(arg, curExpected));
                if (at->kind == TypeKind::Never) continue;
                allNever = false;
                if (!elemType) {
                    elemType = at;
                } else if (!unify(elemType, at)) {
                    fail(arg->loc, "array elements have incompatible types: " +
                                       typeToString(elemType) + " and " + typeToString(at));
                }
            }
            if (e->args.empty()) {
                if (!elemExpected) {
                    fail(e->loc, "cannot infer the element type of an empty array; add a type annotation");
                }
                t = makeArrayType(elemExpected);
            } else if (allNever) {
                if (!elemExpected) {
                    fail(e->loc, "cannot infer the element type of this array");
                }
                t = makeArrayType(elemExpected);
            } else {
                if (elemExpected) {
                    if (!unify(elemExpected, elemType)) {
                        fail(e->loc, "array element type mismatch: expected " +
                                         typeToString(elemExpected) + ", found " +
                                         typeToString(elemType));
                    }
                    t = makeArrayType(pruneType(elemExpected));
                } else {
                    t = makeArrayType(pruneType(elemType));
                }
            }
            break;
        }
        case Expr::Kind::MapLit: {
            TypePtr keyExpected, valExpected;
            TypePtr ex = expected ? pruneType(expected) : nullptr;
            if (ex && ex->kind == TypeKind::Map) {
                keyExpected = ex->args[0];
                valExpected = ex->args[1];
            }
            TypePtr keyType, valType;
            bool anyNever = false;
            for (auto& pair : e->pairs) {
                TypePtr kt = pruneType(checkExpr(pair.first, keyExpected ? keyExpected : keyType));
                TypePtr vt = pruneType(checkExpr(pair.second, valExpected ? valExpected : valType));
                if (kt->kind == TypeKind::Never || vt->kind == TypeKind::Never) {
                    anyNever = true;
                    continue;
                }
                if (!keyType) keyType = kt;
                else if (!unify(keyType, kt)) {
                    fail(pair.first->loc, "map keys have incompatible types: " +
                                              typeToString(keyType) + " and " + typeToString(kt));
                }
                if (!valType) valType = vt;
                else if (!unify(valType, vt)) {
                    fail(pair.second->loc, "map values have incompatible types: " +
                                               typeToString(valType) + " and " + typeToString(vt));
                }
            }
            if (e->pairs.empty()) {
                if (!keyExpected) {
                    fail(e->loc, "cannot infer the type of an empty map; add a type annotation");
                }
                t = makeMapType(keyExpected, valExpected);
            } else if (anyNever && !keyExpected) {
                fail(e->loc, "cannot infer the type of this map");
            } else {
                if (keyExpected) {
                    if (!unify(keyExpected, keyType)) {
                        fail(e->loc, "map key type mismatch: expected " +
                                         typeToString(keyExpected) + ", found " +
                                         typeToString(keyType));
                    }
                    if (!unify(valExpected, valType)) {
                        fail(e->loc, "map value type mismatch: expected " +
                                         typeToString(valExpected) + ", found " +
                                         typeToString(valType));
                    }
                    keyType = pruneType(keyExpected);
                    valType = pruneType(valExpected);
                }
                if (!isHashableType(keyType)) {
                    fail(e->loc, "map key type must be Int, Float, Bool, or String, found " +
                                     typeToString(keyType));
                }
                t = makeMapType(pruneType(keyType), pruneType(valType));
            }
            break;
        }
        case Expr::Kind::SetLit: {
            TypePtr elemExpected;
            TypePtr ex = expected ? pruneType(expected) : nullptr;
            if (ex && ex->kind == TypeKind::Set && ex->args.size() == 1) {
                elemExpected = ex->args[0];
            }
            TypePtr elemType;
            bool anyNever = false;
            for (auto& arg : e->args) {
                TypePtr et = pruneType(checkExpr(arg, elemExpected ? elemExpected : elemType));
                if (et->kind == TypeKind::Never) {
                    anyNever = true;
                    continue;
                }
                if (!elemType) {
                    elemType = et;
                } else if (!unify(elemType, et)) {
                    fail(arg->loc, "set elements have incompatible types: " +
                                      typeToString(elemType) + " and " + typeToString(et));
                }
            }
            (void)anyNever;
            if (e->args.empty() || !elemType) {
                if (!elemExpected) {
                    if (e->args.empty()) {
                        fail(e->loc,
                             "cannot infer the type of an empty set; add a type annotation");
                    }
                    fail(e->loc, "cannot infer the type of this set");
                }
                if (!isSetElementType(elemExpected)) {
                    fail(e->loc,
                         "Set element type must be equality-comparable and cloneable (got " +
                             typeToString(elemExpected) + ")");
                }
                t = makeSetType(pruneType(elemExpected));
            } else {
                if (elemExpected) {
                    if (!unify(elemExpected, elemType)) {
                        fail(e->loc, "set element type mismatch: expected " +
                                         typeToString(elemExpected) + ", found " +
                                         typeToString(elemType));
                    }
                    elemType = pruneType(elemExpected);
                }
                if (!isSetElementType(elemType)) {
                    fail(e->loc,
                         "Set element type must be equality-comparable and cloneable (found " +
                             typeToString(elemType) + ")");
                }
                t = makeSetType(pruneType(elemType));
            }
            break;
        }
        case Expr::Kind::Block:
            if (e->is_unsafe) ++unsafe_depth_;
            checkBlock(e->block, expected, true);
            if (e->is_unsafe) --unsafe_depth_;
            t = e->block->type;
            break;
        case Expr::Kind::If:
            t = checkIf(e, expected);
            break;
        case Expr::Kind::Lambda:
            t = checkLambda(e, expected);
            break;
        case Expr::Kind::Match:
            t = checkMatch(e, expected);
            break;
        case Expr::Kind::Range:
            fail(e->loc, "range expressions are only allowed directly in for loops");
        case Expr::Kind::Try:
            t = checkTry(e, expected);
            break;
        case Expr::Kind::StructInit: {
            StructDecl* sdef = nullptr;
            std::vector<TypePtr> fixedArgs;
            std::vector<ConstVal> fixedConstArgs;
            bool viaAlias = false;
            auto sit = res_.structs.find(e->op);
            if (sit != res_.structs.end()) {
                sdef = sit->second;
            } else if (alias_decls_.count(e->op)) {
                TypePtr at = pruneType(resolveAlias(e->op, e->loc));
                if (at->kind == TypeKind::Struct && at->sdef) {
                    sdef = at->sdef;
                    fixedArgs = at->args;
                    fixedConstArgs = at->const_args;
                    viaAlias = true;
                } else {
                    fail(e->loc, "type alias '" + e->op + "' does not name a struct");
                }
            } else {
                fail(e->loc, "unknown struct type '" + e->op + "'");
            }
            std::unordered_map<long long, TypePtr> subst;
            std::vector<TypePtr> freshArgs;
            if (viaAlias) {
                freshArgs = fixedArgs;
                for (int i = 0; i < sdef->type_param_count; ++i) {
                    subst[typeParamKey(sdef->owner_id, i)] = freshArgs[i];
                }
            } else {
                for (int i = 0; i < sdef->type_param_count; ++i) {
                    TypePtr tv = freshTypeVar();
                    freshArgs.push_back(tv);
                    subst[typeParamKey(sdef->owner_id, i)] = tv;
                }
            }
            std::vector<ConstVal> constArgs;
            if (viaAlias) {
                constArgs = fixedConstArgs;
            } else if (!sdef->const_params.empty()) {
                if (expected) {
                    TypePtr ex = pruneType(expected);
                    if (ex->kind == TypeKind::Struct && ex->sdef == sdef &&
                        ex->const_args.size() == sdef->const_params.size()) {
                        constArgs = ex->const_args;
                    }
                }
                if (constArgs.empty()) {
                    fail(e->loc, "cannot infer the const arguments of struct '" + sdef->name +
                                     "'; add a type annotation");
                }
            }
            TypePtr st = makeStructType(sdef, freshArgs, constArgs);
            if (expected) {
                TypePtr ex = pruneType(expected);
                // When a trait object is expected, the outer checkExpr applies
                // the coercion after the struct type has been fully inferred.
                if (ex->kind != TypeKind::Dyn && !unify(ex, st)) {
                    fail(e->loc, "type mismatch: expected " + typeToString(ex) +
                                     ", found " + typeToString(st));
                }
            }
            std::unordered_set<std::string> seen;
            for (auto& f : e->fields) {
                if (!seen.insert(f.first).second) {
                    fail(f.second->loc, "duplicate field '" + f.first + "' in struct literal");
                }
                int idx = -1;
                for (size_t i = 0; i < sdef->fields.size(); ++i) {
                    if (sdef->fields[i].name == f.first) { idx = static_cast<int>(i); break; }
                }
                if (idx < 0) {
                    fail(f.second->loc, "struct '" + sdef->name + "' has no field '" + f.first + "'");
                }
                std::unordered_map<long long, ConstVal> csubst;
                for (size_t ci = 0; ci < constArgs.size(); ++ci) {
                    csubst[constParamKey(sdef->owner_id, static_cast<int>(ci))] = constArgs[ci];
                }
                TypePtr ft = pruneType(substituteType(sdef->resolved_field_types[idx],
                                                      subst, &csubst));
                checkExpr(f.second, ft);
            }
            if (seen.size() != sdef->fields.size()) {
                std::string missing;
                for (auto& f : sdef->fields) {
                    if (!seen.count(f.name)) {
                        if (!missing.empty()) missing += ", ";
                        missing += f.name;
                    }
                }
                fail(e->loc, "missing field(s) in struct literal: " + missing);
            }
            for (size_t i = 0; i < freshArgs.size(); ++i) {
                TypePtr arg = pruneType(freshArgs[i]);
                if (arg->kind == TypeKind::TypeVar) {
                    fail(e->loc, "cannot infer type argument " + std::to_string(i + 1) +
                                     " of struct '" + sdef->name + "'");
                }
                freshArgs[i] = arg;
            }
            deferTypeBoundCheck(sdef->type_params, freshArgs, e->loc);
            t = makeStructType(sdef, freshArgs, constArgs);
            break;
        }
    }

    if (!t) t = makePrimType(TypeKind::Unit);
    t = pruneType(t);
    e->type = t;
    if (expected) {
        TypePtr ex = pruneType(expected);
        if (t->kind != TypeKind::Never) {
            if (!unify(ex, t)) {
                // Expected-type-driven coercion from a concrete type (or a
                // bounded type parameter) to a trait object.
                if (ex->kind == TypeKind::Pointer && t->kind == TypeKind::Pointer &&
                    ex->args.size() == 1 && t->args.size() == 1 && !ex->isMut &&
                    t->isMut && unify(ex->args[0], t->args[0])) {
                    // `*mut T` coerces implicitly to `*const T` (the address
                    // value is copied unchanged).
                    TypePtr coerced = makePointerType(pruneType(t->args[0]), false);
                    e->type = coerced;
                    t = coerced;
                } else if (ex->kind == TypeKind::Dyn && t->kind != TypeKind::Dyn &&
                    typeImplementsTrait(t, ex->tdef)) {
                    e->coerce_from = t;
                    e->type = ex;
                    t = ex;
                } else if (ex->kind == TypeKind::Dyn && t->kind == TypeKind::Dyn) {
                    if (ex->tdef && t->tdef && ex->tdef != t->tdef &&
                        traitIsAncestor(t->tdef, ex->tdef)) {
                        // `dyn Sub` upcasts to `dyn Super` (the vtable stores
                        // pointers to its supertrait vtables).
                        e->coerce_from = t;
                        e->type = ex;
                        t = ex;
                    } else {
                        fail(e->loc, "cannot coerce trait object '" + typeToString(t) +
                                         "' to '" + typeToString(ex) + "'");
                    }
                } else if (ex->kind == TypeKind::Dyn) {
                    fail(e->loc, "type '" + typeToString(t) + "' does not implement trait '" +
                                     (ex->tdef ? ex->tdef->name : std::string("?")) +
                                     "'; cannot coerce to '" + typeToString(ex) + "'");
                } else {
                    fail(e->loc, "type mismatch: expected " + typeToString(ex) + ", found " +
                                     typeToString(t));
                }
            }
        }
    }
    return pruneType(e->type);
}

TypePtr Sema::checkIdent(const ExprPtr& e, const TypePtr& expected) {
    const std::string& name = e->str_value;
    if (VarInfo* v = lookupVar(name)) {
        if (v->lambda_depth < current_lambda_depth_) {
            for (auto* set : active_lambda_captures_) set->insert(name);
        }
        e->ref_kind = RefKind::Local;
        e->ref_name = name;
        return v->type;
    }
    auto cpit = current_const_params_.find(name);
    if (cpit != current_const_params_.end()) {
        e->ref_kind = RefKind::ConstParam;
        e->const_param_owner = cpit->second.owner_id;
        e->const_param_index = cpit->second.index;
        e->ref_name = name;
        return makePrimType(TypeKind::Int);
    }
    if (name == "PI") {
        e->ref_kind = RefKind::BuiltinConst;
        e->ref_name = "PI";
        return makePrimType(TypeKind::Float);
    }
    if (name.rfind("Ordering::", 0) == 0) {
        static const struct {
            const char* name;
            int value;
        } orders[] = {
            {"Ordering::Relaxed", kOrderingRelaxed},
            {"Ordering::Acquire", kOrderingAcquire},
            {"Ordering::Release", kOrderingRelease},
            {"Ordering::AcqRel", kOrderingAcqRel},
            {"Ordering::SeqCst", kOrderingSeqCst},
        };
        for (const auto& entry : orders) {
            if (name == entry.name) {
                e->ref_kind = RefKind::BuiltinConst;
                e->ref_name = entry.name;
                return makeOrderingType();
            }
        }
        fail(e->loc, "type 'Ordering' has no associated constant '" + name.substr(10) +
                         "' (expected Relaxed, Acquire, Release, AcqRel, or SeqCst)");
    }
    auto cit = res_.consts.find(name);
    if (cit != res_.consts.end()) {
        checkConst(cit->second);
        e->ref_kind = RefKind::Const;
        e->ref_name = name;
        return cit->second->resolved_type;
    }
    auto fit = res_.functions.find(name);
    if (fit != res_.functions.end()) {
        FnDecl* fn = fit->second;
        e->ref_kind = RefKind::Function;
        e->ref_name = name;
        if (!fn->const_params.empty()) {
            fail(e->loc, "generic function '" + name +
                             "' with const parameters must be called directly");
        }
        if (fn->is_unsafe) {
            fail(e->loc, "cannot use unsafe function '" + name +
                             "' as a value; call it inside an unsafe block or unsafe fn");
        }
        if (fn->type_param_count == 0) {
            return makeFunctionType(fn->resolved_params, fn->resolved_ret);
        }
        if (!expected) {
            fail(e->loc, "generic function '" + name +
                             "' needs a function type context or must be called directly");
        }
        TypePtr ex = pruneType(expected);
        if (ex->kind != TypeKind::Function) {
            fail(e->loc, "generic function '" + name + "' requires a function type context");
        }
        std::unordered_map<long long, TypePtr> subst;
        std::vector<TypePtr> args;
        for (int i = 0; i < fn->type_param_count; ++i) {
            TypePtr tv = freshTypeVar();
            args.push_back(tv);
            subst[typeParamKey(fn->owner_id, i)] = tv;
        }
        TypePtr inst = substituteType(makeFunctionType(fn->resolved_params, fn->resolved_ret), subst);
        if (!unify(ex, inst)) {
            fail(e->loc, "generic function '" + name + "' does not match expected type " +
                             typeToString(ex));
        }
        std::vector<TypePtr> concrete;
        for (auto& a : args) concrete.push_back(pruneType(a));
        checkTraitBounds(fn->resolved_type_params, concrete, e->loc);
        e->ref_type_args = concrete;
        return inst;
    }
    if (builtin_funcs_.count(name)) {
        fail(e->loc, "builtin function '" + name + "' cannot be used as a value");
    }
    size_t sep = name.find("::");
    if (sep != std::string::npos) {
        std::string prefix = name.substr(0, sep);
        std::string suffix = name.substr(sep + 2);
        if (suffix.find("::") != std::string::npos) {
            fail(e->loc, "invalid qualified name '" + name + "'");
        }
        bool builtinBox = prefix == "Box" && !res_.structs.count("Box") &&
                          !res_.enums.count("Box") && !alias_decls_.count("Box");
        if (builtinBox) {
            if (suffix == "new") fail(e->loc, "static method 'Box::new' must be called");
            fail(e->loc, "type 'Box' has no static method '" + suffix + "'");
        }
        if (prefix == "Set") {
            if (suffix == "new") fail(e->loc, "static method 'Set::new' must be called");
            fail(e->loc, "type 'Set' has no static method '" + suffix + "'");
        }
        if (prefix == "Map") {
            if (suffix == "new") fail(e->loc, "static method 'Map::new' must be called");
            fail(e->loc, "type 'Map' has no static method '" + suffix + "'");
        }
        if (prefix == "Mutex" || prefix == "RwLock" || prefix == "Condvar" ||
            prefix == "Once" || prefix == "MutexGuard" || prefix == "RwReadGuard" ||
            prefix == "RwWriteGuard") {
            bool hasCtor = prefix == "Mutex" || prefix == "RwLock" ||
                           prefix == "Condvar" || prefix == "Once";
            if (hasCtor && suffix == "new") {
                fail(e->loc, "static method '" + name + "' must be called");
            }
            fail(e->loc, "type '" + prefix + "' has no static method '" + suffix + "'");
        }
        {
            AtomicKind ak = AtomicKind::U32;
            if (atomicKindFromName(prefix, &ak)) {
                if (suffix == "new") {
                    fail(e->loc, "static method '" + name + "' must be called");
                }
                fail(e->loc, "type '" + prefix + "' has no static method '" + suffix + "'");
            }
        }
        auto eit = res_.enums.find(prefix);
        if (eit != res_.enums.end()) {
            return checkEnumConstructor(e, eit->second, suffix, false, expected);
        }
        if (res_.structs.count(prefix)) {
            fail(e->loc, "static method '" + name + "' must be called");
        }
        if (alias_decls_.count(prefix)) {
            TypePtr at = pruneType(resolveAlias(prefix, e->loc));
            if (at->kind == TypeKind::Enum) {
                bool hasVariant = false;
                for (auto& v : at->edef->variants) {
                    if (v.name == suffix) { hasVariant = true; break; }
                }
                if (hasVariant) {
                    return checkEnumConstructor(e, at->edef, suffix, false, expected, at);
                }
                fail(e->loc, "unknown name '" + name + "' (static methods must be called)");
            }
            if (at->kind == TypeKind::Struct) {
                fail(e->loc, "static method '" + name + "' must be called");
            }
            fail(e->loc, "type alias '" + prefix + "' does not name a struct or enum");
        }
        if (res_.traits.count(prefix)) {
            fail(e->loc, "trait '" + prefix +
                             "' has no associated functions: trait methods take self and are "
                             "called on a 'dyn " + prefix + "' value");
        }
        fail(e->loc, "unknown name '" + name + "'");
    }
    fail(e->loc, "unknown identifier '" + name + "'");
}

TypePtr Sema::checkEnumConstructor(const ExprPtr& e, EnumDecl* edef,
                                   const std::string& variantName, bool isCall,
                                   const TypePtr& expected,
                                   const TypePtr& fixedEnumType,
                                   const std::vector<TypePtr>* explicitArgs) {
    int vidx = -1;
    for (size_t i = 0; i < edef->variants.size(); ++i) {
        if (edef->variants[i].name == variantName) { vidx = static_cast<int>(i); break; }
    }
    if (vidx < 0) {
        fail(e->loc, "enum '" + edef->name + "' has no variant '" + variantName + "'");
    }
    EnumVariant& variant = edef->variants[vidx];
    std::unordered_map<long long, TypePtr> subst;
    std::vector<TypePtr> freshArgs;
    if (fixedEnumType) {
        TypePtr ft = pruneType(fixedEnumType);
        if (!ft || ft->kind != TypeKind::Enum || ft->edef != edef) {
            fail(e->loc, "internal error: enum alias type does not match constructor");
        }
        freshArgs = ft->args;
        for (int i = 0; i < edef->type_param_count; ++i) {
            subst[typeParamKey(edef->owner_id, i)] = freshArgs[i];
        }
    } else if (explicitArgs) {
        freshArgs = *explicitArgs;
        for (int i = 0; i < edef->type_param_count; ++i) {
            subst[typeParamKey(edef->owner_id, i)] = freshArgs[i];
        }
    } else {
        for (int i = 0; i < edef->type_param_count; ++i) {
            TypePtr tv = freshTypeVar();
            freshArgs.push_back(tv);
            subst[typeParamKey(edef->owner_id, i)] = tv;
        }
    }
    TypePtr enumType = makeEnumType(edef, freshArgs);
    if (expected) {
        TypePtr ex = pruneType(expected);
        // A `dyn Trait` expectation is handled by the outer checkExpr after
        // the enum's type arguments have been inferred from its payload.
        if (ex->kind != TypeKind::Dyn && !unify(ex, enumType)) {
            fail(e->loc, "type mismatch: expected " + typeToString(ex) + ", found " +
                             typeToString(enumType));
        }
    }
    bool anyNever = false;
    if (isCall) {
        if (e->args.size() != variant.resolved_types.size()) {
            fail(e->loc, "constructor '" + edef->name + "::" + variantName + "' expects " +
                             std::to_string(variant.resolved_types.size()) +
                             " argument(s), got " + std::to_string(e->args.size()));
        }
        for (size_t i = 0; i < e->args.size(); ++i) {
            TypePtr ft = pruneType(substituteType(variant.resolved_types[i], subst));
            TypePtr at = pruneType(checkExpr(e->args[i], ft));
            if (at->kind == TypeKind::Never) anyNever = true;
        }
    } else {
        if (!variant.resolved_types.empty()) {
            fail(e->loc, "constructor '" + edef->name + "::" + variantName +
                             "' requires arguments");
        }
    }
    std::vector<TypePtr> concrete;
    for (size_t i = 0; i < freshArgs.size(); ++i) {
        TypePtr a = pruneType(freshArgs[i]);
        if (a->kind == TypeKind::TypeVar && !anyNever) {
            fail(e->loc, "cannot infer type argument " + std::to_string(i + 1) +
                             " of enum '" + edef->name + "'; add a type annotation");
        }
        concrete.push_back(a);
    }
    if (anyNever) {
        if (isCall) {
            ExprPtr callee = e->a;
            callee->ref_kind = RefKind::EnumCtor;
            callee->ref_name = edef->name;
            callee->ref_variant = vidx;
            callee->ref_type_args = concrete;
        }
        return makePrimType(TypeKind::Never);
    }
    TypePtr resultType = makeEnumType(edef, concrete);
    if (!anyNever) {
        deferTypeBoundCheck(edef->type_params, concrete, e->loc);
    }
    if (isCall) {
        ExprPtr callee = e->a;
        callee->ref_kind = RefKind::EnumCtor;
        callee->ref_name = edef->name;
        callee->ref_variant = vidx;
        callee->ref_type_args = concrete;
        callee->type = resultType;
    } else {
        e->ref_kind = RefKind::EnumCtor;
        e->ref_name = edef->name;
        e->ref_variant = vidx;
        e->ref_type_args = concrete;
        e->type = resultType;
    }
    return resultType;
}

TypePtr Sema::checkUnary(const ExprPtr& e, const TypePtr& expected) {
    if (e->op == "*") {
        TypePtr ot = pruneType(checkExpr(e->a));
        if (ot->kind == TypeKind::Never) return makePrimType(TypeKind::Never);
        if (ot->kind != TypeKind::Pointer || ot->args.empty()) {
            fail(e->loc, "cannot dereference a value of type " + typeToString(ot) +
                             " (raw pointer '*const T' or '*mut T' required)");
        }
        requireUnsafe(e->loc, "dereferencing a raw pointer");
        return ot->args[0];
    }
    TypePtr ot = pruneType(checkExpr(e->a));
    if (ot->kind == TypeKind::Never) return makePrimType(TypeKind::Never);
    if (e->op == "-") {
        if (ot->kind == TypeKind::Int || ot->kind == TypeKind::Float) return ot;
        fail(e->loc, "unary '-' requires Int or Float, found " + typeToString(ot));
    }
    if (e->op == "!") {
        if (ot->kind == TypeKind::Bool) return makePrimType(TypeKind::Bool);
        fail(e->loc, "unary '!' requires Bool, found " + typeToString(ot));
    }
    if (e->op == "~") {
        if (ot->kind == TypeKind::Int) return makePrimType(TypeKind::Int);
        fail(e->loc, "unary '~' requires Int, found " + typeToString(ot));
    }
    fail(e->loc, "unknown unary operator '" + e->op + "'");
}

TypePtr Sema::checkBinary(const ExprPtr& e, const TypePtr& expected) {
    const std::string& op = e->op;
    if (op == "&&" || op == "||") {
        TypePtr lt = pruneType(checkExpr(e->a, makePrimType(TypeKind::Bool)));
        if (lt->kind == TypeKind::Never) return makePrimType(TypeKind::Never);
        if (lt->kind != TypeKind::Bool) {
            fail(e->loc, "logical operator '" + op + "' requires Bool, found " + typeToString(lt));
        }
        TypePtr rt = pruneType(checkExpr(e->b, makePrimType(TypeKind::Bool)));
        if (rt->kind != TypeKind::Never && rt->kind != TypeKind::Bool) {
            fail(e->loc, "logical operator '" + op + "' requires Bool, found " + typeToString(rt));
        }
        return makePrimType(TypeKind::Bool);
    }

    TypePtr lt = pruneType(checkExpr(e->a));
    if (lt->kind == TypeKind::Never) return makePrimType(TypeKind::Never);
    if (lt->kind == TypeKind::TypeVar) {
        fail(e->loc, "operator '" + op + "' cannot be applied to a value of unknown type");
    }
    TypePtr rt = pruneType(checkExpr(e->b, lt));
    if (rt->kind == TypeKind::Never) return makePrimType(TypeKind::Never);

    auto isNum = [](const TypePtr& t) {
        return t->kind == TypeKind::Int || t->kind == TypeKind::Float;
    };

    if (op == "+") {
        if (lt->kind == TypeKind::Int && rt->kind == TypeKind::Int) return lt;
        if (lt->kind == TypeKind::Float && rt->kind == TypeKind::Float) return lt;
        if (lt->kind == TypeKind::String && rt->kind == TypeKind::String) return lt;
        fail(e->loc, "operator '+' is not defined for " + typeToString(lt) + " and " +
                         typeToString(rt));
    }
    if (op == "-" || op == "*" || op == "/" || op == "%") {
        if (isNum(lt) && unify(lt, rt)) return lt;
        fail(e->loc, "operator '" + op + "' requires matching Int or Float operands, found " +
                         typeToString(lt) + " and " + typeToString(rt));
    }
    if (op == "&" || op == "|" || op == "^" || op == "<<" || op == ">>") {
        if (lt->kind == TypeKind::Int && rt->kind == TypeKind::Int) return lt;
        fail(e->loc, "operator '" + op + "' requires Int operands, found " +
                         typeToString(lt) + " and " + typeToString(rt));
    }
    if (op == "<" || op == "<=" || op == ">" || op == ">=") {
        if (unify(lt, rt) && isOrderable(lt)) return makePrimType(TypeKind::Bool);
        fail(e->loc, "operator '" + op + "' requires matching Int, Float, or String operands, found " +
                         typeToString(lt) + " and " + typeToString(rt));
    }
    if (op == "==" || op == "!=") {
        if (unify(lt, rt) && isEqualityComparable(lt)) return makePrimType(TypeKind::Bool);
        fail(e->loc, "operator '" + op + "' is not defined for " + typeToString(lt) +
                         " and " + typeToString(rt));
    }
    fail(e->loc, "unknown binary operator '" + op + "'");
}

bool Sema::isLValueKind(const ExprPtr& e) const {
    return e && (e->kind == Expr::Kind::Ident || e->kind == Expr::Kind::Field ||
                 e->kind == Expr::Kind::Index ||
                 (e->kind == Expr::Kind::Unary && e->op == "*"));
}

bool Sema::isMutablePlace(const ExprPtr& e, const SourceLoc& loc, const std::string& what) {
    if (!e) fail(loc, "cannot mutate " + what);
    if (e->kind == Expr::Kind::Ident) {
        VarInfo* v = lookupVar(e->str_value);
        if (!v) {
            fail(loc, "cannot mutate " + what + ": '" + e->str_value +
                          "' is not a mutable variable");
        }
        if (!v->mutable_) {
            fail(loc, "cannot mutate " + what + ": '" + e->str_value + "' is immutable");
        }
        if (v->lambda_depth != current_lambda_depth_) {
            fail(loc, "cannot mutate " + what + ": '" + e->str_value +
                          "' is captured by value in a closure");
        }
        for (const std::string& root : protected_iter_roots_) {
            if (root == e->str_value) {
                fail(loc, "cannot mutate " + what + ": '" + e->str_value +
                              "' is being iterated over by an active for loop");
            }
        }
        return true;
    }
    if (e->kind == Expr::Kind::Field || e->kind == Expr::Kind::Index) {
        return isMutablePlace(e->a, loc, what);
    }
    if (e->kind == Expr::Kind::Unary && e->op == "*") {
        TypePtr pt = e->a ? pruneType(e->a->type) : nullptr;
        if (pt && pt->kind == TypeKind::Pointer) {
            if (pt->isMut) return true;
            fail(loc, "cannot mutate " + what +
                          ": cannot write through a '*const' pointer (use a '*mut' pointer)");
        }
        fail(loc, "cannot mutate " + what + ": expression is not a mutable place");
    }
    fail(loc, "cannot mutate " + what + ": expression is not a mutable place");
}

TypePtr Sema::checkAssign(const ExprPtr& e, const TypePtr& expected) {
    if (!isLValueKind(e->a)) {
        fail(e->loc, "invalid assignment target");
    }
    TypePtr targetType = pruneType(checkExpr(e->a));
    if (targetType->kind == TypeKind::Never) {
        fail(e->loc, "cannot assign to an expression of type Never");
    }
    if (e->a->kind == Expr::Kind::Index) {
        TypePtr base = pruneType(e->a->a->type);
        if (base->kind == TypeKind::String) {
            fail(e->loc, "strings are immutable; cannot assign to a string index");
        }
    }
    if (e->a->kind == Expr::Kind::Unary && e->a->op == "*") {
        TypePtr pt = e->a->a ? pruneType(e->a->a->type) : nullptr;
        if (pt && pt->kind == TypeKind::Pointer && !pt->isMut) {
            fail(e->loc, "cannot assign through a '*const' pointer; use a '*mut' pointer");
        }
    }
    isMutablePlace(e->a, e->loc, "assignment target");

    if (e->op != "=") {
        bool ok = false;
        if (e->op == "+=") {
            ok = targetType->kind == TypeKind::Int || targetType->kind == TypeKind::Float ||
                 targetType->kind == TypeKind::String;
        } else if (e->op == "-=" || e->op == "*=" || e->op == "/=" || e->op == "%=") {
            ok = targetType->kind == TypeKind::Int || targetType->kind == TypeKind::Float;
        } else if (e->op == "&=" || e->op == "|=" || e->op == "^=" ||
                   e->op == "<<=" || e->op == ">>=") {
            ok = targetType->kind == TypeKind::Int;
        }
        if (!ok) {
            fail(e->loc, "compound assignment '" + e->op + "' is not defined for " +
                             typeToString(targetType));
        }
    }

    TypePtr rhs = pruneType(checkExpr(e->b, targetType));
    if (rhs->kind == TypeKind::Never && e->op != "=") {
        fail(e->loc, "right-hand side of compound assignment cannot have type Never");
    }
    if (rhs->kind != TypeKind::Never) {
        requireAssignable(targetType, rhs, e->loc, "assignment");
    }
    return makePrimType(TypeKind::Unit);
}

TypePtr Sema::checkIf(const ExprPtr& e, const TypePtr& expected) {
    TypePtr cond = pruneType(checkExpr(e->a, makePrimType(TypeKind::Bool)));
    if (cond->kind == TypeKind::Never) {
        fail(e->loc, "if condition cannot have type Never");
    }
    if (cond->kind != TypeKind::Bool) {
        fail(e->loc, "if condition must be Bool, found " + typeToString(cond));
    }
    if (e->c) {
        checkBlock(e->block, expected, true);
        TypePtr elseType = checkExpr(e->c, expected);
        TypePtr thenType = pruneType(e->block->type);
        return joinTypes(thenType, elseType, e->loc);
    }
    checkBlock(e->block, makePrimType(TypeKind::Unit), true);
    return makePrimType(TypeKind::Unit);
}

TypePtr Sema::checkTry(const ExprPtr& e, const TypePtr& expected) {
    TypePtr ot = pruneType(checkExpr(e->a));
    if (ot->kind == TypeKind::Never) return makePrimType(TypeKind::Never);
    if (isOptionType(ot)) {
        if (!isOptionType(current_ret_)) {
            fail(e->loc, "'?' on Option requires the enclosing function or closure to return Option");
        }
        return ot->args[0];
    }
    if (isResultType(ot)) {
        if (!isResultType(current_ret_)) {
            fail(e->loc, "'?' on Result requires the enclosing function or closure to return Result");
        }
        TypePtr retE = pruneType(current_ret_)->args[1];
        if (!unify(ot->args[1], retE)) {
            fail(e->loc, "'?' error type mismatch: Result error type is " +
                             typeToString(ot->args[1]) + " but enclosing function returns " +
                             typeToString(current_ret_));
        }
        return ot->args[0];
    }
    fail(e->loc, "'?' requires an Option or Result value, found " + typeToString(ot));
}

TypePtr Sema::checkLambda(const ExprPtr& e, const TypePtr& expected) {
    TypePtr ex = expected ? pruneType(expected) : nullptr;
    TypePtr expectedFn;
    if (ex && ex->kind == TypeKind::Function) expectedFn = ex;

    std::vector<TypePtr> paramTypes;
    std::unordered_set<std::string> names;
    for (size_t i = 0; i < e->lambda_params.size(); ++i) {
        const LambdaParam& p = e->lambda_params[i];
        if (!names.insert(p.name).second) {
            fail(p.loc, "duplicate lambda parameter '" + p.name + "'");
        }
        TypePtr pt;
        if (p.type) {
            pt = resolveTypeExpr(p.type, current_type_params_, false);
        } else if (expectedFn && i < expectedFn->args.size()) {
            pt = expectedFn->args[i];
        } else {
            fail(p.loc, "lambda parameter '" + p.name + "' needs a type annotation");
        }
        paramTypes.push_back(pt);
    }
    if (expectedFn && expectedFn->args.size() != paramTypes.size()) {
        fail(e->loc, "lambda expects " + std::to_string(paramTypes.size()) +
                         " parameter(s), but the expected function type has " +
                         std::to_string(expectedFn->args.size()));
    }

    TypePtr ret;
    if (e->lambda_ret) {
        ret = resolveTypeExpr(e->lambda_ret, current_type_params_, true);
    } else if (expectedFn) {
        ret = expectedFn->ret;
    } else {
        ret = freshTypeVar();
    }

    TypePtr savedRet = current_ret_;
    auto savedTypeParams = current_type_params_;
    int savedLambdaDepth = current_lambda_depth_;
    int savedLoopDepth = loop_depth_;
    bool savedAllowReturn = allow_return_;

    current_ret_ = ret;
    current_lambda_depth_ = savedLambdaDepth + 1;
    loop_depth_ = 0;
    allow_return_ = true;

    pushScope();
    for (size_t i = 0; i < e->lambda_params.size(); ++i) {
        VarInfo vi;
        vi.type = paramTypes[i];
        vi.mutable_ = false;
        vi.lambda_depth = current_lambda_depth_;
        vi.loc = e->lambda_params[i].loc;
        declareVar(e->lambda_params[i].name, vi, e->lambda_params[i].loc);
    }

    TypePtr bodyType;
    std::unordered_set<std::string> captures;
    active_lambda_captures_.push_back(&captures);
    if (e->lambda_is_block) {
        checkBlock(e->block, ret, false);
        bodyType = pruneType(e->block->type);
    } else {
        bodyType = pruneType(checkExpr(e->lambda_body, ret));
    }
    active_lambda_captures_.pop_back();

    TypePtr retP = pruneType(ret);
    if (bodyType->kind == TypeKind::Never) {
        if (retP->kind == TypeKind::TypeVar) {
            retP->var->binding = makePrimType(TypeKind::Never);
            retP = pruneType(retP);
        }
    } else if (retP->kind != TypeKind::Never) {
        requireAssignable(retP, bodyType, e->loc, "lambda body");
        retP = pruneType(retP);
    } else {
        fail(e->loc, "lambda declared Never must diverge");
    }

    popScope();
    current_ret_ = savedRet;
    current_type_params_ = savedTypeParams;
    current_lambda_depth_ = savedLambdaDepth;
    loop_depth_ = savedLoopDepth;
    allow_return_ = savedAllowReturn;

    e->lambda_param_types = paramTypes;
    e->lambda_ret_type = retP;
    e->lambda_captures.assign(captures.begin(), captures.end());
    std::sort(e->lambda_captures.begin(), e->lambda_captures.end());
    return makeFunctionType(paramTypes, retP);
}

// ---------------------------------------------------------------------------
// Pattern matching
// ---------------------------------------------------------------------------

// True if a binding pattern occurs anywhere inside `p` (including inside
// enum-variant arguments or or-pattern alternatives).
static bool patternContainsBinding(const PatternPtr& p) {
    if (!p) return false;
    if (p->kind == Pattern::Kind::Binding) return true;
    // An array pattern's rest binding (`..rest`) is not stored in `args`;
    // it is still a binding for the or-pattern restriction.
    if (p->kind == Pattern::Kind::Array && p->rest_has_binding &&
        p->rest_name != "_") {
        return true;
    }
    for (auto& a : p->args) {
        if (patternContainsBinding(a)) return true;
    }
    // Struct patterns keep their parsed fields separately until Sema
    // normalises them into `args`; inspect both so or-patterns reject bindings
    // inside struct alternatives before the alternative is checked.
    for (auto& f : p->struct_fields) {
        if (patternContainsBinding(f.second)) return true;
    }
    return false;
}

// True if the pattern matches every possible value of its type. This is
// intentionally conservative (only wildcard/binding and or-patterns made of
// catch-all alternatives, plus struct patterns whose every field is
// irrefutable); it drives the unreachable-arm diagnostic, not exhaustiveness
// (which uses the pattern matrix below).
static bool patternIsCatchAll(const PatternPtr& p) {
    if (!p) return false;
    if (p->kind == Pattern::Kind::Wildcard || p->kind == Pattern::Kind::Binding) {
        return true;
    }
    if (p->kind == Pattern::Kind::Struct) {
        // Sema fills `args` with one pattern per struct field (omitted fields
        // become wildcards), so the field checks are complete.
        for (auto& a : p->args) {
            if (!patternIsCatchAll(a)) return false;
        }
        return true;
    }
    if (p->kind == Pattern::Kind::Array) {
        // Only a rest pattern with no element patterns (`[..]`) matches every
        // array. Fixed-length patterns and rest patterns with element
        // constraints are refutable (they reject other lengths/elements).
        return p->has_rest && p->args.empty();
    }
    if (p->kind == Pattern::Kind::Or) {
        for (auto& a : p->args) {
            if (patternIsCatchAll(a)) return true;
        }
    }
    return false;
}

// Field types of a struct type with its type arguments substituted, in
// declaration order (mirrors NativeCodegen::structFieldTypes).
static std::vector<TypePtr> patternStructFieldTypes(const TypePtr& st) {
    std::vector<TypePtr> out;
    if (!st || st->kind != TypeKind::Struct || !st->sdef) return out;
    StructDecl* sd = st->sdef;
    std::unordered_map<long long, TypePtr> subst;
    for (int i = 0; i < sd->type_param_count && i < static_cast<int>(st->args.size()); ++i) {
        subst[typeParamKey(sd->owner_id, i)] = st->args[i];
    }
    for (auto& ft : sd->resolved_field_types) {
        out.push_back(pruneType(substituteType(ft, subst)));
    }
    return out;
}

void Sema::checkPattern(const PatternPtr& p, const TypePtr& scrutinee,
                        std::unordered_set<std::string>& bindingNames) {
    DepthGuard dg(*this, p->loc);
    TypePtr st = pruneType(scrutinee);
    p->type = st;
    switch (p->kind) {
        case Pattern::Kind::Wildcard:
            return;
        case Pattern::Kind::Binding: {
            if (!bindingNames.insert(p->name).second) {
                fail(p->loc, "duplicate pattern binding '" + p->name + "'");
            }
            VarInfo vi;
            vi.type = st;
            vi.mutable_ = false;
            vi.lambda_depth = current_lambda_depth_;
            vi.loc = p->loc;
            declareVar(p->name, vi, p->loc);
            return;
        }
        case Pattern::Kind::IntLit:
            if (st->kind != TypeKind::Int) {
                fail(p->loc, "integer pattern cannot match value of type " + typeToString(st));
            }
            return;
        case Pattern::Kind::BoolLit:
            if (st->kind != TypeKind::Bool) {
                fail(p->loc, "boolean pattern cannot match value of type " + typeToString(st));
            }
            return;
        case Pattern::Kind::StringLit:
            if (st->kind != TypeKind::String) {
                fail(p->loc, "string pattern cannot match value of type " + typeToString(st));
            }
            return;
        case Pattern::Kind::IntRange: {
            if (!p->range_lo_is_int || !p->range_hi_is_int) {
                fail(p->loc, "range pattern bounds must be integer literals");
            }
            if (st->kind != TypeKind::Int) {
                fail(p->loc, "range pattern cannot match value of type " + typeToString(st));
            }
            // Bounds are parsed as integer literals; reject reversed/empty
            // ranges. `..=hi` is inclusive on both sides, `lo..` / `..hi` leave
            // one side of the Int domain open.
            if (p->range_has_lo && p->range_has_hi) {
                bool bad = p->range_inclusive ? (p->range_lo > p->range_hi)
                                              : (p->range_lo >= p->range_hi);
                if (bad) {
                    fail(p->loc, "range pattern has reversed or empty bounds");
                }
            } else if (!p->range_has_lo && p->range_has_hi && !p->range_inclusive &&
                       p->range_hi == std::numeric_limits<int64_t>::min()) {
                fail(p->loc, "range pattern has reversed or empty bounds");
            }
            return;
        }
        case Pattern::Kind::Struct: {
            if (st->kind != TypeKind::Struct || !st->sdef) {
                fail(p->loc, "struct pattern cannot match value of type " + typeToString(st));
            }
            StructDecl* sd = st->sdef;
            bool nameOk = p->name == sd->name;
            if (!nameOk && alias_decls_.count(p->name)) {
                TypePtr at = pruneType(resolveAlias(p->name, p->loc));
                if (at->kind == TypeKind::Struct && at->sdef == sd) nameOk = true;
            }
            if (!nameOk) {
                fail(p->loc, "struct pattern '" + p->name + "' does not match struct '" +
                                 sd->name + "'");
            }
            std::vector<TypePtr> fieldTypes = patternStructFieldTypes(st);
            if (fieldTypes.size() != sd->fields.size()) {
                fail(p->loc, "internal error: struct pattern field count mismatch");
            }
            // Validate field names before touching scopes so unknown/duplicate
            // fields are reported before any binding side effects.
            std::vector<int> fieldIndex(p->struct_fields.size(), -1);
            std::vector<bool> seen(sd->fields.size(), false);
            for (size_t i = 0; i < p->struct_fields.size(); ++i) {
                const std::string& fname = p->struct_fields[i].first;
                int idx = -1;
                for (size_t j = 0; j < sd->fields.size(); ++j) {
                    if (sd->fields[j].name == fname) {
                        idx = static_cast<int>(j);
                        break;
                    }
                }
                if (idx < 0) {
                    fail(p->struct_fields[i].second ? p->struct_fields[i].second->loc : p->loc,
                         "struct '" + sd->name + "' has no field '" + fname + "'");
                }
                if (seen[idx]) {
                    fail(p->struct_fields[i].second ? p->struct_fields[i].second->loc : p->loc,
                         "duplicate field '" + fname + "' in struct pattern for '" + sd->name +
                             "'");
                }
                seen[idx] = true;
                fieldIndex[i] = idx;
            }
            if (!p->has_rest) {
                for (size_t j = 0; j < sd->fields.size(); ++j) {
                    if (!seen[j]) {
                        fail(p->loc, "missing field '" + sd->fields[j].name +
                                         "' in struct pattern for '" + sd->name +
                                         "' (add '..' to ignore the remaining fields)");
                    }
                }
            }
            // Fill `args` in declaration order; omitted fields (only possible
            // with `..`) are wildcards. Codegen and the pattern matrix rely on
            // this alignment.
            p->args.assign(sd->fields.size(), nullptr);
            for (size_t i = 0; i < p->struct_fields.size(); ++i) {
                p->args[fieldIndex[i]] = p->struct_fields[i].second;
            }
            for (size_t j = 0; j < p->args.size(); ++j) {
                if (!p->args[j]) {
                    auto w = std::make_shared<Pattern>();
                    w->kind = Pattern::Kind::Wildcard;
                    w->loc = p->loc;
                    w->type = fieldTypes[j];
                    p->args[j] = w;
                }
            }
            for (size_t j = 0; j < p->args.size(); ++j) {
                checkPattern(p->args[j], fieldTypes[j], bindingNames);
            }
            return;
        }
        case Pattern::Kind::Array: {
            if (st->kind != TypeKind::Array || st->args.empty()) {
                fail(p->loc, "array pattern cannot match value of type " + typeToString(st));
            }
            if (p->rest_duplicate) {
                fail(p->loc, "an array pattern may contain at most one rest pattern '..'");
            }
            if (p->has_rest) {
                if (p->rest_pos < 0 || p->rest_pos > static_cast<int>(p->args.size())) {
                    fail(p->loc, "internal error: malformed array pattern rest position");
                }
            } else if (p->rest_pos != -1 || p->rest_has_binding) {
                fail(p->loc, "internal error: malformed array pattern");
            }
            TypePtr elem = st->args[0];
            auto bindRest = [&]() {
                if (!p->has_rest || !p->rest_has_binding) return;
                if (p->rest_name.empty() || p->rest_name == "_") return;
                if (!bindingNames.insert(p->rest_name).second) {
                    fail(p->loc, "duplicate pattern binding '" + p->rest_name + "'");
                }
                VarInfo vi;
                vi.type = st;  // the rest binding is an Array<T> snapshot
                vi.mutable_ = false;
                vi.lambda_depth = current_lambda_depth_;
                vi.loc = p->loc;
                declareVar(p->rest_name, vi, p->loc);
            };
            for (size_t i = 0; i < p->args.size(); ++i) {
                if (p->has_rest && p->rest_pos == static_cast<int>(i)) bindRest();
                checkPattern(p->args[i], elem, bindingNames);
            }
            if (p->has_rest && p->rest_pos == static_cast<int>(p->args.size())) {
                bindRest();
            }
            return;
        }
        case Pattern::Kind::Or: {
            if (p->args.size() < 2) {
                fail(p->loc, "or-pattern must have at least two alternatives");
            }
            if (patternContainsBinding(p)) {
                fail(p->loc,
                     "or-pattern bindings are not supported yet; use separate arms or a guard");
            }
            // Bindings are rejected above, so alternatives cannot introduce
            // names into the surrounding scope.
            std::unordered_set<std::string> altBindings;
            for (auto& alt : p->args) {
                checkPattern(alt, st, altBindings);
            }
            return;
        }
        case Pattern::Kind::EnumVariant: {
            if (st->kind != TypeKind::Enum || !st->edef) {
                fail(p->loc, "enum pattern cannot match value of type " + typeToString(st));
            }
            EnumDecl* edef = st->edef;
            size_t sep = p->path.find("::");
            if (sep == std::string::npos) {
                fail(p->loc, "enum variant pattern must be qualified as Enum::Variant");
            }
            std::string prefix = p->path.substr(0, sep);
            std::string vname = p->path.substr(sep + 2);
            if (vname.find("::") != std::string::npos) {
                fail(p->loc, "invalid enum variant pattern '" + p->path + "'");
            }
            if (prefix != edef->name) {
                bool aliasOk = false;
                if (alias_decls_.count(prefix)) {
                    TypePtr at = pruneType(resolveAlias(prefix, p->loc));
                    if (at->kind == TypeKind::Enum && at->edef == edef) {
                        std::unordered_map<long long, TypePtr> binds;
                        if (matchTypePattern(at, st, binds)) aliasOk = true;
                    }
                }
                if (!aliasOk) {
                    fail(p->loc, "pattern '" + p->path + "' does not match enum '" + edef->name + "'");
                }
            }
            int vidx = -1;
            for (size_t i = 0; i < edef->variants.size(); ++i) {
                if (edef->variants[i].name == vname) { vidx = static_cast<int>(i); break; }
            }
            if (vidx < 0) {
                fail(p->loc, "enum '" + edef->name + "' has no variant '" + vname + "'");
            }
            EnumVariant& variant = edef->variants[vidx];
            p->enum_def = edef;
            p->variant_index = vidx;
            if (p->args.size() != variant.resolved_types.size()) {
                fail(p->loc, "pattern '" + p->path + "' expects " +
                                 std::to_string(variant.resolved_types.size()) +
                                 " binding(s), got " + std::to_string(p->args.size()));
            }
            std::unordered_map<long long, TypePtr> subst;
            for (int i = 0; i < edef->type_param_count; ++i) {
                subst[typeParamKey(edef->owner_id, i)] = st->args[i];
            }
            for (size_t i = 0; i < p->args.size(); ++i) {
                TypePtr ft = pruneType(substituteType(variant.resolved_types[i], subst));
                checkPattern(p->args[i], ft, bindingNames);
            }
            return;
        }
    }
}

TypePtr Sema::checkMatch(const ExprPtr& e, const TypePtr& expected) {
    // `if let` / `while let` are parsed as Match nodes (see parser.cpp). Their
    // typing mirrors `if` / `while`: without an else branch the then-block
    // must be Unit (or Never) and the whole expression is Unit, just like
    // `if cond { ... }`; a `while let` body is checked against Unit like a
    // `while` body. The implicit wildcard arm is synthetic and never reported
    // as unreachable.
    const bool unitArms = e->match_sugar == Expr::MatchSugar::IfLetNoElse ||
                          e->match_sugar == Expr::MatchSugar::WhileLet;
    TypePtr armExpected = unitArms ? makePrimType(TypeKind::Unit) : expected;
    const char* subject = e->match_sugar == Expr::MatchSugar::WhileLet ? "while let scrutinee"
                        : e->match_sugar == Expr::MatchSugar::IfLet ||
                                  e->match_sugar == Expr::MatchSugar::IfLetNoElse
                              ? "if let scrutinee"
                              : "match value";
    TypePtr st = pruneType(checkExpr(e->a));
    if (st->kind == TypeKind::Never) {
        fail(e->loc, std::string(subject) + " cannot have type Never");
    }
    if (st->kind == TypeKind::TypeVar) {
        fail(e->loc, "cannot match on a value with an unknown type");
    }
    if (e->arms.empty()) fail(e->loc, "match must have at least one arm");

    bool catchAll = false;
    TypePtr result;
    bool haveResult = false;

    for (size_t ai = 0; ai < e->arms.size(); ++ai) {
        MatchArm& arm = e->arms[ai];
        if (catchAll && !arm.synthetic) {
            fail(arm.loc, "unreachable match arm after a catch-all pattern");
        }

        pushScope();
        std::unordered_set<std::string> bindingNames;
        checkPattern(arm.pattern, st, bindingNames);

        if (arm.guard) {
            TypePtr gt = pruneType(checkExpr(arm.guard, makePrimType(TypeKind::Bool)));
            if (gt->kind != TypeKind::Bool && gt->kind != TypeKind::Never) {
                fail(arm.guard->loc, "match guard must be Bool, found " + typeToString(gt));
            }
        }

        // A guarded arm never makes later arms unreachable: the guard may
        // fail at runtime and fall through to the next arm.
        if (!arm.guard && patternIsCatchAll(arm.pattern)) {
            catchAll = true;
        }

        TypePtr bodyType = checkExpr(arm.body, armExpected);
        popScope();
        if (!haveResult) {
            result = pruneType(bodyType);
            haveResult = true;
        } else {
            result = joinTypes(result, bodyType, arm.body->loc);
        }
    }

    std::vector<TypePtr> types = {st};
    std::vector<std::vector<PatternPtr>> rows;
    for (auto& arm : e->arms) {
        // Guarded arms do not contribute to exhaustiveness: they only cover
        // the cases for which the guard happens to evaluate to true.
        if (!arm.guard) rows.push_back({arm.pattern});
    }
    // Bound the pattern-matrix work so nested or-patterns / enums cannot make
    // exhaustiveness checking hang the compiler.
    int budget = 500000;
    if (!patternsCover(types, rows, e->loc, budget)) {
        if (st->kind == TypeKind::Array) {
            fail(e->loc,
                 "non-exhaustive match; add a wildcard '_' arm or cover every case "
                 "(array patterns require a '_' catch-all arm unless every length and element "
                 "is covered)");
        }
        fail(e->loc, "non-exhaustive match; add a wildcard '_' arm or cover every case");
    }

    if (unitArms) return makePrimType(TypeKind::Unit);
    return result ? result : makePrimType(TypeKind::Unit);
}

// Expand a single pattern-matrix row whose first pattern is an or-pattern
// into one row per alternative (recursively, so nested ors also expand).
// Bindings inside or-patterns are rejected by checkPattern, so every
// alternative has the same binding environment.
static void expandOrPatternRows(const std::vector<PatternPtr>& row,
                                std::vector<std::vector<PatternPtr>>& out,
                                const SourceLoc& loc, int& budget) {
    if (--budget < 0) {
        throw CompileError(loc, "match patterns are too complex to check exhaustiveness");
    }
    if (row.empty()) {
        out.push_back(row);
        return;
    }
    const PatternPtr& p = row[0];
    if (p && p->kind == Pattern::Kind::Or) {
        for (auto& alt : p->args) {
            std::vector<PatternPtr> r;
            r.reserve(row.size());
            r.push_back(alt);
            r.insert(r.end(), row.begin() + 1, row.end());
            expandOrPatternRows(r, out, loc, budget);
        }
        return;
    }
    out.push_back(row);
}

bool Sema::patternsCover(const std::vector<TypePtr>& types,
                         const std::vector<std::vector<PatternPtr>>& rows,
                         const SourceLoc& loc, int& budget) const {
    if (types.empty()) return !rows.empty();
    if (--budget < 0) {
        fail(loc, "match patterns are too complex to check exhaustiveness");
    }
    std::vector<std::vector<PatternPtr>> flatRows;
    for (auto& row : rows) expandOrPatternRows(row, flatRows, loc, budget);
    if (flatRows.empty()) return false;
    // An empty row means the remaining columns are covered unconditionally
    // (for example `_` matching an enum whose payload has more columns).
    for (auto& row : flatRows) {
        if (row.empty()) return true;
    }
    TypePtr t = pruneType(types[0]);
    if (!t) return false;

    if (t->kind == TypeKind::Enum && t->edef) {
        EnumDecl* edef = t->edef;
        for (size_t vi = 0; vi < edef->variants.size(); ++vi) {
            std::unordered_map<long long, TypePtr> subst;
            for (int i = 0; i < edef->type_param_count && i < static_cast<int>(t->args.size()); ++i) {
                subst[typeParamKey(edef->owner_id, i)] = t->args[i];
            }
            std::vector<TypePtr> newTypes;
            for (auto& ft : edef->variants[vi].resolved_types) {
                newTypes.push_back(substituteType(ft, subst));
            }
            for (size_t i = 1; i < types.size(); ++i) newTypes.push_back(types[i]);
            std::vector<std::vector<PatternPtr>> newRows;
            for (auto& row : flatRows) {
                if (row.empty()) continue;
                PatternPtr p = row[0];
                if (p->kind == Pattern::Kind::Wildcard || p->kind == Pattern::Kind::Binding) {
                    newRows.emplace_back(row.begin() + 1, row.end());
                } else if (p->kind == Pattern::Kind::EnumVariant && p->enum_def == edef &&
                           p->variant_index == static_cast<int>(vi)) {
                    std::vector<PatternPtr> r = p->args;
                    r.insert(r.end(), row.begin() + 1, row.end());
                    newRows.push_back(std::move(r));
                }
            }
            if (!patternsCover(newTypes, newRows, loc, budget)) return false;
        }
        return true;
    }

    if (t->kind == TypeKind::Bool) {
        for (bool val : {false, true}) {
            std::vector<TypePtr> newTypes(types.begin() + 1, types.end());
            std::vector<std::vector<PatternPtr>> newRows;
            for (auto& row : flatRows) {
                if (row.empty()) continue;
                PatternPtr p = row[0];
                if (p->kind == Pattern::Kind::Wildcard || p->kind == Pattern::Kind::Binding) {
                    newRows.emplace_back(row.begin() + 1, row.end());
                } else if (p->kind == Pattern::Kind::BoolLit && p->bool_value == val) {
                    newRows.emplace_back(row.begin() + 1, row.end());
                }
            }
            if (!patternsCover(newTypes, newRows, loc, budget)) return false;
        }
        return true;
    }

    if (t->kind == TypeKind::Int) {
        // Partition the signed Int domain into atomic intervals at every
        // pattern boundary (a literal's value and value+1, a range's low bound
        // and high bound+1). Membership in every literal/range/wildcard
        // pattern is constant inside each interval, so one representative
        // value per interval decides whether the remaining columns are
        // covered for that whole interval. This is exact for Int columns.
        const int64_t kMin = std::numeric_limits<int64_t>::min();
        const int64_t kMax = std::numeric_limits<int64_t>::max();
        std::vector<int64_t> starts;
        starts.push_back(kMin);
        for (auto& row : flatRows) {
            if (row.empty() || !row[0]) continue;
            const PatternPtr& p = row[0];
            if (p->kind == Pattern::Kind::IntLit) {
                starts.push_back(p->int_value);
                if (p->int_value != kMax) starts.push_back(p->int_value + 1);
            } else if (p->kind == Pattern::Kind::IntRange) {
                if (p->range_has_lo) starts.push_back(p->range_lo);
                if (p->range_has_hi) {
                    int64_t end = p->range_inclusive ? p->range_hi : p->range_hi - 1;
                    if (end != kMax) starts.push_back(end + 1);
                }
            }
        }
        std::sort(starts.begin(), starts.end());
        starts.erase(std::unique(starts.begin(), starts.end()), starts.end());
        for (int64_t rep : starts) {
            std::vector<TypePtr> newTypes(types.begin() + 1, types.end());
            std::vector<std::vector<PatternPtr>> newRows;
            for (auto& row : flatRows) {
                if (row.empty() || !row[0]) continue;
                const PatternPtr& p = row[0];
                bool matches = false;
                switch (p->kind) {
                    case Pattern::Kind::Wildcard:
                    case Pattern::Kind::Binding:
                        matches = true;
                        break;
                    case Pattern::Kind::IntLit:
                        matches = p->int_value == rep;
                        break;
                    case Pattern::Kind::IntRange:
                        matches = true;
                        if (p->range_has_lo && rep < p->range_lo) matches = false;
                        if (matches && p->range_has_hi) {
                            matches = p->range_inclusive ? (rep <= p->range_hi)
                                                         : (rep < p->range_hi);
                        }
                        break;
                    default:
                        matches = false;
                        break;
                }
                if (!matches) continue;
                newRows.emplace_back(row.begin() + 1, row.end());
            }
            if (!patternsCover(newTypes, newRows, loc, budget)) return false;
        }
        return true;
    }

    if (t->kind == TypeKind::Struct && t->sdef) {
        // Struct patterns are product patterns: treat each field as a matrix
        // column (declaration order) and recurse on the field patterns.
        // Omitted fields were already filled with wildcards by Sema.
        StructDecl* sd = t->sdef;
        std::vector<TypePtr> fieldTypes = patternStructFieldTypes(t);
        size_t n = fieldTypes.size();
        std::vector<TypePtr> newTypes = fieldTypes;
        for (size_t i = 1; i < types.size(); ++i) newTypes.push_back(types[i]);
        std::vector<std::vector<PatternPtr>> newRows;
        for (auto& row : flatRows) {
            if (row.empty() || !row[0]) continue;
            const PatternPtr& p = row[0];
            std::vector<PatternPtr> r;
            if (p->kind == Pattern::Kind::Wildcard || p->kind == Pattern::Kind::Binding) {
                for (size_t j = 0; j < n; ++j) {
                    auto w = std::make_shared<Pattern>();
                    w->kind = Pattern::Kind::Wildcard;
                    w->type = fieldTypes[j];
                    r.push_back(w);
                }
            } else if (p->kind == Pattern::Kind::Struct) {
                if (p->args.size() != n || n != sd->fields.size()) return false;
                r = p->args;
            } else {
                continue;
            }
            r.insert(r.end(), row.begin() + 1, row.end());
            newRows.push_back(std::move(r));
        }
        return patternsCover(newTypes, newRows, loc, budget);
    }

    if (t->kind == TypeKind::Array) {
        // Array patterns are a length-indexed family: a fixed-length pattern
        // only covers that exact length; a rest pattern `[pre, .., suf]`
        // covers every length >= pre+suffix with its prefix/suffix element
        // constraints and unconstrained middle elements. Coverage is decided
        // exactly for each finite length below the tail threshold and once for
        // all larger lengths (only the first K and last M positions can be
        // constrained there). This is complete for fixed/rest patterns over
        // element types the matrix already handles (Bool/Int/Struct/Enum/...)
        // and conservative (reports non-exhaustive) when the analysis exceeds
        // its size bound.
        TypePtr elem = t->args.empty() ? nullptr : pruneType(t->args[0]);
        if (!elem) return false;
        auto wildcardElem = [&]() {
            auto w = std::make_shared<Pattern>();
            w->kind = Pattern::Kind::Wildcard;
            w->type = elem;
            return w;
        };
        size_t maxFixed = 0, maxPrefix = 0, maxSuffix = 0;
        bool anyRest = false;
        for (auto& row : flatRows) {
            if (row.empty() || !row[0]) continue;
            const PatternPtr& p = row[0];
            if (p->kind == Pattern::Kind::Wildcard || p->kind == Pattern::Kind::Binding) {
                continue;
            }
            if (p->kind != Pattern::Kind::Array) continue;
            if (p->has_rest) {
                if (p->rest_pos < 0 || p->rest_pos > static_cast<int>(p->args.size())) {
                    return false;
                }
                anyRest = true;
                maxPrefix = std::max(maxPrefix, static_cast<size_t>(p->rest_pos));
                maxSuffix = std::max(maxSuffix, p->args.size() - static_cast<size_t>(p->rest_pos));
            } else {
                maxFixed = std::max(maxFixed, p->args.size());
            }
        }
        // When the array column is the only column, an irrefutable array
        // pattern (wildcard/binding or `[..]`) proves exhaustiveness directly
        // (also keeps long fixed-length lists from forcing a large analysis).
        if (types.size() == 1) {
            for (auto& row : flatRows) {
                if (row.empty() || !row[0]) continue;
                const PatternPtr& p = row[0];
                if (p->kind == Pattern::Kind::Wildcard ||
                    p->kind == Pattern::Kind::Binding) {
                    return true;
                }
                if (p->kind == Pattern::Kind::Array && p->has_rest && p->args.empty()) {
                    return true;
                }
            }
        }
        const size_t kMaxArrayLengths = 512;
        size_t tailStart = maxFixed + 1;
        if (anyRest && maxPrefix + maxSuffix > tailStart) {
            tailStart = maxPrefix + maxSuffix;
        }
        if (tailStart > kMaxArrayLengths) return false;

        // Expand one pattern to exactly L element columns. Returns false when
        // the pattern cannot match any array of length L.
        auto expandAtLength = [&](const PatternPtr& p, size_t L,
                                  std::vector<PatternPtr>& out) -> bool {
            if (!p) return false;
            if (p->kind == Pattern::Kind::Wildcard ||
                p->kind == Pattern::Kind::Binding ||
                (p->kind == Pattern::Kind::Array && p->has_rest && p->args.empty())) {
                for (size_t i = 0; i < L; ++i) out.push_back(wildcardElem());
                return true;
            }
            if (p->kind != Pattern::Kind::Array) return false;
            if (!p->has_rest) {
                if (p->args.size() != L) return false;
                out = p->args;
                return true;
            }
            size_t pre = static_cast<size_t>(p->rest_pos);
            size_t suf = p->args.size() - pre;
            if (L < pre + suf) return false;
            for (size_t i = 0; i < pre; ++i) out.push_back(p->args[i]);
            for (size_t i = 0; i < L - pre - suf; ++i) out.push_back(wildcardElem());
            for (size_t i = 0; i < suf; ++i) out.push_back(p->args[pre + i]);
            return true;
        };

        for (size_t L = 0; L < tailStart; ++L) {
            std::vector<TypePtr> newTypes(L, elem);
            for (size_t i = 1; i < types.size(); ++i) newTypes.push_back(types[i]);
            std::vector<std::vector<PatternPtr>> newRows;
            for (auto& row : flatRows) {
                if (row.empty() || !row[0]) continue;
                std::vector<PatternPtr> expanded;
                if (!expandAtLength(row[0], L, expanded)) continue;
                expanded.insert(expanded.end(), row.begin() + 1, row.end());
                newRows.push_back(std::move(expanded));
            }
            if (!patternsCover(newTypes, newRows, loc, budget)) return false;
        }
        // Tail: every length L >= tailStart. All rest patterns apply (and no
        // fixed-length pattern does), and prefix/suffix positions never
        // overlap. Represent coverage with K = maxPrefix prefix columns and
        // M = maxSuffix suffix columns; the unconstrained middle columns are
        // wildcards in every pattern, so they never affect coverage.
        {
            size_t K = maxPrefix, M = maxSuffix;
            std::vector<TypePtr> newTypes(K + M, elem);
            for (size_t i = 1; i < types.size(); ++i) newTypes.push_back(types[i]);
            std::vector<std::vector<PatternPtr>> newRows;
            for (auto& row : flatRows) {
                if (row.empty() || !row[0]) continue;
                const PatternPtr& p = row[0];
                std::vector<PatternPtr> r;
                if (p->kind == Pattern::Kind::Wildcard ||
                    p->kind == Pattern::Kind::Binding) {
                    for (size_t i = 0; i < K + M; ++i) r.push_back(wildcardElem());
                } else if (p->kind == Pattern::Kind::Array && p->has_rest) {
                    if (p->rest_pos < 0 || p->rest_pos > static_cast<int>(p->args.size())) {
                        continue;
                    }
                    size_t pre = static_cast<size_t>(p->rest_pos);
                    size_t suf = p->args.size() - pre;
                    for (size_t i = 0; i < pre; ++i) r.push_back(p->args[i]);
                    for (size_t i = pre; i < K; ++i) r.push_back(wildcardElem());
                    for (size_t i = suf; i < M; ++i) r.push_back(wildcardElem());
                    for (size_t i = 0; i < suf; ++i) r.push_back(p->args[pre + i]);
                } else {
                    continue;
                }
                r.insert(r.end(), row.begin() + 1, row.end());
                newRows.push_back(std::move(r));
            }
            if (!patternsCover(newTypes, newRows, loc, budget)) return false;
        }
        return true;
    }

    // String, Unit, maps, functions and type parameters: only
    // irrefutable patterns contribute to exhaustiveness.
    std::vector<TypePtr> newTypes(types.begin() + 1, types.end());
    std::vector<std::vector<PatternPtr>> newRows;
    for (auto& row : flatRows) {
        if (row.empty()) continue;
        PatternPtr p = row[0];
        if (p->kind == Pattern::Kind::Wildcard || p->kind == Pattern::Kind::Binding) {
            newRows.emplace_back(row.begin() + 1, row.end());
        }
    }
    return patternsCover(newTypes, newRows, loc, budget);
}

// ---------------------------------------------------------------------------
// Calls, methods, and traits
// ---------------------------------------------------------------------------

TypePtr Sema::instantiateFunction(FnDecl* fn, const std::vector<TypePtr>& args,
                                  const SourceLoc& loc) {
    if (args.size() != fn->resolved_type_params.size()) {
        fail(loc, "wrong number of type arguments for function '" + fn->name + "'");
    }
    std::unordered_map<long long, TypePtr> subst;
    for (size_t i = 0; i < args.size(); ++i) {
        subst[typeParamKey(fn->owner_id, static_cast<int>(i))] = args[i];
    }
    return substituteType(makeFunctionType(fn->resolved_params, fn->resolved_ret), subst);
}

ImplInfo* Sema::findTraitImplForMethod(const TypePtr& receiverIn, const std::string& method,
                                       TraitDecl** outTrait, const SourceLoc& loc,
                                       const TypePtr& expected) {
    TypePtr receiver = pruneType(receiverIn);
    std::vector<ImplInfo*> candidates;
    for (ImplInfo* impl : res_.trait_impls) {
        if (!impl->trait || !impl->method_index.count(method)) continue;
        std::unordered_map<long long, TypePtr> binds;
        if (!matchTypePattern(impl->target, receiver, binds)) continue;
        candidates.push_back(impl);
    }
    if (candidates.empty()) {
        if (outTrait) *outTrait = nullptr;
        return nullptr;
    }
    ImplInfo* found = candidates.size() == 1 ? candidates[0] : nullptr;
    if (!found && expected) {
        // Multiple trait impls provide the same method name for this type
        // (generic traits implemented for different arguments). The expected
        // result type selects the instantiation when it is unambiguous.
        std::vector<ImplInfo*> matching;
        std::string expectedStr =
            typeToString(pruneType(normalizeType(expected, false, {})));
        for (ImplInfo* impl : candidates) {
            MethodInfo& m = impl->methods[impl->method_index[method]];
            std::unordered_map<long long, TypePtr> binds;
            if (!matchTypePattern(impl->target, receiver, binds)) continue;
            for (auto& mtp : m.method_type_params) {
                binds[typeParamKey(mtp->owner_id, mtp->index)] = freshTypeVar();
            }
            TypePtr retT =
                pruneType(normalizeType(substituteType(m.ret_type, binds), false, {}));
            if (typeToString(retT) == expectedStr) matching.push_back(impl);
        }
        if (matching.size() == 1) found = matching[0];
    }
    if (!found) {
        std::string names;
        for (size_t i = 0; i < candidates.size(); ++i) {
            if (i) names += ", ";
            ImplInfo* impl = candidates[i];
            std::vector<TypePtr> targs;
            for (const TypePtr& a : impl->trait_args) targs.push_back(a);
            names += "'" + traitRefToString(TraitRef{impl->trait, targs}) + "'";
        }
        fail(loc, "ambiguous trait method '" + method + "' for type '" +
                      typeToString(receiver) + "' (implemented by traits " + names +
                      "); add a type annotation to select one");
    }
    if (outTrait) *outTrait = found->trait;
    return found;
}

TypePtr Sema::checkCall(const ExprPtr& e, const TypePtr& expected) {
    ExprPtr callee = e->a;

    if (callee->kind == Expr::Kind::Ident) {
        const std::string& name = callee->str_value;
        if (!e->call_type_args.empty()) {
            // Explicit type arguments on an enum constructor:
            // `Enum::Variant::<T>(...)` or `Option::None::<T>`.
            size_t esep = name.find("::");
            if (esep != std::string::npos) {
                std::string prefix = name.substr(0, esep);
                std::string suffix = name.substr(esep + 2);
                auto eeit = res_.enums.find(prefix);
                if (eeit != res_.enums.end() && suffix.find("::") == std::string::npos) {
                    bool suffixIsVariant = false;
                    for (auto& v : eeit->second->variants) {
                        if (v.name == suffix) { suffixIsVariant = true; break; }
                    }
                    bool hasStatic = false;
                    auto implit = res_.enum_impls.find(eeit->second);
                    if (!suffixIsVariant && implit != res_.enum_impls.end()) {
                        for (ImplInfo* impl : implit->second) {
                            auto mit = impl->method_index.find(suffix);
                            if (mit != impl->method_index.end() &&
                                !impl->methods[mit->second].has_self) {
                                hasStatic = true;
                                break;
                            }
                        }
                    }
                    if (hasStatic) {
                        checkTypeArity(prefix, e->call_type_args.size(),
                                       eeit->second->type_params.size(), e->loc);
                        std::vector<TypePtr> concrete;
                        for (auto& te : e->call_type_args) {
                            concrete.push_back(pruneType(normalizeType(
                                resolveTypeExpr(te, current_type_params_, false), true, e->loc)));
                        }
                        deferTypeBoundCheck(eeit->second->type_params, concrete, e->loc);
                        return checkStaticMethodCall(e, prefix, suffix, expected, &concrete);
                    }
                    checkTypeArity(prefix, e->call_type_args.size(),
                                   eeit->second->type_params.size(), e->loc);
                    std::vector<TypePtr> concrete;
                    for (auto& te : e->call_type_args) {
                        concrete.push_back(pruneType(normalizeType(
                            resolveTypeExpr(te, current_type_params_, false), true, e->loc)));
                    }
                    deferTypeBoundCheck(eeit->second->type_params, concrete, e->loc);
                    return checkEnumConstructor(e, eeit->second, suffix, true, expected,
                                                nullptr, &concrete);
                }
                // Explicit type arguments on a static method of a generic
                // struct: `Pair::<Int>::make(x)`.
                auto ssit = res_.structs.find(prefix);
                if (ssit != res_.structs.end() && suffix.find("::") == std::string::npos) {
                    StructDecl* sdef = ssit->second;
                    size_t nt = sdef->type_params.size();
                    size_t nc = sdef->const_params.size();
                    if (nc == 0) {
                        checkTypeArity(prefix, e->call_type_args.size(), nt, e->loc);
                    } else if (e->call_type_args.size() != nt + nc) {
                        fail(e->loc, "type '" + prefix + "' expects " + std::to_string(nt) +
                                         " type argument(s) and " + std::to_string(nc) +
                                         " const argument(s), got " +
                                         std::to_string(e->call_type_args.size()));
                    }
                    std::vector<TypePtr> concrete;
                    for (size_t i = 0; i < nt; ++i) {
                        concrete.push_back(pruneType(normalizeType(
                            resolveTypeExpr(e->call_type_args[i], current_type_params_, false),
                            true, e->loc)));
                    }
                    std::vector<ConstVal> prefixConsts;
                    for (size_t i = 0; i < nc; ++i) {
                        prefixConsts.push_back(resolveConstArgExpr(
                            e->call_type_args[nt + i], sdef->const_params[i].name, e->loc));
                    }
                    deferTypeBoundCheck(sdef->type_params, concrete, e->loc);
                    return checkStaticMethodCall(e, prefix, suffix, expected, &concrete,
                                                 nc ? &prefixConsts : nullptr);
                }
            }
            if (name == "Set::new") {
                callee->ref_kind = RefKind::BuiltinFunc;
                callee->ref_name = name;
                return checkSetNewCall(e, expected);
            }
            if (name == "Map::new") {
                callee->ref_kind = RefKind::BuiltinFunc;
                callee->ref_name = name;
                return checkMapNewCall(e, expected);
            }
            if (name == "Box::new" && !res_.structs.count("Box") &&
                !res_.enums.count("Box") && !alias_decls_.count("Box")) {
                checkTypeArity("Box", e->call_type_args.size(), 1, e->loc);
                TypePtr concrete = pruneType(normalizeType(
                    resolveTypeExpr(e->call_type_args[0], current_type_params_, false), true,
                    e->loc));
                if (e->args.size() != 1) {
                    fail(e->loc, "Box::new expects 1 argument, got " +
                                     std::to_string(e->args.size()));
                }
                TypePtr at = pruneType(checkExpr(e->args[0], concrete));
                if (at->kind == TypeKind::Never) {
                    callee->ref_kind = RefKind::BuiltinFunc;
                    callee->ref_name = "Box::new";
                    callee->type = makeFunctionType({concrete}, makeBoxType(concrete));
                    return makePrimType(TypeKind::Never);
                }
                if (!unify(concrete, at) && concrete->kind != TypeKind::Dyn) {
                    fail(e->loc, "type mismatch: expected " + typeToString(concrete) +
                                     ", found " + typeToString(at));
                }
                callee->ref_kind = RefKind::BuiltinFunc;
                callee->ref_name = "Box::new";
                callee->type = makeFunctionType({concrete}, makeBoxType(concrete));
                return makeBoxType(concrete);
            }
            // Explicit turbofish on a generic free function: `f::<T>(args)`.
            auto fit = res_.functions.find(name);
            if (fit != res_.functions.end() && !lookupVar(name) &&
                !res_.consts.count(name)) {
                FnDecl* fn = fit->second;
                if (fn->is_unsafe) {
                    requireUnsafe(e->loc, "calling unsafe function '" + name + "'");
                }
                size_t n = fn->resolved_params.size();
                if (e->args.size() != n) {
                    fail(e->loc, "function '" + name + "' expects " + std::to_string(n) +
                                     " argument(s), got " + std::to_string(e->args.size()));
                }
                size_t nt = fn->resolved_type_params.size();
                size_t nc = fn->const_params.size();
                if (e->call_type_args.size() != nt + nc) {
                    if (nc == 0) {
                        fail(e->loc, "wrong number of type arguments for function '" + name + "'");
                    }
                    fail(e->loc, "function '" + name + "' expects " + std::to_string(nt) +
                                     " type argument(s) and " + std::to_string(nc) +
                                     " const argument(s), got " +
                                     std::to_string(e->call_type_args.size()));
                }
                std::vector<TypePtr> concrete;
                for (size_t i = 0; i < nt; ++i) {
                    concrete.push_back(pruneType(normalizeType(
                        resolveTypeExpr(e->call_type_args[i], current_type_params_, false),
                        true, e->loc)));
                }
                std::vector<ConstVal> constArgs;
                for (size_t i = 0; i < nc; ++i) {
                    constArgs.push_back(resolveConstArgExpr(
                        e->call_type_args[nt + i], fn->const_params[i].name, e->loc));
                }
                checkTraitBounds(fn->resolved_type_params, concrete, e->loc);
                std::unordered_map<long long, TypePtr> subst;
                for (size_t i = 0; i < concrete.size(); ++i) {
                    subst[typeParamKey(fn->owner_id, static_cast<int>(i))] = concrete[i];
                }
                std::unordered_map<long long, ConstVal> csubst;
                for (size_t i = 0; i < constArgs.size(); ++i) {
                    csubst[constParamKey(fn->owner_id, static_cast<int>(i))] = constArgs[i];
                }
                std::vector<TypePtr> instParams;
                for (auto& pt : fn->resolved_params) {
                    instParams.push_back(pruneType(normalizeType(
                        substituteType(pt, subst, &csubst), true, e->loc)));
                }
                TypePtr instRet = pruneType(normalizeType(
                    substituteType(fn->resolved_ret, subst, &csubst), true, e->loc));
                bool anyNever = false;
                for (size_t i = 0; i < n; ++i) {
                    TypePtr at = pruneType(checkExpr(e->args[i], instParams[i]));
                    if (at->kind == TypeKind::Never) anyNever = true;
                }
                if (!anyNever && expected) {
                    TypePtr ex = pruneType(expected);
                    if (instRet->kind != TypeKind::Never && !unify(ex, instRet) &&
                        ex->kind != TypeKind::Dyn) {
                        fail(e->loc, "type mismatch: expected " + typeToString(ex) +
                                         ", found " + typeToString(instRet));
                    }
                }
                callee->ref_kind = RefKind::Function;
                callee->ref_name = name;
                callee->ref_type_args = concrete;
                callee->ref_const_args = constArgs;
                callee->type = makeFunctionType(instParams, instRet);
                return anyNever ? makePrimType(TypeKind::Never) : instRet;
            }
            if (name != "size_of" && name != "align_of" && name != "offset_of") {
                fail(e->loc, "explicit type arguments are only supported for size_of, "
                             "align_of, and offset_of (got '" + name + "')");
            }
            callee->ref_kind = RefKind::BuiltinFunc;
            callee->ref_name = name;
            return checkBuiltinCall(e, name, expected);
        }
        bool isLocal = lookupVar(name) != nullptr;
        bool isConst = res_.consts.count(name) != 0;
        if (!isLocal && !isConst) {
            auto fit = res_.functions.find(name);
            if (fit != res_.functions.end()) {
                FnDecl* fn = fit->second;
                callee->ref_kind = RefKind::Function;
                callee->ref_name = name;
                if (fn->is_unsafe) {
                    requireUnsafe(e->loc, "calling unsafe function '" + name + "'");
                }
                size_t n = fn->resolved_params.size();
                if (e->args.size() != n) {
                    fail(e->loc, "function '" + name + "' expects " + std::to_string(n) +
                                     " argument(s), got " + std::to_string(e->args.size()));
                }
                bool anyNever = false;
                if (!fn->const_params.empty()) {
                    fail(e->loc, "generic function '" + name +
                                     "' has const generic parameters; call it with explicit "
                                     "type and const arguments");
                }
                if (fn->type_param_count == 0) {
                    for (size_t i = 0; i < n; ++i) {
                        TypePtr at = pruneType(checkExpr(e->args[i], fn->resolved_params[i]));
                        if (at->kind == TypeKind::Never) anyNever = true;
                    }
                    callee->type = makeFunctionType(fn->resolved_params, fn->resolved_ret);
                    return anyNever ? makePrimType(TypeKind::Never) : fn->resolved_ret;
                }

                std::unordered_map<long long, TypePtr> subst;
                std::vector<TypePtr> freshArgs;
                for (int i = 0; i < fn->type_param_count; ++i) {
                    TypePtr tv = freshTypeVar();
                    freshArgs.push_back(tv);
                    subst[typeParamKey(fn->owner_id, i)] = tv;
                }
                std::vector<TypePtr> instParams;
                for (auto& pt : fn->resolved_params) {
                    instParams.push_back(pruneType(normalizeType(
                        substituteType(pt, subst), true, e->loc)));
                }
                TypePtr instRet = pruneType(normalizeType(
                    substituteType(fn->resolved_ret, subst), true, e->loc));
                for (size_t i = 0; i < n; ++i) {
                    TypePtr at = pruneType(checkExpr(e->args[i], instParams[i]));
                    if (at->kind == TypeKind::Never) anyNever = true;
                }
                if (!anyNever && expected) {
                    TypePtr ex = pruneType(expected);
                    if (instRet->kind != TypeKind::Never && !unify(ex, instRet) &&
                        ex->kind != TypeKind::Dyn) {
                        fail(e->loc, "type mismatch: expected " + typeToString(ex) +
                                         ", found " + typeToString(instRet));
                    }
                }
                if (anyNever) {
                    callee->type = makeFunctionType(instParams, instRet);
                    return makePrimType(TypeKind::Never);
                }
                std::vector<TypePtr> concrete;
                for (size_t i = 0; i < freshArgs.size(); ++i) {
                    TypePtr a = pruneType(freshArgs[i]);
                    if (a->kind == TypeKind::TypeVar) {
                        fail(e->loc, "cannot infer type parameter " + std::to_string(i + 1) +
                                         " of function '" + name + "'; add a type annotation");
                    }
                    concrete.push_back(a);
                }
                checkTraitBounds(fn->resolved_type_params, concrete, e->loc);
                callee->ref_type_args = concrete;
                callee->type = makeFunctionType(instParams, instRet);
                return instRet;
            }
            if (builtin_funcs_.count(name)) {
                callee->ref_kind = RefKind::BuiltinFunc;
                callee->ref_name = name;
                return checkBuiltinCall(e, name, expected);
            }
            if (name == "PI") {
                fail(e->loc, "PI is a constant, not a function");
            }
            size_t sep = name.find("::");
            if (sep != std::string::npos) {
                std::string prefix = name.substr(0, sep);
                std::string suffix = name.substr(sep + 2);
                if (suffix.find("::") != std::string::npos) {
                    fail(e->loc, "invalid qualified name '" + name + "'");
                }
                bool builtinBox = prefix == "Box" && !res_.structs.count("Box") &&
                                  !res_.enums.count("Box") && !alias_decls_.count("Box");
                bool builtinSync = prefix == "Mutex" || prefix == "RwLock" ||
                                   prefix == "Condvar" || prefix == "Once";
                if (prefix == "Set") {
                    if (suffix != "new") {
                        fail(e->loc, "type 'Set' has no static method '" + suffix + "'");
                    }
                    return checkSetNewCall(e, expected);
                }
                if (prefix == "Map") {
                    if (suffix != "new") {
                        fail(e->loc, "type 'Map' has no static method '" + suffix + "'");
                    }
                    return checkMapNewCall(e, expected);
                }
                if (builtinSync) {
                    if (suffix != "new") {
                        fail(e->loc, "type '" + prefix + "' has no static method '" + suffix + "'");
                    }
                    if (prefix == "Condvar" || prefix == "Once") {
                        if (!e->args.empty()) {
                            fail(e->loc, prefix + "::new expects no arguments, got " +
                                             std::to_string(e->args.size()));
                        }
                        callee->ref_kind = RefKind::BuiltinFunc;
                        callee->ref_name = prefix + "::new";
                        TypePtr rt = prefix == "Condvar" ? makeCondvarType() : makeOnceType();
                        callee->type = makeFunctionType({}, rt);
                        return rt;
                    }
                    if (e->args.size() != 1) {
                        fail(e->loc, prefix + "::new expects 1 argument, got " +
                                         std::to_string(e->args.size()));
                    }
                    TypePtr payloadExpected;
                    if (expected) {
                        TypePtr ex = pruneType(expected);
                        if ((prefix == "Mutex" && ex->kind == TypeKind::Mutex) ||
                            (prefix == "RwLock" && ex->kind == TypeKind::RwLock)) {
                            if (ex->args.size() == 1) payloadExpected = ex->args[0];
                        }
                    }
                    TypePtr at = pruneType(checkExpr(e->args[0], payloadExpected));
                    if (at->kind == TypeKind::Never) {
                        callee->ref_kind = RefKind::BuiltinFunc;
                        callee->ref_name = prefix + "::new";
                        callee->type = makeFunctionType({at}, makePrimType(TypeKind::Never));
                        return makePrimType(TypeKind::Never);
                    }
                    if (containsUnboundTypeVar(at)) {
                        fail(e->loc, "cannot infer the type of the " + prefix +
                                         "::new payload; add a type annotation");
                    }
                    TypePtr rt = prefix == "Mutex" ? makeMutexType(at) : makeRwLockType(at);
                    callee->ref_kind = RefKind::BuiltinFunc;
                    callee->ref_name = prefix + "::new";
                    callee->type = makeFunctionType({at}, rt);
                    return rt;
                }
                {
                    AtomicKind ak = AtomicKind::U32;
                    if (atomicKindFromName(prefix, &ak)) {
                        if (suffix != "new") {
                            fail(e->loc, "type '" + prefix + "' has no static method '" +
                                             suffix + "'");
                        }
                        if (e->args.size() != 1) {
                            fail(e->loc, prefix + "::new expects 1 argument, got " +
                                             std::to_string(e->args.size()));
                        }
                        TypePtr want = makePrimType(ak == AtomicKind::Bool ? TypeKind::Bool
                                                                           : TypeKind::Int);
                        TypePtr at = pruneType(checkExpr(e->args[0], want));
                        if (at->kind == TypeKind::Never) {
                            callee->ref_kind = RefKind::BuiltinFunc;
                            callee->ref_name = prefix + "::new";
                            callee->type =
                                makeFunctionType({at}, makePrimType(TypeKind::Never));
                            return makePrimType(TypeKind::Never);
                        }
                        if (!unify(want, at)) {
                            fail(e->loc, prefix + "::new expects " + typeToString(want) +
                                             ", found " + typeToString(at));
                        }
                        TypePtr rt = makeAtomicType(ak);
                        callee->ref_kind = RefKind::BuiltinFunc;
                        callee->ref_name = prefix + "::new";
                        callee->type = makeFunctionType({want}, rt);
                        return rt;
                    }
                    if (prefix == "Ordering") {
                        if (suffix == "Relaxed" || suffix == "Acquire" ||
                            suffix == "Release" || suffix == "AcqRel" ||
                            suffix == "SeqCst") {
                            fail(e->loc, "Ordering::" + suffix +
                                             " is a constant, not a function");
                        }
                        fail(e->loc, "type 'Ordering' has no associated constant '" + suffix +
                                         "' (expected Relaxed, Acquire, Release, AcqRel, or "
                                         "SeqCst)");
                    }
                }
                if (builtinBox) {
                    if (suffix != "new") {
                        fail(e->loc, "type 'Box' has no static method '" + suffix + "'");
                    }
                    if (e->args.size() != 1) {
                        fail(e->loc, "Box::new expects 1 argument, got " +
                                         std::to_string(e->args.size()));
                    }
                    // When the expected type is Box<U>, check the argument
                    // against U so payload inference works (e.g.
                    // `let b: Box<Option<Int>> = Box::new(Option::None)`).
                    TypePtr payloadExpected;
                    if (expected) {
                        TypePtr ex = pruneType(expected);
                        if (ex->kind == TypeKind::Box && ex->args.size() == 1) {
                            payloadExpected = ex->args[0];
                        }
                    }
                    TypePtr at = pruneType(checkExpr(e->args[0], payloadExpected));
                    callee->ref_kind = RefKind::BuiltinFunc;
                    callee->ref_name = "Box::new";
                    callee->type = makeFunctionType({at}, makeBoxType(at));
                    if (at->kind == TypeKind::Never) return makePrimType(TypeKind::Never);
                    if (containsUnboundTypeVar(at)) {
                        fail(e->loc, "cannot infer the type of the Box::new payload; "
                                     "add a type annotation");
                    }
                    return makeBoxType(at);
                }
                auto eit = res_.enums.find(prefix);
                if (eit != res_.enums.end()) {
                    bool hasVariant = false;
                    for (auto& v : eit->second->variants) {
                        if (v.name == suffix) { hasVariant = true; break; }
                    }
                    if (hasVariant) {
                        return checkEnumConstructor(e, eit->second, suffix, true, expected);
                    }
                    return checkStaticMethodCall(e, prefix, suffix, expected);
                }
                if (res_.structs.count(prefix)) {
                    return checkStaticMethodCall(e, prefix, suffix, expected);
                }
                if (alias_decls_.count(prefix)) {
                    TypePtr at = pruneType(resolveAlias(prefix, e->loc));
                    if (at->kind == TypeKind::Enum) {
                        bool hasVariant = false;
                        for (auto& v : at->edef->variants) {
                            if (v.name == suffix) { hasVariant = true; break; }
                        }
                        if (hasVariant) {
                            return checkEnumConstructor(e, at->edef, suffix, true, expected, at);
                        }
                        return checkStaticMethodCall(e, prefix, suffix, expected);
                    }
                    if (at->kind == TypeKind::Struct) {
                        return checkStaticMethodCall(e, prefix, suffix, expected);
                    }
                    fail(e->loc, "type alias '" + prefix + "' does not name a struct or enum");
                }
                if (res_.traits.count(prefix)) {
                    fail(e->loc, "trait '" + prefix +
                                     "' has no associated functions: trait methods take self "
                                     "and are called on a 'dyn " + prefix + "' value (not '" +
                                     name + "')");
                }
                fail(e->loc, "unknown type or function '" + prefix + "' in '" + name + "'");
            }
            fail(e->loc, "unknown function '" + name + "'");
        }
    }

    // Function value call.
    TypePtr ft = pruneType(checkExpr(callee));
    if (ft->kind == TypeKind::Never) return makePrimType(TypeKind::Never);
    if (ft->kind != TypeKind::Function) {
        fail(e->loc, "cannot call a value of type " + typeToString(ft));
    }
    if (e->args.size() != ft->args.size()) {
        fail(e->loc, "function value expects " + std::to_string(ft->args.size()) +
                         " argument(s), got " + std::to_string(e->args.size()));
    }
    bool anyNever = false;
    for (size_t i = 0; i < e->args.size(); ++i) {
        TypePtr at = pruneType(checkExpr(e->args[i], ft->args[i]));
        if (at->kind == TypeKind::Never) anyNever = true;
    }
    if (anyNever) return makePrimType(TypeKind::Never);
    return ft->ret;
}

TypePtr Sema::checkSetNewCall(const ExprPtr& e, const TypePtr& expected) {
    if (!e->args.empty()) {
        fail(e->loc, "Set::new expects no arguments, got " + std::to_string(e->args.size()));
    }
    TypePtr elem;
    if (!e->call_type_args.empty()) {
        if (e->call_type_args.size() != 1) {
            fail(e->loc, "Set::new expects 1 type argument, got " +
                             std::to_string(e->call_type_args.size()));
        }
        elem = normalizeType(resolveTypeExpr(e->call_type_args[0], current_type_params_, false),
                             true, e->loc);
    } else if (expected) {
        TypePtr ex = pruneType(expected);
        if (ex && ex->kind == TypeKind::Set && ex->args.size() == 1) {
            elem = ex->args[0];
        }
    }
    if (!elem) {
        fail(e->loc, "cannot infer the element type of Set::new(); add a type annotation "
                     "(e.g. let s: Set<Int> = Set::new())");
    }
    if (!isSetElementType(elem)) {
        fail(e->loc, "Set element type must be equality-comparable and cloneable (got " +
                         typeToString(elem) + ")");
    }
    TypePtr st = makeSetType(pruneType(elem));
    ExprPtr callee = e->a;
    callee->ref_kind = RefKind::BuiltinFunc;
    callee->ref_name = "Set::new";
    callee->type = makeFunctionType({}, st);
    return st;
}

TypePtr Sema::checkMapNewCall(const ExprPtr& e, const TypePtr& expected) {
    if (!e->args.empty()) {
        fail(e->loc, "Map::new expects no arguments, got " + std::to_string(e->args.size()));
    }
    TypePtr key;
    TypePtr val;
    if (!e->call_type_args.empty()) {
        if (e->call_type_args.size() != 2) {
            fail(e->loc, "Map::new expects 2 type arguments, got " +
                             std::to_string(e->call_type_args.size()));
        }
        key = pruneType(normalizeType(
            resolveTypeExpr(e->call_type_args[0], current_type_params_, false), true, e->loc));
        val = pruneType(normalizeType(
            resolveTypeExpr(e->call_type_args[1], current_type_params_, false), true, e->loc));
    } else if (expected) {
        TypePtr ex = pruneType(expected);
        if (ex && ex->kind == TypeKind::Map && ex->args.size() == 2) {
            key = pruneType(ex->args[0]);
            val = pruneType(ex->args[1]);
        }
    }
    if (!key || !val) {
        fail(e->loc, "cannot infer the key/value types of Map::new(); add a type annotation "
                     "(e.g. let m: Map<String, Int> = Map::new())");
    }
    if (!isHashableType(key)) {
        fail(e->loc, "map key type must be Int, Float, Bool, or String (got " +
                         typeToString(key) + ")");
    }
    TypePtr mt = makeMapType(key, val);
    ExprPtr callee = e->a;
    callee->ref_kind = RefKind::BuiltinFunc;
    callee->ref_name = "Map::new";
    callee->type = makeFunctionType({}, mt);
    return mt;
}

TypePtr Sema::checkStaticMethodCall(const ExprPtr& e, const std::string& typeName,
                                    const std::string& methodName, const TypePtr& expected,
                                    const std::vector<TypePtr>* prefixArgs,
                                    const std::vector<ConstVal>* prefixConstArgs) {
    ExprPtr callee = e->a;
    std::vector<ImplInfo*> impls;
    TypePtr aliasTarget;
    StructDecl* targetStruct = nullptr;
    EnumDecl* targetEnum = nullptr;
    if (auto sit = res_.structs.find(typeName); sit != res_.structs.end()) {
        targetStruct = sit->second;
        auto it = res_.struct_impls.find(sit->second);
        if (it != res_.struct_impls.end()) impls = it->second;
    } else if (auto eit = res_.enums.find(typeName); eit != res_.enums.end()) {
        targetEnum = eit->second;
        if (eit->second->builtin) {
            fail(e->loc, "builtin type '" + typeName + "' has no static methods");
        }
        auto it = res_.enum_impls.find(eit->second);
        if (it != res_.enum_impls.end()) impls = it->second;
    } else if (alias_decls_.count(typeName)) {
        aliasTarget = pruneType(resolveAlias(typeName, e->loc));
        if (aliasTarget->kind == TypeKind::Struct && aliasTarget->sdef) {
            auto it = res_.struct_impls.find(aliasTarget->sdef);
            if (it != res_.struct_impls.end()) impls = it->second;
        } else if (aliasTarget->kind == TypeKind::Enum && aliasTarget->edef) {
            if (aliasTarget->edef->builtin) {
                fail(e->loc, "builtin type '" + aliasTarget->edef->name +
                                 "' has no static methods");
            }
            auto it = res_.enum_impls.find(aliasTarget->edef);
            if (it != res_.enum_impls.end()) impls = it->second;
        } else {
            fail(e->loc, "type alias '" + typeName + "' does not name a struct or enum");
        }
    } else {
        fail(e->loc, "unknown type '" + typeName + "'");
    }

    ImplInfo* foundImpl = nullptr;
    MethodInfo* found = nullptr;
    for (ImplInfo* impl : impls) {
        auto mit = impl->method_index.find(methodName);
        if (mit == impl->method_index.end()) continue;
        MethodInfo& m = impl->methods[mit->second];
        if (m.has_self) {
            fail(e->loc, "method '" + typeName + "::" + methodName +
                             "' requires a receiver; call it as value." + methodName + "(...)");
        }
        if (m.decl && m.decl->is_unsafe) {
            requireUnsafe(e->loc, "calling unsafe function '" + typeName + "::" +
                                      methodName + "'");
        }
        foundImpl = impl;
        found = &m;
        break;
    }
    if (!found) {
        fail(e->loc, "type '" + typeName + "' has no static method '" + methodName + "'");
    }
    if (e->args.size() != found->param_types.size()) {
        fail(e->loc, "static method '" + typeName + "::" + methodName + "' expects " +
                         std::to_string(found->param_types.size()) + " argument(s), got " +
                         std::to_string(e->args.size()));
    }

    std::unordered_map<long long, TypePtr> subst;
    std::vector<TypePtr> freshArgs;
    int totalTypeParams = foundImpl->type_param_count +
                          static_cast<int>(found->method_type_params.size());
    TypePtr explicitReceiver;
    if (prefixArgs) {
        if (targetStruct) {
            explicitReceiver = makeStructType(
                targetStruct, *prefixArgs,
                prefixConstArgs ? *prefixConstArgs : std::vector<ConstVal>{});
        } else if (targetEnum) {
            explicitReceiver = makeEnumType(targetEnum, *prefixArgs);
        } else {
            fail(e->loc, "explicit type arguments are not supported for static method '" +
                             typeName + "::" + methodName + "'");
        }
    }
    std::unordered_map<long long, ConstVal> implConstBinds;
    std::vector<ConstVal> constConcrete;
    if (aliasTarget || explicitReceiver) {
        std::unordered_map<long long, TypePtr> implBinds;
        if (!matchTypePattern(foundImpl->target,
                              aliasTarget ? aliasTarget : explicitReceiver, implBinds,
                              &implConstBinds)) {
            fail(e->loc, "static method '" + typeName + "::" + methodName +
                             (explicitReceiver
                                  ? "' is not available for the supplied type arguments"
                                  : "' is not available for the alias target type"));
        }
        for (int i = 0; i < foundImpl->type_param_count; ++i) {
            auto bit = implBinds.find(typeParamKey(foundImpl->owner_id, i));
            if (bit == implBinds.end()) {
                fail(e->loc, "cannot infer type parameters of static method '" + typeName +
                                 "::" + methodName + "'");
            }
            TypePtr a = pruneType(bit->second);
            freshArgs.push_back(a);
            subst[typeParamKey(foundImpl->owner_id, i)] = a;
        }
        for (int i = 0; i < foundImpl->const_param_count; ++i) {
            auto bit = implConstBinds.find(constParamKey(foundImpl->owner_id, i));
            if (bit == implConstBinds.end()) {
                fail(e->loc, "cannot infer const parameters of static method '" + typeName +
                                 "::" + methodName + "'");
            }
            constConcrete.push_back(bit->second);
        }
        for (size_t j = 0; j < found->method_type_params.size(); ++j) {
            int idx = foundImpl->type_param_count + static_cast<int>(j);
            TypePtr tv = freshTypeVar();
            freshArgs.push_back(tv);
            subst[typeParamKey(foundImpl->owner_id, idx)] = tv;
        }
    } else {
        if (foundImpl->const_param_count > 0) {
            fail(e->loc, "cannot infer const parameters of static method '" + typeName +
                             "::" + methodName +
                             "'; supply explicit type arguments on the type name");
        }
        for (int i = 0; i < totalTypeParams; ++i) {
            TypePtr tv = freshTypeVar();
            freshArgs.push_back(tv);
            subst[typeParamKey(foundImpl->owner_id, i)] = tv;
        }
    }
    std::vector<TypePtr> instParams;
    for (auto& pt : found->param_types) {
        instParams.push_back(pruneType(normalizeType(
            substituteType(pt, subst, implConstBinds.empty() ? nullptr : &implConstBinds),
            true, e->loc)));
    }
    TypePtr instRet = pruneType(normalizeType(
        substituteType(found->ret_type, subst,
                       implConstBinds.empty() ? nullptr : &implConstBinds),
        true, e->loc));

    bool anyNever = false;
    for (size_t i = 0; i < e->args.size(); ++i) {
        TypePtr at = pruneType(checkExpr(e->args[i], instParams[i]));
        if (at->kind == TypeKind::Never) anyNever = true;
    }
    if (!anyNever && expected) {
        TypePtr ex = pruneType(expected);
        if (instRet->kind != TypeKind::Never && !unify(ex, instRet) &&
            ex->kind != TypeKind::Dyn) {
            fail(e->loc, "type mismatch: expected " + typeToString(ex) + ", found " +
                             typeToString(instRet));
        }
    }
    if (anyNever) {
        callee->ref_kind = RefKind::StaticMethod;
        callee->ref_impl = foundImpl->index;
        callee->ref_name = methodName;
        callee->ref_const_args = constConcrete;
        return makePrimType(TypeKind::Never);
    }
    std::vector<TypePtr> concrete;
    for (auto& tv : freshArgs) {
        TypePtr a = pruneType(tv);
        if (a->kind == TypeKind::TypeVar) {
            fail(e->loc, "cannot infer type parameters of static method '" + typeName + "::" +
                             methodName + "'");
        }
        concrete.push_back(a);
    }
    std::vector<TypePtr> allTypeParams = foundImpl->type_params;
    for (auto& mtp : found->method_type_params) allTypeParams.push_back(mtp);
    checkTraitBounds(allTypeParams, concrete, e->loc);
    callee->ref_kind = RefKind::StaticMethod;
    callee->ref_impl = foundImpl->index;
    callee->ref_name = methodName;
    callee->ref_type_args = concrete;
    callee->ref_const_args = constConcrete;
    callee->type = makeFunctionType(instParams, instRet);
    return instRet;
}

TypePtr Sema::checkMethodCall(const ExprPtr& e, const TypePtr& expected) {
    const std::string& name = e->op;
    // Range expressions are not first-class values; the one supported use
    // outside `for ... in lo..hi` is the IntoIterator conversion
    // `(lo..hi).iter()` / `.into_iter()`, which yields a lazy Range iterator.
    if (e->a && e->a->kind == Expr::Kind::Range && (name == "iter" || name == "into_iter")) {
        TypePtr st = pruneType(checkExpr(e->a->a, makePrimType(TypeKind::Int)));
        TypePtr en = pruneType(checkExpr(e->a->b, makePrimType(TypeKind::Int)));
        if (st->kind == TypeKind::Never || en->kind == TypeKind::Never) {
            fail(e->loc, "range bounds cannot have type Never");
        }
        e->a->type = makeRangeType();
        e->method_kind = MethodKind::Builtin;
        e->method_builtin = "iter";
        e->method_mutating = false;
        return makeIteratorType(makePrimType(TypeKind::Int));
    }
    TypePtr rt = pruneType(normalizeType(checkExpr(e->a), true, e->loc));
    if (rt->kind == TypeKind::Never) return makePrimType(TypeKind::Never);
    if (rt->kind == TypeKind::TypeVar) {
        fail(e->loc, "cannot call method '" + e->op + "' on a value with an unknown type");
    }

    if (rt->kind == TypeKind::Box && (name == "get" || name == "set")) {
        return checkBuiltinMethod(e, rt, name, expected);
    }
    if (rt->kind == TypeKind::Array || rt->kind == TypeKind::Map ||
        rt->kind == TypeKind::Set ||
        rt->kind == TypeKind::Iterator || rt->kind == TypeKind::Range ||
        isOptionType(rt) || isResultType(rt) ||
        rt->kind == TypeKind::Channel || rt->kind == TypeKind::JoinHandle ||
        rt->kind == TypeKind::Json || rt->kind == TypeKind::Mutex ||
        rt->kind == TypeKind::MutexGuard || rt->kind == TypeKind::RwLock ||
        rt->kind == TypeKind::RwReadGuard || rt->kind == TypeKind::RwWriteGuard ||
        rt->kind == TypeKind::Condvar || rt->kind == TypeKind::Once ||
        rt->kind == TypeKind::Atomic || rt->kind == TypeKind::Ordering ||
        rt->kind == TypeKind::Pointer) {
        return checkBuiltinMethod(e, rt, name, expected);
    }
    if (rt->kind == TypeKind::String) {
        static const std::unordered_set<std::string> stringMethods = {
            "len", "is_empty", "trim", "split", "contains", "starts_with",
            "ends_with", "replace", "to_upper", "to_lower", "repeat",
            "parse_int", "parse_float", "slice", "chars", "iter", "into_iter",
        };
        if (stringMethods.count(name)) {
            return checkBuiltinMethod(e, rt, name, expected);
        }
    }
    if (rt->kind == TypeKind::Int || rt->kind == TypeKind::Float) {
        static const std::unordered_set<std::string> numericMethods = {
            "abs", "sqrt", "floor", "ceil", "round", "sin", "cos", "tan",
            "log", "exp", "pow", "to_float", "to_int", "to_string",
        };
        if (numericMethods.count(name)) {
            return checkBuiltinMethod(e, rt, name, expected);
        }
    }
    if (rt->kind == TypeKind::Bool && (name == "to_string" || name == "to_int")) {
        return checkBuiltinMethod(e, rt, name, expected);
    }

    // Trait object receivers: dynamic dispatch through the trait's methods.
    // `Self` in the trait signature stands for `dyn Trait` (object safety has
    // already rejected methods whose non-receiver types mention Self).
    if (rt->kind == TypeKind::Dyn) {
        TraitDecl* tr = rt->tdef;
        if (!tr) fail(e->loc, "internal error: trait object without a trait");
        FnDecl* found = nullptr;
        TraitDecl* owner = nullptr;
        for (auto& fm : flattenTraitMethods(tr)) {
            if (fm.decl->name == name) {
                found = fm.decl;
                owner = fm.trait;
                break;
            }
        }
        if (!found) {
            fail(e->loc, "no method '" + name + "' on trait object '" + typeToString(rt) +
                             "' (only methods declared by trait '" + tr->name +
                             "' can be called dynamically)");
        }
        if (found->is_unsafe) {
            requireUnsafe(e->loc, "calling unsafe method '" + name + "'");
        }
        std::unordered_map<long long, TypePtr> subst;
        subst[typeParamKey(owner->owner_id, 0)] = rt;
        size_t n = found->resolved_params.size();
        if (e->args.size() + 1 != n) {
            fail(e->loc, "method '" + name + "' expects " + std::to_string(n - 1) +
                             " argument(s), got " + std::to_string(e->args.size()));
        }
        bool anyNever = false;
        for (size_t i = 0; i < e->args.size(); ++i) {
            TypePtr expectedArg =
                pruneType(substituteType(found->resolved_params[i + 1], subst));
            TypePtr at = pruneType(checkExpr(e->args[i], expectedArg));
            if (at->kind == TypeKind::Never) anyNever = true;
        }
        TypePtr retT = pruneType(substituteType(found->resolved_ret, subst));
        if (!anyNever && expected && retT->kind != TypeKind::Never) {
            TypePtr ex = pruneType(expected);
            if (!unify(ex, retT) && ex->kind != TypeKind::Dyn) {
                fail(e->loc, "type mismatch: expected " + typeToString(ex) + ", found " +
                                 typeToString(retT));
            }
        }
        e->method_kind = MethodKind::Trait;
        e->method_trait = owner->name;
        return anyNever ? makePrimType(TypeKind::Never) : retT;
    }

    if (rt->kind == TypeKind::Struct ||
        (rt->kind == TypeKind::Enum && rt->edef && !rt->edef->builtin)) {
        std::vector<ImplInfo*> impls;
        if (rt->kind == TypeKind::Struct) {
            auto it = res_.struct_impls.find(rt->sdef);
            if (it != res_.struct_impls.end()) impls = it->second;
        } else {
            auto it = res_.enum_impls.find(rt->edef);
            if (it != res_.enum_impls.end()) impls = it->second;
        }
        for (ImplInfo* impl : impls) {
            auto mit = impl->method_index.find(name);
            if (mit == impl->method_index.end()) continue;
            MethodInfo& m = impl->methods[mit->second];
            if (!m.has_self) {
                fail(e->loc, "method '" + name + "' is static; call it as " +
                                 (rt->sdef ? rt->sdef->name : rt->edef->name) + "::" + name +
                                 "(...)");
            }
            if (m.decl && m.decl->is_unsafe) {
                requireUnsafe(e->loc, "calling unsafe method '" + name + "'");
            }
            std::unordered_map<long long, TypePtr> binds;
            std::unordered_map<long long, ConstVal> cbinds;
            if (!matchTypePattern(impl->target, rt, binds, &cbinds)) continue;
            for (auto& mtp : m.method_type_params) {
                binds[typeParamKey(mtp->owner_id, mtp->index)] = freshTypeVar();
            }
            if (e->args.size() != m.param_types.size() - 1) {
                fail(e->loc, "method '" + name + "' expects " +
                                 std::to_string(m.param_types.size() - 1) +
                                 " argument(s), got " + std::to_string(e->args.size()));
            }
            bool anyNever = false;
            for (size_t i = 0; i < e->args.size(); ++i) {
                TypePtr expectedArg = pruneType(normalizeType(
                    substituteType(m.param_types[i + 1], binds,
                                   cbinds.empty() ? nullptr : &cbinds),
                    true, e->loc));
                TypePtr at = pruneType(checkExpr(e->args[i], expectedArg));
                if (at->kind == TypeKind::Never) anyNever = true;
            }
            TypePtr retT = pruneType(normalizeType(
                substituteType(m.ret_type, binds, cbinds.empty() ? nullptr : &cbinds),
                true, e->loc));
            if (!anyNever) {
                if (expected && retT->kind != TypeKind::Never) {
                    TypePtr ex = pruneType(expected);
                    if (!unify(ex, retT) && ex->kind != TypeKind::Dyn) {
                        fail(e->loc, "type mismatch: expected " + typeToString(ex) +
                                         ", found " + typeToString(retT));
                    }
                }
            }
            std::vector<TypePtr> concrete;
            if (!anyNever) {
                for (int i = 0; i < impl->type_param_count; ++i) {
                    auto bit = binds.find(typeParamKey(impl->owner_id, i));
                    if (bit == binds.end()) {
                        fail(e->loc, "cannot infer type parameters of method '" + name + "'");
                    }
                    TypePtr a = pruneType(bit->second);
                    if (a->kind == TypeKind::TypeVar) {
                        fail(e->loc, "cannot infer type parameters of method '" + name + "'");
                    }
                    concrete.push_back(a);
                }
                for (auto& mtp : m.method_type_params) {
                    auto bit = binds.find(typeParamKey(mtp->owner_id, mtp->index));
                    if (bit == binds.end()) {
                        fail(e->loc, "cannot infer type parameter '" + mtp->name +
                                         "' of method '" + name + "'");
                    }
                    TypePtr a = pruneType(bit->second);
                    if (a->kind == TypeKind::TypeVar) {
                        fail(e->loc, "cannot infer type parameter '" + mtp->name +
                                         "' of method '" + name + "'");
                    }
                    concrete.push_back(a);
                }
                std::vector<TypePtr> allTypeParams = impl->type_params;
                for (auto& mtp : m.method_type_params) allTypeParams.push_back(mtp);
                checkTraitBounds(allTypeParams, concrete, e->loc);
            }
            std::vector<ConstVal> methodConstArgs;
            for (int i = 0; i < impl->const_param_count; ++i) {
                auto bit = cbinds.find(constParamKey(impl->owner_id, i));
                if (bit == cbinds.end()) {
                    fail(e->loc, "cannot infer const parameters of method '" + name + "'");
                }
                methodConstArgs.push_back(bit->second);
            }
            e->method_kind = MethodKind::Inherent;
            e->method_impl = impl->index;
            e->method_type_args = concrete;
            e->method_const_args = methodConstArgs;
            return anyNever ? makePrimType(TypeKind::Never) : retT;
        }

        // Trait methods implemented for a concrete struct/enum.
        TraitDecl* trait = nullptr;
        ImplInfo* timpl = findTraitImplForMethod(rt, name, &trait, e->loc, expected);
        if (timpl) {
            MethodInfo& m = timpl->methods[timpl->method_index[name]];
            if (m.decl && m.decl->is_unsafe) {
                requireUnsafe(e->loc, "calling unsafe method '" + name + "'");
            }
            std::unordered_map<long long, TypePtr> binds;
            if (!matchTypePattern(timpl->target, rt, binds)) {
                fail(e->loc, "internal error: trait impl target did not match receiver");
            }
            std::vector<TypePtr> freshMethodArgs;
            for (auto& mtp : m.method_type_params) {
                TypePtr tv = freshTypeVar();
                binds[typeParamKey(mtp->owner_id, mtp->index)] = tv;
                freshMethodArgs.push_back(tv);
            }
            {
                std::vector<TypePtr> implArgs;
                for (int i = 0; i < timpl->type_param_count; ++i) {
                    auto bit = binds.find(typeParamKey(timpl->owner_id, i));
                    if (bit == binds.end()) {
                        fail(e->loc, "cannot infer type parameters for trait method '" + name + "'");
                    }
                    implArgs.push_back(pruneType(bit->second));
                }
                checkTraitBounds(timpl->type_params, implArgs, e->loc);
            }
            if (e->args.size() != m.param_types.size() - 1) {
                fail(e->loc, "method '" + name + "' expects " +
                                 std::to_string(m.param_types.size() - 1) +
                                 " argument(s), got " + std::to_string(e->args.size()));
            }
            bool anyNever = false;
            for (size_t i = 0; i < e->args.size(); ++i) {
                TypePtr expectedArg = pruneType(normalizeType(
                    substituteType(m.param_types[i + 1], binds), true, e->loc));
                TypePtr at = pruneType(checkExpr(e->args[i], expectedArg));
                if (at->kind == TypeKind::Never) anyNever = true;
            }
            TypePtr retT =
                pruneType(normalizeType(substituteType(m.ret_type, binds), true, e->loc));
            if (!anyNever && expected && retT->kind != TypeKind::Never) {
                TypePtr ex = pruneType(expected);
                if (!unify(ex, retT) && ex->kind != TypeKind::Dyn) {
                    fail(e->loc, "type mismatch: expected " + typeToString(ex) + ", found " +
                                     typeToString(retT));
                }
            }
            std::vector<TypePtr> methodConcrete;
            if (!anyNever) {
                for (size_t j = 0; j < m.method_type_params.size(); ++j) {
                    TypePtr mtp = m.method_type_params[j];
                    auto bit = binds.find(typeParamKey(mtp->owner_id, mtp->index));
                    if (bit == binds.end()) {
                        fail(e->loc, "cannot infer type parameter '" + mtp->name +
                                         "' of method '" + name + "'");
                    }
                    TypePtr a = pruneType(normalizeType(bit->second, false, {}));
                    if (a->kind == TypeKind::TypeVar) {
                        fail(e->loc, "cannot infer type parameter '" + mtp->name +
                                         "' of method '" + name + "'");
                    }
                    methodConcrete.push_back(a);
                }
                if (!m.method_type_params.empty()) {
                    checkTraitBounds(m.method_type_params, methodConcrete, e->loc);
                }
                e->method_type_args = methodConcrete;
            }
            e->method_kind = MethodKind::Trait;
            e->method_trait = trait->name;
            e->method_trait_args.clear();
            for (const TypePtr& a : timpl->trait_args) {
                e->method_trait_args.push_back(
                    pruneType(normalizeType(substituteType(a, binds), true, e->loc)));
            }
            return anyNever ? makePrimType(TypeKind::Never) : retT;
        }
        if (rt->kind == TypeKind::Struct && rt->sdef) {
            for (size_t i = 0; i < rt->sdef->fields.size(); ++i) {
                if (rt->sdef->fields[i].name != name) continue;
                std::unordered_map<long long, TypePtr> subst;
                for (size_t j = 0; j < rt->args.size(); ++j) {
                    subst[typeParamKey(rt->sdef->owner_id, static_cast<int>(j))] = rt->args[j];
                }
                TypePtr ft = pruneType(substituteType(rt->sdef->resolved_field_types[i], subst));
                if (ft->kind != TypeKind::Function) {
                    fail(e->loc, "field '" + name + "' is not a function and is not a method");
                }
                if (e->args.size() != ft->args.size()) {
                    fail(e->loc, "function field '" + name + "' expects " +
                                     std::to_string(ft->args.size()) + " argument(s), got " +
                                     std::to_string(e->args.size()));
                }
                bool anyNever = false;
                for (size_t j = 0; j < e->args.size(); ++j) {
                    TypePtr at = pruneType(checkExpr(e->args[j], ft->args[j]));
                    if (at->kind == TypeKind::Never) anyNever = true;
                }
                if (!anyNever && expected && pruneType(ft->ret)->kind != TypeKind::Never) {
                    TypePtr ex = pruneType(expected);
                    if (!unify(ex, ft->ret)) {
                        fail(e->loc, "type mismatch: expected " + typeToString(ex) +
                                         ", found " + typeToString(ft->ret));
                    }
                }
                e->method_kind = MethodKind::FieldFunction;
                return anyNever ? makePrimType(TypeKind::Never) : ft->ret;
            }
        }
        fail(e->loc, "no method '" + name + "' on type '" + typeToString(rt) + "'");
    }

    if (rt->kind == TypeKind::TypeParam || rt->kind == TypeKind::Projection) {
        struct BoundMethodCandidate {
            TraitDecl* trait = nullptr;
            TraitRef bound;
            FnDecl* method = nullptr;
        };
        std::vector<BoundMethodCandidate> candidates;
        for (const TraitRef& boundRef : rt->bounds) {
            TraitDecl* bound = boundRef.trait;
            if (!bound) continue;
            for (auto& mp : bound->methods) {
                if (mp->name == name) {
                    candidates.push_back(BoundMethodCandidate{bound, boundRef, mp.get()});
                }
            }
        }
        if (candidates.empty()) {
            if (rt->kind == TypeKind::TypeParam) {
                fail(e->loc, "no method '" + name + "' on type parameter '" + rt->name +
                                 "' (add a trait bound that declares it)");
            }
            fail(e->loc, "no method '" + name + "' on type '" + typeToString(rt) +
                             "' (the bounds of the associated type declare no such method)");
        }
        BoundMethodCandidate selected = candidates[0];
        if (candidates.size() > 1) {
            bool resolvedByExpected = false;
            if (expected) {
                std::string exp =
                    typeToString(pruneType(normalizeType(expected, false, {})));
                std::vector<BoundMethodCandidate> matching;
                for (const BoundMethodCandidate& c : candidates) {
                    std::unordered_map<long long, TypePtr> trial;
                    trial[typeParamKey(c.trait->owner_id, 0)] = rt;
                    for (size_t j = 0; j < c.trait->type_params.size() &&
                                       j < c.bound.args.size(); ++j) {
                        trial[typeParamKey(c.trait->owner_id, 1 + static_cast<int>(j))] =
                            c.bound.args[j];
                    }
                    for (size_t j = 0; j < c.method->resolved_type_params.size(); ++j) {
                        trial[typeParamKey(c.trait->owner_id,
                                           1 + static_cast<int>(c.trait->type_params.size()) +
                                               static_cast<int>(j))] = freshTypeVar();
                    }
                    TypePtr retT = pruneType(normalizeType(
                        substituteType(c.method->resolved_ret, trial), false, {}));
                    if (typeToString(retT) == exp) matching.push_back(c);
                }
                if (matching.size() == 1) {
                    selected = matching[0];
                    resolvedByExpected = true;
                }
            }
            if (!resolvedByExpected) {
                if (rt->kind == TypeKind::TypeParam) {
                    fail(e->loc, "ambiguous trait method '" + name +
                                     "' for type parameter '" + rt->name + "'");
                }
                fail(e->loc, "ambiguous trait method '" + name + "' for type '" +
                                 typeToString(rt) + "'");
            }
        }
        TraitDecl* foundTrait = selected.trait;
        TraitRef foundBound = selected.bound;
        FnDecl* foundMethod = selected.method;
        if (foundMethod->is_unsafe) {
            requireUnsafe(e->loc, "calling unsafe method '" + name + "'");
        }
        std::unordered_map<long long, TypePtr> subst;
        subst[typeParamKey(foundTrait->owner_id, 0)] = rt;
        for (size_t j = 0; j < foundTrait->type_params.size() &&
                           j < foundBound.args.size(); ++j) {
            subst[typeParamKey(foundTrait->owner_id, 1 + static_cast<int>(j))] =
                foundBound.args[j];
        }
        std::vector<TypePtr> freshMethodArgs;
        for (size_t j = 0; j < foundMethod->resolved_type_params.size(); ++j) {
            TypePtr tv = freshTypeVar();
            subst[typeParamKey(foundTrait->owner_id,
                               1 + static_cast<int>(foundTrait->type_params.size()) +
                                   static_cast<int>(j))] = tv;
            freshMethodArgs.push_back(tv);
        }
        size_t n = foundMethod->resolved_params.size();
        if (e->args.size() + 1 != n) {
            fail(e->loc, "method '" + name + "' expects " + std::to_string(n - 1) +
                             " argument(s), got " + std::to_string(e->args.size()));
        }
        bool anyNever = false;
        for (size_t i = 0; i < e->args.size(); ++i) {
            TypePtr expectedArg = pruneType(normalizeType(
                substituteType(foundMethod->resolved_params[i + 1], subst), true, e->loc));
            TypePtr at = pruneType(checkExpr(e->args[i], expectedArg));
            if (at->kind == TypeKind::Never) anyNever = true;
        }
        TypePtr retT = pruneType(
            normalizeType(substituteType(foundMethod->resolved_ret, subst), true, e->loc));
        if (!anyNever && expected && retT->kind != TypeKind::Never) {
            TypePtr ex = pruneType(expected);
            if (!unify(ex, retT) && ex->kind != TypeKind::Dyn) {
                fail(e->loc, "type mismatch: expected " + typeToString(ex) + ", found " +
                                 typeToString(retT));
            }
        }
        std::vector<TypePtr> methodConcrete;
        if (!anyNever) {
            for (size_t j = 0; j < freshMethodArgs.size(); ++j) {
                TypePtr a = pruneType(normalizeType(freshMethodArgs[j], false, {}));
                if (a->kind == TypeKind::TypeVar) {
                    fail(e->loc, "cannot infer type parameter '" +
                                     foundMethod->resolved_type_params[j]->name +
                                     "' of method '" + name + "'");
                }
                methodConcrete.push_back(a);
            }
            if (!freshMethodArgs.empty()) {
                checkTraitBounds(foundMethod->resolved_type_params, methodConcrete, e->loc);
            }
            e->method_type_args = methodConcrete;
        }
        e->method_kind = MethodKind::Trait;
        e->method_trait = foundTrait->name;
        e->method_trait_args = foundBound.args;
        return anyNever ? makePrimType(TypeKind::Never) : retT;
    }

    // Primitive receivers may have trait methods.
    TraitDecl* trait = nullptr;
    ImplInfo* timpl = findTraitImplForMethod(rt, name, &trait, e->loc, expected);
    if (timpl) {
        MethodInfo& m = timpl->methods[timpl->method_index[name]];
        if (m.decl && m.decl->is_unsafe) {
            requireUnsafe(e->loc, "calling unsafe method '" + name + "'");
        }
        std::unordered_map<long long, TypePtr> binds;
        if (!matchTypePattern(timpl->target, rt, binds)) {
            fail(e->loc, "internal error: trait impl target did not match receiver");
        }
        std::vector<TypePtr> freshMethodArgs;
        for (auto& mtp : m.method_type_params) {
            TypePtr tv = freshTypeVar();
            binds[typeParamKey(mtp->owner_id, mtp->index)] = tv;
            freshMethodArgs.push_back(tv);
        }
        {
            std::vector<TypePtr> implArgs;
            for (int i = 0; i < timpl->type_param_count; ++i) {
                auto bit = binds.find(typeParamKey(timpl->owner_id, i));
                if (bit == binds.end()) {
                    fail(e->loc, "cannot infer type parameters for trait method '" + name + "'");
                }
                implArgs.push_back(pruneType(bit->second));
            }
            checkTraitBounds(timpl->type_params, implArgs, e->loc);
        }
        if (e->args.size() != m.param_types.size() - 1) {
            fail(e->loc, "method '" + name + "' expects " +
                             std::to_string(m.param_types.size() - 1) +
                             " argument(s), got " + std::to_string(e->args.size()));
        }
        bool anyNever = false;
        for (size_t i = 0; i < e->args.size(); ++i) {
            TypePtr expectedArg = pruneType(normalizeType(
                substituteType(m.param_types[i + 1], binds), true, e->loc));
            TypePtr at = pruneType(checkExpr(e->args[i], expectedArg));
            if (at->kind == TypeKind::Never) anyNever = true;
        }
        TypePtr retT =
            pruneType(normalizeType(substituteType(m.ret_type, binds), true, e->loc));
        if (!anyNever && expected && retT->kind != TypeKind::Never) {
            TypePtr ex = pruneType(expected);
            if (!unify(ex, retT) && ex->kind != TypeKind::Dyn) {
                fail(e->loc, "type mismatch: expected " + typeToString(ex) + ", found " +
                                 typeToString(retT));
            }
        }
        std::vector<TypePtr> methodConcrete;
        if (!anyNever) {
            for (size_t j = 0; j < m.method_type_params.size(); ++j) {
                TypePtr mtp = m.method_type_params[j];
                auto bit = binds.find(typeParamKey(mtp->owner_id, mtp->index));
                if (bit == binds.end()) {
                    fail(e->loc, "cannot infer type parameter '" + mtp->name +
                                     "' of method '" + name + "'");
                }
                TypePtr a = pruneType(normalizeType(bit->second, false, {}));
                if (a->kind == TypeKind::TypeVar) {
                    fail(e->loc, "cannot infer type parameter '" + mtp->name +
                                     "' of method '" + name + "'");
                }
                methodConcrete.push_back(a);
            }
            if (!m.method_type_params.empty()) {
                checkTraitBounds(m.method_type_params, methodConcrete, e->loc);
            }
            e->method_type_args = methodConcrete;
        }
        e->method_kind = MethodKind::Trait;
        e->method_trait = trait->name;
        e->method_trait_args.clear();
        for (const TypePtr& a : timpl->trait_args) {
            e->method_trait_args.push_back(
                pruneType(normalizeType(substituteType(a, binds), true, e->loc)));
        }
        return anyNever ? makePrimType(TypeKind::Never) : retT;
    }

    fail(e->loc, "no method '" + name + "' on type '" + typeToString(rt) + "'");
}

// ---------------------------------------------------------------------------
// Builtin functions and methods
// ---------------------------------------------------------------------------

TypePtr Sema::checkBuiltinCall(const ExprPtr& e, const std::string& name,
                               const TypePtr& expected) {
    bool anyNever = false;

    auto needArgs = [&](size_t n) {
        if (e->args.size() != n) {
            fail(e->loc, "builtin '" + name + "' expects " + std::to_string(n) +
                             " argument(s), got " + std::to_string(e->args.size()));
        }
    };
    auto arg = [&](size_t i, const TypePtr& exp = nullptr) -> TypePtr {
        if (i >= e->args.size()) {
            fail(e->loc, "missing argument for builtin '" + name + "'");
        }
        TypePtr t = pruneType(checkExpr(e->args[i], exp));
        if (t->kind == TypeKind::Never) anyNever = true;
        return t;
    };
    auto printable = [&](const TypePtr& t, size_t i) {
        if (t->kind == TypeKind::Never) return;
        if (!isPrintableType(t)) {
            fail(e->args[i]->loc, "value of type " + typeToString(t) + " cannot be formatted");
        }
    };
    auto opt = [&](const TypePtr& t) { return makeEnumType(res_.option_def, {t}); };
    auto res = [&](const TypePtr& t, const TypePtr& err) {
        return makeEnumType(res_.result_def, {t, err});
    };
    auto unit = [&]() { return makePrimType(TypeKind::Unit); };
    auto intT = [&]() { return makePrimType(TypeKind::Int); };
    auto floatT = [&]() { return makePrimType(TypeKind::Float); };
    auto boolT = [&]() { return makePrimType(TypeKind::Bool); };
    auto strT = [&]() { return makePrimType(TypeKind::String); };

    if (name == "size_of" || name == "align_of" || name == "offset_of") {
        if (name == "offset_of") {
            needArgs(1);
        } else {
            needArgs(0);
        }
        if (e->call_type_args.size() != 1) {
            fail(e->loc, "builtin '" + name + "' expects 1 type argument, got " +
                             std::to_string(e->call_type_args.size()));
        }
        TypePtr t = normalizeType(
            resolveTypeExpr(e->call_type_args[0], current_type_params_, false), true, e->loc);
        if (name == "offset_of") {
            if (t->kind != TypeKind::Struct || !t->sdef) {
                fail(e->loc, "offset_of requires a struct type, found '" + typeToString(t) + "'");
            }
            if (e->args[0]->kind != Expr::Kind::StringLit) {
                fail(e->args[0]->loc, "offset_of requires a field name string literal");
            }
            checkExpr(e->args[0], strT());
            const std::string fieldName = e->args[0]->str_value;
            int idx = -1;
            for (size_t i = 0; i < t->sdef->fields.size(); ++i) {
                if (t->sdef->fields[i].name == fieldName) {
                    idx = static_cast<int>(i);
                    break;
                }
            }
            if (idx < 0) {
                fail(e->loc, "struct '" + t->sdef->name + "' has no field '" + fieldName + "'");
            }
            if (typeSizeOf(t) < 0) {
                fail(e->loc, "cannot compute offset_of for type '" + typeToString(t) +
                                 "' at compile time (type must be concrete and sized)");
            }
            StructLayout layout = computeStructLayout(t->sdef, t->args);
            if (idx >= static_cast<int>(layout.offsets.size())) {
                fail(e->loc, "cannot compute offset_of for field '" + fieldName +
                                 "' of struct '" + t->sdef->name + "'");
            }
            e->int_value = layout.offsets[static_cast<size_t>(idx)];
            return intT();
        }
        long long v = name == "size_of" ? typeSizeOf(t) : typeAlignOf(t);
        if (v < 0) {
            fail(e->loc, "cannot compute " + name + " of type '" + typeToString(t) +
                             "' at compile time (type must be concrete and sized)");
        }
        e->int_value = v;
        return intT();
    }

    if (name == "addr_of" || name == "addr_of_mut") {
        needArgs(1);
        bool wantMut = name == "addr_of_mut";
        ExprPtr place = e->args[0];
        TypePtr pointee;
        if (place->kind == Expr::Kind::Unary && place->op == "*") {
            TypePtr pt = pruneType(checkExpr(place->a));
            if (pt->kind == TypeKind::Never) return makePrimType(TypeKind::Never);
            if (pt->kind != TypeKind::Pointer || pt->args.empty()) {
                fail(place->loc, "cannot take the address of a dereference of type " +
                                     typeToString(pt) + " (raw pointer required)");
            }
            if (wantMut && !pt->isMut) {
                fail(place->loc, "cannot take a mutable raw pointer through a '*const' "
                                 "pointer; use a '*mut' pointer");
            }
            pointee = pt->args[0];
            place->type = pointee;
        } else {
            if (place->kind != Expr::Kind::Ident && place->kind != Expr::Kind::Field &&
                place->kind != Expr::Kind::Index) {
                fail(place->loc, name + " requires a place expression (variable, field, "
                                        "array element, or dereference)");
            }
            pointee = pruneType(checkExpr(place));
            if (pointee->kind == TypeKind::Never) return makePrimType(TypeKind::Never);
            if (place->kind == Expr::Kind::Ident && place->ref_kind != RefKind::Local) {
                fail(place->loc, "cannot take the address of '" + place->str_value +
                                     "' (not a variable or place)");
            }
            if (wantMut) isMutablePlace(place, e->loc, name + " argument");
            if (place->kind == Expr::Kind::Ident) {
                VarInfo* v = lookupVar(place->str_value);
                if (v && v->lambda_depth != current_lambda_depth_) {
                    fail(place->loc, "cannot take the address of variable '" +
                                         place->str_value +
                                         "' captured by value in a closure");
                }
            }
            if (place->kind == Expr::Kind::Index && place->a) {
                TypePtr base = pruneType(place->a->type);
                if (base->kind == TypeKind::String) {
                    fail(place->loc, "cannot take the address of a string element");
                }
                if (base->kind == TypeKind::Map) {
                    fail(place->loc, "cannot take the address of a map element");
                }
                if (base->kind == TypeKind::Array && !base->args.empty() &&
                    pruneType(base->args[0])->kind == TypeKind::Bool) {
                    fail(place->loc, "cannot take the address of a Bool array element "
                                     "(Bool arrays are bit-packed)");
                }
            }
        }
        return makePointerType(pointee, wantMut);
    }

    if (name == "fence" || name == "compiler_fence") {
        needArgs(1);
        arg(0, makeOrderingType());
        if (anyNever) return makePrimType(TypeKind::Never);
        return unit();
    }

    if (name == "raw_alloc" || name == "raw_alloc_keepgc" || name == "raw_free") {
        // Raw OS memory builtins for custom allocators (SPEC §14.7). They map
        // directly to mmap/munmap and bypass the H heap, so a global allocator
        // hook can call them without recursing into itself. Like raw pointer
        // operations they require an unsafe context. The byte pointer type is
        // `*mut Bool` (1-byte ldrb/strb; H has no U8 type). `raw_alloc_keepgc`
        // is the bootstrap variant that leaves the conservative collector
        // active (used for compiler-side integer arenas; the block is still
        // outside the GC region table and must not be the sole owner of H
        // heap values).
        requireUnsafe(e->loc, "calling unsafe function '" + name + "'");
        TypePtr bytePtr = makePointerType(boolT(), true);
        if (name == "raw_alloc" || name == "raw_alloc_keepgc") {
            needArgs(1);
            arg(0, intT());
            if (anyNever) return makePrimType(TypeKind::Never);
            return bytePtr;
        }
        needArgs(2);
        arg(0, bytePtr);
        arg(1, intT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return unit();
    }

    if (name == "print" || name == "println" || name == "eprintln") {
        if (e->args.size() >= 2) {
            TypePtr fmt = arg(0, strT());
            for (size_t i = 1; i < e->args.size(); ++i) {
                TypePtr t = arg(i);
                if (anyNever) return makePrimType(TypeKind::Never);
                printable(t, i);
            }
            if (anyNever) return makePrimType(TypeKind::Never);
            if (fmt->kind != TypeKind::String) {
                fail(e->args[0]->loc, "format string must be String, found " + typeToString(fmt));
            }
            if (e->args[0]->kind == Expr::Kind::StringLit) {
                std::string err;
                if (!checkFormatLiteral(e->args[0]->str_value, e->args.size() - 1, err)) {
                    fail(e->args[0]->loc, err);
                }
            }
            return unit();
        }
        if (e->args.size() == 1) {
            TypePtr t = arg(0);
            if (anyNever) return makePrimType(TypeKind::Never);
            printable(t, 0);
            return unit();
        }
        return unit();
    }

    if (name == "format") {
        if (e->args.empty()) fail(e->loc, "builtin 'format' expects at least 1 argument");
        TypePtr fmt = arg(0, strT());
        for (size_t i = 1; i < e->args.size(); ++i) {
            TypePtr t = arg(i);
            if (anyNever) return makePrimType(TypeKind::Never);
            printable(t, i);
        }
        if (anyNever) return makePrimType(TypeKind::Never);
        if (fmt->kind != TypeKind::String) {
            fail(e->args[0]->loc, "format string must be String, found " + typeToString(fmt));
        }
        if (e->args[0]->kind == Expr::Kind::StringLit) {
            std::string err;
            if (!checkFormatLiteral(e->args[0]->str_value, e->args.size() - 1, err)) {
                fail(e->args[0]->loc, err);
            }
        }
        return strT();
    }

    if (name == "len") {
        needArgs(1);
        TypePtr t = arg(0);
        if (anyNever) return makePrimType(TypeKind::Never);
        if (t->kind != TypeKind::String && t->kind != TypeKind::Array &&
            t->kind != TypeKind::Map && t->kind != TypeKind::Set) {
            fail(e->loc, "len() expects String, Array, Map, or Set, found " +
                             typeToString(t));
        }
        return intT();
    }
    if (name == "filled_array") {
        needArgs(2);
        TypePtr elem = freshTypeVar();
        if (expected) {
            TypePtr ex = pruneType(expected);
            if (ex->kind == TypeKind::Array) {
                if (!unify(ex->args[0], elem)) {
                    fail(e->loc, "filled_array() result does not match expected type " +
                                     typeToString(ex));
                }
            }
        }
        arg(0, elem);
        arg(1, intT());
        if (anyNever) return makePrimType(TypeKind::Never);
        TypePtr elemT = pruneType(elem);
        if (elemT->kind == TypeKind::TypeVar) {
            fail(e->loc, "cannot infer the element type of filled_array(); add a type annotation");
        }
        return makeArrayType(elemT);
    }
    if (name == "spawn") {
        needArgs(1);
        arg(0, makeFunctionType({}, unit()));
        if (anyNever) return makePrimType(TypeKind::Never);
        return makeJoinHandleType();
    }
    if (name == "__join_capture") {
        needArgs(1);
        arg(0, makeJoinHandleType());
        if (anyNever) return makePrimType(TypeKind::Never);
        return opt(strT());
    }
    if (name == "channel") {
        // channel<T>() is unbounded; channel<T>(capacity) is bounded when the
        // runtime Int expression capacity is > 0 (<= 0 panics at runtime).
        if (e->args.size() > 1) {
            fail(e->loc, "builtin 'channel' expects 0 or 1 argument(s), got " +
                             std::to_string(e->args.size()));
        }
        if (e->args.size() == 1) {
            TypePtr cap = arg(0, intT());
            if (anyNever) return makePrimType(TypeKind::Never);
            if (cap->kind != TypeKind::Int) {
                fail(e->args[0]->loc,
                     "channel capacity must be Int, found " + typeToString(cap));
            }
        }
        if (expected) {
            TypePtr ex = pruneType(expected);
            if (ex->kind == TypeKind::Channel) return ex;
        }
        fail(e->loc, "cannot infer the element type of channel(); add a type annotation "
                     "(for example let ch: Channel<Int> = channel())");
    }
    if (name == "str") {
        needArgs(1);
        TypePtr t = arg(0);
        if (anyNever) return makePrimType(TypeKind::Never);
        printable(t, 0);
        return strT();
    }
    if (name == "int") {
        needArgs(1);
        TypePtr t = arg(0);
        if (anyNever) return makePrimType(TypeKind::Never);
        if (t->kind != TypeKind::Int && t->kind != TypeKind::Float &&
            t->kind != TypeKind::Bool && t->kind != TypeKind::String) {
            fail(e->loc, "int() expects Int, Float, Bool, or String, found " + typeToString(t));
        }
        return intT();
    }
    if (name == "float") {
        needArgs(1);
        TypePtr t = arg(0);
        if (anyNever) return makePrimType(TypeKind::Never);
        if (t->kind != TypeKind::Int && t->kind != TypeKind::Float &&
            t->kind != TypeKind::String) {
            fail(e->loc, "float() expects Int, Float, or String, found " + typeToString(t));
        }
        return floatT();
    }
    if (name == "abs") {
        needArgs(1);
        TypePtr t = arg(0);
        if (anyNever) return makePrimType(TypeKind::Never);
        if (t->kind != TypeKind::Int && t->kind != TypeKind::Float) {
            fail(e->loc, "abs() expects Int or Float, found " + typeToString(t));
        }
        return t;
    }
    if (name == "min" || name == "max") {
        needArgs(2);
        TypePtr a = arg(0);
        TypePtr b = arg(1);
        if (anyNever) return makePrimType(TypeKind::Never);
        if ((a->kind == TypeKind::Int && b->kind == TypeKind::Int) ||
            (a->kind == TypeKind::Float && b->kind == TypeKind::Float)) {
            return a;
        }
        fail(e->loc, name + "() expects two Int or two Float arguments, found " +
                         typeToString(a) + " and " + typeToString(b));
    }
    if (name == "pow") {
        needArgs(2);
        arg(0, floatT());
        arg(1, floatT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return floatT();
    }
    if (name == "sqrt" || name == "floor" || name == "ceil" || name == "round" ||
        name == "sin" || name == "cos" || name == "tan" || name == "log" || name == "exp") {
        needArgs(1);
        arg(0, floatT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return floatT();
    }
    if (name == "panic") {
        needArgs(1);
        arg(0, strT());
        return makePrimType(TypeKind::Never);
    }
    if (name == "exit") {
        needArgs(1);
        arg(0, intT());
        return makePrimType(TypeKind::Never);
    }
    if (name == "assert") {
        if (e->args.size() != 1 && e->args.size() != 2) {
            fail(e->loc, "assert() expects 1 or 2 arguments");
        }
        arg(0, boolT());
        if (e->args.size() == 2) arg(1, strT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return unit();
    }
    if (name == "args") {
        needArgs(0);
        return makeArrayType(strT());
    }
    if (name == "env") {
        needArgs(1);
        arg(0, strT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return opt(strT());
    }
    if (name == "read_line") {
        needArgs(0);
        return opt(strT());
    }
    if (name == "read_file") {
        needArgs(1);
        arg(0, strT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return res(strT(), strT());
    }
    if (name == "write_file") {
        needArgs(2);
        arg(0, strT());
        arg(1, strT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return res(unit(), strT());
    }
    if (name == "clock") {
        needArgs(0);
        return floatT();
    }
    if (name == "now_ms" || name == "monotonic_ms") {
        needArgs(0);
        return intT();
    }
    if (name == "sleep_ms") {
        needArgs(1);
        arg(0, intT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return unit();
    }
    if (name == "exec") {
        needArgs(2);
        arg(0, strT());
        arg(1, makeArrayType(strT()));
        if (anyNever) return makePrimType(TypeKind::Never);
        return res(strT(), strT());
    }
    if (name == "read_dir") {
        needArgs(1);
        arg(0, strT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return res(makeArrayType(strT()), strT());
    }
    if (name == "is_file" || name == "is_dir") {
        needArgs(1);
        arg(0, strT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return boolT();
    }
    if (name == "create_dir_all" || name == "remove_dir_all" || name == "remove_file" ||
        name == "create_dir") {
        needArgs(1);
        arg(0, strT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return res(unit(), strT());
    }
    if (name == "chmod") {
        needArgs(2);
        arg(0, strT());
        arg(1, intT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return res(unit(), strT());
    }
    if (name == "cwd" || name == "self_exe_path" || name == "host_target" || name == "temp_dir") {
        needArgs(0);
        return strT();
    }
    if (name == "canonical_path") {
        needArgs(1);
        arg(0, strT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return res(strT(), strT());
    }
    if (name == "read_stdin") {
        needArgs(1);
        arg(0, intT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return strT();
    }
    if (name == "process_id") {
        needArgs(0);
        return intT();
    }
    if (name == "run_inherit") {
        needArgs(2);
        arg(0, strT());
        arg(1, makeArrayType(strT()));
        if (anyNever) return makePrimType(TypeKind::Never);
        return res(intT(), strT());
    }
    if (name == "capture_process") {
        needArgs(5);
        arg(0, strT());
        arg(1, makeArrayType(strT()));
        arg(2, strT());
        arg(3, strT());
        arg(4, intT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return res(makeStructType(res_.process_output_def, {}), strT());
    }
    if (name == "tcp_listen" || name == "tcp_accept") {
        needArgs(1);
        arg(0, intT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return res(intT(), strT());
    }
    if (name == "tcp_read") {
        needArgs(2);
        arg(0, intT());
        arg(1, intT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return res(strT(), strT());
    }
    if (name == "tcp_write") {
        needArgs(2);
        arg(0, intT());
        arg(1, strT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return res(unit(), strT());
    }
    if (name == "tcp_close") {
        needArgs(1);
        arg(0, intT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return res(unit(), strT());
    }
    if (name == "tcp_connect") {
        needArgs(2);
        arg(0, strT());
        arg(1, intT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return res(intT(), strT());
    }
    auto jsonT = [&]() { return makePrimType(TypeKind::Json); };
    if (name == "json_parse") {
        needArgs(1);
        arg(0, strT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return res(jsonT(), strT());
    }
    if (name == "json_stringify" || name == "json_stringify_pretty") {
        needArgs(1);
        arg(0, jsonT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return strT();
    }
    if (name == "json_null") {
        needArgs(0);
        return jsonT();
    }
    if (name == "json_bool" || name == "json_int" || name == "json_float" ||
        name == "json_string") {
        needArgs(1);
        if (name == "json_bool") arg(0, boolT());
        else if (name == "json_int") arg(0, intT());
        else if (name == "json_float") arg(0, floatT());
        else arg(0, strT());
        if (anyNever) return makePrimType(TypeKind::Never);
        return jsonT();
    }
    if (name == "json_array") {
        needArgs(1);
        arg(0, makeArrayType(jsonT()));
        if (anyNever) return makePrimType(TypeKind::Never);
        return jsonT();
    }
    if (name == "json_object") {
        needArgs(1);
        arg(0, makeMapType(strT(), jsonT()));
        if (anyNever) return makePrimType(TypeKind::Never);
        return jsonT();
    }
    fail(e->loc, "unknown builtin function '" + name + "'");
}

TypePtr Sema::checkBuiltinMethod(const ExprPtr& e, const TypePtr& receiverType,
                                 const std::string& name, const TypePtr& expected) {
    TypePtr rt = pruneType(receiverType);
    bool anyNever = false;
    auto intT = [&]() { return makePrimType(TypeKind::Int); };
    auto floatT = [&]() { return makePrimType(TypeKind::Float); };
    auto boolT = [&]() { return makePrimType(TypeKind::Bool); };
    auto strT = [&]() { return makePrimType(TypeKind::String); };
    auto unitT = [&]() { return makePrimType(TypeKind::Unit); };
    auto opt = [&](const TypePtr& t) { return makeEnumType(res_.option_def, {t}); };
    auto res = [&](const TypePtr& t, const TypePtr& err) {
        return makeEnumType(res_.result_def, {t, err});
    };
    auto needArgs = [&](size_t n) {
        if (e->args.size() != n) {
            fail(e->loc, "method '" + name + "' expects " + std::to_string(n) +
                             " argument(s), got " + std::to_string(e->args.size()));
        }
    };
    auto arg = [&](size_t i, const TypePtr& exp = nullptr) -> TypePtr {
        if (i >= e->args.size()) fail(e->loc, "missing argument for method '" + name + "'");
        TypePtr t = pruneType(checkExpr(e->args[i], exp));
        if (t->kind == TypeKind::Never) anyNever = true;
        return t;
    };
    auto requireMutable = [&]() {
        isMutablePlace(e->a, e->loc, "receiver of mutating method '" + name + "'");
        e->method_mutating = true;
    };
    auto finish = [&](const TypePtr& t) -> TypePtr {
        e->method_kind = MethodKind::Builtin;
        e->method_builtin = name;
        if (anyNever) return makePrimType(TypeKind::Never);
        return t;
    };
    auto constrainExpected = [&](const TypePtr& target) {
        if (!expected) return;
        TypePtr ex = pruneType(expected);
        if (!unify(ex, target)) {
            fail(e->loc, "type mismatch: expected " + typeToString(ex) + ", found " +
                             typeToString(target));
        }
    };

    if (rt->kind == TypeKind::Ordering) {
        fail(e->loc, "Ordering has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Atomic) {
        const bool isBool = rt->atomic_kind == AtomicKind::Bool;
        const TypePtr elem = makePrimType(isBool ? TypeKind::Bool : TypeKind::Int);
        // Validate one ordering argument. `allowed`: 0 = any of Relaxed,
        // Acquire, Release, AcqRel, SeqCst; 1 = load (Relaxed/Acquire/SeqCst);
        // 2 = store (Relaxed/Release/SeqCst); 3 = compare_exchange failure
        // (Relaxed/Acquire/SeqCst). Constant orderings are diagnosed here;
        // dynamic ones are validated at runtime by the codegen.
        auto orderArg = [&](size_t i, int allowed) -> int {
            arg(i, makeOrderingType());
            if (anyNever) return -1;
            int ov = -1;
            if (!orderingConstantValue(e->args[i], &ov)) return -1;
            bool ok = true;
            if (allowed == 1 || allowed == 3) {
                ok = ov == kOrderingRelaxed || ov == kOrderingAcquire ||
                     ov == kOrderingSeqCst;
            } else if (allowed == 2) {
                ok = ov == kOrderingRelaxed || ov == kOrderingRelease ||
                     ov == kOrderingSeqCst;
            }
            if (!ok) {
                std::string msg;
                if (allowed == 1) {
                    msg = "invalid ordering for atomic load: '" +
                          std::string(orderingValueName(ov)) +
                          "' (load allows Relaxed, Acquire, or SeqCst)";
                } else if (allowed == 2) {
                    msg = "invalid ordering for atomic store: '" +
                          std::string(orderingValueName(ov)) +
                          "' (store allows Relaxed, Release, or SeqCst)";
                } else {
                    msg = "invalid ordering for compare_exchange failure: '" +
                          std::string(orderingValueName(ov)) +
                          "' (failure must be Relaxed, Acquire, or SeqCst)";
                }
                fail(e->args[i]->loc, msg);
            }
            return ov;
        };
        if (name == "load") {
            needArgs(1);
            orderArg(0, 1);
            return finish(elem);
        }
        if (name == "store") {
            needArgs(2);
            arg(0, elem);
            orderArg(1, 2);
            return finish(unitT());
        }
        if (name == "swap") {
            needArgs(2);
            arg(0, elem);
            orderArg(1, 0);
            return finish(elem);
        }
        if (name == "compare_exchange" || name == "compare_exchange_weak") {
            needArgs(4);
            arg(0, elem);
            arg(1, elem);
            int succ = orderArg(2, 0);
            int failOrd = orderArg(3, 3);
            if (succ >= 0 && failOrd >= 0) {
                bool ok = true;
                if (failOrd == kOrderingAcquire) {
                    ok = succ == kOrderingAcquire || succ == kOrderingRelease ||
                         succ == kOrderingAcqRel || succ == kOrderingSeqCst;
                } else if (failOrd == kOrderingSeqCst) {
                    ok = succ == kOrderingSeqCst;
                }
                if (!ok) {
                    fail(e->args[3]->loc,
                         "failure ordering '" +
                             std::string(orderingValueName(failOrd)) +
                             "' cannot be stronger than success ordering '" +
                             orderingValueName(succ) + "'");
                }
            }
            return finish(res(elem, elem));
        }
        if (name == "fetch_add" || name == "fetch_sub" || name == "fetch_and" ||
            name == "fetch_or" || name == "fetch_xor") {
            if (isBool) fail(e->loc, "AtomicBool has no method '" + name + "'");
            needArgs(2);
            arg(0, elem);
            orderArg(1, 0);
            return finish(elem);
        }
        fail(e->loc, typeToString(rt) + " has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Pointer) {
        TypePtr pointee = rt->args.empty() ? nullptr : rt->args[0];
        if (!pointee) fail(e->loc, "internal error: raw pointer without pointee type");
        if (name == "is_null") {
            needArgs(0);
            return finish(boolT());
        }
        if (name == "add" || name == "sub" || name == "offset" ||
            name == "byte_add" || name == "byte_sub") {
            needArgs(1);
            requireUnsafe(e->loc, "pointer arithmetic on a raw pointer");
            arg(0, intT());
            return finish(rt);
        }
        if (name == "read" || name == "read_volatile") {
            needArgs(0);
            requireUnsafe(e->loc, name == "read_volatile"
                                      ? "volatile read through a raw pointer"
                                      : "reading through a raw pointer");
            return finish(pointee);
        }
        if (name == "write" || name == "write_volatile") {
            needArgs(1);
            if (!rt->isMut) {
                fail(e->loc, "cannot write through a '*const' pointer; use a '*mut' pointer");
            }
            requireUnsafe(e->loc, name == "write_volatile"
                                      ? "volatile write through a raw pointer"
                                      : "writing through a raw pointer");
            arg(0, pointee);
            return finish(unitT());
        }
        fail(e->loc, "no method '" + name + "' on raw pointer type '" + typeToString(rt) + "'");
    }

    if (rt->kind == TypeKind::Json) {
        auto jsonT = [&]() { return makePrimType(TypeKind::Json); };
        if (name == "is_null" || name == "is_bool" || name == "is_int" ||
            name == "is_float" || name == "is_string" || name == "is_array" ||
            name == "is_object") {
            needArgs(0);
            return finish(boolT());
        }
        if (name == "as_bool") { needArgs(0); return finish(opt(boolT())); }
        if (name == "as_int") { needArgs(0); return finish(opt(intT())); }
        if (name == "as_float") { needArgs(0); return finish(opt(floatT())); }
        if (name == "as_string") { needArgs(0); return finish(opt(strT())); }
        if (name == "as_array") { needArgs(0); return finish(opt(makeArrayType(jsonT()))); }
        if (name == "as_object") {
            needArgs(0);
            return finish(opt(makeMapType(strT(), jsonT())));
        }
        if (name == "get") {
            needArgs(1);
            arg(0, strT());
            return finish(opt(jsonT()));
        }
        if (name == "at") {
            needArgs(1);
            arg(0, intT());
            return finish(opt(jsonT()));
        }
        if (name == "len") { needArgs(0); return finish(intT()); }
        if (name == "to_string" || name == "to_pretty") { needArgs(0); return finish(strT()); }
        fail(e->loc, "Json has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Box) {
        TypePtr T = rt->args.empty() ? nullptr : rt->args[0];
        if (name == "get") {
            needArgs(0);
            return finish(T);
        }
        if (name == "set") {
            needArgs(1);
            requireMutable();
            arg(0, T);
            return finish(unitT());
        }
        fail(e->loc, "Box has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Array) {
        TypePtr T = rt->args[0];
        if (name == "len") { needArgs(0); return finish(intT()); }
        if (name == "is_empty") { needArgs(0); return finish(boolT()); }
        if (name == "push") {
            needArgs(1);
            requireMutable();
            arg(0, T);
            return finish(unitT());
        }
        if (name == "pop") {
            needArgs(0);
            requireMutable();
            return finish(opt(T));
        }
        if (name == "insert") {
            needArgs(2);
            requireMutable();
            arg(0, intT());
            arg(1, T);
            return finish(unitT());
        }
        if (name == "remove") {
            needArgs(1);
            requireMutable();
            arg(0, intT());
            return finish(T);
        }
        if (name == "clear") {
            needArgs(0);
            requireMutable();
            return finish(unitT());
        }
        if (name == "reverse") {
            needArgs(0);
            requireMutable();
            return finish(unitT());
        }
        if (name == "sort") {
            needArgs(0);
            requireMutable();
            if (!isOrderable(T)) {
                fail(e->loc, "sort() requires Int, Float, or String elements, found " +
                                 typeToString(T));
            }
            return finish(unitT());
        }
        if (name == "contains") {
            needArgs(1);
            arg(0, T);
            if (!isEqualityComparable(T)) {
                fail(e->loc, "contains() requires equality-comparable elements, found " +
                                 typeToString(T));
            }
            return finish(boolT());
        }
        if (name == "first" || name == "last") {
            needArgs(0);
            return finish(opt(T));
        }
        if (name == "slice") {
            needArgs(2);
            arg(0, intT());
            arg(1, intT());
            return finish(makeArrayType(T));
        }
        if (name == "join") {
            needArgs(1);
            if (!unify(T, strT())) {
                fail(e->loc, "join() requires an Array<String>, found " +
                                 typeToString(makeArrayType(T)));
            }
            arg(0, strT());
            return finish(strT());
        }
        if (name == "map") {
            needArgs(1);
            TypePtr U = freshTypeVar();
            constrainExpected(makeArrayType(U));
            TypePtr fnT = makeFunctionType({T}, U);
            arg(0, fnT);
            if (anyNever) return finish(unitT());
            TypePtr u = pruneType(U);
            if (u->kind == TypeKind::TypeVar) {
                fail(e->loc, "cannot infer the result type of map(); add a type annotation");
            }
            return finish(makeArrayType(u));
        }
        if (name == "filter") {
            needArgs(1);
            arg(0, makeFunctionType({T}, boolT()));
            return finish(makeArrayType(T));
        }
        if (name == "reduce") {
            needArgs(2);
            TypePtr U = freshTypeVar();
            constrainExpected(U);
            arg(0, U);
            arg(1, makeFunctionType({U, T}, U));
            if (anyNever) return finish(unitT());
            TypePtr u = pruneType(U);
            if (u->kind == TypeKind::TypeVar) {
                fail(e->loc, "cannot infer the result type of reduce(); add a type annotation");
            }
            return finish(u);
        }
        if (name == "any" || name == "all") {
            needArgs(1);
            arg(0, makeFunctionType({T}, boolT()));
            return finish(boolT());
        }
        if (name == "find") {
            needArgs(1);
            arg(0, makeFunctionType({T}, boolT()));
            return finish(opt(T));
        }
        if (name == "iter" || name == "into_iter") {
            needArgs(0);
            return finish(makeIteratorType(T));
        }
        fail(e->loc, "Array has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::String) {
        if (name == "len") { needArgs(0); return finish(intT()); }
        if (name == "is_empty") { needArgs(0); return finish(boolT()); }
        if (name == "trim") { needArgs(0); return finish(strT()); }
        if (name == "split") {
            needArgs(1);
            arg(0, strT());
            return finish(makeArrayType(strT()));
        }
        if (name == "contains" || name == "starts_with" || name == "ends_with") {
            needArgs(1);
            arg(0, strT());
            return finish(boolT());
        }
        if (name == "replace") {
            needArgs(2);
            arg(0, strT());
            arg(1, strT());
            return finish(strT());
        }
        if (name == "to_upper" || name == "to_lower") {
            needArgs(0);
            return finish(strT());
        }
        if (name == "repeat") {
            needArgs(1);
            arg(0, intT());
            return finish(strT());
        }
        if (name == "parse_int") { needArgs(0); return finish(opt(intT())); }
        if (name == "parse_float") { needArgs(0); return finish(opt(floatT())); }
        if (name == "slice") {
            needArgs(2);
            arg(0, intT());
            arg(1, intT());
            return finish(strT());
        }
        if (name == "chars") { needArgs(0); return finish(makeArrayType(strT())); }
        if (name == "iter" || name == "into_iter") {
            needArgs(0);
            return finish(makeIteratorType(strT()));
        }
        fail(e->loc, "String has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Map) {
        TypePtr K = rt->args[0];
        TypePtr V = rt->args[1];
        if (name == "len") { needArgs(0); return finish(intT()); }
        if (name == "is_empty") { needArgs(0); return finish(boolT()); }
        if (name == "insert") {
            needArgs(2);
            requireMutable();
            arg(0, K);
            arg(1, V);
            return finish(unitT());
        }
        if (name == "get") {
            needArgs(1);
            arg(0, K);
            return finish(opt(V));
        }
        if (name == "contains_key") {
            needArgs(1);
            arg(0, K);
            return finish(boolT());
        }
        if (name == "remove") {
            needArgs(1);
            requireMutable();
            arg(0, K);
            return finish(opt(V));
        }
        if (name == "clear") {
            needArgs(0);
            requireMutable();
            return finish(unitT());
        }
        if (name == "keys") { needArgs(0); return finish(makeArrayType(K)); }
        if (name == "values") { needArgs(0); return finish(makeArrayType(V)); }
        if (name == "iter" || name == "into_iter") {
            needArgs(0);
            return finish(makeIteratorType(iterPairType(K, V)));
        }
        if (name == "keys_iter") { needArgs(0); return finish(makeIteratorType(K)); }
        if (name == "values_iter") { needArgs(0); return finish(makeIteratorType(V)); }
        fail(e->loc, "Map has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Set) {
        TypePtr T = rt->args.empty() ? nullptr : rt->args[0];
        if (!T) fail(e->loc, "internal error: Set without an element type");
        if (name == "len") { needArgs(0); return finish(intT()); }
        if (name == "is_empty") { needArgs(0); return finish(boolT()); }
        if (name == "insert") {
            needArgs(1);
            requireMutable();
            arg(0, T);
            return finish(boolT());
        }
        if (name == "remove") {
            needArgs(1);
            requireMutable();
            arg(0, T);
            return finish(boolT());
        }
        if (name == "contains") {
            needArgs(1);
            arg(0, T);
            return finish(boolT());
        }
        if (name == "clear") {
            needArgs(0);
            requireMutable();
            return finish(unitT());
        }
        if (name == "values") { needArgs(0); return finish(makeArrayType(T)); }
        if (name == "iter" || name == "into_iter") {
            needArgs(0);
            return finish(makeIteratorType(T));
        }
        fail(e->loc, "Set has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Range) {
        if (name == "iter" || name == "into_iter") {
            needArgs(0);
            return finish(makeIteratorType(intT()));
        }
        fail(e->loc, "Range has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Iterator) {
        TypePtr T = rt->args.empty() ? nullptr : rt->args[0];
        if (!T) fail(e->loc, "internal error: Iterator without an element type");
        if (name == "next") {
            needArgs(0);
            requireMutable();
            return finish(opt(T));
        }
        if (name == "map") {
            needArgs(1);
            TypePtr U = freshTypeVar();
            constrainExpected(makeIteratorType(U));
            arg(0, makeFunctionType({T}, U));
            if (anyNever) return finish(unitT());
            TypePtr u = pruneType(U);
            if (u->kind == TypeKind::TypeVar) {
                fail(e->loc,
                     "cannot infer the result type of iterator map(); add a type annotation");
            }
            return finish(makeIteratorType(u));
        }
        if (name == "filter") {
            needArgs(1);
            arg(0, makeFunctionType({T}, boolT()));
            return finish(makeIteratorType(T));
        }
        if (name == "filter_map") {
            needArgs(1);
            TypePtr U = freshTypeVar();
            constrainExpected(makeIteratorType(U));
            arg(0, makeFunctionType({T}, opt(U)));
            if (anyNever) return finish(unitT());
            TypePtr u = pruneType(U);
            if (u->kind == TypeKind::TypeVar) {
                fail(e->loc,
                     "cannot infer the result type of iterator filter_map(); add a type annotation");
            }
            return finish(makeIteratorType(u));
        }
        if (name == "take" || name == "skip") {
            needArgs(1);
            arg(0, intT());
            return finish(makeIteratorType(T));
        }
        if (name == "zip") {
            needArgs(1);
            TypePtr ot = pruneType(arg(0));
            if (anyNever) return finish(unitT());
            if (ot->kind != TypeKind::Iterator || ot->args.empty()) {
                fail(e->loc, "zip() expects an Iterator, found " + typeToString(ot));
            }
            return finish(makeIteratorType(iterPairType(T, ot->args[0])));
        }
        if (name == "enumerate") {
            needArgs(0);
            return finish(makeIteratorType(indexedType(T)));
        }
        if (name == "chain") {
            needArgs(1);
            TypePtr ot = pruneType(arg(0));
            if (anyNever) return finish(unitT());
            if (ot->kind != TypeKind::Iterator || ot->args.empty()) {
                fail(e->loc, "chain() expects an Iterator, found " + typeToString(ot));
            }
            if (!unify(ot->args[0], T)) {
                fail(e->loc, "chain() requires matching element types: expected " +
                                 typeToString(T) + ", found " + typeToString(ot->args[0]));
            }
            return finish(makeIteratorType(T));
        }
        if (name == "rev" || name == "into_iter") {
            needArgs(0);
            return finish(makeIteratorType(T));
        }
        if (name == "collect") {
            needArgs(0);
            return finish(makeArrayType(T));
        }
        if (name == "count") {
            needArgs(0);
            return finish(intT());
        }
        if (name == "any" || name == "all") {
            needArgs(1);
            arg(0, makeFunctionType({T}, boolT()));
            return finish(boolT());
        }
        if (name == "find") {
            needArgs(1);
            arg(0, makeFunctionType({T}, boolT()));
            return finish(opt(T));
        }
        if (name == "fold" || name == "reduce") {
            needArgs(2);
            TypePtr U = freshTypeVar();
            constrainExpected(U);
            arg(0, U);
            arg(1, makeFunctionType({U, T}, U));
            if (anyNever) return finish(unitT());
            TypePtr u = pruneType(U);
            if (u->kind == TypeKind::TypeVar) {
                fail(e->loc, "cannot infer the result type of iterator " + name +
                                 "(); add a type annotation");
            }
            return finish(u);
        }
        if (name == "last") {
            needArgs(0);
            return finish(opt(T));
        }
        if (name == "nth") {
            needArgs(1);
            arg(0, intT());
            return finish(opt(T));
        }
        fail(e->loc, "Iterator has no method '" + name + "'");
    }

    if (isOptionType(rt)) {
        TypePtr T = rt->args[0];
        if (name == "is_some" || name == "is_none") { needArgs(0); return finish(boolT()); }
        if (name == "unwrap") { needArgs(0); return finish(T); }
        if (name == "unwrap_or") {
            needArgs(1);
            arg(0, T);
            return finish(T);
        }
        if (name == "expect") {
            needArgs(1);
            arg(0, strT());
            return finish(T);
        }
        if (name == "map") {
            needArgs(1);
            TypePtr U = freshTypeVar();
            constrainExpected(opt(U));
            arg(0, makeFunctionType({T}, U));
            if (anyNever) return finish(unitT());
            TypePtr u = pruneType(U);
            if (u->kind == TypeKind::TypeVar) {
                fail(e->loc, "cannot infer the result type of Option.map(); add a type annotation");
            }
            return finish(opt(u));
        }
        if (name == "and_then") {
            needArgs(1);
            TypePtr U = freshTypeVar();
            constrainExpected(opt(U));
            arg(0, makeFunctionType({T}, opt(U)));
            if (anyNever) return finish(unitT());
            TypePtr u = pruneType(U);
            if (u->kind == TypeKind::TypeVar) {
                fail(e->loc, "cannot infer the result type of Option.and_then(); add a type annotation");
            }
            return finish(opt(u));
        }
        fail(e->loc, "Option has no method '" + name + "'");
    }

    if (isResultType(rt)) {
        TypePtr T = rt->args[0];
        TypePtr E = rt->args[1];
        if (name == "is_ok" || name == "is_err") { needArgs(0); return finish(boolT()); }
        if (name == "unwrap") { needArgs(0); return finish(T); }
        if (name == "unwrap_err") { needArgs(0); return finish(E); }
        if (name == "unwrap_or") {
            needArgs(1);
            arg(0, T);
            return finish(T);
        }
        if (name == "expect") {
            needArgs(1);
            arg(0, strT());
            return finish(T);
        }
        if (name == "map") {
            needArgs(1);
            TypePtr U = freshTypeVar();
            constrainExpected(res(U, E));
            arg(0, makeFunctionType({T}, U));
            if (anyNever) return finish(unitT());
            TypePtr u = pruneType(U);
            if (u->kind == TypeKind::TypeVar) {
                fail(e->loc, "cannot infer the result type of Result.map(); add a type annotation");
            }
            return finish(res(u, E));
        }
        if (name == "map_err") {
            needArgs(1);
            TypePtr F = freshTypeVar();
            constrainExpected(res(T, F));
            arg(0, makeFunctionType({E}, F));
            if (anyNever) return finish(unitT());
            TypePtr f = pruneType(F);
            if (f->kind == TypeKind::TypeVar) {
                fail(e->loc, "cannot infer the result error type of Result.map_err(); add a type annotation");
            }
            return finish(res(T, f));
        }
        fail(e->loc, "Result has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Channel) {
        TypePtr T = rt->args[0];
        if (name == "send") {
            needArgs(1);
            arg(0, T);
            return finish(unitT());
        }
        if (name == "try_send") {
            needArgs(1);
            arg(0, T);
            return finish(boolT());
        }
        if (name == "recv") { needArgs(0); return finish(T); }
        if (name == "try_recv") { needArgs(0); return finish(opt(T)); }
        if (name == "close") { needArgs(0); return finish(unitT()); }
        if (name == "is_closed" || name == "is_empty") {
            needArgs(0);
            return finish(boolT());
        }
        if (name == "len") { needArgs(0); return finish(intT()); }
        fail(e->loc, "Channel has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::JoinHandle) {
        if (name == "join") { needArgs(0); return finish(unitT()); }
        fail(e->loc, "JoinHandle has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Mutex) {
        TypePtr T = rt->args[0];
        if (name == "lock") { needArgs(0); return finish(makeMutexGuardType(T)); }
        if (name == "try_lock") { needArgs(0); return finish(opt(makeMutexGuardType(T))); }
        if (name == "with") {
            needArgs(1);
            arg(0, makeFunctionType({T}, T));
            return finish(T);
        }
        fail(e->loc, "Mutex has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::MutexGuard) {
        TypePtr T = rt->args[0];
        if (name == "get") { needArgs(0); return finish(T); }
        if (name == "set") {
            needArgs(1);
            requireMutable();
            arg(0, T);
            return finish(unitT());
        }
        if (name == "unlock") { needArgs(0); return finish(unitT()); }
        fail(e->loc, "MutexGuard has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::RwLock) {
        TypePtr T = rt->args[0];
        if (name == "read") { needArgs(0); return finish(makeRwReadGuardType(T)); }
        if (name == "write") { needArgs(0); return finish(makeRwWriteGuardType(T)); }
        if (name == "try_read") { needArgs(0); return finish(opt(makeRwReadGuardType(T))); }
        if (name == "try_write") { needArgs(0); return finish(opt(makeRwWriteGuardType(T))); }
        fail(e->loc, "RwLock has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::RwReadGuard) {
        TypePtr T = rt->args[0];
        if (name == "get") { needArgs(0); return finish(T); }
        if (name == "unlock") { needArgs(0); return finish(unitT()); }
        fail(e->loc, "RwReadGuard has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::RwWriteGuard) {
        TypePtr T = rt->args[0];
        if (name == "get") { needArgs(0); return finish(T); }
        if (name == "set") {
            needArgs(1);
            requireMutable();
            arg(0, T);
            return finish(unitT());
        }
        if (name == "unlock") { needArgs(0); return finish(unitT()); }
        fail(e->loc, "RwWriteGuard has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Condvar) {
        if (name == "wait") {
            needArgs(1);
            TypePtr gt = arg(0);
            if (gt->kind != TypeKind::MutexGuard || gt->args.size() != 1) {
                fail(e->args[0]->loc, "Condvar.wait expects a MutexGuard, found " +
                                          typeToString(gt));
            }
            return finish(makeMutexGuardType(gt->args[0]));
        }
        if (name == "notify_one" || name == "notify_all") {
            needArgs(0);
            return finish(unitT());
        }
        fail(e->loc, "Condvar has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Once) {
        if (name == "call_once") {
            needArgs(1);
            arg(0, makeFunctionType({}, unitT()));
            return finish(unitT());
        }
        if (name == "is_done") { needArgs(0); return finish(boolT()); }
        fail(e->loc, "Once has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Int) {
        if (name == "abs") { needArgs(0); return finish(intT()); }
        if (name == "to_float") { needArgs(0); return finish(floatT()); }
        if (name == "to_string") { needArgs(0); return finish(strT()); }
        fail(e->loc, "Int has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Float) {
        if (name == "abs" || name == "sqrt" || name == "floor" || name == "ceil" ||
            name == "round" || name == "sin" || name == "cos" || name == "tan" ||
            name == "log" || name == "exp") {
            needArgs(0);
            return finish(floatT());
        }
        if (name == "pow") {
            needArgs(1);
            arg(0, floatT());
            return finish(floatT());
        }
        if (name == "to_int") { needArgs(0); return finish(intT()); }
        if (name == "to_string") { needArgs(0); return finish(strT()); }
        fail(e->loc, "Float has no method '" + name + "'");
    }

    if (rt->kind == TypeKind::Bool) {
        if (name == "to_string") { needArgs(0); return finish(strT()); }
        if (name == "to_int") { needArgs(0); return finish(intT()); }
        fail(e->loc, "Bool has no method '" + name + "'");
    }

    fail(e->loc, "no builtin method '" + name + "' on type '" + typeToString(rt) + "'");
}
