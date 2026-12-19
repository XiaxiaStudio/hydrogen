// Deterministic golden test for the gfx Canvas / GfxCmd / rasterizer / font / color APIs.
import "../../stdlib/gfx/gfx.hy"

fn fill_pattern_img() -> Image {
    var px: Array<Int> = []
    for i in 0..16 {
        let x = i % 4
        let y = i / 4
        if x == 0 && y == 0 {
            px.push(0x00000000)
        } else if x == y {
            px.push(gfx_rgba(255, 255, 255, 128))
        } else {
            px.push(gfx_rgba(x * 60, y * 60, 200, 255))
        }
    }
    Image { w: 4, h: 4, pixels: px }
}

fn main() {
    // --- color helpers -------------------------------------------------------
    let c = gfx_rgb(0x12, 0x34, 0x56)
    println("rgb={} r={} g={} b={} a={}", c, gfx_color_r(c), gfx_color_g(c), gfx_color_b(c),
        gfx_color_a(c))
    let ca = gfx_rgba(300,-5, 128, 200)
    println("rgba_clamp={} r={} g={} b={} a={}", ca, gfx_color_r(ca), gfx_color_g(ca),
        gfx_color_b(ca), gfx_color_a(ca))
    println("constants: {} {} {} {}", GFX_BLACK, GFX_WHITE, GFX_RED, GFX_TRANSPARENT)
    let blend50 = gfx_blend_over(gfx_rgb(0, 0, 255), gfx_rgba(255, 0, 0, 128))
    let blend100 = gfx_blend_over(gfx_rgb(0, 0, 255), gfx_rgb(255, 0, 0))
    let blend0 = gfx_blend_over(gfx_rgb(0, 0, 255), gfx_rgba(255, 0, 0, 0))
    println("blend: {} {} {}", blend50, blend100, blend0)
    println("fade={} with_alpha={} lerp={} {}", gfx_color_fade(gfx_rgb(255, 0, 0), 128),
        gfx_color_with_alpha(gfx_rgb(255, 0, 0), 64),
        gfx_lerp_color(gfx_rgb(0, 0, 0), gfx_rgb(200, 100, 50), 128),
        gfx_lerp_color(gfx_rgb(10, 20, 30), gfx_rgb(200, 100, 50), 0))

    // --- font metrics --------------------------------------------------------
    println("font: glyphA_row1={} pixelA={} pixelA_off={} widthHi={} widthUTF8={} glyphs={}",
        gfx_font_row(1, 1), gfx_font_pixel(1, 1, 1), gfx_font_pixel(1, 7, 7),
        gfx_text_width("Hi", 1), gfx_text_width("A\xC3\xA9B", 2), gfx_text_glyph_count("A\xC3\xA9B"))
    println("font: space_row={} placeholder_row0={} glyph_for_e_acute={} height={}",
        gfx_font_row(0, 3), gfx_font_row(95, 0), gfx_font_glyph_for_byte(0xC3), gfx_text_height(3))

    // --- canvas value ops ----------------------------------------------------
    var c1 = Canvas::new(32, 24, GFX_BLACK)
    c1 = c1.fill_rect(2, 2, 10, 6, GFX_RED)
    c1 = c1.fill_rect(-4, 18, 10, 10, GFX_BLUE)
    c1 = c1.draw_rect(0, 0, 32, 24, GFX_WHITE)
    c1 = c1.draw_line(0, 23, 31, 0, GFX_GREEN)
    c1 = c1.draw_line(20, 20, 20, 12, GFX_YELLOW)
    c1 = c1.draw_pixel(5, 5, GFX_CYAN)
    c1 = c1.draw_pixel(100, 100, GFX_CYAN)
    c1 = c1.draw_text(12, 4, "Hi!", GFX_YELLOW, 1)
    c1 = c1.draw_text(2, 14, "\xC3\xA9X", GFX_CYAN, 1)
    println("canvas1: {}x{} hash={}", c1.width(), c1.height(), gfx_hex64(c1.hash()))
    println("samples: p(2,2)={} p(0,0)={} p(31,23)={} p(5,5)={} p(20,12)={} oob={} inb={}",
        c1.pixel(2, 2), c1.pixel(0, 0), c1.pixel(31, 23), c1.pixel(5, 5), c1.pixel(20, 12),
        c1.pixel(-1, 0), c1.in_bounds(31, 23))

    // Alpha fill and repeated fills.
    let c2 = Canvas::new(6, 4, GFX_BLACK).fill_rect(1, 1, 4, 2, gfx_rgba(255, 0, 0, 128)
    ).fill_rect(2, 1, 2, 2, gfx_rgba(0, 255, 0, 128))
    println("canvas2: hash={} rows={} {} {} {}", gfx_hex64(c2.hash()), c2.pixel(1, 1), c2.pixel(2, 1),
        c2.pixel(3, 1), c2.pixel(4, 1))

    // Clipping state.
    let c3 = Canvas::new(10, 10, GFX_BLACK).set_clip(3, 3, 4, 4).fill_rect(0, 0, 10, 10,
        GFX_WHITE).draw_pixel(7, 3, GFX_RED).draw_text(3, 3, "A", GFX_BLUE, 1)
    println("canvas3: hash={} corner={} inside={} edge={} clip=({},{},{},{})", gfx_hex64(c3.hash()),
        c3.pixel(0, 0), c3.pixel(3, 3), c3.pixel(7, 3), c3.clip_x, c3.clip_y, c3.clip_w, c3.clip_h)
    let c4 = c3.reset_clip().fill_rect(0, 0, 1, 1, GFX_GREEN)
    println("canvas4: hash={} corner={}", gfx_hex64(c4.hash()), c4.pixel(0, 0))

    // Sprite blit with transparency and alpha blending.
    let sprite = fill_pattern_img()
    println("sprite: hash={} p(0,0)={} p(1,1)={}", gfx_hex64(gfx_image_hash(sprite)),
        sprite.pixels[0], sprite.pixels[5])
    var c5 = Canvas::new(12, 8, 0xFF203040)
    c5 = c5.blit(sprite, 0, 0, 4, 4, 2, 1)
    c5 = c5.blit(sprite, 1, 1, 2, 2, 7, 4)
    println("blit: hash={} p(2,1)={} p(3,2)={} p(4,3)={} p(7,4)={} p(8,5)={}", gfx_hex64(c5.hash()),
        c5.pixel(2, 1), c5.pixel(3, 2), c5.pixel(4, 3), c5.pixel(7, 4), c5.pixel(8, 5))

    // Nearest-neighbor scaled blit (2x) and clipping through the blit.
    let c6 = Canvas::new(8, 8, GFX_BLACK).set_clip(0, 0, 5, 5).blit_scaled(sprite, 0, 0, 4, 4,
        0, 0, 8, 8)
    println("scaled: hash={} p(0,0)={} p(1,1)={} p(5,5)={} p(6,2)={}", gfx_hex64(c6.hash()),
        c6.pixel(0, 0), c6.pixel(1, 1), c6.pixel(5, 5), c6.pixel(6, 2))

    // Text at scale 2 and clipped text.
    let c7 = Canvas::new(40, 20, GFX_BLACK).draw_text(1, 1, "Ab", GFX_WHITE, 2).set_clip(0, 0, 10,
        20).draw_text(2, 12, "ZZZ", GFX_RED, 1)
    println("text: hash={} p(1,1)={} p(9,5)={} p(10,12)={} p(2,12)={}", gfx_hex64(c7.hash()),
        c7.pixel(1, 1), c7.pixel(9, 5), c7.pixel(10, 12), c7.pixel(2, 12))

    // Image <-> Canvas roundtrip.
    let img1 = c5.to_image()
    let back = Canvas::from_image(img1)
    println("roundtrip: hash={} eq={}", gfx_hex64(back.hash()), back.hash() == c5.hash())

    // --- command list rendering matches Canvas ops ---------------------------
    var cmds: Array<GfxCmd> = []
    cmds.push(gfx_fill_rect(2, 2, 10, 6, GFX_RED))
    cmds.push(gfx_fill_rect(-4, 18, 10, 10, GFX_BLUE))
    cmds.push(gfx_draw_rect(0, 0, 32, 24, GFX_WHITE))
    cmds.push(gfx_draw_line(0, 23, 31, 0, GFX_GREEN))
    cmds.push(gfx_draw_line(20, 20, 20, 12, GFX_YELLOW))
    cmds.push(gfx_draw_pixel(5, 5, GFX_CYAN))
    cmds.push(gfx_draw_pixel(100, 100, GFX_CYAN))
    cmds.push(gfx_text(12, 4, "Hi!", GFX_YELLOW, 1))
    cmds.push(gfx_text(2, 14, "\xC3\xA9X", GFX_CYAN, 1))
    let imgs: Array<Image> = []
    let r = gfx_render(32, 24, GFX_BLACK, cmds, imgs)
    println("render: hash={} same_as_canvas={}", gfx_hex64(r.hash()), r.hash() == c1.hash())
    println("render_hash={} same={}", gfx_hex64(gfx_render_hash(32, 24, GFX_BLACK, cmds, imgs)),
        gfx_render_hash(32, 24, GFX_BLACK, cmds, imgs) == c1.hash())

    // Command-list blit with an image index, alpha, clip and Clear.
    var cmds2: Array<GfxCmd> = []
    cmds2.push(gfx_clear(0xFF102030))
    cmds2.push(gfx_set_clip(2, 2, 6, 4))
    cmds2.push(gfx_blit(0, 0, 0, 4, 4, 2, 2))
    cmds2.push(gfx_blit_scaled(0, 0, 0, 4, 4, 8, 0, 4, 4))
    cmds2.push(gfx_reset_clip())
    cmds2.push(gfx_fill_rect(10, 6, 2, 2, gfx_rgba(255, 255, 255, 160)))
    var imgs2: Array<Image> = []
    imgs2.push(sprite)
    let r2 = gfx_render(12, 8, GFX_BLACK, cmds2, imgs2)
    println("render2: hash={} p(2,2)={} p(5,5)={} p(8,1)={} p(10,6)={}", gfx_hex64(r2.hash()),
        r2.pixel(2, 2), r2.pixel(5, 5), r2.pixel(8, 1), r2.pixel(10, 6))

    // Small animated scene: hashes for three frames of a moving box.
    var f = 0
    while f < 3 {
        var frame_cmds: Array<GfxCmd> = []
        frame_cmds.push(gfx_fill_rect(f * 4, 8, 6, 6, GFX_YELLOW))
        frame_cmds.push(gfx_text(f * 4, 0, "F" + str(f), GFX_WHITE, 1))
        let h = gfx_render_hash(24, 16, 0xFF101010, frame_cmds, imgs)
        println("anim frame={} hash={}", f, gfx_hex64(h))
        f += 1
    }

    // --- Image helpers -------------------------------------------------------
    let t = gfx_image_new(3, 2, gfx_rgba(1, 2, 3, 4))
    let t2 = gfx_image_with_pixel(t, 2, 1, 0xFFAABBCC)
    let t3 = gfx_image_with_pixel(t2, 9, 9, 0xFF000000)
    println("image: hash={} p(2,1)={} p(0,0)={} oob={} eq={} inb={}", gfx_hex64(gfx_image_hash(t3)),
        t3.pixels[5], gfx_image_pixel(t3, 0, 0), gfx_image_pixel(t3, 9, 9),
        gfx_image_hash(t3) == gfx_image_hash(t3), gfx_image_in_bounds(t3, 2, 1))
    let tr = gfx_image_transparent(2, 2)
    println("transparent: hash={} pixel={}", gfx_hex64(gfx_image_hash(tr)), gfx_image_pixel(tr, 1, 1))
}
