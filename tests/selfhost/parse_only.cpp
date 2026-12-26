// C++ parse-only oracle (lex + parseProgram, no sema) for the H parser port.
// Output format:
//   OK<LF>
//   ERR<TAB>line<TAB>col<TAB>message<LF>
#include "lexer.hpp"
#include "parser.hpp"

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
        Parser parser(std::move(tokens), argv[1]);
        auto program = parser.parseProgram();
        (void)program;
        std::cout << "OK\n";
    } catch (const CompileError& e) {
        std::cout << "ERR\t" << e.loc.line << "\t" << e.loc.col << "\t" << e.what() << "\n";
    }
    return 0;
}
