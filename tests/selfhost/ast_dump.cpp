// C++ AST structural dump oracle for the H parser port (M1, fe-hardening).
//
// Reads a .hydro file, runs Lexer + Parser::parseProgram() (no Sema), and
// prints a canonical line-oriented dump of every syntax-derived AST field
// (see tests/selfhost/run_ast_checks.py and selfhost/src/ast_dump.hydro).
// Output format must stay in lockstep with selfhost/src/ast_dump.hydro:
//
//   success : canonical dump, first line "PROGRAM"
//   error   : ERR<TAB>line<TAB>col<TAB>message<LF>   (lex or parse error)
//   read    : READERR<TAB>cannot open file<LF>       (exit code 2)
//
// The dump is intentionally explicit: every node line carries its source
// location, scalar fields, and presence/count flags for child fields; child
// nodes follow on indented lines. Lists are introduced by a header line such
// as "PARAMS 2" (depth+1) with elements at depth+2. Strings are quoted and
// escaped (`\\`, `\"`, `\n`, `\r`, `\t`, `\0`; all other bytes verbatim).
// Float literal values are printed as 0x + 16 lowercase hex digits of the
// IEEE-754 double bits (0x0000000000000000 when the field is not populated).
//
// Semantic-analysis fields (resolved types, ref kinds, owner ids, variant
// indexes, EnumDecl::builtin, trait supertrait resolutions, ...) are not
// populated by the parser and are not part of this dump. Program.files is
// dumped for completeness (the parser leaves it empty). Unset optional
// attribute/link locations canonicalise to 0:0 on both sides: C++ SourceLoc
// defaults to 1:1 while the H arena is zero-initialised, and those fields are
// not syntax-derived.
//
// Error messages are printed through CompileError::what(), i.e. as a C string:
// the C++ oracle naturally truncates at the first NUL byte. The H dumper
// mirrors this with truncate_nul (diag.hydro). Success dumps escape NUL as
// `\0` inside quoted strings on both sides.

#include "ast.hpp"
#include "lexer.hpp"
#include "parser.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

std::string indent_str(int depth) {
    return std::string(static_cast<size_t>(depth) * 2, ' ');
}

std::string esc(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\0': out += "\\0"; break;
            default: out.push_back(static_cast<char>(c)); break;
        }
    }
    out.push_back('"');
    return out;
}

std::string loc_str(const SourceLoc& l) {
    return std::to_string(l.line) + ":" + std::to_string(l.col);
}

// SourceLoc defaults to {line=1, col=1} in C++, while the H AST arena is
// zero-initialised. Attribute/link locations are only meaningful when the
// corresponding attribute/hook was present; canonicalise unset ones to 0:0 so
// the dump compares syntax-derived data only (see run_ast_checks.py).
std::string opt_loc_str(bool present, const SourceLoc& l) {
    if (!present) return "0:0";
    return loc_str(l);
}

std::string bool_str(bool b) {
    return b ? "1" : "0";
}

std::string float_bits(double v) {
    uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(bits));
    return std::string("0x") + buf;
}

std::string bounds_str(const std::vector<std::string>& bounds) {
    std::string s = "[";
    for (size_t i = 0; i < bounds.size(); ++i) {
        if (i != 0) s += ",";
        s += esc(bounds[i]);
    }
    s += "]";
    return s;
}

std::string link_str(const LinkNameAttr& ln) {
    std::string s = "link{count=" + std::to_string(ln.count);
    s += " hasValue=" + bool_str(ln.hasValue);
    s += " stringValue=" + bool_str(ln.stringValue);
    s += " value=" + esc(ln.value);
    s += " loc=" + opt_loc_str(ln.count > 0, ln.loc) + "}";
    return s;
}

std::string hooks_str(const HookAttrs& h) {
    std::string s = "hooks{panic=" + bool_str(h.panicHandler);
    s += " global=" + bool_str(h.globalAllocator);
    s += " loc=" + opt_loc_str(h.panicHandler || h.globalAllocator, h.loc);
    s += " " + link_str(h.linkName) + "}";
    return s;
}

