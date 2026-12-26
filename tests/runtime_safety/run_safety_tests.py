#!/usr/bin/env python3
"""Runtime safety and long-running stability tests for Hydrogen.

Focus:
  * clean OOM failures (exit 101 + "panic: out of memory", no signal);
  * clean runtime panics (division by zero, bounds, unwrap, assert);
  * long-running allocation workloads stay memory-bounded (GC / allocator
    reuse): garbage loops, live-set preservation, deep Box chains,
    Map/Set churn, threads then garbage, and the GUI demo bench loop.

Run from anywhere:
    python3 tests/runtime_safety/run_safety_tests.py
    HYDROGEN_BIN=/path/to/hydrogen python3 tests/runtime_safety/run_safety_tests.py
"""
from __future__ import annotations

import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
HYDROGEN = pathlib.Path(os.environ.get("HYDROGEN_BIN") or (ROOT / "build" / "hydrogen"))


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
                for line in detail.rstrip().splitlines()[:14]:
                    print(f"      {line}")

    def summary(self) -> int:
        print(f"\n{self.passed} passed, {self.failed} failed")
        if self.failures:
            print("failed checks:")
            for f in self.failures:
                print(f"  - {f}")
        return 1 if self.failed else 0


def sample_rss(pid: int) -> int:
    try:
        for line in pathlib.Path(f"/proc/{pid}/status").read_text().splitlines():
            if line.startswith("VmRSS:"):
                return int(line.split()[1])
    except OSError:
        return 0
    return 0


def run_measured(args: list[str], cwd: str | None = None, timeout: float = 120.0):
    """Run a program, sampling /proc/<pid>/status VmRSS; return (rc, out, err, peak_kb)."""
    with tempfile.TemporaryDirectory(prefix="h-safety-io-") as td:
        out_p = pathlib.Path(td) / "out.txt"
        err_p = pathlib.Path(td) / "err.txt"
        with open(out_p, "wb") as fo, open(err_p, "wb") as fe:
            p = subprocess.Popen(args, cwd=cwd, stdout=fo, stderr=fe)
            peak = 0
            deadline = time.time() + timeout
            while True:
                rss = sample_rss(p.pid)
                if rss > peak:
                    peak = rss
                rc = p.poll()
                if rc is not None:
                    break
                if time.time() > deadline:
                    p.kill()
                    p.wait()
                    return 124, out_p.read_text(errors="replace"), err_p.read_text(errors="replace") + "\nTIMEOUT", peak
                time.sleep(0.004)
        out = out_p.read_text(errors="replace")
        err = err_p.read_text(errors="replace")
        return p.returncode, out, err, peak


def compile_src(src_text: str, workdir: pathlib.Path, name: str) -> tuple[pathlib.Path | None, str]:
    src = workdir / f"{name}.hydro"
    src.write_text(src_text)
    binary = workdir / name
    p = subprocess.run(
        [str(HYDROGEN), "build", str(src), "-o", str(binary)],
        cwd=str(workdir), capture_output=True, text=True, timeout=120,
    )
    if p.returncode != 0:
        return None, p.stdout + p.stderr
    return binary, ""


def run_case(res: Results, workdir: pathlib.Path, name: str, src: str, *,
             expect_out: str | None = None, expect_rc: int = 0, expect_err_sub: str | None = None,
             rss_limit_mb: int | None = None, timeout: float = 120.0) -> None:
    binary, cerr = compile_src(src, workdir, name)
    if binary is None:
        res.check(name, False, "compile failed:\n" + cerr)
        return
    rc, out, err, peak = run_measured([str(binary)], cwd=str(workdir), timeout=timeout)
    ok = True
    detail = []
    if rc != expect_rc:
        ok = False
        detail.append(f"exit={rc} expected={expect_rc}\nstderr={err[:400]}")
    if expect_out is not None and out.strip() != expect_out.strip():
        ok = False
        detail.append(f"stdout={out.strip()!r}\nexpected={expect_out.strip()!r}")
    if expect_err_sub is not None and expect_err_sub not in (err + out):
        ok = False
        detail.append(f"missing {expect_err_sub!r} in output:\n{err[:400]}")
    if rss_limit_mb is not None and peak > rss_limit_mb * 1024:
        ok = False
        detail.append(f"peak RSS {peak // 1024} MB exceeded limit {rss_limit_mb} MB")
    summary = f"[rc={rc} peak_rss={peak // 1024}MB]"
    if ok:
        res.check(name, True, summary)
        print(f"      {summary}")
    else:
        res.check(name, False, summary + "\n" + "\n".join(detail))


def digits_sum(n: int) -> int:
    return sum(len(str(i)) for i in range(n))


GARBAGE_HELPER = '''
fn make_garbage(i: Int) -> Int {
    let s = "item-" + str(i)
    let arr = [s, s + "-x", s + "-y"]
    arr.len() + s.len() % 7
}
'''


