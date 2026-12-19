// 2D software canvas, retained draw-command list and rasterizer.
//
// Pixels are RGBA8888 stored as 0xAARRGGBB Ints, row-major, top-left first.
//
// Two ways to draw:
//   1. `Canvas` values (immutable): each op returns a new Canvas whose pixel
//      buffer is a copy of the previous one (value semantics; see GAME_DEV.md
//      "Performance notes").  Handy for tools, tests and small images.
//   2. `GfxCmd` lists: build `var cmds: Array<GfxCmd> = []`, push command values
//      from the `gfx_*` builders, then call `gfx_render(w, h, bg, cmds, images)`
//      once per frame (headless) or replay them with x11/hl backends.  This is
//      the recommended path for games: one framebuffer allocation per frame.
//
// Alpha: colors may carry alpha < 255; drawing blends them over the existing
// (opaque) destination with source-over (`gfx_blend_over`).  A freshly created
// canvas should use an opaque background color.
import "color.hy"
import "image.hy"
import "font.hy"
import "bytes.hy"
import "png.hy"
import "bmp.hy"

// Draw command.  Image indices refer to the `images` array passed to the renderer.
enum GfxCmd {
    Clear(Int),
    FillRect(Int, Int, Int, Int, Int),
    DrawRect(Int, Int, Int, Int, Int),
    DrawLine(Int, Int, Int, Int, Int),
    DrawPixel(Int, Int, Int),
    Blit(Int, Int, Int, Int, Int, Int, Int),
    BlitScaled(Int, Int, Int, Int, Int, Int, Int, Int, Int),
    Text(Int, Int, String, Int, Int),
    SetClip(Int, Int, Int, Int),
    ResetClip,
}

// Command builders (cheap pure functions; push the result into a command list).
fn gfx_clear(color: Int) -> GfxCmd {
    GfxCmd::Clear(color)
}

fn gfx_fill_rect(x: Int, y: Int, w: Int, h: Int, color: Int) -> GfxCmd {
    GfxCmd::FillRect(x, y, w, h, color)
}

fn gfx_draw_rect(x: Int, y: Int, w: Int, h: Int, color: Int) -> GfxCmd {
    GfxCmd::DrawRect(x, y, w, h, color)
}

fn gfx_draw_line(x0: Int, y0: Int, x1: Int, y1: Int, color: Int) -> GfxCmd {
    GfxCmd::DrawLine(x0, y0, x1, y1, color)
}

fn gfx_draw_pixel(x: Int, y: Int, color: Int) -> GfxCmd {
    GfxCmd::DrawPixel(x, y, color)
}

fn gfx_blit(img: Int, sx: Int, sy: Int, sw: Int, sh: Int, dx: Int, dy: Int) -> GfxCmd {
    GfxCmd::Blit(img, sx, sy, sw, sh, dx, dy)
}

fn gfx_blit_scaled(
    img: Int, sx: Int, sy: Int, sw: Int, sh: Int, dx: Int, dy: Int, dw: Int, dh: Int,
) -> GfxCmd {
    GfxCmd::BlitScaled(img, sx, sy, sw, sh, dx, dy, dw, dh)
}

fn gfx_text(x: Int, y: Int, text: String, color: Int, scale: Int) -> GfxCmd {
    GfxCmd::Text(x, y, text, color, scale)
}

fn gfx_set_clip(x: Int, y: Int, w: Int, h: Int) -> GfxCmd {
    GfxCmd::SetClip(x, y, w, h)
}

fn gfx_reset_clip() -> GfxCmd {
    GfxCmd::ResetClip
}

// Clip a rectangle [x0,x1) x [y0,y1) against the canvas; returns [x0,y0,x1,y1].
fn gfx_clip_rect(x0: Int, y0: Int, x1: Int, y1: Int, w: Int, h: Int) -> Array<Int> {
    var ax = x0
    var ay = y0
    var bx = x1
    var by = y1
    if ax < 0 {
        ax = 0
    }
    if ay < 0 {
        ay = 0
    }
    if bx > w {
        bx = w
    }
    if by > h {
        by = h
    }
    if bx < ax {
        bx = ax
    }
    if by < ay {
        by = ay
    }
    [ax, ay, bx, by]
}

