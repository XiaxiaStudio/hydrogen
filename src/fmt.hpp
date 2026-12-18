#pragma once

#include <string>

// Format a Hydrogen source file. Throws CompileError if the source does not
// lex or parse. The formatter preserves comments, line structure and blank
// lines (collapsed to at most one), normalizes indentation and token spacing.
std::string formatHydrogenSource(const std::string& source, const std::string& filename);
