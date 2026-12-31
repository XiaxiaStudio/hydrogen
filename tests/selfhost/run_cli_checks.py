#!/usr/bin/env python3
"""Differential CLI checks for the H compiler (stage0 reference vs candidate).

Each scenario runs the same commands in two fresh temporary directories, one
with the reference compiler and one with the candidate compiler (e.g. the
self-hosted ``hc``), then compares rc/stdout/stderr byte-for-byte after
normalizing the temporary directory and the compiler path. Scenarios that
create or reformat files can snapshot the resulting tree.

Usage:
  python3 tests/selfhost/run_cli_checks.py \
      --reference /tmp/hbuild1416/hydrogen --candidate /tmp/hc_h
  python3 tests/selfhost/run_cli_checks.py --reference X --candidate X \
      --filter fmt --keep-work

Options: --reference PATH (or REFERENCE_HYDROGEN), --candidate PATH (or
HYDROGEN_BIN), --filter TEXT, --list, --json, --keep-work, --timeout SECONDS,
--normalize-version (replace version literals in version/help/doctor/mcp/lsp
scenario output; off by default so version drift is reported).
"""
from __future__ import annotations

import argparse
import dataclasses
import difflib
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent


@dataclasses.dataclass
class CmdResult:
    rc: int
    out: str
    err: str


class Driver:
    def __init__(self, binary: pathlib.Path, workdir: pathlib.Path, timeout: float, normalize_version: bool):
        self.binary = binary
        self.workdir = workdir
        self.timeout = timeout
        self.normalize_version = normalize_version
        self.transcript: list[tuple[str, int, str, str]] = []

    # -- filesystem helpers -------------------------------------------------
    def path(self, rel: str) -> pathlib.Path:
        return self.workdir / rel

    def write(self, rel: str, content: str) -> None:
        p = self.path(rel)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(content, encoding="utf-8")

    def write_bytes(self, rel: str, content: bytes) -> None:
        p = self.path(rel)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(content)

    def mkdir(self, rel: str) -> None:
        self.path(rel).mkdir(parents=True, exist_ok=True)

    def read(self, rel: str) -> str:
        return self.path(rel).read_text(encoding="utf-8", errors="replace")

    def exists(self, rel: str) -> bool:
        return self.path(rel).exists()

    # -- normalization ------------------------------------------------------
    def normalize(self, text: str) -> str:
        work = str(self.workdir)
        candidates = {work, os.path.realpath(work), str(self.binary), os.path.realpath(str(self.binary))}
        out = text
        for value in sorted(candidates, key=len, reverse=True):
            if value:
                out = out.replace(value, "<WORK>" if value in (work, os.path.realpath(work)) else "<BIN>")
        if self.normalize_version:
            out = re.sub(r"Hydrogen \(H\) \d+\.\d+\.\d+(?:[-+][0-9A-Za-z.-]+)?", "Hydrogen (H) <VER>", out)
            out = re.sub(r"version: \d+\.\d+\.\d+(?:[-+][0-9A-Za-z.-]+)?", "version: <VER>", out)
            out = re.sub(r'"version":"\d+\.\d+\.\d+(?:[-+][0-9A-Za-z.-]+)?"', '"version":"<VER>"', out)
        return out

    # -- command execution --------------------------------------------------
    def _record(self, label: str, rc: int, out: str, err: str) -> None:
        self.transcript.append((label, rc, self.normalize(out), self.normalize(err)))

    def sh(self, *args: str, stdin: str | None = None, timeout: float | None = None, label: str | None = None, cwd: str | None = None) -> CmdResult:
        argv = [str(self.binary), *args]
        label = label or " ".join(["hydrogen", *args])
        try:
            p = subprocess.run(
                argv,
                cwd=str(self.workdir / cwd) if cwd else str(self.workdir),
                input=stdin,
                capture_output=True,
                text=True,
                timeout=timeout or self.timeout,
            )
            r = CmdResult(p.returncode, p.stdout, p.stderr)
        except subprocess.TimeoutExpired as e:
            r = CmdResult(124, (e.stdout or "") if isinstance(e.stdout, str) else "", f"timeout after {timeout or self.timeout}s\n")
        self._record(label, r.rc, r.out, r.err)
        return r

    def run_program(self, rel: str, *args: str, stdin: str | None = None, timeout: float | None = None) -> CmdResult:
        argv = [str(self.path(rel)), *args]
        label = f"exec {rel}" + ((" " + " ".join(args)) if args else "")
        try:
            p = subprocess.run(
                argv,
                cwd=str(self.workdir),
                input=stdin,
                capture_output=True,
                text=True,
                timeout=timeout or self.timeout,
            )
            r = CmdResult(p.returncode, p.stdout, p.stderr)
        except subprocess.TimeoutExpired:
            r = CmdResult(124, "", f"timeout after {timeout or self.timeout}s\n")
        self._record(label, r.rc, r.out, r.err)
        return r

    def snapshot(self, label: str, ignore: tuple[str, ...] = (".hydrogen", "target")) -> None:
        files: list[str] = []
        for p in sorted(self.workdir.rglob("*")):
            if not p.is_file():
                continue
            rel = p.relative_to(self.workdir).as_posix()
            if any(rel == item or rel.startswith(item + "/") for item in ignore):
                continue
            files.append(rel)
        blob = []
        for rel in files:
            data = self.path(rel).read_bytes()
            try:
                text = data.decode("utf-8")
                blob.append((rel, text))
            except UnicodeDecodeError:
                blob.append((rel, f"<binary {len(data)} bytes>"))
        rendered = json.dumps(blob, ensure_ascii=False, indent=1)
        self._record(f"files: {label}", 0, rendered, "")

    def mcp(self, messages: list[dict]) -> CmdResult:
        payload = "".join(json.dumps(m, separators=(",", ":")) + "\n" for m in messages)
        return self.sh("mcp", stdin=payload, timeout=min(self.timeout, 30.0), label="mcp session")

    def lsp(self, messages: list[dict]) -> CmdResult:
        payload = b""
        for m in messages:
            body = json.dumps(m, separators=(",", ":")).encode("utf-8")
            payload += b"Content-Length: " + str(len(body)).encode() + b"\r\n\r\n" + body
        label = "lsp session"
        try:
            p = subprocess.run(
                [str(self.binary), "lsp"],
                cwd=str(self.workdir),
                input=payload,
                capture_output=True,
                timeout=min(self.timeout, 30.0),
            )
            out = p.stdout.decode("utf-8", errors="replace")
            err = p.stderr.decode("utf-8", errors="replace")
            r = CmdResult(p.returncode, out, err)
        except subprocess.TimeoutExpired:
            r = CmdResult(124, "", "timeout\n")
        self._record(label, r.rc, r.out, r.err)
        return r


