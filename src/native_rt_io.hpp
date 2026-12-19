#pragma once

#include <string>

#include "arm64.hpp"

// Native AArch64 runtime extensions for the Hydrogen native backend:
// environment, standard input, file I/O, wall/monotonic clocks, sleep, and
// subprocess execution.  Everything is emitted as pure machine code using
// Linux syscalls only (no libc); heap memory comes exclusively from the
// existing bump allocator `h_rt_alloc`.
//
// Usage:
//     a64::Asm a;
//     emitNativeRuntime(a);    // core runtime: h_rt_alloc, h_rt_write,
//                              // h_rt_panic, h_rt_cstr_to_str, h_rt_str_concat,
//                              // h_rt_i64_to_str, h_argc/h_argv, ...
//     emitNativeIoRuntime(a);  // this module (order relative to core is free)
//     ... user code, _start, ...
//     a.buildElf("_start");
//
// Calling convention (identical to the existing native runtime):
//   * integer/pointer arguments in x0..x7, result in x0 (secondary result x1);
//   * Float values are carried as 64-bit IEEE-754 bit patterns in GP regs;
//   * `bl label` to call, `ret` to return;
//   * x19..x30 and SP are preserved; x0..x18 may be clobbered;
//   * memory is only obtained through `bl h_rt_alloc` / `bl h_rt_realloc`
//     (never freed; results are handed back to the H heap).
//
// Data layouts (must match runtime/h_runtime.hpp value semantics):
//   * String:   ptr -> bytes; u64 length at [ptr-8].  Allocation is
//               h_rt_alloc(len + 8); [base] = len; return base + 8.
//               Bytes are UTF-8/raw and are NOT NUL-terminated.
//   * Array:    [0] = len, [8] = cap, [16 + 8*i] = element slot (8 bytes).
//   * Option:   heap pointer; [0] = tag (0 = Some, 1 = None), [8] = payload
//               (8-byte slot; 0 when None).
//   * Result:   heap pointer; [0] = tag (0 = Ok, 1 = Err), [8] = payload
//               (8-byte slot; Unit is 0, String is a H String pointer).
//
// Environment (envp) convention
// ------------------------------
// Linux AArch64 process entry has `sp -> argc, argv[0..argc-1], NULL, envp...`.
// `emitNativeStart` (core runtime) stores argc in global `h_argc` and argv in
// global `h_argv` before calling `h_main`.  This module derives envp LAZILY on
// the first call to `h_rt_env` (or the first subprocess spawn):
//
//       envp = h_argv + (h_argc + 1) * 8
//
// and caches it in the module global `h_io_envp`.  Therefore no `_start`
// change is required when programs use the standard `emitNativeStart`.
//
// Programs with a custom `_start` that does NOT call `emitNativeStart` (or that
// want to pass a different environment) may call, right at startup:
//
//       h_rt_init_env(x0 = argc, x1 = argv)
//
// which stores argc/argv into `h_argc`/`h_argv` and computes + caches envp from
// `argv + (argc + 1) * 8`.  Call it before any `h_rt_env` or `h_rt_exec`.
// A `h_argv == 0` process is treated as having an empty environment.
//
// Public labels emitted by emitNativeIoRuntime (all start with h_rt_):
//
//   Environment
//     h_rt_env(x0=name String) -> x0=Option<String>
//         Scans envp for the first entry `NAME=value` whose name bytes equal
//         `name` exactly and is followed by '='.  Returns Some(value) with the
//         value copied as a H String, or None.  An entry whose name merely has
//         `name` as a prefix (e.g. name "FOO", entry "FOOBAR=1") does NOT
//         match.  Empty values yield Some("").  (Matches C++ std::getenv.)
//         Names are compared as raw bytes; an empty name would only match an
//         entry starting with '=' (glibc getenv("") returns NULL; POSIX leaves
//         empty names undefined).
//     h_rt_init_env(x0=argc, x1=argv) -> (no result)
//         Explicit startup initialisation for custom `_start`; see above.
//
//   Standard input
//     h_rt_read_line() -> x0=Option<String>
//         Reads fd 0 byte by byte (read(2)) up to '\n'.  The trailing '\n' is
//         consumed and not included; a preceding '\r' (CRLF streams) is kept,
//         like C++ std::getline.  A line of length 0 ("\n") is Some("").
//         At EOF: Some(bytes-so-far) if any bytes were read, None otherwise.
//         Read errors return None (EINTR is retried).  Embedded NUL bytes are
//         preserved.  Growth uses h_rt_realloc.
//
//   Files
//     h_rt_read_file(x0=path String) -> x0=Result<String,String>
//         openat(AT_FDCWD, path, O_RDONLY, 0), read(2) until EOF into a growing
//         buffer, close(2).  On success Ok(content) (empty file -> Ok("")).
//         A read on a directory (EISDIR) is treated as end of file, so
//         read_file(<directory>) returns Ok("") -- matching libstdc++
//         std::ifstream in runtime/h_runtime.hpp.
//         Errors:
//           open failure : Err("cannot open file: " + path)
//           read failure : Err("failed to read file: " + path)
//         (Same texts as runtime/h_runtime.hpp read_file.)
//     h_rt_write_file(x0=path String, x1=content String) -> x0=Result<Unit,String>
//         openat(AT_FDCWD, path, O_WRONLY|O_CREAT|O_TRUNC = 577, 0666 = 438),
//         write(2) all bytes (looping on partial writes / EINTR), close(2).
//         On success Ok(Unit) (tag 0, payload 0).
//         Errors:
//           open failure : Err("cannot open file for writing: " + path)
//           write/close failure : Err("failed to write file: " + path)
//         (Same texts as runtime/h_runtime.hpp write_file.  Creation mode
//          0666 matches std::ofstream/fopen; the process umask applies.  The
//          native backend reports write(2)/close(2) failures immediately,
//          whereas the C++ ofstream is buffered and may miss a small write
//          error that only surfaces at destruction, e.g. small writes to
//          /dev/full.)
//
//   Time
//     h_rt_now_ms() -> x0=Int
//         clock_gettime(CLOCK_REALTIME): sec*1000 + nsec/1000000.
//     h_rt_monotonic_ms() -> x0=Int
//         clock_gettime(CLOCK_MONOTONIC): sec*1000 + nsec/1000000.
//     h_rt_sleep_ms(x0=Int ms) -> x0=0 (Unit)
//         ms <= 0 returns immediately.  Otherwise nanosleep({ms/1000,
//         (ms%1000)*1e6}); EINTR (-4) restarts the sleep.  Returns 0.
//     h_rt_clock() -> x0=Float bits
//         Double-precision CLOCK_MONOTONIC seconds elapsed since the FIRST
//         call to h_rt_clock (the first call captures the epoch lazily in
//         global h_io_clock_start_ns and returns ~0.0).  This matches the
//         C++ runtime's clock_seconds(), whose function-local static
//         steady_clock epoch is initialised on first call.  The stored epoch
//         is not reset, so all later calls measure from that first call.
//
//   Subprocesses
//     h_rt_exec(x0=cmd String, x1=args Array<String>) -> x0=Result<String,String>
//         fork+execvp semantics with the child's stdout captured through a
//         pipe.  argv = [cmd, args[0], args[1], ..., NULL]; envp is the process
//         environment (see above).  If `cmd` contains '/', it is executed
//         directly; otherwise every `PATH` component (default "/bin:/usr/bin"
//         when PATH is unset; an empty component means ".") is tried in order
//         with execve(2), like execvp.  If execve fails with ENOEXEC (e.g. an
//         executable script without a "#!" line), the child retries with
//         ["/bin/sh", candidate, args..., NULL], matching glibc execvp; if
//         nothing can be executed the child exits with status 127.
//         The parent reads the pipe to EOF, closes it, reaps the child with
//         wait4(2) (retrying EINTR), and reports:
//           exited with code 0 : Ok(stdout bytes)
//           exited with code N : Err("command failed with exit code N")
//           killed by signal S : Err("command failed with signal S")
//           pipe2 failure      : Err("pipe: <strerror(errno)>")
//           clone failure      : Err("fork: <strerror(errno)>")
//         (These match runtime/h_runtime.hpp exec_capture, including its
//          strerror(errno) texts.  A wait4 failure other than EINTR leaves
//          status == 0 like the reference, which then reports Ok(output).)
//         Uses: pipe2(59), clone(220, SIGCHLD), dup3(24), close(57), read(63),
//         wait4(260), execve(221), exit_group(94).
//
// Internal helper labels (same ABI; emitted for use by the public entries,
// not intended to be called by codegen):
//     h_rt_io_make_block(x0=tag, x1=payload) -> x0=16-byte Option/Result block
//     h_rt_io_make_err1(x0=msg String) -> x0=Result Err
//     h_rt_io_make_err2(x0=prefix String, x1=arg String) -> x0=Result Err(
//         concat(prefix, arg))
//     h_rt_io_err_num(x0=prefix String, x1=Int) -> x0=Result Err(
//         concat(prefix, i64_to_str(x1)))
//     h_rt_io_to_cstr(x0=String) -> x0=NUL-terminated char* (heap copy)
//     h_rt_io_str_from_buf(x0=src, x1=len) -> x0=H String
//     h_rt_io_get_envp() -> x0=envp (lazy; never NULL: points at a NULL slot
//         when the process has no environment)
//     h_rt_io_env_value_cstr(x0=name C string) -> x0=value C string or 0
//     h_rt_io_build_candidates(x0=cmd C string, x1=cmdLen) -> x0=NULL-terminated
//         char* array of execve candidate paths (PATH search when no '/')
//     h_rt_io_clock_ms(x0=clockid) -> x0=ms
//     h_rt_io_clock_ns(x0=clockid) -> x0=ns (used by h_rt_clock)
//     h_rt_io_errno_str(x0=positive errno) -> x0=H String (glibc strerror
//         text for the errnos pipe2/clone commonly return; unknown errnos
//         become "Unknown error <N>" like glibc strerror)
//
// Globals (data labels) defined by this module:
//     h_io_envp        8-byte cached envp pointer (0 = not yet derived)
//     h_io_empty_envp  8-byte NULL slot used as empty envp
//
// Error message texts emitted by this module (for test/report reference):
//     "cannot open file: " + path
//     "failed to read file: " + path
//     "cannot open file for writing: " + path
//     "failed to write file: " + path
//     "command failed with exit code " + N
//     "command failed with signal " + S
//     "command failed"
//     "pipe: " + strerror(E)
//     "fork: " + strerror(E)
//     "Unknown error " + N          (h_rt_io_errno_str fallback)
//
// Limitations:
//   * EACCES vs ENOENT is not distinguished after all candidates fail: the
//     child always exits 127 (same observable result as the C++ reference).
//   * h_rt_clock() captures its epoch in a plain global without locking; two
//     threads racing on the very first call can observe slightly different
//     zero points (each still monotonic).  Programs are expected to call
//     clock() from the main thread first.
//   * h_rt_write_file reports write(2)/close(2) errors immediately, whereas
//     the C++ ofstream buffers and can ignore a small write error that only
//     surfaces at destruction (e.g. a small write to /dev/full returns Ok in
//     the reference but Err here).  Small successful writes are identical.
//   * PATH components are taken literally (no tilde/quote expansion).
//   * h_rt_env compares raw bytes; names/values are not decoded as UTF-8.
//   * A read error other than EISDIR on a file returns Err("failed to read
//     file: " + path); libstdc++ may report some such errors as a short/empty
//     successful read depending on stream state.
//   * h_rt_io_errno_str covers the common errnos (1, 2, 9, 11, 12, 13, 22,
//     23, 24, 38); other errnos use "Unknown error <N>" (glibc prints the
//     same for unknown values, but a few rare errnos have specific texts).
//   * read_file/write_file use a plain blocking loop; no O_CLOEXEC is set
//     (fds are closed before returning, and between clone and execve the
//     child inherits any other open parent descriptors, as with fork).
//   * Memory allocated by this module comes from the bump allocator and is
//     never freed (matching the rest of the native runtime).
void emitNativeIoRuntime(a64::Asm& a);
