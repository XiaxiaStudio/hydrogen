# Hydrogen 2D Game Development Guide (`gfx` profile)

This guide covers the pure-H 2D game library in `stdlib/gfx/`, the example games
in `examples/games/`, the deterministic headless workflow, the optional X11
window backend, the optional ALSA audio backend, and the limits of the current
implementation.

Everything in `stdlib/gfx/` is plain Hydrogen source (no compiler changes, no
third-party libraries, no FFI except the optional `x11.hydro` and `alsa.hydro`
modules). The library is imported with relative paths because H resolves
imports relative to the importing file:

```hydrogen
// from examples/games/*.hydro or tests/run/*.hydro
import "../../stdlib/gfx/gfx.hydro"
```

`gfx.hydro` is the umbrella import (all pure modules, including `audio.hydro`).
`x11.hydro` and `alsa.hydro` are imported separately and require C FFI build flags
(see [X11 backend](#x11-backend) and [Audio](#8-audio-audiohy-alsahy-alsa_minh)).

Quick start (deterministic headless run of an example game):

```sh
make -j4
./build/hydrogen run examples/games/snake.hydro \
    --include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h \
    --link X11 --link asound -- --headless --frames 90
python3 tests/games/run_game_tests.py      # assets, codecs, examples, PNG/X11/audio checks
```

> The example games import `x11.hydro` directly and `alsa.hydro` via `game_common.hydro`,
> so their builds always pass `--include stdlib/gfx/x11_min.h --include
> stdlib/gfx/alsa_min.h --link X11 --link asound`. Headless mode never opens a
> display and never opens an audio device unless `--audio` is given; the
> dynamic ELF links `libX11.so.6` and `libasound.so.2`. The pure library
> (`gfx.hydro` including `audio.hydro`) and the `tests/run/game_*.hydro` tests need no
> FFI flags at all.

---

## 1. Design overview

Hydrogen has value semantics: function parameters and `self` are immutable,
there are no user-defined mutating methods, and the runtime heap is a bump
allocator (memory is never reclaimed during the process). That shapes the
library into two drawing layers:

1. **`Canvas` values** — an immutable framebuffer `w`, `h`, `pixels`, plus a
   clip rectangle. Every operation (`fill_rect`, `draw_text`, `blit`, ...)
   returns a *new* `Canvas`; the old one is unchanged. Each operation copies the
   pixel buffer (two allocations per call in the current compiler). Use this
   for tools, tests, small images, screenshots and asset generation.
2. **Retained command lists (`GfxCmd`) + one software rasterizer** — build
   `var cmds: Array<GfxCmd> = []`, push command values returned by the `gfx_*`
   builders, then call

   ```hydrogen
   let canvas = gfx_render(width, height, bg_color, cmds, images)
   ```

   once per frame. `gfx_render` allocates the framebuffer once and rasterizes
   all commands in place (one slice + one final slice, no per-command
   allocation). The same command list can be replayed by the X11 backend via
   `x11_present`, giving geometry parity between headless and windowed modes.

This is the recommended game architecture: game state is a small value struct,
`step(state, input)` returns the next state, `scene(state)` returns a command
list, and the backend either renders it (`gfx_render`) or replays it
(`x11_present`). Because canvas operations copy the whole framebuffer, do not
use them inside a real-time loop over a large canvas; see
[Performance notes](#performance-notes).

### Pixel format

* Pixels are 64-bit `Int` values holding `0xAARRGGBB` (RGBA8888).
* Memory layout is row-major, top-left origin: `pixels[y * w + x]`.
* Colors are straight (non-premultiplied) alpha. `AA = 255` is opaque,
  `AA = 0` is fully transparent.
* A framebuffer created with `Canvas::new` / `gfx_render` should use an opaque
  background; all drawing blends source-over onto the destination with
  `gfx_blend_over`, which produces an opaque result.
* `Image` uses the same pixel format and layout. Decoded PNGs keep their alpha;
  BMP 24-bit has alpha 255.

### Color helpers (`color.hydro`)

| Function | Description |
|---|---|
| `gfx_rgb(r, g, b)` | opaque `0xFFRRGGBB` (channels clamped to 0..255) |
| `gfx_rgba(r, g, b, a)` | `0xAARRGGBB` (clamped) |
| `gfx_color_r/g/b/a(c)` | extract channel 0..255 |
| `gfx_color_with_alpha(c, a)` | replace alpha |
| `gfx_color_fade(c, a)` | multiply alpha by `a/255` |
| `gfx_blend_over(dst, src)` | source-over alpha blend, returns opaque |
| `gfx_lerp_color(a, b, t)` | linear interpolation, `t` = 0..255 |

Constants: `GFX_BLACK`, `GFX_WHITE`, `GFX_RED`, `GFX_GREEN`, `GFX_BLUE`,
`GFX_YELLOW`, `GFX_CYAN`, `GFX_MAGENTA`, `GFX_GRAY`, `GFX_DARKGRAY`,
`GFX_LIGHTGRAY`, `GFX_ORANGE`, `GFX_PURPLE`, `GFX_BROWN`, `GFX_TRANSPARENT`.

Example: `let sky = gfx_rgb(24, 32, 48)`; `let glass = gfx_rgba(255, 255, 255, 96)`.

---

## 2. Canvas API (`canvas.hydro`)

```hydrogen
struct Canvas {
    w: Int, h: Int,
    pixels: Array<Int>,
    clip_x: Int, clip_y: Int, clip_w: Int, clip_h: Int,
}
```

All methods below return a **new** `Canvas` (the receiver is unchanged).
Coordinates are integer pixels; rectangles use a top-left corner plus width and
height (`w <= 0` or `h <= 0` draws nothing). Out-of-bounds coordinates are
clipped.

| Method | Effect |
|---|---|
| `Canvas::new(w, h, fill)` | new canvas filled with `fill`; panics if `w<=0`, `h<=0`, or the image limits are exceeded |
| `Canvas::from_image(img)` / `to_image()` | convert between `Canvas` and `Image` |
| `width()` / `height()` | dimensions |
| `in_bounds(x, y)` / `pixel(x, y)` | bounds test; pixel read (`pixel` returns 0 out of bounds; no panic) |
| `fill(color)` | fill the whole canvas (`Clear`; ignores the clip rectangle) |
| `fill_rect(x, y, w, h, color)` | filled rectangle (alpha < 255 blends) |
| `draw_rect(x, y, w, h, color)` | 1-pixel outline |
| `draw_line(x0, y0, x1, y1, color)` | Bresenham line in all octants, clipped |
| `draw_pixel(x, y, color)` | one pixel (blends) |
| `blit(src, sx, sy, sw, sh, dx, dy)` | copy `src` region (in `Image` pixels) to `(dx, dy)`; skips alpha 0, blends 0 < alpha < 255, fast-copies opaque pixels |
| `blit_scaled(src, sx, sy, sw, sh, dx, dy, dw, dh)` | nearest-neighbor scaling of the source region |
| `draw_text(x, y, text, color, scale)` | built-in 8x8 font; `scale >= 1`; non-ASCII UTF-8 sequences render one placeholder glyph |
| `set_clip(x, y, w, h)` / `reset_clip()` | restrict subsequent drawing to a rectangle (absolute canvas coordinates; clamped when used) |
| `hash()` | deterministic FNV-1a 64-bit hash of `(w, h, pixels)`, non-negative |
| `save_png(path)` / `save_bmp(path)` / `save_ppm(path)` | write the canvas to disk; `Result<Int, String>` with the byte count |

Small example:

```hydrogen
var c = Canvas::new(32, 24, GFX_BLACK)
c = c.fill_rect(2, 2, 10, 6, GFX_RED)
c = c.draw_rect(0, 0, 32, 24, GFX_WHITE)
c = c.draw_text(4, 10, "Hi!", GFX_YELLOW, 1)
let h = c.hash()
```

### Command lists (`GfxCmd`)

```hydrogen
enum GfxCmd {
    Clear(Int),                                   // color
    FillRect(Int, Int, Int, Int, Int),            // x, y, w, h, color
    DrawRect(Int, Int, Int, Int, Int),
    DrawLine(Int, Int, Int, Int, Int),            // x0, y0, x1, y1, color
    DrawPixel(Int, Int, Int),                     // x, y, color
    Blit(Int, Int, Int, Int, Int, Int, Int),      // image index, sx, sy, sw, sh, dx, dy
    BlitScaled(Int, Int, Int, Int, Int, Int, Int, Int, Int), // img, sx..sh, dx, dy, dw, dh
    Text(Int, Int, String, Int, Int),             // x, y, text, color, scale
    SetClip(Int, Int, Int, Int),
    ResetClip,
}
```

Builders: `gfx_clear(color)`, `gfx_fill_rect(x, y, w, h, color)`,
`gfx_draw_rect(...)`, `gfx_draw_line(x0, y0, x1, y1, color)`,
`gfx_draw_pixel(x, y, color)`, `gfx_blit(img_index, sx, sy, sw, sh, dx, dy)`,
`gfx_blit_scaled(img_index, sx, sy, sw, sh, dx, dy, dw, dh)`,
`gfx_text(x, y, text, color, scale)`, `gfx_set_clip(x, y, w, h)`,
`gfx_reset_clip()`.

Renderers:

* `gfx_render(w, h, bg, cmds, images) -> Canvas` — fresh framebuffer filled
  with `bg`, then all commands in order.
* `gfx_render_hash(w, h, bg, cmds, images) -> Int` — renders and returns the
  canvas hash.
* `gfx_rasterize_pixels(base, w, h, cmds, images, clip_x, clip_y, clip_w, clip_h) -> Array<Int>`
  — low-level core used by both `Canvas` methods and `gfx_render`.
* `canvas_run(canvas, cmds, images) -> Canvas` — apply commands to a canvas.

`images` is an `Array<Image>`; `Blit`/`BlitScaled` command payloads hold indices
into it. Keep the image list stable for the whole run (e.g. build it once at
startup and push loaded sprites); commands only store small indices.

Clipping: `SetClip`/`ResetClip` update the active clip for following commands.
`Clear` fills the whole framebuffer and ignores clipping. Text pixels and blits
are clipped pixel-by-pixel.

---

## 3. Built-in font (`font.hydro`, `font_data.hydro`)

* 8x8 cell per glyph, 5-column ink area, printable ASCII 32..126 (glyphs 0..94),
  plus glyph 95 = placeholder (a hollow box) for non-ASCII text.
* Bit 7 of each row byte is the leftmost pixel. `GFX_FONT_ROWS` holds
  `96 * 8` row bytes (generated by `stdlib/gfx/tools/gen_font.py`).
* UTF-8 text: each ASCII byte is one glyph; each non-ASCII UTF-8 sequence
  (valid leading/continuation bytes are consumed as one unit) renders one
  placeholder glyph. Invalid/truncated sequences advance one byte.
* `draw_text` / `gfx_text` scale glyphs by an integer factor (`scale < 1` is
  treated as 1); text does not wrap and is clipped to the canvas/clip region.

Helpers: `gfx_font_row(glyph, row)`, `gfx_font_pixel(glyph, col, row)`,
`gfx_font_glyph_for_byte(code)`, `gfx_font_glyph_for_codepoint(cp)`,
`gfx_text_glyph_count(s)`, `gfx_text_width(s, scale)` (`glyphs * 8 * scale`),
`gfx_text_height(scale)` (`8 * scale`), `gfx_utf8_next(s, i)`,
`gfx_utf8_codepoint(s, i)`.

---

## 4. Images and codecs

### Image (`image.hydro`)

`struct Image { w: Int, h: Int, pixels: Array<Int> }` — immutable RGBA8888
image. Helpers: `gfx_image_new(w, h, fill)`, `gfx_image_transparent(w, h)`,
`gfx_image_in_bounds(img, x, y)`, `gfx_image_pixel(img, x, y)` (0 outside),
`gfx_image_with_pixel(img, x, y, color)`, `gfx_hash_pixels(w, h, pixels)`
(FNV-1a over dimensions and pixels, masked to a non-negative 64-bit value),
`gfx_image_hash(img)`.

Limits: `GFX_MAX_IMAGE_DIM = 4096` per side, `GFX_MAX_IMAGE_PIXELS = 4194304`
(2048x2048 equivalent). `gfx_image_new` / `Canvas::new` panic on invalid
dimensions; decoders return `Result::Err` instead. PNG compressed input is
additionally capped at 64 MiB.

### PNG (`png.hydro`)

Encoder:

* `gfx_png_encode(img)` — 8-bit RGBA (color type 6), non-interlaced, filter 0
  scanlines, zlib stream made of stored (uncompressed) DEFLATE blocks. Valid
  for every PNG reader; deterministic bytes; compression ratio ~1.
* `gfx_png_encode_rgb(img)` — 8-bit RGB (color type 2), alpha dropped.
* `gfx_png_encode_string(img)` — the RGBA PNG as a binary H string (ready for
  `write_file`).

Decoder `gfx_png_decode(data) -> Result<Image, String>`:

* Signature, chunk lengths, CRC-32 of every chunk (type + data), IHDR fields,
  PLTE for palette images, multiple IDAT chunks concatenated, IEND required.
* 8-bit bit depth, color types 0 (gray), 2 (RGB), 3 (palette, 8-bit indices),
  4 (gray+alpha), 6 (RGBA), non-interlaced.
* All five scanline filters: None, Sub, Up, Average, Paeth.
* zlib/DEFLATE: stored, fixed Huffman and dynamic Huffman blocks; checks
  header checksum, decompressed size and Adler-32 trailer.
* Clear `Err` messages: `png: bad signature`, `png: truncated IDAT chunk`,
  `png: CRC mismatch in IDAT chunk`, `png: missing IEND chunk`,
  `png: unsupported bit depth 16 (only 8-bit PNG is supported)`,
  `png: interlaced PNG is not supported`, `png: image too large (...)`,
  palette index out of range, invalid filter type, zlib errors prefixed with
  `png: IDAT: ...`.
* Not supported (returns errors or ignores): 1/2/4/16-bit depths, interlaced
  (Adam7) images, color types other than 0/2/3/4/6, tRNS transparency chunks
  (ignored: palette/gray entries stay opaque), unknown critical chunks (error),
  ancillary chunks other than PLTE (ignored).

### BMP (`bmp.hydro`)

Encoder:

* `gfx_bmp_encode(img)` — 24-bit BGR, bottom-up, `BI_RGB`, alpha dropped.
* `gfx_bmp_encode32(img)` — 32-bit BGRA, bottom-up, `BITMAPV4HEADER` +
  `BI_BITFIELDS` with RGBA masks (`0x00FF0000`, `0x0000FF00`, `0x000000FF`,
  `0xFF000000`), alpha preserved.

Decoder `gfx_bmp_decode(data) -> Result<Image, String>`:

* 8-bit palette (up to 256 entries, `clrUsed` honoured), 24-bit, 32-bit;
  bottom-up and top-down (negative height); `BI_RGB` and 32-bit `BI_BITFIELDS`.
* 32-bit alpha is read only when the DIB header is V4/V5 (`>= 108` bytes);
  otherwise 32-bit pixels are treated as opaque (official `BI_RGB` semantics).
* Errors: `bmp: bad signature`, `bmp: truncated file header`, `bmp: invalid
  pixel data offset`, `bmp: truncated pixel data (need N bytes at offset ...)`,
  `bmp: unsupported bits per pixel N (8, 24 and 32 are supported)`,
  `bmp: unsupported compression N (uncompressed BMP only)` (RLE rejected),
  `bmp: truncated palette`, invalid dimensions / size limits.
* Not supported: RLE4/RLE8, 1/2/4-bit, 16-bit, bitfield masks other than the
  standard 32-bit layout.

### WAV (`wav.hydro`)

`gfx_wav_decode(data) -> Result<Wav, String>` with
`struct Wav { sample_rate: Int, channels: Int, bits: Int, samples: Array<Int> }`.

* RIFF/WAVE, `fmt ` chunk (PCM format 1, 16-bit signed little-endian), 1 or 2
  channels, sample rates 8000..192000 Hz (44.1 kHz and 48 kHz are the tested
  ones), arbitrary ancillary chunks before/between `fmt ` and `data` (odd-sized
  chunks are word-aligned), one `data` chunk.
* `samples` are interleaved signed 16-bit values (`-32768..32767`); frames =
  `samples.len() / channels`. `gfx_wav_frames(w)`, `gfx_wav_to_floats(w)`
  (`-1.0..1.0`).
* Errors: `wav: bad RIFF signature`, `wav: bad WAVE signature`,
  `wav: truncated 'data' chunk`, `wav: missing fmt chunk`, `wav: missing data
  chunk`, `wav: unsupported audio format N (PCM format 1 required)`,
  `wav: unsupported bits per sample N (16-bit PCM only)`, `wav: unsupported
  channel count N (mono or stereo only)`, `wav: data size N is not a multiple
  of the frame size M`, invalid block alignment / byte rate / sample rate,
  data > 64 MiB.
* Not supported: float/IEEE or compressed formats, 8/24/32-bit PCM, more than
  two channels, multiple data chunks.

### PPM and helpers (`assets.hydro`)

* `gfx_ppm_encode(img)` — binary P6 (`P6\n<w> <h>\n255\n` + RGB bytes); also
  `Canvas::save_ppm(path)`. There is no PPM decoder.
* `gfx_decode_image(data)` sniffs PNG (`\x89PNG\r\n\x1a\n`) and BMP (`BM`).
* `gfx_load_image(path)`, `gfx_load_png(path)`, `gfx_load_bmp(path)`,
  `gfx_load_wav(path)` return `Result<..., String>` with the file path prefix on
  I/O errors.
* `gfx_save_png/bmp/ppm(path, img)` save images; `Canvas::save_*` save canvases.
* Binary payloads are built as `Array<Int>` of byte values and converted with
  `gfx_bytes_to_string` (`bytes.hydro`), which uses a divide-and-conquer string
  concatenation (see [Performance notes](#performance-notes)).

### CRC-32 / Adler-32 / zlib (`zlib.hydro`)

`gfx_crc32(bytes)`, `gfx_crc32_update(crc, bytes)`, `gfx_crc32_parts(a, b)`,
`gfx_adler32(bytes)`, `gfx_zlib_compress_stored(data)` (stored DEFLATE blocks,
max 65535 bytes each, valid zlib stream), `gfx_zlib_inflate(zdata, expected_len)`
(stored + fixed + dynamic Huffman, exact output length enforced, Adler-32
verified). `gfx_zlib_compress_stored` output round-trips through any zlib
decoder.

---

## 5. Input (`input.hydro`)

### Logical keys

Keys are `Int` codes 0..1099:

* Printable ASCII: `27` Esc, `32` Space, `13` Enter, `9` Tab, `8` Backspace,
  `65..90` letters, `48..57` digits, punctuation as ASCII.
* Named special keys: `GFX_KEY_LEFT=1000`, `RIGHT=1001`, `UP=1002`, `DOWN=1003`,
  `SHIFT=1004`, `CTRL=1005`, `ALT=1006`, `HOME=1007`, `END=1008`, `PGUP=1009`,
  `PGDN=1010`. `GFX_KEY_ESC=27`, `GFX_KEY_ENTER=13`, `GFX_KEY_SPACE=32`,
  `GFX_KEY_TAB=9`, `GFX_KEY_BACKSPACE=8`.
* Letters are normalized to uppercase (`'a'`/`'A'` → 65) by both the script
  parser and the X11 backend; test `GFX_KEY_*` or `'A'..'Z'` / `'0'..'9'`.

### State and events

```hydrogen
enum InputEvent {
    KeyDown(Int), KeyUp(Int),
    MouseMove(Int, Int),
    MouseDown(Int), MouseUp(Int),   // button 1=left 2=middle 3=right
    Wheel(Int), Quit,
}
struct InputState {
    held: Array<Bool>, pressed: Array<Int>, released: Array<Int>, chars: Array<Int>,
    buttons: Array<Bool>, mouse_pressed: Array<Int>, mouse_released: Array<Int>,
    mouse_x: Int, mouse_y: Int, wheel: Int, quit: Bool,
}
```

Per-frame model:

1. `gfx_input_begin_frame(state)` clears one-frame edge data (`pressed`,
   `released`, `chars`, `mouse_pressed`, `mouse_released`, `wheel`); held keys,
   mouse buttons, mouse position and `quit` persist.
2. `gfx_input_apply(state, events)` applies events (key-down only creates an
   edge and a `chars` entry when the key was not already held; `KeyDown` for
   printable ASCII appends the code to `chars`; `Wheel` accumulates).
3. `gfx_input_apply_script(state, script, frame)` = begin frame + apply the
   events scheduled for `frame` (the usual headless path).

Queries: `gfx_key_down(state, key)`, `gfx_key_pressed(state, key)`,
`gfx_key_released(state, key)`, `gfx_mouse_down(state, button)`,
`gfx_mouse_pressed(state, button)`, `gfx_mouse_released(state, button)`,
`gfx_input_has_char(state)`, plus direct field reads (`state.mouse_x`,
`state.wheel`, `state.quit`, `state.chars`).

### Headless input script format

Plain text, one event per line, `#` comments, blank lines ignored. Tokens are
whitespace-separated.

```
frames 60                  # optional: nominal frame count (sets horizon)
frame 5 keydown right      # key name or numeric key code
frame 12 keyup right
frame 5 keydown R          # letters normalize to uppercase
frame 8 mousemove 10 20
frame 8 mousedown 1        # 1=left 2=middle 3=right
frame 12 mouseup 1
frame 10 wheel -1
frame 20 quit
```

* Frames are 0-based; events for frame `N` are injected at the start of frame
  `N`. Lines may appear in any order; events on the same frame keep file order.
* Key names: `up down left right enter return esc escape space tab backspace
  shift ctrl control alt home end pgup pgdn`, a single printable character, or
  an integer 0..1099.
* `InputScript { frames, frame_events, horizon }`; `horizon` is at least the
  highest referenced frame + 1 (or the `frames` directive).
* Parse errors are `Result::Err("input script line N: ...")` with the offending
  line number, e.g. `unknown action 'jump'`, `unknown key 'nope'`,
  `mouse button must be 1, 2 or 3`, `expected frame number, got 'x'`.
* Parsing: `gfx_input_script_parse(text)`, `gfx_input_script_from_file(path)`.

Key repeat: a second `keydown` for a held key does not create a new
`pressed` edge (edge detection is reliable for input scripts; real X11
auto-repeat requires the XKB detectable-auto-repeat extension, not enabled yet,
so OS key repeat generates release/press pairs in X11 mode — see limitations).

---

## 6. Headless workflow (`headless.hydro`)

No window, no display, no audio device: deterministic fixed-step simulation
driven by a frame counter and an input script.

* `gfx_parse_checkpoints(spec, total_frames)` — `"all"`, `"none"`, or a
  comma-separated list like `"0,15,30"`; returns sorted unique frames in
  `0..total-1`; clear errors for out-of-range/invalid entries.
* `gfx_in_checkpoints(checkpoints, frame)` — membership test.
* `gfx_capture_path(dir, prefix, frame)` — `dir/prefix-0007.png` (empty `dir`
  yields `prefix-0007.png`).
* `gfx_capture_frame(canvas, frame, png_dir, prefix) -> Result<FrameCapture, String>`
  — computes the hash, optionally writes a PNG snapshot (when `png_dir` is
  non-empty), and returns `FrameCapture { frame, width, height, hash, path }`.
* `gfx_capture_line(cap)` — deterministic summary line
  `frame=NN size=WxH hash=<16 hex>[ png=<path>]`.
* `gfx_hex64(v)` — 16 lowercase hex digits; `gfx_zero_pad(n, width)`.

Example games print only frames, hashes, and game events (no timings, no
absolute paths), so their output can be compared byte-for-byte across runs and
machines.

### Example games

`examples/games/snake.hydro`, `tetris.hydro`, `pong.hydro` share `game_common.hydro`
(argument parsing, script loading, checkpoint printing). Common flags:

For a compact, standalone single-file version (about 400 lines, no `game_common`
or audio), see `examples/snake.hydro`: it keeps the same pure-H gfx profile with a
20×15 grid, arrows/WASD steering, R restart and Esc quit, plus a deterministic
headless mode (`--frames/--seed/--script`) and a portable X11/Windows window
when built with `--include`/`--link` flags. Its common flags:

| Flag | Meaning |
|---|---|
| `--headless` | run without a window (default) |
| `--interactive` | open a window (X11 on Linux, User32/GDI on Windows; see §14); fails cleanly when unavailable |
| `--frames N` | headless frame count (snake 90, tetris 120, pong 200) |
| `--checkpoints SPEC` | snapshot frames (`all`, `none`, or `0,15,30`); defaults per game |
| `--out DIR` | write `<DIR>/<game>-<frame:04>.png` for checkpoints |
| `--script PATH` | headless input script (otherwise a built-in demo script) |
| `--seed N` | deterministic RNG seed (snake 7, tetris 3, pong 5) |
| `--fps N` | interactive frame rate (default 30) |
| `--audio` | enable generated SFX through ALSA (default off; never opens a device without it) |
| `--audio-device NAME` | audio device for `--audio` (default `"default"`; `"null"` = silent test sink on both ALSA and WinMM; implies `--audio`) |
| `--help` | usage text |

Game behavior (all deterministic, integer-only):

* **Snake** — 24x16 grid, 12 px cells. Steers every 3 frames, eats food (+10,
  grows, next food from the seeded LCG), dies on wall/self collision, `R`
  restarts after game over. Output events: `gameover frame=N score=S`,
  `restart frame=N score=0`, `final ...`.
* **Tetris** — 10x20 field, all 7 tetrominoes with 4 rotations, next-piece
  preview, line clears (100/300/500/800 points), gravity every 6 frames, soft
  drop (+1), spawn blocked → game over, `R` restarts. Output events:
  `gameover frame=N score=S lines=L`, `restart ...`, `final ...`.
* **Pong** — 320x200, player paddle (Up/Down or W/S), deterministic CPU paddle
  at a lower max speed, ball bounces with paddle-offset English, first to 5
  wins, `R` restarts. Output events: `goal frame=N side=left|right score=L-R`,
  `gameover frame=N winner=... score=L-R`, `restart ...`, `final ...`.

With `--audio` the examples also play generated SFX (pure-H tones/noise/note
sequences; no audio files): snake eat/game over/restart; tetris line
clear/move/rotate/soft drop/game over/restart; pong paddle bounce/goal/win/
lose/restart.  Audio is strictly additive: without `--audio` no device is
opened and every stdout line and pixel hash is unchanged.  With `--audio` a
headless run prints one trailing `audio frames=N hash=<16 hex>` line; see
[Audio](#8-audio-audiohy-alsahy-alsa_minh) for details and the ALSA flags.

Interactive controls: Snake/Tetris Arrows or WASD, Pong Up/Down or W/S; `R`
restart after game over; `Esc` quits. On X11, closing the window via the window
manager sends `WM_DELETE_WINDOW`; on Windows the Win32 `WM_CLOSE` reaches the
native WndProc thunk and becomes `InputEvent::Quit` (both paths set
`InputState.quit`).

---

## 7. X11 backend (`x11.hydro`, `x11_min.h`)

The X11 backend is optional and lives in its own module. It uses Hydrogen's
`extern "C"` FFI directly against `libX11.so.6` (no X11 development headers are
needed; `stdlib/gfx/x11_min.h` contains minimal prototypes that the FFI
scanner reads).

The example games no longer import `x11.hydro` directly: they import the portable
`backend.hydro` (see §14), which dispatches to `x11.hydro` on Linux targets and to
`win32.hydro` on x86_64-windows.  The Xlib `extern "C"` declarations live in
`x11_ffi.linux.hydro` (platform-gated by its `.linux.hydro` suffix; see §14.2).
Everything below still applies on Linux: `x11.hydro` needs the same
`--include stdlib/gfx/x11_min.h --link X11` flags.

Build/run (the presence of `extern` declarations makes the program a dynamic
ELF linked against `libX11.so.6`, `libasound.so.2`, `libc.so.6` and
`libm.so.6` — the example games also import `alsa.hydro` via `game_common.hydro`):

```sh
# headless (still passes FFI flags because the example imports x11.hydro/alsa.hydro)
./build/hydrogen run examples/games/snake.hydro \
    --include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h \
    --link X11 --link asound -- --headless --frames 90

# interactive window (needs DISPLAY / XWayland)
./build/hydrogen run examples/games/snake.hydro \
    --include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h \
    --link X11 --link asound -- --interactive

# compile-only check (no display needed)
./build/hydrogen build examples/games/tetris.hydro -o /tmp/tetris \
    --include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h \
    --link X11 --link asound
```

`--link X11` resolves `libX11.so.6` from the standard library directories (on
this machine `/usr/lib/aarch64-linux-gnu/libX11.so.6`); an explicit path
(`--link /path/to/libX11.so.6`) also works. `--include` paths are resolved
relative to the current working directory, so run from the repository root or
pass an absolute path.

API:

| Function | Description |
|---|---|
| `x11_open(title, w, h) -> Result<X11Window, String>` | connect to `$DISPLAY`, create and map a simple window, select input, register `WM_DELETE_WINDOW`; returns `Err("x11: cannot open display ...")` when no display is reachable |
| `x11_close(win)` | destroy window/GC, close display, free buffers |
| `x11_set_title(win, title)` | `XStoreName` + flush |
| `x11_poll_events(win) -> Array<InputEvent>` | non-blocking drain of pending events (up to 256/frame), translated to `InputEvent`s (`QUIT` on `WM_DELETE_WINDOW` ClientMessage or `DestroyNotify`) |
| `x11_present(win, bg, cmds, images)` | fill the window with `bg`, replay `GfxCmd`s with Xlib primitives, flush |
| `x11_key_from_keysym(ks) -> Int` | map an X11 KeySym to a logical key (`-1` = ignore) |
| `x11_decode_event_basic(ev, scratch, wm_delete, etype)` | pure decoder for pointer/button/wheel/ClientMessage/Destroy events (used by tests with synthetic buffers) |

`X11Window` is a small handle struct (display, window, GC, geometry, atom,
malloc'd event/scratch buffers). Copies of it refer to the same X resources;
call `x11_close` once.

Presentation and input details:

* Event decoding reads the 64-bit Linux Xlib `XEvent` layout from a malloc'd
  buffer via `x11_read_*_scratch`: event type at offset 0, x/y at 64/68, button
  at 84, ClientMessage `message_type` at 40 and `data.l[0]` at 56. Keyboard
  events use `XLookupString` (keysym buffer) and `x11_key_from_keysym`.
  `XLookupString` handles Shift/AltGr for ASCII keysyms.
* `x11_present` replays the command list: `Clear`/`FillRect`/`DrawRect` →
  `XFillRectangle`, `DrawLine` → `XDrawLine` (Bresenham fallback with
  `XDrawPoint` when clipped), `DrawPixel` → 1x1 rectangle, `Text` → built-in
  8x8/8x8-scaled glyph pixels as rectangles (same glyph bitmaps as headless),
  `Blit`/`BlitScaled` → per-pixel rectangles (source alpha 0 skipped, other
  alpha ignored), `SetClip`/`ResetClip` → software clipping for
  rectangle/line/text primitives (blits are clipped only to the window; full
  clip support for blits needs XSetClipRectangles).
* Colors are sent as `0xRRGGBB`; this assumes a standard 24-bit TrueColor
  visual (the default on modern X servers). Alpha blending is not available in
  X11 mode: `FillRect`/`Text`/`Clear` ignore the alpha channel (alpha 0 still
  skips the primitive); use opaque colors in interactive scenes.

### Known X11 limitations / workarounds (important)

1. **FFI argument limit blocks `XCreateImage`/`XPutImage`.** Hydrogen's C FFI
   currently supports at most 8 integer/pointer arguments per call. `XCreateImage`
   and `XPutImage` take 10 arguments, `XCopyArea` 10, `XCreateWindow` 11, so
   they cannot be called from H today. `x11_min.h` lists them as reference-only
   prototypes. Images in X11 mode therefore use the rectangle fallback above
   (fine for small sprites and the example games, which draw only shapes and
   text). A compiler FFI extension to pass arguments 9+ on the stack would
   enable a fast XImage path.
2. **`XCreateSimpleWindow` takes 9 arguments.** It is declared and called with
   the first 8 (`display, parent, x, y, width, height, border_width, border`);
   the 9th (initial background pixel) is read from the stack by the C ABI and
   is unspecified. It only affects the window background before the first
   `x11_present`/`XClearWindow`, which repaints the whole window, so it is
   harmless in practice. This is a workaround; the clean fix is the same FFI
   extension.
3. **Raw pointer access.** Event decoding and `XSetWMProtocols` need to read
   and write C memory. `x11.hydro` does this with `malloc`/`memcpy`/`memmove` via
   FFI: `memmove(dst, src, n)` is declared as returning `String`, so the FFI
   copies the destination bytes into an H string (bytes up to the first NUL);
   `memcpy(dst, string, n)` writes the bytes of an H string (including embedded
   NULs) into C memory. This assumes little-endian 64-bit Linux (true for all
   current Hydrogen targets) and the Xlib struct layout. The helpers are
   `unsafe` in spirit and exported only for the backend and its self-test.
4. No window resize handling (`ConfigureNotify` is ignored; fixed logical
   size), no XKB detectable auto-repeat, no XIM/IME text input (ASCII keysyms
   only), no mouse grab, no vsync (frame pacing uses `sleep_ms`).
5. Wayland is not supported; under a Wayland desktop the examples work through
   XWayland when `DISPLAY` is set.

### Manual interactive desktop checklist

Automated CI cannot open a real window, so perform this on a Linux desktop
session (X11 or XWayland) and record the result (the Windows equivalent is in
§14.5):

1. `make -j4`, then
   `./build/hydrogen run examples/games/snake.hydro --include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h --link X11 --link asound -- --interactive`
   * a 288x208 window titled "Hydrogen Snake" opens and is immediately painted
     (dark background, HUD text, border, snake, food);
   * Arrow keys / WASD steer; the snake cannot reverse into itself;
   * eating food increases `SCORE` and the snake grows;
   * hitting a wall or itself shows the GAME OVER overlay;
   * `R` restarts (`SCORE 0`), `Esc` quits with exit code 0;
   * closing the window with the window manager's close button exits cleanly
     (WM_DELETE_WINDOW).
2. Repeat for `tetris.hydro --interactive` (Window "Hydrogen Tetris"): Left/Right
   move, Up rotates, Down soft drops, a full row clears and increases SCORE/
   LINES, topping out shows GAME OVER, `R` restarts.
3. Repeat for `pong.hydro --interactive` (Window "Hydrogen Pong"): Up/Down moves
   the cyan left paddle, the red CPU paddle follows the ball, goals update the
   score, reaching 5 shows the winner overlay, `R` restarts, Esc quits.
   Add `--audio` to each command, or see the separate
   [manual desktop audio checklist](#manual-desktop-audio-checklist) for
   sound output.
4. Check that the window repaints correctly after being covered/uncovered
   (the examples redraw every frame; no Expose handling is needed).
5. Run each example `--headless --frames 90 --out /tmp/gfx-frames`, open a
   PNG in an image viewer, and compare it visually with the window content
   (same layout/colors/font; X11 alpha is ignored).
6. Confirm `--interactive` without a display (e.g. `DISPLAY= ...`) prints
   `snake: x11: cannot open display (is DISPLAY set and an X server running?)`
   and exits with code 1 (no panic).
7. Optional: run `x11_selftest.hydro` with a real display; the final line becomes
   `open: ok presented events=0`.

---

## 8. Audio (`audio.hydro`, `alsa.hydro`, `alsa_min.h`, `winmm.hydro`)

Audio has two layers: a pure-H deterministic mixer (part of `gfx.hydro`, no FFI
flags) and the platform output backends: ALSA on Linux (`alsa.hydro`, FFI
declarations in `alsa_ffi.linux.hydro`) and WinMM `waveOut` on Windows (`winmm.hydro`,
FFI declarations in `win32_ffi.windows.hydro`).  The portable wrapper
`gfx_audio_open/write/drain/close` in `backend.hydro` (see §14) picks ALSA or
WinMM at run time; the pure-H mixer and the `audio frames=... hash=...`
summary are identical on both platforms.

### Mixer (`audio.hydro`)

Everything in `audio.hydro` is integer-only H (Q15 fixed point, no Float, no
device I/O), so mixed output is byte-identical across runs and machines.

* **`AudioClip`** — immutable PCM16 clip: `rate` (Hz), `channels` (1 mono or 2
  stereo), `frames`, `samples: Array<Int>` (signed 16-bit; interleaved L,R for
  stereo).
  * `gfx_audio_clip_from_wav(wav)` / `gfx_audio_load_wav(path) -> Result<AudioClip, String>`
    convert a decoded WAV (`wav.hydro`, PCM16 mono/stereo) into a clip.
  * Generated clips (44.1 kHz mono; `_at` variants take an explicit sample rate
    and validate 8000..192000 Hz, frequency 0..rate/2, volume 0..100):
    * `gfx_audio_tone(freq, ms, volume, fade_ms)` / `gfx_audio_tone_at(rate, ...)`
      — sine wave with linear fade in/out;
    * `gfx_audio_beep(freq, ms)` — 44.1 kHz, 50% volume, 4 ms fades;
    * `gfx_audio_noise(ms, seed, volume, fade_ms)` / `gfx_audio_noise_at(...)`
      — deterministic LCG noise;
    * `gfx_audio_notes([freq, ...], note_ms, volume, fade_ms)` / `..._at(...)`
      — note sequence (0 = rest) for jingles.
  * `gfx_audio_clip_hash(clip)` — deterministic 63-bit FNV-1a hash of rate,
    channels, frames and samples.

* **`AudioVoice`** — one playing instance:

  | Field | Meaning |
  |---|---|
  | `clip` | index into the clip array passed to `render` |
  | `pos` | source frame position in Q16.16 (65536 = one frame) |
  | `rate` | playback rate in percent, clamped 25..400 (100 = original; 200 = octave up / half length; 50 = octave down / double length). Also resamples clips whose `rate` differs from the mixer rate. Nearest-neighbour, no interpolation/anti-aliasing. |
  | `volume` | 0..100 (linear) |
  | `pan` | -100 (left only) .. 0 (both channels at full gain) .. +100 (right only), linear balance |
  | `looping` | loop the clip when it reaches the end (stays active until removed) |
  | `fade_in` | output frames of linear fade-in from 0 at the start of the voice |
  | `fade_out` | output frames of linear fade-out at the end of a non-looping voice (the final frame is 0); ignored for looping voices |
  | `played` | output frames rendered so far (drives fades; reset by `gfx_audio_voice_seek`) |
  | `done` | set when the voice finished; finished voices are dropped by `render` |

  Constructors/helpers: `gfx_audio_voice_new(clip, volume, pan, looping)`,
  `gfx_audio_voice_tuned(clip, volume, pan, looping, rate, fade_in, fade_out)`,
  `gfx_audio_voice_seek(v, frame)` and `mixer.voice(clip, volume, pan, looping)`.
  Voices are plain values: tweak fields on a `var v = ...`.

* **`AudioMixer`** — output sample rate + active voices. The clips live in a
  separate array owned by the caller and are passed read-only to `render`
  (this matters for the bump allocator: a read-only argument is borrowed, so
  the PCM arrays are not cloned on every render call).

  | Function | Description |
  |---|---|
  | `AudioMixer::new()` | 44100 Hz, no voices |
  | `AudioMixer::with_rate(rate)` | explicit output rate 8000..192000 Hz (panics otherwise), no voices |
  | `mixer.voice(clip, volume, pan, looping)` | new `AudioVoice` at rate 100 with no fades |
  | `mixer.register(v)` | returns a mixer with `v` added (only the small voice list is copied) |
  | `mixer.clear_voices()` | returns a mixer with no voices |
  | `mixer.render(clips, frames)` | mixes `frames` stereo output frames and returns `AudioRender { samples, mixer }`: `samples` holds `2 * frames` interleaved `L, R` signed 16-bit Ints (`-32768..32767`), `mixer` is the updated mixer (voices advanced, finished voices removed). Extra voices sum and saturate (no wrap). Deterministic Q15 integer arithmetic: voice gain = volume * 32768 / 100, pan gains, linear fades, `acc >> 15`, then clamp. |

  Typical loop (see `examples/games/game_common.hydro`):

  ```hydrogen
  var clips: Array<AudioClip> = []
  clips.push(gfx_audio_tone(880, 70, 55, 4))       // or gfx_audio_load_wav(path)
  var mixer = AudioMixer::new()
  mixer = mixer.register(gfx_audio_voice_new(0, 80, 0, false))
  let out = mixer.render(clips, 1470)             // 1470 frames = 33.3 ms at 44.1 kHz
  mixer = out.mixer
  // out.samples -> gfx_audio_alsa_write(handle, out.samples)   (ALSA path)
  // or AudioSoftSink.write / gfx_audio_pcm16_bytes for tests and files
  ```

  `AudioSoftSink` records rendered audio for tests/headless runs:
  `AudioSoftSink::new(mixer)`, `sink.write(clips, frames)` (returns the updated
  sink, appending samples), `sink.pcm16()` (recorded samples as PCM16LE bytes),
  `sink.hash_value()` (63-bit FNV-1a of all recorded samples), fields `frames`,
  `writes`, `samples`, `hash`.  Hash helpers: `gfx_audio_hash_init()`,
  `gfx_audio_hash_update(h, samples)`, `gfx_audio_hash_samples(samples)`;
  `gfx_audio_pcm16_bytes(samples)` converts interleaved samples to a
  little-endian PCM16 byte string (2 bytes/sample, 4 bytes per stereo frame;
  handy for tests/files, but not used by the ALSA write path, which fills a C
  buffer directly — see below).

  `AudioMixer::render` never mutates `clips`; keep the clip array in a local
  and pass it to `render` each time.  Avoid copying `AudioClip` *values* in the
  audio loop (`let c = clips[i]` deep-clones `samples` — value semantics, see
  [Performance notes](#11-performance-notes)).

### ALSA backend (`alsa.hydro`, `alsa_min.h`)

`alsa.hydro` is an optional `extern "C"` FFI module against `libasound.so.2`
(no ALSA development headers are needed; `alsa_min.h` contains minimal
prototypes read by the FFI scanner, and `cptr.hydro` holds the shared
`malloc/free/memset/memcpy/memmove` declarations used by both `x11.hydro` and
`alsa.hydro`).  The API used is deliberately small and fits the 8-argument C FFI
limit: `snd_pcm_open`, `snd_pcm_set_params` (7 arguments: S16_LE = 2,
RW_INTERLEAVED = 3, 2 channels, rate, soft_resample = 1, latency in µs),
`snd_pcm_writei`, `snd_pcm_recover`, `snd_pcm_drain`, `snd_pcm_close` and
`snd_strerror`.  Output is fixed to stereo signed 16-bit little-endian
interleaved at the mixer rate, with ALSA soft resampling enabled.

Build/run any program importing `alsa.hydro` with:

```sh
./build/hydrogen run <prog.hydro> --include stdlib/gfx/alsa_min.h --link asound -- <args>
./build/hydrogen build examples/games/snake.hydro -o /tmp/snake \
    --include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h --link X11 --link asound
```

`--link asound` resolves `libasound.so.2` from the standard library
directories (on this machine `/lib/aarch64-linux-gnu/libasound.so.2`); an
explicit path (`--link /lib/aarch64-linux-gnu/libasound.so.2`) also works.
`--include` paths are resolved relative to the current working directory, so
run from the repository root or pass absolute paths.  The example games import
`alsa.hydro` through `game_common.hydro`; tests that only mix audio
(`tests/run/game_audio.hydro`, `tests/games/audio_selftest.hydro`) need no flags.

| Function | Description |
|---|---|
| `gfx_audio_alsa_open(device, rate, latency_ms) -> Result<AlsaOut, String>` | open a PCM playback device (stereo S16_LE, interleaved, soft resample, latency clamped 10..5000 ms). `device` is an ALSA PCM name (`"default"`, `"null"`, `"hw:0,0"`, ...). Returns a clear `Err("alsa: cannot open PCM device '...': <snd_strerror> (code N; is an audio device available?)")` when no device is usable — it never panics. |
| `gfx_audio_alsa_open_default()` | `"default"`, 44100 Hz, 80 ms latency |
| `gfx_audio_alsa_write(handle, samples) -> Result<Int, String>` | convert interleaved stereo PCM16 samples to S16_LE bytes in a temporary `malloc`'d C buffer (filled byte-by-byte with `memset` Int-only FFI calls, so no H heap allocation per sample) and write every frame; partial writes continue from the current offset, underruns/errors go through `snd_pcm_recover` and retry (bounded); returns frames written.  `snd_pcm_writei` is declared with `void *buffer` and receives the C buffer address as an Int handle. |
| `gfx_audio_alsa_write_bytes(handle, bytes, frames) -> Result<Int, String>` | copy raw S16_LE interleaved stereo bytes (`frames` frames = 4 * frames bytes) into a temporary C buffer with one `memcpy` (preserving embedded NULs) and write them |
| `gfx_audio_alsa_drain(handle) -> Result<Unit, String>` | wait until queued frames have played (safe on a closed handle) |
| `gfx_audio_alsa_close(handle)` | close the PCM handle; `AlsaOut` copies share the handle, so close once |
| `gfx_audio_alsa_strerror(rc) -> String` | `snd_strerror` text for an ALSA return code |

`AlsaOut` is a small handle struct `{ pcm: Int, rate: Int }`.  Without a usable
device `open` returns `Err`; headless/example runs without `--audio` never call
ALSA at all and remain silent.  In this development environment `/dev/snd`
lists `vc4-hdmi` cards, but opening `"default"` fails with ALSA error -524, so
real speaker output is not exercised by automated tests; the ALSA `"null"`
plugin (device name `"null"`) accepts the full open → set_params → writei →
drain → close path and is used for tests.

### Game integration (`--audio`, `--audio-device`)

Audio is opt-in: without `--audio` (or `--audio-device`) the example games
never open a device, never touch the mixer and their stdout, checkpoint pixel
hashes and PNGs are byte-identical to the pre-audio goldens.  With `--audio`
(or `--audio-device NAME`, which implies `--audio`) each game:

* opens `--audio-device` (default `"default"`) at 44100 Hz with 80 ms latency
  before running the game; a failure prints `snake: alsa: cannot open PCM
  device ...` (game name prefix) on stdout and exits 1 — no panic;
* queues generated SFX voices (`game_common.hydro`: `game_sfx_bank()`,
  `GAME_SFX_*` indices) on game events;
* pumps `44100 / fps` stereo output frames per game frame in headless runs
  (interactive runs pump the number of frames covering the elapsed wall-clock
  time) through `mixer.render(clips, ...)` → `gfx_audio_alsa_write`, updating a
  running FNV-1a hash of the mixed samples;
* drains and closes the device on exit; a headless run prints one deterministic
  trailing line `audio frames=<N> hash=<16 hex>` (frames actually written,
  63-bit hash of all rendered samples).  Interactive runs print nothing extra
  on success.

SFX hooks (all generated in `game_common.hydro`; no audio files):

| Game | Events (clip) |
|---|---|
| Snake | eat (`GAME_SFX_EAT` 880 Hz blip), game over (`GAME_SFX_LOSE` descending notes), restart (`GAME_SFX_MOVE` 440 Hz blip) |
| Tetris | line clear (`GAME_SFX_CLEAR` noise burst), move/rotate/soft drop (`GAME_SFX_MOVE`), game over (`GAME_SFX_OVER` low tone), restart (`GAME_SFX_MOVE`) |
| Pong | paddle bounce (`GAME_SFX_PADDLE` 620 Hz blip, panned left/right), goal (`GAME_SFX_PADDLE` panned toward the conceding side), win/lose (`GAME_SFX_WIN` / `GAME_SFX_LOSE` note sequences), restart (`GAME_SFX_MOVE`) |

`GameAudio` (`game_common.hydro`) holds the portable `GfxAudioOut` handle (ALSA on
Linux, WinMM on Windows), mixer, frame count, hash and error state;
`game_audio_setup(args)`, `game_audio_play(a, clip, pan)`,
`game_audio_pump(a, clips, frames)`, `game_audio_finish(a)` and
`game_audio_summary(a)` wrap the lifecycle; `game_audio_pump` calls
`gfx_audio_write` instead of the ALSA-specific function.  `clips` (the `game_sfx_bank()`
array) is kept outside `GameAudio` and passed read-only to `pump` so the PCM
samples are not copied per frame.

### Manual desktop audio checklist

Automated tests use the ALSA `null` device and cannot verify real speaker
output.  On a Linux desktop with working ALSA output (and X11/XWayland for the
interactive checks):

1. `make -j4`, then
   `./build/hydrogen run examples/games/snake.hydro --include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h --link X11 --link asound -- --interactive --audio`
   * a short 880 Hz blip plays when the snake eats food;
   * a descending chime plays on game over; a 440 Hz blip on `R` restart;
   * `Esc` quits cleanly (device drained and closed, no ALSA error output).
2. Run `tetris.hydro ... --interactive --audio`: 440 Hz blips on move/rotate/
   soft drop, a noise burst on line clear, a low tone on game over.
3. Run `pong.hydro ... --interactive --audio`: a 620 Hz blip on paddle bounces
   (panned left/right), a panned blip on goals, the ascending chime when the
   player reaches 5 and the descending one when the CPU wins.
4. `./build/hydrogen run examples/games/snake.hydro <flags> -- --headless --frames 90 --audio`
   prints `audio frames=132300 hash=...` and plays the demo script's sounds.
5. Verify the same command **without** `--audio` opens no device (works on a
   machine with no sound card; stdout is unchanged from the golden).
6. `--audio --audio-device hydrogen_no_such_device` prints
   `snake: alsa: cannot open PCM device 'hydrogen_no_such_device': ...` and
   exits 1 (no panic).  ALSA/libasound may itself print diagnostic lines to
   stderr for unknown PCM names — that is normal ALSA behaviour.
7. `--audio-device null` runs the whole game with the ALSA null plugin (no
   hardware, no audible sound) and the same deterministic audio summary.

### Audio limitations

* **No sound device in this environment** — automated coverage is headless:
  the full ALSA call path is exercised with the `"null"` plugin and clean error
  paths are verified; real playback was only desk-checked and needs the manual
  desktop checklist above.
* **Windows WinMM backend** (`winmm.hydro`) is implemented in W5: `waveOutOpen`/
  `PrepareHeader`/`Write`/`UnprepareHeader`/`Reset`/`Close` with an 8-slot
  asynchronous ring, the `"null"` silent sink (no device; used for headless
  golden tests over SSH) and a numeric device id.  Real speaker output still
  needs the manual desktop checklist in §14 (SSH Session 0 cannot verify
  audible output).  Headless/pure mixing (`audio.hydro`) is portable.
* **ARM64 C FFI limits**: at most 8 integer/pointer arguments per C call;
  `snd_pcm_open`'s pointer-to-pointer out parameter is handled by passing a
  malloc'd 8-byte slot and reading the handle byte-by-byte via `memmove`
  (`cptr.hydro`), assuming little-endian 64-bit Linux.  No callbacks, structs by
  value, or variadic ALSA calls are used.
* **No hardware mixing / device management**: one blocking PCM device per
  process, stereo S16_LE only, no device enumeration, no per-stream volume
  (only mixer gains), no latency tuning beyond `snd_pcm_set_params`, no
  non-blocking/poll mode, no xrun statistics.
* **Resampling is nearest-neighbour only** (rate conversion and pitch/rate
  changes; no interpolation filter, so large upsamples alias).  Fades are
  linear; looping voices ignore `fade_out`.
* **Bump allocator (no reclaim)**: `render` allocates a fresh sample array,
  which is copied once into the returned `AudioRender`; ALSA writes use a
  temporary C buffer (`malloc`/`free`, not the H heap) filled with `memset`, so
  they do not grow the H heap; `AudioSoftSink.write` appends into a flat array
  (O(n) per write — use few large writes), and `gfx_audio_pcm16_bytes` builds a
  2-bytes-per-sample array of one-byte strings joined by `gfx_join_strings`
  (O(n log n) bytes; test/helper use only).  Keep the clip array read-only in
  the loop; copying an `AudioClip` deep-clones its samples, and copying an
  `AudioVoice` value in a per-frame loop also allocates (the mixer updates
  voice fields in place with direct field assignments instead).  Per-frame
  allocations are small and linear in `frames * active_voices`, never
  quadratic in clip length; a 30 fps game with `--audio` grows the H heap by
  roughly 50 KB per rendered frame (about 1.5 MB/s).
* **Headless `--audio`** mixes all frames as fast as the device accepts them
  (no real-time pacing: a headless run pumps `frames * 44100 / fps` frames
  deterministically).  Interactive mode pumps enough frames to cover the
  elapsed wall-clock time (`monotonic_ms`, 1..500 ms per iteration) and sleeps
  `1000 / fps` ms, so audio follows the device clock; output latency is roughly
  the ALSA buffer (80 ms) plus one frame.  Low-latency streaming is a 1.x item.

### Audio tests

* `tests/run/game_audio.hydro` (+ `.out`): auto-run by `tests/run_tests.py` and
  checked by the x64 corpus audit (pure H: generated clips, in-memory WAV →
  mixer, determinism, volume/pan/clip, loop/fade/rate, soft sink, hashes).
* `tests/games/audio_selftest.hydro` (+ `golden/audio_selftest.out`): pure mixer
  self-test using the committed WAV assets via `gfx_audio_load_wav`.
* `tests/games/alsa_selftest.hydro`: built with
  `--include stdlib/gfx/alsa_min.h --link asound` and run with `null`
  (open/set_params/writei/drain/close, bad device, bad rate, closed-handle
  errors); `run_game_tests.py` skips the ALSA checks when `libasound.so.2` is
  absent or `HGFX_SKIP_ALSA=1`.
* `tests/games/run_game_tests.py`: 38 checks in total, including 10 audio
  checks (selftest golden + properties, ALSA compile/roundtrip, headless
  `--audio --audio-device null` determinism for all examples, audio CLI/device
  error paths).

---

## 9. Build, import and test layout

```
stdlib/gfx/
  gfx.hydro          umbrella import (pure modules)
  color.hydro        RGBA8888 helpers and constants
  bytes.hydro        byte <-> string helpers, binary string construction
  bytes_data.hydro   generated one-byte string table (tools/gen_bytes.py)
  font.hydro         8x8 font API        font_data.hydro  generated font table (tools/gen_font.py)
  image.hydro        Image type, pixel helpers, hashing
  zlib.hydro         CRC-32, Adler-32, stored deflate, full inflate
  png.hydro          PNG encoder/decoder
  bmp.hydro          BMP encoder/decoder
  wav.hydro          WAV PCM16 decoder
  canvas.hydro       Canvas, GfxCmd, rasterizer, PPM encoder
  input.hydro        keys, events, InputState, script parser
  headless.hydro     checkpoints, capture helpers, hex formatting
  assets.hydro       file load/save helpers, format sniffing
  audio.hydro        pure-H audio: clips, voices, mixer, soft sink, hashes
  cptr.hydro         shared libc heap/pointer externs for the FFI backends
  x11.hydro          optional X11 window backend (Linux; FFI)
  x11_ffi.linux.hydro   Xlib extern "C" declarations (platform-gated .linux.hydro)
  x11_min.h       minimal X11 prototypes for the FFI scanner
  alsa.hydro         optional ALSA PCM output backend (Linux; FFI)
  alsa_ffi.linux.hydro  ALSA extern "C" declarations (platform-gated .linux.hydro)
  alsa_min.h      minimal ALSA prototypes for the FFI scanner
  win32.hydro        Windows window/present/input backend (User32 + GDI32)
  winmm.hydro        Windows waveOut audio backend (WinMM)
  win32_ffi.windows.hydro  Win32 extern "C" declarations (platform-gated .windows.hydro)
  win32_min.h     minimal Win32 prototypes for the FFI scanner
  backend.hydro      portable window/audio API (selects X11/ALSA or Win32/WinMM)
  tools/          gen_font.py, gen_bytes.py (regenerate data tables)

examples/games/
  game_common.hydro  shared CLI/script/checkpoint helpers + GameAudio/SFX bank
  snake.hydro  tetris.hydro  pong.hydro   (optional --audio / --audio-device hooks)

tests/run/game_*.hydro (+ .out)     auto-run by tests/run_tests.py (pure, no FFI flags)
tests/games/
  run_game_tests.py              heavier runner (assets, codecs, examples, PNG/X11/audio)
  make_assets.py                 deterministic asset + corrupt-fixture generator
  assets/                        committed fixtures (PNG/BMP/WAV/corrupt)
  scripts/                       committed input scripts for the example goldens
  golden/                        expected outputs for asset/example/audio self-tests
  game_assets.hydro  x11_selftest.hydro  audio_selftest.hydro  alsa_selftest.hydro
```

Import notes:

* Imports are resolved relative to the importing file and share a flat
  namespace. Library symbols are prefixed (`gfx_*`, `gfx_audio_*`, `x11_*`,
  `alsa_*`, `win32_*`, `winmm_*`, `GFX_*`, `X11_*`, `ALSA_*`, `WIN32_*`,
  `WINMM_*`, `AUDIO_*`, `GAME_*`, `Canvas`, `Image`, `GfxCmd`, `InputState`,
  `InputEvent`, `InputScript`, `Wav`, `FrameCapture`, `AudioClip`,
  `AudioVoice`, `AudioMixer`, `AudioRender`, `AudioSoftSink`, `AlsaOut`,
  `GfxWindow`, `GfxAudioOut`, `Win32Window`, `WinAudioOut`, `GameAudio`);
  avoid reusing those names in games.
* `tests/run/game_*.hydro` import `../../stdlib/gfx/gfx.hydro` (which includes
  `audio.hydro`), so they need no FFI flags.
* `examples/games/*.hydro` import `../../stdlib/gfx/gfx.hydro`, the portable
  `backend.hydro` and `game_common.hydro` (which also imports `backend.hydro`).
  `backend.hydro` imports `x11.hydro`, `alsa.hydro`, `win32.hydro` and `winmm.hydro`; the
  `.linux.hydro` / `.windows.hydro` FFI modules are platform-gated by the compiler
  (§14.2), so the same sources build for both targets:
  * Linux / ARM64 native: `--include stdlib/gfx/x11_min.h --include
    stdlib/gfx/alsa_min.h --link X11 --link asound` (unchanged);
  * x86_64-windows: `--include stdlib/gfx/win32_min.h --link kernel32 --link
    user32 --link gdi32 --link winmm` (built on a Linux/ARM64 host).
* Regenerate data tables with `python3 stdlib/gfx/tools/gen_font.py` and
  `python3 stdlib/gfx/tools/gen_bytes.py` (`--check` verifies them);
  regenerate fixtures with `python3 tests/games/make_assets.py --check`.

### Tests and verification

```sh
make -j4
python3 tests/run_tests.py                 # includes tests/run/game_*.hydro goldens
python3 tests/games/run_game_tests.py      # assets, codecs, examples, PNG/X11/audio cross-checks
./build/hydrogen fmt --check --quiet
```

`tests/games/run_game_tests.py` (about 10 s) checks: committed assets match the
generator; `game_assets.hydro` golden (PNG color types/filters/compression styles,
BMP 8/24/32 + top-down, WAV mono/stereo + corrupt inputs, all error messages);
the three games' default and scripted headless runs against goldens; every
saved checkpoint PNG is decoded by an independent pure-Python PNG decoder and
its recomputed FNV hash must equal the hash printed by H; determinism;
argument error handling; X11 compile-only builds of all examples, the compiled
binary running headless, `x11_selftest.hydro` (pointer helpers and synthetic
XEvent decoding), and the clean `--interactive` failure without `DISPLAY`;
audio: `audio_selftest.hydro` golden + mixer property checks (determinism,
volume/pan/clip, loop/fade/rate, WAV clip → mixer, soft sink),
`alsa_selftest.hydro` compile + `null`-device roundtrip and error paths,
headless `--audio --audio-device null` determinism for all three examples
(frame lines unchanged), and audio CLI/device error paths.  38 checks total
(10 audio); audio/ALSA checks are skipped with `HGFX_SKIP_ALSA=1` or when
`libasound.so.2` is missing (the examples themselves still link `asound`).

With `--windows-host win [--windows-remote-dir F:/H/hydrogen-remote]` the runner
additionally cross-builds the three games for x86_64-windows and executes the
headless default + scripted golden cases on the real Windows host over SSH
(`tests/tools/remote_run.py` transport), plus the `--audio --audio-device null`
silent-sink summaries and a PE DLL-name check: **13 more checks** (3 PE builds,
1 PE check, 6 headless goldens, 3 audio-null goldens), **51 passed** in total
with the local 38.  `tests/games/golden/{snake,tetris,pong}_audio_null.out`
are the cross-platform `--checkpoints none --audio --audio-device null`
summaries (generated on Linux, matched byte-for-byte on Windows).

To exercise a game with a custom script:

```sh
cat > /tmp/demo.input <<'EOF'
frame 4 keydown right
frame 8 keyup right
frame 20 keydown R
EOF
./build/hydrogen run examples/games/snake.hydro \
    --include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h \
    --link X11 --link asound -- \
    --headless --frames 120 --seed 27 --script /tmp/demo.input --out /tmp/frames
```

---

## 10. Game loop example

A minimal deterministic + interactive game loop (the pattern used by the
examples):

```hydrogen
import "../../stdlib/gfx/gfx.hydro"
import "../../stdlib/gfx/x11.hydro"

struct Dot { x: Int, y: Int, score: Int }

fn dot_step(d: Dot, input: InputState) -> Dot {
    var n = d
    if gfx_key_down(input, GFX_KEY_LEFT) { n.x -= 2 }
    if gfx_key_down(input, GFX_KEY_RIGHT) { n.x += 2 }
    if gfx_key_pressed(input, GFX_KEY_SPACE) { n.score += 1 }
    n
}

fn dot_scene(d: Dot) -> Array<GfxCmd> {
    var cmds: Array<GfxCmd> = []
    cmds.push(gfx_draw_rect(0, 0, 160, 120, 0xFF606870))
    cmds.push(gfx_fill_rect(d.x, d.y, 8, 8, 0xFFFFE040))
    cmds.push(gfx_text(2, 2, "SCORE " + str(d.score), 0xFFFFFFFF, 1))
    cmds
}

fn main() -> Int {
    let script_text = "frame 3 keydown right\nframe 9 keydown 32\nframe 12 keyup 32\n"
    let script = gfx_input_script_parse(script_text).unwrap()
    let checkpoints = gfx_parse_checkpoints("0,6,12", 20).unwrap()
    let noimg: Array<Image> = []
    var d = Dot { x: 8, y: 50, score: 0 }
    var input = gfx_input_state_new()
    var f = 0
    while f < 20 {
        input = gfx_input_apply_script(input, script, f)
        d = dot_step(d, input)
        if gfx_in_checkpoints(checkpoints, f) {
            let c = gfx_render(160, 120, 0xFF101418, dot_scene(d), noimg)
            println("{}", gfx_capture_line(gfx_capture_frame(c, f, "", "dot").unwrap()))
        }
        f += 1
    }
    // Interactive alternative (only when compiled with --include x11_min.h --link X11):
    //   let win = x11_open("Dot", 160, 120).unwrap()
    //   loop { input = gfx_input_begin_frame(input)
    //          input = gfx_input_apply(input, x11_poll_events(win))
    //          if input.quit || gfx_key_down(input, GFX_KEY_ESC) { break }
    //          d = dot_step(d, input)
    //          x11_present(win, 0xFF101418, dot_scene(d), noimg)
    //          sleep_ms(33) }
    //   x11_close(win)
    0
}
```

(`.unwrap()` panics on error; examples prefer explicit `match` to print clean
errors and exit 1.)

---

## 11. Performance notes

Measured on the ARM64 Linux development machine (AArch64, 4 cores), Hydrogen
1.1.0 native backend, bump allocator (memory is never freed):

* **Memory model.** Every array allocation stays allocated for the process
  lifetime. Per-frame allocations in an interactive loop therefore accumulate.
  The example games allocate only small state structs and command lists per
  frame (a few KB/s); they do not allocate framebuffers in interactive mode.
* **`Canvas` value ops** (`canvas.hydro`) cost two full framebuffer allocations
  (a slice of the old buffer + the final slice) per call. On a 320x240 canvas
  (614 KB of pixels) a `fill_rect` is ~1.6 ms and allocates ~1.2 MB; a
  20-op frame built with value ops is ~32 ms and leaks ~24 MB. That is fine
  for small canvases (icons, test images, asset generation, a handful of
  frames) but not for real-time large-canvas drawing.
* **`gfx_render` (command list)** allocates the framebuffer once
  (`filled_array`) plus one final slice: ~1.2 MB per 320x240 frame, ~0.3 ms
  plus drawing work. Rasterizing a 288x208 snake frame takes well under 1 ms;
  the example tests rendering 7 checkpoint frames complete in ~0.1 s.
* **Text** is rasterized pixel-by-pixel from the 8x8 font (glyph row bytes);
  a 10-character line at scale 1 is ~80 x 8 pixel tests. X11 text uses one
  `XFillRectangle` per lit glyph pixel (about 100-150 X requests for a short
  message), which is fine at 30 fps for menus/scores; for long text prefer
  fewer, larger redraws or cache rendered bitmaps when the XImage path is
  available.
* **PNG encoding** uses stored (uncompressed) DEFLATE blocks: encoding a
  288x208 frame takes ~25-35 ms and the output is ~240 KB (compression ratio
  ~1). The balanced string construction in `gfx_bytes_to_string` copies
  `O(n log n)` bytes (about 4 MB of transient allocations for a 240 KB PNG),
  taking ~10 ms. If you save many screenshots per run, expect tens of MB of
  bump-allocated memory per saved PNG.
* **PNG decoding** is bit-at-a-time Huffman decoding in pure H (in the style
  of puff.c): 16x12 fixtures decode in well under a millisecond; large
  photos (hundreds of KB) take proportionally longer (roughly linear in
  decompressed bytes with a sizable constant) and are capped by the 4M-pixel
  and 64 MiB limits.
* **WAV decoding** is linear; 16-bit mono/stereo data becomes an
  `Array<Int>` (8 bytes per sample). The 64 MiB data cap bounds memory to
  ~32M samples (~256 MB as H Ints); for long soundtracks decode in pieces
  (not supported by the current single-file API) or keep effects short.
* **X11 presentation** replays commands; `FillRect`/`DrawRect`/`Text` map to
  XFillRectangle requests and are cheap; image blits fall back to one
  XFillRectangle per source pixel (see limitations), so avoid large blits in
  X11 mode until the XImage path is enabled.
* **Audio mixing** (`audio.hydro`) is Q15 integer math, linear in
  `frames * active_voices`; a 30 fps game pumps 1470 stereo frames per frame
  (2940 samples).  `mixer.render(clips, frames)` borrows `clips` (a read-only
  argument is not cloned), fills a preallocated sample array, wraps it in
  `AudioRender` (one copy), and drops finished voices.  Avoid copying
  `AudioClip` values in the audio loop: `let c = clips[i]` deep-clones the PCM
  array; likewise avoid copying whole `AudioVoice` values per frame (direct
  field assignments `vs[i].pos = vs[i].pos + step` allocate nothing, whereas
  `let v = vs[i]` allocates a struct copy per iteration).  The ALSA write path
  fills a `malloc`'d C buffer with `memset` (Int-only FFI calls, no H heap
  growth).  `gfx_audio_pcm16_bytes` (tests/helpers) is more expensive: it
  allocates a 2-bytes-per-sample array of one-byte strings joined with
  `gfx_join_strings` (O(n log n) bytes); `AudioSoftSink.write` appends into a
  flat array (O(n) per write).  The bump allocator never frees, so a long
  interactive session with `--audio` grows memory by the render output arrays
  and `AudioRender` copy — roughly 50 KB per 30 fps frame (about 1.5 MB/s)
  with short SFX; without `--audio` the audio engine is not called at all.
* **Interactive pacing** uses `sleep_ms(1000 / fps)` after each frame (no
  vsync); the examples target 30 fps.  With `--audio` each frame also blocks
  in `snd_pcm_writei` if the ALSA buffer is full, so audio pacing roughly
  follows the device clock.
* **Known compiler quirks to avoid** (reported; do not rely on them until
  fixed):
  * `expr - <literal >= 4096>` (and `var -= <literal >= 4096>`) currently
    computes addition on the ARM64 native backend. Keep large values in a
    local/`const` variable before subtracting (the library does this where
    needed, e.g. WAV sign extension and X11 pointer sign-extension).
  * `Array.join` is implemented as left-to-right repeated concatenation
    (quadratic in the number of elements). Do not call `join` on large arrays
    of strings; use `gfx_join_strings` (balanced divide-and-conquer) or build
    strings differently.
  * `Array.map` passes element values, not indices; use explicit index loops
    for index-dependent rasterization.
  * C FFI calls are limited to 8 integer/pointer and 8 Float arguments (see
    X11 limitations).

---

## 12. Not in 1.0 (1.x items)

* Audio: high-quality resampling
  (interpolation, anti-aliasing), hardware mixing / multiple devices, music
  streaming/compressed formats (MP3/OGG), MIDI, recording/capture, 3D/spatial
  audio, low-latency streaming and real-time xrun feedback.  `fade_out` on
  looping voices and non-linear fade curves are also future work.
* X11: XImage/XPutImage presentation path (blocked by the 8-argument FFI
  limit), hardware-accelerated or shared-memory presentation, XKB detectable
  auto-repeat, IME/text input, window resize/scaling, cursor control, native
  Wayland.
* Image formats: JPEG, WebP, GIF, interlaced/16-bit/1/2/4-bit PNG, tRNS
  transparency, palette > 256 entries, RLE/16-bit/1/2/4-bit BMPs, PPM/PGM
  decoding, TGA. Bilinear scaling and rotation.
* Fonts: TrueType/OpenType, anti-aliasing, proportional widths, glyph layout
  for complex scripts, colored/emoji fonts, text wrapping.
* GUI widgets (immediate-mode buttons/sliders/panels), accessibility, native
  look and feel (1.x; the Canvas/font primitives are the foundation).
* Compression: real DEFLATE compression for PNG encoding (fixed/dynamic
  Huffman) and larger inflate throughput; zlib `gzip` wrapper, other codecs.
* Game support beyond simple 2D: sprite sheets/atlases with metadata,
  animation, tilemaps, tweening, collision helpers, physics, scene
  management, 3D/OpenGL/Vulkan/shader engines, gamepads/touch, networking
  game frameworks, replay/recording.
* Performance: mutable-reference framebuffers or compiler support for
  in-place mutable canvas APIs (would remove the value-copy cost), SIMD
  rasterization, arena/GC for long-running interactive sessions that allocate
  per frame, vsync, SDL2 backend.  (The Win32 User32/GDI32 window and WinMM
  audio backends are implemented in W5, see §14; wheel input, IME, window
  resize/scaling and true vsync remain 1.x items.)

---

## 13. Troubleshooting

* **`extern function ... requires at least one header`** — pass
  `--include stdlib/gfx/x11_min.h` (programs importing `x11.hydro`) and/or
  `--include stdlib/gfx/alsa_min.h` (programs importing `alsa.hydro`, including
  the examples via `game_common.hydro`); add `--link X11` / `--link asound`.
* **`alsa: cannot open PCM device 'default': ...`** — no usable sound device
  (or the process cannot access `/dev/snd`).  Without `--audio` the examples
  stay silent and work; with `--audio` they print the ALSA error and exit 1.
  Use `--audio-device null` to exercise the audio path without hardware.
* **`cannot find library` / `--link asound`** — `libasound.so.2` (not the
  `libasound.so` development symlink) is resolved from the standard library
  directories; if it lives elsewhere pass the explicit path
  (`--link /path/to/libasound.so.2`).
* **Double free / crash on exit after closing audio** — `AlsaOut` copies share
  the PCM handle; call `gfx_audio_alsa_close` once (the example helper
  `game_audio_finish` does).
* **`cannot resolve import`** — imports are relative to the importing file;
  keep the repository layout or adjust the import path.
* **`x11: cannot open display`** — `DISPLAY` is unset or no X server is
  reachable; use `--headless` or run inside a desktop/XWayland session.
* **`panic: image exceeds size limits`** — `Canvas::new`/`gfx_image_new` were
  given dimensions above 4096 per side or 4,194,304 pixels. Decoders return an
  error instead of panicking.
* **Windows build (`--target=x86_64-windows`) of a gfx program** — pass
  `--include stdlib/gfx/win32_min.h --link kernel32 --link user32 --link gdi32
  --link winmm`; do **not** pass `--link X11 --link asound` (those map to
  `X11.dll`/`asound.dll`, which do not exist on Windows).  A missing tile is
  reported at startup as `panic: FFI: failed to load library 'user32.dll'` or
  `panic: FFI: symbol '...' not found in linked DLLs (...)` (exit 101).
* **`win32: RegisterClassExW failed (error N)` / `CreateWindowExW failed` /
  `GetDC failed`** — the process has no usable window station/desktop (headless
  service contexts) or the window size is invalid; interactive mode prints
  `snake: win32: ...` and exits 1 without panicking.  Headless mode never
  creates a window.
* **`winmm: cannot open waveOut device 'default' (...)`** — no usable audio
  output device; use `--audio-device null` for the silent sink.  Unknown
  device names are rejected (`winmm: unknown waveOut device ...`).
* **Huge memory use in a long interactive run** — check for per-frame
  allocations (framebuffer renders, string concatenation, `Canvas` ops); the
  bump allocator never frees. Use `gfx_render` only at checkpoints or in
  headless mode, and keep X11 frames to command lists.

---

## 14. Windows backend (`win32.hydro`, `winmm.hydro`, `win32_min.h`, `backend.hydro`)

The Windows backend is pure H on top of the same `extern "C"` FFI introduced
by W4 (see [WINDOWS_BACKEND.md](WINDOWS_BACKEND.md) §13–§14):

* `win32_ffi.windows.hydro` — Win32 `extern "C"` declarations (platform-gated by
  its `.windows.hydro` suffix, see §14.2) bound at startup by the W4 Windows FFI
  runtime to `kernel32.dll`, `user32.dll`, `gdi32.dll` and `winmm.dll`.
* `win32_min.h` — minimal Win32 prototypes read by the FFI scanner
  (`RegisterClassExW`, `CreateWindowExW`, `ShowWindow`, `PeekMessageW`,
  `DispatchMessageW`, `DefWindowProcW`, `GetAsyncKeyState`, `GetCursorPos`,
  `CreateDIBSection`, `SelectObject`, `BitBlt`, `CreateCompatibleDC`, `GetDC`,
  `ReleaseDC`, `DeleteObject`, `waveOutOpen/PrepareHeader/Write/UnprepareHeader/Reset/Close`,
  ...).
* `win32.hydro` — window, presentation and input (`win32_open`, `win32_close`,
  `win32_poll_events`, `win32_present`, `win32_present_canvas`,
  `win32_set_title`, `win32_pump_messages`, `win32_request_close`,
  `win32_available`, key/UTF-16 helpers).
* `winmm.hydro` — `waveOut` audio (`winmm_open`, `winmm_write`, `winmm_drain`,
  `winmm_close`, `winmm_num_devs`); `"null"` is a built-in silent sink that
  opens no device.
* `backend.hydro` — portable window/audio API used by the example games:
  `gfx_window_open/poll/present/close/set_title` and
  `gfx_audio_open/write/drain/close`; `gfx_backend_is_windows()` reports the
  selected backend.

### 14.1 Build and run

Cross-build on a Linux/ARM64 host (`hydrogen run --target=x86_64-windows` is
not supported; copy the PE to Windows or use `tests/tools/remote_run.py`):

```sh
# Build one of the example games (headless and interactive in the same EXE)
./build/hydrogen build examples/games/snake.hydro --target=x86_64-windows \
    -o snake.exe --include stdlib/gfx/win32_min.h \
    --link kernel32 --link user32 --link gdi32 --link winmm

# On a Windows desktop / over SSH:
snake.exe --headless --frames 90
snake.exe --interactive
snake.exe --headless --frames 90 --audio --audio-device null
```

A compact pure-H GUI example (animated hydrogen atom + live telemetry panel; `--headless`/`--out` PNG capture, `SPACE` pause, `R` reset, click theme, `ESC` close) is `examples/gui_demo.hydro`; see README §1 for its build command.

Do **not** pass `--link X11 --link asound` for a Windows build (they map to
`X11.dll`/`asound.dll`).  The PE imports only the W0–W4 KERNEL32/SHELL32/WS2_32
set (plus the four W4 dynamic-loader imports for every FFI build); user32 /
gdi32 / winmm are resolved dynamically by `h_rt_ffi_init` from the `--link`
DLL list, and the FFI slots live in `.data`.  Non-gfx programs keep the
byte-identical W0–W4 PE output (the gfx runtime thunk and its imports are
emitted only when the program declares externs from a `.windows.hydro` module).

The backend functions can also be called directly from pure H (see
`tests/windows/gfx/win32_selftest.hydro`):

| Function | Description |
|---|---|
| `win32_available() -> Bool` | true when the Win32 backend is active (`GetTickCount() != 0`; zero-returning stubs on Linux targets make it false there) |
| `win32_open(title, w, h) -> Result<Win32Window, String>` | register the window class, create a fixed-size `WS_OVERLAPPEDWINDOW`-style window sized so the client area is exactly `w`×`h`, show it and create a 32bpp top-down DIB + memory DC; clear `Err("win32: ...")` on failure |
| `win32_present(win, bg, cmds, images)` | render the `GfxCmd` list with the software rasterizer (pixel-identical to headless) and `win32_present_canvas` it |
| `win32_present_canvas(win, canvas)` | copy Canvas pixels into the DIB (2 pixels per 8-byte store) and `BitBlt` to the window |
| `win32_poll_events(win) -> Array<InputEvent>` | drain up to 256 messages + poll `GetAsyncKeyState`/`GetCursorPos`: keys, mouse position/buttons, and `Quit` on `WM_QUIT` |
| `win32_close(win)` | restore/delete the DIB + DC, destroy the window, unregister the class, free buffers |
| `win32_set_title(win, title)` | `SetWindowTextW` (UTF-16 via `MultiByteToWideChar(CP_UTF8)`) |
| `winmm_open(device, rate) -> Result<WinAudioOut, String>` | open `waveOut` (PCM stereo S16_LE at `rate`); `"default"` = `WAVE_MAPPER`, `"null"` = silent sink (no device), numeric = device id; clear `Err("winmm: ...")` otherwise |
| `winmm_write(h, samples) -> Result<Int, String>` | queue `samples.len()/2` frames asynchronously (8-slot ring of `WAVEHDR` + S16 buffers) |
| `winmm_drain(h) -> Result<Unit, String>` | wait for all queued buffers (`WHDR_DONE`) and unprepare/free them |
| `winmm_close(h)` | `waveOutReset` + unprepare + `waveOutClose` + free the ring state |

The examples call the portable wrappers (`gfx_window_*`, `gfx_audio_*`), which
choose the Windows or Linux backend at run time from `win32_available()`; the
same source builds and runs on both platforms.

### 14.2 Platform selection and the WndProc thunk

* **Platform-gated FFI modules.**  A source file whose basename ends in
  `.linux.hydro` is compiled for Linux targets only; `.windows.hydro` only for
  x86_64-windows.  On the other target the compiler rewrites its `extern "C"`
  declarations into ordinary zero-returning H functions before Sema (see
  `gatePlatformExterns()` in `src/main.cpp`).  Consequences:
  * `x11_ffi.linux.hydro` / `alsa_ffi.linux.hydro` are zero stubs on Windows:
    `x11_open()` returns `Err("x11: cannot open display ...")` cleanly, and no
    `X11.dll`/`asound.dll` is needed;
  * `win32_ffi.windows.hydro` is zero stubs on Linux/ARM64 native: the Win32
    modules compile there but are never selected (`win32_available()` is
    false), and no Win32 headers/DLLs are read on Linux;
  * `.hydro` files without those suffixes are unaffected.
* **`WndProc` callback.**  H's C FFI has no callback support, so the Win64
  window procedure is emitted natively by `x64_codegen` for Windows gfx builds
  (`emitWinGfxRuntime()`, label `h_win_wndproc`).  Pure H obtains its address
  with the reserved runtime symbol `h_win_wndproc_addr()` (declared in
  `win32_ffi.windows.hydro`; not a DLL export, never in the FFI import table) and
  stores it in `WNDCLASSEXW.lpfnWndProc`.  The thunk:
  * `WM_CLOSE (0x10)` → `DestroyWindow(hwnd)` (which synchronously sends
    `WM_DESTROY`) → return 0;
  * `WM_DESTROY (0x02)` → `PostQuitMessage(0)` → return 0;
  * `WM_ERASEBKGND (0x14)` → return 1 (the loop repaints with `BitBlt`);
  * anything else → `DefWindowProcW(hwnd, msg, wparam, lparam)`.
  `DefWindowProcW`/`DestroyWindow`/`PostQuitMessage` are resolved through
  normal W4 FFI slots added by the code generator.  `PeekMessageW` returns the
  posted `WM_QUIT`, which `win32_pump_messages` turns into `InputEvent::Quit`.
  `win32_request_close(win)` posts `WM_CLOSE` for tests/tooling.
* **Unsafe/raw-pointer slice on Windows.**  W5 enables the existing x86-64
  `unsafe`/raw-pointer/volatile/layout/`repr` slice for x86_64-windows (same
  instruction selection as x86-64 Linux); the pure-H Win32 backend uses
  `malloc`'d byte buffers with `*mut Int`/`*const Int` 8-byte accesses and
  aligned read-modify-write byte helpers.  Atomics, sync primitives, array
  patterns, `Set<T>` and no_std-style hooks stay rejected on Windows.
* **Headless never touches the OS.**  `--headless` (the default) renders with
  the pure-H `gfx.hydro` rasterizer and never calls `gfx_window_*` /
  `win32_*` / `winmm_*`; it creates no window and opens no audio device, so it
  works over SSH in Session 0 and produces byte-identical output to Linux.

### 14.3 Presentation and input semantics

* **Presentation** copies the software Canvas (0xAARRGGBB Ints) into a 32bpp
  top-down DIB (`biHeight = -h`, `BI_RGB`) 2 pixels per 8-byte store (the alpha
  byte is masked off; GDI 32bpp BI_RGB ignores it) and `BitBlt`s the memory DC
  to the window DC with `SRCCOPY`.  Interactive frames therefore match the
  headless rasterizer's RGB pixels exactly (lower than headless only in that
  GDI ignores alpha blending on screen; the headless PNG keeps alpha).  The
  X11 backend still replays `GfxCmd`s with Xlib primitives as documented in §7.
* **Input** is polled once per frame (`GetAsyncKeyState`):
  * keys: arrows, Esc, Enter, Tab, Backspace, Space, Shift/Ctrl/Alt,
    Home/End/PgUp/PgDn, `0`–`9`, `A`–`Z` → the same logical key codes as
    `input.hydro` (`win32_key_from_vk`); edge-triggered `KeyDown`/`KeyUp` events
    from the saved previous state;
  * mouse: `GetCursorPos` + `ScreenToClient` → `MouseMove(x, y)` on change;
    left/middle/right buttons → `MouseDown/MouseUp(1/2/3)`;
  * `WM_QUIT` → `InputEvent::Quit`.
* **No wheel, IME, XKB-style auto-repeat detection, mouse capture or resize
  handling.**  The window is non-resizable (fixed logical size, like X11), and
  keyboard polling reads the physical key state of the focused desktop (not
  per-window messages), matching `GetAsyncKeyState` semantics.

### 14.4 Audio semantics (WinMM)

`winmm_open` fills a `WAVEFORMATEX` (PCM, 2 channels, 16-bit, `rate` Hz,
block align 4) and calls `waveOutOpen(WAVE_MAPPER, CALLBACK_NULL)` with a
malloc'd 8-byte handle slot.  `winmm_write` converts mixer samples with
`gfx_audio_sat16` into an S16_LE C buffer (byte writes, no H heap allocations),
fills a 48-byte `WAVEHDR`, calls `waveOutPrepareHeader` + `waveOutWrite`, and
queues the header in the 8-slot ring stored in a small C state block shared by
`WinAudioOut` copies.  When the ring is full the oldest header is waited on
(`WHDR_DONE`, 1 ms `Sleep` polls, bounded), unprepared and freed; `winmm_drain`
waits for all queued buffers; `winmm_close` resets the device, frees the ring
and calls `waveOutClose`.  Device `"null"` never calls WinMM: `winmm_write`
returns the frame count and `drain`/`close` are no-ops, so headless
`--audio --audio-device null` runs and prints the same
`audio frames=... hash=...` summary as ALSA's `null` plugin.  Error strings:
`winmm: sample rate must be 8000..192000 ...`,
`winmm: unknown waveOut device '<name>' ...`,
`winmm: cannot open waveOut device '<name>' (<reason>)`,
`winmm: write on a closed device`, `winmm: playback buffer timed out ...`.

### 14.5 Tests, real-host results and pending desktop validation

Automated (Linux/ARM64 host unless noted):

* `python3 tests/games/run_game_tests.py` — local **38 passed, 0 failed**
  (unchanged).
* `python3 tests/games/run_game_tests.py --windows-host win
  --windows-remote-dir F:/H/hydrogen-remote` — **51 passed, 0 failed** (38
  local + 13 Windows: 3 PE builds, 1 PE DLL-name check, 6 headless
  default/scripted goldens, 3 `--audio --audio-device null` summaries).  The
  six headless runs (`snake_default`, `tetris_default`, `pong_default`,
  `snake_script`, `tetris_script`, `pong_script`) and the three audio-null
  summaries match `tests/games/golden/*.out` byte-for-byte on real Windows.
* `python3 tests/windows/run_windows_tests.py` — local **765 passed, 0 failed**
  (2 new gfx fixtures: `tests/windows/gfx/win32_selftest.hydro` with a golden and
  `hardware_probe.hydro` built/probed; each adds PE structure, FFI-data and
  gfx-data checks).  With `--host win --remote-dir F:/H/hydrogen-remote`:
  **768 passed, 0 failed** (44 golden fixtures + 196 KiB large output + the
  `windows/gfx-hardware-probe` check).
* `tests/x64/run_x64_tests.py`: **307 passed, 0 failed** (Windows pointer/
  volatile/layout/repr fixtures now build; atomics/array patterns/Set/hooks
  still rejected).
* Real Windows `remote_run.py --suite x64` with
  `--exclude '^x64/(array_patterns_|set_|sync_|tcp_dns_|systems_(allocator_|atomic_|oom_|ordering_|panic_|raw_alloc))'`:
  **173 passed, 0 failed** (166 W4-runnable + 7 newly runnable systems pointer/
  layout/volatile/repr fixtures: `systems_raw_ptr_basic`, `systems_raw_ptr_layout`,
  `systems_ptr_generics`, `systems_ptr_repr_edges`, `systems_repr_dyn`,
  `systems_volatile`, `systems_layout_queries`; their Linux goldens match
  byte-for-byte).
* `tests/windows/gfx/win32_selftest.hydro` on real Windows: raw-memory helpers,
  UTF-16 conversion, VK→key mapping, real `RegisterClassExW`/`CreateWindowExW`
  (64×48), DIB pixel copy check, message pump, `WM_CLOSE` → `WM_QUIT` via the
  WndProc thunk, clean `x11_open` error from the platform-gated stubs — golden
  `tests/windows/gfx/win32_selftest.out` (`window: ok kind=1 size=64x48`).
* `tests/windows/gfx/hardware_probe.hydro` on real Windows (Session 0, hidden
  window station; recorded output):
  `window: ok`, `window: presented poll_events=0 client=160x100`,
  `waveout: num_devs=1`, `audio_default: open kind=1 rate=44100`,
  `audio_default: wrote=4410`, `audio_default: drain_ok=true`,
  `audio_null: wrote=4410`, `audio_null: drain_ok=true`,
  `audio_bad: err=winmm: unknown waveOut device 'hydrogen_no_such_device' ...`,
  `probe: exit=0`.  So in this Session 0 environment `CreateWindowExW`,
  `GetDC`, DIB/BitBlt and `waveOutOpen` **succeed** even though the window is
  not visible and no sound is audible over SSH.  (Window creation failure is
  handled gracefully: `window: err=win32: ...`, exit 0.)

**Pending interactive desktop validation.**  SSH runs in Session 0: the window
is created on a hidden window station (not shown on the user's desktop) and
speaker output cannot be heard.  Automated tests prove the software path,
pixel goldens and API success, but real keyboard/mouse interaction, visible
rendering and audible playback must be checked manually on a Windows desktop
and recorded here (do not claim it passed until recorded):

1. Build the three PEs (`hydrogen build --target=x86_64-windows ...` as in
   §14.1) on the Linux/ARM64 host, copy them to the Windows desktop (or
   `hydrogen run --remote`-style copy via `scp`), and run `snake.exe --headless
   --frames 90` in a console: output must equal
   `tests/games/golden/snake_default.out` byte-for-byte.
2. `snake.exe --interactive`: a 288×208 window titled "Hydrogen Snake" opens
   on the desktop, painted with the dark background, HUD (`SCORE 0`, `LEN 3`),
   border, snake and food; Arrow keys / WASD steer and the snake cannot
   reverse; eating food raises `SCORE`; hitting a wall/self shows GAME OVER;
   `R` restarts; `Esc` quits with exit code 0; clicking the window close button
   exits cleanly (WM_CLOSE → WndProc thunk → WM_QUIT).
3. `tetris.exe --interactive`: window "Hydrogen Tetris"; Left/Right move,
   Up rotates, Down soft-drops, a full row clears and increases SCORE/LINES,
   topping out shows GAME OVER, `R` restarts.
4. `pong.exe --interactive`: window "Hydrogen Pong"; Up/Down moves the cyan
   left paddle, the red CPU paddle follows the ball, goals update the score,
   first to 5 shows the winner overlay, `R` restarts, `Esc` quits.
5. Add `--audio` to each interactive run: short tones/blips on game events
   (snake eat/game over, tetris move/line clear, pong bounce/goal/win) come out
   of the speakers; `--audio --audio-device null` stays silent and prints the
   deterministic summary in headless runs.
6. Repaint check: cover/uncover or move the window and confirm the next frame
   redraws correctly (the loop presents every frame; no Expose/WM_PAINT
   handler beyond DefWindowProc).
7. `--headless` runs must not open a window or an audio device (no window
   flashes, works over SSH; `--audio-device null` prints the same summary as
   Linux).
8. Record the result (Windows version, date, pass/fail, any visual/audio
   issues) in this section (owner: user; status: **pending**).

### 14.6 Windows backend limitations

* **Session 0 verification boundary** — see above: window visibility,
  keyboard/mouse interaction and audible output are not verified by SSH; the
  automated checks only prove API success, DIB pixel copies and the message/
  quit path.
* **Window** — fixed client size (non-resizable style); no minimize/restore
  state handling, no fullscreen, no vsync, no multi-window support; the title
  is updated with `SetWindowTextW`; the default system cursor is used.
* **Input** — `GetAsyncKeyState` polling covers the keys in `win32_vk_list()`
  (ASCII letters/digits, arrows and the named special keys); no wheel, no IME,
  no text input beyond ASCII, no per-window focus filtering, no mouse capture
  (`SetCapture` is not used); auto-repeat is not distinguished from holding.
  Mouse events use client coordinates via `ScreenToClient`.
* **Presentation** — GDI is used only to blit the DIB; alpha blending of the
  Canvas happens in software before the copy, so only the headless output
  keeps the alpha channel; the `StretchDIBits` entry point is declared in
  `win32_min.h` for completeness but the backend uses `BitBlt`.  `WM_PAINT`
  is handled by `DefWindowProcW` (validates the region); each frame is
  repainted by the loop.
* **Audio** — WinMM only: `WAVE_MAPPER`/numeric device id, stereo S16_LE,
  44.1 kHz default, 8-slot ring, no volume control beyond mixer gains, no
  device enumeration beyond `waveOutGetNumDevs()`, no callback/streaming
  latency tuning, and no real-time pacing (headless pumps frames as fast as
  the device/ring accepts).  `--audio-device null` is a pure-H silent sink
  (no WinMM call).
* **FFI/DLL** — like W4: no compile-time DLL/symbol validation; missing DLLs
  or symbols panic at startup with `panic: FFI: ...` (exit 101); the gfx
  backend links `kernel32.dll`, `user32.dll`, `gdi32.dll`, `winmm.dll` and the
  implicit `ucrtbase.dll` dynamically.  `cptr.hydro`'s `malloc/free/memset/
  memcpy/memmove` resolve in `ucrtbase.dll`.  Only Windows 11 (`win`) was
  tested; no Wine, no ARM64 Windows.
* **Pure-H backend helpers** — raw memory access assumes little-endian x86-64,
  malloc'd buffers are 8-byte aligned and padded by 8 bytes for the aligned
  byte read-modify-write helpers; windows are limited to 4096×4096 (matching
  the Canvas limit).  `WinAudioOut` copies share the device/ring state: close
  once (`gfx_audio_close` / `game_audio_finish`).
* **Unsafe/raw-pointer slice** — enabled on Windows for W5; atomics,
  `Mutex`/`RwLock`/`Condvar`/`Once`, array patterns, `Set<T>` and no_std-style
  hooks remain rejected on x86_64-windows with their existing diagnostics.