SCENARIOS: list[tuple[str, callable]] = []


def scenario(name: str):
    def deco(fn):
        SCENARIOS.append((name, fn))
        return fn
    return deco


HELLO = 'fn main() {\n    println("Hello, Hydrogen!")\n}\n'
CHECK_OK = 'fn main() {\n    let x: Int = 1\n    println("{}", x)\n}\n'
CHECK_ERR = 'fn main() {\n    let x: Int = "hi"\n    println("{}", x)\n}\n'


@scenario("version")
def _(h: Driver) -> None:
    h.sh("version")


@scenario("help")
def _(h: Driver) -> None:
    h.sh("help")


@scenario("no_args")
def _(h: Driver) -> None:
    h.sh()


@scenario("check_ok")
def _(h: Driver) -> None:
    h.write("ok.hydro", CHECK_OK)
    h.sh("check", "ok.hydro")
    h.sh("check", "ok.hydro", "--message-format=json")
    h.sh("check", "ok.hydro", "--message-format", "json")


@scenario("check_error")
def _(h: Driver) -> None:
    h.write("bad.hydro", CHECK_ERR)
    h.sh("check", "bad.hydro")
    h.sh("check", "bad.hydro", "--message-format=json")
    h.sh("check", "bad.hydro", "--message-format", "json")


@scenario("check_missing_file")
def _(h: Driver) -> None:
    h.sh("check", "missing.hydro")


@scenario("check_missing_import")
def _(h: Driver) -> None:
    h.write("m.hydro", 'import "nope.hydro"\n\nfn main() {}\n')
    h.sh("check", "m.hydro")
    h.sh("check", "m.hydro", "--message-format=json")


