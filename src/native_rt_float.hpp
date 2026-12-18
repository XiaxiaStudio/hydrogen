#pragma once

#include "arm64.hpp"

// Native runtime support for formatting Float (IEEE 754 double) values.
//
// emitNativeFloatRuntime(a) emits one exported routine:
//
//   h_rt_float_to_str(x0 = double bits) -> x0 = Hydrogen String pointer
//
// The produced text is byte-identical to the C++ reference backend's
// `std::ostream << std::setprecision(15) << v` (default float format, which on
// this platform is glibc `printf("%.15g", v)`):
//   * 15 significant decimal digits, correctly rounded (round-half-to-even);
//   * fixed notation for decimal exponents in [-4, 14], scientific otherwise;
//   * trailing fractional zeros are removed ("2", "1000000", "2.5");
//   * scientific exponent uses at least two digits ("1e+15", "1e-05",
//     "1.79769313486232e+308");
//   * special values: "inf", "-inf", "nan", "-nan", "0", "-0".
//
// ABI: x0 holds the 64-bit IEEE-754 pattern of the value on entry; x0 returns
// the Hydrogen String pointer (layout: `[ptr-8] = u64 length`, UTF-8 bytes).
// The routine preserves x19-x30 and SP; it may clobber x0-x18. It allocates
// the result string through the runtime's `h_rt_alloc` (emitted by
// emitNativeRuntime), so emitNativeRuntime must be part of the same program.
// No other runtime helpers and no data labels are used; all literals are built
// on the stack.
void emitNativeFloatRuntime(a64::Asm& a);
