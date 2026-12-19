#pragma once

// Minimal JSON library used by the compiler's LSP server.
// (The generated-program C++ runtime has been removed; the compiler itself is
// still implemented in C++20 and only needs JSON-RPC value parsing here.)

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace h {

struct PanicError : std::runtime_error {
    explicit PanicError(const std::string& msg) : std::runtime_error(msg) {}
};

// The type of diverging expressions (H's Never).  It converts to any type so
// that generated code can use it in return/assignment contexts.
struct Bottom {
    template <class T>
    operator T() const {
        throw PanicError("unreachable code reached");
    }
};

struct Unit {
    bool operator==(const Unit&) const = default;
};

inline std::ostream& operator<<(std::ostream& os, const Unit&) {
    return os << "()";
}

[[noreturn]] inline Bottom panic(const std::string& msg) {
    throw PanicError(msg);
}

[[noreturn]] inline Bottom unreachable_bottom() {
    throw PanicError("unreachable code reached");
}

// ---------------------------------------------------------------------------
// Option<T> / Result<T, E>
// ---------------------------------------------------------------------------

template <class T>
struct Option {
    struct h_v_Some_t {
        T _0;
        bool operator==(const h_v_Some_t&) const = default;
    };
    struct h_v_None_t {
        bool operator==(const h_v_None_t&) const = default;
    };
    using Variant = std::variant<h_v_Some_t, h_v_None_t>;
    Variant v;

    static Option h_make_Some(T _0) { return Option{h_v_Some_t{std::move(_0)}}; }
    static Option h_make_None() { return Option{h_v_None_t{}}; }

    bool is_some() const { return std::holds_alternative<h_v_Some_t>(v); }
    bool is_none() const { return std::holds_alternative<h_v_None_t>(v); }

    T unwrap() const {
        if (!is_some()) panic("unwrap() called on None");
        return std::get<h_v_Some_t>(v)._0;
    }
    T unwrap_or(T def) const {
        if (is_some()) return std::get<h_v_Some_t>(v)._0;
        return def;
    }
    T expect(const std::string& msg) const {
        if (!is_some()) panic(msg);
        return std::get<h_v_Some_t>(v)._0;
    }

    template <class Fn>
    auto map(Fn f) const -> Option<std::decay_t<decltype(f(std::declval<const T&>()))>> {
        using U = std::decay_t<decltype(f(std::declval<const T&>()))>;
        if (is_some()) return Option<U>::h_make_Some(f(std::get<h_v_Some_t>(v)._0));
        return Option<U>::h_make_None();
    }

    template <class Fn>
    auto and_then(Fn f) const -> std::decay_t<decltype(f(std::declval<const T&>()))> {
        using R = std::decay_t<decltype(f(std::declval<const T&>()))>;
        if (is_some()) return f(std::get<h_v_Some_t>(v)._0);
        return R::h_make_None();
    }

    bool operator==(const Option&) const = default;
};

template <class T, class E>
struct Result {
    struct h_v_Ok_t {
        T _0;
        bool operator==(const h_v_Ok_t&) const = default;
    };
    struct h_v_Err_t {
        E _0;
        bool operator==(const h_v_Err_t&) const = default;
    };
    using Variant = std::variant<h_v_Ok_t, h_v_Err_t>;
    Variant v;

    static Result h_make_Ok(T _0) { return Result{h_v_Ok_t{std::move(_0)}}; }
    static Result h_make_Err(E _0) { return Result{h_v_Err_t{std::move(_0)}}; }

    bool is_ok() const { return std::holds_alternative<h_v_Ok_t>(v); }
    bool is_err() const { return std::holds_alternative<h_v_Err_t>(v); }

    T unwrap() const {
        if (!is_ok()) panic("unwrap() called on Err");
        return std::get<h_v_Ok_t>(v)._0;
    }
    E unwrap_err() const {
        if (is_ok()) panic("unwrap_err() called on Ok");
        return std::get<h_v_Err_t>(v)._0;
    }
    T unwrap_or(T def) const {
        if (is_ok()) return std::get<h_v_Ok_t>(v)._0;
        return def;
    }
    T expect(const std::string& msg) const {
        if (!is_ok()) panic(msg);
        return std::get<h_v_Ok_t>(v)._0;
    }

    template <class Fn>
    auto map(Fn f) const -> Result<std::decay_t<decltype(f(std::declval<const T&>()))>, E> {
        using U = std::decay_t<decltype(f(std::declval<const T&>()))>;
        if (is_ok()) return Result<U, E>::h_make_Ok(f(std::get<h_v_Ok_t>(v)._0));
        return Result<U, E>::h_make_Err(std::get<h_v_Err_t>(v)._0);
    }

    template <class Fn>
    auto map_err(Fn f) const -> Result<T, std::decay_t<decltype(f(std::declval<const E&>()))>> {
        using F2 = std::decay_t<decltype(f(std::declval<const E&>()))>;
        if (is_ok()) return Result<T, F2>::h_make_Ok(std::get<h_v_Ok_t>(v)._0);
        return Result<T, F2>::h_make_Err(f(std::get<h_v_Err_t>(v)._0));
    }

    bool operator==(const Result&) const = default;
};

struct Json;

inline void json_append_utf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

inline void json_escape_string(const std::string& s, std::string& out) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
}

