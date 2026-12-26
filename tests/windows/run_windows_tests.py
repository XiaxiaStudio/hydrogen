#!/usr/bin/env python3
"""Local structural tests for the x86_64-windows (PE64) target, plus optional
execution of the tests/windows fixtures on a real Windows SSH host.

Local checks (no Windows needed):
  * builds every tests/windows/*.hydro fixture with
        build/hydrogen build <file.hydro> --target=x86_64-windows -o <file>.exe
    and parses the produced PE32+ image independently (headers, sections,
    import directory / ILT / IAT / hint-name entries, KERNEL32 + SHELL32 +
    WS2_32 functions, 8-byte `FF 25 rel32` stubs and their IAT targets, the h_entry
    instruction sequence and its ExitProcess call, no relocations/ASLR
    bits, ...); W4 FFI fixtures (tests/windows/ffi/) use .flags for
    --include/--link/--ffi-abi, additionally import the four KERNEL32
    dynamic-loader functions (GetModuleHandleW/LoadLibraryW/GetProcAddress/
    FreeLibrary), enter through the h_win_ffi_entry wrapper and carry the
    UTF-16 DLL names plus "FFI: ..." panic messages in .data; fixtures with a
    .err and no .out are compile-fail checks (no output binary);
  * CLI surface: --target aliases and default `<name>.exe` output, the
    `x86_64-linux` ELF target still produces an ELF, `run`/`test` diagnostics
    for Windows targets, W1 builtins building for Windows (args/env/stdin/
    files/time/clock/exec), W2 threads/Channel/JoinHandle/test-mode builds
    (`hydrogen build --test-mode`), W3 Winsock TCP/DNS/IPv6 builds, W4
    extern "C" FFI builds through KERNEL32 (explicit --include/--link), W5
    pure-H Windows gfx backend fixtures (`tests/windows/gfx/`: win32_selftest
    golden + hardware_probe; UTF-16LE kernel32/user32/gdi32/winmm/ucrtbase DLL
    names in .data and no X11.dll/asound.dll leakage), sync rejections staying
    clear, unknown-target help;
  * compiles and runs tests/tools/x64_pe_test.cpp (buildPe64 unit test:
    fixups, stubs, DIR64 relocation path, RIP-relative movAbs, error paths).

With --host HOST (or $HYDROGEN_SSH_HOST) the fixtures are additionally built
locally and executed on that Windows host through tests/tools/remote_run.py
(stdout bytes / exit code / stderr golden comparison), including the 196608
byte large.hydro output (expected bytes generated here, compared via
remote_run.py --expect-out-file) and the W5 `windows/gfx-hardware-probe` check
(CreateWindowExW/DIB present/poll and WinMM waveOut open/write/drain report;
SSH Session 0 cannot verify visible windows or audible output).  W1 fixtures
pass .args/.in files through remote_run.py (args: MS C runtime quoting; stdin:
redirected file).

Usage:
  python3 tests/windows/run_windows_tests.py
  python3 tests/windows/run_windows_tests.py --host win
  python3 tests/windows/run_windows_tests.py --host win --filter 'hello|pure'

Requires: build/hydrogen (run `make` first), python3, a C++20 compiler for the
unit test, ssh/scp for --host.  Exits non-zero if any check fails.
"""
from __future__ import annotations

import argparse
import os
import pathlib
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
from typing import Optional

ROOT = pathlib.Path(__file__).resolve().parents[2]
HERE = pathlib.Path(__file__).resolve().parent
HYDROGEN = pathlib.Path(os.environ.get("HYDROGEN_BIN", str(ROOT / "build" / "hydrogen")))
REMOTE_RUN = ROOT / "tests" / "tools" / "remote_run.py"
TARGET = "x86_64-windows"

FIXTURES = [
    "hello", "panic", "assert", "exit_code", "eprintln", "utf8", "empty", "pure", "large",
    "json", "args", "env", "stdin", "files", "time", "clock", "exec",
    "threads", "channel", "bounded_blocking", "worker_panic", "channel_closed_panic",
    "testmode_pass", "testmode_mixed", "testmode_empty",
    "tcp", "tcp_bulk", "tcp_peer_closed", "tcp_errors", "tcp_numeric_hosts",
    "tcp_localhost", "tcp_repeated_connect",
    "ffi/crt_basic", "ffi/crt_math", "ffi/link_name", "ffi/abi_override",
    "ffi/cstr_null", "ffi/bool_ret", "ffi/bool_arg", "ffi/kernel32_stack", "ffi/link_path",
    "ffi/missing_symbol", "ffi/missing_library",
    "ffi/abi_sysv", "ffi/abi_aapcs64", "ffi/abi_win64", "ffi/variadic",
    "ffi/link_so", "ffi/link_bad_path", "ffi/include_required", "ffi/bad_sig",
    "gfx/win32_selftest", "gfx/hardware_probe",
]
GOLDEN_FIXTURES = [
    "hello", "panic", "assert", "exit_code", "eprintln", "utf8", "empty", "pure",
    "json", "args", "env", "stdin", "files", "time", "clock", "exec",
    "threads", "channel", "bounded_blocking", "worker_panic", "channel_closed_panic",
    "testmode_pass", "testmode_mixed", "testmode_empty",
    "tcp", "tcp_bulk", "tcp_peer_closed", "tcp_errors", "tcp_numeric_hosts",
    "tcp_localhost", "tcp_repeated_connect",
    "ffi/crt_basic", "ffi/crt_math", "ffi/link_name", "ffi/abi_override",
    "ffi/cstr_null", "ffi/bool_ret", "ffi/bool_arg", "ffi/kernel32_stack", "ffi/link_path",
    "ffi/missing_symbol", "ffi/missing_library",
    "gfx/win32_selftest",
]
# W4 FFI builds: the ffi/ golden fixtures plus every gfx/ fixture (the pure-H
# Win32 backend is compiled through the FFI runtime; hardware_probe is built
# locally and probed on the real host, win32_selftest also has a golden).
FFI_FIXTURES = ([n for n in FIXTURES if n.startswith("ffi/") and n in GOLDEN_FIXTURES] +
                [n for n in FIXTURES if n.startswith("gfx/")])
