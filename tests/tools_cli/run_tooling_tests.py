#!/usr/bin/env python3
"""Tests for the 1.5 learning/tooling CLI: diagnostics codes, JSON diagnostics,
`hydrogen explain`, `hydrogen doc`, `hydrogen doctor`, `hydrogen tour`, and
`hydrogen new --template`.

Run from anywhere:
    python3 tests/tools_cli/run_tooling_tests.py
    HYDROGEN_BIN=/path/to/hydrogen python3 tests/tools_cli/run_tooling_tests.py
"""
from __future__ import annotations

import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
HYDROGEN = pathlib.Path(os.environ.get("HYDROGEN_BIN") or (ROOT / "build" / "hydrogen"))
COMPILE_FAIL = ROOT / "tests" / "compile_fail"
DIAG_DOC = ROOT / "docs" / "DIAGNOSTICS.md"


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
                for line in detail.rstrip().splitlines()[:12]:
                    print(f"      {line}")

    def summary(self) -> int:
        print(f"\n{self.passed} passed, {self.failed} failed")
        if self.failures:
            print("failed checks:")
            for f in self.failures:
                print(f"  - {f}")
        return 1 if self.failed else 0


def run(args: list[str], *, cwd: str | None = None, stdin: str | None = None,
        timeout: int = 60,
        env: dict[str, str] | None = None) -> subprocess.CompletedProcess:
    child_env = None
    if env is not None:
        child_env = os.environ.copy()
        child_env.update(env)
    return subprocess.run(args, cwd=cwd, input=stdin, capture_output=True, text=True,
                          timeout=timeout, env=child_env)


def test_diagnostics(res: Results, tmp: pathlib.Path) -> None:
    bad = tmp / "bad.hydro"
    bad.write_text('fn main() {\n    let x: Int = "hi"\n}\n')

    p = run([str(HYDROGEN), "check", str(bad)])
    ok = (p.returncode == 1 and "error: [H0200]" in p.stderr and "= help:" in p.stderr
          and "^" in p.stderr and "type mismatch" in p.stderr)
    res.check("diag/human-format", ok, p.stdout + p.stderr)

    p = run([str(HYDROGEN), "check", str(bad), "--message-format=json"])
    ok = p.returncode == 1
    detail = p.stdout + p.stderr
    obj = None
    if ok:
        lines = [l for l in p.stderr.splitlines() if l.strip()]
        try:
            obj = json.loads(lines[-1])
        except Exception as e:  # noqa: BLE001
            ok = False
            detail += f"\ncannot parse JSON line: {e}"
            obj = None
    if ok and isinstance(obj, dict):
        for key in ("severity", "code", "title", "message", "file", "line", "column", "source", "help"):
            if key not in obj:
                ok = False
                detail += f"\nmissing JSON field {key}"
        if ok:
            ok = (obj["severity"] == "error" and obj["code"] == "H0200"
                  and obj["line"] == 2 and obj["column"] >= 1
                  and "type mismatch" in obj["message"]
                  and str(bad) in obj["file"]
                  and "let x: Int" in obj["source"]
                  and obj["help"])
    res.check("diag/json-format", ok, detail)

    p = run([str(HYDROGEN), "check", str(bad), "--message-format", "json"])
    res.check("diag/json-format-space-syntax", p.returncode == 1 and '"code":"H0200"' in p.stderr,
              p.stdout + p.stderr)

    # Whole compile_fail corpus: every error must classify to a documented,
    # non-internal code, and the expected message must still be present.
    documented = DIAG_DOC.read_text() if DIAG_DOC.exists() else ""
    files = sorted(COMPILE_FAIL.glob("*.hydro"))
    bad_json = []
    internal = []
    undocumented = set()
    wrong_msg = []
    for f in files:
        p = run([str(HYDROGEN), "check", str(f), "--message-format=json"], timeout=30)
        lines = [l for l in p.stderr.splitlines() if l.strip()]
        if p.returncode == 0 or not lines:
            bad_json.append(f.name)
            continue
        try:
            obj = json.loads(lines[-1])
        except Exception:  # noqa: BLE001
            bad_json.append(f.name)
            continue
        code = obj.get("code", "")
        if not re.fullmatch(r"H\d{4}", code):
            bad_json.append(f.name)
            continue
        if code == "H0900":
            internal.append(f"{f.name}: {obj.get('message', '')[:80]}")
        if f"`{code}`" not in documented:
            undocumented.add(code)
        err_file = f.with_suffix(".err")
        if err_file.exists():
            want = err_file.read_text().strip().splitlines()[0].strip()
            if want and want not in obj.get("message", ""):
                wrong_msg.append(f"{f.name}: missing {want[:60]!r}")
    detail = ""
    if bad_json:
        detail += "bad json: " + ", ".join(bad_json[:8]) + "\n"
    if internal:
        detail += "classified as H0900: " + "; ".join(internal[:8]) + "\n"
    if undocumented:
        detail += "codes missing from docs/DIAGNOSTICS.md: " + ", ".join(sorted(undocumented)) + "\n"
    if wrong_msg:
        detail += "message mismatch: " + "; ".join(wrong_msg[:5])
    ok = not bad_json and not internal and not undocumented and not wrong_msg
    res.check(f"diag/compile-fail-corpus ({len(files)} files)", ok, detail)

    # Method/format error code mapping samples (H0204 / H0701 / H0400 / H0303).
    samples = [
        ("H0303", "fn main() {\n    let x = 1\n    x = 2\n}\n"),
        ("H0400", "enum E { A, B }\nfn main() {\n    let e = E::A\n    match e {\n        E::A => println(\"a\"),\n    }\n}\n"),
        ("H0502", "struct Node { next: Node }\nfn main() {}\n"),
        ("H0700", "fn main() {\n    let p = 0 as *mut Int\n    let v = p.read()\n}\n"),
    ]
    sample_bad = []
    for want_code, src in samples:
        f = tmp / f"sample_{want_code}.hydro"
        f.write_text(src)
        p = run([str(HYDROGEN), "check", str(f), "--message-format=json"])
        got = None
        for l in p.stderr.splitlines():
            try:
                got = json.loads(l).get("code")
            except Exception:  # noqa: BLE001
                pass
        if p.returncode != 1 or got != want_code:
            sample_bad.append(f"{want_code}: rc={p.returncode} got={got} err={p.stderr[:120]!r}")
    res.check("diag/sample-code-mapping", not sample_bad, "\n".join(sample_bad))