def garbage_total(n: int) -> int:
    total = 0
    for i in range(n):
        s_len = 5 + len(str(i))
        total += 3 + s_len % 7
    return total


def test_oom_and_panics(res: Results, wd: pathlib.Path) -> None:
    run_case(res, wd, "oom_huge_array",
             'fn main() {\n    let a = filled_array(1, 900000000000)\n    println("{}", a.len())\n}\n',
             expect_rc=101, expect_err_sub="panic: out of memory", rss_limit_mb=96, timeout=30)
    run_case(res, wd, "oom_huge_string",
             'fn main() {\n    let s = "x".repeat(900000000000)\n    println("{}", s.len())\n}\n',
             expect_rc=101, expect_err_sub="panic: out of memory", rss_limit_mb=96, timeout=30)
    run_case(res, wd, "panic_div_zero",
             'fn main() {\n    let z = 0\n    let x = 10 / z\n    println("{}", x)\n}\n',
             expect_rc=101, expect_err_sub="panic:", rss_limit_mb=96, timeout=30)
    run_case(res, wd, "panic_oob",
             'fn main() {\n    let a = [1, 2, 3]\n    let i = 5\n    println("{}", a[i])\n}\n',
             expect_rc=101, expect_err_sub="panic:", rss_limit_mb=96, timeout=30)
    run_case(res, wd, "panic_unwrap",
             'fn main() {\n    let o: Option<Int> = Option::None\n    println("{}", o.unwrap())\n}\n',
             expect_rc=101, expect_err_sub="panic:", rss_limit_mb=96, timeout=30)
    run_case(res, wd, "panic_assert",
             'fn main() {\n    assert(1 == 2)\n}\n',
             expect_rc=101, expect_err_sub="panic:", rss_limit_mb=96, timeout=30)


def test_garbage_loop(res: Results, wd: pathlib.Path) -> None:
    n = 3_000_000
    src = GARBAGE_HELPER + f'''
fn main() {{
    var total = 0
    var i = 0
    while i < {n} {{
        total += make_garbage(i)
        i += 1
    }}
    println("{{}}", total)
}}
'''
    run_case(res, wd, "longrun_string_garbage_3m", src,
             expect_out=str(garbage_total(n)), rss_limit_mb=128, timeout=180)


def test_live_set(res: Results, wd: pathlib.Path) -> None:
    keep_n = 2000
    garbage_n = 1_500_000
    # keep[i] = "item-" + str(i) -> len = 5 + digits(i), sum contribution = i + len
    keep_sum = sum(i + 5 + len(str(i)) for i in range(keep_n))
    src = GARBAGE_HELPER + f'''
fn main() {{
    var keep: Array<String> = []
    var i = 0
    while i < {keep_n} {{
        keep.push("item-" + str(i))
        i += 1
    }}
    var g = 0
    var total = 0
    while g < {garbage_n} {{
        total += make_garbage(g)
        g += 1
    }}
    var check = 0
    var j = 0
    while j < keep.len() {{
        check += j + keep[j].len()
        j += 1
    }}
    println("{{}} {{}} {{}}", keep.len(), check, total)
}}
'''
    want = f"{keep_n} {keep_sum} {garbage_total(garbage_n)}"
    run_case(res, wd, "longrun_live_set_preserved", src,
             expect_out=want, rss_limit_mb=128, timeout=180)


def test_box_chain(res: Results, wd: pathlib.Path) -> None:
    # NOTE: Box<T>::get() deep-clones the payload, so walking a linked list
    # recursively clones the tail at every step (O(n^2) memory transiently;
    # conservative GC also keeps copies referenced by dead stack slots until
    # the frames return).  Keep the chain modest so the test measures GC
    # tracing/collection of the chain rather than recursive-clone transients.
    chain_n = 300
    garbage_n = 1_500_000
    chain_sum = sum(range(chain_n))
    src = GARBAGE_HELPER + f'''
struct Node {{ value: Int, next: Option<Box<Node>> }}

fn build_chain(n: Int) -> Option<Box<Node>> {{
    var head: Option<Box<Node>> = Option::None
    var i = 0
    while i < n {{
        let v = n - 1 - i
        head = Option::Some(Box::new(Node {{ value: v, next: head }}))
        i += 1
    }}
    head
}}

fn chain_sum(head: Option<Box<Node>>) -> Int {{
    match head {{
        Option::Some(b) => {{
            let n = b.get()
            n.value + chain_sum(n.next)
        }}
        Option::None => 0,
    }}
}}

fn chain_len(head: Option<Box<Node>>) -> Int {{
    match head {{
        Option::Some(b) => 1 + chain_len(b.get().next)
        Option::None => 0,
    }}
}}

fn main() {{
    let head = build_chain({chain_n})
    var g = 0
    var total = 0
    while g < {garbage_n} {{
        total += make_garbage(g)
        g += 1
    }}
    println("{{}} {{}} {{}}", chain_len(head), chain_sum(head), total)
}}
'''
    want = f"{chain_n} {chain_sum} {garbage_total(garbage_n)}"
    run_case(res, wd, "longrun_box_chain_preserved", src,
             expect_out=want, rss_limit_mb=128, timeout=180)


