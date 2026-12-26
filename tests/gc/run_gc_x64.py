#!/usr/bin/env python3
"""x86-64 conservative-GC tests (x86_64-linux and x86_64-windows).

Runs tests/gc/x64_*.hydro with the H compiler and checks exact stdout/exit
status, plus memory boundedness:

  * x86_64-linux (default phase): the fixture is built and executed under
    qemu-x86_64 (cross host) or natively (x86-64 host).  Memory tests must
    keep their guest heap bounded.  On an x86-64 host the peak RSS sampled
    from /proc/<pid>/status (VmHWM/VmRSS) must stay under the per-test limit.
    Under qemu the host RSS is dominated by qemu itself, so the guest heap is
    measured from qemu's `-strace` log instead: only mmap(NULL, len,
    PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0) calls with
    len >= 16 MiB count as GC regions and their total plus the bitmap/work
    stack mappings must stay small (a bump allocator without collection would
    create one 16 MiB region per 16 MiB of garbage).  The host RSS is still
    sampled and reported.
  * x86_64-windows (`--host HOST`): every Windows-capable fixture is built as
    PE32+, uploaded to the real Windows host with scp and executed through a
    PowerShell script that samples the process WorkingSet64.  Peak working set
    must stay under the per-test limit and stdout/exit status must match.
    Without --host the PE is built locally and only its structure is checked.
  * Gating regressions (Linux only): tests/x64/systems_allocator_pool.hydro
    (custom #[global_allocator]; tag=1 blocks stay outside the GC regions) and
    tests/x64/systems_raw_alloc.hydro (raw_alloc permanently disables GC) are
    built and executed against their golden stdout/stderr.
  * Corpus regression (Linux only): tests/run/game_codecs.hydro (stdlib gfx
    zlib/PNG/BMP/WAV/PPM) must match its golden stdout; this program exposed
    the unaligned interior-pointer mark_word bug (same pattern as
    tests/gc/x64_unaligned_ptr.hydro, which directly covers both forms 1/2).
  * `hydrogen fmt --check` on every tests/gc/x64_*.hydro source.

Usage:
    python3 tests/gc/run_gc_x64.py
    python3 tests/gc/run_gc_x64.py --host win
    python3 tests/gc/run_gc_x64.py --host win --no-linux --only garbage
    HYDROGEN_BIN=/tmp/build-gc-x64/hydrogen python3 tests/gc/run_gc_x64.py

The compiler defaults to $HYDROGEN_BIN, else <repo>/build/hydrogen.  Uses
only the Python standard library; --host needs ssh/scp (BatchMode).
"""
from __future__ import annotations

import argparse
import base64
import os
import pathlib
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
GC_DIR = pathlib.Path(__file__).resolve().parent
QEMU_FALLBACKS = [
    "/tmp/x64tools/qstatic/usr/bin/qemu-x86_64-static",
    "/tmp/x64tools/qstatic/usr/bin/qemu-x86_64",
]
TARGET_LINUX = "x86_64-linux"
TARGET_WIN = "x86_64-windows"

# name -> per-test options.
#   rss_mb       native/Windows peak RSS limit (MiB)
#   memory       enforce guest heap bounds (Linux qemu -strace and native RSS)
#   windows      build/run for x86_64-windows
#   linux_only   skipped on Windows (system hooks are x64-Linux only)
TESTS: dict[str, dict] = {
    "x64_garbage_loop": {"rss_mb": 96, "memory": True, "windows": True},
    "x64_live_set": {"rss_mb": 128, "memory": True, "windows": True},
    "x64_deep_chain": {"rss_mb": 128, "memory": True, "windows": True},
    "x64_strings_map_json": {"rss_mb": 128, "memory": True, "windows": True},
    "x64_reuse_zero": {"rss_mb": 128, "memory": True, "windows": True},
    "x64_interior_ptr": {"rss_mb": 128, "memory": True, "windows": True},
    # Unaligned interior pointers (chunk+17 / chunk+25) are the only roots of
    # two worker-built arrays across GCs; covers the align guard in the
    # mark_word candidate check (game_codecs regression).
    "x64_unaligned_ptr": {"rss_mb": 128, "memory": True, "windows": True},
    "x64_threads": {"rss_mb": 160, "memory": False, "windows": True},
    # >16 MiB blocks: one dedicated 17 MB region + the 16 MiB storm region
    # (the second 17 MB request reuses the freed large block first-fit).
    # Under qemu the worker's last decrement of h_gc_threads may be scheduled
    # after join() returns, so a third dedicated 17 MB region is possible; the
    # bump baseline needs five.
    "x64_large_block": {
        "rss_mb": 128, "memory": True, "windows": True,
        "region_limit": 3, "anon_mb": 60,
    },
    "x64_raw_alloc": {"rss_mb": 0, "memory": False, "windows": False, "linux_only": True},
    "x64_custom_allocator": {"rss_mb": 0, "memory": False, "windows": False, "linux_only": True},
}

