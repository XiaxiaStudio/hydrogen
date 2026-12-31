#!/usr/bin/env python3
"""End-to-end checks for the 2.0 M2 early vertical slice H native compiler (hc).

Builds selfhost/src/hc.hydro with the C++ hydrogen (stage0), then for every
fixture under tests/selfhost/hc/*.hydro plus the real examples/fib.hydro and
examples/fizzbuzz.hydro. Multi-file fixtures are rooted at a top-level
*.hydro fixture and import helper files from subdirectories (for example
import_lib/...) or from top-level `_*.hydro` helper files; helpers are skipped
during fixture auto-discovery but are still standalone (main-less) valid
check-corpus inputs:

  * builds the source with the reference compiler and runs it, checking the
    result against the case's .exit / .out / .err goldens (for the examples the
    goldens are tests/selfhost/hc/examples_fib.* and examples_fizzbuzz.*).
    Optional fixture sidecars feed the process environment, CLI and stdin:
    <fixture>.args holds one CLI argument per line (passing no args when
    absent), <fixture>.env holds KEY=VALUE lines merged over the inherited
    environment (passing the inherited environment when absent), and
    <fixture>.in supplies raw stdin bytes (empty stdin when absent), and
    <fixture>.flags supplies compile flags (for example FFI --include options)
    passed to both compilers. A
    <fixture>.stress sidecar containing an integer N additionally runs the
    hc-produced binary N times and requires every run to match the reference
    rc/stdout/stderr (used for concurrency/futex race regressions; each stress
    run has a short deadlock timeout). Both the reference and hc binaries
    receive the same args/env/stdin;
  * builds the source with the H compiler (hc_h) and validates that the output
    is a static aarch64-linux ELF64 executable (ET_EXEC, one PT_LOAD, no
    interpreter) with the executable bit set;
  * runs the hc-produced binary and compares exit code, stdout and stderr with
    the reference run;
  * fixtures also cover built-in Set<T>/Map<K,V>/Iterator<T> (including
    IterPair/Indexed, lazy/snapshot adapter semantics, generic wrappers and
    Map key-not-found runtime panics), with matching negative diagnostics for
    collection type restrictions, method arity/mutability, Set::new/Map::new,
    callback inference and formatting/equality rules.
  * fixtures cover general top-level constants: the existing scalar inline
    fast path plus lazy runtime initialization on first use (side effects once,
    dependency order, forward references, control-flow/block initializers),
    Float/PI arithmetic, Array/Map/Set/Box/struct/enum/Option/Result values,
    function values, closures and function-valued constants, unannotated
    inference, generic constructors/functions, Channel/JoinHandle constants and
    GC stress across lazy constant cells. Negative diagnostics cover Never
    initializers/annotations, return/try misuse in constants, cycles, typed
    mismatches and builtin PI redefinition.
  * fixtures cover array patterns (exact lengths, rest `..` in every position
    with snapshot bindings, nested array/struct/enum patterns, guards,
    or-patterns/ranges, generic element types, if-let/while-let sugar and
    exhaustive Bool/length coverage); Never-returning functions and Never
    callback results; if-let else-if chains; left-to-right format argument
    evaluation with deferred formatting/snapshot visibility; and the
    filled_array 2^28 capacity OOM panic. Negative diagnostics cover
    non-exhaustive/open array matches, unreachable catch-all arms, multiple
    rest patterns, non-array/element-type mismatches and duplicate bindings.
  * fixtures cover static traits: trait declarations and impls for structs,
    enums, primitives, String/Bool and built-in Box<T>; default methods and
    overrides; generic bounds on functions, methods and impls; `Self`;
    associated types, generic impl associated bindings, projections (local,
    qualified, nested, in fields/aliases/signatures) with associated bounds;
    negative diagnostics for missing/extra methods, signature mismatches,
    bound violations, ambiguous methods/associated types, duplicate impls,
    unknown traits, and recursive associated types.
  * fixtures cover `dyn Trait` trait objects: expected-type-driven coercion
    in lets/vars/assignments/arguments/returns/fields/enum payloads/arrays/
    Options/Results/Maps/Boxes/closures/function values/raw pointers; vtable
    dispatch with defaults, overrides and generic bounds/impls; methods taking
    or returning dyn values (including >8 arguments and Float payloads);
    recursive and nested dyn values; deep-clone/value semantics; dynamic
    equality (different concrete types false, structural comparison for
    comparable payloads, controlled panic/exit 101 for same-type non-comparable
    payloads); formatting (including `<unprintable>` payloads); Map/Set/Array
    operations and GC stress. Negative diagnostics cover object safety
    (associated types, generic methods, Self parameters/returns), unknown/
    non-trait targets, trait-as-type, missing impl/cross-trait coercion,
    inherent/other-trait/static calls, ordering, Map keys, dyn impl targets and
    receiver mutation. Supertraits, generic trait declarations, associated type
    defaults, and `const dyn Trait` remain deferred (the shared parser rejects
    the first three; hc general constants otherwise support non-atomic types).
  * fixtures cover H concurrency part 1: `spawn`/`JoinHandle` (named function
    values, closures and captures, nested spawn/join, join twice, handles in
    Array/Option/Map/Box/struct, worker panic propagation incl. dynamic panic
    messages, unjoined workers and main-panic exit); `Channel<T>` (unbounded
    and bounded constructors with runtime capacity validation, send/try_send/
    recv/try_recv/close/is_closed/is_empty/len, FIFO and blocking behavior,
    multi-producer/consumer stress, close wakeups for blocked senders and
    receivers, shared-handle value semantics and deep-cloned elements,
    Channel<Unit>/Channel<fn>/Channel<dyn Trait>/Channel<Channel<T>>/
    Channel<JoinHandle>, generic functions over Channel<T>, worker
    args/env/printing/file I/O, and GC/allocator stress with workers alive and
    after join). Negative diagnostics cover channel context inference, send/
    recv arity and payload types, unknown Channel/JoinHandle methods,
    spawn argument/arity/return type, formatting, equality, Set/Map-key
    restrictions, generic type arguments, recursive Channel types, sleep_ms
    argument types and channel().send() without type context. `const Channel`/
    `const JoinHandle` are covered by the general constant fixtures; lock
    poisoning remains deferred.
  * `sync_contention.hydro` is a repeated-run high-contention regression for
    the Mutex/RwLock/Condvar/Once futex protocols (the `.stress` sidecar runs
    the hc binary 20 times after the normal golden comparison).
  * fixtures cover H concurrency part 2: `AtomicBool`/`AtomicU8`/`AtomicU16`/
    `AtomicU32`/`AtomicU64`/`AtomicUsize` (new/load/store/swap/
    compare_exchange(-weak)/fetch_add/sub/and/or/xor with width truncation,
    zero-extension and wrapping incl. AtomicBool CAS/swap, shared handle
    semantics in structs/generic structs/generic functions/Array/Map/Box/
    Option/closure/dyn and recursive `Mutex<Option<Node>>` types, sequential
    consistency and acquire/release handshakes, spinlock and CAS-loop thread
    stress); `Ordering` values/constants (including `const O: Ordering`, struct
    fields and dynamic ordering arguments), `fence`/`compiler_fence` with all
    five orderings and dynamic expressions, and runtime validation of invalid
    dynamic load/failure/strength orderings; `Mutex<T>`/`MutexGuard<T>`
    (new/with/lock/try_lock/get/set/unlock, RAII-scope unlock, guard copies and
    aliases, Unit/Float/String/Option/Array/Box/struct/generic/dyn payloads,
    multi-thread counters); `RwLock<T>`/read/write guards (concurrent readers,
    writer exclusion, try_read/try_write, illegal self-deadlock/unlock panics);
    `Condvar` (wait/notify_one/notify_all predicate loops and close wakeups);
    `Once` (concurrent call_once, is_done, repeated initialization suppression);
    worker/main panic exit/stderr goldens for mutex/rwlock deadlocks and unlock
    misuse; GC stress with atomic/sync cells and workers alive/after join;
    `now_ms`/`monotonic_ms`/`clock`/`sleep_ms` time checks. Negative
    diagnostics cover invalid direct orderings, AtomicBool fetch rejection,
    unknown methods, const atomic-containing types (annotated and inferred),
    argument type mismatches, atomic/sync formatting/equality/Set/Map-key
    restrictions, static constructor/method misuse, bare constructor values,
    Ordering constants/methods/formatting/equality, fence argument type,
    sync constructor arity, Mutex/RwLock/guard/Condvar/Once misuse and
    immutable guard set. Lock poisoning, timed Condvar waits and
    `AtomicI*`/`AtomicPtr` remain out of scope.
  * fixtures cover the system/runtime surface: `#[repr(C)]`,
    `#[repr(packed)]`, `#[repr(align(N))]`, `size_of`/`align_of`/`offset_of`
    layout queries and real struct memory layout; `#[panic_handler]` routing
    for explicit panic, assert, array bounds and OOM with custom exit codes;
    `trait Allocator`/`#[global_allocator]` hook accounting, dealloc on array
    growth, OOM handling and multi-thread allocation (with a repeated-run
    stress sidecar); and Json builtins (`json_parse`, `json_stringify`,
    `json_stringify_pretty`, constructors), methods (`get`, `at`, `as_*`,
    `is_*`, `len`, `to_string`, `to_pretty`), equality, formatting and parser
    diagnostics. Negative diagnostics cover handler signature/return/duplicate/
    placement, allocator reserved/missing/unknown method and signature checks,
    factory return/genericity, layout query misuse and Json argument/method/
    type-argument errors.
  * fixtures cover FFI: extern "C"/"aapcs64" declarations, #[link_name]
    mapping, compile-time --include flags passed to both compilers, dynamic
    ELF64 output (PT_INTERP/PT_DYNAMIC, libc/libm DT_NEEDED, eager PLT/GOT
    relocations), String/Int/Float C ABI adaptation and the built-in libc/libm
    return-width table. TCP fixtures cover tcp_listen/tcp_connect/tcp_accept/
    tcp_read/tcp_write/tcp_close (IPv4/IPv6 literals, localhost fallback,
    loopback listener, repeated-connect stress sidecar) and the stdlib_httpc
    import/protocol golden. Negative diagnostics cover extern ABI/header/
    link_name/body/genericity/parameter-return-type errors and TCP arity/types.
  * fixtures cover the host OS primitives (read_dir byte-sorted listing,
    is_file/is_dir, create_dir_all/create_dir/remove_dir_all/remove_file,
    chmod, cwd, canonical_path, self_exe_path, host_target, read_stdin,
    run_inherit and capture_process including timeout kill/124, signal status,
    large/binary stdin/stdout/stderr, PATH lookup and ProcessOutput fields);
    negative diagnostics cover host builtin arity/type checks.
  * compiles each `negative/*.hydro` fixture with both compilers and checks
    that both reject it, optionally requiring the diagnostic substring in the
    adjacent `.needle` file (used for self/immutability, alias,
    closure/function-type, Box, formatting, assert, generic, constant, Never
    and array-pattern diagnostics).
    `negative/*.hydro.txt` sources (parser-level rejections such as where/const
    generics and generic type aliases, plus diagnostics that the M1 H frontend
    corpus driver does not model identically) are copied to a `.hydro` path in
    the work directory for compilation so they never enter repo-wide formatter
    or `.hydro` corpus scans.

This slice of hc targets aarch64-linux only. On other hosts the script prints
SKIP and exits 0.

Usage:
  python3 tests/selfhost/run_hc_checks.py
  python3 tests/selfhost/run_hc_checks.py --filter fib --keep-work
  python3 tests/selfhost/run_hc_checks.py --compiler ./build/hydrogen
"""
from __future__ import annotations