// Core rasterizer: copy `base` pixels and apply `cmds` in order.
// `images` supplies sources for Blit / BlitScaled.  Initial clip region is
// (clip_x, clip_y, clip_w, clip_h); SetClip/ResetClip commands update it.
fn gfx_rasterize_pixels(
    base: Array<Int>,
    w: Int,
    h: Int,
    cmds: Array<GfxCmd>,
    images: Array<Image>,
    clip_x: Int,
    clip_y: Int,
    clip_w: Int,
    clip_h: Int,
) -> Array<Int> {
    let n = w * h
    var px = base.slice(0, n)
    if w <= 0 || h <= 0 {
        return px.slice(0, 0)
    }
    // Active clip rectangle (half-open), always inside the canvas.
    var cx0 = clip_x
    var cy0 = clip_y
    var cx1 = clip_x + clip_w
    var cy1 = clip_y + clip_h
    if cx0 < 0 {
        cx0 = 0
    }
    if cy0 < 0 {
        cy0 = 0
    }
    if cx1 > w {
        cx1 = w
    }
    if cy1 > h {
        cy1 = h
    }
    let nimg = images.len()

    for cmd in cmds {
        match cmd {
            GfxCmd::Clear(color) => {
                let a = (color >> 24) & 0xFF
                var i = 0
                while i < n {
                    if a == 255 {
                        px[i] = color
                    } else if a != 0 {
                        px[i] = gfx_blend_over(px[i], color)
                    }
                    i += 1
                }
            }
            GfxCmd::FillRect(fx, fy, fw, fh, color) => {
                if fw > 0 && fh > 0 {
                    var x0 = fx
                    var y0 = fy
                    var x1 = fx + fw
                    var y1 = fy + fh
                    if x0 < cx0 {
                        x0 = cx0
                    }
                    if y0 < cy0 {
                        y0 = cy0
                    }
                    if x1 > cx1 {
                        x1 = cx1
                    }
                    if y1 > cy1 {
                        y1 = cy1
                    }
                    if x1 > x0 && y1 > y0 {
                        let alpha = (color >> 24) & 0xFF
                        if alpha == 255 {
                            var yy = y0
                            while yy < y1 {
                                let ro = yy * w
                                var xx = x0
                                while xx < x1 {
                                    px[ro + xx] = color
                                    xx += 1
                                }
                                yy += 1
                            }
                        } else if alpha != 0 {
                            var yy2 = y0
                            while yy2 < y1 {
                                let ro2 = yy2 * w
                                var xx2 = x0
                                while xx2 < x1 {
                                    px[ro2 + xx2] = gfx_blend_over(px[ro2 + xx2], color)
                                    xx2 += 1
                                }
                                yy2 += 1
                            }
                        }
                    }
                }
            }
            GfxCmd::DrawRect(rx, ry, rw, rh, color) => {
                if rw > 0 && rh > 0 {
                    // Four 1-pixel-thick edges (clipped individually).
                    let edges = [
                        [rx, ry, rx + rw, ry + 1],
                        [rx, ry + rh - 1, rx + rw, ry + rh],
                        [rx, ry, rx + 1, ry + rh],
                        [rx + rw - 1, ry, rx + rw, ry + rh],
                    ]
                    for e in edges {
                        var x0 = e[0]
                        var y0 = e[1]
                        var x1 = e[2]
                        var y1 = e[3]
                        if x0 < cx0 {
                            x0 = cx0
                        }
                        if y0 < cy0 {
                            y0 = cy0
                        }
                        if x1 > cx1 {
                            x1 = cx1
                        }
                        if y1 > cy1 {
                            y1 = cy1
                        }
                        if x1 > x0 && y1 > y0 {
                            let alpha = (color >> 24) & 0xFF
                            if alpha == 255 {
                                var yy = y0
                                while yy < y1 {
                                    let ro = yy * w
                                    var xx = x0
                                    while xx < x1 {
                                        px[ro + xx] = color
                                        xx += 1
                                    }
                                    yy += 1
                                }
                            } else if alpha != 0 {
                                var yy2 = y0
                                while yy2 < y1 {
                                    let ro2 = yy2 * w
                                    var xx2 = x0
                                    while xx2 < x1 {
                                        px[ro2 + xx2] = gfx_blend_over(px[ro2 + xx2], color)
                                        xx2 += 1
                                    }
                                    yy2 += 1
                                }
                            }
                        }
                    }
                }
            }
            GfxCmd::DrawLine(lx0, ly0, lx1, ly1, color) => {
                let alpha = (color >> 24) & 0xFF
                if alpha != 0 {
                    let dx = abs(lx1 - lx0)
                    let dy = -abs(ly1 - ly0)
                    let sx = if lx0 < lx1 { 1 } else {-1 }
                    let sy = if ly0 < ly1 { 1 } else {-1 }
                    var err = dx + dy
                    var x = lx0
                    var y = ly0
                    loop {
                        if x >= cx0 && x < cx1 && y >= cy0 && y < cy1 {
                            if alpha == 255 {
                                px[y * w + x] = color
                            } else {
                                px[y * w + x] = gfx_blend_over(px[y * w + x], color)
                            }
                        }
                        if x == lx1 && y == ly1 {
                            break
                        }
                        let e2 = 2 * err
                        if e2 >= dy {
                            err += dy
                            x += sx
                        }
                        if e2 <= dx {
                            err += dx
                            y += sy
                        }
                    }
                }
            }
            GfxCmd::DrawPixel(px_, py_, color) => {
                if px_ >= cx0 && px_ < cx1 && py_ >= cy0 && py_ < cy1 {
                    if ( (color >> 24) & 0xFF) == 255 {
                        px[py_ * w + px_] = color
                    } else {
                        px[py_ * w + px_] = gfx_blend_over(px[py_ * w + px_], color)
                    }
                }
            }
            GfxCmd::Blit(img, sx, sy, sw, sh, dx, dy) => {
                if img >= 0 && img < nimg && sw > 0 && sh > 0 {
                    let iw = images[img].w
                    let ih = images[img].h
                    // Source rectangle clamped to the image; destination shifts with it.
                    var sx0 = sx
                    var sy0 = sy
                    var sx1 = sx + sw
                    var sy1 = sy + sh
                    if sx0 < 0 {
                        sx0 = 0
                    }
                    if sy0 < 0 {
                        sy0 = 0
                    }
                    if sx1 > iw {
                        sx1 = iw
                    }
                    if sy1 > ih {
                        sy1 = ih
                    }
                    var yy = sy0
                    while yy < sy1 {
                        let dyy = dy + (yy - sy)
                        if dyy >= cy0 && dyy < cy1 {
                            let sro = yy * iw
                            let dro = dyy * w
                            var xx = sx0
                            while xx < sx1 {
                                let dxx = dx + (xx - sx)
                                if dxx >= cx0 && dxx < cx1 {
                                    let sp = images[img].pixels[sro + xx]
                                    let sa = (sp >> 24) & 0xFF
                                    if sa == 255 {
                                        px[dro + dxx] = sp
                                    } else if sa != 0 {
                                        px[dro + dxx] = gfx_blend_over(px[dro + dxx], sp)
                                    }
                                }
                                xx += 1
                            }
                        }
                        yy += 1
                    }
                }
            }
            GfxCmd::BlitScaled(img, sx, sy, sw, sh, dx, dy, dw, dh) => {
                if img >= 0 && img < nimg && sw > 0 && sh > 0 && dw > 0 && dh > 0 {
                    let iw = images[img].w
                    let ih = images[img].h
                    var ddy = 0
                    while ddy < dh {
                        let oy = dy + ddy
                        if oy >= cy0 && oy < cy1 {
                            let syy = sy + (ddy * sh) / dh
                            if syy >= 0 && syy < ih {
                                let dro = oy * w
                                let sro = syy * iw
                                var ddx = 0
                                while ddx < dw {
                                    let ox = dx + ddx
                                    if ox >= cx0 && ox < cx1 {
                                        let sxx = sx + (ddx * sw) / dw
                                        if sxx >= 0 && sxx < iw {
                                            let sp = images[img].pixels[sro + sxx]
                                            let sa = (sp >> 24) & 0xFF
                                            if sa == 255 {
                                                px[dro + ox] = sp
                                            } else if sa != 0 {
                                                px[dro + ox] = gfx_blend_over(px[dro + ox], sp)
                                            }
                                        }
                                    }
                                    ddx += 1
                                }
                            }
                        }
                        ddy += 1
                    }
                }
            }
            GfxCmd::Text(tx, ty, text, color, scale) => {
                var sc = scale
                if sc < 1 {
                    sc = 1
                }
                let alpha = (color >> 24) & 0xFF
                if alpha != 0 {
                    let tlen = text.len()
                    var ti = 0
                    var gx = 0
                    while ti < tlen {
                        let code = gfx_byte_value(text[ti])
                        var glyph = GFX_FONT_PLACEHOLDER
                        var step = 1
                        if code >= GFX_FONT_FIRST && code <= GFX_FONT_LAST {
                            glyph = code - GFX_FONT_FIRST
                        } else if code >= 0x80 {
                            let nxt = gfx_utf8_next(text, ti)
                            step = nxt - ti
                        }
                        let ox = tx + gx * GFX_FONT_ADVANCE * sc
                        if ox + GFX_FONT_ADVANCE * sc > cx0 && ox < cx1 {
                            var row = 0
                            while row < GFX_FONT_HEIGHT {
                                let bits = gfx_font_row(glyph, row)
                                if bits != 0 {
                                    let oy = ty + row * sc
                                    var col = 0
                                    while col < GFX_FONT_ADVANCE {
                                        if ( (bits >>(7 - col)) & 1) == 1 {
                                            var suby = 0
                                            while suby < sc {
                                                let py = oy + suby
                                                if py >= cy0 && py < cy1 {
                                                    let bx = ox + col * sc
                                                    var subx = 0
                                                    while subx < sc {
                                                        let pxx = bx + subx
                                                        if pxx >= cx0 && pxx < cx1 {
                                                            if alpha == 255 {
                                                                px[py * w + pxx] = color
                                                            } else {
                                                                px[py * w + pxx] = gfx_blend_over(
                                                                    px[py * w + pxx], color,
                                                                )
                                                            }
                                                        }
                                                        subx += 1
                                                    }
                                                }
                                                suby += 1
                                            }
                                        }
                                        col += 1
                                    }
                                }
                                row += 1
                            }
                        }
                        gx += 1
                        ti += step
                    }
                }
            }
            GfxCmd::SetClip(sx, sy, sw, sh) => {
                // Relative to the canvas; clamped when used.
                cx0 = sx
                cy0 = sy
                cx1 = sx + sw
                cy1 = sy + sh
                if cx0 < 0 {
                    cx0 = 0
                }
                if cy0 < 0 {
                    cy0 = 0
                }
                if cx1 > w {
                    cx1 = w
                }
                if cy1 > h {
                    cy1 = h
                }
            }
            GfxCmd::ResetClip => {
                cx0 = 0
                cy0 = 0
                cx1 = w
                cy1 = h
            }
        }
    }
    px.slice(0, n)
}

