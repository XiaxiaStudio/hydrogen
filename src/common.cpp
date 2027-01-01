#include "common.hpp"
#include "explain.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <regex>

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

namespace {

std::string& diagnosticFormatStorage() {
    static std::string fmt = "human";
    return fmt;
}

std::string& diagnosticLanguageStorage() {
    static std::string lang = "en";
    return lang;
}

std::string& diagnosticColorStorage() {
    static std::string mode = "auto";
    return mode;
}

bool hasSub(const std::string& s, const char* p) { return s.find(p) != std::string::npos; }
bool startsWith(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }

}  // namespace

void setDiagnosticFormat(const std::string& fmt) {
    diagnosticFormatStorage() = (fmt == "json") ? "json" : "human";
}

std::string diagnosticFormat() { return diagnosticFormatStorage(); }

void setDiagnosticLanguage(const std::string& lang) {
    std::string v;
    for (char c : lang) v.push_back((char)std::tolower((unsigned char)c));
    if (v == "zh" || v == "zh-cn" || v == "zh_cn" || v == "cn" || v == "chinese")
        diagnosticLanguageStorage() = "zh-CN";
    else
        diagnosticLanguageStorage() = "en";
}

std::string diagnosticLanguage() { return diagnosticLanguageStorage(); }

void setDiagnosticColor(const std::string& mode) {
    if (mode == "always" || mode == "never" || mode == "auto")
        diagnosticColorStorage() = mode;
    else
        diagnosticColorStorage() = "auto";
}

std::string diagnosticColor() { return diagnosticColorStorage(); }

std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)c);
                    out += buf;
                } else {
                    out.push_back((char)c);
                }
        }
    }
    return out;
}

static std::string shortHelpForCode(const std::string& code) {
    static const std::pair<const char*, const char*> table[] = {
        {"H0001", "check the path, import location, or hydrogen.toml entry"},
        {"H0002", "run 'hydrogen help' and check option names/targets"},
        {"H0100", "syntax error near the caret; see 'hydrogen explain H0100'"},
        {"H0101", "unexpected token/character; check delimiters and keywords near the caret"},
        {"H0102", "close the string or block-comment literal"},
        {"H0103", "a delimiter or keyword is missing before this point"},
        {"H0104", "invalid literal; see 'hydrogen explain H0104'"},
        {"H0200", "types must match exactly; use to_float()/to_int()/str() conversions"},
        {"H0201", "operator not defined for these operands; convert values first"},
        {"H0202", "argument count mismatch; check the signature or {} placeholders"},
        {"H0203", "make the error type match the function return type, or use match"},
        {"H0204", "value/type cannot be formatted or does not satisfy container requirements"},
        {"H0701", "invalid atomic ordering/sync usage; check SPEC atomics/sync rules"},
        {"H0300", "unknown name: check spelling, imports, or scope"},
        {"H0301", "no such field/method/associated item; check the type's docs"},
        {"H0302", "duplicate definition; rename or merge"},
        {"H0303", "binding is immutable: declare with 'var' or copy first"},
        {"H0304", "reserved name or statement in an invalid position"},
        {"H0400", "match is not exhaustive: add missing arms or a '_' arm"},
        {"H0401", "unreachable arm: remove it or reorder arms"},
        {"H0402", "pattern does not match the value type or has invalid bindings"},
        {"H0403", "for iterates Array/String/range/Iterator; ranges only directly in for"},
        {"H0500", "implement required trait items with matching signatures"},
        {"H0501", "trait is not object-safe for dyn Trait; use generics or change the trait"},
        {"H0502", "recursive value type: break the cycle with Box<T>"},
        {"H0503", "check generic type arguments/bounds; generic traits/aliases unsupported"},
        {"H0600", "FFI declaration/ABI issue; see 'hydrogen explain ffi'"},
        {"H0601", "attribute/hook misuse; see 'hydrogen explain H0601'"},
        {"H0700", "unsafe operation requires an unsafe block or unsafe fn"},
        {"H0800", "constant must be compile-time evaluable"},
        {"H0801", "compiler limit exceeded: split or simplify the code"},
        {"H0802", "feature not supported on this target/backend; see SPEC platform matrix"},
        {"H0900", "internal or uncategorized error; report with a minimal repro"},
        {"H0901", "cannot run this target on the current host; see 'hydrogen explain H0901'"},
    };
    for (const auto& row : table) {
        if (code == row.first) return row.second;
    }
    return "";
}

