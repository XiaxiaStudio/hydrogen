// BMP codec for the Hydrogen gfx library (uncompressed, little-endian).
//
// Encoder:
//   gfx_bmp_encode(img)    24-bit BGR, bottom-up, BI_RGB (alpha dropped)
//   gfx_bmp_encode32(img)  32-bit BGRA, bottom-up, BITMAPV4HEADER + BI_BITFIELDS
//                          with alpha mask (8-bit alpha preserved)
// Decoder: 8-bit palette, 24-bit and 32-bit uncompressed BMPs, bottom-up or
// top-down; 32-bit alpha is read when the header is V4/V5 (>= 108 bytes).
// Rejected with Result::Err: bad magic, truncated headers/pixel data,
// unsupported bit depths (1/2/4/16), RLE/compressed bitmaps, invalid sizes.
import "image.hy"

fn gfx_le16(v: Int) -> Array<Int> {
    [v & 0xFF, (v >> 8) & 0xFF]
}

fn gfx_le32(v: Int) -> Array<Int> {
    [v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF, (v >> 24) & 0xFF]
}

fn gfx_bmp_file_header(pixel_offset: Int, file_size: Int) -> Array<Int> {
    var out: Array<Int> = [0x42, 0x4D] // "BM"
    for b in gfx_le32(file_size) {
        out.push(b)
    }
    for b in gfx_le32(0) {
        out.push(b)
    }
    for b in gfx_le32(pixel_offset) {
        out.push(b)
    }
    out
}

fn gfx_bmp_rows_24(img: Image) -> Array<Int> {
    let stride = ( (img.w * 3 + 3) / 4) * 4
    var out: Array<Int> = []
    var row = img.h - 1
    while row >= 0 {
        let base = row * img.w
        var x = 0
        while x < img.w {
            let p = img.pixels[base + x]
            out.push(p & 0xFF)
            out.push( (p >> 8) & 0xFF)
            out.push( (p >> 16) & 0xFF)
            x += 1
        }
        var pad = stride - img.w * 3
        while pad > 0 {
            out.push(0)
            pad -= 1
        }
        row -= 1
    }
    out
}

// 24-bit BMP bytes (BGR, BI_RGB).  Alpha is dropped.
fn gfx_bmp_encode(img: Image) -> Array<Int> {
    let data = gfx_bmp_rows_24(img)
    let pixel_offset = 14 + 40
    var out = gfx_bmp_file_header(pixel_offset, pixel_offset + data.len())
    var hdr: Array<Int> = []
    for b in gfx_le32(40) {
        hdr.push(b)
    }
    for b in gfx_le32(img.w) {
        hdr.push(b)
    }
    for b in gfx_le32(img.h) {
        hdr.push(b)
    }
    for b in gfx_le16(1) {
        hdr.push(b)
    }
    for b in gfx_le16(24) {
        hdr.push(b)
    }
    for b in gfx_le32(0) {
        hdr.push(b) // BI_RGB
    }
    for b in gfx_le32(data.len()) {
        hdr.push(b)
    }
    for b in gfx_le32(2835) {
        hdr.push(b)
    }
    for b in gfx_le32(2835) {
        hdr.push(b)
    }
    for b in gfx_le32(0) {
        hdr.push(b)
    }
    for b in gfx_le32(0) {
        hdr.push(b)
    }
    for b in hdr {
        out.push(b)
    }
    for b in data {
        out.push(b)
    }
    out
}

// 32-bit BMP bytes (BGRA, BITMAPV4HEADER, BI_BITFIELDS with alpha mask).
fn gfx_bmp_encode32(img: Image) -> Array<Int> {
    let pixel_offset = 14 + 108
    var data: Array<Int> = []
    var row = img.h - 1
    while row >= 0 {
        let base = row * img.w
        var x = 0
        while x < img.w {
            let p = img.pixels[base + x]
            data.push(p & 0xFF)
            data.push( (p >> 8) & 0xFF)
            data.push( (p >> 16) & 0xFF)
            data.push( (p >> 24) & 0xFF)
            x += 1
        }
        row -= 1
    }
    var out = gfx_bmp_file_header(pixel_offset, pixel_offset + data.len())
    var hdr: Array<Int> = []
    for b in gfx_le32(108) {
        hdr.push(b)
    }
    for b in gfx_le32(img.w) {
        hdr.push(b)
    }
    for b in gfx_le32(img.h) {
        hdr.push(b)
    }
    for b in gfx_le16(1) {
        hdr.push(b)
    }
    for b in gfx_le16(32) {
        hdr.push(b)
    }
    for b in gfx_le32(3) {
        hdr.push(b) // BI_BITFIELDS
    }
    for b in gfx_le32(data.len()) {
        hdr.push(b)
    }
    for b in gfx_le32(2835) {
        hdr.push(b)
    }
    for b in gfx_le32(2835) {
        hdr.push(b)
    }
    for b in gfx_le32(0) {
        hdr.push(b)
    }
    for b in gfx_le32(0) {
        hdr.push(b)
    }
    for b in gfx_le32(0x00FF0000) {
        hdr.push(b) // red mask
    }
    for b in gfx_le32(0x0000FF00) {
        hdr.push(b) // green mask
    }
    for b in gfx_le32(0x000000FF) {
        hdr.push(b) // blue mask
    }
    for b in gfx_le32(0xFF000000) {
        hdr.push(b) // alpha mask
    }
    for b in gfx_le32(0x73524742) {
        hdr.push(b) // 'sRGB'
    }
    var zeros = 0
    while zeros < 48 {
        hdr.push(0) // CIEXYZTRIPLE endpoints + gamma
        zeros += 1
    }
    for b in hdr {
        out.push(b)
    }
    for b in data {
        out.push(b)
    }
    out
}

