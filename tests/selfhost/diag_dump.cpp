// C++ reference diagnostics oracle for tests/selfhost/run_diag_checks.py.
// Usage: diag_dump <source_file> <messages_file>
#include "common.hpp"

#include <fstream>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::ifstream mf(argv[2]);
    if (!mf) {
        std::cout << "READERR\tcannot open messages file\n";
        return 2;
    }
    std::string msg;
    while (std::getline(mf, msg)) {
        CompileError e{SourceLoc{argv[1], 1, 1}, msg};
        std::cout << formatDiagnosticJson(e);
    }
    return 0;
}
