#!/usr/bin/env python3
"""Run Hydrogen test fixtures on a remote host through the system OpenSSH client.

This is the R1/R2 harness from docs/CROSS_PLATFORM.md §6: it cross-builds
fixtures locally with ``build/hydrogen build --target=<target>``, uploads the
binaries to a unique temporary directory on the remote machine (Windows or
Linux) via ``scp``, executes them with stdout/stderr/exit code captured to
files, downloads those files and compares them with the frozen goldens.  No
credentials are stored or prompted for: authentication uses the user's
``~/.ssh/config``, key files or ssh-agent, and every ssh/scp invocation passes
``-o BatchMode=yes``.

Usage:
  python3 tests/tools/remote_run.py --host win --target x86_64-windows \\
      --platform windows --suite x64
  python3 tests/tools/remote_run.py --host win --target x86_64-windows \\
      --platform windows --transport-test
  python3 tests/tools/remote_run.py --host x64box --target x86_64-linux \\
      --platform linux --suite x64 --filter 'arith|args'

Suites:
  x64      tests/x64/*.hydro (positive/panic fixtures; no .flags/.args/.in)
  run      tests/run/*.hydro (supports .flags/.args/.in)
  probes   tests/native_probes/*.hydro
  corpus   run + probes
  all      x64 + run + probes

Golden files: NAME.out (stdout, compared byte for byte), NAME.exit (default
0), NAME.err (required stderr substring; when absent stderr must be empty).
On a Windows remote, NAME.win.out / NAME.win.exit / NAME.win.err override the
corresponding golden when present.  NAME.env (KEY=VALUE lines, '#' comments)
adds environment variables to the run script.  The Windows run script sets
HYDROGEN_TEST_ENV=yes and HYDROGEN_TEST_UNICODE='héllo 世界' (UTF-8 in the
UTF-8-BOM PowerShell script), passes .args as one MS-C-runtime-quoted command
line (args.line) and redirects .in to stdin.

Build failures in the run/probes suites are reported as SKIP (the target may
not implement the feature yet); build failures in the x64 suite are FAIL.
Pass --strict-build to count every build failure as FAIL.

Environment variables: HYDROGEN_SSH_HOST, HYDROGEN_REMOTE_DIR,
HYDROGEN_REMOTE_TIMEOUT, HYDROGEN_REMOTE_KEEP, HYDROGEN_REMOTE_VERBOSE.

Exit status: 0 if no fixture failed (skips are not failures), 1 otherwise.
Requires: build/hydrogen, python3, ssh and scp on PATH.  No third-party Python
packages are used.
"""
from __future__ import annotations

import argparse
import os
import pathlib
import re
import secrets
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass, field
from typing import Optional

ROOT = pathlib.Path(__file__).resolve().parents[2]
HYDROGEN = pathlib.Path(os.environ.get("HYDROGEN_BIN", str(ROOT / "build" / "hydrogen")))
X64_DIR = ROOT / "tests" / "x64"
RUN_DIR = ROOT / "tests" / "run"
PROBES_DIR = ROOT / "tests" / "native_probes"
PLATFORMS = ("windows", "linux")
HOST_RE = re.compile(r"^[A-Za-z0-9_.@:-]+$")
# Characters that would break our cmd/PowerShell command construction or the
# remote shell; generated paths only contain [A-Za-z0-9_.:/\\ -].
BAD_PATH_RE = re.compile(r"[\x00-\x1f\"&|<>$`]")


def env_flag(name: str) -> bool:
    v = os.environ.get(name, "")
    return v not in ("", "0", "false", "no", "off")


def env_int(name: str, default: int) -> int:
    try:
        return int(os.environ.get(name, ""))
    except ValueError:
        return default


# ---------------------------------------------------------------------------
# Quoting helpers
# ---------------------------------------------------------------------------


def sh_quote(s: str) -> str:
    """Single-quote a string for a POSIX shell."""
    return "'" + s.replace("'", "'\\''") + "'"


def ps_quote(s: str) -> str:
    """Single-quote a string for PowerShell."""
    return "'" + s.replace("'", "''") + "'"


def windows_quote_arg(arg: str) -> str:
    """Quote one argument following the MS C runtime command-line rules."""
    if arg == "":
        return '""'
    if not any(c in arg for c in ' \t\n\v"'):
        return arg
    out = ['"']
    backslashes = 0
    for c in arg:
        if c == "\\":
            backslashes += 1
        elif c == '"':
            out.append("\\" * (2 * backslashes + 1))
            out.append('"')
            backslashes = 0
        else:
            if backslashes:
                out.append("\\" * backslashes)
                backslashes = 0
            out.append(c)
    if backslashes:
        out.append("\\" * (2 * backslashes))
    out.append('"')
    return "".join(out)


def windows_command_line(args: list[str]) -> str:
    return " ".join(windows_quote_arg(a) for a in args)


