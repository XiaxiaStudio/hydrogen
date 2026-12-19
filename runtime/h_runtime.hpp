#pragma once

// Hydrogen (H) minimal C++ runtime.  Generated programs include this header.
// The runtime is deliberately small and header-only; there is no tracing GC,
// no JIT, and no background thread.

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <thread>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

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

[[noreturn]] inline Bottom exit_now(int64_t code) {
    std::exit(static_cast<int>(code));
    std::abort();
}

inline std::vector<std::string>& argv_storage() {
    static std::vector<std::string> args;
    return args;
}

inline void init(int argc, char** argv) {
    std::signal(SIGPIPE, SIG_IGN);
    auto& args = argv_storage();
    args.clear();
    for (int i = 0; i < argc; ++i) args.emplace_back(argv[i]);
}

inline std::vector<std::string> get_args() { return argv_storage(); }

inline double clock_seconds() {
    static const auto start = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(now - start).count();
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

// ---------------------------------------------------------------------------
// Time, processes, and TCP sockets
// ---------------------------------------------------------------------------

inline int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

inline int64_t monotonic_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

inline Unit sleep_ms(int64_t ms) {
    if (ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    return {};
}

inline Result<std::string, std::string> exec_capture(const std::string& cmd,
                                                     const std::vector<std::string>& args) {
    int pfd[2];
    if (pipe(pfd) != 0) {
        return Result<std::string, std::string>::h_make_Err(std::string("pipe: ") +
                                                            std::strerror(errno));
    }
    pid_t pid = fork();
    if (pid < 0) {
        int e = errno;
        close(pfd[0]);
        close(pfd[1]);
        return Result<std::string, std::string>::h_make_Err(std::string("fork: ") +
                                                            std::strerror(e));
    }
    if (pid == 0) {
        dup2(pfd[1], STDOUT_FILENO);
        close(pfd[0]);
        close(pfd[1]);
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(cmd.c_str()));
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execvp(cmd.c_str(), argv.data());
        _exit(127);
    }
    close(pfd[1]);
    std::string out;
    char buf[4096];
    for (;;) {
        ssize_t n = read(pfd[0], buf, sizeof(buf));
        if (n > 0) {
            out.append(buf, static_cast<size_t>(n));
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        break;
    }
    close(pfd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        return Result<std::string, std::string>::h_make_Ok(std::move(out));
    }
    std::string msg = "command failed";
    if (WIFEXITED(status)) {
        msg += " with exit code " + std::to_string(WEXITSTATUS(status));
    } else if (WIFSIGNALED(status)) {
        msg += " with signal " + std::to_string(WTERMSIG(status));
    }
    return Result<std::string, std::string>::h_make_Err(msg);
}

inline Result<int64_t, std::string> tcp_listen(int64_t port) {
    if (port < 0 || port > 65535) {
        return Result<int64_t, std::string>::h_make_Err("invalid port");
    }
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return Result<int64_t, std::string>::h_make_Err(std::string("socket: ") +
                                                        std::strerror(errno));
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        int e = errno;
        ::close(fd);
        return Result<int64_t, std::string>::h_make_Err(std::string("bind: ") +
                                                        std::strerror(e));
    }
    if (listen(fd, 16) != 0) {
        int e = errno;
        ::close(fd);
        return Result<int64_t, std::string>::h_make_Err(std::string("listen: ") +
                                                        std::strerror(e));
    }
    return Result<int64_t, std::string>::h_make_Ok(static_cast<int64_t>(fd));
}

inline Result<int64_t, std::string> tcp_accept(int64_t fd) {
    int c = accept(static_cast<int>(fd), nullptr, nullptr);
    if (c < 0) {
        return Result<int64_t, std::string>::h_make_Err(std::string("accept: ") +
                                                        std::strerror(errno));
    }
    return Result<int64_t, std::string>::h_make_Ok(static_cast<int64_t>(c));
}

inline Result<std::string, std::string> tcp_read(int64_t fd, int64_t maxBytes) {
    if (maxBytes <= 0) maxBytes = 4096;
    if (maxBytes > (1 << 20)) maxBytes = 1 << 20;
    std::string out(static_cast<size_t>(maxBytes), '\0');
    ssize_t n = read(static_cast<int>(fd), out.data(), out.size());
    if (n < 0) {
        return Result<std::string, std::string>::h_make_Err(std::string("read: ") +
                                                            std::strerror(errno));
    }
    out.resize(static_cast<size_t>(n));
    return Result<std::string, std::string>::h_make_Ok(std::move(out));
}

inline Result<Unit, std::string> tcp_write(int64_t fd, const std::string& data) {
    size_t off = 0;
    while (off < data.size()) {
        ssize_t n = write(static_cast<int>(fd), data.data() + off, data.size() - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            return Result<Unit, std::string>::h_make_Err(std::string("write: ") +
                                                         std::strerror(errno));
        }
        if (n == 0) break;
        off += static_cast<size_t>(n);
    }
    return Result<Unit, std::string>::h_make_Ok(Unit{});
}

inline Result<Unit, std::string> tcp_close(int64_t fd) {
    if (::close(static_cast<int>(fd)) != 0) {
        return Result<Unit, std::string>::h_make_Err(std::string("close: ") +
                                                     std::strerror(errno));
    }
    return Result<Unit, std::string>::h_make_Ok(Unit{});
}

inline Result<int64_t, std::string> tcp_connect(const std::string& host, int64_t port) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    std::string ports = std::to_string(port);
    int rc = getaddrinfo(host.c_str(), ports.c_str(), &hints, &res);
    if (rc != 0) {
        return Result<int64_t, std::string>::h_make_Err(std::string("resolve: ") +
                                                        gai_strerror(rc));
    }
    int fd = -1;
    int lastErr = 0;
    for (addrinfo* ai = res; ai; ai = ai->ai_next) {
        int s = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s < 0) {
            lastErr = errno;
            continue;
        }
        if (connect(s, ai->ai_addr, ai->ai_addrlen) == 0) {
            fd = s;
            break;
        }
        lastErr = errno;
        ::close(s);
    }
    freeaddrinfo(res);
    if (fd < 0) {
        return Result<int64_t, std::string>::h_make_Err(
            std::string("connect: ") + std::strerror(lastErr ? lastErr : ECONNREFUSED));
    }
    return Result<int64_t, std::string>::h_make_Ok(static_cast<int64_t>(fd));
}


