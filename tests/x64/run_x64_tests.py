#!/usr/bin/env python3
"""End-to-end tests for the Hydrogen x86-64 Linux native backend MVP.

Builds every positive fixture in tests/x64 with

    build/hydrogen build <file.hydro> --target=x86_64-linux -o <bin>

in a deliberately minimal environment (PATH=/nonexistent, CXX=/nonexistent) to
prove that neither compilation nor execution shells out to an assembler,
linker, C/C++ compiler or libc.  Every produced binary is inspected as a raw
ELF64 image (EM_X86_64, ET_EXEC, no PT_INTERP, an R|X and an R|W PT_LOAD) and
then executed under qemu-x86_64 (or natively on an x86-64 host), checking
stdout, exit status and (for panic fixtures) stderr.

Fixtures:
  tests/x64/*.hydro              positive tests; .out = expected stdout,
                              .exit = expected exit status (default 0),
                              .err = required stderr substring (default none,
                              in which case stderr must be empty).
                              Optional .args (shlex-split argv passed to the
                              program) and .in (stdin text).  The run working
                              directory is a scratch directory that contains a
                              pre-created `.hydrogen/` directory and an
                              executable `noexec_fixture` shell-fallback script,
                              and the program runs with HYDROGEN_TEST_ENV=yes
                              and PATH=/usr/bin:/bin (so exec() fixtures can
                              resolve standard commands).  The compiler itself
                              is still invoked with PATH=/nonexistent.
                              Optional .env (KEY=VALUE lines) adds environment
                              variables to the program's run environment; an
                              empty `empty_resolv.conf` file is pre-created in
                              the scratch directory for H_RESOLV_CONF tests.
                              Optional .dns starts a loopback mock DNS server
                              (UDP + TCP on one ephemeral port) and runs the
                              fixture with H_RESOLV_CONF=<scratch>/mock_resolv.conf
                              (`nameserver 127.0.0.1`) and H_DNS_PORT=<port>:
                              mock.test/a.mock.test -> A 127.0.0.1,
                              cname.test and multi.test -> CNAME chain -> A,
                              tc.mock.test -> UDP TC=1 -> DNS-over-TCP A,
                              flaky.test -> first UDP reply has a wrong ID,
                              v6.mock.test -> AAAA ::1, badreply.test -> truncated
                              answer, other names -> NXDOMAIN.
                              Optional .flags (shlex-split extra build flags,
                              e.g. --include/--link/--ffi-abi).  Fixtures whose
                              source declares extern "C" functions are dynamic
                              ELF64 images: they are checked with
                              check_dynamic_x64_elf (PT_INTERP, PT_DYNAMIC,
                              DT_NEEDED/DT_RUNPATH, eager binding,
                              R_X86_64_JUMP_SLOT relocations, .dynsym) instead
                              of the static two-PT_LOAD check.
  tests/x64/ffi/*.hydro          FFI fixtures linked against the committed
                              freestanding x86-64 DSO tests/x64/ffi/
                              libhffi_dso.so (assembled from ffi_dso.s; no C
                              compiler/linker needed at test time).  `.out` =
                              positive golden (build + dynamic ELF check + run),
                              `.err` = expected compile diagnostic substring
                              (exit 1, no binary).  `{FFI_DIR}` in a .flags file
                              expands to the absolute fixture directory.
  tests/x64/unsupported/*.hydro  negative tests; must fail to compile with exit
                              status 1 and an "x64 backend: ..." diagnostic
                              containing the .err substring, without writing a
                              binary and without crashing.

Set HYDROGEN_BIN to test a different compiler binary (for example a
sanitizer build); the default is build/hydrogen.

Dynamic FFI fixtures need a real x86-64 ld.so + libc to execute.  On x86-64
hosts the system runtime is used directly; when cross-running under qemu on
another host an x86-64 sysroot is located via $X64_SYSROOT or
/tmp/x64tools/x86root (Debian amd64 libc6 extraction) and passed to qemu as
QEMU_LD_PREFIX.  Without one, FFI fixtures are still built and structurally
checked and their execution is skipped with a note (no failure).

The runner also exercises the CLI surface: --target aliases and rejection of
unknown targets, the host-appropriate default target, `check --target`,
`test` mode (test blocks run in worker threads, pass/fail output and panic
capture, and the empty "no tests found" runner), and `run` either executing
directly or through $HYDROGEN_QEMU (with a clear error when the emulator is
absent on a non-x86-64 host).  Process arguments are covered too: `args()` is checked
with real argv values (including empty and space-containing arguments), and
`run --target=x86_64-linux -- a b` is verified to forward program arguments.
The x86_64-windows target is checked for its systems/sync rejections, W2
thread/Channel/JoinHandle/test-mode builds, W3 TCP/DNS/IPv6 builds (PE32+
output with the WS2_32 import table) and W4 extern "C" FFI builds (PE32+
output importing the KERNEL32 dynamic-loader entry points and embedding the
DLL names; ABI/link/variadic diagnostics stay clear; the PEs are executed on
real Windows by tests/windows/run_windows_tests.py --host and
tests/tools/remote_run.py --host).

qemu discovery order: $QEMU_X86_64, /tmp/x64tools/qstatic/usr/bin/
qemu-x86_64-static, qemu-x86_64-static on PATH, qemu-x86_64 on PATH.  On an
x86-64 host the built binaries are executed directly if no emulator is found.

Check-count note: the suite has 305 checks on an x86-64 host and 307 on an
AArch64 host with qemu.  The two extra checks are intentional: test_cli
verifies one `run` behavior when the x86-64 target is native (direct
execution) but three when it is foreign (missing-qemu error, qemu run, and
bad-qemu error).

WSL1 note: the TCP fixtures (tcp_loopback, tcp_errors, tcp_peer_closed)
assume real Linux socket semantics.  WSL1's syscall translation layer deviates
(duplicate bind/listen is accepted; writing after the peer closes succeeds),
so those three checks can fail on WSL1.  They are not treated as expected
failures; validate socket behavior on a real Linux kernel (native x86-64 host
or qemu-user on AArch64).
Exits non-zero if any check fails.
"""
from __future__ import annotations

import os
import pathlib
import platform
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from typing import Optional
import select
import socket
import threading

ROOT = pathlib.Path(__file__).resolve().parents[2]
HYDROGEN = pathlib.Path(os.environ.get("HYDROGEN_BIN", str(ROOT / "build" / "hydrogen")))
# Keep test runs hermetic from user compiler settings (1.6.0 settings).
os.environ["HYDROGEN_CONFIG"] = os.path.join(
    tempfile.gettempdir(), f"hydrogen-test-noconfig-{os.getpid()}.toml")
for _settings_env in ("HYDROGEN_LANG", "HYDROGEN_COLOR", "HYDROGEN_DEFAULT_TARGET",
                      "HYDROGEN_MESSAGE_FORMAT", "NO_COLOR"):
    os.environ.pop(_settings_env, None)
X64_DIR = pathlib.Path(__file__).resolve().parent
UNSUPPORTED_DIR = X64_DIR / "unsupported"
FFI_DIR = X64_DIR / "ffi"
TARGET = "x86_64-linux"

EM_X86_64 = 62
EM_AARCH64 = 183
ET_EXEC = 2
PT_LOAD = 1
PT_DYNAMIC = 2
PT_INTERP = 3
PT_PHDR = 6
PT_GNU_STACK = 0x6474E551
R_X86_64_JUMP_SLOT = 7
DT_NULL = 0
DT_NEEDED = 1
DT_PLTRELSZ = 2
DT_PLTGOT = 3
DT_HASH = 4
DT_STRTAB = 5
DT_SYMTAB = 6
DT_STRSZ = 10
DT_SYMENT = 11
DT_PLTREL = 20
DT_JMPREL = 23
DT_BIND_NOW = 24
DT_RUNPATH = 29
DT_FLAGS = 30
DT_FLAGS_1 = 0x6FFFFFFB

QEMU_FALLBACKS = [
    "/tmp/x64tools/qstatic/usr/bin/qemu-x86_64-static",
    "/tmp/x64tools/qemu/usr/bin/qemu-x86_64-static",
]


def host_is_x86_64() -> bool:
    return platform.machine().lower() in ("x86_64", "amd64", "x64")


def find_qemu(explicit: Optional[str]) -> Optional[str]:
    candidates = []
    if explicit:
        candidates.append(explicit)
    env_qemu = os.environ.get("QEMU_X86_64")
    if env_qemu:
        candidates.append(env_qemu)
    candidates.extend(QEMU_FALLBACKS)
    for name in ("qemu-x86_64-static", "qemu-x86_64"):
        found = shutil.which(name)
        if found:
            candidates.append(found)
    for cand in candidates:
        if cand and os.path.isfile(cand) and os.access(cand, os.X_OK):
            return cand
    return None


class Results:
    def __init__(self) -> None:
        self.passed = 0
        self.failed = 0
        self.failures: list[str] = []

    def check(self, name: str, ok: bool, detail: str = "") -> None:
        if ok:
            self.passed += 1
            print(f"PASS  {name}")
        else:
            self.failed += 1
            self.failures.append(name)
            print(f"FAIL  {name}")
            if detail:
                for line in detail.rstrip().splitlines():
                    print(f"      {line}")

    def summary(self) -> int:
        print()
        print(f"{self.passed} passed, {self.failed} failed")
        if self.failures:
            print("failed checks:")
            for f in self.failures:
                print(f"  - {f}")
        return 1 if self.failed else 0


