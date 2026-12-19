// Deterministic golden test for gfx codecs: CRC/Adler, zlib, PNG, BMP, WAV, PPM.
import "../../stdlib/gfx/gfx.hy"

fn bytes_ascii(s: String) -> Array<Int> {
    var out: Array<Int> = []
    var i = 0
    while i < s.len() {
        out.push(gfx_byte_value(s[i]))
        i += 1
    }
    out
}

fn le16(v: Int) -> Array<Int> {
    [v & 0xFF, (v >> 8) & 0xFF]
}

fn le32(v: Int) -> Array<Int> {
    [v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF, (v >> 24) & 0xFF]
}

fn pattern_img() -> Image {
    var px: Array<Int> = []
    var y = 0
    while y < 5 {
        var x = 0
        while x < 7 {
            let r = (x * 31 + y * 7) & 0xFF
            let g = (y * 41 + x * 3) & 0xFF
            let b = (x * y * 11) & 0xFF
            let a = if (x + y) % 3 == 0 { 96 } else { 255 }
            px.push(gfx_rgba(r, g, b, a))
            x += 1
        }
        y += 1
    }
    Image { w: 7, h: 5, pixels: px }
}

fn wav_build_raw(chs: Int, rate: Int, samples: Array<Int>, fmt: Int, bits: Int) -> String {
    var data: Array<Int> = []
    for s in samples {
        let v = s & 0xFFFF
        data.push(v & 0xFF)
        data.push( (v >> 8) & 0xFF)
    }
    let align = chs * (bits / 8)
    var out: Array<Int> = []
    for b in bytes_ascii("RIFF") {
        out.push(b)
    }
    for b in le32(36 + data.len()) {
        out.push(b)
    }
    for b in bytes_ascii("WAVEfmt ") {
        out.push(b)
    }
    for b in le32(16) {
        out.push(b)
    }
    for b in le16(fmt) {
        out.push(b)
    }
    for b in le16(chs) {
        out.push(b)
    }
    for b in le32(rate) {
        out.push(b)
    }
    for b in le32(rate * align) {
        out.push(b)
    }
    for b in le16(align) {
        out.push(b)
    }
    for b in le16(bits) {
        out.push(b)
    }
    for b in bytes_ascii("data") {
        out.push(b)
    }
    for b in le32(data.len()) {
        out.push(b)
    }
    for b in data {
        out.push(b)
    }
    gfx_bytes_to_string(out)
}

fn bmp16_header_only() -> String {
    var out: Array<Int> = []
    for b in bytes_ascii("BM") {
        out.push(b)
    }
    for b in le32(54 + 32) {
        out.push(b)
    }
    for b in le32(0) {
        out.push(b)
    }
    for b in le32(54) {
        out.push(b)
    }
    for b in le32(40) {
        out.push(b)
    }
    for b in le32(4) {
        out.push(b)
    }
    for b in le32(4) {
        out.push(b)
    }
    for b in le16(1) {
        out.push(b)
    }
    for b in le16(16) {
        out.push(b)
    }
    for b in le32(0) {
        out.push(b)
    }
    var pad = 0
    while pad < 20 {
        out.push(0)
        pad += 1
    }
    while out.len() < 54 + 32 {
        out.push(0)
    }
    gfx_bytes_to_string(out)
}

fn zlib_roundtrip(label: String, payload: Array<Int>) -> Unit {
    let comp = gfx_zlib_compress_stored(payload)
    let text = gfx_bytes_to_string(comp)
    match gfx_zlib_inflate(text, payload.len()) {
        Result::Ok(back) => {
            let first = if back.len() > 0 { back[0] } else {-1 }
            let last = if back.len() > 0 { back[back.len() - 1] } else {-1 }
            println("zlib {}: payload={} comp={} eq={} first={} last={} crc={} adler={}", label,
                payload.len(), comp.len(), back == payload, first, last, gfx_crc32(payload),
                gfx_adler32(payload))
        }
        Result::Err(e) => println("zlib {}: err {}", label, e),
    }
}