// ---------------------------------------------------------------------------
// JSON
// ---------------------------------------------------------------------------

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
inline std::string json_stringify_pretty(const Json& j) { return j.to_pretty(); }

// ---------------------------------------------------------------------------
// Concurrency: threads and channels
// ---------------------------------------------------------------------------

struct ThreadSlot {
    std::mutex mutex;
    std::exception_ptr error;
};

struct ThreadState {
    std::thread thread;
    std::shared_ptr<ThreadSlot> slot;

    ~ThreadState() {
        if (thread.joinable()) thread.detach();
    }
};

struct JoinHandle {
    std::shared_ptr<ThreadState> state;

    Unit join() const {
        if (!state) return {};
        if (state->thread.joinable()) state->thread.join();
        std::exception_ptr err;
        if (state->slot) {
            std::lock_guard<std::mutex> lock(state->slot->mutex);
            err = state->slot->error;
            state->slot->error = nullptr;
        }
        if (err) std::rethrow_exception(err);
        return {};
    }
};

template <class F>
JoinHandle spawn_thread(F f) {
    auto slot = std::make_shared<ThreadSlot>();
    auto state = std::make_shared<ThreadState>();
    state->slot = slot;
    state->thread = std::thread([f = std::move(f), slot]() mutable {
        try {
            f();
        } catch (...) {
            std::lock_guard<std::mutex> lock(slot->mutex);
            slot->error = std::current_exception();
        }
    });
    return JoinHandle{state};
}