def test_explain(res: Results, tmp: pathlib.Path) -> None:
    p = run([str(HYDROGEN), "explain", "--list"])
    res.check("explain/list", p.returncode == 0 and "H0200" in p.stdout and "mutability" in p.stdout
              and "Topics:" in p.stdout, p.stdout + p.stderr)

    p = run([str(HYDROGEN), "explain", "--list", "--json"])
    ok = p.returncode == 0
    detail = p.stdout + p.stderr
    try:
        obj = json.loads(p.stdout)
        codes = {c["code"] for c in obj["codes"]}
        topics = set(obj["topics"])
        ok = ok and "H0200" in codes and "mutability" in topics and len(codes) >= 30
    except Exception as e:  # noqa: BLE001
        ok = False
        detail += f"\n{e}"
    res.check("explain/list-json", ok, detail)

    for query, needles in [
        ("H0200", ["类型不匹配", "to_float()"]),
        ("h0200", ["类型不匹配"]),
        ("H0700", ["unsafe"]),
        ("mutability", ["var"]),
        ("strings", ["UTF-8"]),
        ("memory", ["bump"]),
    ]:
        p = run([str(HYDROGEN), "explain", query])
        ok = p.returncode == 0 and all(n in p.stdout for n in needles)
        res.check(f"explain/{query}", ok, p.stdout[-400:] + p.stderr)

    p = run([str(HYDROGEN), "explain", "H0200", "--json"])
    ok = p.returncode == 0
    try:
        obj = json.loads(p.stdout)
        ok = ok and obj.get("code") == "H0200" and obj.get("title") and obj.get("text")
    except Exception:  # noqa: BLE001
        ok = False
    res.check("explain/json", ok, p.stdout + p.stderr)

    p = run([str(HYDROGEN), "explain", "no-such-topic"])
    res.check("explain/unknown", p.returncode == 1 and "unknown code or topic" in p.stderr,
              p.stdout + p.stderr)

    p = run([str(HYDROGEN), "explain", "--bogus"])
    res.check("explain/bad-option", p.returncode == 2, p.stdout + p.stderr)


DOC_FIXTURE = '''//! Sample module docs line 1.
//! Sample module docs line 2.

/// A 2D point.
///
/// Coordinates are integers.
struct Point {
    x: Int,
    y: Int,
}

/// Sum the coordinates of a point.
fn sum(p: Point) -> Int {
    p.x + p.y
}

impl Point {
    /// Return x doubled.
    fn double_x(self) -> Int {
        self.x * 2
    }
}

/// Maximum of two ints.
fn
max2(a: Int, b: Int) -> Int {
    if a > b { a } else { b }
}

test "sum works" {
    assert(sum(Point { x: 1, y: 2 }) == 3)
}
'''