def safe_remote_subdir(name: str) -> str:
    """Turn a fixture path into a safe single directory component."""
    s = re.sub(r"[^A-Za-z0-9_.-]+", "_", name)
    return s[:80] if s else "fixture"


# ---------------------------------------------------------------------------
# Results
# ---------------------------------------------------------------------------


class Results:
    def __init__(self) -> None:
        self.passed = 0
        self.failed = 0
        self.skipped = 0
        self.failures: list[str] = []
        self.skips: list[tuple[str, str]] = []

    def pass_(self, name: str) -> None:
        self.passed += 1
        print(f"PASS  {name}")

    def fail(self, name: str, detail: str = "") -> None:
        self.failed += 1
        self.failures.append(name)
        print(f"FAIL  {name}")
        if detail:
            for line in detail.rstrip().splitlines():
                print(f"      {line}")

    def skip(self, name: str, why: str) -> None:
        self.skipped += 1
        self.skips.append((name, why))
        print(f"SKIP  {name}  ({why})")

    def summary(self) -> int:
        print()
        print(f"{self.passed} passed, {self.failed} failed, {self.skipped} skipped")
        if self.skips:
            print("skipped:")
            for name, why in self.skips:
                print(f"  - {name}: {why}")
        if self.failures:
            print("failed:")
            for f in self.failures:
                print(f"  - {f}")
        return 1 if self.failed else 0


# ---------------------------------------------------------------------------
# Fixtures
# ---------------------------------------------------------------------------


@dataclass
class Fixture:
    hydro: pathlib.Path
    suite: str
    name: str
    out_file: pathlib.Path
    err_file: Optional[pathlib.Path] = None
    exit_file: Optional[pathlib.Path] = None
    flags: list[str] = field(default_factory=list)
    args: list[str] = field(default_factory=list)
    stdin_file: Optional[pathlib.Path] = None
    env: dict[str, str] = field(default_factory=dict)


def golden(base: pathlib.Path, suffix: str, platform: str) -> Optional[pathlib.Path]:
    if platform == "windows":
        win = base.with_suffix(".win" + suffix)
        if win.exists():
            return win
    p = base.with_suffix(suffix)
    return p if p.exists() else None


def load_fixture(hy: pathlib.Path, suite: str, platform: str) -> Fixture:
    base = hy.with_suffix("")
    out_file = golden(base, ".out", platform)
    if out_file is None:
        out_file = base.with_suffix(".out")
    fx = Fixture(hydro=hy, suite=suite, name=f"{suite}/{hy.name}", out_file=out_file)
    fx.err_file = golden(base, ".err", platform)
    fx.exit_file = golden(base, ".exit", platform)
    flags_file = base.with_suffix(".flags")
    if flags_file.exists():
        fx.flags = shlex.split(flags_file.read_text(encoding="utf-8"))
    args_file = base.with_suffix(".args")
    if args_file.exists():
        fx.args = shlex.split(args_file.read_text(encoding="utf-8"))
    in_file = base.with_suffix(".in")
    if in_file.exists():
        fx.stdin_file = in_file
    env_file = base.with_suffix(".env")
    if env_file.exists():
        for line in env_file.read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            key, sep, val = line.partition("=")
            if sep and key.strip():
                fx.env[key.strip()] = val.strip()
    return fx


def discover(args: argparse.Namespace) -> list[Fixture]:
    fixtures: list[Fixture] = []
    platform = args.platform
    if args.fixture:
        for path in args.fixture:
            p = pathlib.Path(path)
            if not p.is_absolute():
                p = ROOT / p
            fixtures.append(load_fixture(p, p.parent.name or "fixture", platform))
        return fixtures
    suites = []
    if args.suite in ("x64", "all"):
        suites.append(("x64", X64_DIR))
    if args.suite in ("run", "corpus", "all"):
        suites.append(("run", RUN_DIR))
    if args.suite in ("probes", "corpus", "all"):
        suites.append(("probes", PROBES_DIR))
    for suite, directory in suites:
        for hy in sorted(directory.glob("*.hydro")):
            fixtures.append(load_fixture(hy, suite, platform))
    if args.filter:
        rx = re.compile(args.filter)
        fixtures = [f for f in fixtures if rx.search(f.name)]
    if args.exclude:
        rx = re.compile(args.exclude)
        fixtures = [f for f in fixtures if not rx.search(f.name)]
    return fixtures


# ---------------------------------------------------------------------------
# Local build
# ---------------------------------------------------------------------------


def build_fixture(fx: Fixture, out_dir: pathlib.Path, target: str, timeout: int = 180):
    """Build one fixture locally. Returns (binary_path or None, stderr)."""
    is_pe = target.startswith("x86_64-windows") or target.startswith("aarch64-windows")
    binary = out_dir / (safe_remote_subdir(fx.hydro.stem) + (".exe" if is_pe else ".bin"))
    if binary.exists():
        binary.unlink()
    cmd = [str(HYDROGEN), "build", str(fx.hydro), f"--target={target}", "-o", str(binary)]
    cmd += fx.flags
    try:
        p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return None, "local build timed out"
    except OSError as e:
        return None, f"cannot run compiler: {e}"
    if p.returncode != 0:
        return None, (p.stderr or p.stdout or f"build failed (exit {p.returncode})").strip()
    if not binary.exists():
        return None, "build reported success but wrote no binary"
    return binary, ""


