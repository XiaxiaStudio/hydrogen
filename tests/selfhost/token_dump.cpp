// C++ reference token dumper (oracle) for tests/selfhost/run_lexer_checks.py.
// Output format must stay in lockstep with selfhost/src/lexer_dump.hydro.
#include "lexer.hpp"

#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    std::ifstream in(argv[1], std::ios::binary);
    if (!in) {
        std::cout << "READERR\tcannot open file\n";
        return 2;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string src = ss.str();
    try {
        Lexer lexer(src, argv[1]);
        auto tokens = lexer.tokenize();
        for (const auto& t : tokens) {
            std::cout << tokenKindName(t.kind) << '\t' << t.loc.line << '\t' << t.loc.col << '\t'
                      << t.text.size() << '\t';
            std::cout.write(t.text.data(), static_cast<std::streamsize>(t.text.size()));
            std::cout << '\t' << t.int_value << '\n';
        }
    } catch (const CompileError& e) {
        std::cout << "ERR\t" << e.loc.line << "\t" << e.loc.col << "\t" << e.what() << "\n";
    }
    return 0;
}
