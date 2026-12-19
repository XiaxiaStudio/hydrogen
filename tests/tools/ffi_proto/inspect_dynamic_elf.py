#!/usr/bin/env python3
"""Inspect the prototype's section-header-less dynamic ELF.

The generated files have no section headers, so tools that rely on them (and
this script) read the program headers, PT_DYNAMIC and the dynamic tables
directly.  Usage: inspect_dynamic_elf.py <elf> [--raw]

It prints: ELF header, program headers, DT_* tags, DT_NEEDED list, .dynsym,
.rela.plt entries and the SysV hash table.  Exit code 1 if a basic invariant
fails (e.g. a relocation type other than R_AARCH64_JUMP_SLOT is present).
"""
from __future__ import annotations

import struct
import sys

PT_NAMES = {
    0: "PT_NULL",
    1: "PT_LOAD",
    2: "PT_DYNAMIC",
    3: "PT_INTERP",
    4: "PT_NOTE",
    6: "PT_PHDR",
    7: "PT_TLS",
    0x6474E551: "PT_GNU_STACK",
}
DT_NAMES = {
    0: "DT_NULL",
    1: "DT_NEEDED",
    2: "DT_PLTRELSZ",
    3: "DT_PLTGOT",
    4: "DT_HASH",
    5: "DT_STRTAB",
    6: "DT_SYMTAB",
    7: "DT_RELA",
    8: "DT_RELASZ",
    9: "DT_RELAENT",
    10: "DT_STRSZ",
    11: "DT_SYMENT",
    12: "DT_INIT",
    13: "DT_FINI",
    20: "DT_PLTREL",
    23: "DT_JMPREL",
    24: "DT_BIND_NOW",
    30: "DT_FLAGS",
    0x6FFFFFFB: "DT_FLAGS_1",
    0x6FFFFEF5: "DT_GNU_HASH",
}
REL_NAMES = {1025: "R_AARCH64_GLOB_DAT", 1026: "R_AARCH64_JUMP_SLOT",
             1027: "R_AARCH64_RELATIVE", 1032: "R_AARCH64_IRELATIVE"}


def u16(b, o): return struct.unpack_from("<H", b, o)[0]
def u32(b, o): return struct.unpack_from("<I", b, o)[0]
def u64(b, o): return struct.unpack_from("<Q", b, o)[0]


