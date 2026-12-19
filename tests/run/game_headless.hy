// Deterministic golden test for gfx headless helpers: checkpoints, capture
// lines, hex formatting, and a miniature scripted game loop.
import "../../stdlib/gfx/gfx.hy"

struct MiniState {
    x: Int,
    y: Int,
    score: Int,
    frames: Int,
}

fn mini_scene(s: MiniState, f: Int) -> Array<GfxCmd> {
    var cmds: Array<GfxCmd> = []
    cmds.push(gfx_draw_rect(0, 0, 64, 48, 0xFF606870))
    cmds.push(gfx_fill_rect(s.x, s.y, 8, 8, 0xFFFFE040))
    cmds.push(gfx_fill_rect(48, 32, 6, 6, 0xFFE04040))
    cmds.push(gfx_blit(0, 0, 0, 8, 8, 52, 4))
    cmds.push(gfx_text(2, 2, "S" + str(s.score), 0xFFFFFFFF, 1))
    cmds.push(gfx_text(2, 38, "F" + str(f), 0xFF90A0B0, 1))
    cmds
}

fn mini_run(script: InputScript, frames: Int) -> Array<Int> {
    let checkpoints = match gfx_parse_checkpoints("0,4,9", frames) {
        Result::Ok(v) => v,
        Result::Err(e) => {
            println("checkpoint err: {}", e)
            let none: Array<Int> = []
            none
        }
    }
    var sprite = Image { w: 8, h: 8, pixels: filled_array(0, 64) }
    var i = 0
    while i < 64 {
        let px = i % 8
        let py = i / 8
        if (px + py) % 2 == 0 {
            sprite.pixels[i] = 0xFF40C0FF
        }
        i += 1
    }
    var imgs: Array<Image> = []
    imgs.push(sprite)
    var st = MiniState { x: 4, y: 12, score: 0, frames: 0 }
    var input = gfx_input_state_new()
    var hashes: Array<Int> = []
    var f = 0
    while f < frames {
        input = gfx_input_apply_script(input, script, f)
        var ns = st
        ns.frames += 1
        if gfx_key_down(input, GFX_KEY_RIGHT) {
            ns.x += 2
        }
        if gfx_key_down(input, GFX_KEY_DOWN) {
            ns.y += 2
        }
        if gfx_key_pressed(input, GFX_KEY_UP) {
            ns.score += 1
        }
        // Collision with the red target at (48, 32): collect, respawn at (4, 12).
        if ns.x >= 48 && ns.y >= 32 {
            ns.score += 10
            ns.x = 4
            ns.y = 12
        }
        st = ns
        if gfx_in_checkpoints(checkpoints, f) {
            let canvas = gfx_render(64, 48, 0xFF101418, mini_scene(st, f), imgs)
            let h = canvas.hash()
            hashes.push(h)
            match gfx_capture_frame(canvas, f, "", "mini") {
                Result::Ok(cap) => println("{} score={} x={} y={}", gfx_capture_line(cap), st.score,
                    st.x, st.y),
                Result::Err(e) => println("capture err: {}", e),
            }
        }
        f += 1
    }
    println("final score={} x={} y={} frames={}", st.score, st.x, st.y, st.frames)
    hashes
}

fn main() {
    println("pad: {} {} {} {}", gfx_zero_pad(0, 4), gfx_zero_pad(7, 3), gfx_zero_pad(12345, 4),
        gfx_zero_pad(9, 1))
    println("hex: {} {} {} {}", gfx_hex64(0), gfx_hex64(1), gfx_hex64(0x0123456789ABCDEF),
        gfx_hex64(0x7FFFFFFFFFFFFFFF))
    match gfx_parse_checkpoints("all", 4) {
        Result::Ok(v) => println("all: len={} [{} {} {} {}]", v.len(), v[0], v[1], v[2], v[3]),
        Result::Err(e) => println("all err: {}", e),
    }
    match gfx_parse_checkpoints(" 2, 0, 2, 3 ", 10) {
        Result::Ok(v) => println("subset: len={} [{} {} {}]", v.len(), v[0], v[1], v[2]),
        Result::Err(e) => println("subset err: {}", e),
    }
    match gfx_parse_checkpoints("none", 5) {
        Result::Ok(v) => println("none: len={}", v.len()),
        Result::Err(e) => println("none err: {}", e),
    }
    let bad_specs = ["5", "-1", "x", "1,,2", "3, 99", "1.5"]
    let bad_totals = [3, 3, 3, 3, 3, 3]
    var bi = 0
    while bi < bad_specs.len() {
        match gfx_parse_checkpoints(bad_specs[bi], bad_totals[bi]) {
            Result::Ok(_) => println("bad accepted: {} ({})", bad_specs[bi], bad_totals[bi]),
            Result::Err(e) => println("bad [{}]: {}", bad_specs[bi], e),
        }
        bi += 1
    }
    println("paths: {} | {} | {}", gfx_capture_path("", "snake", 5), gfx_capture_path("out",
        "snake", 12), gfx_capture_path("out/", "p", 3))
    let cap = FrameCapture { frame: 42, width: 320, height: 200, hash: 0x0123456789ABCDEF,
        path: "dir/f-0042.png" }
    println("capture: {}", gfx_capture_line(cap))
    let cap2 = FrameCapture { frame: 0, width: 8, height: 8, hash: 0, path: "" }
    println("capture2: {}", gfx_capture_line(cap2))

    // Mini scripted game: hold right, tap up, then move down into the target.
    let script_text = "frame 0 keydown right\nframe 3 keyup right\nframe 3 keydown up\n" +
        "frame 4 keyup up\nframe 5 keydown down\nframe 8 keyup down\n"
    match gfx_input_script_parse(script_text) {
        Result::Ok(script) => {
            let h1 = mini_run(script, 10)
            let h2 = mini_run(script, 10)
            var same = h1.len() == h2.len()
            var i = 0
            while i < h1.len() {
                if h1[i] != h2[i] {
                    same = false
                }
                i += 1
            }
            println("deterministic: {} hashes={}", same, h1.len())
        }
        Result::Err(e) => println("script err: {}", e),
    }

    // render_hash matches gfx_render().hash() and is stable.
    let noimg: Array<Image> = []
    var cmds: Array<GfxCmd> = []
    cmds.push(gfx_fill_rect(1, 1, 6, 4, GFX_RED))
    cmds.push(gfx_text(0, 0, "OK", GFX_WHITE, 1))
    let a = gfx_render_hash(20, 12, GFX_BLACK, cmds, noimg)
    let b = gfx_render_hash(20, 12, GFX_BLACK, cmds, noimg)
    let canvas = gfx_render(20, 12, GFX_BLACK, cmds, noimg)
    println("render_hash: {} same={} canvas_eq={}", gfx_hex64(a), a == b, a == canvas.hash())
    println("widths: {} {} {}", gfx_text_width("", 1), gfx_text_width("AB", 3),
        gfx_text_width("\xC3\xA9\xC3\xA9", 1))
}
