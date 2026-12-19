// Built-in 8x8 bitmap font for the Hydrogen gfx library.
// Covers printable ASCII 32..126 plus a placeholder glyph for non-ASCII text.
import "font_data.hy"
import "bytes.hy"

const GFX_FONT_FIRST: Int = 32
const GFX_FONT_LAST: Int = 126
const GFX_FONT_ADVANCE: Int = 8
const GFX_FONT_HEIGHT: Int = 8

// Next byte index after the UTF-8 sequence starting at `i` in `s`.
// Invalid or truncated sequences advance by one byte.
fn gfx_utf8_next(s: String, i: Int) -> Int {
    if i >= s.len() {
        return i + 1
    }
    let b = gfx_byte_at(s, i)
    if b < 0x80 {
        return i + 1
    }
    var need = 0
    if b >= 0xF0 {
        need = 3
    } else if b >= 0xE0 {
        need = 2
    } else if b >= 0xC0 {
        need = 1
    } else {
        // Stray continuation byte: consume it alone.
        return i + 1
    }
    var j = i + 1
    var k = 0
    while k < need && j < s.len() {
        let c = gfx_byte_at(s, j)
        if c < 0x80 || c >= 0xC0 {
            break
        }
        j += 1
        k += 1
    }
    j
}

// ASCII code point at byte i, or -1 when the byte is not printable ASCII
// (including every byte of a non-ASCII UTF-8 sequence).
fn gfx_utf8_codepoint(s: String, i: Int) -> Int {
    let b = gfx_byte_at(s, i)
    if b >= GFX_FONT_FIRST && b <= GFX_FONT_LAST {
        return b
    }
        -1
}

// Number of glyph cells in `s` (one per ASCII character / non-ASCII sequence).
fn gfx_text_glyph_count(s: String) -> Int {
    var n = 0
    var i = 0
    let len = s.len()
    while i < len {
        i = gfx_utf8_next(s, i)
        n += 1
    }
    n
}

// Width in pixels of `s` drawn at `scale` (scale < 1 is treated as 1).
fn gfx_text_width(s: String, scale: Int) -> Int {
    var sc = scale
    if sc < 1 {
        sc = 1
    }
    gfx_text_glyph_count(s) * GFX_FONT_ADVANCE * sc
}

// Height in pixels of one text line at `scale`.
fn gfx_text_height(scale: Int) -> Int {
    var sc = scale
    if sc < 1 {
        sc = 1
    }
    GFX_FONT_HEIGHT * sc
}

// Glyph index (0..95) for a code point; -1 -> placeholder (95).
fn gfx_font_glyph_for_codepoint(cp: Int) -> Int {
    if cp >= GFX_FONT_FIRST && cp <= GFX_FONT_LAST {
        return cp - GFX_FONT_FIRST
    }
    GFX_FONT_PLACEHOLDER
}

// Glyph index for ASCII byte `code` (32..126); anything else -> placeholder.
fn gfx_font_glyph_for_byte(code: Int) -> Int {
    if code >= GFX_FONT_FIRST && code <= GFX_FONT_LAST {
        return code - GFX_FONT_FIRST
    }
    GFX_FONT_PLACEHOLDER
}

// 8-bit bitmap row (0..7) of glyph `glyph` (0..95).  Bit 7 is the leftmost pixel.
fn gfx_font_row(glyph: Int, row: Int) -> Int {
    if glyph < 0 || glyph >= GFX_FONT_GLYPH_COUNT || row < 0 || row >= GFX_FONT_HEIGHT {
        return 0
    }
    GFX_FONT_ROWS[glyph * GFX_FONT_HEIGHT + row]
}

// True when pixel (col, row) of glyph `glyph` is set.
fn gfx_font_pixel(glyph: Int, col: Int, row: Int) -> Bool {
    if col < 0 || col >= GFX_FONT_ADVANCE || row < 0 || row >= GFX_FONT_HEIGHT {
        return false
    }
    let byte = gfx_font_row(glyph, row)
    ( (byte >>(7 - col)) & 1) == 1
}
