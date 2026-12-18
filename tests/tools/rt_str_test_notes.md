# Native string / array / parse runtime (`src/native_rt_str.*`)

Independent AArch64 machine-code runtime module for the Hydrogen native
backend. It emits the labels listed below into an `a64::Asm` program; all
memory comes from the existing bump allocator `h_rt_alloc` / `h_rt_realloc`.
No libc/libm is used.

## Files

- `src/native_rt_str.hpp` — public interface + ABI / layout / label docs.
- `src/native_rt_str.cpp` — emitter: `void emitNativeStrRuntime(a64::Asm& a)`.
- `tests/tools/rt_str_test.cpp` — self-contained test driver (generates an
  AArch64 ELF with the runtime + test code, runs it, compares byte-for-byte
  against `runtime/h_runtime.hpp` reference semantics).
- `tests/tools/rt_str_test_notes.md` — this file.

## Test commands

From the project root (no `make` needed):

```sh
g++ -std=gnu++20 -O1 -Isrc tests/tools/rt_str_test.cpp \
    src/native_rt_str.cpp src/native_runtime.cpp src/arm64.cpp -o /tmp/rt_str_test
/tmp/rt_str_test
```

Expected output:

```
PASS: 794 test cases (+ 5 panic cases), 20519 bytes compared
```

(`g++ -std=gnu++20 -O2 -Wall -Wextra -Wno-unused-parameter ...` also builds
without warnings.)

The test driver:

1. Emits the existing core runtime (`emitNativeRuntime`), this module
   (`emitNativeStrRuntime`), `_start` (`emitNativeStart`) and a generated
   `h_main` into one `a64::Asm` program, then calls `buildElf("_start")`.
2. Writes the ELF to `/tmp/rt_str_test_<pid>.elf`, executes it, captures
   stdout/stderr/exit status.
3. Compares stdout byte-for-byte with an expected binary stream built in the
   host program from the C++ reference runtime (`runtime/h_runtime.hpp`:
   `h::arr_*`, `h::str_*`, `h::str_parse_int`, `h::str_parse_float`). The
   stream is made of tagged records (int, bool, string, int array, string
   array, Option<Int>, Option<Float>) so lengths/contents/tags/payloads are
   all checked.
4. Runs the same ELF five more times with `argv[1]` selecting panic cases and
   checks exit status 101 plus exact stderr:
   - `1`: `str_repeat("abc", -1)` → `panic: repeat count must be non-negative`
   - `2`: `arr_insert([1,2], 3, 9)` → `panic: array index out of bounds`
   - `3`: `arr_insert([1,2], -1, 9)` → `panic: array index out of bounds`
   - `4`: `arr_remove([1,2], 2)` → `panic: array index out of bounds`
   - `5`: `arr_remove([1,2], -1)` → `panic: array index out of bounds`

Coverage in `rt_str_test.cpp`: every public function below with normal and
boundary inputs: empty strings/arrays, not-found, negative/huge indices and
slice clamping (including INT64_MIN/MAX), empty separator, `from` empty
replace, n=0 repeat, negative/zero values, duplicates, sort asc/desc (int) and
lexicographic (string), clone independence + shallow pointer identity,
insert growth across realloc (10 inserts), insert-after-pop, remove
head/middle/tail, pop down to empty, all whitespace classes
(`\t \n \v \f \r`, space), non-ASCII bytes (0x80/0xFF), embedded NUL bytes,
parse_int boundaries (INT64_MIN/MAX, ±1 over, unsigned 64-bit overflow,
leading zeros, trailing junk/space, malformed signs), parse_float syntax and
semantics: leading whitespace, signs, `.5`/`5.`/`5.e2`, exponent forms, inf /
infinity / nan / nan(payload) case-insensitivity, nan payload bit patterns,
ERANGE overflow/underflow → None, subnormal boundary, DBL_MIN/DBL_MAX,
round-half-even ties (`9007199254740993`), overflow boundary strings, `0e999…`
→ ±0, embedded NUL, plus 260 deterministic random decimal strings and 40
random integer strings.

## Differential fuzzing (asm vs. glibc)