@scenario("run_hello")
def _(h: Driver) -> None:
    h.write("hello.hydro", HELLO)
    h.sh("run", "hello.hydro")


@scenario("run_args_stdin")
def _(h: Driver) -> None:
    h.write(
        "prog.hydro",
        'fn main() {\n'
        '    let a = args()\n'
        '    println("n={}", a.len())\n'
        '    if a.len() > 1 { println("a1={}", a[1]) }\n'
        '    if a.len() > 2 { println("a2={}", a[2]) }\n'
        '    println("in={}", read_line())\n'
        '}\n',
    )
    h.sh("run", "prog.hydro", "--", "alpha", "two words", stdin="hello world\n")


@scenario("run_exit_code")
def _(h: Driver) -> None:
    h.write("exit7.hydro", "fn main() -> Int {\n    7\n}\n")
    h.sh("run", "exit7.hydro")


@scenario("run_panic")
def _(h: Driver) -> None:
    h.write("p.hydro", 'fn main() {\n    panic("boom")\n}\n')
    h.sh("run", "p.hydro")


@scenario("build_and_execute")
def _(h: Driver) -> None:
    h.write("hello.hydro", HELLO)
    h.sh("build", "hello.hydro", "-o", "hello.bin")
    if h.exists("hello.bin"):
        h.run_program("hello.bin")
    h.sh("build", "hello.hydro")
    if h.exists("hello"):
        h.run_program("hello")


@scenario("fmt_check_and_write")
def _(h: Driver) -> None:
    h.write("d.hydro", 'fn main(){println("x")}\n')
    h.sh("fmt", "--check", "d.hydro")
    h.sh("fmt", "d.hydro")
    h.snapshot("after fmt")
    h.write("c.hydro", 'fn main() { println("x") }\n')
    h.sh("fmt", "--check", "c.hydro")
    h.sh("fmt", "--check", "--quiet", "c.hydro")


@scenario("fmt_syntax_error")
def _(h: Driver) -> None:
    h.write("bad.hydro", "fn main( {\n")
    h.sh("fmt", "bad.hydro")
    h.snapshot("unchanged")


@scenario("explain")
def _(h: Driver) -> None:
    h.sh("explain", "--list")
    h.sh("explain", "H0200")
    h.sh("explain", "H0200", "--json")
    h.sh("explain", "mutability")
    h.sh("explain", "H9999")


@scenario("doc")
def _(h: Driver) -> None:
    h.write(
        "docdemo.hydro",
        "//! Module docs\n\n"
        "/// Adds one.\n"
        "fn add(a: Int, b: Int) -> Int { a + b }\n\n"
        'fn main() { println("{}", add(1, 2)) }\n',
    )
    h.sh("doc", "--format", "markdown", "docdemo.hydro")
    h.sh("doc", "--format", "json", "docdemo.hydro")


@scenario("doctor")
def _(h: Driver) -> None:
    h.sh("doctor")


@scenario("new_templates")
def _(h: Driver) -> None:
    for name, template in (("basicapp", "basic"), ("cliapp", "cli"), ("libapp", "lib")):
        h.sh("new", name, "--template", template)
    h.snapshot("new projects")
    h.sh("new", "basicapp")


@scenario("init_project")
def _(h: Driver) -> None:
    h.sh("init")
    h.snapshot("init files")


@scenario("test_blocks")
def _(h: Driver) -> None:
    h.write("pass.hydro", 'test "ok" {\n    assert(1 + 1 == 2)\n}\n')
    h.write("fail.hydro", 'test "bad" {\n    assert(1 == 2, "one is not two")\n}\n')
    h.write("none.hydro", "fn helper() -> Int { 1 }\n")
    h.sh("test", "pass.hydro")
    h.sh("test", "fail.hydro")
    h.sh("test", "none.hydro")


