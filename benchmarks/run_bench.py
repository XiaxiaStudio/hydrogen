#!/usr/bin/env python3
"""Hydrogen benchmark harness (native-only compiler).

Builds each H benchmark with `hydrogen build --release` (the native AArch64
backend — the only backend; no C++/assembler/linker/libc involved), builds the
hand-written C++ reference with g++ -O3 for comparison, and runs Python,
Node.js, Go, and Java versions when their toolchains are available. Every
measured run is a fresh process, so interpreter/JIT/startup costs are included.
"""
from __future__ import annotations

import json
import os
import pathlib
import platform
import shutil
import statistics
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
HYDROGEN = ROOT / "build" / "hydrogen"
BENCH_DIR = ROOT / "benchmarks"
OUT_DIR = ROOT / ".hydrogen" / "bench"
RUNS = int(os.environ.get("BENCH_RUNS", "3"))
BENCHMARKS = ["fib", "loop_sum", "sieve", "sort"]

JAVA_SOURCES = {
    "fib": "Fib.java",
    "loop_sum": "LoopSum.java",
    "sieve": "Sieve.java",
    "sort": "SortBench.java",
}
JAVA_CLASSES = {
    "fib": "Fib",
    "loop_sum": "LoopSum",
    "sieve": "Sieve",
    "sort": "SortBench",
}

TOOLCHAINS = pathlib.Path.home() / "toolchains"


def find_go() -> str | None:
    if os.environ.get("GO"):
        return os.environ["GO"]
    if shutil.which("go"):
        return shutil.which("go")
    cand = TOOLCHAINS / "go" / "bin" / "go"
    return str(cand) if cand.exists() else None


def find_java() -> tuple[str | None, str | None]:
    if os.environ.get("JAVA") and os.environ.get("JAVAC"):
        return os.environ["JAVA"], os.environ["JAVAC"]
    java = shutil.which("java")
    javac = shutil.which("javac")
    if java and javac:
        return java, javac
    for jdk in sorted(TOOLCHAINS.glob("jdk-*")):
        j = jdk / "bin" / "java"
        jc = jdk / "bin" / "javac"
        if j.exists() and jc.exists():
            return str(j), str(jc)
    return None, None


GO = find_go()
JAVA, JAVAC = find_java()


def run(args, timeout=240):
    return subprocess.run(args, cwd=str(ROOT), capture_output=True, text=True, timeout=timeout)


def version_line(cmd):
    try:
        p = run(cmd, timeout=10)
        return (p.stdout or p.stderr).splitlines()[0].strip()
    except Exception:
        return "not available"


def build_h(name):
    """Build with the native backend (default and only backend)."""
    binary = OUT_DIR / f"{name}_h"
    start = time.perf_counter()
    p = run([str(HYDROGEN), "build", str(BENCH_DIR / f"{name}.hydro"), "--release", "-o", str(binary)])
    elapsed = time.perf_counter() - start
    if p.returncode != 0:
        raise RuntimeError(f"H build failed for {name}:\n{p.stdout}\n{p.stderr}")
    return binary, elapsed, binary.stat().st_size


def build_cpp(name):
    """Build the hand-written C++ reference (comparison baseline only)."""
    binary = OUT_DIR / f"{name}_cpp"
    cmd = ["g++", "-O3", "-DNDEBUG", "-std=gnu++20", "-fwrapv", str(BENCH_DIR / f"{name}.cpp"),
           "-o", str(binary)]
    p = run(cmd)
    if p.returncode != 0:
        raise RuntimeError(f"C++ build failed for {name}:\n{p.stdout}\n{p.stderr}")
    return binary


def build_go(name):
    if not GO:
        return None
    binary = OUT_DIR / f"{name}_go"
    p = run([GO, "build", "-o", str(binary), str(BENCH_DIR / f"{name}.go")])
    if p.returncode != 0:
        raise RuntimeError(f"Go build failed for {name}:\n{p.stdout}\n{p.stderr}")
    return [str(binary)]


def build_java(name):
    if not (JAVA and JAVAC):
        return None
    classdir = OUT_DIR / "java_classes"
    classdir.mkdir(parents=True, exist_ok=True)
    p = run([JAVAC, "-d", str(classdir), str(BENCH_DIR / JAVA_SOURCES[name])])
    if p.returncode != 0:
        raise RuntimeError(f"Java build failed for {name}:\n{p.stdout}\n{p.stderr}")
    return [JAVA, "-cp", str(classdir), JAVA_CLASSES[name]]


