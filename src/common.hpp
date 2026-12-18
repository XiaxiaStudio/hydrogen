#pragma once

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

struct SourceLoc {
    std::string file;
    int line = 1;
    int col = 1;
};

struct CompileError : std::runtime_error {
    SourceLoc loc;
    CompileError(const SourceLoc& l, const std::string& msg)
        : std::runtime_error(msg), loc(l) {}
};

std::string readFileText(const std::string& path);
std::string formatDiagnostic(const CompileError& e);
std::string sourceLineAt(const std::string& path, int line);
