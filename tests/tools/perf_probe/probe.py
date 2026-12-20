#!/usr/bin/env python3
"""Perf probe harness for the Hydrogen native backend.

Analysis-only tool (docs/PERF_PLAN.md).  It builds the four benchmarks, the
C++ references and the probe variants/microbenchmarks into a scratch
directory (default /tmp/hydrogen_perf_probe), then reports median wall time
plus user-space instruction and CPU-cycle counts for each process via
`icount` (perf_event_open, no root / no `perf` binary required).

Usage:
    python3 tests/tools/perf_probe/probe.py            # all sections
    python3 tests/tools/perf_probe/probe.py --section bench
    python3 tests/tools/perf_probe/probe.py --no-build # reuse scratch dir
    python3 tests/tools/perf_probe/probe.py --runs 5

Notes:
  * It uses the existing build/hydrogen binary; it never runs `make`, so it
    is safe while other agents are editing src/.
  * It only writes to the scratch directory and one small binary there.
  * Instruction/cycle counts are whole-process (startup included).  For C++
    references startup adds ~1M instructions; H native startup is ~1-2K.
  * Wall times are noisy on a shared machine; instruction counts are stable.
"""
from __future__ import annotations

import argparse
import os
import pathlib
import re
import shutil
import statistics
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[2]
HYDROGEN = ROOT / "build" / "hydrogen"
BENCH = ROOT / "benchmarks"
WORK = pathlib.Path(os.environ.get("PERF_PROBE_DIR", "/tmp/hydrogen_perf_probe"))

H_BENCH = ["fib", "sieve", "sort", "loop_sum"]
H_VARIANTS = [
    "variants/sort_gen.hydro",
    "variants/sort_nosort.hydro",
    "variants/sort_pushonly.hydro",
    "variants/sieve_fill.hydro",
    "variants/sieve_nocount.hydro",
    "variants/loop_sum_real.hydro",
]
H_MICRO = [
    "micro/map_micro.hydro",
    "micro/clone_micro.hydro",
    "micro/alloc_micro.hydro",
    "micro/format_micro.hydro",
    "micro/concat_micro.hydro",
]
CPP_VARIANTS = [
    ("variants/sort_phases.cpp", [("gen", "0"), ("gen+sort", "1"), ("full", "2")]),
    ("variants/sieve_layout.cpp", [("u8", "0"), ("i64", "1"), ("bit", "2")]),
    ("variants/loop_sum_real.cpp", [("real-loop", "")]),
]
CPP_COUNTS = ["variants/sort_counts.cpp"]


def run(cmd, timeout=180, check=True, stdin_data=None):
    p = subprocess.run(cmd, cwd=str(ROOT), capture_output=True, text=True,
                       timeout=timeout, input=stdin_data)
    if check and p.returncode != 0:
        raise RuntimeError(
            f"command failed ({p.returncode}): {' '.join(map(str, cmd))}\n"
            f"{p.stdout[-2000:]}\n{p.stderr[-2000:]}")
    return p


def build_icount():
    src = HERE / "icount.c"
    out = WORK / "icount"
    cc = os.environ.get("CC", "gcc")
    run([cc, "-O2", str(src), "-o", str(out)])
    return out


def build_h(src: pathlib.Path, out: pathlib.Path):
    run([str(HYDROGEN), "build", str(src), "--backend=native", "--release",
         "-o", str(out)])


def build_cpp(src: pathlib.Path, out: pathlib.Path):
    run(["g++", "-O3", "-DNDEBUG", "-std=gnu++20", "-fwrapv", str(src),
         "-o", str(out)])


def time_prog(binary, args=(), runs=3, timeout=180):
    times = []
    out = ""
    for _ in range(runs):
        t0 = time.perf_counter()
        p = run([str(binary), *args], timeout=timeout)
        times.append((time.perf_counter() - t0) * 1000.0)
        out = p.stdout.strip()
    return statistics.median(times), out


_ICOUNT_RE = re.compile(r"instr=(\d+)\s+cycles=(\d+)")


def count_prog(icount, binary, args=(), timeout=180):
    p = run([str(icount), str(binary), *args], timeout=timeout, check=False)
    m = _ICOUNT_RE.search(p.stderr)
    if not m:
        raise RuntimeError(f"icount failed for {binary}: {p.stderr[-500:]}")
    return int(m.group(1)), int(m.group(2)), p.stdout.strip(), p.returncode


