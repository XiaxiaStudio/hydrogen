#!/usr/bin/env python3
"""Game profile test runner (heavier pixel/asset/example checks).

Runs:
  * asset regeneration check (tests/games/make_assets.py --check)
  * tests/games/game_assets.hy golden (PNG/BMP/WAV decode, roundtrips, errors)
  * example games (snake/tetris/pong) headless golden runs, default + scripted
  * cross-check of every saved frame PNG with a pure-Python decoder + hash
  * determinism (the same run twice yields identical output)
  * X11: compile-only builds of all examples with --include/--link X11,
    x11_selftest.hy (pointer helpers + synthetic XEvent decoding, no display),
    and the clean error from --interactive when DISPLAY is unavailable

Usage: python3 tests/games/run_game_tests.py [--keep]
Set HGFX_SKIP_X11=1 to skip the X11 checks on hosts without libX11.
"""
from __future__ import annotations

import os
import pathlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = pathlib.Path(__file__).resolve().parents[2]
HYDROGEN = ROOT / "build" / "hydrogen"
GAMES = ROOT / "tests" / "games"
ASSETS = GAMES / "assets"
GOLDEN = GAMES / "golden"
SCRIPTS = GAMES / "scripts"
X11_FLAGS = ["--include", "stdlib/gfx/x11_min.h", "--link", "X11"]


class Results:
    def __init__(self) -> None:
        self.passed = 0
        self.failed = 0
        self.skipped = 0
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
                for line in detail.rstrip().splitlines()[:20]:
                    print(f"      {line}")

    def skip(self, name: str, why: str) -> None:
        self.skipped += 1
        print(f"SKIP  {name} ({why})")

    def summary(self) -> int:
        print()
        print(f"{self.passed} passed, {self.failed} failed, {self.skipped} skipped")
        if self.failures:
            print("failed checks:")
            for f in self.failures:
                print(f"  - {f}")
        return 1 if self.failed else 0


def run(cmd: list[str], *, cwd: pathlib.Path = ROOT, timeout: int = 120):
    return subprocess.run(cmd, cwd=str(cwd), capture_output=True, text=True, timeout=timeout)


# ---------------------------------------------------------------------------
# Pure-Python PNG/BMP decoding + Hydrogen gfx hash (independent cross-check)
# ---------------------------------------------------------------------------

M64 = 1 << 64


def i64(v: int) -> int:
    v &= M64 - 1
    return v - M64 if v >= (1 << 63) else v


def gfx_hash(w: int, h: int, pixels: list[int]) -> int:
    v = 1469598103934665603
    v = i64((v ^ w) * 1099511628211)
    v = i64((v ^ h) * 1099511628211)
    for p in pixels:
        v = i64((v ^ (p & 0xFFFFFFFF)) * 1099511628211)
    return v & 0x7FFFFFFFFFFFFFFF