import argparse
import os
import pathlib
import platform
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
SRC = ROOT / "selfhost" / "src" / "hc.hydro"
FIXTURE_DIR = ROOT / "tests" / "selfhost" / "hc"
# Real repository examples compiled and compared in addition to the fixtures.
# Goldens live in tests/selfhost/hc/examples_<name>.out/.exit (captured from
# the C++ reference run of the frozen example).
EXAMPLES = [
    ("examples_fib", ROOT / "examples" / "fib.hydro"),
    ("examples_fizzbuzz", ROOT / "examples" / "fizzbuzz.hydro"),
]


def parse_elf(data: bytes) -> dict:
    if len(data) < 64 or data[:4] != b"\x7fELF":
        raise ValueError("missing ELF magic")
    fields = struct.unpack_from("<16sHHIQQQIHHHHHH", data, 0)
    (_, e_type, e_machine, e_version, e_entry, e_phoff, e_shoff, e_flags,
     e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx) = fields
    out = {
        "class": data[4], "data": data[5], "type": e_type, "machine": e_machine,
        "entry": e_entry, "phoff": e_phoff, "phnum": e_phnum,
        "phentsize": e_phentsize, "shnum": e_shnum, "ehsize": e_ehsize,
    }
    phdrs = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        if off + 56 > len(data):
            raise ValueError("truncated program header")
        p_type, p_flags, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align = struct.unpack_from(
            "<IIQQQQQQ", data, off)
        phdrs.append({
            "type": p_type, "flags": p_flags, "offset": p_offset, "vaddr": p_vaddr,
            "filesz": p_filesz, "memsz": p_memsz, "align": p_align,
        })
    out["phdrs"] = phdrs
    return out


