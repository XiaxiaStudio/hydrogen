#!/usr/bin/env python3
"""End-to-end tests for the Hydrogen x86-64 Linux native backend MVP.

Builds every positive fixture in tests/x64 with

    build/hydrogen build <file.hy> --target=x86_64-linux -o <bin>

in a deliberately minimal environment (PATH=/nonexistent, CXX=/nonexistent) to
prove that neither compilation nor execution shells out to an assembler,
linker, C/C++ compiler or libc.  Every produced binary is inspected as a raw
ELF64 image (EM_X86_64, ET_EXEC, no PT_INTERP, an R|X and an R|W PT_LOAD) and
then executed under qemu-x86_64 (or natively on an x86-64 host), checking
stdout, exit status and (for panic fixtures) stderr.

Fixtures:
  tests/x64/*.hy              positive tests; .out = expected stdout,
                              .exit = expected exit status (default 0),
                              .err = required stderr substring (default none,
                              in which case stderr must be empty).
                              Optional .args (shlex-split argv passed to the
                              program) and .in (stdin text).  The run working
                              directory is a scratch directory that contains a
                              pre-created `.hydrogen/` directory and an
                              executable `noexec_fixture` shell-fallback script,
                              and the program runs with HYDROGEN_TEST_ENV=yes
                              and PATH=/usr/bin:/bin (so exec() fixtures can
                              resolve standard commands).  The compiler itself
                              is still invoked with PATH=/nonexistent.
                              Optional .env (KEY=VALUE lines) adds environment
                              variables to the program's run environment; an
                              empty `empty_resolv.conf` file is pre-created in
                              the scratch directory for H_RESOLV_CONF tests.
                              Optional .dns starts a loopback mock DNS server
                              (UDP + TCP on one ephemeral port) and runs the
                              fixture with H_RESOLV_CONF=<scratch>/mock_resolv.conf
                              (`nameserver 127.0.0.1`) and H_DNS_PORT=<port>:
                              mock.test/a.mock.test -> A 127.0.0.1,
                              cname.test and multi.test -> CNAME chain -> A,
                              tc.mock.test -> UDP TC=1 -> DNS-over-TCP A,
                              flaky.test -> first UDP reply has a wrong ID,
                              v6.mock.test -> AAAA ::1, badreply.test -> truncated
                              answer, other names -> NXDOMAIN.
  tests/x64/unsupported/*.hy  negative tests; must fail to compile with exit
                              status 1 and an "x64 backend: ..." diagnostic
                              containing the .err substring, without writing a
                              binary and without crashing.

Set HYDROGEN_BIN to test a different compiler binary (for example a
sanitizer build); the default is build/hydrogen.

The runner also exercises the CLI surface: --target aliases and rejection of
unknown targets, the host-appropriate default target, `check --target`,
`test` mode (test blocks run in worker threads, pass/fail output and panic
capture, and the empty "no tests found" runner), and `run` either executing
directly or through $HYDROGEN_QEMU (with a clear error when the emulator is
absent on a non-x86-64 host).  Process arguments are covered too: `args()` is checked
with real argv values (including empty and space-containing arguments), and
`run --target=x86_64-linux -- a b` is verified to forward program arguments.

qemu discovery order: $QEMU_X86_64, /tmp/x64tools/qstatic/usr/bin/
qemu-x86_64-static, qemu-x86_64-static on PATH, qemu-x86_64 on PATH.  On an
x86-64 host the built binaries are executed directly if no emulator is found.
Exits non-zero if any check fails.
"""
from __future__ import annotations

import os
import pathlib
import platform
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from typing import Optional
import select
import socket
import threading

ROOT = pathlib.Path(__file__).resolve().parents[2]
HYDROGEN = pathlib.Path(os.environ.get("HYDROGEN_BIN", str(ROOT / "build" / "hydrogen")))
X64_DIR = pathlib.Path(__file__).resolve().parent
UNSUPPORTED_DIR = X64_DIR / "unsupported"
TARGET = "x86_64-linux"

EM_X86_64 = 62
EM_AARCH64 = 183
ET_EXEC = 2
PT_LOAD = 1
PT_INTERP = 3

