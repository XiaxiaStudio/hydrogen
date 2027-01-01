#!/usr/bin/env python3
"""Self-hosted hc x86_64-linux backend checks (vertical slice).

For every positive fixture in this directory (`*.hydro` without `_rejected` in
the name):
  * build with `<hc> build --target=x86_64-linux` in a minimal environment
    (PATH=/nonexistent) to prove no assembler/linker/libc is invoked;
  * inspect the raw ELF64 image (ET_EXEC, EM_X86_64, no PT_INTERP, exactly two
    PT_LOADs: R|X code and R|W data whose BSS tail is the call stack);
  * execute it under qemu-x86_64 (or natively on an x86-64 host), checking
    stdout against `<fixture>.out`, exit status against `<fixture>.exit`
    (default 0) and stderr (`<fixture>.err` substring if present, otherwise
    empty stderr). Optional `<fixture>.args` (shlex, one argv per line),
    `<fixture>.in` (stdin bytes) and `<fixture>.env` (KEY=VALUE lines) are
    honoured.
Negative fixtures (`*_rejected.hydro` + `.err` expected stderr substring) must
fail to compile with status 1 and no output binary.

CLI checks:
  * `--target=x86_64`, `--target=x64` and `--target=x86_64-linux` aliases produce
    an x86-64 ELF; the default target still emits aarch64-linux;
  * `check --target=x86_64-linux` is target independent and succeeds even for
    sources containing thread/FFI constructs;
  * a `run --target=x86_64-linux` executes through $HYDROGEN_QEMU when set and
    fails cleanly when it is absent.

Usage:
  python3 tests/selfhost/hc_x64/checks.py --compiler /path/to/hc \
      [--qemu /path/to/qemu-x86_64] [--filter TEXT] [--verbose]

If --compiler is omitted, $HYDROGEN_BIN is used, else selfhost/src/hc.hydro is
built with $REFERENCE_HYDROGEN (default build/hydrogen) into a temporary file.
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

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[2]
EM_X86_64 = 62
EM_AARCH64 = 183


def find_qemu(explicit: str | None) -> str | None:
    cands = []
    if explicit:
        cands.append(explicit)
    if os.environ.get("QEMU_X86_64"):
        cands.append(os.environ["QEMU_X86_64"])
    cands += ["/tmp/qemu-user/usr/bin/qemu-x86_64", "/tmp/x64tools/qstatic/usr/bin/qemu-x86_64-static"]
    for name in ("qemu-x86_64", "qemu-x86_64-static"):
        found = shutil.which(name)
        if found:
            cands.append(found)
    for c in cands:
        if c and os.path.isfile(c) and os.access(c, os.X_OK):
            return c
    return None


def host_is_x86_64() -> bool:
    return platform.machine().lower() in ("x86_64", "amd64", "x64")


def check_elf(path: pathlib.Path, machine: int, static_x64: bool) -> list[str]:
    errs: list[str] = []
    data = path.read_bytes()
    if len(data) < 64 or data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        return ["not a little-endian ELF64 image"]
    e_type = struct.unpack_from("<H", data, 16)[0]
    e_machine = struct.unpack_from("<H", data, 18)[0]
    e_phoff = struct.unpack_from("<Q", data, 32)[0]
    e_phentsize = struct.unpack_from("<H", data, 54)[0]
    e_phnum = struct.unpack_from("<H", data, 56)[0]
    if e_type != 2:
        errs.append(f"e_type={e_type}, expected ET_EXEC(2)")
    if e_machine != machine:
        errs.append(f"e_machine={e_machine}, expected {machine}")
    phdrs = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        if e_phentsize < 56 or off + 56 > len(data):
            errs.append("truncated program header table")
            break
        p_type, p_flags = struct.unpack_from("<II", data, off)
        p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align = struct.unpack_from("<QQQQQQ", data, off + 8)
        phdrs.append((p_type, p_flags, p_offset, p_vaddr, p_filesz, p_memsz))
    if any(p[0] == 3 for p in phdrs):
        errs.append("unexpected PT_INTERP (expected static executable)")
    if static_x64:
        rx = [p for p in phdrs if p[0] == 1 and (p[1] & 4) and (p[1] & 1)]
        rw = [p for p in phdrs if p[0] == 1 and (p[1] & 4) and (p[1] & 2)]
        if len(phdrs) != 2:
            errs.append(f"{len(phdrs)} program headers, expected 2 PT_LOAD")
        if not rx:
            errs.append("missing R|X code PT_LOAD")
        if not rw:
            errs.append("missing R|W data/call-stack PT_LOAD")
        elif not any(p[5] >= p[4] + 0x100000 for p in rw):
            errs.append("R|W PT_LOAD has no BSS call-stack tail (p_memsz >= p_filesz + 1 MiB)")
    return errs


def run_outcome(prefix: list[str], binary: pathlib.Path, args: list[str], stdin: bytes, env: dict[str, str], cwd: pathlib.Path):
    cmd = prefix + [str(binary)] + args
    return subprocess.run(cmd, input=stdin, capture_output=True, env=env, cwd=str(cwd), timeout=20)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--compiler", default=os.environ.get("HYDROGEN_BIN", ""))
    ap.add_argument("--reference", default=os.environ.get("REFERENCE_HYDROGEN", str(ROOT / "build" / "hydrogen")))
    ap.add_argument("--qemu", default=None)
    ap.add_argument("--filter", default="")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()

    tmp = pathlib.Path(tempfile.mkdtemp(prefix="hc_x64_checks_"))
    compiler = pathlib.Path(args.compiler) if args.compiler else None
    if compiler is None or not compiler.exists():
        ref = pathlib.Path(args.reference)
        if not ref.exists():
            print("checks.py: no --compiler and no reference compiler at " + str(ref), file=sys.stderr)
            return 2
        compiler = tmp / "hc"
        r = subprocess.run([str(ref), "build", str(ROOT / "selfhost/src/hc.hydro"), "-o", str(compiler)], capture_output=True, text=True)
        if r.returncode != 0:
            print("checks.py: failed to build hc with reference compiler:\n" + r.stderr, file=sys.stderr)
            return 2
    compiler = compiler.resolve()

    qemu = find_qemu(args.qemu)
    native_x64 = host_is_x86_64()
    if qemu is None and not native_x64:
        print("checks.py: qemu-x86_64 not found (pass --qemu or set QEMU_X86_64)", file=sys.stderr)
        return 2
    runner = [] if native_x64 and not qemu else [qemu] if qemu else []

    checks = 0
    failures: list[str] = []

    def ok(name: str, detail: str = "") -> None:
        nonlocal checks
        checks += 1
        if args.verbose:
            print(f"PASS  {name}{(' ' + detail) if detail else ''}")

    def fail(name: str, detail: str) -> None:
        nonlocal checks
        checks += 1
        failures.append(f"{name}: {detail}")
        print(f"FAIL  {name}: {detail}")

    fixtures = sorted(HERE.glob("*.hydro"))
    if args.filter:
        fixtures = [f for f in fixtures if args.filter in f.name]

    build_env = {
        "PATH": "/nonexistent",
        "CXX": "/nonexistent",
        "HOME": os.environ.get("HOME", "/tmp"),
        "LC_ALL": "C.UTF-8",
    }

    for f in fixtures:
        name = f.stem
        is_rejected = name.endswith("_rejected")
        outbin = tmp / (name + ".bin")
        try:
            cr = subprocess.run([str(compiler), "build", "--target=x86_64-linux", f.name, "-o", str(outbin)],
                                capture_output=True, text=True, env=build_env, cwd=str(HERE), timeout=60)
        except subprocess.TimeoutExpired:
            fail(name, "compile timed out")
            continue
        if is_rejected:
            exp = (f.with_suffix(".err")).read_text(errors="replace").strip() if f.with_suffix(".err").exists() else "error"
            if cr.returncode == 1 and exp in cr.stderr and not outbin.exists():
                ok(name, "rejected: " + exp)
            else:
                fail(name, f"expected clean rejection containing {exp!r}, rc={cr.returncode} stderr={cr.stderr.strip()[:160]!r} binary_exists={outbin.exists()}")
            continue
        if cr.returncode != 0:
            fail(name, f"compile rc={cr.returncode}: {cr.stderr.strip()[:200]}")
            continue
        elf_errs = check_elf(outbin, EM_X86_64, True)
        if elf_errs:
            fail(name, "ELF: " + "; ".join(elf_errs))
            continue
        exp_out = f.with_suffix(".out").read_bytes() if f.with_suffix(".out").exists() else b""
        exp_exit = int(f.with_suffix(".exit").read_text().strip()) if f.with_suffix(".exit").exists() else 0
        exp_err = f.with_suffix(".err").read_text(errors="replace").strip() if f.with_suffix(".err").exists() else ""
        fargs = []
        if f.with_suffix(".args").exists():
            fargs = [ln for ln in f.with_suffix(".args").read_text().split("\n") if ln != ""]
        fin = f.with_suffix(".in").read_bytes() if f.with_suffix(".in").exists() else b""
        scratch = tmp / ("run_" + name)
        scratch.mkdir()
        renv = {"HYDROGEN_TEST_ENV": "yes", "PATH": "/usr/bin:/bin", "HOME": os.environ.get("HOME", "/tmp")}
        if f.with_suffix(".env").exists():
            for line in f.with_suffix(".env").read_text().splitlines():
                if "=" in line:
                    k, v = line.split("=", 1)
                    renv[k] = v
        try:
            rr = run_outcome(runner, outbin, fargs, fin, renv, scratch)
        except subprocess.TimeoutExpired:
            fail(name, "runtime timed out")
            continue
        errs = []
        if rr.stdout != exp_out:
            errs.append("stdout mismatch")
        if rr.returncode != exp_exit:
            errs.append(f"exit {rr.returncode} != {exp_exit}")
        errtext = rr.stderr.decode("latin1")
        if exp_err:
            if exp_err not in errtext:
                errs.append(f"stderr missing {exp_err!r}")
        elif errtext != "":
            errs.append(f"unexpected stderr {errtext[:120]!r}")
        if errs:
            fail(name, ", ".join(errs))
        else:
            ok(name)

    # ---- CLI / target-selection checks ----
    if not args.filter:
        cli_dir = tmp / "cli"
        cli_dir.mkdir()
        (cli_dir / "hello.hydro").write_text('fn main() -> Int {\n    println("hi")\n    return 5\n}\n')
        (cli_dir / "threads.hydro").write_text('fn main() -> Int {\n    let h = spawn(|| { println("in thread") })\n    return 0\n}\n')

        def run_cli(args_: list[str], env_extra: dict[str, str] | None = None, cwd: pathlib.Path = cli_dir):
            env = dict(build_env)
            if env_extra:
                env.update(env_extra)
            return subprocess.run([str(compiler)] + args_, capture_output=True, text=True, env=env, cwd=str(cwd), timeout=60)

        # default target remains aarch64-linux
        r = run_cli(["build", "hello.hydro", "-o", "hello.a64"])
        if r.returncode == 0 and not check_elf(cli_dir / "hello.a64", EM_AARCH64, False):
            ok("cli: default target aarch64-linux")
        else:
            fail("cli: default target aarch64-linux", f"rc={r.returncode} {r.stderr.strip()[:120]}")

        # aliases accepted and produce working x86-64 ELF
        for alias in ("x86_64", "x64", "x86_64-linux"):
            r = run_cli(["build", "hello.hydro", "--target=" + alias, "-o", "hello." + alias])
            if r.returncode == 0 and not check_elf(cli_dir / ("hello." + alias), EM_X86_64, True):
                rr = run_outcome(runner, cli_dir / ("hello." + alias), [], b"", {"PATH": "/usr/bin:/bin"}, cli_dir)
                if rr.returncode == 5 and rr.stdout == b"hi\n" and rr.stderr == b"":
                    ok("cli: target alias " + alias)
                else:
                    fail("cli: target alias " + alias, f"run rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}")
            else:
                fail("cli: target alias " + alias, f"build rc={r.returncode} {r.stderr.strip()[:120]}")

        # unknown target diagnostic
        r = run_cli(["check", "hello.hydro", "--target=bogus"])
        if r.returncode == 1 and "unknown target 'bogus'" in r.stderr:
            ok("cli: unknown target rejected")
        else:
            fail("cli: unknown target rejected", f"rc={r.returncode} stderr={r.stderr.strip()[:120]!r}")

        # check is target-independent: threads/extern sources pass check for x86_64
        r = run_cli(["check", "threads.hydro", "--target=x86_64-linux"])
        if r.returncode == 0 and "ok: threads.hydro" in r.stdout:
            ok("cli: check --target=x86_64-linux on thread source")
        else:
            fail("cli: check --target=x86_64-linux on thread source", f"rc={r.returncode} out={r.stdout.strip()[:80]!r} err={r.stderr.strip()[:80]!r}")

        # run via HYDROGEN_QEMU, and clean failure without it
        if qemu is not None:
            r = run_cli(["run", "hello.hydro", "--target=x86_64-linux"], {"HYDROGEN_QEMU": qemu, "PATH": "/usr/bin:/bin"})
            if r.returncode == 5 and r.stdout == "hi\n" and r.stderr == "":
                ok("cli: run --target=x86_64-linux uses HYDROGEN_QEMU")
            else:
                fail("cli: run --target=x86_64-linux uses HYDROGEN_QEMU", f"rc={r.returncode} out={r.stdout!r} err={r.stderr.strip()[:120]!r}")
            r = run_cli(["run", "hello.hydro", "--target=x86_64-linux"], {"PATH": "/usr/bin:/bin"})
            if r.returncode == 1 and "HYDROGEN_QEMU" in r.stderr:
                ok("cli: run --target=x86_64-linux without HYDROGEN_QEMU fails cleanly")
            else:
                fail("cli: run --target=x86_64-linux without HYDROGEN_QEMU fails cleanly", f"rc={r.returncode} err={r.stderr.strip()[:120]!r}")

        # run argument forwarding through qemu
        if qemu is not None:
            (cli_dir / "args.hydro").write_text('fn main() -> Int {\n    let a = args()\n    println("{} {}", a.len(), a[1])\n    return 2\n}\n')
            r = run_cli(["run", "args.hydro", "--target=x86_64-linux", "--", "one", "two"], {"HYDROGEN_QEMU": qemu, "PATH": "/usr/bin:/bin"})
            if r.returncode == 2 and r.stdout == "3 one\n" and r.stderr == "":
                ok("cli: run forwards program arguments")
            else:
                fail("cli: run forwards program arguments", f"rc={r.returncode} out={r.stdout!r} err={r.stderr.strip()[:120]!r}")

    print(f"HC X64 CHECKS: {checks - len(failures)} passed, {len(failures)} failed, {checks} total")
    for fl in failures:
        print("  - " + fl)
    shutil.rmtree(tmp, ignore_errors=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
