#!/usr/bin/env python3
"""Verification harness for Hydrogen's DWARF debug information (-g / --debug).

The compiler's native AArch64 backend can emit a debuggable static ELF
executable: `hydrogen build -g file.hydro` (or `--debug`) appends ELF section
headers plus `.symtab`/`.strtab`, DWARF v4 `.debug_info`, `.debug_abbrev` and
`.debug_line` (with `.shstrtab`) after the two PT_LOAD segments.  `-g` is
metadata only: the loadable image (program headers, code and data bytes) is
byte-identical to a non-debug build and programs run identically.

This harness builds tests/tools/dwarf_fixture.hydro both with and without -g and
checks, without third-party Python packages:

  1. Runtime equivalence: the plain and debug binaries print the same output
     and exit 0; `hydrogen run -g` works; `-g` and `--debug` produce identical
     bytes (determinism).
  2. Non-debug invariants: a build without -g has no section headers
     (e_shoff/e_shnum/e_shstrndx = 0) and no `.debug_*` sections; the debug
     build's ELF header (except the section-header fields), program headers,
     code bytes and data bytes are byte-identical to the plain build.
  3. ELF structure: e_shoff/e_shentsize/e_shnum/e_shstrndx, the 9-section
     table (null, .text, .data, .symtab, .strtab, .debug_info, .debug_abbrev,
     .debug_line, .shstrtab), section types/flags/addresses/offsets/links,
     `.symtab` STT_FUNC entries for every function (name, value, size,
     .text index), and that the section table ends exactly at EOF.
  4. Self-contained DWARF v4 parsing of `.debug_abbrev`, `.debug_info` and
     `.debug_line`: CU DIE attributes, subprogram DIEs (name/low_pc/high_pc/
     decl_file/decl_line/decl_column), the line-number program and file
     table.  Every "@dwarf:" marker line in the fixture must map to an address
     inside the function that contains the statement, function entry must map
     to the declaration line, and the while-loop condition/body/increment
     lines must map in source order.
  5. External tools, when installed (SKIP gracefully otherwise):
       * readelf -h/-S/-s/-l and --debug-dump=info,rawline,decodedline
       * gdb: `info line <file>:<line>` for marker lines, `disassemble /s main`
         (source interleaved), and a `break main` / run / bt / next session.
  6. Scope limits: `-g` on the dynamic FFI ELF path and `hydrogen test -g`
     emit no debug sections (skipped if the environment cannot build them).

Usage:
  python3 tests/tools/dwarf_selftest.py [--bin PATH] [--keep]

Options:
  --bin PATH   use a prebuilt hydrogen compiler (default: build/hydrogen)
  --keep       keep the temporary directory containing the built binaries

Exit status: 0 = all checks passed; 1 = a check failed; 2 = setup error.
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_BIN = ROOT / "build" / "hydrogen"
FIXTURE = ROOT / "tests" / "tools" / "dwarf_fixture.hydro"

# DWARF v4 constants used by the compiler (see src/arm64.cpp).
TAG_COMPILE_UNIT = 0x11
TAG_SUBPROGRAM = 0x2E
AT_NAME = 0x03
AT_STMT_LIST = 0x10
AT_LOW_PC = 0x11
AT_HIGH_PC = 0x12
AT_LANGUAGE = 0x13
AT_COMP_DIR = 0x1B
AT_PRODUCER = 0x25
AT_DECL_COLUMN = 0x39
AT_DECL_FILE = 0x3A
AT_DECL_LINE = 0x3B
FORM_ADDR = 0x01
FORM_DATA2 = 0x05
FORM_DATA8 = 0x07
FORM_STRING = 0x08
FORM_UDATA = 0x0F
FORM_SEC_OFFSET = 0x17

EXPECTED_SECTIONS = [
    "", ".text", ".data", ".symtab", ".strtab", ".debug_info",
    ".debug_abbrev", ".debug_line", ".shstrtab",
]

# Marker comment -> function whose address range must contain the statement.
MARKER_FUNCTIONS = {
    "add.body": "add",
    "classify.if": "classify",
    "classify.ret": "classify",
    "classify.init": "classify",
    "classify.while": "classify",
    "classify.loop_body": "classify",
    "classify.loop_inc": "classify",
    "main.call": "main",
    "main.classify": "main",
    "main.print": "main",
}

FIXTURE_OUTPUT = "dwarf fixture: 10\n"


# ---------------------------------------------------------------------------
# Tiny check framework
# ---------------------------------------------------------------------------

class Checks:
    def __init__(self) -> None:
        self.passed = 0
        self.failed: list[str] = []

    def check(self, cond: bool, what: str) -> bool:
        if cond:
            self.passed += 1
        else:
            self.failed.append(what)
            print(f"FAIL: {what}")
        return bool(cond)

    def eq(self, got, want, what: str) -> bool:
        return self.check(got == want, f"{what}: got {got!r}, want {want!r}")


def run(cmd: list[str], *, cwd: Path | None = None, timeout: int = 120,
        env: dict | None = None) -> subprocess.CompletedProcess:
    e = os.environ.copy()
    if env:
        e.update(env)
    try:
        return subprocess.run([str(c) for c in cmd], cwd=str(cwd) if cwd else None,
                              capture_output=True, text=True, timeout=timeout, env=e)
    except (OSError, subprocess.TimeoutExpired) as exc:
        return subprocess.CompletedProcess([str(c) for c in cmd], 127, "", str(exc))


def which(name: str) -> str | None:
    return shutil.which(name)


# ---------------------------------------------------------------------------
# ELF parsing (self-contained; independent of readelf)
# ---------------------------------------------------------------------------

class Elf:
    def __init__(self, data: bytes) -> None:
        self.data = data
        (self.e_type, self.e_machine, self.e_version, self.e_entry, self.e_phoff,
         self.e_shoff, self.e_flags, self.e_ehsize, self.e_phentsize, self.e_phnum,
         self.e_shentsize, self.e_shnum, self.e_shstrndx) = struct.unpack_from(
            "<HHIQQQIHHHHHH", data, 16)
        self.phdrs: list[dict] = []
        for i in range(self.e_phnum):
            off = self.e_phoff + i * self.e_phentsize
            (p_type, p_flags, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz,
             p_align) = struct.unpack_from("<IIQQQQQQ", data, off)
            self.phdrs.append(dict(type=p_type, flags=p_flags, offset=p_offset,
                                   vaddr=p_vaddr, paddr=p_paddr, filesz=p_filesz,
                                   memsz=p_memsz, align=p_align))
        self.sections: list[dict] = []
        if self.e_shoff and self.e_shnum:
            for i in range(self.e_shnum):
                off = self.e_shoff + i * self.e_shentsize
                (sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size, sh_link,
                 sh_info, sh_addralign, sh_entsize) = struct.unpack_from(
                    "<IIQQQQIIQQ", data, off)
                self.sections.append(dict(name="", name_off=sh_name, type=sh_type,
                                          flags=sh_flags, addr=sh_addr,
                                          offset=sh_offset, size=sh_size,
                                          link=sh_link, info=sh_info,
                                          align=sh_addralign, entsize=sh_entsize))
            shstr = self.sections[self.e_shstrndx]
            table = data[shstr["offset"]:shstr["offset"] + shstr["size"]]
            for s in self.sections:
                s["name"] = cstr(table, s["name_off"])

    def section(self, name: str) -> dict | None:
        for s in self.sections:
            if s["name"] == name:
                return s
        return None

    def section_data(self, name: str) -> bytes:
        s = self.section(name)
        if s is None:
            return b""
        return self.data[s["offset"]:s["offset"] + s["size"]]

    def symbols(self) -> list[dict]:
        symtab = self.section(".symtab")
        if symtab is None:
            return []
        strtab = self.data[self.sections[symtab["link"]]["offset"]:
                           self.sections[symtab["link"]]["offset"]
                           + self.sections[symtab["link"]]["size"]]
        out = []
        for i in range(symtab["size"] // 24):
            off = symtab["offset"] + i * 24
            st_name, st_info, st_other, st_shndx, st_value, st_size = struct.unpack_from(
                "<IBBHQQ", self.data, off)
            out.append(dict(name=cstr(strtab, st_name), info=st_info, other=st_other,
                            shndx=st_shndx, value=st_value, size=st_size,
                            bind=st_info >> 4, type=st_info & 0xF))
        return out


def cstr(data: bytes, off: int) -> str:
    end = data.find(b"\0", off)
    if end < 0:
        end = len(data)
    return data[off:end].decode("utf-8", "replace")


def uleb(data: bytes, pos: int) -> tuple[int, int]:
    result = 0
    shift = 0
    while True:
        if pos >= len(data):
            raise ValueError("truncated ULEB128")
        b = data[pos]
        pos += 1
        result |= (b & 0x7F) << shift
        if not (b & 0x80):
            return result, pos
        shift += 7
        if shift > 63:
            raise ValueError("oversized ULEB128")


def sleb(data: bytes, pos: int) -> tuple[int, int]:
    result = 0
    shift = 0
    while True:
        if pos >= len(data):
            raise ValueError("truncated SLEB128")
        b = data[pos]
        pos += 1
        result |= (b & 0x7F) << shift
        shift += 7
        if not (b & 0x80):
            if b & 0x40:
                result -= 1 << shift
            return result, pos
        if shift > 63:
            raise ValueError("oversized SLEB128")


# ---------------------------------------------------------------------------
# Self-contained DWARF v4 parsing
# ---------------------------------------------------------------------------

def parse_abbrev(data: bytes) -> dict[int, tuple[int, int, list[tuple[int, int]]]]:
    table: dict[int, tuple[int, int, list[tuple[int, int]]]] = {}
    pos = 0
    while pos < len(data):
        code, pos = uleb(data, pos)
        if code == 0:
            break
        tag, pos = uleb(data, pos)
        has_children = data[pos]
        pos += 1
        attrs: list[tuple[int, int]] = []
        while True:
            at, pos = uleb(data, pos)
            form, pos = uleb(data, pos)
            if at == 0 and form == 0:
                break
            attrs.append((at, form))
        table[code] = (tag, has_children, attrs)
    return table


def parse_info(data: bytes, abbrev: dict[int, tuple[int, int, list[tuple[int, int]]]]) -> dict:
    unit_length = struct.unpack_from("<I", data, 0)[0]
    version = struct.unpack_from("<H", data, 4)[0]
    abbrev_off = struct.unpack_from("<I", data, 6)[0]
    addr_size = data[10]
    end = 4 + unit_length
    pos = 11

    def read_form(form: int):
        nonlocal pos
        if form == FORM_ADDR:
            v = struct.unpack_from("<Q", data, pos)[0]
            pos += 8
            return v
        if form == FORM_DATA2:
            v = struct.unpack_from("<H", data, pos)[0]
            pos += 2
            return v
        if form == FORM_DATA8:
            v = struct.unpack_from("<Q", data, pos)[0]
            pos += 8
            return v
        if form == FORM_STRING:
            v = cstr(data, pos)
            pos = data.index(b"\0", pos) + 1
            return v
        if form == FORM_UDATA:
            v, pos = uleb(data, pos)
            return v
        if form == FORM_SEC_OFFSET:
            v = struct.unpack_from("<I", data, pos)[0]
            pos += 4
            return v
        raise ValueError(f"unsupported DWARF form 0x{form:x}")

    def read_die():
        nonlocal pos
        code, pos = uleb(data, pos)
        if code == 0:
            return None
        tag, has_children, attrs = abbrev[code]
        vals = {}
        for at, form in attrs:
            vals[at] = read_form(form)
        return dict(tag=tag, has_children=bool(has_children), attrs=vals)

    cu = read_die()
    children = []
    if cu and cu["has_children"]:
        while True:
            die = read_die()
            if die is None:
                break
            children.append(die)
    return dict(unit_length=unit_length, version=version, abbrev_off=abbrev_off,
                addr_size=addr_size, cu=cu, children=children, end=end, pos=pos)


def parse_line(data: bytes) -> dict:
    unit_length = struct.unpack_from("<I", data, 0)[0]
    version = struct.unpack_from("<H", data, 4)[0]
    header_length = struct.unpack_from("<I", data, 6)[0]
    pos = 10
    min_inst = data[pos]
    max_ops = data[pos + 1]
    default_is_stmt = data[pos + 2]
    line_base = struct.unpack_from("<b", data, pos + 3)[0]
    line_range = data[pos + 4]
    opcode_base = data[pos + 5]
    pos += 6
    std_lens = list(data[pos:pos + opcode_base - 1])
    pos += opcode_base - 1
    dirs: list[str] = []
    while data[pos] != 0:
        end = data.index(b"\0", pos)
        dirs.append(data[pos:end].decode("utf-8", "replace"))
        pos = end + 1
    pos += 1
    files: list[dict] = []
    while data[pos] != 0:
        end = data.index(b"\0", pos)
        name = data[pos:end].decode("utf-8", "replace")
        pos = end + 1
        dir_idx, pos = uleb(data, pos)
        mtime, pos = uleb(data, pos)
        length, pos = uleb(data, pos)
        files.append(dict(name=name, dir=dir_idx, mtime=mtime, length=length))
    pos += 1
    header_end = 10 + header_length
    header_ok = pos == header_end
    program = data[header_end:]

    rows: list[dict] = []
    addr = 0
    file_no = 1
    line = 1
    col = 0
    is_stmt = bool(default_is_stmt)
    i = 0
    while i < len(program):
        op = program[i]
        i += 1
        if op == 0:
            length, i = uleb(program, i)
            sub_end = i + length
            if length == 0:
                raise ValueError("zero-length extended opcode")
            sub = program[i]
            if sub == 1:  # DW_LNE_end_sequence
                rows.append(dict(addr=addr, file=file_no, line=line, col=col,
                                 end_sequence=True))
                addr = 0
                file_no = 1
                line = 1
                col = 0
                is_stmt = bool(default_is_stmt)
            elif sub == 2:  # DW_LNE_set_address
                addr = struct.unpack_from("<Q", program, i + 1)[0]
            i = sub_end
        elif op == 1:  # DW_LNS_copy
            rows.append(dict(addr=addr, file=file_no, line=line, col=col,
                             end_sequence=False))
        elif op == 2:  # DW_LNS_advance_pc
            v, i = uleb(program, i)
            addr += v * min_inst
        elif op == 3:  # DW_LNS_advance_line
            v, i = sleb(program, i)
            line += v
        elif op == 4:  # DW_LNS_set_file
            file_no, i = uleb(program, i)
        elif op == 5:  # DW_LNS_set_column
            col, i = uleb(program, i)
        elif op == 6:  # DW_LNS_negate_stmt
            is_stmt = not is_stmt
        elif op == 7:  # DW_LNS_set_basic_block
            pass
        elif op == 8:  # DW_LNS_const_add_pc
            addr += ((255 - opcode_base) // line_range) * min_inst
        elif op == 9:  # DW_LNS_fixed_advance_pc
            addr += struct.unpack_from("<H", program, i)[0]
            i += 2
        elif op in (10, 11):  # prologue_end / epilogue_begin
            pass
        elif op == 12:  # DW_LNS_set_isa
            _, i = uleb(program, i)
        else:  # special opcode
            adjusted = op - opcode_base
            addr += (adjusted // line_range) * min_inst
            line += line_base + (adjusted % line_range)
            rows.append(dict(addr=addr, file=file_no, line=line, col=col,
                             end_sequence=False))
    return dict(unit_length=unit_length, version=version, header_length=header_length,
                min_inst=min_inst, max_ops=max_ops, default_is_stmt=default_is_stmt,
                line_base=line_base, line_range=line_range, opcode_base=opcode_base,
                std_lens=std_lens, dirs=dirs, files=files, rows=rows,
                header_ok=header_ok, program_len=len(program))


# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------

def read_markers(path: Path) -> tuple[dict[str, int], dict[str, int]]:
    """Return (marker name -> line, function name -> declaration line)."""
    markers: dict[str, int] = {}
    functions: dict[str, int] = {}
    for lineno, text in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        m = re.search(r"//\s*@dwarf:([A-Za-z0-9_.-]+)", text)
        if m:
            markers[m.group(1)] = lineno
        m = re.match(r"fn\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(", text)
        if m:
            functions[m.group(1)] = lineno
    return markers, functions


def row_file(parsed_line: dict, row: dict) -> str:
    idx = row["file"] - 1
    if 0 <= idx < len(parsed_line["files"]):
        return parsed_line["files"][idx]["name"]
    return ""


# ---------------------------------------------------------------------------
# Main checks
# ---------------------------------------------------------------------------

def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--bin", default=str(DEFAULT_BIN), help="hydrogen compiler binary")
    ap.add_argument("--keep", action="store_true", help="keep the temporary directory")
    args = ap.parse_args(argv)

    binary = Path(args.bin).resolve()
    if not binary.exists():
        print(f"error: hydrogen compiler not found: {binary} (run `make` first)", file=sys.stderr)
        return 2
    if not FIXTURE.exists():
        print(f"error: fixture not found: {FIXTURE}", file=sys.stderr)
        return 2

    c = Checks()
    tmp = Path(tempfile.mkdtemp(prefix="hydrogen-dwarf-"))
    try:
        fixture = FIXTURE.resolve()
        markers, functions = read_markers(fixture)
        for name in MARKER_FUNCTIONS:
            if not c.check(name in markers, f"fixture marker @dwarf:{name} present"):
                continue
        for name in ("main", "add", "classify"):
            c.check(name in functions, f"fixture declares fn {name}")

        plain = tmp / "fixture_plain"
        debug = tmp / "fixture_debug"
        debug_alias = tmp / "fixture_debug_alias"

        # ---- builds ------------------------------------------------------
        p = run([binary, "build", fixture, "-o", plain])
        c.check(p.returncode == 0, f"build without -g succeeds: {p.stderr.strip()[:200]}")
        p = run([binary, "build", fixture, "-g", "-o", debug])
        c.check(p.returncode == 0, f"build with -g succeeds: {p.stderr.strip()[:200]}")
        p = run([binary, "build", fixture, "--debug", "-o", debug_alias])
        c.check(p.returncode == 0, f"build with --debug succeeds: {p.stderr.strip()[:200]}")
        if not (plain.exists() and debug.exists()):
            print("error: compiler did not produce the fixture binaries", file=sys.stderr)
            return 2
        plain_bytes = plain.read_bytes()
        debug_bytes = debug.read_bytes()
        c.check(debug_alias.exists() and debug_alias.read_bytes() == debug_bytes,
                "-g and --debug emit identical bytes (deterministic)")

        # ---- runtime equivalence ----------------------------------------
        rp = run([plain])
        rd = run([debug])
        c.eq(rp.returncode, 0, "plain binary exit code")
        c.eq(rd.returncode, 0, "debug binary exit code")
        c.eq(rp.stdout, FIXTURE_OUTPUT, "plain binary stdout")
        c.eq(rd.stdout, FIXTURE_OUTPUT, "debug binary stdout")
        p = run([binary, "run", fixture, "-g"], cwd=tmp)
        c.check(p.returncode == 0 and p.stdout == FIXTURE_OUTPUT,
                f"hydrogen run -g output/exit: rc={p.returncode} out={p.stdout!r}")

        # ---- ELF structure ----------------------------------------------
        pe = Elf(plain_bytes)
        de = Elf(debug_bytes)
        c.eq(pe.e_type, 2, "plain ELF e_type ET_EXEC")
        c.eq(de.e_type, 2, "debug ELF e_type ET_EXEC")
        c.eq(pe.e_machine, 183, "plain ELF e_machine EM_AARCH64")
        c.eq(de.e_machine, 183, "debug ELF e_machine EM_AARCH64")
        c.eq(pe.e_phnum, 2, "plain ELF has 2 program headers")
        c.eq(de.e_phnum, 2, "debug ELF has 2 program headers")
        c.eq(pe.e_phoff, 64, "plain ELF e_phoff")
        c.eq(de.e_phoff, 64, "debug ELF e_phoff")
        c.eq(pe.e_entry, de.e_entry, "entry point unchanged by -g")

        # Non-debug build: no section headers at all (pre-DWARF baseline shape).
        c.eq(pe.e_shoff, 0, "plain ELF e_shoff == 0")
        c.eq(pe.e_shentsize, 0, "plain ELF e_shentsize == 0")
        c.eq(pe.e_shnum, 0, "plain ELF e_shnum == 0")
        c.eq(pe.e_shstrndx, 0, "plain ELF e_shstrndx == 0")
        c.check(b".debug_" not in plain_bytes, "plain ELF contains no .debug_* section names")

        # Loadable image (program headers + code + data) is byte-identical.
        data_phdr = pe.phdrs[1]
        data_end = data_phdr["offset"] + data_phdr["filesz"]
        c.eq(len(plain_bytes), data_end, "plain ELF ends at the data segment (no appended data)")
        c.check(mask_elf_header(debug_bytes) == mask_elf_header(plain_bytes),
                "debug ELF header matches plain ELF except section-header fields")
        c.check(debug_bytes[64:data_end] == plain_bytes[64:data_end],
                "program headers + code + data bytes identical between plain and debug builds")
        c.check(debug_bytes[:64][0:40] == plain_bytes[:64][0:40] and
                debug_bytes[:64][48:58] == plain_bytes[:64][48:58],
                "e_ident/e_type/e_machine/entry/phoff/e_flags/e_ehsize/e_phentsize/e_phnum identical")
        c.check(de.phdrs == pe.phdrs, "PT_LOAD program headers unchanged by -g")
        c.eq([p["type"] for p in de.phdrs], [1, 1], "debug ELF still has exactly 2 PT_LOADs")
        c.eq([p["flags"] for p in de.phdrs], [5, 6], "PT_LOAD flags R|X and R|W unchanged")

        # Debug build section table.
        c.check(de.e_shoff > data_end, "e_shoff points past the loadable image")
        c.eq(de.e_shentsize, 64, "debug ELF e_shentsize == 64")
        c.eq(de.e_shnum, 9, "debug ELF e_shnum == 9")
        c.eq(de.e_shstrndx, 8, "debug ELF e_shstrndx == 8")
        c.eq(de.e_shoff + de.e_shnum * de.e_shentsize, len(debug_bytes),
             "section header table ends exactly at EOF")
        c.eq([s["name"] for s in de.sections], EXPECTED_SECTIONS,
             "debug ELF section names/order")
        text = de.section(".text")
        data_sec = de.section(".data")
        code_phdr = de.phdrs[0]
        # The code segment's first bytes are the ELF header + program headers;
        # .text (and all code addresses) start right after them.
        code_base = code_phdr["vaddr"] + 64 + 56 * de.e_phnum
        code_bytes = code_phdr["filesz"] - 64 - 56 * de.e_phnum
        c.check(text is not None and data_sec is not None, ".text and .data sections exist")
        if text and data_sec:
            c.eq(text["type"], 1, ".text SHT_PROGBITS")
            c.eq(text["flags"], 6, ".text SHF_ALLOC|SHF_EXECINSTR")
            c.eq(text["addr"], code_base, ".text sh_addr == first code address")
            c.eq(text["offset"], 64 + 56 * de.e_phnum, ".text sh_offset == end of program headers")
            c.eq(text["size"], code_bytes, ".text sh_size == code size")
            c.eq(data_sec["type"], 1, ".data SHT_PROGBITS")
            c.eq(data_sec["flags"], 3, ".data SHF_WRITE|SHF_ALLOC")
            c.eq(data_sec["addr"], de.phdrs[1]["vaddr"], ".data sh_addr == data segment vaddr")
            c.eq(data_sec["offset"], de.phdrs[1]["offset"], ".data sh_offset == data segment offset")
            c.eq(data_sec["size"], de.phdrs[1]["filesz"], ".data sh_size == data segment filesz")
            c.check(text["offset"] + text["size"] <= data_sec["offset"],
                    ".text and .data do not overlap")
        for name in (".symtab", ".strtab", ".debug_info", ".debug_abbrev", ".debug_line",
                     ".shstrtab"):
            s = de.section(name)
            c.check(s is not None, f"section {name} exists")
            if s:
                c.check(s["offset"] >= data_end, f"{name} is stored outside the PT_LOAD image")
                c.check(s["offset"] + s["size"] <= len(debug_bytes), f"{name} fits in the file")
                c.eq(s["flags"] & 2, 0, f"{name} is not SHF_ALLOC")
        symtab = de.section(".symtab")
        strtab = de.section(".strtab")
        if symtab and strtab:
            c.eq(symtab["type"], 2, ".symtab SHT_SYMTAB")
            c.eq(symtab["link"], de.sections.index(strtab), ".symtab sh_link -> .strtab")
            c.eq(symtab["info"], 1, ".symtab sh_info == 1 (only the null symbol is local)")
            c.eq(symtab["entsize"], 24, ".symtab sh_entsize == 24")
            c.eq(strtab["type"], 3, ".strtab SHT_STRTAB")
        c.eq(de.section(".debug_info")["type"], 1, ".debug_info SHT_PROGBITS")
        c.eq(de.section(".debug_abbrev")["type"], 1, ".debug_abbrev SHT_PROGBITS")
        c.eq(de.section(".debug_line")["type"], 1, ".debug_line SHT_PROGBITS")
        c.eq(de.section(".shstrtab")["type"], 3, ".shstrtab SHT_STRTAB")

        # ---- .symtab ------------------------------------------------------
        syms = de.symbols()
        c.check(len(syms) >= 4, f".symtab has null + function symbols (got {len(syms)})")
        if syms:
            c.eq(syms[0]["name"], "", "symtab[0] is the null symbol")
            c.eq(syms[0]["info"], 0, "symtab[0] has st_info 0")
        func_syms = {s["name"]: s for s in syms if s["type"] == 2}
        for name in ("main", "add", "classify"):
            s = func_syms.get(name)
            c.check(s is not None, f".symtab has STT_FUNC symbol {name}")
            if s:
                c.eq(s["bind"], 1, f"symbol {name} is STB_GLOBAL")
                c.eq(s["shndx"], 1, f"symbol {name} st_shndx == .text")
                c.check(code_base <= s["value"] < code_base + code_bytes,
                        f"symbol {name} value inside .text (0x{s['value']:x})")
                c.check(s["size"] > 0, f"symbol {name} has non-zero size")
                c.check(s["value"] + s["size"] <= code_base + code_bytes,
                        f"symbol {name} range fits inside .text")
        c.check(len(func_syms) == len(syms) - 1,
                "every non-null .symtab entry is an STT_FUNC function symbol")

        # ---- self-contained DWARF parsing ---------------------------------
        debug_info = de.section_data(".debug_info")
        debug_abbrev = de.section_data(".debug_abbrev")
        debug_line = de.section_data(".debug_line")
        c.check(len(debug_info) > 11 and len(debug_abbrev) > 0 and len(debug_line) > 10,
                ".debug_info/.debug_abbrev/.debug_line non-empty")
        abbrev = parse_abbrev(debug_abbrev)
        info = parse_info(debug_info, abbrev)
        line = parse_line(debug_line)
        c.eq(info["version"], 4, ".debug_info DWARF version 4")
        c.eq(info["addr_size"], 8, ".debug_info address_size 8")
        c.eq(info["abbrev_off"], 0, ".debug_info debug_abbrev_offset 0")
        c.eq(info["end"], len(debug_info), ".debug_info unit_length covers the section")
        c.eq(info["pos"], info["end"], ".debug_info DIEs consume the whole unit")
        cu = info["cu"]
        c.check(cu is not None and cu["tag"] == TAG_COMPILE_UNIT, "CU DIE is DW_TAG_compile_unit")
        if cu:
            attrs = cu["attrs"]
            c.check(AT_PRODUCER in attrs and "Hydrogen" in str(attrs[AT_PRODUCER]),
                    "CU DW_AT_producer names Hydrogen")
            c.eq(attrs.get(AT_LANGUAGE), 12, "CU DW_AT_language DW_LANG_C99")
            c.eq(attrs.get(AT_NAME), str(fixture), "CU DW_AT_name == fixture path")
            c.eq(attrs.get(AT_COMP_DIR), str(fixture.parent), "CU DW_AT_comp_dir == fixture dir")
            c.eq(attrs.get(AT_LOW_PC), code_base, "CU DW_AT_low_pc == code segment base")
            c.eq(attrs.get(AT_HIGH_PC), code_bytes, "CU DW_AT_high_pc == code size")
            c.eq(attrs.get(AT_STMT_LIST), 0, "CU DW_AT_stmt_list == 0")
            c.check(cu["has_children"], "CU DIE has children")
        subprograms = [d for d in info["children"] if d["tag"] == TAG_SUBPROGRAM]
        c.eq(len(subprograms), len(functions), "one DW_TAG_subprogram per fixture function")
        sub_by_name = {d["attrs"].get(AT_NAME): d for d in subprograms}
        for name, decl_line in functions.items():
            d = sub_by_name.get(name)
            c.check(d is not None, f"DW_TAG_subprogram for {name}")
            if not d:
                continue
            a = d["attrs"]
            s = func_syms.get(name)
            c.check(s is not None and a.get(AT_LOW_PC) == s["value"],
                    f"subprogram {name} low_pc == .symtab value")
            c.check(s is not None and a.get(AT_HIGH_PC) == s["size"],
                    f"subprogram {name} high_pc (offset) == .symtab size")
            c.eq(a.get(AT_DECL_FILE), 1, f"subprogram {name} decl_file == 1 (fixture)")
            c.eq(a.get(AT_DECL_LINE), decl_line, f"subprogram {name} decl_line == fn line")
            c.check(a.get(AT_DECL_COLUMN, 0) >= 1, f"subprogram {name} decl_column >= 1")
            c.check(d["has_children"] is False, f"subprogram {name} has no child DIEs")
        for d in info["children"]:
            c.check(d["tag"] == TAG_SUBPROGRAM,
                    "CU children are only subprogram DIEs")

        # ---- .debug_line --------------------------------------------------
        c.eq(line["version"], 4, ".debug_line DWARF version 4")
        c.eq(line["min_inst"], 4, ".debug_line minimum_instruction_length 4")
        c.eq(line["max_ops"], 1, ".debug_line maximum_operations_per_instruction 1")
        c.eq(line["default_is_stmt"], 1, ".debug_line default_is_stmt 1")
        c.eq(line["line_base"], -5, ".debug_line line_base -5")
        c.eq(line["line_range"], 14, ".debug_line line_range 14")
        c.eq(line["opcode_base"], 13, ".debug_line opcode_base 13")
        c.eq(line["std_lens"], [0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1],
             ".debug_line standard_opcode_lengths")
        c.eq(line["dirs"], [], ".debug_line include_directories empty")
        c.check(line["header_ok"], ".debug_line header_length matches the header bytes")
        c.eq(line["unit_length"] + 4, len(debug_line), ".debug_line unit_length covers section")
        c.check(len(line["files"]) == 1, f".debug_line file table has 1 entry (got {len(line['files'])})")
        if line["files"]:
            c.eq(line["files"][0]["name"], str(fixture), ".debug_line file 1 == fixture path")
            c.eq(line["files"][0]["dir"], 0, ".debug_line file 1 dir index 0 (comp_dir)")
        rows = [r for r in line["rows"] if not r["end_sequence"]]
        ends = [r for r in line["rows"] if r["end_sequence"]]
        c.check(len(rows) >= 10, f".debug_line has a useful number of rows ({len(rows)})")
        c.check(len(ends) == 1, "line program ends with exactly one DW_LNE_end_sequence")
        c.check(all(row_file(line, r) == str(fixture) for r in rows),
                "all line rows reference the fixture file")
        addrs = [r["addr"] for r in rows]
        c.check(all(a1 < a2 for a1, a2 in zip(addrs, addrs[1:])),
                "line rows have strictly increasing addresses")
        c.check(all(code_base <= a < code_base + code_bytes for a in addrs),
                "all line row addresses lie inside .text")
        c.check(rows and rows[0]["addr"] == min(
            s["value"] for s in func_syms.values() if s["name"] in functions),
            "line table starts at the first emitted function")

        def func_range(name: str) -> tuple[int, int]:
            s = func_syms[name]
            return s["value"], s["value"] + s["size"]

        # Function entry maps to the declaration line.
        for name, decl_line in functions.items():
            lo, hi = func_range(name)
            hit = [r for r in rows if r["addr"] == lo and r["line"] == decl_line]
            c.check(len(hit) == 1, f"line table maps {name} entry (0x{lo:x}) to declaration line {decl_line}")

        # Marker statements map into the containing function.
        for marker, fname in MARKER_FUNCTIONS.items():
            if marker not in markers:
                continue
            mline = markers[marker]
            lo, hi = func_range(fname)
            hits = [r for r in rows if r["line"] == mline]
            c.check(len(hits) >= 1, f"marker {marker} (line {mline}) appears in the line table")
            c.check(any(lo <= r["addr"] < hi for r in hits),
                    f"marker {marker} line {mline} maps inside {fname} [0x{lo:x},0x{hi:x})")
        if all(k in markers for k in ("classify.loop_body", "classify.loop_inc", "classify.while")):
            body_a = min(r["addr"] for r in rows if r["line"] == markers["classify.loop_body"])
            inc_a = min(r["addr"] for r in rows if r["line"] == markers["classify.loop_inc"])
            while_addrs = [r["addr"] for r in rows if r["line"] == markers["classify.while"]]
            c.check(body_a < inc_a, "loop body line precedes loop increment line")
            c.check(any(a > inc_a for a in while_addrs),
                    "while condition line also maps after the loop body (back-edge)")
        if all(k in markers for k in ("classify.if", "classify.ret")):
            if_a = min(r["addr"] for r in rows if r["line"] == markers["classify.if"])
            ret_a = min(r["addr"] for r in rows if r["line"] == markers["classify.ret"])
            c.check(if_a < ret_a, "if condition line precedes its branch body line")

        # ---- readelf cross-checks -----------------------------------------
        readelf = which("readelf")
        if not readelf:
            print("SKIP: readelf not found; skipping readelf cross-checks")
        else:
            p = run([readelf, "-h", debug])
            c.check(p.returncode == 0 and "Type:" in p.stdout and "EXEC" in p.stdout,
                    "readelf -h: ET_EXEC")
            c.check(re.search(r"Machine:\s+AArch64", p.stdout) is not None,
                    "readelf -h: EM_AARCH64")
            c.check(re.search(r"Number of section headers:\s+9\b", p.stdout) is not None,
                    "readelf -h: 9 section headers")
            c.check(re.search(r"Section header string table index:\s+8\b", p.stdout) is not None,
                    "readelf -h: shstrndx 8")
            p = run([readelf, "-S", debug])
            c.check(p.returncode == 0 and not p.stderr.strip(),
                    f"readelf -S: clean exit ({p.stderr.strip()[:160]})")
            for name in EXPECTED_SECTIONS[1:]:
                c.check(name in p.stdout, f"readelf -S lists {name}")
            p = run([readelf, "-s", debug])
            c.check(p.returncode == 0, "readelf -s exit 0")
            for name in ("main", "add", "classify"):
                c.check(re.search(rf"FUNC\s+GLOBAL\s+DEFAULT\s+1\s+{name}\b", p.stdout) is not None,
                        f"readelf -s: FUNC GLOBAL {name} in section 1")
            p = run([readelf, "-l", debug])
            c.check(p.returncode == 0 and p.stdout.count("LOAD") == 2,
                    "readelf -l: exactly 2 LOAD segments")
            c.check(not p.stderr.strip(), f"readelf -l: no warnings ({p.stderr.strip()[:160]})")
            p = run([readelf, "--debug-dump=info", debug])
            c.check(p.returncode == 0 and not p.stderr.strip(),
                    f"readelf --debug-dump=info clean ({p.stderr.strip()[:160]})")
            c.check(re.search(r"Version:\s+4\b", p.stdout) is not None,
                    "readelf info: DWARF version 4")
            c.check("DW_TAG_compile_unit" in p.stdout, "readelf info: DW_TAG_compile_unit")
            c.check("DW_TAG_subprogram" in p.stdout, "readelf info: DW_TAG_subprogram")
            for name in ("main", "add", "classify"):
                c.check(re.search(rf"DW_AT_name\s+: {name}\b", p.stdout) is not None,
                        f"readelf info: DW_AT_name {name}")
            c.check("DW_AT_comp_dir" in p.stdout and str(fixture.parent) in p.stdout,
                    "readelf info: DW_AT_comp_dir == fixture directory")
            c.check("DW_AT_stmt_list" in p.stdout, "readelf info: DW_AT_stmt_list")
            p = run([readelf, "--debug-dump=rawline", debug])
            c.check(p.returncode == 0 and not p.stderr.strip(),
                    f"readelf rawline clean ({p.stderr.strip()[:160]})")
            c.check(re.search(r"DWARF Version:\s+4\b", p.stdout) is not None,
                    "readelf rawline: DWARF version 4")
            c.check(str(fixture) in p.stdout, "readelf rawline: fixture path in file table")
            p = run([readelf, "--debug-dump=decodedline", debug])
            c.check(p.returncode == 0 and not p.stderr.strip(),
                    f"readelf decodedline clean ({p.stderr.strip()[:160]})")
            decoded: dict[int, list[int]] = {}
            for m in re.finditer(r"^\S+\s+(\d+)\s+(0x[0-9a-fA-F]+)\s", p.stdout, re.M):
                decoded.setdefault(int(m.group(1)), []).append(int(m.group(2), 16))
            for marker, fname in MARKER_FUNCTIONS.items():
                if marker not in markers:
                    continue
                mline = markers[marker]
                lo, hi = func_range(fname)
                c.check(any(lo <= a < hi for a in decoded.get(mline, [])),
                        f"readelf decodedline: line {mline} ({marker}) maps inside {fname}")

        # ---- gdb checks ----------------------------------------------------
        gdb = which("gdb")
        if not gdb:
            print("SKIP: gdb not found; skipping gdb checks")
        else:
            info_line = run([gdb, "-batch", "-nx", "-ex", f"info line {fixture}:{markers.get('main.call', 1)}",
                             "-ex", "disassemble /s main", debug])
            c.check(info_line.returncode == 0, f"gdb info line/disassemble exit 0 ({info_line.stderr.strip()[:160]})")
            c.check("warning:" not in info_line.stderr and "warning:" not in info_line.stdout,
                    "gdb: no warnings (sections inside segments)")
            for marker, fname in MARKER_FUNCTIONS.items():
                if marker not in markers:
                    continue
                mline = markers[marker]
                lo, hi = func_range(fname)
                p = run([gdb, "-batch", "-nx", "-ex", f"info line {fixture}:{mline}", debug])
                m = re.search(r"Line (\d+) of \"([^\"]+)\" starts at address (0x[0-9a-fA-F]+)", p.stdout)
                c.check(p.returncode == 0 and m is not None and int(m.group(1)) == mline and
                        m.group(2) == str(fixture) and lo <= int(m.group(3), 16) < hi,
                        f"gdb info line {fixture.name}:{mline} ({marker}) resolves inside {fname}: "
                        f"{p.stdout.strip().splitlines()[-1] if p.stdout.strip() else p.stderr.strip()[:120]}")
            out = info_line.stdout
            c.check("Dump of assembler code for function main:" in out,
                    "gdb disassemble /s main: function header")
            c.check("let x = add(2, 3)" in out, "gdb disassemble /s main: source line let x")
            c.check('println("dwarf fixture: {}", y)' in out,
                    "gdb disassemble /s main: source line println")
            c.check(re.search(r"<\+0>:\s+stp", out) is not None,
                    "gdb disassemble /s main: interleaves assembly with source")
            # Live session: break at main, run, backtrace, step one line.
            live = run([gdb, "-batch", "-nx", "-ex", "break main", "-ex", "run", "-ex", "bt",
                        "-ex", "next", "-ex", "info line *$pc", "-ex", "continue", debug],
                       timeout=60)
            combined = live.stdout + live.stderr
            if ("Cannot insert breakpoint" in combined or "ptrace" in combined or
                    "Could not trace" in combined or "Operation not permitted" in combined):
                print("SKIP: gdb cannot run the program on this host (ptrace restricted)")
            else:
                c.check(live.returncode == 0, f"gdb break main/run/bt exit 0 ({live.stderr.strip()[:160]})")
                c.check("Breakpoint 1, main" in combined, "gdb: breakpoint at main hit")
                c.check(f"at {fixture}:" in combined, "gdb: breakpoint reports the fixture source path")
                c.check(re.search(r"#0\s+main \(\) at .*dwarf_fixture\.hydro:\d+", combined) is not None,
                        "gdb: backtrace names main with source location")
                c.check("dwarf fixture: 10" in combined, "gdb: program output identical under gdb")
                m = re.search(r"Line (\d+) of \"[^\"]*dwarf_fixture\.hydro\" starts at address", combined)
                c.check(m is not None and int(m.group(1)) == markers.get("main.classify", -1),
                        f"gdb: after `next` the PC is on the main.classify line "
                        f"({m.group(1) if m else 'none'})")

        # ---- scope limits: dynamic FFI and test mode emit no debug info ----
        ffi_src = tmp / "ffi_scope.hydro"
        ffi_src.write_text('extern "C" fn puts(s: String) -> Int;\n\n'
                           'fn main() {\n'
                           '    let n = puts("hi")\n'
                           '    println("puts={}", n)\n'
                           '}\n', encoding="utf-8")
        ffi_bin = tmp / "ffi_scope"
        p = run([binary, "build", ffi_src, "-g", "--include", "stdio.h", "-o", ffi_bin])
        if p.returncode != 0:
            print(f"SKIP: dynamic FFI fixture did not build: {p.stderr.strip()[:160]}")
        else:
            fe = Elf(ffi_bin.read_bytes())
            c.eq(fe.e_shoff, 0, "dynamic FFI ELF with -g has no section headers")
            c.eq(fe.e_shnum, 0, "dynamic FFI ELF with -g has no debug sections")
            c.check(b".debug_" not in ffi_bin.read_bytes(),
                    "dynamic FFI ELF with -g contains no .debug_* names")
            r = run([ffi_bin])
            c.check(r.returncode == 0 and "puts=" in r.stdout,
                    "dynamic FFI ELF still runs with -g")

        test_src = tmp / "test_scope.hydro"
        test_src.write_text('test "one" {\n    assert(1 + 1 == 2)\n}\n', encoding="utf-8")
        test_cwd = tmp / "test_scope_cwd"
        test_cwd.mkdir()
        p = run([binary, "test", test_src, "-g"], cwd=test_cwd)
        if p.returncode != 0:
            print(f"SKIP: hydrogen test -g fixture failed: {(p.stdout + p.stderr).strip()[:160]}")
        else:
            built = sorted((test_cwd / ".hydrogen" / "test").glob("*/*"))
            built = [b for b in built if b.is_file()]
            if not built:
                print("SKIP: test-mode binary not found under .hydrogen/test")
            else:
                te = Elf(built[0].read_bytes())
                c.eq(te.e_shoff, 0, "test-mode binary with -g has no section headers")
                c.check(b".debug_" not in built[0].read_bytes(),
                        "test-mode binary with -g contains no .debug_* names")
    finally:
        if args.keep:
            print(f"kept temporary directory: {tmp}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)

    total = c.passed + len(c.failed)
    print(f"dwarf selftest: {c.passed} passed, {len(c.failed)} failed ({total} checks)")
    if c.failed:
        print("failed checks:")
        for f in c.failed:
            print(f"  - {f}")
        return 1
    print("ALL DWARF CHECKS PASSED")
    return 0


def mask_elf_header(data: bytes) -> bytes:
    """ELF header with the section-header fields (e_shoff/e_shentsize/e_shnum/
    e_shstrndx) zeroed, for comparing plain and debug builds."""
    b = bytearray(data[:64])
    b[40:48] = b"\0" * 8
    b[58:64] = b"\0" * 6
    return bytes(b)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