QEMU_FALLBACKS = [
    "/tmp/x64tools/qstatic/usr/bin/qemu-x86_64-static",
    "/tmp/x64tools/qemu/usr/bin/qemu-x86_64-static",
]


def host_is_x86_64() -> bool:
    return platform.machine().lower() in ("x86_64", "amd64", "x64")


def find_qemu(explicit: Optional[str]) -> Optional[str]:
    candidates = []
    if explicit:
        candidates.append(explicit)
    env_qemu = os.environ.get("QEMU_X86_64")
    if env_qemu:
        candidates.append(env_qemu)
    candidates.extend(QEMU_FALLBACKS)
    for name in ("qemu-x86_64-static", "qemu-x86_64"):
        found = shutil.which(name)
        if found:
            candidates.append(found)
    for cand in candidates:
        if cand and os.path.isfile(cand) and os.access(cand, os.X_OK):
            return cand
    return None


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


def minimal_env(extra: Optional[dict[str, str]] = None) -> dict[str, str]:
    """Environment proving H builds/runs need no external toolchain."""
    env = {
        "PATH": "/nonexistent",
        "CXX": "/nonexistent",
        "HOME": os.environ.get("HOME", "/tmp"),
        "HYDROGEN_TEST_ENV": "yes",
        "LC_ALL": "C.UTF-8",
    }
    # Forward sanitizer options when the runner is pointed at an ASan/UBSan
    # compiler build via HYDROGEN_BIN (they are inert for a normal compiler).
    for key in ("ASAN_OPTIONS", "UBSAN_OPTIONS", "LSAN_OPTIONS"):
        if key in os.environ:
            env[key] = os.environ[key]
    if extra:
        env.update(extra)
    return env


@dataclass
class ElfInfo:
    ok: bool = False
    error: str = ""
    e_type: int = 0
    e_machine: int = 0
    entry: int = 0
    phdrs: list[dict] = field(default_factory=list)


def inspect_elf(path: pathlib.Path) -> ElfInfo:
    info = ElfInfo()
    try:
        data = path.read_bytes()
    except OSError as e:
        info.error = f"cannot read {path}: {e}"
        return info
    if len(data) < 64 or data[:4] != b"\x7fELF":
        info.error = "not an ELF file"
        return info
    if data[4] != 2:
        info.error = f"not ELF64 (EI_CLASS={data[4]})"
        return info
    if data[5] != 1:
        info.error = f"not little-endian (EI_DATA={data[5]})"
        return info
    info.e_type = struct.unpack_from("<H", data, 16)[0]
    info.e_machine = struct.unpack_from("<H", data, 18)[0]
    info.entry = struct.unpack_from("<Q", data, 24)[0]
    e_phoff = struct.unpack_from("<Q", data, 32)[0]
    e_phentsize = struct.unpack_from("<H", data, 54)[0]
    e_phnum = struct.unpack_from("<H", data, 56)[0]
    if e_phentsize < 56 or e_phoff + e_phentsize * e_phnum > len(data):
        info.error = "malformed program header table"
        return info
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        p_type, p_flags, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align = (
            struct.unpack_from("<IIQQQQQQ", data, off)
        )
        info.phdrs.append(
            {
                "type": p_type,
                "flags": p_flags,
                "offset": p_offset,
                "vaddr": p_vaddr,
                "filesz": p_filesz,
                "memsz": p_memsz,
                "align": p_align,
            }
        )
    info.ok = True
    return info