# ---------------------------------------------------------------------------
# Remote host operations
# ---------------------------------------------------------------------------


class RemoteError(RuntimeError):
    pass


class Remote:
    def __init__(self, host: str, platform: str, remote_dir: Optional[str],
                 timeout: int, verbose: bool, dry_run: bool,
                 wsl_distro: str = "docker-desktop") -> None:
        if not HOST_RE.match(host):
            raise RemoteError(f"invalid ssh host {host!r} (allowed: letters, digits, _ . @ : -)")
        self.host = host
        self.platform = platform
        self.wsl_distro = wsl_distro
        if platform == "wsl" and not re.fullmatch(r"[A-Za-z0-9_.-]+", wsl_distro):
            raise RemoteError(f"invalid WSL distro name {wsl_distro!r}")
        self.timeout = timeout
        self.verbose = verbose
        self.dry_run = dry_run
        self.ssh_exe = shutil.which("ssh")
        self.scp_exe = shutil.which("scp")
        if not dry_run and (not self.ssh_exe or not self.scp_exe):
            raise RemoteError("ssh and scp must be available on PATH")
        self.base = self._resolve_base(remote_dir)
        self.run_id = f"{int(time.time())}-{os.getpid()}-{secrets.token_hex(3)}"
        self.run_dir = self.base.rstrip("/") + "/" + self.run_id
        if BAD_PATH_RE.search(self.run_dir):
            raise RemoteError(f"remote path contains unsupported characters: {self.run_dir!r}")

    # -- low-level transport -------------------------------------------------

    def _ssh_cmd(self, command: str) -> list[str]:
        return [self.ssh_exe or "ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=10",
                "-o", "ServerAliveInterval=15", self.host, command]

    def ssh(self, command: str, stdin: Optional[bytes] = None, timeout: Optional[int] = None):
        if self.dry_run:
            print(f"[dry-run] ssh {self.host} {command!r}")
            return subprocess.CompletedProcess(self._ssh_cmd(command), 0, b"", b"")
        if self.verbose:
            print(f"[ssh] {command}")
        try:
            return subprocess.run(self._ssh_cmd(command), input=stdin, capture_output=True,
                                  timeout=timeout or self.timeout)
        except subprocess.TimeoutExpired:
            raise RemoteError(f"ssh command timed out after {timeout or self.timeout}s: {command}")
        except OSError as e:
            raise RemoteError(f"cannot run ssh: {e}")

    def scp(self, sources: list[str], remote_dir: str) -> None:
        if self.dry_run:
            print(f"[dry-run] scp {' '.join(sources)} -> {self.host}:{remote_dir}/")
            return
        if self.verbose:
            print(f"[scp] {' '.join(sources)} -> {self.host}:{remote_dir}/")
        cmd = [self.scp_exe or "scp", "-q", "-o", "BatchMode=yes", "-o", "ConnectTimeout=10",
               *sources, f"{self.host}:{remote_dir}/"]
        try:
            p = subprocess.run(cmd, capture_output=True, timeout=self.timeout)
        except subprocess.TimeoutExpired:
            raise RemoteError(f"scp upload timed out -> {remote_dir}")
        except OSError as e:
            raise RemoteError(f"cannot run scp: {e}")
        if p.returncode != 0:
            raise RemoteError(f"scp upload failed (exit {p.returncode}): "
                              f"{p.stderr.decode('utf-8', 'replace').strip()}")

    def scp_download(self, remote_paths: list[str], local_dir: pathlib.Path) -> None:
        if self.dry_run:
            print(f"[dry-run] scp {self.host}:{remote_paths} -> {local_dir}/")
            return
        if self.verbose:
            print(f"[scp] {self.host}:{remote_paths} -> {local_dir}/")
        cmd = [self.scp_exe or "scp", "-q", "-o", "BatchMode=yes", "-o", "ConnectTimeout=10",
               *[f"{self.host}:{p}" for p in remote_paths], str(local_dir) + "/"]
        try:
            p = subprocess.run(cmd, capture_output=True, timeout=self.timeout)
        except subprocess.TimeoutExpired:
            raise RemoteError("scp download timed out")
        except OSError as e:
            raise RemoteError(f"cannot run scp: {e}")
        if p.returncode != 0:
            raise RemoteError(f"scp download failed (exit {p.returncode}): "
                              f"{p.stderr.decode('utf-8', 'replace').strip()}")

    # -- platform operations -------------------------------------------------

    def _resolve_base(self, override: Optional[str]) -> str:
        override = override or os.environ.get("HYDROGEN_REMOTE_DIR") or ""
        if override:
            if BAD_PATH_RE.search(override):
                raise RemoteError(f"remote dir contains unsupported characters: {override!r}")
            if self.platform == "wsl" and not re.fullmatch(r"[A-Za-z0-9_./-]+", override):
                raise RemoteError(f"WSL remote dir must contain only [A-Za-z0-9_./-]: {override!r}")
            return override.replace("\\", "/")
        if self.platform == "wsl":
            return "/tmp/hydrogen-remote"
        if self.dry_run:
            return "/tmp/hydrogen-remote-dry" if self.platform == "linux" else "C:/Users/User/hydrogen-remote"
        if self.platform == "windows":
            # Deliberately outside %TEMP%: launching fresh unsigned exes from
            # Temp via PowerShell trips 360 HIPS/主动防御 popups.  A stable
            # per-user directory can be added to the AV trust list once (never
            # disable the AV); override with --remote-dir / HYDROGEN_REMOTE_DIR.
            p = self.ssh('powershell -NoProfile -NonInteractive -Command '
                         '"[Environment]::GetFolderPath(\'UserProfile\')"', timeout=30)
            if p.returncode != 0:
                raise RemoteError(f"cannot query remote user profile (exit {p.returncode}): "
                                  f"{p.stderr.decode('utf-8', 'replace').strip()}")
            text = p.stdout.decode("utf-8", "replace").strip().splitlines()
            profile = text[-1].strip() if text else ""
            if not profile:
                raise RemoteError("remote user profile is empty")
            return profile.replace("\\", "/").rstrip("/") + "/hydrogen-remote"
        p = self.ssh('printf %s "${TMPDIR:-/tmp}/hydrogen-remote-$(id -u)"', timeout=30)
        if p.returncode != 0:
            raise RemoteError(f"cannot query remote temp dir (exit {p.returncode}): "
                              f"{p.stderr.decode('utf-8', 'replace').strip()}")
        base = p.stdout.decode("utf-8", "replace").strip()
        if not base:
            raise RemoteError("remote temp dir is empty")
        return base.rstrip("/")

    def wsl(self, shell_cmd: str) -> str:
        """Build a remote command that runs shell_cmd inside the WSL distro."""
        return f"wsl -d {self.wsl_distro} {shell_cmd}"

    def make_dir(self, run_dir: str) -> None:
        if self.platform == "windows":
            cmd = ('powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command '
                   f'"New-Item -ItemType Directory -Force -Path {ps_quote(run_dir)} | Out-Null"')
            p = self.ssh(cmd)
        elif self.platform == "wsl":
            p = self.ssh(self.wsl("mkdir -p -- " + sh_quote(run_dir)))
        else:
            p = self.ssh("mkdir -p -- " + sh_quote(run_dir))
        if p.returncode != 0:
            raise RemoteError(f"cannot create remote dir {run_dir}: "
                              f"{p.stderr.decode('utf-8', 'replace').strip()}")

    def cleanup(self, run_dir: str) -> None:
        if self.dry_run:
            print(f"[dry-run] cleanup {run_dir}")
            return
        if self.platform == "windows":
            cmd = ('powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command '
                   f'"Remove-Item -LiteralPath {ps_quote(run_dir)} -Recurse -Force '
                   f'-ErrorAction SilentlyContinue"')
        elif self.platform == "wsl":
            cmd = self.wsl("rm -rf -- " + sh_quote(run_dir))
        else:
            cmd = "rm -rf -- " + sh_quote(run_dir)
        p = self.ssh(cmd)
        if p.returncode != 0:
            print(f"warning: cleanup of {run_dir} failed: "
                  f"{p.stderr.decode('utf-8', 'replace').strip()}")

    def upload(self, local_files: list[pathlib.Path], run_dir: str) -> None:
        if self.platform != "wsl":
            self.scp([str(p) for p in local_files], run_dir)
            return
        # WSL filesystem is not reachable via scp: stream each file through
        # `wsl -d DISTRO sh -c "cat > path"` on stdin.
        for local in local_files:
            remote_path = run_dir + "/" + local.name
            data = local.read_bytes()
            if self.dry_run:
                print(f"[dry-run] wsl {self.wsl_distro} upload {remote_path} ({len(data)} bytes)")
                continue
            if self.verbose:
                print(f"[wsl] upload {remote_path} ({len(data)} bytes)")
            p = self.ssh(self.wsl(f'sh -c "cat > {remote_path}"'), stdin=data)
            if p.returncode != 0:
                raise RemoteError(f"WSL upload failed ({remote_path}): "
                                  f"{p.stderr.decode('utf-8', 'replace').strip()}")

    def download(self, remote_paths: list[str], local_dir: pathlib.Path) -> None:
        if self.platform != "wsl":
            self.scp_download(remote_paths, local_dir)
            return
        for remote_path in remote_paths:
            if self.dry_run:
                print(f"[dry-run] wsl {self.wsl_distro} download {remote_path}")
                continue
            if self.verbose:
                print(f"[wsl] download {remote_path}")
            p = self.ssh(self.wsl("cat " + sh_quote(remote_path)))
            if p.returncode != 0:
                # Missing capture files are reported by the caller (e.g. rc.txt).
                continue
            (local_dir / pathlib.Path(remote_path).name).write_bytes(p.stdout)

    def execute(self, run_dir: str, is_windows: bool, timeout: int,
                env: Optional[dict[str, str]] = None) -> None:
        if is_windows:
            cmd = ('powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass -File '
                   f'"{run_dir}/run.ps1"')
            p = self.ssh(cmd, timeout=timeout)
        elif self.platform == "wsl":
            p = self.ssh(self.wsl("sh -s"),
                         stdin=(run_dir_script(run_dir, env)).encode("utf-8"),
                         timeout=timeout)
        else:
            p = self.ssh("sh -s", stdin=(run_dir_script(run_dir, env)).encode("utf-8"),
                         timeout=timeout)
        if p.returncode != 0:
            raise RemoteError(f"remote execution failed (ssh exit {p.returncode}): "
                              f"{p.stderr.decode('utf-8', 'replace').strip()}")

    def __str__(self) -> str:
        if self.platform == "wsl":
            return f"{self.host} (wsl:{self.wsl_distro})"
        return f"{self.host} ({self.platform})"


