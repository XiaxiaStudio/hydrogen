#include "codegen.hpp"

#include <iomanip>
#include <limits>
#include <set>

Codegen::Codegen(Program& program, SemaResult& sema,
                 const std::vector<std::string>& ffiIncludes)
    : prog_(program), sem_(sema), ffi_includes_(ffiIncludes) {}

static std::string joinCpp(const std::vector<std::string>& items);

// ---------------------------------------------------------------------------
// Names and type mapping
// ---------------------------------------------------------------------------

std::string Codegen::implTypeName(ImplInfo* impl) const {
    if (impl->sdef) return impl->sdef->name;
    if (impl->edef) return impl->edef->name;
    TypePtr t = pruneType(impl->target);
    switch (t->kind) {
        case TypeKind::Int: return "Int";
        case TypeKind::Float: return "Float";
        case TypeKind::Bool: return "Bool";
        case TypeKind::String: return "String";
        default: return "Unknown";
    }
}

std::string Codegen::templateHeader(int count) const {
    if (count <= 0) return "";
    std::string s = "template <";
    for (int i = 0; i < count; ++i) {
        if (i) s += ", ";
        s += "class H_T" + std::to_string(i);
    }
    s += ">\n";
    return s;
}

std::string Codegen::templateArgNames(int count) const {
    if (count <= 0) return "";
    std::string s = "<";
    for (int i = 0; i < count; ++i) {
        if (i) s += ", ";
        s += "H_T" + std::to_string(i);
    }
    s += ">";
    return s;
}

std::string Codegen::templateArgs(const std::vector<TypePtr>& args) const {
    if (args.empty()) return "";
    std::string s = "<";
    for (size_t i = 0; i < args.size(); ++i) {
        if (i) s += ", ";
        s += cppType(args[i]);
    }
    s += ">";
    return s;
}

std::string Codegen::cppType(const TypePtr& tIn) const {
    TypePtr t = pruneType(tIn);
    if (!t) throw CompileError(SourceLoc{}, "internal error: missing type in code generation");
    switch (t->kind) {
        case TypeKind::Int: return "int64_t";
        case TypeKind::Float: return "double";
        case TypeKind::Bool: return "bool";
        case TypeKind::String: return "std::string";
        case TypeKind::Unit: return "h::Unit";
        case TypeKind::Never: return "h::Bottom";
        case TypeKind::Array:
            return "std::vector<" + cppType(t->args[0]) + ">";
        case TypeKind::Channel:
            return "h::Channel<" + cppType(t->args[0]) + ">";
        case TypeKind::JoinHandle:
            return "h::JoinHandle";
        case TypeKind::Json:
            return "h::Json";
        case TypeKind::Map:
            return "std::unordered_map<" + cppType(t->args[0]) + ", " + cppType(t->args[1]) + ">";
        case TypeKind::Struct:
            return cppStruct(t->sdef->name) + (t->args.empty() ? "" : templateArgs(t->args));
        case TypeKind::Enum:
            if (t->edef && t->edef->builtin) {
                if (t->edef->name == "Option") return "h::Option<" + cppType(t->args[0]) + ">";
                if (t->edef->name == "Result") {
                    return "h::Result<" + cppType(t->args[0]) + ", " + cppType(t->args[1]) + ">";
                }
            }
            return cppEnum(t->edef->name) + (t->args.empty() ? "" : templateArgs(t->args));
        case TypeKind::Function: {
            std::string s = "std::function<" + cppType(t->ret) + "(";
            for (size_t i = 0; i < t->args.size(); ++i) {
                if (i) s += ", ";
                s += cppType(t->args[i]);
            }
            s += ")>";
            return s;
        }
        case TypeKind::TypeParam:
            return "H_T" + std::to_string(t->index);
        case TypeKind::TypeVar:
            throw CompileError(SourceLoc{},
                               "internal error: unresolved type variable during code generation");
        case TypeKind::Range:
            throw CompileError(SourceLoc{}, "internal error: Range type cannot be materialized");
    }
    throw CompileError(SourceLoc{}, "internal error: unknown type in code generation");
}

bool Codegen::byValueParam(const TypePtr& tIn) const {
    TypePtr t = pruneType(tIn);
    return t->kind == TypeKind::Int || t->kind == TypeKind::Float ||
           t->kind == TypeKind::Bool || t->kind == TypeKind::Unit ||
           t->kind == TypeKind::Channel || t->kind == TypeKind::JoinHandle;
}

std::string Codegen::cppParamType(const TypePtr& t) const {
    std::string base = cppType(t);
    if (byValueParam(t)) return base;
    return "const " + base + "&";
}

std::string Codegen::cppParamDecl(const std::string& name, const TypePtr& t) const {
    return cppParamType(t) + " " + cppVar(name);
}

std::string Codegen::currentRetCpp() const {
    if (ret_stack_.empty()) throw CompileError(SourceLoc{}, "internal error: no return context");
    return cppType(ret_stack_.back());
}

std::string Codegen::cppStringLiteral(const std::string& s) const {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 32 || c >= 127) {
                    out += '\\';
                    out += static_cast<char>('0' + ((c >> 6) & 7));
                    out += static_cast<char>('0' + ((c >> 3) & 7));
                    out += static_cast<char>('0' + (c & 7));
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    out += "\"";
    return out;
}

std::string Codegen::cppFloatLiteral(double v) const {
    std::ostringstream os;
    os << std::setprecision(17) << v;
    std::string s = os.str();
    if (s.find('.') == std::string::npos && s.find('e') == std::string::npos &&
        s.find('E') == std::string::npos) {
        s += ".0";
    }
    return s;
}

std::string Codegen::cppIntLiteral(int64_t v) const {
    if (v == std::numeric_limits<int64_t>::min()) {
        return "std::numeric_limits<int64_t>::min()";
    }
    if (v < 0) {
        return "(-INT64_C(" + std::to_string(-(v + 1)) + ") - INT64_C(1))";
    }
    return "INT64_C(" + std::to_string(v) + ")";
}

// ---------------------------------------------------------------------------
// Type dependency ordering
// ---------------------------------------------------------------------------

void Codegen::collectTypeDeps(const TypePtr& tIn, std::vector<void*>& out) const {
    TypePtr t = pruneType(tIn);
    if (!t) return;
    if (t->kind == TypeKind::Struct) {
        if (t->sdef) out.push_back(t->sdef);
    } else if (t->kind == TypeKind::Enum) {
        if (t->edef && !t->edef->builtin) out.push_back(t->edef);
    }
    for (auto& a : t->args) collectTypeDeps(a, out);
    if (t->kind == TypeKind::Function) collectTypeDeps(t->ret, out);
}

void Codegen::dfsType(void* node) {
    int& st = type_state_[node];
    if (st == 2) return;
    if (st == 1) throw CompileError(SourceLoc{}, "internal error: recursive type reached codegen");
    st = 1;
    std::vector<void*> deps;
    for (auto& sp : prog_.structs) {
        if (static_cast<void*>(sp.get()) == node) {
            for (auto& ft : sp->resolved_field_types) collectTypeDeps(ft, deps);
        }
    }
    for (auto& ep : prog_.enums) {
        if (static_cast<void*>(ep.get()) == node) {
            for (auto& v : ep->variants) {
                for (auto& ft : v.resolved_types) collectTypeDeps(ft, deps);
            }
        }
    }
    for (void* d : deps) {
        if (d != node) dfsType(d);
    }
    st = 2;
    type_order_.push_back(node);
}

void Codegen::computeTypeOrder() {
    type_state_.clear();
    type_order_.clear();
    for (auto& sp : prog_.structs) dfsType(sp.get());
    for (auto& ep : prog_.enums) dfsType(ep.get());
}

