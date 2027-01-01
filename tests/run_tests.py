#!/usr/bin/env python3
"""End-to-end test runner for the Hydrogen compiler.

Run from anywhere: python3 tests/run_tests.py
Requires build/hydrogen (make test builds it first).

Host-architecture expectations: the native/default target is the host itself
(aarch64-linux on AArch64, x86_64-linux on x86-64), so architecture-specific
checks below are selected from platform.machine() instead of assuming AArch64:
self-contained ELF checks assert the host's e_machine, and the AAPCS64 FFI
fixture must run on AArch64 hosts but be rejected with H0802 on x86-64 hosts.
"""
from __future__ import annotations

import os
import pathlib
import platform
import shlex
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
# Keep test runs hermetic from user compiler settings (1.6.0 settings).
os.environ["HYDROGEN_CONFIG"] = os.path.join(
    tempfile.gettempdir(), f"hydrogen-test-noconfig-{os.getpid()}.toml")
for _settings_env in ("HYDROGEN_LANG", "HYDROGEN_COLOR", "HYDROGEN_DEFAULT_TARGET",
                      "HYDROGEN_MESSAGE_FORMAT", "NO_COLOR"):
    os.environ.pop(_settings_env, None)
HYDROGEN = pathlib.Path(os.environ.get("HYDROGEN_BIN") or (ROOT / "build" / "hydrogen"))
RUN_DIR = ROOT / "tests" / "run"
TEST_BLOCK_DIR = ROOT / "tests" / "test_blocks"
COMPILE_FAIL_DIR = ROOT / "tests" / "compile_fail"
CLI_DIR = ROOT / "tests" / "cli"
NATIVE_DIR = ROOT / "tests" / "native"

# e_machine of the native backend's output for the host's default target.
# The backend emits a static ELF for the host (183 = AArch64, 62 = x86-64);
# static/no-interp/execution requirements are identical on both hosts.
HOST_ELF_MACHINE = {"aarch64": 183, "x86_64": 62}

AAPCS64_HOST_ERROR = 'extern "aapcs64" ABI is not supported for the x86_64-linux target'


def host_arch() -> str:
    """Return the normalized host architecture ("aarch64" or "x86_64")."""
    machine = platform.machine().lower()
    if machine in ("amd64", "x64"):
        return "x86_64"
    if machine == "arm64":
        return "aarch64"
    return machine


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
            print("failed checks:")
            for f in self.failures:
                print(f"  - {f}")
        return 1 if self.failed else 0


def base_env() -> dict[str, str]:
    env = os.environ.copy()
    env["HYDROGEN_TEST_ENV"] = "yes"
    return env


def run_cmd(args: list[str], *, input_text: str | None = None, timeout: int = 60, cwd: str | None = None):
    return subprocess.run(
        args,
        cwd=cwd if cwd is not None else str(ROOT),
        input=input_text,
        capture_output=True,
        text=True,
        timeout=timeout,
        env=base_env(),
    )


def diff_text(expected: str, actual: str) -> str:
    el = expected.splitlines()
    al = actual.splitlines()
    lines = []
    for i in range(max(len(el), len(al))):
        e = el[i] if i < len(el) else "<missing>"
        a = al[i] if i < len(al) else "<missing>"
        if e != a:
            lines.append(f"line {i + 1}: expected {e!r}, got {a!r}")
    return "\n".join(lines[:12])


def check_host_arch_run(
    p: subprocess.CompletedProcess, stem: str
) -> tuple[bool, str] | None:
    """Return (ok, detail) for run fixtures whose result depends on the host
    architecture, or None to let the caller apply the normal golden check.

    tests/run/ffi_abi_aapcs64 is native AAPCS64 FFI: on an AArch64 Linux host
    (default target aarch64-linux) it builds and prints the .out golden.  On an
    x86-64 Linux host the default target is x86_64-linux, whose backend only
    lowers SysV/extern "C" FFI, so the compiler must reject the program with
    H0802 before running it.  Both expectations keep the check count stable.
    """
    if stem != "ffi_abi_aapcs64":
        return None
    if host_arch() == "x86_64":
        ok = (
            p.returncode != 0
            and p.stdout == ""
            and "H0802" in p.stderr
            and AAPCS64_HOST_ERROR in p.stderr
        )
        return ok, f"exit={p.returncode}\nstdout={p.stdout!r}\nstderr={p.stderr!r}"
    return None


def test_run_files(res: Results) -> None:
    for hy in sorted(RUN_DIR.glob("*.hydro")):
        base = hy.with_suffix("")
        name = f"run/{hy.name}"
        out_file = base.with_suffix(".out")
        if not out_file.exists():
            res.check(name, False, f"missing expected output file {out_file}")
            continue
        expected_out = out_file.read_text()
        expected_exit = 0
        if base.with_suffix(".exit").exists():
            expected_exit = int(base.with_suffix(".exit").read_text().strip())
        args = [str(HYDROGEN), "run", str(hy)]
        extra_flags: list[str] = []
        if base.with_suffix(".flags").exists():
            extra_flags = shlex.split(base.with_suffix(".flags").read_text())
        if base.with_suffix(".args").exists():
            prog_args = shlex.split(base.with_suffix(".args").read_text())
            if prog_args:
                args += extra_flags + ["--"] + prog_args
            else:
                args += extra_flags
        else:
            args += extra_flags
        input_text = None
        if base.with_suffix(".in").exists():
            input_text = base.with_suffix(".in").read_text()
        try:
            p = run_cmd(args, input_text=input_text)
        except subprocess.TimeoutExpired:
            res.check(name, False, "timed out")
            continue
        arch_result = check_host_arch_run(p, hy.stem)
        if arch_result is not None:
            res.check(name, arch_result[0], arch_result[1])
            continue
        detail = ""
        ok = True
        if p.returncode != expected_exit:
            ok = False
            detail += f"exit code expected {expected_exit}, got {p.returncode}\n"
        if p.stdout != expected_out:
            ok = False
            detail += "stdout differs:\n" + diff_text(expected_out, p.stdout) + "\n"
        err_file = base.with_suffix(".err")
        if err_file.exists():
            want = err_file.read_text().strip()
            if want not in p.stderr:
                ok = False
                detail += f"stderr should contain {want!r}, got {p.stderr!r}\n"
        elif p.stderr.strip():
            ok = False
            detail += f"unexpected stderr: {p.stderr!r}\n"
        res.check(name, ok, detail)