class Dumper {
public:
    std::ostringstream out;

    void line(int depth, const std::string& text) {
        out << indent_str(depth) << text << "\n";
    }

    void dump_program(const Program& prog) {
        line(0, "PROGRAM");
        line(1, "STRUCTS " + std::to_string(prog.structs.size()));
        for (const auto& d : prog.structs) dump_struct(d, 2);
        line(1, "ENUMS " + std::to_string(prog.enums.size()));
        for (const auto& d : prog.enums) dump_enum(d, 2);
        line(1, "TRAITS " + std::to_string(prog.traits.size()));
        for (const auto& d : prog.traits) dump_trait(d, 2);
        line(1, "FUNCTIONS " + std::to_string(prog.functions.size()));
        for (const auto& d : prog.functions) dump_fn(d, 2);
        line(1, "IMPLS " + std::to_string(prog.impls.size()));
        for (const auto& d : prog.impls) dump_impl(d, 2);
        line(1, "CONSTS " + std::to_string(prog.consts.size()));
        for (const auto& d : prog.consts) dump_const(d, 2);
        line(1, "ALIASES " + std::to_string(prog.aliases.size()));
        for (const auto& d : prog.aliases) dump_alias(d, 2);
        line(1, "IMPORTS " + std::to_string(prog.imports.size()));
        for (const auto& d : prog.imports) dump_import(d, 2);
        line(1, "TESTS " + std::to_string(prog.tests.size()));
        for (const auto& d : prog.tests) dump_test(d, 2);
        line(1, "FILES " + std::to_string(prog.files.size()));
        for (const auto& f : prog.files) line(2, "FILE " + esc(f));
    }

    void dump_attr(const FnDeclPtr& f, int depth) {
        std::string s = "attr{panic=" + bool_str(f->attrPanicHandler);
        s += " global=" + bool_str(f->attrGlobalAllocator);
        s += " loc=" + opt_loc_str(f->attrPanicHandler || f->attrGlobalAllocator, f->attrLoc);
        s += " " + link_str(f->linkName) + "}";
        line(depth, s);
    }

    void dump_type(const TypeExprPtr& t, int depth) {
        if (!t) {
            line(depth, "TYPE none");
            return;
        }
        static const char* kinds[] = {"Named", "Function", "Dyn", "Projection", "Pointer", "ImplTrait"};
        std::string s = "TYPE @" + loc_str(t->loc);
        s += " kind=" + std::string(kinds[static_cast<int>(t->kind)]);
        s += " name=" + esc(t->name);
        s += " args=" + std::to_string(t->args.size());
        s += " params=" + std::to_string(t->params.size());
        s += " ret=" + bool_str(t->ret != nullptr);
        s += " base=" + bool_str(t->base != nullptr);
        s += " assoc=" + esc(t->assoc_name);
        s += " trait=" + esc(t->trait_name);
        s += " traits=" + bounds_str(t->trait_names);
        s += " qualified=" + bool_str(t->qualified);
        line(depth, s);
        if (!t->args.empty()) {
            line(depth + 1, "ARGS " + std::to_string(t->args.size()));
            for (const auto& a : t->args) dump_type(a, depth + 2);
        }
        if (!t->params.empty()) {
            line(depth + 1, "PARAMS " + std::to_string(t->params.size()));
            for (const auto& p : t->params) dump_type(p, depth + 2);
        }
        if (t->ret) {
            line(depth + 1, "RET:");
            dump_type(t->ret, depth + 2);
        }
        if (t->base) {
            line(depth + 1, "BASE:");
            dump_type(t->base, depth + 2);
        }
    }

    void dump_type_params(const std::vector<TypeParamDecl>& v, int depth) {
        line(depth, "TYPEPARAMS " + std::to_string(v.size()));
        for (const auto& tp : v) {
            line(depth + 1, "TYPEPARAM @" + loc_str(tp.loc) + " name=" + esc(tp.name) +
                                " bounds=" + bounds_str(tp.bounds));
        }
    }