def minimal_env(extra: Optional[dict[str, str]] = None) -> dict[str, str]:
    """Environment proving H builds/runs need no external toolchain."""
    env = {
        "PATH": "/nonexistent",
        "CXX": "/nonexistent",
        "HOME": os.environ.get("HOME", "/tmp"),
        "HYDROGEN_TEST_ENV": "yes",
        "LC_ALL": "C.UTF-8",
    }
    # Forward sanitizer options when the runner is pointed at an ASan/UBSan
    # compiler build via HYDROGEN_BIN (they are inert for a normal compiler).
    for key in ("ASAN_OPTIONS", "UBSAN_OPTIONS", "LSAN_OPTIONS"):
        if key in os.environ:
            env[key] = os.environ[key]
    if extra:
        env.update(extra)
    return env


@dataclass
class ElfInfo:
    ok: bool = False
    error: str = ""
    e_type: int = 0
    e_machine: int = 0
    entry: int = 0
    phdrs: list[dict] = field(default_factory=list)


def inspect_elf(path: pathlib.Path) -> ElfInfo:
    info = ElfInfo()
    try:
        data = path.read_bytes()
    except OSError as e:
        info.error = f"cannot read {path}: {e}"
        return info
    if len(data) < 64 or data[:4] != b"\x7fELF":
        info.error = "not an ELF file"
        return info
    if data[4] != 2:
        info.error = f"not ELF64 (EI_CLASS={data[4]})"
        return info
    if data[5] != 1:
        info.error = f"not little-endian (EI_DATA={data[5]})"
        return info
    info.e_type = struct.unpack_from("<H", data, 16)[0]
    info.e_machine = struct.unpack_from("<H", data, 18)[0]
    info.entry = struct.unpack_from("<Q", data, 24)[0]
    e_phoff = struct.unpack_from("<Q", data, 32)[0]
    e_phentsize = struct.unpack_from("<H", data, 54)[0]
    e_phnum = struct.unpack_from("<H", data, 56)[0]
    if e_phentsize < 56 or e_phoff + e_phentsize * e_phnum > len(data):
        info.error = "malformed program header table"
        return info
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, p_flags, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align = (
            struct.unpack_from("<IIQQQQQQ", data, off)
        )
        info.phdrs.append(
            {
                "type": p_type,
                "flags": p_flags,
                "offset": p_offset,
                "vaddr": p_vaddr,
                "filesz": p_filesz,
                "memsz": p_memsz,
                "align": p_align,
            }
        )
    info.ok = True
    return info


def check_x64_elf(path: pathlib.Path) -> tuple[bool, str]:
    info = inspect_elf(path)
    if not info.ok:
        return False, info.error
    problems = []
    if info.e_type != ET_EXEC:
        problems.append(f"e_type={info.e_type} (expected ET_EXEC={ET_EXEC})")
    if info.e_machine != EM_X86_64:
        problems.append(f"e_machine={info.e_machine} (expected EM_X86_64={EM_X86_64})")
    loads = [p for p in info.phdrs if p["type"] == PT_LOAD]
    if len(loads) != 2:
        problems.append(f"{len(loads)} PT_LOAD segments (expected 2)")
    if any(p["type"] == PT_INTERP for p in info.phdrs):
        problems.append("has PT_INTERP (must be a static, libc-free image)")
    rx = [p for p in loads if p["flags"] == 5]
    rw = [p for p in loads if p["flags"] == 6]
    if len(rx) != 1:
        problems.append(f"{len(rx)} R|X PT_LOAD segments (expected 1)")
    if len(rw) != 1:
        problems.append(f"{len(rw)} R|W PT_LOAD segments (expected 1)")
    if rx and not (rx[0]["vaddr"] <= info.entry < rx[0]["vaddr"] + rx[0]["filesz"]):
        problems.append(f"entry 0x{info.entry:x} is outside the R|X segment")
    return (not problems), "; ".join(problems)


def find_x64_sysroot() -> Optional[pathlib.Path]:
    """Locate an optional x86-64 Linux sysroot for running dynamic FFI
    binaries under qemu on a non-x86-64 host.

    Emulated x86-64 binaries need a real glibc ld.so + libc; on x86-64 hosts
    the system runtime is used directly.  Candidates: $X64_SYSROOT and the
    local test tooling directory /tmp/x64tools/x86root (a Debian amd64 libc6
    extraction with `lib64/ld-linux-x86-64.so.2` and
    `lib/x86_64-linux-gnu/libc.so.6`)."""
    candidates: list[pathlib.Path] = []
    env = os.environ.get("X64_SYSROOT")
    if env:
        candidates.append(pathlib.Path(env))
    candidates.append(pathlib.Path("/tmp/x64tools/x86root"))
    for cand in candidates:
        loader = cand / "lib64" / "ld-linux-x86-64.so.2"
        libc = cand / "lib" / "x86_64-linux-gnu" / "libc.so.6"
        if not libc.exists():
            libc = cand / "usr" / "lib" / "x86_64-linux-gnu" / "libc.so.6"
        if loader.exists() and libc.exists():
            return cand
    return None