// Render a command list into a fresh framebuffer filled with `bg`.
fn gfx_render(
    w: Int, h: Int, bg: Int, cmds: Array<GfxCmd>, images: Array<Image>,
) -> Canvas {
    let px = gfx_rasterize_pixels(filled_array(bg, w * h), w, h, cmds, images, 0, 0, w, h)
    Canvas { w: w, h: h, pixels: px, clip_x: 0, clip_y: 0, clip_w: w, clip_h: h }
}

// Render a command list and return the deterministic pixel hash.
fn gfx_render_hash(w: Int, h: Int, bg: Int, cmds: Array<GfxCmd>, images: Array<Image>) -> Int {
    let c = gfx_render(w, h, bg, cmds, images)
    gfx_hash_pixels(c.w, c.h, c.pixels)
}

// ---------------------------------------------------------------------------
// Canvas value type
// ---------------------------------------------------------------------------

struct Canvas {
    w: Int,
    h: Int,
    pixels: Array<Int>,
    clip_x: Int,
    clip_y: Int,
    clip_w: Int,
    clip_h: Int,
}

impl Canvas {
    // New canvas filled with `fill` (usually an opaque color).  Panics on
    // non-positive or oversized dimensions (limits from image.hy).
    fn new(w: Int, h: Int, fill: Int) -> Canvas {
        if w <= 0 || h <= 0 {
            panic("Canvas::new: dimensions must be positive")
        }
        if w > GFX_MAX_IMAGE_DIM || h > GFX_MAX_IMAGE_DIM || w * h > GFX_MAX_IMAGE_PIXELS {
            panic("Canvas::new: canvas exceeds size limits (4096 per side, 4194304 pixels)")
        }
        Canvas {
            w: w,
            h: h,
            pixels: filled_array(fill, w * h),
            clip_x: 0,
            clip_y: 0,
            clip_w: w,
            clip_h: h,
        }
    }

