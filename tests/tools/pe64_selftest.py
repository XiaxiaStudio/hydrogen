#!/usr/bin/env python3
"""Verification harness for the Hydrogen PE32+ (64-bit Windows) image writer.

It compiles and runs tests/tools/pe64_selftest.cpp (which exercises the C++ API
and emits ten synthetic PE32+ fixtures), then:

  1. Parses every fixture independently with struct unpacking: DOS header and
     stub, PE/COFF header, OptionalHeader64 (including all 16 data
     directories), section table, raw section bytes/padding, import
     directory/ILT/IAT/hint-name tables, and DIR64 base-relocation blocks.
  2. Builds an independent expected layout from the fixture specifications
     (tests/tools/pe64_selftest.py is the source of truth for what the C++
     fixtures are supposed to contain), including where the C++ selftest was
     expected to patch import stubs and relocated pointer fields (which must
     hold preferred VAs, ImageBase + target RVA), and compares every header
     field, RVA, table entry, section byte and padding byte.
  3. Runs the C++ selftest twice in separate processes and compares the
     emitted files byte for byte (determinism), and checks the SHA-256 of each
     fixture against tests/tools/pe64_selftest.ref.
  4. Optionally runs external PE tools when the host has one that supports
     x86-64 PE: GNU objdump (objdump -i must list pei-x86-64; or set
     PE64_OBJDUMP), llvm-readobj (or PE64_LLVM_READOBJ), and `file`.  Missing
     tools are reported as SKIP.  No Windows/Wine loader is available here, so
     runtime execution of the images is NOT verified; the PE files are
     structurally checked only.

Usage:
  python3 tests/tools/pe64_selftest.py [--bin PATH] [--keep] [--write-ref]

Options:
  --bin PATH     use a prebuilt pe64_selftest binary instead of compiling
  --cxx CXX      C++ compiler for the selftest (default: $CXX or g++)
  --keep         keep the temporary directory (fixtures are written there)
  --write-ref    regenerate tests/tools/pe64_selftest.ref from this run
  --no-external  skip optional external tool checks

The temporary directory contains run1/ and run2/ with the ten .exe fixtures.

Goldens: tests/tools/pe64_selftest.ref stores "<name> <size> <sha256>" lines
(comments start with '#').  Run with --write-ref after an intentional change
to the emitted bytes and review the diff of the ref file.

No network access or third-party Python packages are required.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from dataclasses import dataclass, field
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
SELFTEST_SRC = REPO_ROOT / "tests" / "tools" / "pe64_selftest.cpp"
PE64_SRC = REPO_ROOT / "src" / "pe64.cpp"
REF_PATH = REPO_ROOT / "tests" / "tools" / "pe64_selftest.ref"

FIXTURE_NAMES = [
    "minimal.exe",
    "imports_single.exe",
    "imports_multi.exe",
    "reloc_basic.exe",
    "reloc_even.exe",
    "options_custom.exe",
    "default_resources.exe",
    "resources_custom.exe",
    "no_resources.exe",
    "resources_no_checksum.exe",
]

# ---------------------------------------------------------------------------
# Tiny check framework
# ---------------------------------------------------------------------------

_checks = 0


class CheckError(AssertionError):
    pass


def check(cond: bool, what: str) -> None:
    global _checks
    _checks += 1
    if not cond:
        raise CheckError(what)


def check_eq(got, want, what: str) -> None:
    global _checks
    _checks += 1
    if got != want:
        raise CheckError(f"{what}: got {got!r}, want {want!r}")


def check_hex(got: int, want: int, what: str) -> None:
    global _checks
    _checks += 1
    if got != want:
        raise CheckError(f"{what}: got 0x{got:x}, want 0x{want:x}")


def align_up(value: int, alignment: int) -> int:
    return (value + alignment - 1) // alignment * alignment


# ---------------------------------------------------------------------------
# PE constants
# ---------------------------------------------------------------------------

SECTION_CNT_CODE = 0x00000020
SECTION_CNT_INIT = 0x00000040
SECTION_CNT_UNINIT = 0x00000080
MEM_EXECUTE = 0x20000000
MEM_READ = 0x40000000
MEM_WRITE = 0x80000000

TEXT = SECTION_CNT_CODE | MEM_EXECUTE | MEM_READ          # 0x60000020
RDATA = SECTION_CNT_INIT | MEM_READ                       # 0x40000040
DATA = SECTION_CNT_INIT | MEM_READ | MEM_WRITE            # 0xC0000040
BSS = SECTION_CNT_UNINIT | MEM_READ | MEM_WRITE           # 0xC0000080
IDATA = SECTION_CNT_INIT | MEM_READ | MEM_WRITE           # 0xC0000040
RELOC = SECTION_CNT_INIT | 0x02000000 | MEM_READ          # 0x42000040
RSRC = SECTION_CNT_INIT | MEM_READ                        # 0x40000040

RT_VERSION = 16
RT_MANIFEST = 24
RESOURCE_LANG_EN_US = 0x0409
RESOURCE_CODEPAGE_UNICODE = 1200
RESOURCE_CODEPAGE_UTF8 = 65001
VERSION_STRING_TABLE = "040904B0"

# The application manifest shipped in the generated RT_MANIFEST resource.
MANIFEST_IDENTITY_NAME = "Hydrogen.Program"
MANIFEST_SUPPORTED_OS = [
    "{35138b9a-5d96-4fbd-8e2d-a2440225f93a}",  # Windows 7
    "{4a2f28e3-53b9-4441-ba9c-d69d4a4a6e38}",  # Windows 8
    "{1f676c76-80e1-4239-95bb-83d0f6d0da78}",  # Windows 8.1
    "{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}",  # Windows 10 / 11
]
MANIFEST_WIN10_GUID = "{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"

VERSION_STRINGS = {
    "CompanyName": "Hydrogen Project",
    "FileDescription": "Hydrogen program",
    "InternalName": "program",
    "OriginalFilename": "program.exe",
    "ProductName": "Hydrogen",
}

IMAGE_FILE_RELOCS_STRIPPED = 0x0001
IMAGE_FILE_EXECUTABLE_IMAGE = 0x0002
IMAGE_FILE_LARGE_ADDRESS_AWARE = 0x0020

DLL_HIGH_ENTROPY_VA = 0x0020
DLL_DYNAMIC_BASE = 0x0040
DLL_NX_COMPAT = 0x0100
DEFAULT_DLL_CHARS = DLL_HIGH_ENTROPY_VA | DLL_DYNAMIC_BASE | DLL_NX_COMPAT  # 0x0160

SUBSYSTEMS = {1, 2, 3, 5, 7, 8, 9, 10, 11, 12, 13, 14, 16}

DEFAULTS = {
    "image_base": 0x140000000,
    "section_alignment": 0x1000,
    "file_alignment": 0x200,
    "subsystem": 3,
    "dll_characteristics": DEFAULT_DLL_CHARS,
    "os_major": 6,
    "os_minor": 0,
    "image_major": 0,
    "image_minor": 0,
    "subsystem_major": 6,
    "subsystem_minor": 0,
    "linker_major": 1,
    "linker_minor": 0,
    "stack_reserve": 0x800000,
    "stack_commit": 0x1000,
    "heap_reserve": 0x100000,
    "heap_commit": 0x1000,
    # Metadata hardening (both on by default, matching pe64::Options).
    "compute_checksum": True,
    "add_default_resources": True,
    "version_major": 1,
    "version_minor": 0,
    "version_patch": 0,
    "version_build": 0,
}

DOS_HEADER = bytearray(64)
struct.pack_into("<H", DOS_HEADER, 0x00, 0x5A4D)  # e_magic "MZ"
struct.pack_into("<H", DOS_HEADER, 0x02, 0x0090)  # e_cblp
struct.pack_into("<H", DOS_HEADER, 0x04, 0x0003)  # e_cp
struct.pack_into("<H", DOS_HEADER, 0x08, 0x0004)  # e_cparhdr
struct.pack_into("<H", DOS_HEADER, 0x0C, 0xFFFF)  # e_maxalloc
struct.pack_into("<H", DOS_HEADER, 0x10, 0x00B8)  # e_sp
struct.pack_into("<H", DOS_HEADER, 0x18, 0x0040)  # e_lfarlc
struct.pack_into("<I", DOS_HEADER, 0x3C, 0x80)    # e_lfanew
DOS_HEADER = bytes(DOS_HEADER)

DOS_STUB = (
    bytes.fromhex("0e 1f ba 0e 00 b4 09 cd 21 b8 01 4c cd 21")
    + b"This program cannot be run in DOS mode.\r\r\n$"
    + b"\x00" * 7
)

# ---------------------------------------------------------------------------
# Independent expected-layout model
# ---------------------------------------------------------------------------


@dataclass
class SectionSpec:
    name: str
    characteristics: int
    data: bytes = b""
    virtual_size: int = 0
    bss: bool = False


@dataclass
class FixtureSpec:
    name: str
    sections: list
    entry: tuple
    imports: list = field(default_factory=list)
    relocs: list = field(default_factory=list)
    options: dict = field(default_factory=dict)
    patch_stubs: list = field(default_factory=list)
    patch_relocs: list = field(default_factory=list)


def import_layout(imports, base_rva):
    """Documented .idata serialization: IDT, all ILTs, all IATs, hint/names, DLL names."""
    n = len(imports)
    off = align_up(20 * (n + 1), 8)
    ilt_off = []
    for dll, funcs in imports:
        ilt_off.append(off)
        off += 8 * (len(funcs) + 1)
    iat_start = off
    iat_off = []
    for dll, funcs in imports:
        iat_off.append(off)
        off += 8 * (len(funcs) + 1)
    iat_end = off
    hint_off = []
    for dll, funcs in imports:
        row = []
        for fn in funcs:
            off = align_up(off, 2)
            row.append(off)
            off += 2 + len(fn.encode("utf-8")) + 1
        hint_off.append(row)
    name_off = []
    for dll, funcs in imports:
        name_off.append(off)
        off += len(dll.encode("utf-8")) + 1
    info = {
        "total": off,
        "ilt_off": ilt_off,
        "ilt": [base_rva + o for o in ilt_off],
        "iat_off": iat_off,
        "iat": [base_rva + o for o in iat_off],
        "iat_start_rva": base_rva + iat_start,
        "iat_size": iat_end - iat_start,
        "hint_off": hint_off,
        "hint": [[base_rva + o for o in row] for row in hint_off],
        "name_off": name_off,
        "names": [base_rva + o for o in name_off],
        "dir_size": 20 * (n + 1),
    }
    return info


def serialize_idata(imports, base_rva):
    info = import_layout(imports, base_rva)
    buf = bytearray(info["total"])
    for i, (dll, funcs) in enumerate(imports):
        struct.pack_into(
            "<IIIII",
            buf,
            20 * i,
            info["ilt"][i],
            0,
            0,
            info["names"][i],
            info["iat"][i],
        )
        for j, fn in enumerate(funcs):
            hint_rva = info["hint"][i][j]
            struct.pack_into("<Q", buf, info["ilt_off"][i] + 8 * j, hint_rva)
            struct.pack_into("<Q", buf, info["iat_off"][i] + 8 * j, hint_rva)
            h = info["hint_off"][i][j]
            fnb = fn.encode("utf-8")
            buf[h + 2 : h + 2 + len(fnb)] = fnb
        no = info["name_off"][i]
        dllb = dll.encode("utf-8")
        buf[no : no + len(dllb)] = dllb
    return bytes(buf)


def serialize_relocs(rvas):
    rvas = sorted(rvas)
    out = bytearray()
    i = 0
    while i < len(rvas):
        page = rvas[i] & ~0xFFF
        j = i
        while j < len(rvas) and (rvas[j] & ~0xFFF) == page:
            j += 1
        words = [0xA000 | (r & 0xFFF) for r in rvas[i:j]]
        if len(words) % 2:
            words.append(0)  # IMAGE_REL_BASED_ABSOLUTE padding
        out += struct.pack("<II", page, 8 + 2 * len(words))
        for w in words:
            out += struct.pack("<H", w)
        i = j
    return bytes(out)


def make_stub(stub_rva, iat_rva):
    rel = iat_rva - (stub_rva + 6)
    if not -0x80000000 <= rel <= 0x7FFFFFFF:
        raise CheckError("test bug: stub rel32 out of range")
    return b"\xff\x25" + struct.pack("<i", rel)


# ---------------------------------------------------------------------------
# Generated metadata model: VS_VERSION_INFO, manifest, .rsrc, CheckSum
# ---------------------------------------------------------------------------


def align4(value: int) -> int:
    return align_up(value, 4)


def version_string(opt) -> str:
    return (
        f"{opt['version_major']}.{opt['version_minor']}."
        f"{opt['version_patch']}.{opt['version_build']}"
    )


def utf16z(text: str) -> bytes:
    """ASCII text as NUL-terminated UTF-16LE (all generated strings are ASCII)."""
    raw = text.encode("utf-16-le")
    check(all(ord(c) < 0x80 for c in text), "model: version strings are ASCII")
    return raw + b"\x00\x00"


class VersionBlockWriter:
    """VS_VERSIONINFO block builder (wLength patched after children)."""

    def __init__(self):
        self.buf = bytearray()

    def pad4(self):
        while len(self.buf) % 4:
            self.buf.append(0)

    def begin(self, key: str, value_length: int, wtype: int) -> int:
        self.pad4()
        start = len(self.buf)
        self.buf += struct.pack("<HHH", 0, value_length, wtype)
        self.buf += utf16z(key)
        self.pad4()
        return start

    def end(self, start: int):
        length = len(self.buf) - start
        check(length <= 0xFFFF, f"model: version block {start} exceeds 16-bit wLength")
        struct.pack_into("<H", self.buf, start, length)


def build_version_info(opt) -> bytes:
    """Expected RT_VERSION payload for the given Options-like mapping."""
    ver = version_string(opt)
    ms = (opt["version_major"] << 16) | opt["version_minor"]
    ls = (opt["version_patch"] << 16) | opt["version_build"]
    w = VersionBlockWriter()
    root = w.begin("VS_VERSION_INFO", 52, 0)
    w.buf += struct.pack(
        "<13I",
        0xFEEF04BD,  # dwSignature
        0x00010000,  # dwStrucVersion
        ms,          # dwFileVersionMS
        ls,          # dwFileVersionLS
        ms,          # dwProductVersionMS
        ls,          # dwProductVersionLS
        0x3F,        # dwFileFlagsMask
        0,           # dwFileFlags
        0x00040004,  # dwFileOS: VOS_NT_WINDOWS32
        1,           # dwFileType: VFT_APP
        0,           # dwFileSubtype
        0,           # dwFileDateMS
        0,           # dwFileDateLS
    )
    sfi = w.begin("StringFileInfo", 0, 1)
    table = w.begin(VERSION_STRING_TABLE, 0, 1)
    strings = [
        ("CompanyName", "Hydrogen Project"),
        ("FileDescription", "Hydrogen program"),
        ("FileVersion", ver),
        ("InternalName", "program"),
        ("OriginalFilename", "program.exe"),
        ("ProductName", "Hydrogen"),
        ("ProductVersion", ver),
    ]
    for key, value in strings:
        block = w.begin(key, len(value) + 1, 1)  # WCHARs including NUL
        w.buf += utf16z(value)
        w.end(block)
    w.end(table)
    w.end(sfi)
    vfi = w.begin("VarFileInfo", 0, 1)
    translation = w.begin("Translation", 4, 0)  # bytes
    w.buf += struct.pack("<HH", RESOURCE_LANG_EN_US, RESOURCE_CODEPAGE_UNICODE)
    w.end(translation)
    w.end(vfi)
    w.end(root)
    return bytes(w.buf)


def build_manifest_xml(opt) -> bytes:
    """Expected RT_MANIFEST payload: UTF-8 XML, asInvoker + dpiAware."""
    ver = version_string(opt)
    lines = [
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>',
        '<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">',
        f'  <assemblyIdentity type="win32" name="{MANIFEST_IDENTITY_NAME}" version="{ver}" processorArchitecture="amd64"/>',
        "  <description>Hydrogen program</description>",
        '  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3">',
        "    <security>",
        "      <requestedPrivileges>",
        '        <requestedExecutionLevel level="asInvoker" uiAccess="false"/>',
        "      </requestedPrivileges>",
        "    </security>",
        "  </trustInfo>",
        '  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">',
        "    <application>",
        "      <!-- Windows 7 -->",
        '      <supportedOS Id="{35138b9a-5d96-4fbd-8e2d-a2440225f93a}"/>',
        "      <!-- Windows 8 -->",
        '      <supportedOS Id="{4a2f28e3-53b9-4441-ba9c-d69d4a4a6e38}"/>',
        "      <!-- Windows 8.1 -->",
        '      <supportedOS Id="{1f676c76-80e1-4239-95bb-83d0f6d0da78}"/>',
        "      <!-- Windows 10 and Windows 11 -->",
        '      <supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/>',
        "    </application>",
        "  </compatibility>",
        '  <application xmlns="urn:schemas-microsoft-com:asm.v3">',
        "    <windowsSettings>",
        '      <dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true</dpiAware>',
        '      <longPathAware xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">true</longPathAware>',
        "    </windowsSettings>",
        "  </application>",
        "</assembly>",
    ]
    return ("\n".join(lines) + "\n").encode("utf-8")


def build_resource_section(base_rva: int, resources) -> bytes:
    """Expected .rsrc serialization for [(type, id, lang, codepage, data)]."""
    resources = sorted(resources, key=lambda r: (r[0], r[1], r[2]))
    check(len(resources) > 0, "model: resource list is non-empty")
    types = []
    for r in resources:
        rtype, rid, lang, cp, data = r
        if not types or types[-1][0] != rtype:
            types.append((rtype, []))
        ids = types[-1][1]
        if not ids or ids[-1][0] != rid:
            ids.append((rid, []))
        ids[-1][1].append(r)

    off = 16 + 8 * len(types)
    type_off = []
    for _, ids in types:
        type_off.append(off)
        off += 16 + 8 * len(ids)
    id_off = []
    for _, ids in types:
        row = []
        for _, rs in ids:
            row.append(off)
            off += 16 + 8 * len(rs)
        id_off.append(row)
    data_entry_off = []
    for _ in resources:
        off = align4(off)
        data_entry_off.append(off)
        off += 16
    data_off = []
    for r in resources:
        off = align4(off)
        data_off.append(off)
        off += len(r[4])
    check(off <= 0xFFFFFFFF, "model: .rsrc fits 32-bit RVA space")
    check(base_rva + off <= 0x100000000, "model: .rsrc section RVA overflow")

    buf = bytearray(off)

    def write_dir(rel, entries):
        check(len(entries) <= 0xFFFF, "model: resource directory entry count")
        struct.pack_into("<IIHHHH", buf, rel, 0, 0, 0, 0, 0, len(entries))
        for i, (name, target) in enumerate(entries):
            struct.pack_into("<II", buf, rel + 16 + 8 * i, name, target)

    write_dir(0, [(t, 0x80000000 | type_off[i]) for i, (t, _) in enumerate(types)])
    for ti, (_, ids) in enumerate(types):
        write_dir(type_off[ti], [(rid, 0x80000000 | id_off[ti][j]) for j, (rid, _) in enumerate(ids)])
    for ti, (_, ids) in enumerate(types):
        for ij, (_, rs) in enumerate(ids):
            entries = []
            for r in rs:
                idx = resources.index(r)
                entries.append((r[2], data_entry_off[idx]))
            write_dir(id_off[ti][ij], entries)
    for idx, (rtype, rid, lang, cp, data) in enumerate(resources):
        struct.pack_into(
            "<IIII", buf, data_entry_off[idx], base_rva + data_off[idx], len(data), cp, 0
        )
        buf[data_off[idx] : data_off[idx] + len(data)] = data
    return bytes(buf)


def pe_checksum(image: bytes) -> int:
    """Standard PE CheckSum over a complete image with the field zeroed."""
    check(len(image) >= 0x40, "checksum: image holds a DOS header")
    pe = struct.unpack_from("<I", image, 0x3C)[0]
    ck = pe + 4 + 20 + 64
    check(ck + 4 <= len(image), "checksum: image holds the CheckSum field")
    check(pe + 4 <= len(image) and image[pe : pe + 4] == b"PE\x00\x00", "checksum: PE signature")

    def byte_at(i):
        return 0 if ck <= i < ck + 4 else image[i]

    total = 0
    n = len(image)
    i = 0
    while i + 1 < n:
        total += byte_at(i) | (byte_at(i + 1) << 8)
        total = (total & 0xFFFF) + (total >> 16)
        i += 2
    if i < n:
        total += byte_at(i)
        total = (total & 0xFFFF) + (total >> 16)
    total = (total & 0xFFFF) + (total >> 16)
    return total + n


def serialize_expected_image(exp) -> bytes:
    """Serialize the expected model to a full image (used to derive CheckSum)."""
    secs = exp["sections"]
    buf = bytearray(exp["size_of_headers"])
    buf[0:64] = DOS_HEADER
    buf[0x40:0x80] = DOS_STUB
    struct.pack_into("<I", buf, 0x80, 0x00004550)
    struct.pack_into(
        "<HHIIIHH",
        buf,
        0x84,
        0x8664,
        len(secs),
        0,
        0,
        0,
        0xF0,
        exp["characteristics"],
    )
    o = 0x98
    struct.pack_into("<HBB", buf, o, 0x20B, exp["linker_major"], exp["linker_minor"])
    struct.pack_into(
        "<IIIII",
        buf,
        o + 4,
        exp["size_of_code"],
        exp["size_of_initialized_data"],
        exp["size_of_uninitialized_data"],
        exp["entry"],
        exp["base_of_code"],
    )
    struct.pack_into("<Q", buf, o + 24, exp["image_base"])
    struct.pack_into("<II", buf, o + 32, exp["section_alignment"], exp["file_alignment"])
    struct.pack_into(
        "<HHHHHH",
        buf,
        o + 40,
        exp["os_major"],
        exp["os_minor"],
        exp["image_major"],
        exp["image_minor"],
        exp["subsystem_major"],
        exp["subsystem_minor"],
    )
    struct.pack_into("<II", buf, o + 52, exp["win32_version"], exp["size_of_image"])
    struct.pack_into("<I", buf, o + 60, exp["size_of_headers"])
    struct.pack_into("<I", buf, o + 64, 0)  # CheckSum is computed with this field zero
    struct.pack_into("<HH", buf, o + 68, exp["subsystem"], exp["dll_characteristics"])
    struct.pack_into(
        "<QQQQ",
        buf,
        o + 72,
        exp["stack_reserve"],
        exp["stack_commit"],
        exp["heap_reserve"],
        exp["heap_commit"],
    )
    struct.pack_into("<II", buf, o + 104, exp["loader_flags"], exp["num_dirs"])
    for i, (rva, size) in enumerate(exp["dirs"]):
        struct.pack_into("<II", buf, o + 112 + 8 * i, rva, size)
    st = o + 240
    for i, s in enumerate(secs):
        e = st + 40 * i
        name = s["name"].encode("ascii")
        check(len(name) <= 8, "model: section name fits Name[8]")
        buf[e : e + len(name)] = name
        struct.pack_into(
            "<IIIIIIHHI",
            buf,
            e + 8,
            s["virtual_size"],
            s["rva"],
            s["raw_size"],
            s["raw_offset"],
            0,
            0,
            0,
            0,
            s["characteristics"],
        )
    out = bytearray(buf)
    for s in secs:
        if s["raw_size"]:
            check(len(out) == s["raw_offset"], f"model: section {s['name']} raw offset")
            raw = bytearray(s["raw_size"])
            check(len(s["content"]) <= s["raw_size"], f"model: section {s['name']} content fits")
            raw[: len(s["content"])] = s["content"]
            out += raw
    return bytes(out)


def expected_layout(spec: FixtureSpec):
    """Compute the expected final image layout for a fixture spec."""
    opt = dict(DEFAULTS)
    opt.update(spec.options)
    image_base = opt["image_base"]
    fa = opt["file_alignment"]
    sa = opt["section_alignment"]

    user = []
    for s in spec.sections:
        if s.bss:
            content = bytearray()
            vsize = s.virtual_size
            raw_size = 0
            check(vsize > 0, f"model: .bss {s.name} virtual size")
        else:
            content = bytearray(s.data)
            vsize = max(s.virtual_size if s.virtual_size else len(content), len(content))
            raw_size = align_up(len(content), fa)
            check(vsize > 0, f"model: section {s.name} non-empty")
        user.append(
            {
                "name": s.name,
                "characteristics": s.characteristics,
                "rva": 0,
                "virtual_size": vsize,
                "raw_size": raw_size,
                "raw_offset": 0,
                "content": content,
            }
        )
    by_name = {s["name"]: s for s in user}
    check(len(by_name) == len(user), "model: unique section names")

    rva = sa
    for s in user:
        s["rva"] = rva
        rva = align_up(rva + s["virtual_size"], sa)

    # Generated .idata.
    imp = None
    idata_sec = None
    if spec.imports:
        base = rva
        info = import_layout(spec.imports, base)
        idata_bytes = serialize_idata(spec.imports, base)
        check(len(idata_bytes) == info["total"], "model: .idata serialization length")
        libs = []
        for i, (dll, funcs) in enumerate(spec.imports):
            libs.append(
                {
                    "dll": dll,
                    "ilt_rva": info["ilt"][i],
                    "iat_rva": info["iat"][i],
                    "name_rva": info["names"][i],
                    "functions": [
                        {
                            "name": fn,
                            "hint_name_rva": info["hint"][i][j],
                            "iat_rva": info["iat"][i] + 8 * j,
                        }
                        for j, fn in enumerate(funcs)
                    ],
                }
            )
        imp = {"libraries": libs, "info": info, "rva": base, "size": info["dir_size"]}
        idata_sec = {
            "name": ".idata",
            "characteristics": IDATA,
            "rva": base,
            "virtual_size": len(idata_bytes),
            "raw_size": align_up(len(idata_bytes), fa),
            "raw_offset": 0,
            "content": bytearray(idata_bytes),
        }
        rva = align_up(base + len(idata_bytes), sa)

    # Generated .rsrc (after .idata, before .reloc).
    rsrc_sec = None
    rsrc_bytes = b""
    version_blob = b""
    manifest_blob = b""
    if opt["add_default_resources"]:
        base = rva
        version_blob = build_version_info(opt)
        manifest_blob = build_manifest_xml(opt)
        resources = [
            (RT_VERSION, 1, RESOURCE_LANG_EN_US, RESOURCE_CODEPAGE_UNICODE, version_blob),
            (RT_MANIFEST, 1, RESOURCE_LANG_EN_US, RESOURCE_CODEPAGE_UTF8, manifest_blob),
        ]
        rsrc_bytes = build_resource_section(base, resources)
        rsrc_sec = {
            "name": ".rsrc",
            "characteristics": RSRC,
            "rva": base,
            "virtual_size": len(rsrc_bytes),
            "raw_size": align_up(len(rsrc_bytes), fa),
            "raw_offset": 0,
            "content": bytearray(rsrc_bytes),
        }
        rva = align_up(base + len(rsrc_bytes), sa)

    # Generated .reloc.
    reloc_targets = sorted(by_name[sec]["rva"] + off for sec, off in spec.relocs)
    reloc_sec = None
    reloc_bytes = b""
    if reloc_targets:
        base = rva
        reloc_bytes = serialize_relocs(reloc_targets)
        reloc_sec = {
            "name": ".reloc",
            "characteristics": RELOC,
            "rva": base,
            "virtual_size": len(reloc_bytes),
            "raw_size": align_up(len(reloc_bytes), fa),
            "raw_offset": 0,
            "content": bytearray(reloc_bytes),
        }
        rva = align_up(base + len(reloc_bytes), sa)
    size_of_image = rva

    # Apply the C++ selftest's in-place patches to copies of the section data.
    for sec_name, off, dll, fn in spec.patch_stubs:
        check(imp is not None, f"model: {spec.name}: stub patch requires imports")
        sec = by_name[sec_name]
        iat_rva = None
        for lib in imp["libraries"]:
            if lib["dll"].lower() == dll.lower():
                for f in lib["functions"]:
                    if f["name"] == fn:
                        iat_rva = f["iat_rva"]
        check(iat_rva is not None, f"model: {spec.name}: unknown stub import {dll}!{fn}")
        stub = make_stub(sec["rva"] + off, iat_rva)
        check(off + 6 <= len(sec["content"]), f"model: {spec.name}: stub patch inside section")
        sec["content"][off : off + 6] = stub
    # Relocated pointer fields hold the target's preferred VA (ImageBase +
    # target RVA); DIR64 adds (actual base - ImageBase) at load time.
    for sec_name, off, target in spec.patch_relocs:
        sec = by_name[sec_name]
        if target[0] == "va":
            value = image_base + by_name[target[1]]["rva"] + target[2]
        elif target[0] == "const":
            value = target[1]
        else:
            raise CheckError(f"model: bad patch target {target!r}")
        check(off + 8 <= len(sec["content"]), f"model: {spec.name}: reloc patch inside section")
        sec["content"][off : off + 8] = struct.pack("<Q", value)

    all_secs = list(user)
    if idata_sec is not None:
        all_secs.append(idata_sec)
    if rsrc_sec is not None:
        all_secs.append(rsrc_sec)
    if reloc_sec is not None:
        all_secs.append(reloc_sec)

    header_bytes = 0x80 + 4 + 20 + 240 + 40 * len(all_secs)
    size_of_headers = align_up(header_bytes, fa)
    check(size_of_headers <= sa, f"model: {spec.name}: headers fit below the first section")
    off = size_of_headers
    for s in all_secs:
        if s["raw_size"]:
            s["raw_offset"] = off
            off += s["raw_size"]
        else:
            s["raw_offset"] = 0
    file_size = off

    code_secs = [s for s in all_secs if s["characteristics"] & SECTION_CNT_CODE]
    check(bool(code_secs), f"model: {spec.name}: has a code section")
    base_of_code = code_secs[0]["rva"]
    size_of_code = sum(s["raw_size"] for s in all_secs if s["characteristics"] & SECTION_CNT_CODE)
    size_of_init = sum(s["raw_size"] for s in all_secs if s["characteristics"] & SECTION_CNT_INIT)
    size_of_uninit = sum(
        s["virtual_size"] for s in all_secs if s["characteristics"] & SECTION_CNT_UNINIT
    )

    has_relocs = reloc_sec is not None
    coff = IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_LARGE_ADDRESS_AWARE
    if not has_relocs:
        coff |= IMAGE_FILE_RELOCS_STRIPPED
    dll_chars = opt["dll_characteristics"]
    if not has_relocs:
        dll_chars &= ~(DLL_DYNAMIC_BASE | DLL_HIGH_ENTROPY_VA) & 0xFFFF

    entry = by_name[spec.entry[0]]["rva"] + spec.entry[1]
    dirs = [(0, 0)] * 16
    if imp is not None:
        dirs[1] = (imp["rva"], imp["size"])
        dirs[12] = (imp["info"]["iat_start_rva"], imp["info"]["iat_size"])
    if rsrc_sec is not None:
        dirs[2] = (rsrc_sec["rva"], len(rsrc_bytes))
    if reloc_sec is not None:
        dirs[5] = (reloc_sec["rva"], len(reloc_bytes))

    exp = {
        "characteristics": coff,
        "dll_characteristics": dll_chars,
        "linker_major": opt["linker_major"],
        "linker_minor": opt["linker_minor"],
        "os_major": opt["os_major"],
        "os_minor": opt["os_minor"],
        "image_major": opt["image_major"],
        "image_minor": opt["image_minor"],
        "subsystem_major": opt["subsystem_major"],
        "subsystem_minor": opt["subsystem_minor"],
        "subsystem": opt["subsystem"],
        "image_base": opt["image_base"],
        "section_alignment": sa,
        "file_alignment": fa,
        "stack_reserve": opt["stack_reserve"],
        "stack_commit": opt["stack_commit"],
        "heap_reserve": opt["heap_reserve"],
        "heap_commit": opt["heap_commit"],
        "win32_version": 0,
        "checksum": 0,
        "loader_flags": 0,
        "num_dirs": 16,
        "size_of_code": size_of_code,
        "size_of_initialized_data": size_of_init,
        "size_of_uninitialized_data": size_of_uninit,
        "entry": entry,
        "base_of_code": base_of_code,
        "size_of_image": size_of_image,
        "size_of_headers": size_of_headers,
        "dirs": dirs,
        "file_size": file_size,
        "sections": all_secs,
        "imports": imp["libraries"] if imp is not None else None,
        "imports_rva": imp["rva"] if imp is not None else 0,
        "relocs_rvas": reloc_targets if reloc_sec is not None else None,
        "resources": rsrc_sec is not None,
        "compute_checksum": opt["compute_checksum"],
        "add_default_resources": opt["add_default_resources"],
        "version_blob_length": len(version_blob) if rsrc_sec is not None else 0,
        "manifest_blob_length": len(manifest_blob) if rsrc_sec is not None else 0,
        "version": (
            opt["version_major"],
            opt["version_minor"],
            opt["version_patch"],
            opt["version_build"],
        ),
    }
    if opt["compute_checksum"]:
        expected_bytes = serialize_expected_image(exp)
        check(
            len(expected_bytes) == file_size,
            f"model: {spec.name}: serialized expected image size equals file_size",
        )
        exp["checksum"] = pe_checksum(expected_bytes)
    return exp


# ---------------------------------------------------------------------------
# Independent PE32+ parser
# ---------------------------------------------------------------------------


def u16(b, off):
    return struct.unpack_from("<H", b, off)[0]


def u32(b, off):
    return struct.unpack_from("<I", b, off)[0]


def u64(b, off):
    return struct.unpack_from("<Q", b, off)[0]


def is_power_of_two(v):
    return v != 0 and (v & (v - 1)) == 0


def rva_to_off(pe, rva, size, what):
    """Map an RVA range to a file offset; it must be file-backed section bytes."""
    for s in pe["sections"]:
        rel = rva - s["rva"]
        if rel < 0:
            continue
        limit = min(s["raw_size"], s["virtual_size"])
        if rel + size <= limit:
            off = s["raw_offset"] + rel
            check(off + size <= len(pe["data"]), f"{what}: RVA 0x{rva:x} maps outside the file")
            return off
    raise CheckError(f"{what}: RVA 0x{rva:x} (+{size}) is not inside file-backed section bytes")


def read_cstr(pe, rva, what):
    for s in pe["sections"]:
        rel = rva - s["rva"]
        if rel < 0:
            continue
        limit = min(s["raw_size"], s["virtual_size"])
        if rel < limit:
            start = s["raw_offset"] + rel
            end = s["raw_offset"] + limit
            chunk = pe["data"][start:end]
            zero = chunk.find(b"\x00")
            check(zero >= 0, f"{what}: unterminated string at RVA 0x{rva:x}")
            try:
                return chunk[:zero].decode("ascii")
            except UnicodeDecodeError as exc:
                raise CheckError(f"{what}: non-ASCII name at RVA 0x{rva:x}: {exc}") from None
    raise CheckError(f"{what}: string RVA 0x{rva:x} is not inside file-backed section bytes")


def parse_imports(pe):
    dirs = pe["dirs"]
    rva, size = dirs[1]
    iat_dir_rva, iat_dir_size = dirs[12]
    if rva == 0:
        check_eq(size, 0, "import directory size is zero when RVA is zero")
        check_eq((iat_dir_rva, iat_dir_size), (0, 0), "IAT directory is zero without imports")
        check(not any(s["name"] == ".idata" for s in pe["sections"]), "no .idata section without imports")
        return None

    check(size >= 20 and size % 20 == 0, "import directory size is a positive multiple of 20")
    rva_to_off(pe, rva, size, "import directory table")
    data = pe["data"]

    # Import Directory Table, terminated by one all-zero descriptor that ends
    # exactly at DataDirectory[1].Size.
    descs = []
    k = 0
    while True:
        check((k + 1) * 20 <= size, "import directory has a null terminator within its size")
        off = rva_to_off(pe, rva + 20 * k, 20, "import descriptor")
        ilt_rva, timestamp, forwarder, name_rva, first_thunk = struct.unpack_from("<IIIII", data, off)
        k += 1
        if ilt_rva == 0 and timestamp == 0 and forwarder == 0 and name_rva == 0 and first_thunk == 0:
            break
        check(timestamp == 0, "import descriptor TimeDateStamp is zero")
        check(forwarder == 0, "import descriptor ForwarderChain is zero")
        check(ilt_rva != 0 and name_rva != 0 and first_thunk != 0, "import descriptor fields are non-zero")
        descs.append((ilt_rva, name_rva, first_thunk))
    check_eq(k * 20, size, "import directory size equals descriptor table + terminator")
    check(len(descs) >= 1, "import directory has at least one descriptor")

    def section_of(addr, size=1):
        for idx, s in enumerate(pe["sections"]):
            rel = addr - s["rva"]
            if 0 <= rel and rel + size <= min(s["raw_size"], s["virtual_size"]):
                return idx
        return None

    libs = []
    iat_spans = []
    used_sections = {section_of(rva, size)}
    for ilt_rva, name_rva, iat_rva in descs:
        dll = read_cstr(pe, name_rva, "import DLL name")
        check(dll != "", "import DLL name is non-empty")
        used_sections.add(section_of(name_rva))
        check(ilt_rva % 8 == 0, f"DLL {dll}: ILT RVA is 8-byte aligned")
        check(iat_rva % 8 == 0, f"DLL {dll}: IAT RVA is 8-byte aligned")
        used_sections.add(section_of(ilt_rva))
        used_sections.add(section_of(iat_rva))

        def read_thunks(start_rva, what):
            vals = []
            while True:
                off = rva_to_off(pe, start_rva + 8 * len(vals), 8, what)
                v = struct.unpack_from("<Q", data, off)[0]
                if v == 0:
                    break
                check(v <= 0xFFFFFFFF, f"{what}: entry {len(vals)} is a 32-bit RVA")
                vals.append(v)
                check(len(vals) < 100000, f"{what}: runaway thunk table")
            return vals

        ilt_vals = read_thunks(ilt_rva, f"DLL {dll} ILT")
        iat_vals = read_thunks(iat_rva, f"DLL {dll} IAT")
        check(len(ilt_vals) >= 1, f"DLL {dll}: imports at least one function")
        check_eq(len(ilt_vals), len(iat_vals), f"DLL {dll}: ILT and IAT entry counts match")
        check_eq(ilt_vals, iat_vals, f"DLL {dll}: ILT and IAT initial values match")

        funcs = []
        for j, thunk in enumerate(ilt_vals):
            check(thunk % 2 == 0, f"DLL {dll}: hint/name RVA 0x{thunk:x} is even")
            hint = u16(data, rva_to_off(pe, thunk, 2, f"DLL {dll} hint"))
            check_eq(hint, 0, f"DLL {dll}: import hint is zero")
            fn = read_cstr(pe, thunk + 2, f"DLL {dll} function name")
            check(fn != "", f"DLL {dll}: import function name is non-empty")
            used_sections.add(section_of(thunk))
            funcs.append(
                {
                    "name": fn,
                    "hint_name_rva": thunk,
                    "ilt_rva": ilt_rva + 8 * j,
                    "iat_rva": iat_rva + 8 * j,
                    "ilt_value": ilt_vals[j],
                    "iat_value": iat_vals[j],
                }
            )
        libs.append(
            {
                "dll": dll,
                "ilt_rva": ilt_rva,
                "iat_rva": iat_rva,
                "name_rva": name_rva,
                "functions": funcs,
            }
        )
        iat_spans.append((iat_rva, (len(ilt_vals) + 1) * 8))

    check(len({lib["dll"].lower() for lib in libs}) == len(libs), "import DLL names are unique case-insensitively")
    total_funcs = 0
    for lib in libs:
        names = [f["name"] for f in lib["functions"]]
        check(len(set(names)) == len(names), f"DLL {lib['dll']}: function names are unique")
        total_funcs += len(names)
    check(total_funcs >= 1, "at least one imported function")

    # IAT directory: all IATs contiguous in descriptor order, including the
    # per-DLL null terminator.
    check(iat_dir_rva != 0 and iat_dir_size > 0, "IAT directory is populated")
    check_eq(iat_spans[0][0], iat_dir_rva, "IAT directory starts at the first IAT")
    expected_start = iat_dir_rva
    for start, length in iat_spans:
        check_eq(start, expected_start, "IATs are contiguous in descriptor order")
        check(start % 8 == 0, "IAT starts are 8-byte aligned")
        expected_start += length
    check_eq(iat_dir_size, expected_start - iat_dir_rva, "IAT directory size covers all IATs + terminators")

    # All import data resides in one .idata section, which starts at the
    # descriptor table and ends right after the last hint/name or DLL name.
    check(None not in used_sections and len(used_sections) == 1, "all import data lies in one section")
    idata_idx = next(iter(used_sections))
    idata = pe["sections"][idata_idx]
    check_eq(idata["name"], ".idata", "import data section is .idata")
    check_eq(idata["rva"], rva, "import directory starts at .idata")
    ends = [lib["name_rva"] + len(lib["dll"].encode("ascii")) + 1 for lib in libs]
    for lib in libs:
        for f in lib["functions"]:
            ends.append(f["hint_name_rva"] + 2 + len(f["name"].encode("ascii")) + 1)
            check(f["hint_name_rva"] + 2 + len(f["name"].encode("ascii")) + 1 <= idata["rva"] + idata["virtual_size"], "hint/name inside .idata")
    check_eq(idata["rva"] + idata["virtual_size"], max(ends), ".idata ends after the last name")
    return {
        "libraries": libs,
        "rva": rva,
        "size": size,
        "iat_dir_rva": iat_dir_rva,
        "iat_dir_size": iat_dir_size,
        "idata_index": idata_idx,
    }


def parse_relocs(pe):
    rva, size = pe["dirs"][5]
    if rva == 0:
        check_eq(size, 0, "base relocation directory size is zero when RVA is zero")
        check(not any(s["name"] == ".reloc" for s in pe["sections"]), "no .reloc section without relocations")
        return None

    check(size >= 8, "base relocation directory is non-empty")
    off = rva_to_off(pe, rva, size, "base relocation directory")
    data = pe["data"]
    end = off + size
    pos = off
    blocks = []
    rvas = []
    prev_page = -1
    while pos < end:
        check(pos + 8 <= end, "base relocation block header fits directory size")
        page, block_size = struct.unpack_from("<II", data, pos)
        check(block_size >= 8 and block_size % 4 == 0, "base relocation BlockSize is a multiple of 4 and >= 8")
        check(pos + block_size <= end, "base relocation block fits directory size")
        check(page % 0x1000 == 0, "base relocation PageRVA is 4 KiB aligned")
        check(page > prev_page, "base relocation pages are strictly ascending")
        prev_page = page
        n = (block_size - 8) // 2
        check(n >= 1, "base relocation block has at least one entry")
        entries = list(struct.unpack_from(f"<{n}H", data, pos + 8))
        dir64 = []
        seen_abs = False
        for idx, e in enumerate(entries):
            rtype, roff = e >> 12, e & 0xFFF
            if rtype == 10:
                check(not seen_abs, "DIR64 entries precede any ABSOLUTE padding")
                dir64.append(roff)
            elif rtype == 0:
                check(idx == n - 1, "ABSOLUTE is only the final entry of a block")
                check_eq(roff, 0, "ABSOLUTE padding offset is zero")
                seen_abs = True
            else:
                raise CheckError(f"unexpected base relocation type {rtype} in .reloc")
        check(len(dir64) >= 1, "base relocation block has at least one DIR64 entry")
        if seen_abs:
            check(len(dir64) % 2 == 1, "ABSOLUTE padding is present iff the DIR64 count is odd")
        else:
            check(len(dir64) % 2 == 0, "odd DIR64 count must be followed by ABSOLUTE padding")
        check(dir64 == sorted(dir64), "DIR64 offsets are sorted within a block")
        check(len(set(dir64)) == len(dir64), "DIR64 offsets are unique within a block")
        for roff in dir64:
            check(roff % 8 == 0, "DIR64 offset is 8-byte aligned")
            target = page + roff
            check_eq(target % 8, 0, "relocation target RVA is 8-byte aligned")
            rva_to_off(pe, target, 8, "base relocation target")
            rvas.append(target)
        blocks.append({"page": page, "block_size": block_size, "offsets": dir64})
        pos += block_size
    check_eq(pos, end, "base relocation blocks exactly fill the directory size")
    check_eq(rvas, sorted(rvas), "relocation RVAs are strictly ascending")
    check(len(set(rvas)) == len(rvas), "relocation RVAs are unique")

    reloc_secs = [s for s in pe["sections"] if s["name"] == ".reloc"]
    check_eq(len(reloc_secs), 1, "exactly one .reloc section")
    rs = reloc_secs[0]
    check_eq(rs["rva"], rva, "base relocation directory starts at .reloc")
    check_eq(rs["virtual_size"], size, ".reloc VirtualSize equals the base relocation directory size")
    return {"rvas": rvas, "blocks": blocks, "rva": rva, "size": size}


def _utf16z_at(blob: bytes, start: int, end: int, what: str):
    """Read a NUL-terminated UTF-16LE string at `start` within [start, end)."""
    pos = start
    while pos + 2 <= end:
        if blob[pos : pos + 2] == b"\x00\x00":
            raw = blob[start:pos]
            check(len(raw) % 2 == 0, f"{what}: UTF-16LE string length is even")
            try:
                text = raw.decode("utf-16-le")
            except UnicodeDecodeError as exc:
                raise CheckError(f"{what}: invalid UTF-16LE string: {exc}") from None
            return text, pos + 2
        pos += 2
    raise CheckError(f"{what}: unterminated UTF-16LE string")


def parse_version_info(blob: bytes, what: str) -> dict:
    """Parse and validate a generated VS_VERSION_INFO resource."""
    check(len(blob) >= 12, f"{what}: VS_VERSION_INFO is non-empty")
    check(len(blob) % 4 == 0, f"{what}: VS_VERSION_INFO size is 4-byte aligned")

    def parse_block(off: int, end: int, ctx: str) -> dict:
        check(off % 4 == 0, f"{ctx}: block offset is 4-byte aligned")
        check(off + 6 <= end, f"{ctx}: block header fits")
        wlen, vlen, wtype = struct.unpack_from("<HHH", blob, off)
        check(wlen >= 6, f"{ctx}: wLength is at least the header")
        check(off + wlen <= end, f"{ctx}: block wLength fits its parent")
        key, key_end = _utf16z_at(blob, off + 6, off + wlen, f"{ctx} key")
        check(key != "", f"{ctx}: block key is non-empty")
        check(all(ord(c) < 0x80 for c in key), f"{ctx}: block key is ASCII")
        check(wtype in (0, 1), f"{ctx}: wType is 0 (binary) or 1 (text)")
        value_start = align4(key_end)
        check(value_start <= off + wlen, f"{ctx}: value starts inside the block")
        value_len = vlen * 2 if wtype == 1 else vlen
        check(value_start + value_len <= off + wlen, f"{ctx}: value fits the block")
        value = blob[value_start : value_start + value_len]
        if wtype == 1 and vlen > 0:
            check(value[-2:] == b"\x00\x00", f"{ctx}: text value is NUL-terminated")
        return {
            "off": off,
            "end": off + wlen,
            "wlen": wlen,
            "vlen": vlen,
            "type": wtype,
            "key": key,
            "value": value,
            "value_start": value_start,
            "children_start": align4(value_start + value_len),
        }

    def children_of(block: dict, ctx: str):
        out = []
        pos = align4(block["children_start"])
        end = block["end"]
        while pos < end:
            child = parse_block(pos, end, f"{ctx}/{block['key']}")
            out.append(child)
            pos = align4(child["end"])
        check_eq(pos, align4(end), f"{ctx}/{block['key']}: child blocks end at parent wLength")
        return out

    root = parse_block(0, len(blob), f"{what} root")
    check_eq(root["off"], 0, f"{what}: root block starts at offset 0")
    check_eq(root["key"], "VS_VERSION_INFO", f"{what}: root key")
    check_eq(root["type"], 0, f"{what}: root wType is binary (0)")
    check_eq(root["vlen"], 52, f"{what}: root wValueLength is sizeof(VS_FIXEDFILEINFO)")
    check_eq(root["end"], len(blob), f"{what}: root wLength covers the whole resource")
    check_eq(root["value_start"], 40, f"{what}: VS_FIXEDFILEINFO starts at offset 40")
    (
        signature,
        struc_version,
        file_ms,
        file_ls,
        product_ms,
        product_ls,
        flags_mask,
        flags,
        file_os,
        file_type,
        file_subtype,
        date_ms,
        date_ls,
    ) = struct.unpack("<13I", root["value"])
    check_hex(signature, 0xFEEF04BD, f"{what}: VS_FIXEDFILEINFO signature")
    check_hex(struc_version, 0x00010000, f"{what}: VS_FIXEDFILEINFO struc version")
    check_hex(flags_mask, 0x0000003F, f"{what}: dwFileFlagsMask")
    check_eq(flags, 0, f"{what}: dwFileFlags")
    check_hex(file_os, 0x00040004, f"{what}: dwFileOS is VOS_NT_WINDOWS32")
    check_eq(file_type, 0x00000001, f"{what}: dwFileType is VFT_APP")
    check_eq(file_subtype, 0, f"{what}: dwFileSubtype is VFT2_UNKNOWN")
    check_eq(date_ms, 0, f"{what}: dwFileDateMS")
    check_eq(date_ls, 0, f"{what}: dwFileDateLS")
    file_version = (file_ms >> 16, file_ms & 0xFFFF, file_ls >> 16, file_ls & 0xFFFF)
    product_version = (
        product_ms >> 16,
        product_ms & 0xFFFF,
        product_ls >> 16,
        product_ls & 0xFFFF,
    )
    file_version_str = ".".join(str(v) for v in file_version)
    product_version_str = ".".join(str(v) for v in product_version)

    root_children = children_of(root, what)
    check_eq(
        [c["key"] for c in root_children],
        ["StringFileInfo", "VarFileInfo"],
        f"{what}: root children are StringFileInfo then VarFileInfo",
    )
    check(
        all(c["type"] == 1 and c["vlen"] == 0 for c in root_children),
        f"{what}: StringFileInfo/VarFileInfo are text containers with empty values",
    )

    # StringFileInfo -> one StringTable (040904B0) -> sorted string blocks.
    sfi_children = children_of(root_children[0], what)
    check_eq(len(sfi_children), 1, f"{what}: StringFileInfo has one StringTable")
    table = sfi_children[0]
    check_eq(table["key"], VERSION_STRING_TABLE, f"{what}: StringTable key is 040904B0")
    check(table["type"] == 1 and table["vlen"] == 0, f"{what}: StringTable container flags")
    table_children = children_of(table, what)
    keys = [c["key"] for c in table_children]
    check_eq(keys, sorted(keys), f"{what}: string keys are sorted ascending")
    check_eq(len(set(keys)), len(keys), f"{what}: string keys are unique")
    strings = {}
    for child in table_children:
        check_eq(child["type"], 1, f"{what}/{child['key']}: wType is text (1)")
        check(child["vlen"] >= 1, f"{what}/{child['key']}: wValueLength includes the NUL")
        raw = child["value"]
        check(raw[-2:] == b"\x00\x00", f"{what}/{child['key']}: value ends with NUL")
        try:
            text = raw[:-2].decode("utf-16-le")
        except UnicodeDecodeError as exc:
            raise CheckError(f"{what}/{child['key']}: invalid UTF-16LE value: {exc}") from None
        check_eq(child["vlen"], len(text) + 1, f"{what}/{child['key']}: wValueLength in WCHARs")
        check_eq(len(raw), 2 * child["vlen"], f"{what}/{child['key']}: value byte length")
        strings[child["key"]] = text
    expected_strings = dict(VERSION_STRINGS)
    expected_strings["FileVersion"] = file_version_str
    expected_strings["ProductVersion"] = product_version_str
    check_eq(strings, expected_strings, f"{what}: StringFileInfo values")
    check_eq(file_version_str, product_version_str, f"{what}: file and product versions agree")

    # VarFileInfo -> Translation (lang 0x0409, code page 1200).
    vfi_children = children_of(root_children[1], what)
    check_eq(len(vfi_children), 1, f"{what}: VarFileInfo has one child")
    translation = vfi_children[0]
    check_eq(translation["key"], "Translation", f"{what}: VarFileInfo child key")
    check_eq(translation["type"], 0, f"{what}: Translation is binary (0)")
    check_eq(translation["vlen"], 4, f"{what}: Translation is two WORDs")
    check_eq(
        struct.unpack("<HH", translation["value"]),
        (RESOURCE_LANG_EN_US, RESOURCE_CODEPAGE_UNICODE),
        f"{what}: Translation (0x0409, 1200)",
    )
    return {
        "file_version": file_version,
        "product_version": product_version,
        "file_version_string": file_version_str,
        "product_version_string": product_version_str,
        "strings": strings,
        "string_table": table["key"],
        "translation": (RESOURCE_LANG_EN_US, RESOURCE_CODEPAGE_UNICODE),
        "wlength": root["wlen"],
    }


def parse_manifest(data: bytes, what: str) -> dict:
    """Parse and validate the generated UTF-8 RT_MANIFEST XML."""
    check(len(data) > 0, f"{what}: manifest is non-empty")
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError as exc:
        raise CheckError(f"{what}: manifest is not valid UTF-8: {exc}") from None
    check_eq(text.encode("utf-8"), data, f"{what}: manifest round-trips as UTF-8")
    check(not text.startswith("\ufeff"), f"{what}: manifest has no UTF-8 BOM")
    check(text.startswith('<?xml version="1.0" encoding="UTF-8"'), f"{what}: XML prolog")
    check("\r" not in text, f"{what}: manifest uses LF line endings")
    try:
        root = ET.fromstring(text)
    except ET.ParseError as exc:
        raise CheckError(f"{what}: manifest is not well-formed XML: {exc}") from None
    check_eq(root.tag, "{urn:schemas-microsoft-com:asm.v1}assembly", f"{what}: assembly root")
    check_eq(root.attrib.get("manifestVersion"), "1.0", f"{what}: manifestVersion")
    identity = root.find("{urn:schemas-microsoft-com:asm.v1}assemblyIdentity")
    check(identity is not None, f"{what}: assemblyIdentity present")
    check_eq(identity.attrib.get("type"), "win32", f"{what}: assemblyIdentity type")
    check_eq(
        identity.attrib.get("name"), MANIFEST_IDENTITY_NAME, f"{what}: assemblyIdentity name"
    )
    check_eq(
        identity.attrib.get("processorArchitecture"),
        "amd64",
        f"{what}: assemblyIdentity processorArchitecture",
    )
    version = identity.attrib.get("version")
    version_parts = version.split(".") if version else []
    check(
        len(version_parts) == 4 and all(p.isdigit() for p in version_parts),
        f"{what}: assemblyIdentity version has four numeric components",
    )
    desc = root.find("{urn:schemas-microsoft-com:asm.v1}description")
    check(desc is not None and desc.text == "Hydrogen program", f"{what}: description")
    level = root.find(
        "{urn:schemas-microsoft-com:asm.v3}trustInfo"
        "/{urn:schemas-microsoft-com:asm.v3}security"
        "/{urn:schemas-microsoft-com:asm.v3}requestedPrivileges"
        "/{urn:schemas-microsoft-com:asm.v3}requestedExecutionLevel"
    )
    check(level is not None, f"{what}: requestedExecutionLevel present")
    check_eq(level.attrib.get("level"), "asInvoker", f"{what}: execution level asInvoker")
    check_eq(level.attrib.get("uiAccess"), "false", f"{what}: uiAccess false")
    compat = root.find("{urn:schemas-microsoft-com:compatibility.v1}compatibility")
    check(compat is not None, f"{what}: compatibility element present")
    supported = [
        e.attrib.get("Id")
        for e in compat.findall(
            "{urn:schemas-microsoft-com:compatibility.v1}application"
            "/{urn:schemas-microsoft-com:compatibility.v1}supportedOS"
        )
    ]
    check_eq(supported, MANIFEST_SUPPORTED_OS, f"{what}: supportedOS GUIDs")
    check(
        MANIFEST_WIN10_GUID in supported,
        f"{what}: Windows 10/11 supportedOS GUID present",
    )
    settings = {}
    for elem in root.iter():
        local = elem.tag.rsplit("}", 1)[-1]
        if local in ("dpiAware", "longPathAware"):
            check(local not in settings, f"{what}: duplicate {local} element")
            settings[local] = (elem.text or "").strip()
    check_eq(settings.get("dpiAware"), "true", f"{what}: dpiAware true")
    check_eq(settings.get("longPathAware"), "true", f"{what}: longPathAware true")
    return {
        "version": version,
        "identity": identity.attrib.get("name"),
        "level": level.attrib.get("level"),
        "ui_access": level.attrib.get("uiAccess"),
        "supported_os": supported,
        "dpi_aware": True,
        "long_path_aware": True,
        "bytes": len(data),
    }


def parse_resources(pe):
    """Parse and validate the generated .rsrc resource directory tree."""
    rva, size = pe["dirs"][2]
    if rva == 0:
        check_eq(size, 0, "resource directory size is zero when RVA is zero")
        return None
    check(size >= 16, "resource directory is non-empty")
    rsrc_secs = [s for s in pe["sections"] if s["name"] == ".rsrc"]
    check_eq(len(rsrc_secs), 1, "exactly one .rsrc section")
    rsrc = rsrc_secs[0]
    check_eq(rsrc["characteristics"], RSRC, ".rsrc characteristics are CNT_INIT | MEM_READ")
    check_eq(rsrc["rva"], rva, "resource directory starts at .rsrc")
    check_eq(rsrc["virtual_size"], size, ".rsrc VirtualSize equals the resource directory size")
    check(rsrc["raw_size"] >= size, ".rsrc raw size covers the resource directory")
    base = rva_to_off(pe, rva, size, "resource directory")
    blob = pe["data"][base : base + size]
    check_eq(len(blob), size, "resource section file bytes cover its directory size")

    metadata_ranges = []

    def read_dir(rel: int, level: int, path, what: str):
        check_eq(rel % 4, 0, f"{what}: directory offset is 4-byte aligned")
        check(rel + 16 <= len(blob), f"{what}: directory header fits in .rsrc")
        chars, ts, major, minor, named, ids = struct.unpack_from("<IIHHHH", blob, rel)
        check_eq(chars, 0, f"{what}: Characteristics zero")
        check_eq(ts, 0, f"{what}: TimeDateStamp zero")
        check_eq(major, 0, f"{what}: MajorVersion zero")
        check_eq(minor, 0, f"{what}: MinorVersion zero")
        check_eq(named, 0, f"{what}: no named entries (numeric IDs only)")
        check(ids >= 1, f"{what}: at least one ID entry")
        check(rel + 16 + 8 * ids <= len(blob), f"{what}: directory entries fit in .rsrc")
        metadata_ranges.append((rel, rel + 16 + 8 * ids))
        entries = []
        for i in range(ids):
            off = rel + 16 + 8 * i
            name, target = struct.unpack_from("<II", blob, off)
            check_eq(name & 0x80000000, 0, f"{what}: entry {i} uses an integer ID")
            check(name > 0, f"{what}: entry {i} ID is non-zero")
            if level < 2:
                check(
                    target & 0x80000000,
                    f"{what}: entry {i} is a subdirectory (high bit set)",
                )
                entries.append((name, target & 0x7FFFFFFF))
            else:
                check_eq(
                    target & 0x80000000,
                    0,
                    f"{what}: entry {i} points to an IMAGE_RESOURCE_DATA_ENTRY",
                )
                entries.append((name, target))
        names = [n for n, _ in entries]
        check_eq(names, sorted(names), f"{what}: entry IDs are sorted ascending")
        check_eq(len(set(names)), len(names), f"{what}: entry IDs are unique")
        return entries

    records = {}
    leaves = []  # (path, data-entry offset)

    def walk(rel: int, level: int, path):
        what = "resource " + "/".join("0x%x" % p if isinstance(p, int) else p for p in path)
        for name, target in read_dir(rel, level, path, what):
            child_path = path + (name,)
            if level < 2:
                walk(target, level + 1, child_path)
            else:
                leaves.append((child_path, target))

    walk(0, 0, ())
    check_eq(
        [p for p, _ in leaves],
        [(RT_VERSION, 1, RESOURCE_LANG_EN_US), (RT_MANIFEST, 1, RESOURCE_LANG_EN_US)],
        "resource leaves are RT_VERSION 1 and RT_MANIFEST 1 in language 0x0409",
    )

    data_spans = []
    prev_entry = -1
    for path, entry_off in leaves:
        what = "resource " + "/".join("0x%x" % p for p in path)
        check_eq(entry_off % 4, 0, f"{what}: data entry offset is 4-byte aligned")
        check(entry_off > prev_entry, f"{what}: data entries are in ascending order")
        prev_entry = entry_off
        check(entry_off + 16 <= len(blob), f"{what}: data entry fits in .rsrc")
        metadata_ranges.append((entry_off, entry_off + 16))
        data_rva, data_size, codepage, reserved = struct.unpack_from("<IIII", blob, entry_off)
        check_eq(reserved, 0, f"{what}: data entry Reserved is zero")
        check(data_size > 0, f"{what}: data entry Size is non-zero")
        check_eq(data_rva % 4, 0, f"{what}: data RVA is 4-byte aligned")
        check(
            rva <= data_rva and data_rva + data_size <= rva + size,
            f"{what}: data range lies inside .rsrc",
        )
        rel_data = data_rva - rva
        check(rel_data + data_size <= len(blob), f"{what}: data lies inside .rsrc bytes")
        data_off = rva_to_off(pe, data_rva, data_size, f"{what} data")
        check_eq(data_off, base + rel_data, f"{what}: data RVA maps to .rsrc + offset")
        payload = pe["data"][data_off : data_off + data_size]
        check_eq(len(payload), data_size, f"{what}: data payload length")
        data_spans.append((rel_data, rel_data + data_size, path))
        records[path] = {
            "data_rva": data_rva,
            "size": data_size,
            "codepage": codepage,
            "entry_offset": entry_off,
            "relative_data": rel_data,
            "payload": payload,
        }

    meta_end = max(end for _, end in metadata_ranges)
    spans = sorted(data_spans)
    for i, (start, end, path) in enumerate(spans):
        check(start >= meta_end, f"resource {path}: data starts after all metadata")
        check_eq(start % 4, 0, f"resource {path}: data offset is 4-byte aligned")
        if i > 0:
            check(start >= spans[i - 1][1], f"resource {path}: data does not overlap previous data")
    check_eq(spans[-1][1], size, "last resource data ends exactly at the end of .rsrc")
    check_eq(
        [p for _, _, p in spans],
        [p for p, _ in leaves],
        "resource data blocks are ordered like their data entries",
    )

    check_eq(
        records[(RT_VERSION, 1, RESOURCE_LANG_EN_US)]["codepage"],
        RESOURCE_CODEPAGE_UNICODE,
        "RT_VERSION data entry CodePage is 1200",
    )
    check_eq(
        records[(RT_MANIFEST, 1, RESOURCE_LANG_EN_US)]["codepage"],
        RESOURCE_CODEPAGE_UTF8,
        "RT_MANIFEST data entry CodePage is 65001 (UTF-8)",
    )
    version = parse_version_info(
        records[(RT_VERSION, 1, RESOURCE_LANG_EN_US)]["payload"], "RT_VERSION"
    )
    manifest = parse_manifest(
        records[(RT_MANIFEST, 1, RESOURCE_LANG_EN_US)]["payload"], "RT_MANIFEST"
    )
    check_eq(manifest["version"], version["file_version_string"], "manifest version matches version resource")
    return {
        "rva": rva,
        "size": size,
        "records": records,
        "version": version,
        "manifest": manifest,
    }


def parse_pe(data: bytes) -> dict:
    check(len(data) >= 0x200, "image is large enough for headers and at least one raw section")
    check_eq(data[:64], DOS_HEADER, "DOS header bytes")
    check_eq(len(DOS_STUB), 64, "test bug: DOS stub length")
    check_eq(data[0x40:0x80], DOS_STUB, "DOS stub bytes")
    pe_off = 0x80
    check_eq(data[pe_off : pe_off + 4], b"PE\x00\x00", "PE signature at e_lfanew")

    machine, nsec, timestamp, ptr_sym, nsym, size_opt, chars = struct.unpack_from(
        "<HHIIIHH", data, pe_off + 4
    )
    check_eq(machine, 0x8664, "COFF Machine is AMD64")
    check(timestamp == 0, "COFF TimeDateStamp is zero")
    check(ptr_sym == 0 and nsym == 0, "COFF symbol table fields are zero")
    check_eq(size_opt, 0xF0, "COFF SizeOfOptionalHeader is 240")
    check(1 <= nsec <= 0xFFFF, "COFF NumberOfSections is valid")
    opt = pe_off + 4 + 20
    check(opt + size_opt <= len(data), "optional header fits in the file")
    check_eq(u16(data, opt), 0x20B, "OptionalHeader magic is PE32+ (0x20B)")

    linker_major = data[opt + 2]
    linker_minor = data[opt + 3]
    size_code, size_init, size_uninit, entry, base_code = struct.unpack_from("<IIIII", data, opt + 4)
    image_base = u64(data, opt + 24)
    sa = u32(data, opt + 32)
    fa = u32(data, opt + 36)
    os_major, os_minor, img_major, img_minor, sub_major, sub_minor = struct.unpack_from(
        "<HHHHHH", data, opt + 40
    )
    win32_version = u32(data, opt + 52)
    size_image = u32(data, opt + 56)
    size_headers = u32(data, opt + 60)
    checksum = u32(data, opt + 64)
    subsystem = u16(data, opt + 68)
    dll_chars = u16(data, opt + 70)
    stack_reserve, stack_commit, heap_reserve, heap_commit = struct.unpack_from("<QQQQ", data, opt + 72)
    loader_flags = u32(data, opt + 104)
    num_dirs = u32(data, opt + 108)
    check_eq(num_dirs, 16, "NumberOfRvaAndSizes is 16")
    check_eq(opt + 112 + 16 * 8, opt + size_opt, "data directories end at the optional header end")
    dirs = [
        (u32(data, opt + 112 + 8 * i), u32(data, opt + 116 + 8 * i)) for i in range(16)
    ]
    for i, d in enumerate(dirs):
        if i not in (1, 2, 5, 12):
            check_eq(d, (0, 0), f"data directory {i} is zero")
    computed_checksum = pe_checksum(data)
    if checksum != 0:
        check_eq(checksum, computed_checksum, "CheckSum matches independent recomputation")
    check_eq(win32_version, 0, "Win32VersionValue is zero")
    check_eq(loader_flags, 0, "LoaderFlags is zero")
    check(image_base != 0 and image_base % 0x10000 == 0, "ImageBase is a non-zero 64 KiB multiple")
    check(is_power_of_two(fa) and 0x200 <= fa <= 0x10000, "FileAlignment is a power of two in 0x200..0x10000")
    check(is_power_of_two(sa) and sa >= 0x1000, "SectionAlignment is a power of two >= 0x1000")
    check(fa <= sa, "FileAlignment <= SectionAlignment")
    check(subsystem in SUBSYSTEMS, "Subsystem is a documented value")
    check((dll_chars & ~0xFFE0) == 0, "DllCharacteristics reserved bits are zero")
    check(stack_reserve == 0 or stack_commit <= stack_reserve, "stack commit <= reserve")
    check(heap_reserve == 0 or heap_commit <= heap_reserve, "heap commit <= reserve")
    check(size_image > 0 and size_image % sa == 0, "SizeOfImage is non-zero and SectionAlignment aligned")

    # Section table.
    sec_table = opt + size_opt
    check(sec_table + 40 * nsec <= len(data), "section table fits in the file")
    sections = []
    for i in range(nsec):
        e = sec_table + 40 * i
        raw_name = data[e : e + 8]
        name_bytes = raw_name.split(b"\x00", 1)[0]
        check(len(name_bytes) >= 1, "section name is non-empty")
        check_eq(raw_name, name_bytes + b"\x00" * (8 - len(name_bytes)), "section Name bytes are zero-padded")
        name = name_bytes.decode("ascii")
        vsize, va, rsize, roff, ptr_rel, ptr_lin, nrel, nlin, schars = struct.unpack_from(
            "<IIIIIIHHI", data, e + 8
        )
        check_eq(ptr_rel, 0, f"section {name}: PointerToRelocations is zero")
        check_eq(ptr_lin, 0, f"section {name}: PointerToLinenumbers is zero")
        check_eq(nrel, 0, f"section {name}: NumberOfRelocations is zero")
        check_eq(nlin, 0, f"section {name}: NumberOfLinenumbers is zero")
        sections.append(
            {
                "name": name,
                "characteristics": schars,
                "virtual_size": vsize,
                "rva": va,
                "raw_size": rsize,
                "raw_offset": roff,
                "raw": b"",
            }
        )

    table_end = sec_table + 40 * nsec
    check(size_headers % fa == 0, "SizeOfHeaders is FileAlignment aligned")
    check(table_end <= size_headers, "SizeOfHeaders covers the section table")
    check(size_headers <= sa, "SizeOfHeaders <= SectionAlignment (headers precede the first section)")
    check(size_headers <= len(data), "SizeOfHeaders lies within the file")
    check(all(x == 0 for x in data[table_end:size_headers]), "header padding is zero")

    expected_rva = sa
    prev_raw_end = size_headers
    for s in sections:
        check(s["virtual_size"] > 0, f"section {s['name']}: VirtualSize is non-zero")
        check_eq(s["rva"], expected_rva, f"section {s['name']}: RVA is the next SectionAlignment boundary")
        expected_rva = align_up(s["rva"] + s["virtual_size"], sa)
        check(
            (s["characteristics"] & (MEM_READ | MEM_WRITE | MEM_EXECUTE)) != 0,
            f"section {s['name']}: has a memory access flag",
        )
        flags = s["characteristics"] & (SECTION_CNT_CODE | SECTION_CNT_INIT | SECTION_CNT_UNINIT)
        if s["raw_size"] == 0:
            check_eq(s["raw_offset"], 0, f"section {s['name']}: raw-less section has PointerToRawData 0")
            check(
                (flags & SECTION_CNT_UNINIT) != 0 and (flags & (SECTION_CNT_CODE | SECTION_CNT_INIT)) == 0,
                f"section {s['name']}: raw-less section is UNINITIALIZED_DATA only",
            )
        else:
            check(
                (flags & (SECTION_CNT_CODE | SECTION_CNT_INIT)) != 0 and (flags & SECTION_CNT_UNINIT) == 0,
                f"section {s['name']}: file-backed section is code or initialized data",
            )
            check_eq(s["raw_size"] % fa, 0, f"section {s['name']}: SizeOfRawData FileAlignment aligned")
            check_eq(s["raw_offset"] % fa, 0, f"section {s['name']}: PointerToRawData FileAlignment aligned")
            check(s["raw_offset"] >= size_headers, f"section {s['name']}: raw data starts after headers")
            check(
                s["raw_offset"] >= prev_raw_end,
                f"section {s['name']}: raw data does not overlap the previous section",
            )
            check(
                s["raw_offset"] + s["raw_size"] <= len(data),
                f"section {s['name']}: raw data lies within the file",
            )
            raw = data[s["raw_offset"] : s["raw_offset"] + s["raw_size"]]
            check(
                all(x == 0 for x in raw[s["virtual_size"] :]),
                f"section {s['name']}: raw tail beyond VirtualSize is zero",
            )
            s["raw"] = raw
            prev_raw_end = s["raw_offset"] + s["raw_size"]
    check_eq(prev_raw_end, len(data), "file ends after the last raw section (no trailing bytes)")
    check_eq(size_image, expected_rva, "SizeOfImage is the aligned end of the last section")

    code_secs = [s for s in sections if s["characteristics"] & SECTION_CNT_CODE]
    check(len(code_secs) > 0, "image has a code section")
    check_eq(base_code, code_secs[0]["rva"], "BaseOfCode is the first code section RVA")
    check_eq(
        size_code,
        sum(s["raw_size"] for s in sections if s["characteristics"] & SECTION_CNT_CODE),
        "SizeOfCode equals the sum of code-section raw sizes",
    )
    check_eq(
        size_init,
        sum(s["raw_size"] for s in sections if s["characteristics"] & SECTION_CNT_INIT),
        "SizeOfInitializedData equals the sum of initialized-section raw sizes",
    )
    check_eq(
        size_uninit,
        sum(s["virtual_size"] for s in sections if s["characteristics"] & SECTION_CNT_UNINIT),
        "SizeOfUninitializedData equals the sum of .bss virtual sizes",
    )

    entry_ok = False
    for s in sections:
        if s["rva"] <= entry < s["rva"] + s["virtual_size"]:
            rel = entry - s["rva"]
            if (s["characteristics"] & (SECTION_CNT_CODE | MEM_EXECUTE)) == (
                SECTION_CNT_CODE | MEM_EXECUTE
            ) and rel < min(s["raw_size"], s["virtual_size"]):
                entry_ok = True
    check(entry_ok, "entry point lies inside initialized bytes of an executable code section")

    pe = {
        "data": data,
        "machine": machine,
        "num_sections": nsec,
        "time_date_stamp": timestamp,
        "ptr_symbols": ptr_sym,
        "num_symbols": nsym,
        "size_optional_header": size_opt,
        "characteristics": chars,
        "linker_major": linker_major,
        "linker_minor": linker_minor,
        "size_of_code": size_code,
        "size_of_initialized_data": size_init,
        "size_of_uninitialized_data": size_uninit,
        "entry": entry,
        "base_of_code": base_code,
        "image_base": image_base,
        "section_alignment": sa,
        "file_alignment": fa,
        "os_major": os_major,
        "os_minor": os_minor,
        "image_major": img_major,
        "image_minor": img_minor,
        "subsystem_major": sub_major,
        "subsystem_minor": sub_minor,
        "win32_version": win32_version,
        "size_of_image": size_image,
        "size_of_headers": size_headers,
        "checksum": checksum,
        "computed_checksum": computed_checksum,
        "subsystem": subsystem,
        "dll_characteristics": dll_chars,
        "stack_reserve": stack_reserve,
        "stack_commit": stack_commit,
        "heap_reserve": heap_reserve,
        "heap_commit": heap_commit,
        "loader_flags": loader_flags,
        "num_dirs": num_dirs,
        "dirs": dirs,
        "sections": sections,
        "file_size": len(data),
    }

    imports = parse_imports(pe)
    pe["imports"] = imports
    relocs = parse_relocs(pe)
    pe["relocs"] = relocs
    resources = parse_resources(pe)
    pe["resources"] = resources

    check(chars & IMAGE_FILE_EXECUTABLE_IMAGE, "COFF EXECUTABLE_IMAGE is set")
    check(chars & IMAGE_FILE_LARGE_ADDRESS_AWARE, "COFF LARGE_ADDRESS_AWARE is set")
    check_eq(
        chars & ~(IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_LARGE_ADDRESS_AWARE | IMAGE_FILE_RELOCS_STRIPPED),
        0,
        "COFF characteristics contain only the writer's three flags",
    )
    has_relocs = relocs is not None
    check_eq(bool(chars & IMAGE_FILE_RELOCS_STRIPPED), not has_relocs, "RELOCS_STRIPPED iff no relocations")
    if not has_relocs:
        check_eq(dll_chars & (DLL_DYNAMIC_BASE | DLL_HIGH_ENTROPY_VA), 0, "DYNAMIC_BASE/HIGH_ENTROPY_VA cleared without relocations")
    check_eq(any(s["name"] == ".reloc" for s in sections), has_relocs, ".reloc section iff relocations")
    check_eq(any(s["name"] == ".idata" for s in sections), imports is not None, ".idata section iff imports")
    if resources is not None:
        check(any(s["name"] == ".rsrc" for s in sections), "resource directory implies a .rsrc section")
    else:
        check_eq(dirs[2], (0, 0), "no resource directory when resources are absent")
    return pe


# ---------------------------------------------------------------------------
# Fixture specifications (source of truth for the C++ selftest's fixtures)
# ---------------------------------------------------------------------------


def stub_slot():
    """Placeholder for a 6-byte `FF 25 rel32` import stub plus two NOPs."""
    return bytes.fromhex("ff 25 00 00 00 00 90 90")


def make_specs():
    specs = []

    # minimal.exe: one .text section, exit-style code, no imports/relocations.
    specs.append(
        FixtureSpec(
            name="minimal.exe",
            sections=[
                SectionSpec(".text", TEXT, bytes.fromhex("48 83 ec 28 31 c0 48 83 c4 28 c3")),
            ],
            entry=(".text", 0),
            options={"add_default_resources": False},
        )
    )

    # imports_single.exe: one DLL, one duplicate function name in the C++
    # addImports call, two patched import stubs and a .rdata string.
    text = stub_slot() * 2 + bytes.fromhex("31 c0 c3")
    text = text.ljust(32, b"\x00")
    specs.append(
        FixtureSpec(
            name="imports_single.exe",
            sections=[
                SectionSpec(".text", TEXT, text),
                SectionSpec(".rdata", RDATA, b"Hello, PE64!\n\x00"),
            ],
            imports=[("KERNEL32.dll", ["ExitProcess", "WriteFile", "GetStdHandle"])],
            entry=(".text", 0),
            options={"add_default_resources": False},
            patch_stubs=[
                (".text", 0, "KERNEL32.dll", "ExitProcess"),
                (".text", 8, "KERNEL32.dll", "WriteFile"),
            ],
        )
    )

    # imports_multi.exe: three DLLs (case-variant merge and duplicate function
    # deduplication in the C++ builder), four patched stubs, 16 data bytes.
    specs.append(
        FixtureSpec(
            name="imports_multi.exe",
            sections=[
                SectionSpec(".text", TEXT, stub_slot() * 4),
                SectionSpec(".data", DATA, bytes(range(16))),
            ],
            imports=[
                ("KERNEL32.dll", ["ExitProcess", "GetStdHandle", "WriteFile", "CloseHandle"]),
                ("USER32.dll", ["MessageBoxW"]),
                ("ADVAPI32.dll", ["RegCloseKey", "RegOpenKeyExW"]),
            ],
            entry=(".text", 0),
            options={"add_default_resources": False},
            patch_stubs=[
                (".text", 0, "KERNEL32.dll", "ExitProcess"),
                (".text", 8, "USER32.dll", "MessageBoxW"),
                (".text", 16, "KERNEL32.dll", "CloseHandle"),
                (".text", 24, "ADVAPI32.dll", "RegCloseKey"),
            ],
        )
    )

    # reloc_basic.exe: .text/.rdata/.data/.bss, two imports, four relocations
    # (1 entry on .rdata's page, 3 entries on .data's page -> both odd, so both
    # blocks carry one ABSOLUTE padding entry).
    text = (
        bytes.fromhex("ff 25 00 00 00 00 90 90")
        + bytes.fromhex("b8 2a 00 00 00 c3")
        + bytes.fromhex("ff 25 00 00 00 00 90 90")
    ).ljust(32, b"\x00")
    rdata = b"\x00" * 8 + b"hi from rdata\n\x00" + b"\x00"
    specs.append(
        FixtureSpec(
            name="reloc_basic.exe",
            sections=[
                SectionSpec(".text", TEXT, text),
                SectionSpec(".rdata", RDATA, rdata),
                SectionSpec(".data", DATA, b"\x00" * 32),
                SectionSpec(".bss", BSS, b"", virtual_size=0x1234, bss=True),
            ],
            imports=[("KERNEL32.dll", ["ExitProcess", "WriteFile"])],
            relocs=[(".rdata", 0), (".data", 0), (".data", 8), (".data", 16)],
            entry=(".text", 0),
            options={"add_default_resources": False},
            patch_stubs=[
                (".text", 0, "KERNEL32.dll", "ExitProcess"),
                (".text", 16, "KERNEL32.dll", "WriteFile"),
            ],
            patch_relocs=[
                (".rdata", 0, ("va", ".rdata", 8)),
                (".data", 0, ("va", ".text", 8)),
                (".data", 8, ("va", ".rdata", 8)),
                (".data", 16, ("va", ".bss", 0)),
                (".data", 24, ("const", 0x1122334455667788)),
            ],
        )
    )

    # reloc_even.exe: no imports; .data has VirtualSize 0x1000 with 16 raw
    # bytes; two relocation sites on one page (even -> no padding).  The C++
    # selftest also uses this shape to check that plan() before addReloc() has
    # stable RVAs.
    specs.append(
        FixtureSpec(
            name="reloc_even.exe",
            sections=[
                SectionSpec(".text", TEXT, bytes.fromhex("31 c0 c3")),
                SectionSpec(".data", DATA, b"\x00" * 16, virtual_size=0x1000),
            ],
            relocs=[(".data", 0), (".data", 8)],
            entry=(".text", 0),
            options={"add_default_resources": False},
            patch_relocs=[
                (".data", 0, ("va", ".text", 0)),
                (".data", 8, ("va", ".data", 0)),
            ],
        )
    )

    # options_custom.exe: non-default ImageBase/alignments/subsystem/versions/
    # stack+heap sizes/linker version, one import and one relocation.
    specs.append(
        FixtureSpec(
            name="options_custom.exe",
            sections=[
                SectionSpec(".text", TEXT, bytes((i * 7 + 3) & 0xFF for i in range(300))),
                SectionSpec(".data", DATA, b"\x00" * 8),
            ],
            imports=[("KERNEL32.dll", ["ExitProcess"])],
            relocs=[(".data", 0)],
            entry=(".text", 0),
            options={
                "image_base": 0x180000000,
                "section_alignment": 0x2000,
                "file_alignment": 0x400,
                "subsystem": 2,
                "dll_characteristics": 0x0140,
                "os_major": 10,
                "os_minor": 0,
                "image_major": 2,
                "image_minor": 3,
                "subsystem_major": 6,
                "subsystem_minor": 1,
                "linker_major": 2,
                "linker_minor": 7,
                "stack_reserve": 0x200000,
                "stack_commit": 0x2000,
                "heap_reserve": 0x300000,
                "heap_commit": 0x4000,
                "add_default_resources": False,
            },
            patch_relocs=[(".data", 0, ("va", ".text", 0))],
        )
    )

    # default_resources.exe: default Options (checksum + generated .rsrc with
    # VS_VERSION_INFO 1.0.0.0 and the asInvoker/dpiAware manifest).
    specs.append(
        FixtureSpec(
            name="default_resources.exe",
            sections=[
                SectionSpec(".text", TEXT, bytes.fromhex("48 83 ec 28 31 c0 48 83 c4 28 c3")),
            ],
            entry=(".text", 0),
        )
    )

    # resources_custom.exe: version 2.3.4.5, one import, one DIR64 site;
    # .rsrc is emitted between .idata and .reloc.
    text = (
        stub_slot() + bytes.fromhex("b8 2a 00 00 00 c3")
    ).ljust(32, b"\x00")
    specs.append(
        FixtureSpec(
            name="resources_custom.exe",
            sections=[
                SectionSpec(".text", TEXT, text),
                SectionSpec(".data", DATA, b"\x00" * 16),
            ],
            imports=[("KERNEL32.dll", ["ExitProcess"])],
            relocs=[(".data", 0)],
            entry=(".text", 0),
            options={
                "version_major": 2,
                "version_minor": 3,
                "version_patch": 4,
                "version_build": 5,
            },
            patch_stubs=[(".text", 0, "KERNEL32.dll", "ExitProcess")],
            patch_relocs=[(".data", 0, ("va", ".text", 0))],
        )
    )

    # no_resources.exe: both metadata options disabled (bare .text, CheckSum 0).
    specs.append(
        FixtureSpec(
            name="no_resources.exe",
            sections=[
                SectionSpec(".text", TEXT, bytes.fromhex("48 83 ec 28 31 c0 48 83 c4 28 c3")),
            ],
            entry=(".text", 0),
            options={"add_default_resources": False, "compute_checksum": False},
        )
    )

    # resources_no_checksum.exe: default .rsrc with CheckSum left zero.
    specs.append(
        FixtureSpec(
            name="resources_no_checksum.exe",
            sections=[
                SectionSpec(".text", TEXT, bytes.fromhex("48 83 ec 28 31 c0 48 83 c4 28 c3")),
            ],
            entry=(".text", 0),
            options={"compute_checksum": False},
        )
    )
    return specs


# ---------------------------------------------------------------------------
# Fixture verification
# ---------------------------------------------------------------------------

HEADER_FIELDS = [
    "characteristics",
    "dll_characteristics",
    "linker_major",
    "linker_minor",
    "size_of_code",
    "size_of_initialized_data",
    "size_of_uninitialized_data",
    "entry",
    "base_of_code",
    "image_base",
    "section_alignment",
    "file_alignment",
    "os_major",
    "os_minor",
    "image_major",
    "image_minor",
    "subsystem_major",
    "subsystem_minor",
    "win32_version",
    "size_of_image",
    "size_of_headers",
    "checksum",
    "subsystem",
    "stack_reserve",
    "stack_commit",
    "heap_reserve",
    "heap_commit",
    "loader_flags",
    "num_dirs",
    "dirs",
    "file_size",
]


def verify_fixture(spec: FixtureSpec, data: bytes) -> None:
    exp = expected_layout(spec)
    pe = parse_pe(data)
    tag = spec.name

    for key in HEADER_FIELDS:
        want = exp[key]
        got = pe[key]
        if isinstance(want, int) and key in ("characteristics", "size_of_code", "size_of_initialized_data", "entry", "size_of_image"):
            check_hex(got, want, f"{tag}: {key}")
        else:
            check_eq(got, want, f"{tag}: {key}")

    # Section table and raw bytes (content + zero padding) compared exactly.
    got_secs = pe["sections"]
    want_secs = exp["sections"]
    check_eq([s["name"] for s in got_secs], [s["name"] for s in want_secs], f"{tag}: section names/order")
    for g, w in zip(got_secs, want_secs):
        for key in ("characteristics", "rva", "virtual_size", "raw_size", "raw_offset"):
            check_eq(g[key], w[key], f"{tag}: section {w['name']} {key}")
        raw = bytearray(w["raw_size"])
        check(len(w["content"]) <= len(raw), f"{tag}: model section {w['name']} content fits raw size")
        raw[: len(w["content"])] = w["content"]
        check_eq(g["raw"], bytes(raw), f"{tag}: section {w['name']} raw bytes (content + zero padding)")

    # Import tables: DLL order, function order, ILT/IAT/hint-name RVAs and the
    # complete .idata section bytes were all compared above; cross-check the
    # parsed tables themselves.
    if exp["imports"] is None:
        check(pe["imports"] is None, f"{tag}: no imports expected")
    else:
        check(pe["imports"] is not None, f"{tag}: imports expected")
        check_eq(pe["imports"]["rva"], exp["imports_rva"], f"{tag}: import directory RVA")
        check_eq(pe["imports"]["size"], 20 * (len(exp["imports"]) + 1), f"{tag}: import directory size")
        check_eq(pe["imports"]["iat_dir_rva"], exp["dirs"][12][0], f"{tag}: IAT directory RVA")
        check_eq(pe["imports"]["iat_dir_size"], exp["dirs"][12][1], f"{tag}: IAT directory size")
        got_libs = pe["imports"]["libraries"]
        want_libs = exp["imports"]
        check_eq([l["dll"] for l in got_libs], [l["dll"] for l in want_libs], f"{tag}: import DLL order")
        for gl, wl in zip(got_libs, want_libs):
            check_eq(gl["ilt_rva"], wl["ilt_rva"], f"{tag}: {wl['dll']} ILT RVA")
            check_eq(gl["iat_rva"], wl["iat_rva"], f"{tag}: {wl['dll']} IAT RVA")
            check_eq(gl["name_rva"], wl["name_rva"], f"{tag}: {wl['dll']} name RVA")
            check_eq([f["name"] for f in gl["functions"]], [f["name"] for f in wl["functions"]], f"{tag}: {wl['dll']} function order")
            for gf, wf in zip(gl["functions"], wl["functions"]):
                check_eq(gf["hint_name_rva"], wf["hint_name_rva"], f"{tag}: {wl['dll']}!{wf['name']} hint/name RVA")
                check_eq(gf["iat_rva"], wf["iat_rva"], f"{tag}: {wl['dll']}!{wf['name']} IAT slot RVA")
                check_eq(gf["iat_value"], wf["hint_name_rva"], f"{tag}: {wl['dll']}!{wf['name']} IAT initial value")

    # Relocations: parsed blocks were checked structurally; compare the sorted
    # RVA list (the .reloc section bytes were compared above).
    if exp["relocs_rvas"] is None:
        check(pe["relocs"] is None, f"{tag}: no relocations expected")
    else:
        check(pe["relocs"] is not None, f"{tag}: relocations expected")
        check_eq(pe["relocs"]["rvas"], exp["relocs_rvas"], f"{tag}: relocation RVAs")

    # CheckSum: field equals the independent recomputation iff enabled.
    if exp["compute_checksum"]:
        check(pe["checksum"] != 0, f"{tag}: CheckSum is computed")
        check_eq(pe["checksum"], pe["computed_checksum"], f"{tag}: CheckSum recomputation")
        check_eq(pe["checksum"], pe_checksum(data), f"{tag}: CheckSum field == pe_checksum()")
    else:
        check_eq(pe["checksum"], 0, f"{tag}: CheckSum is zero when compute_checksum is off")
        check_eq(pe["computed_checksum"], pe_checksum(data), f"{tag}: CheckSum still computable")
        check(pe["computed_checksum"] != 0, f"{tag}: disabled CheckSum would be non-zero")

    # Resources: expected tree matches the parsed .rsrc directory tree.
    if not exp["resources"]:
        check(pe["resources"] is None, f"{tag}: no resource directory expected")
        check_eq(exp["dirs"][2], (0, 0), f"{tag}: model resource directory is zero")
    else:
        res = pe["resources"]
        check(res is not None, f"{tag}: resource directory expected")
        check_eq((res["rva"], res["size"]), exp["dirs"][2], f"{tag}: resource directory (RVA, size)")
        version = res["version"]
        manifest = res["manifest"]
        want_version = exp["version"]
        want_string = ".".join(str(v) for v in want_version)
        check_eq(version["file_version"], want_version, f"{tag}: VS_FIXEDFILEINFO file version")
        check_eq(version["product_version"], want_version, f"{tag}: VS_FIXEDFILEINFO product version")
        check_eq(version["file_version_string"], want_string, f"{tag}: FileVersion string")
        check_eq(version["product_version_string"], want_string, f"{tag}: ProductVersion string")
        check_eq(
            version["strings"]["FileVersion"],
            want_string,
            f"{tag}: StringFileInfo FileVersion",
        )
        check_eq(
            version["strings"]["ProductVersion"],
            want_string,
            f"{tag}: StringFileInfo ProductVersion",
        )
        check_eq(version["strings"]["CompanyName"], "Hydrogen Project", f"{tag}: CompanyName")
        check_eq(
            version["strings"]["FileDescription"],
            "Hydrogen program",
            f"{tag}: FileDescription",
        )
        check_eq(version["strings"]["ProductName"], "Hydrogen", f"{tag}: ProductName")
        check_eq(version["strings"]["InternalName"], "program", f"{tag}: InternalName")
        check_eq(version["strings"]["OriginalFilename"], "program.exe", f"{tag}: OriginalFilename")
        check_eq(version["string_table"], VERSION_STRING_TABLE, f"{tag}: StringTable key")
        check_eq(
            version["translation"],
            (RESOURCE_LANG_EN_US, RESOURCE_CODEPAGE_UNICODE),
            f"{tag}: VarFileInfo Translation",
        )
        check_eq(version["wlength"], exp["version_blob_length"], f"{tag}: version resource length")
        check_eq(manifest["version"], want_string, f"{tag}: manifest assemblyIdentity version")
        check_eq(manifest["identity"], MANIFEST_IDENTITY_NAME, f"{tag}: manifest identity")
        check_eq(manifest["level"], "asInvoker", f"{tag}: manifest execution level")
        check_eq(manifest["ui_access"], "false", f"{tag}: manifest uiAccess")
        check(manifest["dpi_aware"], f"{tag}: manifest dpiAware")
        check(manifest["long_path_aware"], f"{tag}: manifest longPathAware")
        check_eq(
            manifest["supported_os"],
            MANIFEST_SUPPORTED_OS,
            f"{tag}: manifest supportedOS list",
        )
        check_eq(manifest["bytes"], exp["manifest_blob_length"], f"{tag}: manifest resource length")

    # Entry point offset inside its section.
    ent_sec, ent_off = spec.entry
    sec = next(s for s in pe["sections"] if s["name"] == ent_sec)
    check_eq(pe["entry"] - sec["rva"], ent_off, f"{tag}: entry offset within {ent_sec}")


# ---------------------------------------------------------------------------
# Golden hashes
# ---------------------------------------------------------------------------


def digest_files(run_dir: Path):
    out = {}
    for name in FIXTURE_NAMES:
        path = run_dir / name
        blob = path.read_bytes()
        out[name] = (len(blob), hashlib.sha256(blob).hexdigest())
    return out


def read_ref(path: Path):
    ref = {}
    for lineno, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if len(parts) != 3:
            raise CheckError(f"{path.name}:{lineno}: expected '<name> <size> <sha256>'")
        name, size, digest = parts
        try:
            ref[name] = (int(size, 10), digest.lower())
        except ValueError:
            raise CheckError(f"{path.name}:{lineno}: bad size {size!r}") from None
    return ref


def format_ref(digests) -> str:
    lines = [
        "# PE64 self-test golden output: fixture, size in bytes, SHA-256 of the complete .exe file.",
        "# Regenerate after an intentional byte-level change with:",
        "#   python3 tests/tools/pe64_selftest.py --write-ref",
    ]
    for name in FIXTURE_NAMES:
        size, digest = digests[name]
        lines.append(f"{name} {size} {digest}")
    return "\n".join(lines) + "\n"


# ---------------------------------------------------------------------------
# External tool validation (optional)
# ---------------------------------------------------------------------------


def _run(cmd, timeout=30):
    return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)


def find_pe_objdump():
    env = os.environ.get("PE64_OBJDUMP")
    candidates = []
    if env:
        candidates.append(env)
    candidates += [
        "x86_64-w64-mingw32-objdump",
        "x86_64-w64-mingw32-gobjdump",
        "objdump",
    ]
    seen = set()
    for cand in candidates:
        path = shutil.which(cand) if os.sep not in cand else (cand if os.path.isfile(cand) else None)
        if not path or path in seen:
            continue
        seen.add(path)
        try:
            info = _run([path, "-i"])
        except (OSError, subprocess.TimeoutExpired):
            continue
        if "pei-x86-64" in (info.stdout + info.stderr):
            return path
    return None


def find_llvm_readobj():
    env = os.environ.get("PE64_LLVM_READOBJ")
    candidates = []
    if env:
        candidates.append(env)
    candidates.append("llvm-readobj")
    candidates += [f"llvm-readobj-{v}" for v in range(21, 13, -1)]
    for cand in candidates:
        path = shutil.which(cand) if os.sep not in cand else (cand if os.path.isfile(cand) else None)
        if path:
            return path
    return None


def external_checks(specs, run_dir: Path):
    """Run optional third-party validators; returns (results, failures)."""
    results = []
    failures = []

    file_tool = shutil.which("file")
    if file_tool:
        ok = 0
        try:
            for spec in specs:
                proc = _run([file_tool, "-b", str(run_dir / spec.name)])
                desc = proc.stdout.strip()
                check(proc.returncode == 0, f"file exited {proc.returncode}: {proc.stderr.strip()}")
                check("PE32+ executable" in desc, f"{spec.name}: not described as PE32+ executable: {desc!r}")
                check("x86-64" in desc, f"{spec.name}: not described as x86-64: {desc!r}")
                sub = spec.options.get("subsystem", DEFAULTS["subsystem"])
                if sub == 3:
                    check("console" in desc, f"{spec.name}: expected console subsystem in file(1) output: {desc!r}")
                elif sub == 2:
                    check("GUI" in desc, f"{spec.name}: expected GUI subsystem in file(1) output: {desc!r}")
                ok += 1
            results.append(("file", f"{ok}/{len(specs)} fixtures recognized as PE32+ x86-64"))
        except CheckError as exc:
            failures.append(("file", str(exc)))
    else:
        results.append(("file", "SKIP (file(1) not found)"))

    objdump = find_pe_objdump()
    if objdump:
        try:
            for spec in specs:
                proc = _run([objdump, "-f", "-h", "-p", str(run_dir / spec.name)])
                out = proc.stdout
                check(proc.returncode == 0, f"{spec.name}: objdump exited {proc.returncode}: {proc.stderr.strip()[:200]}")
                check("pei-x86-64" in out, f"{spec.name}: objdump did not report file format pei-x86-64")
                expected_sections = [s.name for s in spec.sections]
                if spec.options.get("add_default_resources", True):
                    expected_sections.append(".rsrc")
                if spec.imports:
                    expected_sections.append(".idata")
                if spec.relocs:
                    expected_sections.append(".reloc")
                for sname in expected_sections:
                    check(sname in out, f"{spec.name}: section {sname} missing from objdump output")
                for dll, funcs in spec.imports:
                    check(dll in out, f"{spec.name}: DLL {dll} missing from objdump import output")
                    for fn in funcs:
                        check(fn in out, f"{spec.name}: import {fn} missing from objdump import output")
            results.append(("objdump", f"{len(specs)}/{len(specs)} fixtures accepted by {objdump}"))
        except (CheckError, OSError, subprocess.TimeoutExpired) as exc:
            failures.append(("objdump", str(exc)))
    else:
        results.append(("objdump", "SKIP (no objdump supporting pei-x86-64; set PE64_OBJDUMP to enable)"))

    llvm = find_llvm_readobj()
    if llvm:
        try:
            for spec in specs:
                proc = _run(
                    [llvm, "--file-headers", "--sections", "--coff-imports", "--coff-basereloc", str(run_dir / spec.name)]
                )
                out = proc.stdout
                if proc.returncode != 0 and ("unknown argument" in proc.stderr.lower() or "not found" in proc.stderr.lower()):
                    results.append(("llvm-readobj", f"SKIP ({Path(llvm).name} lacks expected flags: {proc.stderr.strip().splitlines()[0] if proc.stderr.strip() else 'error'})"))
                    break
                check(proc.returncode == 0, f"{spec.name}: llvm-readobj exited {proc.returncode}: {proc.stderr.strip()[:200]}")
                check("COFF-x86-64" in out or "AMD64" in out, f"{spec.name}: llvm-readobj did not report a COFF-x86-64 image")
                for dll, funcs in spec.imports:
                    check(dll in out, f"{spec.name}: DLL {dll} missing from llvm-readobj output")
                    for fn in funcs:
                        check(fn in out, f"{spec.name}: import {fn} missing from llvm-readobj output")
            else:
                results.append(("llvm-readobj", f"{len(specs)}/{len(specs)} fixtures accepted by {llvm}"))
        except (CheckError, OSError, subprocess.TimeoutExpired) as exc:
            failures.append(("llvm-readobj", str(exc)))
    else:
        results.append(("llvm-readobj", "SKIP (llvm-readobj not found; set PE64_LLVM_READOBJ to enable)"))

    results.append(("execution", "SKIP (no Windows or Wine loader available; runtime execution is not verified)"))
    return results, failures


# ---------------------------------------------------------------------------
# Driver
# ---------------------------------------------------------------------------


def compile_selftest(out_bin: Path, cxx: str):
    src_inc = REPO_ROOT / "src"
    cmd = [
        cxx,
        "-std=gnu++20",
        "-O2",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-I",
        str(src_inc),
        str(SELFTEST_SRC),
        str(PE64_SRC),
        "-o",
        str(out_bin),
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    return cmd, proc


def main(argv=None) -> int:
    global _checks
    parser = argparse.ArgumentParser(
        description="Compile and verify the Hydrogen PE32+ image writer selftest/fixtures.",
    )
    parser.add_argument("--bin", help="prebuilt pe64_selftest binary to run")
    parser.add_argument("--cxx", default=os.environ.get("CXX", "g++"), help="C++ compiler (default: $CXX or g++)")
    parser.add_argument("--keep", action="store_true", help="keep the temporary directory")
    parser.add_argument("--write-ref", action="store_true", help="regenerate tests/tools/pe64_selftest.ref")
    parser.add_argument("--no-external", action="store_true", help="skip optional external tool checks")
    args = parser.parse_args(argv)

    tmpdir_obj = tempfile.TemporaryDirectory(prefix="pe64_selftest_")
    tmpdir = Path(tmpdir_obj.name)
    failures = []
    specs = make_specs()

    try:
        # 1. Build the C++ selftest.
        if args.bin:
            exe = Path(args.bin).resolve()
            print(f"[compile] using prebuilt binary {exe}")
            if not exe.is_file():
                print(f"FAIL: --bin {exe} does not exist", file=sys.stderr)
                return 2
        else:
            exe = tmpdir / "pe64_selftest"
            cmd, proc = compile_selftest(exe, args.cxx)
            if proc.returncode != 0:
                print("[compile] FAILED: " + " ".join(cmd), file=sys.stderr)
                if proc.stdout:
                    print(proc.stdout, file=sys.stderr)
                if proc.stderr:
                    print(proc.stderr, file=sys.stderr)
                return 2
            print("[compile] OK: " + " ".join(cmd))
            if proc.stderr.strip():
                failures.append(("compile", f"compiler diagnostics: {proc.stderr.strip()[:500]}"))

        # 2. Run the C++ selftest twice in separate processes (determinism).
        run1 = tmpdir / "run1"
        run2 = tmpdir / "run2"
        procs = []
        for run in (run1, run2):
            proc = subprocess.run([str(exe), "--dump", str(run)], capture_output=True, text=True, timeout=180)
            procs.append(proc)
            if proc.returncode != 0:
                failures.append((f"selftest {run.name}", f"exit code {proc.returncode}: {proc.stderr.strip()[:500]}"))
            elif proc.stderr.strip():
                failures.append((f"selftest {run.name}", f"unexpected stderr: {proc.stderr.strip()[:500]}"))
        if procs[0].returncode == 0:
            print("[selftest] " + procs[0].stdout.strip())
            m = procs[0].stdout
            check_text = "0 failures" in m
            if not check_text:
                failures.append(("selftest", f"unexpected summary: {m.strip()!r}"))

        # 3. Determinism across processes and fixture set check.
        if run1.is_dir() and run2.is_dir():
            names1 = sorted(p.name for p in run1.iterdir())
            names2 = sorted(p.name for p in run2.iterdir())
            if names1 != sorted(FIXTURE_NAMES):
                failures.append(("fixtures", f"unexpected files in run1: {names1}"))
            if names2 != names1:
                failures.append(("determinism", f"run2 files differ: {names2}"))
            else:
                diffs = []
                for name in names1:
                    a = (run1 / name).read_bytes()
                    b = (run2 / name).read_bytes()
                    if a != b:
                        diffs.append(name)
                if diffs:
                    failures.append(("determinism", f"fixtures differ between two processes: {diffs}"))
                else:
                    print(f"[determinism] {len(names1)}/{len(names1)} fixtures byte-identical across two processes")
        else:
            failures.append(("fixtures", "selftest did not produce fixture directories"))

        have_fixtures = all((run1 / name).is_file() for name in FIXTURE_NAMES)
        if not have_fixtures:
            failures.append(("fixtures", "one or more fixture files are missing; parsing/golden/external checks skipped"))

        # 4. Independent parsing + expected-layout comparison per fixture.
        if have_fixtures:
            for spec in specs:
                path = run1 / spec.name
                before = _checks
                try:
                    verify_fixture(spec, path.read_bytes())
                except CheckError as exc:
                    failures.append((spec.name, str(exc)))
                    print(f"[fixture] {spec.name}: FAIL: {exc}")
                except Exception as exc:  # parser/driver bug; report rather than crash
                    failures.append((spec.name, f"{type(exc).__name__}: {exc}"))
                    print(f"[fixture] {spec.name}: ERROR: {type(exc).__name__}: {exc}")
                else:
                    print(f"[fixture] {spec.name}: OK ({_checks - before} checks)")

        # 5. Golden SHA-256 reference.
        if have_fixtures:
            digests = digest_files(run1)
            if args.write_ref:
                REF_PATH.write_text(format_ref(digests), encoding="utf-8")
                print(f"[golden] wrote {REF_PATH.relative_to(REPO_ROOT)}")
            if REF_PATH.is_file():
                try:
                    ref = read_ref(REF_PATH)
                    check_eq(sorted(ref), sorted(FIXTURE_NAMES), "golden ref fixture names")
                    for name in FIXTURE_NAMES:
                        size, digest = digests[name]
                        check_eq(ref[name][0], size, f"golden size {name}")
                        check_eq(ref[name][1], digest, f"golden SHA-256 {name}")
                    print(f"[golden] {len(FIXTURE_NAMES)}/{len(FIXTURE_NAMES)} SHA-256 hashes match {REF_PATH.relative_to(REPO_ROOT)}")
                except CheckError as exc:
                    failures.append(("golden", f"{exc} (run --write-ref after an intentional byte-level change)"))
                    print(f"[golden] FAIL: {exc}")
                except OSError as exc:
                    failures.append(("golden", f"cannot read {REF_PATH}: {exc}"))
                    print(f"[golden] FAIL: {exc}")
            else:
                failures.append(("golden", f"{REF_PATH} not found; run with --write-ref to create it"))

        # 6. Optional external tools.
        if not args.no_external and have_fixtures:
            results, ext_failures = external_checks(specs, run1)
            failures.extend(ext_failures)
            for tool, status in results:
                print(f"[external] {tool}: {status}")
    finally:
        if args.keep:
            print(f"[tmp] kept temporary directory: {tmpdir}")
        else:
            tmpdir_obj.cleanup()

    if failures:
        print(f"\nFAIL: {len(failures)} failure(s), {_checks} Python checks run:", file=sys.stderr)
        for where, msg in failures:
            print(f"  - {where}: {msg}", file=sys.stderr)
        return 1
    print(f"\nPASS: {len(specs)} fixtures, {_checks} Python checks, 0 failures")
    return 0


if __name__ == "__main__":
    sys.exit(main())
