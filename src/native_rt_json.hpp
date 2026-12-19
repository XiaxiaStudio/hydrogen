#pragma once

#include "arm64.hpp"

// ---------------------------------------------------------------------------
// Hydrogen native backend: JSON runtime (AArch64 machine code).
//
// Emits the h_rt_json_* labels listed below as pure AArch64 machine code
// through a64::Asm.  No libc/libm: all heap memory comes from the bump
// allocator `h_rt_alloc` (and `h_rt_realloc`), and the module reuses the
// existing native runtime helpers.
//
// Required companion modules (emit all of them into the same `Asm` before
// buildElf; call order does not matter because labels resolve globally):
//   * emitNativeRuntime(a)      -- h_rt_alloc/realloc, h_rt_i64_to_str,
//                                  h_rt_str_concat/eq/cmp, h_rt_arr_new/push...
//   * emitNativeStrRuntime(a)   -- h_rt_str_from_buf, h_rt_arr_clone_shallow,
//                                  h_rt_arr_sort, h_rt_str_parse_int,
//                                  h_rt_str_parse_float_json,
//                                  h_rt_str_parse_float_core,
//                                  h_rt_str_make_some/none
//   * emitNativeMapRuntime(a)   -- h_rt_map_new/set/get/len/keys/clone
//   (emitNativeFloatRuntime is no longer required by this module: JSON float
//    formatting has its own exact shortest-round-trip converter; it is still
//    harmless to emit.)
//
// Value representation
// --------------------
// A JSON value is an 8-byte pointer to a 16-byte heap node:
//   [ 0] u64 tag
//   [ 8] u64 payload
// Tags:
//   0 Null    payload 0
//   1 Bool    payload 0 / 1
//   2 Int     payload raw int64_t
//   3 Float   payload raw IEEE-754 double bit pattern
//   4 String  payload H String pointer (bytes; u64 length at [ptr-8])
//   5 Array   payload H Array pointer (element slots hold Json node pointers)
//   6 Object  payload H Map<String,Json> pointer (key = H String pointer,
//             value = Json node pointer; see native_rt_map.hpp for layout)
// Json nodes are treated as immutable: they are never mutated after creation.
// The Array/Map payloads of a node are private copies owned by the node.
//
// Auxiliary blocks (16 bytes each, allocated with h_rt_alloc):
//   * Result<Json,String>: [0]=tag (0=Ok, 1=Err), [8]=payload
//         Ok  -> payload = Json node pointer
//         Err -> payload = H String pointer (error message)
//   * Option<T>: [0]=tag (0=Some, 1=None), [8]=payload (None payload = 0)
//     (the Option makers of emitNativeStrRuntime are reused)
//
// ABI
// ---
// Same as the rest of the native backend: arguments in x0..x7, results in x0
// (second result in x1), `bl` to call, `ret` to return.  Every public label
// preserves x19-x30 and SP; x0-x18 may be clobbered.  Recursive parser and
// writer frames save x19-x28 and X29/X30; the stack stays 16-byte aligned.
//
// Public labels (all emitted by emitNativeJsonRuntime)
// ---------------------------------------------------
//   Constructors
//     h_rt_json_null()                  -> x0 = Json node
//     h_rt_json_bool(x0 = 0/1)          -> x0 = Json node (payload normalized to 0/1)
//     h_rt_json_int(x0 = Int)           -> x0 = Json node
//     h_rt_json_float(x0 = double bits) -> x0 = Json node
//     h_rt_json_string(x0 = String)     -> x0 = Json node
//     h_rt_json_array(x0 = Array<Json>) -> x0 = Json node (copies the array)
//     h_rt_json_object(x0 = Map<String,Json>) -> x0 = Json node (copies the map)
//
//   Parsing
//     h_rt_json_parse(x0 = String) -> x0 = Result<Json,String>
//         Parser semantics and error messages are aligned with the C++
//         reference JsonParser in runtime/h_runtime.hpp:
//           "JSON parse error at byte <pos>: <message>"
//         where <pos> is the exact byte offset of pos_ when the C++ parser
//         fails.  Messages: expected string; unterminated escape sequence;
//         invalid hex digit in unicode escape; incomplete unicode escape;
//         unpaired high surrogate; invalid low surrogate; unpaired low
//         surrogate; invalid escape sequence; unterminated string; unescaped
//         control character in string; invalid number; leading zero in
//         number; invalid fraction; invalid exponent; number out of range;
//         unexpected end of input; invalid literal; unterminated array;
//         expected ',' or ']' in array; expected object key string; expected
//         ':' after object key; unterminated object; expected ',' or '}' in
//         object; nesting too deep; unexpected character 'c'; unexpected
//         trailing characters.
//         * Numbers are validated against the strict JSON grammar, then:
//           without '.'/'e'/'E' the raw token is first parsed as Int with
//           h_rt_str_parse_int; on failure (overflow) it falls back to
//           the Float path; tokens with '.'/'e'/'E' go straight to the Float
//           path.  The Float path calls h_rt_str_parse_float_json, which
//           follows strtod(): underflowing tokens such as "1e-400" yield
//           +/-0.0, subnormal tokens such as "1e-323" / "4.9e-324" yield the
//           correctly rounded subnormal, values up to DBL_MAX are accepted,
//           and rounding to infinity reports "number out of range".
//           (h_rt_str_parse_float / std::stod semantics are narrower: they
//           reject inexact subnormal/underflow as ERANGE; the JSON parser
//           uses the strtod-finite variant instead.)
//         * Strings handle the standard escapes, \uXXXX, UTF-16 surrogate
//           pairs and UTF-8 encoding, reject unescaped bytes < 0x20, and may
//           contain embedded NUL bytes.
//         * Duplicate object keys: the later value replaces the earlier one
//           (the map keeps the first key slot, like the C++ std::map).
//         * Nesting depth: depth > 512 fails with "nesting too deep".
//         * Empty input and trailing non-whitespace bytes are rejected.
//
//   Serialization
//     h_rt_json_stringify(x0 = Json) -> x0 = String        (compact)
//     h_rt_json_stringify_pretty(x0 = Json) -> x0 = String (2-space indent)
//     h_rt_json_to_string(x0 = Json) -> x0 = String        (alias of stringify)
//     h_rt_json_to_pretty(x0 = Json) -> x0 = String        (alias of pretty)
//         Compact/pretty layout follows json_write_value() in h_runtime.hpp.
//         Object keys are written in ascending byte order (std::map order):
//         h_rt_map_keys + h_rt_arr_sort(keys, h_rt_str_cmp).  String escaping:
//         \" \\ \b \f \n \r \t, other bytes < 0x20 as lowercase \u00xx, all
//         other bytes copied verbatim.  Int via h_rt_i64_to_str.
//         Float: non-finite (inf/-inf/nan) -> "null"; +/-0.0 -> "0.0" /
//         "-0.0"; otherwise shortest round-trip formatting matching libstdc++
//         std::to_chars(double) (chars_format::general) with the JSON rule
//         "append .0 when the text has none of '.', 'e', 'E'".  Details:
//           - The exact decimal digits of the double are produced with the
//             same big-integer method as h_rt_float_to_str (M = m*2^e or
//             m*5^-e, base-10^9 extraction; up to 767 digits).
//           - The shortest precision p in [1,17] is found by binary search:
//             round the exact digits to p significant digits (half-to-even),
//             build "<p digits>e<exp>" as a stack H String, and parse it back
//             with h_rt_str_parse_float_core (exact for <= 17 digits incl.
//             subnormals); the first p whose bits match wins.  Floor and ceil
//             candidates at p-1 are also tried (asymmetric rounding-interval
//             edge at powers of two).
//           - Style matches libstdc++ to_chars: scientific only when strictly
//             shorter than fixed (ties choose fixed; e.g. 10000 -> "10000",
//             1e-4 -> "1e-04", 1e5 -> "1e+05"); exponent always has a sign
//             and at least two digits.  In fixed notation, when all shortest
//             digits are in the integer part, the exact integer digits of the
//             double are emitted (libstdc++ behavior: 2^63 ->
//             "9223372036854775808.0", not a 17-digit rounded form).
//           - Verified byte-for-byte against std::to_chars on 1500 random
//             finite doubles + targeted subnormal/tie/boundary patterns in
//             tests/tools/rt_json_test.cpp.
//
//   Equality
//     h_rt_json_eq(x0 = a, x1 = b) -> x0 = 0/1
//         Tags must match (Int != Float).  Null true; Bool/Int payload
//         equality; Float `==` (so NaN != NaN, +0.0 == -0.0); String byte
//         equality (h_rt_str_eq); Array length + element-wise recursion;
//         Object equal length + every key of a exists in b with recursively
//         equal value (key order irrelevant).
//
//   Predicates (tag comparison; x0 = node -> x0 = 0/1)
//     h_rt_json_is_null / is_bool / is_int / is_float / is_string / is_array
//     / is_object
//
//   Accessors (x0 = node -> x0 = Option<T>)
//     h_rt_json_as_bool
//     h_rt_json_as_int
//     h_rt_json_as_float    (accepts Float *or* Int; Int converted with scvtf)
//     h_rt_json_as_string
//     h_rt_json_as_array    (returns a copy via h_rt_arr_clone_shallow)
//     h_rt_json_as_object   (returns a copy via h_rt_map_clone(map,str_eq,0,0))
//     h_rt_json_get(x0 = node, x1 = key String) -> Option<Json>  (Object only)
//     h_rt_json_at(x0 = node, x1 = idx Int) -> Option<Json>      (Array only,
//                                                                   0 <= idx < len)
//     h_rt_json_len(x0 = node) -> Int   (String/Array/Object length; else 0)
//
// Internal helper labels (same ABI; not intended for codegen):
//   h_rt_json__alloc_node, h_rt_json__fail, h_rt_json__skipws,
//   h_rt_json__match_lit, h_rt_json__readhex4, h_rt_json__append_utf8,
//   h_rt_json__parse_string, h_rt_json__parse_number,
//   h_rt_json__fail_unexpected, h_rt_json__parse_value,
//   h_rt_json__format_double, h_rt_json__w_ensure/_w_bytes/_w_byte/
//   _w_static/_w_str/_w_spaces/_w_escaped/_w_value, h_rt_json__finish,
//   h_rt_json__write_start, h_rt_json__eq
// ---------------------------------------------------------------------------
void emitNativeJsonRuntime(a64::Asm& a);
