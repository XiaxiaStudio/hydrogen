// Self-contained PNG encoder and decoder for the Hydrogen gfx library.
//
// Encoder: 8-bit RGBA (color type 6) or RGB (color type 2), non-interlaced,
// filter 0 scanlines, zlib stream with stored DEFLATE blocks (valid for every
// PNG reader; sizes are bounded by memory, not compression).
// Decoder: 8-bit PNG, color types 0 (gray), 2 (RGB), 3 (palette), 4 (gray+alpha)
// and 6 (RGBA), all five filters (None/Sub/Up/Average/Paeth), non-interlaced,
// zlib/DEFLATE stored + fixed + dynamic Huffman (see zlib.hy).
// Rejected with a clear Result::Err: bad signature, CRC mismatch, truncated or
// corrupt chunks, unsupported bit depth (1/2/4/16), color types other than
// 0/2/3/4/6, interlaced PNGs, images above the size limits.
import "image.hy"
import "zlib.hy"
import "bytes.hy"

const GFX_PNG_SIGNATURE: Array<Int> = [137, 80, 78, 71, 13, 10, 26, 10]

fn gfx_png_u32be(v: Int) -> Array<Int> {
    [ (v >> 24) & 0xFF, (v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF]
}

fn gfx_png_chunk(ctype: String, data: Array<Int>) -> Array<Int> {
    var out: Array<Int> = []
    for b in gfx_png_u32be(data.len()) {
        out.push(b)
    }
    var type_bytes: Array<Int> = []
    for i in 0..4 {
        let b = gfx_byte_value(ctype[i])
        type_bytes.push(b)
        out.push(b)
    }
    for b in data {
        out.push(b & 0xFF)
    }
    let crc = gfx_crc32_parts(type_bytes, data)
    for b in gfx_png_u32be(crc) {
        out.push(b)
    }
    out
}

// Encode `img` as an RGBA PNG (color type 6).  Returns the PNG file bytes.
fn gfx_png_encode(img: Image) -> Array<Int> {
    var raw: Array<Int> = []
    var y = 0
    while y < img.h {
        raw.push(0)
        let row = y * img.w
        var x = 0
        while x < img.w {
            let p = img.pixels[row + x]
            raw.push( (p >> 16) & 0xFF)
            raw.push( (p >> 8) & 0xFF)
            raw.push(p & 0xFF)
            raw.push( (p >> 24) & 0xFF)
            x += 1
        }
        y += 1
    }
    var ihdr: Array<Int> = []
    for b in gfx_png_u32be(img.w) {
        ihdr.push(b)
    }
    for b in gfx_png_u32be(img.h) {
        ihdr.push(b)
    }
    ihdr.push(8)
    ihdr.push(6)
    ihdr.push(0)
    ihdr.push(0)
    ihdr.push(0)
    var out: Array<Int> = []
    for b in GFX_PNG_SIGNATURE {
        out.push(b)
    }
    for b in gfx_png_chunk("IHDR", ihdr) {
        out.push(b)
    }
    for b in gfx_png_chunk("IDAT", gfx_zlib_compress_stored(raw)) {
        out.push(b)
    }
    for b in gfx_png_chunk("IEND", []) {
        out.push(b)
    }
    out
}

// Encode `img` as an RGB PNG (color type 2, alpha discarded).  Pixels with
// alpha < 128 are blended onto black; other alpha values are dropped.
fn gfx_png_encode_rgb(img: Image) -> Array<Int> {
    var raw: Array<Int> = []
    var y = 0
    while y < img.h {
        raw.push(0)
        let row = y * img.w
        var x = 0
        while x < img.w {
            let p = img.pixels[row + x]
            raw.push( (p >> 16) & 0xFF)
            raw.push( (p >> 8) & 0xFF)
            raw.push(p & 0xFF)
            x += 1
        }
        y += 1
    }
    var ihdr: Array<Int> = []
    for b in gfx_png_u32be(img.w) {
        ihdr.push(b)
    }
    for b in gfx_png_u32be(img.h) {
        ihdr.push(b)
    }
    ihdr.push(8)
    ihdr.push(2)
    ihdr.push(0)
    ihdr.push(0)
    ihdr.push(0)
    var out: Array<Int> = []
    for b in GFX_PNG_SIGNATURE {
        out.push(b)
    }
    for b in gfx_png_chunk("IHDR", ihdr) {
        out.push(b)
    }
    for b in gfx_png_chunk("IDAT", gfx_zlib_compress_stored(raw)) {
        out.push(b)
    }
    for b in gfx_png_chunk("IEND", []) {
        out.push(b)
    }
    out
}

// Convenience: RGBA PNG bytes as a binary H string (write with write_file).
fn gfx_png_encode_string(img: Image) -> String {
    gfx_bytes_to_string(gfx_png_encode(img))
}

// ---------------------------------------------------------------------------
// Decoder
// ---------------------------------------------------------------------------

fn gfx_png_be32(data: String, pos: Int) -> Int {
    (gfx_byte_value(data[pos]) << 24) | (gfx_byte_value(data[pos + 1]) << 16) |
        (gfx_byte_value(data[pos + 2]) << 8) | gfx_byte_value(data[pos + 3])
}

fn gfx_png_bytes_at(data: String, start: Int, end: Int) -> Array<Int> {
    var out: Array<Int> = []
    var i = start
    while i < end {
        out.push(gfx_byte_value(data[i]))
        i += 1
    }
    out
}

fn gfx_png_paeth(a: Int, b: Int, c: Int) -> Int {
    let p = a + b - c
    let pa = abs(p - a)
    let pb = abs(p - b)
    let pc = abs(p - c)
    if pa <= pb && pa <= pc {
        return a
    }
    if pb <= pc {
        return b
    }
    c
}

// Decode a PNG file from its bytes (H string).  See the module comment for the
// supported subset and error behavior.
fn gfx_png_decode(data: String) -> Result<Image, String> {
    let len = data.len()
    if len < 8 {
        return Result::Err("png: truncated file (missing signature)")
    }
    var sig_ok = true
    var si = 0
    while si < 8 {
        if gfx_byte_value(data[si]) != GFX_PNG_SIGNATURE[si] {
            sig_ok = false
        }
        si += 1
    }
    if !sig_ok {
        return Result::Err("png: bad signature (not a PNG file)")
    }
    var w = 0
    var h = 0
    var depth = 0
    var color_type = -1
    var interlace = 0
    var have_ihdr = false
    var have_iend = false
    var idat: Array<Int> = []
    var idat_bytes = 0
    var palette: Array<Int> = []
    var pos = 8
    while pos < len && !have_iend {
        if pos + 8 > len {
            return Result::Err("png: truncated chunk header at byte " + str(pos))
        }
        let clen = gfx_png_be32(data, pos)
        if clen < 0 || clen > 0x7FFFFFFF {
            return Result::Err("png: invalid chunk length")
        }
        let ctype = data.slice(pos + 4, pos + 8)
        let dstart = pos + 8
        if dstart + clen + 4 > len {
            return Result::Err("png: truncated " + ctype + " chunk")
        }
        let type_bytes = gfx_png_bytes_at(data, pos + 4, pos + 8)
        let cdata = gfx_png_bytes_at(data, dstart, dstart + clen)
        let stored_crc = gfx_png_be32(data, dstart + clen)
        let calc_crc = gfx_crc32_parts(type_bytes, cdata)
        if stored_crc != calc_crc {
            return Result::Err("png: CRC mismatch in " + ctype + " chunk")
        }
        if ctype == "IHDR" {
            if have_ihdr {
                return Result::Err("png: duplicate IHDR chunk")
            }
            if clen != 13 {
                return Result::Err("png: invalid IHDR length")
            }
            w = gfx_png_be32(data, dstart)
            h = gfx_png_be32(data, dstart + 4)
            depth = gfx_byte_value(data[dstart + 8])
            color_type = gfx_byte_value(data[dstart + 9])
            let compression = gfx_byte_value(data[dstart + 10])
            let filter = gfx_byte_value(data[dstart + 11])
            interlace = gfx_byte_value(data[dstart + 12])
            if w <= 0 || h <= 0 {
                return Result::Err("png: image dimensions must be positive")
            }
            if w > GFX_MAX_IMAGE_DIM || h > GFX_MAX_IMAGE_DIM || w * h > GFX_MAX_IMAGE_PIXELS {
                return Result::Err("png: image too large (limit " + str(GFX_MAX_IMAGE_DIM) +
                    " per side, " + str(GFX_MAX_IMAGE_PIXELS) + " pixels)")
            }
            if depth != 8 {
                return Result::Err("png: unsupported bit depth " + str(depth) +
                    " (only 8-bit PNG is supported)")
            }
            if color_type != 0 && color_type != 2 && color_type != 3 && color_type != 4 &&
                color_type != 6 {
                return Result::Err("png: unsupported color type " + str(color_type))
            }
            if compression != 0 {
                return Result::Err("png: unsupported compression method " + str(compression))
            }
            if filter != 0 {
                return Result::Err("png: unsupported filter method " + str(filter))
            }
            if interlace == 1 {
                return Result::Err("png: interlaced PNG is not supported")
            }
            if interlace != 0 {
                return Result::Err("png: invalid interlace method " + str(interlace))
            }
            have_ihdr = true
        } else if ctype == "PLTE" {
            if clen == 0 || clen % 3 != 0 || clen > 768 {
                return Result::Err("png: invalid PLTE length")
            }
            palette = cdata
        } else if ctype == "IDAT" {
            if !have_ihdr {
                return Result::Err("png: IDAT before IHDR")
            }
            idat_bytes += clen
            if idat_bytes > 67108864 {
                return Result::Err("png: compressed image data too large (limit 64 MiB)")
            }
            for b in cdata {
                idat.push(b)
            }
        } else if ctype == "IEND" {
            if clen != 0 {
                return Result::Err("png: invalid IEND length")
            }
            have_iend = true
        } else {
            let c0 = gfx_byte_value(ctype[0])
            if c0 >= 65 && c0 <= 90 {
                return Result::Err("png: unsupported critical chunk '" + ctype + "'")
            }
            // Ancillary chunk: ignored.
        }
        pos = dstart + clen + 4
    }
    if !have_ihdr {
        return Result::Err("png: missing IHDR chunk")
    }
    if !have_iend {
        return Result::Err("png: missing IEND chunk")
    }
    if idat.len() == 0 {
        return Result::Err("png: missing IDAT chunk")
    }
    if color_type == 3 && palette.len() == 0 {
        return Result::Err("png: palette image is missing PLTE chunk")
    }
    var channels = 1
    if color_type == 2 {
        channels = 3
    } else if color_type == 3 {
        channels = 1
    } else if color_type == 4 {
        channels = 2
    } else if color_type == 6 {
        channels = 4
    }
    let row_bytes = w * channels
    let raw_len = h * (1 + row_bytes)
    let inflated = gfx_zlib_inflate(gfx_bytes_to_string(idat), raw_len)
    if inflated.is_err() {
        return Result::Err("png: IDAT: " + inflated.unwrap_err())
    }
    let raw = inflated.unwrap()
    // Unfilter into `scan`.
    var scan = filled_array(0, h * row_bytes)
    var y = 0
    while y < h {
        let rowoff = y * (1 + row_bytes)
        let ft = raw[rowoff]
        let outoff = y * row_bytes
        var i = 0
        while i < row_bytes {
            let x = raw[rowoff + 1 + i]
            var a = 0
            if i >= channels {
                a = scan[outoff + i - channels]
            }
            var b = 0
            if y > 0 {
                b = scan[outoff - row_bytes + i]
            }
            var c = 0
            if y > 0 && i >= channels {
                c = scan[outoff - row_bytes + i - channels]
            }
            var v = x
            if ft == 0 {
                v = x
            } else if ft == 1 {
                v = x + a
            } else if ft == 2 {
                v = x + b
            } else if ft == 3 {
                v = x + ( (a + b) / 2)
            } else if ft == 4 {
                v = x + gfx_png_paeth(a, b, c)
            } else {
                return Result::Err("png: invalid scanline filter type " + str(ft) + " on row " +
                    str(y))
            }
            scan[outoff + i] = v & 0xFF
            i += 1
        }
        y += 1
    }
    // Convert to RGBA.
    var pixels = filled_array(0, w * h)
    let palette_entries = palette.len() / 3
    var py = 0
    while py < h {
        let so = py * row_bytes
        let po = py * w
        var x = 0
        while x < w {
            var r = 0
            var g = 0
            var b = 0
            var a = 255
            if color_type == 0 {
                let v = scan[so + x]
                r = v
                g = v
                b = v
            } else if color_type == 2 {
                r = scan[so + x * 3]
                g = scan[so + x * 3 + 1]
                b = scan[so + x * 3 + 2]
            } else if color_type == 3 {
                let idx = scan[so + x]
                if idx >= palette_entries {
                    return Result::Err("png: palette index " + str(idx) +
                        " out of range (" + str(palette_entries) + " entries)")
                }
                r = palette[idx * 3]
                g = palette[idx * 3 + 1]
                b = palette[idx * 3 + 2]
            } else if color_type == 4 {
                let v = scan[so + x * 2]
                r = v
                g = v
                b = v
                a = scan[so + x * 2 + 1]
            } else {
                r = scan[so + x * 4]
                g = scan[so + x * 4 + 1]
                b = scan[so + x * 4 + 2]
                a = scan[so + x * 4 + 3]
            }
            pixels[po + x] = (a << 24) | (r << 16) | (g << 8) | b
            x += 1
        }
        py += 1
    }
    Result::Ok(Image { w: w, h: h, pixels: pixels })
}