def test_test_blocks(res: Results) -> None:
    files = sorted(TEST_BLOCK_DIR.glob("*.hydro"))
    if not files:
        res.check("test_blocks", False, "no test-block files found")
        return
    for hy in files:
        name = f"test/{hy.name}"
        try:
            p = run_cmd([str(HYDROGEN), "test", str(hy)])
        except subprocess.TimeoutExpired:
            res.check(name, False, "timed out")
            continue
        ok = p.returncode == 0 and "0 failed" in p.stdout and "all test files passed" in p.stdout
        detail = ""
        if not ok:
            detail = f"exit={p.returncode}\nstdout:\n{p.stdout}\nstderr:\n{p.stderr}"
        res.check(name, ok, detail)


def test_compile_fail(res: Results) -> None:
    for hy in sorted(COMPILE_FAIL_DIR.glob("*.hydro")):
        name = f"compile_fail/{hy.name}"
        err_file = hy.with_suffix(".err")
        if not err_file.exists():
            res.check(name, False, f"missing {err_file}")
            continue
        want = err_file.read_text().strip()
        try:
            p = run_cmd([str(HYDROGEN), "check", str(hy)])
        except subprocess.TimeoutExpired:
            res.check(name, False, "timed out")
            continue
        combined = p.stdout + p.stderr
        ok = p.returncode != 0 and want in combined
        detail = ""
        if not ok:
            detail = f"exit={p.returncode}, expected substring {want!r}\n{combined}"
        res.check(name, ok, detail)


def test_cli(res: Results) -> None:
    cli_build = ROOT / ".hydrogen" / "cli"
    cli_build.mkdir(parents=True, exist_ok=True)

    p = run_cmd([str(HYDROGEN), "version"])
    res.check("cli/version", p.returncode == 0 and p.stdout.startswith("Hydrogen (H)"), p.stdout + p.stderr)

    p = run_cmd([str(HYDROGEN), "help"])
    res.check("cli/help", p.returncode == 0 and "Usage:" in p.stdout, p.stdout + p.stderr)

    # build + execute
    binary = cli_build / "basic_bin"
    p = run_cmd([str(HYDROGEN), "build", str(RUN_DIR / "basic.hydro"), "-o", str(binary), "--release"])
    ok = p.returncode == 0 and binary.exists()
    detail = p.stdout + p.stderr
    if ok:
        q = run_cmd([str(binary)])
        expected = (RUN_DIR / "basic.out").read_text()
        ok = q.returncode == 0 and q.stdout == expected
        if not ok:
            detail += f"\nbinary exit={q.returncode}\n" + diff_text(expected, q.stdout)
    res.check("cli/build_and_execute", ok, detail)

    # C++ backend / --emit-cpp removed
    p = run_cmd([str(HYDROGEN), "build", str(RUN_DIR / "basic.hydro"), "--emit-cpp"])
    res.check(
        "cli/emit_cpp_removed",
        p.returncode != 0 and "removed" in p.stderr and "C++ backend" in p.stderr,
        (p.stdout[:200] + p.stderr),
    )

    # check
    p = run_cmd([str(HYDROGEN), "check", str(RUN_DIR / "basic.hydro")])
    res.check("cli/check_ok", p.returncode == 0 and p.stdout.startswith("ok:"), p.stdout + p.stderr)

    # compile error
    p = run_cmd([str(HYDROGEN), "check", str(COMPILE_FAIL_DIR / "type_mismatch.hydro")])
    res.check(
        "cli/check_error",
        p.returncode != 0 and "expected Int, found String" in p.stderr,
        p.stdout + p.stderr,
    )

    # no main
    p = run_cmd([str(HYDROGEN), "build", str(CLI_DIR / "no_main.hydro"), "-o", str(cli_build / "no_main")])
    res.check(
        "cli/no_main",
        p.returncode != 0 and "no main function found" in p.stderr,
        p.stdout + p.stderr,
    )

    # test directory mode
    p = run_cmd([str(HYDROGEN), "test", str(TEST_BLOCK_DIR)])
    res.check(
        "cli/test_directory",
        p.returncode == 0 and "all test files passed" in p.stdout and "0 failed" in p.stdout,
        p.stdout + p.stderr,
    )

    # run with program arguments and stdin
    p = run_cmd(
        [str(HYDROGEN), "run", str(RUN_DIR / "io.hydro"), "--", "foo", "bar"],
        input_text=(RUN_DIR / "io.in").read_text(),
    )
    expected = (RUN_DIR / "io.out").read_text()
    res.check("cli/run_io", p.returncode == 0 and p.stdout == expected, p.stdout + p.stderr)

    # missing input
    p = run_cmd([str(HYDROGEN), "run", str(CLI_DIR / "does_not_exist.hydro")])
    res.check("cli/missing_file", p.returncode != 0 and "file not found" in p.stderr, p.stdout + p.stderr)

    # import failure
    bad_import = cli_build / "bad_import.hydro"
    bad_import.write_text('import "definitely_missing_module.hydro"\nfn main() {}\n')
    p = run_cmd([str(HYDROGEN), "check", str(bad_import)])
    res.check(
        "cli/missing_import",
        p.returncode != 0 and "cannot resolve import" in p.stderr,
        p.stdout + p.stderr,
    )


