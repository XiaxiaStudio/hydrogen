#!/usr/bin/env python3
"""Verification harness for the Hydrogen x86-64 assembler / ELF64 writer.

It compiles and runs tests/tools/x64_selftest.cpp (which emits instruction
cases, ELF fixtures and a manifest), then:

  1. Disassembles every instruction case with GNU objdump for x86-64
     (`objdump -D -b binary -m i386:x86-64 -M intel`) and, when the Python
     `capstone` package is importable, with capstone as an independent second
     disassembler.  Mnemonics and operands are compared against the manifest's
     expected Intel-syntax text (whitespace/hex/decimal/zero-displacement
     normalized).  Capstone additionally verifies exact instruction boundaries.
  2. Parses every ELF fixture independently (header, program headers, segment
     layout, data/string layout, fixup targets reachable from metadata) and
     runs `readelf -h -l` on it, checking EM_X86_64, ET_EXEC, entry, two
     PT_LOAD segments, R|X and R|W flags, no PT_INTERP, page congruence, etc.
  3. If a qemu-x86_64 user-mode emulator is available, executes the fixture
     ELFs and compares stdout and exit status against the manifest.  This
     turns the fixtures into end-to-end semantic tests of the encoded
     instructions and the generated ELF (arithmetic, branches, calls, stack,
     globals, strings, SSE2 doubles, ...).

Tool discovery
--------------
  --tools-dir DIR / X64_TOOLS_DIR=DIR   optional directory with local copies:
        DIR/debx/usr/bin/x86_64-linux-gnu-objdump  (+ DIR/debx/usr/lib/aarch64-linux-gnu)
        DIR/capstone_pkg/                          (unpacked capstone wheel)
        DIR/qstatic/usr/bin/qemu-x86_64-static     (or DIR/qemu/usr/bin/...)
  X64_OBJDUMP / --objdump PATH          explicit GNU objdump supporting i386:x86-64
  X64_CAPSTONE_PATH                     directory to add to sys.path for capstone
  X64_READELF / --readelf PATH          readelf (host binutils readelf is fine)
  X64_QEMU / --qemu PATH                qemu-x86_64(-static), optional
  --bin PATH                            use a prebuilt x64_selftest binary
  --no-qemu                             skip execution of ELF fixtures
  --keep                                keep the temporary directory

Prerequisites (Debian/Ubuntu):
  objdump for x86-64:  apt-get install binutils-x86-64-linux-gnu
    (on an ARM64 host the binaries need libopcodes from that package; if the
     package is unpacked into a directory rather than installed, point
     --tools-dir at it as described above)
  capstone (optional): pip install capstone
  qemu-x86_64 (optional): qemu-user-static or qemu-user
  readelf: binutils (host readelf handles x86-64 ELF images itself)

Example on the development machine:
  X64_TOOLS_DIR=/tmp/x64tools python3 tests/tools/x64_selftest.py

Standalone compile of the C++ driver (must stay green without Python):
  g++ -std=gnu++20 -O1 -Isrc tests/tools/x64_selftest.cpp src/x64.cpp -o /tmp/x64_selftest
  /tmp/x64_selftest --dump /tmp/x64_cases
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
SELFTEST_SRC = REPO_ROOT / "tests" / "tools" / "x64_selftest.cpp"
X64_SRC = REPO_ROOT / "src" / "x64.cpp"

# ---------------------------------------------------------------------------
# Tool discovery
# ---------------------------------------------------------------------------


def _run(cmd, *, env=None, timeout=30):
    try:
        return subprocess.run(cmd, capture_output=True, text=True, env=env, timeout=timeout)
    except (OSError, subprocess.TimeoutExpired) as e:
        return subprocess.CompletedProcess(cmd, 127, "", str(e))


def _auto_libdir(exe, libname_prefix):
    """For unpacked Debian cross-binutils, locate the sibling aarch64 lib dir."""
    try:
        p = Path(exe).resolve()
    except OSError:
        return None
    for base in (p.parent.parent, p.parent):
        lib = base / "lib" / "aarch64-linux-gnu"
        if lib.is_dir() and any(lib.glob(libname_prefix + "*.so*")):
            return str(lib)
    return None


def detect_objdump(explicit, tools_dir, tmpdir):
    """Find a GNU objdump that can disassemble i386:x86-64 in Intel syntax."""
    candidates = []
    if explicit:
        candidates.append((explicit, None))
    if os.environ.get("X64_OBJDUMP"):
        candidates.append((os.environ["X64_OBJDUMP"], None))
    if tools_dir:
        debx = Path(tools_dir) / "debx"
        cand = debx / "usr" / "bin" / "x86_64-linux-gnu-objdump"
        libdir = debx / "usr" / "lib" / "aarch64-linux-gnu"
        if cand.exists():
            candidates.append((str(cand), str(libdir) if libdir.exists() else None))
    for name in ("x86_64-linux-gnu-objdump", "objdump"):
        found = shutil.which(name)
        if found:
            candidates.append((found, None))
    # Also allow explicit / PATH binaries whose libopcodes lives in a sibling
    # unpacked toolchain directory (e.g. --objdump /tmp/x64tools/debx/usr/bin/...).
    seen = set()
    expanded = []
    for exe, libdir in candidates:
        if (exe, libdir) in seen:
            continue
        seen.add((exe, libdir))
        expanded.append((exe, libdir))
        if libdir is None:
            auto = _auto_libdir(exe, "libopcodes")
            if auto:
                expanded.append((exe, auto))
    candidates = expanded
    probe = Path(tmpdir) / "objdump_probe.bin"
    probe.write_bytes(bytes.fromhex("4889f8c3"))  # mov rax, rdi ; ret

    for exe, libdir in candidates:
        env = dict(os.environ)
        if libdir:
            prev = env.get("LD_LIBRARY_PATH", "")
            env["LD_LIBRARY_PATH"] = libdir + ((":" + prev) if prev else "")
        r = _run(
            [exe, "-D", "-b", "binary", "-m", "i386:x86-64", "-M", "intel", str(probe)],
            env=env,
        )
        if r.returncode == 0 and "rax" in r.stdout and "rdi" in r.stdout and "mov" in r.stdout:
            return {"path": exe, "env": env}
    return None


def detect_capstone(tools_dir):
    try:
        import capstone  # type: ignore

        return capstone
    except Exception:
        pass
    paths = []
    if os.environ.get("X64_CAPSTONE_PATH"):
        paths.append(os.environ["X64_CAPSTONE_PATH"])
    if tools_dir:
        paths.append(str(Path(tools_dir) / "capstone_pkg"))
    for p in paths:
        if p and Path(p).exists():
            sys.path.insert(0, p)
            try:
                import capstone  # type: ignore

                return capstone
            except Exception:
                continue
    return None


def detect_readelf(explicit, tools_dir):
    candidates = []
    if explicit:
        candidates.append((explicit, None))
    if os.environ.get("X64_READELF"):
        candidates.append((os.environ["X64_READELF"], None))
    host = shutil.which("readelf")
    if host:
        candidates.append((host, None))
    if tools_dir:
        debx = Path(tools_dir) / "debx"
        cand = debx / "usr" / "bin" / "x86_64-linux-gnu-readelf"
        libdir = debx / "usr" / "lib" / "aarch64-linux-gnu"
        if cand.exists():
            candidates.append((str(cand), str(libdir) if libdir.exists() else None))
    expanded = []
    for exe, libdir in candidates:
        expanded.append((exe, libdir))
        if libdir is None:
            auto = _auto_libdir(exe, "libopcodes") or _auto_libdir(exe, "libbfd")
            if auto:
                expanded.append((exe, auto))
    for exe, libdir in expanded:
        env = dict(os.environ)
        if libdir:
            prev = env.get("LD_LIBRARY_PATH", "")
            env["LD_LIBRARY_PATH"] = libdir + ((":" + prev) if prev else "")
        r = _run([exe, "--version"], env=env)
        if r.returncode == 0 and "readelf" in (r.stdout + r.stderr).lower():
            return {"path": exe, "env": env}
    return None


def detect_qemu(explicit, tools_dir):
    candidates = []
    if explicit:
        candidates.append(explicit)
    if os.environ.get("X64_QEMU"):
        candidates.append(os.environ["X64_QEMU"])
    if tools_dir:
        for rel in (
            "qstatic/usr/bin/qemu-x86_64-static",
            "qemu/usr/bin/qemu-x86_64-static",
            "qemux/usr/bin/qemu-x86_64-static",
            "usr/bin/qemu-x86_64-static",
        ):
            cand = Path(tools_dir) / rel
            if cand.exists():
                candidates.append(str(cand))
    for name in ("qemu-x86_64-static", "qemu-x86_64"):
        found = shutil.which(name)
        if found:
            candidates.append(found)
    for exe in candidates:
        r = _run([exe, "--version"])
        if r.returncode == 0 and "qemu-x86_64" in (r.stdout + r.stderr):
            return exe
    return None


# ---------------------------------------------------------------------------
# Intel-syntax canonicalization (shared by objdump, capstone and expected text)
# ---------------------------------------------------------------------------

_NUM_RE = re.compile(r"-?0x[0-9a-f]+|-?\d+")


def _canon_num(m):
    raw = m.group(0)
    neg = raw.startswith("-")
    body = raw[1:] if neg else raw
    try:
        v = int(body, 0)
    except ValueError:
        return raw
    if neg:
        v = -v
    else:
        v &= 0xFFFFFFFFFFFFFFFF
        if v >= (1 << 63):
            v -= 1 << 64
    return str(v)


def canon(text: str) -> str:
    """Normalize objdump/capstone/expected Intel-syntax text for comparison.

    - strips objdump '# target' comments and '<symbol+0x..>' annotations
    - lowercases, removes whitespace (including spaces around commas)
    - parses hex/decimal numbers as signed 64-bit values (so objdump's
      sign-extended `0xfffffffffffffffb` equals capstone's `-5`)
    - folds `[rip+-7]` and zero displacements (`[rbp+0]`) into canonical form
    - drops the space in `qword ptr` (both tools already agree after space
      removal)
    """
    s = text.strip()
    s = s.split("#", 1)[0]
    s = re.sub(r"<[^>]*>", "", s)
    s = s.lower()
    s = _NUM_RE.sub(_canon_num, s)
    s = re.sub(r"\s+", "", s)
    s = s.replace("+-", "-")
    s = re.sub(r"\*1(?![0-9])", "", s)  # objdump prints scale 1 explicitly
    s = re.sub(r"\+0\]", "]", s)
    return s


# ---------------------------------------------------------------------------
# Disassembly drivers
# ---------------------------------------------------------------------------


def parse_objdump_intel(stdout: str):
    """Return [(addr, text)] from `objdump -D -b binary -M intel` output."""
    insns = []
    for ln in stdout.splitlines():
        if "\t" not in ln:
            continue
        parts = ln.split("\t")
        if len(parts) < 3:
            continue  # continuation line (bytes only) or header
        addr_s = parts[0].strip()
        if not addr_s.endswith(":"):
            continue
        text = parts[-1].strip()
        if not text:
            continue
        try:
            addr = int(addr_s[:-1], 16)
        except ValueError:
            continue
        insns.append((addr, text))
    insns.sort(key=lambda x: x[0])
    return insns


def disasm_objdump(objdump_info, path: Path):
    r = _run(
        [
            objdump_info["path"],
            "-D",
            "-b",
            "binary",
            "-m",
            "i386:x86-64",
            "-M",
            "intel",
            str(path),
        ],
        env=objdump_info["env"],
    )
    if r.returncode != 0:
        raise RuntimeError(f"objdump failed ({r.returncode}): {r.stderr.strip()}")
    return parse_objdump_intel(r.stdout)


def disasm_capstone(capstone_mod, data: bytes):
    md = capstone_mod.Cs(capstone_mod.CS_ARCH_X86, capstone_mod.CS_MODE_64)
    md.detail = True
    out = []
    for ins in md.disasm(data, 0):
        text = ins.mnemonic + ((" " + ins.op_str) if ins.op_str else "")
        out.append((ins.address, text, ins.size))
    return out


# ---------------------------------------------------------------------------
# Instruction case verification
# ---------------------------------------------------------------------------


def verify_cases(cases, blob: bytes, cases_bin: Path, objdump_info, capstone_mod, failures):
    obj_insns = None
    cap_insns = None
    if objdump_info is not None:
        obj_insns = disasm_objdump(objdump_info, cases_bin)
    if capstone_mod is not None:
        cap_insns = disasm_capstone(capstone_mod, blob)

    if obj_insns is None and cap_insns is None:
        failures.append(
            "no x86-64 disassembler available: need GNU objdump with i386:x86-64 support "
            "(binutils-x86-64-linux-gnu) and/or Python capstone"
        )
        return 0

    instr_checked = 0
    case_fail = 0
    detail = []

    for case in cases:
        off = case["offset"]
        size = case["size"]
        end = off + size
        expected = case["expected"]
        name = case["name"]
        ok = True

        if obj_insns is not None:
            got = [(a, t) for (a, t) in obj_insns if off <= a < end]
            if len(got) != len(expected) or (got and got[0][0] != off):
                ok = False
                detail.append(
                    f"{name}: objdump produced {len(got)} instructions in [{off:#x},{end:#x}) "
                    f"starting at {got[0][0] if got else None:#x}, expected {len(expected)} at {off:#x}"
                )
            else:
                for i, ((addr, text), exp) in enumerate(zip(got, expected)):
                    if canon(text) != canon(exp):
                        ok = False
                        detail.append(
                            f"{name}[{i}] @{addr:#x} objdump: got {text!r} "
                            f"(canon {canon(text)!r}) expected {exp!r} (canon {canon(exp)!r})"
                        )

        if cap_insns is not None:
            # Walk capstone's linear decode and check exact coverage of the case.
            idx = 0
            while idx < len(cap_insns) and cap_insns[idx][0] < off:
                idx += 1
            covered = []
            pos = off
            while idx < len(cap_insns) and pos < end and cap_insns[idx][0] == pos:
                addr, text, isize = cap_insns[idx]
                covered.append((addr, text))
                pos += isize
                idx += 1
            if pos != end or len(covered) != len(expected):
                ok = False
                detail.append(
                    f"{name}: capstone covered [{off:#x},{pos:#x}) with {len(covered)} instructions, "
                    f"expected [{off:#x},{end:#x}) with {len(expected)}"
                )
            else:
                for i, ((addr, text), exp) in enumerate(zip(covered, expected)):
                    if canon(text) != canon(exp):
                        ok = False
                        detail.append(
                            f"{name}[{i}] @{addr:#x} capstone: got {text!r} "
                            f"(canon {canon(text)!r}) expected {exp!r} (canon {canon(exp)!r})"
                        )

        if ok:
            instr_checked += max(len(expected), 1)
        else:
            case_fail += 1

    # Global boundary sanity for capstone: the linear decode must cover the blob
    # exactly, with no undecodable gaps or trailing bytes.
    if cap_insns is not None:
        pos = 0
        for addr, _text, isize in cap_insns:
            if addr != pos:
                failures.append(
                    f"capstone: decode gap/overlap at {addr:#x} (expected {pos:#x})"
                )
                break
            pos += isize
        else:
            if pos != len(blob):
                failures.append(
                    f"capstone: decoded {pos:#x} bytes of {len(blob):#x}-byte cases blob"
                )
        if len(cap_insns) == 0:
            failures.append("capstone decoded no instructions from cases blob")

    if obj_insns is not None:
        if not obj_insns or obj_insns[0][0] != 0:
            failures.append("objdump: did not decode from address 0")
        if obj_insns and any(b[0] <= a[0] for a, b in zip(obj_insns, obj_insns[1:])):
            failures.append("objdump: instruction addresses are not strictly increasing")

    for d in detail[:25]:
        failures.append(d)
    if len(detail) > 25:
        failures.append(f"... and {len(detail) - 25} more disassembly mismatches")

    tools = []
    if objdump_info is not None:
        tools.append(f"objdump({objdump_info['path']})")
    if capstone_mod is not None:
        tools.append(f"capstone({getattr(capstone_mod, '__version__', '?')})")
    print(
        f"[disasm] {len(cases)} cases, {instr_checked} instructions verified against "
        + " + ".join(tools)
        + f"; {case_fail} failed cases"
    )
    return instr_checked


# ---------------------------------------------------------------------------
# ELF verification
# ---------------------------------------------------------------------------


def align_up(v, a):
    return (v + a - 1) // a * a


PT_LOAD = 1
PT_INTERP = 3
PF_X, PF_W, PF_R = 1, 2, 4


def parse_elf(data: bytes):
    if len(data) < 64 or data[:4] != b"\x7fELF":
        raise ValueError("not an ELF file")
    ei_class, ei_data, ei_version = data[4], data[5], data[6]
    fields = struct.unpack_from("<HHIQQQIHHHHHH", data, 16)
    (
        e_type,
        e_machine,
        e_version,
        e_entry,
        e_phoff,
        e_shoff,
        e_flags,
        e_ehsize,
        e_phentsize,
        e_phnum,
        e_shentsize,
        e_shnum,
        e_shstrndx,
    ) = fields
    phdrs = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, p_flags, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align = (
            struct.unpack_from("<IIQQQQQQ", data, off)
        )
        phdrs.append(
            {
                "type": p_type,
                "flags": p_flags,
                "offset": p_offset,
                "vaddr": p_vaddr,
                "paddr": p_paddr,
                "filesz": p_filesz,
                "memsz": p_memsz,
                "align": p_align,
            }
        )
    return {
        "ei_class": ei_class,
        "ei_data": ei_data,
        "ei_version": ei_version,
        "type": e_type,
        "machine": e_machine,
        "version": e_version,
        "entry": e_entry,
        "phoff": e_phoff,
        "shoff": e_shoff,
        "flags": e_flags,
        "ehsize": e_ehsize,
        "phentsize": e_phentsize,
        "phnum": e_phnum,
        "shentsize": e_shentsize,
        "shnum": e_shnum,
        "shstrndx": e_shstrndx,
        "phdrs": phdrs,
    }


def verify_readelf(readelf_info, path: Path, fx, failures):
    if readelf_info is None:
        return False
    r = _run([readelf_info["path"], "-h", "-l", str(path)], env=readelf_info["env"])
    if r.returncode != 0:
        failures.append(f"{fx['name']}: readelf failed ({r.returncode}): {r.stderr.strip()}")
        return False
    out = r.stdout
    ok = True

    def expect(cond, msg):
        nonlocal ok
        if not cond:
            ok = False
            failures.append(f"{fx['name']}: readelf check failed: {msg}")

    expect(
        "Advanced Micro Devices X86-64" in out or re.search(r"Machine:\s+.*X86-64", out) is not None,
        "machine line is not x86-64",
    )
    expect(re.search(r"Type:\s+EXEC\b", out) is not None, "ELF type is not EXEC")
    expect("INTERP" not in out, "readelf mentions PT_INTERP (must be absent)")
    m = re.search(r"Entry point address:\s+0x([0-9a-fA-F]+)", out)
    expect(m is not None and int(m.group(1), 16) == fx["entry"],
           f"entry does not match manifest (0x{fx['entry']:x})")
    loads = [ln for ln in out.splitlines() if re.match(r"^\s+LOAD\s+", ln)]
    expect(len(loads) == 2, f"expected 2 PT_LOAD program headers, found {len(loads)}")
    expect(re.search(r"\bR E\b", out) is not None, "missing R E segment flags in readelf -l")
    expect(re.search(r"\bRW\b", out) is not None, "missing RW segment flags in readelf -l")
    return ok


def verify_elf_fixture(fx, path: Path, readelf_info, failures):
    name = fx["name"]
    data = path.read_bytes()
    try:
        elf = parse_elf(data)
    except Exception as e:
        failures.append(f"{name}: cannot parse ELF: {e}")
        return

    def expect(cond, msg):
        if not cond:
            failures.append(f"{name}: {msg}")

    load_base = fx["loadBase"]
    page_align = fx["pageAlign"]
    code_off = fx["codeFileOffset"]
    data_off = fx["dataFileOffset"]
    code_size = fx["codeSize"]
    data_size = fx["dataSize"]
    code_base = fx["codeBase"]
    data_base = fx["dataBase"]
    entry = fx["entry"]
    payload = max(1, data_size)

    # --- ELF header ---
    expect(elf["ei_class"] == 2, "e_ident class is not ELFCLASS64")
    expect(elf["ei_data"] == 1, "e_ident data is not ELFDATA2LSB")
    expect(elf["ei_version"] == 1, "e_ident version is not EV_CURRENT")
    expect(elf["type"] == 2, f"e_type is {elf['type']}, expected ET_EXEC (2)")
    expect(elf["machine"] == 62, f"e_machine is {elf['machine']}, expected EM_X86_64 (62)")
    expect(elf["version"] == 1, "e_version is not EV_CURRENT")
    expect(elf["phoff"] == 64, f"e_phoff is {elf['phoff']}, expected 64")
    expect(elf["shoff"] == 0 and elf["shnum"] == 0 and elf["shstrndx"] == 0,
           "section headers should be absent (e_shoff/e_shnum/e_shstrndx not zero)")
    expect(elf["flags"] == 0, "e_flags is not zero")
    expect(elf["ehsize"] == 64, "e_ehsize is not 64")
    expect(elf["phentsize"] == 56, "e_phentsize is not 56")
    expect(elf["phnum"] == 2, f"e_phnum is {elf['phnum']}, expected 2")
    expect(elf["shentsize"] == 0, "e_shentsize should be 0 (no sections)")

    # --- Layout derived from metadata must be self-consistent ---
    expect(code_off == align_up(64 + 56 * 2, page_align),
           f"codeFileOffset {code_off:#x} is not alignUp(176, {page_align:#x})")
    expect(data_off == align_up(code_off + code_size, page_align),
           f"dataFileOffset {data_off:#x} is not alignUp(codeFileOffset+codeSize, {page_align:#x})")
    expect(code_base == load_base + code_off, "codeBase != loadBase + codeFileOffset")
    expect(data_base == load_base + data_off, "dataBase != loadBase + dataFileOffset")
    expect(load_base % page_align == 0, "loadBase is not page aligned")
    expect(page_align >= 0x1000 and (page_align & (page_align - 1)) == 0,
           "pageAlign is not a power of two >= 0x1000")
    expect(entry == code_base + fx["codeLabels"][fx["entryLabel"]],
           "entry != codeBase + entry label offset")
    expect(fx["codeLabels"].get(fx["entryLabel"], -1) < code_size,
           "entry label does not point inside the code segment")
    expect(len(data) == data_off + payload,
           f"file size {len(data):#x} != dataFileOffset + payload ({data_off + payload:#x})")

    # --- Program headers ---
    phdrs = elf["phdrs"]
    if len(phdrs) != 2:
        failures.append(f"{name}: expected 2 program headers, found {len(phdrs)}")
        return
    p0, p1 = phdrs
    expect(all(p["type"] != PT_INTERP for p in phdrs), "PT_INTERP present (must be absent)")
    expect(p0["type"] == PT_LOAD and p1["type"] == PT_LOAD, "both segments must be PT_LOAD")
    expect(p0["flags"] == (PF_R | PF_X), f"seg0 flags {p0['flags']:#x} != R|X")
    expect(p1["flags"] == (PF_R | PF_W), f"seg1 flags {p1['flags']:#x} != R|W")
    expect(p0["offset"] == 0 and p0["vaddr"] == load_base and p0["paddr"] == load_base,
           "seg0 must map file offset 0 at loadBase")
    expect(p0["filesz"] == p0["memsz"] == code_off + code_size,
           f"seg0 filesz/memsz {p0['filesz']:#x}/{p0['memsz']:#x} != {code_off + code_size:#x}")
    expect(p1["offset"] == data_off and p1["vaddr"] == data_base and p1["paddr"] == data_base,
           "seg1 must map dataFileOffset at dataBase")
    expect(p1["filesz"] == payload and p1["memsz"] == payload,
           f"seg1 filesz/memsz {p1['filesz']:#x}/{p1['memsz']:#x} != payload {payload:#x}")
    expect(p0["align"] == page_align and p1["align"] == page_align,
           "segment p_align does not match pageAlign")
    for i, p in enumerate(phdrs):
        expect(p["offset"] % p["align"] == p["vaddr"] % p["align"],
               f"seg{i} p_offset and p_vaddr are not congruent modulo p_align")
        expect(p["offset"] % page_align == 0 and p["vaddr"] % page_align == 0,
               f"seg{i} offset/vaddr not page aligned")
        expect(p["filesz"] <= p["memsz"], f"seg{i} filesz > memsz")
        expect(p["offset"] + p["filesz"] <= len(data), f"seg{i} extends past end of file")
    # Segments must not overlap in memory or in file.
    expect(p0["vaddr"] + p0["memsz"] <= p1["vaddr"], "PT_LOAD segments overlap in memory")
    expect(p0["offset"] + p0["filesz"] <= p1["offset"], "PT_LOAD segments overlap in file")
    expect(p0["vaddr"] <= entry < p0["vaddr"] + p0["filesz"],
           f"entry {entry:#x} is outside the RX segment")
    expect(p0["offset"] + code_off + code_size <= len(data),
           "code bytes extend past end of file")

    # --- Data label/string layout ---
    for label, off in fx["dataLabels"].items():
        expect(0 <= off <= data_size, f"data label {label!r} offset {off} outside data segment")
    for label, expected_str in fx["strings"].items():
        off = fx["dataLabels"][label]
        expect(off % 8 == 0, f"string label {label!r} is not 8-byte aligned (offset {off})")
        expect(off + 8 <= data_size, f"string header for {label!r} out of range")
        raw = expected_str.encode("utf-8")
        hdr = struct.unpack_from("<Q", data, data_off + off)[0]
        expect(hdr == len(raw),
               f"string {label!r}: length header {hdr} != {len(raw)}")
        begin = data_off + off + 8
        expect(data[begin:begin + len(raw)] == raw,
               f"string {label!r}: payload bytes mismatch")
        if off + 8 + len(raw) < payload:
            expect(data[begin + len(raw)] == 0, f"string {label!r}: missing NUL terminator")

    # --- readelf -h -l cross-check ---
    readelf_ok = verify_readelf(readelf_info, path, fx, failures)
    return {"elf": elf, "readelf": readelf_ok}


def verify_fixture_code(fx, data: bytes, capstone_mod, failures):
    """Disassemble a fixture's code segment with capstone (at its virtual
    address) and verify: (a) the code decodes exactly to codeSize bytes with no
    gaps; (b) every RIP-relative memory operand resolves to an address inside
    the code or data segment.  This independently checks the ELF-level rel32
    fixups without executing the program."""
    if capstone_mod is None:
        return 0
    name = fx["name"]
    code_base = fx["codeBase"]
    data_base = fx["dataBase"]
    code_size = fx["codeSize"]
    data_size = max(1, fx["dataSize"])
    code = data[fx["codeFileOffset"]:fx["codeFileOffset"] + code_size]
    md = capstone_mod.Cs(capstone_mod.CS_ARCH_X86, capstone_mod.CS_MODE_64)
    md.detail = True
    insns = list(md.disasm(code, code_base))
    pos = code_base
    for ins in insns:
        if ins.address != pos:
            failures.append(
                f"{name}: capstone code decode gap/overlap at {ins.address:#x} (expected {pos:#x})"
            )
            return 0
        pos += ins.size
    if pos != code_base + code_size:
        failures.append(
            f"{name}: capstone decoded {pos - code_base:#x} of {code_size:#x} code bytes"
        )
        return 0
    x86 = capstone_mod.x86_const
    rip_operands = 0
    for ins in insns:
        for op in ins.operands:
            if op.type == x86.X86_OP_MEM and op.mem.base == x86.X86_REG_RIP:
                rip_operands += 1
                target = ins.address + ins.size + op.mem.disp
                in_code = code_base <= target < code_base + code_size
                in_data = data_base <= target < data_base + data_size
                if not (in_code or in_data):
                    failures.append(
                        f"{name}: RIP-relative operand at {ins.address:#x} "
                        f"({ins.mnemonic} {ins.op_str}) resolves to {target:#x}, "
                        f"outside code [{code_base:#x},{code_base + code_size:#x}) and "
                        f"data [{data_base:#x},{data_base + data_size:#x})"
                    )
    return rip_operands


def verify_fixtures(fixtures, tmpdir: Path, readelf_info, qemu, capstone_mod, failures,
                    run_qemu: bool):
    readelf_ok = 0
    rip_operands = 0
    for fx in fixtures:
        path = tmpdir / fx["name"]
        if not path.exists():
            failures.append(f"fixture {fx['name']} missing on disk")
            continue
        res = verify_elf_fixture(fx, path, readelf_info, failures)
        if res and res.get("readelf"):
            readelf_ok += 1
        rip_operands += verify_fixture_code(fx, path.read_bytes(), capstone_mod, failures)

    if capstone_mod is not None:
        cap_note = f"capstone code/RIP-target check: {rip_operands} RIP operands"
    else:
        cap_note = "capstone code/RIP-target check skipped"
    print(
        f"[elf] {len(fixtures)} fixtures checked (own ELF parser + readelf -h -l: "
        f"{readelf_ok}/{len(fixtures)}; {cap_note})"
    )

    if not run_qemu:
        print("[qemu] skipped by request (--no-qemu)")
        return
    if qemu is None:
        print("[qemu] skipped: no qemu-x86_64 emulator found (optional runtime check)")
        return
    ran = 0
    for fx in fixtures:
        run = fx.get("run")
        if not run:
            continue
        path = tmpdir / fx["name"]
        os.chmod(path, 0o755)
        try:
            r = subprocess.run([qemu, str(path)], capture_output=True, timeout=30)
        except subprocess.TimeoutExpired:
            failures.append(f"[qemu] {fx['name']}: timed out")
            continue
        out = r.stdout.decode("utf-8", "replace")
        ok = r.returncode == run["exit"] and out == run["stdout"]
        if not ok:
            extra = ""
            checks = fx.get("checks") or []
            if 1 <= r.returncode <= len(checks):
                extra = f" [check #{r.returncode}: {checks[r.returncode - 1]}]"
            failures.append(
                f"[qemu] {fx['name']}: got exit={r.returncode} stdout={out!r}; "
                f"expected exit={run['exit']} stdout={run['stdout']!r} stderr={r.stderr[:200]!r}{extra}"
            )
        else:
            print(
                f"[qemu] {fx['name']}: exit={r.returncode}, stdout={out!r} OK"
            )
        ran += 1
    if ran == 0:
        print("[qemu] no fixtures requested execution")


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------


def build_selftest(tmpdir: Path, bin_path, failures) -> Path:
    if bin_path:
        return Path(bin_path)
    out = tmpdir / "x64_selftest"
    cmd = [
        os.environ.get("CXX", "g++"),
        "-std=gnu++20",
        "-O1",
        "-Wall",
        "-Wextra",
        f"-I{REPO_ROOT / 'src'}",
        str(SELFTEST_SRC),
        str(X64_SRC),
        "-o",
        str(out),
    ]
    r = _run(cmd, timeout=180)
    if r.returncode != 0:
        failures.append("failed to compile x64_selftest.cpp / x64.cpp:\n" + r.stderr)
        return out
    return out


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description="Verify the Hydrogen x86-64 encoder and ELF64 generator.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=__doc__,
    )
    ap.add_argument("--tools-dir", default=os.environ.get("X64_TOOLS_DIR", ""),
                    help="optional directory containing local debx/capstone_pkg/qstatic copies")
    ap.add_argument("--objdump", default="", help="path to GNU objdump supporting i386:x86-64")
    ap.add_argument("--readelf", default="", help="path to readelf")
    ap.add_argument("--qemu", default="", help="path to qemu-x86_64[-static]")
    ap.add_argument("--bin", default="", help="use a prebuilt x64_selftest binary")
    ap.add_argument("--no-qemu", action="store_true", help="skip executing ELF fixtures")
    ap.add_argument("--no-capstone", action="store_true", help="do not use Python capstone")
    ap.add_argument("--keep", action="store_true", help="keep temporary directory")
    args = ap.parse_args(argv)

    tools_dir = args.tools_dir or None
    tmpdir = Path(tempfile.mkdtemp(prefix="x64_selftest_"))
    failures = []
    try:
        objdump_info = detect_objdump(args.objdump, tools_dir, tmpdir)
        capstone_mod = None if args.no_capstone else detect_capstone(tools_dir)
        readelf_info = detect_readelf(args.readelf, tools_dir)
        qemu = detect_qemu(args.qemu, tools_dir)
        print(f"[tools] objdump: {objdump_info['path'] if objdump_info else 'NOT FOUND'}")
        print(
            "[tools] capstone: "
            + (f"python module {getattr(capstone_mod, '__version__', '?')}"
               if capstone_mod else "not available")
        )
        print(f"[tools] readelf: {readelf_info['path'] if readelf_info else 'NOT FOUND'}")
        print(f"[tools] qemu-x86_64: {qemu if qemu else 'not available (optional)'}")

        selftest_bin = build_selftest(tmpdir, args.bin, failures)
        if failures:
            for f in failures:
                print(f"FAIL: {f}", file=sys.stderr)
            return 1
        dump_dir = tmpdir / "dump"
        r = _run([str(selftest_bin), "--dump", str(dump_dir)], timeout=120)
        if r.stdout:
            sys.stdout.write(r.stdout)
        if r.returncode != 0:
            if r.stderr:
                sys.stderr.write(r.stderr)
            failures.append(f"x64_selftest exited with status {r.returncode}")
            for f in failures:
                print(f"FAIL: {f}", file=sys.stderr)
            return 1

        manifest_path = dump_dir / "cases.json"
        if not manifest_path.exists():
            print("FAIL: selftest did not produce cases.json", file=sys.stderr)
            return 1
        manifest = json.loads(manifest_path.read_text())
        cases = manifest["cases"]
        blob = (dump_dir / "cases.bin").read_bytes()
        if len(blob) != manifest["code_size"]:
            failures.append(
                f"cases.bin size {len(blob)} != manifest code_size {manifest['code_size']}"
            )
        verify_cases(cases, blob, dump_dir / "cases.bin", objdump_info, capstone_mod, failures)

        fixtures = []
        for name, fx in manifest.get("fixtures", {}).items():
            fx = dict(fx)
            fx["name"] = name
            fixtures.append(fx)
        verify_fixtures(fixtures, dump_dir, readelf_info, qemu, capstone_mod, failures,
                        not args.no_qemu)

        if failures:
            print(f"\n{len(failures)} failure(s):", file=sys.stderr)
            for f in failures[:40]:
                print(f"  - {f}", file=sys.stderr)
            if len(failures) > 40:
                print(f"  ... and {len(failures) - 40} more", file=sys.stderr)
            return 1
        print("\nALL CHECKS PASSED")
        return 0
    finally:
        if args.keep:
            print(f"[tmp] kept: {tmpdir}")
        else:
            shutil.rmtree(tmpdir, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