# Compile-fail fixtures: tests/windows/ffi/NAME.hydro with NAME.err and no
# NAME.out (built locally only, must exit 1 with the diagnostic and no binary).
FFI_REJECT_FIXTURES = [n for n in FIXTURES if n.startswith("ffi/") and n not in GOLDEN_FIXTURES]
# Built with `hydrogen build --test-mode` (the test-block runner is the program).
TESTMODE_FIXTURES = ["testmode_pass", "testmode_mixed", "testmode_empty"]
LARGE_BODY = b"0123456789abcdef" * 12288  # matches tests/windows/large.hydro

KERNEL32_IMPORTS = [
    "ExitProcess", "WriteFile", "GetStdHandle", "VirtualAlloc",
    "VirtualFree",
    "ReadFile", "CreateFileW", "CloseHandle", "GetFileAttributesW",
    "GetCommandLineW", "LocalFree", "WideCharToMultiByte",
    "MultiByteToWideChar", "GetEnvironmentVariableW",
    "GetSystemTimeAsFileTime", "QueryPerformanceCounter",
    "QueryPerformanceFrequency", "Sleep", "CreateProcessW",
    "CreatePipe", "SetHandleInformation", "DuplicateHandle",
    "GetCurrentProcess", "WaitForSingleObject", "GetExitCodeProcess",
    "CreateThread", "ExitThread", "TlsAlloc", "TlsSetValue", "TlsGetValue",
    "AcquireSRWLockExclusive", "ReleaseSRWLockExclusive",
    "WakeAllConditionVariable", "SleepConditionVariableSRW",
]
SHELL32_IMPORTS = ["CommandLineToArgvW"]
WS2_32_IMPORTS = [
    "WSAStartup", "socket", "bind", "listen", "accept", "recv", "send",
    "closesocket", "connect", "getaddrinfo", "freeaddrinfo", "WSAGetLastError",
]
ALL_IMPORTS = KERNEL32_IMPORTS + SHELL32_IMPORTS + WS2_32_IMPORTS
# W4: emitted only for FFI builds (programs declaring extern "C" functions).
FFI_KERNEL32_IMPORTS = ["GetModuleHandleW", "LoadLibraryW", "GetProcAddress", "FreeLibrary"]
FFI_ALL_IMPORTS = KERNEL32_IMPORTS + FFI_KERNEL32_IMPORTS + SHELL32_IMPORTS + WS2_32_IMPORTS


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
                for line in detail.rstrip().splitlines()[:20]:
                    print(f"      {line}")

    def summary(self) -> int:
        print()
        print(f"{self.passed} passed, {self.failed} failed")
        if self.failures:
            print("failed:")
            for f in self.failures:
                print(f"  - {f}")
        return 1 if self.failed else 0


def run(cmd: list[str], cwd: Optional[pathlib.Path] = None, timeout: int = 180):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout)


def pe_checksum(data: bytes) -> int:
    """Standard PE CheckSum: folded 16-bit sum + file length."""
    if len(data) < 0x100 or data[:2] != b"MZ":
        raise ValueError("not a PE image")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    opt = pe + 24
    ck = bytearray(data)
    struct.pack_into("<I", ck, opt + 64, 0)
    total = 0
    n = len(ck)
    for i in range(0, n - 1, 2):
        total += ck[i] | (ck[i + 1] << 8)
        total = (total & 0xFFFF) + (total >> 16)
    if n & 1:
        total += ck[n - 1]
        total = (total & 0xFFFF) + (total >> 16)
    total = (total & 0xFFFF) + (total >> 16)
    return (total + n) & 0xFFFFFFFF


# ---------------------------------------------------------------------------
# Minimal independent PE32+ parser (enough for the W0 structural checks)
# ---------------------------------------------------------------------------

