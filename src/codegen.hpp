#pragma once

#include "sema.hpp"

class Codegen {
public:
    Codegen(Program& program, SemaResult& sema,
            const std::vector<std::string>& ffiIncludes = {});
    std::string generate(bool testMode);

private:
    Program& prog_;
    SemaResult& sem_;
    std::ostringstream out_;
    int tmp_counter_ = 0;
    std::vector<TypePtr> ret_stack_;
    bool test_mode_ = false;
    std::vector<std::string> ffi_includes_;

    std::unordered_map<void*, int> type_state_;
    std::vector<void*> type_order_;

    // Naming helpers
    static std::string cppVar(const std::string& name) { return "h_l_" + name; }
    static std::string cppField(const std::string& name) { return "h_f_" + name; }
    static std::string cppFn(const std::string& name) { return "h_fn_" + name; }
    static std::string cppStruct(const std::string& name) { return "h_struct_" + name; }
    static std::string cppEnum(const std::string& name) { return "h_enum_" + name; }
    static std::string cppConst(const std::string& name) { return "h_const_" + name; }
    static std::string cppTrait(const std::string& name) { return "h_trait_" + name; }
    static std::string cppMethodFn(const std::string& typeName, const std::string& method) {
        return "h_m_" + typeName + "_" + method;
    }
    static std::string cppTraitImplFn(const std::string& traitName, const std::string& typeName,
                                      const std::string& method) {
        return "h_traitimpl_" + traitName + "_" + typeName + "_" + method;
    }
    static std::string cppTraitDispatchMethod(const std::string& method) {
        return "h_m_" + method;
    }
    std::string implTypeName(ImplInfo* impl) const;
    std::string templateHeader(int count) const;
    std::string templateArgNames(int count) const;
    std::string templateArgs(const std::vector<TypePtr>& args) const;
    std::string newTmp() { return "h_tmp_" + std::to_string(tmp_counter_++); }

    // Types
    std::string cppType(const TypePtr& t) const;
    bool byValueParam(const TypePtr& t) const;
    std::string cppParamType(const TypePtr& t) const;
    std::string cppParamDecl(const std::string& name, const TypePtr& t) const;
    std::string cppStringLiteral(const std::string& s) const;
    std::string cppFloatLiteral(double v) const;
    std::string cppIntLiteral(int64_t v) const;
    std::string currentRetCpp() const;

    // Type ordering and declarations
    void computeTypeOrder();
    void collectTypeDeps(const TypePtr& t, std::vector<void*>& out) const;
    void dfsType(void* node);
    void emitForwardDeclarations();
    void emitTypeDefinitions();
    void emitTypeOperators();
    void emitTraitDispatchPrimary();
    void emitPrototypes();
    void emitConsts();
    void emitTraitDispatchSpecializations();
    void emitExternWrappers();
    void emitDefinitions();
    void emitTestFunctions();
    void emitMain();

    // Signatures
    std::string paramList(const std::vector<Param>& params, const std::vector<TypePtr>& types) const;
    void emitTopFnPrototype(FnDecl* fn);
    void emitMethodPrototype(ImplInfo* impl, MethodInfo* method, bool traitImpl);
    void emitTraitSpec(ImplInfo* impl);
    void emitTopFnDefinition(FnDecl* fn);
    void emitMethodDefinition(ImplInfo* impl, MethodInfo* method, bool traitImpl);
    void emitFunctionBody(const BlockPtr& body, const TypePtr& ret, std::ostream& os);

    // Statements and expressions
    void emitStmt(const StmtPtr& s, std::ostream& os);
    void emitBlockStatements(const BlockPtr& b, std::ostream& os);
    void emitBlockIntoResult(const BlockPtr& b, const std::string& resultVar, std::ostream& os);
    std::string expr(const ExprPtr& e);
    std::string blockExpr(const ExprPtr& e);
    std::string ifExpr(const ExprPtr& e);
    std::string matchExpr(const ExprPtr& e);
    std::string lambdaExpr(const ExprPtr& e);
    std::string tryExpr(const ExprPtr& e);
    std::string assignExpr(const ExprPtr& e);
    std::string callExpr(const ExprPtr& e);
    std::string methodCallExpr(const ExprPtr& e);
    std::string builtinCall(const ExprPtr& e, const std::string& name);
    std::string builtinMethod(const ExprPtr& e, const std::string& name);
    std::string structInitExpr(const ExprPtr& e);
    std::string lvalue(const ExprPtr& e);
    std::string divergeArgs(const std::string& prefix, const std::vector<ExprPtr>& args);
    bool anyArgNever(const std::vector<ExprPtr>& args) const;
    std::string enumCtorExpr(const ExprPtr& e);

    // Patterns
    std::string patternCondition(const PatternPtr& p, const std::string& valueExpr) const;
    void collectPatternBindings(const PatternPtr& p, const std::string& valueExpr,
                                std::vector<std::string>& out) const;
    std::string enumFieldExpr(const PatternPtr& parent, int index,
                              const std::string& parentExpr) const;
    std::string variantWrapperType(const TypePtr& enumType, const std::string& variant) const;
};