def env_export_lines(env: Optional[dict[str, str]]) -> str:
    """POSIX `export KEY='value'` lines for a fixture .env file."""
    if not env:
        return ""
    out = []
    for key, val in env.items():
        if not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", key):
            continue
        out.append(f"export {key}={sh_quote(val)}")
    return ("\n".join(out) + "\n") if out else ""


def run_dir_script(run_dir: str, env: Optional[dict[str, str]] = None) -> str:
    """POSIX shell script that executes prog.bin in run_dir and captures outputs."""
    return f"""set -u
cd {sh_quote(run_dir)} || exit 97
export HYDROGEN_TEST_ENV=yes
{env_export_lines(env)}mkdir -p .hydrogen
chmod 700 prog.bin
if [ -f noexec_fixture ]; then chmod 755 noexec_fixture; fi
set --
if [ -f args.txt ]; then
  while IFS= read -r a; do
    set -- "$@" "$a"
  done < args.txt
fi
if [ -f in.txt ]; then
  ./prog.bin "$@" < in.txt > out.bin 2> err.bin
else
  ./prog.bin "$@" < /dev/null > out.bin 2> err.bin
fi
rc=$?
printf '%s\\n' "$rc" > rc.txt
exit 0
"""


def windows_run_script(run_dir: str, has_args: bool, has_stdin: bool,
                       env: Optional[dict[str, str]] = None) -> str:
    """PowerShell script that runs prog.exe in run_dir with file capture."""
    lines = [
        "$ErrorActionPreference = 'Stop'",
        "$env:HYDROGEN_TEST_ENV = 'yes'",
        "$env:HYDROGEN_TEST_UNICODE = 'héllo 世界'",
    ]
    for key, val in (env or {}).items():
        if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", key):
            lines.append(f"$env:{key} = {ps_quote(val)}")
    lines += [
        f"$dir = {ps_quote(run_dir)}",
        "Set-Location -LiteralPath $dir",
        "New-Item -ItemType Directory -Force -Path (Join-Path $dir '.hydrogen') | Out-Null",
        "$spArgs = @{",
        "  FilePath = (Join-Path $dir 'prog.exe')",
        "  PassThru = $true",
        "  Wait = $true",
        "  NoNewWindow = $true",
        "  RedirectStandardOutput = (Join-Path $dir 'out.bin')",
        "  RedirectStandardError = (Join-Path $dir 'err.bin')",
        "}",
    ]
    if has_args:
        lines += [
            "$argsFile = Join-Path $dir 'args.line'",
            "if (Test-Path -LiteralPath $argsFile) {",
            "  $argLine = [System.IO.File]::ReadAllText($argsFile, [System.Text.Encoding]::UTF8)",
            "  if ($argLine.Length -gt 0) { $spArgs['ArgumentList'] = $argLine }",
            "}",
        ]
    if has_stdin:
        lines += [
            "$inFile = Join-Path $dir 'in.txt'",
            "if (Test-Path -LiteralPath $inFile) { $spArgs['RedirectStandardInput'] = $inFile }",
        ]
    lines += [
        "$p = Start-Process @spArgs",
        "[System.IO.File]::WriteAllText((Join-Path $dir 'rc.txt'), [string]$p.ExitCode, "
        "[System.Text.Encoding]::ASCII)",
        "",
    ]
    return "\r\n".join(lines)