static std::string shortHelpForCodeZh(const std::string& code) {
    static const std::pair<const char*, const char*> table[] = {
        {"H0001", "检查路径、import 位置或 hydrogen.toml 配置"},
        {"H0002", "运行 'hydrogen help' 并检查选项名/目标"},
        {"H0100", "光标附近存在语法错误；见 'hydrogen explain H0100'"},
        {"H0101", "意外的 token/字符；检查光标附近的分隔符和关键字"},
        {"H0102", "闭合字符串或块注释字面量"},
        {"H0103", "此处之前缺少分隔符或关键字"},
        {"H0104", "非法字面量；见 'hydrogen explain H0104'"},
        {"H0200", "类型必须完全匹配；使用 to_float()/to_int()/str() 转换"},
        {"H0201", "运算符未对这些操作数定义；先转换值"},
        {"H0202", "参数数量不匹配；检查签名或 {} 占位符"},
        {"H0203", "让错误类型匹配函数返回类型，或使用 match"},
        {"H0204", "值/类型无法格式化，或不满足容器要求"},
        {"H0701", "原子/同步原语用法无效；检查 SPEC 的原子/同步规则"},
        {"H0300", "未知名称：检查拼写、import 或作用域"},
        {"H0301", "类型没有该字段/方法/关联项；查阅类型文档"},
        {"H0302", "重复定义；重命名或合并"},
        {"H0303", "绑定不可变：用 'var' 声明或先复制"},
        {"H0304", "保留名或语句位置不合法"},
        {"H0400", "match 未穷尽：添加缺失分支或 '_' 分支"},
        {"H0401", "不可达分支：移除或调整顺序"},
        {"H0402", "模式与值类型不匹配，或绑定无效"},
        {"H0403", "for 可迭代 Array/String/范围/Iterator；范围只能直接用于 for"},
        {"H0500", "用匹配的签名实现所需 trait 项"},
        {"H0501", "trait 不满足对象安全，不能用于 dyn Trait；改用泛型或修改 trait"},
        {"H0502", "递归值类型：用 Box<T> 打破循环"},
        {"H0503", "检查泛型类型实参/约束；泛型 trait/别名用法"},
        {"H0600", "FFI 声明/ABI 问题；见 'hydrogen explain ffi'"},
        {"H0601", "属性/钩子误用；见 'hydrogen explain H0601'"},
        {"H0700", "unsafe 操作需要 unsafe 块或 unsafe fn"},
        {"H0800", "常量必须可在编译期求值"},
        {"H0801", "超出编译器限制：拆分或简化代码"},
        {"H0802", "当前目标/后端不支持该特性；见 SPEC 平台矩阵"},
        {"H0900", "内部或未分类错误；请附最小复现报告"},
        {"H0901", "无法在当前宿主运行该目标；见 'hydrogen explain H0901'"},
    };
    for (const auto& row : table) {
        if (code == row.first) return row.second;
    }
    return "";
}

static std::string helpForCode(const std::string& code) {
    if (diagnosticLanguage() == "zh-CN") {
        std::string zh = shortHelpForCodeZh(code);
        if (!zh.empty()) return zh;
    }
    return shortHelpForCode(code);
}

struct ZhRule {
    const char* pattern;
    const char* replacement;
};