    fn from_image(img: Image) -> Canvas {
        Canvas {
            w: img.w,
            h: img.h,
            pixels: img.pixels,
            clip_x: 0,
            clip_y: 0,
            clip_w: img.w,
            clip_h: img.h,
        }
    }

    fn to_image(self) -> Image {
        Image { w: self.w, h: self.h, pixels: self.pixels.slice(0, self.w * self.h) }
    }

    fn width(self) -> Int {
        self.w
    }

    fn height(self) -> Int {
        self.h
    }

    fn in_bounds(self, x: Int, y: Int) -> Bool {
        x >= 0 && y >= 0 && x < self.w && y < self.h
    }

    // Pixel color at (x, y); out-of-bounds returns 0.
    fn pixel(self, x: Int, y: Int) -> Int {
        if x < 0 || y < 0 || x >= self.w || y >= self.h {
            return 0
        }
        self.pixels[y * self.w + x]
    }

    // Fill the whole canvas with `color` (opaque colors recommended).
    fn fill(self, color: Int) -> Canvas {
        canvas_run(self, [GfxCmd::Clear(color)], [])
    }

    fn fill_rect(self, x: Int, y: Int, w: Int, h: Int, color: Int) -> Canvas {
        canvas_run(self, [GfxCmd::FillRect(x, y, w, h, color)], [])
    }

