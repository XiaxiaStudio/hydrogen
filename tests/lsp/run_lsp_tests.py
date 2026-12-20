#!/usr/bin/env python3
"""Extended end-to-end LSP checks for the Hydrogen language server.

Covers member completion (fields/methods/builtins/traits/generics), pattern
binding completion, struct literal field completion, `Type::` path completion,
nested document symbols, and cross-file / scoped rename.

Run standalone (`python3 tests/lsp/run_lsp_tests.py`) or from
`tests/run_tests.py` via `run_lsp_extended_tests`.
"""
from __future__ import annotations

import json
import os
import pathlib
import select
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
FIXTURES = ROOT / "tests" / "lsp" / "fixtures"


class LspSession:
    def __init__(self, hydrogen: str, cwd: str | None = None):
        self.proc = subprocess.Popen(
            [hydrogen, "lsp"],
            cwd=cwd or str(ROOT),
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            bufsize=0,
        )
        self.inbuf = b""
        self.next_id = 1
        init = self.request("initialize", {})
        if "result" not in init:
            raise RuntimeError(f"initialize failed: {init}")
        self.notify("initialized", {})

    def notify(self, method: str, params) -> None:
        body = json.dumps({"jsonrpc": "2.0", "method": method, "params": params}).encode()
        self.proc.stdin.write(b"Content-Length: " + str(len(body)).encode() + b"\r\n\r\n" + body)
        self.proc.stdin.flush()

    def read(self, timeout: float = 20.0):
        deadline = time.time() + timeout
        while b"\r\n\r\n" not in self.inbuf:
            remain = max(0.0, deadline - time.time())
            r, _, _ = select.select([self.proc.stdout], [], [], remain)
            if not r:
                raise TimeoutError("LSP headers timed out")
            chunk = os.read(self.proc.stdout.fileno(), 65536)
            if not chunk:
                raise EOFError("LSP server closed stdout")
            self.inbuf += chunk
        head, self.inbuf = self.inbuf.split(b"\r\n\r\n", 1)
        length = None
        for line in head.split(b"\r\n"):
            if line.lower().startswith(b"content-length:"):
                length = int(line.split(b":", 1)[1].strip())
        if length is None:
            raise ValueError(f"missing Content-Length in {head!r}")
        while len(self.inbuf) < length:
            remain = max(0.0, deadline - time.time())
            r, _, _ = select.select([self.proc.stdout], [], [], remain)
            if not r:
                raise TimeoutError("LSP body timed out")
            chunk = os.read(self.proc.stdout.fileno(), 65536)
            if not chunk:
                raise EOFError("LSP server closed stdout")
            self.inbuf += chunk
        body, self.inbuf = self.inbuf[:length], self.inbuf[length:]
        return json.loads(body)

    def request(self, method: str, params, timeout: float = 20.0):
        req_id = self.next_id
        self.next_id += 1
        body = json.dumps({
            "jsonrpc": "2.0", "id": req_id, "method": method, "params": params,
        }).encode()
        self.proc.stdin.write(b"Content-Length: " + str(len(body)).encode() + b"\r\n\r\n" + body)
        self.proc.stdin.flush()
        deadline = time.time() + timeout
        while True:
            msg = self.read(max(0.1, deadline - time.time()))
            if msg.get("id") == req_id:
                return msg

    @staticmethod
    def _uri(path: str) -> str:
        return "file://" + path

    def _wait_diagnostic(self, path: str):
        uri = self._uri(path)
        while True:
            msg = self.read()
            if msg.get("method") == "textDocument/publishDiagnostics":
                if msg.get("params", {}).get("uri") == uri:
                    return msg

    def open_doc(self, path: str, text: str, version: int = 1):
        self.notify("textDocument/didOpen", {
            "textDocument": {"uri": self._uri(path), "languageId": "hydrogen",
                             "version": version, "text": text},
        })
        return self._wait_diagnostic(path)

    def change_doc(self, path: str, text: str, version: int = 2):
        self.notify("textDocument/didChange", {
            "textDocument": {"uri": self._uri(path), "version": version},
            "contentChanges": [{"text": text}],
        })
        return self._wait_diagnostic(path)

    def complete(self, path: str, line: int, char: int):
        r = self.request("textDocument/completion", {
            "textDocument": {"uri": self._uri(path)},
            "position": {"line": line, "character": char},
        })
        return r.get("result") if isinstance(r.get("result"), list) else []

    def hover(self, path: str, line: int, char: int):
        r = self.request("textDocument/hover", {
            "textDocument": {"uri": self._uri(path)},
            "position": {"line": line, "character": char},
        })
        return r

    def definition(self, path: str, line: int, char: int):
        r = self.request("textDocument/definition", {
            "textDocument": {"uri": self._uri(path)},
            "position": {"line": line, "character": char},
        })
        return r

    def symbols(self, path: str):
        r = self.request("textDocument/documentSymbol", {
            "textDocument": {"uri": self._uri(path)},
        })
        return r.get("result") if isinstance(r.get("result"), list) else []

    def prepare_rename(self, path: str, line: int, char: int):
        return self.request("textDocument/prepareRename", {
            "textDocument": {"uri": self._uri(path)},
            "position": {"line": line, "character": char},
        })

    def rename(self, path: str, line: int, char: int, new_name: str):
        return self.request("textDocument/rename", {
            "textDocument": {"uri": self._uri(path)},
            "position": {"line": line, "character": char},
            "newName": new_name,
        })

    def close(self) -> int:
        try:
            self.request("shutdown", None)
            self.notify("exit", {})
            return self.proc.wait(timeout=5)
        finally:
            if self.proc.poll() is None:
                self.proc.kill()


# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------