static const std::vector<ZhRule>& zhRules() {
    static const std::vector<ZhRule> rules = {
        // Type / name / mutability
        {R"(^type mismatch: expected (.+), found (.+)$)", "类型不匹配：期望 $1，实际为 $2"},
        {R"(^expected (.+), found (.+)$)", "期望 $1，实际为 $2"},
        {R"(^expected (.+)$)", "期望 $1"},
        {R"(^unknown identifier '(.+)'$)", "未知标识符 '$1'"},
        {R"(^unknown type '(.+)'$)", "未知类型 '$1'"},
        {R"(^unknown enum '(.+)'$)", "未知枚举 '$1'"},
        {R"(^unknown struct '(.+)'$)", "未知结构体 '$1'"},
        {R"(^unknown trait '(.+)'$)", "未知 trait '$1'"},
        {R"(^unknown trait '(.+)' in '(.+)'$)", "在 '$2' 中未知的 trait '$1'"},
        {R"(^unknown trait '(.+)' in bound of type parameter '(.+)'$)", "类型参数 '$2' 的约束中未知的 trait '$1'"},
        {R"(^unknown function '(.+)'$)", "未知函数 '$1'"},
        {R"(^unknown symbol '(.+)'$)", "未知符号 '$1'"},
        {R"(^unknown field '(.+)' on type '(.+)'$)", "类型 '$2' 没有字段 '$1'"},
        {R"(^unknown weight '(.+)' on type '(.+)'$)", "类型 '$2' 没有权重 '$1'"},
        {R"(^duplicate function '(.+)'$)", "重复的函数 '$1'"},
        {R"(^duplicate method '(.+)' for type '(.+)'$)", "类型 '$2' 上重复的方法 '$1'"},
        {R"(^duplicate type name '(.+)'$)", "重复的类型名 '$1'"},
        {R"(^duplicate type parameter '(.+)'$)", "重复的类型参数 '$1'"},
        {R"(^duplicate pattern binding '(.+)'$)", "重复的模式绑定 '$1'"},
        {R"(^duplicate associated type '(.+)' in impl of trait '(.+)'$)", "trait '$2' 的实现中重复的关联类型 '$1'"},
        {R"(^duplicate field '(.+)'$)", "重复的字段 '$1'"},
        {R"(^duplicate variant '(.+)'$)", "重复的变体 '$1'"},
        {R"(^duplicate parameter '(.+)'$)", "重复的参数 '$1'"},
        {R"(^duplicate variable '(.+)'$)", "重复的变量 '$1'"},
        {R"(^'(.+)' is immutable$)", "'$1' 是不可变绑定"},
        {R"(^cannot mutate assignment target: '(.+)' is immutable$)", "无法修改赋值目标：'$1' 是不可变绑定"},
        {R"(^cannot mutate assignment target: '(.+)' is captured by value in a closure$)", "无法修改赋值目标：'$1' 被闭包按值捕获"},
        {R"(^cannot mutate receiver of mutating method '(.+)': '(.+)' is immutable$)", "无法修改可变方法 '$1' 的接收者：'$2' 是不可变绑定"},
        {R"(^cannot mutate receiver of mutating method '(.+)': '(.+)' is not a mutable variable$)", "无法修改可变方法 '$1' 的接收者：'$2' 不是可变变量"},
        {R"(^cannot mutate '(.+)': (.+)$)", "无法修改 '$1'：$2"},
        {R"(^break is only allowed inside a loop$)", "break 只能用于循环内部"},
        {R"(^continue is only allowed inside a loop$)", "continue 只能用于循环内部"},
        {R"(^return is only allowed inside a function$)", "return 只能用于函数内部"},
        {R"(^'(.+)' is only allowed inside async functions$)", "'$1' 只能在 async 函数内使用"},
        {R"(^main\(\) cannot be async$)", "main() 不能声明为 async"},
        {R"(^main\(\) cannot be generic$)", "main() 不能声明为泛型"},
        // Syntax / literals
        {R"(^unexpected character '(.+)'$)", "意外的字符 '$1'"},
        {R"(^unexpected token(.+)$)", "意外的 token$1"},
        {R"(^unexpected end of (?:file|input)$)", "输入意外结束"},
        {R"(^unterminated string literal$)", "字符串字面量未闭合"},
        {R"(^unterminated character literal$)", "字符字面量未闭合"},
        {R"(^unterminated block comment$)", "块注释未闭合"},
        {R"(^integer literal out of range: (.+)$)", "整数字面量超出范围：$1"},
        {R"(^invalid integer literal(.*)$)", "非法整数字面量$1"},
        {R"(^invalid float literal(.*)$)", "非法浮点数字面量$1"},
        {R"(^invalid (?:\\u|\\x) escape(.*)$)", "非法转义序列$1"},
        // Import / files
        {R"(^cannot resolve import '(.+)'$)", "无法解析 import '$1'"},
        {R"(^empty import path$)", "import 路径为空"},
        {R"(^cannot open file: (.+)$)", "无法打开文件：$1"},
        {R"(^cannot read file: (.+)$)", "无法读取文件：$1"},
        {R"(^cannot write file: (.+)$)", "无法写入文件：$1"},
        {R"(^cannot create file: (.+)$)", "无法创建文件：$1"},
        {R"(^file not found: (.+)$)", "找不到文件：$1"},
        // Match / patterns / control flow
        {R"(^non-exhaustive match; add a wildcard '_' arm or cover every case \(array patterns require a '_' catch-all arm unless every length and element is covered\)$)", "match 未穷尽；数组模式需要 '_' 兜底分支，除非覆盖所有长度和元素"},
        {R"(^non-exhaustive match; add a wildcard '_' arm or cover every case$)", "match 未穷尽；请添加通配符 '_' 分支或覆盖所有情况"},
        {R"(^non-exhaustive match(.*)$)", "match 未穷尽$1"},
        {R"(^unreachable match arm after a catch-all pattern$)", "通配模式之后存在不可达的 match 分支"},
        {R"(^or-pattern bindings are not supported yet; use separate arms or a guard$)", "尚不支持 or-pattern 绑定；请使用独立分支或 guard"},
        {R"(^range pattern has reversed or empty bounds$)", "范围模式的边界反向或为空"},
        {R"(^range pattern bounds must be integer literals$)", "范围模式边界必须是整数字面量"},
        {R"(^(string|integer|array|struct) pattern cannot match value of type (.+)$)", "$1 模式无法匹配类型 $2 的值"},
        {R"(^an array pattern may contain at most one rest pattern '\.\.'$)", "数组模式最多包含一个 rest 模式 '..'"},
        {R"(^for loop expects an Array, String, or range \(or an Iterator\), found (.+)$)", "for 循环期望 Array、String、范围或 Iterator，实际为 $1"},
        {R"(^range expressions are only allowed directly in for loops$)", "范围表达式只能直接用于 for 循环"},
        // Arguments / format
        {R"(^format string expects (\d+) argument\(s\), got (\d+)$)", "格式字符串期望 $1 个参数，实际得到 $2 个"},
        {R"(^format string expects (\d+) argument\(s\), got (\d+), but (.+)$)", "格式字符串期望 $1 个参数，实际得到 $2 个，但 $3"},
        {R"(^invalid format string: (.+)$)", "非法格式字符串：$1"},
        {R"(^function '(.+)' expects (\d+) argument\(s\), got (\d+)$)", "函数 '$1' 期望 $2 个参数，实际得到 $3 个"},
        {R"(^method '(.+)' expects (\d+) argument\(s\), got (\d+)\)$)", "方法 '$1' 期望 $2 个参数，实际得到 $3 个"},
        // Operators
        {R"(^operator '(.+)' is not defined for (.+)$)", "运算符 '$1' 未对 $2 定义"},
        {R"(^operator '(.+)' requires matching Int, Float, or String operands, found (.+) and (.+)$)", "运算符 '$1' 需要类型匹配的 Int、Float 或 String 操作数，实际为 $2 和 $3"},
        // Generic / trait arguments
        {R"(^type '(.+)' expects (\d+) type argument\(s\), got (\d+)$)", "类型 '$1' 期望 $2 个类型实参，实际得到 $3 个"},
        {R"(^type '(.+)' expects (\d+) type argument\(s\) and (\d+) const argument\(s\), got (\d+)$)", "类型 '$1' 期望 $2 个类型实参和 $3 个 const 实参，实际得到 $4 个"},
        {R"(^trait '(.+)' expects (\d+) type argument, got (\d+)$)", "trait '$1' 期望 $2 个类型实参，实际得到 $3 个"},
        {R"(^trait '(.+)' expects (\d+) type arguments, got (\d+)$)", "trait '$1' 期望 $2 个类型实参，实际得到 $3 个"},
        {R"(^wrong number of type arguments for function '(.+)'$)", "函数 '$1' 的类型实参数量错误"},
        {R"(^cannot infer type argument (\d+) of enum '(.+)'; add a type annotation$)", "无法推断枚举 '$2' 的第 $1 个类型实参；请添加类型标注"},
        {R"(^cannot infer type parameter '(.+)' of method '(.+)'$)", "无法推断方法 '$2' 的类型参数 '$1'"},
        {R"(^cannot infer the const arguments of struct '(.+)'; add a type annotation$)", "无法推断结构体 '$1' 的 const 实参；请添加类型标注"},
        {R"(^type parameter '(.+)' has no trait bound declaring associated type '(.+)' \(add a trait bound that declares it\)$)", "类型参数 '$1' 没有声明关联类型 '$2' 的 trait 约束（请添加声明它的 trait 约束）"},
        {R"(^const argument for parameter '(.+)' must be a non-negative integer literal or integer constant$)", "参数 '$1' 的 const 实参必须是非负整数字面量或整数常量"},
        {R"(^const generic parameters are only supported on structs, functions, methods and impl blocks$)", "const 泛型参数仅支持用于 struct、函数、方法和 impl 块"},
        {R"(^const generic parameters on methods are not supported yet$)", "方法上的 const 泛型参数尚未支持"},
        {R"(^const generic parameter '(.+)' must have type Int$)", "const 泛型参数 '$1' 的类型必须为 Int"},
        {R"(^generic function '(.+)' has const generic parameters; call it with explicit type and const arguments$)", "泛型函数 '$1' 带有 const 泛型参数；调用时必须显式写出类型和 const 实参"},
        {R"(^main\(\) cannot be generic$)", "main() 不能声明为泛型"},
        // Traits / implementations
        {R"(^type '(.+)' does not implement trait '(.+)'$)", "类型 '$1' 未实现 trait '$2'"},
        {R"(^type '(.+)' does not implement trait '(.+)' required by '(.+)'$)", "类型 '$1' 未实现 trait '$2'（'$3' 的要求）"},
        {R"(^type '(.+)' does not implement trait '(.+)' required by associated type '(.+)' of trait '(.+)'$)", "类型 '$1' 未实现 trait '$2'（trait '$4' 的关联类型 '$3' 的要求）"},
        {R"(^type '(.+)' does not implement trait '(.+)' required by associated type projection '(.+)'$)", "类型 '$1' 未实现 trait '$2'（关联类型投影 '$3' 的要求）"},
        {R"(^type '(.+)' does not implement trait '(.+)' required by trait '(.+)' type parameter '(.+)' in impl of trait '(.+)'$)", "类型 '$1' 未实现 trait '$2'（trait '$5' 的实现中 trait '$3' 类型参数 '$4' 的要求）"},
        {R"(^type '(.+)' does not implement trait '(.+)'; cannot coerce to '(.+)'$)", "类型 '$1' 未实现 trait '$2'；无法强制转换为 '$3'"},
        {R"(^trait '(.+)' is already implemented for '(.+)'$)", "trait '$1' 已经为 '$2' 实现"},
        {R"(^impl of trait '(.+)' for type '(.+)' requires trait '(.+)' to be implemented too$)", "为类型 '$2' 实现 trait '$1' 还要求实现 trait '$3'"},
        {R"(^trait impl for '(.+)' is missing method '(.+)'$)", "trait '$1' 的实现缺少方法 '$2'"},
        {R"(^trait impl for '(.+)' is missing associated type '(.+)'$)", "trait '$1' 的实现缺少关联类型 '$2'"},
        {R"(^trait '(.+)' has no associated type '(.+)'$)", "trait '$1' 没有关联类型 '$2'"},
        {R"(^no associated type '(.+)' for type '(.+)' \(no implemented trait declares it\)$)", "类型 '$2' 没有关联类型 '$1'（没有已实现的 trait 声明它）"},
        {R"(^no associated type '(.+)' for type '(.+)'$)", "类型 '$2' 没有关联类型 '$1'"},
        {R"(^ambiguous trait method '(.+)' for type '(.+)' \(implemented by traits '(.+)'\); add a type annotation to select one$)", "类型 '$2' 的 trait 方法 '$1' 存在歧义（由 trait '$3' 实现）；请添加类型标注以选择"},
        {R"(^trait '(.+)' is not object safe: generic traits cannot be used as trait objects; use a generic type parameter with a trait bound instead$)", "trait '$1' 不满足对象安全：泛型 trait 不能用作 trait 对象；请改用带 trait 约束的泛型类型参数"},
        {R"(^trait '(.+)' is not object safe: trait declares associated type '(.+)'; associated types are not supported in trait objects$)", "trait '$1' 不满足对象安全：声明了关联类型 '$2'；trait 对象不支持关联类型"},
        {R"(^trait '(.+)' is not object safe: method '(.+)' is generic; a trait object cannot dispatch to a generic method$)", "trait '$1' 不满足对象安全：方法 '$2' 是泛型方法；trait 对象不能动态派发到泛型方法"},
        {R"(^trait '(.+)' is not object safe: method '(.+)' parameter (\d+) uses Self; only the self receiver may be Self$)", "trait '$1' 不满足对象安全：方法 '$2' 的参数 $3 使用了 Self；只有 self 接收者可以是 Self"},
        {R"(^trait '(.+)' is not object safe: method '(.+)' returns Self \(or a type mentioning Self\); a trait object cannot dispatch to a method whose result type depends on Self$)", "trait '$1' 不满足对象安全：方法 '$2' 返回 Self（或包含 Self 的类型）；trait 对象不能动态派发到结果类型依赖 Self 的方法"},
        {R"(^trait '(.+)' has no associated functions: trait methods take self and are called on a 'dyn (.+)' value \(not '(.+)'\)$)", "trait '$1' 没有关联函数：trait 方法接收 self，应在 'dyn $2' 值上调用（不是 '$3'）"},
        {R"(^trait '(.+)' cannot be used as a type; use 'dyn (.+)'$)", "trait '$1' 不能直接用作类型；请使用 'dyn $2'"},
        {R"(^trait method '(.+)' must take self as its first parameter$)", "trait 方法 '$1' 必须以 self 作为第一个参数"},
        {R"(^method '(.+)' must take self$)", "方法 '$1' 必须接收 self"},
        {R"(^method '(.+)' return type does not match trait signature$)", "方法 '$1' 的返回类型与 trait 签名不匹配"},
        {R"(^method '(.+)' has wrong number of type parameters for trait '(.+)'$)", "方法 '$1' 的类型参数数量与 trait '$2' 不匹配"},
        {R"(^cannot coerce trait object '(.+)' to '(.+)'$)", "无法将 trait 对象 '$1' 强制转换为 '$2'"},
        {R"(^recursive associated type '(.+)' of trait '(.+)' for type '(.+)'$)", "类型 '$3' 的 trait '$2' 关联类型 '$1' 存在递归"},
        {R"(^recursive value type is not supported \(break the cycle with Box<T>\)$)", "不支持递归值类型（用 Box<T> 打破循环）"},
        {R"(^value of type (.+) cannot be formatted$)", "类型 $1 的值无法格式化"},
        {R"(^type '(.+)' has no associated constant '(.+)' \(expected (.+)\)$)", "类型 '$1' 没有关联常量 '$2'（期望 $3）"},
        // FFI / attributes / compiler limits
        {R"(^unknown extern ABI '([^']*)' \(supported: (.+)\)$)", "未知的 extern ABI '$1'（支持：$2）"},
        {R"(^extern functions cannot have a body$)", "extern 函数不能有函数体"},
        {R"(^attribute '#\[link_name\]' is only supported on extern functions$)", "属性 '#[link_name]' 只能用于 extern 函数"},
        {R"(^attribute '#\[link_name\]' requires a string literal argument: #\[link_name = "symbol"\]$)", "属性 '#[link_name]' 需要一个字符串字面量参数：#[link_name = \"symbol\"]"},
        {R"(^code is nested too deeply \(limit (\d+)\)$)", "代码嵌套过深（上限 $1）"},
        {R"(^file not found$)", "找不到文件"},
        {R"(^cannot open file$)", "无法打开文件"},
        {R"(^async methods are not supported yet; use an async free function$)", "尚不支持 async 方法；请使用 async 自由函数"},
        {R"(^no method '(.+)' on type '(.+)'$)", "类型 '$2' 没有方法 '$1'"},
        {R"(^no method '(.+)' on type parameter '(.+)' \(add a trait bound that declares it\)$)", "类型参数 '$2' 没有方法 '$1'（请添加声明它的 trait 约束）"},
        {R"(^no method '(.+)' on trait object '(.+)' \(only methods declared by trait '(.+)' can be called dynamically\)$)", "trait 对象 '$2' 没有方法 '$1'（只能动态调用 trait '$3' 声明的方法）"},
        {R"(^([A-Za-z_][A-Za-z0-9_]*) has no method '(.+)'$)", "$1 没有方法 '$2'"},
        {R"(^([A-Za-z_][A-Za-z0-9_]*) has no field '(.+)'$)", "$1 没有字段 '$2'"},
        {R"(^struct '(.+)' has no field '(.+)'$)", "结构体 '$1' 没有字段 '$2'"},
        {R"(^missing field '(.+)' in struct pattern for '(.+)' \(add '\.\.' to ignore the remaining fields\)$)", "结构体模式缺少字段 '$1'（类型 '$2'；添加 '..' 忽略其余字段）"},
        {R"(^cannot cast '(.+)' to '(.+)' \(supported casts: (.+)\)$)", "无法将 '$1' 转换为 '$2'（支持的转换：$3）"},
        {R"(^map key type must be (.*)$)", "Map 键类型必须是 $1"},
        {R"(^cannot infer the key/value types of Map::new\(\); add a type annotation \(e\.g\. (.+)\)$)", "无法推断 Map::new() 的键/值类型；请添加类型标注（例如 $1）"},
        {R"(^Map::new expects (\d+) type arguments, got (\d+)$)", "Map::new 期望 $1 个类型实参，实际得到 $2 个"},
        {R"(^type '(.+)' expects (\d+) type argument, got (\d+)$)", "类型 '$1' 期望 $2 个类型实参，实际得到 $3 个"},
        {R"(^static method '(.+)' must be called$)", "静态方法 '$1' 必须被调用"},
        {R"(^if let scrutinee cannot have type Never$)", "if let 的匹配对象不能是 Never 类型"},
        {R"(^impl Trait is only supported in function parameter and return position$)", "impl Trait 仅支持用于函数参数和返回位置"},
        {R"(^impl Trait return position supports a single trait bound$)", "impl Trait 返回位置仅支持单个 trait 约束"},
        {R"(^cannot mutate receiver of mutating method '(.+)': expression is not a mutable place$)", "无法修改可变方法 '$1' 的接收者：表达式不是可变位置"},
        {R"(^cannot compute size_of of type '(.+)' at compile time \(type must be concrete and sized\)$)", "无法在编译期计算类型 '$1' 的 size_of（类型必须具体且已知大小）"},
        {R"(^offset_of requires a struct type, found '(.+)'$)", "offset_of 需要结构体类型，实际为 '$1'"},
        {R"(^duplicate '#\[link_name\]' attribute$)", "重复的 '#[link_name]' 属性"},
        {R"(^#\[link_name\] symbol must not be empty$)", "#[link_name] 符号不能为空"},
        {R"(^#[\[link_name\]] symbol must not be empty$)", "#[link_name] 符号不能为空"},
        {R"(^internal error: (.*)$)", "内部错误：$1"},
    };
    return rules;
}