    fn draw_rect(self, x: Int, y: Int, w: Int, h: Int, color: Int) -> Canvas {
        canvas_run(self, [GfxCmd::DrawRect(x, y, w, h, color)], [])
    }

    fn draw_line(self, x0: Int, y0: Int, x1: Int, y1: Int, color: Int) -> Canvas {
        canvas_run(self, [GfxCmd::DrawLine(x0, y0, x1, y1, color)], [])
    }

    fn draw_pixel(self, x: Int, y: Int, color: Int) -> Canvas {
        canvas_run(self, [GfxCmd::DrawPixel(x, y, color)], [])
    }

    // Copy `src` region (sx, sy, sw, sh) to (dx, dy) with alpha blending.
    fn blit(self, src: Image, sx: Int, sy: Int, sw: Int, sh: Int, dx: Int, dy: Int) -> Canvas {
        canvas_run(self, [GfxCmd::Blit(0, sx, sy, sw, sh, dx, dy)], [src])
    }

    // Nearest-neighbor scale of `src` region into (dx, dy, dw, dh).
    fn blit_scaled(
        self, src: Image, sx: Int, sy: Int, sw: Int, sh: Int, dx: Int, dy: Int, dw: Int, dh: Int,
    ) -> Canvas {
        canvas_run(self, [GfxCmd::BlitScaled(0, sx, sy, sw, sh, dx, dy, dw, dh)], [src])
    }

