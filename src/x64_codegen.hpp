#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "ast.hpp"
#include "native_ffi.hpp"
#include "sema.hpp"
#include "x64.hpp"

// Compile a type-checked Hydrogen program to a static, self-contained
// x86-64 Linux ELF64 executable (no libc, no external assembler/linker).
//
// The generated code follows the H x86-64 ABI from docs/X64_BACKEND.md:
// integer/pointer arguments in RDI, RSI, RDX, RCX, R8, R9, Float arguments in
// XMM0-XMM7, integer/pointer results in RAX and Float results in XMM0. All
// arguments are staged by the caller in 16-byte stack slots at [RSP +
// 16*(n-1-i)] before the call; the callee's standard prologue (push rbp; mov
// rbp, rsp; sub rsp, frame) leaves argument i at [rbp + 16 + 16*(n-1-i)] for
// arguments beyond the register categories. RSP is 16-byte aligned before
// every call. RBX, RBP and R12-R15 are callee-saved and never used as
// scratch registers by generated code.
//
// Function values/closures are heap pointers to a block
// [fn_ptr, capture_0, ...]; named functions used as values allocate an
// 8-byte block holding only the code address. An indirect call loads the
// code pointer from [closure] and passes R10 = closure + 8 as the hidden
// environment argument; lambda bodies save R10 on entry and read captures
// (deep-cloned at creation time) as immutable slots. See
// docs/X64_BACKEND.md §12.
//
// The MVP implementation is deliberately simple: every local and temporary
// lives in an 8-byte stack slot and every expression evaluates into RAX (or
// XMM0 for Float). Unsupported language constructs throw NativeUnsupported
// with a source location; callers print it as "x64 backend: ...".
class X64Codegen {
public:
    // `ffi` carries the --include/--link/--ffi-abi metadata (and project search
    // paths) used by extern "C" programs; it is ignored when the program has
    // no extern declarations (the static ELF path is unchanged).
    X64Codegen(Program& program, SemaResult& sema, NativeFfiOptions ffi = {});
    ~X64Codegen();
    // `target` selects Linux ELF64 (default, unchanged) or Windows PE64
    // (--target=x86_64-windows).  The H-to-H ABI is identical on both; the
    // Windows target only swaps the runtime's OS boundary and emits a PE32+
    // image through Asm::buildPe64().
    std::vector<uint8_t> generate(bool testMode = false,
                                  x64::X64Target target = x64::X64Target::Linux);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