A separate generator (`/tmp/h/asm_fuzz.cpp`, scratch, not part of the repo)
embedded 3468 inputs into an ELF calling `h_rt_str_parse_float` and
`h_rt_str_parse_int`; results were compared with `std::stod`/`std::stoll`
(whole-string, exceptions mapped to None):

- `parse_int`: **0 mismatches** / 3468 inputs.
- `parse_float`: **5 mismatches** / 3468 inputs, all of them hex-float
  literals (`0x1p3`, `0x1.8p1`, `0X1p0`, `0x1`, `0x10`) which are unsupported
  by design. All decimal, exponent, special (inf/nan/nan(...)), malformed,
  whitespace, embedded-NUL and boundary cases matched, including 400 random
  >19-digit inputs in that corpus.
- Later targeted checks confirmed the >19-digit limitation described below.

## Labels

Public (codegen-facing), all `h_rt_`-prefixed and ABI-compatible with
`emitNativeRuntime`:

```
h_rt_arr_clone_shallow  h_rt_arr_slice   h_rt_arr_contains  h_rt_arr_sort
h_rt_arr_reverse        h_rt_arr_clear   h_rt_arr_join      h_rt_arr_pop
h_rt_arr_insert         h_rt_arr_remove
h_rt_str_slice          h_rt_str_trim    h_rt_str_contains  h_rt_str_starts_with
h_rt_str_ends_with      h_rt_str_replace h_rt_str_to_upper  h_rt_str_to_lower
h_rt_str_repeat         h_rt_str_split   h_rt_str_chars     h_rt_str_hash
h_rt_str_parse_int      h_rt_str_parse_float
```

Internal helpers (same ABI, not intended for codegen):

```
h_rt_str_from_buf  h_rt_str_make_some  h_rt_str_make_none  h_rt_str_ci_match
h_rt_big_zero  h_rt_big_from_u64  h_rt_big_mul5  h_rt_big_shl  h_rt_big_shr1
h_rt_big_cmp  h_rt_big_sub  h_rt_big_bitlen  h_rt_big_extract  h_rt_big_bit
h_rt_big_any_below  h_rt_big_copy  h_rt_big_iszero
```

## ABI notes / gotchas

- Args in `x0..x7`; result in `x0` (secondary `x1` only for
  `h_rt_arr_pop`: `x0=val, x1=has`). `x19..x30` and SP are preserved;
  `x0..x18` may be clobbered. All helpers either are leaves (no `bl`) or
  save `x29/x30` + used callee-saved registers.
- **`h_rt_arr_insert` returns the up-to-date array pointer in `x0`.** When
  `len == cap` it reallocs (bump allocator never frees, so the array may
  move); callers must write `x0` back to the array variable, exactly like
  `h_rt_arr_push`. When no growth happens `x0 ==` input `arr`.
  `h_rt_arr_remove` never reallocates (pointer stable; `x0=val`).
- `h_rt_arr_pop` returns `x0=0, x1=0` on an empty array (value unspecified by
  the contract; this module returns 0 for determinism).
- `h_rt_str_replace(s, "", to)` returns the original string pointer (`s`).
- `h_rt_str_chars(s)` is implemented as a tail branch to
  `h_rt_str_split(s, empty_string)`; both emit one single-byte string per
  byte, including high bytes / NUL bytes.
- `h_rt_str_to_upper/lower` are ASCII-only (bytes outside `a-z`/`A-Z`
  unchanged, matching C-locale `std::toupper/tolower`).
- `h_rt_str_trim` uses C-locale `isspace`: space, `\t`(9), `\n`(10),
  `\v`(11), `\f`(12), `\r`(13).
- Callbacks: `eq_fn(x0=a, x1=b) -> x0 0/1` (`arr_contains`), `cmp_fn(x0=a,
  x1=b) -> x0 signed <0/0/>0` (`arr_sort`); called via `blr`, state kept in
  callee-saved registers. `arr_sort` is an in-place heapsort (O(n log n),
  not stable).
- Arrays store 8-byte slots; `cap` may exceed `len`; `clone_shallow` and
  `slice` allocate new arrays with `cap == len` and copy slots verbatim
  (pointers are shared for Strings).