    void dump_param(const Param& p, int depth) {
        std::string s = "PARAM @" + loc_str(p.loc);
        s += " name=" + esc(p.name);
        s += " type=" + bool_str(p.type != nullptr);
        s += " is_self=" + bool_str(p.is_self);
        line(depth, s);
        if (p.type) {
            line(depth + 1, "TYPE:");
            dump_type(p.type, depth + 2);
        }
    }

    void dump_lambda_param(const LambdaParam& p, int depth) {
        std::string s = "LPARAM @" + loc_str(p.loc);
        s += " name=" + esc(p.name);
        s += " type=" + bool_str(p.type != nullptr);
        line(depth, s);
        if (p.type) {
            line(depth + 1, "TYPE:");
            dump_type(p.type, depth + 2);
        }
    }

    void dump_struct_field(const StructField& f, int depth) {
        std::string s = "FIELD @" + loc_str(f.loc);
        s += " name=" + esc(f.name);
        s += " type=" + bool_str(f.type != nullptr);
        line(depth, s);
        if (f.type) {
            line(depth + 1, "TYPE:");
            dump_type(f.type, depth + 2);
        }
    }

    void dump_pattern(const PatternPtr& p, int depth) {
        if (!p) {
            line(depth, "PATTERN none");
            return;
        }
        static const char* kinds[] = {"Wildcard", "Binding", "IntLit", "BoolLit",
                                      "StringLit", "EnumVariant", "Or", "IntRange",
                                      "Struct", "Array"};
        std::string s = "PATTERN @" + loc_str(p->loc);
        s += " kind=" + std::string(kinds[static_cast<int>(p->kind)]);
        s += " name=" + esc(p->name);
        s += " int=" + std::to_string(p->int_value);
        s += " bool=" + bool_str(p->bool_value);
        s += " str=" + esc(p->str_value);
        s += " range{has_lo=" + bool_str(p->range_has_lo);
        s += " has_hi=" + bool_str(p->range_has_hi);
        s += " inclusive=" + bool_str(p->range_inclusive);
        s += " lo_is_int=" + bool_str(p->range_lo_is_int);
        s += " hi_is_int=" + bool_str(p->range_hi_is_int);
        s += " lo=" + std::to_string(p->range_lo);
        s += " hi=" + std::to_string(p->range_hi) + "}";
        s += " path=" + esc(p->path);
        s += " args=" + std::to_string(p->args.size());
        s += " has_parens=" + bool_str(p->has_parens);
        s += " struct_fields=" + std::to_string(p->struct_fields.size());
        s += " has_rest=" + bool_str(p->has_rest);
        s += " rest_pos=" + std::to_string(p->rest_pos);
        s += " rest_has_binding=" + bool_str(p->rest_has_binding);
        s += " rest_name=" + esc(p->rest_name);
        s += " rest_duplicate=" + bool_str(p->rest_duplicate);
        line(depth, s);
        if (!p->args.empty()) {
            line(depth + 1, "ARGS " + std::to_string(p->args.size()));
            for (const auto& a : p->args) dump_pattern(a, depth + 2);
        }
        if (!p->struct_fields.empty()) {
            line(depth + 1, "STRUCT_FIELDS " + std::to_string(p->struct_fields.size()));
            for (const auto& sf : p->struct_fields) {
                line(depth + 2, "SPFIELD name=" + esc(sf.first));
                dump_pattern(sf.second, depth + 3);
            }
        }
    }

