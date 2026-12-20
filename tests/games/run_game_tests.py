#!/usr/bin/env python3
"""Game profile test runner (heavier pixel/asset/example checks).

Runs:
  * asset regeneration check (tests/games/make_assets.py --check)
  * tests/games/game_assets.hydro golden (PNG/BMP/WAV decode, roundtrips, errors)
  * example games (snake/tetris/pong) headless golden runs, default + scripted
  * cross-check of every saved frame PNG with a pure-Python decoder + hash
  * determinism (the same run twice yields identical output)
  * X11: compile-only builds of all examples with --include/--link X11,
    x11_selftest.hydro (pointer helpers + synthetic XEvent decoding, no display),
    and the clean error from --interactive when DISPLAY is unavailable
  * audio: pure-H mixer self-test (audio_selftest.hydro golden + determinism,
    volume/pan/clip, loop/fade/rate, WAV clip mixing, soft sink), ALSA
    compile-only + "null" device roundtrip (alsa_selftest.hydro, skipped when
    libasound is absent), headless --audio runs for all examples with the null
    device (deterministic summary, non-audio output unchanged) and clean audio
    CLI/device errors

The example games import both x11.hydro and alsa.hydro, so they are built with
--include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h --link X11
--link asound.  Audio is off unless --audio is passed; default golden runs
never open a sound device.

Usage: python3 tests/games/run_game_tests.py [--keep]
       python3 tests/games/run_game_tests.py --windows-host win [--windows-remote-dir F:/H/hydrogen-remote]
Set HGFX_SKIP_X11=1 to skip the X11 checks on hosts without libX11.
Set HGFX_SKIP_ALSA=1 to skip the ALSA checks (the examples still link asound).

With --windows-host HOST the runner additionally cross-builds the three
examples for x86_64-windows (stdlib/gfx/win32_min.h + kernel32/user32/gdi32/
winmm) and executes the headless default + scripted golden cases on the real
Windows host through tests/tools/remote_run.py's SSH transport, plus the
`--audio --audio-device null` silent-sink summary goldens.  The local checks
stay unchanged (38 checks); the Windows section adds 3 PE build checks, 6
headless golden runs, 3 null-sink audio golden runs and 1 PE DLL-name check.
"""
from __future__ import annotations

import ctypes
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
AUDIO_FLAGS = ["--include", "stdlib/gfx/alsa_min.h", "--link", "asound"]
# The example games import x11.hydro and alsa.hydro (via game_common.hydro), so both
# optional backends are linked for every example build.
GAME_FLAGS = X11_FLAGS + AUDIO_FLAGS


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
# Real-Windows (SSH) headless golden mode
# ---------------------------------------------------------------------------

WINDOWS_FLAGS = ["--include", "stdlib/gfx/win32_min.h", "--link", "kernel32",
                 "--link", "user32", "--link", "gdi32", "--link", "winmm"]
# (check name, game, args, golden).  "@SCRIPT:<repo path>" is uploaded next to
# the PE and passed as its remote absolute path.
WIN_GAME_CASES = [
    ("win/examples/snake_default", "snake", ["--headless", "--frames", "90"],
     "snake_default.out"),
    ("win/examples/tetris_default", "tetris", ["--headless", "--frames", "120"],
     "tetris_default.out"),
    ("win/examples/pong_default", "pong", ["--headless", "--frames", "200"],
     "pong_default.out"),
    ("win/examples/snake_script", "snake",
     ["--headless", "--frames", "100", "--seed", "27",
      "--script", "@SCRIPT:tests/games/scripts/snake_tour.input",
      "--checkpoints", "0,5,20,36,42,60,80,99"], "snake_script.out"),
    ("win/examples/tetris_script", "tetris",
     ["--headless", "--frames", "1000", "--seed", "32",
      "--script", "@SCRIPT:tests/games/scripts/tetris_clear.input",
      "--checkpoints", "0,200,265,660,700,999"], "tetris_script.out"),
    ("win/examples/pong_script", "pong",
     ["--headless", "--frames", "700", "--seed", "5",
      "--script", "@SCRIPT:tests/games/scripts/pong_match.input",
      "--checkpoints", "0,54,200,274,290,400,500,699"], "pong_script.out"),
    ("win/audio/snake_null", "snake",
     ["--headless", "--frames", "90", "--checkpoints", "none",
      "--audio", "--audio-device", "null"], "snake_audio_null.out"),
    ("win/audio/tetris_null", "tetris",
     ["--headless", "--frames", "120", "--checkpoints", "none",
      "--audio", "--audio-device", "null"], "tetris_audio_null.out"),
    ("win/audio/pong_null", "pong",
     ["--headless", "--frames", "200", "--checkpoints", "none",
      "--audio", "--audio-device", "null"], "pong_audio_null.out"),
]