@scenario("project_commands")
def _(h: Driver) -> None:
    h.write(
        "hydrogen.toml",
        '[package]\nname = "p"\nversion = "0.1.0"\nentry = "src/main.hydro"\n\n'
        "[dependencies]\n\n[ffi]\nincludes = []\nlibs = []\n",
    )
    h.write("src/main.hydro", HELLO)
    h.write("tests/test_blocks/basic.hydro", 'fn add(a: Int, b: Int) -> Int { a + b }\n\ntest "addition" {\n    assert(add(2, 3) == 5)\n}\n')
    h.sh("check")
    h.sh("run")
    h.sh("test")
    h.sh("build")
    if h.exists("target/p"):
        h.run_program("target/p")


@scenario("explain_full")
def _(h: Driver) -> None:
    h.sh("explain", "--list")
    h.sh("explain", "--list", "--json")
    h.sh("explain", "H0001")
    h.sh("explain", "h0700", "--json")
    h.sh("explain", "strings")
    h.sh("explain", "memory", "--json")
    h.sh("explain", "--bogus")
    h.sh("explain", "ZZZZ")


@scenario("doc_impl")
def _(h: Driver) -> None:
    h.write(
        "sample.hydro",
        '/// A 2D point.\n'
        'struct Point {\n'
        '    x: Int,\n'
        '    y: Int,\n'
        '}\n\n'
        'impl Point {\n'
        '    /// Return x doubled.\n'
        '    fn double_x(self) -> Int {\n'
        '        self.x * 2\n'
        '    }\n'
        '}\n\n'
        '/// Sum the coordinates of a point.\n'
        'fn sum(p: Point) -> Int {\n'
        '    p.x + p.y\n'
        '}\n\n'
        '/// Maximum of two ints.\n'
        'fn\n'
        'max2(a: Int, b: Int) -> Int {\n'
        '    if a > b { a } else { b }\n'
        '}\n\n'
        'test "sum works" {\n'
        '    assert(sum(Point { x: 1, y: 2 }) == 3)\n'
        '}\n',
    )
    h.sh("doc", "--format", "json", "sample.hydro")
    h.sh("doc", "sample.hydro")
    h.sh("doc", "--format", "json", "--out", "api.json", "sample.hydro")
    h.snapshot("doc impl outputs")


@scenario("tour_basic")
def _(h: Driver) -> None:
    h.sh("tour", "--list")
    h.sh("tour", "--self-test", timeout=120)
    h.sh("tour", "--lesson", "99")
    h.sh("tour", "--dir", "tourdir", stdin="s\nq\n")
    h.write("tourdir/lesson-1-hello.hydro", 'fn main() {\n    println("Hello, Hydrogen!")\n}\n')
    h.sh("tour", "--lesson", "1", "--dir", "tourdir", stdin="\n", timeout=120)


@scenario("test_mode_args")
def _(h: Driver) -> None:
    h.write(
        "tm.hydro",
        'test "args" {\n'
        '    println("arg={}", args()[1])\n'
        '    assert(args().len() == 2)\n'
        '}\n',
    )
    h.sh("run", "--test-mode", "tm.hydro", "--", "alpha")
    h.sh("build", "--test-mode", "tm.hydro", "-o", "tm.bin")
    if h.exists("tm.bin"):
        h.run_program("tm.bin", "beta")
    h.sh("test", "tm.hydro", "--", "x")
    h.sh("test", "tm.hydro", "--backend=native")


@scenario("project_path_dependency")
def _(h: Driver) -> None:
    h.write(
        "util/hydrogen.toml",
        '[package]\nname = "util"\nversion = "0.3.0"\nentry = "src/main.hydro"\n',
    )
    h.write("util/src/util.hydro", 'fn greet(name: String) -> String { "Hi, " + name }\n')
    h.write("util/src/main.hydro", 'fn main() { println("util") }\n')
    h.write(
        "app/hydrogen.toml",
        '[package]\nname = "app"\nversion = "0.1.0"\nentry = "src/main.hydro"\n\n'
        '[dependencies]\nutil = { path = "../util", version = "^0.3.0" }\n',
    )
    h.write(
        "app/src/main.hydro",
        'import "util.hydro"\nfn main() { println(greet("Hydrogen")) }\n',
    )
    h.sh("run", cwd="app")
    h.sh("check", cwd="app")
    h.write(
        "app/hydrogen.toml",
        '[package]\nname = "app"\nversion = "0.1.0"\nentry = "src/main.hydro"\n\n'
        '[dependencies]\nutil = { path = "../util", version = "^0.4.0" }\n',
    )
    h.sh("run", cwd="app")