def valid_hc_elf(path: pathlib.Path) -> tuple[bool, str]:
    try:
        data = path.read_bytes()
        info = parse_elf(data)
    except Exception as exc:  # noqa: BLE001
        return False, str(exc)
    if info["class"] != 2 or info["data"] != 1:
        return False, "expected ELF64 little-endian"
    if info["type"] != 2 or info["machine"] != 183:
        return False, f"expected ET_EXEC/EM_AARCH64, got {info['type']}/{info['machine']}"
    if info["ehsize"] != 64 or info["phoff"] != 64 or info["phentsize"] != 56:
        return False, f"unexpected header geometry: {info}"
    if info["phnum"] != 1:
        return False, f"expected exactly one program header, got {info['phnum']}"
    p = info["phdrs"][0]
    if p["type"] != 1 or p["offset"] != 0 or p["vaddr"] != 0x400000:
        return False, f"unexpected load segment: {p}"
    if p["filesz"] != len(data) or p["memsz"] != len(data):
        return False, f"bad segment sizes: {p} (len={len(data)})"
    if not (p["flags"] & 1) or p["flags"] != 5:
        return False, f"expected R|X load flags (5), got {p['flags']}"
    if p["align"] != 0x1000:
        return False, f"unexpected alignment: {p['align']}"
    if not (p["vaddr"] <= info["entry"] < p["vaddr"] + p["filesz"]):
        return False, f"entry {info['entry']:#x} outside load segment"
    if not (os.stat(path).st_mode & 0o111):
        return False, "output is not marked executable"
    return True, ""