def _git(cwd: pathlib.Path, *args: str) -> subprocess.CompletedProcess:
    return subprocess.run(
        ["git", *args],
        cwd=str(cwd),
        capture_output=True,
        text=True,
        env={**base_env(), "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@example.com",
             "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@example.com"},
    )


def test_projects(res: Results) -> None:
    base = ROOT / ".hydrogen" / "test_projects"
    if base.exists():
        import shutil
        shutil.rmtree(base)
    base.mkdir(parents=True, exist_ok=True)
    hy = str(HYDROGEN)

    # new + project-aware run/build/test
    p = run_cmd([hy, "new", "demo"], cwd=str(base))
    demo = base / "demo"
    res.check(
        "project/new",
        p.returncode == 0
        and (demo / "hydrogen.toml").exists()
        and (demo / "src" / "main.hydro").exists()
        and (demo / "tests" / "test_blocks" / "basic.hydro").exists(),
        p.stdout + p.stderr,
    )
    p = run_cmd([hy, "run"], cwd=str(demo))
    res.check(
        "project/run",
        p.returncode == 0 and p.stdout.strip() == "Hello from demo!",
        f"exit={p.returncode}\n{p.stdout}\n{p.stderr}",
    )
    p = run_cmd([hy, "build", "--release"], cwd=str(demo))
    binary = demo / "target" / "demo"
    ok = p.returncode == 0 and binary.exists()
    detail = p.stdout + p.stderr
    if ok:
        q = subprocess.run([str(binary)], capture_output=True, text=True)
        ok = q.returncode == 0 and q.stdout.strip() == "Hello from demo!"
        detail += q.stdout + q.stderr
    res.check("project/build", ok, detail)
    p = run_cmd([hy, "test"], cwd=str(demo))
    res.check(
        "project/test",
        p.returncode == 0 and "all test files passed" in p.stdout and "0 failed" in p.stdout,
        p.stdout + p.stderr,
    )

    # init in an existing directory
    initdir = base / "initdir"
    initdir.mkdir()
    p = run_cmd([hy, "init"], cwd=str(initdir))
    res.check(
        "project/init",
        p.returncode == 0 and (initdir / "hydrogen.toml").exists() and (initdir / "src" / "main.hydro").exists(),
        p.stdout + p.stderr,
    )

    # path dependency with version requirement + lockfile
    util = base / "util"
    (util / "src").mkdir(parents=True)
    (util / "hydrogen.toml").write_text(
        '[package]\nname = "util"\nversion = "0.3.0"\nentry = "src/main.hydro"\n'
    )
    (util / "src" / "util.hydro").write_text('fn greet(name: String) -> String { "Hi, " + name }\n')
    (util / "src" / "main.hydro").write_text('fn main() { println("util") }\n')
    app = base / "app"
    (app / "src").mkdir(parents=True)
    (app / "hydrogen.toml").write_text(
        '[package]\nname = "app"\nversion = "0.1.0"\nentry = "src/main.hydro"\n\n'
        '[dependencies]\nutil = { path = "../util", version = "^0.3.0" }\n'
    )
    (app / "src" / "main.hydro").write_text(
        'import "util.hydro"\nfn main() { println(greet("Hydrogen")) }\n'
    )
    p = run_cmd([hy, "run"], cwd=str(app))
    lock = app / "hydrogen.lock"
    res.check(
        "project/path_dependency",
        p.returncode == 0 and p.stdout.strip() == "Hi, Hydrogen" and lock.exists()
        and 'source = "path:../util"' in lock.read_text() and 'version = "0.3.0"' in lock.read_text(),
        f"exit={p.returncode}\n{p.stdout}\n{p.stderr}",
    )

    # version mismatch is rejected
    (app / "hydrogen.toml").write_text(
        '[package]\nname = "app"\nversion = "0.1.0"\nentry = "src/main.hydro"\n\n'
        '[dependencies]\nutil = { path = "../util", version = "^0.4.0" }\n'
    )
    p = run_cmd([hy, "run"], cwd=str(app))
    res.check(
        "project/version_mismatch",
        p.returncode != 0 and "does not satisfy" in p.stderr,
        p.stdout + p.stderr,
    )

    # git dependency + cached rebuild
    if subprocess.run(["git", "--version"], capture_output=True).returncode == 0:
        glib = base / "gitlib"
        (glib / "src").mkdir(parents=True)
        (glib / "hydrogen.toml").write_text(
            '[package]\nname = "gitlib"\nversion = "0.9.3"\nentry = "src/main.hydro"\n'
        )
        (glib / "src" / "gitlib.hydro").write_text("fn answer() -> Int { 42 }\n")
        (glib / "src" / "main.hydro").write_text('fn main() { println("{}", answer()) }\n')
        _git(glib, "init", "-q")
        _git(glib, "add", "-A")
        _git(glib, "commit", "-q", "-m", "init")
        _git(glib, "branch", "-M", "main")
        gapp = base / "gitapp"
        (gapp / "src").mkdir(parents=True)
        (gapp / "hydrogen.toml").write_text(
            '[package]\nname = "gitapp"\nversion = "0.1.0"\nentry = "src/main.hydro"\n\n'
            '[dependencies]\ngitlib = { git = "' + str(glib) + '", rev = "main", version = "^0.9.0" }\n'
        )
        (gapp / "src" / "main.hydro").write_text(
            'import "gitlib.hydro"\nfn main() { println("{}", answer()) }\n'
        )
        p = run_cmd([hy, "run"], cwd=str(gapp), timeout=120)
        glock = gapp / "hydrogen.lock"
        ok = p.returncode == 0 and p.stdout.strip() == "42" and glock.exists()
        detail = f"exit={p.returncode}\n{p.stdout}\n{p.stderr}"
        if ok:
            text = glock.read_text()
            ok = 'source = "git:' in text and "commit = " in text and 'rev = "main"' in text
        if ok:
            p2 = run_cmd([hy, "run"], cwd=str(gapp), timeout=120)
            ok = p2.returncode == 0 and p2.stdout.strip() == "42"
            detail += p2.stdout + p2.stderr
        res.check("project/git_dependency", ok, detail)
    else:
        print("SKIP  project/git_dependency (git not available)")