@scenario("fmt_full")
def _(h: Driver) -> None:
    h.write("messy.hydro", (ROOT / "tests" / "fmt" / "messy.input.txt").read_text())
    h.sh("fmt", "--check", "messy.hydro")
    h.sh("fmt", "messy.hydro")
    h.sh("fmt", "--check", "messy.hydro")
    h.sh("fmt", "--check", "--quiet", "messy.hydro")
    h.snapshot("formatted full")


@scenario("test_imported_blocks")
def _(h: Driver) -> None:
    h.write("sub/t.hydro", 'test "subtest" {\n    assert(1 == 1)\n}\n')
    h.write(
        "main.hydro",
        'test "root" {\n    assert(2 == 2)\n}\n\n'
        'import "sub/t.hydro"\n\n'
        'fn main() { println("hi") }\n',
    )
    h.sh("test", "main.hydro")
    h.sh("run", "--test-mode", "main.hydro")


@scenario("project_explicit_dependency")
def _(h: Driver) -> None:
    h.write(
        "util/hydrogen.toml",
        '[package]\nname = "util"\nversion = "0.3.0"\nentry = "src/main.hydro"\n',
    )
    h.write("util/src/util.hydro", 'fn greet(name: String) -> String { "Hi, " + name }\n')
    h.write("util/src/main.hydro", 'fn main() { println("util") }\n')
    h.write(
        "app/hydrogen.toml",
        '[package]\nname = "app"\nversion = "0.1.0"\nentry = "src/main.hydro"\n\n'
        '[dependencies]\nutil = { path = "../util", version = "*" }\n\n'
        '[ffi]\nincludes = ["stdio.h"]\nlibs = ["c"]\n',
    )
    h.write(
        "app/src/main.hydro",
        'import "util.hydro"\n'
        'extern "C" fn puts(s: String) -> Int;\n'
        'fn main() { println(greet("Hydrogen")) }\n',
    )
    h.sh("run", "src/main.hydro", cwd="app")
    h.sh("check", "src/main.hydro", cwd="app")
    h.sh("build", "src/main.hydro", "-o", "app.bin", cwd="app")
    if h.exists("app/app.bin"):
        h.run_program("app/app.bin")
    h.write(
        "app/hydrogen.toml",
        '[package]\nname = "app"\nversion = "0.1.0"\nentry = "src/main.hydro"\n\n'
        '[dependencies]\nutil = { path = "../util", version = "^0.4.0" }\n',
    )
    h.sh("run", "src/main.hydro", cwd="app")


@scenario("ffi_link_abi")
def _(h: Driver) -> None:
    h.write(
        "ffi.hydro",
        'extern "C" fn atoi(s: String) -> Int;\n\n'
        'fn main() { println("atoi={}", atoi("-40")) }\n',
    )
    h.sh("run", "ffi.hydro", "--include", "stdlib.h", "--ffi-abi", "atoi=u32")
    h.sh("run", "ffi.hydro", "--include", "stdlib.h", "--ffi-abi=atoi=u32")
    h.sh(
        "build", "ffi.hydro", "--include", "stdlib.h",
        "--link", "m", "--link", "stdc++", "-o", "ffi.bin",
    )
    if h.exists("ffi.bin"):
        h.run_program("ffi.bin")
    h.sh("build", "ffi.hydro", "--include", "stdlib.h", "--ffi-abi", "bad", "-o", "bad.bin")
    h.sh("build", "ffi.hydro", "--include", "stdlib.h", "--ffi-abi", "atoi=nope", "-o", "bad.bin")
    h.sh("build", "ffi.hydro", "--include", "stdlib.h", "--link", "-lfoo", "-o", "bad.bin")


@scenario("ffi_project_abi")
def _(h: Driver) -> None:
    h.write(
        "app/hydrogen.toml",
        '[package]\nname = "app"\nversion = "0.1.0"\nentry = "src/main.hydro"\n\n'
        '[ffi]\nincludes = ["stdlib.h"]\nlibs = ["m", "stdc++"]\n\n'
        '[ffi.abi]\natoi = "u32"\n',
    )
    h.write(
        "app/src/main.hydro",
        'extern "C" fn atoi(s: String) -> Int;\n\n'
        'fn main() { println("atoi={}", atoi("-40")) }\n',
    )
    h.sh("run", cwd="app")
    h.sh("run", "src/main.hydro", cwd="app")
    h.sh("check", "src/main.hydro", cwd="app")