struct CompiledZhRule {
    std::regex re;
    std::string replacement;
};

static const std::vector<CompiledZhRule>& compiledZhRules() {
    static const std::vector<CompiledZhRule> compiled = [] {
        std::vector<CompiledZhRule> out;
        for (const auto& rule : zhRules()) {
            try {
                out.push_back(CompiledZhRule{
                    std::regex(rule.pattern, std::regex::ECMAScript), rule.replacement});
            } catch (const std::regex_error&) {
                // A malformed rule is ignored; the English message is used instead.
            }
        }
        return out;
    }();
    return compiled;
}

std::string localizeDiagnosticMessage(const std::string& message) {
    if (diagnosticLanguage() != "zh-CN") return message;
    std::string prefix;
    std::string body = message;
    if (body.rfind("x64 backend: ", 0) == 0) {
        prefix = "x64 后端: ";
        body = body.substr(13);
    } else if (body.rfind("native backend: ", 0) == 0) {
        prefix = "native 后端: ";
        body = body.substr(16);
    }
    for (const auto& rule : compiledZhRules()) {
        if (std::regex_match(body, rule.re)) {
            std::smatch m;
            std::regex_search(body, m, rule.re);
            // Substitute $1..$9 using matched groups.
            std::string out;
            const std::string& fmt = rule.replacement;
            for (size_t i = 0; i < fmt.size(); ++i) {
                if (fmt[i] == '$' && i + 1 < fmt.size() && fmt[i + 1] >= '0' && fmt[i + 1] <= '9') {
                    size_t idx = (size_t)(fmt[i + 1] - '0');
                    if (idx < m.size()) out += m[idx].str();
                    ++i;
                } else {
                    out.push_back(fmt[i]);
                }
            }
            return prefix + out;
        }
    }
    return message;
}