def check_x64_elf(path: pathlib.Path) -> tuple[bool, str]:
    info = inspect_elf(path)
    if not info.ok:
        return False, info.error
    problems = []
    if info.e_type != ET_EXEC:
        problems.append(f"e_type={info.e_type} (expected ET_EXEC={ET_EXEC})")
    if info.e_machine != EM_X86_64:
        problems.append(f"e_machine={info.e_machine} (expected EM_X86_64={EM_X86_64})")
    loads = [p for p in info.phdrs if p["type"] == PT_LOAD]
    if len(loads) != 2:
        problems.append(f"{len(loads)} PT_LOAD segments (expected 2)")
    if any(p["type"] == PT_INTERP for p in info.phdrs):
        problems.append("has PT_INTERP (must be a static, libc-free image)")
    rx = [p for p in loads if p["flags"] == 5]
    rw = [p for p in loads if p["flags"] == 6]
    if len(rx) != 1:
        problems.append(f"{len(rx)} R|X PT_LOAD segments (expected 1)")
    if len(rw) != 1:
        problems.append(f"{len(rw)} R|W PT_LOAD segments (expected 1)")
    if rx and not (rx[0]["vaddr"] <= info.entry < rx[0]["vaddr"] + rx[0]["filesz"]):
        problems.append(f"entry 0x{info.entry:x} is outside the R|X segment")
    return (not problems), "; ".join(problems)