def elf_info(path: pathlib.Path) -> dict | None:
    """Minimal ELF64 reader for verifying native backend output."""
    try:
        data = path.read_bytes()
    except OSError:
        return None
    if len(data) < 64 or data[:4] != b"\x7fELF" or data[4] != 2:
        return None
    e_machine = int.from_bytes(data[18:20], "little")
    e_phoff = int.from_bytes(data[32:40], "little")
    e_phentsize = int.from_bytes(data[54:56], "little")
    e_phnum = int.from_bytes(data[56:58], "little")
    has_interp = False
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        if off + 4 > len(data):
            break
        if int.from_bytes(data[off:off + 4], "little") == 3:  # PT_INTERP
            has_interp = True
    return {"machine": e_machine, "interp": has_interp, "size": len(data)}


def test_native(res: Results) -> None:
    hy = str(HYDROGEN)
    expected_machine = HOST_ELF_MACHINE.get(host_arch())
    for hy_file in sorted(NATIVE_DIR.glob("*.hydro")):
        base = hy_file.with_suffix("")
        name = f"native/{hy_file.name}"
        out_file = base.with_suffix(".out")
        if not out_file.exists():
            res.check(name, False, f"missing expected output file {out_file}")
            continue
        expected_out = out_file.read_text()
        expected_exit = 0
        if base.with_suffix(".exit").exists():
            expected_exit = int(base.with_suffix(".exit").read_text().strip())
        args = [hy, "run", str(hy_file), "--backend=native"]
        if base.with_suffix(".flags").exists():
            args += shlex.split(base.with_suffix(".flags").read_text())
        if base.with_suffix(".args").exists():
            prog_args = shlex.split(base.with_suffix(".args").read_text())
            if prog_args:
                args += ["--"] + prog_args
        input_text = None
        if base.with_suffix(".in").exists():
            input_text = base.with_suffix(".in").read_text()
        try:
            p = run_cmd(args, input_text=input_text)
        except subprocess.TimeoutExpired:
            res.check(name, False, "timed out")
            continue
        detail = ""
        ok = True
        if p.returncode != expected_exit:
            ok = False
            detail += f"exit code expected {expected_exit}, got {p.returncode}\n"
        if p.stdout != expected_out:
            ok = False
            detail += "stdout differs:\n" + diff_text(expected_out, p.stdout) + "\n"
        err_file = base.with_suffix(".err")
        if err_file.exists():
            want = err_file.read_text().strip()
            if want not in p.stderr:
                ok = False
                detail += f"stderr should contain {want!r}, got {p.stderr!r}\n"
        elif p.stderr.strip():
            ok = False
            detail += f"unexpected stderr: {p.stderr!r}\n"
        res.check(name, ok, detail)

    # Self-contained native executable: build with no PATH/CXX and verify ELF.
    outdir = ROOT / ".hydrogen" / "native_checks"
    outdir.mkdir(parents=True, exist_ok=True)
    fizz = ROOT / "examples" / "fizzbuzz.hydro"
    expected = run_cmd([hy, "run", str(fizz)]).stdout
    binp = outdir / "fizzbuzz_native"
    env = {k: v for k, v in os.environ.items() if k not in ("PATH", "CXX")}
    env["PATH"] = "/nonexistent"
    env["CXX"] = "/nonexistent/cxx"
    p = subprocess.run(
        [hy, "build", str(fizz), "--backend=native", "-o", str(binp)],
        cwd=str(ROOT), env=env, capture_output=True, text=True,
    )
    info = elf_info(binp)
    ok = (
        p.returncode == 0
        and info is not None
        and expected_machine is not None
        and info["machine"] == expected_machine
        and not info["interp"]
    )
    detail = (
        f"exit={p.returncode}\n{p.stdout}\n{p.stderr}\nelf={info}\n"
        f"expected e_machine={expected_machine} for host {host_arch()}"
    )
    if ok:
        q = subprocess.run([str(binp)], capture_output=True, text=True, env=env)
        ok = q.returncode == 0 and q.stdout == expected
        if not ok:
            detail += f"run exit={q.returncode}, out matches={q.stdout == expected}"
    res.check("native/self_contained_elf", ok, detail)

    # Default backend is the native backend: no --backend flag, no PATH/CXX,
    # still produces a static self-contained ELF.
    def_bin = outdir / "default_native"
    p = subprocess.run(
        [hy, "build", str(fizz), "-o", str(def_bin)],
        cwd=str(ROOT), env=env, capture_output=True, text=True,
    )
    info = elf_info(def_bin)
    ok = (
        p.returncode == 0
        and info is not None
        and expected_machine is not None
        and info["machine"] == expected_machine
        and not info["interp"]
    )
    detail = (
        f"exit={p.returncode}\n{p.stdout}\n{p.stderr}\nelf={info}\n"
        f"expected e_machine={expected_machine} for host {host_arch()}"
    )
    if ok:
        q = subprocess.run([str(def_bin)], capture_output=True, text=True, env=env)
        ok = q.returncode == 0 and q.stdout == expected
        if not ok:
            detail += f"\nrun exit={q.returncode}, out matches={q.stdout == expected}"
    res.check("native/default_backend_self_contained", ok, detail)

    # Removed C++ backend / auto fallback flags are rejected explicitly.
    p = run_cmd([hy, "build", str(fizz), "--backend=cpp", "-o", str(outdir / "rejected")])
    res.check(
        "native/removed_backend_rejected",
        p.returncode != 0 and "C++ backend" in p.stderr and "removed" in p.stderr,
        p.stdout + p.stderr,
    )

    # More than 8 parameters is supported by the native backend (stack-passed
    # excess arguments) and must not fall back anywhere.
    fb = outdir / "many_params.hydro"
    fb.write_text(
        'fn add9(a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int, i: Int) -> Int {\n'
        '    a + b + c + d + e + f + g + h + i\n'
        '}\n'
        'fn main() {\n    println("{}", add9(1, 2, 3, 4, 5, 6, 7, 8, 9))\n}\n'
    )
    fb_bin = outdir / "many_params_bin"
    p = run_cmd([hy, "build", str(fb), "--backend=native", "-o", str(fb_bin)])
    ok = p.returncode == 0 and fb_bin.exists()
    detail = p.stdout + p.stderr
    if ok:
        q = subprocess.run([str(fb_bin)], capture_output=True, text=True)
        ok = q.returncode == 0 and q.stdout == "45\n"
        detail += q.stdout + q.stderr
    res.check("native/many_params_supported", ok, detail)


