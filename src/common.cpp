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
    out << e.loc.file << ":" << e.loc.line << ":" << e.loc.col
        << ": error: " << e.what() << "\n";
    std::string line = sourceLineAt(e.loc.file, e.loc.line);
    if (!line.empty()) {
        out << "  " << line << "\n  ";
        int col = std::max(1, e.loc.col);
        for (int i = 1; i < col; ++i) {
            if (i - 1 < (int)line.size() && line[i - 1] == '\t') out << '\t';
            else out << ' ';
        }
        out << "^\n";
    }
    return out.str();
}