    void dump_expr(const ExprPtr& e, int depth) {
        if (!e) {
            line(depth, "EXPR none");
            return;
        }
        static const char* kinds[] = {"IntLit", "FloatLit", "BoolLit", "StringLit",
                                      "Ident", "Unary", "Binary", "Cast",
                                      "Assign", "Call", "MethodCall", "Field",
                                      "Index", "ArrayLit", "MapLit", "SetLit",
                                      "Block", "If", "Lambda", "Match",
                                      "Range", "Try", "StructInit"};
        static const char* sugars[] = {"None", "IfLet", "IfLetNoElse", "WhileLet"};
        double fv = (e->kind == Expr::Kind::FloatLit) ? e->float_value : 0.0;
        std::string s = "EXPR @" + loc_str(e->loc);
        s += " kind=" + std::string(kinds[static_cast<int>(e->kind)]);
        s += " match_sugar=" + std::string(sugars[static_cast<int>(e->match_sugar)]);
        s += " int=" + std::to_string(e->int_value);
        s += " float=" + float_bits(fv);
        s += " bool=" + bool_str(e->bool_value);
        s += " str=" + esc(e->str_value);
        s += " op=" + esc(e->op);
        s += " a=" + bool_str(e->a != nullptr);
        s += " b=" + bool_str(e->b != nullptr);
        s += " c=" + bool_str(e->c != nullptr);
        s += " unsafe=" + bool_str(e->is_unsafe);
        s += " cast=" + bool_str(e->cast_type != nullptr);
        s += " call_type_args=" + std::to_string(e->call_type_args.size());
        s += " args=" + std::to_string(e->args.size());
        s += " pairs=" + std::to_string(e->pairs.size());
        s += " fields=" + std::to_string(e->fields.size());
        s += " arms=" + std::to_string(e->arms.size());
        s += " lambda_params=" + std::to_string(e->lambda_params.size());
        s += " block=" + bool_str(e->block != nullptr);
        s += " lambda_body=" + bool_str(e->lambda_body != nullptr);
        s += " lambda_is_block=" + bool_str(e->lambda_is_block);
        s += " lambda_ret=" + bool_str(e->lambda_ret != nullptr);
        s += " inclusive=" + bool_str(e->inclusive);
        line(depth, s);
        if (e->a) {
            line(depth + 1, "A:");
            dump_expr(e->a, depth + 2);
        }
        if (e->b) {
            line(depth + 1, "B:");
            dump_expr(e->b, depth + 2);
        }
        if (e->c) {
            line(depth + 1, "C:");
            dump_expr(e->c, depth + 2);
        }
        if (e->cast_type) {
            line(depth + 1, "CAST_TYPE:");
            dump_type(e->cast_type, depth + 2);
        }
        if (!e->call_type_args.empty()) {
            line(depth + 1, "CALL_TYPE_ARGS " + std::to_string(e->call_type_args.size()));
            for (const auto& t : e->call_type_args) dump_type(t, depth + 2);
        }
        if (!e->args.empty()) {
            line(depth + 1, "ARGS " + std::to_string(e->args.size()));
            for (const auto& a : e->args) dump_expr(a, depth + 2);
        }
        if (!e->pairs.empty()) {
            line(depth + 1, "PAIRS " + std::to_string(e->pairs.size()));
            for (const auto& pr : e->pairs) {
                line(depth + 2, "PAIR");
                line(depth + 3, "KEY:");
                dump_expr(pr.first, depth + 4);
                line(depth + 3, "VALUE:");
                dump_expr(pr.second, depth + 4);
            }
        }
        if (!e->fields.empty()) {
            line(depth + 1, "FIELDS " + std::to_string(e->fields.size()));
            for (const auto& f : e->fields) {
                line(depth + 2, "INIT_FIELD name=" + esc(f.first));
                line(depth + 3, "VALUE:");
                dump_expr(f.second, depth + 4);
            }
        }
        if (!e->arms.empty()) {
            line(depth + 1, "ARMS " + std::to_string(e->arms.size()));
            for (const auto& arm : e->arms) {
                std::string a = "ARM @" + loc_str(arm.loc);
                a += " synthetic=" + bool_str(arm.synthetic);
                a += " guard=" + bool_str(arm.guard != nullptr);
                line(depth + 2, a);
                line(depth + 3, "PATTERN:");
                dump_pattern(arm.pattern, depth + 4);
                if (arm.guard) {
                    line(depth + 3, "GUARD:");
                    dump_expr(arm.guard, depth + 4);
                }
                line(depth + 3, "BODY:");
                dump_expr(arm.body, depth + 4);
            }
        }
        if (!e->lambda_params.empty()) {
            line(depth + 1, "LAMBDA_PARAMS " + std::to_string(e->lambda_params.size()));
            for (const auto& p : e->lambda_params) dump_lambda_param(p, depth + 2);
        }
        if (e->block) {
            line(depth + 1, "BLOCK:");
            dump_block(e->block, depth + 2);
        }
        if (e->lambda_body) {
            line(depth + 1, "LAMBDA_BODY:");
            dump_expr(e->lambda_body, depth + 2);
        }
        if (e->lambda_ret) {
            line(depth + 1, "LAMBDA_RET:");
            dump_type(e->lambda_ret, depth + 2);
        }
    }