void Codegen::emitForwardDeclarations() {
    for (auto& sp : prog_.structs) {
        StructDecl* d = sp.get();
        out_ << templateHeader(d->type_param_count) << "struct " << cppStruct(d->name) << ";\n";
    }
    for (auto& ep : prog_.enums) {
        EnumDecl* d = ep.get();
        out_ << templateHeader(d->type_param_count) << "struct " << cppEnum(d->name) << ";\n";
    }
    out_ << "\n";
}

void Codegen::emitTypeDefinitions() {
    for (void* node : type_order_) {
        StructDecl* sd = nullptr;
        EnumDecl* ed = nullptr;
        for (auto& sp : prog_.structs) if (static_cast<void*>(sp.get()) == node) sd = sp.get();
        for (auto& ep : prog_.enums) if (static_cast<void*>(ep.get()) == node) ed = ep.get();
        if (sd) {
            out_ << templateHeader(sd->type_param_count);
            out_ << "struct " << cppStruct(sd->name) << " {\n";
            for (size_t i = 0; i < sd->fields.size(); ++i) {
                out_ << "  " << cppType(sd->resolved_field_types[i]) << " "
                     << cppField(sd->fields[i].name) << ";\n";
            }
            out_ << "  bool operator==(const " << cppStruct(sd->name)
                 << "&) const = default;\n";
            out_ << "};\n\n";
        }
        if (ed) {
            out_ << templateHeader(ed->type_param_count);
            std::string self = cppEnum(ed->name) + templateArgNames(ed->type_param_count);
            out_ << "struct " << cppEnum(ed->name) << " {\n";
            for (auto& v : ed->variants) {
                out_ << "  struct h_v_" << v.name << "_t {\n";
                for (size_t i = 0; i < v.resolved_types.size(); ++i) {
                    out_ << "    " << cppType(v.resolved_types[i]) << " _" << i << ";\n";
                }
                out_ << "    bool operator==(const h_v_" << v.name
                     << "_t&) const = default;\n";
                out_ << "  };\n";
            }
            out_ << "  using Variant = std::variant<";
            for (size_t i = 0; i < ed->variants.size(); ++i) {
                if (i) out_ << ", ";
                out_ << "h_v_" << ed->variants[i].name << "_t";
            }
            out_ << ">;\n";
            out_ << "  Variant v;\n";
            for (auto& v : ed->variants) {
                out_ << "  static " << self << " h_make_" << v.name << "(";
                for (size_t i = 0; i < v.resolved_types.size(); ++i) {
                    if (i) out_ << ", ";
                    out_ << cppType(v.resolved_types[i]) << " _" << i;
                }
                out_ << ") {\n";
                out_ << "    return " << self << "{h_v_" << v.name << "_t{";
                for (size_t i = 0; i < v.resolved_types.size(); ++i) {
                    if (i) out_ << ", ";
                    out_ << "std::move(_" << i << ")";
                }
                out_ << "}};\n  }\n";
            }
            out_ << "  bool operator==(const " << cppEnum(ed->name)
                 << "&) const = default;\n";
            out_ << "};\n\n";
        }
    }
}

void Codegen::emitTypeOperators() {
    for (auto& sp : prog_.structs) {
        StructDecl* d = sp.get();
        std::string self = cppStruct(d->name) + templateArgNames(d->type_param_count);
        out_ << templateHeader(d->type_param_count);
        out_ << "std::ostream& operator<<(std::ostream& os, const " << self << "& v) {\n";
        out_ << "  os << " << cppStringLiteral(d->name + " {");
        for (size_t i = 0; i < d->fields.size(); ++i) {
            out_ << ";\n  os << " << cppStringLiteral(std::string(i ? ", " : " ") + d->fields[i].name + ": ");
            out_ << ";\n  h::print_one(os, v." << cppField(d->fields[i].name) << ")";
        }
        if (!d->fields.empty()) out_ << ";\n  os << \" }\"";
        else out_ << " << \"}\"";
        out_ << ";\n  return os;\n}\n\n";
    }
    for (auto& ep : prog_.enums) {
        EnumDecl* d = ep.get();
        std::string self = cppEnum(d->name) + templateArgNames(d->type_param_count);
        out_ << templateHeader(d->type_param_count);
        out_ << "std::ostream& operator<<(std::ostream& os, const " << self << "& x) {\n";
        out_ << "  using H_E = " << self << ";\n";
        for (size_t vi = 0; vi < d->variants.size(); ++vi) {
            auto& v = d->variants[vi];
            out_ << (vi == 0 ? "  if (" : "  else if (");
            out_ << "std::holds_alternative<typename H_E::h_v_" << v.name
                 << "_t>(x.v)) {\n";
            out_ << "    const auto& v = std::get<typename H_E::h_v_" << v.name
                 << "_t>(x.v);\n";
            if (v.resolved_types.empty()) {
                out_ << "    os << " << cppStringLiteral(v.name) << ";\n";
            } else {
                out_ << "    os << " << cppStringLiteral(v.name + "(");
                for (size_t i = 0; i < v.resolved_types.size(); ++i) {
                    if (i) out_ << ";\n    os << \", \"";
                    out_ << ";\n    h::print_one(os, v._" << i << ")";
                }
                out_ << ";\n    os << \")\";\n";
            }
            out_ << "  }";
            if (vi + 1 == d->variants.size()) out_ << "\n";
        }
        if (d->variants.size() > 1) out_ << "  else {\n    os << \"?\";\n  }\n";
        out_ << "  return os;\n}\n\n";
    }
}

void Codegen::emitTraitDispatchPrimary() {
    for (auto& tp : prog_.traits) {
        TraitDecl* t = tp.get();
        out_ << "template <class H_Self>\nstruct " << cppTrait(t->name) << ";\n";
    }
    out_ << "\n";
}

// ---------------------------------------------------------------------------
// Signatures and prototypes
// ---------------------------------------------------------------------------

std::string Codegen::paramList(const std::vector<Param>& params,
                               const std::vector<TypePtr>& types) const {
    std::string s = "(";
    for (size_t i = 0; i < params.size(); ++i) {
        if (i) s += ", ";
        s += cppParamDecl(params[i].name, types[i]);
    }
    s += ")";
    return s;
}

void Codegen::emitTopFnPrototype(FnDecl* fn) {
    out_ << templateHeader(fn->type_param_count);
    out_ << cppType(fn->resolved_ret) << " " << cppFn(fn->name)
         << paramList(fn->params, fn->resolved_params) << ";\n";
}

void Codegen::emitMethodPrototype(ImplInfo* impl, MethodInfo* method, bool traitImpl) {
    out_ << templateHeader(impl->type_param_count + static_cast<int>(method->method_type_params.size()));
    std::string name = traitImpl
                           ? cppTraitImplFn(impl->trait->name, implTypeName(impl), method->name)
                           : cppMethodFn(implTypeName(impl), method->name);
    out_ << cppType(method->ret_type) << " " << name
         << paramList(method->params, method->param_types) << ";\n";
}

void Codegen::emitPrototypes() {
    for (FnDecl* fn : sem_.top_functions) emitTopFnPrototype(fn);
    out_ << "\n";
    for (auto& ip : sem_.impls) {
        ImplInfo* impl = ip.get();
        for (auto& m : impl->methods) {
            emitMethodPrototype(impl, &m, impl->is_trait);
        }
    }
    for (ConstDecl* c : sem_.const_order) {
        out_ << "const " << cppType(c->resolved_type) << "& " << cppConst(c->name) << "();\n";
    }
    out_ << "\n";
}

