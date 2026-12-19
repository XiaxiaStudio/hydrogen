// Asset codec roundtrip test for the Hydrogen gfx library.
// Usage: hydrogen run tests/games/game_assets.hy --include ... --link X11 -- <asset_dir> <out_dir>
// (x11 flags not needed by this file; tests/games/run_game_tests.py invokes it
// as a pure program without FFI flags.)
// Prints deterministic lines used by tests/games/run_game_tests.py (golden:
// tests/games/game_assets.out).  Only basenames and hashes are printed.
import "../../stdlib/gfx/gfx.hy"

fn t_decode_image(dir: String, name: String) -> Unit {
    match read_file(dir + "/" + name) {
        Result::Ok(data) => match gfx_decode_image(data) {
            Result::Ok(img) => println("{}: {}x{} hash={}", name, img.w, img.h,
                gfx_hex64(gfx_image_hash(img))),
            Result::Err(e) => println("{}: err {}", name, e),
        },
        Result::Err(e) => println("{}: read err {}", name, e),
    }
}

fn t_decode_wav(dir: String, name: String) -> Unit {
    match read_file(dir + "/" + name) {
        Result::Ok(data) => match gfx_wav_decode(data) {
            Result::Ok(w) => {
                var sum = 0
                for s in w.samples {
                    sum = (sum * 31 + s) & 0x7FFFFFFFFFFFFFFF
                }
                var minv = w.samples[0]
                var maxv = w.samples[0]
                for s2 in w.samples {
                    if s2 < minv {
                        minv = s2
                    }
                    if s2 > maxv {
                        maxv = s2
                    }
                }
                println("{}: rate={} ch={} bits={} samples={} frames={} min={} max={} sum={}", name,
                    w.sample_rate, w.channels, w.bits, w.samples.len(), gfx_wav_frames(w), minv, maxv,
                    sum)
            }
            Result::Err(e) => println("{}: err {}", name, e),
        },
        Result::Err(e) => println("{}: read err {}", name, e),
    }
}

fn t_roundtrip(img: Image, out_dir: String) -> Unit {
    // In-memory PNG roundtrip (RGBA).
    let png = gfx_png_encode(img)
    match gfx_png_decode(gfx_bytes_to_string(png)) {
        Result::Ok(back) => println("rt png: bytes={} hash={} eq={}", png.len(),
            gfx_hex64(gfx_image_hash(back)), gfx_image_hash(back) == gfx_image_hash(img)),
        Result::Err(e) => println("rt png: err {}", e),
    }
    // In-memory RGB PNG roundtrip (alpha dropped).
    let rgb = gfx_png_encode_rgb(img)
    match gfx_png_decode(gfx_bytes_to_string(rgb)) {
        Result::Ok(back2) => println("rt png_rgb: bytes={} hash={}", rgb.len(),
            gfx_hex64(gfx_image_hash(back2))),
        Result::Err(e) => println("rt png_rgb: err {}", e),
    }
    // 24-bit BMP roundtrip (alpha dropped).
    let bmp = gfx_bmp_encode(img)
    match gfx_bmp_decode(gfx_bytes_to_string(bmp)) {
        Result::Ok(back3) => println("rt bmp24: bytes={} hash={}", bmp.len(),
            gfx_hex64(gfx_image_hash(back3))),
        Result::Err(e) => println("rt bmp24: err {}", e),
    }
    // 32-bit BMP roundtrip (alpha preserved).
    let bmp32 = gfx_bmp_encode32(img)
    match gfx_bmp_decode(gfx_bytes_to_string(bmp32)) {
        Result::Ok(back4) => println("rt bmp32: bytes={} hash={} eq={}", bmp32.len(),
            gfx_hex64(gfx_image_hash(back4)), gfx_image_hash(back4) == gfx_image_hash(img)),
        Result::Err(e) => println("rt bmp32: err {}", e),
    }
    // PPM (header + RGB bytes; no decoder in the library).
    let ppm = gfx_ppm_encode(img)
    println("rt ppm: bytes={} header_ok={}", ppm.len(),
        gfx_bytes_to_string(ppm.slice(0, 11)) == "P6\n16 12\n25")
    // File roundtrips via assets helpers.
    match gfx_save_png(out_dir + "/rt.png", img) {
        Result::Ok(n) => match gfx_load_png(out_dir + "/rt.png") {
            Result::Ok(back) => println("file png: bytes={} hash={} eq={}", n,
                gfx_hex64(gfx_image_hash(back)), gfx_image_hash(back) == gfx_image_hash(img)),
            Result::Err(e) => println("file png: load err {}", e),
        },
        Result::Err(e) => println("file png: save err {}", e),
    }
    match gfx_save_bmp(out_dir + "/rt.bmp", img) {
        Result::Ok(n) => match gfx_load_bmp(out_dir + "/rt.bmp") {
            Result::Ok(back) => println("file bmp: bytes={} hash={}", n,
                gfx_hex64(gfx_image_hash(back))),
            Result::Err(e) => println("file bmp: load err {}", e),
        },
        Result::Err(e) => println("file bmp: save err {}", e),
    }
    match gfx_save_ppm(out_dir + "/rt.ppm", img) {
        Result::Ok(n) => println("file ppm: bytes={}", n),
        Result::Err(e) => println("file ppm: save err {}", e),
    }
}

