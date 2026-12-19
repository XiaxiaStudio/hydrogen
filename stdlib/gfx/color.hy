// RGBA8888 color helpers for the Hydrogen gfx library.
//
// A color is a 64-bit Int holding 0xAARRGGBB (8 bits per channel, AA = alpha,
// 0 = fully transparent, 255 = fully opaque).  All colors fit in a positive
// 64-bit Int; helpers mask channels so out-of-range inputs are clamped.
//
// Pixel memory layout: `pixels[y * w + x]` is the color of pixel (x, y) with
// (0, 0) at the top-left corner.  Pixels are stored straight (non-premultiplied).

const GFX_BLACK: Int = 0xFF000000
const GFX_WHITE: Int = 0xFFFFFFFF
const GFX_RED: Int = 0xFFFF0000
const GFX_GREEN: Int = 0xFF00FF00
const GFX_BLUE: Int = 0xFF0000FF
const GFX_YELLOW: Int = 0xFFFFFF00
const GFX_CYAN: Int = 0xFF00FFFF
const GFX_MAGENTA: Int = 0xFFFF00FF
const GFX_GRAY: Int = 0xFF808080
const GFX_DARKGRAY: Int = 0xFF404040
const GFX_LIGHTGRAY: Int = 0xFFC0C0C0
const GFX_ORANGE: Int = 0xFFFFA500
const GFX_PURPLE: Int = 0xFF800080
const GFX_BROWN: Int = 0xFF8B4513
const GFX_TRANSPARENT: Int = 0x00000000

fn gfx_clamp_byte(v: Int) -> Int {
    if v < 0 {
        return 0
    }
    if v > 255 {
        return 255
    }
    v
}

// Opaque color from r, g, b (each clamped to 0..255).
fn gfx_rgb(r: Int, g: Int, b: Int) -> Int {
    let rr = gfx_clamp_byte(r)
    let gg = gfx_clamp_byte(g)
    let bb = gfx_clamp_byte(b)
    0xFF000000 | (rr << 16) | (gg << 8) | bb
}

// Color from r, g, b, a (each clamped to 0..255).
fn gfx_rgba(r: Int, g: Int, b: Int, a: Int) -> Int {
    let rr = gfx_clamp_byte(r)
    let gg = gfx_clamp_byte(g)
    let bb = gfx_clamp_byte(b)
    let aa = gfx_clamp_byte(a)
    (aa << 24) | (rr << 16) | (gg << 8) | bb
}

fn gfx_color_r(c: Int) -> Int {
    (c >> 16) & 0xFF
}

fn gfx_color_g(c: Int) -> Int {
    (c >> 8) & 0xFF
}

fn gfx_color_b(c: Int) -> Int {
    c & 0xFF
}

fn gfx_color_a(c: Int) -> Int {
    (c >> 24) & 0xFF
}

// Replace the alpha channel of `c`.
fn gfx_color_with_alpha(c: Int, a: Int) -> Int {
    (c & 0x00FFFFFF) | (gfx_clamp_byte(a) << 24)
}

// Scale the alpha channel of `c` by `a` / 255 (useful for fade effects).
fn gfx_color_fade(c: Int, a: Int) -> Int {
    let aa = gfx_clamp_byte(a)
    let old = gfx_color_a(c)
    gfx_color_with_alpha(c, (old * aa + 127) / 255)
}

// Source-over alpha blend: `src` (straight alpha) over opaque `dst`.
// Both are 0xAARRGGBB; the result is opaque (alpha 255).
fn gfx_blend_over(dst: Int, src: Int) -> Int {
    let sa = gfx_color_a(src)
    if sa == 255 {
        return 0xFF000000 | (src & 0x00FFFFFF)
    }
    if sa == 0 {
        return 0xFF000000 | (dst & 0x00FFFFFF)
    }
    let sr = (src >> 16) & 0xFF
    let sg = (src >> 8) & 0xFF
    let sb = src & 0xFF
    let dr = (dst >> 16) & 0xFF
    let dg = (dst >> 8) & 0xFF
    let db = dst & 0xFF
    let inv = 255 - sa
    let r = (sr * sa + dr * inv + 127) / 255
    let g = (sg * sa + dg * inv + 127) / 255
    let b = (sb * sa + db * inv + 127) / 255
    0xFF000000 | (r << 16) | (g << 8) | b
}

// Linear interpolation between two opaque colors: t = 0 -> a, t = 255 -> b.
fn gfx_lerp_color(a: Int, b: Int, t: Int) -> Int {
    let tt = gfx_clamp_byte(t)
    let ar = (a >> 16) & 0xFF
    let ag = (a >> 8) & 0xFF
    let ab = a & 0xFF
    let br = (b >> 16) & 0xFF
    let bg = (b >> 8) & 0xFF
    let bb = b & 0xFF
    let r = (ar * (255 - tt) + br * tt + 127) / 255
    let g = (ag * (255 - tt) + bg * tt + 127) / 255
    let bl = (ab * (255 - tt) + bb * tt + 127) / 255
    0xFF000000 | (r << 16) | (g << 8) | bl
}
