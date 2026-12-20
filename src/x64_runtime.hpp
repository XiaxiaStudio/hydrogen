#pragma once

#include <string>

#include "x64.hpp"

// x86-64 Linux syscall-only runtime emitter for the Hydrogen native backend
// (MVP; see docs/X64_BACKEND.md §4). Every helper follows the H calling
// convention: integer/pointer arguments in RDI, RSI, RDX, RCX, R8, R9 and the
// integer/pointer result in RAX. RBX, RBP, R12-R15 are preserved.
//
// String layout matches the ARM64 runtime: an 8-byte little-endian length
// header immediately before the UTF-8 bytes ([ptr-8]); arrays are
// [0]=len, [8]=cap, [16+8*i]=element slots; the bump allocator returns
// 16-byte-aligned blocks with a 16-byte header (total size at [ptr-8]).
struct X64RuntimeData {
    // H string header labels (bytes start at label+8).
    std::string panicPrefix;   // "panic: "
    std::string newline;       // "\n"
    std::string msgOob;        // "array index out of bounds"
    std::string msgAssert;     // "assertion failed"
    std::string msgOom;        // "out of memory"
    std::string msgInvalidInt; // "invalid Int string"
    std::string msgFilled;     // "filled_array count must be non-negative"
    std::string strTrue;       // "true"
    std::string strFalse;      // "false"
    std::string strUnit;       // "()"
    std::string invalidIntPrefix;  // "invalid Int string: \""
    std::string quote;             // "\""
    std::string msgDivZero;        // "division by zero"
    std::string msgModZero;        // "modulo by zero"
    std::string msgShiftRange;     // "shift count out of range (expected 0..63)"
    std::string msgNonFiniteFloat; // "cannot convert non-finite Float to Int"
    std::string msgFloatRange;     // "Float value is out of Int range"
    std::string msgNonExhaustive;  // "non-exhaustive match"
    std::string msgUnwrapNone;     // "unwrap() called on None"
    std::string msgUnwrapErr;      // "unwrap() called on Err"
    std::string msgUnwrapErrOnOk;  // "unwrap_err() called on Ok"
    std::string msgStrOob;         // "string index out of bounds"
    std::string msgFmtNotEnough;   // "not enough arguments for format string"
    std::string msgFmtTooMany;     // "too many arguments for format string"
    std::string msgFmtUnmatchedOpen;   // "invalid format string: unmatched '{'"
    std::string msgFmtUnmatchedClose;  // "invalid format string: unmatched '}'"
    std::string invalidFloatPrefix;    // "invalid Float string: \""
    std::string msgInsertOob;          // "insert index out of bounds"
    std::string msgRemoveOob;          // "remove index out of bounds"
    std::string msgRepeat;             // "repeat count must be non-negative"
    std::string msgKeyNotFound;        // "key not found"
};

// Compile-time system-hook labels (SPEC §14.7). All fields are empty for a
// program without system hooks; the default bump allocator and the default
// "panic: <msg>" + exit(101) behaviour are then emitted unchanged.
struct X64RuntimeHooks {
    // `#[panic_handler]` label: fn(String) -> Never. When set, every
    // h_rt_panic call (explicit panic, assert, bounds/div/OOM/atomic/sync
    // panics, main or worker thread) calls this handler with the message
    // String in RDI and never runs the default stderr/exit path.
    std::string panicHandler;
    // `#[global_allocator]` factory label: fn() -> Allocator. Called once from
    // _start before h_main; its returned value is stored as the allocator
    // `self` and passed in RDI to the hook methods. Allocations made while the
    // factory runs still use the bootstrap bump allocator (h_alloc_ready == 0).
    std::string allocatorFactory;
    // `Allocator::alloc` label: method(self, size: Int) -> *mut Bool.
    std::string allocatorAlloc;
    // `Allocator::dealloc` label: method(self, ptr: *mut Bool, size: Int).
    std::string allocatorDealloc;
    bool customAllocator = false;
};