inline std::string json_number_to_string(double v) {
    if (!std::isfinite(v)) return "null";
    char buf[64];
    auto res = std::to_chars(buf, buf + sizeof(buf), v);
    if (res.ec != std::errc()) {
        std::snprintf(buf, sizeof(buf), "%.17g", v);
        return std::string(buf);
    }
    std::string out(buf, res.ptr);
    if (out.find('.') == std::string::npos && out.find('e') == std::string::npos &&
        out.find('E') == std::string::npos) {
        out += ".0";
    }
    return out;
}

struct Json {
    enum class Kind { Null, Bool, Int, Float, String, Array, Object };
    Kind kind = Kind::Null;
    bool b = false;
    int64_t i = 0;
    double f = 0.0;
    std::string s;
    std::shared_ptr<std::vector<Json>> arr;
    std::shared_ptr<std::map<std::string, Json>> obj;

    static Json make_null() { return Json{}; }
    static Json make_bool(bool v) {
        Json j;
        j.kind = Kind::Bool;
        j.b = v;
        return j;
    }
    static Json make_int(int64_t v) {
        Json j;
        j.kind = Kind::Int;
        j.i = v;
        return j;
    }
    static Json make_float(double v) {
        Json j;
        j.kind = Kind::Float;
        j.f = v;
        return j;
    }
    static Json make_string(std::string v) {
        Json j;
        j.kind = Kind::String;
        j.s = std::move(v);
        return j;
    }
    static Json make_array(std::vector<Json> v) {
        Json j;
        j.kind = Kind::Array;
        j.arr = std::make_shared<std::vector<Json>>(std::move(v));
        return j;
    }
    static Json make_object(std::unordered_map<std::string, Json> m) {
        Json j;
        j.kind = Kind::Object;
        j.obj = std::make_shared<std::map<std::string, Json>>();
        for (auto& kv : m) (*j.obj)[kv.first] = kv.second;
        return j;
    }

    bool is_null() const { return kind == Kind::Null; }
    bool is_bool() const { return kind == Kind::Bool; }
    bool is_int() const { return kind == Kind::Int; }
    bool is_float() const { return kind == Kind::Float; }
    bool is_string() const { return kind == Kind::String; }
    bool is_array() const { return kind == Kind::Array; }
    bool is_object() const { return kind == Kind::Object; }

