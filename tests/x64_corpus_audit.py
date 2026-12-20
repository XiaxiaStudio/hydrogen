#!/usr/bin/env python3
"""Cross-target audit: compile committed H corpus for x86-64 Linux and run it.

For every `.hydro` under tests/run, tests/native_probes and tests/native:
  * build with `--target=x86_64-linux` (temp output, no external toolchain);
  * accept either
      - a successful build whose binary (run under qemu-x86_64 or natively)
        matches the committed golden .out/.exit/.err, or
      - a clean `x64 backend: ...` unsupported diagnostic (exit 1, no signal),
  * fail on compiler crashes/timeouts, other diagnostics, mismatches, or
    runtime crashes/timeouts.

This catches miscompiles and backend crashes as x64 coverage grows.  Exit 0
only when every source is accounted for with zero failures.

Like tests/native_diff.py, the run step prepares a scratch working directory
(`.hydrogen/x64_audit_io/`) containing an executable noexec_fixture script and
runs tests/native_probes/runtime_io_edges there (so its ENOEXEC /bin/sh
fallback and "./noexec_fixture" lookups match the golden).  Builds run with the
minimal environment (PATH=/nonexistent, proving no external toolchain); the
compiled programs run with HYDROGEN_TEST_ENV=yes and PATH=/usr/bin:/bin so
exec("echo") fixtures can resolve standard commands.  `tests/run/io.hydro` also
needs a `.hydrogen/` directory in the working directory, which is created here.
"""
from __future__ import annotations

import os
import pathlib
import platform
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
HYDROGEN = pathlib.Path(os.environ.get("HYDROGEN_BIN", str(ROOT / "build" / "hydrogen")))
TARGET = "x86_64-linux"
TARGET_ERR = "x64 backend:"


def find_runner() -> list[str] | None:
    """Return command prefix for running x86-64 binaries, or None (native)."""
    if platform.machine().lower() in ("x86_64", "amd64", "x64"):
        return None
    cands = []
    if os.environ.get("QEMU_X86_64"):
        cands.append(os.environ["QEMU_X86_64"])
    cands += [
        "/tmp/x64tools/qstatic/usr/bin/qemu-x86_64-static",
        "/tmp/x64tools/qemu/usr/bin/qemu-x86_64-static",
        "/tmp/x64tools/qstatic/usr/bin/qemu-x86_64",
    ]
    for name in ("qemu-x86_64-static", "qemu-x86_64"):
        found = shutil.which(name)
        if found:
            cands.append(found)
    for c in cands:
        if c and os.path.isfile(c) and os.access(c, os.X_OK):
            return [c]
    return None


def find_x86_sysroot() -> pathlib.Path | None:
    """Optional x86-64 Linux sysroot for running dynamic FFI binaries (extern
    "C") under qemu on a non-x86-64 host: $X64_SYSROOT or the local test
    tooling directory /tmp/x64tools/x86root."""
    cands = []
    env = os.environ.get("X64_SYSROOT")
    if env:
        cands.append(pathlib.Path(env))
    cands.append(pathlib.Path("/tmp/x64tools/x86root"))
    for cand in cands:
        loader = cand / "lib64" / "ld-linux-x86-64.so.2"
        libc = cand / "lib" / "x86_64-linux-gnu" / "libc.so.6"
        if not libc.exists():
            libc = cand / "usr" / "lib" / "x86_64-linux-gnu" / "libc.so.6"
        if loader.exists() and libc.exists():
            return cand
    return None


def elf_has_interp(path: pathlib.Path) -> bool:
    """True when the ELF64 image has a PT_INTERP program header (dynamically
    linked FFI executable)."""
    try:
        data = path.read_bytes()
    except OSError:
        return False
    if len(data) < 64 or data[:4] != b"\x7fELF" or data[4] != 2:
        return False
    phoff = struct.unpack_from("<Q", data, 32)[0]
    phentsize = struct.unpack_from("<H", data, 54)[0]
    phnum = struct.unpack_from("<H", data, 56)[0]
    if phentsize < 56 or phoff + phentsize * phnum > len(data):
        return False
    for i in range(phnum):
        p_type = struct.unpack_from("<I", data, phoff + i * phentsize)[0]
        if p_type == 3:  # PT_INTERP
            return True
    return False