# Guest-side memory bounds for the qemu -strace metric (memory tests only).
# New GC: one 16 MiB region + 2 * (16 MiB / 64) = 512 KiB bitmaps + 2 MiB
# work stack (~18.5 MiB); the bump allocator without collection maps one
# 16 MiB region per 16 MiB of garbage (2-4 regions for these tests).
GUEST_REGION_LIMIT = 1
GUEST_ANON_RW_LIMIT_MB = 24

# Linux gating regressions: repo fixtures whose runtime paths must keep
# working with the GC allocator compiled in (compare stdout and .err text).
GATING_FIXTURES = ["systems_allocator_pool", "systems_raw_alloc"]
# Linux-only stdlib corpus program whose allocation pattern triggered the
# unaligned interior-pointer regression (was tests/x64_corpus_audit.py's only
# failure: tests/run/game_codecs.hydro).
CORPUS_FIXTURES = ["game_codecs"]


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
            for line in detail.rstrip().splitlines()[:16]:
                print(f"      {line}")

    def summary(self) -> int:
        print(f"\n{self.passed} passed, {self.failed} failed")
        if self.failures:
            print("failed checks:")
            for f in self.failures:
                print(f"  - {f}")
        return 1 if self.failed else 0


def read_peak_kb(pid: int) -> int:
    """Peak RSS of a live process from /proc/<pid>/status (VmHWM, else VmRSS)."""
    try:
        text = pathlib.Path(f"/proc/{pid}/status").read_text()
    except OSError:
        return 0
    hwm = rss = 0
    for line in text.splitlines():
        if line.startswith("VmHWM:"):
            hwm = int(line.split()[1])
        elif line.startswith("VmRSS:"):
            rss = int(line.split()[1])
    return max(hwm, rss)