    Option<bool> as_bool() const {
        if (kind != Kind::Bool) return Option<bool>::h_make_None();
        return Option<bool>::h_make_Some(b);
    }
    Option<int64_t> as_int() const {
        if (kind != Kind::Int) return Option<int64_t>::h_make_None();
        return Option<int64_t>::h_make_Some(i);
    }
    Option<double> as_float() const {
        if (kind == Kind::Float) return Option<double>::h_make_Some(f);
        if (kind == Kind::Int) return Option<double>::h_make_Some(static_cast<double>(i));
        return Option<double>::h_make_None();
    }
    Option<std::string> as_string() const {
        if (kind != Kind::String) return Option<std::string>::h_make_None();
        return Option<std::string>::h_make_Some(s);
    }
    Option<std::vector<Json>> as_array() const {
        if (kind != Kind::Array || !arr) return Option<std::vector<Json>>::h_make_None();
        return Option<std::vector<Json>>::h_make_Some(*arr);
    }
    Option<std::unordered_map<std::string, Json>> as_object() const {
        if (kind != Kind::Object || !obj) {
            return Option<std::unordered_map<std::string, Json>>::h_make_None();
        }
        std::unordered_map<std::string, Json> m;
        for (auto& kv : *obj) m[kv.first] = kv.second;
        return Option<std::unordered_map<std::string, Json>>::h_make_Some(std::move(m));
    }
    Option<Json> get(const std::string& key) const {
        if (kind != Kind::Object || !obj) return Option<Json>::h_make_None();
        auto it = obj->find(key);
        if (it == obj->end()) return Option<Json>::h_make_None();
        return Option<Json>::h_make_Some(it->second);
    }
    Option<Json> at(int64_t idx) const {
        if (kind != Kind::Array || !arr || idx < 0 ||
            static_cast<size_t>(idx) >= arr->size()) {
            return Option<Json>::h_make_None();
        }
        return Option<Json>::h_make_Some((*arr)[static_cast<size_t>(idx)]);
    }
    int64_t len() const {
        if (kind == Kind::String) return static_cast<int64_t>(s.size());
        if (kind == Kind::Array) return arr ? static_cast<int64_t>(arr->size()) : 0;
        if (kind == Kind::Object) return obj ? static_cast<int64_t>(obj->size()) : 0;
        return 0;
    }

    bool operator==(const Json& o) const {
        if (kind != o.kind) return false;
        switch (kind) {
            case Kind::Null: return true;
            case Kind::Bool: return b == o.b;
            case Kind::Int: return i == o.i;
            case Kind::Float: return f == o.f;
            case Kind::String: return s == o.s;
            case Kind::Array:
                return arr && o.arr ? *arr == *o.arr : arr == o.arr;
            case Kind::Object:
                return obj && o.obj ? *obj == *o.obj : obj == o.obj;
        }
        return false;
    }
    bool operator!=(const Json& o) const { return !(*this == o); }

    std::string to_string() const;
    std::string to_pretty() const;
};

inline void json_write_value(const Json& j, std::string& out, int indent, int depth) {
    switch (j.kind) {
        case Json::Kind::Null:
            out += "null";
            break;
        case Json::Kind::Bool:
            out += j.b ? "true" : "false";
            break;
        case Json::Kind::Int:
            out += std::to_string(j.i);
            break;
        case Json::Kind::Float:
            out += json_number_to_string(j.f);
            break;
        case Json::Kind::String:
            json_escape_string(j.s, out);
            break;
        case Json::Kind::Array: {
            if (!j.arr || j.arr->empty()) {
                out += "[]";
                break;
            }
            out.push_back('[');
            for (size_t k = 0; k < j.arr->size(); ++k) {
                if (k) out.push_back(',');
                if (indent > 0) {
                    out.push_back('\n');
                    out.append(static_cast<size_t>(depth + 1) * static_cast<size_t>(indent), ' ');
                }
                json_write_value((*j.arr)[k], out, indent, depth + 1);
            }
            if (indent > 0) {
                out.push_back('\n');
                out.append(static_cast<size_t>(depth) * static_cast<size_t>(indent), ' ');
            }
            out.push_back(']');
            break;
        }
        case Json::Kind::Object: {
            if (!j.obj || j.obj->empty()) {
                out += "{}";
                break;
            }
            out.push_back('{');
            bool first = true;
            for (auto& kv : *j.obj) {
                if (!first) out.push_back(',');
                first = false;
                if (indent > 0) {
                    out.push_back('\n');
                    out.append(static_cast<size_t>(depth + 1) * static_cast<size_t>(indent), ' ');
                }
                json_escape_string(kv.first, out);
                out.push_back(':');
                if (indent > 0) out.push_back(' ');
                json_write_value(kv.second, out, indent, depth + 1);
            }
            if (indent > 0) {
                out.push_back('\n');
                out.append(static_cast<size_t>(depth) * static_cast<size_t>(indent), ' ');
            }
            out.push_back('}');
            break;
        }
    }
}

