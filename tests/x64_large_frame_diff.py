#!/usr/bin/env python3
"""Differential stress for large-frame ARM64 vs x86-64 code generation.

Generates deterministic programs with many locals so that variables live in
stack slots beyond the 256-byte LDUR/offset fast range, then exercises integer
arithmetic/bitwise/comparisons, compound assignments, Float arithmetic and
comparisons, String concat/comparison, and short-circuit conditions.  Each
program is built for both native targets, run (x64 under qemu on ARM64 hosts),
and outputs/exit/stderr must match byte-for-byte.

Regression history: this catches the ldLocal long-offset X16 clobber fixed in
e71f04a (large-frame `a * b`/comparisons produced stack-address garbage).
"""
from __future__ import annotations

import os
import pathlib
import random
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
HYDROGEN = pathlib.Path(os.environ.get("HYDROGEN_BIN", str(ROOT / "build" / "hydrogen")))


def find_qemu() -> list[str]:
    import platform
    if platform.machine().lower() in ("x86_64", "amd64", "x64"):
        return []
    cands = []
    if os.environ.get("QEMU_X86_64"):
        cands.append(os.environ["QEMU_X86_64"])
    cands += [
        "/tmp/x64tools/qstatic/usr/bin/qemu-x86_64-static",
        "/tmp/x64tools/qemu/usr/bin/qemu-x86_64-static",
    ]
    for name in ("qemu-x86_64-static", "qemu-x86_64"):
        found = shutil.which(name)
        if found:
            cands.append(found)
    for c in cands:
        if c and os.path.isfile(c) and os.access(c, os.X_OK):
            return [c]
    return []


def program(rng: random.Random) -> str:
    L = ["fn main() {"]
    for i in range(10):
        L.append(f"    var p{i} = {rng.randint(-5, 5)}")
    for i in range(22):
        L.append(f"    var q{i} = {i * 3 + rng.randint(0, 2)}")
    a, b, c = rng.randint(1, 20), rng.randint(1, 12), rng.randint(1, 9)
    L += [
        f"    var a = {a}", f"    var b = {b}", f"    var c = {c}",
        f"    var x = {a}.5", f"    var y = {b}.25",
        '    var s1 = "alpha"', '    var s2 = "beta"',
    ]
    for j in range(10):
        op = rng.choice(["+", "-", "*", "&", "|", "^"])
        v1, v2 = rng.choice(["a", "b", "c"]), rng.choice(["a", "b", "c"])
        L.append(f'    println("e{j}={{}}", {v1} {op} {v2})')
    for j in range(6):
        op = rng.choice(["<", "<=", ">", ">=", "==", "!="])
        v1, v2 = rng.choice(["a", "b", "c"]), rng.choice(["a", "b", "c"])
        L.append(f'    println("c{j}={{}}", {v1} {op} {v2})')
    L += [
        "    a += b * c",
        "    b -= a % c",
        '    println("mut={} {} {}", a, b, a * b + c)',
        '    println("f={} {} {} {}", x + y == y + x, x * y > 0.0, x < y, x / y == 0.0)',
        '    println("s={} {} {}", s1 + s2, s1 < s2, s1 == "alpha")',
        '    if (a > b) && (b != 0) { println("branch=ok {}", a - b) } else { println("branch=else") }',
        "}",
    ]
    return "\n".join(L) + "\n"


def main() -> int:
    cases = int(os.environ.get("LARGE_FRAME_CASES", "20"))
    seed = int(os.environ.get("LARGE_FRAME_SEED", "20261225"))
    if not HYDROGEN.exists():
        print("compiler not found; run `make` first", file=sys.stderr)
        return 2
    qemu = find_qemu()
    # On a non-x86-64 host without qemu the differential target cannot run.
    if not qemu and os.uname().machine.lower() not in ("x86_64", "amd64", "x64"):
        print("x64 runner (qemu-x86_64-static) not found; skipping", file=sys.stderr)
        return 0
    rng = random.Random(seed)
    env = {**os.environ, "HYDROGEN_TEST_ENV": "yes"}
    failures = 0
    with tempfile.TemporaryDirectory(prefix="h_largeframe_") as td:
        work = pathlib.Path(td)
        for i in range(cases):
            f = work / f"case_{i}.hydro"
            f.write_text(program(rng))
            arm, x64 = work / f"arm_{i}", work / f"x64_{i}"
            ba = subprocess.run([str(HYDROGEN), "build", str(f), "--backend=native", "-o", str(arm)],
                                cwd=str(ROOT), capture_output=True, text=True, timeout=20, env=env)
            bx = subprocess.run([str(HYDROGEN), "build", str(f), "--target=x86_64-linux", "-o", str(x64)],
                                cwd=str(ROOT), capture_output=True, text=True, timeout=20, env=env)
            if ba.returncode != 0 or bx.returncode != 0:
                failures += 1
                print(f"FAIL case {i}: build arm={ba.returncode} x64={bx.returncode}\n{ba.stderr[-300:]}\n{bx.stderr[-300:]}")
                continue
            ra = subprocess.run([str(arm)], capture_output=True, timeout=10, env=env)
            rx = subprocess.run(qemu + [str(x64)], capture_output=True, timeout=10, env=env)
            if ra.returncode != rx.returncode or ra.stdout != rx.stdout or ra.stderr != rx.stderr:
                failures += 1
                print(f"FAIL case {i}: mismatch rc arm={ra.returncode} x64={rx.returncode}")
                print(f"  arm stdout: {ra.stdout[:160]!r}")
                print(f"  x64 stdout: {rx.stdout[:160]!r}")
                if ra.stderr != rx.stderr:
                    print(f"  arm stderr: {ra.stderr[:120]!r} x64 stderr: {rx.stderr[:120]!r}")
            if failures >= 5:
                break
    print(f"large-frame diff: cases={cases} seed={seed} failures={failures}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
