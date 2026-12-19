// Asset loading/saving helpers for the Hydrogen gfx library (pure H).
//
//   gfx_load_image(path)   -> Result<Image, String>   (PNG or BMP by magic bytes)
//   gfx_decode_image(data) -> Result<Image, String>
//   gfx_load_png(path) / gfx_load_bmp(path)
//   gfx_load_wav(path)     -> Result<Wav, String>
//   gfx_save_png(path, img) / gfx_save_bmp(path, img) / gfx_save_ppm(path, img)
//   gfx_save_canvas_*      convenience wrappers for Canvas
import "image.hy"
import "png.hy"
import "bmp.hy"
import "wav.hy"
import "canvas.hy"
import "bytes.hy"

// Decode an image from bytes, sniffing PNG / BMP by signature.
fn gfx_decode_image(data: String) -> Result<Image, String> {
    if data.len() >= 8 && data.slice(0, 8) == "\x89PNG\r\n\x1a\n" {
        return gfx_png_decode(data)
    }
    if data.len() >= 2 && data.slice(0, 2) == "BM" {
        return gfx_bmp_decode(data)
    }
    Result::Err("image: unsupported or unknown image format (PNG and BMP are supported)")
}

// Load a PNG or BMP image file.
fn gfx_load_image(path: String) -> Result<Image, String> {
    match read_file(path) {
        Result::Ok(data) => match gfx_decode_image(data) {
            Result::Ok(img) => Result::Ok(img),
            Result::Err(e) => Result::Err(path + ": " + e),
        },
        Result::Err(e) => Result::Err("cannot read image '" + path + "': " + e),
    }
}

fn gfx_load_png(path: String) -> Result<Image, String> {
    match read_file(path) {
        Result::Ok(data) => match gfx_png_decode(data) {
            Result::Ok(img) => Result::Ok(img),
            Result::Err(e) => Result::Err(path + ": " + e),
        },
        Result::Err(e) => Result::Err("cannot read image '" + path + "': " + e),
    }
}

fn gfx_load_bmp(path: String) -> Result<Image, String> {
    match read_file(path) {
        Result::Ok(data) => match gfx_bmp_decode(data) {
            Result::Ok(img) => Result::Ok(img),
            Result::Err(e) => Result::Err(path + ": " + e),
        },
        Result::Err(e) => Result::Err("cannot read image '" + path + "': " + e),
    }
}

// Load a PCM16 WAV file (mono/stereo).
fn gfx_load_wav(path: String) -> Result<Wav, String> {
    match read_file(path) {
        Result::Ok(data) => match gfx_wav_decode(data) {
            Result::Ok(w) => Result::Ok(w),
            Result::Err(e) => Result::Err(path + ": " + e),
        },
        Result::Err(e) => Result::Err("cannot read wav '" + path + "': " + e),
    }
}

// Save an Image as PNG (RGBA); returns the number of bytes written.
fn gfx_save_png(path: String, img: Image) -> Result<Int, String> {
    let bytes = gfx_png_encode(img)
    match write_file(path, gfx_bytes_to_string(bytes)) {
        Result::Ok(_) => Result::Ok(bytes.len()),
        Result::Err(e) => Result::Err("save_png: " + e),
    }
}

fn gfx_save_bmp(path: String, img: Image) -> Result<Int, String> {
    let bytes = gfx_bmp_encode(img)
    match write_file(path, gfx_bytes_to_string(bytes)) {
        Result::Ok(_) => Result::Ok(bytes.len()),
        Result::Err(e) => Result::Err("save_bmp: " + e),
    }
}

fn gfx_save_ppm(path: String, img: Image) -> Result<Int, String> {
    let bytes = gfx_ppm_encode(img)
    match write_file(path, gfx_bytes_to_string(bytes)) {
        Result::Ok(_) => Result::Ok(bytes.len()),
        Result::Err(e) => Result::Err("save_ppm: " + e),
    }
}