def main() -> int:
    if not HYDROGEN.exists():
        print("compiler not found; run `make` first", file=sys.stderr)
        return 2
    runner = find_runner()
    env = {
        "PATH": "/nonexistent", "CXX": "/nonexistent",
        "HOME": os.environ.get("HOME", "/tmp"),
        "HYDROGEN_TEST_ENV": "yes", "LC_ALL": "C.UTF-8",
    }
    for key in ("ASAN_OPTIONS", "UBSAN_OPTIONS", "LSAN_OPTIONS"):
        if key in os.environ:
            env[key] = os.environ[key]
    run_env = dict(env)
    run_env["PATH"] = "/usr/bin:/bin"
    sysroot = find_x86_sysroot() if runner is not None else None
    if runner is not None and sysroot is not None:
        # Dynamic FFI binaries (corpus: ffi_demo) need an x86-64 ld.so + libc.
        run_env["QEMU_LD_PREFIX"] = str(sysroot)
    (ROOT / ".hydrogen").mkdir(exist_ok=True)
    io_cwd = ROOT / ".hydrogen" / "x64_audit_io"
    io_cwd.mkdir(parents=True, exist_ok=True)
    noexec = io_cwd / "noexec_fixture"
    noexec.write_text('echo noexec_fallback "$@"\n', encoding="utf-8")
    noexec.chmod(0o755)
    if runner is None:
        run_prefix: list[str] = []
    else:
        run_prefix = runner
    files: list[pathlib.Path] = []
    for d in ("tests/run", "tests/native_probes", "tests/native"):
        files += sorted((ROOT / d).glob("*.hydro"))
    total = unsupported = matched = compiled_no_golden = skipped_dynamic = 0
    failures: list[str] = []
    with tempfile.TemporaryDirectory(prefix="h_x64_audit_") as td:
        binpath = pathlib.Path(td) / "prog"
        for p in files:
            total += 1
            rel = str(p.relative_to(ROOT))
            base = p.with_suffix("")
            if binpath.exists():
                binpath.unlink()
            flags = shlex.split(base.with_suffix(".flags").read_text()) if base.with_suffix(".flags").exists() else []
            try:
                br = subprocess.run(
                    [str(HYDROGEN), "build", str(p), f"--target={TARGET}", *flags, "-o", str(binpath)],
                    cwd=str(ROOT), capture_output=True, text=True, timeout=15, env=env,
                )
            except subprocess.TimeoutExpired:
                failures.append(f"{rel}: build timeout")
                continue
            if br.returncode < 0:
                failures.append(f"{rel}: build killed by signal {-br.returncode}")
                continue
            if br.returncode == 1 and TARGET_ERR in br.stderr:
                if binpath.exists():
                    failures.append(f"{rel}: unsupported but wrote a binary")
                else:
                    unsupported += 1
                continue
            if br.returncode != 0:
                failures.append(f"{rel}: unexpected build failure rc={br.returncode}: {br.stderr.strip()[:160]}")
                continue
            if not base.with_suffix(".out").exists():
                compiled_no_golden += 1
                continue
            if runner is not None and runner[0].endswith("qemu-x86_64-static") and not os.access(runner[0], os.X_OK):
                failures.append("qemu runner not executable")
                break
            if runner is not None and sysroot is None and elf_has_interp(binpath):
                # Dynamic FFI binary and no x86-64 sysroot for qemu: the build
                # and dynamic-ELF checks already passed, but it cannot run.
                skipped_dynamic += 1
                continue
            args = run_prefix + [str(binpath)]
            if base.with_suffix(".args").exists():
                args += shlex.split(base.with_suffix(".args").read_text())
            inp = base.with_suffix(".in").read_bytes() if base.with_suffix(".in").exists() else None
            cwd = io_cwd if rel == "tests/native_probes/runtime_io_edges.hydro" else ROOT
            try:
                rr = subprocess.run(args, cwd=str(cwd), input=inp, capture_output=True, timeout=10, env=run_env)
            except subprocess.TimeoutExpired:
                failures.append(f"{rel}: run timeout")
                continue
            if rr.returncode < 0:
                failures.append(f"{rel}: run killed by signal {-rr.returncode}")
                continue
            exp_out = base.with_suffix(".out").read_bytes()
            exp_exit = int(base.with_suffix(".exit").read_text().strip()) if base.with_suffix(".exit").exists() else 0
            exp_err = base.with_suffix(".err").read_text().strip() if base.with_suffix(".err").exists() else None
            problems = []
            if rr.returncode != exp_exit:
                problems.append(f"exit {rr.returncode}!={exp_exit}")
            if rr.stdout != exp_out:
                problems.append("stdout mismatch")
            if exp_err is not None and exp_err.encode() not in rr.stderr:
                problems.append(f"stderr missing {exp_err!r}")
            elif exp_err is None and rr.stderr.strip():
                problems.append(f"unexpected stderr {rr.stderr[:80]!r}")
            if problems:
                failures.append(f"{rel}: {'; '.join(problems)}")
            else:
                matched += 1
    print(f"x64 corpus audit: total={total} matched={matched} unsupported={unsupported} "
          f"compiled_no_golden={compiled_no_golden} failures={len(failures)}"
          + (f" skipped_dynamic={skipped_dynamic}" if skipped_dynamic else "")
          + ("" if runner is not None else " (native)"))
    for f in failures:
        print("FAIL", f)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