def test_doc(res: Results, tmp: pathlib.Path) -> None:
    fixture = tmp / "docfix" / "sample.hydro"
    fixture.parent.mkdir(parents=True, exist_ok=True)
    fixture.write_text(DOC_FIXTURE)

    p = run([str(HYDROGEN), "doc", "--format=json", str(fixture.parent)])
    ok = p.returncode == 0
    detail = p.stdout + p.stderr
    syms = []
    if ok:
        try:
            obj = json.loads(p.stdout)
            syms = obj["symbols"]
            by_name = {}
            for s in syms:
                by_name.setdefault(s["name"], []).append(s)
            point = by_name.get("Point") or []
            ok = (any(s["kind"] == "struct" and "A 2D point." in s["doc"] for s in point)
                  and any(s["name"] == "sum" and s["kind"] == "fn"
                          and "Sum the coordinates" in s["doc"] for s in syms)
                  and any(s["name"] == "Point::double_x" and s["kind"] == "method"
                          and "Return x doubled." in s["doc"]
                          and s["signature"].startswith("fn double_x") for s in syms)
                  and any(s["name"] == "max2" and s["signature"].startswith("fn max2(a: Int, b: Int) -> Int")
                          for s in syms)
                  and any(s["kind"] == "test" and s["name"] == "sum works" for s in syms)
                  and any(s["kind"] == "module" and "Sample module docs line 1." in s["doc"]
                          and "Sample module docs line 2." in s["doc"] for s in syms))
        except Exception as e:  # noqa: BLE001
            ok = False
            detail += f"\n{e}"
    res.check("doc/json-symbols", ok, detail)

    p = run([str(HYDROGEN), "doc", str(fixture.parent)])
    ok = (p.returncode == 0 and "### `Point::double_x`" in p.stdout
          and "### `sum`" in p.stdout and "A 2D point." in p.stdout
          and "```hydro" in p.stdout)
    res.check("doc/markdown", ok, p.stderr + p.stdout[:400])

    out_file = tmp / "api.json"
    p = run([str(HYDROGEN), "doc", "--format=json", "--out", str(out_file), str(fixture.parent)])
    ok = p.returncode == 0 and out_file.exists() and "wrote " in p.stdout
    if ok:
        try:
            json.loads(out_file.read_text())
        except Exception:  # noqa: BLE001
            ok = False
    res.check("doc/out-file", ok, p.stdout + p.stderr)

    p = run([str(HYDROGEN), "doc", "--format=xml", str(fixture.parent)])
    res.check("doc/bad-format", p.returncode == 2 and "unknown doc format" in p.stderr,
              p.stdout + p.stderr)

    # Real stdlib: scanning must succeed and report symbols.
    p = run([str(HYDROGEN), "doc", "--format=json", str(ROOT / "stdlib")])
    ok = p.returncode == 0
    count = 0
    if ok:
        try:
            syms = json.loads(p.stdout)["symbols"]
            count = len(syms)
            ok = count > 100
        except Exception:  # noqa: BLE001
            ok = False
    res.check(f"doc/stdlib-scan ({count} symbols)", ok, p.stderr[:400])


def test_doctor(res: Results, tmp: pathlib.Path) -> None:
    p = run([str(HYDROGEN), "doctor"])
    ok = (p.returncode == 0 and "Hydrogen doctor" in p.stdout and "host:" in p.stdout
          and "supported targets: aarch64-linux, x86_64-linux, x86_64-windows" in p.stdout
          and "Next steps:" in p.stdout)
    res.check("doctor/basic", ok, p.stdout + p.stderr)
    proj = tmp / "projdoc"
    proj.mkdir()
    (proj / "hydrogen.toml").write_text('[package]\nname = "docproj"\nversion = "0.1.0"\nentry = "main.hydro"\n')
    p = run([str(HYDROGEN), "doctor"], cwd=str(proj))
    res.check("doctor/project-detection",
              p.returncode == 0 and "hydrogen.toml found" in p.stdout, p.stdout + p.stderr)
    p = run([str(HYDROGEN), "doctor", "--bogus"])
    res.check("doctor/bad-option", p.returncode == 2, p.stdout + p.stderr)


