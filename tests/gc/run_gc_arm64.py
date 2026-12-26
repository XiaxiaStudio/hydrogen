#!/usr/bin/env python3
"""ARM64 Linux conservative-GC tests for the Hydrogen native runtime.

Runs the programs in tests/gc/arm64_gc_*.hydro with the H compiler, checks
their exact output and asserts a bounded peak resident set size (RSS) measured
from /proc/<pid>/status (VmHWM/VmRSS) while the generated binary runs. The RSS
bounds prove that garbage is actually collected: e.g. arm64_gc_garbage would
grow to ~124 MB without collection and stays under 48 MB with it.

Also checks the runtime's GC compatibility gates:
  * tests/run/systems_allocator_pool.hydro  (custom #[global_allocator]; GC is
    disabled in such programs because tag=1 blocks are not in any region),
  * tests/run/systems_raw_alloc.hydro       (raw_alloc permanently disables GC),
  * `hydrogen fmt --check tests/gc/arm64_gc_*.hydro` (the ARM64 test sources
    are formatted).

Usage:
    python3 tests/gc/run_gc_arm64.py [--compiler PATH] [--repeat N] [--no-fmt]

The compiler defaults to $HYDROGEN_BIN, else <repo>/build/hydrogen. Requires
an aarch64 Linux host (the produced ELF is AArch64). Uses only the Python
standard library.
"""
from __future__ import annotations

import argparse
import os
import pathlib
import platform
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
GC_DIR = pathlib.Path(__file__).resolve().parent

# name -> (expected stdout, peak RSS limit in MiB)
# Limits sit well above the GC run's peak and well below the bump allocator
# baseline measured on the same sources (see docs/GC_DESIGN.md).
TESTS: dict[str, tuple[str, int]] = {
    "arm64_gc_garbage": ("checksum=500008388890\n", 48),
    "arm64_gc_live": ("4012000 8890 319999600000 4000\n", 32),
    "arm64_gc_deep": ("sum=1124250 churn=80000200000\n", 64),
    "arm64_gc_wide": ("sum=44999850000 acc=2000001000000\n", 96),
    "arm64_gc_collections": ("200607780 helloworld 42 2\n", 32),
    "arm64_gc_reuse": (
        "bad=0 trues=20000 present=2 sum=16 acc=80000200000 acc2=45000150000\n",
        24,
    ),
    "arm64_gc_interior": ("10 30 6 320000400000\n", 24),
    "arm64_gc_threads": ("results=198805395560\n", 64),
    "arm64_gc_mixed": ("5375028 3780 32\n", 24),
    # Unaligned interior pointers (chunk+17 / chunk+25): forms 1/2 must not
    # accept unaligned words; form 3 keeps the blocks alive. Before the align
    # guard this crashed with SIGBUS in the garbage scan.
    "arm64_gc_unaligned": ("form1=0 33 form2=0 39\n", 32),
    # Dynamic ELF + FFI: needs a libc header for the extern declaration.
    "arm64_gc_ffi": ("14 hello hydrogen 500000500000\n", 24),
}

# Extra compiler flags per test (mirrors the tests/run/*.flags mechanism).
TEST_FLAGS: dict[str, list[str]] = {
    "arm64_gc_ffi": ["--include", "string.h"],
}

# Existing repo tests exercised through the normal `run` command. They cover
# the two runtime configurations in which collection must stay disabled.
RUN_TESTS = [
    ("systems_allocator_pool", "custom #[global_allocator] disables GC"),
    ("systems_raw_alloc", "raw_alloc permanently disables GC"),
]


class Results:
    def __init__(self) -> None:
        self.passed = 0
        self.failed = 0
        self.failures: list[str] = []

    def check(self, name: str, ok: bool, detail: str = "") -> None:
        if ok:
            self.passed += 1
            print(f"PASS  {name}")
            if detail:
                print(f"      {detail}")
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