template <class T>
class Channel {
    struct State {
        std::mutex mutex;
        std::condition_variable cv;       // receivers: non-empty or closed
        std::condition_variable not_full; // senders: not full or closed
        std::deque<T> queue;
        bool closed = false;
        int64_t capacity = 0;  // 0 = unbounded; > 0 = bounded queue limit
    };
    std::shared_ptr<State> state;

public:
    // Default-constructed channels are unbounded. An explicit capacity must be
    // positive; channel(capacity) with capacity <= 0 panics like the native
    // runtime does ("channel capacity must be positive").
    Channel() : state(std::make_shared<State>()) {}
    explicit Channel(int64_t capacity) : state(std::make_shared<State>()) {
        if (capacity <= 0) panic("channel capacity must be positive");
        state->capacity = capacity;
    }

    Unit send(T value) const {
        std::unique_lock<std::mutex> lock(state->mutex);
        if (state->capacity > 0) {
            state->not_full.wait(lock, [&] {
                return state->closed ||
                       state->queue.size() < static_cast<size_t>(state->capacity);
            });
        }
        if (state->closed) panic("send() on a closed channel");
        state->queue.push_back(std::move(value));
        lock.unlock();
        state->cv.notify_one();
        return {};
    }

    // Non-blocking send: true when the value was enqueued, false when a bounded
    // channel is full. Sending on a closed channel panics (same as send()).
    bool try_send(T value) const {
        std::unique_lock<std::mutex> lock(state->mutex);
        if (state->closed) panic("send() on a closed channel");
        if (state->capacity > 0 &&
            state->queue.size() >= static_cast<size_t>(state->capacity)) {
            return false;
        }
        state->queue.push_back(std::move(value));
        lock.unlock();
        state->cv.notify_one();
        return true;
    }

    T recv() const {
        std::unique_lock<std::mutex> lock(state->mutex);
        state->cv.wait(lock, [&] { return !state->queue.empty() || state->closed; });
        if (state->queue.empty()) panic("recv() on a closed empty channel");
        T value = std::move(state->queue.front());
        state->queue.pop_front();
        bool bounded = state->capacity > 0;
        lock.unlock();
        if (bounded) state->not_full.notify_one();
        return value;
    }

    Option<T> try_recv() const {
        std::unique_lock<std::mutex> lock(state->mutex);
        if (state->queue.empty()) return Option<T>::h_make_None();
        T value = std::move(state->queue.front());
        state->queue.pop_front();
        bool bounded = state->capacity > 0;
        lock.unlock();
        if (bounded) state->not_full.notify_one();
        return Option<T>::h_make_Some(std::move(value));
    }

    Unit close() const {
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->closed = true;
        }
        state->cv.notify_all();
        state->not_full.notify_all();
        return {};
    }

    bool is_closed() const {
        std::lock_guard<std::mutex> lock(state->mutex);
        return state->closed;
    }

    bool is_empty() const {
        std::lock_guard<std::mutex> lock(state->mutex);
        return state->queue.empty();
    }

    // Number of values currently queued (never exceeds capacity on a bounded
    // channel).
    int64_t len() const {
        std::lock_guard<std::mutex> lock(state->mutex);
        return static_cast<int64_t>(state->queue.size());
    }
};

// channel<T>() / channel<T>(capacity): no argument creates an unbounded
// channel; an explicit runtime capacity must be positive (> 0).
template <class T>
Channel<T> make_channel() {
    return Channel<T>();
}

template <class T>
Channel<T> make_channel(int64_t capacity) {
    return Channel<T>(capacity);
}

// ---------------------------------------------------------------------------
// Printing and formatting
// ---------------------------------------------------------------------------

template <class T>
void print_one(std::ostream& os, const T& v);

inline void print_one(std::ostream& os, const std::vector<bool>::reference& v);

inline void print_one(std::ostream& os, bool v) { os << (v ? "true" : "false"); }

inline void print_one(std::ostream& os, double v) {
    os << std::setprecision(15) << v;
}

inline void print_one(std::ostream& os, const std::vector<bool>::reference& v) {
    os << (static_cast<bool>(v) ? "true" : "false");
}