def compare_capture(fx: Fixture, rc_bytes: bytes, out_bytes: bytes, err_bytes: bytes) -> tuple[bool, str]:
    problems: list[str] = []
    try:
        got_exit = int(rc_bytes.decode("ascii", "replace").strip())
    except ValueError:
        return False, f"remote rc.txt is missing or not an integer: {rc_bytes!r}"
    expected_exit = 0
    if fx.exit_file is not None:
        expected_exit = int(fx.exit_file.read_text(encoding="utf-8").strip())
    if got_exit != expected_exit:
        problems.append(f"exit code expected {expected_exit}, got {got_exit}")
    if not fx.out_file.exists():
        problems.append(f"missing golden {fx.out_file.name}")
    else:
        expected_out = fx.out_file.read_bytes()
        if out_bytes != expected_out:
            got = out_bytes.decode("utf-8", "replace")
            want = expected_out.decode("utf-8", "replace")
            problems.append("stdout differs:\n" + diff_text(want, got))
    got_err = err_bytes.decode("utf-8", "replace")
    if fx.err_file is not None:
        want_err = fx.err_file.read_text(encoding="utf-8").strip()
        if want_err not in got_err:
            problems.append(f"stderr should contain {want_err!r}, got {got_err!r}")
    elif got_err.strip():
        problems.append(f"unexpected stderr: {got_err!r}")
    if problems:
        return False, "\n".join(problems)
    return True, ""


