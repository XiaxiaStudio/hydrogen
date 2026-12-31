#!/usr/bin/env python3
"""Run hydrogen.exe host tests on a real Windows machine (or locally on Windows).

Unlike tests/windows/run_windows_tests.py (which builds and checks PE fixtures
on the Linux host and runs the generated programs remotely), this script tests
the *compiler running natively on Windows*: it uploads build/win/hydrogen.exe
and tests/windows/host_tests.py to the Windows SSH host, runs the Python test
runner there, and relays its output/exit code.

    make -f Makefile.win -j4                       # cross-build on Linux (or MSYS2)
    python3 tests/windows/run_windows_host_tests.py --host win \
        --hydrogen build/win/hydrogen.exe

On Windows itself use `--local` (or just run host_tests.py directly):

    python tests\\windows\\host_tests.py --hydrogen build\\hydrogen.exe

The Windows host needs Python 3 (`python` on PATH) and an SSH server for the
remote mode.  No compiler, MSYS2 or SDK is needed on the Windows machine to run
a prebuilt hydrogen.exe.
"""
import argparse
import os
import pathlib
import shlex
import subprocess
import sys


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default="win", help="SSH host alias for Windows (default: win)")
    ap.add_argument("--hydrogen", default=str(pathlib.Path("build") / "win" / "hydrogen.exe"),
                    help="path to the Windows hydrogen.exe to test")
    ap.add_argument("--runner", default=str(pathlib.Path(__file__).resolve().parent / "host_tests.py"),
                    help="host_tests.py path")
    ap.add_argument("--remote-dir", default="F:/H/hydrogen-remote",
                    help="directory on the Windows host for the uploaded files")
    ap.add_argument("--ssh", default="ssh", help="ssh command")
    ap.add_argument("--scp", default="scp", help="scp command")
    ap.add_argument("--python", default="python", help="Python executable on the Windows host")
    ap.add_argument("--timeout", type=int, default=900, help="remote test timeout in seconds")
    ap.add_argument("--list", action="store_true", help="list the tests host_tests.py will run")
    ap.add_argument("--local", action="store_true",
                    help="run host_tests.py locally (use on Windows, or with a Windows-capable interpreter)")
    ap.add_argument("--keep", action="store_true", help="keep the temporary work directory on Windows")
    args = ap.parse_args(argv)

    runner = pathlib.Path(args.runner).resolve()
    if not runner.is_file():
        print(f"error: runner not found: {runner}", file=sys.stderr)
        return 2
    if args.list:
        r = subprocess.run([sys.executable, str(runner), "--list"], text=True)
        return r.returncode
    hydrogen = pathlib.Path(args.hydrogen).resolve()
    if not hydrogen.is_file():
        print(f"error: hydrogen.exe not found: {hydrogen}\n"
              f"build it first: make -f Makefile.win -j4  (or build_windows.bat on Windows)",
              file=sys.stderr)
        return 2

    if args.local or os.name == "nt":
        cmd = [sys.executable, str(runner), "--hydrogen", str(hydrogen)]
        if args.keep:
            cmd.append("--keep")
        print("+", " ".join(shlex.quote(c) for c in cmd))
        return subprocess.run(cmd, timeout=args.timeout).returncode

    remote_dir = args.remote_dir.rstrip("/\\")
    win_dir = remote_dir.replace("/", "\\")
    remote_runner = win_dir + "\\host_tests.py"
    remote_exe = win_dir + "\\hydrogen.exe"

    def _run(cmd, **kw):
        kw.setdefault("capture_output", True)
        return subprocess.run(cmd, text=True, encoding="utf-8", errors="replace", **kw)

    # `cmd /c` works whether the OpenSSH default shell is cmd.exe or
    # PowerShell (Windows Server defaults to PowerShell).
    mk = _run([args.ssh, "-o", "BatchMode=yes", "-o", "ConnectTimeout=10", args.host,
               f'cmd /c if not exist "{win_dir}" mkdir "{win_dir}"'])
    if mk.returncode != 0:
        print(mk.stdout, mk.stderr, file=sys.stderr)
        return mk.returncode
    for local, remote in ((hydrogen, remote_exe), (runner, remote_runner)):
        print(f"uploading {local.name} -> {args.host}:{remote}")
        up = _run([args.scp, "-o", "BatchMode=yes", "-o", "ConnectTimeout=10",
                   str(local), f"{args.host}:{remote}"])
        if up.returncode != 0:
            print(up.stdout, up.stderr, file=sys.stderr)
            return up.returncode
    # Invoke through Windows PowerShell explicitly so this works whether the
    # OpenSSH default shell is cmd.exe or PowerShell (Windows Server defaults
    # to PowerShell, where a bare quoted executable path is not callable).
    remote_cmd = ("powershell -NoProfile -NonInteractive -Command \"& '"
                  + args.python + "' '" + remote_runner + "' --hydrogen '" + remote_exe + "'")
    if args.keep:
        remote_cmd += " --keep"
    remote_cmd += "\""
    print(f"running on {args.host}: {remote_cmd}")
    r = _run([args.ssh, "-o", "BatchMode=yes", "-o", "ConnectTimeout=10", args.host, remote_cmd],
             timeout=args.timeout)
    sys.stdout.write(r.stdout)
    sys.stderr.write(r.stderr)
    print(f"\nwindows host tests exit code: {r.returncode}")
    return r.returncode


if __name__ == "__main__":
    sys.exit(main())