def items_map(items):
    return {it.get("label"): it for it in items}


def labels(items):
    return sorted(it.get("label") for it in items)


def find_pos(text: str, needle: str, occurrence: int = 0, offset: int = 0):
    seen = 0
    for i, line in enumerate(text.split("\n")):
        start = 0
        while True:
            j = line.find(needle, start)
            if j < 0:
                break
            if seen == occurrence:
                return i, j + offset
            seen += 1
            start = j + 1
    raise AssertionError(f"needle {needle!r} (occurrence {occurrence}) not found")


def line_of(text: str, needle: str) -> int:
    return find_pos(text, needle)[0]


def changes_by_name(resp):
    result = resp.get("result") or {}
    changes = result.get("changes") or {}
    return {uri.rsplit("/", 1)[-1]: edits for uri, edits in changes.items()}, changes


def edit_positions(edits):
    return sorted((e["range"]["start"]["line"], e["range"]["start"]["character"]) for e in edits)


def range_contains(outer, inner):
    def le(a, b):
        return (a["line"], a["character"]) <= (b["line"], b["character"])
    return le(outer["start"], inner["start"]) and le(inner["end"], outer["end"])


def walk_symbols(syms):
    for s in syms:
        yield s
        yield from walk_symbols(s.get("children", []))


def top_symbols(syms):
    return {s["name"]: s for s in syms}


# ---------------------------------------------------------------------------
# Member completion source templates
# ---------------------------------------------------------------------------

MEMBER_BASE = '''trait Show {
    fn show(self) -> String;
    fn shout(self) -> String {
        self.show()
    }
}

struct Point { x: Int, y: Int }

impl Point {
    fn new(x: Int, y: Int) -> Point { Point { x: x, y: y } }
    fn sum(self) -> Int { self.x + self.y }
}

impl Show for Point {
    fn show(self) -> String { "point" }
}

struct Pair<A, B> { first: A, second: B }

impl<A, B> Pair<A, B> {
    fn first_of(self) -> A { self.first }
    fn replace_first(self, other: A) -> A { other }
}

impl<A: Show, B: Show> Show for Pair<A, B> {
    fn show(self) -> String { "pair" }
}

fn make_point() -> Point { Point { x: 1, y: 2 } }

fn main() {
    let p = Point { x: 1, y: 2 }
    let q = make_point()
    let s: String = "hi"
    let arr: Array<Int> = [1, 2]
    let m: Map<String, Int> = Map { "a": 1 }
    let o: Option<Int> = Option::Some(1)
    let r: Result<Int, String> = Result::Ok(2)
    let b: Box<Int> = Box::new(3)
    var it = arr.iter()
    let j: Json = json_null()
    let mu: Mutex<Int> = Mutex::new(0)
    let rw: RwLock<Int> = RwLock::new(0)
    let pair: Pair<Int, String> = Pair { first: 1, second: "a" }
    let d: dyn Show = p
    let ch: Channel<Int> = channel()
{TAIL}
}
'''

SCOPE_SRC = '''enum Color { Red, Green, Blue(Int) }

struct Point { x: Int, y: Int }

fn main() {
    let p = Point { x: 1, y: 2 }
    let o: Option<Int> = Option::Some(5)
    let v = Option::Some(10)
    match v {
        Option::Some(n) => {
            let z = n
            
        }
        Option::None => {
            
        }
    }
    if let Option::Some(w) = o {
        let a = w
        
    } else {
        
    }
    while let Option::Some(k) = o {
        let b = k
        
    }
    for i in [1, 2].iter() {
        
    }
    let q = Point {
        x: 1,
        y: 2,
        
    }
    let x6 = p.x
}
'''

PATH_BASE = '''enum Color { Red, Green, Blue(Int) }
enum Rank { Less, Equal, Greater }

struct Point { x: Int, y: Int }

impl Point {
    fn new(x: Int, y: Int) -> Point { Point { x: x, y: y } }
    fn origin() -> Point { Point { x: 0, y: 0 } }
    fn sum(self) -> Int { self.x + self.y }
}

fn main() {
    let p = Point { x: 1, y: 2 }
{TAIL}
}
'''

SYMBOL_SRC = '''import "lib.hydro"
import "extra.hydro"

const SCALE: Int = 2

type Size = Int

struct Rect { w: Int, h: Int }

enum Mode { On, Off, Level(Int) }

trait Render {
    type Out;
    fn draw(self) -> String;
    fn label(self) -> String {
        self.draw()
    }
}

impl Rect {
    fn new(w: Int, h: Int) -> Rect { Rect { w: w, h: h } }
    fn area(self) -> Int { self.w * self.h }
}

impl Render for Rect {
    type Out = String;
    fn draw(self) -> String { "rect" }
}

fn helper(n: Int) -> Int { n + SCALE }

test "rect basics" {
    let r = Rect { w: 2, h: 3 }
    assert(r.area() == 6, "area")
}

fn main() {
    println("{}", helper(2))
}
'''


def complete_expr(sess: LspSession, path: str, base: str, expr: str):
    text = base.replace("{TAIL}", "    " + expr + ".")
    sess.change_doc(path, text)
    lines = text.split("\n")
    idx = next(i for i, l in enumerate(lines) if l == "    " + expr + ".")
    return sess.complete(path, idx, len(lines[idx]))


def complete_scope_at_blank(sess: LspSession, path: str, text: str, prev_line_strip: str):
    sess.change_doc(path, text)
    lines = text.split("\n")
    idx = next(i for i, l in enumerate(lines)
               if l.strip() == "" and i > 0 and lines[i - 1].strip() == prev_line_strip)
    return sess.complete(path, idx, len(lines[idx]))