    void dump_block(const BlockPtr& b, int depth) {
        if (!b) {
            line(depth, "BLOCK none");
            return;
        }
        std::string s = "BLOCK @" + loc_str(b->loc);
        s += " stmts=" + std::to_string(b->stmts.size());
        s += " tail=" + bool_str(b->tail != nullptr);
        line(depth, s);
        if (!b->stmts.empty()) {
            line(depth + 1, "STMTS " + std::to_string(b->stmts.size()));
            for (const auto& st : b->stmts) dump_stmt(st, depth + 2);
        }
        if (b->tail) {
            line(depth + 1, "TAIL:");
            dump_expr(b->tail, depth + 2);
        }
    }

    void dump_stmt(const StmtPtr& st, int depth) {
        if (!st) {
            line(depth, "STMT none");
            return;
        }
        static const char* kinds[] = {"Let", "Var", "Expr", "Assign", "Return",
                                      "Break", "Continue", "While", "For", "Loop",
                                      "Block"};
        std::string s = "STMT @" + loc_str(st->loc);
        s += " kind=" + std::string(kinds[static_cast<int>(st->kind)]);
        s += " name=" + esc(st->name);
        s += " op=" + esc(st->op);
        s += " iter_name=" + esc(st->iter_name);
        s += " type_ann=" + bool_str(st->type_ann != nullptr);
        s += " expr=" + bool_str(st->expr != nullptr);
        s += " target=" + bool_str(st->target != nullptr);
        s += " value=" + bool_str(st->value != nullptr);
        s += " block=" + bool_str(st->block != nullptr);
        s += " iter_expr=" + bool_str(st->iter_expr != nullptr);
        line(depth, s);
        if (st->type_ann) {
            line(depth + 1, "TYPE_ANN:");
            dump_type(st->type_ann, depth + 2);
        }
        if (st->expr) {
            line(depth + 1, "EXPR:");
            dump_expr(st->expr, depth + 2);
        }
        if (st->target) {
            line(depth + 1, "TARGET:");
            dump_expr(st->target, depth + 2);
        }
        if (st->value) {
            line(depth + 1, "VALUE:");
            dump_expr(st->value, depth + 2);
        }
        if (st->block) {
            line(depth + 1, "BLOCK:");
            dump_block(st->block, depth + 2);
        }
        if (st->iter_expr) {
            line(depth + 1, "ITER_EXPR:");
            dump_expr(st->iter_expr, depth + 2);
        }
    }

    void dump_fn(const FnDeclPtr& f, int depth) {
        if (!f) {
            line(depth, "FN none");
            return;
        }
        std::string s = "FN @" + loc_str(f->loc);
        s += " name=" + esc(f->name);
        s += " unsafe=" + bool_str(f->is_unsafe);
        s += " extern=" + bool_str(f->is_extern);
        s += " abi=" + esc(f->extern_abi);
        s += " type_params=" + std::to_string(f->type_params.size());
        s += " params=" + std::to_string(f->params.size());
        s += " ret=" + bool_str(f->ret_type != nullptr);
        s += " body=" + bool_str(f->body != nullptr);
        line(depth, s);
        dump_attr(f, depth + 1);
        dump_type_params(f->type_params, depth + 1);
        if (!f->params.empty()) {
            line(depth + 1, "PARAMS " + std::to_string(f->params.size()));
            for (const auto& p : f->params) dump_param(p, depth + 2);
        }
        if (f->ret_type) {
            line(depth + 1, "RET:");
            dump_type(f->ret_type, depth + 2);
        }
        if (f->body) {
            line(depth + 1, "BODY:");
            dump_block(f->body, depth + 2);
        }
    }