template <class T>
std::ostream& operator<<(std::ostream& os, const std::vector<T>& v);
template <class K, class V>
std::ostream& operator<<(std::ostream& os, const std::unordered_map<K, V>& m);
template <class T>
std::ostream& operator<<(std::ostream& os, const Option<T>& o);
template <class T, class E>
std::ostream& operator<<(std::ostream& os, const Result<T, E>& r);

template <class T>
void print_one(std::ostream& os, const T& v) {
    if constexpr (requires { os << v; }) {
        os << v;
    } else {
        os << "<unprintable>";
    }
}

template <class T>
std::ostream& operator<<(std::ostream& os, const std::vector<T>& v) {
    os << "[";
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) os << ", ";
        print_one(os, v[i]);
    }
    os << "]";
    return os;
}

template <class K, class V>
std::ostream& operator<<(std::ostream& os, const std::unordered_map<K, V>& m) {
    os << "{";
    bool first = true;
    for (const auto& kv : m) {
        if (!first) os << ", ";
        first = false;
        print_one(os, kv.first);
        os << ": ";
        print_one(os, kv.second);
    }
    os << "}";
    return os;
}

template <class T>
std::ostream& operator<<(std::ostream& os, const Option<T>& o) {
    if (o.is_some()) {
        os << "Some(";
        print_one(os, o.unwrap());
        os << ")";
    } else {
        os << "None";
    }
    return os;
}

template <class T, class E>
std::ostream& operator<<(std::ostream& os, const Result<T, E>& r) {
    if (r.is_ok()) {
        os << "Ok(";
        print_one(os, r.unwrap());
        os << ")";
    } else {
        os << "Err(";
        print_one(os, r.unwrap_err());
        os << ")";
    }
    return os;
}

template <class Tuple, size_t I = 0>
void format_arg_at(std::ostream& os, size_t idx, const Tuple& tup) {
    if constexpr (I < std::tuple_size_v<Tuple>) {
        if (idx == I) {
            print_one(os, std::get<I>(tup));
            return;
        }
        format_arg_at<Tuple, I + 1>(os, idx, tup);
    } else {
        throw PanicError("not enough arguments for format string");
    }
}

template <class Tuple>
void format_impl(std::ostream& os, const std::string& fmt, const Tuple& tup) {
    size_t argi = 0;
    for (size_t i = 0; i < fmt.size(); ++i) {
        char c = fmt[i];
        if (c == '{') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '{') {
                os << '{';
                ++i;
            } else if (i + 1 < fmt.size() && fmt[i + 1] == '}') {
                format_arg_at(os, argi++, tup);
                ++i;
            } else {
                throw PanicError("invalid format string: unmatched '{'");
            }
        } else if (c == '}') {
            if (i + 1 < fmt.size() && fmt[i + 1] == '}') {
                os << '}';
                ++i;
            } else {
                throw PanicError("invalid format string: unmatched '}'");
            }
        } else {
            os << c;
        }
    }
    if (argi != std::tuple_size_v<Tuple>) {
        throw PanicError("too many arguments for format string");
    }
}

inline std::string format(const std::string& fmt) {
    std::ostringstream os;
    format_impl(os, fmt, std::tuple<>{});
    return os.str();
}

template <class First, class... Rest>
std::string format(const std::string& fmt, const First& first, const Rest&... rest) {
    std::ostringstream os;
    auto tup = std::forward_as_tuple(first, rest...);
    format_impl(os, fmt, tup);
    return os.str();
}

inline Unit print() { return {}; }

template <class T>
Unit print(const T& v) {
    print_one(std::cout, v);
    return {};
}

template <class First, class... Rest>
Unit print(const std::string& fmt, const First& first, const Rest&... rest) {
    std::cout << format(fmt, first, rest...);
    return {};
}

inline Unit println() {
    std::cout << '\n';
    return {};
}

template <class T>
Unit println(const T& v) {
    print_one(std::cout, v);
    std::cout << '\n';
    return {};
}

template <class First, class... Rest>
Unit println(const std::string& fmt, const First& first, const Rest&... rest) {
    std::cout << format(fmt, first, rest...) << '\n';
    return {};
}