def parse_dynamic_x64_elf(path: pathlib.Path) -> tuple[list[str], dict]:
    """Independently parse the dynamic ELF64 executable emitted for FFI
    programs (extern "C").  Returns (problems, info) where info carries the
    DT_NEEDED list, DT_RUNPATH string and imported .dynsym symbol names.

    Checks: ET_EXEC/EM_X86_64, two PT_LOAD (R|X + R|W), PT_INTERP equal to
    /lib64/ld-linux-x86-64.so.2, PT_PHDR, PT_DYNAMIC (R|W), PT_GNU_STACK,
    eager binding (DF_BIND_NOW / DT_FLAGS_1 DF_1_NOW / DT_BIND_NOW), DT_HASH,
    .dynstr/.dynsym sanity, and every R_X86_64_JUMP_SLOT relocation pointing
    at an 8-byte-aligned GOT slot inside the RW segment with a global
    undefined FUNC symbol in .dynsym."""
    problems: list[str] = []
    info: dict = {"needed": [], "runpath": None, "symbols": [], "relocs": 0}
    elf = inspect_elf(path)
    if not elf.ok:
        return [elf.error], info
    if elf.e_type != ET_EXEC:
        problems.append(f"e_type={elf.e_type} (expected ET_EXEC={ET_EXEC})")
    if elf.e_machine != EM_X86_64:
        problems.append(f"e_machine={elf.e_machine} (expected EM_X86_64={EM_X86_64})")
    data = path.read_bytes()
    loads = [p for p in elf.phdrs if p["type"] == PT_LOAD]
    rx = [p for p in loads if p["flags"] == 5]
    rw = [p for p in loads if p["flags"] == 6]
    if len(loads) != 2 or len(rx) != 1 or len(rw) != 1:
        problems.append(
            f"expected two PT_LOAD (R|X + R|W), got {len(loads)} "
            f"({len(rx)} R|X, {len(rw)} R|W)"
        )
    for p in loads:
        if p["align"] < 0x1000 or (p["vaddr"] % p["align"]) != (p["offset"] % p["align"]):
            problems.append("PT_LOAD vaddr/offset not congruent modulo p_align")
    if rx and not (rx[0]["vaddr"] <= elf.entry < rx[0]["vaddr"] + rx[0]["filesz"]):
        problems.append(f"entry 0x{elf.entry:x} is outside the R|X segment")

    def vaddr_to_off(v: int) -> Optional[int]:
        for p in loads:
            if p["vaddr"] <= v < p["vaddr"] + p["filesz"]:
                return p["offset"] + (v - p["vaddr"])
        return None

    phdr_types = [p["type"] for p in elf.phdrs]
    if len(elf.phdrs) != 6:
        problems.append(f"{len(elf.phdrs)} program headers (expected 6)")
    if phdr_types.count(PT_PHDR) != 1:
        problems.append("missing/duplicate PT_PHDR")
    if phdr_types.count(PT_INTERP) != 1:
        problems.append("missing/duplicate PT_INTERP")
    else:
        ip = next(p for p in elf.phdrs if p["type"] == PT_INTERP)
        raw = data[ip["offset"]: ip["offset"] + ip["filesz"]]
        if raw != b"/lib64/ld-linux-x86-64.so.2\x00":
            problems.append(f"PT_INTERP is {raw!r}, expected /lib64/ld-linux-x86-64.so.2")
    stacks = [p for p in elf.phdrs if p["type"] == PT_GNU_STACK]
    if len(stacks) != 1 or stacks[0]["flags"] != 6:
        problems.append("missing PT_GNU_STACK (R|W)")
    dyns = [p for p in elf.phdrs if p["type"] == PT_DYNAMIC]
    if len(dyns) != 1:
        problems.append("missing/duplicate PT_DYNAMIC")
        return problems, info
    dp = dyns[0]
    if dp["flags"] != 6:
        problems.append(f"PT_DYNAMIC flags {dp['flags']} (expected R|W)")
    tags: dict[int, list[int]] = {}
    off = dp["offset"]
    end = dp["offset"] + dp["filesz"]
    while off + 16 <= end:
        tag, val = struct.unpack_from("<qQ", data, off)
        off += 16
        if tag == DT_NULL:
            break
        tags.setdefault(tag, []).append(val)
    strtab_v = tags.get(DT_STRTAB, [None])[0]
    strsz = tags.get(DT_STRSZ, [None])[0]
    symtab_v = tags.get(DT_SYMTAB, [None])[0]
    syment = tags.get(DT_SYMENT, [None])[0]
    stroff = vaddr_to_off(strtab_v) if strtab_v is not None else None
    symoff = vaddr_to_off(symtab_v) if symtab_v is not None else None
    if stroff is None or strsz is None or stroff + strsz > len(data):
        problems.append("DT_STRTAB/DT_STRSZ missing or out of range")
        stroff, strsz = None, 0
    if symoff is None or syment != 24 or symoff + 24 > len(data):
        problems.append("DT_SYMTAB/DT_SYMENT missing or invalid")
        symoff = None
    if DT_HASH not in tags:
        problems.append("missing DT_HASH")

    def get_str(idx: int) -> Optional[str]:
        if stroff is None or idx <= 0 or idx >= strsz or stroff + idx >= len(data):
            return None
        stop = data.find(b"\x00", stroff + idx)
        if stop < 0:
            return None
        return data[stroff + idx: stop].decode("utf-8", "replace")

    for o in tags.get(DT_NEEDED, []):
        name = get_str(o)
        if name is None:
            problems.append("DT_NEEDED name offset out of range")
        else:
            info["needed"].append(name)
    rp = tags.get(DT_RUNPATH, [])
    if rp:
        info["runpath"] = get_str(rp[0])
        if info["runpath"] is None:
            problems.append("DT_RUNPATH offset out of range")

    flags = tags.get(DT_FLAGS, [0])[0]
    flags1 = tags.get(DT_FLAGS_1, [0])[0]
    if not ((flags & 0x8) or (flags1 & 0x1) or (DT_BIND_NOW in tags)):
        problems.append("no eager binding (DF_BIND_NOW / DF_1_NOW / DT_BIND_NOW)")

    pltgot_v = tags.get(DT_PLTGOT, [None])[0]
    jmprel_v = tags.get(DT_JMPREL, [None])[0]
    pltrelsz = tags.get(DT_PLTRELSZ, [None])[0]
    pltrel = tags.get(DT_PLTREL, [None])[0]
    if pltgot_v is not None:
        got_off = vaddr_to_off(pltgot_v)
        if got_off is None or (pltgot_v % 8) != 0:
            problems.append("DT_PLTGOT does not point into a loaded segment")
        elif rw and not (rw[0]["vaddr"] <= pltgot_v < rw[0]["vaddr"] + rw[0]["filesz"]):
            problems.append("DT_PLTGOT is not in the RW segment")
    if jmprel_v is not None or pltrelsz is not None:
        if pltrel != 7:
            problems.append(f"DT_PLTREL={pltrel} (expected DT_RELA=7)")
        if jmprel_v is None or pltrelsz is None:
            problems.append("DT_JMPREL/DT_PLTRELSZ incomplete")
        else:
            joff = vaddr_to_off(jmprel_v)
            if pltrelsz % 24 != 0:
                problems.append(f"DT_PLTRELSZ={pltrelsz} not a multiple of 24")
            if joff is None or joff + pltrelsz > len(data):
                problems.append("DT_JMPREL out of range")
            elif symoff is None:
                pass
            else:
                n = pltrelsz // 24
                info["relocs"] = n
                got_slots: set[int] = set()
                for i in range(n):
                    r_offset, r_info, r_addend = struct.unpack_from("<QQq", data, joff + 24 * i)
                    rtype = r_info & 0xFFFFFFFF
                    symidx = r_info >> 32
                    if rtype != R_X86_64_JUMP_SLOT:
                        problems.append(f"rela[{i}] type {rtype} != R_X86_64_JUMP_SLOT (7)")
                    if r_addend != 0:
                        problems.append(f"rela[{i}] addend {r_addend} != 0")
                    if r_offset % 8 != 0:
                        problems.append(f"rela[{i}] GOT offset 0x{r_offset:x} not 8-byte aligned")
                    if rw and not (rw[0]["vaddr"] <= r_offset < rw[0]["vaddr"] + rw[0]["filesz"]):
                        problems.append(f"rela[{i}] GOT slot 0x{r_offset:x} outside RW segment")
                    if pltgot_v is not None and r_offset < pltgot_v + 24:
                        problems.append(f"rela[{i}] GOT slot overlaps reserved PLT GOT slots")
                    if r_offset in got_slots:
                        problems.append(f"rela[{i}] duplicate GOT slot 0x{r_offset:x}")
                    got_slots.add(r_offset)
                    if symidx == 0 or symoff + 24 * symidx + 24 > len(data):
                        problems.append(f"rela[{i}] symbol index {symidx} out of range")
                        continue
                    eoff = symoff + 24 * symidx
                    st_name = struct.unpack_from("<I", data, eoff)[0]
                    st_info = data[eoff + 4]
                    st_shndx = struct.unpack_from("<H", data, eoff + 6)[0]
                    sym = get_str(st_name)
                    if sym is None:
                        problems.append(f"rela[{i}] symbol name offset out of range")
                        continue
                    info["symbols"].append(sym)
                    if st_info != 0x12:
                        problems.append(f"rela[{i}] {sym}: st_info=0x{st_info:02x} (expected 0x12)")
                    if st_shndx != 0:
                        problems.append(f"rela[{i}] {sym}: st_shndx={st_shndx} (expected SHN_UNDEF)")
    elif pltgot_v is None:
        problems.append("missing DT_PLTGOT")
    return problems, info


def check_dynamic_x64_elf(path: pathlib.Path) -> tuple[bool, str]:
    problems, info = parse_dynamic_x64_elf(path)
    if not problems:
        if "libc.so.6" not in info["needed"]:
            problems.append("DT_NEEDED lacks libc.so.6")
        if "libm.so.6" not in info["needed"]:
            problems.append("DT_NEEDED lacks libm.so.6")
    return (not problems), "; ".join(problems)


def substitute_ffi_dir(flags: list[str], ffi_dir: pathlib.Path) -> list[str]:
    return [f.replace("{FFI_DIR}", str(ffi_dir)) for f in flags]


