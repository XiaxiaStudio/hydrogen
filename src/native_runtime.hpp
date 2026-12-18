#pragma once

#include <string>

#include "arm64.hpp"

// Runtime support for the Hydrogen native backend. All helpers are emitted as
// AArch64 machine code using only Linux syscalls; no libc, libm, or external
// runtime library is used.
struct NativeRuntime {
    std::string emptyStr;   // labels below are addString headers (chars at label+8)
    std::string trueStr;
    std::string falseStr;
    std::string msgDiv0;
    std::string msgMod0;
    std::string msgOob;
    std::string msgShift;
    std::string msgAssert;
    std::string msgOom;
    std::string msgInvalidInt;
    std::string msgFilled;
};

NativeRuntime emitNativeRuntime(a64::Asm& a);
void emitNativeStart(a64::Asm& a);
