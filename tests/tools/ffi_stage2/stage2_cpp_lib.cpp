// C++ shared library target: extern "C" wrappers around std::string and
// C++ exception handling. Built with -shared -fPIC -Wl,-soname,...
#include "stage2_cpp.h"

#include <stdexcept>
#include <string>

extern "C" int scpp_add(int a, int b) { return a + b; }
extern "C" int scpp_neg(int x) { return -x; }
extern "C" long scpp_scale(long x) { return x * 3; }
extern "C" int scpp_str_len(const char *s) {
    std::string tmp(s ? s : "");
    return static_cast<int>(tmp.size());
}
extern "C" int scpp_catch(int x) {
    try {
        if (x < 0) throw std::runtime_error("negative");
        return x * 2;
    } catch (const std::exception &) {
        return -1;
    }
}
extern "C" bool scpp_is_positive(int x) { return x > 0; }
extern "C" const char *scpp_null_str(void) { return nullptr; }
