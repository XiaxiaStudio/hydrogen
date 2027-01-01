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

struct DiagnosticInfo {
    std::string code;   // "H0200" (stable category code)
    std::string title;  // short human title
    std::string help;   // one-line actionable help
};

// Stable category classification derived from the diagnostic message.
DiagnosticInfo classifyDiagnostic(const std::string& message);
// "human" (default) or "json" (one JSON object per line on stderr).
void setDiagnosticFormat(const std::string& fmt);
std::string diagnosticFormat();
// Diagnostic display language: "en" (default) or "zh-CN".
void setDiagnosticLanguage(const std::string& lang);
std::string diagnosticLanguage();
// Diagnostic color mode: "auto" (default), "always", or "never".
void setDiagnosticColor(const std::string& mode);
std::string diagnosticColor();
// Localize a stable English diagnostic message to the active language
// (returns the input unchanged when no translation rule matches).
std::string localizeDiagnosticMessage(const std::string& message);
std::string jsonEscape(const std::string& s);
std::string formatDiagnosticJson(const CompileError& e);
