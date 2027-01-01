#!/usr/bin/env python3
"""Windows-host tests for the Hydrogen compiler (hydrogen.exe).

Runs on the Windows host itself (Python 3).  Self-contained: every .hydro
program is generated in a temporary directory, so only hydrogen.exe and this
file need to be copied to Windows.  The Linux-side orchestrator
(tests/windows/run_windows_host_tests.py) uploads both and runs this script.

Covers: version/help/doctor, run/args/exit codes/panic, JSON diagnostics,
explain, fmt, doc, test mode, stdin, threads/Channel, unsafe pointers, Unicode
paths/UTF-8 (manifest activeCodePage), project templates/mode, tour self-test,
target defaults and cross-target build/rejection, Windows FFI (built-in ABI +
project-local header), MCP and LSP stdio servers.
"""
import argparse
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument("--hydrogen", default="hydrogen.exe", help="path to hydrogen.exe on this Windows host")
ap.add_argument("--keep", action="store_true", help="keep the temporary work directory")
ap.add_argument("--list", action="store_true", help="list the test sections and exit")
args = ap.parse_args()
if args.list:
    for name in [
        "version/help/doctor", "run/args/exit/panic", "check/JSON/explain", "fmt", "doc",
        "test mode", "stdin", "threads/Channel", "unsafe", "Unicode paths",
        "project templates/mode", "basic/init", "tour self-test/interactive",
        "targets/cross-build/rejections", "FFI (msvcrt + local header)", "MCP stdio server",
        "LSP stdio server",
    ]:
        print(name)
    sys.exit(0)
# Keep host tests hermetic from user compiler settings (1.6.0 settings).
os.environ["HYDROGEN_CONFIG"] = os.path.join(
    tempfile.gettempdir(), f"hydrogen-host-test-noconfig-{os.getpid()}.toml")
for _settings_env in ("HYDROGEN_LANG", "HYDROGEN_COLOR", "HYDROGEN_DEFAULT_TARGET",
                      "HYDROGEN_MESSAGE_FORMAT", "NO_COLOR"):
    os.environ.pop(_settings_env, None)

H = str(pathlib.Path(args.hydrogen).resolve())
if not pathlib.Path(H).is_file():
    print(f"FAIL  hydrogen executable not found: {H}")
    sys.exit(2)
results = []

def check(name, cond, detail=""):
    results.append((name, bool(cond), detail))
    print(("PASS  " if cond else "FAIL  ") + name + (("  " + detail) if (detail and not cond) else ""))

def run(args, cwd=None, input=None, timeout=120):
    return subprocess.run([H] + args, cwd=cwd, input=input, capture_output=True, text=True,
                          encoding="utf-8", errors="replace", timeout=timeout)

def run_bytes(args, cwd=None, input_bytes=None, timeout=120):
    r = subprocess.run([H] + args, cwd=cwd, input=input_bytes, capture_output=True, timeout=timeout)
    return r.returncode, r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace")

work = pathlib.Path(tempfile.mkdtemp(prefix="hydrogen-host-test-"))
print("work =", work, "H =", H)
H = str(pathlib.Path(H))

# 1. version/help/doctor
r = run(["version"])
check("version", r.returncode == 0 and "Hydrogen (H)" in r.stdout, r.stdout + r.stderr)
r = run(["doctor"])
check("doctor host windows-x86_64", r.returncode == 0 and "host: windows-x86_64" in r.stdout
      and "default target: x86_64-windows" in r.stdout, r.stdout + r.stderr)
r = run(["help"])
check("help mentions Windows native", r.returncode == 0 and "x86_64-windows" in r.stdout and "Windows hosts" in r.stdout)

# 2. hello / run / args / exit codes
(work / "hello.hydro").write_text(
    'fn main() {\n    println("hello-win")\n    let a = args()\n    var i = 1\n    while i < a.len() {\n        println("arg{}={}", i, a[i])\n        i += 1\n    }\n}\n', encoding="utf-8")
r = run(["run", "hello.hydro", "--", "--name", "hello world", "最后"], cwd=work)
check("run hello + args/spaces/unicode", r.returncode == 0 and "hello-win" in r.stdout
      and "arg1=--name" in r.stdout and "arg2=hello world" in r.stdout and "arg3=最后" in r.stdout,
      r.stdout + r.stderr)