def measure(cmd, timeout=240):
    times = []
    outputs = []
    # One warm-up run (also verifies the program works), then measured runs.
    for i in range(RUNS + 1):
        start = time.perf_counter()
        p = run(cmd, timeout=timeout)
        elapsed = time.perf_counter() - start
        if p.returncode != 0:
            raise RuntimeError(
                f"command failed ({p.returncode}): {' '.join(map(str, cmd))}\n{p.stderr}")
        if i == 0:
            continue
        times.append(elapsed * 1000.0)
        outputs.append(p.stdout.strip())
    if len(set(outputs)) != 1:
        raise RuntimeError(f"nondeterministic output: {outputs}")
    return statistics.median(times), outputs[0]


def main() -> int:
    if not HYDROGEN.exists():
        print(f"compiler not found: {HYDROGEN} (run `make` first)", file=sys.stderr)
        return 2
    OUT_DIR.mkdir(parents=True, exist_ok=True)

    languages = ["H", "C++", "Go", "Java", "Python", "Node.js"]
    if not GO:
        languages.remove("Go")
    if not (JAVA and JAVAC):
        languages.remove("Java")
    if not shutil.which("node"):
        languages.remove("Node.js")

    results = {}
    h_compile_ms = {}
    h_sizes_bytes = {}
    for name in BENCHMARKS:
        print(f"building {name} ...", flush=True)
        h_bin, compile_s, h_size = build_h(name)
        h_compile_ms[name] = compile_s * 1000.0
        h_sizes_bytes[name] = h_size
        cpp_bin = build_cpp(name)

        ref_ms, ref_out = measure([str(cpp_bin)])
        row = {"output": ref_out, "timings_ms": {"C++": ref_ms}}
        h_ms, h_out = measure([str(h_bin)])
        if h_out != ref_out:
            raise RuntimeError(f"{name}: H output {h_out!r} != C++ output {ref_out!r}")
        row["timings_ms"]["H"] = h_ms

        runners = {}
        if GO:
            runners["Go"] = build_go(name)
        if JAVA and JAVAC:
            runners["Java"] = build_java(name)
        runners["Python"] = [sys.executable, str(BENCH_DIR / f"{name}.py")]
        if "Node.js" in languages:
            runners["Node.js"] = ["node", str(BENCH_DIR / f"{name}.js")]

        for lang in ["Python", "Node.js", "Go", "Java"]:
            if lang not in languages:
                continue
            ms, out = measure(runners[lang])
            if out != ref_out:
                raise RuntimeError(f"{name}: {lang} output {out!r} != C++ output {ref_out!r}")
            row["timings_ms"][lang] = ms

        row["speedup_vs"] = {lang: row["timings_ms"][lang] / h_ms
                             for lang in languages if lang != "H"}
        results[name] = row

    versions = {
        "hydrogen": version_line([str(HYDROGEN), "version"]),
        "g++": version_line(["g++", "--version"]),
        "python": platform.python_version(),
        "node": version_line(["node", "--version"]) if shutil.which("node") else "not available",
        "go": version_line([GO, "version"]) if GO else "not available",
        "java": version_line([JAVA, "-version"]) if JAVA else "not available",
        "platform": platform.platform(),
        "runs": RUNS,
        "backend": "native (only backend)",
    }

    # Console tables
    print()
    print(f"Hydrogen benchmarks — median wall-clock ms over {RUNS} runs (fresh process each run)")
    cols = ["benchmark"] + [f"{l} ms" for l in languages] + [f"{l}/H" for l in languages if l != "H"]
    widths = [10] + [11] * (len(languages)) + [8] * (len(languages) - 1)
    header = " ".join(f"{c:>{w}}" for c, w in zip(cols, widths))
    print(header)
    print("-" * len(header))
    for name in BENCHMARKS:
        row = results[name]
        t = row["timings_ms"]
        s = row["speedup_vs"]
        parts = [f"{name:<10}"]
        for lang in languages:
            parts.append(f"{t[lang]:>{11}.2f}")
        for lang in languages:
            if lang == "H":
                continue
            parts.append(f"{s[lang]:>7.2f}x")
        print(" ".join(parts))
    print()
    print("Hydrogen native backend compile time and binary size:")
    print(f"  {'benchmark':<10} {'compile ms':>11} {'ELF KB':>8}")
    for name in BENCHMARKS:
        print(f"  {name:<10} {h_compile_ms[name]:>11.1f} {h_sizes_bytes[name] / 1024.0:>8.1f}")
    print()
    print("Speedup > 1.0 means Hydrogen is faster. Outputs were verified identical across languages.")
    print(f"Versions: {versions['hydrogen']}; {versions['g++']}; Go {versions['go']}; "
          f"Java {versions['java']}; Python {versions['python']}; Node {versions['node']}")

    payload = {
        "versions": versions,
        "backend": "native",
        "compile_ms": h_compile_ms,
        "sizes_bytes": h_sizes_bytes,
        "benchmarks": results,
    }
    (BENCH_DIR / "latest_results.json").write_text(json.dumps(payload, indent=2) + "\n")

    # Markdown
    md_cols = ["benchmark"] + [f"{l} (ms)" for l in languages]
    md_align = ["---"] + ["---:"] * len(languages)
    lines = [
        "# Hydrogen benchmark results",
        "",
        f"Median wall-clock time in milliseconds over {RUNS} fresh-process runs; "
        "outputs verified identical across languages. Ratio columns X/H are X-time/H-time; > 1 means Hydrogen is faster.",
        "",
        f"Hydrogen version/backend: `{versions['hydrogen']}` ({versions['backend']}).",
        "",
        "| " + " | ".join(md_cols) + " |",
        "|" + "|".join(md_align) + "|",
    ]
    for name in BENCHMARKS:
        row = results[name]
        t = row["timings_ms"]
        cells = [name] + [f"{t[l]:.2f}" for l in languages]
        lines.append("| " + " | ".join(cells) + " |")
    lines += ["", "## Speed ratios (X/H; > 1 means Hydrogen is faster)", ""]
    ratio_cols = ["benchmark"] + [f"{l}/H" for l in languages if l != "H"]
    lines.append("| " + " | ".join(ratio_cols) + " |")
    lines.append("|" + "|".join(["---"] + ["---:"] * (len(languages) - 1)) + "|")
    for name in BENCHMARKS:
        s = results[name]["speedup_vs"]
        cells = [name] + [f"{s[l]:.2f}x" for l in languages if l != "H"]
        lines.append("| " + " | ".join(cells) + " |")
    lines += [
        "",
        "## Hydrogen native backend build cost",
        "",
        "The compiler emits AArch64 machine code, ELF64 headers and its own syscall-only runtime",
        "directly: no C/C++ compiler, assembler, linker, libc or libm is involved for these programs.",
        "",
        "| benchmark | compile (ms) | ELF (KB) |",
        "|---|---:|---:|",
    ]
    for name in BENCHMARKS:
        lines.append(f"| {name} | {h_compile_ms[name]:.1f} | {h_sizes_bytes[name] / 1024.0:.1f} |")
    lines += [
        "",
        "## Environment",
        "",
        f"- {versions['hydrogen']}",
        f"- {versions['g++']}",
        f"- Go {versions['go']}",
        f"- Java {versions['java']}",
        f"- Python {versions['python']}",
        f"- Node.js {versions['node']}",
        f"- {versions['platform']}",
        "",
        "Notes:",
        "- Hydrogen has a single self-contained native backend (ARM64); the C++ column is a",
        "  hand-written reference program compiled with `-O3` for comparison only, not generated by H.",
        "- Go and Java were measured with the toolchains listed above. Short benchmarks include",
        "  process/JVM startup; `loop_sum` is reduced to a closed form by both H and the C++ reference",
        "  (H's closed form handles 64-bit wrap), while interpreted/JIT runtimes execute the real loop.",
        "- 0.5.0-dev native optimization: bit-packed Array<Bool> (1 bit/element), specialised",
        "  Bool-array constant stores, word-level runtime copies, LSD radix sort for Int arrays,",
        "  scalar/Array/Map local register promotion (including locals inside expression-embedded",
        "  blocks), loop inversion, closed-form counting loops, recursive base-case shrink-wrap,",
        "  branch/condition fusion, and >8-parameter stack-slot argument passing.",
        "- Remaining known gaps: hand-written C++ is still faster on fib (recursion) and slightly on",
        "  sieve; no general bounds-check elimination or SSA/inlining framework yet; Map hashing",
        "  and string builders pending; see docs/PERF_PLAN.md, docs/STABILITY.md and docs/ROADMAP.md.",
        "",
    ]
    (BENCH_DIR / "RESULTS.md").write_text("\n".join(lines))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
