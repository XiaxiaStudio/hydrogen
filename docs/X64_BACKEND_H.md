# x86_64-linux backend for the self-hosted H compiler (`hc`)

Status: **working vertical slice, merged for 1.4.26** (2027-01-01). The self-hosted H compiler
(`selfhost/src/hc.hydro`) now accepts `--target=x86_64-linux` (aliases
`x86_64`, `x86-64`, `x64`) and emits a native, static x86-64 ELF64 executable.
The default target of this compiler build remains `aarch64-linux`, so all
existing self-hosted behaviour and tests are unchanged.

Merged-tree status (task-95 + x64 backend, 1.4.26): `hc_x64` checks **24/24**,
`run_hc_checks` **1861/1861**, CLI **46/46**, H fixpoint
**3,730,393 B `eb1f37fa…`** (see §5).

Files:

| file | role |
| --- | --- |
| `selfhost/src/hc_x64.hydro` (new) | AArch64-instruction-stream → x86-64 translator, Linux syscall bridge, x86-64 ELF builder, runtime-source patches, thread/FFI target gating helper |
| `selfhost/src/a64.hydro` | `Asm.x64_mode` field; `a64_finish` dispatches to `x64_finish` when set |
| `selfhost/src/hc.hydro` | target dispatch, diagnostics for unsupported target features, qemu-backed `run`, chmod fallback, runtime patch hooks, bootstrap-assembler early-reference workaround |
| `tests/selfhost/hc_x64/` | fixtures, goldens and `checks.py` (24 checks) |

Only the reference C++ compiler was used as the behavioural/ABI oracle; no
reference sources were modified.

## 1. Design: post-pass translation of the shared AArch64 stream

`hc.hydro` contains the complete H front end plus a native code generator that
emits AArch64 machine code through the small assembler in `a64.hydro`. That
code generator (type inference, value-semantics cloning, structs/enums/match,
closures, generics, traits, dyn traits, collections, formatting, the H runtime
helpers and the hand-written AArch64 runtime routines in `hc_rt.hydro`) is by
far the largest and most feature-complete part of the compiler.

Rather than duplicating it for x86-64, the x64 backend is a **post-pass
translator**:

1. The existing code generator runs unchanged and fills `Asm.code` with its
   normal AArch64 instruction stream (and `Asm.data` with the literal pool),
   patching branch targets, frame sizes, data references and code addresses
   exactly as for aarch64-linux.
2. When `Asm.x64_mode` is set, `a64_finish` first applies the data-reference
   fixups (as in the AArch64 path) and then calls `x64_finish`.
3. `x64_finish` decodes every AArch64 instruction (the closed instruction set
   emitted by `a64.hydro`), translates it to x86-64 machine code, remaps
   absolute code/data addresses to the x86-64 image layout, appends the
   runtime syscall bridge, and wraps code + data in a static x86-64 ELF64.

Consequences:

* Every language feature already implemented by the H compiler's code
  generator and embedded runtime works on x86-64 without a separate type
  checker or code generator.
* The aarch64-linux path is untouched: `x64_mode == 0` skips all new code.
* New AArch64 primitives added to `a64.hydro` later must be added to the
  decoder/emitter in `hc_x64.hydro` (unknown instructions translate to `ud2`,
  see §7). This is the main maintenance contract.

### 1.1 Execution model

The translator emulates the AArch64 register machine, with the register file in
a fixed read/write context page in the data segment:

| context address | contents |
| --- | --- |
| `0x2000000 + 8*r` | virtual `x0..x31` (`x31` = SP) |
| `0x2000100 + 8*d` | virtual `d0..d31` (FP registers, IEEE-754 bits) |
| `0x2000200` / `0x2000208` | comparison operands `FLAG_A` / `FLAG_B` |
| `0x2000210` | emulated `TPIDR_EL0` |
| `0x2000218` / `0x2000220` | exclusive-monitor address / value |

* **Virtual stack**: virtual SP (`x31`) is initialised from the real initial
  process stack pointer at entry, so the generated `_start` still captures
  `argc/argv/envp` in `x21`, and all AArch64 stack frames, outgoing argument
  slots, and GC stack scanning (`[sp, x21]`) behave exactly as on AArch64.