(work / "echoargs.hydro").write_text(
    'fn main() {\n    let a = args()\n    println("n={}", a.len() - 1)\n    var i = 1\n    while i < a.len() {\n        println("[{}]", a[i])\n        i += 1\n    }\n}\n', encoding="utf-8")
weird = ["", "a b", 'q"uote', "trail\\", "unicodé 参数", "C:\\Program Files\\x"]
r = run(["run", "echoargs.hydro", "--"] + weird, cwd=work)
want = "n=6\n[]\n[a b]\n[q\"uote]\n[trail\\]\n[unicodé 参数]\n[C:\\Program Files\\x]\n"
check("arg quoting (empty/space/quote/backslash/unicode)", r.returncode == 0 and r.stdout == want,
      "got=" + repr(r.stdout) + " err=" + r.stderr)
(work / "exit7.hydro").write_text("fn main() -> Int { 7 }\n", encoding="utf-8")
r = run(["run", "exit7.hydro"], cwd=work)
check("run exit code propagation", r.returncode == 7, f"rc={r.returncode} {r.stderr}")
(work / "panic.hydro").write_text('fn main() { panic("boom") }\n', encoding="utf-8")
r = run(["run", "panic.hydro"], cwd=work)
check("runtime panic exit 101 stderr", r.returncode == 101 and "panic:" in r.stderr and "boom" in r.stderr,
      f"rc={r.returncode} out={r.stdout!r} err={r.stderr!r}")

# 3. check + JSON diagnostics + explain
(work / "bad.hydro").write_text('fn main() {\n    let x: Int = "s"\n}\n', encoding="utf-8")
r = run(["check", "bad.hydro"], cwd=work)
check("check diagnostic human", r.returncode != 0 and "[H0200]" in r.stderr and "= help:" in r.stderr,
      f"rc={r.returncode} out={r.stdout!r} err={r.stderr!r}")
r = run(["check", "bad.hydro", "--message-format=json"], cwd=work)
ok = False
detail = r.stderr
try:
    js = [json.loads(l) for l in r.stderr.splitlines() if l.strip().startswith("{")]
    ok = bool(js) and js[-1].get("code") == "H0200" and js[-1].get("severity") == "error"
except Exception as e:
    detail += f" parse:{e}"
check("check --message-format=json", r.returncode != 0 and ok, detail)
r = run(["explain", "H0200"], cwd=work)
check("explain H0200", r.returncode == 0 and "H0200" in r.stdout and len(r.stdout) > 80, r.stdout + r.stderr)
r = run(["explain", "--list", "--json"], cwd=work)
ok = False
try:
    j = json.loads(r.stdout)
    ok = isinstance(j, (dict, list)) and len(r.stdout) > 100
except Exception:
    pass
check("explain --list --json", r.returncode == 0 and ok, r.stdout[:200] + r.stderr[:200])
r = run(["explain", "no-such-topic"], cwd=work)
check("explain unknown rc=1", r.returncode == 1)

# 4. fmt
(work / "ugly.hydro").write_text("fn main()   {\n let x=1+2\nprintln(\"{}\",x)\n}\n", encoding="utf-8")
r = run(["fmt", "--check", "ugly.hydro"], cwd=work)
check("fmt --check reports unformatted", r.returncode != 0)
r = run(["fmt", "ugly.hydro"], cwd=work)
check("fmt rewrites", r.returncode == 0)
r = run(["fmt", "--check", "ugly.hydro"], cwd=work)
check("fmt --check clean after format", r.returncode == 0, r.stderr)
r = run(["run", "ugly.hydro"], cwd=work)
check("formatted program runs", r.returncode == 0 and "3" in r.stdout, r.stdout + r.stderr)

# 5. doc
(work / "libdoc.hydro").write_text(
    "//! Module docs\n\n/// Add two numbers.\n/// Returns the sum.\nfn add(a: Int, b: Int) -> Int { a + b }\n\n/// A point.\nstruct Pt { x: Int, y: Int }\n", encoding="utf-8")
r = run(["doc", "--format=json", "libdoc.hydro"], cwd=work)
ok = False
detail = r.stdout + r.stderr
try:
    j = json.loads(r.stdout)
    names = [s.get("name") for s in j.get("symbols", [])]
    ok = "add" in names and any(n and n.startswith("Pt") for n in names)