inline Unit eprintln() {
    std::cerr << '\n';
    return {};
}

template <class T>
Unit eprintln(const T& v) {
    print_one(std::cerr, v);
    std::cerr << '\n';
    return {};
}

template <class First, class... Rest>
Unit eprintln(const std::string& fmt, const First& first, const Rest&... rest) {
    std::cerr << format(fmt, first, rest...) << '\n';
    return {};
}

template <class T>
std::string to_string_value(const T& v) {
    std::ostringstream os;
    print_one(os, v);
    return os.str();
}

// ---------------------------------------------------------------------------
// Conversions, math, assertions
// ---------------------------------------------------------------------------

template <class T>
int64_t len(const T& x) {
    return static_cast<int64_t>(x.size());
}

inline int64_t to_int(int64_t v) { return v; }
inline int64_t to_int(bool v) { return v ? 1 : 0; }
inline int64_t to_int(double v) {
    if (!std::isfinite(v)) panic("cannot convert non-finite Float to Int");
    if (v >= static_cast<double>(std::numeric_limits<int64_t>::max()) ||
        v < static_cast<double>(std::numeric_limits<int64_t>::min())) {
        panic("Float value is out of Int range");
    }
    return static_cast<int64_t>(v);
}
inline int64_t to_int(const std::string& s) {
    try {
        size_t idx = 0;
        long long v = std::stoll(s, &idx, 10);
        if (idx != s.size()) throw std::invalid_argument("trailing characters");
        return static_cast<int64_t>(v);
    } catch (const std::exception&) {
        panic("invalid Int string: \"" + s + "\"");
    }
    return 0;
}

inline double to_float(double v) { return v; }
inline double to_float(int64_t v) { return static_cast<double>(v); }
inline double to_float(const std::string& s) {
    try {
        size_t idx = 0;
        double v = std::stod(s, &idx);
        if (idx != s.size()) throw std::invalid_argument("trailing characters");
        return v;
    } catch (const std::exception&) {
        panic("invalid Float string: \"" + s + "\"");
    }
    return 0.0;
}

inline int64_t abs_val(int64_t v) {
    if (v == std::numeric_limits<int64_t>::min()) return v;
    return v < 0 ? -v : v;
}
inline double abs_val(double v) { return std::fabs(v); }

template <class T>
T min_val(T a, T b) { return a < b ? a : b; }
template <class T>
T max_val(T a, T b) { return a > b ? a : b; }

inline double sqrt_val(double x) { return std::sqrt(x); }
inline double pow_val(double x, double y) { return std::pow(x, y); }
inline double floor_val(double x) { return std::floor(x); }
inline double ceil_val(double x) { return std::ceil(x); }
inline double round_val(double x) { return std::round(x); }
inline double sin_val(double x) { return std::sin(x); }
inline double cos_val(double x) { return std::cos(x); }
inline double tan_val(double x) { return std::tan(x); }
inline double log_val(double x) { return std::log(x); }
inline double exp_val(double x) { return std::exp(x); }

inline Unit assert_(bool cond) {
    if (!cond) throw PanicError("assertion failed");
    return {};
}
inline Unit assert_(bool cond, const std::string& msg) {
    if (!cond) throw PanicError(msg);
    return {};
}

// ---------------------------------------------------------------------------
// Arithmetic helpers
// ---------------------------------------------------------------------------

inline int64_t idiv(int64_t a, int64_t b) {
    if (b == 0) panic("division by zero");
    if (a == std::numeric_limits<int64_t>::min() && b == -1) return a;
    return a / b;
}
inline int64_t imod(int64_t a, int64_t b) {
    if (b == 0) panic("modulo by zero");
    if (a == std::numeric_limits<int64_t>::min() && b == -1) return 0;
    return a % b;
}
inline Unit idiv_assign(int64_t& a, int64_t b) { a = idiv(a, b); return {}; }
inline Unit imod_assign(int64_t& a, int64_t b) { a = imod(a, b); return {}; }
inline Unit fmod_assign(double& a, double b) { a = std::fmod(a, b); return {}; }

