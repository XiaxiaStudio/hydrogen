#!/usr/bin/env python3
"""Self-test for tests/tools/remote_run.py (SSH remote fixture runner).

Two kinds of checks run without any network access:

  1. Pure helpers: POSIX/PowerShell quoting, Windows command-line quoting,
     golden override selection and generated run scripts.
  2. The Linux protocol end to end through fake ``ssh``/``scp`` executables on
     PATH that execute the remote commands locally (the fake host is the local
     machine, so the target defaults to the host architecture).  This exercises
     upload, the stdin shell script, argument/stdin forwarding, HOME/TEMP
     setup (``.hydrogen`` + HYDROGEN_TEST_ENV), file capture, golden compare,
     timeout-free execution, cleanup and the runtime_io_edges fixture prep.

Optionally, ``--windows-host HOST`` runs the real Windows transport test
(upload + PowerShell file-capture execution + rc.txt) against that SSH host
using the PE64 ``minimal.exe`` fixture from pe64_selftest.

Usage:
  python3 tests/tools/remote_run_selftest.py
  python3 tests/tools/remote_run_selftest.py --windows-host win

Exit status 0 only if every check passes.  Requires build/hydrogen, ssh/scp
fake wrappers are generated in a temporary directory.
"""
from __future__ import annotations

import argparse
import os
import pathlib
import platform
import shutil
import stat
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
TOOLS = ROOT / "tests" / "tools"
sys.path.insert(0, str(TOOLS))
import remote_run  # noqa: E402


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
                for line in detail.rstrip().splitlines():
                    print(f"      {line}")

    def summary(self) -> int:
        print()
        print(f"{self.passed} passed, {self.failed} failed")
        if self.failures:
            print("failed:")
            for f in self.failures:
                print(f"  - {f}")
        return 1 if self.failed else 0


FAKE_SSH = """#!/bin/bash
# Fake ssh for remote_run_selftest: drop options and host, run the command locally.
args=("$@"); i=0
while [ $i -lt ${#args[@]} ]; do
  case "${args[$i]}" in
    -o|-i|-p|-l|-F) i=$((i+2));;
    -*) i=$((i+1));;
    *) break;;
  esac
done
i=$((i+1))
cmd=("${args[@]:$i}")
exec bash -c "${cmd[*]}"
"""

FAKE_SCP = """#!/bin/bash
# Fake scp for remote_run_selftest: strip host: prefixes and copy locally.
args=("$@"); i=0
while [ $i -lt ${#args[@]} ]; do
  case "${args[$i]}" in
    -o|-i|-P|-F) i=$((i+2));;
    -*) i=$((i+1));;
    *) break;;
  esac
done
rest=("${args[@]:$i}")
n=${#rest[@]}; dest="${rest[$((n-1))]}"
if [[ "$dest" =~ ^[A-Za-z0-9_.@-]+:(.*)$ ]]; then dest="${BASH_REMATCH[1]}"; fi
srcs=()
for ((j=0;j<n-1;j++)); do
  s="${rest[$j]}"
  if [[ "$s" =~ ^[A-Za-z0-9_.@-]+:(.*)$ ]]; then s="${BASH_REMATCH[1]}"; fi
  srcs+=("$s")
done
exec cp -r -- "${srcs[@]}" "$dest"
"""


def test_helpers(res: Results) -> None:
    res.check("helper/sh_quote", remote_run.sh_quote("a'b c") == "'a'\\''b c'")
    res.check("helper/ps_quote", remote_run.ps_quote("a'b") == "'a''b'")
    res.check("helper/win_quote_simple", remote_run.windows_quote_arg("abc") == "abc")
    res.check("helper/win_quote_space", remote_run.windows_quote_arg("a b") == '"a b"')
    res.check("helper/win_quote_empty", remote_run.windows_quote_arg("") == '""')
    res.check("helper/win_quote_quote", remote_run.windows_quote_arg('a"b') == '"a\\"b"')
    res.check("helper/win_cmdline",
              remote_run.windows_command_line(["a", "b c"]) == 'a "b c"')
    s = remote_run.windows_run_script("C:/Temp/x", True, True)
    res.check("helper/win_script_args", "args.line" in s and "RedirectStandardInput" in s)
    res.check("helper/win_script_env", "HYDROGEN_TEST_ENV" in s and ".hydrogen" in s)
    l = remote_run.run_dir_script("/tmp/x")
    res.check("helper/linux_script", "HYDROGEN_TEST_ENV=yes" in l and ".hydrogen" in l
              and "noexec_fixture" in l and "args.txt" in l)
    # Golden override selection
    with tempfile.TemporaryDirectory(prefix="hydrogen-golden-") as td:
        base = pathlib.Path(td) / "case"
        base.with_suffix(".out").write_text("linux\n", encoding="utf-8")
        base.with_suffix(".win.out").write_text("windows\n", encoding="utf-8")
        res.check("helper/golden_linux", remote_run.golden(base, ".out", "linux")
                  == base.with_suffix(".out"))
        res.check("helper/golden_windows", remote_run.golden(base, ".out", "windows")
                  == base.with_suffix(".win.out"))
        res.check("helper/golden_missing", remote_run.golden(base, ".err", "linux") is None)