def decode_png(data: bytes) -> tuple[int, int, list[int]]:
    """Decode an 8-bit non-interlaced PNG (color types 0/2/4/6) to RGBA pixels."""
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "bad PNG signature"
    pos = 8
    w = h = depth = ctype = interlace = -1
    idat = bytearray()
    while pos + 8 <= len(data):
        (clen,) = struct.unpack(">I", data[pos:pos + 4])
        ct = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + clen]
        (crc,) = struct.unpack(">I", data[pos + 8 + clen:pos + 12 + clen])
        assert crc == (zlib.crc32(ct + body) & 0xFFFFFFFF), f"bad CRC in {ct!r}"
        if ct == b"IHDR":
            w, h, depth, ctype, comp, filt, interlace = struct.unpack(">IIBBBBB", body)
            assert depth == 8 and comp == 0 and filt == 0 and interlace == 0
        elif ct == b"IDAT":
            idat += body
        elif ct == b"IEND":
            break
        pos += 12 + clen
    channels = {0: 1, 2: 3, 4: 2, 6: 4}[ctype]
    raw = zlib.decompress(bytes(idat))
    stride = w * channels
    assert len(raw) == h * (1 + stride), "unexpected raw size"
    out = bytearray(h * stride)
    prev = bytes(stride)
    for y in range(h):
        ft = raw[y * (1 + stride)]
        row = raw[y * (1 + stride) + 1:(y + 1) * (1 + stride)]
        cur = bytearray(stride)
        for i in range(stride):
            a = cur[i - channels] if i >= channels else 0
            b = prev[i]
            c = prev[i - channels] if i >= channels else 0
            v = row[i]
            if ft == 0:
                x = v
            elif ft == 1:
                x = (v + a) & 0xFF
            elif ft == 2:
                x = (v + b) & 0xFF
            elif ft == 3:
                x = (v + ((a + b) // 2)) & 0xFF
            elif ft == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                x = (v + pred) & 0xFF
            else:
                raise AssertionError(f"bad filter {ft}")
            cur[i] = x
        out[y * stride:(y + 1) * stride] = cur
        prev = bytes(cur)
    pixels: list[int] = []
    for y in range(h):
        o = y * stride
        for x in range(w):
            if ctype == 0:
                r = g = b = out[o + x]
                a = 255
            elif ctype == 2:
                r, g, b = out[o + 3 * x], out[o + 3 * x + 1], out[o + 3 * x + 2]
                a = 255
            elif ctype == 4:
                r = g = b = out[o + 2 * x]
                a = out[o + 2 * x + 1]
            else:
                r, g, b, a = out[o + 4 * x], out[o + 4 * x + 1], out[o + 4 * x + 2], out[o + 4 * x + 3]
            pixels.append((a << 24) | (r << 16) | (g << 8) | b)
    return w, h, pixels


def decode_bmp24(data: bytes) -> tuple[int, int, list[int]]:
    assert data[:2] == b"BM"
    off = struct.unpack("<I", data[10:14])[0]
    hdr = struct.unpack("<I", data[14:18])[0]
    w, h = struct.unpack("<ii", data[18:26])
    bpp = struct.unpack("<H", data[28:30])[0]
    comp = struct.unpack("<I", data[30:34])[0]
    assert bpp == 24 and comp == 0 and hdr == 40 and h > 0
    stride = ((w * 3 + 3) // 4) * 4
    pixels: list[int] = []
    for y in range(h):
        ro = off + (h - 1 - y) * stride
        for x in range(w):
            b, g, r = data[ro + 3 * x], data[ro + 3 * x + 1], data[ro + 3 * x + 2]
            pixels.append(0xFF000000 | (r << 16) | (g << 8) | b)
    return w, h, pixels


# ---------------------------------------------------------------------------
# Golden helpers
# ---------------------------------------------------------------------------

FRAME_RE = re.compile(r"^frame=(\d+) size=(\d+)x(\d+) hash=([0-9a-f]{16})")


def compare_golden(res: Results, name: str, out: str, golden_path: pathlib.Path) -> str | None:
    want = golden_path.read_text()
    if out == want:
        res.check(name, True)
        return out
    el, al = want.splitlines(), out.splitlines()
    diff = []
    for i in range(max(len(el), len(al))):
        e = el[i] if i < len(el) else "<missing>"
        a = al[i] if i < len(al) else "<missing>"
        if e != a:
            diff.append(f"line {i + 1}: expected {e!r}, got {a!r}")
    res.check(name, False, "\n".join(diff))
    return None


def run_golden(
    res: Results, name: str, cmd: list[str], golden_name: str,
) -> tuple[str, bool]:
    p = run(cmd)
    if p.returncode != 0:
        res.check(name, False, f"exit={p.returncode}\nstderr:\n{p.stderr}\nstdout:\n{p.stdout[:1500]}")
        return p.stdout, False
    if p.stderr.strip():
        res.check(name, False, f"unexpected stderr:\n{p.stderr[:800]}")
        return p.stdout, False
    out = compare_golden(res, name, p.stdout, GOLDEN / golden_name)
    return p.stdout, out is not None


def check_png_frames(res: Results, name: str, out: str, out_dir: pathlib.Path, prefix: str) -> None:
    """Every frame= line with a hash must have a PNG whose decoded hash matches."""
    lines = [ln for ln in out.splitlines() if FRAME_RE.match(ln)]
    if not lines:
        res.check(f"{name}/png_frames", False, "no frame= lines in output")
        return
    ok = True
    details = []
    for ln in lines:
        m = FRAME_RE.match(ln)
        frame, w, h, hx = int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4), 16)
        path = out_dir / f"{prefix}-{frame:04d}.png"
        if not path.exists():
            ok = False
            details.append(f"missing {path.name}")
            continue
        try:
            iw, ih, pixels = decode_png(path.read_bytes())
        except Exception as exc:  # noqa: BLE001 - report any decode problem
            ok = False
            details.append(f"{path.name}: decode error: {exc}")
            continue
        got = gfx_hash(iw, ih, pixels)
        if (iw, ih) != (w, h) or got != hx:
            ok = False
            details.append(
                f"{path.name}: decoded {iw}x{ih} hash={got:016x}, output says {w}x{h} hash={hx:016x}"
            )
    res.check(f"{name}/png_frames", ok, "\n".join(details))


def main() -> int:
    keep = "--keep" in sys.argv
    if not HYDROGEN.exists():
        print("compiler not found; run `make` first", file=sys.stderr)
        return 2
    res = Results()
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="h_gfx_tests_"))
    try:
        # 1. Committed assets must match the generator.
        p = run([sys.executable, str(GAMES / "make_assets.py"), "--check"])
        res.check("assets/regenerate_matches_committed", p.returncode == 0, p.stdout + p.stderr)

        # 2. Asset codec golden.
        rt_dir = tmp / "rt"
        rt_dir.mkdir()
        out, ok = run_golden(
            res, "assets/game_assets_golden",
            [str(HYDROGEN), "run", str(GAMES / "game_assets.hy"), "--", "tests/games/assets", str(rt_dir)],
            "game_assets.out",
        )
        if ok:
            # Cross-check files written by the H codec against the Python decoders.
            m_png = re.search(r"^file png: bytes=\d+ hash=([0-9a-f]{16}) eq=true$", out, re.M)
            m_bmp = re.search(r"^file bmp: bytes=\d+ hash=([0-9a-f]{16})$", out, re.M)
            png_ok = False
            bmp_ok = False
            if m_png and (rt_dir / "rt.png").exists():
                w, h, px = decode_png((rt_dir / "rt.png").read_bytes())
                png_ok = gfx_hash(w, h, px) == int(m_png.group(1), 16)
            if m_bmp and (rt_dir / "rt.bmp").exists():
                w, h, px = decode_bmp24((rt_dir / "rt.bmp").read_bytes())
                bmp_ok = gfx_hash(w, h, px) == int(m_bmp.group(1), 16)
            ppm = (rt_dir / "rt.ppm").read_bytes() if (rt_dir / "rt.ppm").exists() else b""
            ppm_ok = ppm.startswith(b"P6\n16 12\n255\n") and len(ppm) == 13 + 16 * 12 * 3
            res.check(
                "assets/python_cross_check",
                png_ok and bmp_ok and ppm_ok,
                f"png={png_ok} bmp={bmp_ok} ppm={ppm_ok}",
            )

        # 3. Example games: default demos (no script) and scripted scenarios.
        games = [
            ("snake", "snake_default", ["--headless", "--frames", "90"], "snake_default.out"),
            ("tetris", "tetris_default", ["--headless", "--frames", "120"], "tetris_default.out"),
            ("pong", "pong_default", ["--headless", "--frames", "200"], "pong_default.out"),
            ("snake", "snake_script", ["--headless", "--frames", "100", "--seed", "27",
                                       "--script", "tests/games/scripts/snake_tour.input",
                                       "--checkpoints", "0,5,20,36,42,60,80,99"], "snake_script.out"),
            ("tetris", "tetris_script", ["--headless", "--frames", "1000", "--seed", "32",
                                         "--script", "tests/games/scripts/tetris_clear.input",
                                         "--checkpoints", "0,200,265,660,700,999"], "tetris_script.out"),
            ("pong", "pong_script", ["--headless", "--frames", "700", "--seed", "5",
                                     "--script", "tests/games/scripts/pong_match.input",
                                     "--checkpoints", "0,54,200,274,290,400,500,699"], "pong_script.out"),
        ]
        for game, label, extra, golden_name in games:
            out_dir = tmp / label
            out_dir.mkdir()
            cmd = [str(HYDROGEN), "run", f"examples/games/{game}.hy", *X11_FLAGS, "--", *extra,
                   "--out", str(out_dir)]
            out, ok = run_golden(res, f"examples/{label}", cmd, golden_name)
            if ok:
                check_png_frames(res, f"examples/{label}", out, out_dir, game)
                # Every checkpoint rendered must have written exactly one PNG.
                n_frames = sum(1 for ln in out.splitlines() if FRAME_RE.match(ln))
                n_pngs = len(list(out_dir.glob("*.png")))
                res.check(f"examples/{label}/png_count", n_frames == n_pngs,
                          f"{n_frames} frames vs {n_pngs} png files")

        # 4. Determinism: repeating a scripted run gives identical output.
        p1 = run([str(HYDROGEN), "run", "examples/games/snake.hy", *X11_FLAGS, "--", "--headless",
                  "--frames", "60", "--seed", "27", "--checkpoints", "all"])
        p2 = run([str(HYDROGEN), "run", "examples/games/snake.hy", *X11_FLAGS, "--", "--headless",
                  "--frames", "60", "--seed", "27", "--checkpoints", "all"])
        res.check("examples/deterministic_repeat",
                  p1.returncode == 0 and p1.stdout == p2.stdout and len(p1.stdout) > 0,
                  f"rc={p1.returncode}/{p2.returncode} equal={p1.stdout == p2.stdout}")

        # 5. Argument errors are clean and non-fatal.
        bad = run([str(HYDROGEN), "run", "examples/games/snake.hy", *X11_FLAGS, "--", "--frames", "5",
                   "--checkpoints", "9"])
        res.check("examples/bad_checkpoint",
                  bad.returncode == 1 and "checkpoint" in bad.stdout and "panic" not in bad.stderr,
                  f"rc={bad.returncode}\n{bad.stdout}\n{bad.stderr}")
        bad2 = run([str(HYDROGEN), "run", "examples/games/pong.hy", *X11_FLAGS, "--", "--bogus"])
        res.check("examples/bad_argument",
                  bad2.returncode == 1 and "unknown argument" in bad2.stdout,
                  f"rc={bad2.returncode}\n{bad2.stdout}\n{bad2.stderr}")

        # 6. X11: compile-only builds + self-test + clean headless error.
        skip_x11 = os.environ.get("HGFX_SKIP_X11") == "1"
        if skip_x11:
            res.skip("x11", "HGFX_SKIP_X11=1")
        else:
            x11_dir = tmp / "x11"
            x11_dir.mkdir()
            build_ok = True
            details = []
            for game in ("snake", "tetris", "pong"):
                bp = run([str(HYDROGEN), "build", f"examples/games/{game}.hy", "-o",
                          str(x11_dir / game), *X11_FLAGS])
                ok = bp.returncode == 0 and (x11_dir / game).exists()
                build_ok = build_ok and ok
                if not ok:
                    details.append(f"{game}: rc={bp.returncode} {bp.stderr[:400]}")
            res.check("x11/compile_examples", build_ok, "\n".join(details))
            # Run the compiled snake binary headless to prove the dynamic binary works.
            if (x11_dir / "snake").exists():
                bp = run([str(x11_dir / "snake"), "--headless", "--frames", "10",
                          "--checkpoints", "0,9"])
                res.check("x11/compiled_binary_runs",
                          bp.returncode == 0 and "frame=9" in bp.stdout and not bp.stderr.strip(),
                          f"rc={bp.returncode}\n{bp.stdout}\n{bp.stderr}")
            # Self-test (pointer helpers + synthetic XEvent decoding, no X server needed).
            sp = run([str(HYDROGEN), "run", "tests/games/x11_selftest.hy", *X11_FLAGS])
            got_lines = sp.stdout.splitlines()
            want_lines = (GOLDEN / "x11_selftest.out").read_text().splitlines()
            ok = sp.returncode == 0 and len(got_lines) == len(want_lines)
            detail = ""
            if ok:
                for g, w in zip(got_lines, want_lines):
                    if w.startswith("open: "):
                        if not (g.startswith("open: x11: cannot open display") or g == "open: ok presented events=0"):
                            ok = False
                            detail = f"unexpected open line: {g!r}"
                    elif g != w:
                        ok = False
                        detail = f"expected {w!r}, got {g!r}"
            else:
                detail = f"rc={sp.returncode} lines={len(got_lines)}/{len(want_lines)}\n{sp.stderr[:600]}"
            res.check("x11/selftest", ok, detail)
            # Without DISPLAY, --interactive must fail cleanly (no crash/panic).
            if not os.environ.get("DISPLAY"):
                ip = run([str(HYDROGEN), "run", "examples/games/snake.hy", *X11_FLAGS, "--",
                          "--interactive"], timeout=20)
                res.check("x11/interactive_without_display",
                          ip.returncode == 1 and "cannot open display" in ip.stdout and
                          "panic" not in ip.stderr,
                          f"rc={ip.returncode}\n{ip.stdout}\n{ip.stderr}")
            else:
                res.skip("x11/interactive_without_display", "DISPLAY is set")
    finally:
        if keep:
            print(f"kept temp dir: {tmp}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    return res.summary()


if __name__ == "__main__":
    raise SystemExit(main())