def fmt_row(name, lang, ms, instr, cycles, out):
    ipc = (instr / cycles) if cycles else 0.0
    print(f"| {name} | {lang} | {ms:.2f} | {instr:,} | {cycles:,} | {ipc:.2f} | {out} |")


def section_bench(icount, runs):
    print("\n## Benchmarks (native vs C++ -O3)")
    print("\n| benchmark | lang | median ms | instructions | cycles | IPC | output |")
    print("|---|---|---:|---:|---:|---:|---|")
    for name in H_BENCH:
        src = BENCH / f"{name}.hydro"
        out = WORK / f"bench_{name}_native"
        build_h(src, out)
        ms, o = time_prog(out, runs=runs)
        instr, cyc, o2, _ = count_prog(icount, out)
        fmt_row(name, "native", ms, instr, cyc, o2)

        cpp_src = BENCH / f"{name}.cpp"
        cpp_out = WORK / f"bench_{name}_cpp"
        build_cpp(cpp_src, cpp_out)
        ms, o = time_prog(cpp_out, runs=runs)
        instr, cyc, o2, _ = count_prog(icount, cpp_out)
        fmt_row(name, "C++ -O3", ms, instr, cyc, o2)


def section_variants(icount, runs):
    print("\n## Native phase variants (H native)")
    print("\n| variant | median ms | instructions | cycles | IPC | output |")
    print("|---|---:|---:|---:|---:|---|")
    for rel in H_VARIANTS:
        src = HERE / rel
        out = WORK / ("var_" + src.stem)
        build_h(src, out)
        ms, _ = time_prog(out, runs=runs)
        instr, cyc, o2, _ = count_prog(icount, out)
        fmt_row(src.stem, "native", ms, instr, cyc, o2)

    print("\n## C++ reference variants")
    print("\n| variant | median ms | instructions | cycles | IPC | output |")
    print("|---|---:|---:|---:|---:|---|")
    for rel, modes in CPP_VARIANTS:
        src = HERE / rel
        out = WORK / ("cppvar_" + src.stem)
        build_cpp(src, out)
        for label, arg in modes:
            args = (arg,) if arg != "" else ()
            ms, _ = time_prog(out, args=args, runs=runs)
            instr, cyc, o2, _ = count_prog(icount, out, args=args)
            fmt_row(f"{src.stem}:{label}", "C++ -O3", ms, instr, cyc, o2)

    print("\n## Operation counts (heap sort / algorithm model)")
    print("\n```")
    for rel in CPP_COUNTS:
        src = HERE / rel
        out = WORK / ("cppcount_" + src.stem)
        build_cpp(src, out)
        p = run([str(out)])
        print(p.stdout.strip())
    print("```")


def section_micro(icount, runs):
    print("\n## Runtime microbenchmarks (H native)")
    print("\n| microbenchmark | median ms | instructions | cycles | IPC | output |")
    print("|---|---:|---:|---:|---:|---|")
    for rel in H_MICRO:
        src = HERE / rel
        out = WORK / ("micro_" + src.stem)
        build_h(src, out)
        ms, _ = time_prog(out, runs=runs)
        instr, cyc, o2, _ = count_prog(icount, out)
        fmt_row(src.stem, "native", ms, instr, cyc, o2)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--section", choices=["all", "bench", "variants", "micro"],
                    default="all")
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--no-build", action="store_true",
                    help="reuse binaries/icount already in the scratch dir")
    args = ap.parse_args()

    if not HYDROGEN.exists():
        sys.exit(f"missing compiler: {HYDROGEN} (run make first)")
    WORK.mkdir(parents=True, exist_ok=True)
    icount = WORK / "icount"
    if not args.no_build or not icount.exists():
        icount = build_icount()
    print(f"# Hydrogen perf probe\n\ncompiler: {HYDROGEN}\nscratch: {WORK}")
    if args.section in ("all", "bench"):
        section_bench(icount, args.runs)
    if args.section in ("all", "variants"):
        section_variants(icount, args.runs)
    if args.section in ("all", "micro"):
        section_micro(icount, args.runs)


if __name__ == "__main__":
    main()