fn main() {
    // --- CRC-32 / Adler-32 known vectors -------------------------------------
    let check = bytes_ascii("123456789")
    let empty: Array<Int> = []
    println("crc32(123456789)={} empty={} adler(Wikipedia)={} adler_empty={}", gfx_crc32(check),
        gfx_crc32(empty), gfx_adler32(bytes_ascii("Wikipedia")), gfx_adler32(empty))
    println("crc32_parts={}", gfx_crc32_parts(bytes_ascii("1234"), bytes_ascii("56789")))

    // --- zlib stored compressor + inflate ------------------------------------
    let p0: Array<Int> = []
    let p1 = [42]
    let p5 = [1, 2, 3, 4, 5]
    var p300: Array<Int> = []
    for i in 0..300 {
        p300.push( (i * 7 + i / 3) & 0xFF)
    }
    var p70000: Array<Int> = []
    for i in 0..70000 {
        p70000.push( (i * 13 + i / 97) & 0xFF)
    }
    zlib_roundtrip("0", p0)
    zlib_roundtrip("1", p1)
    zlib_roundtrip("5", p5)
    zlib_roundtrip("300", p300)
    zlib_roundtrip("70000", p70000)

    let comp300 = gfx_bytes_to_string(gfx_zlib_compress_stored(p300))
    let n300 = comp300.len()
    // Flip the last byte (Adler-32 trailer).
    let bad_adler = comp300.slice(0, n300 - 1) + (if comp300[n300 - 1] == "A" { "B" } else { "A" })
    match gfx_zlib_inflate(bad_adler, 300) {
        Result::Ok(_) => println("zlib bad adler: unexpectedly ok"),
        Result::Err(e) => println("zlib bad adler: {}", e),
    }
    match gfx_zlib_inflate(comp300.slice(0, n300 - 5), 300) {
        Result::Ok(_) => println("zlib truncated: unexpectedly ok"),
        Result::Err(e) => println("zlib truncated: {}", e),
    }
    match gfx_zlib_inflate(comp300, 299) {
        Result::Ok(_) => println("zlib bad len: unexpectedly ok"),
        Result::Err(e) => println("zlib bad len: {}", e),
    }
    match gfx_zlib_inflate("abc", 10) {
        Result::Ok(_) => println("zlib short: unexpectedly ok"),
        Result::Err(e) => println("zlib short: {}", e),
    }
    let bad_hdr = (if comp300[0] == "A" { "B" } else { "A" }) + comp300.slice(1, n300)
    match gfx_zlib_inflate(bad_hdr, 300) {
        Result::Ok(_) => println("zlib bad hdr: unexpectedly ok"),
        Result::Err(e) => println("zlib bad hdr: {}", e),
    }

    // --- PNG encode/decode ---------------------------------------------------
    let img = pattern_img()
    println("img: hash={}", gfx_hex64(gfx_image_hash(img)))
    let png = gfx_png_encode(img)
    let png_s = gfx_bytes_to_string(png)
    println("png encode: bytes={} sig_ok={}", png.len(),
        png_s.slice(0, 8) == "\x89PNG\r\n\x1a\n")
    match gfx_png_decode(png_s) {
        Result::Ok(back) => println("png decode: {}x{} hash={} eq={}", back.w, back.h,
            gfx_hex64(gfx_image_hash(back)), gfx_image_hash(back) == gfx_image_hash(img)),
        Result::Err(e) => println("png decode: err {}", e),
    }
    let png_rgb = gfx_png_encode_rgb(img)
    match gfx_png_decode(gfx_bytes_to_string(png_rgb)) {
        Result::Ok(back) => println("png rgb decode: {}x{} bytes={} hash={}", back.w, back.h,
            png_rgb.len(), gfx_hex64(gfx_image_hash(back))),
        Result::Err(e) => println("png rgb decode: err {}", e),
    }
    // Corruptions.
    match gfx_png_decode("not a png") {
        Result::Ok(_) => println("png bad sig: unexpectedly ok"),
        Result::Err(e) => println("png bad sig: {}", e),
    }
    let half = png_s.len() / 2
    match gfx_png_decode(png_s.slice(0, half)) {
        Result::Ok(_) => println("png truncated: unexpectedly ok"),
        Result::Err(e) => println("png truncated: {}", e),
    }
    let flip_pos = 41
    let orig = png_s[flip_pos]
    let flip = if orig == "A" { "B" } else { "A" }
    let bad_idat = png_s.slice(0, flip_pos) + flip + png_s.slice(flip_pos + 1, png_s.len())
    match gfx_png_decode(bad_idat) {
        Result::Ok(_) => println("png bad crc: unexpectedly ok"),
        Result::Err(e) => println("png bad crc: {}", e),
    }
    match gfx_png_decode(png_s.slice(0, png_s.len() - 12)) {
        Result::Ok(_) => println("png no iend: unexpectedly ok"),
        Result::Err(e) => println("png no iend: {}", e),
    }

    // --- BMP encode/decode ---------------------------------------------------
    let bmp24 = gfx_bmp_encode(img)
    match gfx_bmp_decode(gfx_bytes_to_string(bmp24)) {
        Result::Ok(back) => println("bmp24 decode: {}x{} bytes={} hash={}", back.w, back.h,
            bmp24.len(), gfx_hex64(gfx_image_hash(back))),
        Result::Err(e) => println("bmp24 decode: err {}", e),
    }
    let bmp32 = gfx_bmp_encode32(img)
    match gfx_bmp_decode(gfx_bytes_to_string(bmp32)) {
        Result::Ok(back) => println("bmp32 decode: {}x{} bytes={} hash={} eq={}", back.w, back.h,
            bmp32.len(), gfx_hex64(gfx_image_hash(back)),
            gfx_image_hash(back) == gfx_image_hash(img)),
        Result::Err(e) => println("bmp32 decode: err {}", e),
    }
    let bmp_s = gfx_bytes_to_string(bmp24)
    match gfx_bmp_decode("XX" + bmp_s.slice(2, bmp_s.len())) {
        Result::Ok(_) => println("bmp bad sig: unexpectedly ok"),
        Result::Err(e) => println("bmp bad sig: {}", e),
    }
    match gfx_bmp_decode(bmp_s.slice(0, bmp_s.len() / 2)) {
        Result::Ok(_) => println("bmp truncated: unexpectedly ok"),
        Result::Err(e) => println("bmp truncated: {}", e),
    }
    match gfx_bmp_decode(bmp16_header_only()) {
        Result::Ok(_) => println("bmp16: unexpectedly ok"),
        Result::Err(e) => println("bmp16: {}", e),
    }
    match gfx_bmp_decode("") {
        Result::Ok(_) => println("bmp empty: unexpectedly ok"),
        Result::Err(e) => println("bmp empty: {}", e),
    }

    // --- WAV decode ----------------------------------------------------------
    let mono = [0, 100,-100, 32767,-32768, 1234,-1234, 0]
    let wav_m = wav_build_raw(1, 44100, mono, 1, 16)
    match gfx_wav_decode(wav_m) {
        Result::Ok(w) => {
            var sum = 0
            for s in w.samples {
                sum = sum * 131 + s
            }
            println("wav mono: rate={} ch={} bits={} n={} frames={} first={} last={} sum={}",
                w.sample_rate, w.channels, w.bits, w.samples.len(), gfx_wav_frames(w),
                w.samples[0], w.samples[w.samples.len() - 1], sum)
        }
        Result::Err(e) => println("wav mono: err {}", e),
    }
    let stereo = [1,-1, 200,-200, 32767,-32768]
    match gfx_wav_decode(wav_build_raw(2, 48000, stereo, 1, 16)) {
        Result::Ok(w) => {
            println("wav stereo: rate={} ch={} n={} frames={} l0={} r2={}", w.sample_rate,
                w.channels, w.samples.len(), gfx_wav_frames(w), w.samples[0], w.samples[5])
            let floats = gfx_wav_to_floats(w)
            println("wav floats: n={} f0_neg={} f4_pos={}", floats.len(), floats[1] < 0.0,
                floats[4] > 0.9)
        }
        Result::Err(e) => println("wav stereo: err {}", e),
    }
    match gfx_wav_decode("RIFX" + wav_m.slice(4, wav_m.len())) {
        Result::Ok(_) => println("wav bad sig: unexpectedly ok"),
        Result::Err(e) => println("wav bad sig: {}", e),
    }
    match gfx_wav_decode(wav_m.slice(0, wav_m.len() - 4)) {
        Result::Ok(_) => println("wav truncated: unexpectedly ok"),
        Result::Err(e) => println("wav truncated: {}", e),
    }
    match gfx_wav_decode(wav_build_raw(1, 44100, [0, 0], 1, 8)) {
        Result::Ok(_) => println("wav 8bit: unexpectedly ok"),
        Result::Err(e) => println("wav 8bit: {}", e),
    }
    match gfx_wav_decode(wav_build_raw(1, 44100, [0, 0], 3, 16)) {
        Result::Ok(_) => println("wav float: unexpectedly ok"),
        Result::Err(e) => println("wav float: {}", e),
    }
    match gfx_wav_decode(wav_build_raw(3, 44100, [0, 0, 0], 1, 16)) {
        Result::Ok(_) => println("wav 3ch: unexpectedly ok"),
        Result::Err(e) => println("wav 3ch: {}", e),
    }

    // --- PPM + format sniffing ----------------------------------------------
    let ppm = gfx_ppm_encode(img)
    println("ppm: bytes={}", ppm.len())
    let hdr = gfx_bytes_to_string(ppm.slice(0, 11))
    println("ppm header bytes: {} {} {} {} {} {} {} {} {} {} {}", gfx_byte_value(hdr[0]),
        gfx_byte_value(hdr[1]), gfx_byte_value(hdr[2]), gfx_byte_value(hdr[3]),
        gfx_byte_value(hdr[4]), gfx_byte_value(hdr[5]), gfx_byte_value(hdr[6]),
        gfx_byte_value(hdr[7]), gfx_byte_value(hdr[8]), gfx_byte_value(hdr[9]),
        gfx_byte_value(hdr[10]))
    match gfx_decode_image(png_s) {
        Result::Ok(im) => println("sniff png: hash={}", gfx_hex64(gfx_image_hash(im))),
        Result::Err(e) => println("sniff png: err {}", e),
    }
    match gfx_decode_image(bmp_s) {
        Result::Ok(im) => println("sniff bmp: hash={}", gfx_hex64(gfx_image_hash(im))),
        Result::Err(e) => println("sniff bmp: err {}", e),
    }
    match gfx_decode_image("GIF89a") {
        Result::Ok(_) => println("sniff unknown: unexpectedly ok"),
        Result::Err(e) => println("sniff unknown: {}", e),
    }
}