def cstr(b, off):
    end = b.index(0, off)
    return b[off:end].decode("utf-8", "replace")


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    data = open(sys.argv[1], "rb").read()
    raw = "--raw" in sys.argv[2:]
    assert data[:4] == b"\x7fELF", "not an ELF"
    e_type, e_machine = u16(data, 16), u16(data, 18)
    e_entry, e_phoff, e_shoff = u64(data, 24), u64(data, 32), u64(data, 40)
    e_phentsize, e_phnum = u16(data, 54), u16(data, 56)
    e_shnum = u16(data, 60)
    print(f"ELF: type={e_type} (2=ET_EXEC) machine={e_machine} (183=EM_AARCH64) "
          f"entry=0x{e_entry:x} phoff=0x{e_phoff:x} phnum={e_phnum} shnum={e_shnum}")
    phdrs = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, p_flags = u32(data, off), u32(data, off + 4)
        p_offset, p_vaddr = u64(data, off + 8), u64(data, off + 16)
        p_filesz, p_memsz, p_align = u64(data, off + 32), u64(data, off + 40), u64(data, off + 48)
        phdrs.append((p_type, p_flags, p_offset, p_vaddr, p_filesz, p_memsz, p_align))
        print(f"  {PT_NAMES.get(p_type, hex(p_type)):<12} off=0x{p_offset:06x} "
              f"vaddr=0x{p_vaddr:08x} filesz=0x{p_filesz:x} memsz=0x{p_memsz:x} "
              f"flags={p_flags} align=0x{p_align:x}")

    def v2f(vaddr):
        for p_type, _, p_offset, p_vaddr, p_filesz, _, _ in phdrs:
            if p_type == 1 and p_vaddr <= vaddr < p_vaddr + p_filesz:
                return p_offset + (vaddr - p_vaddr)
        raise ValueError(f"vaddr 0x{vaddr:x} not mapped")

    loads = [p for p in phdrs if p[0] == 1]
    for p in loads:
        assert (p[3] - p[2]) % p[6] == 0, "PT_LOAD p_offset/p_vaddr congruence violated"
    interp = [p for p in phdrs if p[0] == 3]
    if interp:
        print(f"interp: {cstr(data, interp[0][2])!r}")
    dynph = [p for p in phdrs if p[0] == 2][0]
    dyn_off, dyn_sz = dynph[2], dynph[4]
    tags = []
    for o in range(dyn_off, dyn_off + dyn_sz, 16):
        tags.append((u64(data, o), u64(data, o + 8)))
    print(f"dynamic: {len(tags)} entries at file offset 0x{dyn_off:x}")
    dmap = {}
    for tag, val in tags:
        dmap[tag] = val
    for tag, val in tags:
        name = DT_NAMES.get(tag, hex(tag))
        extra = ""
        if tag == 1:
            extra = f" -> {cstr(data, v2f(dmap[5]) + val)!r}"
        print(f"  {name:<14} 0x{val:x}{extra}")
    assert tags[-1][0] == 0, "DT_NULL must terminate the dynamic array"
    strtab_off = v2f(dmap[5])
    symtab_off = v2f(dmap[6])
    strsz = dmap[10]
    syment = dmap[11]
    nchain = u32(data, v2f(dmap[4]) + 4)
    print(f"dynstr: {strsz} bytes at vaddr 0x{dmap[5]:x}; {nchain} dynsym entries "
          f"(DT_SYMENT={syment}); hash: nbucket={u32(data, v2f(dmap[4]))}, nchain={nchain}")

    syms = []
    for i in range(nchain):
        o = symtab_off + i * syment
        st_name = u32(data, o)
        st_info, st_other, st_shndx = data[o + 4], data[o + 5], u16(data, o + 6)
        st_value, st_size = u64(data, o + 8), u64(data, o + 16)
        name = cstr(data, strtab_off + st_name) if st_name else ""
        syms.append(name)
        bind, typ = st_info >> 4, st_info & 0xF
        if raw or i == 0:
            print(f"  dynsym[{i}] name={name!r} bind={bind} type={typ} shndx={st_shndx} "
                  f"value=0x{st_value:x} size={st_size}")
    print("imports: " + ", ".join(f"[{i}]={n}" for i, n in enumerate(syms) if i))
    rela_v = dmap[23]
    rela_n = dmap[2] // 24
    rela_off = v2f(rela_v)
    got_base = dmap[3]
    assert dmap[20] == 7, "DT_PLTREL must be DT_RELA (7)"
    for i in range(rela_n):
        o = rela_off + i * 24
        r_offset, r_info, r_addend = u64(data, o), u64(data, o + 8), u64(data, o + 16)
        r_sym, r_type = r_info >> 32, r_info & 0xFFFFFFFF
        print(f"  rela.plt[{i}] offset=0x{r_offset:x} (GOT+0x{r_offset - got_base:x}) "
              f"type={REL_NAMES.get(r_type, r_type)} sym={syms[r_sym] if r_sym < len(syms) else r_sym} "
              f"addend={r_addend}")
        assert r_type == 1026, "prototype expects R_AARCH64_JUMP_SLOT only"
        assert r_offset == got_base + 24 + 8 * i, "unexpected GOT slot layout"
    if not raw:
        print("GOT: 3 reserved slots then one R_AARCH64_JUMP_SLOT slot per import; "
              "DF_BIND_NOW + DF_1_NOW = eager binding")
    print("OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