NATIVE_UNSUPPORTED_RUN: set[str] = set()

NATIVE_UNSUPPORTED_PROBES: set[str] = set()


def test_native_run_parity(res: Results) -> None:
    """Run every core-language run test through the self-written native backend
    and require the same stdout/exit code/stderr as the reference backend."""
    hy = str(HYDROGEN)
    for hy_file in sorted(RUN_DIR.glob("*.hydro")):
        if hy_file.stem in NATIVE_UNSUPPORTED_RUN:
            continue
        base = hy_file.with_suffix("")
        name = f"native_run/{hy_file.stem}"
        out_file = base.with_suffix(".out")
        if not out_file.exists():
            res.check(name, False, f"missing {out_file}")
            continue
        expected_out = out_file.read_text()
        expected_exit = 0
        if base.with_suffix(".exit").exists():
            expected_exit = int(base.with_suffix(".exit").read_text().strip())
        args = [hy, "run", str(hy_file), "--backend=native"]
        if base.with_suffix(".flags").exists():
            args += shlex.split(base.with_suffix(".flags").read_text())
        if base.with_suffix(".args").exists():
            prog_args = shlex.split(base.with_suffix(".args").read_text())
            if prog_args:
                args += ["--"] + prog_args
        input_text = None
        if base.with_suffix(".in").exists():
            input_text = base.with_suffix(".in").read_text()
        try:
            p = run_cmd(args, input_text=input_text, timeout=60)
        except subprocess.TimeoutExpired:
            res.check(name, False, "timed out")
            continue
        arch_result = check_host_arch_run(p, hy_file.stem)
        if arch_result is not None:
            res.check(name, arch_result[0], arch_result[1])
            continue
        ok = True
        detail = ""
        if p.returncode != expected_exit:
            ok = False
            detail += f"exit code expected {expected_exit}, got {p.returncode}\n"
        if p.stdout != expected_out:
            ok = False
            detail += "stdout differs:\n" + diff_text(expected_out, p.stdout) + "\n"
        err_file = base.with_suffix(".err")
        if err_file.exists():
            if err_file.read_text().strip() not in p.stderr:
                ok = False
                detail += f"stderr should contain {err_file.read_text().strip()!r}, got {p.stderr!r}\n"
        elif p.stderr.strip():
            ok = False
            detail += f"unexpected stderr: {p.stderr!r}\n"
        res.check(name, ok, detail)


def test_native_probes(res: Results) -> None:
    """Differential probes under tests/native_probes: each .hydro has a reference
    .out produced by the C++ backend; run it natively and compare."""
    hy = str(HYDROGEN)
    probe_dir = ROOT / "tests" / "native_probes"
    if not probe_dir.is_dir():
        return
    # runtime_io_edges needs an executable text script without a shebang so
    # execve() fails with ENOEXEC and the /bin/sh fallback is exercised.
    io_cwd = ROOT / ".hydrogen" / "native_probe_io"
    io_cwd.mkdir(parents=True, exist_ok=True)
    noexec = io_cwd / "noexec_fixture"
    noexec.write_text('echo noexec_fallback "$@"\n')
    noexec.chmod(0o755)
    for hy_file in sorted(probe_dir.glob("*.hydro")):
        if hy_file.stem in NATIVE_UNSUPPORTED_PROBES:
            continue
        base = hy_file.with_suffix("")
        out_file = base.with_suffix(".out")
        if not out_file.exists():
            continue
        name = f"native_probe/{hy_file.stem}"
        expected_out = out_file.read_text()
        expected_exit = 0
        if base.with_suffix(".exit").exists():
            expected_exit = int(base.with_suffix(".exit").read_text().strip())
        args = [hy, "run", str(hy_file), "--backend=native"]
        if base.with_suffix(".args").exists():
            prog_args = shlex.split(base.with_suffix(".args").read_text())
            if prog_args:
                args += ["--"] + prog_args
        input_text = base.with_suffix(".in").read_text() if base.with_suffix(".in").exists() else None
        cwd = str(io_cwd) if hy_file.stem == "runtime_io_edges" else None
        try:
            p = run_cmd(args, input_text=input_text, timeout=60, cwd=cwd)
        except subprocess.TimeoutExpired:
            res.check(name, False, "timed out")
            continue
        ok = True
        detail = ""
        if p.returncode != expected_exit:
            ok = False
            detail += f"exit code expected {expected_exit}, got {p.returncode}\n"
        if p.stdout != expected_out:
            ok = False
            detail += "stdout differs:\n" + diff_text(expected_out, p.stdout) + "\n"
        err_file = base.with_suffix(".err")
        if err_file.exists():
            if err_file.read_text().strip() not in p.stderr:
                ok = False
                detail += f"stderr should contain {err_file.read_text().strip()!r}, got {p.stderr!r}\n"
        res.check(name, ok, detail)


