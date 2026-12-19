#include "common.hpp"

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
    std::ostringstream out;
    std::string msg = e.what();
    constexpr size_t kMaxMsg = 400;
    if (msg.size() > kMaxMsg) {
        // Keep diagnostics bounded even when the offending token is a huge
        // literal/identifier; the caret still points at its start.
        msg = msg.substr(0, kMaxMsg) + "... (" + std::to_string(msg.size()) + " chars)";
    }
    out << e.loc.file << ":" << e.loc.line << ":" << e.loc.col
        << ": error: " << msg << "\n";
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
    return out.str();
}