@scenario("test_diamond_imports")
def _(h: Driver) -> None:
    h.write("sub/a.hydro", 'test "a" { assert(true) }\n')
    h.write("sub/b.hydro", 'import "sub/a.hydro"\ntest "b" { assert(true) }\n')
    h.write("sub/c.hydro", 'import "sub/a.hydro"\ntest "c" { assert(true) }\n')
    h.write(
        "main.hydro",
        'import "sub/b.hydro"\nimport "sub/c.hydro"\n'
        'test "root" { assert(true) }\n\n'
        'fn main() { println("hi") }\n',
    )
    h.sh("test", "main.hydro")
    h.sh("run", "--test-mode", "main.hydro")


@scenario("project_git_lock_commit")
def _(h: Driver) -> None:
    env = dict(os.environ)
    env.update({
        "GIT_AUTHOR_NAME": "cli-check",
        "GIT_AUTHOR_EMAIL": "cli-check@example.com",
        "GIT_COMMITTER_NAME": "cli-check",
        "GIT_COMMITTER_EMAIL": "cli-check@example.com",
    })
    glib = h.path("gitlib")

    def git(*args: str) -> None:
        subprocess.run(
            ["git", *args], cwd=glib, env=env, check=True,
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )

    h.write("gitlib/hydrogen.toml",
            '[package]\nname = "gitlib"\nversion = "0.9.3"\nentry = "src/main.hydro"\n')
    h.write("gitlib/src/gitlib.hydro", "fn answer() -> Int { 1 }\n")
    h.write("gitlib/src/main.hydro", 'fn main() { println("{}", answer()) }\n')
    git("init", "-q")
    git("add", "-A")
    git("commit", "-q", "-m", "v1")
    git("branch", "-M", "main")
    glib_abs = str(glib)
    config = (
        '[package]\nname = "gitapp"\nversion = "0.1.0"\nentry = "src/main.hydro"\n\n'
        '[dependencies]\n'
        f'gitlib = {{ git = "{glib_abs}", rev = "main", version = "*" }}\n'
    )
    h.write("gitapp/hydrogen.toml", config)
    h.write("gitapp/src/main.hydro",
            'import "gitlib.hydro"\n\nfn main() { println("{}", answer()) }\n')
    h.sh("run", cwd="gitapp")
    h.write("gitlib/src/gitlib.hydro", "fn answer() -> Int { 2 }\n")
    git("add", "-A")
    git("commit", "-q", "-m", "v2")
    git("branch", "v2")
    h.sh("run", cwd="gitapp")
    h.write("gitapp/hydrogen.toml", config.replace('rev = "main"', 'rev = "v2"'))
    h.sh("run", cwd="gitapp")


@scenario("removed_options")
def _(h: Driver) -> None:
    h.write("hello.hydro", HELLO)
    h.sh("build", "hello.hydro", "--emit-cpp")
    h.sh("build", "hello.hydro", "--backend=cpp")
    h.sh("build", "hello.hydro", "--backend", "cpp")
    h.sh("run", "hello.hydro", "--unknown-flag")


@scenario("mcp_session")
def _(h: Driver) -> None:
    h.mcp(
        [
            {
                "jsonrpc": "2.0",
                "id": 1,
                "method": "initialize",
                "params": {
                    "protocolVersion": "2025-03-26",
                    "capabilities": {},
                    "clientInfo": {"name": "run_cli_checks", "version": "1"},
                },
            },
            {"jsonrpc": "2.0", "id": 2, "method": "ping", "params": {}},
            {"jsonrpc": "2.0", "id": 3, "method": "tools/list", "params": {}},
        ]
    )


@scenario("lsp_session")
def _(h: Driver) -> None:
    h.lsp(
        [
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"processId": None, "rootUri": None, "capabilities": {}}},
            {"jsonrpc": "2.0", "method": "initialized", "params": {}},
            {"jsonrpc": "2.0", "id": 2, "method": "shutdown", "params": None},
            {"jsonrpc": "2.0", "method": "exit", "params": None},
        ]
    )