inline std::string Json::to_string() const {
    std::string out;
    json_write_value(*this, out, 0, 0);
    return out;
}

inline std::string Json::to_pretty() const {
    std::string out;
    json_write_value(*this, out, 2, 0);
    return out;
}

inline std::ostream& operator<<(std::ostream& os, const Json& j) {
    return os << j.to_string();
}

class JsonParser {
public:
    explicit JsonParser(const std::string& text) : s_(text) {}

    bool parse(Json& out, std::string& err) {
        skipWs();
        if (!parseValue(out, 0)) {
            err = error_;
            return false;
        }
        skipWs();
        if (pos_ != s_.size()) {
            err = makeError("unexpected trailing characters");
            return false;
        }
        return true;
    }

private:
    const std::string& s_;
    size_t pos_ = 0;
    std::string error_;

    std::string makeError(const std::string& msg) const {
        return "JSON parse error at byte " + std::to_string(pos_) + ": " + msg;
    }
    bool fail(const std::string& msg) {
        if (error_.empty()) error_ = makeError(msg);
        return false;
    }
    void skipWs() {
        while (pos_ < s_.size()) {
            char c = s_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') ++pos_;
            else break;
        }
    }
    bool readHex4(uint32_t& out) {
        if (pos_ + 4 > s_.size()) return fail("incomplete unicode escape");
        uint32_t v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else return fail("invalid hex digit in unicode escape");
        }
        out = v;
        return true;
    }
    bool parseString(std::string& out) {
        if (pos_ >= s_.size() || s_[pos_] != '"') return fail("expected string");
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            unsigned char c = static_cast<unsigned char>(s_[pos_++]);
            if (c == '"') return true;
            if (c < 0x20) return fail("unescaped control character in string");
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                continue;
            }
            if (pos_ >= s_.size()) return fail("unterminated escape sequence");
            char e = s_[pos_++];
            switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!readHex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (pos_ + 1 >= s_.size() || s_[pos_] != '\\' || s_[pos_ + 1] != 'u') {
                            return fail("unpaired high surrogate");
                        }
                        pos_ += 2;
                        uint32_t lo = 0;
                        if (!readHex4(lo)) return false;
                        if (lo < 0xDC00 || lo > 0xDFFF) return fail("invalid low surrogate");
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        return fail("unpaired low surrogate");
                    }
                    json_append_utf8(out, cp);
                    break;
                }
                default:
                    return fail("invalid escape sequence");
            }
        }
        return fail("unterminated string");
    }
    bool parseNumber(Json& out) {
        size_t start = pos_;
        if (pos_ < s_.size() && s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
            return fail("invalid number");
        }
        if (s_[pos_] == '0') {
            ++pos_;
            if (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                return fail("leading zero in number");
            }
        } else {
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        bool isFloat = false;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            isFloat = true;
            ++pos_;
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                return fail("invalid fraction");
            }
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            isFloat = true;
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                return fail("invalid exponent");
            }
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        std::string num = s_.substr(start, pos_ - start);
        if (!isFloat) {
            int64_t v = 0;
            auto r = std::from_chars(num.data(), num.data() + num.size(), v);
            if (r.ec == std::errc() && r.ptr == num.data() + num.size()) {
                out = Json::make_int(v);
                return true;
            }
        }
        errno = 0;
        char* endp = nullptr;
        double d = std::strtod(num.c_str(), &endp);
        if (endp != num.c_str() + num.size() || !std::isfinite(d)) {
            return fail("number out of range");
        }
        out = Json::make_float(d);
        return true;
    }
    bool parseValue(Json& out, int depth) {
        if (depth > 512) return fail("nesting too deep");
        skipWs();
        if (pos_ >= s_.size()) return fail("unexpected end of input");
        char c = s_[pos_];
        if (c == 'n') {
            if (s_.compare(pos_, 4, "null") != 0) return fail("invalid literal");
            pos_ += 4;
            out = Json::make_null();
            return true;
        }
        if (c == 't') {
            if (s_.compare(pos_, 4, "true") != 0) return fail("invalid literal");
            pos_ += 4;
            out = Json::make_bool(true);
            return true;
        }
        if (c == 'f') {
            if (s_.compare(pos_, 5, "false") != 0) return fail("invalid literal");
            pos_ += 5;
            out = Json::make_bool(false);
            return true;
        }
        if (c == '"') {
            std::string str;
            if (!parseString(str)) return false;
            out = Json::make_string(std::move(str));
            return true;
        }
        if (c == '[') {
            ++pos_;
            skipWs();
            std::vector<Json> items;
            if (pos_ < s_.size() && s_[pos_] == ']') {
                ++pos_;
                out = Json::make_array(std::move(items));
                return true;
            }
            for (;;) {
                Json v;
                if (!parseValue(v, depth + 1)) return false;
                items.push_back(std::move(v));
                skipWs();
                if (pos_ >= s_.size()) return fail("unterminated array");
                if (s_[pos_] == ',') {
                    ++pos_;
                    continue;
                }
                if (s_[pos_] == ']') {
                    ++pos_;
                    break;
                }
                return fail("expected ',' or ']' in array");
            }
            out = Json::make_array(std::move(items));
            return true;
        }
        if (c == '{') {
            ++pos_;
            skipWs();
            auto map = std::make_shared<std::map<std::string, Json>>();
            if (pos_ < s_.size() && s_[pos_] == '}') {
                ++pos_;
                Json j;
                j.kind = Json::Kind::Object;
                j.obj = map;
                out = std::move(j);
                return true;
            }
            for (;;) {
                skipWs();
                if (pos_ >= s_.size() || s_[pos_] != '"') return fail("expected object key string");
                std::string key;
                if (!parseString(key)) return false;
                skipWs();
                if (pos_ >= s_.size() || s_[pos_] != ':') return fail("expected ':' after object key");
                ++pos_;
                Json v;
                if (!parseValue(v, depth + 1)) return false;
                (*map)[key] = std::move(v);
                skipWs();
                if (pos_ >= s_.size()) return fail("unterminated object");
                if (s_[pos_] == ',') {
                    ++pos_;
                    continue;
                }
                if (s_[pos_] == '}') {
                    ++pos_;
                    break;
                }
                return fail("expected ',' or '}' in object");
            }
            Json j;
            j.kind = Json::Kind::Object;
            j.obj = map;
            out = std::move(j);
            return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) return parseNumber(out);
        return fail(std::string("unexpected character '") + c + "'");
    }
};

inline Result<Json, std::string> json_parse(const std::string& text) {
    JsonParser parser(text);
    Json out;
    std::string err;
    if (!parser.parse(out, err)) return Result<Json, std::string>::h_make_Err(err);
    return Result<Json, std::string>::h_make_Ok(std::move(out));
}

inline std::string json_stringify(const Json& j) { return j.to_string(); }
}  // namespace h
