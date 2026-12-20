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

// Compile-time system-hook labels (SPEC §14.7). All fields are empty for a
// program without system hooks; the default bump allocator and the default
// "panic: <msg>" + exit(101) behaviour are then emitted unchanged.
struct NativeRuntimeHooks {
    // `#[panic_handler]` label: fn(String) -> Never. When set, every
    // h_rt_panic call (explicit panic, assert, bounds/div/OOM/atomic/sync
    // panics, main or worker thread) calls this handler with the message
    // String in x0 and never runs the default stderr/exit path.
    std::string panicHandler;
    // `#[global_allocator]` factory label: fn() -> Allocator. Called once from
    // _start before h_main; its returned value is stored as the allocator
    // `self` and passed in x0 to the hook methods. Allocations made while the
    // factory runs still use the bootstrap bump allocator (h_alloc_ready == 0).
    std::string allocatorFactory;
    // `Allocator::alloc` label: method(self, size: Int) -> *mut Bool.
    std::string allocatorAlloc;
    // `Allocator::dealloc` label: method(self, ptr: *mut Bool, size: Int).
    std::string allocatorDealloc;
    bool customAllocator = false;
};

NativeRuntime emitNativeRuntime(a64::Asm& a, const NativeRuntimeHooks& hooks = {});
void emitNativeStart(a64::Asm& a, const NativeRuntimeHooks& hooks = {});
