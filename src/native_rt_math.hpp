#pragma once

#include "arm64.hpp"

// Native runtime support for double-precision transcendental math (Float
// builtins), emitted as self-contained AArch64 machine code.
//
// emitNativeMathRuntime(a) emits the following exported routines (labels are
// globally resolved by the native assembler, so the emitter may be placed in
// any order relative to emitNativeRuntime and the other runtime modules):
//
//   h_rt_sin(x0 = double bits)             -> x0 = double bits   sin(x)
//   h_rt_cos(x0 = double bits)             -> x0 = double bits   cos(x)
//   h_rt_tan(x0 = double bits)             -> x0 = double bits   tan(x)
//   h_rt_log(x0 = double bits)             -> x0 = double bits   ln(x)  (natural log)
//   h_rt_exp(x0 = double bits)             -> x0 = double bits   e^x
//   h_rt_pow(x0 = a bits, x1 = b bits)     -> x0 = double bits   a^b   (optional helper)
//
// ABI (identical to the rest of the native runtime):
//   * arguments in x0..x1, result in x0; a Float is passed/returned as its
//     64-bit IEEE-754 binary64 bit pattern;
//   * `bl label` call / `ret` return;
//   * x19-x30 (including x29/x30) and SP are preserved; x0-x18 and d0-d15 are
//     caller-saved and may be clobbered.
//
// Dependencies:
//   * The module is fully self-contained: it needs no base runtime helpers
//     (h_rt_alloc, h_rt_write, ...) and no other runtime module.  The only
//     data is a read-only 2/pi bit table used by the large-argument range
//     reduction for sin/cos/tan.  `h_rt_pow` calls `h_rt_log`/`h_rt_exp` from
//     this same module.
//   * The assembler must provide the double-precision FMA forms `fmadd` and
//     `fmsub` (see src/arm64.hpp).  No instructions beyond a64::Asm's public
//     API are emitted.
//
// Algorithms (all arithmetic is IEEE-754 binary64, round-to-nearest-even):
//   * sin/cos: Cody-Waite range reduction with a 3-part split of pi/2,
//     evaluated with fused multiply-add so the products k*pi/2 are exact
//     before subtraction (`k = round(x * 2/pi)`, `r = x - k*pi/2`).
//     A correction pass moves r into [-pi/4, pi/4] and fixes k if the rounded
//     k was off by one.  For |x| >= 2^52 the reduction switches to a
//     Payne-Hanek style reduction: the 2/pi bit string (prefixed with two
//     zero bits) is read at bit offset E (E = unbiased exponent - 52) from a
//     1344-bit table and multiplied by the 53-bit significand using 32-bit
//     limbs, giving the quadrant and a 62-bit fractional part of x*(2/pi).
//     sin(r) and cos(r) use degree-19 / degree-18 Taylor polynomials in r^2
//     (truncation <= ~4e-21 on |r| <= pi/4), then quadrant symmetries are
//     applied.  cos(-0) = 1, sin(-0) = -0; sin/cos(±inf) = NaN; NaN -> quiet NaN.
//   * tan: sin(x)/cos(x) from the same reduction/polynomials.  Because the
//     FMA range reduction keeps the residual accurate near multiples of pi/2,
//     tan stays accurate near its poles (e.g. tan(nearest double to pi/2) is
//     ~ +1.633e16 and matches glibc to 0 ulp in the test).
//   * log: x = m * 2^e with m in [sqrt(1/2), sqrt(2)) (subnormals are first
//     scaled by 2^52), u = (m-1)/(m+1), ln(m) = 2u * sum_{k=0..10} u^(2k)/(2k+1)
//     (|u| <= 0.1716, truncation < 1e-18 relative), then
//     ln(x) = e*LN2_HI + (ln(m) + e*LN2_LO) where LN2_HI has 42 significant
//     bits so e*LN2_HI is exact for the full exponent range and the sum is a
//     single rounding.  ln(±0) = -inf; ln(negative) = NaN; ln(+inf) = +inf;
//     ln(NaN) = NaN.
//   * exp: k = round(x / ln2), r = x - k*ln2 (two-part ln2 with FMA so the
//     reduction is accurate even when r is tiny); e^r by a degree-14 Taylor
//     polynomial (truncation < 1e-19 on |r| <= ln2/2).  The result is scaled
//     by 2^k: k in [-1022, 1023] uses a constructed power of two; k == 1024
//     is handled as (2*e^r)*2^1023 so values just below the overflow threshold
//     still round correctly; k in [-1075, -1023] uses a two-step scaling
//     (e^r * 2^-1022) * 2^(k+1022) so subnormal results are rounded once;
//     k <= -1076 flushes to +0.  exp(+inf) = +inf, exp(-inf) = +0,
//     exp(NaN) = NaN, exp(±0) = 1.
//   * pow: C99/C++ special-case semantics (pow(x,±0)=1, pow(1,y)=1,
//     pow(-1,±inf)=1, pow(±0,y)/pow(±inf,y) signs for odd integer y,
//     negative base only with integer exponent).  NaN handling follows
//     glibc/libm bit-for-bit: a signaling NaN operand is quieted and returned
//     before any special-case shortcut (x before y); quiet NaNs obey the C99
//     shortcuts (y==0 / x==1 -> 1) and otherwise the base NaN wins over the
//     exponent NaN; negative-base domain errors return a canonical positive
//     quiet NaN.  Integer
//     exponents with |y| < 2^53 use binary exponentiation (exact for small
//     powers such as pow(2,10)=1024, pow(4,0.5) uses the general path and
//     yields 2).  A negative integer exponent first computes x^|y| and takes
//     the reciprocal; if x^|y| overflows (so the true result is subnormal or
//     zero), it recomputes (1/x)^|y| by binary exponentiation when |y| <= 4096
//     (exact for powers of two, e.g. pow(2,-1024) = 2^-1024 and
//     pow(2,-1074) = DBL_TRUE_MIN) and otherwise falls back to exp(y*ln x).
//     All other cases (non-integer y, or huge integer |y| >= 2^53, which is
//     always even) compute exp(y*ln(x)).
//
// Accuracy (measured by tests/tools/rt_math_test.cpp against glibc libm,
// host C++ std::sin/cos/tan/log/exp/pow; ~11k cases per seed, verified over
// 20 seeds, plus ABI and self-contained checks):
//   * sin/cos: <= 1 ulp for all tested |x| < 2^52 (incl. |x| <= 1e6 and near
//     multiples of pi/2 up to 1e9).  For |x| >= 2^52 (Payne-Hanek) the
//     absolute error is <= ~2.2e-16 (relative error <= ~2e-13 when the true
//     result happens to be tiny; this shows up as a larger ulp count only
//     because ulps are tiny near zero).
//   * tan: <= 2 ulp and relative error <= ~4e-16 for |x| <= 1e6; <= 3 ulp
//     over |x| < 2^52 (including near poles, e.g. tan(nearest double to pi/2)
//     matches glibc to 0 ulp).  For |x| >= 2^52 the Payne-Hanek reduced
//     argument has ~1e-16 absolute error, so relative error is roughly
//     1e-16 / |cos x| (measured worst case over random huge inputs ~2e-13).
//   * log: <= 2 ulp and relative error <= ~4.2e-16 over the full positive
//     finite range including subnormals and DBL_MAX.
//   * exp: <= 1 ulp and relative error <= ~2.2e-16 over [-746, 710],
//     including the subnormal/underflow and overflow edges; correct specials.
//   * pow: integer |y| < 2^53 -> <= 9 ulp (exact for small integer powers and
//     for power-of-two subnormal cases); non-integer y / huge y -> relative
//     error <= ~3e-14 for ordinary results (exp(y*ln x) amplifies the ~ulp
//     log error by |y*ln x|; measured worst case ~2.96e-14 for
//     pow(10, -309) and ~5.99e-16 for pow(10, 308); not guaranteed correctly
//     rounded).
//
// Known limitations / notes:
//   * For |x| >= 2^52, sin/cos/tan use the Payne-Hanek path whose reduced
//     argument (a double) has ~1e-16 absolute error (<= ~2.2e-16 observed):
//     results whose true magnitude is extremely small (|sin|, |cos| or the
//     reduced |r| below ~1e-9) lose relative accuracy; absolute error stays
//     ~1e-16.  For |x| < 2^52 the FMA Cody-Waite path is accurate to ~1 ulp
//     (tan <= 2-3 ulp, relative error ~4e-16).  Huge args are handled for
//     all finite doubles (no "argument too large" domain error).
//   * NaN propagation matches glibc/libm bit-for-bit for NaN inputs:
//     sin/cos/tan/log/exp/one-arg pow return the input NaN quieted (quiet bit
//     set, sign and payload preserved), for both quiet and signaling NaNs.
//     Domain errors and +/-inf arguments (sin(inf), log(negative),
//     log(-inf), pow(negative, non-integer)) return the canonical positive
//     quiet NaN 0x7FF8000000000000, also matching glibc.  pow applies the
//     sNaN-before-special-case and base-before-exponent ordering described
//     above.  Verified bit-exact by the [NaN propagation] section of
//     tests/tools/rt_math_test.cpp (53 cases against the host libm).
//   * pow non-integer exponents use double-precision ln/exp (not a
//     double-double log), so accuracy degrades for large |y*ln x|; measured
//     relative error is <= ~3e-14 for ordinary results (a few e-14
//     overall), but it is not guaranteed correctly rounded.  Integer
//     exponents are handled by binary exponentiation; subnormal results from
//     negative integer exponents are exact for powers of two and otherwise
//     within ~1e-13 relative.
//   * All functions are pure and reentrant; they allocate no memory and make
//     no syscalls.  Performance is not a primary goal (polynomial + FMA), but
//     each call is a few dozen to a few hundred instructions with no loops
//     except the tiny power/exponentiation and quadrant-correction loops.
void emitNativeMathRuntime(a64::Asm& a);