except Exception as e:
    detail += f" parse:{e}"
check("doc --format=json symbols", r.returncode == 0 and ok, detail)
r = run(["doc", "--format=markdown", "libdoc.hydro"], cwd=work)
check("doc markdown", r.returncode == 0 and "Add two numbers" in r.stdout, r.stdout[:200] + r.stderr)
r = run(["doc", "--format=json", "--out", "api.json", "libdoc.hydro"], cwd=work)
check("doc --out writes file", r.returncode == 0 and (work / "api.json").exists())

# 6. test mode
(work / "tests_ok.hydro").write_text(
    'fn sq(n: Int) -> Int { n * n }\ntest "sq" { assert(sq(4) == 16) }\ntest "str" { assert("a" + "b" == "ab") }\nfn main() {}\n', encoding="utf-8")
r = run(["test", "tests_ok.hydro"], cwd=work)
check("test mode passes", r.returncode == 0 and "2 passed, 0 failed" in r.stdout and "all test files passed" in r.stdout,
      r.stdout + r.stderr)
(work / "tests_bad.hydro").write_text('test "bad" { assert(1 == 2) }\nfn main() {}\n', encoding="utf-8")
r = run(["test", "tests_bad.hydro"], cwd=work)
check("test mode failure exit 1", r.returncode == 1 and "FAILED" in r.stderr, f"rc={r.returncode} out={r.stdout} err={r.stderr}")
tdir = work / "tests_dir"
tdir.mkdir()
(tdir / "a.hydro").write_text('test "a" { assert(1 == 1) }\nfn main() {}\n', encoding="utf-8")
(tdir / "b.hydro").write_text('test "b" { assert(2 == 2) }\nfn main() {}\n', encoding="utf-8")
r = run(["test", "tests_dir"], cwd=work)
check("test directory recursion", r.returncode == 0 and "== " in r.stdout and "all test files passed" in r.stdout, r.stdout + r.stderr)

# 7. stdin / runtime features (read_line, threads/Channel, Unsafe pointer)
(work / "stdin.hydro").write_text(
    'fn main() {\n    let a = read_line()\n    let b = read_line()\n    println("A={} B={}", a, b)\n}\n', encoding="utf-8")
# Feed LF bytes (not CRLF): the Windows runtime read_line stops at LF (W1
# behaviour); CRLF input leaves a trailing CR.  Binary stdin also verifies
# that `hydrogen run` propagates piped stdin to the PE child.
rc, out, err = run_bytes(["run", "stdin.hydro"], cwd=work, input_bytes=b"alpha\nbeta\n")
check("stdin inheritance through hydrogen run", rc == 0 and "A=Some(alpha) B=Some(beta)" in out, out + err)
(work / "threads.hydro").write_text(
    'fn work(ch: Channel<Int>) {\n    var s = 0\n    var i = 0\n    while i < 1000 { s += i; i += 1 }\n    ch.send(s)\n}\nfn main() {\n    let ch: Channel<Int> = channel()\n    let h = spawn(|| work(ch))\n    let v = ch.recv()\n    h.join()\n    println("thread_sum={}", v)\n}\n', encoding="utf-8")
r = run(["run", "threads.hydro"], cwd=work)
check("threads/Channel on Windows host", r.returncode == 0 and "thread_sum=499500" in r.stdout, r.stdout + r.stderr)
(work / "unsafe.hydro").write_text(
    'fn main() {\n    var x = 41\n    unsafe {\n        let p: *mut Int = addr_of_mut(x)\n        *p = *p + 1\n    }\n    println("x={} size={}", x, size_of::<Int>())\n}\n', encoding="utf-8")
r = run(["run", "unsafe.hydro"], cwd=work)
check("unsafe pointer/layout on Windows host", r.returncode == 0 and "x=42 size=8" in r.stdout, r.stdout + r.stderr)