def host_target() -> str:
    m = platform.machine().lower()
    if m in ("aarch64", "arm64"):
        return "aarch64-linux"
    return "x86_64-linux"


def run_remote(env: dict[str, str], args: list[str], timeout: int = 240):
    return subprocess.run([sys.executable, str(TOOLS / "remote_run.py"), *args],
                          cwd=ROOT, env=env, capture_output=True, text=True, timeout=timeout)


def test_linux_protocol(res: Results) -> None:
    if not (ROOT / "build" / "hydrogen").exists():
        res.check("linux/protocol", False, "build/hydrogen is missing (run make first)")
        return
    target = host_target()
    with tempfile.TemporaryDirectory(prefix="hydrogen-remote-selftest-") as td:
        fake = pathlib.Path(td) / "bin"
        fake.mkdir()
        for name, text in (("ssh", FAKE_SSH), ("scp", FAKE_SCP)):
            p = fake / name
            p.write_text(text, encoding="utf-8")
            p.chmod(p.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
        env = os.environ.copy()
        env["PATH"] = f"{fake}:{env.get('PATH', '')}"
        remote_dir = pathlib.Path(td) / "remote"
        base = ["--host", "fakehost", "--target", target, "--platform", "linux",
                "--remote-dir", str(remote_dir)]

        # args + stdin + exit + stdout
        fxdir = pathlib.Path(td) / "fx"
        fxdir.mkdir()
        hy = fxdir / "argsin.hydro"
        hy.write_text(
            'fn main() {\n'
            '    let a = args()\n'
            '    println("argc={} a1=[{}] a2=[{}]", a.len(), a[1], a[2])\n'
            '    let l = read_line()\n'
            '    match l {\n'
            '        Option::Some(s) => println("in=[{}]", s),\n'
            '        Option::None => println("in=none"),\n'
            '    }\n'
            '}\n', encoding="utf-8")
        hy.with_suffix(".args").write_text('hello "big world"\n', encoding="utf-8")
        hy.with_suffix(".in").write_text("stdin line\n", encoding="utf-8")
        hy.with_suffix(".out").write_text(
            "argc=3 a1=[hello] a2=[big world]\nin=[stdin line]\n", encoding="utf-8")
        p = run_remote(env, [*base, "--fixture", str(hy)])
        res.check("linux/args-stdin-fixture", p.returncode == 0 and "PASS  " in p.stdout,
                  p.stdout + p.stderr)

        # run suite subset: io exercises .hydrogen/HYDROGEN_TEST_ENV/args/stdin/env
        p = run_remote(env, [*base, "--suite", "run", "--filter",
                             r"^(run/(io|if_let|while_let)\.hydro)$"])
        res.check("linux/run-subset", p.returncode == 0 and "3 passed" in p.stdout,
                  p.stdout + p.stderr)

        # probes subset: runtime_io_edges needs the noexec_fixture prep
        p = run_remote(env, [*base, "--suite", "probes", "--filter",
                             r"^(probes/(runtime_io_edges|if_let_probe)\.hydro)$"])
        res.check("linux/probes-subset", p.returncode == 0 and "2 passed" in p.stdout,
                  p.stdout + p.stderr)

        # x64 suite subset (fixtures are language-level; run on the host target)
        p = run_remote(env, [*base, "--suite", "x64", "--filter",
                             r"^(x64/(arith|args|closure|panic_closure_panic)\.hydro)$"])
        res.check("linux/x64-subset", p.returncode == 0 and "4 passed" in p.stdout,
                  p.stdout + p.stderr)

        # a deliberately wrong golden must fail (non-zero exit)
        bad = fxdir / "bad.hydro"
        bad.write_text('fn main() {\n    println("actual")\n}\n', encoding="utf-8")
        bad.with_suffix(".out").write_text("expected\n", encoding="utf-8")
        p = run_remote(env, [*base, "--fixture", str(bad)])
        res.check("linux/mismatch-fails", p.returncode == 1 and "FAIL  " in p.stdout,
                  p.stdout + p.stderr)

        # --keep leaves the run directory behind for debugging
        p = run_remote(env, [*base, "--fixture", str(hy), "--keep"])
        kept = list(remote_dir.glob("*/argsin"))
        res.check("linux/keep-dir", p.returncode == 0 and bool(kept),
                  p.stdout + p.stderr)

        # dry-run performs nothing
        p = run_remote(env, [*base, "--fixture", str(hy), "--dry-run"])
        res.check("linux/dry-run", p.returncode == 0 and "[dry-run]" in p.stdout,
                  p.stdout + p.stderr)


def test_windows_transport(res: Results, host: str, remote_dir: str = "") -> None:
    cmd = [sys.executable, str(TOOLS / "remote_run.py"), "--host", host,
           "--target", "x86_64-windows", "--platform", "windows",
           "--transport-test"]
    if remote_dir:
        cmd += ["--remote-dir", remote_dir]
    p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=300)
    res.check("windows/transport-test", p.returncode == 0 and "PASS  transport-test" in p.stdout,
              p.stdout + p.stderr)