class Pe:
    def __init__(self, data: bytes) -> None:
        self.data = data
        if len(data) < 0x200 or data[:2] != b"MZ":
            raise ValueError("not an MZ image")
        self.e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
        if data[self.e_lfanew:self.e_lfanew + 4] != b"PE\0\0":
            raise ValueError("missing PE signature")
        pe = self.e_lfanew
        self.machine, self.num_sections, _, _, _, self.opt_size, self.coff_chars = (
            struct.unpack_from("<HHIIIHH", data, pe + 4)
        )
        self.opt = pe + 24
        opt = self.opt
        self.opt_magic = struct.unpack_from("<H", data, opt)[0]
        self.entry_rva = struct.unpack_from("<I", data, opt + 16)[0]
        self.image_base = struct.unpack_from("<Q", data, opt + 24)[0]
        self.section_alignment = struct.unpack_from("<I", data, opt + 32)[0]
        self.file_alignment = struct.unpack_from("<I", data, opt + 36)[0]
        self.size_of_image = struct.unpack_from("<I", data, opt + 56)[0]
        self.size_of_headers = struct.unpack_from("<I", data, opt + 60)[0]
        self.checksum = struct.unpack_from("<I", data, opt + 64)[0]
        self.subsystem = struct.unpack_from("<H", data, opt + 68)[0]
        self.dll_chars = struct.unpack_from("<H", data, opt + 70)[0]
        self.num_rva_and_sizes = struct.unpack_from("<I", data, opt + 108)[0]
        self.dirs = [
            struct.unpack_from("<II", data, opt + 112 + 8 * i)
            for i in range(min(self.num_rva_and_sizes, 16))
        ]
        self.sections: list[dict] = []
        st = pe + 24 + self.opt_size
        for i in range(self.num_sections):
            s = st + 40 * i
            name = data[s:s + 8].split(b"\0", 1)[0].decode("ascii", "replace")
            vs, va, raw_size, raw_off = struct.unpack_from("<IIII", data, s + 8)
            chars = struct.unpack_from("<I", data, s + 36)[0]
            self.sections.append(
                {"name": name, "virtual_size": vs, "rva": va,
                 "raw_size": raw_size, "raw_offset": raw_off, "chars": chars}
            )

    def dir(self, index: int) -> tuple[int, int]:
        return self.dirs[index] if index < len(self.dirs) else (0, 0)

    def section(self, name: str) -> Optional[dict]:
        for s in self.sections:
            if s["name"] == name:
                return s
        return None

    def offset(self, rva: int) -> int:
        for s in self.sections:
            if s["rva"] <= rva < s["rva"] + s["raw_size"]:
                return s["raw_offset"] + (rva - s["rva"])
        raise ValueError(f"RVA 0x{rva:x} is not backed by file data")

    def cstring(self, rva: int, limit: int = 256) -> str:
        off = self.offset(rva)
        end = self.data.find(b"\0", off, off + limit)
        if end < 0:
            raise ValueError(f"unterminated string at RVA 0x{rva:x}")
        return self.data[off:end].decode("ascii", "replace")

    def imports(self) -> list[dict]:
        """Return [{'dll', 'function', 'iat_rva', 'ilt_rva', 'hint_name_rva'}]."""
        out: list[dict] = []
        dir_rva, dir_size = self.dir(1)
        if dir_rva == 0:
            return out
        if dir_size < 40 or dir_size % 20 != 0:
            raise ValueError(f"bad import directory size {dir_size}")
        off = self.offset(dir_rva)
        for i in range(dir_size // 20):
            d = off + 20 * i
            oft, ts, fc, name_rva, ft = struct.unpack_from("<IIIII", self.data, d)
            if oft == 0 and ts == 0 and fc == 0 and name_rva == 0 and ft == 0:
                if i != dir_size // 20 - 1:
                    raise ValueError("import descriptor terminator is not the last entry")
                return out
            dll = self.cstring(name_rva)
            j = 0
            while True:
                ilt = struct.unpack_from("<Q", self.data, self.offset(oft + 8 * j))[0]
                if ilt == 0:
                    break
                if ilt >> 31:
                    raise ValueError("ordinal imports are not expected")
                hn_rva = ilt & 0x7FFFFFFF
                hint_name_off = self.offset(hn_rva)
                hint = struct.unpack_from("<H", self.data, hint_name_off)[0]
                if hint != 0:
                    raise ValueError("expected hint 0")
                fn = self.cstring(hn_rva + 2)
                out.append({"dll": dll, "function": fn, "iat_rva": ft + 8 * j,
                            "ilt_rva": oft + 8 * j, "hint_name_rva": hn_rva})
                j += 1
            if j == 0:
                raise ValueError("import descriptor with no functions")
        raise ValueError("import descriptor table is not terminated")


def check_pe(res: Results, name: str, data: bytes, ffi: bool = False) -> None:
    p = f"pe/{name}: "
    expected_imports = FFI_ALL_IMPORTS if ffi else ALL_IMPORTS
    try:
        pe = Pe(data)
    except Exception as e:  # noqa: BLE001 - report the parse failure as a check
        res.check(p + "parse", False, str(e))
        return
    res.check(p + "header", pe.machine == 0x8664 and pe.opt_magic == 0x20B
              and pe.subsystem == 3 and (pe.coff_chars & 0x0002) != 0
              and (pe.coff_chars & 0x0020) != 0,
              f"machine=0x{pe.machine:x} magic=0x{pe.opt_magic:x} subsystem={pe.subsystem} "
              f"coff=0x{pe.coff_chars:x}")
    res.check(p + "alignment", pe.size_of_headers == 0x400
              and pe.size_of_headers % pe.file_alignment == 0
              and pe.size_of_image % pe.section_alignment == 0
              and pe.file_alignment == 0x200 and pe.section_alignment == 0x1000,
              f"headers=0x{pe.size_of_headers:x} image=0x{pe.size_of_image:x}")
    names = [s["name"] for s in pe.sections]
    res.check(p + "sections", names == [".text", ".data", ".idata", ".rsrc"],
              f"sections={names}")
    text = pe.section(".text")
    data_sec = pe.section(".data")
    idata = pe.section(".idata")
    rsrc = pe.section(".rsrc")
    res.check(p + "section-chars",
              text is not None and text["chars"] == 0x60000020
              and data_sec is not None and data_sec["chars"] == 0xC0000040
              and idata is not None and idata["chars"] == 0xC0000040
              and rsrc is not None and rsrc["chars"] == 0x40000040,
              f"text={text and hex(text['chars'])} data={data_sec and hex(data_sec['chars'])} "
              f"idata={idata and hex(idata['chars'])} rsrc={rsrc and hex(rsrc['chars'])}")
    # Metadata hardening: deterministic PE checksum + .rsrc (RT_VERSION + manifest).
    try:
        want_ck = pe_checksum(data)
        ck_ok = pe.checksum == want_ck and pe.checksum != 0
        ck_detail = f"file=0x{pe.checksum:x} computed=0x{want_ck:x}"
    except ValueError as e:
        ck_ok, ck_detail = False, str(e)
    res.check(p + "checksum", ck_ok, ck_detail)
    res_ok = False
    res_detail = ""
    try:
        if rsrc is not None and pe.dir(2)[0] != 0 and pe.dir(2)[1] != 0:
            raw = data[rsrc["raw_offset"]:rsrc["raw_offset"] + rsrc["raw_size"]]
            # VS_FIXEDFILEINFO signature 0xFEEF04BD (LE) + manifest markers.
            res_ok = (b"\xbd\x04\xef\xfe" in raw and b"asInvoker" in raw
                      and b"Hydrogen" in raw and pe.dir(2)[0] == rsrc["rva"])
            res_detail = (f"dir2={pe.dir(2)} rsrc_rva=0x{rsrc['rva']:x} "
                          f"version_sig={b'\xbd\x04\xef\xfe' in raw} "
                          f"manifest={b'asInvoker' in raw}")
        else:
            res_detail = f"dir2={pe.dir(2)} rsrc={rsrc is not None}"
    except ValueError as e:
        res_detail = str(e)
    res.check(p + "resources", res_ok, res_detail)
    # No relocations / ASLR: the Windows target loads addresses RIP-relatively.
    res.check(p + "no-relocs",
              pe.dir(5) == (0, 0) and (pe.coff_chars & 0x0001) != 0
              and (pe.dll_chars & 0x0060) == 0 and (pe.dll_chars & 0x0100) != 0,
              f"reloc={pe.dir(5)} coff=0x{pe.coff_chars:x} dll={pe.dll_chars:x}")
    # Import table: exactly KERNEL32 (W0 + W1 + W2), SHELL32
    # (CommandLineToArgvW) and WS2_32 (W3 Winsock TCP/DNS/IPv6); FFI builds
    # additionally import the four KERNEL32 dynamic-loader entry points (W4).
    try:
        imports = pe.imports()
        imp_err = ""
    except Exception as e:  # noqa: BLE001
        imports = []
        imp_err = str(e)
    got_pairs = sorted((i["dll"], i["function"]) for i in imports)
    want_kernel32 = KERNEL32_IMPORTS + (FFI_KERNEL32_IMPORTS if ffi else [])
    want_pairs = sorted([("KERNEL32.dll", f) for f in want_kernel32]
                        + [("SHELL32.dll", f) for f in SHELL32_IMPORTS]
                        + [("WS2_32.dll", f) for f in WS2_32_IMPORTS])
    res.check(p + "imports",
              not imp_err and got_pairs == want_pairs
              and pe.dir(1)[1] == 20 * (4),  # 3 DLLs + terminator
              imp_err or f"imports={[(i['dll'], i['function']) for i in imports]} "
                         f"dir={pe.dir(1)}")
    iat_rva, iat_size = pe.dir(12)
    res.check(p + "iat-dir",
              iat_rva != 0 and iat_size == 8 * (len(expected_imports) + 3)
              and iat_rva % 8 == 0
              and all(iat_rva <= i["iat_rva"] < iat_rva + iat_size for i in imports)
              and len({i["iat_rva"] for i in imports}) == len(imports),
              f"iat dir=({hex(iat_rva)},{iat_size}) imports={[(i['function'], hex(i['iat_rva'])) for i in imports]}")
    res.check(p + "iat-slots",
              iat_rva != 0 and all(
                  struct.unpack_from("<Q", pe.data, pe.offset(i["iat_rva"]))[0]
                  == i["hint_name_rva"]
                  for i in imports),
              "IAT slots should initially hold their hint/name RVAs")
    # Import stubs: the last 8*len(expected_imports) bytes of .text are 8-byte
    # slots (FF 25 rel32 90 90) whose rel32 targets the IAT slots, one per
    # imported function.
    if text is None or not imports:
        res.check(p + "stubs", False, "missing .text or imports")
        return
    stub_base = text["virtual_size"] - 8 * len(expected_imports)
    stub_base_rva = text["rva"] + stub_base
    stub_ok = stub_base >= 0 and stub_base % 8 == 0
    stub_targets: dict[int, int] = {}
    if stub_ok:
        try:
            so = pe.offset(stub_base_rva)
            for i in range(len(expected_imports)):
                slot = pe.data[so + 8 * i:so + 8 * i + 8]
                if slot[0:2] != b"\xff\x25" or slot[6:8] != b"\x90\x90":
                    stub_ok = False
                    break
                disp = struct.unpack_from("<i", slot, 2)[0]
                stub_targets[stub_base_rva + 8 * i] = stub_base_rva + 8 * i + 6 + disp
        except ValueError:
            stub_ok = False
    expected_targets = {i["iat_rva"] for i in imports}
    res.check(p + "stubs",
              stub_ok and set(stub_targets.values()) == expected_targets
              and all(0 <= t - iat_rva < iat_size for t in stub_targets.values()),
              f"stub_base_rva=0x{stub_base_rva:x} targets={[hex(t) for t in stub_targets.values()]} "
              f"expected={[hex(t) for t in expected_targets]}")
    # h_entry: and rsp,-16; mov [rip+h_stack_top], rsp; call h_main;
    #          sub rsp,0x20; mov ecx,eax; call __imp_ExitProcess; ud2
    # (the RIP-relative store captures the main-thread stack top for the
    #  conservative GC root scan before h_main runs)
    # FFI builds enter through h_win_ffi_entry instead:
    #   sub rsp,0x28; call h_rt_ffi_init; add rsp,0x28; jmp h_entry
    entry = pe.entry_rva
    entry_ok = False
    detail = f"entry=0x{entry:x}"
    try:
        eo = pe.offset(entry)
        b = pe.data[eo:eo + 29]
        eof = eo
        if ffi:
            if (b[0:5] == b"\x48\x83\xec\x28\xe8" and b[9:14] == b"\x48\x83\xc4\x28\xe9"):
                call_init = entry + 9 + struct.unpack_from("<i", pe.data, eof + 5)[0]
                jmp_entry = entry + 18 + struct.unpack_from("<i", pe.data, eof + 14)[0]
                init_off = pe.offset(call_init)
                hentry_off = pe.offset(jmp_entry)
                hb = pe.data[hentry_off:hentry_off + 7]
                entry_ok = (text["rva"] <= call_init < text["rva"] + stub_base
                            and pe.data[init_off:init_off + 4] == b"\x48\x83\xec\x28"
                            and text["rva"] <= jmp_entry < text["rva"] + stub_base
                            and hb == b"\x48\x83\xe4\xf0\x48\x89\x25")
                detail = (f"call_init=0x{call_init:x} jmp_entry=0x{jmp_entry:x} "
                          f"init_prologue={pe.data[init_off:init_off + 4].hex()} "
                          f"h_entry_prologue={hb.hex()}")
        elif (b[0:4] == b"\x48\x83\xe4\xf0" and b[4:7] == b"\x48\x89\x25"
              and b[11] == 0xE8
              and b[16:20] == b"\x48\x83\xec\x20" and b[20:22] == b"\x89\xc1"
              and b[22] == 0xE8 and b[27] == 0x0F and b[28] == 0x0B):
            call_main = entry + 16 + struct.unpack_from("<i", pe.data, eof + 12)[0]
            call_exit = entry + 27 + struct.unpack_from("<i", pe.data, eof + 23)[0]
            exit_stub = next((rva for rva, t in stub_targets.items()
                              if t == next(i["iat_rva"] for i in imports
                                           if i["function"] == "ExitProcess")), None)
            entry_ok = (text["rva"] <= call_main < text["rva"] + stub_base
                        and call_exit == exit_stub and exit_stub is not None
                        and pe.data[eof + 28] == 0x0B)
            detail = (f"call_main=0x{call_main:x} call_exit=0x{call_exit:x} "
                      f"exit_stub={exit_stub and hex(exit_stub)}")
    except (ValueError, IndexError, StopIteration):
        pass
    res.check(p + "entry", entry_ok, detail)
    res.check(p + "entry-rva", text["rva"] <= entry < text["rva"] + stub_base,
              f"entry=0x{entry:x} text=0x{text['rva']:x}..0x{text['rva'] + stub_base:x}")
    # SizeOfCode / SizeOfInitializedData sanity.
    opt = pe.opt
    size_of_code = struct.unpack_from("<I", pe.data, opt + 4)[0]
    size_of_init = struct.unpack_from("<I", pe.data, opt + 8)[0]
    res.check(p + "sizes",
              size_of_code == text["raw_size"]
              and size_of_init == data_sec["raw_size"] + idata["raw_size"]
              + rsrc["raw_size"],
              f"code=0x{size_of_code:x} init=0x{size_of_init:x}")
    try:
        do = pe.offset(data_sec["rva"])
        data_ok = data_sec["raw_size"] > 0 and b"panic: " in pe.data[do:do + data_sec["raw_size"]]
    except ValueError:
        data_ok = False
    res.check(p + "data-runtime-strings", data_ok,
              f"data raw=0x{data_sec['raw_size']:x}")


# ---------------------------------------------------------------------------
# Local checks
# ---------------------------------------------------------------------------

def fixture_flags(name: str) -> list[str]:
    """Compile flags from the fixture's .flags file (e.g. --test-mode, or the
    W4 FFI --include/--link/--ffi-abi options), or [] when absent."""
    flags_file = HERE / f"{name}.flags"
    if not flags_file.exists():
        return []
    return shlex.split(flags_file.read_text(encoding="utf-8"))


def build_windows(tmp: pathlib.Path, name: str,
                  extra: tuple[str, ...] = ()) -> tuple[Optional[pathlib.Path], str]:
    hy = HERE / f"{name}.hydro"
    out = tmp / f"{name}.exe"
    out.parent.mkdir(parents=True, exist_ok=True)
    flags = fixture_flags(name)
    # `extra` is kept for callers that pass additional flags explicitly.
    p = run([str(HYDROGEN), "build", str(hy), f"--target={TARGET}", "-o", str(out),
             *flags, *extra])
    if p.returncode != 0 or not out.exists():
        return None, (p.stderr or p.stdout or f"build exit {p.returncode}").strip()
    return out, ""


def test_local(res: Results, tmp: pathlib.Path, fixtures: list[str]) -> dict[str, pathlib.Path]:
    if not HYDROGEN.exists():
        res.check("local/hydrogen", False, f"compiler not found at {HYDROGEN} (run make first)")
        return {}
    built: dict[str, pathlib.Path] = {}
    for name in fixtures:
        if name in FFI_REJECT_FIXTURES:
            # Compile-fail fixture: must exit 1 with the expected diagnostic
            # and must not write an output binary.
            hy = HERE / f"{name}.hydro"
            out = tmp / f"{name}.exe"
            if out.exists():
                out.unlink()
            p = run([str(HYDROGEN), "build", str(hy), f"--target={TARGET}", "-o", str(out),
                     *fixture_flags(name)])
            expected = (HERE / f"{name}.err").read_text(encoding="utf-8").strip()
            ok = (p.returncode == 1 and expected in p.stderr and not out.exists())
            res.check(f"reject/{name}", ok,
                      f"rc={p.returncode} wrote_binary={out.exists()} "
                      f"stderr={p.stderr.strip()}")
            continue
        exe, err = build_windows(tmp, name)
        if exe is None:
            res.check(f"build/{name}", False, err)
            continue
        built[name] = exe
        res.check(f"build/{name}", True)
        check_pe(res, name, exe.read_bytes(), ffi=name in FFI_FIXTURES)
        if name in FFI_FIXTURES:
            # W4: DLL names (UTF-16LE) and the "FFI: ..." failure messages are
            # emitted in .data, and the KERNEL32 dynamic-loader imports are
            # present in the PE import table (checked by check_pe).
            pe = Pe(exe.read_bytes())
            dsec = pe.section(".data")
            raw = exe.read_bytes()[dsec["raw_offset"]:dsec["raw_offset"] + dsec["raw_size"]]
            wide_crt = "ucrtbase.dll".encode("utf-16le")
            res.check(f"pe/{name}: ffi-data",
                      wide_crt in raw and b"FFI: " in raw,
                      f"data raw=0x{dsec['raw_size']:x} ucrtbase_wide={wide_crt in raw} "
                      f"ffi_messages={b'FFI: ' in raw}")
        if name.startswith("gfx/"):
            # W5: Windows gfx PEs resolve kernel32/user32/gdi32/winmm + the
            # implicit ucrtbase through the dynamic FFI (UTF-16LE DLL names in
            # .data) and must NOT carry the Linux-only X11/ALSA DLL names
            # (x11_ffi.linux.hydro / alsa_ffi.linux.hydro are platform-gated stubs).
            pe = Pe(exe.read_bytes())
            dsec = pe.section(".data")
            raw = exe.read_bytes()[dsec["raw_offset"]:dsec["raw_offset"] + dsec["raw_size"]]
            wanted = ["kernel32.dll", "user32.dll", "gdi32.dll", "winmm.dll", "ucrtbase.dll"]
            missing = [d for d in wanted if d.encode("utf-16le") not in raw]
            leaked = [d for d in ("X11.dll", "asound.dll")
                      if d.encode("utf-16le") in raw]
            res.check(f"pe/{name}: gfx-data",
                      not missing and not leaked and b"FFI: " in raw,
                      f"missing={missing} leaked_linux_dlls={leaked}")
        if name in TESTMODE_FIXTURES:
            # The test-mode runner strings live in .data (emitted by
            # emitTestMain): " passed, " / " failed\n" for files with tests,
            # "no tests found\n" for an empty test file.
            pe = Pe(exe.read_bytes())
            dsec = pe.section(".data")
            raw = exe.read_bytes()[dsec["raw_offset"]:dsec["raw_offset"] + dsec["raw_size"]]
            if name == "testmode_empty":
                ok = b"no tests found\n" in raw
                detail = "missing 'no tests found' runner string"
            else:
                ok = b" passed, " in raw and b" failed\n" in raw
                detail = "missing test-runner summary strings"
            res.check(f"pe/{name}: testmode-strings", ok, detail)

    # ---- CLI/plumbing checks -------------------------------------------
    if "hello" in fixtures:
        cli = tmp / "cli"
        cli.mkdir()
        hello = cli / "hello.hydro"
        hello.write_text((HERE / "hello.hydro").read_text(encoding="utf-8"), encoding="utf-8")
        for alias in ("x86_64-windows", "win64", "x64-windows", "x86-64-windows"):
            out = cli / f"alias_{alias.replace('-', '_')}.exe"
            p = run([str(HYDROGEN), "build", str(hello), f"--target={alias}", "-o", str(out)])
            ok = p.returncode == 0 and out.exists() and out.read_bytes()[:2] == b"MZ"
            res.check(f"cli/target-alias-{alias}", ok, (p.stderr or p.stdout).strip())
        # Default output name: <stem>.exe in the current directory.
        for f in cli.glob("hello*"):
            if f.name != "hello.hydro":
                f.unlink()
        p = run([str(HYDROGEN), "build", "hello.hydro", f"--target={TARGET}"], cwd=cli)
        res.check("cli/default-output-exe",
                  p.returncode == 0 and (cli / "hello.exe").exists()
                  and not (cli / "hello").exists() and (cli / "hello.exe").read_bytes()[:2] == b"MZ",
                  (p.stderr or p.stdout).strip())
        # The x86_64-linux target must keep producing an ELF with no .exe suffix.
        (cli / "hello.exe").unlink(missing_ok=True)
        p = run([str(HYDROGEN), "build", "hello.hydro", "--target=x86_64-linux"], cwd=cli)
        elf_ok = False
        if p.returncode == 0 and (cli / "hello").exists():
            b = (cli / "hello").read_bytes()
            elf_ok = (b[:4] == b"\x7fELF" and struct.unpack_from("<H", b, 18)[0] == 62
                      and not (cli / "hello.exe").exists())
        res.check("cli/linux-elf-unchanged", elf_ok, (p.stderr or p.stdout).strip())
        # run/test diagnostics for the Windows target.
        p = run([str(HYDROGEN), "run", "hello.hydro", f"--target={TARGET}"], cwd=cli)
        res.check("cli/run-diagnostic",
                  p.returncode != 0
                  and "cannot run an x86_64-windows PE executable on this host" in p.stderr
                  and "hello from windows" not in p.stdout,
                  f"rc={p.returncode} stderr={p.stderr.strip()}")
        p = run([str(HYDROGEN), "test", "hello.hydro", f"--target={TARGET}"], cwd=cli)
        res.check("cli/test-diagnostic",
                  p.returncode != 0
                  and "cannot run an x86_64-windows PE executable on this host" in p.stderr
                  and "--test-mode" in p.stderr,
                  f"rc={p.returncode} stderr={p.stderr.strip()}")
        # W1 builtins (args/env/read_line/read_file/write_file/now_ms/
        # monotonic_ms/sleep_ms/clock/exec) build into a PE image.
        w1_hy = cli / "uses_w1.hydro"
        w1_hy.write_text(
            'fn main() {\n'
            '    let a = args()\n'
            '    let e = env("HYDROGEN_TEST_ENV")\n'
            '    let l = read_line()\n'
            '    let r = read_file(".hydrogen/x.txt")\n'
            '    let w = write_file(".hydrogen/x.txt", "x")\n'
            '    let n = now_ms()\n'
            '    let m = monotonic_ms()\n'
            '    sleep_ms(0)\n'
            '    let c = clock()\n'
            '    let x = exec("cmd", ["/c", "exit 0"])\n'
            '    println("w1_ok={}", a.len() > 0 && e.is_some() && l.is_none() && r.is_err() '
            '&& w.is_ok() && n > 0 && m > 0 && c >= 0.0 && x.is_ok())\n'
            '}\n', encoding="utf-8")
        w1_exe = cli / "uses_w1.exe"
        p = run([str(HYDROGEN), "build", str(w1_hy), f"--target={TARGET}", "-o", str(w1_exe)])
        res.check("cli/w1-builtins-build",
                  p.returncode == 0 and w1_exe.exists()
                  and w1_exe.read_bytes()[:2] == b"MZ",
                  f"rc={p.returncode} stderr={p.stderr.strip()}")
        # args() still builds for x86_64-linux as well.
        args_hy = cli / "uses_args.hydro"
        args_hy.write_text('fn main() {\n    let a = args()\n    println("{}", a.len())\n}\n',
                           encoding="utf-8")
        linux_args = cli / "uses_args.bin"
        p = run([str(HYDROGEN), "build", str(args_hy), "--target=x86_64-linux", "-o", str(linux_args)])
        res.check("cli/args-still-builds-linux",
                  p.returncode == 0 and linux_args.exists()
                  and linux_args.read_bytes()[:4] == b"\x7fELF",
                  f"rc={p.returncode} stderr={p.stderr.strip()}")
        # W2 threads/Channel/JoinHandle build into PE images (test-mode builds
        # are covered by the testmode_* fixtures above).
        spawn_hy = cli / "uses_spawn.hydro"
        spawn_hy.write_text('fn main() {\n    let h = spawn(|| { })\n    h.join()\n}\n',
                            encoding="utf-8")
        spawn_exe = cli / "uses_spawn.exe"
        p = run([str(HYDROGEN), "build", str(spawn_hy), f"--target={TARGET}", "-o", str(spawn_exe)])
        res.check("cli/w2-spawn-builds",
                  p.returncode == 0 and spawn_exe.exists()
                  and spawn_exe.read_bytes()[:2] == b"MZ",
                  f"rc={p.returncode} stderr={p.stderr.strip()}")
        chan_hy = cli / "uses_channel.hydro"
        chan_hy.write_text('fn main() {\n    let ch: Channel<Int> = channel()\n'
                           '    ch.send(1)\n    println("{} {}", ch.len(), ch.try_recv())\n}\n',
                           encoding="utf-8")
        chan_exe = cli / "uses_channel.exe"
        p = run([str(HYDROGEN), "build", str(chan_hy), f"--target={TARGET}", "-o", str(chan_exe)])
        res.check("cli/w2-channel-builds",
                  p.returncode == 0 and chan_exe.exists()
                  and chan_exe.read_bytes()[:2] == b"MZ",
                  f"rc={p.returncode} stderr={p.stderr.strip()}")
        # `hydrogen build --test-mode` emits the test-block runner PE.
        tm_exe = cli / "tm.exe"
        p = run([str(HYDROGEN), "build", str(HERE / "testmode_pass.hydro"), "--test-mode",
                 f"--target={TARGET}", "-o", str(tm_exe)])
        tm_ok = p.returncode == 0 and tm_exe.exists() and tm_exe.read_bytes()[:2] == b"MZ"
        if tm_ok:
            pe = Pe(tm_exe.read_bytes())
            dsec = pe.section(".data")
            raw = tm_exe.read_bytes()[dsec["raw_offset"]:dsec["raw_offset"] + dsec["raw_size"]]
            tm_ok = b" passed, " in raw and b" failed\n" in raw
        res.check("cli/test-mode-build", tm_ok,
                  f"rc={p.returncode} stderr={p.stderr.strip()}")
        # Sync primitives stay clearly rejected (systems slice / later).
        sync_hy = cli / "uses_sync.hydro"
        sync_hy.write_text('fn main() {\n    let m = Mutex::new(1)\n'
                           '    let g = m.lock()\n    println("{}", g.get())\n}\n',
                           encoding="utf-8")
        sync_exe = cli / "uses_sync.exe"
        p = run([str(HYDROGEN), "build", str(sync_hy), f"--target={TARGET}", "-o", str(sync_exe)])
        res.check("cli/sync-rejected",
                  p.returncode != 0 and not sync_exe.exists()
                  and "not supported by the x86_64-windows target yet" in p.stderr,
                  f"rc={p.returncode} stderr={p.stderr.strip()}")
        tcp_hy = cli / "uses_tcp.hydro"
        tcp_hy.write_text('fn main() {\n    match tcp_listen(12345) {\n'
                          '        Result::Ok(l) => { tcp_close(l); println("ok") }\n'
                          '        Result::Err(e) => println("err {}", e),\n    }\n}\n',
                          encoding="utf-8")
        tcp_exe = cli / "uses_tcp.exe"
        p = run([str(HYDROGEN), "build", str(tcp_hy), f"--target={TARGET}", "-o", str(tcp_exe)])
        tcp_bytes = tcp_exe.read_bytes() if tcp_exe.exists() else b""
        res.check("cli/w3-tcp-builds",
                  p.returncode == 0 and tcp_exe.exists()
                  and tcp_bytes[:2] == b"MZ"
                  and b"WS2_32.dll" in tcp_bytes and b"getaddrinfo" in tcp_bytes
                  and "planned for W3" not in p.stderr,
                  f"rc={p.returncode} stderr={p.stderr.strip()}")
        # W4: extern "C" FFI builds a PE through KERNEL32 dynamic loading
        # (--include stdlib.h for the prototype; --link msvcrt -> msvcrt.dll).
        ffi_hy = cli / "uses_ffi.hydro"
        ffi_hy.write_text(
            'extern "C" fn abs(x: Int) -> Int;\n\nfn main() {\n'
            '    println("{}", abs(-7))\n}\n', encoding="utf-8")
        ffi_exe = cli / "uses_ffi.exe"
        p = run([str(HYDROGEN), "build", str(ffi_hy), f"--target={TARGET}",
                 "--include", "stdlib.h", "--link", "msvcrt", "-o", str(ffi_exe)])
        ffi_ok = p.returncode == 0 and ffi_exe.exists()
        ffi_detail = f"rc={p.returncode} stderr={p.stderr.strip()}"
        if ffi_ok:
            data = ffi_exe.read_bytes()
            pe = Pe(data)
            imports = {i["function"] for i in pe.imports() if i["dll"] == "KERNEL32.dll"}
            dsec = pe.section(".data")
            raw = data[dsec["raw_offset"]:dsec["raw_offset"] + dsec["raw_size"]]
            wide_msvcrt = "msvcrt.dll".encode("utf-16le")
            ffi_ok = (data[:2] == b"MZ"
                      and all(f in imports for f in FFI_KERNEL32_IMPORTS)
                      and wide_msvcrt in raw and b"FFI: " in raw)
            ffi_detail = (f"missing_imports={[f for f in FFI_KERNEL32_IMPORTS if f not in imports]} "
                          f"msvcrt_wide={wide_msvcrt in raw}")
        res.check("cli/ffi-builds", ffi_ok, ffi_detail)
        p = run([str(HYDROGEN), "build", str(hello), "--target=mips"], cwd=cli)
        res.check("cli/unknown-target-lists-windows",
                  p.returncode != 0 and "unknown target 'mips'" in p.stderr
                  and "x86_64-windows" in p.stderr,
                  f"rc={p.returncode} stderr={p.stderr.strip()}")
    return built


def test_pe_unit(res: Results, tmp: pathlib.Path) -> None:
    gxx = os.environ.get("CXX", "g++")
    exe = tmp / "x64_pe_test"
    cmd = [gxx, "-std=gnu++20", "-O1", "-Wall", "-Wextra", "-I", str(ROOT / "src"),
           str(ROOT / "tests" / "tools" / "x64_pe_test.cpp"),
           str(ROOT / "src" / "x64.cpp"), str(ROOT / "src" / "x64_win.cpp"),
           str(ROOT / "src" / "pe64.cpp"), "-o", str(exe)]
    try:
        p = run(cmd, timeout=240)
    except (OSError, subprocess.TimeoutExpired) as e:
        res.check("unit/x64_pe_test-build", False, str(e))
        return
    res.check("unit/x64_pe_test-build", p.returncode == 0 and "warning:" not in p.stderr,
              p.stderr.strip())
    if p.returncode != 0:
        return
    r = run([str(exe)], timeout=120)
    ok = r.returncode == 0 and "0 failures" in r.stdout
    res.check("unit/x64_pe_test", ok, (r.stdout + r.stderr).strip()[-1500:])


def test_windows_gfx_probe(res: Results, tmp: pathlib.Path, host: str,
                           remote_dir: str = "") -> None:
    """W5 hardware probe: CreateWindowExW/ShowWindow/DIB present/input polling
    and WinMM waveOut open/write/drain/close on the real host.  OpenSSH runs in
    Session 0, so the window is created on a hidden window station (not
    visible) and audible output cannot be verified; this check only requires
    that each hardware step succeeds or fails with a clean error line and that
    the probe exits 0 (no panic)."""
    sys.path.insert(0, str(ROOT / "tests" / "tools"))
    try:
        import remote_run
    except Exception as exc:  # noqa: BLE001
        res.check("windows/gfx-hardware-probe", False, f"cannot import remote_run: {exc}")
        return
    exe, err = build_windows(tmp, "gfx/hardware_probe")
    if exe is None:
        res.check("windows/gfx-hardware-probe", False, "build failed: " + err)
        return
    local = tmp / "gfx_probe"
    local.mkdir(parents=True, exist_ok=True)
    try:
        remote = remote_run.Remote(host, "windows", remote_dir or None, 120, False, False)
    except Exception as exc:  # noqa: BLE001
        res.check("windows/gfx-hardware-probe", False, str(exc))
        return
    run_dir = remote.run_dir + "/gfx_probe"
    try:
        remote.make_dir(run_dir)
        shutil.copyfile(exe, local / "prog.exe")
        (local / "run.ps1").write_text(
            remote_run.windows_run_script(run_dir, False, False), encoding="utf-8-sig")
        remote.upload([local / "prog.exe", local / "run.ps1"], run_dir)
        remote.execute(run_dir, True, 120)
        cap = local / "capture"
        cap.mkdir()
        remote.download([run_dir + "/rc.txt", run_dir + "/out.bin", run_dir + "/err.bin"], cap)
        rc = int((cap / "rc.txt").read_text(encoding="ascii", errors="replace").strip())
        out = (cap / "out.bin").read_text(encoding="utf-8", errors="replace") \
            if (cap / "out.bin").exists() else ""
        err_bytes = (cap / "err.bin").read_bytes() if (cap / "err.bin").exists() else b""
        window_ok = ("window: ok" in out) or ("window: err=win32:" in out)
        audio_ok = (("audio_default: open kind=1" in out) or
                    ("audio_default: err=winmm:" in out))
        null_ok = "audio_null: wrote=4410" in out and "audio_null: drain_ok=true" in out
        bad_ok = "audio_bad: err=winmm: unknown waveOut device" in out
        ok = (rc == 0 and not err_bytes.strip() and "panic" not in out and
              "probe: exit=0" in out and window_ok and audio_ok and null_ok and bad_ok)
        print("      gfx hardware probe output (Session 0):")
        for line in out.rstrip().splitlines():
            print("        " + line)
        res.check("windows/gfx-hardware-probe", ok,
                  f"rc={rc}\nstderr={err_bytes[:400]!r}\nstdout={out[:1200]}")
    except Exception as exc:  # noqa: BLE001
        res.check("windows/gfx-hardware-probe", False, f"remote error: {exc}")
    finally:
        remote.cleanup(remote.run_dir)


def test_windows(res: Results, tmp: pathlib.Path, host: str, fixtures: list[str],
                 remote_dir: str = "") -> None:
    golden = [n for n in GOLDEN_FIXTURES if n in fixtures]
    if golden:
        cmd = [sys.executable, str(REMOTE_RUN), "--host", host, "--target", TARGET,
               "--platform", "windows"]
        if remote_dir:
            cmd += ["--remote-dir", remote_dir]
        for n in golden:
            cmd += ["--fixture", str(HERE / f"{n}.hydro")]
        try:
            p = run(cmd, timeout=900)
        except subprocess.TimeoutExpired:
            res.check("windows/fixtures", False, "remote_run.py timed out")
        else:
            want = f"{len(golden)} passed, 0 failed"
            res.check("windows/fixtures", p.returncode == 0 and want in p.stdout,
                      (p.stdout + p.stderr).strip()[-2500:])
    if "large" in fixtures:
        exe = tmp / "large.exe"
        p = run([str(HYDROGEN), "build", str(HERE / "large.hydro"), f"--target={TARGET}",
                 "-o", str(exe)])
        if p.returncode != 0 or not exe.exists():
            res.check("windows/large-196kib", False, (p.stderr or p.stdout).strip())
        else:
            expected = tmp / "large.expected"
            expected.write_bytes(LARGE_BODY)
            cmd = [sys.executable, str(REMOTE_RUN), "--host", host, "--target", TARGET,
                   "--platform", "windows", "--transport-test", "--exe", str(exe),
                   "--expect-exit", "0", "--expect-out-file", str(expected)]
            if remote_dir:
                cmd += ["--remote-dir", remote_dir]
            try:
                q = run(cmd, timeout=300)
            except subprocess.TimeoutExpired:
                res.check("windows/large-196kib", False, "remote_run.py timed out")
            else:
                res.check("windows/large-196kib",
                          q.returncode == 0 and "PASS  transport-test" in q.stdout,
                          (q.stdout + q.stderr).strip()[-1500:])
    if any(n.startswith("gfx/") for n in fixtures):
        test_windows_gfx_probe(res, tmp, host, remote_dir)


def main(argv: Optional[list[str]] = None) -> int:
    ap = argparse.ArgumentParser(description="PE64 target structural tests (+ optional real Windows run)")
    ap.add_argument("--host", default=os.environ.get("HYDROGEN_SSH_HOST", ""),
                    help="optional Windows SSH host to run the fixtures on")
    ap.add_argument("--filter", default="", help="regex on fixture names")
    ap.add_argument("--no-local", action="store_true", help="skip local structural checks")
    ap.add_argument("--keep", action="store_true", help="keep the temporary build directory")
    ap.add_argument("--remote-dir", default="",
                    help="remote base dir on the Windows host (avoids AV popups; e.g. F:/H/hydrogen-remote)")
    args = ap.parse_args(argv)

    fixtures = FIXTURES
    if args.filter:
        rx = re.compile(args.filter)
        fixtures = [n for n in fixtures if rx.search(n)]
    res = Results()
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="hydrogen-windows-tests-"))
    try:
        if not args.no_local:
            test_pe_unit(res, tmp)
            test_local(res, tmp, fixtures)
        if args.host:
            test_windows(res, tmp, args.host, fixtures, args.remote_dir)
        elif not args.no_local:
            print("note: --host not given; real-Windows execution skipped")
        return res.summary()
    finally:
        if args.keep:
            print(f"kept build directory: {tmp}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