def run_measured(argv: list[str], timeout: float = 240.0):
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
        time.sleep(0.002)
    try:
        out, err = p.communicate(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()
        out, err = p.communicate()
    # One last sample in case the process is still a zombie with live status
    # (usually 0 after exit; VmHWM observed while running is what matters).
    rss = read_peak_kb(p.pid)
    if rss > peak:
        peak = rss
    secs = time.monotonic() - start
    rc = p.returncode
    if timed_out:
        rc = 124
    return rc, out.decode("utf-8", "replace"), err.decode("utf-8", "replace"), peak, secs


def build_test(
    hy: str, src: pathlib.Path, out: pathlib.Path, extra: list[str] | None = None
) -> tuple[bool, str]:
    try:
        p = subprocess.run(
            [hy, "build", str(src), "-o", str(out), "--target", "aarch64-linux"]
            + (extra or []),
            capture_output=True,
            text=True,
            timeout=300,
        )
    except subprocess.TimeoutExpired:
        return False, "build timed out"
    if p.returncode != 0:
        return False, (p.stdout + p.stderr)[-2000:]
    return True, ""


def resolve_compiler(explicit: str | None) -> pathlib.Path:
    raw = explicit or os.environ.get("HYDROGEN_BIN") or str(ROOT / "build" / "hydrogen")
    return pathlib.Path(raw).resolve()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--compiler", help="H compiler binary (default: $HYDROGEN_BIN or build/hydrogen)")
    ap.add_argument("--repeat", type=int, default=2, help="runs per test (default 2)")
    ap.add_argument("--no-fmt", action="store_true", help="skip hydrogen fmt --check tests/gc")
    args = ap.parse_args()

    hy = resolve_compiler(args.compiler)
    if not hy.exists():
        print(f"compiler not found: {hy}", file=sys.stderr)
        return 2

    machine = platform.machine().lower()
    if machine not in ("aarch64", "arm64") or platform.system() != "Linux":
        print(f"skip: arm64 Linux host required (this host: {platform.system()} {machine})")
        return 0

    print(f"compiler: {hy}")
    print(f"host: {platform.system()} {machine}, repeat={max(1, args.repeat)}")

    res = Results()
    if args.repeat < 1:
        print("--repeat must be >= 1", file=sys.stderr)
        return 2

    with tempfile.TemporaryDirectory(prefix="h-gc-arm64-") as td:
        tdir = pathlib.Path(td)
        for name, (expected, limit_mb) in TESTS.items():
            src = GC_DIR / f"{name}.hydro"
            if not src.exists():
                res.check(f"gc/{name}", False, f"missing {src}")
                continue
            binary = tdir / name
            ok, err = build_test(str(hy), src, binary, TEST_FLAGS.get(name))
            if not ok:
                res.check(f"gc/{name}", False, f"build failed:\n{err}")
                continue
            worst_peak = 0
            failures: list[str] = []
            times: list[float] = []
            for run in range(args.repeat):
                rc, out, errout, peak, secs = run_measured([str(binary)])
                worst_peak = max(worst_peak, peak)
                times.append(secs)
                if rc != 0:
                    failures.append(f"run {run + 1}: exit {rc}, stderr: {errout.strip()[:300]}")
                if out != expected:
                    failures.append(
                        f"run {run + 1}: expected {expected!r}, got {out!r}"
                    )
                if peak > limit_mb * 1024:
                    failures.append(
                        f"run {run + 1}: peak RSS {peak / 1024.0:.1f} MiB > limit {limit_mb} MiB"
                    )
            detail = (
                f"peak={worst_peak / 1024.0:.1f} MiB (limit {limit_mb} MiB), "
                f"best={min(times):.2f}s"
            )
            if failures:
                detail += "\n" + "\n".join(failures)
            res.check(f"gc/{name}", not failures, detail)

        # Runtime gating: custom allocator and raw_alloc must still work with
        # GC disabled, byte-for-byte matching the repo's golden outputs.
        for name, why in RUN_TESTS:
            src = ROOT / "tests" / "run" / f"{name}.hydro"
            out_file = src.with_suffix(".out")
            err_file = src.with_suffix(".err")
            if not src.exists():
                res.check(f"run/{name}", False, f"missing {src}")
                continue
            try:
                p = subprocess.run(
                    [str(hy), "run", str(src), "--target", "aarch64-linux"],
                    capture_output=True,
                    timeout=240,
                )
            except subprocess.TimeoutExpired:
                res.check(f"run/{name}", False, "timeout")
                continue
            failures = []
            if p.returncode != 0:
                failures.append(f"exit {p.returncode}: {p.stderr.decode('utf-8', 'replace')[-400:]}")
            if out_file.exists():
                want = out_file.read_bytes()
                if p.stdout != want:
                    failures.append(f"stdout differs from {out_file.name}")
            if err_file.exists():
                want = err_file.read_bytes()
                if p.stderr != want:
                    failures.append(f"stderr differs from {err_file.name}")
            res.check(f"run/{name}", not failures, why + ("\n" + "\n".join(failures) if failures else ""))

    # The test sources must be fmt-clean so the repo-wide fmt check stays green.
    if not args.no_fmt:
        arm64_sources = [str(GC_DIR / f"{name}.hydro") for name in TESTS]
        p = subprocess.run(
            [str(hy), "fmt", "--check", *arm64_sources],
            capture_output=True,
            text=True,
            timeout=120,
        )
        res.check(
            "fmt/tests_gc",
            p.returncode == 0,
            (p.stdout + p.stderr).strip()[-1500:],
        )

    return res.summary()


if __name__ == "__main__":
    sys.exit(main())