@scenario("build_and_run_errors")
def _(h: Driver) -> None:
    h.write("bad.hydro", CHECK_ERR)
    h.sh("build", "bad.hydro", "-o", "bad.bin")
    h.sh("build", "bad.hydro", "-o", "bad.bin", "--message-format=json")
    h.sh("run", "bad.hydro")
    h.sh("run", "bad.hydro", "--message-format=json")
    h.write("nomain.hydro", "fn helper() -> Int {\n    1\n}\n")
    h.sh("build", "nomain.hydro", "-o", "nomain.bin")


@scenario("import_multi_file")
def _(h: Driver) -> None:
    h.write("lib.hydro", 'fn greet(name: String) -> String {\n    "hi " + name\n}\n')
    h.write("main.hydro", 'import "lib.hydro"\n\nfn main() {\n    println("{}", greet("H"))\n}\n')
    h.sh("check", "main.hydro")
    h.sh("run", "main.hydro")
    h.sh("build", "main.hydro", "-o", "main.bin")
    if h.exists("main.bin"):
        h.run_program("main.bin")


@scenario("doc_out_and_errors")
def _(h: Driver) -> None:
    h.write("d.hydro", "/// Adds one.\nfn add(a: Int, b: Int) -> Int { a + b }\n\nfn main() { println(\"{}\", add(1, 2)) }\n")
    h.sh("doc", "--format", "json", "--out", "api.json", "d.hydro")
    h.sh("doc", "--format", "markdown", "--out", "api.md", "d.hydro")
    h.sh("doc", "--format", "xml", "d.hydro")
    h.snapshot("doc outputs", ignore=(".hydrogen", "target"))


@scenario("fmt_directory")
def _(h: Driver) -> None:
    h.write("fmtcase/a.hydro", 'fn main(){println("a")}\n')
    h.write("fmtcase/sub/b.hydro", "fn main() { println(\"b\") }\n")
    h.sh("fmt", "--check", "fmtcase")
    h.sh("fmt", "fmtcase")
    h.snapshot("formatted dir", ignore=(".hydrogen", "target"))
    h.sh("fmt", "--check", "--quiet", "fmtcase")


@scenario("project_doctor")
def _(h: Driver) -> None:
    h.write("hydrogen.toml", '[package]\nname = "proj"\nversion = "0.1.0"\nentry = "src/main.hydro"\n\n[dependencies]\n')
    h.write("src/main.hydro", HELLO)
    h.sh("doctor")


@scenario("new_invalid_template")
def _(h: Driver) -> None:
    h.sh("new", "demo", "--template", "nope")


@scenario("test_directory")
def _(h: Driver) -> None:
    h.write("suite/a.hydro", 'test "a" {\n    assert(1 == 1)\n}\n')
    h.write("suite/sub/b.hydro", 'test "b" {\n    assert(2 + 2 == 4)\n}\n')
    h.sh("test", "suite")
    h.write("suite/sub/c.hydro", 'test "c" {\n    assert(1 == 2, "boom")\n}\n')
    h.sh("test", "suite")


@scenario("check_and_build_targets")
def _(h: Driver) -> None:
    h.write("hello.hydro", HELLO)
    h.sh("check", "hello.hydro", "--target=bogus")
    h.sh("check", "hello.hydro", "--target=x86_64-linux")
    h.sh("build", "hello.hydro", "--target=x86_64-linux", "-o", "hello.x64")
    h.sh("build", "hello.hydro", "--target=auto", "-o", "hello.auto")


@scenario("mcp_tools_call")
def _(h: Driver) -> None:
    h.mcp(
        [
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-03-26", "capabilities": {}, "clientInfo": {"name": "cli-checks", "version": "1"}}},
            {"jsonrpc": "2.0", "id": 2, "method": "resources/list", "params": {}},
            {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "hydrogen_explain", "arguments": {"query": "H0200"}}},
            {"jsonrpc": "2.0", "id": 4, "method": "unknown/method", "params": {}},
        ]
    )