* **Hardware stack**: x86 `call`/`ret` return addresses live on a dedicated
  4 MiB anonymous BSS call stack that is the tail of the RW data segment
  (`p_memsz > p_filesz`; its top is computed once the literal-pool length is
  known). Generated code only touches the real RSP via call/ret; all AArch64
  stack pushes/pops (`stp/ldp`, `str/ldr [sp]`, `sub/add sp`) are translated as
  memory operations on the virtual SP.
* **Calling convention**: unchanged at the emulated level — user functions and
  runtime helpers still use `x0..x7` arguments, stack slots for 8+,
  `x19..x28` as GC state, `x29` frame pointer, `x30` saved link register
  (return itself is the x86 hardware `ret`), function results in `x0`, and
  indirect calls through `blr`.
* **Flags**: every integer `cmp`/`cmp_imm` stores its operands in
  `FLAG_A/FLAG_B`; `fcmp` stores a transformed integer pair. All condition
  codes are then evaluated with `cmp` + x86 `jcc`/`cmovcc`/`setcc` at the use
  site (`bcond` → direct `jcc` after `cmp`, `csel` → `cmovcc`, `cset` →
  `setcc`). This supports all AArch64 condition codes, including the
  floating-point ones.

### 1.2 AArch64 → x86-64 instruction coverage

Decoded and translated (`XK_*` in `hc_x64.hydro`):

* moves/constants: `movz`, `movk`, 4-instruction `movz+3×movk` absolute
  address materialisations (merged into one `movabs` and remapped), `mov_reg`
  (orr with xzr), `mvn`, `neg`, `sxtw`, `uxtw`;
* integer ALU: `add/sub` (reg, imm12, extended-SP), `mul`, `msub`, `sdiv`,
  `udiv` (AArch64 divide-by-zero → 0 and `INT64_MIN / -1` wrap implemented),
  `and/orr/eor`, `lslv/lsrv/asrv`, `lsr/lsl #imm`, `clz`, `csel`, `cset`;
* memory: `ldr/str/ldurb/stur` (incl. SP base and xzr constraints),
  `ldrb/strb`, `stp_pre`/`ldp_post`, 16-byte push/pop (`str_pre_sp`,
  `ldr_post_sp`); handle user/address spaces through the virtual registers;
* control flow: `b`, `bl`, `blr`, `ret`, `cbz`, `cbnz`, `b.cond`, fixed
  `svc`, `nop`;
* floating point (SSE2 + SSE4.1 `roundsd`): `fmov` (d↔x), `fadd/fsub/fmul/
  fdiv`, `fmsub`, `fneg/fabs`, `fsqrt`, `fcmp`, `scvtf`, `fcvtzs`,
  `frintm/frintp/frintz`, `frinta` (ties-away implemented with trunc(x±0.5)
  plus corrections and a large-magnitude guard);
* atomics: `ldaxr/stlxr` (exclusive monitor emulated with `lock cmpxchg`),
  `ldar/stlr`, `clrex`, `yield`, `dmb ish/ishld/ishst` (`mfence`), `mrs/msr
  tpidr_el0`.

Floating-point details:

* Invalid operations produce the AArch64 default NaN `0x7FF8000000000000`
  (x86 would produce the negative QNaN indefinite `0xFFF8000000000000`);
  NaN operands are propagated unchanged. This makes `0.0/0.0`, `sqrt(-1)` and
  parsed `nan` render as `nan` like the reference.