inline int64_t shl(int64_t a, int64_t b) {
    if (b < 0 || b >= 64) panic("shift count out of range (expected 0..63)");
    return static_cast<int64_t>(static_cast<uint64_t>(a) << b);
}
inline int64_t shr(int64_t a, int64_t b) {
    if (b < 0 || b >= 64) panic("shift count out of range (expected 0..63)");
    return a >> b;
}
inline Unit shl_assign(int64_t& a, int64_t b) { a = shl(a, b); return {}; }
inline Unit shr_assign(int64_t& a, int64_t b) { a = shr(a, b); return {}; }

// ---------------------------------------------------------------------------
// Indexing and maps
// ---------------------------------------------------------------------------

template <class T>
decltype(auto) at(std::vector<T>& v, int64_t i) {
    if (i < 0 || static_cast<uint64_t>(i) >= v.size()) panic("array index out of bounds");
    return v[static_cast<size_t>(i)];
}
template <class T>
decltype(auto) at(const std::vector<T>& v, int64_t i) {
    if (i < 0 || static_cast<uint64_t>(i) >= v.size()) panic("array index out of bounds");
    return v[static_cast<size_t>(i)];
}

inline std::string str_at(const std::string& s, int64_t i) {
    if (i < 0 || static_cast<uint64_t>(i) >= s.size()) panic("string index out of bounds");
    return std::string(1, s[static_cast<size_t>(i)]);
}

template <class K, class V>
const V& map_get(const std::unordered_map<K, V>& m, const K& k) {
    auto it = m.find(k);
    if (it == m.end()) panic("key not found");
    return it->second;
}
template <class K, class V, class U>
Unit map_set(std::unordered_map<K, V>& m, const K& k, U&& v) {
    m.insert_or_assign(k, V(std::forward<U>(v)));
    return {};
}
template <class K, class V>
V& map_at(std::unordered_map<K, V>& m, const K& k) {
    return m[k];
}
template <class K, class V>
V& map_get_mut(std::unordered_map<K, V>& m, const K& k) {
    auto it = m.find(k);
    if (it == m.end()) panic("key not found");
    return it->second;
}

// ---------------------------------------------------------------------------
// Array methods
// ---------------------------------------------------------------------------

template <class T, class U>
std::vector<T> arr_filled(const U& value, int64_t count) {
    if (count < 0) panic("filled_array count must be non-negative");
    return std::vector<T>(static_cast<size_t>(count), T(value));
}

