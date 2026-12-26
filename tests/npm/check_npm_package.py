#!/usr/bin/env python3
"""Verify the dual-platform npm package for Hydrogen (H).

Runs on a maintainer machine (Linux x86-64/ARM64 or Windows x64) after both
compilers are built:
  - Linux:  make -j4
  - Windows (MinGW-w64 cross): make -f Makefile.win -j4 CXX=... WINDRES=...
  - Windows (local): build_windows.bat / make -f Makefile.win

Checks:
  1. npm/package.json version matches the version literal in src/main.cpp and
     the package declares linux/win32 + arm64/x64.
  2. `npm pack` (runs scripts/prepare-package.js) produces a tarball containing
     bin/hydrogen.js, prebuilds/linux-arm64/hydrogen (ELF) and
     prebuilds/win32-x64/hydrogen.exe (PE), each containing the version string.
  3. Unless --no-install: install the tarball offline into a temporary npm
     prefix and run the launcher's `version`, `run` (args + exit code 7),
     `build`, and `check` on the current host.

The Windows npm install / shim / host test run is covered separately on a real
Windows host (documented in docs/WINDOWS_HOST.md §5 and AGENTS.md §10).
"""
import argparse
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
PKG_DIR = ROOT / "npm"
results = []


def check(name, ok, detail=""):
    results.append((name, bool(ok), detail))
    print(("PASS  " if ok else "FAIL  ") + name + (("  " + detail) if detail and not ok else ""))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--no-install", action="store_true", help="only pack and inspect the tarball")
    ap.add_argument("--keep", action="store_true", help="keep the temporary directory")
    args = ap.parse_args()

    pkg = json.loads((PKG_DIR / "package.json").read_text(encoding="utf-8"))
    src = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8")
    m = re.search(r"Hydrogen \(H\) (\d+\.\d+\.\d+)", src)
    check("package.json version matches src/main.cpp",
          bool(m) and m.group(1) == pkg["version"], f"pkg={pkg['version']} src={m.group(1) if m else '?'}")
    check("package.json supports linux/win32 + arm64/x64",
          set(pkg.get("os", [])) >= {"linux", "win32"} and set(pkg.get("cpu", [])) >= {"arm64", "x64"},
          f"os={pkg.get('os')} cpu={pkg.get('cpu')}")
    expected = f"Hydrogen (H) {pkg['version']}"

    work = pathlib.Path(tempfile.mkdtemp(prefix="hydrogen-npm-check-"))
    try:
        pack_dir = work / "pack"
        pack_dir.mkdir()
        r = subprocess.run(["npm", "pack", "--pack-destination", str(pack_dir)], cwd=str(PKG_DIR),
                           capture_output=True, text=True, encoding="utf-8", errors="replace")
        check("npm pack (prepack validation)", r.returncode == 0, r.stdout + r.stderr)
        tgzs = sorted(pack_dir.glob("*.tgz"))
        check("tarball produced", len(tgzs) == 1, str(tgzs))
        if not tgzs:
            return finish(work, args.keep)
        tgz = tgzs[0]
        print(f"tarball: {tgz.name} ({tgz.stat().st_size} bytes)")
        with tarfile.open(tgz, "r:gz") as t:
            names = t.getnames()
            for required in ("package/package.json", "package/bin/hydrogen.js", "package/README.md",
                             "package/prebuilds/linux-arm64/hydrogen",
                             "package/prebuilds/win32-x64/hydrogen.exe"):
                check(f"tarball contains {required}", required in names)
            for entry, magic, label in (
                ("package/prebuilds/linux-arm64/hydrogen", b"\x7fELF", "ELF"),
                ("package/prebuilds/win32-x64/hydrogen.exe", b"MZ", "PE"),
            ):
                try:
                    data = t.extractfile(entry).read()
                except Exception:
                    data = b""
                check(f"{entry} is {label} with {expected}", data[:len(magic)] == magic and expected.encode() in data,
                      f"len={len(data)} magic={data[:4]!r}")
            pj = json.loads(t.extractfile("package/package.json").read().decode("utf-8"))
            check("tarball package.json version", pj.get("version") == pkg["version"], str(pj.get("version")))
            check("tarball excludes prepack script", "package/scripts/prepare-package.js" not in names)

        if not args.no_install:
            host_supported = (sys.platform.startswith("linux") and os.uname().machine in ("aarch64", "arm64")) or \
                             (sys.platform == "win32")
            if not host_supported:
                print("SKIP  install/run checks: current host is not linux-arm64/win32-x64")
            else:
                prefix = work / "prefix"
                r = subprocess.run(["npm", "install", "-g", "--prefix", str(prefix), str(tgz)],
                                   capture_output=True, text=True, encoding="utf-8", errors="replace")
                check("offline npm install -g", r.returncode == 0, r.stdout + r.stderr)
                bindir = prefix / ("bin" if sys.platform != "win32" else "")
                shim = bindir / ("hydrogen" if sys.platform != "win32" else "hydrogen.cmd")
                check("launcher installed", shim.exists(), str(shim))
                env = dict(os.environ)
                if sys.platform != "win32":
                    env["PATH"] = str(bindir) + os.pathsep + env.get("PATH", "")
                run_cmd = [str(shim)] if sys.platform != "win32" else ["cmd", "/c", str(shim)]
                def run(args2, cwd=None, timeout=120):
                    return subprocess.run(run_cmd + args2, cwd=cwd, env=env, capture_output=True,
                                          text=True, encoding="utf-8", errors="replace", timeout=timeout)
                wr = work / "work"
                wr.mkdir()
                (wr / "hello.hydro").write_text('fn main() { println("hello npm") }\n', encoding="utf-8")
                (wr / "exit7.hydro").write_text("fn main() -> Int { 7 }\n", encoding="utf-8")
                r = run(["version"])
                check("installed launcher version", r.returncode == 0 and r.stdout.strip() == expected,
                      r.stdout + r.stderr)
                r = run(["run", "hello.hydro", "--", "中文", "a b"], cwd=wr)
                check("installed launcher run", r.returncode == 0 and "hello npm" in r.stdout, r.stdout + r.stderr)
                r = run(["run", "exit7.hydro"], cwd=wr)
                check("installed launcher exit code 7", r.returncode == 7, f"rc={r.returncode}")
                r = run(["build", "hello.hydro"], cwd=wr)
                built = wr / ("hello.exe" if sys.platform == "win32" else "hello")
                check("installed launcher build", r.returncode == 0 and built.is_file(), r.stdout + r.stderr)
                if built.is_file():
                    rr = subprocess.run([str(built)], cwd=wr, capture_output=True, timeout=30)
                    check("built program runs", rr.returncode == 0 and b"hello npm" in rr.stdout,
                          rr.stdout.decode("utf-8", "replace"))
                r = run(["check", "hello.hydro"], cwd=wr)
                check("installed launcher check", r.returncode == 0 and "ok:" in r.stdout and r.stderr == "",
                      r.stdout + r.stderr)
        return finish(work, args.keep)
    except Exception as exc:
        print(f"ERROR: {exc}")
        return finish(work, args.keep, force_fail=True)


def finish(work, keep, force_fail=False):
    fails = [n for n, ok, _ in results if not ok]
    print(f"\nSUMMARY: {len(results)-len(fails)} passed, {len(fails)} failed, {len(results)} total")
    if fails:
        print("FAILED:", ", ".join(fails))
    if keep:
        print("kept:", work)
    else:
        shutil.rmtree(work, ignore_errors=True)
    return 1 if (fails or force_fail) else 0


if __name__ == "__main__":
    sys.exit(main())