fn main() -> Int {
    let argv = args()
    if argv.len() < 3 {
        println("usage: game_assets.hy <asset_dir> <out_dir>")
        return 2
    }
    let dir = argv[1]
    let out_dir = argv[2]
    let image_names = [
        "png_rgba.png",
        "png_rgba_stored.png",
        "png_rgba_split.png",
        "png_rgb.png",
        "png_rgb_fixed.png",
        "png_gray.png",
        "png_la.png",
        "png_palette.png",
        "bmp24.bmp",
        "bmp24_topdown.bmp",
        "bmp32.bmp",
        "bmp8.bmp",
        "bad_png_sig.png",
        "trunc_png.png",
        "bad_png_crc.png",
        "png_16bit.png",
        "png_interlaced.png",
        "bad_bmp_sig.bmp",
        "trunc_bmp.bmp",
        "bmp16.bmp",
        "bmp_rle.bmp",
        "empty.bin",
    ]
    for n in image_names {
        t_decode_image(dir, n)
    }
    let wav_names = ["wav_mono.wav", "wav_stereo.wav", "bad_wav_sig.wav", "trunc_wav.wav",
        "wav_8bit.wav", "wav_float.wav"]
    for n in wav_names {
        t_decode_wav(dir, n)
    }
    // Roundtrip the canonical RGBA asset.
    match gfx_load_image(dir + "/png_rgba.png") {
        Result::Ok(img) => {
            println("loaded png_rgba hash={}", gfx_hex64(gfx_image_hash(img)))
            t_roundtrip(img, out_dir)
        }
        Result::Err(e) => println("load png_rgba err {}", e),
    }
    // BMP load through gfx_load_image (format sniffing).
    match gfx_load_image(dir + "/bmp24.bmp") {
        Result::Ok(img) => println("loaded bmp24 hash={}", gfx_hex64(gfx_image_hash(img))),
        Result::Err(e) => println("load bmp24 err {}", e),
    }
    // hash/color helpers on a tiny in-memory image.
    let tiny = gfx_image_new(2, 2, gfx_rgba(255, 0, 0, 128))
    let tiny2 = gfx_image_with_pixel(tiny, 1, 1, GFX_BLUE)
    println("tiny hash={} p(1,1)={} oob={}", gfx_hex64(gfx_image_hash(tiny2)), tiny2.pixels[3],
        gfx_image_pixel(tiny2, 5, 5))
    0
}