    // Draw one line of text with the built-in 8x8 font.
    fn draw_text(self, x: Int, y: Int, text: String, color: Int, scale: Int) -> Canvas {
        canvas_run(self, [GfxCmd::Text(x, y, text, color, scale)], [])
    }

    // Restrict subsequent drawing to (x, y, w, h).  Out-of-canvas parts are clipped.
    fn set_clip(self, x: Int, y: Int, w: Int, h: Int) -> Canvas {
        canvas_run(self, [GfxCmd::SetClip(x, y, w, h)], [])
    }

    fn reset_clip(self) -> Canvas {
        canvas_run(self, [GfxCmd::ResetClip], [])
    }

    // Deterministic FNV-1a hash of dimensions and pixels.
    fn hash(self) -> Int {
        gfx_hash_pixels(self.w, self.h, self.pixels)
    }

    // Save the canvas as a PNG (RGBA) file.  Returns the file size on success.
    fn save_png(self, path: String) -> Result<Int, String> {
        let bytes = gfx_png_encode(Image { w: self.w, h: self.h, pixels: self.pixels })
        match write_file(path, gfx_bytes_to_string(bytes)) {
            Result::Ok(_) => Result::Ok(bytes.len()),
            Result::Err(e) => Result::Err("save_png: " + e),
        }
    }

    // Save the canvas as a 24-bit BMP file.
    fn save_bmp(self, path: String) -> Result<Int, String> {
        let bytes = gfx_bmp_encode(Image { w: self.w, h: self.h, pixels: self.pixels })
        match write_file(path, gfx_bytes_to_string(bytes)) {
            Result::Ok(_) => Result::Ok(bytes.len()),
            Result::Err(e) => Result::Err("save_bmp: " + e),
        }
    }

    // Save the canvas as a binary PPM (P6) file.
    fn save_ppm(self, path: String) -> Result<Int, String> {
        let bytes = gfx_ppm_encode(Image { w: self.w, h: self.h, pixels: self.pixels })
        match write_file(path, gfx_bytes_to_string(bytes)) {
            Result::Ok(_) => Result::Ok(bytes.len()),
            Result::Err(e) => Result::Err("save_ppm: " + e),
        }
    }
}

// Apply a command list to a Canvas value, preserving its clip region unless a
// SetClip/ResetClip command changes it.
fn canvas_run(self: Canvas, cmds: Array<GfxCmd>, images: Array<Image>) -> Canvas {
    let w = self.w
    let h = self.h
    let px = gfx_rasterize_pixels(
        self.pixels, w, h, cmds, images, self.clip_x, self.clip_y, self.clip_w, self.clip_h,
    )
    var nx = self.clip_x
    var ny = self.clip_y
    var nw = self.clip_w
    var nh = self.clip_h
    for cmd in cmds {
        match cmd {
            GfxCmd::SetClip(cx, cy, cw, ch) => {
                nx = cx
                ny = cy
                nw = cw
                nh = ch
            }
            GfxCmd::ResetClip => {
                nx = 0
                ny = 0
                nw = w
                nh = h
            }
            _ => {}
        }
    }
    Canvas { w: w, h: h, pixels: px, clip_x: nx, clip_y: ny, clip_w: nw, clip_h: nh }
}

// Binary PPM (P6) encoder: "P6\n<w> <h>\n255\n" followed by RGB bytes.
fn gfx_ppm_encode(img: Image) -> Array<Int> {
    let header = "P6\n" + str(img.w) + " " + str(img.h) + "\n255\n"
    var out: Array<Int> = []
    var i = 0
    while i < header.len() {
        out.push(gfx_byte_value(header[i]))
        i += 1
    }
    for p in img.pixels {
        out.push( (p >> 16) & 0xFF)
        out.push( (p >> 8) & 0xFF)
        out.push(p & 0xFF)
    }
    out
}