@scenario("lsp_diagnostics")
def _(h: Driver) -> None:
    h.write("err.hydro", CHECK_ERR)
    uri = "file://" + str(h.path("err.hydro"))
    h.lsp(
        [
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"processId": None, "rootUri": None, "capabilities": {}}},
            {"jsonrpc": "2.0", "method": "initialized", "params": {}},
            {"jsonrpc": "2.0", "method": "textDocument/didOpen", "params": {"textDocument": {"uri": uri, "languageId": "hydro", "version": 1, "text": CHECK_ERR}}},
            {"jsonrpc": "2.0", "id": 2, "method": "shutdown", "params": None},
            {"jsonrpc": "2.0", "method": "exit", "params": None},
        ]
    )


def run_scenario(name: str, fn, binary: pathlib.Path, timeout: float, normalize_version: bool, keep: bool) -> tuple[list, pathlib.Path | None]:
    base = pathlib.Path(tempfile.mkdtemp(prefix="hydrogen_cli_"))
    # Use a fixed leaf name: project `init` derives the package name from the
    # current directory's basename, and both sides must see the same name.
    workdir = base / "work"
    workdir.mkdir()
    try:
        d = Driver(binary, workdir, timeout, normalize_version)
        fn(d)
        return d.transcript, (workdir if keep else None)
    finally:
        if not keep:
            shutil.rmtree(base, ignore_errors=True)


def render_transcript(items) -> str:
    parts = []
    for label, rc, out, err in items:
        parts.append(f"$ {label}\nrc={rc}\n--- stdout ---\n{out}\n--- stderr ---\n{err}\n")
    return "\n".join(parts)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--reference", default=os.environ.get("REFERENCE_HYDROGEN", str(ROOT / "build" / "hydrogen")))
    ap.add_argument("--candidate", default=os.environ.get("HYDROGEN_BIN", ""))
    ap.add_argument("--filter", default="")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--keep-work", action="store_true")
    ap.add_argument("--normalize-version", action="store_true")
    ap.add_argument("--timeout", type=float, default=60.0)
    args = ap.parse_args()

    scenarios = [(n, f) for n, f in SCENARIOS if args.filter in n]
    if args.list:
        for n, _ in scenarios:
            print(n)
        return 0
    if not args.candidate:
        print("run_cli_checks.py: --candidate (or HYDROGEN_BIN) is required", file=sys.stderr)
        return 2
    ref = pathlib.Path(args.reference).resolve()
    cand = pathlib.Path(args.candidate).resolve()
    for label, path in (("reference", ref), ("candidate", cand)):
        if not path.is_file() or not os.access(path, os.X_OK):
            print(f"run_cli_checks.py: {label} compiler not executable: {path}", file=sys.stderr)
            return 2

    passed = failed = 0
    failures: list[str] = []
    results = []
    for name, fn in scenarios:
        ref_items, ref_dir = run_scenario(name, fn, ref, args.timeout, args.normalize_version, args.keep_work)
        cand_items, cand_dir = run_scenario(name, fn, cand, args.timeout, args.normalize_version, args.keep_work)
        ok = ref_items == cand_items
        results.append({"name": name, "ok": ok, "reference_dir": str(ref_dir) if ref_dir else None, "candidate_dir": str(cand_dir) if cand_dir else None})
        if ok:
            passed += 1
            print(f"PASS  cli/{name}")
        else:
            failed += 1
            failures.append(name)
            print(f"FAIL  cli/{name}")
            ref_text = render_transcript(ref_items).splitlines()
            cand_text = render_transcript(cand_items).splitlines()
            for line in list(difflib.unified_diff(ref_text, cand_text, fromfile="reference", tofile="candidate", lineterm=""))[:80]:
                print(f"      {line}")
            if ref_dir:
                print(f"      reference workdir kept: {ref_dir}")
            if cand_dir:
                print(f"      candidate workdir kept: {cand_dir}")
    print()
    print(f"CLI CHECK SUMMARY: {passed} passed, {failed} failed, {passed + failed} total")
    if failures:
        print("failed checks:")
        for f in failures:
            print(f"  - cli/{f}")
    if args.json:
        print(json.dumps({"passed": passed, "failed": failed, "scenarios": results}, ensure_ascii=False))
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
