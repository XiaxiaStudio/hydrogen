#pragma once

// Test-only reference implementations for the native runtime self-tests.
// These used to live in the generated-program C++ runtime header, which has
// been removed together with the C++ backend.  They are NOT used by the
// compiler or by generated H programs.
#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

#include "../../src/hjson.hpp"

namespace h {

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

}  // namespace h