fn gfx_bmp_u16(data: String, pos: Int) -> Int {
    gfx_byte_value(data[pos]) | (gfx_byte_value(data[pos + 1]) << 8)
}

fn gfx_bmp_u32(data: String, pos: Int) -> Int {
    gfx_byte_value(data[pos]) | (gfx_byte_value(data[pos + 1]) << 8) |
        (gfx_byte_value(data[pos + 2]) << 16) | (gfx_byte_value(data[pos + 3]) << 24)
}

// Decode an uncompressed BMP file from its bytes.
fn gfx_bmp_decode(data: String) -> Result<Image, String> {
    let len = data.len()
    if len < 14 {
        return Result::Err("bmp: truncated file header")
    }
    if gfx_byte_value(data[0]) != 0x42 || gfx_byte_value(data[1]) != 0x4D {
        return Result::Err("bmp: bad signature (not a BMP file)")
    }
    let pixel_offset = gfx_bmp_u32(data, 10)
    if pixel_offset < 14 || pixel_offset > len {
        return Result::Err("bmp: invalid pixel data offset")
    }
    if pixel_offset < 54 {
        return Result::Err("bmp: invalid pixel data offset (inside header)")
    }
    let hdr_size = gfx_bmp_u32(data, 14)
    if hdr_size < 40 || 14 + hdr_size > len || 14 + hdr_size > pixel_offset {
        return Result::Err("bmp: invalid DIB header size")
    }
    let w = gfx_bmp_u32(data, 18)
    let raw_h = gfx_bmp_u32(data, 22)
    let top_down = raw_h >= 0x80000000
    var h = raw_h
    if top_down {
        h = 0x100000000 - raw_h
    }
    if w <= 0 || h <= 0 || w > 0x7FFFFFFF || h > 0x7FFFFFFF {
        return Result::Err("bmp: invalid dimensions")
    }
    if w > GFX_MAX_IMAGE_DIM || h > GFX_MAX_IMAGE_DIM || w * h > GFX_MAX_IMAGE_PIXELS {
        return Result::Err("bmp: image too large (limit " + str(GFX_MAX_IMAGE_DIM) +
            " per side, " + str(GFX_MAX_IMAGE_PIXELS) + " pixels)")
    }
    let planes = gfx_bmp_u16(data, 26)
    if planes != 1 {
        return Result::Err("bmp: invalid plane count " + str(planes))
    }
    let bpp = gfx_bmp_u16(data, 28)
    if bpp != 8 && bpp != 24 && bpp != 32 {
        return Result::Err("bmp: unsupported bits per pixel " + str(bpp) +
            " (8, 24 and 32 are supported)")
    }
    let compression = gfx_bmp_u32(data, 30)
    if compression != 0 && compression != 3 {
        return Result::Err("bmp: unsupported compression " + str(compression) +
            " (uncompressed BMP only)")
    }
    if compression == 3 && bpp != 32 {
        return Result::Err("bmp: BI_BITFIELDS is only supported for 32-bit BMPs")
    }
    // Palette (8-bit only).
    var palette: Array<Int> = []
    if bpp == 8 {
        var clr_used = gfx_bmp_u32(data, 46)
        if clr_used == 0 {
            clr_used = 256
        }
        if clr_used > 256 {
            return Result::Err("bmp: invalid palette size")
        }
        let pal_start = 14 + hdr_size
        if pal_start + clr_used * 4 > pixel_offset || pal_start + clr_used * 4 > len {
            return Result::Err("bmp: truncated palette")
        }
        var i = 0
        while i < clr_used {
            let o = pal_start + i * 4
            let b = gfx_byte_value(data[o])
            let g = gfx_byte_value(data[o + 1])
            let r = gfx_byte_value(data[o + 2])
            palette.push(0xFF000000 | (r << 16) | (g << 8) | b)
            i += 1
        }
    }
    let row_bits = w * bpp
    let stride = ( (row_bits + 31) / 32) * 4
    let need = stride * h
    if pixel_offset + need > len {
        return Result::Err("bmp: truncated pixel data (need " + str(need) + " bytes at offset " +
            str(pixel_offset) + ", file is " + str(len) + ")")
    }
    let use_alpha = bpp == 32 && hdr_size >= 108
    var pixels = filled_array(0, w * h)
    var y = 0
    while y < h {
        let src_row = if top_down { y } else { h - 1 - y }
        let ro = pixel_offset + src_row * stride
        let po = y * w
        var x = 0
        while x < w {
            var color = 0
            if bpp == 8 {
                let idx = gfx_byte_value(data[ro + x])
                if idx >= palette.len() {
                    return Result::Err("bmp: palette index " + str(idx) + " out of range")
                }
                color = palette[idx]
            } else if bpp == 24 {
                let o = ro + x * 3
                let b = gfx_byte_value(data[o])
                let g = gfx_byte_value(data[o + 1])
                let r = gfx_byte_value(data[o + 2])
                color = 0xFF000000 | (r << 16) | (g << 8) | b
            } else {
                let o = ro + x * 4
                let b = gfx_byte_value(data[o])
                let g = gfx_byte_value(data[o + 1])
                let r = gfx_byte_value(data[o + 2])
                var a = 255
                if use_alpha {
                    a = gfx_byte_value(data[o + 3])
                }
                color = (a << 24) | (r << 16) | (g << 8) | b
            }
            pixels[po + x] = color
            x += 1
        }
        y += 1
    }
    Result::Ok(Image { w: w, h: h, pixels: pixels })
}