def run_cmd(
    args: list[str],
    *,
    cwd: pathlib.Path,
    env: dict[str, str],
    timeout: int = 60,
    input_text: Optional[str] = None,
) -> subprocess.CompletedProcess:
    try:
        return subprocess.run(
            args,
            cwd=str(cwd),
            env=env,
            input=input_text,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
    except subprocess.TimeoutExpired as e:
        # Present a uniform result object for timeout failures.
        return subprocess.CompletedProcess(
            args,
            124,
            e.stdout.decode("utf-8", "replace") if isinstance(e.stdout, bytes) else (e.stdout or ""),
            (e.stderr.decode("utf-8", "replace") if isinstance(e.stderr, bytes) else (e.stderr or ""))
            + f"\n[timed out after {timeout}s]",
        )


def diff_text(expected: str, actual: str) -> str:
    el = expected.splitlines()
    al = actual.splitlines()
    lines = []
    for i in range(max(len(el), len(al))):
        e = el[i] if i < len(el) else "<missing>"
        a = al[i] if i < len(al) else "<missing>"
        if e != a:
            lines.append(f"line {i + 1}: expected {e!r}, got {a!r}")
    return "\n".join(lines[:12])


def args_prog_output(argv: list[str]) -> str:
    """Expected stdout of tests/x64/args.hydro when invoked with `argv`."""
    lines = [f"len={len(argv) + 1}", "has_prog=true", f"rest={len(argv)}"]
    for i, a in enumerate(argv, start=1):
        lines.append(f"arg[{i}]=[{a}]")
    return "\n".join(lines) + "\n"


class MockDnsServer:
    """Loopback DNS server (UDP + TCP on one port) for tests/x64/*.dns."""

    def __init__(self) -> None:
        self._udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._udp.bind(("127.0.0.1", 0))
        self.port = self._udp.getsockname()[1]
        self._tcp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self._tcp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self._tcp.bind(("127.0.0.1", self.port))
        self._tcp.listen(8)
        self._stop = threading.Event()
        self._wrong_id_sent = False
        self._thread = threading.Thread(target=self._serve, daemon=True)
        self._thread.start()

    def close(self) -> None:
        self._stop.set()
        self._thread.join(timeout=2.0)
        for sock in (self._udp, self._tcp):
            try:
                sock.close()
            except OSError:
                pass

    def _serve(self) -> None:
        while not self._stop.is_set():
            try:
                ready, _, _ = select.select([self._udp, self._tcp], [], [], 0.1)
            except (OSError, ValueError):
                return
            for sock in ready:
                if sock is self._udp:
                    try:
                        msg, addr = self._udp.recvfrom(4096)
                    except OSError:
                        continue
                    reply = self._handle(msg, "udp")
                    if reply is not None:
                        try:
                            self._udp.sendto(reply, addr)
                        except OSError:
                            pass
                else:
                    try:
                        conn, _ = self._tcp.accept()
                    except OSError:
                        continue
                    with conn:
                        conn.settimeout(1.0)
                        try:
                            hdr = self._recv_exact(conn, 2)
                            if hdr is None:
                                continue
                            body = self._recv_exact(conn, struct.unpack(">H", hdr)[0])
                            if body is None:
                                continue
                            reply = self._handle(body, "tcp")
                            if reply is not None:
                                conn.sendall(struct.pack(">H", len(reply)) + reply)
                        except OSError:
                            pass

    @staticmethod
    def _recv_exact(conn: socket.socket, n: int) -> Optional[bytes]:
        buf = b""
        while len(buf) < n:
            chunk = conn.recv(n - len(buf))
            if not chunk:
                return None
            buf += chunk
        return buf

    @staticmethod
    def _encode_name(name: str) -> bytes:
        labels = name.split(".")
        return b"".join(bytes([len(l)]) + l.encode("ascii") for l in labels) + b"\x00"

    def _handle(self, msg: bytes, transport: str) -> Optional[bytes]:
        if len(msg) < 12:
            return None
        qid = msg[0:2]
        off = 12
        labels: list[str] = []
        while off < len(msg):
            ln = msg[off]
            if ln == 0:
                off += 1
                break
            if ln & 0xC0:
                return None
            labels.append(msg[off + 1: off + 1 + ln].decode("ascii", "replace").lower())
            off += 1 + ln
        if off + 4 > len(msg):
            return None
        name = ".".join(labels)
        qtype = struct.unpack(">H", msg[off:off + 2])[0]
        question = msg[12:off + 4]

        def rr(owner: Optional[str], rtype: int, rdata: bytes) -> bytes:
            owner_bytes = b"\xc0\x0c" if owner is None else self._encode_name(owner)
            return owner_bytes + struct.pack(">HHIH", rtype, 1, 60, len(rdata)) + rdata

        a_record = socket.inet_aton("127.0.0.1")
        aaaa_record = socket.inet_pton(socket.AF_INET6, "::1")
        flags = 0x8180  # QR|RD|RA, NOERROR
        answers: list[bytes] = []
        if name == "flaky.test" and qtype == 1 and transport == "udp" and not self._wrong_id_sent:
            # Wrong transaction ID: the resolver must drop it and retry.
            self._wrong_id_sent = True
            bad_qid = bytes([qid[0] ^ 0xFF, qid[1] ^ 0xFF])
            return (bad_qid + b"\x81\x80\x00\x01\x00\x01\x00\x00\x00\x00" + question
                    + rr(None, 1, a_record))
        if name == "badreply.test":
            # ANCOUNT=1 but no answer record follows (truncated reply).
            return qid + b"\x81\x80\x00\x01\x00\x01\x00\x00\x00\x00" + question
        if name in ("mock.test", "a.mock.test"):
            if qtype == 1:
                answers.append(rr(None, 1, a_record))
        elif name == "cname.test":
            if qtype == 1:
                answers.append(rr(None, 5, self._encode_name("target.test")))
                answers.append(rr("target.test", 1, a_record))
        elif name == "multi.test":
            if qtype == 1:
                answers.append(rr(None, 5, self._encode_name("mid.test")))
                answers.append(rr("mid.test", 5, self._encode_name("target.test")))
                answers.append(rr("target.test", 1, a_record))
        elif name == "tc.mock.test":
            if transport == "udp":
                flags = 0x8380  # QR|TC|RD|RA: force DNS-over-TCP fallback
            elif qtype == 1:
                answers.append(rr(None, 1, a_record))
        elif name == "flaky.test":
            if qtype == 1:
                answers.append(rr(None, 1, a_record))
        elif name == "v6.mock.test":
            if qtype == 28:
                answers.append(rr(None, 28, aaaa_record))
        else:
            flags = 0x8183  # NXDOMAIN
        return (qid + struct.pack(">HHHHH", flags, 1, len(answers), 0, 0)
                + question + b"".join(answers))


def test_positive(
    res: Results, tmp: pathlib.Path, qemu: Optional[str]
) -> None:
    # Program-run working directory contents shared by all positive fixtures:
    # `.hydrogen/` (used by io.hydro) and an executable text script without a
    # shebang (so exec("./noexec_fixture") exercises the /bin/sh ENOEXEC
    # fallback, matching the ARM64 runtime_io_edges probe).
    (tmp / ".hydrogen").mkdir(exist_ok=True)
    noexec = tmp / "noexec_fixture"
    noexec.write_text('echo noexec_fallback "$@"\n', encoding="utf-8")
    noexec.chmod(0o755)
    (tmp / "empty_resolv.conf").write_text("", encoding="utf-8")
    mock_dns: Optional[MockDnsServer] = None
    on_x86_host = host_is_x86_64()
    sysroot = find_x64_sysroot()
    # Dynamic FFI binaries (extern "C" declarations) need a real x86-64 ld.so
    # + libc to execute.  On x86-64 hosts that is the system runtime; under
    # qemu on another host an x86-64 sysroot is required (see find_x64_sysroot).
    dynamic_runtime_ok = on_x86_host or (qemu is not None and sysroot is not None)
    warned_dynamic_skip = False
    for hy in sorted(X64_DIR.glob("*.hydro")):
        name = f"x64/{hy.name}"
        base = hy.with_suffix("")
        out_file = base.with_suffix(".out")
        err_file = base.with_suffix(".err")
        exit_file = base.with_suffix(".exit")
        args_file = base.with_suffix(".args")
        in_file = base.with_suffix(".in")
        flags_file = base.with_suffix(".flags")
        flags = shlex.split(flags_file.read_text(encoding="utf-8")) if flags_file.exists() else []
        is_dynamic = bool(re.search(r'extern\s*"C"', hy.read_text(encoding="utf-8")))
        if not out_file.exists():
            res.check(name, False, f"missing expected output file {out_file.name}")
            continue
        expected_out = out_file.read_text(encoding="utf-8")
        expected_err: Optional[str] = None
        if err_file.exists():
            expected_err = err_file.read_text(encoding="utf-8").strip()
        expected_exit = int(exit_file.read_text().strip()) if exit_file.exists() else 0
        prog_args = shlex.split(args_file.read_text(encoding="utf-8")) if args_file.exists() else []
        stdin_text = in_file.read_text(encoding="utf-8") if in_file.exists() else ""
        binary = tmp / (hy.stem + ".bin")
        if binary.exists():
            binary.unlink()
        build = run_cmd(
            [str(HYDROGEN), "build", str(hy), f"--target={TARGET}", *flags, "-o", str(binary)],
            cwd=tmp,
            env=minimal_env(),
        )
        if build.returncode != 0:
            res.check(name, False, f"build failed (exit {build.returncode}):\n{build.stderr}")
            continue
        if not binary.exists():
            res.check(name, False, "build reported success but wrote no binary")
            continue
        if is_dynamic:
            ok, why = check_dynamic_x64_elf(binary)
        else:
            ok, why = check_x64_elf(binary)
        if not ok:
            res.check(name, False, f"ELF check failed: {why}")
            continue
        if is_dynamic and not dynamic_runtime_ok:
            if not warned_dynamic_skip:
                warned_dynamic_skip = True
                print("      note: no x86-64 sysroot for qemu (set X64_SYSROOT); "
                      "dynamic FFI fixtures are build+ELF checked only")
            res.check(name, True)
            continue
        # Run in a minimal environment as well: no CXX, no libc, and a PATH
        # containing only standard system directories so exec() fixtures can
        # resolve /bin and /usr/bin commands.
        run_env = minimal_env({"PATH": "/usr/bin:/bin"})
        if is_dynamic and qemu and not on_x86_host and sysroot is not None:
            run_env["QEMU_LD_PREFIX"] = str(sysroot)
        env_file = base.with_suffix(".env")
        if env_file.exists():
            for line in env_file.read_text(encoding="utf-8").splitlines():
                line = line.strip()
                if not line or line.startswith("#"):
                    continue
                key, sep, val = line.partition("=")
                if sep:
                    run_env[key.strip()] = val.strip()
        if base.with_suffix(".dns").exists():
            if mock_dns is None:
                mock_dns = MockDnsServer()
            resolv = tmp / "mock_resolv.conf"
            if not resolv.exists():
                resolv.write_text("# mock resolver for tests/x64/*.dns fixtures\n"
                                  "search example.test\n"
                                  "nameserver 127.0.0.1\n"
                                  "options timeout:1 attempts:2\n",
                                  encoding="utf-8")
            run_env["H_RESOLV_CONF"] = str(resolv)
            run_env["H_DNS_PORT"] = str(mock_dns.port)
        if qemu:
            run_args = [qemu, str(binary)] + prog_args
        else:
            run_args = [str(binary)] + prog_args
        proc = run_cmd(run_args, cwd=tmp, env=run_env, timeout=30, input_text=stdin_text)
        detail = ""
        good = True
        if proc.returncode != expected_exit:
            good = False
            detail += f"exit code expected {expected_exit}, got {proc.returncode}\n"
        if proc.stdout != expected_out:
            good = False
            detail += "stdout differs:\n" + diff_text(expected_out, proc.stdout) + "\n"
        if expected_err is not None:
            if expected_err not in proc.stderr:
                good = False
                detail += f"stderr should contain {expected_err!r}, got {proc.stderr!r}\n"
        elif proc.stderr.strip():
            good = False
            detail += f"unexpected stderr: {proc.stderr!r}\n"
        res.check(name, good, detail)
    if mock_dns is not None:
        mock_dns.close()


def test_unsupported(res: Results, tmp: pathlib.Path) -> None:
    for hy in sorted(UNSUPPORTED_DIR.glob("*.hydro")):
        name = f"x64/unsupported/{hy.name}"
        base = hy.with_suffix("")
        err_file = base.with_suffix(".err")
        if not err_file.exists():
            res.check(name, False, f"missing expected error file {err_file.name}")
            continue
        expected_err = err_file.read_text(encoding="utf-8").strip()
        binary = tmp / ("unsupported_" + hy.stem + ".bin")
        if binary.exists():
            binary.unlink()
        proc = run_cmd(
            [str(HYDROGEN), "build", str(hy), f"--target={TARGET}", "-o", str(binary)],
            cwd=tmp,
            env=minimal_env(),
        )
        detail = ""
        good = True
        if proc.returncode != 1:
            good = False
            detail += f"exit code expected 1 (clean diagnostic), got {proc.returncode}\n"
        if "x64 backend:" not in proc.stderr:
            good = False
            detail += f"stderr lacks 'x64 backend:' prefix: {proc.stderr!r}\n"
        if expected_err not in proc.stderr:
            good = False
            detail += f"stderr should contain {expected_err!r}, got {proc.stderr!r}\n"
        if binary.exists():
            good = False
            detail += "compiler wrote an output binary for an unsupported program\n"
        res.check(name, good, detail)


def test_ffi(res: Results, tmp: pathlib.Path, qemu: Optional[str]) -> None:
    """FFI tests beyond the system libc/libm fixtures in tests/x64/*.hydro.

    tests/x64/ffi/*.hydro link against the committed freestanding x86-64 DSO
    tests/x64/ffi/libhffi_dso.so (assembled from ffi_dso.s; no C compiler,
    linker or network is needed at test time).  A `{FFI_DIR}` placeholder in
    the fixture's .flags is replaced with the absolute fixture directory.
    Fixtures with a .out golden are built, structurally checked as dynamic
    ELF64 images and run; fixtures with a .err file must fail to compile with
    exit 1, that diagnostic substring and no output binary.

    Extra checks cover DSO metadata (SONAME -> DT_NEEDED, directory ->
    DT_RUNPATH, .dynsym imports), --ffi-abi precedence (CLI override > header
    prototype > raw default), no-SONAME DSO fallback, missing library, static
    archive, the --include requirement, running from another cwd via
    DT_RUNPATH, explicit ABI validation across targets ("sysv" rejected on
    aarch64-linux, "aapcs64"/"win64" rejected on x86_64-linux, "win64"
    rejected everywhere; see also tests/x64/ffi/ffi_sysv_alias.hydro and
    ffi_abi_aapcs64_rejected.hydro), and x86_64-windows FFI staying unsupported.
    """
    ffi_dir = FFI_DIR
    dso = ffi_dir / "libhffi_dso.so"
    hdr = ffi_dir / "ffi_dso.h"
    noso_dso = ffi_dir / "libhffi_dso_nosoname.so"
    on_x86_host = host_is_x86_64()
    sysroot = find_x64_sysroot()
    dynamic_runtime_ok = on_x86_host or (qemu is not None and sysroot is not None)
    run_env = minimal_env({"PATH": "/usr/bin:/bin"})
    if qemu and not on_x86_host and sysroot is not None:
        run_env["QEMU_LD_PREFIX"] = str(sysroot)

    def run_bin(binary: pathlib.Path, cwd: pathlib.Path = tmp):
        cmd = ([qemu] if qemu else []) + [str(binary)]
        return run_cmd(cmd, cwd=cwd, env=run_env, timeout=30)

    def build_with(hy: pathlib.Path, binary: pathlib.Path, args: list[str]):
        if binary.exists():
            binary.unlink()
        return run_cmd(
            [str(HYDROGEN), "build", str(hy), f"--target={TARGET}", *args, "-o", str(binary)],
            cwd=tmp,
            env=minimal_env(),
        )

    def fixture_flags(hy: pathlib.Path) -> list[str]:
        flags_file = hy.with_suffix(".flags")
        if not flags_file.exists():
            return []
        return substitute_ffi_dir(shlex.split(flags_file.read_text(encoding="utf-8")), ffi_dir)

    def check_run(name: str, build, binary: pathlib.Path, expected: str,
                  cwd: pathlib.Path = tmp) -> None:
        if build.returncode != 0:
            res.check(name, False, f"build failed (exit {build.returncode}):\n{build.stderr}")
            return
        if not binary.exists():
            res.check(name, False, "build reported success but wrote no binary")
            return
        ok, why = check_dynamic_x64_elf(binary)
        if not ok:
            res.check(name, False, f"dynamic ELF check failed: {why}")
            return
        if not dynamic_runtime_ok:
            print(f"      note: no x86-64 sysroot for qemu; {name} build+ELF only")
            res.check(name, True)
            return
        proc = run_bin(binary, cwd=cwd)
        detail = ""
        good = True
        if proc.returncode != 0:
            good = False
            detail += f"exit code expected 0, got {proc.returncode}\n"
        if proc.stdout != expected:
            good = False
            detail += "stdout differs:\n" + diff_text(expected, proc.stdout) + "\n"
        if proc.stderr.strip():
            good = False
            detail += f"unexpected stderr: {proc.stderr!r}\n"
        res.check(name, good, detail)

    # --- fixtures in tests/x64/ffi: positives (.out) and negatives (.err) ---
    for hy in sorted(ffi_dir.glob("*.hydro")):
        base = hy.with_suffix("")
        name = f"x64/ffi/{hy.name}"
        binary = tmp / ("ffi_" + hy.stem + ".bin")
        flags = fixture_flags(hy)
        if base.with_suffix(".out").exists():
            expected = base.with_suffix(".out").read_text(encoding="utf-8")
            build = build_with(hy, binary, flags)
            check_run(name, build, binary, expected)
        elif base.with_suffix(".err").exists():
            expected_err = base.with_suffix(".err").read_text(encoding="utf-8").strip()
            if binary.exists():
                binary.unlink()
            build = build_with(hy, binary, flags)
            detail = ""
            good = True
            if build.returncode != 1:
                good = False
                detail += f"exit code expected 1 (compile error), got {build.returncode}\n"
            if expected_err not in build.stderr:
                good = False
                detail += f"stderr should contain {expected_err!r}, got {build.stderr!r}\n"
            if binary.exists():
                good = False
                detail += "compiler wrote an output binary for a rejected program\n"
            res.check(name, good, detail)
        else:
            res.check(name, False, "missing .out or .err for tests/x64/ffi fixture")

    # --- DSO metadata: SONAME -> DT_NEEDED, library dir -> DT_RUNPATH,
    # imported symbols present in .dynsym with JUMP_SLOT relocations ---
    meta_bin = tmp / "ffi_dso_meta.bin"
    p = build_with(ffi_dir / "ffi_dso.hydro", meta_bin, fixture_flags(ffi_dir / "ffi_dso.hydro"))
    if p.returncode != 0 or not meta_bin.exists():
        res.check("ffi/dso-elf-metadata", False, f"build failed: {p.stderr}")
    else:
        problems, info = parse_dynamic_x64_elf(meta_bin)
        want_needed = ["libhffi_dso.so", "libc.so.6", "libm.so.6"]
        if info["needed"] != want_needed:
            problems.append(f"DT_NEEDED {info['needed']!r} (expected {want_needed!r})")
        if info["runpath"] != str(ffi_dir):
            problems.append(f"DT_RUNPATH {info['runpath']!r} (expected {str(ffi_dir)!r})")
        want_symbols = [
            "hf_add", "hf_big", "hf_greeting", "hf_is_even", "hf_lowzero", "hf_mix",
            "hf_mix_stack", "hf_neg", "hf_noop", "hf_null_cstr", "hf_scale", "hf_strlen",
            "hf_sum6", "hf_sum10", "hf_sum9d", "hf_truthy", "hf_umul",
        ]
        missing = [s for s in want_symbols if s not in info["symbols"]]
        if missing:
            problems.append(f".dynsym imports missing {missing!r}")
        res.check("ffi/dso-elf-metadata", not problems, "; ".join(problems))

    # --- --ffi-abi precedence: --include header prototype (s32/u32/s64/...)
    # > builtin table > raw default; CLI --ffi-abi overrides the header ---
    ov_hy = ffi_dir / "ffi_override.hydro"
    raw_expected = "neg=4294967289\nadd=4294967279\n"
    raw_bin = tmp / "ffi_raw_abi.bin"
    check_run(
        "ffi/raw-default-abi",
        build_with(ov_hy, raw_bin, ["--include", "stdlib.h", "--link", str(dso)]),
        raw_bin,
        raw_expected,
    )
    s32_bin = tmp / "ffi_s32_abi.bin"
    check_run(
        "ffi/ffi-abi-s32-override",
        build_with(
            ov_hy,
            s32_bin,
            ["--include", "stdlib.h", "--link", str(dso),
             "--ffi-abi", "hf_neg=s32", "--ffi-abi", "hf_add=s32"],
        ),
        s32_bin,
        "neg=-7\nadd=-17\n",
    )

    # --- --link standard mapping: m -> libm.so.6 (deduped with the default
    # libc.so.6/libm.so.6 entries) ---
    math_bin = tmp / "ffi_link_m.bin"
    check_run(
        "ffi/link-m-mapping",
        build_with(X64_DIR / "ffi_float.hydro", math_bin, ["--include", "math.h", "--link", "m"]),
        math_bin,
        (X64_DIR / "ffi_float.out").read_text(encoding="utf-8"),
    )

    # --- DT_RUNPATH makes the DSO discoverable from an unrelated cwd ---
    other_cwd = tmp / "ffi_other_cwd"
    other_cwd.mkdir(exist_ok=True)
    cwd_bin = tmp / "ffi_dso_cwd.bin"
    check_run(
        "ffi/dso-run-from-other-cwd",
        build_with(ffi_dir / "ffi_dso.hydro", cwd_bin, fixture_flags(ffi_dir / "ffi_dso.hydro")),
        cwd_bin,
        (ffi_dir / "ffi_dso.out").read_text(encoding="utf-8"),
        cwd=other_cwd,
    )

    # --- no-SONAME DSO: DT_NEEDED falls back to the file basename, RUNPATH
    # is still added ---
    noso_bin = tmp / "ffi_nosoname.bin"
    p = build_with(
        ov_hy,
        noso_bin,
        ["--include", "stdlib.h", "--link", str(noso_dso),
         "--ffi-abi", "hf_neg=s32", "--ffi-abi", "hf_add=s32"],
    )
    if p.returncode != 0 or not noso_bin.exists():
        res.check("ffi/dso-no-soname-fallback", False, f"build failed: {p.stderr}")
    else:
        problems, info = parse_dynamic_x64_elf(noso_bin)
        if info["needed"][:1] != ["libhffi_dso_nosoname.so"]:
            problems.append(f"DT_NEEDED {info['needed']!r} lacks basename fallback")
        if info["runpath"] != str(ffi_dir):
            problems.append(f"DT_RUNPATH {info['runpath']!r} (expected {str(ffi_dir)!r})")
        if dynamic_runtime_ok and not problems:
            proc = run_bin(noso_bin)
            if proc.returncode != 0 or proc.stdout != "neg=-7\nadd=-17\n" or proc.stderr.strip():
                problems.append(
                    f"run failed: exit={proc.returncode} stdout={proc.stdout!r} "
                    f"stderr={proc.stderr!r}"
                )
        res.check("ffi/dso-no-soname-fallback", not problems, "; ".join(problems))

    # --- negative library / header diagnostics (compile errors, exit 1) ---
    probe_hy = ffi_dir / "ffi_dso.hydro"
    neg_cases = [
        ("ffi/missing-library",
         ["--include", str(hdr), "--link", "-lnope_hffi"],
         "x64 backend: native FFI: cannot find library '-lnope_hffi'"),
        ("ffi/static-archive-rejected",
         ["--include", str(hdr), "--link", str(ffi_dir / "fake.a")],
         "static library"),
        ("ffi/include-required",
         ["--link", str(dso)],
         "requires at least one header"),
    ]
    for name, args, needle in neg_cases:
        out_bin = tmp / (name.replace("/", "_") + ".bin")
        if out_bin.exists():
            out_bin.unlink()
        p = build_with(probe_hy, out_bin, args)
        detail = ""
        good = True
        if p.returncode != 1:
            good = False
            detail += f"exit code expected 1, got {p.returncode}\n"
        if needle not in p.stderr:
            good = False
            detail += f"stderr should contain {needle!r}, got {p.stderr!r}\n"
        if out_bin.exists():
            good = False
            detail += "compiler wrote an output binary for a rejected program\n"
        res.check(name, good, detail)

    # --- explicit ABI validation across targets ---
    # "C" and the target's native alias are accepted: "aapcs64" on
    # aarch64-linux is covered by tests/run/ffi_abi_aapcs64.hydro and "sysv" on
    # x86_64-linux by tests/x64/ffi/ffi_sysv_alias.hydro. Cross-ABI calls are not
    # implemented: sysv is rejected for aarch64-linux, aapcs64/win64 for
    # x86_64-linux (tests/x64/ffi/ffi_abi_aapcs64_rejected.hydro), and win64 is
    # rejected everywhere.
    abi_cases = [
        ("ffi/abi-sysv-rejected-aarch64", "aarch64-linux",
         'extern "sysv" fn abs(x: Int) -> Int;\n\nfn main() {\n    println("{}", abs(-1))\n}\n',
         'extern "sysv" ABI is not supported for the aarch64-linux target'),
        ("ffi/abi-win64-rejected-aarch64", "aarch64-linux",
         'extern "win64" fn abs(x: Int) -> Int;\n\nfn main() {\n    println("{}", abs(-1))\n}\n',
         'extern "win64" ABI is not supported yet'),
        ("ffi/abi-win64-rejected-x64", TARGET,
         'extern "win64" fn abs(x: Int) -> Int;\n\nfn main() {\n    println("{}", abs(-1))\n}\n',
         'extern "win64" ABI is not supported yet'),
    ]
    for name, tgt, src, needle in abi_cases:
        src_path = tmp / (name.replace("/", "_") + ".hydro")
        src_path.write_text(src, encoding="utf-8")
        out_bin = tmp / (name.replace("/", "_") + ".bin")
        if out_bin.exists():
            out_bin.unlink()
        p = run_cmd(
            [str(HYDROGEN), "build", str(src_path), f"--target={tgt}", "-o", str(out_bin)],
            cwd=tmp,
            env=minimal_env(),
        )
        res.check(
            name,
            p.returncode == 1 and needle in p.stderr and not out_bin.exists(),
            f"exit={p.returncode} stderr={p.stderr!r}",
        )



def test_cli(res: Results, tmp: pathlib.Path, qemu: Optional[str]) -> None:
    hello = X64_DIR / "hello.hydro"
    hello_out = hello.with_suffix(".out").read_text(encoding="utf-8")
    env = minimal_env()
    on_x86_host = host_is_x86_64()

    # --- build with each x86-64 alias (both --target=X and --target X) ---
    for i, alias in enumerate(("x86_64", "x86-64", "x64", "x86_64-linux")):
        out = tmp / f"alias_{i}.bin"
        flag = [f"--target={alias}"] if i % 2 == 0 else ["--target", alias]
        p = run_cmd([str(HYDROGEN), "build", str(hello), *flag, "-o", str(out)], cwd=tmp, env=env)
        ok = p.returncode == 0
        why = "" if ok else p.stderr
        if ok:
            info = inspect_elf(out)
            if not (info.ok and info.e_machine == EM_X86_64 and info.e_type == ET_EXEC):
                ok = False
                why = f"alias {alias}: not an x86-64 ET_EXEC (e_machine={info.e_machine})"
        res.check(f"cli/target-alias-{alias}", ok, why)

    # --- auto/host select the host architecture ---
    for i, alias in enumerate(("auto", "host")):
        out = tmp / f"target_{i}.bin"
        p = run_cmd([str(HYDROGEN), "build", str(hello), f"--target={alias}", "-o", str(out)],
                    cwd=tmp, env=env)
        ok = p.returncode == 0
        why = "" if ok else p.stderr
        if ok:
            info = inspect_elf(out)
            want = EM_X86_64 if on_x86_host else EM_AARCH64
            if not (info.ok and info.e_machine == want):
                ok = False
                why = f"--target={alias}: e_machine={info.e_machine}, expected {want} for this host"
        res.check(f"cli/target-{alias}-host-default", ok, why)

    # --- default target (no --target) matches the host architecture ---
    out = tmp / "default.bin"
    p = run_cmd([str(HYDROGEN), "build", str(hello), "-o", str(out)], cwd=tmp, env=env)
    ok = p.returncode == 0
    why = "" if ok else p.stderr
    if ok:
        info = inspect_elf(out)
        want = EM_X86_64 if on_x86_host else EM_AARCH64
        if not (info.ok and info.e_machine == want):
            ok = False
            why = f"default target: e_machine={info.e_machine}, expected {want} for this host"
    res.check("cli/default-target-is-host", ok, why)

    # --- unknown / missing target values are rejected clearly ---
    p = run_cmd([str(HYDROGEN), "build", str(hello), "--target=not-a-real-target", "-o",
                 str(tmp / "bogus.bin")], cwd=tmp, env=env)
    res.check(
        "cli/unknown-target-rejected",
        p.returncode != 0 and "unknown target" in p.stderr and "not-a-real-target" in p.stderr,
        f"exit={p.returncode} stderr={p.stderr!r}",
    )
    p = run_cmd([str(HYDROGEN), "build", str(hello), "-o", str(tmp / "bogus2.bin"), "--target"],
                cwd=tmp, env=env)
    res.check(
        "cli/missing-target-value-rejected",
        p.returncode != 0 and "--target requires a value" in p.stderr,
        f"exit={p.returncode} stderr={p.stderr!r}",
    )
    p = run_cmd([str(HYDROGEN), "run", str(hello), "--target=riscv64"], cwd=tmp, env=env)
    res.check(
        "cli/unknown-target-run-rejected",
        p.returncode != 0 and "unknown target" in p.stderr,
        f"exit={p.returncode} stderr={p.stderr!r}",
    )

    # --- check is target-independent and accepts --target harmlessly ---
    p = run_cmd([str(HYDROGEN), "check", str(hello), f"--target={TARGET}"], cwd=tmp, env=env)
    res.check(
        "cli/check-accepts-target",
        p.returncode == 0 and "ok:" in p.stdout,
        f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
    )

    # --- x64 test mode: test blocks run in worker threads and panics are
    # captured per test; output format and exit codes match the ARM64 runner ---
    test_env = minimal_env()
    if not on_x86_host:
        test_env["HYDROGEN_QEMU"] = qemu or ""
    blocks = X64_DIR / "test_blocks"

    p = run_cmd([str(HYDROGEN), "test", str(hello), f"--target={TARGET}"], cwd=tmp,
                env=test_env)
    res.check(
        "cli/x64-test-mode-no-tests",
        p.returncode == 0 and "no tests found" in p.stdout
        and "all test files passed" in p.stdout and p.stderr == "",
        f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
    )

    p = run_cmd([str(HYDROGEN), "test", str(blocks / "core.hydro"), f"--target={TARGET}"],
                cwd=tmp, env=test_env)
    res.check(
        "cli/x64-test-mode-pass",
        p.returncode == 0
        and "test addition ... ok" in p.stdout
        and "4 passed, 0 failed" in p.stdout
        and "all test files passed" in p.stdout
        and p.stderr == "",
        f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
    )

    p = run_cmd([str(HYDROGEN), "test", str(blocks / "fail.hydro"), f"--target={TARGET}"],
                cwd=tmp, env=test_env)
    res.check(
        "cli/x64-test-mode-failure-capture",
        p.returncode != 0 and "test good ... ok" in p.stdout
        and "1 passed, 1 failed" in p.stdout
        and "test bad ... FAILED: assertion failed" in p.stderr,
        f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
    )

    p = run_cmd([str(HYDROGEN), "test", str(blocks / "panic.hydro"), f"--target={TARGET}"],
                cwd=tmp, env=test_env)
    res.check(
        "cli/x64-test-mode-panic-capture",
        p.returncode != 0 and "test fine ... ok" in p.stdout
        and "1 passed, 1 failed" in p.stdout
        and "test boom ... FAILED: worker boom" in p.stderr,
        f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
    )

    p = run_cmd([str(HYDROGEN), "test", str(blocks / "empty.hydro"), f"--target={TARGET}"],
                cwd=tmp, env=test_env)
    res.check(
        "cli/x64-test-mode-empty-file",
        p.returncode == 0 and "no tests found" in p.stdout
        and "all test files passed" in p.stdout and p.stderr == "",
        f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
    )

    # --- run: direct on x86-64 hosts, via $HYDROGEN_QEMU on cross hosts ---
    # This branch contributes 1 check on x86-64 (direct run) vs 3 on
    # AArch64+qemu (missing-qemu error, qemu run, bad-qemu error), which is
    # the 305 vs 307 total difference noted in the module docstring.
    if on_x86_host:
        p = run_cmd([str(HYDROGEN), "run", str(hello), f"--target={TARGET}"], cwd=tmp,
                    env=minimal_env())
        res.check(
            "cli/run-x64-direct-on-x86-host",
            p.returncode == 0 and p.stdout == hello_out and p.stderr == "",
            f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
        )
    else:
        p = run_cmd([str(HYDROGEN), "run", str(hello), f"--target={TARGET}"], cwd=tmp,
                    env=minimal_env())
        res.check(
            "cli/run-cross-without-qemu-errors",
            p.returncode != 0 and "HYDROGEN_QEMU" in p.stderr
            and "cannot run an x86_64-linux binary" in p.stderr,
            f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
        )
        if qemu:
            p = run_cmd(
                [str(HYDROGEN), "run", str(hello), f"--target={TARGET}"],
                cwd=tmp,
                env=minimal_env({"HYDROGEN_QEMU": qemu}),
            )
            res.check(
                "cli/run-cross-with-qemu",
                p.returncode == 0 and p.stdout == hello_out and p.stderr == "",
                f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
            )
            p = run_cmd(
                [str(HYDROGEN), "run", str(hello), f"--target={TARGET}"],
                cwd=tmp,
                env=minimal_env({"HYDROGEN_QEMU": str(tmp / "no-such-qemu")}),
            )
            res.check(
                "cli/run-cross-bad-qemu-errors",
                p.returncode != 0 and "no-such-qemu" in p.stderr,
                f"exit={p.returncode} stderr={p.stderr!r}",
            )

    # --- args(): real process arguments reach the x64 binary ---
    args_hy = X64_DIR / "args.hydro"
    args_bin = tmp / "args.bin"
    p = run_cmd(
        [str(HYDROGEN), "build", str(args_hy), f"--target={TARGET}", "-o", str(args_bin)],
        cwd=tmp,
        env=env,
    )
    if p.returncode != 0 or not args_bin.exists():
        res.check("cli/args-with-arguments", False, f"build failed (exit {p.returncode}): {p.stderr}")
    else:
        argv = ["alpha", "beta gamma", ""]
        cmd = ([qemu] if qemu else []) + [str(args_bin)] + argv
        proc = run_cmd(cmd, cwd=tmp, env=minimal_env(), timeout=30)
        expected_args = args_prog_output(argv)
        res.check(
            "cli/args-with-arguments",
            proc.returncode == 0 and proc.stdout == expected_args and proc.stderr == "",
            f"exit={proc.returncode} stdout={proc.stdout!r} expected={expected_args!r} "
            f"stderr={proc.stderr!r}",
        )

    # --- run ... -- a b forwards program arguments (via qemu on cross hosts) ---
    run_argv = ["alpha", "beta gamma"]
    expected_run = args_prog_output(run_argv)
    run_env = minimal_env() if on_x86_host else minimal_env({"HYDROGEN_QEMU": qemu or ""})
    p = run_cmd(
        [str(HYDROGEN), "run", str(args_hy), f"--target={TARGET}", "--", *run_argv],
        cwd=tmp,
        env=run_env,
        timeout=30,
    )
    res.check(
        "cli/run-with-program-args",
        p.returncode == 0 and p.stdout == expected_run and p.stderr == "",
        f"exit={p.returncode} stdout={p.stdout!r} expected={expected_run!r} stderr={p.stderr!r}",
    )


def test_windows_systems_reject(res: Results, tmp: pathlib.Path) -> None:
    """The remaining systems L0 slices that stay Linux-only keep clear upfront
    whole-program rejects on x86_64-windows (and must not write an output
    binary): atomics/Ordering, array patterns, Set<T>, no_std-style hooks.
    W5 enabled unsafe/raw pointers/volatile/layout/repr on Windows (covered by
    test_windows_systems_builds below)."""
    env = minimal_env()
    msg_atomic = "atomic types/memory ordering are not supported by the x86_64-windows target yet"
    msg_array = "array patterns are not supported by the x86_64-windows target yet"
    msg_set = "Set<T> is not supported by the x86_64-windows target yet"
    msg_hooks = ("no_std-style system hooks (panic handler, global allocator, "
                 "raw_alloc/raw_free) are not supported by the x86_64-windows target yet")
    cases = [
        ("windows-target-reject-atomics", "systems_atomic_widths.hydro", msg_atomic),
        ("windows-target-reject-array-patterns", "array_patterns_match.hydro", msg_array),
        ("windows-target-reject-set", "set_basics.hydro", msg_set),
        ("windows-target-reject-panic-handler", "systems_panic_handler.hydro", msg_hooks),
        ("windows-target-reject-raw-alloc", "systems_raw_alloc.hydro", msg_hooks),
    ]
    for name, fixture, needle in cases:
        out = tmp / f"{name}.exe"
        if out.exists():
            out.unlink()
        p = run_cmd(
            [str(HYDROGEN), "build", str(X64_DIR / fixture), "--target=x86_64-windows",
             "-o", str(out)],
            cwd=tmp,
            env=env,
        )
        res.check(
            name,
            p.returncode == 1 and needle in p.stderr and not out.exists(),
            f"exit={p.returncode} stderr={p.stderr!r} wrote_binary={out.exists()}",
        )


def test_windows_systems_builds(res: Results, tmp: pathlib.Path) -> None:
    """W5: unsafe/raw pointers/volatile/layout/repr build (and run) on
    x86_64-windows; the pure-language pointer/layout fixtures verified on real
    Windows via remote_run --suite x64 must build here as PE32+ images."""
    env = minimal_env()
    cases = [
        "systems_raw_ptr_basic.hydro",
        "systems_raw_ptr_layout.hydro",
        "systems_ptr_generics.hydro",
        "systems_ptr_repr_edges.hydro",
        "systems_repr_dyn.hydro",
        "systems_volatile.hydro",
        "systems_layout_queries.hydro",
    ]
    for fixture in cases:
        name = "windows-target-systems-" + fixture[:-3]
        out = tmp / f"{name}.exe"
        if out.exists():
            out.unlink()
        p = run_cmd(
            [str(HYDROGEN), "build", str(X64_DIR / fixture), "--target=x86_64-windows",
             "-o", str(out)],
            cwd=tmp,
            env=env,
        )
        ok = p.returncode == 0 and out.exists() and out.read_bytes()[:2] == b"MZ"
        res.check(name, ok,
                  f"exit={p.returncode} stderr={p.stderr!r} wrote_binary={out.exists()}")


def test_windows_w2_builds(res: Results, tmp: pathlib.Path) -> None:
    """W2 threads / Channel / JoinHandle and test mode build for the
    x86_64-windows target (PE32+ output, no extra toolchain); sync primitives
    stay clearly rejected."""
    env = minimal_env()
    cases = [
        ("windows-target-w2-thread-handle", "thread_handle.hydro", []),
        ("windows-target-w2-channel", "channel_basic.hydro", []),
        ("windows-target-w2-worker-panic", "thread_panic_join.hydro", []),
        ("windows-target-w2-bounded-channel", "bounded_channel_multi.hydro", []),
        ("windows-target-test-mode", "test_blocks/core.hydro", ["--test-mode"]),
    ]
    for name, fixture, flags in cases:
        out = tmp / f"{name}.exe"
        if out.exists():
            out.unlink()
        p = run_cmd(
            [str(HYDROGEN), "build", str(X64_DIR / fixture), "--target=x86_64-windows",
             "-o", str(out), *flags],
            cwd=tmp,
            env=env,
        )
        ok = p.returncode == 0 and out.exists() and out.read_bytes()[:2] == b"MZ"
        res.check(name, ok, f"exit={p.returncode} stderr={p.stderr!r} wrote_binary={out.exists()}")
    out = tmp / "windows-target-reject-sync.exe"
    if out.exists():
        out.unlink()
    p = run_cmd(
        [str(HYDROGEN), "build", str(X64_DIR / "sync_mutex_counter.hydro"),
         "--target=x86_64-windows", "-o", str(out)],
        cwd=tmp,
        env=env,
    )
    res.check(
        "windows-target-reject-sync",
        p.returncode == 1
        and "not supported by the x86_64-windows target yet" in p.stderr
        and not out.exists(),
        f"exit={p.returncode} stderr={p.stderr!r} wrote_binary={out.exists()}",
    )


def test_windows_w3_builds(res: Results, tmp: pathlib.Path) -> None:
    """W3 TCP/DNS/IPv6 builtins build for the x86_64-windows target (PE32+
    output with WS2_32 Winsock imports; no planned-for-W3 rejection left)."""
    env = minimal_env()
    cases = [
        ("windows-target-w3-tcp", "tcp.hydro"),
        ("windows-target-w3-tcp-loopback", "tcp_loopback.hydro"),
        ("windows-target-w3-tcp-bulk", "tcp_bulk.hydro"),
        ("windows-target-w3-tcp-errors", "tcp_errors.hydro"),
        ("windows-target-w3-tcp-peer-closed", "tcp_peer_closed.hydro"),
        ("windows-target-w3-tcp-numeric-hosts", "tcp_numeric_hosts.hydro"),
    ]
    for name, fixture in cases:
        out = tmp / f"{name}.exe"
        if out.exists():
            out.unlink()
        p = run_cmd(
            [str(HYDROGEN), "build", str(X64_DIR / fixture), "--target=x86_64-windows",
             "-o", str(out)],
            cwd=tmp,
            env=env,
        )
        data = out.read_bytes() if out.exists() else b""
        ok = (p.returncode == 0 and data[:2] == b"MZ"
              and b"WS2_32.dll" in data and b"getaddrinfo" in data
              and b"WSAGetLastError" in data and b"connect" in data)
        res.check(name, ok, f"exit={p.returncode} stderr={p.stderr!r} wrote_binary={out.exists()}")



def test_windows_ffi_builds(res: Results, tmp: pathlib.Path) -> None:
    """W4: extern "C" FFI builds a PE32+ image for x86_64-windows. The PE
    imports the four KERNEL32 dynamic-loader entry points (GetModuleHandleW/
    LoadLibraryW/GetProcAddress/FreeLibrary), embeds the linked DLL names in
    UTF-16LE and the resolved symbol names, and enters through the
    h_win_ffi_entry wrapper. Non-FFI PEs keep the exact W0-W2 import table
    (no dynamic-loader imports). Remaining diagnostics (--include required,
    ELF --link values, variadic prototypes) stay clear; the FFI PEs are
    executed on real Windows by tests/windows/run_windows_tests.py --host."""
    env = minimal_env()
    loader_names = [b"GetModuleHandleW\x00", b"LoadLibraryW\x00",
                    b"GetProcAddress\x00", b"FreeLibrary\x00"]
    wide_crt = "ucrtbase.dll".encode("utf-16le")

    def flags_of(hy: pathlib.Path) -> list[str]:
        flags_file = hy.with_suffix(".flags")
        return shlex.split(flags_file.read_text(encoding="utf-8")) if flags_file.exists() else []

    cases = [
        ("windows-target-ffi-extern", X64_DIR / "extern.hydro", [b"abs\x00"]),
        ("windows-target-ffi-float", X64_DIR / "ffi_float.hydro", [b"sin\x00", b"fma\x00"]),
        ("windows-target-ffi-link-name", X64_DIR / "ffi_link_name.hydro", [b"strlen\x00", b"atoi\x00"]),
        ("windows-target-ffi-abi-override", X64_DIR / "ffi_abi_override.hydro", [b"atoi\x00"]),
        ("windows-target-ffi-string", X64_DIR / "ffi_string.hydro", [b"getenv\x00", b"strerror\x00"]),
    ]
    for name, hy, symbols in cases:
        out = tmp / f"{name}.exe"
        if out.exists():
            out.unlink()
        p = run_cmd(
            [str(HYDROGEN), "build", str(hy), "--target=x86_64-windows",
             "-o", str(out), *flags_of(hy)],
            cwd=tmp,
            env=env,
        )
        ok = p.returncode == 0 and out.exists() and out.read_bytes()[:2] == b"MZ"
        detail = f"exit={p.returncode} stderr={p.stderr!r} wrote_binary={out.exists()}"
        if ok:
            data = out.read_bytes()
            missing = [n for n in loader_names + [wide_crt] + symbols if n not in data]
            ok = not missing
            detail = f"missing={missing}"
        res.check(name, ok, detail)

    # Non-FFI builds must not gain the FFI-only imports (PE unchanged).
    plain = tmp / "windows-target-nonffi-imports.exe"
    if plain.exists():
        plain.unlink()
    p = run_cmd(
        [str(HYDROGEN), "build", str(X64_DIR / "hello.hydro"), "--target=x86_64-windows",
         "-o", str(plain)],
        cwd=tmp,
        env=env,
    )
    ok = p.returncode == 0 and plain.exists() and plain.read_bytes()[:2] == b"MZ"
    detail = f"exit={p.returncode} stderr={p.stderr!r}"
    if ok:
        data = plain.read_bytes()
        leaked = [n for n in loader_names if n in data]
        ok = not leaked and b"LoadLibraryW" not in data
        detail = f"ffi_loader_imports_in_plain_pe={leaked}"
    res.check("windows-target-nonffi-imports-unchanged", ok, detail)

    # --include is still required for extern declarations.
    inc_hy = tmp / "win_ffi_include_required.hydro"
    inc_hy.write_text('extern "C" fn abs(x: Int) -> Int;\n\nfn main() {\n'
                      '    println("{}", abs(-1))\n}\n', encoding="utf-8")
    inc_out = tmp / "win_ffi_include_required.exe"
    if inc_out.exists():
        inc_out.unlink()
    p = run_cmd(
        [str(HYDROGEN), "build", str(inc_hy), "--target=x86_64-windows", "-o", str(inc_out)],
        cwd=tmp,
        env=env,
    )
    res.check(
        "windows-target-ffi-include-required",
        p.returncode == 1 and "requires at least one header" in p.stderr
        and not inc_out.exists(),
        f"exit={p.returncode} stderr={p.stderr!r} wrote_binary={inc_out.exists()}",
    )

    # ELF/static --link values are rejected for the Windows target.
    elf_out = tmp / "win_ffi_elf_link.exe"
    if elf_out.exists():
        elf_out.unlink()
    p = run_cmd(
        [str(HYDROGEN), "build", str(X64_DIR / "extern.hydro"), "--target=x86_64-windows",
         "--include", "stdlib.h", "--link", "libc.so.6", "-o", str(elf_out)],
        cwd=tmp,
        env=env,
    )
    res.check(
        "windows-target-ffi-elf-link-rejected",
        p.returncode == 1
        and "cannot use --link 'libc.so.6' for the x86_64-windows target" in p.stderr
        and not elf_out.exists(),
        f"exit={p.returncode} stderr={p.stderr!r} wrote_binary={elf_out.exists()}",
    )

    # Variadic C prototypes are rejected on Windows (no Win64 varargs ABI).
    var_h = tmp / "win_ffi_variadic.h"
    var_h.write_text("int snprintf(char *buf, unsigned long long n, const char *fmt, ...);\n",
                     encoding="utf-8")
    var_hy = tmp / "win_ffi_variadic.hydro"
    var_hy.write_text(
        'extern "C" fn snprintf(buf: Int, n: Int, fmt: String) -> Int;\n\n'
        'fn main() {\n    println("{}", snprintf(0, 0, "x"))\n}\n',
        encoding="utf-8")
    var_out = tmp / "win_ffi_variadic.exe"
    if var_out.exists():
        var_out.unlink()
    p = run_cmd(
        [str(HYDROGEN), "build", str(var_hy), "--target=x86_64-windows",
         "--include", str(var_h), "-o", str(var_out)],
        cwd=tmp,
        env=env,
    )
    res.check(
        "windows-target-ffi-variadic-rejected",
        p.returncode == 1
        and "variadic C functions are not supported by the x86_64-windows target" in p.stderr
        and not var_out.exists(),
        f"exit={p.returncode} stderr={p.stderr!r} wrote_binary={var_out.exists()}",
    )


def main(argv: list[str]) -> int:
    qemu_arg = None
    i = 0
    while i < len(argv):
        if argv[i] == "--qemu" and i + 1 < len(argv):
            qemu_arg = argv[i + 1]
            i += 2
        elif argv[i] in ("-h", "--help"):
            print(__doc__)
            return 0
        else:
            print(f"usage: {sys.argv[0]} [--qemu PATH]", file=sys.stderr)
            return 2
    if not HYDROGEN.exists():
        print(f"error: compiler binary not found at {HYDROGEN}; run 'make' first", file=sys.stderr)
        return 2
    if not host_is_x86_64():
        qemu = find_qemu(qemu_arg)
        if not qemu:
            print(
                "error: no x86-64 user-mode emulator found; set QEMU_X86_64 or install "
                "qemu-x86_64-static (looked at $QEMU_X86_64, "
                + ", ".join(QEMU_FALLBACKS)
                + ", and PATH)",
                file=sys.stderr,
            )
            return 2
    else:
        # Native execution is possible; still prefer an emulator when present
        # so the same code path is exercised on both host architectures.
        qemu = find_qemu(qemu_arg)
    print(f"host: {platform.machine()}  target: {TARGET}  qemu: {qemu or '(direct execution)'}")
    res = Results()
    with tempfile.TemporaryDirectory(prefix="hydrogen-x64-tests-") as tmpdir:
        tmp = pathlib.Path(tmpdir)
        test_positive(res, tmp, qemu)
        test_ffi(res, tmp, qemu)
        test_unsupported(res, tmp)
        test_cli(res, tmp, qemu)
        test_windows_systems_reject(res, tmp)
        test_windows_systems_builds(res, tmp)
        test_windows_w2_builds(res, tmp)
        test_windows_w3_builds(res, tmp)
        test_windows_ffi_builds(res, tmp)
    return res.summary()


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