DiagnosticInfo classifyDiagnostic(const std::string& message) {
    std::string code = "H0900";
    std::string m = message;
    bool backendPrefixed = false;
    for (const char* pre : {"x64 backend: ", "native backend: "}) {
        size_t n = std::strlen(pre);
        if (m.compare(0, n, pre) == 0) {
            m = m.substr(n);
            backendPrefixed = true;
            break;
        }
    }

    // --- transport/host and IO/CLI -------------------------------------
    if (backendPrefixed && (hasSub(m, "not supported") || hasSub(m, "unsupported"))) {
        code = "H0802";
    } else if (startsWith(m, "internal error")) {
        code = "H0900";
    } else if (hasSub(m, "cannot open file") || hasSub(m, "file not found") ||
               hasSub(m, "cannot read") || hasSub(m, "cannot write") ||
               hasSub(m, "failed to read") || hasSub(m, "failed to write") ||
               hasSub(m, "cannot resolve import") || hasSub(m, "empty import path") ||
               hasSub(m, "already exists") || hasSub(m, "cannot create") ||
               hasSub(m, "no .hydro files found") || hasSub(m, "cannot open ") ||
               hasSub(m, "not found:") || hasSub(m, "failed to create") ||
               hasSub(m, "hydrogen.toml [compiler]")) {
        code = "H0001";
    } else if (hasSub(m, "cannot execute") || hasSub(m, "cannot run") ||
               hasSub(m, "fork failed") || hasSub(m, "failed to spawn") ||
               hasSub(m, "waitpid failed")) {
        code = "H0901";
    } else if (hasSub(m, "unknown command") || hasSub(m, "unknown option") ||
               hasSub(m, "unknown build option") || hasSub(m, "unknown run option") ||
               hasSub(m, "unknown check option") || hasSub(m, "unknown test option") ||
               hasSub(m, "unknown fmt option") || hasSub(m, "unknown new option") ||
               hasSub(m, "unknown doc option") || hasSub(m, "unknown explain option") ||
               hasSub(m, "unknown tour option") || hasSub(m, "unknown doctor option") ||
               hasSub(m, "unknown target") || hasSub(m, "unknown backend") ||
               hasSub(m, "unexpected argument") || hasSub(m, "takes no arguments") ||
               hasSub(m, "accepts at most") || hasSub(m, "requires a value") ||
               hasSub(m, "requires a header name") || hasSub(m, "requires a library name") ||
               hasSub(m, "requires a path") || hasSub(m, "requires a number") ||
               hasSub(m, "requires an input") || hasSub(m, "requires exactly one") ||
               hasSub(m, "requires markdown|json") || hasSub(m, "no input file") ||
               hasSub(m, "is no longer supported: the C++ backend")) {
        code = "H0002";
    }
    // --- feature-specific groups (before generic fallbacks) ------------
    else if (hasSub(m, "extern") || hasSub(m, "ABI") || hasSub(m, "link_name") ||
             hasSub(m, "variadic") || hasSub(m, "FFI") || hasSub(m, "calling convention") ||
             hasSub(m, "C signature") || hasSub(m, "linker")) {
        code = "H0600";
    } else if (hasSub(m, "attribute") || hasSub(m, "#[") || hasSub(m, "global allocator") ||
               hasSub(m, "panic handler") || hasSub(m, "repr")) {
        code = "H0601";
    } else if (hasSub(m, "unsafe") || hasSub(m, "raw pointer") || hasSub(m, "raw_alloc") ||
               hasSub(m, "raw_free") || hasSub(m, "volatile") || hasSub(m, "pointer arithmetic") ||
               hasSub(m, "offset_of") || hasSub(m, "dereferenc") || hasSub(m, "null pointer")) {
        code = "H0700";
    } else if (hasSub(m, "non-exhaustive")) {
        code = "H0400";
    } else if (hasSub(m, "unreachable")) {
        code = "H0401";
    } else if (hasSub(m, "or-pattern") || hasSub(m, "pattern") ||
               hasSub(m, "cannot match value of type") || hasSub(m, "does not match struct")) {
        code = "H0402";
    } else if (hasSub(m, "for loop") || hasSub(m, "range expressions are only allowed")) {
        code = "H0403";
    } else if (hasSub(m, "not object safe") || hasSub(m, "object safety") ||
               hasSub(m, "object safe")) {
        code = "H0501";
    } else if (hasSub(m, "recursive")) {
        code = "H0502";
    } else if (hasSub(m, "main() cannot be generic") || hasSub(m, "main() cannot be async") ||
               hasSub(m, "'.await' is only allowed inside async functions")) {
        code = "H0304";
    } else if (hasSub(m, "const generic parameter") &&
               (hasSub(m, "must have type") || hasSub(m, "conflicts with a function parameter"))) {
        code = hasSub(m, "must have type") ? "H0200" : "H0302";
    } else if (hasSub(m, "const generic parameters are only supported")) {
        code = "H0503";
    } else if (hasSub(m, "const generic parameters are not supported on trait impls") ||
               hasSub(m, "const generic parameters not supported on trait methods") ||
               hasSub(m, "const generic parameters on methods are not supported yet") ||
               hasSub(m, "const generic parameters are not supported on trait methods")) {
        code = "H0802";
    } else if (hasSub(m, "has const generic parameters; call it")) {
        code = "H0503";
    } else if (hasSub(m, "const argument for parameter")) {
        code = "H0800";
    } else if (hasSub(m, "generic trait") || hasSub(m, "generic type alias") ||
               hasSub(m, "generic type") || hasSub(m, "generic method") ||
               hasSub(m, "type parameter") || hasSub(m, "type argument") ||
               hasSub(m, "type arguments") || hasSub(m, "impl Trait")) {
        code = "H0503";
    } else if (hasSub(m, "does not implement trait") || hasSub(m, "trait signature") ||
               hasSub(m, "trait impl") || hasSub(m, "trait method") ||
               hasSub(m, "is missing method") || hasSub(m, "is missing associated") ||
               hasSub(m, "must take self") || hasSub(m, "impl for") ||
               hasSub(m, "already implemented for") || hasSub(m, "trait '") ||
               hasSub(m, "cannot coerce trait object") ||
               hasSub(m, "missing method") || hasSub(m, "missing associated")) {
        code = "H0500";
    } else if (hasSub(m, "unknown identifier") || hasSub(m, "unknown type") ||
               hasSub(m, "unknown trait") || hasSub(m, "unknown enum") ||
               hasSub(m, "unknown struct") || hasSub(m, "unknown field") ||
               hasSub(m, "unknown function") || hasSub(m, "unknown symbol")) {
        code = "H0300";
    } else if (hasSub(m, "no method") || hasSub(m, "has no method") ||
               hasSub(m, "no field") || hasSub(m, "has no field") ||
               hasSub(m, "missing field") || hasSub(m, "no associated") ||
               hasSub(m, "has no associated") || hasSub(m, "ambiguous associated type")) {
        code = "H0301";
    } else if (hasSub(m, "duplicate") || hasSub(m, "already defined") ||
               hasSub(m, "already implemented") || hasSub(m, "redefin") ||
               hasSub(m, "conflicts with")) {
        code = "H0302";
    } else if (hasSub(m, "is immutable") || hasSub(m, "immutable") ||
               hasSub(m, "cannot assign") || hasSub(m, "cannot mutate") ||
               hasSub(m, "is being iterated over") || hasSub(m, "cannot modify") ||
               hasSub(m, "cannot be modified") || hasSub(m, "read-only")) {
        code = "H0303";
    } else if (hasSub(m, "is reserved") || hasSub(m, "only allowed inside") ||
               hasSub(m, "return is only allowed") || hasSub(m, "cannot be used as a type") ||
               hasSub(m, "is static; call it as") || hasSub(m, "must be called")) {
        code = "H0304";
    } else if (hasSub(m, "cannot be formatted") || hasSub(m, "equality-comparable") ||
               hasSub(m, "map key type must be")) {
        code = "H0204";
    } else if (hasSub(m, "ordering") || hasSub(m, "atomic") || hasSub(m, "Condvar") ||
               hasSub(m, "Mutex") || hasSub(m, "RwLock")) {
        code = "H0701";
    } else if (hasSub(m, "if let scrutinee cannot have type Never")) {
        code = "H0304";
    } else if (hasSub(m, "compile time") || hasSub(m, "compile-time") ||
               hasSub(m, "at compile")) {
        code = "H0800";
    } else if (hasSub(m, "error type mismatch") || hasSub(m, "`?`") ||
               hasSub(m, "requires an Option or Result")) {
        code = "H0203";
    } else if (hasSub(m, "needs a type annotation") || hasSub(m, "cannot infer") ||
               hasSub(m, "type annotation")) {
        code = "H0200";
    } else if (hasSub(m, "type mismatch") &&
               (hasSub(m, "expected ") || hasSub(m, "expects ")) && hasSub(m, ", found ")) {
        code = "H0200";
    } else if (hasSub(m, ", found ") &&
               [&]() {
                   size_t p = m.find(", found ");
                   size_t q = p + 8;
                   if (q >= m.size()) return false;
                   unsigned char c = (unsigned char)m[q];
                   return std::isupper(c) || m.compare(q, 3, "fn(") == 0 ||
                          m.compare(q, 4, "dyn ") == 0 || m[q] == '_';
               }()) {
        code = "H0200";
    } else if ((hasSub(m, "expects ") || hasSub(m, "field access")) && hasSub(m, ", found ")) {
        code = "H0200";
    } else if (hasSub(m, "operator") || hasSub(m, "operands")) {
        code = "H0201";
    } else if (hasSub(m, "format string") ||
               (hasSub(m, "expects ") && hasSub(m, "argument")) ||
               hasSub(m, "wrong number of arguments") || hasSub(m, "argument(s)") ||
               hasSub(m, "takes exactly")) {
        code = "H0202";
    } else if (hasSub(m, "nesting depth") || hasSub(m, "recursion depth") ||
               hasSub(m, "too many") || hasSub(m, "too deep") || hasSub(m, "exceeds") ||
               hasSub(m, "limit")) {
        code = "H0801";
    } else if (hasSub(m, "constant") || hasSub(m, "const ")) {
        code = "H0800";
    } else if (hasSub(m, "not supported") || hasSub(m, "unsupported")) {
        code = "H0802";
    }
    // --- syntax/lexer ---------------------------------------------------
    else if (hasSub(m, "unterminated") || hasSub(m, "unclosed")) {
        code = "H0102";
    } else if (startsWith(m, "unexpected character") || startsWith(m, "unexpected") ||
               hasSub(m, "unexpected token") || hasSub(m, "unexpected end of file") ||
               hasSub(m, "unexpected end of input")) {
        code = "H0101";
    } else if (hasSub(m, "invalid integer literal") || hasSub(m, "invalid float") ||
               hasSub(m, "invalid exponent") || hasSub(m, "invalid \\u escape") ||
               hasSub(m, "invalid \\x escape") || hasSub(m, "invalid escape") ||
               hasSub(m, "invalid character literal")) {
        code = "H0104";
    } else if (startsWith(m, "expected ") || hasSub(m, "expected '") ||
               hasSub(m, "expected a ") || hasSub(m, "expected an ") ||
               hasSub(m, "missing ") || hasSub(m, "unmatched") ||
               hasSub(m, "unclosed") || hasSub(m, "unexpected ")) {
        code = "H0103";
    } else if (hasSub(m, "syntax") || hasSub(m, "parse error")) {
        code = "H0100";
    }

    DiagnosticInfo info;
    info.code = code;
    if (const ExplainCodeEntry* e = findExplainCode(code)) {
        info.title = e->title;
    }
    info.help = helpForCode(code);
    return info;
}