# ---------------------------------------------------------------------------
# Main extended test entry point
# ---------------------------------------------------------------------------

def run_lsp_extended_tests(res, hydrogen: str, root: str) -> None:
    vdir = pathlib.Path(root) / "tests" / "lsp"
    vpath = str(vdir / "_virtual_member.hydro")
    vpath2 = str(vdir / "fixtures" / "_symbols.hydro")

    sess = LspSession(hydrogen, root)
    try:
        # --- member completion: struct fields + inherent/trait methods -----
        items = complete_expr(sess, vpath, MEMBER_BASE, "p")
        m = items_map(items)
        ok = (
            m.get("x", {}).get("kind") == 5 and m["x"].get("detail") == "Int"
            and m.get("y", {}).get("kind") == 5 and m["y"].get("detail") == "Int"
        )
        res.check("lsp/member_fields", ok, json.dumps(items)[:600])
        res.check(
            "lsp/member_methods",
            m.get("sum", {}).get("detail") == "fn sum(self) -> Int"
            and m.get("show", {}).get("detail") == "trait Show: fn show(self) -> String"
            and m.get("shout", {}).get("detail") == "trait Show: fn shout(self) -> String"
            and "new" not in m,
            json.dumps(items)[:800],
        )
        # generic struct field substitution + generic impl methods
        items = complete_expr(sess, vpath, MEMBER_BASE, "pair")
        m = items_map(items)
        res.check(
            "lsp/member_generic_methods",
            m.get("first", {}).get("detail") == "Int"
            and m.get("second", {}).get("detail") == "String"
            and "-> Int" in m.get("first_of", {}).get("detail", "")
            and "other: Int" in m.get("replace_first", {}).get("detail", "")
            and "trait Show" in m.get("show", {}).get("detail", ""),
            json.dumps(items)[:800],
        )
        # call results and chained field/call receivers
        items_call = complete_expr(sess, vpath, MEMBER_BASE, "make_point()")
        items_chain = complete_expr(sess, vpath, MEMBER_BASE, "arr.first().unwrap()")
        items_field = complete_expr(sess, vpath, MEMBER_BASE, "p.x")
        mc = items_map(items_chain)
        mf = items_map(items_field)
        res.check(
            "lsp/member_chains",
            {"x", "y", "sum", "show"} <= set(items_map(items_call))
            and {"abs", "to_float", "to_string"} <= set(mc)
            and {"abs", "to_float", "to_string"} <= set(mf),
            json.dumps([items_map(items_call), mc, mf])[:800],
        )
        # builtin methods: String + Array
        ms = items_map(complete_expr(sess, vpath, MEMBER_BASE, "s"))
        ma = items_map(complete_expr(sess, vpath, MEMBER_BASE, "arr"))
        res.check(
            "lsp/member_builtins_string_array",
            {"len", "is_empty", "trim", "split", "parse_int", "iter"} <= set(ms)
            and {"len", "push", "pop", "insert", "sort", "map", "filter", "reduce", "iter"} <= set(ma)
            and "value: Int" in ma.get("push", {}).get("detail", "")
            and "Iterator<Int>" in ma.get("iter", {}).get("detail", ""),
            json.dumps([sorted(ms), sorted(ma)])[:800],
        )
        # builtin methods: Map/Option/Result/Box
        mm = items_map(complete_expr(sess, vpath, MEMBER_BASE, "m"))
        mo = items_map(complete_expr(sess, vpath, MEMBER_BASE, "o"))
        mr = items_map(complete_expr(sess, vpath, MEMBER_BASE, "r"))
        mb = items_map(complete_expr(sess, vpath, MEMBER_BASE, "b"))
        res.check(
            "lsp/member_builtins_collections",
            {"insert", "get", "contains_key", "keys", "values", "iter", "keys_iter"} <= set(mm)
            and "-> Option<Int>" in mm.get("get", {}).get("detail", "")
            and {"is_some", "is_none", "unwrap", "unwrap_or", "map", "and_then"} <= set(mo)
            and "-> Int" in mo.get("unwrap", {}).get("detail", "")
            and {"is_ok", "is_err", "unwrap", "unwrap_err", "map", "map_err"} <= set(mr)
            and "-> String" in mr.get("unwrap_err", {}).get("detail", "")
            and set(mb) == {"get", "set"}
            and "-> Int" in mb.get("get", {}).get("detail", ""),
            json.dumps([sorted(mm), sorted(mo), sorted(mr), sorted(mb)])[:900],
        )
        # builtin methods: Iterator/Json/sync primitives
        mi = items_map(complete_expr(sess, vpath, MEMBER_BASE, "it"))
        mj = items_map(complete_expr(sess, vpath, MEMBER_BASE, "j"))
        mmu = items_map(complete_expr(sess, vpath, MEMBER_BASE, "mu"))
        mg = items_map(complete_expr(sess, vpath, MEMBER_BASE, "mu.lock()"))
        mrw = items_map(complete_expr(sess, vpath, MEMBER_BASE, "rw"))
        mch = items_map(complete_expr(sess, vpath, MEMBER_BASE, "ch"))
        res.check(
            "lsp/member_builtins_iter_sync_json",
            {"next", "map", "filter_map", "zip", "enumerate", "chain", "fold", "nth"} <= set(mi)
            and "Option<Int>" in mi.get("next", {}).get("detail", "")
            and {"is_null", "is_object", "as_int", "get", "at", "len", "to_pretty"} <= set(mj)
            and set(mmu) == {"lock", "try_lock", "with"}
            and set(mg) == {"get", "set", "unlock"}
            and {"read", "write", "try_read", "try_write"} <= set(mrw)
            and {"send", "try_send", "recv", "try_recv", "close", "len"} <= set(mch),
            json.dumps([sorted(mi), sorted(mj), sorted(mmu), sorted(mg),
                        sorted(mrw), sorted(mch)])[:1000],
        )
        # dyn Trait receiver
        md = items_map(complete_expr(sess, vpath, MEMBER_BASE, "d"))
        res.check(
            "lsp/member_dyn_trait",
            set(md) == {"show", "shout"}
            and md["show"].get("detail") == "trait Show: fn show(self) -> String",
            json.dumps(sorted(md))[:400],
        )
        # generic type-parameter bound receiver
        bound_src = '''trait Show {
    fn show(self) -> String;
    fn shout(self) -> String;
}

fn bound<T: Show>(t: T) -> String {
    t.
}
'''
        sess.change_doc(vpath, bound_src)
        lines = bound_src.split("\n")
        idx = next(i for i, l in enumerate(lines) if l.strip() == "t.")
        mbnd = items_map(sess.complete(vpath, idx, len(lines[idx])))
        res.check(
            "lsp/member_typeparam_bound",
            set(mbnd) == {"show", "shout"}
            and "trait Show" in mbnd.get("show", {}).get("detail", ""),
            json.dumps(sorted(mbnd))[:400],
        )
        # self receiver + Self:: associated functions inside an impl
        self_src = '''struct Point { x: Int, y: Int }

impl Point {
    fn new(x: Int, y: Int) -> Point { Point { x: x, y: y } }
    fn origin() -> Point { Point { x: 0, y: 0 } }
    fn sum(self) -> Int {
        let t = self.
        t
    }
}
'''
        sess.change_doc(vpath, self_src)
        lines = self_src.split("\n")
        idx = next(i for i, l in enumerate(lines) if l.strip() == "let t = self.")
        mself = items_map(sess.complete(vpath, idx, len(lines[idx])))
        self2 = self_src.replace("let t = self.", "let t = Self::")
        sess.change_doc(vpath, self2)
        lines = self2.split("\n")
        idx = next(i for i, l in enumerate(lines) if l.strip() == "let t = Self::")
        mself2 = items_map(sess.complete(vpath, idx, len(lines[idx])))
        res.check(
            "lsp/member_self_and_path",
            {"x", "y", "sum"} <= set(mself) and "new" not in mself
            and set(mself2) == {"new", "origin"},
            json.dumps([sorted(mself), sorted(mself2)])[:500],
        )
        # unknown receiver → no member completions
        items = complete_expr(sess, vpath, MEMBER_BASE, "unknown_var")
        res.check("lsp/member_unknown_empty", items == [], json.dumps(items)[:300])
        # prefix filtering + textEdit replace range
        text = MEMBER_BASE.replace("{TAIL}", "    p.su")
        sess.change_doc(vpath, text)
        lines = text.split("\n")
        idx = next(i for i, l in enumerate(lines) if l == "    p.su")
        items = sess.complete(vpath, idx, len(lines[idx]))
        m = items_map(items)
        te = m.get("sum", {}).get("textEdit", {})
        rng = te.get("range", {})
        res.check(
            "lsp/member_prefix_textedit",
            set(m) == {"sum"}
            and rng.get("start", {}).get("line") == idx
            and rng.get("start", {}).get("character") == len("    p.")
            and rng.get("end", {}).get("character") == len("    p.su")
            and te.get("newText") == "sum",
            json.dumps(items)[:500],
        )

        # --- pattern binding / scopes --------------------------------------
        text = SCOPE_SRC
        r = complete_scope_at_blank(sess, vpath, text, "let z = n")
        some_locals = {it["label"]: it.get("detail") for it in r if it.get("kind") == 6}
        r = complete_scope_at_blank(sess, vpath, text, "Option::None => {")
        none_locals = {it["label"]: it.get("detail") for it in r if it.get("kind") == 6}
        res.check(
            "lsp/pattern_match_scope",
            some_locals.get("n") == "Int" and some_locals.get("z") == "Int"
            and "n" not in none_locals and "z" not in none_locals
            and {"p", "o", "v"} <= set(none_locals),
            json.dumps([some_locals, none_locals])[:500],
        )
        r = complete_scope_at_blank(sess, vpath, text, "let a = w")
        then_locals = {it["label"]: it.get("detail") for it in r if it.get("kind") == 6}
        r = complete_scope_at_blank(sess, vpath, text, "} else {")
        else_locals = {it["label"]: it.get("detail") for it in r if it.get("kind") == 6}
        r = complete_scope_at_blank(sess, vpath, text, "let b = k")
        while_locals = {it["label"]: it.get("detail") for it in r if it.get("kind") == 6}
        r = complete_scope_at_blank(sess, vpath, text, "for i in [1, 2].iter() {")
        for_locals = {it["label"]: it.get("detail") for it in r if it.get("kind") == 6}
        res.check(
            "lsp/pattern_iflet_whilelet_for_scope",
            then_locals.get("w") == "Int" and then_locals.get("a") == "Int"
            and "w" not in else_locals and "a" not in else_locals
            and while_locals.get("k") == "Int" and while_locals.get("b") == "Int"
            and for_locals.get("i") == "Int",
            json.dumps([then_locals, else_locals, while_locals, for_locals])[:700],
        )
        # struct destructuring pattern bindings + hover/definition
        pat_src = '''struct Point { x: Int, y: Int }

fn main() {
    let o: Option<Point> = Option::Some(Point { x: 1, y: 2 })
    match o {
        Option::Some(Point { x, y }) => {
            let a = x
            
        }
        Option::None => {}
    }
}
'''
        r = complete_scope_at_blank(sess, vpath, pat_src, "let a = x")
        pat_locals = {it["label"]: it.get("detail") for it in r if it.get("kind") == 6}
        use_line, use_col = find_pos(pat_src, "let a = x", 0, len("let a = "))
        hv = sess.hover(vpath, use_line, use_col).get("result") or {}
        hv_text = (hv.get("contents") or {}).get("value", "")
        d = sess.definition(vpath, use_line, use_col).get("result") or {}
        dr = d.get("range", {})
        pat_line = line_of(pat_src, "Option::Some(Point { x, y })")
        res.check(
            "lsp/pattern_struct_destructuring_hover",
            pat_locals.get("x") == "Int" and pat_locals.get("y") == "Int"
            and pat_locals.get("a") == "Int"
            and "x: Int" in hv_text
            and dr.get("start", {}).get("line") == pat_line,
            json.dumps([pat_locals, hv, d])[:700],
        )

        # --- struct literal field completion ---------------------------------
        lit_src = '''struct Point { x: Int, y: Int }

fn main() {
    let q = Point { x: 1,  }
}
'''
        sess.change_doc(vpath, lit_src)
        lines = lit_src.split("\n")
        idx = next(i for i, l in enumerate(lines) if "let q = Point" in l)
        col = lines[idx].index(",") + 1
        m = items_map(sess.complete(vpath, idx, col))
        te = m.get("y", {}).get("textEdit", {})
        # incomplete literal: missing closing braces should still complete
        lit_partial = '''struct Point { x: Int, y: Int }

fn main() {
    let q = Point {
        x: 1, '''
        sess.change_doc(vpath, lit_partial)
        plines = lit_partial.split("\n")
        pidx = len(plines) - 1
        mitems = sess.complete(vpath, pidx, len(plines[pidx]))
        mp = items_map(mitems)
        res.check(
            "lsp/struct_literal_fields",
            set(m) == {"y"} and te.get("newText") == "y"
            and te.get("range", {}).get("start", {}).get("character") == col
            and set(mp) == {"y"} and mp["y"].get("detail") == "Int",
            json.dumps([m, mitems])[:600],
        )

        # --- enum variants and `Type::` paths --------------------------------
        def path_items(prefix: str):
            text = PATH_BASE.replace("{TAIL}", "    let x = " + prefix)
            sess.change_doc(vpath, text)
            lines = text.split("\n")
            idx = next(i for i, l in enumerate(lines) if l == "    let x = " + prefix)
            return items_map(sess.complete(vpath, idx, len(lines[idx])))

        mc_color = path_items("Color::")
        mc_ordering = path_items("Rank::")
        res.check(
            "lsp/enum_variant_path",
            set(mc_color) == {"Red", "Green", "Blue"}
            and all(it.get("kind") == 20 for it in mc_color.values())
            and "Int" in mc_color["Blue"].get("detail", "")
            and set(mc_ordering) == {"Less", "Equal", "Greater"},
            json.dumps([sorted(mc_color), sorted(mc_ordering)])[:500],
        )
        mp_point = path_items("Point::")
        res.check(
            "lsp/path_static_impl",
            set(mp_point) == {"new", "origin"}
            and all(it.get("kind") == 2 for it in mp_point.values())
            and "-> Point" in mp_point["new"].get("detail", ""),
            json.dumps(sorted(mp_point))[:400],
        )
        mp_option = path_items("Option::")
        mp_result = path_items("Result::")
        mp_mutex = path_items("Mutex::")
        mp_box = path_items("Box::")
        mp_condvar = path_items("Condvar::")
        mp_unknown = path_items("NoSuchType::")
        res.check(
            "lsp/path_builtin_ctor",
            set(mp_option) == {"Some", "None"} and set(mp_result) == {"Ok", "Err"}
            and set(mp_mutex) == {"new"} and set(mp_box) == {"new"}
            and set(mp_condvar) == {"new"} and mp_unknown == {},
            json.dumps([sorted(mp_option), sorted(mp_result), sorted(mp_mutex),
                        sorted(mp_box), sorted(mp_condvar), sorted(mp_unknown)])[:600],
        )

        # --- document symbols ------------------------------------------------
        sess.change_doc(vpath2, SYMBOL_SRC)
        syms = sess.symbols(vpath2)
        top = top_symbols(syms)
        rect = top.get("Rect", {})
        mode = top.get("Mode", {})
        render = top.get("Render", {})
        impl_rect = top.get("impl Rect", {})
        impl_render = top.get("impl Render for Rect", {})
        render_children = {c["name"]: c for c in render.get("children", [])}
        impl_render_children = {c["name"]: c for c in impl_render.get("children", [])}
        ok = (
            top.get("lib.hydro", {}).get("kind") == 2
            and top.get("extra.hydro", {}).get("kind") == 2
            and top.get("SCALE", {}).get("kind") == 14
            and top.get("Size", {}).get("kind") == 26
            and rect.get("kind") == 23
            and mode.get("kind") == 10
            and render.get("kind") == 11
            and impl_rect.get("kind") == 5
            and impl_render.get("kind") == 5
            and top.get("helper", {}).get("kind") == 12
            and top.get("main", {}).get("kind") == 12
            and top.get("rect basics", {}).get("kind") == 12
            and {c["name"]: c["kind"] for c in rect.get("children", [])} == {"w": 8, "h": 8}
            and {c["name"]: c["kind"] for c in mode.get("children", [])} == {
                "On": 22, "Off": 22, "Level": 22}
            and "Level(Int)" in {c["name"]: c for c in mode["children"]}["Level"].get("detail", "")
            and render_children.get("Out", {}).get("kind") == 26
            and render_children.get("draw", {}).get("kind") == 6
            and render_children.get("label", {}).get("kind") == 6
            and {c["name"] for c in impl_rect.get("children", [])} == {"new", "area"}
            and "Out" in impl_render_children
            and impl_render_children.get("draw", {}).get("kind") == 6
            and "label" not in impl_render_children
        )
        res.check(
            "lsp/document_symbols_hierarchy",
            ok,
            json.dumps([{k: v.get("kind") for k, v in top.items()},
                        sorted(render_children), sorted(impl_render_children)])[:900],
        )
        all_syms = list(walk_symbols(syms))
        contains_ok = all(range_contains(s["range"], s["selectionRange"]) for s in all_syms)
        def sel_at(sym, name):
            sel = sym["selectionRange"]
            return (sel["start"]["line"], sel["start"]["character"],
                    sel["end"]["character"])
        main_line = line_of(SYMBOL_SRC, "fn main()")
        main_end = SYMBOL_SRC.rstrip().split("\n")
        # closing brace of main is the final `}` line
        main_close_line = len(main_end) - 1
        symbol_lines = SYMBOL_SRC.split("\n")
        render_start = line_of(SYMBOL_SRC, "trait Render")
        render_close = next(i for i in range(render_start + 1, len(symbol_lines))
                            if symbol_lines[i] == "}")
        helper_line = line_of(SYMBOL_SRC, "fn helper")
        helper_sel = top.get("helper", {}).get("selectionRange", {})
        rect_sel = rect.get("selectionRange", {})
        node_ok = (
            contains_ok
            and top.get("main", {}).get("range", {}).get("end", {}).get("line") == main_close_line
            and top.get("helper", {}).get("range", {}).get("end", {}).get("line") == helper_line
            and top["helper"]["range"]["start"]["line"] == helper_line
            and helper_sel.get("start", {}).get("line") == helper_line
            and helper_sel.get("start", {}).get("character") == len("fn ")
            and rect_sel.get("start", {}).get("line") == line_of(SYMBOL_SRC, "struct Rect")
            and rect_sel.get("start", {}).get("character") == len("struct ")
            and top["rect basics"]["range"]["end"]["line"] >= top["rect basics"]["range"]["start"]["line"]
            and top["Render"]["range"]["end"]["line"] == render_close
            and top["Render"]["range"]["end"]["line"] > render_children["label"]["range"]["end"]["line"]
        )
        res.check("lsp/document_symbols_ranges", node_ok,
                  json.dumps({k: (v["range"], v["selectionRange"]) for k, v in top.items()})[:1000])

        # --- cross-file rename fixtures --------------------------------------
        app = FIXTURES / "app.hydro"
        extra = FIXTURES / "extra.hydro"
        lib = FIXTURES / "lib.hydro"
        app_text = app.read_text()
        extra_text = extra.read_text()
        lib_text = lib.read_text()
        diag = sess.open_doc(str(app), app_text)
        clean = diag.get("params", {}).get("diagnostics") == []
        # Point struct rename across app/extra/lib
        line, col = find_pos(app_text, "let p: Point", 0, len("let p: "))
        prep = sess.prepare_rename(str(app), line, col)
        prep_res = prep.get("result") or {}
        resp = sess.rename(str(app), line, col, "Coord")
        by_name, changes = changes_by_name(resp)
        uris_ok = (
            set(changes) == {app.resolve().as_uri(), extra.resolve().as_uri(), lib.resolve().as_uri()}
            and all(u.endswith(".hydro") for u in changes)
        )
        lib_edits = changes.get(lib.resolve().as_uri(), [])
        lib_positions = edit_positions(lib_edits)
        res.check(
            "lsp/rename_cross_file_struct",
            clean and prep_res.get("placeholder") == "Point"
            and prep_res.get("range", {}).get("start") == {"line": line, "character": col}
            and uris_ok
            and {k: len(v) for k, v in by_name.items()} == {"app.hydro": 2, "extra.hydro": 4, "lib.hydro": 8}
            and all(e.get("newText") == "Coord" for e in lib_edits)
            and (line_of(lib_text, "struct Point"), len("struct ")) in lib_positions
            and (line_of(lib_text, "impl Point"), len("impl ")) in lib_positions
            and (line_of(lib_text, "impl Shape for Point"), len("impl Shape for ")) in lib_positions,
            json.dumps([prep, {k: len(v) for k, v in by_name.items()}, lib_positions])[:900],
        )
        # function + const rename
        fline, fcol = find_pos(app_text, "make_point(", 0, len("make_"))
        fresp = sess.rename(str(app), fline, fcol, "mk_point")
        fby, _ = changes_by_name(fresp)
        oline, ocol = find_pos(app_text, "ORIGIN,", 0, 1)
        oresp = sess.rename(str(app), oline, ocol, "BASE")
        oby, _ = changes_by_name(oresp)
        res.check(
            "lsp/rename_cross_file_fn_const",
            {k: len(v) for k, v in fby.items()} == {"app.hydro": 1, "extra.hydro": 1, "lib.hydro": 1}
            and {k: len(v) for k, v in oby.items()} == {"app.hydro": 1, "lib.hydro": 1},
            json.dumps([{k: len(v) for k, v in fby.items()},
                        {k: len(v) for k, v in oby.items()}])[:500],
        )
        # enum rename: variants must not be renamed
        cline, ccol = find_pos(app_text, "let c: Color", 0, len("let c: "))
        cresp = sess.rename(str(app), cline, ccol, "Hue")
        cby, cchanges = changes_by_name(cresp)
        clib_edits = cchanges.get(lib.resolve().as_uri(), [])
        red_pos = find_pos(lib_text, "Red", 0)
        green_pos = find_pos(lib_text, "Green", 0)
        cpos = edit_positions(clib_edits)
        res.check(
            "lsp/rename_cross_file_enum",
            {k: len(v) for k, v in cby.items()} == {"app.hydro": 5, "extra.hydro": 2, "lib.hydro": 4}
            and red_pos not in cpos and green_pos not in cpos
            and all(e.get("newText") == "Hue" for e in clib_edits),
            json.dumps([{k: len(v) for k, v in cby.items()}, cpos])[:500],
        )
        # trait + type alias rename (from extra: lib + extra reachable)
        sess.open_doc(str(extra), extra_text)
        sline, scol = find_pos(extra_text, "S: Shape", 0, len("S: "))
        sresp = sess.rename(str(extra), sline, scol, "Area")
        sby, _ = changes_by_name(sresp)
        tline, tcol = find_pos(extra_text, "-> Count", 0, len("-> "))
        tresp = sess.rename(str(extra), tline, tcol, "Amount")
        tby, _ = changes_by_name(tresp)
        res.check(
            "lsp/rename_cross_file_trait_alias",
            {k: len(v) for k, v in sby.items()} == {"extra.hydro": 1, "lib.hydro": 2}
            and {k: len(v) for k, v in tby.items()} == {"extra.hydro": 1, "lib.hydro": 1},
            json.dumps([{k: len(v) for k, v in sby.items()},
                        {k: len(v) for k, v in tby.items()}])[:500],
        )

        # --- local/scoped rename ---------------------------------------------
        local_src = '''fn main() {
    let x = 1
    let x = x + 1
    {
        let x = 2
        println("{}", x)
    }
    println("{}", x)
}
'''
        sess.change_doc(vpath, local_src)
        iline, icol = find_pos(local_src, "let x = 2", 0, len("let "))
        r = sess.rename(vpath, iline, icol, "inner")
        _, ich = changes_by_name(r)
        inner_positions = edit_positions(next(iter(ich.values())))
        ol, oc = find_pos(local_src, "let x = x + 1", 0, len("let "))
        r = sess.rename(vpath, ol, oc, "y")
        _, och = changes_by_name(r)
        outer_positions = edit_positions(next(iter(och.values())))
        stripped_lines = local_src.rstrip().split("\n")
        outer_expected = [(ol, oc),
                          (len(stripped_lines) - 2, stripped_lines[-2].rindex("x"))]
        res.check(
            "lsp/rename_local_scopes",
            inner_positions == [(iline, icol), (iline + 1, local_src.split("\n")[iline + 1].index("x", 20))]
            and outer_positions == outer_expected,
            json.dumps([inner_positions, outer_positions])[:500],
        )
        method_src = '''struct Point { x: Int, y: Int }

impl Point {
    fn shift(self, x: Int) -> Int {
        let z = self.x + x
        z
    }
}
'''
        sess.change_doc(vpath, method_src)
        mline, mcol = find_pos(method_src, "self, x: Int", 0, len("self, "))
        r = sess.rename(vpath, mline, mcol, "dx")
        _, mch = changes_by_name(r)
        mpos = edit_positions(next(iter(mch.values())))
        use_line = line_of(method_src, "let z = self.x + x")
        use_line_text = method_src.split("\n")[use_line]
        res.check(
            "lsp/rename_local_method_param",
            mpos == [(mline, mcol), (use_line, use_line_text.rindex("x"))]
            and len(mpos) == 2,
            json.dumps(mpos)[:400],
        )
        pat_rename_src = '''fn main() {
    let o: Option<Int> = Option::Some(1)
    match o {
        Option::Some(v) => println("{}", v),
        Option::None => println("none"),
    }
    if let Option::Some(w) = o {
        println("{}", w)
    }
    for i in [1, 2].iter() {
        println("{}", i)
    }
}
'''
        sess.change_doc(vpath, pat_rename_src)
        plines = pat_rename_src.split("\n")
        vl, vc = find_pos(pat_rename_src, "Option::Some(v)", 0, len("Option::Some("))
        r = sess.rename(vpath, vl, vc, "val")
        _, vch = changes_by_name(r)
        vpos = edit_positions(next(iter(vch.values())))
        wl, wc = find_pos(pat_rename_src, "Option::Some(w)", 0, len("Option::Some("))
        r = sess.rename(vpath, wl, wc, "val2")
        _, wch = changes_by_name(r)
        wpos = edit_positions(next(iter(wch.values())))
        il, ic = find_pos(pat_rename_src, "for i in", 0, len("for "))
        r = sess.rename(vpath, il, ic, "idx")
        _, ich2 = changes_by_name(r)
        ipos = edit_positions(next(iter(ich2.values())))
        res.check(
            "lsp/rename_local_pattern_for",
            vpos == [(vl, vc), (vl, plines[vl].rindex("v"))]
            and wpos == [(wl, wc), (wl + 1, plines[wl + 1].rindex("w"))]
            and ipos == [(il, ic), (il + 1, plines[il + 1].rindex("i"))],
            json.dumps([vpos, wpos, ipos])[:600],
        )

        # --- prepareRename / rename validation --------------------------------
        rej_src = '''struct Point { x: Int, y: Int }

enum Color { Red, Green }

impl Point {
    fn sum(self) -> Int { self.x + self.y }
}

fn main() {
    let p = Point { x: 1, y: 2 }
    let c = Color::Red
    let a = p.x
    let b = p.sum()
    println("{}", a + b)
}
'''
        sess.change_doc(vpath, rej_src)
        def err_of(resp):
            return (resp.get("error") or {}).get("message", "")

        kw = err_of(sess.prepare_rename(vpath, *find_pos(rej_src, "fn main", 0, 0)))
        builtin = err_of(sess.prepare_rename(vpath, *find_pos(rej_src, "println(", 0, 1)))
        field_decl = err_of(sess.prepare_rename(vpath, *find_pos(rej_src, "struct Point { x", 0, len("struct Point { "))))
        field_access = err_of(sess.prepare_rename(vpath, *find_pos(rej_src, "p.x", 0, 2)))
        method_ref = err_of(sess.prepare_rename(vpath, *find_pos(rej_src, "p.sum", 0, 2)))
        variant_ref = err_of(sess.prepare_rename(vpath, *find_pos(rej_src, "Color::Red", 0, len("Color::"))))
        blank = err_of(sess.prepare_rename(vpath, 1, 0))
        # builtin type target: `Int` in `fn sum(self) -> Int`
        int_resp = sess.prepare_rename(vpath, *find_pos(rej_src, "-> Int", 0, len("-> ")))
        int_err = err_of(int_resp)
        res.check(
            "lsp/prepare_rename_reject_targets",
            "keyword" in kw and "'fn'" in kw
            and "builtin" in builtin and "println" in builtin
            and "builtin type" in int_err and "Int" in int_err
            and "field" in field_decl and "field or method" in field_access
            and "field or method" in method_ref and "qualified" in variant_ref
            and "no symbol" in blank,
            json.dumps([kw, builtin, int_err, field_decl, field_access, method_ref,
                        variant_ref, blank])[:900],
        )
        ql, qc = find_pos(rej_src, "let p = Point", 0, len("let "))
        bad_name = err_of(sess.rename(vpath, ql, qc, "1bad"))
        kw_name = err_of(sess.rename(vpath, ql, qc, "fn"))
        ptl, ptc = find_pos(rej_src, "let p = Point", 0, len("let p = "))
        top_prep = sess.prepare_rename(vpath, ptl, ptc).get("result") or {}
        local_prep = sess.prepare_rename(vpath, ql, qc).get("result") or {}
        res.check(
            "lsp/prepare_rename_valid_and_new_name",
            "not a valid identifier" in bad_name and "keyword" in kw_name
            and top_prep.get("placeholder") == "Point"
            and top_prep.get("range", {}).get("start") == {"line": ptl, "character": ptc}
            and local_prep.get("placeholder") == "p",
            json.dumps([bad_name, kw_name, top_prep, local_prep])[:700],
        )

        # --- malformed / partial source survival ------------------------------
        malformed = [
            "fn main( {\n",
            "struct X { a: Int\n",
            "fn main() {\n    let s = \"unterminated\n",
            "fn main() {\n    let x = 1 +\n}\n",
            "fn main() {\n    p.\n",
            "match x { Option::Some(v) => { v.\n",
        ]
        survival_ok = True
        survival_detail = []
        for idx, bad in enumerate(malformed):
            diag = sess.change_doc(vpath, bad, version=10 + idx)
            diags = diag.get("params", {}).get("diagnostics", [])
            if not diags:
                survival_ok = False
                survival_detail.append(f"no diagnostics for {bad!r}")
            try:
                sess.complete(vpath, 0, 0)
                sess.hover(vpath, 0, 0)
                sess.symbols(vpath)
                sess.prepare_rename(vpath, 0, 0)
            except Exception as e:  # noqa: BLE001
                survival_ok = False
                survival_detail.append(f"{type(e).__name__}: {e}")
                break
        res.check("lsp/malformed_survival", survival_ok, "\n".join(survival_detail)[:600])

        # partial / unclosed sources still complete using healed analysis
        probe_src = '''struct Point { x: Int, y: Int }

fn main() {
    let p = Point { x: 1, y: 2 }
    let q = p.
'''
        sess.change_doc(vpath, probe_src)
        plines = probe_src.split("\n")
        need = len(plines) - 1
        if plines[-1] == "":
            need -= 1
        while need > 0 and plines[need].strip() == "":
            need -= 1
        items = sess.complete(vpath, need, len(plines[need]))
        probe_labels = set(items_map(items))
        lit_partial = '''struct Point { x: Int, y: Int }

fn main() {
    let q = Point {
        x: 1, '''
        sess.change_doc(vpath, lit_partial)
        llines = lit_partial.split("\n")
        lit_items = sess.complete(vpath, len(llines) - 1, len(llines[-1]))
        pat_partial = '''fn main() {
    let o: Option<Int> = Option::Some(1)
    match o {
        Option::Some(v) => {
            let z = v '''
        sess.change_doc(vpath, pat_partial)
        pplines = pat_partial.split("\n")
        pat_items = sess.complete(vpath, len(pplines) - 1, len(pplines[-1]))
        pat_locals = {it["label"]: it.get("detail") for it in pat_items if it.get("kind") == 6}
        res.check(
            "lsp/partial_source_completion",
            {"x", "y"} <= probe_labels
            and set(items_map(lit_items)) == {"y"}
            and pat_locals.get("v") == "Int",
            json.dumps([sorted(probe_labels), sorted(items_map(lit_items)), pat_locals])[:600],
        )
    except Exception as e:  # noqa: BLE001
        res.check("lsp/ext_session", False, f"{type(e).__name__}: {e}")
    finally:
        try:
            rc = sess.close()
        except Exception:  # noqa: BLE001
            rc = -1
        res.check("lsp/ext_shutdown", rc == 0, f"rc={rc}")


class StandaloneResults:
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
        return 1 if self.failed else 0


def main() -> int:
    hydrogen = str(ROOT / "build" / "hydrogen")
    if not os.path.exists(hydrogen):
        print(f"compiler not found: {hydrogen} (run `make` first)", file=sys.stderr)
        return 2
    res = StandaloneResults()
    run_lsp_extended_tests(res, hydrogen, str(ROOT))
    return res.summary()


if __name__ == "__main__":
    raise SystemExit(main())
