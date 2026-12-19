// Binary string helpers for the Hydrogen gfx library.
// H strings are arbitrary byte strings; these helpers bridge byte values
// (Int 0..255) and one-byte strings so codecs can decode/encode binary data.
import "bytes_data.hy"

// One-byte H string for byte value `b` (0..255).
fn gfx_byte_char(b: Int) -> String {
    GFX_BYTE_CHARS[b & 0xFF]
}

// Value 0..255 of a one-byte H string (empty -> 0, longer -> first byte).
fn gfx_byte_value(ch: String) -> Int {
    if ch.len() == 0 {
        return 0
    }
    let c = ch[0]
    if c == "" {
        return 0
    }
    // Binary search in the sorted one-byte table (GFX_BYTE_CHARS[i] == byte i).
    var lo = 0
    var hi = 255
    while lo < hi {
        let mid = (lo + hi + 1) / 2
        if GFX_BYTE_CHARS[mid] <= ch {
            lo = mid
        } else {
            hi = mid - 1
        }
    }
    lo
}

// Unsigned byte value of `s[i]` (0..255).
fn gfx_byte_at(s: String, i: Int) -> Int {
    gfx_byte_value(s[i])
}

// Build an H byte string from an Array<Int> of byte values (masked to 0..255).
fn gfx_bytes_to_string(bytes: Array<Int>) -> String {
    var parts: Array<String> = []
    for b in bytes {
        parts.push(GFX_BYTE_CHARS[b & 0xFF])
    }
    parts.join("")
}
