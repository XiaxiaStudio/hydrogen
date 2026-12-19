// Hydrogen gfx library -- pure-H 2D game toolkit (headless first).
//
// Import this umbrella module from programs or tests, for example:
//   import "../../stdlib/gfx/gfx.hy"          (from tests/run/*.hy)
//   import "../../stdlib/gfx/gfx.hy"          (from examples/games/*.hy)
//   import "stdlib/gfx/gfx.hy"                (relative to the importing file)
//
// Modules (all in this directory, flat namespace):
//   color.hy    RGBA8888 0xAARRGGBB helpers, constants, alpha blending
//   bytes.hy    byte <-> one-byte string helpers for binary data
//   font.hy     8x8 bitmap font (ASCII 32..126 + placeholder), text metrics
//   image.hy    Image value type, pixel access, hashing
//   zlib.hy     CRC-32, Adler-32, zlib inflate (stored/fixed/dynamic), stored compressor
//   png.hy      PNG encoder (RGBA/RGB) and decoder
//   bmp.hy      BMP encoder (24/32-bit) and decoder (8/24/32-bit)
//   wav.hy      WAV PCM16 decoder
//   canvas.hy   Canvas value ops, GfxCmd command lists, software rasterizer, PPM save
//   input.hy    InputState, InputEvent, scripted headless input
//   headless.hy deterministic checkpoints, PNG capture, hash lines
//   assets.hy   load/save helpers
//   audio.hy    pure-H PCM audio: clips, voices, mixer, soft sink
//   x11.hy      optional X11 window backend via extern "C" (import separately:
//               requires --include stdlib/gfx/x11_min.h --link X11)
//   alsa.hy     optional ALSA PCM output backend via extern "C" (import
//               separately: requires --include stdlib/gfx/alsa_min.h --link asound)
import "color.hy"
import "bytes.hy"
import "font.hy"
import "image.hy"
import "zlib.hy"
import "png.hy"
import "bmp.hy"
import "wav.hy"
import "canvas.hy"
import "input.hy"
import "headless.hy"
import "assets.hy"
import "audio.hy"