def test_windows_pe64_imports(res: Results, host: str, remote_dir: str = "") -> None:
    """Run the hand-assembled PE64 hello (kernel32 imports) on the Windows host."""
    src = TOOLS / "pe64_run_smoke.cpp"
    if not src.exists() or not shutil.which("g++"):
        print("SKIP  windows/pe64-import-smoke (source or g++ missing)")
        return
    with tempfile.TemporaryDirectory(prefix="hydrogen-pe64-smoke-") as td:
        exe = pathlib.Path(td) / "pe64_hello.exe"
        tool = pathlib.Path(td) / "pe64_run_smoke"
        b = subprocess.run(["g++", "-std=gnu++20", "-O1", "-Isrc", str(src),
                            "src/pe64.cpp", "-o", str(tool)],
                           cwd=ROOT, capture_output=True, text=True, timeout=120)
        if b.returncode != 0:
            res.check("windows/pe64-import-smoke", False, "compile failed: " + b.stderr)
            return
        g = subprocess.run([str(tool), "--out", str(exe), "--exit-code", "7"],
                           cwd=ROOT, capture_output=True, text=True, timeout=60)
        if g.returncode != 0:
            res.check("windows/pe64-import-smoke", False, "generator failed: " + g.stderr)
            return
        cmd = [sys.executable, str(TOOLS / "remote_run.py"), "--host", host,
               "--target", "x86_64-windows", "--platform", "windows",
               "--transport-test", "--exe", str(exe), "--expect-exit", "7",
               "--expect-out", "Hello from PE64 on Windows!\n"]
        if remote_dir:
            cmd += ["--remote-dir", remote_dir]
        p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=300)
        res.check("windows/pe64-import-smoke",
                  p.returncode == 0 and "PASS  transport-test" in p.stdout,
                  p.stdout + p.stderr)


def test_wsl_protocol(res: Results, host: str, distro: str) -> None:
    """Run x86-64 Linux fixtures in a real WSL x86-64 distro on the SSH host."""
    p = subprocess.run([sys.executable, str(TOOLS / "remote_run.py"), "--host", host,
                        "--target", "x86_64-linux", "--platform", "wsl",
                        "--wsl-distro", distro, "--remote-dir", "/tmp/hydrogen-remote-selftest",
                        "--suite", "x64", "--filter",
                        r"^(x64/(arith|args|closure|panic_closure_panic)\.hydro)$"],
                       cwd=ROOT, capture_output=True, text=True, timeout=600)
    res.check("wsl/x64-subset", p.returncode == 0 and "4 passed" in p.stdout,
              p.stdout + p.stderr)


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description="Self-test for remote_run.py")
    ap.add_argument("--windows-host", default=None,
                    help="optional real Windows SSH host for the transport test")
    ap.add_argument("--wsl-host", default=None,
                    help="optional SSH host with a WSL x86-64 distro for Linux x64 fixtures")
    ap.add_argument("--windows-remote-dir", default="",
                    help="trusted (AV-whitelisted) remote dir for Windows runs, e.g. F:/H/hydrogen-remote")
    ap.add_argument("--wsl-distro", default="docker-desktop")
    args = ap.parse_args(argv)
    res = Results()
    test_helpers(res)
    test_linux_protocol(res)
    if args.windows_host:
        test_windows_transport(res, args.windows_host, args.windows_remote_dir)
        test_windows_pe64_imports(res, args.windows_host, args.windows_remote_dir)
    if args.wsl_host:
        test_wsl_protocol(res, args.wsl_host, args.wsl_distro)
    return res.summary()


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