def diff_text(want: str, got: str) -> str:
    wl = want.splitlines()
    gl = got.splitlines()
    for i in range(max(len(wl), len(gl))):
        w = wl[i] if i < len(wl) else "<missing>"
        g = gl[i] if i < len(gl) else "<missing>"
        if w != g:
            return f"  line {i + 1}:\n    expected: {w!r}\n    got:      {g!r}"
    return f"  lengths differ (expected {len(want)} bytes, got {len(got)})"


# ---------------------------------------------------------------------------
# Running fixtures
# ---------------------------------------------------------------------------


def run_fixture(res: Results, remote: Remote, fx: Fixture, target: str,
                timeout: int, keep: bool, verbose: bool) -> None:
    is_windows = remote.platform == "windows"
    sub = safe_remote_subdir(fx.hydro.stem)
    run_dir = remote.run_dir + "/" + sub
    local_tmp = pathlib.Path(tempfile.mkdtemp(prefix="hydrogen-remote-"))
    try:
        binary, err = build_fixture(fx, local_tmp, target)
        if binary is None:
            if fx.suite in ("run", "probes") and not getattr(res, "strict_build", False):
                res.skip(fx.name, "build failed for target: " + err.splitlines()[0] if err else "build failed")
            else:
                res.fail(fx.name, "local build failed:\n" + err)
            return
        remote.make_dir(run_dir)
        uploads: list[pathlib.Path] = [local_tmp / binary.name]
        if is_windows:
            uploads[-1] = local_tmp / "prog.exe"
            binary.rename(uploads[-1])
            uploads.append(local_tmp / "run.ps1")
            (local_tmp / "run.ps1").write_text(
                windows_run_script(run_dir, bool(fx.args), fx.stdin_file is not None, fx.env),
                encoding="utf-8-sig")
            if fx.args:
                (local_tmp / "args.line").write_text(
                    windows_command_line(fx.args), encoding="utf-8")
                uploads.append(local_tmp / "args.line")
        else:
            uploads[-1] = local_tmp / "prog.bin"
            binary.rename(uploads[-1])
            if fx.args:
                (local_tmp / "args.txt").write_text(
                    "\n".join(fx.args) + "\n", encoding="utf-8")
                uploads.append(local_tmp / "args.txt")
        if fx.stdin_file is not None:
            shutil.copyfile(fx.stdin_file, local_tmp / "in.txt")
            uploads.append(local_tmp / "in.txt")
        if fx.hydro.stem == "runtime_io_edges" and not is_windows:
            (local_tmp / "noexec_fixture").write_text('echo noexec_fallback "$@"\n',
                                                      encoding="utf-8")
            uploads.append(local_tmp / "noexec_fixture")
        remote.upload(uploads, run_dir)
        if remote.dry_run:
            res.skip(fx.name, "dry-run (not executed)")
            return
        remote.execute(run_dir, is_windows, timeout, fx.env)
        download_dir = local_tmp / "capture"
        download_dir.mkdir()
        remote.download([run_dir + "/out.bin", run_dir + "/err.bin", run_dir + "/rc.txt"],
                        download_dir)
        try:
            rc_bytes = (download_dir / "rc.txt").read_bytes()
        except OSError:
            res.fail(fx.name, "remote capture incomplete: rc.txt missing")
            return
        out_bytes = (download_dir / "out.bin").read_bytes() if (download_dir / "out.bin").exists() else b""
        err_bytes = (download_dir / "err.bin").read_bytes() if (download_dir / "err.bin").exists() else b""
        ok, detail = compare_capture(fx, rc_bytes, out_bytes, err_bytes)
        if ok:
            res.pass_(fx.name)
        else:
            if not keep:
                detail += f"\n  (remote dir: {run_dir}; use --keep to retain)"
            res.fail(fx.name, detail)
    except RemoteError as e:
        res.fail(fx.name, str(e))
        if verbose:
            print(f"      remote dir: {run_dir}")
    finally:
        shutil.rmtree(local_tmp, ignore_errors=True)