void Codegen::emitTraitSpec(ImplInfo* impl) {
    std::string target = cppType(impl->target);
    if (impl->type_param_count == 0) out_ << "template <>\n";
    else out_ << templateHeader(impl->type_param_count);
    out_ << "struct " << cppTrait(impl->trait->name) << "<" << target << "> {\n";
    for (auto& m : impl->methods) {
        std::string implFn = cppTraitImplFn(impl->trait->name, implTypeName(impl), m.name);
        out_ << "  static " << cppType(m.ret_type) << " " << cppTraitDispatchMethod(m.name)
             << paramList(m.params, m.param_types) << " {\n";
        out_ << "    return " << implFn << templateArgNames(impl->type_param_count) << "(";
        for (size_t i = 0; i < m.params.size(); ++i) {
            if (i) out_ << ", ";
            out_ << cppVar(m.params[i].name);
        }
        out_ << ");\n  }\n";
    }
    out_ << "};\n\n";
}

void Codegen::emitTraitDispatchSpecializations() {
    for (ImplInfo* impl : sem_.trait_impls) emitTraitSpec(impl);
}

void Codegen::emitExternWrappers() {
    for (FnDecl* fn : sem_.top_functions) {
        if (!fn->is_extern) continue;
        TypePtr rt = pruneType(fn->resolved_ret);
        out_ << cppType(fn->resolved_ret) << " " << cppFn(fn->name)
             << paramList(fn->params, fn->resolved_params) << " {\n";
        std::vector<std::string> callArgs;
        for (size_t i = 0; i < fn->params.size(); ++i) {
            TypePtr pt = pruneType(fn->resolved_params[i]);
            std::string arg = cppVar(fn->params[i].name);
            if (pt->kind == TypeKind::String) arg += ".c_str()";
            callArgs.push_back(arg);
        }
        std::string call = fn->name + "(" + joinCpp(callArgs) + ")";
        if (rt->kind == TypeKind::Unit) {
            out_ << "  " << call << ";\n";
            out_ << "  return h::Unit{};\n";
        } else if (rt->kind == TypeKind::String) {
            out_ << "  const char* h_result = " << call << ";\n";
            out_ << "  return h_result ? std::string(h_result) : std::string();\n";
        } else if (rt->kind == TypeKind::Bool) {
            out_ << "  return static_cast<bool>(" << call << ");\n";
        } else if (rt->kind == TypeKind::Float) {
            out_ << "  return static_cast<double>(" << call << ");\n";
        } else {
            out_ << "  return static_cast<int64_t>(" << call << ");\n";
        }
        out_ << "}\n\n";
    }
}

void Codegen::emitConsts() {
    for (ConstDecl* c : sem_.const_order) {
        out_ << "const " << cppType(c->resolved_type) << "& " << cppConst(c->name) << "() {\n";
        out_ << "  static const " << cppType(c->resolved_type) << " h_value = " << expr(c->value)
             << ";\n";
        out_ << "  return h_value;\n";
        out_ << "}\n";
    }
    out_ << "\n";
}

// ---------------------------------------------------------------------------
// Function and method definitions
// ---------------------------------------------------------------------------

void Codegen::emitFunctionBody(const BlockPtr& body, const TypePtr& ret, std::ostream& os) {
    ret_stack_.push_back(ret);
    emitBlockStatements(body, os);
    if (body->tail) {
        os << "  return " << expr(body->tail) << ";\n";
    } else if (pruneType(ret)->kind == TypeKind::Unit) {
        os << "  return h::Unit{};\n";
    } else {
        os << "  return h::unreachable_bottom();\n";
    }
    ret_stack_.pop_back();
}

void Codegen::emitTopFnDefinition(FnDecl* fn) {
    out_ << templateHeader(fn->type_param_count);
    out_ << cppType(fn->resolved_ret) << " " << cppFn(fn->name)
         << paramList(fn->params, fn->resolved_params) << " {\n";
    emitFunctionBody(fn->body, fn->resolved_ret, out_);
    out_ << "}\n\n";
}

void Codegen::emitMethodDefinition(ImplInfo* impl, MethodInfo* method, bool traitImpl) {
    out_ << templateHeader(impl->type_param_count + static_cast<int>(method->method_type_params.size()));
    std::string name = traitImpl
                           ? cppTraitImplFn(impl->trait->name, implTypeName(impl), method->name)
                           : cppMethodFn(implTypeName(impl), method->name);
    out_ << cppType(method->ret_type) << " " << name
         << paramList(method->params, method->param_types) << " {\n";
    emitFunctionBody(method->decl->body, method->ret_type, out_);
    out_ << "}\n\n";
}

void Codegen::emitDefinitions() {
    for (FnDecl* fn : sem_.top_functions) {
        if (fn->is_extern) continue;
        emitTopFnDefinition(fn);
    }
    for (auto& ip : sem_.impls) {
        ImplInfo* impl = ip.get();
        for (auto& m : impl->methods) {
            emitMethodDefinition(impl, &m, impl->is_trait);
        }
    }
}

void Codegen::emitTestFunctions() {
    for (TestDecl* t : sem_.tests) {
        out_ << "h::Unit h_test_" << t->index << "() {\n";
        emitFunctionBody(t->body, makePrimType(TypeKind::Unit), out_);
        out_ << "}\n\n";
    }
}

void Codegen::emitMain() {
    if (test_mode_) {
        out_ << "int main(int argc, char** argv) {\n";
        out_ << "  h::init(argc, argv);\n";
        out_ << "  int failed = 0;\n";
        if (sem_.tests.empty()) {
            out_ << "  std::cout << \"no tests found\\n\";\n  return 0;\n";
        } else {
            for (TestDecl* t : sem_.tests) {
                out_ << "  try {\n";
                out_ << "    h_test_" << t->index << "();\n";
                out_ << "    std::cout << \"test \" << " << cppStringLiteral(t->name)
                     << " << \" ... ok\\n\";\n";
                out_ << "  } catch (const h::PanicError& e) {\n";
                out_ << "    std::cerr << \"test \" << " << cppStringLiteral(t->name)
                     << " << \" ... FAILED: \" << e.what() << \"\\n\";\n";
                out_ << "    ++failed;\n";
                out_ << "  } catch (const std::exception& e) {\n";
                out_ << "    std::cerr << \"test \" << " << cppStringLiteral(t->name)
                     << " << \" ... FAILED (exception): \" << e.what() << \"\\n\";\n";
                out_ << "    ++failed;\n";
                out_ << "  }\n";
            }
            out_ << "  std::cout << (" << sem_.tests.size() << " - failed) << \" passed, \" << failed << \" failed\\n\";\n";
            out_ << "  return failed ? 1 : 0;\n";
        }
        out_ << "}\n";
        return;
    }

    auto it = sem_.functions.find("main");
    if (it == sem_.functions.end()) {
        SourceLoc loc;
        if (!prog_.files.empty()) loc = SourceLoc{prog_.files[0], 1, 1};
        throw CompileError(loc, "no main function found (add 'fn main() { ... }')");
    }
    FnDecl* mainFn = it->second;
    TypePtr rt = pruneType(mainFn->resolved_ret);
    out_ << "int main(int argc, char** argv) {\n";
    out_ << "  h::init(argc, argv);\n";
    out_ << "  try {\n";
    if (rt->kind == TypeKind::Int) {
        out_ << "    auto h_result = " << cppFn("main") << "();\n";
        out_ << "    return static_cast<int>(h_result);\n";
    } else {
        out_ << "    " << cppFn("main") << "();\n";
        out_ << "    return 0;\n";
    }
    out_ << "  } catch (const h::PanicError& e) {\n";
    out_ << "    std::cerr << \"panic: \" << e.what() << \"\\n\";\n";
    out_ << "    return 101;\n";
    out_ << "  } catch (const std::exception& e) {\n";
    out_ << "    std::cerr << \"unhandled exception: \" << e.what() << \"\\n\";\n";
    out_ << "    return 102;\n";
    out_ << "  }\n";
    out_ << "}\n";
}