# 8. Unicode paths (manifest activeCodePage=UTF-8)
udir = work / "测试 目录"
udir.mkdir()
uf = udir / "你好.hydro"
uf.write_text('/// 问候\nfn main() {\n    println("你好，世界 {}-{}", args().len(), "参数")\n}\n', encoding="utf-8")
r = run(["check", str(uf)], cwd=work)
check("unicode path check", r.returncode == 0 and "ok:" in r.stdout, r.stdout + r.stderr)
r = run(["run", str(uf)], cwd=work)
check("unicode path run + output", r.returncode == 0 and "你好，世界" in r.stdout, r.stdout + r.stderr)
r = run(["build", str(uf), "-o", str(udir / "你好.exe")], cwd=work)
check("unicode path build", r.returncode == 0 and (udir / "你好.exe").exists(), r.stdout + r.stderr)
rr = subprocess.run([str(udir / "你好.exe")], capture_output=True, text=True, encoding="utf-8", errors="replace")
check("unicode-named exe runs", rr.returncode == 0 and "你好，世界" in rr.stdout, rr.stdout + rr.stderr)

# 9. project modes + templates
proj = work / "demo cli"
r = run(["new", str(proj), "--template", "cli"], cwd=work)
check("new --template cli", r.returncode == 0 and (proj / "src" / "main.hydro").exists() and (proj / "hydrogen.toml").exists(), r.stdout + r.stderr)
r = run(["run", "--", "--name", "H"], cwd=proj)
check("project run default target + args", r.returncode == 0 and "Hello, H!" in r.stdout, r.stdout + r.stderr)
r = run(["test"], cwd=proj)
check("project test", r.returncode == 0 and "all test files passed" in r.stdout, r.stdout + r.stderr)
r = run(["build"], cwd=proj)
out_exe = proj / "target" / (proj.name + ".exe")
check("project build default target/<name>.exe", r.returncode == 0 and out_exe.exists(), r.stdout + r.stderr)
libp = work / "mylib"
r = run(["new", str(libp), "--template", "lib"], cwd=work)
check("new --template lib", r.returncode == 0 and (libp / "src" / "lib.hydro").exists(), r.stdout + r.stderr)
r = run(["test"], cwd=libp)
check("lib project test", r.returncode == 0 and "all test files passed" in r.stdout, r.stdout + r.stderr)
r = run(["run"], cwd=libp)
check("lib project run", r.returncode == 0 and "point sum = 7" in r.stdout, r.stdout + r.stderr)

# 9b. basic template + init
basicp = work / "mybasic"
r = run(["new", str(basicp), "--template", "basic"], cwd=work)
check("new --template basic", r.returncode == 0 and (basicp / "src" / "main.hydro").exists(), r.stdout + r.stderr)
r = run(["test"], cwd=basicp)
check("basic template test", r.returncode == 0 and "all test files passed" in r.stdout, r.stdout + r.stderr)
initp = work / "initproj"
initp.mkdir()
r = run(["init"], cwd=initp)
check("init creates project files", r.returncode == 0 and (initp / "hydrogen.toml").exists() and (initp / "src" / "main.hydro").exists(), r.stdout + r.stderr)
r = run(["run"], cwd=initp)
check("init project run", r.returncode == 0 and r.stdout.strip() != "", r.stdout + r.stderr)

# 10. tour
r = run(["tour", "--self-test"], cwd=work, timeout=180)
check("tour --self-test 10/10", r.returncode == 0 and "all 10 lessons passed self-test" in r.stdout, r.stdout + r.stderr)
# Feed CRLF like a Windows console: q must still be recognized.
rc, out, err = run_bytes(["tour", "--dir", str(work / "tdir")], cwd=work, input_bytes=b"q\r\n", timeout=60)
check("tour interactive quit (CRLF console input)", rc == 0 and "bye" in out and "lesson 1" in out.lower(), out[:300] + err)