def run_windows_games(res: Results, host: str, remote_dir: str, tmp: pathlib.Path,
                      keep: bool) -> None:
    """Cross-build the examples for x86_64-windows and run the headless
    golden cases on the real Windows host (SSH transport from
    tests/tools/remote_run.py)."""
    sys.path.insert(0, str(ROOT / "tests" / "tools"))
    import remote_run  # noqa: E402 - local helper module

    remote = remote_run.Remote(host, "windows", remote_dir or None, 120, False, False)
    wtmp = tmp / "win_games"
    wtmp.mkdir(parents=True, exist_ok=True)
    built: dict[str, pathlib.Path] = {}
    for game in ("snake", "tetris", "pong"):
        exe = wtmp / f"{game}.exe"
        bp = run([str(HYDROGEN), "build", f"examples/games/{game}.hydro",
                  "--target=x86_64-windows", "-o", str(exe), *WINDOWS_FLAGS])
        ok = bp.returncode == 0 and exe.exists() and exe.read_bytes()[:2] == b"MZ"
        res.check(f"win/build/{game}", ok,
                  f"rc={bp.returncode}\n{bp.stdout[-600:]}\n{bp.stderr[-600:]}")
        if ok:
            built[game] = exe
    if len(built) == 3:
        # The PEs must link the Windows gfx DLLs through the W4 dynamic FFI:
        # UTF-16LE DLL names + "FFI: " messages live in .data.
        dll_ok = True
        details = []
        for game, exe in built.items():
            data = exe.read_bytes()
            for dll in ("kernel32.dll", "user32.dll", "gdi32.dll", "winmm.dll", "ucrtbase.dll"):
                if dll.encode("utf-16le") not in data:
                    dll_ok = False
                    details.append(f"{game}: missing UTF-16LE {dll}")
            if b"FFI: " not in data:
                dll_ok = False
                details.append(f"{game}: missing FFI panic strings")
        res.check("win/pe/gfx-dlls", dll_ok, "\n".join(details))
    try:
        for label, game, args, golden_name in WIN_GAME_CASES:
            exe = built.get(game)
            if exe is None:
                res.check(label, False, f"no Windows PE built for {game}")
                continue
            run_dir = remote.run_dir + "/" + remote_run.safe_remote_subdir(label.replace("/", "_"))
            local = pathlib.Path(tempfile.mkdtemp(prefix="h_gfx_win_"))
            try:
                remote.make_dir(run_dir)
                shutil.copyfile(exe, local / "prog.exe")
                uploads = [local / "prog.exe"]
                out_args: list[str] = []
                for a in args:
                    if a.startswith("@SCRIPT:"):
                        src = ROOT / a[len("@SCRIPT:"):]
                        shutil.copyfile(src, local / src.name)
                        uploads.append(local / src.name)
                        out_args.append(run_dir + "/" + src.name)
                    else:
                        out_args.append(a)
                script = local / "run.ps1"
                script.write_text(
                    remote_run.windows_run_script(run_dir, bool(out_args), False),
                    encoding="utf-8-sig")
                uploads.append(script)
                if out_args:
                    (local / "args.line").write_text(
                        remote_run.windows_command_line(out_args), encoding="utf-8")
                    uploads.append(local / "args.line")
                remote.upload(uploads, run_dir)
                remote.execute(run_dir, True, 120)
                cap = local / "capture"
                cap.mkdir()
                remote.download([run_dir + "/rc.txt", run_dir + "/out.bin",
                                 run_dir + "/err.bin"], cap)
                rc = int((cap / "rc.txt").read_text(encoding="ascii", errors="replace").strip())
                out = (cap / "out.bin").read_bytes() if (cap / "out.bin").exists() else b""
                err = (cap / "err.bin").read_bytes() if (cap / "err.bin").exists() else b""
                want = (GOLDEN / golden_name).read_bytes()
                ok = rc == 0 and not err.strip() and out == want
                detail = ""
                if not ok:
                    detail = f"rc={rc} stderr={err[:400]!r}"
                    wl = want.decode("utf-8", "replace").splitlines()
                    gl = out.decode("utf-8", "replace").splitlines()
                    for i in range(max(len(wl), len(gl))):
                        w = wl[i] if i < len(wl) else "<missing>"
                        g = gl[i] if i < len(gl) else "<missing>"
                        if w != g:
                            detail += f"\nline {i + 1}: expected {w!r}, got {g!r}"
                            break
                res.check(label, ok, detail)
            except Exception as exc:  # noqa: BLE001 - report any transport problem
                res.check(label, False, f"remote error: {exc}")
            finally:
                shutil.rmtree(local, ignore_errors=True)
    finally:
        if not keep:
            remote.cleanup(remote.run_dir)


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
    win_host = ""
    win_remote_dir = ""
    argv = sys.argv[1:]
    i = 0
    while i < len(argv):
        a = argv[i]
        if a == "--windows-host" and i + 1 < len(argv):
            win_host = argv[i + 1]
            i += 2
            continue
        if a.startswith("--windows-host="):
            win_host = a.split("=", 1)[1]
        elif a == "--windows-remote-dir" and i + 1 < len(argv):
            win_remote_dir = argv[i + 1]
            i += 2
            continue
        elif a.startswith("--windows-remote-dir="):
            win_remote_dir = a.split("=", 1)[1]
        i += 1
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
            [str(HYDROGEN), "run", str(GAMES / "game_assets.hydro"), "--", "tests/games/assets", str(rt_dir)],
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
            cmd = [str(HYDROGEN), "run", f"examples/games/{game}.hydro", *GAME_FLAGS, "--", *extra,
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
        p1 = run([str(HYDROGEN), "run", "examples/games/snake.hydro", *GAME_FLAGS, "--", "--headless",
                  "--frames", "60", "--seed", "27", "--checkpoints", "all"])
        p2 = run([str(HYDROGEN), "run", "examples/games/snake.hydro", *GAME_FLAGS, "--", "--headless",
                  "--frames", "60", "--seed", "27", "--checkpoints", "all"])
        res.check("examples/deterministic_repeat",
                  p1.returncode == 0 and p1.stdout == p2.stdout and len(p1.stdout) > 0,
                  f"rc={p1.returncode}/{p2.returncode} equal={p1.stdout == p2.stdout}")

        # 5. Argument errors are clean and non-fatal.
        bad = run([str(HYDROGEN), "run", "examples/games/snake.hydro", *GAME_FLAGS, "--", "--frames", "5",
                   "--checkpoints", "9"])
        res.check("examples/bad_checkpoint",
                  bad.returncode == 1 and "checkpoint" in bad.stdout and "panic" not in bad.stderr,
                  f"rc={bad.returncode}\n{bad.stdout}\n{bad.stderr}")
        bad2 = run([str(HYDROGEN), "run", "examples/games/pong.hydro", *GAME_FLAGS, "--", "--bogus"])
        res.check("examples/bad_argument",
                  bad2.returncode == 1 and "unknown argument" in bad2.stdout,
                  f"rc={bad2.returncode}\n{bad2.stdout}\n{bad2.stderr}")

        # 6. Audio: pure-H mixer self-test (no FFI) + ALSA backend + example flags.
        asr = run([str(HYDROGEN), "run", "tests/games/audio_selftest.hydro"])
        if asr.returncode != 0:
            res.check("audio/selftest", False,
                      f"rc={asr.returncode}\nstderr:\n{asr.stderr[:1500]}\nstdout:\n{asr.stdout[:1500]}")
        else:
            parsed: dict[str, dict[str, str]] = {}
            for ln in asr.stdout.splitlines():
                parts = ln.split(None, 2)
                if len(parts) < 3:
                    continue
                grp = parts[0].rstrip(":")
                name = parts[1]
                rest = parts[2].split()
                fields: dict[str, str] = {}
                if "=" in name:
                    rest = [name] + rest
                    name = "values"
                for tok in rest:
                    if "=" in tok:
                        k, v = tok.split("=", 1)
                        fields[k] = v
                parsed[f"{grp}/{name}"] = fields

            compare_golden(res, "audio/selftest_golden", asr.stdout,
                           GOLDEN / "audio_selftest.out")

            det = parsed.get("mix/deterministic", {})
            res.check("audio/mixer_deterministic",
                      det.get("eq") == "true" and det.get("h1") == det.get("h2") and
                      len(det.get("h1", "")) == 16 and det.get("h1") != "0" * 16,
                      f"deterministic={det}")

            vol = parsed.get("mix/volume", {})
            pan = parsed.get("mix/pan", {})
            clip = parsed.get("mix/clip", {})
            ok_vpc = (
                vol.get("full") == "1000" and vol.get("half") == "500" and vol.get("zero") == "0" and
                pan.get("left_l") == "1000" and pan.get("left_r") == "0" and
                pan.get("center_l") == "1000" and pan.get("center_r") == "1000" and
                pan.get("right_l") == "0" and pan.get("right_r") == "1000" and
                clip.get("single") == "30000" and clip.get("hi") == "32767" and
                clip.get("lo") == "-32768"
            )
            res.check("audio/volume_pan_clip", ok_vpc,
                      f"volume={vol} pan={pan} clip={clip}")

            loop = parsed.get("mix/loop", {})
            fade_in = parsed.get("mix/fade_in", {})
            fade_out = parsed.get("mix/fade_out", {})
            rate = parsed.get("mix/rate", {})
            ok_lfr = (
                loop.get("eq") == "true" and loop.get("voices_left") == "1" and
                fade_in.get("first") == "0" and fade_in.get("first_r") == "0" and
                fade_in.get("peak") == "1000" and fade_in.get("voices_left") == "0" and
                fade_out.get("peak") == "1000" and fade_out.get("last") == "0" and
                fade_out.get("last_r") == "0" and fade_out.get("voices_left") == "0" and
                rate.get("r200_eq") == "true" and rate.get("r50_eq") == "true"
            )
            res.check("audio/loop_fade_rate", ok_lfr,
                      f"loop={loop} fade_in={fade_in} fade_out={fade_out} rate={rate}")

            wm = parsed.get("clip/wav_mono", {})
            wmm = parsed.get("mix/wav_mono", {})
            ws = parsed.get("clip/wav_stereo", {})
            ws48 = parsed.get("mix/wav_stereo_48k", {})
            ws44 = parsed.get("mix/wav_stereo_44k", {})
            ok_wav = (
                wm.get("frames") == "16" and wm.get("len") == "16" and wm.get("rate") == "44100" and
                wm.get("ch") == "1" and wmm.get("voices_left") == "0" and
                ws.get("frames") == "12" and ws.get("len") == "24" and ws.get("rate") == "48000" and
                ws.get("ch") == "2" and ws48.get("first") == "-5000" and
                ws48.get("last") == "-2700" and ws48.get("voices_left") == "0" and
                ws44.get("voices_left") == "0"
            )
            res.check("audio/wav_clip_to_mixer", ok_wav,
                      f"mono={wm}/{wmm} stereo={ws}/{ws48}/{ws44}")

            # The sink line's first token is "frames=200"; parse it explicitly.
            sink_fields: dict[str, str] = {}
            for ln in asr.stdout.splitlines():
                if ln.startswith("sink: "):
                    for tok in ln[len("sink: "):].split():
                        if "=" in tok:
                            k, v = tok.split("=", 1)
                            sink_fields[k] = v
            ok_sink = (
                sink_fields.get("frames") == "200" and sink_fields.get("writes") == "2" and
                sink_fields.get("len") == "400" and sink_fields.get("pcm_len") == "800" and
                sink_fields.get("eq") == "true" and sink_fields.get("hash_eq") == "true" and
                sink_fields.get("hash") == sink_fields.get("direct_hash") and
                len(sink_fields.get("hash", "")) == 16
            )
            res.check("audio/soft_sink", ok_sink, f"sink={sink_fields}")

        # ALSA backend: compile-only + null-device roundtrip (no hardware needed).
        skip_alsa = os.environ.get("HGFX_SKIP_ALSA") == "1"
        has_asound = False
        try:
            ctypes.CDLL("libasound.so.2")
            has_asound = True
        except OSError:
            has_asound = False
        if skip_alsa or not has_asound:
            res.skip("audio/alsa", "HGFX_SKIP_ALSA=1" if skip_alsa else "libasound.so.2 not found")
        else:
            audio_dir = tmp / "audio"
            audio_dir.mkdir()
            ab = run([str(HYDROGEN), "build", "tests/games/alsa_selftest.hydro", "-o",
                      str(audio_dir / "alsa_selftest"), *AUDIO_FLAGS])
            res.check("audio/alsa_compile",
                      ab.returncode == 0 and (audio_dir / "alsa_selftest").exists(),
                      f"rc={ab.returncode}\n{ab.stderr[:800]}")
            if (audio_dir / "alsa_selftest").exists():
                ap = run([str(audio_dir / "alsa_selftest"), "null"])
                opens = [ln for ln in ap.stdout.splitlines() if ln.startswith("open: ")]
                ok_open = (
                    ap.returncode == 0 and len(opens) == 1 and
                    re.match(r"^open: ok rate=44100 frames=441 wrote=441 hash=[0-9a-f]{16} "
                             r"drain_ok=true write_err=$", opens[0]) is not None
                )
                ok_bad = ("bad_device: err=alsa: cannot open PCM device 'hydrogen_no_such_device'"
                          in ap.stdout and "bad_rate: err=alsa: sample rate must be 8000..192000"
                          in ap.stdout)
                ok_closed = ("closed_write: err=alsa: write on a closed PCM handle" in ap.stdout and
                             "closed: drain_ok=true close_ok=true" in ap.stdout)
                res.check("audio/alsa_null_roundtrip",
                          ok_open and ok_bad and ok_closed and "panic" not in ap.stderr,
                          f"rc={ap.returncode}\nstdout:\n{ap.stdout}\nstderr:\n{ap.stderr[:800]}")

        # Headless --audio with the null device: deterministic summary, frame
        # lines byte-identical to the run without audio; all three examples
        # drive their SFX hooks.
        base_cmd = [str(HYDROGEN), "run", "examples/games/snake.hydro", *GAME_FLAGS, "--",
                    "--headless", "--frames", "90", "--checkpoints", "0,45,89"]
        base_run = run(base_cmd)
        audio_cmd1 = base_cmd + ["--audio", "--audio-device", "null"]
        a1 = run(audio_cmd1)
        a2 = run(audio_cmd1)
        a_lines = a1.stdout.splitlines()
        audio_re = re.compile(r"^audio frames=132300 hash=([0-9a-f]{16})$")
        m_audio = audio_re.match(a_lines[-1]) if a_lines else None
        prefix_ok = a1.stdout.startswith(base_run.stdout)
        suffix = a1.stdout[len(base_run.stdout):].strip() if prefix_ok else ""
        ok_headless = (
            base_run.returncode == 0 and a1.returncode == 0 and a2.returncode == 0 and
            not a1.stderr.strip() and a1.stdout == a2.stdout and
            m_audio is not None and m_audio.group(1) != "0" * 16 and
            prefix_ok and suffix == a_lines[-1] and a_lines[-1].startswith("audio frames=132300 ")
        )
        detail = (f"base_rc={base_run.returncode} a1_rc={a1.returncode} a2_rc={a2.returncode}\n"
                  f"a1_tail={a_lines[-2:]}\nstderr={a1.stderr[:400]}")
        # Tetris scripted run (line clear) and pong scripted run (goals/win).
        for game, extra, want_frames in (
            ("tetris", ["--headless", "--frames", "1000", "--seed", "32", "--script",
                        "tests/games/scripts/tetris_clear.input", "--checkpoints", "none",
                        "--audio", "--audio-device", "null"], 1000 * 1470),
            ("pong", ["--headless", "--frames", "700", "--seed", "5", "--script",
                      "tests/games/scripts/pong_match.input", "--checkpoints", "none",
                      "--audio", "--audio-device", "null"], 700 * 1470),
        ):
            gp = run([str(HYDROGEN), "run", f"examples/games/{game}.hydro", *GAME_FLAGS, "--", *extra])
            glines = gp.stdout.splitlines()
            gm = re.search(r"^audio frames=(\d+) hash=([0-9a-f]{16})$", glines[-1]) if glines else None
            ok_g = (gp.returncode == 0 and not gp.stderr.strip() and gm is not None and
                    int(gm.group(1)) == want_frames and gm.group(2) != "0" * 16)
            if not ok_g:
                ok_headless = False
                detail += f"\n{game}: rc={gp.returncode} tail={glines[-3:]} stderr={gp.stderr[:400]}"
        res.check("audio/headless_null_deterministic", ok_headless, detail)

        # Audio CLI/device errors are clean (exit 1, message on stdout, no panic).
        bad_dev = run([str(HYDROGEN), "run", "examples/games/snake.hydro", *GAME_FLAGS, "--",
                       "--headless", "--frames", "30", "--checkpoints", "none", "--audio",
                       "--audio-device", "hydrogen_no_such_device"])
        missing = run([str(HYDROGEN), "run", "examples/games/snake.hydro", *GAME_FLAGS, "--",
                       "--headless", "--audio-device"])
        empty = run([str(HYDROGEN), "run", "examples/games/snake.hydro", *GAME_FLAGS, "--",
                     "--headless", "--audio-device", ""])
        ok_cli = (
            bad_dev.returncode == 1 and
            "snake: alsa: cannot open PCM device 'hydrogen_no_such_device'" in bad_dev.stdout and
            "frame=" not in bad_dev.stdout and "panic" not in bad_dev.stderr and
            missing.returncode == 1 and "option --audio-device needs a value" in missing.stdout and
            "panic" not in missing.stderr and
            empty.returncode == 1 and "needs a non-empty device name" in empty.stdout and
            "panic" not in empty.stderr
        )
        res.check("audio/cli_errors", ok_cli,
                  f"bad_dev rc={bad_dev.returncode} out={bad_dev.stdout[:300]} err={bad_dev.stderr[:200]}\n"
                  f"missing rc={missing.returncode} out={missing.stdout[:200]}\n"
                  f"empty rc={empty.returncode} out={empty.stdout[:200]}")

        # 7. X11: compile-only builds + self-test + clean headless error.
        skip_x11 = os.environ.get("HGFX_SKIP_X11") == "1"
        if skip_x11:
            res.skip("x11", "HGFX_SKIP_X11=1")
        else:
            x11_dir = tmp / "x11"
            x11_dir.mkdir()
            build_ok = True
            details = []
            for game in ("snake", "tetris", "pong"):
                bp = run([str(HYDROGEN), "build", f"examples/games/{game}.hydro", "-o",
                          str(x11_dir / game), *GAME_FLAGS])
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
            sp = run([str(HYDROGEN), "run", "tests/games/x11_selftest.hydro", *X11_FLAGS])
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
                ip = run([str(HYDROGEN), "run", "examples/games/snake.hydro", *GAME_FLAGS, "--",
                          "--interactive"], timeout=20)
                res.check("x11/interactive_without_display",
                          ip.returncode == 1 and "cannot open display" in ip.stdout and
                          "panic" not in ip.stderr,
                          f"rc={ip.returncode}\n{ip.stdout}\n{ip.stderr}")
            else:
                res.skip("x11/interactive_without_display", "DISPLAY is set")
        # 8. Optional real-Windows headless golden mode (SSH).
        if win_host:
            run_windows_games(res, win_host, win_remote_dir, tmp, keep)
        else:
            print("note: --windows-host not given; real-Windows game golden runs skipped")
    finally:
        if keep:
            print(f"kept temp dir: {tmp}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    return res.summary()


if __name__ == "__main__":
    raise SystemExit(main())