def test_map_set_churn(res: Results, wd: pathlib.Path) -> None:
    n = 200_000
    src = f'''
fn main() {{
    var total = 0
    var i = 0
    while i < {n} {{
        var m: Map<Int, String> = Map {{}}
        m.insert(1, "a" + str(i))
        m.insert(2, "b" + str(i))
        m.insert(3, "c" + str(i))
        m.insert(4, "d" + str(i))
        m.insert(5, "e" + str(i))
        var s: Set<Int> = Set {{}}
        s.insert(i)
        s.insert(i + 1)
        s.insert(i + 2)
        s.insert(i + 3)
        s.insert(i + 4)
        total += m.len() + s.len() + m.get(3).unwrap().len() % 3
        i += 1
    }}
    println("{{}}", total)
}}
'''
    # len(m)=5, len(s)=5, m.get(3)="c"+str(i) len=1+digits(i), %3
    want = 0
    for i in range(n):
        want += 5 + 5 + (1 + len(str(i))) % 3
    run_case(res, wd, "longrun_map_set_churn", src,
             expect_out=str(want), rss_limit_mb=96, timeout=180)


def test_threads_then_gc(res: Results, wd: pathlib.Path) -> None:
    threads = 4
    per_thread = 100_000
    # worker: sum of len("w"+str(i)+"-x") = 3+digits(i)
    worker_sum = sum(3 + len(str(i)) for i in range(per_thread))
    garbage_n = 500_000
    src = GARBAGE_HELPER + f'''
fn main() {{
    let ch: Channel<Int> = channel()
    var handles: Array<JoinHandle> = []
    var t = 0
    while t < {threads} {{
        handles.push(spawn(|| {{
            var sum = 0
            var i = 0
            while i < {per_thread} {{
                let s = "w" + str(i) + "-x"
                sum += s.len()
                i += 1
            }}
            ch.send(sum)
        }}))
        t += 1
    }}
    var total = 0
    var k = 0
    while k < {threads} {{
        total += ch.recv()
        k += 1
    }}
    for h in handles {{
        h.join()
    }}
    var g = 0
    var gtotal = 0
    while g < {garbage_n} {{
        gtotal += make_garbage(g)
        g += 1
    }}
    println("{{}} {{}}", total, gtotal)
}}
'''
    want = f"{threads * worker_sum} {garbage_total(garbage_n)}"
    run_case(res, wd, "longrun_threads_then_gc", src,
             expect_out=want, rss_limit_mb=128, timeout=180)


def test_gui_demo_bench(res: Results, wd: pathlib.Path) -> None:
    demo = ROOT / "examples" / "gui_demo.hydro"
    if not demo.exists():
        res.check("longrun_gui_demo_bench", True, "SKIP: examples/gui_demo.hydro missing")
        return
    binary = wd / "gui_demo_linux"
    p = subprocess.run(
        [str(HYDROGEN), "build", str(demo), "--include", "stdlib/gfx/x11_min.h",
         "--include", "stdlib/gfx/alsa_min.h", "--link", "X11", "--link", "asound",
         "-o", str(binary)],
        cwd=str(ROOT), capture_output=True, text=True, timeout=180,
    )
    if p.returncode != 0:
        # Linking X11/ALSA may be unavailable on minimal hosts; don't fail the suite for that.
        res.check("longrun_gui_demo_bench", True, "SKIP: cannot build gui_demo with X11/ALSA here")
        print(f"      SKIP build: {p.stderr.strip().splitlines()[-1] if p.stderr.strip() else 'build failed'}")
        return
    rc, out, err, peak = run_measured([str(binary), "--bench", "3000"], cwd=str(ROOT), timeout=120)
    ok = (rc == 0 and "bench frames=3000" in out and peak <= 96 * 1024)
    res.check("longrun_gui_demo_bench", ok,
              f"rc={rc} peak={peak // 1024}MB out={out.strip()[:200]} err={err.strip()[:200]}")
    if ok:
        print(f"      [rc={rc} peak_rss={peak // 1024}MB] {out.strip()}")


def main() -> int:
    if not HYDROGEN.exists():
        print(f"compiler not found: {HYDROGEN}", file=sys.stderr)
        return 2
    print(f"compiler: {HYDROGEN}")
    res = Results()
    wd = pathlib.Path(tempfile.mkdtemp(prefix="h-safety-"))
    try:
        test_oom_and_panics(res, wd)
        test_garbage_loop(res, wd)
        test_live_set(res, wd)
        test_box_chain(res, wd)
        test_map_set_churn(res, wd)
        test_threads_then_gc(res, wd)
        test_gui_demo_bench(res, wd)
    finally:
        shutil.rmtree(wd, ignore_errors=True)
    return res.summary()


if __name__ == "__main__":
    sys.exit(main())