std::string formatDiagnosticJson(const CompileError& e) {
    DiagnosticInfo info = classifyDiagnostic(e.what());
    std::string source;
    if (!e.loc.file.empty() && e.loc.line > 0) source = sourceLineAt(e.loc.file, e.loc.line);
    std::string msg = localizeDiagnosticMessage(e.what());
    std::ostringstream out;
    out << "{\"severity\":\"error\",\"code\":\"" << jsonEscape(info.code) << "\",\"title\":\""
        << jsonEscape(info.title) << "\",\"message\":\"" << jsonEscape(msg) << "\",\"file\":\""
        << jsonEscape(e.loc.file) << "\",\"line\":" << std::max(0, e.loc.line)
        << ",\"column\":" << std::max(0, e.loc.col) << ",\"source\":\"" << jsonEscape(source)
        << "\",\"help\":\"" << jsonEscape(info.help) << "\"}\n";
    return out.str();
}

static bool shouldUseDiagnosticColor() {
    const std::string mode = diagnosticColor();
    if (mode == "never") return false;
    if (mode == "always") return true;
    const char* noColor = std::getenv("NO_COLOR");
    if (noColor && *noColor) return false;
#if defined(_WIN32)
    // Windows consoles need virtual-terminal processing enabled explicitly;
    // auto color is therefore opt-in via color=always / --color always.
    return false;
#else
    return isatty(fileno(stderr)) != 0;
#endif
}