# 11. targets: build-only cross target, rejection messages, unsupported features
r = run(["build", "hello.hydro", "--target=x86_64-windows", "-o", "explicit.exe"], cwd=work)
check("explicit target x86_64-windows build", r.returncode == 0 and (work / "explicit.exe").exists())
r = run(["build", "hello.hydro", "--target=x86_64-linux", "-o", "cross.elf"], cwd=work)
check("cross build x86_64-linux on Windows host", r.returncode == 0 and (work / "cross.elf").exists(), r.stdout + r.stderr)
r = run(["run", "hello.hydro", "--target=x86_64-linux"], cwd=work)
check("run cross ELF rejected clearly", r.returncode == 1 and "cannot run" in r.stderr and "Windows host" in r.stderr, r.stderr)
r = run(["test", "tests_ok.hydro", "--target=x86_64-linux"], cwd=work)
check("test cross ELF rejected clearly", r.returncode == 1 and "cannot run" in r.stderr, r.stderr)
(work / "set_win.hydro").write_text('fn main() { let s: Set<Int> = Set::new(); println("{}", s.len()) }\n', encoding="utf-8")
r = run(["build", "set_win.hydro"], cwd=work)
check("windows target rejects Set with H0802", r.returncode != 0 and "H0802" in r.stderr and "not supported" in r.stderr, r.stderr)
r = run(["build", "set_win.hydro", "--target=x86_64-linux", "-o", "set_cross.elf"], cwd=work)
check("x86_64-linux target still builds Set", r.returncode == 0 and (work / "set_cross.elf").exists(), r.stdout + r.stderr)
r = run(["check", "set_win.hydro"], cwd=work)
check("check is target independent for Set", r.returncode == 0 and "ok:" in r.stdout, r.stdout + r.stderr)

# 12. FFI on Windows host (headers may be absent; builtin ABI + --link msvcrt)
(work / "ffi_win.hydro").write_text(
    'extern "C" fn strlen(s: String) -> Int;\nextern "C" fn atoi(s: String) -> Int;\nextern "C" fn sin(x: Float) -> Float;\nfn main() {\n    println("len={} atoi={} sin={}", strlen("hello"), atoi("123"), (sin(0.0) * 1000.0).to_int())\n}\n', encoding="utf-8")
(work / "myhdr.h").write_text("unsigned long long strlen(const char *s);\nint atoi(const char *s);\ndouble sin(double x);\n", encoding="utf-8")
r = run(["build", "ffi_win.hydro", "--include", "string.h", "--include", "stdlib.h", "--include", "math.h", "--link", "msvcrt", "-o", "ffi_win.exe"], cwd=work)
check("ffi build missing-headers tolerated", r.returncode == 0 and (work / "ffi_win.exe").exists(), r.stdout + r.stderr)
if (work / "ffi_win.exe").exists():
    rr = subprocess.run([str(work / "ffi_win.exe")], capture_output=True, text=True, encoding="utf-8", errors="replace")
    check("ffi msvcrt run", rr.returncode == 0 and "len=5" in rr.stdout and "atoi=123" in rr.stdout and "sin=0" in rr.stdout,
          rr.stdout + rr.stderr)
r = run(["build", "ffi_win.hydro", "--include", "myhdr.h", "--link", "msvcrt", "-o", "ffi_win2.exe"], cwd=work)
check("ffi project-local header parsed", r.returncode == 0 and (work / "ffi_win2.exe").exists(), r.stdout + r.stderr)
if (work / "ffi_win2.exe").exists():
    rr = subprocess.run([str(work / "ffi_win2.exe")], capture_output=True, text=True, encoding="utf-8", errors="replace")
    check("ffi local-header binary run", rr.returncode == 0 and "len=5" in rr.stdout, rr.stdout + rr.stderr)

