// Immutable RGBA8888 image value for the Hydrogen gfx library.
import "color.hy"
//
// An Image is `w` x `h` pixels stored row-major, top-left first, each pixel an
// Int holding 0xAARRGGBB (straight alpha, see color.hy).  Images are values:
// operations return new Image values.  Decoders live in png.hy / bmp.hy and
// the load helpers live in assets.hy.

const GFX_MAX_IMAGE_DIM: Int = 4096
const GFX_MAX_IMAGE_PIXELS: Int = 4194304

struct Image {
    w: Int,
    h: Int,
    pixels: Array<Int>,
}

// Create a `w` x `h` image filled with `fill` (0xAARRGGBB).  Panics when the
// dimensions are outside the library limits (0 < w,h <= 4096, w*h <= 4194304).
fn gfx_image_new(w: Int, h: Int, fill: Int) -> Image {
    if w <= 0 || h <= 0 {
        panic("gfx_image_new: dimensions must be positive")
    }
    if w > GFX_MAX_IMAGE_DIM || h > GFX_MAX_IMAGE_DIM || w * h > GFX_MAX_IMAGE_PIXELS {
        panic("gfx_image_new: image exceeds size limits (4096 per side, 4194304 pixels)")
    }
    Image { w: w, h: h, pixels: filled_array(fill, w * h) }
}

// Create a `w` x `h` transparent black image (all pixels 0x00000000).
fn gfx_image_transparent(w: Int, h: Int) -> Image {
    gfx_image_new(w, h, GFX_TRANSPARENT)
}

// True when (x, y) lies inside the image.
fn gfx_image_in_bounds(img: Image, x: Int, y: Int) -> Bool {
    x >= 0 && y >= 0 && x < img.w && y < img.h
}

// Pixel at (x, y); out-of-bounds coordinates return transparent black.
fn gfx_image_pixel(img: Image, x: Int, y: Int) -> Int {
    if x < 0 || y < 0 || x >= img.w || y >= img.h {
        return 0
    }
    img.pixels[y * img.w + x]
}

// Copy of `img` with pixel (x, y) replaced (out-of-bounds is a no-op copy).
fn gfx_image_with_pixel(img: Image, x: Int, y: Int, color: Int) -> Image {
    if x < 0 || y < 0 || x >= img.w || y >= img.h {
        return Image { w: img.w, h: img.h, pixels: img.pixels.slice(0, img.w * img.h) }
    }
    var px = img.pixels.slice(0, img.w * img.h)
    px[y * img.w + x] = color
    Image { w: img.w, h: img.h, pixels: px }
}

// FNV-1a style 64-bit hash of dimensions and pixel colors (deterministic,
// non-negative so it prints cleanly).  Used by tests and frame checkpoints.
fn gfx_hash_pixels(w: Int, h: Int, pixels: Array<Int>) -> Int {
    var v = 1469598103934665603
    v = (v ^ w) * 1099511628211
    v = (v ^ h) * 1099511628211
    for p in pixels {
        v = (v ^ (p & 0xFFFFFFFF)) * 1099511628211
    }
    v & 0x7FFFFFFFFFFFFFFF
}

// Hash of the image dimensions and pixels.
fn gfx_image_hash(img: Image) -> Int {
    gfx_hash_pixels(img.w, img.h, img.pixels)
}