def test_native_test_mode(res: Results) -> None:
    """`hydrogen test` must work with the self-written native backend: test
    blocks run in worker threads so a failing assert/panic is reported per
    test without killing the runner."""
    hy = str(HYDROGEN)
    core = TEST_BLOCK_DIR / "core.hydro"
    p = run_cmd([hy, "test", str(core), "--backend=native"], timeout=60)
    ok = (
        p.returncode == 0
        and "test addition ... ok" in p.stdout
        and "4 passed, 0 failed" in p.stdout
        and "all test files passed" in p.stdout
    )
    res.check("native_test/test_blocks", ok, f"exit={p.returncode}\nstdout:\n{p.stdout}\nstderr:\n{p.stderr}")

    p_dir = run_cmd([hy, "test", str(TEST_BLOCK_DIR), "--backend=native"], timeout=60)
    ok_dir = (
        p_dir.returncode == 0
        and "no tests found" in p_dir.stdout
        and "all test files passed" in p_dir.stdout
    )
    res.check(
        "native_test/directory",
        ok_dir,
        f"exit={p_dir.returncode}\nstdout:\n{p_dir.stdout}\nstderr:\n{p_dir.stderr}",
    )

    fail_file = ROOT / ".hydrogen" / "native_test_fail.hydro"
    fail_file.parent.mkdir(parents=True, exist_ok=True)
    fail_file.write_text('test "bad" {\n    assert(false)\n}\n\ntest "good" {\n    assert(true)\n}\n')
    p_fail = run_cmd([hy, "test", str(fail_file), "--backend=native"], timeout=60)
    ok_fail = (
        p_fail.returncode != 0
        and "test good ... ok" in p_fail.stdout
        and "1 passed, 1 failed" in p_fail.stdout
        and "test bad ... FAILED:" in p_fail.stderr
        and "assertion failed" in p_fail.stderr
    )
    res.check(
        "native_test/failure_capture",
        ok_fail,
        f"exit={p_fail.returncode}\nstdout:\n{p_fail.stdout}\nstderr:\n{p_fail.stderr}",
    )


def test_fmt(res: Results) -> None:
    import shutil

    hy = str(HYDROGEN)
    fdir = ROOT / "tests" / "fmt"
    messy = (fdir / "messy.input.txt").read_text()
    expected = (fdir / "messy.expected.txt").read_text()
    work = ROOT / ".hydrogen" / "fmt_checks"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True, exist_ok=True)

    target = work / "messy.hydro"
    target.write_text(messy)
    p = run_cmd([hy, "fmt", str(target)])
    res.check(
        "fmt/formats",
        p.returncode == 0 and target.read_text() == expected,
        f"exit={p.returncode}\n{p.stdout}\n{p.stderr}\n--- got ---\n{target.read_text()}",
    )
    p = run_cmd([hy, "fmt", "--check", str(target)])
    res.check(
        "fmt/check_clean",
        p.returncode == 0 and "formatted" in p.stdout,
        p.stdout + p.stderr,
    )
    p = run_cmd([hy, "fmt", str(target)])
    res.check(
        "fmt/idempotent",
        p.returncode == 0 and target.read_text() == expected,
        p.stdout + p.stderr,
    )

    dirty = work / "dirty.hydro"
    dirty.write_text(messy)
    p = run_cmd([hy, "fmt", "--check", str(dirty)])
    res.check(
        "fmt/check_dirty",
        p.returncode != 0 and "would reformat" in p.stdout and dirty.read_text() == messy,
        p.stdout + p.stderr,
    )

    proj = work / "proj"
    (proj / "src").mkdir(parents=True)
    (proj / "hydrogen.toml").write_text(
        '[package]\nname = "fmtproj"\nversion = "0.1.0"\nentry = "src/main.hydro"\n'
    )
    (proj / "src" / "main.hydro").write_text('fn main(){\nprintln("hi")\n}\n')
    p = run_cmd([hy, "fmt", "--quiet"], cwd=str(proj))
    formatted = (proj / "src" / "main.hydro").read_text()
    ok = p.returncode == 0 and formatted == 'fn main() {\n    println("hi")\n}\n'
    q = run_cmd([hy, "fmt", "--check"], cwd=str(proj))
    res.check(
        "fmt/project_default",
        ok and q.returncode == 0,
        f"{p.stdout}{p.stderr}{q.stdout}{q.stderr}\n--- got ---\n{formatted}",
    )

    bad = work / "bad.hydro"
    bad.write_text("fn main( {\n")
    p = run_cmd([hy, "fmt", str(bad)])
    res.check(
        "fmt/syntax_error",
        p.returncode != 0 and "error:" in p.stderr and bad.read_text() == "fn main( {\n",
        p.stdout + p.stderr,
    )

    p = run_cmd([hy, "fmt", "--check", str(ROOT / "examples")])
    res.check("fmt/examples_clean", p.returncode == 0, p.stdout + p.stderr)

    p = run_cmd([hy, "fmt", "--check"], cwd=str(ROOT))
    res.check("fmt/repo_clean", p.returncode == 0, p.stdout + p.stderr)