* `fcmp` maps `ucomisd` results to the integer pair `(0,1)` for ordered less,
  `(0,0)` for equal, `(1,0)` for greater and `(INT64_MIN,1)` for unordered,
  producing the exact AArch64 NZCV semantics (so `EQ/NE/MI/LS/GT/GE/VS` in the
  generator's float comparisons all match).
* `fmsub` is translated as `mul` + `sub` (non-fused); results can differ from
  AArch64 in the last bit. `fcvtzs` uses `cvttsd2si` (NaN/out-of-range →
  `INT64_MIN`) rather than AArch64 saturation; the generator's checked
  `Float → Int` path validates finiteness/range before the conversion, so
  ordinary programs match, but direct helper uses may differ.

### 1.3 Address remapping

The AArch64 stream materialises absolute addresses (code pointers for
function values/closures/vtables and data pointers) as `movz+movk` sequences.
After data-ref patching, the translator reconstructs the 64-bit value and:

* if it points into the AArch64 code image (`0x400078 + code_offset`), it is
  rewritten to `X64_CODE_BASE + xmap[code_offset/4]` (the translated offset of
  that code position);
* if it points into the AArch64 data pool, it is rewritten to
  `X64_DATA_BASE + data_offset`.

`dyn Trait` vtables embed absolute code addresses in the data pool. Because
the H runtime emits them as raw 64-bit words in `data`, `x64_remap_data` scans
8-byte aligned qwords of the literal pool and rewrites values that fall in the
AArch64 code range. This is a deliberate heuristic (the H runtime does not
expose a relocation list); it is exact for the current vtable layout and has
negligible false-positive risk for ordinary string/descriptor data. A future
cleanup can add an explicit relocation table to `Asm`.

### 1.4 Runtime syscall bridge

A small bridge function is emitted ahead of the translated code; every `svc`
becomes an x86 `call` to it. The bridge:

1. reads the AArch64 syscall number from virtual `x8`;
2. maps it through a table of used AArch64 Linux syscalls to x86-64 numbers
   (`read 63→0`, `write 64→1`, `close 57→3`, `mmap 222→9`, `munmap 215→11`,
   `openat 56→257`, `newfstatat 79→262`, `getdents64 61→217`, `futex 98→202`,
   `clone 220→56` (used as `fork` by `exec`), `execve 221→59`, `wait4 260→61`,
   `pipe2 59→293`, `dup3 24→292`, `ppoll 73→271`, `clock_gettime 113→228`,
   `nanosleep 101→35`, `rt_sigaction 134→13`, `kill 129→62`, `getcwd 17→79`,
   socket calls, `getpid 172→39`, `uname 160→63`, ...); unknown numbers return
   `-ENOSYS`;
3. loads virtual `x0..x5` into the x86-64 syscall registers
   (`rdi,rsi,rdx,r10,r8,r9`) and executes `syscall`;
4. converts `newfstatat`'s x86 `struct stat` `st_mode` (`[buf+24]`) to the
   AArch64 layout (`[buf+16]`) — the only structure offset the H runtime reads
   with an architecture-specific layout;
5. stores the result in virtual `x0` and returns.

Because the bridge is a normal x86 function, syscall clobbers do not affect
the virtual register file. Since x86-64 has no syscall-number or arg-order
compatibility with AArch64, all runtime I/O builtins (`args`, `env`,
`read_file`, `write_file`, `exec`, `read_line`, `stdin`, `time`, `cwd`,
`read_dir`, `is_file`, `chmod`, process ids, TCP, host helpers) work through
the same H runtime source, with `fork` (clone with `SIGCHLD` and null stack)
used by `exec`.

### 1.5 ELF64 image layout

Two `PT_LOAD` program headers, `ET_EXEC`, `EM_X86_64`, no interpreter, segments
in ascending virtual-address order (the layout the reference x86-64 backend
uses, and the one WSL1/native loaders accept):

| segment | vaddr | file offset | flags | contents |
| --- | --- | --- | --- | --- |
| 0 | `0x400000` | `0` | R\|X | ELF header + phdrs (file `0`) and translated code (from file `0x1000`, mapped at `0x401000`) |
| 1 | `0x2000000` | page-aligned after code | R\|W | one zero context page (`0x2000000`) + literal data pool (`0x2001000`) + 4 MiB anonymous BSS call-stack tail (`p_memsz > p_filesz`) |

The code region can grow to ~28 MiB before it would meet the data segment.
Entry point is `0x401000` = start of the prelude:

```
init:  mov [0x20000f8], rsp         ; virtual x31 = initial process SP
       mov rsp, stack_top           ; top of the BSS call stack (data pool length + 4 MiB)
       jmp  translated_code
bridge: ...                         ; syscall bridge (X64_INIT_LEN = 23 bytes after init)
translated_code: ...                ; generated _start, runtime, user functions
```

No external assembler, linker, libc, or libm is used to produce the image.

## 2. Runtime-source adjustments for reference x86-64 semantics

The embedded H runtime source (`HC_RUNTIME_SRC` / extension sources) is the
same text used for aarch64-linux. Two target-specific rewrites are applied at
compile time when targeting x86_64-linux:

* `return sign + "nan"` → `return "nan"`: the reference x86-64 formatter never
  prints `-nan`; AArch64 does.
* host runtime `return "aarch64-linux"` → `return "x86_64-linux"` so
  `host_target()` reports the compiled target.

## 3. Target dispatch, diagnostics and CLI

* `--target=x86_64-linux`/`x86_64`/`x86-64`/`x64` select the x64 backend.
  `auto`/`host` and all aarch64 spellings keep the default aarch64-linux path
  (this compiler build is itself aarch64; host-auto detection is unchanged).
* `check --target=x86_64-linux` is target-independent: it validates with the
  aarch64 backend and prints `ok: <file>`, so programs using threads or FFI can
  still be checked.
* `build` emits the x86-64 ELF; the CHMOD fallback tries `chmod`,
  `/bin/chmod`, `/usr/bin/chmod` so outputs stay executable even with
  `PATH=/nonexistent` (test harnesses compile with a minimal PATH).
* `run --target=x86_64-linux` executes through `$HYDROGEN_QEMU` (e.g.
  `/tmp/qemu-user/usr/bin/qemu-x86_64`) and forwards program arguments and the
  program exit code; without `HYDROGEN_QEMU` it fails cleanly with exit 1 and
  an explanatory message.
* **Threads/channels are rejected** at compile time with
  `hydrogen: error: target 'x86_64-linux' does not support threads/channels yet
  (spawn, Channel, JoinHandle)` (scan skips comments/strings, checks the
  `spawn`/`channel`/`Channel`/`JoinHandle` tokens). Single-threaded
  `Atomic*`, `Mutex`, `RwLock`, futex and time builtins are allowed and work;
  they are not rejected by this scan.
* **`extern "C"` FFI is rejected** at compile time (H0600 diagnostic on the
  function) because the dynamic-ELF/FFI path is AArch64-specific in `hc.hydro`.
  `--include`/`--link` flags are accepted but unused for static programs.

## 4. What works (verified)

* All H language features implemented by `hc.hydro`'s code generator:
  integers/floats/bools/strings/Unit, control flow, functions/recursion,
  arrays, structs/enums/match, Option/Result/`?`, closures/function values,
  generics, inherent impl methods, static traits, **dyn Trait** (vtables),
  `Set<T>`, `Map<K,V>`, `Iterator<T>` and adapters, formatting/`format`,
  `assert`, `panic`, `read_line`, `args`, files, `env`, `exec`, `read_dir`,
  time, TCP sockets, JSON, custom layout descriptors, system hooks
  (`#[panic_handler]`/`#[global_allocator]`) — the runtime helpers are compiled
  through the same translator.
* Garbage collection: the allocator, mark/sweep collector, mark stack and
  write barriers are translated like any other AArch64 runtime routines; the
  conservative GC scans the virtual stack frames exactly as on AArch64.
* Single-threaded atomics/synchronization: `Atomic*` (via `ldaxr/stlxr`
  emulation), `Mutex`/`RwLock`/`Condvar`/`Once` futex paths.
* `run --target=x86_64-linux` via `HYDROGEN_QEMU` with argument forwarding.
* aarch64-linux default output is unchanged.

## 5. Verification performed

Build the H compiler with the reference compiler from the same tree:

```
./build/hydrogen build selfhost/src/hc.hydro -o /tmp/x64dev/hc
```

(The backend was originally developed in an isolated worktree against the
1.4.25 reference compiler; it was rebased onto task-95 and re-verified on the
merged 1.4.26 tree as listed below.) The original worktree runs and the
merged-tree runs agree on the results in the table.

Compile and run a program:

```
/tmp/x64dev/hc build --target=x86_64-linux hello.hydro -o hello.x64
/tmp/qemu-user/usr/bin/qemu-x86_64 ./hello.x64
```

Test results (merged 1.4.26 tree, compiler built as above with the H 512 MiB seed):

| test | result |
| --- | --- |
| `tests/selfhost/run_cli_checks.py --reference ./build/hydrogen --candidate <seed>` | **46/46 passed** (CLI differential, including `check_and_build_targets` x86_64 build) |
| `tests/selfhost/run_hc_checks.py --compiler ./build/hydrogen` (rebuilds `selfhost/src/hc.hydro` and runs the aarch64 fixtures) | **1861/1861 passed** (default aarch64-linux behaviour preserved) |
| `tests/selfhost/hc_x64/checks.py --compiler <seed>` | **24/24 passed** (13 positive fixtures + 2 clean-rejection fixtures + CLI/target/run checks; ELF shape validated) |
| `tests/x64/` root-fixture survey (233 fixtures, ad-hoc runner that passes `.args`/`.in`/`.env` and compares `.out`/`.exit`/`.err`) | **174 pass, 47 skipped (rejected: 36 thread/channel, 6 `extern "C"` FFI, 5 pre-existing frontend gaps), 12 fail** — see §6 |

Merged-tree integration validation (2027-01-01): the H 512 MiB seed
self-compiles `hc.hydro` to a byte-identical fixpoint (boot1==boot2==boot3
3,730,393 B `eb1f37fa393d5bc4a68db8641bf78f4a7920e086c6e51204c97fc7acae8253bf`),
and `run_hc_frontend_checks.py --hc <seed> --with-stage1` passes with
check_dump 2,062,891 B `ac23afc5…` (official 379 + full corpus 1516 on both
stages).

Manual probes also verified `args`/`env`/files/`exec`, stdin/`read_line`,
JSON (non-float-precision paths), `dyn Trait`, Set/Map/Iterator, atomics/Mutex,
`host_target()` (`x86_64-linux`), qemu-backed `run` with argument forwarding,
and `check --target=x86_64-linux` on thread/FFI sources.

**Native x86-64 validation**: binaries built by the final layout were run
natively in WSL1 (Ubuntu 22.04 x86_64 on the `winsrv` host): `arrays`,
`traits_dyn`, `closures_generics`, `collections`, `float_nan`, `json_types`
(exit 0) and `panic_oob` (exit 101), with `traits_dyn`, `collections` and
`json_types` stdout byte-identical to the goldens. The ELF uses the same
ascending two-`PT_LOAD` shape as the reference x86-64 backend (code at
`0x400000`, data at `0x2000000`) because WSL1's native loader rejects the
earlier high/descending-segment image even though qemu and Linux accept it.

## 6. Known gaps / remaining work for full x86_64-linux parity

1. **Threads/channels/test-mode** — not implemented. The AArch64 thread runtime
   uses AArch64 `clone` argument order/child-stack conventions and TLS
   (`TPIDR_EL0`); supporting `spawn`/`Channel`/`JoinHandle` requires an
   x86-64-specific thread runtime (clone flags/stack setup, futex wake/wait,
   thread-local storage, child entry/exit) instead of translating the AArch64
   machine code. `hc test --target=x86_64-linux` (`--test-mode`) currently
   generates `spawn` per test and is therefore rejected with the same
   diagnostic. Single-thread atomics/sync primitives work.
2. **`extern "C"` FFI / dynamic ELF** — rejected. Needs an x86-64 dynamic ELF
   builder (PLT/GOT, DT_NEEDED/RUNPATH, x86-64 C ABI argument/return lowering)
   mirroring `src/x64.cpp`; the current `hc_finish_elf_dynamic` is AArch64-only.
3. **Reference x86-64 runtime semantics vs shared H runtime** — the embedded H
   runtime implements the aarch64 reference semantics. Known divergences from
   the reference x86-64 backend:
   * shortest round-trip Float formatting (`str(float)`, JSON float output)
     and full decimal→binary parsing including subnormals: hc uses the
     aarch64 runtime's `%.15g`-style formatter and its decimal parser, so
     values such as `1.0/3.0` print 15 significant digits instead of 16-17 and
     subnormal JSON numbers are rejected. Porting `src/x64_runtime.cpp`'s
     shortest-round-trip algorithm into the H runtime for the x64 target is
     needed for `tests/x64/json_shortest_float` and `json_parse_errors` (and
     generally for Float text parity).
   * `str(float)` of NaN now matches the x64 reference (always `nan`), but
     other target-specific formatting edge cases may exist.
   * pre-existing `hc.hydro` (not caused by x64) gaps observable in fixtures:
     range loops whose end is `INT64_MAX` wrap instead of terminating
     (`tests/x64/control.hydro`), very deep recursive array-argument loops hit
     OOM (`recursive_array_args.hydro`), `exec()` lacks the `/bin/sh` ENOEXEC
     fallback (`runtime_io_edges.hydro`), TCP hostname resolution lacks trailing
     dot and IPv4-mapped IPv6 handling (`tcp_errors.hydro`), and some TCP/DNS
     fixtures need mock DNS servers. These reproduce identically with the
     aarch64 output of the same H compiler.
4. **`tests/x64` residual failures (12)** — all fall into the categories above
   or pre-existing `hc.hydro` gaps, and reproduce with hc's aarch64 output:
   `json_parse_errors`, `json_shortest_float` (item 3, Float
   formatting/parsing semantics); `control` (range loop ending at `INT64_MAX`
   wraps); `recursive_array_args` (deep recursion OOM); `runtime_io_edges`
   (`exec` ENOEXEC `/bin/sh` fallback missing); `tcp_dns_*` (6 fixtures; need
   the mock DNS server/test env, not run in the survey) and `tcp_errors`
   (hostname resolution lacking trailing-dot and IPv4-mapped IPv6 forms).
   The survey's skip set is 36 thread/channel fixtures, 6 FFI fixtures and 5
   fixtures using frontend features `hc` does not parse yet
   (`assoc_types_edges`, `float_math`, `map_generics`, `systems_ptr_repr_edges`,
   `unit`).
5. **Debug info (`-g`)**: accepted/ignored; x86-64 debug sections are not
   emitted (same for the reference x86-64 backend).
6. **Unsupported AArch64 primitives** added later translate to `ud2`. There is
   no x86-64-specific codegen path for handwritten AArch64-only snippets (the
   current set is covered).
7. **`fmsub` fusion / `fcvtzs` saturation**: see §1.2. These are minor
   floating-point rounding/saturation differences in cases not normally
   observable through H expressions.
8. **`auto` target on an x86-64 host**: this H compiler build defaults
   `auto`/`host` to aarch64-linux regardless of host (the task requirement for
   this vertical slice). Native x86-64 self-hosting/host detection is future
   work.
9. **Data-pool code-address remapping heuristic** (§1.3): relies on scanning
   aligned qwords; an explicit relocation list would be more robust if future
   data structures embed code pointers in other layouts.

## 7. Maintenance / merge notes

* `hc.hydro` imports `hc_x64.hydro` immediately after `a64.hydro`. The new file
  relies on the flat-program visibility of `Asm`/`A64_BYTE_CHARS` and does not
  import `a64.hydro` itself (avoiding an import cycle).
* Hooks in `hc.hydro` are deliberately small:
  * `Asm { ..., x64_mode: 0 }` initializer and `import "hc_x64.hydro"`;
  * target parse/dispatch (`target_x64`), thread/FFI diagnostics, `run` qemu
    path, chmod fallbacks;
  * runtime-source patches for base and host extension sources.
* **Bootstrap assembler range workaround**: the reference C++ compiler
  (stage0) encodes conditional branches with a ±1 MiB range. Functions that
  index `Array<Bool>` branch to the shared `h_rt_panic_oob` stub; growing the
  compiler can push them out of range ("native assembler: conditional branch
  out of range"). The never-taken block at the top of `main` therefore
  references every function that indexes a `Bool` array, placing them right
  after `main`. Current list: `hc_cli_fmt_format`, `hc_fmt_compute_layout`,
  `hc_emit_call`, `hc_instantiate_gstruct`, `hc_emit_field_assign`,
  `hc_cli_ver_cmp`, `hc_build`, plus the pre-existing accessor references
  (`hc_c_*`, `hc_peek_expr_type`, ...). **When merging new compiler code,
  re-run the stage0 build and add an early reference if a new Bool-array
  function is introduced or the error reappears.**
* To extend instruction coverage, add an `XK_*` kind, a decode clause and an
  emitter clause in `hc_x64.hydro`. The decoder covers the exact encodings
  emitted by `a64.hydro`; raw `a64_emit` usage exists only in the AArch64 FFI
  stub path (rejected for x64).
* Run `tests/selfhost/hc_x64/checks.py` and the two existing suites listed in
  §5 after changes; both existing suites are unchanged by the x64 additions.