def valid_hc_dynamic_elf(path: pathlib.Path) -> tuple[bool, str]:
    """Validate an FFI dynamic executable produced by hc."""
    try:
        data = path.read_bytes()
        info = parse_elf(data)
    except Exception as exc:  # noqa: BLE001
        return False, str(exc)
    if info["class"] != 2 or info["data"] != 1:
        return False, "expected ELF64 little-endian"
    if info["type"] != 2 or info["machine"] != 183:
        return False, f"expected ET_EXEC/EM_AARCH64, got {info['type']}/{info['machine']}"
    if info["ehsize"] != 64 or info["phoff"] != 64 or info["phentsize"] != 56:
        return False, f"unexpected header geometry: {info}"
    phdrs = info["phdrs"]
    types = [p["type"] for p in phdrs]
    for need, label in ((3, "PT_INTERP"), (2, "PT_DYNAMIC"), (6, "PT_PHDR")):
        if need not in types:
            return False, f"missing {label}"
    loads = [p for p in phdrs if p["type"] == 1]
    rx = [p for p in loads if p["flags"] == 5]
    rw = [p for p in loads if p["flags"] == 6]
    if len(rx) != 1 or len(rw) != 1:
        return False, f"expected one R|X and one R|W PT_LOAD, got {loads}"
    if rx[0]["offset"] != 0 or rx[0]["vaddr"] != 0x400000 or rx[0]["align"] != 0x10000:
        return False, f"unexpected RX segment: {rx[0]}"
    if rw[0]["offset"] % 0x10000 or rw[0]["vaddr"] != 0x400000 + rw[0]["offset"]:
        return False, f"unexpected RW segment: {rw[0]}"
    if not (rx[0]["vaddr"] <= info["entry"] < rx[0]["vaddr"] + rx[0]["filesz"]):
        return False, f"entry {info['entry']:#x} outside RX segment"

    def vaddr_to_off(addr: int) -> int | None:
        for p in loads:
            if p["vaddr"] <= addr < p["vaddr"] + p["filesz"]:
                return p["offset"] + (addr - p["vaddr"])
        return None

    interp = next(p for p in phdrs if p["type"] == 3)
    interpreter = data[interp["offset"]:interp["offset"] + interp["filesz"]].split(b"\0", 1)[0]
    if interpreter != b"/lib/ld-linux-aarch64.so.1":
        return False, f"unexpected interpreter {interpreter!r}"
    dyn = next(p for p in phdrs if p["type"] == 2)
    dyn_data = data[dyn["offset"]:dyn["offset"] + dyn["filesz"]]
    entries = []
    for i in range(0, len(dyn_data) - 15, 16):
        tag, val = struct.unpack_from("<QQ", dyn_data, i)
        entries.append((tag, val))
        if tag == 0:
            break
    tags = dict(entries)
    if tags.get(1) is None:
        return False, "missing DT_NEEDED"
    strtab_va = tags.get(5)
    strsz = tags.get(10, 0)
    if strtab_va is None:
        return False, "missing DT_STRTAB"
    strtab_off = vaddr_to_off(strtab_va)
    if strtab_off is None:
        return False, "DT_STRTAB outside LOAD segments"
    strtab = data[strtab_off:strtab_off + strsz]
    needed = []
    for tag, val in entries:
        if tag == 1:
            end = strtab.find(b"\0", val)
            needed.append(strtab[val:end].decode("ascii", "replace"))
    for lib in ("libc.so.6", "libm.so.6"):
        if lib not in needed:
            return False, f"missing DT_NEEDED {lib}: {needed}"
    if tags.get(3) is None or tags.get(23) is None or tags.get(2, 0) <= 0 or tags.get(20) != 7:
        return False, "missing PLT/GOT dynamic tags (PLTGOT/JMPREL/PLTRELSZ/PLTREL)"
    if not (os.stat(path).st_mode & 0o111):
        return False, "output is not marked executable"
    return True, ""