    void dump_struct(const StructDeclPtr& d, int depth) {
        if (!d) {
            line(depth, "STRUCT none");
            return;
        }
        std::string s = "STRUCT @" + loc_str(d->loc);
        s += " name=" + esc(d->name);
        s += " type_params=" + std::to_string(d->type_params.size());
        s += " fields=" + std::to_string(d->fields.size());
        s += " reprC=" + bool_str(d->reprC);
        s += " reprPacked=" + bool_str(d->reprPacked);
        s += " reprAlign=" + std::to_string(d->reprAlign);
        s += " " + hooks_str(d->hooks);
        line(depth, s);
        dump_type_params(d->type_params, depth + 1);
        if (!d->fields.empty()) {
            line(depth + 1, "FIELDS " + std::to_string(d->fields.size()));
            for (const auto& f : d->fields) dump_struct_field(f, depth + 2);
        }
    }

    void dump_enum(const EnumDeclPtr& d, int depth) {
        if (!d) {
            line(depth, "ENUM none");
            return;
        }
        std::string s = "ENUM @" + loc_str(d->loc);
        s += " name=" + esc(d->name);
        s += " type_params=" + std::to_string(d->type_params.size());
        s += " variants=" + std::to_string(d->variants.size());
        s += " reprC=" + bool_str(d->reprC);
        s += " reprPacked=" + bool_str(d->reprPacked);
        s += " reprAlign=" + std::to_string(d->reprAlign);
        s += " " + hooks_str(d->hooks);
        line(depth, s);
        dump_type_params(d->type_params, depth + 1);
        if (!d->variants.empty()) {
            line(depth + 1, "VARIANTS " + std::to_string(d->variants.size()));
            for (const auto& v : d->variants) {
                std::string vs = "VARIANT @" + loc_str(v.loc);
                vs += " name=" + esc(v.name);
                vs += " field_types=" + std::to_string(v.field_types.size());
                line(depth + 2, vs);
                if (!v.field_types.empty()) {
                    line(depth + 3, "FIELD_TYPES " + std::to_string(v.field_types.size()));
                    for (const auto& t : v.field_types) dump_type(t, depth + 4);
                }
            }
        }
    }

    void dump_trait(const TraitDeclPtr& d, int depth) {
        if (!d) {
            line(depth, "TRAIT none");
            return;
        }
        std::string s = "TRAIT @" + loc_str(d->loc);
        s += " name=" + esc(d->name);
        s += " supertraits=" + bounds_str(d->supertraits);
        s += " assoc_types=" + std::to_string(d->assoc_types.size());
        s += " methods=" + std::to_string(d->methods.size());
        s += " " + hooks_str(d->hooks);
        line(depth, s);
        if (!d->assoc_types.empty()) {
            line(depth + 1, "ASSOC_TYPES " + std::to_string(d->assoc_types.size()));
            for (const auto& a : d->assoc_types) {
                std::string as = "ASSOC_TYPE @" + loc_str(a.loc);
                as += " name=" + esc(a.name);
                as += " bounds=" + bounds_str(a.bounds);
                as += " default_type=" + bool_str(a.default_type != nullptr);
                line(depth + 2, as);
                if (a.default_type) {
                    line(depth + 3, "DEFAULT_TYPE:");
                    dump_type(a.default_type, depth + 4);
                }
            }
        }
        if (!d->methods.empty()) {
            line(depth + 1, "METHODS " + std::to_string(d->methods.size()));
            for (const auto& m : d->methods) dump_fn(m, depth + 2);
        }
    }

