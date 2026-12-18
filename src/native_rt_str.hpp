#pragma once

#include <string>

#include "arm64.hpp"

// Native AArch64 runtime extensions for the Hydrogen native backend:
// strings, arrays, parsing, and comparison helpers emitted as pure machine
// code (no libc/libm, Linux syscalls only, if anything at all; all heap
// memory comes from the existing bump allocator `h_rt_alloc`).
//
// Usage:
//     a64::Asm a;
//     emitNativeRuntime(a);    // existing core runtime (h_rt_alloc, h_rt_write, ...)
//     emitNativeStrRuntime(a); // this module; order relative to core does not matter
//     ... user code, _start, ...
//     a.buildElf("_start");
//
// Calling convention (identical to the existing native runtime):
//   * integer/pointer arguments in x0..x7, result in x0 (secondary result x1);
//   * Float values are carried as 64-bit IEEE-754 bit patterns in GP regs;
//   * `bl label` to call, `ret` to return;
//   * x19..x30 and SP are preserved; x0..x18 may be clobbered;
//   * memory is only obtained through `bl h_rt_alloc` (never freed).
//
// Data layouts (must match runtime/h_runtime.hpp value semantics):
//   * String:   ptr -> bytes; u64 length at [ptr-8].  Allocation is
//               h_rt_alloc(len + 8); [base] = len; return base + 8.
//   * Array:    [0] = len, [8] = cap, [16 + 8*i] = element slot (8 bytes).
//   * Option:   heap pointer; [0] = tag (0 = Some, 1 = None), [8] = payload
//               (8-byte slot; Float stored as raw IEEE-754 bits).
//   * Bool:     0 / 1 in a GP register.
//
// Public labels emitted by emitNativeStrRuntime (all start with h_rt_):
//
//   Arrays
//     h_rt_arr_clone_shallow(x0=arr) -> x0=new arr
//     h_rt_arr_slice(x0=arr, x1=start, x2=end) -> x0=new arr
//     h_rt_arr_contains(x0=arr, x1=val, x2=eq_fn) -> x0=0/1
//     h_rt_arr_sort(x0=arr, x1=cmp_fn) -> (in place)
//     h_rt_arr_reverse(x0=arr) -> (in place)
//     h_rt_arr_clear(x0=arr) -> (in place)
//     h_rt_arr_join(x0=Array<String>, x1=sep) -> x0=String
//     h_rt_arr_pop(x0=arr) -> x0=val, x1=has(1/0)
//     h_rt_arr_insert(x0=arr, x1=idx, x2=val) -> x0=arr
//         (mutates the array; if len == cap it reallocates and the array may
//          move, so x0 always holds the up-to-date array pointer -- callers
//          must store it back, just like h_rt_arr_push)
//     h_rt_arr_remove(x0=arr, x1=idx) -> x0=val
//
//   Strings
//     h_rt_str_slice(x0=s, x1=start, x2=end) -> x0=String
//     h_rt_str_trim(x0=s) -> x0=String
//     h_rt_str_contains(x0=s, x1=sub) -> x0=0/1
//     h_rt_str_starts_with(x0=s, x1=prefix) -> x0=0/1
//     h_rt_str_ends_with(x0=s, x1=suffix) -> x0=0/1
//     h_rt_str_replace(x0=s, x1=from, x2=to) -> x0=String
//     h_rt_str_to_upper(x0=s) -> x0=String  (ASCII only)
//     h_rt_str_to_lower(x0=s) -> x0=String  (ASCII only)
//     h_rt_str_repeat(x0=s, x1=n) -> x0=String  (n < 0 panics)
//     h_rt_str_split(x0=s, x1=sep) -> x0=Array<String>
//     h_rt_str_chars(x0=s) -> x0=Array<String>
//     h_rt_str_hash(x0=s) -> x0=u64 (FNV-1a 64-bit)
//
//   Parsing (Option layout as above; Float payload is IEEE-754 bits)
//     h_rt_str_parse_int(x0=s) -> x0=Option<Int>
//         Equivalent to std::stoll(s, &idx, 10) with idx == s.size();
//         invalid syntax / trailing characters / int64 overflow => None.
//     h_rt_str_parse_float(x0=s) -> x0=Option<Float>
//         Equivalent to std::stod(s, &idx) with idx == s.size() and no
//         exception thrown (i.e. h::str_parse_float).  Accepts leading
//         whitespace (C isspace: space \t \n \v \f \r), optional sign,
//         decimal / fractional / exponent forms, and case-insensitive
//         inf / infinity / nan / nan(n-char-sequence).  Returns None for
//         malformed input, trailing characters, overflow (value rounds to
//         infinity) and underflow (any exact non-zero value below DBL_MIN --
//         glibc sets ERANGE there and std::stod throws std::out_of_range).
//         Decimal -> binary conversion uses exact big-integer arithmetic
//         (h_rt_big_* helpers below): up to 19 significant decimal digits are
//         kept exactly and any further non-zero digit becomes a sticky bit.
//         Known limits: hex-float literals ("0x1p3") return None; inputs with
//         more than 19 significant digits can be 1 ulp off in ~0.1% of cases
//         and the Some/None decision right at the DBL_MIN or overflow
//         boundary may differ for such long inputs.
//
// Callback conventions for the array helpers:
//     eq_fn(x0=a, x1=b) -> x0=0/1      (used by h_rt_arr_contains)
//     cmp_fn(x0=a, x1=b) -> x0 signed  (<0, 0, >0; used by h_rt_arr_sort)
//
// Internal helper labels also emitted (same ABI; not intended for codegen):
//     h_rt_str_from_buf(x0=src, x1=len) -> x0=new String
//     h_rt_str_make_some(x0=payload) -> x0=Option
//     h_rt_str_make_none() -> x0=Option
//     h_rt_big_zero / h_rt_big_from_u64 / h_rt_big_mul5 / h_rt_big_shl /
//     h_rt_big_shr1 / h_rt_big_cmp / h_rt_big_sub / h_rt_big_bitlen /
//     h_rt_big_extract / h_rt_big_bit / h_rt_big_any_below / h_rt_big_copy /
//     h_rt_big_iszero / h_rt_str_ci_match
//   (big-integer primitives used by h_rt_str_parse_float; 32-bit limbs stored
//    in 64-bit slots, little-endian limb order).
//
// Panic messages (via existing h_rt_panic):
//   * repeat with n < 0:            "repeat count must be non-negative"
//   * arr_insert/arr_remove index
//     out of range:                 "array index out of bounds"
void emitNativeStrRuntime(a64::Asm& a);
