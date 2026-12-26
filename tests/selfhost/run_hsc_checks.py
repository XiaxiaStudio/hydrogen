#!/usr/bin/env python3
"""End-to-end checks for the 2.0 MVP self-hosting H compiler (hsc).

Builds selfhost/hsc.hydro with the C++ hydrogen (stage0), then verifies the
aarch64-linux self-hosting closure:

  stage0: hydrogen build selfhost/hsc.hydro --include selfhost/sys.h -> stage1
  stage1: stage1 < selfhost/hsc.hydro -> stage2
  stage2: stage2 < selfhost/hsc.hydro -> stage3
  stage2 must be byte-identical to stage3.

The low-level H subset fixtures under tests/selfhost/hsc/ are compiled by the
reference hydrogen and by stage1/stage2/stage3; outputs (ELF bytes, runtime
stdout and exit code) must match the reference.

This MVP targets aarch64-linux only (the hsc backend emits AArch64 ELF).
On other hosts the script prints SKIP and exits 0.

Usage:
  python3 tests/selfhost/run_hsc_checks.py
  python3 tests/selfhost/run_hsc_checks.py --compiler ./build/hydrogen --keep-work
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import pathlib
import platform
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
SRC = ROOT / "selfhost" / "hsc.hydro"
SYS_H = ROOT / "selfhost" / "sys.h"
FIXTURE_DIR = ROOT / "tests" / "selfhost" / "hsc"


def parse_elf(data: bytes) -> dict:
    if len(data) < 64 or data[:4] != b"\x7fELF":
        raise ValueError("missing ELF magic")
    fields = struct.unpack_from("<16sHHIQQQIHHHHHH", data, 0)
    (_, e_type, e_machine, e_version, e_entry, e_phoff, e_shoff, e_flags,
     e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx) = fields
    out = {
        "class": data[4], "data": data[5], "type": e_type, "machine": e_machine,
        "entry": e_entry, "phoff": e_phoff, "phnum": e_phnum,
        "phentsize": e_phentsize, "shnum": e_shnum,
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


def valid_hsc_elf(path: pathlib.Path) -> tuple[bool, str]:
    try:
        data = path.read_bytes()
        info = parse_elf(data)
    except Exception as exc:  # noqa: BLE001
        return False, str(exc)
    if info["class"] != 2 or info["data"] != 1:
        return False, "expected ELF64 little-endian"
    if info["type"] != 2 or info["machine"] != 183:
        return False, f"expected ET_EXEC/EM_AARCH64, got {info['type']}/{info['machine']}"
    if info["phnum"] != 1:
        return False, f"expected exactly one PT_LOAD program header, got {info['phnum']}"
    p = info["phdrs"][0]
    if p["type"] != 1 or p["offset"] != 0 or p["vaddr"] != 0x400000:
        return False, f"unexpected load segment: {p}"
    if p["filesz"] != len(data) or p["memsz"] != len(data) or not (p["flags"] & 1):
        return False, f"bad segment sizes/flags: {p} (len={len(data)})"
    if p["align"] != 0x1000:
        return False, f"unexpected alignment: {p['align']}"
    return True, ""


def run(cmd: list[str], *, input_bytes: bytes | None = None, timeout: float = 30.0,
        cwd: pathlib.Path = ROOT) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, input=input_bytes, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, timeout=timeout, cwd=str(cwd))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", "--hydrogen", dest="compiler",
                    default=str(ROOT / "build" / "hydrogen"), help="stage0 hydrogen compiler")
    ap.add_argument("--keep-work", action="store_true")
    ap.add_argument("--skip-fixtures", action="store_true")
    args = ap.parse_args()

    if platform.system() != "Linux" or platform.machine() not in ("aarch64", "arm64"):
        print(f"SKIP  hsc MVP checks require Linux aarch64 (host: {platform.system()} {platform.machine()})")
        return 0

    compiler = pathlib.Path(args.compiler).resolve()
    if not compiler.is_file():
        print(f"FAIL  stage0 compiler missing: {compiler}")
        return 1
    if not SRC.is_file() or not SYS_H.is_file():
        print(f"FAIL  missing selfhost/hsc.hydro or selfhost/sys.h")
        return 1

    work = pathlib.Path(tempfile.mkdtemp(prefix="hydrogen_hsc_"))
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
                for line in detail.rstrip().splitlines()[:16]:
                    print("      " + line)

    try:
        # 1. stage0 builds stage1.
        stage1 = work / "stage1"
        r = run([str(compiler), "build", str(SRC), "--include", str(SYS_H), "-o", str(stage1)], timeout=120.0)
        detail = f"exit={r.returncode}\nstdout={r.stdout.decode('utf-8', 'replace')}\nstderr={r.stderr.decode('utf-8', 'replace')}"
        check("stage0 hydrogen builds stage1", r.returncode == 0 and stage1.is_file(), detail)
        if not stage1.is_file():
            raise SystemExit(1)

        source = SRC.read_bytes()
        stages = [("stage1", stage1)]
        for idx in (2, 3):
            prev_name, prev = stages[-1]
            r = run([str(prev)], input_bytes=source, timeout=60.0)
            out_path = work / f"stage{idx}"
            ok = r.returncode == 0 and len(r.stdout) > 0
            detail = f"{prev_name} exit={r.returncode} stdout_len={len(r.stdout)} stderr={r.stderr.decode('utf-8', 'replace')[:400]}"
            check(f"{prev_name} compiles selfhost/hsc.hydro -> stage{idx}", ok, detail)
            if not ok:
                raise SystemExit(1)
            out_path.write_bytes(r.stdout)
            ok_elf, elf_detail = valid_hsc_elf(out_path)
            check(f"stage{idx} is a static aarch64 PT_LOAD ELF", ok_elf, elf_detail)
            out_path.chmod(0o755)
            stages.append((f"stage{idx}", out_path))

        s2 = (work / "stage2").read_bytes()
        s3 = (work / "stage3").read_bytes()
        h2 = hashlib.md5(s2).hexdigest()
        h3 = hashlib.md5(s3).hexdigest()
        check("self-hosting fixed point: stage2 == stage3 (byte identical)", s2 == s3,
              f"stage2 md5={h2} len={len(s2)}\nstage3 md5={h3} len={len(s3)}")
        print(f"      stage2={len(s2)} bytes md5={h2}")

        # 2. Fixtures: reference output and all hsc stages must agree.
        if not args.skip_fixtures:
            fixtures = sorted(FIXTURE_DIR.glob("*.hydro"))
            check("hsc fixture corpus exists", bool(fixtures), f"no *.hydro under {FIXTURE_DIR}")
            for fixture in fixtures:
                name = fixture.stem
                fixture_bytes = fixture.read_bytes()
                ref_bin = work / f"{name}.ref"
                r = run([str(compiler), "build", str(fixture), "--include", str(SYS_H), "-o", str(ref_bin)], timeout=60.0)
                if r.returncode != 0:
                    check(f"reference builds fixture {name}", False,
                          f"exit={r.returncode} stderr={r.stderr.decode('utf-8', 'replace')}")
                    continue
                ref_run = run([str(ref_bin)], timeout=10.0)
                expected = (ref_run.returncode, ref_run.stdout)
                check(f"reference runs fixture {name}", True)

                hsc_bins = []
                for label, stage_path in stages:
                    r = run([str(stage_path)], input_bytes=fixture_bytes, timeout=30.0)
                    if r.returncode != 0 or not r.stdout:
                        check(f"{label} compiles fixture {name}", False,
                              f"exit={r.returncode} stdout_len={len(r.stdout)} stderr={r.stderr.decode('utf-8', 'replace')[:300]}")
                        continue
                    out_path = work / f"{name}.{label}"
                    out_path.write_bytes(r.stdout)
                    out_path.chmod(0o755)
                    ok_elf, elf_detail = valid_hsc_elf(out_path)
                    check(f"{label} compiles fixture {name} to static aarch64 ELF", ok_elf, elf_detail)
                    hsc_bins.append((label, out_path))
                    try:
                        rr = run([str(out_path)], timeout=10.0)
                        ok = (rr.returncode, rr.stdout) == expected
                        check(f"{label} runs fixture {name} (rc={expected[0]}, stdout={len(expected[1])} bytes)",
                              ok,
                              f"expected rc={expected[0]} stdout={expected[1]!r}\n"
                              f"got rc={rr.returncode} stdout={rr.stdout!r} stderr={rr.stderr!r}")
                    except Exception as exc:  # noqa: BLE001
                        check(f"{label} runs fixture {name}", False, str(exc))

                if len(hsc_bins) == 3:
                    same = all(p.read_bytes() == hsc_bins[0][1].read_bytes() for _, p in hsc_bins[1:])
                    check(f"fixture {name}: stage1/stage2/stage3 emit identical ELF", same,
                          "generated binaries differ")

        if args.keep_work:
            print(f"      work dir kept: {work}")
        else:
            shutil.rmtree(work, ignore_errors=True)

        print(f"\nHSC MVP SUMMARY: {passed} passed, {failed} failed, {passed + failed} total")
        return 1 if failed else 0
    finally:
        if not args.keep_work:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