def basic_elf_check(path: pathlib.Path) -> tuple[bool, str]:
    """Lighter check for the stage0-built hc_h itself (stage0 uses its own ELF layout)."""
    try:
        data = path.read_bytes()
        info = parse_elf(data)
    except Exception as exc:  # noqa: BLE001
        return False, str(exc)
    if info["class"] != 2 or info["data"] != 1:
        return False, "expected ELF64 little-endian"
    if info["machine"] != 183:
        return False, f"expected EM_AARCH64, got {info['machine']}"
    if info["type"] not in (2, 3):
        return False, f"expected ET_EXEC/ET_DYN, got {info['type']}"
    if any(p["type"] == 3 for p in info["phdrs"]):
        return False, "unexpected PT_INTERP (expected a static binary)"
    if not (os.stat(path).st_mode & 0o111):
        return False, "hc_h is not marked executable"
    return True, ""


def run(cmd: list[str], *, timeout: float = 60.0,
        cwd: pathlib.Path = ROOT,
        env: dict[str, str] | None = None,
        input_data: bytes | None = None) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, input=input_data, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, timeout=timeout, cwd=str(cwd),
                          env=env)


def read_golden(path: pathlib.Path, default: bytes = b"") -> bytes:
    return path.read_bytes() if path.exists() else default


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", "--hydrogen", dest="compiler",
                    default=str(ROOT / "build" / "hydrogen"), help="stage0 hydrogen compiler")
    ap.add_argument("--filter", default="", help="only run fixtures whose name contains this text")
    ap.add_argument("--keep-work", action="store_true")
    args = ap.parse_args()

    if platform.system() != "Linux" or platform.machine() not in ("aarch64", "arm64"):
        print(f"SKIP  hc checks require Linux aarch64 (host: {platform.system()} {platform.machine()})")
        return 0

    compiler = pathlib.Path(args.compiler).resolve()
    if not compiler.is_file():
        print(f"FAIL  stage0 compiler missing: {compiler}")
        return 1
    if not SRC.is_file():
        print(f"FAIL  missing selfhost/src/hc.hydro")
        return 1
    if not FIXTURE_DIR.is_dir():
        print(f"FAIL  missing fixture directory {FIXTURE_DIR}")
        return 1

    work = pathlib.Path(tempfile.mkdtemp(prefix="hydrogen_hc_"))
    passed = failed = 0

    def check(name: str, ok: bool, detail: str = "") -> None:
        nonlocal passed, failed
        if ok:
            passed += 1
            print(f"PASS  {name}")
        else:
            failed += 1
            print(f"FAIL  {name}")
            if detail:
                for line in detail.rstrip().splitlines()[:20]:
                    print("      " + line)

    try:
        # 1. Stage0 builds the H compiler.
        hc_h = work / "hc_h"
        r = run([str(compiler), "build", str(SRC), "-o", str(hc_h)], timeout=180.0)
        detail = f"exit={r.returncode}\nstdout={r.stdout.decode('utf-8', 'replace')}\nstderr={r.stderr.decode('utf-8', 'replace')}"
        check("stage0 hydrogen builds selfhost/src/hc.hydro", r.returncode == 0 and hc_h.is_file(), detail)
        if not hc_h.is_file():
            raise SystemExit(1)
        ok_elf, elf_detail = basic_elf_check(hc_h)
        check("hc_h is a static aarch64 ELF executable", ok_elf, elf_detail)

        # 2. Fixtures and real examples. Top-level `_*.hydro` files are import
        # helpers (skipped here); files under subdirectories (e.g. import_lib/)
        # are import helpers too and are not matched by the top-level glob.
        fixtures = sorted(p for p in FIXTURE_DIR.glob("*.hydro") if not p.name.startswith("_"))
        cases = []
        for fixture in fixtures:
            if args.filter and args.filter not in fixture.stem:
                continue
            cases.append((fixture.stem, fixture, fixture.with_suffix(""), "fixture"))
        for ex_name, ex_src in EXAMPLES:
            if args.filter and args.filter not in ex_name:
                continue
            cases.append((ex_name, ex_src, FIXTURE_DIR / ex_name, "example"))
        check("hc fixture/example cases exist", bool(cases),
              f"no fixtures under {FIXTURE_DIR} or examples matching {args.filter!r}")

        for name, source, golden_base, kind in cases:
            expected_rc = int(read_golden(golden_base.with_suffix(".exit"), b"0").strip() or b"0")
            expected_out = read_golden(golden_base.with_suffix(".out"))
            expected_err = read_golden(golden_base.with_suffix(".err"))
            label = f"{kind} {name}"
            if kind == "example":
                label = f"example {source.relative_to(ROOT)}"
            # Optional compile-option sidecar (e.g. FFI --include flags); passed
            # verbatim to both the reference compiler and hc.
            flags_path = golden_base.with_suffix(".flags")
            build_flags = shlex.split(flags_path.read_text(encoding="utf-8")) if flags_path.exists() else []
            expects_dynamic = any(f == "--include" or f.startswith("--include=") for f in build_flags)

            # Reference build + run + golden check.
            ref_bin = work / f"{name}.ref"
            r = run([str(compiler), "build", str(source), *build_flags, "-o", str(ref_bin)], timeout=120.0)
            if r.returncode != 0:
                check(f"reference builds {label}", False,
                      f"exit={r.returncode} stderr={r.stderr.decode('utf-8', 'replace')}")
                continue
            check(f"reference builds {label}", True)
            # Optional golden sidecars: .args (one CLI argument per line) and
            # .env (KEY=VALUE lines merged over the inherited environment).
            extra_args: list[str] = []
            args_file = golden_base.with_suffix(".args")
            if args_file.exists():
                extra_args = args_file.read_text(encoding="utf-8").splitlines()
            run_env = None
            env_file = golden_base.with_suffix(".env")
            if env_file.exists():
                run_env = dict(os.environ)
                for eline in env_file.read_text(encoding="utf-8").splitlines():
                    if not eline:
                        continue
                    if "=" in eline:
                        ekey, evalue = eline.split("=", 1)
                        run_env[ekey] = evalue
            stdin_data = golden_base.with_suffix(".in")
            input_bytes = stdin_data.read_bytes() if stdin_data.exists() else None
            ref_run = run([str(ref_bin), *extra_args], timeout=30.0, cwd=work,
                          env=run_env, input_data=input_bytes)
            golden_ok = (ref_run.returncode == expected_rc and ref_run.stdout == expected_out
                         and ref_run.stderr == expected_err)
            check(f"reference run of {label} matches .exit/.out/.err goldens", golden_ok,
                  f"expected rc={expected_rc} out={expected_out!r} err={expected_err!r}\n"
                  f"got      rc={ref_run.returncode} out={ref_run.stdout!r} err={ref_run.stderr!r}")

            # H compiler build.
            hc_bin = work / f"{name}.hc"
            r = run([str(hc_h), str(source), *build_flags, "-o", str(hc_bin)], timeout=60.0, cwd=work)
            if r.returncode != 0 or not hc_bin.is_file():
                check(f"hc_h compiles {label}", False,
                      f"exit={r.returncode}\nstdout={r.stdout.decode('utf-8', 'replace')}\n"
                      f"stderr={r.stderr.decode('utf-8', 'replace')}")
                continue
            check(f"hc_h compiles {label}", True)

            if expects_dynamic:
                ok_elf, elf_detail = valid_hc_dynamic_elf(hc_bin)
                check(f"hc_h output for {label} is a dynamic executable aarch64 ELF", ok_elf, elf_detail)
            else:
                ok_elf, elf_detail = valid_hc_elf(hc_bin)
                check(f"hc_h output for {label} is a static executable aarch64 ELF", ok_elf, elf_detail)

            hc_run = run([str(hc_bin), *extra_args], timeout=30.0, cwd=work,
                         env=run_env, input_data=input_bytes)
            same = (hc_run.returncode == ref_run.returncode and hc_run.stdout == ref_run.stdout
                    and hc_run.stderr == ref_run.stderr)
            check(f"hc_h binary for {label} matches reference rc/stdout/stderr", same,
                  f"reference rc={ref_run.returncode} out={ref_run.stdout!r} err={ref_run.stderr!r}\n"
                  f"hc        rc={hc_run.returncode} out={hc_run.stdout!r} err={hc_run.stderr!r}")
            stress_file = golden_base.with_suffix(".stress")
            if stress_file.is_file():
                stress_runs = int(stress_file.read_text(encoding="utf-8").strip() or "1")
                stress_ok = True
                stress_detail = ""
                for si in range(stress_runs):
                    sr = run([str(hc_bin), *extra_args], timeout=10.0, cwd=work,
                             env=run_env, input_data=input_bytes)
                    if (sr.returncode != ref_run.returncode or sr.stdout != ref_run.stdout
                            or sr.stderr != ref_run.stderr):
                        stress_ok = False
                        stress_detail = (
                            f"stress run {si + 1}/{stress_runs} failed\n"
                            f"reference rc={ref_run.returncode} out={ref_run.stdout!r} err={ref_run.stderr!r}\n"
                            f"hc        rc={sr.returncode} out={sr.stdout!r} err={sr.stderr!r}")
                        break
                check(f"hc_h binary for {label} passes {stress_runs}-run stress", stress_ok,
                      stress_detail)

        # 2b. Negative compile-failure fixtures under negative/ (not part of the
        # top-level fixture glob). Both compilers must reject the source; when a
        # .needle file exists, its first line must appear in each diagnostic.
        neg_dir = FIXTURE_DIR / "negative"
        if neg_dir.is_dir():
            # `.hydro` covers semantic failures; `.hydro.txt` sources hold
            # parser-level rejections that must not enter the formatter/corpus
            # `.hydro` scans. Both are presented to the compilers as a `.hydro`
            # path inside the temporary work directory.
            neg_sources = sorted(list(neg_dir.glob("*.hydro")) + list(neg_dir.glob("*.hydro.txt")))
            for nsrc in neg_sources:
                if nsrc.name.endswith(".hydro.txt"):
                    nname = nsrc.name[:-len(".hydro.txt")]
                else:
                    nname = nsrc.stem
                if args.filter and args.filter not in nname:
                    continue
                nlabel = f"negative {nname}"
                needle_path = neg_dir / f"{nname}.needle"
                needle = (needle_path.read_text(encoding="utf-8").strip()
                          if needle_path.is_file() else "")
                suffix = " with expected diagnostic" if needle else ""
                src_for_compile = work / f"{nname}.neg.hydro"
                if nsrc.name.endswith(".hydro.txt"):
                    src_for_compile.write_text(nsrc.read_text(encoding="utf-8"), encoding="utf-8")
                else:
                    src_for_compile = nsrc
                ref_bin_neg = work / f"{nname}.negref"
                nflags_path = neg_dir / f"{nname}.flags"
                nflags = shlex.split(nflags_path.read_text(encoding="utf-8")) if nflags_path.exists() else []
                r_ref = run([str(compiler), "build", str(src_for_compile), *nflags, "-o", str(ref_bin_neg)], timeout=60.0)
                ref_msg = (r_ref.stdout + r_ref.stderr).decode("utf-8", "replace")
                ok_ref = r_ref.returncode != 0 and (not needle or needle in ref_msg)
                check(f"reference rejects {nlabel}{suffix}", ok_ref,
                      f"exit={r_ref.returncode} diagnostic={ref_msg[:1000]}")
                hc_bin_neg = work / f"{nname}.neghc"
                r_hc = run([str(hc_h), str(src_for_compile), *nflags, "-o", str(hc_bin_neg)], timeout=60.0)
                hc_msg = (r_hc.stdout + r_hc.stderr).decode("utf-8", "replace")
                ok_hc = (r_hc.returncode != 0 and not hc_bin_neg.exists()
                         and (not needle or needle in hc_msg))
                check(f"hc_h rejects {nlabel}{suffix}", ok_hc,
                      f"exit={r_hc.returncode} output_exists={hc_bin_neg.exists()} diagnostic={hc_msg[:1000]}")

        # 3. The `hc_h build <input> -o <output>` CLI spelling is accepted too.
        main_int = FIXTURE_DIR / "main_int.hydro"
        if not args.filter or args.filter in "main_int":
            alt_bin = work / "alt_build.bin"
            r = run([str(hc_h), "build", str(main_int), "-o", str(alt_bin)], timeout=60.0, cwd=work)
            ok = r.returncode == 0 and alt_bin.is_file()
            alt_run = run([str(alt_bin)], timeout=10.0, cwd=work) if ok else None
            ok = ok and alt_run is not None and alt_run.returncode == 5 and alt_run.stdout == b""
            check("hc_h accepts `build <input> -o <output>`", ok,
                  f"exit={r.returncode} stderr={r.stderr.decode('utf-8', 'replace')}")

        if args.keep_work:
            print(f"      work dir kept: {work}")
        else:
            shutil.rmtree(work, ignore_errors=True)

        print(f"\nHC CHECK SUMMARY: {passed} passed, {failed} failed, {passed + failed} total")
        return 1 if failed else 0
    finally:
        if not args.keep_work:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
