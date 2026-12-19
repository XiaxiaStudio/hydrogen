# Hydrogen 2D Game Development Guide (`gfx` profile)

This guide covers the pure-H 2D game library in `stdlib/gfx/`, the example games
in `examples/games/`, the deterministic headless workflow, the optional X11
window backend, and the limits of the current implementation.

Everything in `stdlib/gfx/` is plain Hydrogen source (no compiler changes, no
third-party libraries, no FFI except the optional X11 module). The library is
imported with relative paths because H resolves imports relative to the
importing file:

```hydrogen
// from examples/games/*.hy or tests/run/*.hy
import "../../stdlib/gfx/gfx.hy"
```

`gfx.hy` is the umbrella import (all pure modules). `x11.hy` is imported
separately and requires C FFI build flags (see [X11 backend](#x11-backend)).

Quick start (deterministic headless run of an example game):

```sh
make -j4
./build/hydrogen run examples/games/snake.hy \
    --include stdlib/gfx/x11_min.h --link X11 -- --headless --frames 90
python3 tests/games/run_game_tests.py      # assets, codecs, examples, PNG/X11 checks
```

> The example games import `x11.hy`, so their builds always pass
> `--include stdlib/gfx/x11_min.h --link X11`. Headless mode never opens a
> display; the dynamic ELF only links `libX11.so.6` when a display is actually
> opened. The pure library and the `tests/run/game_*.hy` tests need no FFI
> flags at all.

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

### Color helpers (`color.hy`)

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

## 2. Canvas API (`canvas.hy`)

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

## 3. Built-in font (`font.hy`, `font_data.hy`)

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

### Image (`image.hy`)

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

### PNG (`png.hy`)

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

### BMP (`bmp.hy`)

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

### WAV (`wav.hy`)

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

### PPM and helpers (`assets.hy`)

* `gfx_ppm_encode(img)` — binary P6 (`P6\n<w> <h>\n255\n` + RGB bytes); also
  `Canvas::save_ppm(path)`. There is no PPM decoder.
* `gfx_decode_image(data)` sniffs PNG (`\x89PNG\r\n\x1a\n`) and BMP (`BM`).
* `gfx_load_image(path)`, `gfx_load_png(path)`, `gfx_load_bmp(path)`,
  `gfx_load_wav(path)` return `Result<..., String>` with the file path prefix on
  I/O errors.
* `gfx_save_png/bmp/ppm(path, img)` save images; `Canvas::save_*` save canvases.
* Binary payloads are built as `Array<Int>` of byte values and converted with
  `gfx_bytes_to_string` (`bytes.hy`), which uses a divide-and-conquer string
  concatenation (see [Performance notes](#performance-notes)).

### CRC-32 / Adler-32 / zlib (`zlib.hy`)

`gfx_crc32(bytes)`, `gfx_crc32_update(crc, bytes)`, `gfx_crc32_parts(a, b)`,
`gfx_adler32(bytes)`, `gfx_zlib_compress_stored(data)` (stored DEFLATE blocks,
max 65535 bytes each, valid zlib stream), `gfx_zlib_inflate(zdata, expected_len)`
(stored + fixed + dynamic Huffman, exact output length enforced, Adler-32
verified). `gfx_zlib_compress_stored` output round-trips through any zlib
decoder.

---

## 5. Input (`input.hy`)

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

## 6. Headless workflow (`headless.hy`)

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

`examples/games/snake.hy`, `tetris.hy`, `pong.hy` share `game_common.hy`
(argument parsing, script loading, checkpoint printing). Common flags:

| Flag | Meaning |
|---|---|
| `--headless` | run without a window (default) |
| `--interactive` | open an X11 window (`x11_open`); fails cleanly without a display |
| `--frames N` | headless frame count (snake 90, tetris 120, pong 200) |
| `--checkpoints SPEC` | snapshot frames (`all`, `none`, or `0,15,30`); defaults per game |
| `--out DIR` | write `<DIR>/<game>-<frame:04>.png` for checkpoints |
| `--script PATH` | headless input script (otherwise a built-in demo script) |
| `--seed N` | deterministic RNG seed (snake 7, tetris 3, pong 5) |
| `--fps N` | interactive frame rate (default 30) |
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

Interactive controls: Snake/Tetris Arrows or WASD, Pong Up/Down or W/S; `R`
restart after game over; `Esc` quits. Closing the window via the window manager
sends `WM_DELETE_WINDOW`, which becomes `InputEvent::Quit`.

---

## 7. X11 backend (`x11.hy`, `x11_min.h`)

The X11 backend is optional and lives in its own module. It uses Hydrogen's
`extern "C"` FFI directly against `libX11.so.6` (no X11 development headers are
needed; `stdlib/gfx/x11_min.h` contains minimal prototypes that the FFI
scanner reads).

Build/run (the presence of `extern` declarations makes the program a dynamic
ELF linked against `libX11.so.6`, `libc.so.6` and `libm.so.6`):

```sh
# headless (still passes FFI flags because the example imports x11.hy)
./build/hydrogen run examples/games/snake.hy \
    --include stdlib/gfx/x11_min.h --link X11 -- --headless --frames 90

# interactive window (needs DISPLAY / XWayland)
./build/hydrogen run examples/games/snake.hy \
    --include stdlib/gfx/x11_min.h --link X11 -- --interactive

# compile-only check (no display needed)
./build/hydrogen build examples/games/tetris.hy -o /tmp/tetris \
    --include stdlib/gfx/x11_min.h --link X11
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
   and write C memory. `x11.hy` does this with `malloc`/`memcpy`/`memmove` via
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
session (X11 or XWayland) and record the result:

1. `make -j4`, then
   `./build/hydrogen run examples/games/snake.hy --include stdlib/gfx/x11_min.h --link X11 -- --interactive`
   * a 288x208 window titled "Hydrogen Snake" opens and is immediately painted
     (dark background, HUD text, border, snake, food);
   * Arrow keys / WASD steer; the snake cannot reverse into itself;
   * eating food increases `SCORE` and the snake grows;
   * hitting a wall or itself shows the GAME OVER overlay;
   * `R` restarts (`SCORE 0`), `Esc` quits with exit code 0;
   * closing the window with the window manager's close button exits cleanly
     (WM_DELETE_WINDOW).
2. Repeat for `tetris.hy --interactive` (Window "Hydrogen Tetris"): Left/Right
   move, Up rotates, Down soft drops, a full row clears and increases SCORE/
   LINES, topping out shows GAME OVER, `R` restarts.
3. Repeat for `pong.hy --interactive` (Window "Hydrogen Pong"): Up/Down moves
   the cyan left paddle, the red CPU paddle follows the ball, goals update the
   score, reaching 5 shows the winner overlay, `R` restarts, Esc quits.
4. Check that the window repaints correctly after being covered/uncovered
   (the examples redraw every frame; no Expose handling is needed).
5. Run each example `--headless --frames 90 --out /tmp/gfx-frames`, open a
   PNG in an image viewer, and compare it visually with the window content
   (same layout/colors/font; X11 alpha is ignored).
6. Confirm `--interactive` without a display (e.g. `DISPLAY= ...`) prints
   `snake: x11: cannot open display (is DISPLAY set and an X server running?)`
   and exits with code 1 (no panic).
7. Optional: run `x11_selftest.hy` with a real display; the final line becomes
   `open: ok presented events=0`.

---

## 8. Build, import and test layout

```
stdlib/gfx/
  gfx.hy          umbrella import (pure modules)
  color.hy        RGBA8888 helpers and constants
  bytes.hy        byte <-> string helpers, binary string construction
  bytes_data.hy   generated one-byte string table (tools/gen_bytes.py)
  font.hy         8x8 font API        font_data.hy  generated font table (tools/gen_font.py)
  image.hy        Image type, pixel helpers, hashing
  zlib.hy         CRC-32, Adler-32, stored deflate, full inflate
  png.hy          PNG encoder/decoder
  bmp.hy          BMP encoder/decoder
  wav.hy          WAV PCM16 decoder
  canvas.hy       Canvas, GfxCmd, rasterizer, PPM encoder
  input.hy        keys, events, InputState, script parser
  headless.hy     checkpoints, capture helpers, hex formatting
  assets.hy       file load/save helpers, format sniffing
  x11.hy          optional X11 window backend (FFI)
  x11_min.h       minimal X11 prototypes for the FFI scanner
  tools/          gen_font.py, gen_bytes.py (regenerate data tables)

examples/games/
  game_common.hy  shared CLI/script/checkpoint helpers
  snake.hy  tetris.hy  pong.hy

tests/run/game_*.hy (+ .out)     auto-run by tests/run_tests.py (pure, no FFI flags)
tests/games/
  run_game_tests.py              heavier runner (assets, codecs, examples, PNG/X11)
  make_assets.py                 deterministic asset + corrupt-fixture generator
  assets/                        committed fixtures (PNG/BMP/WAV/corrupt)
  scripts/                       committed input scripts for the example goldens
  golden/                        expected outputs for the asset and example runs
  game_assets.hy  x11_selftest.hy
```

Import notes:

* Imports are resolved relative to the importing file and share a flat
  namespace. Library symbols are prefixed (`gfx_*`, `x11_*`, `GFX_*`, `X11_*`,
  `Canvas`, `Image`, `GfxCmd`, `InputState`, `InputEvent`, `InputScript`, `Wav`,
  `FrameCapture`); avoid reusing those names in games.
* `tests/run/game_*.hy` import `../../stdlib/gfx/gfx.hy`.
* `examples/games/*.hy` import `../../stdlib/gfx/gfx.hy`, `x11.hy` and
  `game_common.hy`.
* Regenerate data tables with `python3 stdlib/gfx/tools/gen_font.py` and
  `python3 stdlib/gfx/tools/gen_bytes.py` (`--check` verifies them);
  regenerate fixtures with `python3 tests/games/make_assets.py --check`.

### Tests and verification

```sh
make -j4
python3 tests/run_tests.py                 # includes tests/run/game_*.hy goldens
python3 tests/games/run_game_tests.py      # assets, codecs, examples, PNG/X11 cross-checks
./build/hydrogen fmt --check --quiet
```

`tests/games/run_game_tests.py` (about 8 s) checks: committed assets match the
generator; `game_assets.hy` golden (PNG color types/filters/compression styles,
BMP 8/24/32 + top-down, WAV mono/stereo + corrupt inputs, all error messages);
the three games' default and scripted headless runs against goldens; every
saved checkpoint PNG is decoded by an independent pure-Python PNG decoder and
its recomputed FNV hash must equal the hash printed by H; determinism;
argument error handling; X11 compile-only builds of all examples, the compiled
binary running headless, `x11_selftest.hy` (pointer helpers and synthetic
XEvent decoding), and the clean `--interactive` failure without `DISPLAY`.

To exercise a game with a custom script:

```sh
cat > /tmp/demo.input <<'EOF'
frame 4 keydown right
frame 8 keyup right
frame 20 keydown R
EOF
./build/hydrogen run examples/games/snake.hy --include stdlib/gfx/x11_min.h --link X11 -- \
    --headless --frames 120 --seed 27 --script /tmp/demo.input --out /tmp/frames
```

---

## 9. Game loop example

A minimal deterministic + interactive game loop (the pattern used by the
examples):

```hydrogen
import "../../stdlib/gfx/gfx.hy"
import "../../stdlib/gfx/x11.hy"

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

## 10. Performance notes

Measured on the ARM64 Linux development machine (AArch64, 4 cores), Hydrogen
0.5.0-dev native backend, bump allocator (memory is never freed):

* **Memory model.** Every array allocation stays allocated for the process
  lifetime. Per-frame allocations in an interactive loop therefore accumulate.
  The example games allocate only small state structs and command lists per
  frame (a few KB/s); they do not allocate framebuffers in interactive mode.
* **`Canvas` value ops** (`canvas.hy`) cost two full framebuffer allocations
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
* **Interactive pacing** uses `sleep_ms(1000 / fps)` after each frame (no
  vsync); the examples target 30 fps.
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

## 11. Not in 1.0 (1.x items)

* Audio playback (ALSA via FFI, WinMM): WAV decoding is implemented; output is
  silent/headless only. No mixer, streaming, or low-latency audio.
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
  per frame, vsync, Win32 (User32/GDI32) window backend (separate Windows
  profile work), SDL2 backend.

---

## 12. Troubleshooting

* **`extern function ... requires at least one header`** — pass
  `--include stdlib/gfx/x11_min.h` (any program importing `x11.hy` needs it).
* **`cannot resolve import`** — imports are relative to the importing file;
  keep the repository layout or adjust the import path.
* **`x11: cannot open display`** — `DISPLAY` is unset or no X server is
  reachable; use `--headless` or run inside a desktop/XWayland session.
* **`panic: image exceeds size limits`** — `Canvas::new`/`gfx_image_new` were
  given dimensions above 4096 per side or 4,194,304 pixels. Decoders return an
  error instead of panicking.
* **Huge memory use in a long interactive run** — check for per-frame
  allocations (framebuffer renders, string concatenation, `Canvas` ops); the
  bump allocator never frees. Use `gfx_render` only at checkpoints or in
  headless mode, and keep X11 frames to command lists.