std::string readFileText(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open file: " + path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string sourceLineAt(const std::string& path, int line) {
    if (line <= 0) return "";
    std::ifstream in(path);
    if (!in) return "";
    std::string s;
    for (int i = 1; i <= line; ++i) {
        if (!std::getline(in, s)) return "";
    }
    if (!s.empty() && s.back() == '\r') s.pop_back();
    return s;
}

std::string formatDiagnostic(const CompileError& e) {
    if (diagnosticFormat() == "json") return formatDiagnosticJson(e);
    DiagnosticInfo info = classifyDiagnostic(e.what());
    std::ostringstream out;
    std::string msg = localizeDiagnosticMessage(e.what());
    const bool zh = diagnosticLanguage() == "zh-CN";
    const bool color = shouldUseDiagnosticColor();
    const std::string errorLabel = zh ? "错误" : "error";
    const std::string helpLabel = zh ? "帮助" : "help";
    constexpr size_t kMaxMsg = 400;
    if (msg.size() > kMaxMsg) {
        // Keep diagnostics bounded even when the offending token is a huge
        // literal/identifier; the caret still points at its start.
        msg = msg.substr(0, kMaxMsg) + "... (" + std::to_string(msg.size()) + " chars)";
    }
    out << e.loc.file << ":" << e.loc.line << ":" << e.loc.col << ": ";
    if (color) out << "\x1b[1;31m" << errorLabel << "\x1b[0m";
    else out << errorLabel;
    out << ": [" << info.code << "] " << msg << "\n";
    std::string line = sourceLineAt(e.loc.file, e.loc.line);
    if (!line.empty()) {
        int col = std::max(1, e.loc.col);
        // Keep diagnostics bounded on pathological single-line inputs: show a
        // window around the error column instead of the whole source line.
        constexpr int kMaxShown = 240;
        if ((int)line.size() > kMaxShown) {
            int start = std::max(0, std::min(col - 1 - 90, (int)line.size() - (kMaxShown - 20)));
            if (start < 0) start = 0;
            int end = std::min((int)line.size(), start + kMaxShown - 20);
            std::string prefix = start > 0 ? "..." : "";
            std::string suffix = end < (int)line.size() ? "..." : "";
            line = prefix + line.substr((size_t)start, (size_t)(end - start)) + suffix;
            col = col - start + (int)prefix.size();
        }
        out << "  " << line << "\n  ";
        for (int i = 1; i < col; ++i) {
            if (i - 1 < (int)line.size() && line[i - 1] == '\t') out << '\t';
            else out << ' ';
        }
        out << "^\n";
    }
    if (!info.help.empty()) {
        out << "  = ";
        if (color) out << "\x1b[1;36m" << helpLabel << "\x1b[0m";
        else out << helpLabel;
        out << ": " << info.help << "\n";
    }
    return out.str();
}