std::string Codegen::generate(bool testMode) {
    test_mode_ = testMode;
    FnDecl* firstExtern = nullptr;
    for (FnDecl* fn : sem_.top_functions) {
        if (fn->is_extern) { firstExtern = fn; break; }
    }
    if (firstExtern && ffi_includes_.empty()) {
        throw CompileError(firstExtern->loc,
                           "extern function '" + firstExtern->name +
                               "' requires at least one header (use --include <header> or [ffi] "
                               "includes in hydrogen.toml)");
    }
    computeTypeOrder();
    out_.str("");
    out_.clear();
    out_ << "// Generated by the Hydrogen compiler. Do not edit.\n";
    out_ << "#include \"h_runtime.hpp\"\n\n";
    for (auto& inc : ffi_includes_) {
        std::string h = inc;
        if (!h.empty() && h.front() == '<' && h.back() == '>') h = h.substr(1, h.size() - 2);
        if (!h.empty() && h.front() == '"' && h.back() == '"') h = h.substr(1, h.size() - 2);
        out_ << "#include <" << h << ">\n";
    }
    if (!ffi_includes_.empty()) out_ << "\n";
    emitForwardDeclarations();
    emitTypeDefinitions();
    emitTypeOperators();
    emitTraitDispatchPrimary();
    emitPrototypes();
    emitTraitDispatchSpecializations();
    emitExternWrappers();
    emitConsts();
    emitDefinitions();
    emitTestFunctions();
    emitMain();
    return out_.str();
}

// ---------------------------------------------------------------------------
// Statements
// ---------------------------------------------------------------------------

void Codegen::emitBlockStatements(const BlockPtr& b, std::ostream& os) {
    for (auto& s : b->stmts) emitStmt(s, os);
}

void Codegen::emitBlockIntoResult(const BlockPtr& b, const std::string& resultVar,
                                  std::ostream& os) {
    emitBlockStatements(b, os);
    TypePtr bt = pruneType(b->type);
    if (b->tail) {
        if (bt->kind == TypeKind::Never) {
            os << "  " << expr(b->tail) << ";\n";
        } else {
            os << "  " << resultVar << " = " << expr(b->tail) << ";\n";
        }
    } else if (bt->kind == TypeKind::Unit) {
        os << "  " << resultVar << " = h::Unit{};\n";
    }
}