def run_cmd(
    args: list[str],
    *,
    cwd: pathlib.Path,
    env: dict[str, str],
    timeout: int = 60,
    input_text: Optional[str] = None,
) -> subprocess.CompletedProcess:
    try:
        return subprocess.run(
            args,
            cwd=str(cwd),
            env=env,
            input=input_text,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
    except subprocess.TimeoutExpired as e:
        # Present a uniform result object for timeout failures.
        return subprocess.CompletedProcess(
            args,
            124,
            e.stdout.decode("utf-8", "replace") if isinstance(e.stdout, bytes) else (e.stdout or ""),
            (e.stderr.decode("utf-8", "replace") if isinstance(e.stderr, bytes) else (e.stderr or ""))
            + f"\n[timed out after {timeout}s]",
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


def args_prog_output(argv: list[str]) -> str:
    """Expected stdout of tests/x64/args.hy when invoked with `argv`."""
    lines = [f"len={len(argv) + 1}", "has_prog=true", f"rest={len(argv)}"]
    for i, a in enumerate(argv, start=1):
        lines.append(f"arg[{i}]=[{a}]")
    return "\n".join(lines) + "\n"


class MockDnsServer:
    """Loopback DNS server (UDP + TCP on one port) for tests/x64/*.dns."""

    def __init__(self) -> None:
        self._udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._udp.bind(("127.0.0.1", 0))
        self.port = self._udp.getsockname()[1]
        self._tcp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self._tcp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self._tcp.bind(("127.0.0.1", self.port))
        self._tcp.listen(8)
        self._stop = threading.Event()
        self._wrong_id_sent = False
        self._thread = threading.Thread(target=self._serve, daemon=True)
        self._thread.start()

    def close(self) -> None:
        self._stop.set()
        self._thread.join(timeout=2.0)
        for sock in (self._udp, self._tcp):
            try:
                sock.close()
            except OSError:
                pass

    def _serve(self) -> None:
        while not self._stop.is_set():
            try:
                ready, _, _ = select.select([self._udp, self._tcp], [], [], 0.1)
            except (OSError, ValueError):
                return
            for sock in ready:
                if sock is self._udp:
                    try:
                        msg, addr = self._udp.recvfrom(4096)
                    except OSError:
                        continue
                    reply = self._handle(msg, "udp")
                    if reply is not None:
                        try:
                            self._udp.sendto(reply, addr)
                        except OSError:
                            pass
                else:
                    try:
                        conn, _ = self._tcp.accept()
                    except OSError:
                        continue
                    with conn:
                        conn.settimeout(1.0)
                        try:
                            hdr = self._recv_exact(conn, 2)
                            if hdr is None:
                                continue
                            body = self._recv_exact(conn, struct.unpack(">H", hdr)[0])
                            if body is None:
                                continue
                            reply = self._handle(body, "tcp")
                            if reply is not None:
                                conn.sendall(struct.pack(">H", len(reply)) + reply)
                        except OSError:
                            pass

    @staticmethod
    def _recv_exact(conn: socket.socket, n: int) -> Optional[bytes]:
        buf = b""
        while len(buf) < n:
            chunk = conn.recv(n - len(buf))
            if not chunk:
                return None
            buf += chunk
        return buf

    @staticmethod
    def _encode_name(name: str) -> bytes:
        labels = name.split(".")
        return b"".join(bytes([len(l)]) + l.encode("ascii") for l in labels) + b"\x00"

    def _handle(self, msg: bytes, transport: str) -> Optional[bytes]:
        if len(msg) < 12:
            return None
        qid = msg[0:2]
        off = 12
        labels: list[str] = []
        while off < len(msg):
            ln = msg[off]
            if ln == 0:
                off += 1
                break
            if ln & 0xC0:
                return None
            labels.append(msg[off + 1: off + 1 + ln].decode("ascii", "replace").lower())
            off += 1 + ln
        if off + 4 > len(msg):
            return None
        name = ".".join(labels)
        qtype = struct.unpack(">H", msg[off:off + 2])[0]
        question = msg[12:off + 4]

        def rr(owner: Optional[str], rtype: int, rdata: bytes) -> bytes:
            owner_bytes = b"\xc0\x0c" if owner is None else self._encode_name(owner)
            return owner_bytes + struct.pack(">HHIH", rtype, 1, 60, len(rdata)) + rdata

        a_record = socket.inet_aton("127.0.0.1")
        aaaa_record = socket.inet_pton(socket.AF_INET6, "::1")
        flags = 0x8180  # QR|RD|RA, NOERROR
        answers: list[bytes] = []
        if name == "flaky.test" and qtype == 1 and transport == "udp" and not self._wrong_id_sent:
            # Wrong transaction ID: the resolver must drop it and retry.
            self._wrong_id_sent = True
            bad_qid = bytes([qid[0] ^ 0xFF, qid[1] ^ 0xFF])
            return (bad_qid + b"\x81\x80\x00\x01\x00\x01\x00\x00\x00\x00" + question
                    + rr(None, 1, a_record))
        if name == "badreply.test":
            # ANCOUNT=1 but no answer record follows (truncated reply).
            return qid + b"\x81\x80\x00\x01\x00\x01\x00\x00\x00\x00" + question
        if name in ("mock.test", "a.mock.test"):
            if qtype == 1:
                answers.append(rr(None, 1, a_record))
        elif name == "cname.test":
            if qtype == 1:
                answers.append(rr(None, 5, self._encode_name("target.test")))
                answers.append(rr("target.test", 1, a_record))
        elif name == "multi.test":
            if qtype == 1:
                answers.append(rr(None, 5, self._encode_name("mid.test")))
                answers.append(rr("mid.test", 5, self._encode_name("target.test")))
                answers.append(rr("target.test", 1, a_record))
        elif name == "tc.mock.test":
            if transport == "udp":
                flags = 0x8380  # QR|TC|RD|RA: force DNS-over-TCP fallback
            elif qtype == 1:
                answers.append(rr(None, 1, a_record))
        elif name == "flaky.test":
            if qtype == 1:
                answers.append(rr(None, 1, a_record))
        elif name == "v6.mock.test":
            if qtype == 28:
                answers.append(rr(None, 28, aaaa_record))
        else:
            flags = 0x8183  # NXDOMAIN
        return (qid + struct.pack(">HHHHH", flags, 1, len(answers), 0, 0)
                + question + b"".join(answers))


def test_positive(
    res: Results, tmp: pathlib.Path, qemu: Optional[str]
) -> None:
    # Program-run working directory contents shared by all positive fixtures:
    # `.hydrogen/` (used by io.hy) and an executable text script without a
    # shebang (so exec("./noexec_fixture") exercises the /bin/sh ENOEXEC
    # fallback, matching the ARM64 runtime_io_edges probe).
    (tmp / ".hydrogen").mkdir(exist_ok=True)
    noexec = tmp / "noexec_fixture"
    noexec.write_text('echo noexec_fallback "$@"\n', encoding="utf-8")
    noexec.chmod(0o755)
    (tmp / "empty_resolv.conf").write_text("", encoding="utf-8")
    mock_dns: Optional[MockDnsServer] = None
    for hy in sorted(X64_DIR.glob("*.hy")):
        name = f"x64/{hy.name}"
        base = hy.with_suffix("")
        out_file = base.with_suffix(".out")
        err_file = base.with_suffix(".err")
        exit_file = base.with_suffix(".exit")
        args_file = base.with_suffix(".args")
        in_file = base.with_suffix(".in")
        if not out_file.exists():
            res.check(name, False, f"missing expected output file {out_file.name}")
            continue
        expected_out = out_file.read_text(encoding="utf-8")
        expected_err: Optional[str] = None
        if err_file.exists():
            expected_err = err_file.read_text(encoding="utf-8").strip()
        expected_exit = int(exit_file.read_text().strip()) if exit_file.exists() else 0
        prog_args = shlex.split(args_file.read_text(encoding="utf-8")) if args_file.exists() else []
        stdin_text = in_file.read_text(encoding="utf-8") if in_file.exists() else ""
        binary = tmp / (hy.stem + ".bin")
        if binary.exists():
            binary.unlink()
        build = run_cmd(
            [str(HYDROGEN), "build", str(hy), f"--target={TARGET}", "-o", str(binary)],
            cwd=tmp,
            env=minimal_env(),
        )
        if build.returncode != 0:
            res.check(name, False, f"build failed (exit {build.returncode}):\n{build.stderr}")
            continue
        if not binary.exists():
            res.check(name, False, "build reported success but wrote no binary")
            continue
        ok, why = check_x64_elf(binary)
        if not ok:
            res.check(name, False, f"ELF check failed: {why}")
            continue
        # Run in a minimal environment as well: no CXX, no libc, and a PATH
        # containing only standard system directories so exec() fixtures can
        # resolve /bin and /usr/bin commands.
        run_env = minimal_env({"PATH": "/usr/bin:/bin"})
        env_file = base.with_suffix(".env")
        if env_file.exists():
            for line in env_file.read_text(encoding="utf-8").splitlines():
                line = line.strip()
                if not line or line.startswith("#"):
                    continue
                key, sep, val = line.partition("=")
                if sep:
                    run_env[key.strip()] = val.strip()
        if base.with_suffix(".dns").exists():
            if mock_dns is None:
                mock_dns = MockDnsServer()
            resolv = tmp / "mock_resolv.conf"
            if not resolv.exists():
                resolv.write_text("# mock resolver for tests/x64/*.dns fixtures\n"
                                  "search example.test\n"
                                  "nameserver 127.0.0.1\n"
                                  "options timeout:1 attempts:2\n",
                                  encoding="utf-8")
            run_env["H_RESOLV_CONF"] = str(resolv)
            run_env["H_DNS_PORT"] = str(mock_dns.port)
        if qemu:
            run_args = [qemu, str(binary)] + prog_args
        else:
            run_args = [str(binary)] + prog_args
        proc = run_cmd(run_args, cwd=tmp, env=run_env, timeout=30, input_text=stdin_text)
        detail = ""
        good = True
        if proc.returncode != expected_exit:
            good = False
            detail += f"exit code expected {expected_exit}, got {proc.returncode}\n"
        if proc.stdout != expected_out:
            good = False
            detail += "stdout differs:\n" + diff_text(expected_out, proc.stdout) + "\n"
        if expected_err is not None:
            if expected_err not in proc.stderr:
                good = False
                detail += f"stderr should contain {expected_err!r}, got {proc.stderr!r}\n"
        elif proc.stderr.strip():
            good = False
            detail += f"unexpected stderr: {proc.stderr!r}\n"
        res.check(name, good, detail)
    if mock_dns is not None:
        mock_dns.close()


def test_unsupported(res: Results, tmp: pathlib.Path) -> None:
    for hy in sorted(UNSUPPORTED_DIR.glob("*.hy")):
        name = f"x64/unsupported/{hy.name}"
        base = hy.with_suffix("")
        err_file = base.with_suffix(".err")
        if not err_file.exists():
            res.check(name, False, f"missing expected error file {err_file.name}")
            continue
        expected_err = err_file.read_text(encoding="utf-8").strip()
        binary = tmp / ("unsupported_" + hy.stem + ".bin")
        if binary.exists():
            binary.unlink()
        proc = run_cmd(
            [str(HYDROGEN), "build", str(hy), f"--target={TARGET}", "-o", str(binary)],
            cwd=tmp,
            env=minimal_env(),
        )
        detail = ""
        good = True
        if proc.returncode != 1:
            good = False
            detail += f"exit code expected 1 (clean diagnostic), got {proc.returncode}\n"
        if "x64 backend:" not in proc.stderr:
            good = False
            detail += f"stderr lacks 'x64 backend:' prefix: {proc.stderr!r}\n"
        if expected_err not in proc.stderr:
            good = False
            detail += f"stderr should contain {expected_err!r}, got {proc.stderr!r}\n"
        if binary.exists():
            good = False
            detail += "compiler wrote an output binary for an unsupported program\n"
        res.check(name, good, detail)


def test_cli(res: Results, tmp: pathlib.Path, qemu: Optional[str]) -> None:
    hello = X64_DIR / "hello.hy"
    hello_out = hello.with_suffix(".out").read_text(encoding="utf-8")
    env = minimal_env()
    on_x86_host = host_is_x86_64()

    # --- build with each x86-64 alias (both --target=X and --target X) ---
    for i, alias in enumerate(("x86_64", "x86-64", "x64", "x86_64-linux")):
        out = tmp / f"alias_{i}.bin"
        flag = [f"--target={alias}"] if i % 2 == 0 else ["--target", alias]
        p = run_cmd([str(HYDROGEN), "build", str(hello), *flag, "-o", str(out)], cwd=tmp, env=env)
        ok = p.returncode == 0
        why = "" if ok else p.stderr
        if ok:
            info = inspect_elf(out)
            if not (info.ok and info.e_machine == EM_X86_64 and info.e_type == ET_EXEC):
                ok = False
                why = f"alias {alias}: not an x86-64 ET_EXEC (e_machine={info.e_machine})"
        res.check(f"cli/target-alias-{alias}", ok, why)

    # --- auto/host select the host architecture ---
    for i, alias in enumerate(("auto", "host")):
        out = tmp / f"target_{i}.bin"
        p = run_cmd([str(HYDROGEN), "build", str(hello), f"--target={alias}", "-o", str(out)],
                    cwd=tmp, env=env)
        ok = p.returncode == 0
        why = "" if ok else p.stderr
        if ok:
            info = inspect_elf(out)
            want = EM_X86_64 if on_x86_host else EM_AARCH64
            if not (info.ok and info.e_machine == want):
                ok = False
                why = f"--target={alias}: e_machine={info.e_machine}, expected {want} for this host"
        res.check(f"cli/target-{alias}-host-default", ok, why)

    # --- default target (no --target) matches the host architecture ---
    out = tmp / "default.bin"
    p = run_cmd([str(HYDROGEN), "build", str(hello), "-o", str(out)], cwd=tmp, env=env)
    ok = p.returncode == 0
    why = "" if ok else p.stderr
    if ok:
        info = inspect_elf(out)
        want = EM_X86_64 if on_x86_host else EM_AARCH64
        if not (info.ok and info.e_machine == want):
            ok = False
            why = f"default target: e_machine={info.e_machine}, expected {want} for this host"
    res.check("cli/default-target-is-host", ok, why)

    # --- unknown / missing target values are rejected clearly ---
    p = run_cmd([str(HYDROGEN), "build", str(hello), "--target=not-a-real-target", "-o",
                 str(tmp / "bogus.bin")], cwd=tmp, env=env)
    res.check(
        "cli/unknown-target-rejected",
        p.returncode != 0 and "unknown target" in p.stderr and "not-a-real-target" in p.stderr,
        f"exit={p.returncode} stderr={p.stderr!r}",
    )
    p = run_cmd([str(HYDROGEN), "build", str(hello), "-o", str(tmp / "bogus2.bin"), "--target"],
                cwd=tmp, env=env)
    res.check(
        "cli/missing-target-value-rejected",
        p.returncode != 0 and "--target requires a value" in p.stderr,
        f"exit={p.returncode} stderr={p.stderr!r}",
    )
    p = run_cmd([str(HYDROGEN), "run", str(hello), "--target=riscv64"], cwd=tmp, env=env)
    res.check(
        "cli/unknown-target-run-rejected",
        p.returncode != 0 and "unknown target" in p.stderr,
        f"exit={p.returncode} stderr={p.stderr!r}",
    )

    # --- check is target-independent and accepts --target harmlessly ---
    p = run_cmd([str(HYDROGEN), "check", str(hello), f"--target={TARGET}"], cwd=tmp, env=env)
    res.check(
        "cli/check-accepts-target",
        p.returncode == 0 and "ok:" in p.stdout,
        f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
    )

    # --- x64 test mode: test blocks run in worker threads and panics are
    # captured per test; output format and exit codes match the ARM64 runner ---
    test_env = minimal_env()
    if not on_x86_host:
        test_env["HYDROGEN_QEMU"] = qemu or ""
    blocks = X64_DIR / "test_blocks"

    p = run_cmd([str(HYDROGEN), "test", str(hello), f"--target={TARGET}"], cwd=tmp,
                env=test_env)
    res.check(
        "cli/x64-test-mode-no-tests",
        p.returncode == 0 and "no tests found" in p.stdout
        and "all test files passed" in p.stdout and p.stderr == "",
        f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
    )

    p = run_cmd([str(HYDROGEN), "test", str(blocks / "core.hy"), f"--target={TARGET}"],
                cwd=tmp, env=test_env)
    res.check(
        "cli/x64-test-mode-pass",
        p.returncode == 0
        and "test addition ... ok" in p.stdout
        and "4 passed, 0 failed" in p.stdout
        and "all test files passed" in p.stdout
        and p.stderr == "",
        f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
    )

    p = run_cmd([str(HYDROGEN), "test", str(blocks / "fail.hy"), f"--target={TARGET}"],
                cwd=tmp, env=test_env)
    res.check(
        "cli/x64-test-mode-failure-capture",
        p.returncode != 0 and "test good ... ok" in p.stdout
        and "1 passed, 1 failed" in p.stdout
        and "test bad ... FAILED: assertion failed" in p.stderr,
        f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
    )

    p = run_cmd([str(HYDROGEN), "test", str(blocks / "panic.hy"), f"--target={TARGET}"],
                cwd=tmp, env=test_env)
    res.check(
        "cli/x64-test-mode-panic-capture",
        p.returncode != 0 and "test fine ... ok" in p.stdout
        and "1 passed, 1 failed" in p.stdout
        and "test boom ... FAILED: worker boom" in p.stderr,
        f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
    )

    p = run_cmd([str(HYDROGEN), "test", str(blocks / "empty.hy"), f"--target={TARGET}"],
                cwd=tmp, env=test_env)
    res.check(
        "cli/x64-test-mode-empty-file",
        p.returncode == 0 and "no tests found" in p.stdout
        and "all test files passed" in p.stdout and p.stderr == "",
        f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
    )

    # --- run: direct on x86-64 hosts, via $HYDROGEN_QEMU on cross hosts ---
    if on_x86_host:
        p = run_cmd([str(HYDROGEN), "run", str(hello), f"--target={TARGET}"], cwd=tmp,
                    env=minimal_env())
        res.check(
            "cli/run-x64-direct-on-x86-host",
            p.returncode == 0 and p.stdout == hello_out and p.stderr == "",
            f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
        )
    else:
        p = run_cmd([str(HYDROGEN), "run", str(hello), f"--target={TARGET}"], cwd=tmp,
                    env=minimal_env())
        res.check(
            "cli/run-cross-without-qemu-errors",
            p.returncode != 0 and "HYDROGEN_QEMU" in p.stderr
            and "cannot run an x86_64-linux binary" in p.stderr,
            f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
        )
        if qemu:
            p = run_cmd(
                [str(HYDROGEN), "run", str(hello), f"--target={TARGET}"],
                cwd=tmp,
                env=minimal_env({"HYDROGEN_QEMU": qemu}),
            )
            res.check(
                "cli/run-cross-with-qemu",
                p.returncode == 0 and p.stdout == hello_out and p.stderr == "",
                f"exit={p.returncode} stdout={p.stdout!r} stderr={p.stderr!r}",
            )
            p = run_cmd(
                [str(HYDROGEN), "run", str(hello), f"--target={TARGET}"],
                cwd=tmp,
                env=minimal_env({"HYDROGEN_QEMU": str(tmp / "no-such-qemu")}),
            )
            res.check(
                "cli/run-cross-bad-qemu-errors",
                p.returncode != 0 and "no-such-qemu" in p.stderr,
                f"exit={p.returncode} stderr={p.stderr!r}",
            )

    # --- args(): real process arguments reach the x64 binary ---
    args_hy = X64_DIR / "args.hy"
    args_bin = tmp / "args.bin"
    p = run_cmd(
        [str(HYDROGEN), "build", str(args_hy), f"--target={TARGET}", "-o", str(args_bin)],
        cwd=tmp,
        env=env,
    )
    if p.returncode != 0 or not args_bin.exists():
        res.check("cli/args-with-arguments", False, f"build failed (exit {p.returncode}): {p.stderr}")
    else:
        argv = ["alpha", "beta gamma", ""]
        cmd = ([qemu] if qemu else []) + [str(args_bin)] + argv
        proc = run_cmd(cmd, cwd=tmp, env=minimal_env(), timeout=30)
        expected_args = args_prog_output(argv)
        res.check(
            "cli/args-with-arguments",
            proc.returncode == 0 and proc.stdout == expected_args and proc.stderr == "",
            f"exit={proc.returncode} stdout={proc.stdout!r} expected={expected_args!r} "
            f"stderr={proc.stderr!r}",
        )

    # --- run ... -- a b forwards program arguments (via qemu on cross hosts) ---
    run_argv = ["alpha", "beta gamma"]
    expected_run = args_prog_output(run_argv)
    run_env = minimal_env() if on_x86_host else minimal_env({"HYDROGEN_QEMU": qemu or ""})
    p = run_cmd(
        [str(HYDROGEN), "run", str(args_hy), f"--target={TARGET}", "--", *run_argv],
        cwd=tmp,
        env=run_env,
        timeout=30,
    )
    res.check(
        "cli/run-with-program-args",
        p.returncode == 0 and p.stdout == expected_run and p.stderr == "",
        f"exit={p.returncode} stdout={p.stdout!r} expected={expected_run!r} stderr={p.stderr!r}",
    )


def main(argv: list[str]) -> int:
    qemu_arg = None
    i = 0
    while i < len(argv):
        if argv[i] == "--qemu" and i + 1 < len(argv):
            qemu_arg = argv[i + 1]
            i += 2
        elif argv[i] in ("-h", "--help"):
            print(__doc__)
            return 0
        else:
            print(f"usage: {sys.argv[0]} [--qemu PATH]", file=sys.stderr)
            return 2
    if not HYDROGEN.exists():
        print(f"error: compiler binary not found at {HYDROGEN}; run 'make' first", file=sys.stderr)
        return 2
    if not host_is_x86_64():
        qemu = find_qemu(qemu_arg)
        if not qemu:
            print(
                "error: no x86-64 user-mode emulator found; set QEMU_X86_64 or install "
                "qemu-x86_64-static (looked at $QEMU_X86_64, "
                + ", ".join(QEMU_FALLBACKS)
                + ", and PATH)",
                file=sys.stderr,
            )
            return 2
    else:
        # Native execution is possible; still prefer an emulator when present
        # so the same code path is exercised on both host architectures.
        qemu = find_qemu(qemu_arg)
    print(f"host: {platform.machine()}  target: {TARGET}  qemu: {qemu or '(direct execution)'}")
    res = Results()
    with tempfile.TemporaryDirectory(prefix="hydrogen-x64-tests-") as tmpdir:
        tmp = pathlib.Path(tmpdir)
        test_positive(res, tmp, qemu)
        test_unsupported(res, tmp)
        test_cli(res, tmp, qemu)
    return res.summary()


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
