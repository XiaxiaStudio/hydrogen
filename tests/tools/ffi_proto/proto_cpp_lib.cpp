// Minimal C++ shared library used by the FFI prototype.
//
// Built with:  g++ -std=gnu++20 -O2 -fPIC -shared -Wl,-soname,libffi_proto_cpp.so \
//                  proto_cpp_lib.cpp -o build/libffi_proto_cpp.so
//
// The recommended FFI surface is the `extern "C"` wrappers below.  The
// `demo::scale` function is intentionally *not* wrapped: its Itanium-mangled
// symbol `_ZN4demo5scaleEl` is called directly by the prototype executable to
// show that a mangled C++ symbol is reachable with the same PLT/GOT machinery
// when the compiler knows the exact symbol name.

#include <stdexcept>
#include <string>

namespace demo {
long scale(long x) { return x * 3; }
}  // namespace demo

// Global constructor: ld.so runs the DT_INIT_ARRAY of shared libraries before
// it jumps to the executable's entry point, even though H never goes through
// __libc_start_main.  The prototype calls cpp_static_init_ran() to prove it.
static int g_ctor_ran = 0;
struct InitProbe {
    InitProbe() { g_ctor_ran = 1; }
};
static InitProbe g_init_probe;
extern "C" int cpp_static_init_ran() { return g_ctor_ran; }

extern "C" int cpp_add(int a, int b) { return a + b; }

// Uses libstdc++ / std::string internally; the caller only sees a C ABI.
extern "C" int cpp_str_len(const char* s) {
    std::string tmp(s);
    return static_cast<int>(tmp.size());
}

// Exceptions must not cross the H frame (H code has no .eh_frame unwind
// tables).  The wrapper catches everything and reports failure as a value.
extern "C" int cpp_throw_caught(int x) {
    try {
        if (x < 0) throw std::runtime_error("negative");
        return x * 2;
    } catch (const std::exception&) {
        return -1;
    }
}

// Deliberately lets an exception escape: only used by the "throw" probe to
// demonstrate what happens when an exception tries to unwind through a frame
// with no unwind information (std::terminate).
extern "C" void cpp_throw(int x) {
    if (x) throw std::runtime_error("boom");
}