void Codegen::emitStmt(const StmtPtr& s, std::ostream& os) {
    switch (s->kind) {
        case Stmt::Kind::Let:
        case Stmt::Kind::Var: {
            os << "  " << (s->kind == Stmt::Kind::Let ? "const " : "")
               << cppType(s->resolved_type) << " " << cppVar(s->name) << " = "
               << expr(s->expr) << ";\n";
            break;
        }
        case Stmt::Kind::Expr: {
            os << "  " << expr(s->expr) << ";\n";
            break;
        }
        case Stmt::Kind::Assign: {
            break;
        }
        case Stmt::Kind::Return: {
            if (s->expr) os << "  return " << expr(s->expr) << ";\n";
            else os << "  return h::Unit{};\n";
            break;
        }
        case Stmt::Kind::Break: {
            os << "  break;\n";
            break;
        }
        case Stmt::Kind::Continue: {
            os << "  continue;\n";
            break;
        }
        case Stmt::Kind::While: {
            os << "  while (" << expr(s->expr) << ") {\n";
            emitBlockStatements(s->block, os);
            if (s->block->tail) os << "    " << expr(s->block->tail) << ";\n";
            os << "  }\n";
            break;
        }
        case Stmt::Kind::For: {
            if (s->iter_expr && s->iter_expr->kind == Expr::Kind::Range) {
                std::string ts = newTmp();
                std::string te = newTmp();
                os << "  {\n";
                os << "    int64_t " << ts << " = " << expr(s->iter_expr->a) << ";\n";
                os << "    int64_t " << te << " = " << expr(s->iter_expr->b) << ";\n";
                os << "    for (int64_t " << cppVar(s->iter_name) << " = " << ts << "; "
                   << cppVar(s->iter_name) << (s->iter_expr->inclusive ? " <= " : " < ")
                   << te << "; ++" << cppVar(s->iter_name) << ") {\n";
                emitBlockStatements(s->block, os);
                if (s->block->tail) os << "      " << expr(s->block->tail) << ";\n";
                os << "    }\n  }\n";
            } else {
                TypePtr it = pruneType(s->iter_expr->type);
                if (it->kind == TypeKind::Array) {
                    os << "  for (const auto& " << cppVar(s->iter_name) << " : "
                       << expr(s->iter_expr) << ") {\n";
                    emitBlockStatements(s->block, os);
                    if (s->block->tail) os << "    " << expr(s->block->tail) << ";\n";
                    os << "  }\n";
                } else if (it->kind == TypeKind::String) {
                    std::string ts = newTmp();
                    std::string ti = newTmp();
                    os << "  {\n";
                    os << "    const auto& " << ts << " = " << expr(s->iter_expr) << ";\n";
                    os << "    for (size_t " << ti << " = 0; " << ti << " < " << ts
                       << ".size(); ++" << ti << ") {\n";
                    os << "      const std::string " << cppVar(s->iter_name)
                       << " = h::str_at(" << ts << ", static_cast<int64_t>(" << ti << "));\n";
                    emitBlockStatements(s->block, os);
                    if (s->block->tail) os << "      " << expr(s->block->tail) << ";\n";
                    os << "    }\n  }\n";
                } else {
                    throw CompileError(s->loc, "internal error: unsupported for-loop iterable");
                }
            }
            break;
        }
        case Stmt::Kind::Loop: {
            os << "  while (true) {\n";
            emitBlockStatements(s->block, os);
            if (s->block->tail) os << "    " << expr(s->block->tail) << ";\n";
            os << "  }\n";
            break;
        }
        case Stmt::Kind::Block: {
            os << "  {\n";
            emitBlockStatements(s->block, os);
            if (s->block->tail) os << "    " << expr(s->block->tail) << ";\n";
            os << "  }\n";
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// Expressions
// ---------------------------------------------------------------------------

bool Codegen::anyArgNever(const std::vector<ExprPtr>& args) const {
    for (auto& a : args) {
        if (pruneType(a->type)->kind == TypeKind::Never) return true;
    }
    return false;
}

std::string Codegen::divergeArgs(const std::string& prefix,
                                 const std::vector<ExprPtr>& args) {
    std::ostringstream s;
    s << "({ ";
    if (!prefix.empty()) {
        std::string t = newTmp();
        s << "auto " << t << " = " << prefix << "; (void)" << t << "; ";
    }
    for (auto& a : args) {
        std::string t = newTmp();
        s << "auto " << t << " = " << expr(a) << "; (void)" << t << "; ";
        if (pruneType(a->type)->kind == TypeKind::Never) {
            s << "h::unreachable_bottom(); })";
            return s.str();
        }
    }
    s << "h::unreachable_bottom(); })";
    return s.str();
}

static std::string joinCpp(const std::vector<std::string>& items) {
    std::string s;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) s += ", ";
        s += items[i];
    }
    return s;
}

std::string Codegen::enumCtorExpr(const ExprPtr& e) {
    TypePtr t = pruneType(e->type);
    if (!t || t->kind != TypeKind::Enum) {
        throw CompileError(e->loc, "internal error: enum constructor without enum type");
    }
    int vidx = e->kind == Expr::Kind::Call ? e->a->ref_variant : e->ref_variant;
    if (vidx < 0 || vidx >= static_cast<int>(t->edef->variants.size())) {
        throw CompileError(e->loc, "internal error: invalid enum constructor index");
    }
    std::vector<std::string> args;
    if (e->kind == Expr::Kind::Call) {
        for (auto& a : e->args) args.push_back(expr(a));
    }
    return cppType(t) + "::h_make_" + t->edef->variants[vidx].name + "(" + joinCpp(args) + ")";
}

std::string Codegen::structInitExpr(const ExprPtr& e) {
    TypePtr t = pruneType(e->type);
    if (!t || t->kind != TypeKind::Struct) {
        throw CompileError(e->loc, "internal error: struct literal without struct type");
    }
    StructDecl* sd = t->sdef;
    std::unordered_map<std::string, ExprPtr> provided;
    for (auto& f : e->fields) provided[f.first] = f.second;
    if (sd->fields.empty()) return cppType(t) + "{}";
    std::string s = cppType(t) + "{ ";
    for (size_t i = 0; i < sd->fields.size(); ++i) {
        if (i) s += ", ";
        auto it = provided.find(sd->fields[i].name);
        if (it == provided.end()) {
            throw CompileError(e->loc, "internal error: missing struct field in codegen");
        }
        s += expr(it->second);
    }
    s += " }";
    return s;
}

std::string Codegen::lvalue(const ExprPtr& e) {
    if (e->kind == Expr::Kind::Ident) {
        return cppVar(e->ref_name.empty() ? e->str_value : e->ref_name);
    }
    if (e->kind == Expr::Kind::Field) {
        return "(" + lvalue(e->a) + ")." + cppField(e->op);
    }
    if (e->kind == Expr::Kind::Index) {
        TypePtr bt = pruneType(e->a->type);
        if (bt->kind == TypeKind::Array) {
            return "h::at(" + lvalue(e->a) + ", " + expr(e->b) + ")";
        }
        if (bt->kind == TypeKind::Map) {
            return "h::map_get_mut(" + lvalue(e->a) + ", " + expr(e->b) + ")";
        }
        throw CompileError(e->loc, "internal error: invalid index lvalue");
    }
    throw CompileError(e->loc, "internal error: invalid assignment target in codegen");
}

std::string Codegen::assignExpr(const ExprPtr& e) {
    TypePtr targetType = pruneType(e->a->type);
    std::string rhs = expr(e->b);
    std::ostringstream st;
    if (e->op == "=") {
        if (e->a->kind == Expr::Kind::Index) {
            TypePtr bt = pruneType(e->a->a->type);
            if (bt->kind == TypeKind::Map) {
                st << "h::map_set(" << lvalue(e->a->a) << ", " << expr(e->a->b) << ", " << rhs
                   << ");";
            } else {
                st << lvalue(e->a) << " = " << rhs << ";";
            }
        } else {
            st << lvalue(e->a) << " = " << rhs << ";";
        }
    } else if (targetType->kind == TypeKind::Int && e->op == "/=") {
        st << "h::idiv_assign(" << lvalue(e->a) << ", " << rhs << ");";
    } else if (targetType->kind == TypeKind::Int && e->op == "%=") {
        st << "h::imod_assign(" << lvalue(e->a) << ", " << rhs << ");";
    } else if (targetType->kind == TypeKind::Float && e->op == "%=") {
        st << "h::fmod_assign(" << lvalue(e->a) << ", " << rhs << ");";
    } else if (targetType->kind == TypeKind::Int && e->op == "<<=") {
        st << "h::shl_assign(" << lvalue(e->a) << ", " << rhs << ");";
    } else if (targetType->kind == TypeKind::Int && e->op == ">>=") {
        st << "h::shr_assign(" << lvalue(e->a) << ", " << rhs << ");";
    } else {
        st << lvalue(e->a) << " " << e->op << " " << rhs << ";";
    }
    return "({ " + st.str() + " h::Unit{}; })";
}

std::string Codegen::blockExpr(const ExprPtr& e) {
    std::ostringstream s;
    s << "({ \n";
    emitBlockStatements(e->block, s);
    TypePtr bt = pruneType(e->block->type);
    if (e->block->tail) {
        s << "  " << expr(e->block->tail) << ";\n";
    } else if (bt->kind == TypeKind::Unit) {
        s << "  h::Unit{};\n";
    } else {
        s << "  h::unreachable_bottom();\n";
    }
    s << "})";
    return s.str();
}

std::string Codegen::ifExpr(const ExprPtr& e) {
    TypePtr t = pruneType(e->type);
    std::ostringstream s;
    if (t->kind == TypeKind::Never) {
        s << "({ if (" << expr(e->a) << ") {\n";
        emitBlockStatements(e->block, s);
        if (e->block->tail) s << "  " << expr(e->block->tail) << ";\n";
        s << "}";
        if (e->c) s << " else {\n  " << expr(e->c) << ";\n}";
        s << "\n  h::unreachable_bottom();\n})";
        return s.str();
    }
    std::string tmp = newTmp();
    s << "({ " << cppType(t) << " " << tmp << "{};\n";
    s << "if (" << expr(e->a) << ") {\n";
    emitBlockIntoResult(e->block, tmp, s);
    s << "}";
    if (e->c) {
        s << " else {\n";
        if (pruneType(e->c->type)->kind == TypeKind::Never) {
            s << "  " << expr(e->c) << ";\n";
        } else {
            s << "  " << tmp << " = " << expr(e->c) << ";\n";
        }
        s << "}";
    }
    s << "\n  " << tmp << ";\n})";
    return s.str();
}

std::string Codegen::lambdaExpr(const ExprPtr& e) {
    TypePtr t = pruneType(e->type);
    std::vector<std::string> params;
    for (size_t i = 0; i < e->lambda_params.size(); ++i) {
        params.push_back(cppParamDecl(e->lambda_params[i].name, e->lambda_param_types[i]));
    }
    std::ostringstream body;
    if (e->lambda_is_block) {
        emitFunctionBody(e->block, e->lambda_ret_type, body);
    } else {
        ret_stack_.push_back(e->lambda_ret_type);
        body << "  return " << expr(e->lambda_body) << ";\n";
        ret_stack_.pop_back();
    }
    std::ostringstream s;
    s << (e->lambda_captures.empty() ? "[](" : "[=](") << joinCpp(params) << ") -> "
      << cppType(t->ret) << " {\n" << body.str() << "}";
    return s.str();
}

std::string Codegen::tryExpr(const ExprPtr& e) {
    TypePtr ot = pruneType(e->a->type);
    if (ot->kind == TypeKind::Never) return expr(e->a);
    std::string tmp = newTmp();
    std::ostringstream s;
    std::string ret = currentRetCpp();
    s << "({ auto " << tmp << " = " << expr(e->a) << "; ";
    if (ot->edef && ot->edef->builtin && ot->edef->name == "Option") {
        s << "if (!" << tmp << ".is_some()) return " << ret << "::h_make_None(); ";
        s << tmp << ".unwrap(); })";
    } else {
        s << "if (" << tmp << ".is_err()) return " << ret << "::h_make_Err(" << tmp
          << ".unwrap_err()); ";
        s << tmp << ".unwrap(); })";
    }
    return s.str();
}

std::string Codegen::variantWrapperType(const TypePtr& enumType,
                                        const std::string& variant) const {
    return cppType(enumType) + "::h_v_" + variant + "_t";
}

std::string Codegen::enumFieldExpr(const PatternPtr& parent, int index,
                                   const std::string& parentExpr) const {
    if (!parent->enum_def || parent->variant_index < 0) {
        throw CompileError(parent->loc, "internal error: enum pattern without variant info");
    }
    const std::string& vname = parent->enum_def->variants[parent->variant_index].name;
    std::string wrapper = variantWrapperType(parent->type, vname);
    return "std::get<typename " + wrapper + ">((" + parentExpr + ").v)._" +
           std::to_string(index);
}

std::string Codegen::patternCondition(const PatternPtr& p,
                                      const std::string& valueExpr) const {
    switch (p->kind) {
        case Pattern::Kind::Wildcard:
        case Pattern::Kind::Binding:
            return "";
        case Pattern::Kind::IntLit:
            return "(" + valueExpr + " == " + cppIntLiteral(p->int_value) + ")";
        case Pattern::Kind::BoolLit:
            return "(" + valueExpr + (p->bool_value ? " == true" : " == false") + ")";
        case Pattern::Kind::StringLit:
            return "(" + valueExpr + " == std::string(" + cppStringLiteral(p->str_value) + "))";
        case Pattern::Kind::EnumVariant: {
            if (!p->enum_def || p->variant_index < 0) {
                throw CompileError(p->loc, "internal error: enum pattern without variant info");
            }
            const std::string& vname = p->enum_def->variants[p->variant_index].name;
            std::string wrapper = variantWrapperType(p->type, vname);
            std::string cond = "std::holds_alternative<typename " + wrapper + ">((" +
                               valueExpr + ").v)";
            for (size_t i = 0; i < p->args.size(); ++i) {
                std::string field = enumFieldExpr(p, static_cast<int>(i), valueExpr);
                std::string sub = patternCondition(p->args[i], field);
                if (!sub.empty()) cond += " && (" + sub + ")";
            }
            return "(" + cond + ")";
        }
    }
    return "";
}

void Codegen::collectPatternBindings(const PatternPtr& p, const std::string& valueExpr,
                                     std::vector<std::string>& out) const {
    if (p->kind == Pattern::Kind::Binding) {
        out.push_back("const auto& " + cppVar(p->name) + " = " + valueExpr + ";\n");
        return;
    }
    if (p->kind == Pattern::Kind::EnumVariant) {
        for (size_t i = 0; i < p->args.size(); ++i) {
            std::string field = enumFieldExpr(p, static_cast<int>(i), valueExpr);
            collectPatternBindings(p->args[i], field, out);
        }
    }
}

std::string Codegen::matchExpr(const ExprPtr& e) {
    TypePtr t = pruneType(e->type);
    std::ostringstream s;
    s << "({ ";
    std::string res;
    if (t->kind != TypeKind::Never) {
        res = newTmp();
        s << cppType(t) << " " << res << "{}; ";
    }
    std::string m = newTmp();
    s << "const auto& " << m << " = " << expr(e->a) << ";\n";
    bool first = true;
    bool hasCatch = false;
    for (auto& arm : e->arms) {
        std::string cond = patternCondition(arm.pattern, m);
        std::vector<std::string> binds;
        collectPatternBindings(arm.pattern, m, binds);
        bool bodyNever = pruneType(arm.body->type)->kind == TypeKind::Never;
        auto emitBody = [&]() {
            for (auto& b : binds) s << "  " << b;
            if (t->kind == TypeKind::Never || bodyNever) {
                s << "  " << expr(arm.body) << ";\n";
            } else {
                s << "  " << res << " = " << expr(arm.body) << ";\n";
            }
        };
        if (cond.empty()) {
            s << (first ? "" : "else ") << "{\n";
            emitBody();
            s << "}\n";
            hasCatch = true;
            break;
        }
        s << (first ? "if (" : "else if (") << cond << ") {\n";
        emitBody();
        s << "}\n";
        first = false;
    }
    if (!hasCatch) {
        s << "else {\n  h::panic(\"non-exhaustive match\");\n}\n";
    }
    if (t->kind == TypeKind::Never) s << "  h::unreachable_bottom();\n";
    else s << "  " << res << ";\n";
    s << "})";
    return s.str();
}

std::string Codegen::builtinCall(const ExprPtr& e, const std::string& name) {
    std::vector<std::string> args;
    for (auto& a : e->args) args.push_back(expr(a));
    std::string a0 = args.empty() ? "" : args[0];
    std::string a1 = args.size() > 1 ? args[1] : "";
    if (name == "print" || name == "println" || name == "eprintln") {
        return "h::" + name + "(" + joinCpp(args) + ")";
    }
    if (name == "format") return "h::format(" + joinCpp(args) + ")";
    if (name == "len") return "h::len(" + a0 + ")";
    if (name == "filled_array") {
        TypePtr t = pruneType(e->type);
        if (t->kind != TypeKind::Array) {
            throw CompileError(e->loc, "internal error: filled_array result is not an array");
        }
        return "h::arr_filled<" + cppType(t->args[0]) + ">(" + a0 + ", " + a1 + ")";
    }
    if (name == "spawn") return "h::spawn_thread(" + a0 + ")";
    if (name == "channel") {
        TypePtr t = pruneType(e->type);
        if (t->kind != TypeKind::Channel) {
            throw CompileError(e->loc, "internal error: channel result is not a Channel");
        }
        std::string make = "h::make_channel<" + cppType(t->args[0]) + ">";
        if (args.empty()) return make + "()";
        return make + "(" + a0 + ")";
    }
    if (name == "str") return "h::to_string_value(" + a0 + ")";
    if (name == "int") return "h::to_int(" + a0 + ")";
    if (name == "float") return "h::to_float(" + a0 + ")";
    if (name == "abs") return "h::abs_val(" + a0 + ")";
    if (name == "min") return "h::min_val(" + a0 + ", " + a1 + ")";
    if (name == "max") return "h::max_val(" + a0 + ", " + a1 + ")";
    if (name == "sqrt") return "h::sqrt_val(" + a0 + ")";
    if (name == "pow") return "h::pow_val(" + a0 + ", " + a1 + ")";
    if (name == "floor") return "h::floor_val(" + a0 + ")";
    if (name == "ceil") return "h::ceil_val(" + a0 + ")";
    if (name == "round") return "h::round_val(" + a0 + ")";
    if (name == "sin") return "h::sin_val(" + a0 + ")";
    if (name == "cos") return "h::cos_val(" + a0 + ")";
    if (name == "tan") return "h::tan_val(" + a0 + ")";
    if (name == "log") return "h::log_val(" + a0 + ")";
    if (name == "exp") return "h::exp_val(" + a0 + ")";
    if (name == "panic") return "h::panic(" + a0 + ")";
    if (name == "exit") return "h::exit_now(" + a0 + ")";
    if (name == "assert") return "h::assert_(" + joinCpp(args) + ")";
    if (name == "args") return "h::get_args()";
    if (name == "env") return "h::get_env(" + a0 + ")";
    if (name == "read_line") return "h::read_line()";
    if (name == "read_file") return "h::read_file(" + a0 + ")";
    if (name == "write_file") return "h::write_file(" + a0 + ", " + a1 + ")";
    if (name == "clock") return "h::clock_seconds()";
    if (name == "now_ms") return "h::now_ms()";
    if (name == "monotonic_ms") return "h::monotonic_ms()";
    if (name == "sleep_ms") return "h::sleep_ms(" + a0 + ")";
    if (name == "exec") return "h::exec_capture(" + a0 + ", " + a1 + ")";
    if (name == "tcp_listen") return "h::tcp_listen(" + a0 + ")";
    if (name == "tcp_accept") return "h::tcp_accept(" + a0 + ")";
    if (name == "tcp_read") return "h::tcp_read(" + a0 + ", " + a1 + ")";
    if (name == "tcp_write") return "h::tcp_write(" + a0 + ", " + a1 + ")";
    if (name == "tcp_close") return "h::tcp_close(" + a0 + ")";
    if (name == "tcp_connect") return "h::tcp_connect(" + a0 + ", " + a1 + ")";
    if (name == "json_parse") return "h::json_parse(" + a0 + ")";
    if (name == "json_stringify") return "h::json_stringify(" + a0 + ")";
    if (name == "json_stringify_pretty") return "h::json_stringify_pretty(" + a0 + ")";
    if (name == "json_null") return "h::Json::make_null()";
    if (name == "json_bool") return "h::Json::make_bool(" + a0 + ")";
    if (name == "json_int") return "h::Json::make_int(" + a0 + ")";
    if (name == "json_float") return "h::Json::make_float(" + a0 + ")";
    if (name == "json_string") return "h::Json::make_string(" + a0 + ")";
    if (name == "json_array") return "h::Json::make_array(" + a0 + ")";
    if (name == "json_object") return "h::Json::make_object(" + a0 + ")";
    throw CompileError(e->loc, "internal error: unknown builtin '" + name + "' in codegen");
}

std::string Codegen::builtinMethod(const ExprPtr& e, const std::string& name) {
    TypePtr rt = pruneType(e->a->type);
    std::string r = e->method_mutating ? lvalue(e->a) : expr(e->a);
    std::vector<std::string> args;
    for (auto& a : e->args) args.push_back(expr(a));
    std::string a0 = args.empty() ? "" : args[0];
    std::string a1 = args.size() > 1 ? args[1] : "";
    auto call = [&](const std::string& fn) {
        std::vector<std::string> all;
        all.push_back(r);
        for (auto& a : args) all.push_back(a);
        return "h::" + fn + "(" + joinCpp(all) + ")";
    };
    if (rt->kind == TypeKind::Json) {
        std::string recv = "(" + r + ")";
        if (name == "is_null" || name == "is_bool" || name == "is_int" ||
            name == "is_float" || name == "is_string" || name == "is_array" ||
            name == "is_object") {
            return recv + "." + name + "()";
        }
        if (name == "as_bool" || name == "as_int" || name == "as_float" ||
            name == "as_string" || name == "as_array" || name == "as_object") {
            return recv + "." + name + "()";
        }
        if (name == "get") return recv + ".get(" + a0 + ")";
        if (name == "at") return recv + ".at(" + a0 + ")";
        if (name == "len") return recv + ".len()";
        if (name == "to_string") return recv + ".to_string()";
        if (name == "to_pretty") return recv + ".to_pretty()";
        throw CompileError(e->loc, "internal error: unhandled Json method '" + name + "'");
    }
    if (rt->kind == TypeKind::Array) {
        if (name == "len") return "h::len(" + r + ")";
        if (name == "is_empty") return "(h::len(" + r + ") == 0)";
        if (name == "push") return call("arr_push");
        if (name == "pop") return call("arr_pop");
        if (name == "insert") return call("arr_insert");
        if (name == "remove") return call("arr_remove");
        if (name == "clear") return call("arr_clear");
        if (name == "reverse") return call("arr_reverse");
        if (name == "sort") return call("arr_sort");
        if (name == "contains") return call("arr_contains");
        if (name == "first") return call("arr_first");
        if (name == "last") return call("arr_last");
        if (name == "slice") return call("arr_slice");
        if (name == "join") return call("arr_join");
        if (name == "map") {
            TypePtr rt2 = pruneType(e->a->type);
            TypePtr resultT = pruneType(e->type);
            if (rt2->kind != TypeKind::Array || resultT->kind != TypeKind::Array) {
                throw CompileError(e->loc, "internal error: array.map types");
            }
            return "h::arr_map<" + cppType(rt2->args[0]) + ", " + cppType(resultT->args[0]) +
                   ">(" + r + ", " + a0 + ")";
        }
        if (name == "filter") return call("arr_filter");
        if (name == "reduce") {
            TypePtr rt2 = pruneType(e->a->type);
            if (rt2->kind != TypeKind::Array) {
                throw CompileError(e->loc, "internal error: array.reduce receiver");
            }
            return "h::arr_reduce<" + cppType(rt2->args[0]) + ", " + cppType(e->type) + ">(" +
                   r + ", " + a0 + ", " + a1 + ")";
        }
        if (name == "any") return call("arr_any");
        if (name == "all") return call("arr_all");
        if (name == "find") return call("arr_find");
    }
    if (rt->kind == TypeKind::String) {
        if (name == "len") return "h::len(" + r + ")";
        if (name == "is_empty") return "(h::len(" + r + ") == 0)";
        if (name == "trim") return "h::str_trim(" + r + ")";
        if (name == "split") return call("str_split");
        if (name == "contains") return call("str_contains");
        if (name == "starts_with") return call("str_starts_with");
        if (name == "ends_with") return call("str_ends_with");
        if (name == "replace") return call("str_replace");
        if (name == "to_upper") return "h::str_to_upper(" + r + ")";
        if (name == "to_lower") return "h::str_to_lower(" + r + ")";
        if (name == "repeat") return call("str_repeat");
        if (name == "parse_int") return "h::str_parse_int(" + r + ")";
        if (name == "parse_float") return "h::str_parse_float(" + r + ")";
        if (name == "slice") return call("str_slice");
        if (name == "chars") return "h::str_chars(" + r + ")";
    }
    if (rt->kind == TypeKind::Map) {
        if (name == "len") return "h::len(" + r + ")";
        if (name == "is_empty") return "(h::len(" + r + ") == 0)";
        if (name == "insert") return call("map_insert");
        if (name == "get") return call("map_get_opt");
        if (name == "contains_key") return call("map_contains");
        if (name == "remove") return call("map_remove");
        if (name == "clear") return call("map_clear");
        if (name == "keys") return "h::map_keys(" + r + ")";
        if (name == "values") return "h::map_values(" + r + ")";
    }
    if (rt->kind == TypeKind::Enum && rt->edef && rt->edef->builtin) {
        std::string recv = "(" + r + ")";
        if (name == "is_some" || name == "is_none" || name == "is_ok" || name == "is_err" ||
            name == "unwrap" || name == "unwrap_err") {
            return recv + "." + name + "()";
        }
        if (name == "unwrap_or" || name == "expect" || name == "map" || name == "and_then" ||
            name == "map_err") {
            return recv + "." + name + "(" + a0 + ")";
        }
    }
    if (rt->kind == TypeKind::Channel) {
        std::string recv = "(" + r + ")";
        if (name == "send") return recv + ".send(" + a0 + ")";
        if (name == "try_send") return recv + ".try_send(" + a0 + ")";
        if (name == "recv") return recv + ".recv()";
        if (name == "try_recv") return recv + ".try_recv()";
        if (name == "close") return recv + ".close()";
        if (name == "is_closed") return recv + ".is_closed()";
        if (name == "is_empty") return recv + ".is_empty()";
        if (name == "len") return recv + ".len()";
    }
    if (rt->kind == TypeKind::JoinHandle) {
        if (name == "join") return "(" + r + ").join()";
    }
    if (rt->kind == TypeKind::Int) {
        if (name == "abs") return "h::abs_val(" + r + ")";
        if (name == "to_float") return "h::to_float(" + r + ")";
        if (name == "to_string") return "h::to_string_value(" + r + ")";
    }
    if (rt->kind == TypeKind::Float) {
        if (name == "abs") return "h::abs_val(" + r + ")";
        if (name == "sqrt") return "h::sqrt_val(" + r + ")";
        if (name == "floor") return "h::floor_val(" + r + ")";
        if (name == "ceil") return "h::ceil_val(" + r + ")";
        if (name == "round") return "h::round_val(" + r + ")";
        if (name == "sin") return "h::sin_val(" + r + ")";
        if (name == "cos") return "h::cos_val(" + r + ")";
        if (name == "tan") return "h::tan_val(" + r + ")";
        if (name == "log") return "h::log_val(" + r + ")";
        if (name == "exp") return "h::exp_val(" + r + ")";
        if (name == "pow") return "h::pow_val(" + r + ", " + a0 + ")";
        if (name == "to_int") return "h::to_int(" + r + ")";
        if (name == "to_string") return "h::to_string_value(" + r + ")";
    }
    if (rt->kind == TypeKind::Bool) {
        if (name == "to_string") return "h::to_string_value(" + r + ")";
        if (name == "to_int") return "h::to_int(" + r + ")";
    }
    throw CompileError(e->loc, "internal error: unknown builtin method '" + name + "' in codegen");
}

std::string Codegen::callExpr(const ExprPtr& e) {
    ExprPtr callee = e->a;
    std::vector<std::string> args;
    for (auto& a : e->args) args.push_back(expr(a));
    if (callee->kind == Expr::Kind::Ident) {
        switch (callee->ref_kind) {
            case RefKind::Function: {
                if (anyArgNever(e->args)) return divergeArgs("", e->args);
                return cppFn(callee->ref_name) + templateArgs(callee->ref_type_args) + "(" +
                       joinCpp(args) + ")";
            }
            case RefKind::BuiltinFunc: {
                if (anyArgNever(e->args)) return divergeArgs("", e->args);
                return builtinCall(e, callee->ref_name);
            }
            case RefKind::EnumCtor: {
                if (anyArgNever(e->args)) return divergeArgs("", e->args);
                return enumCtorExpr(e);
            }
            case RefKind::StaticMethod: {
                if (anyArgNever(e->args)) return divergeArgs("", e->args);
                if (callee->ref_impl < 0 || callee->ref_impl >= static_cast<int>(sem_.impls.size())) {
                    throw CompileError(e->loc, "internal error: invalid static method impl");
                }
                ImplInfo* impl = sem_.impls[callee->ref_impl].get();
                return cppMethodFn(implTypeName(impl), callee->ref_name) +
                       templateArgs(callee->ref_type_args) + "(" + joinCpp(args) + ")";
            }
            default:
                break;
        }
    }
    TypePtr ct = pruneType(callee->type);
    if (ct->kind == TypeKind::Never) return expr(callee);
    if (anyArgNever(e->args)) return divergeArgs(expr(callee), e->args);
    return "(" + expr(callee) + ")(" + joinCpp(args) + ")";
}

std::string Codegen::methodCallExpr(const ExprPtr& e) {
    TypePtr rt = pruneType(e->a->type);
    if (rt->kind == TypeKind::Never) return expr(e->a);
    if (anyArgNever(e->args)) return divergeArgs(expr(e->a), e->args);
    std::string r = expr(e->a);
    std::vector<std::string> all;
    all.push_back(r);
    for (auto& a : e->args) all.push_back(expr(a));
    switch (e->method_kind) {
        case MethodKind::Builtin:
            return builtinMethod(e, e->op);
        case MethodKind::Inherent: {
            if (e->method_impl < 0 || e->method_impl >= static_cast<int>(sem_.impls.size())) {
                throw CompileError(e->loc, "internal error: invalid method impl index");
            }
            ImplInfo* impl = sem_.impls[e->method_impl].get();
            return cppMethodFn(implTypeName(impl), e->op) + templateArgs(e->method_type_args) +
                   "(" + joinCpp(all) + ")";
        }
        case MethodKind::Trait: {
            return cppTrait(e->method_trait) + "<" + cppType(rt) + ">::" +
                   cppTraitDispatchMethod(e->op) + "(" + joinCpp(all) + ")";
        }
        case MethodKind::FieldFunction: {
            std::vector<std::string> argsOnly;
            for (auto& a : e->args) argsOnly.push_back(expr(a));
            return "(" + r + ")." + cppField(e->op) + "(" + joinCpp(argsOnly) + ")";
        }
        default:
            throw CompileError(e->loc, "internal error: unresolved method call in codegen");
    }
}

std::string Codegen::expr(const ExprPtr& e) {
    if (!e) throw CompileError(SourceLoc{}, "internal error: null expression in codegen");
    std::ostringstream s;
    switch (e->kind) {
        case Expr::Kind::IntLit:
            return cppIntLiteral(e->int_value);
        case Expr::Kind::FloatLit:
            return cppFloatLiteral(e->float_value);
        case Expr::Kind::BoolLit:
            return e->bool_value ? "true" : "false";
        case Expr::Kind::StringLit:
            return "std::string(" + cppStringLiteral(e->str_value) + ")";
        case Expr::Kind::Ident: {
            switch (e->ref_kind) {
                case RefKind::Local:
                    return cppVar(e->ref_name);
                case RefKind::Const:
                    return cppConst(e->ref_name) + "()";
                case RefKind::BuiltinConst:
                    return "3.14159265358979323846";
                case RefKind::Function:
                    return cppFn(e->ref_name) + templateArgs(e->ref_type_args);
                case RefKind::EnumCtor:
                    return enumCtorExpr(e);
                default:
                    throw CompileError(e->loc, "internal error: unresolved identifier in codegen");
            }
        }
        case Expr::Kind::Unary: {
            if (pruneType(e->a->type)->kind == TypeKind::Never) return expr(e->a);
            return "(" + e->op + expr(e->a) + ")";
        }
        case Expr::Kind::Binary: {
            TypePtr lt = pruneType(e->a->type);
            TypePtr rt = pruneType(e->b->type);
            std::string a = expr(e->a);
            std::string b = expr(e->b);
            if (lt->kind == TypeKind::Never) return a;
            if (e->op == "&&" || e->op == "||") return "(" + a + " " + e->op + " " + b + ")";
            if (rt->kind == TypeKind::Never) return "({ (void)(" + a + "); " + b + "; })";
            if (e->op == "/" || e->op == "%") {
                if (lt->kind == TypeKind::Int) {
                    return std::string(e->op == "/" ? "h::idiv(" : "h::imod(") + a + ", " + b + ")";
                }
                if (lt->kind == TypeKind::Float && e->op == "%") {
                    return "std::fmod(" + a + ", " + b + ")";
                }
            }
            if (e->op == "<<") return "h::shl(" + a + ", " + b + ")";
            if (e->op == ">>") return "h::shr(" + a + ", " + b + ")";
            return "(" + a + " " + e->op + " " + b + ")";
        }
        case Expr::Kind::Assign:
            return assignExpr(e);
        case Expr::Kind::Call:
            return callExpr(e);
        case Expr::Kind::MethodCall:
            return methodCallExpr(e);
        case Expr::Kind::Field: {
            if (pruneType(e->a->type)->kind == TypeKind::Never) return expr(e->a);
            return "(" + expr(e->a) + ")." + cppField(e->op);
        }
        case Expr::Kind::Index: {
            TypePtr bt = pruneType(e->a->type);
            if (bt->kind == TypeKind::Never) return expr(e->a);
            if (pruneType(e->b->type)->kind == TypeKind::Never) {
                return "({ (void)(" + expr(e->a) + "); " + expr(e->b) + "; })";
            }
            if (bt->kind == TypeKind::Array) {
                return "h::at(" + expr(e->a) + ", " + expr(e->b) + ")";
            }
            if (bt->kind == TypeKind::String) {
                return "h::str_at(" + expr(e->a) + ", " + expr(e->b) + ")";
            }
            if (bt->kind == TypeKind::Map) {
                return "h::map_get(" + expr(e->a) + ", " + expr(e->b) + ")";
            }
            throw CompileError(e->loc, "internal error: invalid index expression in codegen");
        }
        case Expr::Kind::ArrayLit: {
            std::string out = cppType(e->type) + "{";
            for (size_t i = 0; i < e->args.size(); ++i) {
                if (i) out += ", ";
                out += expr(e->args[i]);
            }
            out += "}";
            return out;
        }
        case Expr::Kind::MapLit: {
            std::string out = cppType(e->type) + "{";
            for (size_t i = 0; i < e->pairs.size(); ++i) {
                if (i) out += ", ";
                out += "{" + expr(e->pairs[i].first) + ", " + expr(e->pairs[i].second) + "}";
            }
            out += "}";
            return out;
        }
        case Expr::Kind::Block:
            return blockExpr(e);
        case Expr::Kind::If:
            return ifExpr(e);
        case Expr::Kind::Lambda:
            return lambdaExpr(e);
        case Expr::Kind::Match:
            return matchExpr(e);
        case Expr::Kind::Range:
            throw CompileError(e->loc, "internal error: Range expression reached codegen");
        case Expr::Kind::Try:
            return tryExpr(e);
        case Expr::Kind::StructInit:
            return structInitExpr(e);
    }
    throw CompileError(e->loc, "internal error: unknown expression kind in codegen");
}