def test_tour(res: Results, tmp: pathlib.Path) -> None:
    p = run([str(HYDROGEN), "tour", "--list"])
    ok = p.returncode == 0 and all(f"Lesson {n}:" in p.stdout for n in range(1, 11))
    res.check("tour/list", ok, p.stdout + p.stderr)

    p = run([str(HYDROGEN), "tour", "--self-test"], timeout=180)
    res.check("tour/self-test",
              p.returncode == 0 and "all 10 lessons passed self-test" in p.stdout,
              p.stdout + p.stderr)

    tourdir = tmp / "tourdir"
    p = run([str(HYDROGEN), "tour", "--dir", str(tourdir)], stdin="s\nq\n", timeout=60)
    first = tourdir / "lesson-1-hello.hydro"
    ok = (p.returncode == 0 and "skipped Lesson 1" in p.stdout and first.exists()
          and 'println("Hello, World!")' in first.read_text())
    res.check("tour/interactive-skip-quit", ok, p.stdout[-500:] + p.stderr)

    # Pre-edit lesson 1 to the passing solution, then press Enter -> PASS.
    first.write_text('fn main() {\n    println("Hello, Hydrogen!")\n}\n')
    p = run([str(HYDROGEN), "tour", "--lesson", "1", "--dir", str(tourdir)], stdin="\n",
            timeout=60)
    res.check("tour/interactive-check-pass",
              p.returncode == 0 and "PASS! Lesson 1: Hello, Hydrogen" in p.stdout,
              p.stdout[-600:] + p.stderr)

    p = run([str(HYDROGEN), "tour", "--lesson", "99", "--dir", str(tourdir)])
    res.check("tour/bad-lesson", p.returncode == 2, p.stdout + p.stderr)


def test_new_templates(res: Results, tmp: pathlib.Path) -> None:
    cli_dir = tmp / "cliapp"
    p = run([str(HYDROGEN), "new", str(cli_dir), "--template", "cli"])
    ok = (p.returncode == 0 and (cli_dir / "hydrogen.toml").exists()
          and (cli_dir / "src" / "main.hydro").exists())
    res.check("new/cli-scaffold", ok, p.stdout + p.stderr)

    p = run([str(HYDROGEN), "run", "--", "--name", "Hydrogen"], cwd=str(cli_dir))
    res.check("new/cli-run",
              p.returncode == 0 and p.stdout.strip().splitlines()
              and p.stdout.splitlines()[0] == "Hello, Hydrogen!",
              p.stdout + p.stderr)
    p = run([str(HYDROGEN), "run", "--", "one", "two", "--name", "H"], cwd=str(cli_dir))
    res.check("new/cli-args",
              p.returncode == 0 and "Hello, H!" in p.stdout and "you said: one two" in p.stdout,
              p.stdout + p.stderr)
    p = run([str(HYDROGEN), "test"], cwd=str(cli_dir))
    res.check("new/cli-test",
              p.returncode == 0 and "all test files passed" in p.stdout, p.stdout + p.stderr)

    lib_dir = tmp / "libapp"
    p = run([str(HYDROGEN), "new", "--template=lib", str(lib_dir)])
    res.check("new/lib-scaffold", p.returncode == 0 and (lib_dir / "src" / "lib.hydro").exists(),
              p.stdout + p.stderr)
    p = run([str(HYDROGEN), "run"], cwd=str(lib_dir))
    ok = (p.returncode == 0 and "point sum = 7" in p.stdout and "add = 5" in p.stdout
          and "average = 4" in p.stdout)
    res.check("new/lib-run", ok, p.stdout + p.stderr)
    p = run([str(HYDROGEN), "test"], cwd=str(lib_dir))
    res.check("new/lib-test",
              p.returncode == 0 and "3 passed, 0 failed" in p.stdout
              and "all test files passed" in p.stdout, p.stdout + p.stderr)

    p = run([str(HYDROGEN), "new", str(tmp / "badapp"), "--template", "nope"])
    res.check("new/bad-template", p.returncode == 2 and "unknown template" in p.stderr,
              p.stdout + p.stderr)

    plain = tmp / "plainapp"
    p = run([str(HYDROGEN), "new", str(plain)])
    ok = p.returncode == 0 and "created basic project" in p.stdout
    if ok:
        q = run([str(HYDROGEN), "run"], cwd=str(plain))
        ok = q.returncode == 0 and q.stdout.strip() == "Hello from plainapp!"
    else:
        q = p
    res.check("new/basic-default", ok, p.stdout + q.stdout + q.stderr)