    void dump_impl(const ImplDeclPtr& d, int depth) {
        if (!d) {
            line(depth, "IMPL none");
            return;
        }
        std::string s = "IMPL @" + loc_str(d->loc);
        s += " trait_name=" + esc(d->trait_name);
        s += " type_params=" + std::to_string(d->type_params.size());
        s += " target=" + bool_str(d->target != nullptr);
        s += " assoc_types=" + std::to_string(d->assoc_types.size());
        s += " methods=" + std::to_string(d->methods.size());
        s += " " + hooks_str(d->hooks);
        line(depth, s);
        dump_type_params(d->type_params, depth + 1);
        if (d->target) {
            line(depth + 1, "TARGET:");
            dump_type(d->target, depth + 2);
        }
        if (!d->assoc_types.empty()) {
            line(depth + 1, "ASSOC_TYPES " + std::to_string(d->assoc_types.size()));
            for (const auto& b : d->assoc_types) {
                std::string bs = "ASSOC_BINDING @" + loc_str(b.loc);
                bs += " name=" + esc(b.name);
                bs += " type=" + bool_str(b.type != nullptr);
                line(depth + 2, bs);
                if (b.type) {
                    line(depth + 3, "TYPE:");
                    dump_type(b.type, depth + 4);
                }
            }
        }
        if (!d->methods.empty()) {
            line(depth + 1, "METHODS " + std::to_string(d->methods.size()));
            for (const auto& m : d->methods) dump_fn(m, depth + 2);
        }
    }

    void dump_const(const ConstDeclPtr& d, int depth) {
        if (!d) {
            line(depth, "CONST none");
            return;
        }
        std::string s = "CONST @" + loc_str(d->loc);
        s += " name=" + esc(d->name);
        s += " type_ann=" + bool_str(d->type_ann != nullptr);
        s += " value=" + bool_str(d->value != nullptr);
        s += " " + hooks_str(d->hooks);
        line(depth, s);
        if (d->type_ann) {
            line(depth + 1, "TYPE_ANN:");
            dump_type(d->type_ann, depth + 2);
        }
        if (d->value) {
            line(depth + 1, "VALUE:");
            dump_expr(d->value, depth + 2);
        }
    }

    void dump_alias(const TypeAliasDeclPtr& d, int depth) {
        if (!d) {
            line(depth, "ALIAS none");
            return;
        }
        std::string s = "ALIAS @" + loc_str(d->loc);
        s += " name=" + esc(d->name);
        s += " target=" + bool_str(d->target != nullptr);
        s += " " + hooks_str(d->hooks);
        line(depth, s);
        if (d->target) {
            line(depth + 1, "TARGET:");
            dump_type(d->target, depth + 2);
        }
    }

    void dump_import(const ImportDeclPtr& d, int depth) {
        if (!d) {
            line(depth, "IMPORT none");
            return;
        }
        std::string s = "IMPORT @" + loc_str(d->loc);
        s += " path=" + esc(d->path);
        s += " " + hooks_str(d->hooks);
        line(depth, s);
    }

    void dump_test(const TestDeclPtr& d, int depth) {
        if (!d) {
            line(depth, "TEST none");
            return;
        }
        std::string s = "TEST @" + loc_str(d->loc);
        s += " name=" + esc(d->name);
        s += " body=" + bool_str(d->body != nullptr);
        s += " " + hooks_str(d->hooks);
        line(depth, s);
        if (d->body) {
            line(depth + 1, "BODY:");
            dump_block(d->body, depth + 2);
        }
    }
};

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    std::ifstream in(argv[1], std::ios::binary);
    if (!in) {
        std::cout << "READERR\tcannot open file\n";
        return 2;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string src = ss.str();
    try {
        Lexer lexer(src, argv[1]);
        auto tokens = lexer.tokenize();
        Parser parser(std::move(tokens), argv[1]);
        Program program = parser.parseProgram();
        Dumper d;
        d.dump_program(program);
        std::cout << d.out.str();
    } catch (const CompileError& e) {
        std::cout << "ERR\t" << e.loc.line << "\t" << e.loc.col << "\t" << e.what() << "\n";
    }
    return 0;
}