WRAPPER_HEAD = "#!/bin/sh\n# generated by remote_run_selftest.py - fake OpenSSH client for Linux protocol tests\n"


# ---------------------------------------------------------------------------
# Transport test
# ---------------------------------------------------------------------------


def ensure_minimal_pe(local_dir: pathlib.Path) -> pathlib.Path:
    dump = local_dir / "pe64fix"
    dump.mkdir(exist_ok=True)
    exe = dump / "minimal.exe"
    if exe.exists():
        return exe
    selftest = ROOT / "build" / "pe64_selftest"
    if not selftest.exists():
        selftest = local_dir / "pe64_selftest"
        cmd = ["g++", "-std=gnu++20", "-O1", "-Isrc", "tests/tools/pe64_selftest.cpp",
               "src/pe64.cpp", "-o", str(selftest)]
        p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        if p.returncode != 0:
            raise RemoteError("cannot build pe64_selftest: " + p.stderr.strip())
    p = subprocess.run([str(selftest), "--dump", str(dump)], cwd=ROOT,
                       capture_output=True, text=True)
    if p.returncode != 0 or not exe.exists():
        raise RemoteError("cannot dump minimal.exe fixture: " + (p.stderr or p.stdout).strip())
    return exe


def transport_test(args: argparse.Namespace, res: Results) -> None:
    remote = Remote(args.host, args.platform, args.remote_dir,
                    args.timeout, args.verbose, args.dry_run, args.wsl_distro)
    is_windows = remote.platform == "windows"
    local_tmp = pathlib.Path(tempfile.mkdtemp(prefix="hydrogen-transport-"))
    run_dir = remote.run_dir + "/transport-test"
    try:
        remote.make_dir(run_dir)
        uploads: list[pathlib.Path] = []
        if is_windows:
            exe = pathlib.Path(args.exe) if args.exe else ensure_minimal_pe(local_tmp)
            if not exe.exists():
                res.fail("transport-test", f"executable not found: {exe}")
                return
            target_bin = local_tmp / "prog.exe"
            shutil.copyfile(exe, target_bin)
            uploads.append(target_bin)
            script = local_tmp / "run.ps1"
            script.write_text(windows_run_script(run_dir, False, False), encoding="utf-8-sig")
            uploads.append(script)
            if args.exe:
                expected_exit = args.expect_exit
                expected_out = (args.expect_out or "").encode("utf-8")
                if args.expect_out_file:
                    try:
                        expected_out = pathlib.Path(args.expect_out_file).read_bytes()
                    except OSError as e:
                        res.fail("transport-test", f"cannot read --expect-out-file: {e}")
                        return
            else:
                expected_exit, expected_out = 0, b""
            expected_err = ""
        else:
            src = local_tmp / "transport.hydro"
            src.write_text('fn main() {\n    println("transport-ok")\n}\n', encoding="utf-8")
            built, err = build_fixture(Fixture(hydro=src, suite="transport", name="transport",
                                               out_file=src.with_suffix(".out")),
                                       local_tmp, args.target)
            if built is None:
                res.fail("transport-test", "local build failed: " + err)
                return
            target_bin = local_tmp / "prog.bin"
            built.rename(target_bin)
            uploads.append(target_bin)
            expected_exit, expected_out, expected_err = 0, b"transport-ok\n", ""
        remote.upload(uploads, run_dir)
        remote.execute(run_dir, is_windows, args.timeout)
        capture = local_tmp / "capture"
        capture.mkdir()
        remote.download([run_dir + "/out.bin", run_dir + "/err.bin", run_dir + "/rc.txt"], capture)
        if args.dry_run:
            res.skip("transport-test", "dry-run")
            return
        rc = int((capture / "rc.txt").read_text(encoding="ascii", errors="replace").strip())
        out = (capture / "out.bin").read_bytes() if (capture / "out.bin").exists() else b""
        err_bytes = (capture / "err.bin").read_bytes() if (capture / "err.bin").exists() else b""
        problems = []
        if rc != expected_exit:
            problems.append(f"exit code expected {expected_exit}, got {rc}")
        if out != expected_out:
            problems.append(f"stdout expected {expected_out!r}, got {out!r}")
        if expected_err and expected_err not in err_bytes.decode("utf-8", "replace"):
            problems.append(f"stderr expected to contain {expected_err!r}, got {err_bytes!r}")
        if not problems:
            res.pass_("transport-test")
        else:
            res.fail("transport-test", "\n".join(problems))
    except RemoteError as e:
        res.fail("transport-test", str(e))
    finally:
        if args.dry_run:
            pass
        elif not args.keep:
            remote.cleanup(remote.run_dir)
        shutil.rmtree(local_tmp, ignore_errors=True)


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------