def test_mcp(res: Results, tmp: pathlib.Path) -> None:
    good = tmp / "mcp_good.hydro"
    good.write_text('fn main() {\n    println("mcp hello")\n}\n')
    bad = tmp / "mcp_bad.hydro"
    bad.write_text('fn main() {\n    let x: Int = "s"\n}\n')
    msgs = [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize",
         "params": {"protocolVersion": "2025-03-26", "capabilities": {},
                    "clientInfo": {"name": "tooling-tests", "version": "1"}}},
        {"jsonrpc": "2.0", "method": "notifications/initialized"},
        {"jsonrpc": "2.0", "id": 2, "method": "ping"},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/list"},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call",
         "params": {"name": "hydrogen_explain", "arguments": {"query": "H0200"}}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call",
         "params": {"name": "hydrogen_check", "arguments": {"path": str(bad)}}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call",
         "params": {"name": "hydrogen_check", "arguments": {"path": str(good)}}},
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call",
         "params": {"name": "hydrogen_run", "arguments": {"path": str(good)}}},
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call",
         "params": {"name": "hydrogen_no_such_tool", "arguments": {}}},
        {"jsonrpc": "2.0", "id": 9, "method": "resources/list"},
        {"jsonrpc": "2.0", "id": 10, "method": "resources/read",
         "params": {"uri": "hydrogen://docs/SPEC.md"}},
        {"jsonrpc": "2.0", "id": 11, "method": "resources/read",
         "params": {"uri": "hydrogen://nope"}},
    ]
    payload = "\n".join(json.dumps(m) for m in msgs) + "\nnot-json\n"
    p = run([str(HYDROGEN), "mcp"], stdin=payload, timeout=120)
    ok = p.returncode == 0
    detail = p.stderr[:400]
    by_id = {}
    parse_error = None
    for line in p.stdout.splitlines():
        if not line.strip():
            continue
        try:
            obj = json.loads(line)
        except Exception as e:  # noqa: BLE001
            ok = False
            detail += f"\nbad response line: {e}: {line[:100]}"
            continue
        if obj.get("id") is None and "error" in obj:
            parse_error = obj["error"]
        elif "id" in obj:
            by_id[obj["id"]] = obj
    if len(by_id) >= 13:
        ok = False
        detail += f"\nexpected 12 id responses (plus 1 parse error), got {len(by_id)}"

    def result(i):
        return by_id.get(i, {}).get("result")

    def err(i):
        return by_id.get(i, {}).get("error")

    init = result(1) or {}
    ok = ok and init.get("serverInfo", {}).get("name") == "hydrogen" and "tools" in init.get("capabilities", {})
    ok = ok and result(2) == {}
    tools = (result(3) or {}).get("tools", [])
    names = {t.get("name") for t in tools}
    ok = ok and {"hydrogen_check", "hydrogen_build", "hydrogen_run", "hydrogen_test",
                 "hydrogen_fmt", "hydrogen_explain", "hydrogen_doc", "hydrogen_doctor"} <= names
    ok = ok and all(t.get("inputSchema", {}).get("type") == "object" for t in tools)
    res.check("mcp/initialize-ping-tools", ok, detail + "\n" + p.stdout[:400])

    explain = (result(4) or {}).get("content", [{}])[0].get("text", "")
    res.check("mcp/tool-explain", "H0200" in explain and "类型不匹配" in explain, explain[:200])

    bad_text = (result(5) or {}).get("content", [{}])[0].get("text", "")
    bad_is_err = (result(5) or {}).get("isError")
    ok = (bad_is_err is True and "exit_code: 1" in bad_text and '"code":"H0200"' in bad_text)
    res.check("mcp/tool-check-diagnostic", ok, bad_text[:300])

    good_text = (result(6) or {}).get("content", [{}])[0].get("text", "")
    good_is_err = (result(6) or {}).get("isError")
    res.check("mcp/tool-check-ok", good_is_err is False and "exit_code: 0" in good_text,
              good_text[:200])

    run_text = (result(7) or {}).get("content", [{}])[0].get("text", "")
    res.check("mcp/tool-run",
              (result(7) or {}).get("isError") is False and "mcp hello" in run_text,
              run_text[:200])

    e8 = err(8) or {}
    res.check("mcp/tool-unknown-error", e8.get("code") == -32602, str(e8))

    resources = (result(9) or {}).get("resources", [])
    uris = {r.get("uri") for r in resources}
    read10 = (result(10) or {}).get("contents", [{}])[0]
    ok = ("hydrogen://docs/SPEC.md" in uris and read10.get("uri") == "hydrogen://docs/SPEC.md"
          and len(read10.get("text", "")) > 1000)
    res.check("mcp/resources", ok, f"uris={sorted(uris)[:6]} read_len={len(read10.get('text',''))}")

    e11 = err(11) or {}
    ok = e11.get("code") == -32002 and parse_error is not None and parse_error.get("code") == -32700
    res.check("mcp/resource-missing-and-parse-error", ok,
              f"e11={e11} parse_error={parse_error}")