def run_measured(argv: list[str], timeout: float = 300.0):
    """Run argv, sampling peak RSS; returns (rc, stdout, stderr, peak_kb, secs)."""
    start = time.monotonic()
    p = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    peak = 0
    timed_out = False
    while p.poll() is None:
        rss = read_peak_kb(p.pid)
        if rss > peak:
            peak = rss
        if time.monotonic() - start > timeout:
            timed_out = True
            p.kill()
            break
        time.sleep(0.005)
    try:
        out, err = p.communicate(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()
        out, err = p.communicate()
    rc = 124 if timed_out else p.returncode
    return rc, out.decode("utf-8", "replace"), err.decode("utf-8", "replace"), peak, time.monotonic() - start


def find_qemu(explicit: str | None) -> str | None:
    if explicit:
        return explicit if pathlib.Path(explicit).exists() else None
    env = os.environ.get("QEMU_X86_64")
    if env and pathlib.Path(env).exists():
        return env
    for cand in QEMU_FALLBACKS + ["qemu-x86_64-static", "qemu-x86_64"]:
        found = shutil.which(cand)
        if found:
            return found
    return None


def host_is_x86_64() -> bool:
    return platform.machine().lower() in ("x86_64", "amd64")


def build(hy: pathlib.Path, src: pathlib.Path, out: pathlib.Path, target: str, timeout: int = 300):
    try:
        p = subprocess.run(
            [str(hy), "build", str(src), "--target", target, "-o", str(out)],
            capture_output=True, text=True, timeout=timeout,
        )
    except subprocess.TimeoutExpired:
        return False, "build timed out"
    if p.returncode != 0:
        return False, (p.stdout + p.stderr)[-2000:]
    return True, ""


def parse_guest_mmaps(strace_text: str) -> tuple[int, int]:
    """Return (region_count, anon_rw_total_bytes) from qemu -strace stderr."""
    pat = re.compile(
        r"mmap\(NULL,\s*(\d+),\s*PROT_READ\|PROT_WRITE,\s*"
        r"MAP_PRIVATE\|MAP_ANONYMOUS,\s*-1,\s*0\)"
    )
    regions = 0
    total = 0
    for m in pat.finditer(strace_text):
        size = int(m.group(1))
        total += size
        if size >= 16 * 1024 * 1024:
            regions += 1
    return regions, total


def run_linux(res: Results, hy: pathlib.Path, tmp: pathlib.Path, qemu: str | None, repeat: int, only: re.Pattern | None):
    native = host_is_x86_64() and platform.system() == "Linux"
    if not native and not qemu:
        res.check("linux/qemu", False, "no x86-64 emulator found (set QEMU_X86_64) and host is not x86-64")
        return
    executor = (qemu if qemu else None) if not native else None
    print(f"linux: host={platform.machine()} executor={executor or 'direct execution'}")

    for name, spec in TESTS.items():
        if only and not only.search(name):
            continue
        src = GC_DIR / f"{name}.hydro"
        out_file = src.with_suffix(".out")
        if not src.exists() or not out_file.exists():
            res.check(f"gc/{name}", False, f"missing {src.name} or its .out")
            continue
        binpath = tmp / name
        ok, err = build(hy, src, binpath, TARGET_LINUX)
        if not ok:
            res.check(f"gc/{name}", False, "build failed:\n" + err)
            continue
        want = out_file.read_text()
        want_err_sub = None
        err_file = src.with_suffix(".err")
        if err_file.exists():
            want_err_sub = err_file.read_text().strip()
        worst_peak = 0
        bad: list[str] = []
        detail = ""
        for run in range(repeat):
            argv = [executor, binpath] if executor else [str(binpath)]
            if executor and spec.get("memory"):
                argv = [executor, "-strace", str(binpath)]
            rc, out, errout, peak, secs = run_measured(argv)
            worst_peak = max(worst_peak, peak)
            if rc != 0:
                bad.append(f"run {run + 1}: exit {rc}, stderr: {errout.strip()[:300]}")
            if out != want:
                bad.append(f"run {run + 1}: stdout {out!r} != expected {want!r}")
            if want_err_sub and want_err_sub not in errout:
                bad.append(f"run {run + 1}: stderr missing {want_err_sub!r}")
            if native and spec.get("memory") and spec["rss_mb"]:
                if peak > spec["rss_mb"] * 1024:
                    bad.append(f"run {run + 1}: peak RSS {peak / 1024:.1f} MiB > limit {spec['rss_mb']} MiB")
            if executor and spec.get("memory"):
                regions, total = parse_guest_mmaps(errout)
                region_limit = spec.get("region_limit", GUEST_REGION_LIMIT)
                anon_limit_mb = spec.get("anon_mb", GUEST_ANON_RW_LIMIT_MB)
                if regions > region_limit:
                    bad.append(f"run {run + 1}: {regions} guest >=16MiB regions (limit {region_limit})")
                if total > anon_limit_mb * 1024 * 1024:
                    bad.append(
                        f"run {run + 1}: guest anonymous RW mappings {total / 1048576:.1f} MiB "
                        f"> limit {anon_limit_mb} MiB"
                    )
            detail = f"peak_rss={worst_peak / 1024:.1f} MiB, {secs:.1f}s"
            if executor and spec.get("memory"):
                regions, total = parse_guest_mmaps(errout)
                detail += f", guest_regions={regions}, guest_anon_rw={total / 1048576:.1f} MiB"
            if bad:
                break
        res.check(f"gc/{name}", not bad, detail + ("\n" + "\n".join(bad) if bad else ""))

    # Gating regressions: custom allocator / raw_alloc with GC compiled in.
    for fname in GATING_FIXTURES:
        if only and not only.search(fname):
            continue
        src = ROOT / "tests" / "x64" / f"{fname}.hydro"
        out_file = src.with_suffix(".out")
        err_file = src.with_suffix(".err")
        if not src.exists():
            res.check(f"regression/{fname}", False, f"missing {src}")
            continue
        binpath = tmp / f"reg_{fname}"
        ok, err = build(hy, src, binpath, TARGET_LINUX)
        if not ok:
            res.check(f"regression/{fname}", False, "build failed:\n" + err)
            continue
        rc, out, errout, peak, secs = run_measured([executor, binpath] if executor else [str(binpath)])
        bad = []
        if rc != 0:
            bad.append(f"exit {rc}: {errout.strip()[:300]}")
        if out_file.exists() and out != out_file.read_text():
            bad.append("stdout differs from golden")
        if err_file.exists() and err_file.read_text().strip() not in errout:
            bad.append("stderr missing expected text")
        res.check(
            f"regression/{fname}",
            not bad,
            f"peak_rss={peak / 1024:.1f} MiB, {secs:.1f}s" + ("\n" + "\n".join(bad) if bad else ""),
        )

    # Stdlib corpus program (gfx codecs) exercising the same allocation
    # pattern that exposed the unaligned interior-pointer bug.
    for fname in CORPUS_FIXTURES:
        if only and not only.search(fname):
            continue
        src = ROOT / "tests" / "run" / f"{fname}.hydro"
        out_file = src.with_suffix(".out")
        if not src.exists():
            res.check(f"corpus/{fname}", False, f"missing {src}")
            continue
        binpath = tmp / f"corpus_{fname}"
        ok, err = build(hy, src, binpath, TARGET_LINUX)
        if not ok:
            res.check(f"corpus/{fname}", False, "build failed:\n" + err)
            continue
        rc, out, errout, peak, secs = run_measured([executor, binpath] if executor else [str(binpath)])
        bad = []
        if rc != 0:
            bad.append(f"exit {rc}: {errout.strip()[:300]}")
        if out_file.exists() and out != out_file.read_text():
            bad.append("stdout differs from golden")
        res.check(
            f"corpus/{fname}",
            not bad,
            f"peak_rss={peak / 1024:.1f} MiB, {secs:.1f}s" + ("\n" + "\n".join(bad) if bad else ""),
        )

    # The x64 GC sources must stay fmt-clean.
    if not os.environ.get("GC_X64_NO_FMT"):
        for src in sorted(GC_DIR.glob("x64_*.hydro")):
            if only and not only.search(src.stem):
                continue
            p = subprocess.run([str(hy), "fmt", "--check", str(src)], capture_output=True, text=True, timeout=120)
            res.check(f"fmt/{src.name}", p.returncode == 0, (p.stdout + p.stderr).strip()[-800:])


# ---------------------------------------------------------------------------
# Windows
# ---------------------------------------------------------------------------

WIN_RUN_PS1 = r"""$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$exe = Join-Path $dir 'prog.exe'
$peak = 0
$rc = 0
$out = ''
$err = ''
# A fast program can exit before the first sample; retry until a sample was
# taken (the fixtures are deterministic, so the last run's output is used).
for ($attempt = 1; $attempt -le 5; $attempt++) {
  $psi = New-Object System.Diagnostics.ProcessStartInfo
  $psi.FileName = $exe
  $psi.WorkingDirectory = $dir
  $psi.UseShellExecute = $false
  $psi.RedirectStandardOutput = $true
  $psi.RedirectStandardError = $true
  $psi.CreateNoWindow = $true
  $psi.StandardOutputEncoding = [System.Text.Encoding]::UTF8
  $psi.StandardErrorEncoding = [System.Text.Encoding]::UTF8
  $proc = New-Object System.Diagnostics.Process
  $proc.StartInfo = $psi
  $peak = 0
  [void]$proc.Start()
  $outTask = $proc.StandardOutput.ReadToEndAsync()
  $errTask = $proc.StandardError.ReadToEndAsync()
  while (-not $proc.HasExited) {
    try {
      $ws = $proc.WorkingSet64
      if ($ws -gt $peak) { $peak = $ws }
    } catch {}
    try {
      $pk = $proc.PeakWorkingSet64
      if ($pk -gt $peak) { $peak = $pk }
    } catch {}
    Start-Sleep -Milliseconds 1
  }
  $proc.WaitForExit()
  $rc = $proc.ExitCode
  try {
    $pkw = $proc.PeakWorkingSet64
    if ($pkw -gt $peak) { $peak = $pkw }
  } catch {}
  $out = $outTask.Result
  $err = $errTask.Result
  if ($peak -gt 0) { break }
}
Write-Output ("RC=" + $rc)
Write-Output ("PEAK_KB=" + [int]($peak / 1KB))
Write-Output ("OUT64=" + [Convert]::ToBase64String([System.Text.Encoding]::UTF8.GetBytes($out)))
Write-Output ("ERR64=" + [Convert]::ToBase64String([System.Text.Encoding]::UTF8.GetBytes($err)))
"""


def ssh_run(host: str, args: list[str], timeout: int = 300):
    # ssh/PowerShell output on a localized Windows host is not always UTF-8;
    # decode leniently (the parsed markers and base64 payloads are ASCII).
    r = subprocess.run(
        ["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=15", host] + args,
        capture_output=True, timeout=timeout,
    )
    return subprocess.CompletedProcess(
        r.args, r.returncode,
        r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace"),
    )


def win_ps_command(script: str) -> str:
    """Build a single remote command string for cmd.exe/sshd.

    The remote shell on Windows is cmd.exe, which would otherwise split on
    `|` inside the PowerShell command; wrapping the whole -Command payload in
    double quotes protects it.  Callers use single quotes inside `script`.
    """
    return 'powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command "' + script + '"'


def run_windows(res: Results, hy: pathlib.Path, tmp: pathlib.Path, host: str | None, remote_dir: str,
                only: re.Pattern | None, cleanup: bool):
    # Local PE build check for every Windows-capable fixture (even without a
    # host, so a Windows codegen regression fails the run).
    windows_tests = [
        n for n, s in TESTS.items()
        if s.get("windows") and not s.get("linux_only") and (not only or only.search(n))
    ]
    if not host:
        for name in windows_tests:
            src = GC_DIR / f"{name}.hydro"
            exe = tmp / f"{name}.exe"
            ok, err = build(hy, src, exe, TARGET_WIN)
            if not ok:
                res.check(f"win-build/{name}", False, "build failed:\n" + err)
                continue
            head = exe.read_bytes()[:2] if exe.exists() else b""
            res.check(f"win-build/{name}", head == b"MZ", f"PE head={head!r}")
        print("windows: no --host given; real-Windows execution skipped")
        return

    if not shutil.which("scp") or not shutil.which("ssh"):
        res.check("windows/ssh", False, "ssh/scp not available on PATH")
        return
    rdir = remote_dir.rstrip("/")
    ps1 = tmp / "run.ps1"
    ps1.write_text(WIN_RUN_PS1, encoding="ascii")
    print(f"windows: host={host} remote_dir={rdir}")
    try:
        for name in windows_tests:
            src = GC_DIR / f"{name}.hydro"
            out_file = src.with_suffix(".out")
            exe = tmp / "prog.exe"  # the PowerShell script runs "prog.exe"
            ok, err = build(hy, src, exe, TARGET_WIN)
            if not ok:
                res.check(f"win/{name}", False, "build failed:\n" + err)
                continue
            if not out_file.exists():
                res.check(f"win/{name}", False, "missing .out golden")
                continue
            # Create the remote directory and upload prog.exe + run.ps1.
            mk = ssh_run(host, [win_ps_command(
                f"New-Item -ItemType Directory -Force -Path '{rdir}' | Out-Null")])
            if mk.returncode != 0:
                res.check(f"win/{name}", False, f"remote mkdir failed: {(mk.stdout + mk.stderr).strip()[:300]}")
                continue
            cp = subprocess.run(
                ["scp", "-o", "BatchMode=yes", "-q", str(exe), str(ps1), f"{host}:{rdir}/"],
                capture_output=True, text=True, errors="replace", timeout=300,
            )
            if cp.returncode != 0:
                res.check(f"win/{name}", False, f"scp failed: {(cp.stdout + cp.stderr).strip()[:300]}")
                continue
            try:
                rr = ssh_run(host, [
                    f'powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass '
                    f'-File "{rdir}/run.ps1"'
                ], timeout=360)
            except subprocess.TimeoutExpired:
                res.check(f"win/{name}", False, "remote run timed out")
                continue
            txt = rr.stdout
            rc_m = re.search(r"^RC=(-?\d+)\s*$", txt, re.M)
            pk_m = re.search(r"^PEAK_KB=(\d+)\s*$", txt, re.M)
            out_m = re.search(r"^OUT64=([A-Za-z0-9+/=]*)\s*$", txt, re.M)
            err_m = re.search(r"^ERR64=([A-Za-z0-9+/=]*)\s*$", txt, re.M)
            if rr.returncode != 0 or not (rc_m and pk_m and out_m):
                res.check(f"win/{name}", False,
                          f"remote script failed rc={rr.returncode}: {(txt + rr.stderr).strip()[:500]}")
                continue
            rc = int(rc_m.group(1))
            peak_kb = int(pk_m.group(1))
            out = base64.b64decode(out_m.group(1)).decode("utf-8", "replace")
            errout = base64.b64decode(err_m.group(1)).decode("utf-8", "replace") if err_m else ""
            want = out_file.read_text()
            bad = []
            if rc != 0:
                bad.append(f"exit {rc}, stderr: {errout.strip()[:300]}")
            if out != want:
                bad.append(f"stdout {out!r} != expected {want!r}")
            spec = TESTS[name]
            if spec.get("memory") and peak_kb == 0:
                bad.append("working set was not sampled")
            if spec.get("memory") and peak_kb > spec["rss_mb"] * 1024:
                bad.append(f"peak working set {peak_kb / 1024:.1f} MiB > limit {spec['rss_mb']} MiB")
            res.check(f"win/{name}", not bad,
                      f"peak_ws={peak_kb / 1024:.1f} MiB (limit {spec.get('rss_mb')} MiB)"
                      + ("\n" + "\n".join(bad) if bad else ""))
    finally:
        if cleanup:
            ssh_run(host, [win_ps_command(
                f"Remove-Item -Recurse -Force -Path '{rdir}' -ErrorAction SilentlyContinue")],
                    timeout=60)


def resolve_compiler(explicit: str | None) -> pathlib.Path:
    raw = explicit or os.environ.get("HYDROGEN_BIN") or str(ROOT / "build" / "hydrogen")
    return pathlib.Path(raw).resolve()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--compiler", help="H compiler binary (default: $HYDROGEN_BIN or build/hydrogen)")
    ap.add_argument("--repeat", type=int, default=1, help="Linux runs per test (default 1)")
    ap.add_argument("--qemu", help="qemu-x86_64 binary (default: $QEMU_X86_64 or discovery)")
    ap.add_argument("--host", help="real Windows SSH host (enables x86_64-windows execution)")
    ap.add_argument("--remote-dir", default="F:/H/hydrogen-remote/gc-x64",
                    help="remote directory for Windows binaries (default F:/H/hydrogen-remote/gc-x64)")
    ap.add_argument("--only", default="", help="regex on test names")
    ap.add_argument("--no-linux", action="store_true", help="skip the x86_64-linux phase")
    ap.add_argument("--no-windows-build", action="store_true", help="skip local PE build checks")
    ap.add_argument("--keep", action="store_true", help="keep the remote Windows directory")
    args = ap.parse_args()

    hy = resolve_compiler(args.compiler)
    if not hy.exists():
        print(f"compiler not found: {hy}", file=sys.stderr)
        return 2
    if args.repeat < 1:
        print("--repeat must be >= 1", file=sys.stderr)
        return 2
    only = re.compile(args.only) if args.only else None
    qemu = find_qemu(args.qemu)
    print(f"compiler: {hy}")

    res = Results()
    with tempfile.TemporaryDirectory(prefix="h-gc-x64-") as td:
        tmp = pathlib.Path(td)
        if not args.no_linux:
            run_linux(res, hy, tmp, qemu, args.repeat, only)
        if not args.no_windows_build:
            run_windows(res, hy, tmp, args.host, args.remote_dir, only, cleanup=not args.keep)
    return res.summary()


if __name__ == "__main__":
    sys.exit(main())