- Option layout: heap pointer; `[0] = tag` (0 = Some, 1 = None),
  `[8] = payload` (Int: value; Float: IEEE-754 bits; None payload = 0).
  Both Some and None are freshly allocated via `h_rt_alloc(16)`.

## `h_rt_str_parse_float` algorithm

Matches `h::str_parse_float`: `std::stod(s, &idx)` with `idx == s.size()`,
exceptions mapped to `None`. glibc `strtod` sets `ERANGE` (→ `std::stod`
throws `std::out_of_range`) when the rounded result overflows to infinity or
when any exact non-zero value is below `DBL_MIN` (including values that round
up to `DBL_MIN`, and subnormals/underflow to zero; zero significands never
raise). Therefore finite `Some` results in this runtime are always normal
doubles or ±0, and ±inf/NaN only come from the explicit spellings.

1. Syntax scan: C-locale leading whitespace; optional sign; `inf` /
   `infinity` / `nan` / `nan(n-char-sequence)` (case-insensitive; sequence
   chars are ASCII alnum or `_`; payload parsed as base-16 with `0x` prefix,
   base-8 with leading `0`, else base-10, saturating to 64 bits and masked to
   the low 51 bits, matching glibc bit-for-bit); otherwise decimal digits
   with optional `.` and optional exponent. Whole string must be consumed.
2. Mantissa: up to 19 significant digits kept in a `u64` (`m`), further
   non-zero digits folded into a sticky flag; `e10` is the decimal exponent
   so value = `m * 10^e10`. All-zero significand → `±0.0` (Some).
3. `e10 >= 0`: `N = m * 5^e10` as a big integer (32-bit limbs in 64-bit
   slots); `e10 > 308` → overflow → None. Round `N * 2^e10` to 53 bits using
   the top bits, guard bit and sticky (exact big-int reads); ties round to
   even; overflow to infinity → None.
4. `e10 < 0`, `k = -e10`: `k > 340` → underflow → None. D = `5^k`. For
   `k <= 300` the value is always > `DBL_MIN` (no underflow possible);
   for `k` in 301..340 the exact test `m * 2^(1022-k) < 5^k` decides
   underflow → None (this makes the DBL_MIN boundary exact). Otherwise
   compute `Q = floor(m * 2^B / 5^k)` with `B = bitlen(5^k) + 62 - bitlen(m)`
   via a 63-step shift/subtract long division (Q is 62–63 bits), with
   remainder counted as sticky; round `Q * 2^(-(B+k))` to 53 bits with
   guard/sticky and round-half-even; `Q` can never overflow.
5. Build `((msb + 1023) << 52) | (mant & (2^52-1))`, OR in the sign bit;
   allocate a 16-byte Option with tag 0 and payload bits. Panic-free: all
   failures return `None` (tag 1).

### Known limitations

- Hex-float literals (`0x1p3`, `0x1.8p1`, ...) are not parsed → `None`.
  (They are accepted by `std::stod`, so these are the only systematic
  mismatch found in 3468 fuzz inputs.)
- Inputs with **more than 19 significant decimal digits** are truncated to
  19 digits plus a sticky bit:
  - a 1-ulp difference vs. `std::stod` is possible in rare near-halfway cases
    (model fuzz: 4 of ~3000 random 20–45-digit inputs ≈ 0.13%; the asm
    matched all 400 long-digit inputs in the 3468-case asm corpus, but the
    limitation is real and reproduced with e.g.
    `3590712686049057460582395988929.046e-112` → off by 1 ulp);
  - at the `DBL_MIN` / overflow boundary the Some/None decision may differ
    for such long inputs, e.g. the exact 20-digit
    `2.2250738585072013831e-308` (or the full 309/767-digit exact decimal
    expansions of `DBL_MIN` / `DBL_MAX`) are classified as underflow/overflow
    differently.
  All inputs with ≤ 19 significant digits (including the boundaries
  `DBL_MIN`, `DBL_MAX`, min-subnormal spellings, round-half-even ties like
  `9007199254740993`) matched `std::stod` exactly in model fuzzing (4000+
  cases) and asm fuzzing (3468 cases).
- Extremely large `repeat` counts / `join` totals are not guarded against
  size overflow (same as other runtime allocation paths); they simply
  allocate through `h_rt_alloc` (which panics on OOM).