template <class T, class U>
Unit arr_push(std::vector<T>& v, U&& x) {
    v.push_back(T(std::forward<U>(x)));
    return {};
}
template <class T>
Option<T> arr_pop(std::vector<T>& v) {
    if (v.empty()) return Option<T>::h_make_None();
    T x = std::move(v.back());
    v.pop_back();
    return Option<T>::h_make_Some(std::move(x));
}
template <class T, class U>
Unit arr_insert(std::vector<T>& v, int64_t i, U&& x) {
    if (i < 0 || static_cast<uint64_t>(i) > v.size()) panic("insert index out of bounds");
    v.insert(v.begin() + static_cast<std::ptrdiff_t>(i), T(std::forward<U>(x)));
    return {};
}
template <class T>
T arr_remove(std::vector<T>& v, int64_t i) {
    if (i < 0 || static_cast<uint64_t>(i) >= v.size()) panic("remove index out of bounds");
    T x = std::move(v[static_cast<size_t>(i)]);
    v.erase(v.begin() + static_cast<std::ptrdiff_t>(i));
    return x;
}
template <class T>
Unit arr_clear(std::vector<T>& v) {
    v.clear();
    return {};
}
template <class T>
Unit arr_reverse(std::vector<T>& v) {
    std::reverse(v.begin(), v.end());
    return {};
}
template <class T>
Unit arr_sort(std::vector<T>& v) {
    std::sort(v.begin(), v.end());
    return {};
}
template <class T>
bool arr_contains(const std::vector<T>& v, const T& x) {
    return std::find(v.begin(), v.end(), x) != v.end();
}
template <class T>
Option<T> arr_first(const std::vector<T>& v) {
    if (v.empty()) return Option<T>::h_make_None();
    return Option<T>::h_make_Some(v.front());
}
template <class T>
Option<T> arr_last(const std::vector<T>& v) {
    if (v.empty()) return Option<T>::h_make_None();
    return Option<T>::h_make_Some(v.back());
}
template <class T>
std::vector<T> arr_slice(const std::vector<T>& v, int64_t start, int64_t end) {
    if (start < 0) start = 0;
    if (end < 0) end = 0;
    if (end > static_cast<int64_t>(v.size())) end = static_cast<int64_t>(v.size());
    if (start > end) start = end;
    return std::vector<T>(v.begin() + static_cast<std::ptrdiff_t>(start),
                          v.begin() + static_cast<std::ptrdiff_t>(end));
}
inline std::string arr_join(const std::vector<std::string>& v, const std::string& sep) {
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) out += sep;
        out += v[i];
    }
    return out;
}
template <class T, class U, class Fn>
std::vector<U> arr_map(const std::vector<T>& v, Fn f) {
    std::vector<U> out;
    out.reserve(v.size());
    for (const auto& x : v) out.push_back(U(f(x)));
    return out;
}
template <class T, class Fn>
std::vector<T> arr_filter(const std::vector<T>& v, Fn f) {
    std::vector<T> out;
    for (const auto& x : v) {
        if (f(x)) out.push_back(x);
    }
    return out;
}
template <class T, class U, class Fn>
U arr_reduce(const std::vector<T>& v, U init, Fn f) {
    for (const auto& x : v) init = f(init, x);
    return init;
}
template <class T, class Fn>
bool arr_any(const std::vector<T>& v, Fn f) {
    for (const auto& x : v) if (f(x)) return true;
    return false;
}
template <class T, class Fn>
bool arr_all(const std::vector<T>& v, Fn f) {
    for (const auto& x : v) if (!f(x)) return false;
    return true;
}
template <class T, class Fn>
Option<T> arr_find(const std::vector<T>& v, Fn f) {
    for (const auto& x : v) {
        if (f(x)) return Option<T>::h_make_Some(x);
    }
    return Option<T>::h_make_None();
}

// ---------------------------------------------------------------------------
// String methods
// ---------------------------------------------------------------------------

inline std::string str_trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}
inline std::vector<std::string> str_split(const std::string& s, const std::string& sep) {
    std::vector<std::string> out;
    if (sep.empty()) {
        for (char c : s) out.emplace_back(1, c);
        return out;
    }
    size_t start = 0;
    while (true) {
        size_t pos = s.find(sep, start);
        if (pos == std::string::npos) {
            out.push_back(s.substr(start));
            break;
        }
        out.push_back(s.substr(start, pos - start));
        start = pos + sep.size();
    }
    return out;
}
inline bool str_contains(const std::string& s, const std::string& sub) {
    return s.find(sub) != std::string::npos;
}
inline bool str_starts_with(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}
inline bool str_ends_with(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}
inline std::string str_replace(const std::string& s, const std::string& from,
                               const std::string& to) {
    if (from.empty()) return s;
    std::string out;
    size_t start = 0;
    while (true) {
        size_t pos = s.find(from, start);
        if (pos == std::string::npos) {
            out += s.substr(start);
            break;
        }
        out += s.substr(start, pos - start);
        out += to;
        start = pos + from.size();
    }
    return out;
}
inline std::string str_to_upper(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}
inline std::string str_to_lower(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}
inline std::string str_repeat(const std::string& s, int64_t n) {
    if (n < 0) panic("repeat count must be non-negative");
    std::string out;
    out.reserve(s.size() * static_cast<size_t>(n));
    for (int64_t i = 0; i < n; ++i) out += s;
    return out;
}
inline Option<int64_t> str_parse_int(const std::string& s) {
    try {
        size_t idx = 0;
        long long v = std::stoll(s, &idx, 10);
        if (idx != s.size()) return Option<int64_t>::h_make_None();
        return Option<int64_t>::h_make_Some(static_cast<int64_t>(v));
    } catch (const std::exception&) {
        return Option<int64_t>::h_make_None();
    }
}
inline Option<double> str_parse_float(const std::string& s) {
    try {
        size_t idx = 0;
        double v = std::stod(s, &idx);
        if (idx != s.size()) return Option<double>::h_make_None();
        return Option<double>::h_make_Some(v);
    } catch (const std::exception&) {
        return Option<double>::h_make_None();
    }
}
inline std::string str_slice(const std::string& s, int64_t start, int64_t end) {
    if (start < 0) start = 0;
    if (end < 0) end = 0;
    if (end > static_cast<int64_t>(s.size())) end = static_cast<int64_t>(s.size());
    if (start > end) start = end;
    return s.substr(static_cast<size_t>(start), static_cast<size_t>(end - start));
}
inline std::vector<std::string> str_chars(const std::string& s) {
    std::vector<std::string> out;
    out.reserve(s.size());
    for (char c : s) out.emplace_back(1, c);
    return out;
}