def _free_port() -> int:
    import socket
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def _http_exchange(server_bin: pathlib.Path, port: int, request: bytes, timeout: float = 15.0):
    """Start a --once server binary, retry connecting until it is up, send request."""
    import socket
    import time
    proc = subprocess.Popen(
        [str(server_bin), str(port), "--once"],
        cwd=str(ROOT), stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
    )
    data = b""
    deadline = time.time() + timeout
    last_err = None
    while time.time() < deadline:
        try:
            s = socket.create_connection(("127.0.0.1", port), timeout=2)
            s.sendall(request)
            while True:
                chunk = s.recv(4096)
                if not chunk:
                    break
                data += chunk
            s.close()
            last_err = None
            break
        except OSError as e:
            last_err = e
            time.sleep(0.05)
    try:
        out, err = proc.communicate(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
        out, err = proc.communicate()
    return data, proc.returncode, out, err, last_err


def test_http(res: Results) -> None:
    hy = str(HYDROGEN)
    outdir = ROOT / ".hydrogen" / "http_checks"
    outdir.mkdir(parents=True, exist_ok=True)
    srv = outdir / "http_server"
    cli = outdir / "http_client"
    p1 = run_cmd([hy, "build", str(ROOT / "examples" / "http_server.hydro"), "-o", str(srv)])
    p2 = run_cmd([hy, "build", str(ROOT / "examples" / "http_client.hydro"), "-o", str(cli)])
    if p1.returncode != 0 or p2.returncode != 0:
        res.check("http/build_examples", False, p1.stdout + p1.stderr + p2.stdout + p2.stderr)
        return
    res.check("http/build_examples", True)

    port = _free_port()
    data, rc, out, err, last_err = _http_exchange(
        srv, port, b"GET /health HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
    text = data.decode(errors="replace")
    ok = (
        rc == 0 and last_err is None and "200 OK" in text and '{"status":"ok"}' in text
        and "listening on http://127.0.0.1:" in out
    )
    res.check("http/health", ok, f"rc={rc} err={last_err}\n{text}\nstdout={out!r}\nstderr={err!r}")

    port = _free_port()
    data, rc, out, err, last_err = _http_exchange(
        srv, port, b"GET /missing HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
    text = data.decode(errors="replace")
    res.check(
        "http/not_found",
        rc == 0 and last_err is None and "404 Not Found" in text and '"not found"' in text,
        f"rc={rc} err={last_err}\n{text}\nstdout={out!r}\nstderr={err!r}",
    )

    # Client example against the server example.
    port = _free_port()
    proc = subprocess.Popen(
        [str(srv), str(port), "--once"],
        cwd=str(ROOT), stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
    )
    client_out = ""
    client_ok = False
    for _ in range(100):
        q = subprocess.run([str(cli), "127.0.0.1", str(port), "/"],
                           capture_output=True, text=True, timeout=10)
        if q.returncode == 0 and "HTTP/1.1 200 OK" in q.stdout:
            client_out = q.stdout
            client_ok = True
            break
        time.sleep(0.05)
    try:
        srv_out, srv_err = proc.communicate(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
        srv_out, srv_err = proc.communicate()
    res.check(
        "http/client_example",
        client_ok and '"message":"hello from H"' in client_out and proc.returncode == 0,
        f"client_out={client_out!r}\nserver_rc={proc.returncode}\n{srv_out}\n{srv_err}",
    )


def test_lsp(res: Results) -> None:
    import json as _json
    import select
    import time

    hy = str(HYDROGEN)
    messy = (ROOT / "tests" / "fmt" / "messy.input.txt").read_text()
    expected_fmt = (ROOT / "tests" / "fmt" / "messy.expected.txt").read_text()
    proc = subprocess.Popen(
        [hy, "lsp"],
        cwd=str(ROOT),
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        bufsize=0,
    )
    inbuf = b""

    def send(msg) -> None:
        body = _json.dumps(msg).encode()
        proc.stdin.write(b"Content-Length: " + str(len(body)).encode() + b"\r\n\r\n" + body)
        proc.stdin.flush()

    def read_msg():
        nonlocal inbuf
        deadline = time.time() + 15
        while b"\r\n\r\n" not in inbuf:
            remain = max(0.0, deadline - time.time())
            r, _, _ = select.select([proc.stdout], [], [], remain)
            if not r:
                raise TimeoutError("LSP headers timed out")
            chunk = os.read(proc.stdout.fileno(), 65536)
            if not chunk:
                raise EOFError("LSP server closed stdout")
            inbuf += chunk
        head, inbuf = inbuf.split(b"\r\n\r\n", 1)
        length = None
        for line in head.split(b"\r\n"):
            if line.lower().startswith(b"content-length:"):
                length = int(line.split(b":", 1)[1].strip())
        if length is None:
            raise ValueError(f"missing Content-Length in {head!r}")
        while len(inbuf) < length:
            remain = max(0.0, deadline - time.time())
            r, _, _ = select.select([proc.stdout], [], [], remain)
            if not r:
                raise TimeoutError("LSP body timed out")
            chunk = os.read(proc.stdout.fileno(), 65536)
            if not chunk:
                raise EOFError("LSP server closed stdout")
            inbuf += chunk
        body, inbuf = inbuf[:length], inbuf[length:]
        return _json.loads(body)

    try:
        uri = "file://" + str(ROOT / "tests" / "fmt" / "messy.hydro")
        send({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
        init = read_msg()
        caps = init.get("result", {}).get("capabilities", {})
        res.check(
            "lsp/initialize",
            caps.get("documentFormattingProvider") is True
            and caps.get("hoverProvider") is True
            and caps.get("definitionProvider") is True
            and caps.get("completionProvider", {}).get("resolveProvider") is False
            and caps.get("documentSymbolProvider") is True
            and caps.get("renameProvider", {}).get("prepareProvider") is True,
            _json.dumps(init),
        )
        send({"jsonrpc": "2.0", "method": "initialized", "params": {}})
        send({
            "jsonrpc": "2.0", "method": "textDocument/didOpen",
            "params": {"textDocument": {"uri": uri, "languageId": "hydrogen",
                                        "version": 1, "text": messy}},
        })
        diag = read_msg()
        res.check(
            "lsp/diagnostics_clean",
            diag.get("method") == "textDocument/publishDiagnostics"
            and diag.get("params", {}).get("diagnostics") == [],
            _json.dumps(diag),
        )

        send({
            "jsonrpc": "2.0", "id": 2, "method": "textDocument/hover",
            "params": {"textDocument": {"uri": uri}, "position": {"line": 7, "character": 12}},
        })
        h = read_msg()
        hover_val = h.get("result", {}).get("contents", {}).get("value", "")
        res.check("lsp/hover_call", "add: fn(Int, Int) -> Int" in hover_val, _json.dumps(h))

        send({
            "jsonrpc": "2.0", "id": 3, "method": "textDocument/hover",
            "params": {"textDocument": {"uri": uri}, "position": {"line": 7, "character": 14}},
        })
        h = read_msg()
        hover_val = h.get("result", {}).get("contents", {}).get("value", "")
        res.check("lsp/hover_local", "x: Int" in hover_val, _json.dumps(h))

        send({
            "jsonrpc": "2.0", "id": 4, "method": "textDocument/definition",
            "params": {"textDocument": {"uri": uri}, "position": {"line": 7, "character": 12}},
        })
        d = read_msg()
        rng = d.get("result", {}).get("range", {})
        res.check(
            "lsp/definition",
            d.get("result", {}).get("uri", "").endswith("/tests/fmt/messy.hydro")
            and rng.get("start", {}).get("line") == 1
            and rng.get("start", {}).get("character") == 3,
            _json.dumps(d),
        )

        send({
            "jsonrpc": "2.0", "id": 5, "method": "textDocument/formatting",
            "params": {"textDocument": {"uri": uri}, "options": {"tabSize": 4, "insertSpaces": True}},
        })
        fm = read_msg()
        edits = fm.get("result")
        res.check(
            "lsp/formatting",
            isinstance(edits, list) and len(edits) == 1 and edits[0].get("newText") == expected_fmt,
            _json.dumps(fm)[:400],
        )

        send({
            "jsonrpc": "2.0", "id": 50, "method": "textDocument/completion",
            "params": {"textDocument": {"uri": uri}, "position": {"line": 8, "character": 9}},
        })
        comp = read_msg()
        items = comp.get("result") or []
        total_items = [it for it in items if it.get("label") == "total"]
        res.check(
            "lsp/completion_local",
            len(total_items) == 1 and total_items[0].get("kind") == 6
            and total_items[0].get("detail") == "Int"
            and all(it.get("label", "").startswith("tot") for it in items),
            _json.dumps(comp)[:500],
        )
        send({
            "jsonrpc": "2.0", "id": 51, "method": "textDocument/completion",
            "params": {"textDocument": {"uri": uri}, "position": {"line": 0, "character": 0}},
        })
        comp_all = read_msg()
        all_items = comp_all.get("result") or []
        labels = {it.get("label") for it in all_items}
        res.check(
            "lsp/completion_globals",
            "println" in labels and "fn" in labels and "add" in labels,
            _json.dumps(comp_all)[:400],
        )
        send({
            "jsonrpc": "2.0", "id": 52, "method": "textDocument/documentSymbol",
            "params": {"textDocument": {"uri": uri}},
        })
        syms = read_msg()
        sym_list = syms.get("result") or []
        fn_syms = {x.get("name"): x.get("kind") for x in sym_list}
        res.check(
            "lsp/document_symbol",
            fn_syms.get("add") == 12 and fn_syms.get("main") == 12,
            _json.dumps(syms)[:400],
        )

        send({
            "jsonrpc": "2.0", "id": 53, "method": "textDocument/prepareRename",
            "params": {"textDocument": {"uri": uri}, "position": {"line": 7, "character": 14}},
        })
        pr = read_msg()
        res.check(
            "lsp/prepare_rename",
            (pr.get("result") or {}).get("placeholder") == "x",
            _json.dumps(pr)[:400],
        )
        send({
            "jsonrpc": "2.0", "id": 54, "method": "textDocument/rename",
            "params": {"textDocument": {"uri": uri}, "position": {"line": 7, "character": 14},
                       "newName": "value"},
        })
        rn = read_msg()
        ch = (rn.get("result") or {}).get("changes") or {}
        edits = next(iter(ch.values()), [])
        lines = sorted(e.get("range", {}).get("start", {}).get("line") for e in edits)
        res.check(
            "lsp/rename_local",
            len(edits) == 3 and lines == [6, 7, 12]
            and all(e.get("newText") == "value" for e in edits),
            _json.dumps(rn)[:600],
        )

        send({
            "jsonrpc": "2.0", "method": "textDocument/didChange",
            "params": {"textDocument": {"uri": uri, "version": 2},
                       "contentChanges": [{"text": 'fn main() {\n    let x: Int = "oops"\n}\n'}]},
        })
        diag = read_msg()
        items = diag.get("params", {}).get("diagnostics", [])
        res.check(
            "lsp/diagnostics_error",
            len(items) == 1 and "type mismatch" in items[0].get("message", "")
            and items[0].get("severity") == 1 and items[0].get("range", {}).get("start", {}).get("line") == 1,
            _json.dumps(diag),
        )

        send({"jsonrpc": "2.0", "id": 6, "method": "shutdown", "params": None})
        sh = read_msg()
        send({"jsonrpc": "2.0", "method": "exit"})
        rc = proc.wait(timeout=5)
        res.check("lsp/shutdown", sh.get("result") is None and rc == 0, f"rc={rc} {sh}")
    except Exception as e:  # noqa: BLE001
        res.check("lsp/session", False, f"{type(e).__name__}: {e}")
    finally:
        if proc.poll() is None:
            proc.kill()


def test_lsp_extended(res: Results) -> None:
    import importlib.util

    path = ROOT / "tests" / "lsp" / "run_lsp_tests.py"
    spec = importlib.util.spec_from_file_location("hydrogen_lsp_runner", path)
    if spec is None or spec.loader is None:
        res.check("lsp/ext_runner", False, f"cannot load {path}")
        return
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    mod.run_lsp_extended_tests(res, str(HYDROGEN), str(ROOT))


def main() -> int:
    if not HYDROGEN.exists():
        print(f"compiler not found: {HYDROGEN} (run `make` first)", file=sys.stderr)
        return 2
    res = Results()
    test_run_files(res)
    test_test_blocks(res)
    test_compile_fail(res)
    test_cli(res)
    test_projects(res)
    test_native(res)
    test_native_run_parity(res)
    test_native_test_mode(res)
    test_native_probes(res)
    test_fmt(res)
    test_http(res)
    test_lsp(res)
    test_lsp_extended(res)
    return res.summary()


if __name__ == "__main__":
    raise SystemExit(main())