def parse_args(argv: list[str]) -> argparse.Namespace:
    ap = argparse.ArgumentParser(description="Run Hydrogen fixtures on a remote host over SSH")
    ap.add_argument("--host", default=os.environ.get("HYDROGEN_SSH_HOST", ""),
                    help="ssh host alias or user@host (default: $HYDROGEN_SSH_HOST)")
    ap.add_argument("--target", default="x86_64-windows",
                    choices=["x86_64-windows", "x86_64-linux", "aarch64-linux", "aarch64-windows"],
                    help="build target (default x86_64-windows)")
    ap.add_argument("--platform", default="auto", choices=["auto", "linux", "windows", "wsl"],
                    help="remote host platform (default: infer from --target; 'wsl' runs Linux "
                         "binaries inside a WSL distro on the Windows SSH host)")
    ap.add_argument("--wsl-distro", default=os.environ.get("HYDROGEN_WSL_DISTRO", "docker-desktop"),
                    help="WSL distro name for --platform wsl (default: docker-desktop)")
    ap.add_argument("--suite", default="x64", choices=["x64", "run", "probes", "corpus", "all"])
    ap.add_argument("--filter", default="", help="regex on fixture name")
    ap.add_argument("--exclude", default="", help="regex of fixture names to skip")
    ap.add_argument("--fixture", action="append", default=[],
                    help="run specific .hydro fixture(s) instead of a suite")
    ap.add_argument("--timeout", type=int, default=env_int("HYDROGEN_REMOTE_TIMEOUT", 60),
                    help="per-fixture remote execution timeout in seconds (default 60)")
    ap.add_argument("--remote-dir", default=None,
                    help="remote base directory (default: Linux/WSL temp dir, Windows %%USERPROFILE%%/hydrogen-remote; a stable non-Temp dir avoids AV false positives)")
    ap.add_argument("--keep", action="store_true", default=env_flag("HYDROGEN_REMOTE_KEEP"),
                    help="keep the remote run directory")
    ap.add_argument("--verbose", action="store_true", default=env_flag("HYDROGEN_REMOTE_VERBOSE"))
    ap.add_argument("--dry-run", action="store_true", help="print ssh/scp operations without running")
    ap.add_argument("--strict-build", action="store_true",
                    help="count failed builds as failures in run/probes suites too")
    ap.add_argument("--transport-test", action="store_true",
                    help="validate SSH transport + file capture (no H Windows backend needed)")
    ap.add_argument("--exe", default=None, help="with --transport-test on Windows: use this .exe")
    ap.add_argument("--expect-exit", type=int, default=0,
                    help="expected exit code for --transport-test --exe (default 0)")
    ap.add_argument("--expect-out", default=None,
                    help="expected stdout for --transport-test --exe (default empty)")
    ap.add_argument("--expect-out-file", default=None,
                    help="with --transport-test --exe: read expected stdout bytes from a "
                         "file (overrides --expect-out; useful for large outputs)")
    args = ap.parse_args(argv)
    if not args.host:
        ap.error("--host or HYDROGEN_SSH_HOST is required")
    if args.platform == "auto":
        args.platform = "windows" if args.target.endswith("windows") else "linux"
    if args.target.endswith("windows") and args.platform == "linux":
        ap.error("--target=x86_64-windows requires --platform windows")
    if args.platform == "windows" and args.target.endswith("linux"):
        ap.error("Windows remote requires a Windows target")
    if args.platform == "wsl" and args.target.endswith("windows"):
        ap.error("--platform wsl requires a Linux target")
    if not re.fullmatch(r"[A-Za-z0-9_.-]+", args.wsl_distro):
        ap.error(f"invalid --wsl-distro {args.wsl_distro!r}")
    return args


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    res = Results()
    res.strict_build = args.strict_build  # type: ignore[attr-defined]
    try:
        if args.transport_test:
            transport_test(args, res)
            return res.summary()
        if not HYDROGEN.exists():
            print(f"error: compiler not found at {HYDROGEN} (run make first)", file=sys.stderr)
            return 2
        remote = Remote(args.host, args.platform, args.remote_dir,
                        args.timeout, args.verbose, args.dry_run, args.wsl_distro)
        fixtures = discover(args)
        if not fixtures:
            print("no fixtures matched")
            return 1
        print(f"remote: {remote} target: {args.target} fixtures: {len(fixtures)} "
              f"run dir: {remote.run_dir}")
        if not args.dry_run:
            remote.make_dir(remote.run_dir)
        try:
            for fx in fixtures:
                run_fixture(res, remote, fx, args.target, args.timeout, args.keep, args.verbose)
        finally:
            if args.dry_run:
                pass
            elif args.keep:
                print(f"kept remote directory: {remote.run_dir}")
            else:
                remote.cleanup(remote.run_dir)
        return res.summary()
    except RemoteError as e:
        print(f"error: {e}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
