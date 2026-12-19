#pragma once

#include "arm64.hpp"

// Hydrogen native backend: FFI-only runtime helpers (AArch64 machine code).
//
// emitNativeFfiRuntime(a) emits:
//
//   h_rt_str_to_cstr(x0 = H String pointer) -> x0 = char*
//
// H strings are immutable byte buffers whose length lives at [ptr-8] and which
// are NOT guaranteed to be NUL-terminated (e.g. h_rt_str_concat allocates only
// len+8 bytes). C functions expect `const char*`, so this helper allocates
// len+1 bytes with the bump allocator, copies the bytes and appends a NUL.
// The returned copy is owned by the H heap (never freed by H; C must not free
// it). A null H pointer is treated as an empty string.
//
// The helper follows the AAPCS64/H native convention: it saves/restores
// x19-x22, uses only caller-saved x0-x18/x9-x11 internally, keeps SP 16-byte
// aligned and calls only h_rt_alloc (which preserves x19-x28). It is emitted
// only for programs that use extern "C" declarations (FFI dynamic path), so
// the static ELF output is unchanged.
//
// Existing `h_rt_cstr_to_str` (in the core runtime) is reused for the reverse
// conversion of C char* return values (NULL is handled by the caller by
// substituting the empty H string).
void emitNativeFfiRuntime(a64::Asm& a);