# 13. MCP server
repo = work / "fakerepo"
(repo / "docs").mkdir(parents=True)
(repo / "src").mkdir()
(repo / "docs" / "SPEC.md").write_text("# Spec\n", encoding="utf-8")
(repo / "README.md").write_text("# Readme\n", encoding="utf-8")
(repo / "src" / "main.cpp").write_text("// stub\n", encoding="utf-8")
env = dict(os.environ); env["HYDROGEN_HOME"] = str(repo)
p = subprocess.Popen([H, "mcp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                     cwd=str(work), env=env, text=True, encoding="utf-8", errors="replace")
def mcp_send(obj):
    p.stdin.write(json.dumps(obj) + "\n"); p.stdin.flush()
def mcp_recv():
    line = p.stdout.readline()
    return json.loads(line) if line.strip() else None
try:
    mcp_send({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-03-26","capabilities":{},"clientInfo":{"name":"t","version":"1"}}})
    resp = mcp_recv()
    check("mcp initialize", resp and resp.get("id") == 1 and "serverInfo" in resp.get("result", {}), str(resp)[:200])
    mcp_send({"jsonrpc":"2.0","method":"notifications/initialized"})
    mcp_send({"jsonrpc":"2.0","id":2,"method":"tools/list"})
    resp = mcp_recv()
    names = [t["name"] for t in resp.get("result", {}).get("tools", [])] if resp else []
    check("mcp tools/list", "hydrogen_run" in names and len(names) == 8, str(names))
    mcp_send({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"hydrogen_explain","arguments":{"query":"H0200"}}})
    resp = mcp_recv()
    txt = resp["result"]["content"][0]["text"] if resp and "result" in resp else ""
    check("mcp explain tool", "H0200" in txt, txt[:100])
    mcp_send({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"hydrogen_check","arguments":{"path":"hello.hydro"}}})
    resp = mcp_recv()
    txt = resp["result"]["content"][0]["text"] if resp and "result" in resp else ""
    check("mcp check tool (child process capture)", "exit_code: 0" in txt and "ok:" in txt, txt[:200])
    mcp_send({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"hydrogen_run","arguments":{"path":"hello.hydro","args":["a b"]}}})
    resp = mcp_recv()
    txt = resp["result"]["content"][0]["text"] if resp and "result" in resp else ""
    check("mcp run tool", "exit_code: 0" in txt and "hello-win" in txt and "arg1=a b" in txt, txt[:300])
    mcp_send({"jsonrpc":"2.0","id":6,"method":"resources/list"})
    resp = mcp_recv()
    uris = [x["uri"] for x in resp.get("result", {}).get("resources", [])] if resp else []
    check("mcp resources/list (HYDROGEN_HOME)", "hydrogen://docs/SPEC.md" in uris, str(uris))
    mcp_send({"jsonrpc":"2.0","id":7,"method":"resources/read","params":{"uri":"hydrogen://docs/SPEC.md"}})
    resp = mcp_recv()
    txt = resp.get("result", {}).get("contents", [{}])[0].get("text", "") if resp else ""
    check("mcp resources/read", "# Spec" in txt, str(resp)[:200])
    mcp_send({"jsonrpc":"2.0","id":8,"method":"nope"})
    resp = mcp_recv()
    check("mcp unknown method -32601", resp and resp.get("error", {}).get("code") == -32601, str(resp)[:200])
finally:
    p.stdin.close()
    try:
        p.wait(timeout=10)
    except Exception:
        p.kill()

# 14. LSP smoke (stdio, Content-Length framing)
p = subprocess.Popen([H, "lsp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, cwd=str(work))
def lsp_send(obj):
    body = json.dumps(obj).encode("utf-8")
    p.stdin.write(b"Content-Length: " + str(len(body)).encode() + b"\r\n\r\n" + body); p.stdin.flush()
def lsp_recv():
    headers = {}
    while True:
        line = p.stdout.readline()
        if not line: return None
        if line in (b"\r\n", b"\n"): break
        k, _, v = line.decode("ascii", "replace").partition(":")
        headers[k.strip().lower()] = v.strip()
    n = int(headers.get("content-length", "0"))
    return json.loads(p.stdout.read(n).decode("utf-8", "replace"))
try:
    lsp_send({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"processId":None,"rootUri":None,"capabilities":{}}})
    resp = lsp_recv()
    ok = resp and resp.get("id") == 1 and "capabilities" in resp.get("result", {})
    if ok:
        lsp_send({"jsonrpc":"2.0","method":"initialized","params":{}})
        lsp_send({"jsonrpc":"2.0","id":2,"method":"shutdown","params":None})
        r2 = lsp_recv()
        ok = r2 is not None and ("result" in r2 or r2.get("id") == 2)
        lsp_send({"jsonrpc":"2.0","method":"exit","params":None})
    check("lsp initialize/shutdown", ok, str(resp)[:200])
finally:
    try:
        p.stdin.close()
    except Exception:
        pass
    try:
        p.wait(timeout=10)
    except Exception:
        p.kill()

fails = [n for n, ok, _ in results if not ok]
print(f"\nSUMMARY: {len(results)-len(fails)} passed, {len(fails)} failed, {len(results)} total")
if fails:
    print("FAILED:", ", ".join(fails))
if not args.keep:
    shutil.rmtree(work, ignore_errors=True)
else:
    print("kept work dir:", work)
sys.exit(1 if fails else 0)