// Emit the runtime helpers and their static data/globals. Emits labels:
//   h_rt_write, h_rt_exit, h_rt_panic, h_rt_panic_oob, h_rt_assert_fail,
//   h_rt_alloc, h_rt_i64_to_str, h_rt_bool_to_str, h_rt_print_str,
//   h_rt_print_bool, h_rt_str_len, h_rt_str_eq, h_rt_str_cmp,
//   h_rt_str_concat, h_rt_str_slice, h_rt_arr_new, h_rt_arr_push,
// plus the internal helpers h_rt_str_from_buf, h_rt_arr_filled,
// h_rt_arr_clone and h_rt_str_parse_int (RAX=value, RDX=0 ok / 1 invalid).
//
// Phase 3a additions:
//   h_rt_print_err_str(RDI=String)  write to stderr (fd=2), RAX = h_rt_write result
//   h_rt_cstr_to_str(RDI=NUL-terminated bytes) -> new String
//   h_rt_build_args() -> Array<String> (argv[0..argc-1] captured at _start)
//   h_rt_format_args(RDI=fmt String, RSI=Array<String>) -> formatted String
//       (runtime {} / {{ / }} parser; panics like ARM64 on malformed format
//        strings and argument-count mismatches)
//   h_rt_str_trim / h_rt_str_to_upper / h_rt_str_to_lower (RDI=String -> String)
//   h_rt_str_contains / h_rt_str_starts_with / h_rt_str_ends_with
//       (RDI=String, RSI=String -> 0/1)
// `_start` stores argc/argv in the globals h_argc/h_argv before aligning RSP.
//
// Phase 3b additions:
//   h_rt_float_to_str(RDI=double bits) -> new String (glibc %.15g, shortest
//       exact decimal with 15 significant digits; sign preserved for
//       zero/inf/nan)
//   h_rt_fmod(RDI=a bits, RSI=b bits) -> result bits (IEEE fmod, exact)
//   h_rt_str_split / h_rt_str_chars / h_rt_str_replace / h_rt_str_repeat
//   h_rt_str_parse_int_opt(RDI=String) -> Option<Int> (tag/payload heap)
//   h_rt_str_parse_float(RDI=String) -> Option<Float>
//   h_rt_option_some(RDI=payload) / h_rt_option_none() -> Option pointer
//   h_rt_arr_sort(RDI=arr, RSI=cmp_fn) -> sorts 8-byte slots in place
//   h_rt_sin / h_rt_cos / h_rt_tan / h_rt_log / h_rt_exp / h_rt_pow
//       (RDI=double bits -> RAX=double bits; exact ports of the AArch64
//       reference algorithms: Cody-Waite + Payne-Hanek trig, atanh log,
//       polynomial exp, C99 pow.  Because x86-64 has no baseline FMA3, the
//       module emits software IEEE-754 FMA helpers x64_fma/x64_fmsub
//       (192-bit exact accumulator + sticky, single round-to-nearest-even)
//       so every FMA step matches AArch64 hardware FMA bit-for-bit.)
//
// Phase 3e Map additions (layout matches ARM64's native_rt_map.cpp: a 32-byte
// header [0]=len,[8]=cap,[16]=entries,[24]=reserved and 16-byte (key,value)
// entries; linear scan with equality/clone callbacks):
//   h_rt_map_new(RDI=cap_hint) -> RAX=map
//   h_rt_map_len(RDI=map) -> RAX=len
//   h_rt_map_clear(RDI=map) -> len=0 (keeps cap/entries)
//   h_rt_map_get(RDI=map, RSI=key, RDX=eq_fn) -> RAX=value, RDX=found(0/1)
//   h_rt_map_contains(RDI=map, RSI=key, RDX=eq_fn) -> RAX=0/1
//   h_rt_map_set(RDI=map, RSI=key, RDX=value, RCX=eq_fn)
//       -> RAX=old value, RDX=replaced(0/1) (insert-or-assign semantics)
//   h_rt_map_remove(RDI=map, RSI=key, RDX=eq_fn)
//       -> RAX=old value, RDX=found(0/1) (last entry fills the hole)
//   h_rt_map_keys / h_rt_map_values (RDI=map, RSI=clone_fn_or_0) -> RAX=Array
//   h_rt_map_clone(RDI=map, RSI=eq_fn, RDX=clone_key_fn, RCX=clone_val_fn)
//       -> RAX=new deep-copied map (eq_fn accepted for ABI symmetry, unused)
// Callbacks follow the H x64 calling convention: eq_fn(RDI=stored key,
// RSI=query key) -> RAX != 0 when equal; clone_fn(RDI=slot) -> RAX = cloned
// slot (0 callback = identity).  The second integer result is returned in
// RDX (the x64 ABI has a single integer result register).
//
// Phase 3e IO/time/process additions (mirror ARM64 native_rt_io.cpp; Linux
// syscalls, plus the Windows W1 kernel32/shell32 implementations of the same
// labels with the same error texts and exit codes):
//   h_rt_realloc(RDI=old ptr, RSI=newsize) -> RAX=new ptr
//   h_rt_env(RDI=name String) -> RAX=Option<String>
//   h_rt_init_env(RDI=argc, RSI=argv)
//   h_rt_read_line() -> RAX=Option<String>
//   h_rt_read_file(RDI=path String) -> RAX=Result<String,String>
//   h_rt_write_file(RDI=path String, RSI=content String)
//       -> RAX=Result<Unit,String>
//   h_rt_now_ms() / h_rt_monotonic_ms() -> RAX=Int milliseconds
//   h_rt_clock() -> RAX=Float bits (monotonic seconds since first call)
//   h_rt_sleep_ms(RDI=ms) -> RAX=0
//   h_rt_exec(RDI=cmd String, RSI=args Array<String>)
//       -> RAX=Result<String,String> (fork+execvp semantics, captures stdout)
// Option/Result blocks are 16-byte [tag(0=Some/Ok,1=None/Err), payload] nodes,
// matching the runtime's existing h_rt_option_some/none layout.
//
// Phase 3e JSON additions (mirror ARM64 native_rt_json.cpp; byte-identical
// parse errors, stringify output and shortest-round-trip float formatting).
// A Json value is an 8-byte pointer to a 16-byte node [tag, payload] with
// tags 0 Null, 1 Bool, 2 Int, 3 Float, 4 String (H String ptr), 5 Array
// (H Array ptr), 6 Object (H Map<String,Json> ptr); nodes are immutable and
// shared by value (no cloning):
//   h_rt_json_null/bool/int/float/string/array/object -> RAX=Json node
//   h_rt_json_parse(RDI=String) -> RAX=Result<Json,String>
//   h_rt_json_stringify / _pretty / to_string / to_pretty(RDI=Json) -> String
//   h_rt_json_eq(RDI=a, RSI=b) -> RAX=0/1
//   h_rt_json_is_{null,bool,int,float,string,array,object}(RDI=Json) -> 0/1
//   h_rt_json_as_{bool,int,float,string,array,object}(RDI=Json) -> Option<T>
//   h_rt_json_get(RDI=Json, RSI=key String) -> Option<Json>  (Object only)
//   h_rt_json_at(RDI=Json, RSI=idx Int) -> Option<Json>      (Array only)
//   h_rt_json_len(RDI=Json) -> RAX=Int (String/Array/Object length, else 0)
// The runtime also exposes h_rt_str_parse_float_core(RDI=String)
//   -> RAX=status(0 ok, 1 overflow, 2 underflow/inexact, 3 invalid), RDX=bits
// and h_rt_str_parse_float_json(RDI=String) -> Option<Float> for the JSON
// number parser; h_rt_str_parse_float keeps its std::stod/ERANGE semantics.
//
// Phase 3e thread/Channel/test-mode additions.  The same labels are emitted
// for Linux (clone/mmap/futex syscalls) and for Windows W2
// (emitX64WinThreadRuntime: CreateThread + ExitThread, a TlsAlloc/TlsSetValue/
// TlsGetValue TLS slot holding the worker's ThreadState* (the main thread
// never sets it, mirroring the Linux FS base == 0 check), SRW locks + a
// CONDITION_VARIABLE per Channel, WaitForSingleObject on the worker HANDLE
// for join):
//   h_rt_thread_spawn(RDI=closure) -> RAX=ThreadState* handle
//       mmap's a 1 MiB stack and clone()s a thread
//       (CLONE_VM|FS|FILES|SIGHAND|THREAD|SYSVSEM|SETTLS|PARENT_SETTID|
//       CHILD_CLEARTID); CLONE_SETTLS installs the ThreadState* as the child's
//       FS base, which h_rt_panic reads with arch_prctl(ARCH_GET_FS) to
//       distinguish worker panics (captured in state->error, thread exits,
//       join re-raises) from main-thread panics (stderr + exit_group(101)).
//       Windows: CreateThread(NULL, 1 MiB reserved (commit on demand),
//       h_win_thread_entry, state, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
//       the worker sets the TLS slot, runs the closure and exits with
//       ExitThread(0); h_rt_panic reads TlsGetValue to tell workers (captured)
//       from the main thread (stderr + ExitProcess(101)).
//   h_rt_thread_join(RDI=handle) -> RAX=0
//   h_rt_thread_join_capture(RDI=handle) -> RAX=panic message or 0
//       Both futex-wait on the done word; the error field is claimed with an
//       atomic xchg so a second join returns 0.
//   h_rt_channel_new() / h_rt_channel_new_cap(RDI=capacity) -> RAX=Channel*
//   h_rt_channel_send(RDI=ch, RSI=value, RDX=clone_fn_or_0)
//   h_rt_channel_try_send(...) -> RAX=0/1
//   h_rt_channel_recv(RDI=ch) -> RAX=value
//   h_rt_channel_try_recv(RDI=ch) -> RAX=Option block [tag(0=Some), payload]
//   h_rt_channel_close / _is_closed / _is_empty / _len (RDI=ch)
//       Same 56-byte Channel layout, FIFO linked-list queue and panic texts as
//       the AArch64 runtime (src/native_rt_thread.cpp).  Linux: the channel
//       and allocator spinlocks use an atomic `xchg` (Asm::xchg) acquire and a
//       TSO release store; blocking waits use FUTEX_WAIT_PRIVATE/WAKE_PRIVATE
//       on the seq word.  Windows: the lock word is a zero-initialized SRW
//       lock and the seq word is a zero-initialized CONDITION_VARIABLE;
//       blocking send/recv use SleepConditionVariableSRW(INFINITE) and
//       enqueue/dequeue/close use WakeAllConditionVariable.  h_rt__alloc_lock
//       is the same zeroed SRW lock on Windows (h_rt_alloc is thread-safe on
//       both targets).  ThreadState is 64 bytes on both (Windows stores the
//       thread HANDLE at offset 48; the Linux tid field at 40 is unused).
//   emitX64Start clears the FS base (ARCH_SET_FS, 0) on the main thread so
//       h_rt_panic's ARCH_GET_FS check sees 0 there and the ThreadState* on
//       workers.
// h_rt_alloc on Linux is guarded by the global spinlock h_rt__alloc_lock so
// concurrent allocations from several threads are safe; its OOM path releases
// the lock before panicking.
//
// Value aggregates (Struct/Enum/Array of aggregates) additionally use
// per-concrete-type clone/equality helpers emitted by x64_codegen (labels
// h_clone_T<n> / h_eq_T<n>), which follow the same H calling convention:
//   h_clone_T<n>(RDI = value) -> RAX = deep value copy
//   h_eq_T<n>(RDI = a, RSI = b) -> RAX = 0/1 (IEEE ordered equality for Float)
// Both use only h_rt_alloc and the fixed runtime panic helpers above.
// `target` selects the OS boundary of the runtime.  Linux (the default and
// the historical behaviour) emits the syscall-only ELF runtime; Windows emits
// Win64-ABI versions of h_rt_write (GetStdHandle + WriteFile), h_rt_exit
// (ExitProcess), h_rt_alloc (VirtualAlloc bump allocator) and the W1
// args/stdin/environment/files/time/exec helpers (emitX64WinIoRuntime:
// GetCommandLineW + shell32 CommandLineToArgvW + LocalFree, GetStdHandle +
// ReadFile, GetEnvironmentVariableW, CreateFileW/ReadFile/WriteFile/
// CloseHandle/GetFileAttributesW, GetSystemTimeAsFileTime,
// QueryPerformanceCounter/Frequency, Sleep, CreatePipe + CreateProcessW +
// WaitForSingleObject + GetExitCodeProcess; UTF-8 <-> UTF-16 through
// MultiByteToWideChar/WideCharToMultiByte).  Every other helper (panics,
// strings, arrays, format, math, parse, Map, option/result, ...) is shared
// unchanged because it only calls h_rt_alloc / h_rt_write / h_rt_exit.  The
// thread/Channel/JoinHandle runtime (including the test-mode worker panic
// capture) is emitted for both Linux and Windows (W2).  The networking
// runtime is emitted for both targets as well (W3): Linux uses the custom
// syscall resolver/DNS runtime, Windows uses Winsock 2 (ws2_32.dll:
// WSAStartup/socket/bind/listen/accept/recv/send/closesocket/connect/
// getaddrinfo/freeaddrinfo/WSAGetLastError) while sharing the portable host
// classification, candidate list, Result-block and errno-text helpers.
void emitX64Runtime(x64::Asm& a, X64RuntimeData& data,
                    x64::X64Target target = x64::X64Target::Linux,
                    const X64RuntimeHooks& hooks = {});

// Emit `_start`: align RSP, call h_main, pass its RAX result to h_rt_exit.
// On Windows the entry point is `h_entry`: align RSP, call h_main, then call
// the imported ExitProcess with h_main's return value as the exit code.
void emitX64Start(x64::Asm& a, x64::X64Target target = x64::X64Target::Linux,
                  const X64RuntimeHooks& hooks = {});