// ---------------------------------------------------------------------------
// Map methods
// ---------------------------------------------------------------------------

template <class K, class V>
bool map_contains(const std::unordered_map<K, V>& m, const K& k) {
    return m.find(k) != m.end();
}
template <class K, class V, class U>
Unit map_insert(std::unordered_map<K, V>& m, K k, U&& v) {
    m.insert_or_assign(std::move(k), V(std::forward<U>(v)));
    return {};
}
template <class K, class V>
Option<V> map_get_opt(const std::unordered_map<K, V>& m, const K& k) {
    auto it = m.find(k);
    if (it == m.end()) return Option<V>::h_make_None();
    return Option<V>::h_make_Some(it->second);
}
template <class K, class V>
Option<V> map_remove(std::unordered_map<K, V>& m, const K& k) {
    auto it = m.find(k);
    if (it == m.end()) return Option<V>::h_make_None();
    V v = std::move(it->second);
    m.erase(it);
    return Option<V>::h_make_Some(std::move(v));
}
template <class K, class V>
Unit map_clear(std::unordered_map<K, V>& m) {
    m.clear();
    return {};
}
template <class K, class V>
std::vector<K> map_keys(const std::unordered_map<K, V>& m) {
    std::vector<K> out;
    out.reserve(m.size());
    for (const auto& kv : m) out.push_back(kv.first);
    return out;
}
template <class K, class V>
std::vector<V> map_values(const std::unordered_map<K, V>& m) {
    std::vector<V> out;
    out.reserve(m.size());
    for (const auto& kv : m) out.push_back(kv.second);
    return out;
}

// ---------------------------------------------------------------------------
// OS / I/O helpers
// ---------------------------------------------------------------------------

inline Option<std::string> get_env(const std::string& name) {
    const char* v = std::getenv(name.c_str());
    if (!v) return Option<std::string>::h_make_None();
    return Option<std::string>::h_make_Some(std::string(v));
}

inline Option<std::string> read_line() {
    std::string line;
    if (!std::getline(std::cin, line)) return Option<std::string>::h_make_None();
    return Option<std::string>::h_make_Some(std::move(line));
}

inline Result<std::string, std::string> read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return Result<std::string, std::string>::h_make_Err("cannot open file: " + path);
    std::ostringstream ss;
    ss << in.rdbuf();
    if (!in.good() && !in.eof()) {
        return Result<std::string, std::string>::h_make_Err("failed to read file: " + path);
    }
    return Result<std::string, std::string>::h_make_Ok(ss.str());
}

inline Result<Unit, std::string> write_file(const std::string& path, const std::string& content) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return Result<Unit, std::string>::h_make_Err("cannot open file for writing: " + path);
    out << content;
    if (!out) return Result<Unit, std::string>::h_make_Err("failed to write file: " + path);
    return Result<Unit, std::string>::h_make_Ok(Unit{});
}

}  // namespace h