def test_settings(res: Results, tmp: pathlib.Path) -> None:
    """1.6.0: config command, settings precedence, localization and color."""
    empty = tmp / "settings-empty"
    empty.mkdir()
    bad_text = 'fn main() {\n    let x: Int = "hi"\n}\n'
    (empty / "bad.hydro").write_text(bad_text)
    (empty / "hello.hydro").write_text('fn main() { println("hello-settings") }\n')

    def clean_env(config: pathlib.Path, **extra: str) -> dict[str, str]:
        env = {
            "HYDROGEN_CONFIG": str(config),
            "HYDROGEN_LANG": "",
            "HYDROGEN_COLOR": "",
            "HYDROGEN_DEFAULT_TARGET": "",
            "HYDROGEN_MESSAGE_FORMAT": "",
            "NO_COLOR": "",
        }
        env.update(extra)
        return env

    cfg = tmp / "settings-config.toml"
    env = clean_env(cfg)
    p = run([str(HYDROGEN), "config", "list"], cwd=str(empty), env=env)
    res.check("config/defaults",
              p.returncode == 0 and "lang = en" in p.stdout and "color = auto" in p.stdout
              and "default-target = auto" in p.stdout and "message-format = human" in p.stdout
              and "# default" in p.stdout and str(cfg) in p.stdout,
              p.stdout + p.stderr)
    p = run([str(HYDROGEN), "config", "path"], cwd=str(empty), env=env)
    res.check("config/path", p.returncode == 0 and p.stdout.strip() == str(cfg),
              p.stdout + p.stderr)

    p1 = run([str(HYDROGEN), "config", "set", "lang", "zh-CN"], cwd=str(empty), env=env)
    p2 = run([str(HYDROGEN), "config", "get", "lang"], cwd=str(empty), env=env)
    p3 = run([str(HYDROGEN), "config", "list"], cwd=str(empty), env=env)
    res.check("config/set-get-list",
              p1.returncode == 0 and "set lang = zh-CN" in p1.stdout
              and cfg.is_file() and 'lang = "zh-CN"' in cfg.read_text()
              and p2.returncode == 0 and p2.stdout.strip() == "zh-CN"
              and "lang = zh-CN    # global" in p3.stdout,
              p1.stdout + p1.stderr + p2.stdout + p3.stdout + p3.stderr)

    p = run([str(HYDROGEN), "config", "set", "color", "always"], cwd=str(empty), env=env)
    p2 = run([str(HYDROGEN), "config", "set", "default-target", "win64"], cwd=str(empty), env=env)
    p3 = run([str(HYDROGEN), "config", "set", "message-format", "JSON"], cwd=str(empty), env=env)
    q1 = run([str(HYDROGEN), "config", "get", "default-target"], cwd=str(empty), env=env)
    q2 = run([str(HYDROGEN), "config", "get", "message-format"], cwd=str(empty), env=env)
    res.check("config/normalize-values",
              p.returncode == 0 and p2.returncode == 0 and p3.returncode == 0
              and p2.stdout.strip() == "set default-target = x86_64-windows"
              and p3.stdout.strip() == "set message-format = json"
              and q1.stdout.strip() == "x86_64-windows" and q2.stdout.strip() == "json",
              p.stdout + p2.stdout + p3.stdout + q1.stdout + q2.stdout)

    p = run([str(HYDROGEN), "config", "unset", "lang"], cwd=str(empty), env=env)
    q = run([str(HYDROGEN), "config", "get", "lang"], cwd=str(empty), env=env)
    res.check("config/unset", p.returncode == 0 and "unset lang" in p.stdout
              and q.stdout.strip() == "en" and 'lang = ' not in cfg.read_text(),
              p.stdout + p.stderr + q.stdout)

    p1 = run([str(HYDROGEN), "config", "set", "lang", "fr"], cwd=str(empty), env=env)
    p2 = run([str(HYDROGEN), "config", "set", "bogus", "x"], cwd=str(empty), env=env)
    p3 = run([str(HYDROGEN), "config", "get", "bogus"], cwd=str(empty), env=env)
    res.check("config/invalid",
              p1.returncode == 2 and "invalid value" in p1.stderr
              and p2.returncode == 2 and "unknown setting" in p2.stderr
              and p3.returncode == 2,
              p1.stderr + p2.stderr + p3.stderr)

    # Diagnostic display language: human and JSON.
    diag_cfg = tmp / "settings-diag-none.toml"
    denv = clean_env(diag_cfg)
    p = run([str(HYDROGEN), "check", "bad.hydro", "--lang", "zh-CN"],
            cwd=str(empty), env=denv)
    res.check("diag/zh-human",
              p.returncode == 1 and "错误: [H0200]" in p.stderr
              and "类型不匹配：期望 Int，实际为 String" in p.stderr
              and "= 帮助: " in p.stderr and "\x1b[" not in p.stderr,
              p.stderr)
    p = run([str(HYDROGEN), "check", "bad.hydro", "--lang", "zh-CN",
             "--message-format=json"], cwd=str(empty), env=denv)
    try:
        obj = json.loads(p.stderr.strip().splitlines()[0])
    except Exception:
        obj = {}
    res.check("diag/zh-json",
              p.returncode == 1 and obj.get("code") == "H0200"
              and obj.get("severity") == "error"
              and obj.get("message") == "类型不匹配：期望 Int，实际为 String"
              and "类型必须完全匹配" in obj.get("help", "")
              and obj.get("title") == "类型不匹配（type mismatch）",
              p.stderr)
    untranslated = COMPILE_FAIL / "global_allocator_duplicate.hydro"
    p = run([str(HYDROGEN), "check", str(untranslated), "--lang", "zh-CN"],
            cwd=str(empty), env=denv)
    res.check("diag/zh-fallback",
              p.returncode == 1 and "错误: [" in p.stderr
              and "duplicate #[global_allocator] attribute" in p.stderr
              and "= 帮助: " in p.stderr and "\x1b[" not in p.stderr,
              p.stderr)

    # Color: environment enables ANSI, CLI --color never overrides it.
    p = run([str(HYDROGEN), "check", "bad.hydro", "--lang", "zh-CN"],
            cwd=str(empty), env=clean_env(diag_cfg, HYDROGEN_COLOR="always"))
    q = run([str(HYDROGEN), "check", "bad.hydro", "--lang", "zh-CN", "--color", "never"],
            cwd=str(empty), env=clean_env(diag_cfg, HYDROGEN_COLOR="always"))
    res.check("diag/color",
              p.returncode == 1 and "\x1b[1;31m" in p.stderr and "\x1b[1;36m" in p.stderr
              and q.returncode == 1 and "\x1b[" not in q.stderr,
              p.stderr + q.stderr)

    # Env setting overrides project; CLI overrides env.
    proj = tmp / "settings-project"
    (proj / "src").mkdir(parents=True)
    (proj / "src" / "bad.hydro").write_text(bad_text)
    (proj / "hydrogen.toml").write_text(
        '[package]\nname = "settingsproj"\nversion = "0.1.0"\nentry = "src/bad.hydro"\n\n'
        '[compiler]\nlang = "en"\ncolor = "never"\ndefault-target = "x86_64-windows"\n'
        'message-format = "human"\n')
    gcfg = tmp / "settings-global-zh.toml"
    gcfg.write_text('lang = "zh-CN"\n')
    penv = clean_env(gcfg)
    p = run([str(HYDROGEN), "config", "list"], cwd=str(proj), env=penv)
    res.check("config/project-override",
              p.returncode == 0 and "lang = en    # project" in p.stdout
              and "default-target = x86_64-windows    # project" in p.stdout,
              p.stdout + p.stderr)
    p = run([str(HYDROGEN), "check", "src/bad.hydro"], cwd=str(proj), env=penv)
    q = run([str(HYDROGEN), "check", "src/bad.hydro"], cwd=str(proj),
            env=clean_env(gcfg, HYDROGEN_LANG="zh-CN"))
    r = run([str(HYDROGEN), "--lang", "en", "check", "src/bad.hydro"], cwd=str(proj),
            env=clean_env(gcfg, HYDROGEN_LANG="zh-CN"))
    res.check("config/precedence",
              p.returncode == 1 and "error: [H0200] type mismatch" in p.stderr
              and q.returncode == 1 and "错误: [H0200] 类型不匹配" in q.stderr
              and r.returncode == 1 and "error: [H0200] type mismatch" in r.stderr,
              p.stderr + q.stderr + r.stderr)

    # default-target setting and CLI override.
    bdir = tmp / "settings-build"
    bdir.mkdir()
    (bdir / "hello.hydro").write_text('fn main() { println("hi") }\n')
    p = run([str(HYDROGEN), "build", "hello.hydro"], cwd=str(bdir),
            env=clean_env(diag_cfg, HYDROGEN_DEFAULT_TARGET="x86_64-windows"))
    q = run([str(HYDROGEN), "build", "hello.hydro", "--default-target", "aarch64-linux"],
            cwd=str(bdir), env=clean_env(diag_cfg, HYDROGEN_DEFAULT_TARGET="x86_64-windows"))
    res.check("config/default-target",
              p.returncode == 0 and (bdir / "hello.exe").exists()
              and "built hello.exe" in p.stdout
              and q.returncode == 0 and (bdir / "hello").exists()
              and "built hello" in q.stdout,
              p.stdout + p.stderr + q.stdout + q.stderr)

    # Program arguments after "--" are not consumed as compiler flags.
    (empty / "args.hydro").write_text(
        'fn main() {\n    let a = args()\n    for i in 1..a.len() {\n'
        '        println("arg {}", a[i])\n    }\n}\n')
    p = run([str(HYDROGEN), "run", "args.hydro", "--", "--lang", "en"],
            cwd=str(empty), env=denv)
    res.check("config/program-args",
              p.returncode == 0 and "arg --lang" in p.stdout and "arg en" in p.stdout,
              p.stdout + p.stderr)

    p = run([str(HYDROGEN), "doctor"], cwd=str(empty),
            env=clean_env(diag_cfg, HYDROGEN_LANG="zh-CN",
                          HYDROGEN_DEFAULT_TARGET="x86_64-windows"))
    res.check("doctor/settings",
              p.returncode == 0 and "settings:" in p.stdout
              and "lang = zh-CN" in p.stdout and "default-target = x86_64-windows" in p.stdout
              and "config file:" in p.stdout and "default target: x86_64-windows" in p.stdout,
              p.stdout + p.stderr)

    # Help/usage text follows the display language (1.6.1).
    p = run([str(HYDROGEN), "help", "--lang", "zh-CN"], cwd=str(empty), env=denv)
    q = run([str(HYDROGEN), "help"], cwd=str(empty), env=denv)
    res.check("help/zh-main",
              p.returncode == 0 and "用法：" in p.stdout and "后端：仅原生" in p.stdout
              and "编译器设置" in p.stdout and "Usage:" not in p.stdout
              and q.returncode == 0 and "Usage:" in q.stdout and "Backend:" in q.stdout,
              p.stdout + p.stderr + q.stdout)
    help_cfg = tmp / "settings-help-zh.toml"
    help_cfg.write_text('lang = "zh-CN"\n')
    p = run([str(HYDROGEN), "help"], cwd=str(empty), env=clean_env(help_cfg))
    q = run([str(HYDROGEN), "help"], cwd=str(empty),
            env=clean_env(help_cfg, HYDROGEN_LANG="en"))
    res.check("help/config-lang-precedence",
              p.returncode == 0 and "用法：" in p.stdout
              and q.returncode == 0 and "Usage:" in q.stdout and "用法：" not in q.stdout,
              p.stdout + q.stdout)
    p = run([str(HYDROGEN), "config", "--help", "--lang", "zh-CN"], cwd=str(empty), env=denv)
    q = run([str(HYDROGEN), "doctor", "--help", "--lang", "zh-CN"], cwd=str(empty), env=denv)
    r = run([str(HYDROGEN), "explain", "--help", "--lang", "zh-CN"], cwd=str(empty), env=denv)
    s = run([str(HYDROGEN), "fmt", "--help", "--lang", "zh-CN"], cwd=str(empty), env=denv)
    t = run([str(HYDROGEN), "doc", "--help", "--lang", "zh-CN"], cwd=str(empty), env=denv)
    u = run([str(HYDROGEN), "tour", "--help", "--lang", "zh-CN"], cwd=str(empty), env=denv)
    res.check("help/command-zh",
              all(x.returncode == 0 and "用法：" in x.stdout for x in (p, q, r, s, t, u))
              and "诊断显示语言" in p.stdout and "检查编译器环境" in q.stdout
              and "概念主题" in r.stdout and "原地格式化" in s.stdout
              and "生成文档" in t.stdout and "交互式课程" in u.stdout,
              "\n".join(x.stdout + x.stderr for x in (p, q, r, s, t, u)))
    p = run([str(HYDROGEN), "explain", "--list", "--lang", "zh-CN"], cwd=str(empty), env=denv)
    q = run([str(HYDROGEN), "explain", "--list"], cwd=str(empty), env=denv)
    res.check("help/explain-list",
              p.returncode == 0 and "诊断码：" in p.stdout and "主题：" in p.stdout
              and "查看详情" in p.stdout
              and q.returncode == 0 and "Diagnostic codes:" in q.stdout and "Topics:" in q.stdout,
              p.stdout[-500:] + q.stdout[-300:] + p.stderr + q.stderr)


def main() -> int:
    if not HYDROGEN.exists():
        print(f"compiler not found: {HYDROGEN} (set HYDROGEN_BIN or run make)", file=sys.stderr)
        return 2
    print(f"compiler: {HYDROGEN}")
    res = Results()
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="hydrogen-tooling-tests-"))
    try:
        for key in ("HYDROGEN_LANG", "HYDROGEN_COLOR", "HYDROGEN_DEFAULT_TARGET",
                    "HYDROGEN_MESSAGE_FORMAT", "NO_COLOR"):
            os.environ.pop(key, None)
        os.environ["HYDROGEN_CONFIG"] = str(tmp / "harness-no-config.toml")
        test_diagnostics(res, tmp)
        test_settings(res, tmp)
        test_explain(res, tmp)
        test_doc(res, tmp)
        test_doctor(res, tmp)
        test_tour(res, tmp)
        test_new_templates(res, tmp)
        test_mcp(res, tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return res.summary()


if __name__ == "__main__":
    sys.exit(main())
